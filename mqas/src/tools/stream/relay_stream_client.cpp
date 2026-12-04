#include <mqas/tools/stream/relay_stream_client.h>
#include <mqas/io/ip.h>
#include <mqas/comm/uuid.h>

namespace mqas::tools { 
    core::StreamVariantErrcode RelayStreamClient::on_local_change_msg_s(const std::shared_ptr<proto::relay::ReqRelay>& req,
        std::vector<uint8_t> &ret_buf)
    {
        if (!req) return core::StreamVariantErrcode::failed;
        _signed_ticket = !req->ticket().empty();
        if (!_signed_ticket && !comm::uuid::to_uuid(req->token().data()))
            return core::StreamVariantErrcode::failed;
        return core::StreamVariantErrcode::not_support;
    }

    void RelayStreamClient::on_peer_change_ack_msg_s(mqas::core::StreamVariantErrcode code,
        const std::shared_ptr<proto::relay::RespondRelay>& msg)
    {
        if (code != core::StreamVariantErrcode::ok || !msg ||
            msg->code() != proto::relay::RespondRelay_Code_success) {
            on_connect_result.emit(code, msg ? std::optional{msg->code()} : std::nullopt);
            return;
        }
        const auto conn = connect.lock();
        const auto& peer = msg->peer_addr();
        const auto& self = msg->self_addr();
        if (!conn || !msg->id() || !peer.port() || peer.port() > UINT16_MAX ||
            !self.port() || self.port() > UINT16_MAX ||
            !io::Ip::str2addr(peer.ip().c_str(), peer.port(), _peer_addr.storage) ||
            !io::Ip::str2addr(self.ip().c_str(), self.port(), _bind_addr.storage)) {
            on_connect_result.emit(core::StreamVariantErrcode::failed, std::nullopt);
            return;
        }
        const auto engine = connect_cxt_->engine_cxt_->engine.lock();
        const auto config = connect_cxt_->config ? connect_cxt_->config : engine ? engine->get_config() : nullptr;
        if (config) _datagram_queue_limit = relay::read_datagram_queue_limit(*config);
        _id = msg->id();
        if (_signed_ticket && !conn->set_min_datagram_size(1200)) {
            on_connect_result.emit(core::StreamVariantErrcode::failed, std::nullopt);
            return;
        }
        if (!_signed_ticket)
            if (auto min_size = try_load_datagram_min_size()) conn->set_min_datagram_size(*min_size);
        _on_recv_datagram_conn = conn->on_recv_datagram_signal.connect(sigc::mem_fun(*this, &RelayStreamClient::on_recv_datagram));
        _on_datagram_writable_conn = conn->on_datagram_writable.connect([weak = weak_from_this()] {
            const auto self = std::static_pointer_cast<RelayStreamClient>(weak.lock());
            if (self && self->_ready && !self->_closed) self->on_writable.emit();
        });
        if (_signed_ticket) {
            _probe_timer = connect_cxt_->engine_cxt_->io_cxt.make_shared<io::Timer>();
            _probe_timer->start(std::bind_front(&RelayStreamClient::send_probe, this), 0, 250);
        } else send_ready();
        on_connect_result.emit(code, msg->code());
    }

    void RelayStreamClient::send_probe(io::Timer*)
    {
        std::array<uint8_t, 1200> probe{};
        if (auto conn = connect.lock(); conn && conn->write_datagram(probe, _datagram_queue_limit))
            (void)conn->flush_datagram();
    }

    void RelayStreamClient::send_ready()
    {
        if (std::exchange(_sent_ready, true)) return;
        proto::relay::ReqReady ready;
        if (!send<relay::ReqReadyPair>(ready)) close();
    }

    void RelayStreamClient::on_peer_change_ack_msg(core::StreamVariantErrcode code, size_t,const std::shared_ptr<google::protobuf::Message>&)
    {
        on_connect_result.emit(code, std::nullopt);
    }

    void RelayStreamClient::bind(const sockaddr& addr, unsigned int flags)
    {
        _bind_addr = io::SocketAddress(addr);
    }

    void RelayStreamClient::get_sock_addr(sockaddr& addr) const { addr = _bind_addr.native(); }
    void RelayStreamClient::get_peer_addr(sockaddr& addr) const { addr = _peer_addr.native(); }
    void RelayStreamClient::get_sock_addr(sockaddr_storage& addr) const { addr = _bind_addr.storage; }
    void RelayStreamClient::get_peer_addr(sockaddr_storage& addr) const { addr = _peer_addr.storage; }

    int RelayStreamClient::try_send(const std::vector<std::span<uint8_t>>& parts, const sockaddr& addr)
    {
        if (parts.size() == 1) return try_send(parts.front(), addr);
        const size_t limit = _signed_ticket ? 1200 : INT16_MAX;
        size_t size = 0;
        for (auto part : parts) {
            if (part.size() > limit - size) return 0;
            size += part.size();
        }
        _buffer.resize(size);
        auto output = _buffer.begin();
        for (auto part : parts) output = std::copy(part.begin(), part.end(), output);
        return try_send(std::span<uint8_t>(_buffer), addr);
    }

    int RelayStreamClient::try_send(const std::span<uint8_t>& data, const sockaddr& addr)
    {
        if (data.size() > (_signed_ticket ? 1200 : INT16_MAX)) return 0;
        if (!_ready || _closed || data.empty() ||
            (_signed_ticket && !io::Ip::compare_ip(_peer_addr, addr))) return 0;
        auto conn = connect.lock();
        if (!conn || !conn->write_datagram(data, _datagram_queue_limit) || !conn->flush_datagram()) return 0;
        return static_cast<int>(data.size());
    }

    void RelayStreamClient::recv_start()
    {
        _receiving = true;
        drain_receive();
    }

    void RelayStreamClient::on_close()
    {
        if (std::exchange(_closed, true)) return;
        _id = 0;
        _ready = false;
        _on_recv_datagram_conn.disconnect();
        _on_datagram_writable_conn.disconnect();
        if (_probe_timer) _probe_timer->stop();
        _recv_buffer = {};
        on_disconnected.emit();
        StreamBase::on_close();
    }

    void RelayStreamClient::on_recv_datagram(const uint8_t* buf, size_t size)
    {
        if (_closed || !size || size > (_signed_ticket ? 1200 : INT16_MAX)) return;
        std::span<uint8_t> packet(const_cast<uint8_t*>(buf), size);
        if (_signed_ticket && size == 1200 && std::all_of(packet.begin(), packet.end(), [](auto b) { return b == 0; })) {
            if (_probe_timer) _probe_timer->stop();
            send_ready();
            return;
        }
        if (!_receiving || on_recv_signal.empty()) {
            if (_recv_buffer.count() < 32) _recv_buffer.push(packet);
            return;
        }
        drain_receive();
        if (!_closed) emit_msg(packet);
    }

    void RelayStreamClient::drain_receive()
    {
        while (!_closed && !on_recv_signal.empty()) {
            const auto packet = _recv_buffer.pop();
            if (!packet) break;
            emit_msg(*packet);
        }
    }

    void RelayStreamClient::emit_msg(const std::span<uint8_t>& buf) const
    {
        #if !NDEBUG
        LOG(INFO) << "relay on receive " << buf.size() << " bytes " << io::Ip::addr2str(_peer_addr) << ":" <<  io::Ip::addr_get_port(_peer_addr);
        #endif
        on_recv_signal.emit(nullptr,buf,buf.size(),&_peer_addr.native(),0);
    }

    std::optional<uint16_t> RelayStreamClient::try_load_datagram_min_size() const
    {
        auto e = connect_cxt_->engine_cxt_->engine.lock();
        const auto config = connect_cxt_->config ? connect_cxt_->config : e->get_config();
        auto size = toml::find_or<int>(*config,"relay","datagram_min_size",-1);
        if (size < 0 || size > UINT16_MAX)
            return {};
        else
            return { (uint16_t)size };
    }

    void RelayStreamClient::on_read_msg_s(const std::shared_ptr<proto::relay::RespondReady>& m)
    {
        if (_closed || !_id || !_sent_ready || std::exchange(_ready, true)) return;
        const sockaddr* local = nullptr;
        const sockaddr* peer = nullptr;
        const auto connection = connect.lock();
        const bool known = connection && connection->get_sockaddr(&local, &peer) && peer;
        LOG(INFO) << "p2p_relay_ready family="
                  << (!known ? "unknown" : peer->sa_family == AF_INET6 ? "ipv6" : "ipv4");
        if (!_signed_ticket) recv_start();
        on_ready.emit();
    }
}