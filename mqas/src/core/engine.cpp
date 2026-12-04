#include <mqas/core/engine.h>
namespace mqas::core{
	void IConnect::init(::lsquic_conn_t* conn, std::shared_ptr<engine_cxt> cxt)
	{
		this->conn_ = conn;
		this->engine_cxt_ = std::move(cxt);

        auto engine = engine_cxt_->engine.lock();
        if(engine->get_engine_config()->lsquic_settings.es_datagrams == 1)
            datagram_supported_ = true;
	}
	void IConnect::on_close() {
	    is_closed_ = true;
	    unsigned pending = static_cast<unsigned>(HandshakeState::Pending);
	    security_state_.compare_exchange_strong(pending, static_cast<unsigned>(HandshakeState::Failed), std::memory_order_acq_rel);
	    on_close_signal.emit(*this);
        lsquic_conn_set_ctx(conn_, nullptr);
    }
	void IConnect::on_new_stream(::lsquic_stream_t* lsquic_stream) {}
	void IConnect::on_stream_read(::lsquic_stream_t* lsquic_stream) {}
	void IConnect::on_stream_write(::lsquic_stream_t* lsquic_stream) {}
	void IConnect::on_stream_close(::lsquic_stream_t* lsquic_stream){}

//optional callback
	void IConnect::on_goaway_received()
	{
		goaway_receive_ = true;
	}
	size_t IConnect::datagram_buf_size() const
	{
		return datagram_buf_.size() - datagram_buf_write_p_;
	}
	ssize_t IConnect::on_dg_write(void* buf, size_t sz)
	{
		if(datagram_queue_.empty())
        { 
            ::lsquic_conn_want_datagram_write(conn_, 0);
			return 0;
        }
		size_t dg_sz = datagram_queue_.front();
		if (dg_sz > sz)
        {
            LOG(ERROR) << "datagram write failed buf size" << '(' << sz << ')' << " insufficient need " << dg_sz;
			return 0;
        }
		std::memcpy(buf,datagram_buf_.data() + datagram_buf_write_p_,dg_sz);
#if !NDEBUG
		LOG(INFO) << "datagram write " << dg_sz << "bytes";
#endif
		datagram_buf_write_p_ = datagram_buf_write_p_ + dg_sz;
		datagram_queue_.pop();
		if (datagram_buf_write_p_ == datagram_buf_.size() || datagram_queue_.empty())
		{
			datagram_buf_write_p_ = 0;
			datagram_buf_.clear();
			::lsquic_conn_want_datagram_write(conn_,0);
		}
        if (datagram_blocked_limit_ && datagram_queue_.size() < datagram_blocked_limit_) {
            datagram_blocked_limit_ = 0;
            on_datagram_writable.emit();
        }
		return static_cast<ssize_t>(dg_sz);
	}
	void IConnect::on_datagram(const void* buf, size_t size)
    {
        on_recv_datagram_signal.emit(reinterpret_cast<const uint8_t*>(buf),size);
    }
	void IConnect::on_hsk_done(enum lsquic_hsk_status s)
	{
		const bool succeeded = s == LSQ_HSK_OK ||
			(s == LSQ_HSK_RESUMED_OK && authentication_policy_ == PeerAuthentication::None);
		const auto state = succeeded ? HandshakeState::Succeeded : HandshakeState::Failed;
		const auto authentication = succeeded ? authentication_policy_ : PeerAuthentication::None;
		unsigned pending = static_cast<unsigned>(HandshakeState::Pending);
		const auto result = static_cast<unsigned>(state) | (static_cast<unsigned>(authentication) << 8);
		if (!security_state_.compare_exchange_strong(pending, result, std::memory_order_acq_rel)) return;
		hsk_status_ = s;
	    on_hsk_done_signal.emit(*this,s);
	}
	void IConnect::on_new_token(const unsigned char* token, size_t token_size){}
    void IConnect::on_stream_reset(lsquic_stream_t* s, int how){}
    void IConnect::on_conncloseframe_received(int app_error, uint64_t error_code, const char* reason, int reason_len){}
    //interface
    void IConnect::set_cxt(void* d)
    {
        cxt_ = d;
    }
    void* IConnect::get_cxt() const
    {
        return cxt_;
    }
    bool IConnect::write_datagram(const std::span<uint8_t>& data)
    {
        return write_datagram(data, std::numeric_limits<size_t>::max());
    }
    bool IConnect::write_datagram(const std::span<uint8_t>& data, size_t queue_limit)
    {
        if (data.empty() || data.size() > INT16_MAX || queue_limit == 0)
            return false;
        if (datagram_queue_.size() >= queue_limit) {
            if (!on_datagram_writable.empty() &&
                (datagram_blocked_limit_ == 0 || queue_limit < datagram_blocked_limit_))
                datagram_blocked_limit_ = queue_limit;
            return false;
        }
        if(!datagram_supported_)
        {
            LOG(ERROR) << "datagram not supported !!!";
            return false;
        }
        if (queue_limit != std::numeric_limits<size_t>::max() &&
            datagram_buf_write_p_ >= datagram_buf_.size() / 2 && datagram_buf_write_p_) {
            const auto unread = datagram_buf_.size() - datagram_buf_write_p_;
            std::memmove(datagram_buf_.data(), datagram_buf_.data() + datagram_buf_write_p_, unread);
            datagram_buf_.resize(unread);
            datagram_buf_write_p_ = 0;
        }
        const auto old_len = datagram_buf_.size();
        datagram_buf_.resize(old_len + data.size());
        std::memcpy(&datagram_buf_[old_len],data.data(),data.size());
        datagram_queue_.push(static_cast<short>(data.size()));
        return true;
    }
    bool IConnect::flush_datagram() const
    {
        if(!datagram_supported_)
        {
            LOG(ERROR) << "datagram not supported !!!";
            return false;
        }
        if (!datagram_queue_.empty()) {
            if (::lsquic_conn_want_datagram_write(conn_, 1) != -1)
            {
                engine_cxt_->process_conns_lazy();
                return true;
            }
        }
        return false;
    }
    bool IConnect::write_stream(::lsquic_stream_t*, const std::span<uint8_t>& data){ return false;}

    ::lsquic_hsk_status IConnect::get_hsk_status() const
    {
        return hsk_status_;
    }

    void IConnect::close() {
		if (!is_closed_)
		{
			lsquic_conn_close(conn_);
			engine_cxt_->process_conns_lazy();
		}
    }

    void IConnect::abort() const {
        lsquic_conn_abort(conn_);
	    engine_cxt_->process_conns_lazy();
    }

    void IConnect::going_away() const {
        lsquic_conn_going_away(conn_);
	    engine_cxt_->process_conns_lazy();
    }

    const char *IConnect::get_sni() const {
        return lsquic_conn_get_sni(conn_);
    }

    bool IConnect::get_sockaddr(const sockaddr** local, const sockaddr** peer) const {
        const int ret = lsquic_conn_get_sockaddr(conn_,local,peer);
        if(ret == -1) LOG(ERROR) << "Connect "<< conn_ <<" get socket address got error " << errno;
        return ret != -1;
    }

    size_t IConnect::get_min_datagram_size() const {
        return lsquic_conn_get_min_datagram_size(conn_);
    }

    bool IConnect::set_min_datagram_size(size_t sz) const {
        const int ret = lsquic_conn_set_min_datagram_size(conn_,sz);
        if(ret == -1) LOG(ERROR) << "Connect "<< conn_ <<" set min datagram size " << sz << " get error " << errno;
        return ret != -1;
    }

    unsigned int IConnect::cancel_pending_streams(unsigned int n) const {
        // A delayed stream is still counted by lsquic while its callback runs.
        // Never cancel that in-flight request from within the callback.
        if (stream_creation_callback_depth_ && pending_stream_cancel_limit_)
            n = pending_stream_cancel_limit_(n);
        const auto before = lsquic_conn_n_pending_streams(conn_);
        const auto remaining = lsquic_conn_cancel_pending_streams(conn_,n);
        if (remaining < before && on_pending_streams_cancelled_)
            on_pending_streams_cancelled_(before - remaining);
        return remaining;
    }

    unsigned int IConnect::avail_streams() const {
        return lsquic_conn_n_avail_streams(conn_);
    }

    unsigned int IConnect::pending_streams() const {
        return lsquic_conn_n_pending_streams(conn_);
    }

    LSQUIC_CONN_STATUS IConnect::status(char* buf,size_t buf_len) const {
        return lsquic_conn_status(conn_,buf,buf_len);
    }

    bool IConnect::is_closed() const{
		return is_closed_;
    }

    bool IConnect::has_stream(lsquic_stream_t *) const {
        return false;
    }

    std::shared_ptr<engine_cxt> IConnect::get_engine_cxt() const {
	    return engine_cxt_;
    }

    void IConnect::make_stream() {
        lsquic_conn_make_stream(conn_);
    }

}
