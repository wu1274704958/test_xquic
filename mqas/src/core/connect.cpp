//
// Created by wws on 2023/2/28.
//
#include <mqas/core/connect.h>

void mqas::core::StreamBase::on_init(::lsquic_stream_t* stream, connect_cxt* context, std::weak_ptr<IConnect> connection)
{
    _stream = stream;
    connect_cxt_ = context;
    connect = std::move(connection);
    if (want_read_on_init_) want_read(true);
}

void mqas::core::IStream::on_init(::lsquic_stream_t* stream, connect_cxt* context, std::weak_ptr<IConnect> connection)
{
    StreamBase::on_init(stream, context, std::move(connection));
    reader_.lsqr_ctx = this;
    reader_.lsqr_read = reader_read;
    reader_.lsqr_size = reader_size;
}

size_t mqas::core::IStream::do_read() {
    const auto ret = lsquic_stream_readf(_stream,read_func,this);
    if(ret == -1)
    {
        LOG(ERROR) << "Stream "<< _stream <<" read get error " << errno;
        switch(errno)
        {
            case EBADF:
                LOG(ERROR) << "do_read() Stream "<< _stream <<" is closed";
                want_read(false);
                break;
            case ECONNRESET:
                LOG(ERROR) << "do_read() Stream "<< _stream <<" is reset";
                want_read(false);
                break;
        }
    }
    else if(ret == 0)
    {
        LOG(INFO) << "Stream "<< _stream <<" EOS has been reached will be closed";
        shutdown(StreamAspect::Read);
    }
#if !NDEBUG
    else{
        LOG(INFO) << "Stream "<< _stream <<" read " << ret << "bytes";
    }
#endif
    return ret;
}

void mqas::core::IStream::do_write() {
    const auto ret = lsquic_stream_writef(_stream,&reader_);
    if(ret == -1) {
        LOG(ERROR) << "Stream " << _stream << " write get error " << errno;
        want_write(false);
    }
#if !NDEBUG
    else
        LOG(INFO) << "Stream "<< _stream <<" write " << ret << "bytes";
#endif
    if(buf_write_pos == buf_.size())
    {
        buf_.clear();
        buf_write_pos = 0;
        want_write(false);
        flush();
    }
}

void mqas::core::StreamBase::on_close() {
    is_closed_ = true;
}

void mqas::core::IStream::on_close() {
    StreamBase::on_close();
    want_write_task_.cancel();
}

void mqas::core::StreamBase::on_reset(StreamAspect how) {
    reset_val_ = how;
}

bool mqas::core::IStream::write(const std::span<uint8_t> &data) {
    if(data.empty()) return false;
    if(!want_write(true))
        return false;
    write_buf(data);
    connect_cxt_->engine_cxt_->process_conns_lazy();
    return true;
}

void mqas::core::IStream::write_buf(const std::span<uint8_t>& data)
{
    if (data.empty() || is_closed_) return;
    if (buf_write_pos && buf_write_pos >= pending_write_size()) {
        buf_.erase(buf_.begin(), buf_.begin() + buf_write_pos);
        buf_write_pos = 0;
    }
    const size_t old_len = buf_.size();
    buf_.resize(old_len + data.size());
    std::memcpy(&buf_[old_len], data.data(), data.size());
}

void mqas::core::IStream::want_write_lazy(bool v)
{
    if (!_stream || is_closed_) return;
    deferred_want_write_ = v;
    connect_cxt_->engine_cxt_->io_cxt.queue_tick(want_write_task_);
}

void mqas::core::IStream::apply_want_write()
{
    if (deferred_want_write_ && !pending_write_size()) return;
    if (want_write(deferred_want_write_) && deferred_want_write_)
        connect_cxt_->engine_cxt_->process_conns_lazy();
}

bool mqas::core::IStream::write_lazy(const std::span<uint8_t>& data)
{
    if (data.empty() || is_closed_ || !_stream) return false;
    write_buf(data);
    want_write_lazy(true);
    return true;
}

size_t mqas::core::IStream::pending_write_size() const
{
    return buf_.size() - buf_write_pos;
}

size_t mqas::core::IStream::reader_read(void *lsqr_ctx, void *buf, size_t count) {
    const auto self = static_cast<IStream*>(lsqr_ctx);
    const auto rsz = self->pending_write_size();
    auto const sz = rsz > count ? count : rsz;
    std::memcpy(buf,self->buf_.data() + self->buf_write_pos,sz);
    self->buf_write_pos += sz;
    return sz;
}

size_t mqas::core::IStream::reader_size(void *lsqr_ctx) {
    const auto self = static_cast<IStream*>(lsqr_ctx);
    return self->pending_write_size();
}

size_t mqas::core::IStream::read_func(void *ctx, const unsigned char *buf, size_t len, [[maybe_unused]] int fin) {
    const auto self = static_cast<IStream*>(ctx);
    if (len == 0) return len;
    if (self->buf_read_pos && self->buf_read_pos >= self->unread_size()) {
        self->read_buf_.erase(self->read_buf_.begin(), self->read_buf_.begin() + self->buf_read_pos);
        self->buf_read_pos = 0;
    }
    const size_t old_len = self->read_buf_.size();
    self->read_buf_.resize(old_len + len);
    std::memcpy(&self->read_buf_[old_len],buf,len);
    return len;
}

bool mqas::core::StreamBase::want_read(bool f) const {
    if (!_stream || is_closed_) return false;
    if(lsquic_stream_wantread(_stream,f ? 1 : 0) == -1) {
        LOG(ERROR) << "Stream "<< _stream <<" want read get error " << errno;
        return false;
    }
    MQAS_DBG("Stream " << _stream << " want read " << f);
    return true;
}

bool mqas::core::StreamBase::close() {
    if (!_stream || is_closed_) return false;
    if(lsquic_stream_close(_stream) == -1) {
        LOG(ERROR) << "Stream "<< _stream <<" close get error " << errno;
        return false;
    }
    return true;
}

bool mqas::core::StreamBase::want_write(bool f) const {
    if (!_stream || is_closed_) return false;
    if(lsquic_stream_wantwrite(_stream,f ? 1 : 0) == -1) {
        LOG(ERROR) << "Stream "<< _stream <<" want write get error " << errno;
        return false;
    }
    MQAS_DBG("Stream " << _stream << " want write " << f);
    return true;
}

bool mqas::core::StreamBase::shutdown(StreamAspect how) {
    if (!_stream || is_closed_) return false;
    if(lsquic_stream_shutdown(_stream,static_cast<int>(how)) == -1) {
        LOG(ERROR) << "Stream "<< _stream <<" shutdown " << static_cast<int>(how) << " get error " << errno;
        return false;
    }
    return true;
}

void mqas::core::IStream::clear_read_buf() {
    read_buf_.clear();
    buf_read_pos = 0;
}

size_t mqas::core::IStream::on_read(const std::span<const uint8_t>& current) {return 0;}

bool mqas::core::IStream::has_unread_data() const {
    return !read_buf_.empty() && buf_read_pos < read_buf_.size();
}

std::span<const uint8_t> mqas::core::IStream::read(size_t sz) {
    size_t rsz = sz > unread_size() ? unread_size() : sz;
    if(rsz == 0) return {};
    return read_uncheck(rsz);
}

size_t mqas::core::IStream::unread_size() const {
    return read_buf_.size() - buf_read_pos;
}

std::span<const uint8_t> mqas::core::IStream::read_all() {
    size_t rsz = unread_size();
    if(rsz == 0) return {};
    return read_uncheck(rsz);
}

std::span<const uint8_t> mqas::core::IStream::read_uncheck(size_t sz) {
    std::span<const uint8_t> span(&read_buf_[buf_read_pos],sz);
    buf_read_pos += sz;
    return span;
}

void mqas::core::IStream::move_read_pos_uncheck(size_t sz) {
    buf_read_pos += sz;
    if(buf_read_pos == read_buf_.size())
    {
        buf_read_pos = 0;
        read_buf_.clear();
    }
}

void *mqas::core::StreamBase::get_cxt() const {
    return cxt_;
}

::lsquic_stream* mqas::core::StreamBase::get_origin() const
{
    return _stream;
}

void mqas::core::StreamBase::set_cxt(void *c) {
    cxt_ = c;
}

std::span<const uint8_t> mqas::core::IStream::read_all_not_move() const {
    size_t rsz = unread_size();
    if(rsz == 0) return {};
    std::span<const uint8_t> span(&read_buf_[buf_read_pos],rsz);
    return span;
}

bool mqas::core::StreamBase::flush() const {
    if (!_stream || is_closed_) return false;
    if(lsquic_stream_flush(_stream) == -1) {
        LOG(ERROR) << "Stream "<< _stream <<" flush get error " << errno;
        return false;
    }
    return true;
}
