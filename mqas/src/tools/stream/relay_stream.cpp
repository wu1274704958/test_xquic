#include <mqas/tools/stream/relay_stream.h>
#include <mqas/comm/locator.h>
#include <mqas/tools/model/relay_model.h>
#include <mqas/io/ip.h>
#include <mqas/comm/uuid.h>
#include "../model/relay_ticket.hpp"

namespace mqas::tools{
    core::StreamVariantErrcode RelayStream::on_change_msg_s(const std::shared_ptr<proto::relay::ReqRelay>& req,
        std::vector<uint8_t> &ret_buf)
    {
        const auto reject = [&ret_buf] {
            proto::relay::RespondRelay response;
            response.set_code(proto::relay::RespondRelay_Code_bad_arguments);
            core::ProtoBufMsg::write_msg<relay::RespondRelayPair>(ret_buf, response);
            return core::StreamVariantErrcode::failed;
        };
        auto model = comm::locator::inst()->get<relay::relay_model>();
        auto conn = connect.lock();
        if (!model || !conn || !req || _joined || _closed)
            return reject();
        const auto engine = connect_cxt_->engine_cxt_->engine.lock();
        const auto config = connect_cxt_->config ? connect_cxt_->config : engine ? engine->get_config() : nullptr;
        if (!config) return reject();
        _datagram_queue_limit = relay::read_datagram_queue_limit(*config);
        const auto key = toml::find_or<std::string>(*config, "relay", "ticket_key", "");
        const auto instance = toml::find_or<std::string>(*config, "relay", "instance", "");
        const auto ticket = relay::verify_ticket(req->ticket(), key, instance);
        const auto token = ticket ? comm::uuid::to_uuid(ticket->negotiation) :
            key.empty() && req->ticket().empty() ? comm::uuid::to_uuid(req->token().data()) : std::nullopt;
        if (!token || (ticket && !conn->set_min_datagram_size(1200))) return reject();
        const sockaddr *local = nullptr, *peer = nullptr;
        if (!conn->get_sockaddr(&local, &peer) || !peer) return reject();
        _addr = io::SocketAddress(*peer);
        _token = *token;
        _joined = true;
        if (ticket) {
            _virtual_peer_port = ticket->holder < ticket->peer ? 2 : 1;
            _virtual_self_port = 3 - _virtual_peer_port;
        }
        auto data = model.value();
        proto::relay::RespondRelay respond;
        auto [state, id] = data.get().try_connect(_addr, *token, this->weak_from_this(),
            ticket ? ticket->holder : 0, ticket ? ticket->peer : 0, ticket ? ticket->expires : 0,
            std::clamp(toml::find_or<int>(*config, "relay", "max_waiting", 1024), 1, 65536),
            std::clamp(toml::find_or<int>(*config, "relay", "max_active", 1024), 1, 65536), conn);

        switch (state)
        {
        case relay::RelayState::invaild:
        case relay::RelayState::mismatching:
            return reject();
        case relay::RelayState::relaying:
            _id = id;
            {
                auto ptr = data.get().find_other_peer_stream<RelayStream>(id,this->shared_from_this());
                if(ptr == nullptr)
                    return reject();
                _other_peer = ptr;
                ptr->send_respond(id,proto::relay::RespondRelay_Code::RespondRelay_Code_success,true,
                    std::dynamic_pointer_cast<RelayStream>(this->shared_from_this()));
                reg_on_recv_datagram();
            }
            launch_timeout_timer();
            respond.set_id(_id);
            respond.set_code(proto::relay::RespondRelay_Code::RespondRelay_Code_success);
            set_peer_addr(respond.mutable_peer_addr());
            set_self_addr(respond.mutable_self_addr());
            core::ProtoBufMsg::write_msg<tools::relay::RespondRelayPair>(ret_buf,respond);
            return core::StreamVariantErrcode::ok;
        case relay::RelayState::waiting:
            respond.set_code(proto::relay::RespondRelay_Code::RespondRelay_Code_waiting_peer);
            core::ProtoBufMsg::write_msg<tools::relay::RespondRelayPair>(ret_buf,respond);
            launch_timeout_timer();
            return core::StreamVariantErrcode::skip_and_manual;
        }
        return reject();
    }

    void RelayStream::set_peer_addr(mqas::tools::proto::common::Address* addr)
    {
        auto peer = _other_peer.lock();
        if (!peer) return;
        if (_virtual_peer_port) {
            addr->set_ip("127.0.0.1");
            addr->set_port(_virtual_peer_port);
            return;
        }
        addr->set_ip(io::Ip::addr2str(peer->_addr));
        addr->set_port(io::Ip::addr_get_port(peer->_addr));
    }

    void RelayStream::set_self_addr(mqas::tools::proto::common::Address* addr)
    {
        if (_virtual_self_port) {
            addr->set_ip("127.0.0.1");
            addr->set_port(_virtual_self_port);
            return;
        }
        addr->set_ip(io::Ip::addr2str(_addr));
        addr->set_port(io::Ip::addr_get_port(_addr));
    }

    void RelayStream::send_respond(uint32_t id,proto::relay::RespondRelay_Code code,bool lazy,std::weak_ptr<RelayStream> other_peer)
    {
        proto::relay::RespondRelay respond;
        if(code == proto::relay::RespondRelay_Code::RespondRelay_Code_success)
        {
            _id = id;
            _other_peer = other_peer;
            if (!_timeout_timer) launch_timeout_timer();
            reg_on_recv_datagram();
            set_peer_addr(respond.mutable_peer_addr());
            set_self_addr(respond.mutable_self_addr());
        }
        respond.set_id(_id);
        respond.set_code(code);

        send_sv_msg<tools::relay::RespondRelayPair,core::stream_variant_cmd::req_use_stream_tag>(respond,_stream_tag,
            0,1, code == proto::relay::RespondRelay_Code::RespondRelay_Code_success ? core::StreamVariantErrcode::ok : core::StreamVariantErrcode::failed,lazy);
    }

    void RelayStream::on_read_msg_s(const std::shared_ptr<proto::relay::ReqReady>& m)
    {
        auto model = comm::locator::inst()->get<relay::relay_model>();
        if (_ready || !model || !_id || (_virtual_self_port && !_probe_received))
            return;
            
        _ready = true;
        auto ptr = _other_peer.lock();
        if(ptr && ptr->_ready)
        {
            stop_timeout_timer();
            ptr->stop_timeout_timer();
            proto::relay::RespondReady msg;
            ptr->send_lazy<tools::relay::RespondReadyPair>(msg);
            send<tools::relay::RespondReadyPair>(msg);
            LOG(DEBUG) << "relay server send ready respond";
        }
    }

    void RelayStream::launch_timeout_timer()
    {
        if(_timeout_timer)
            return;
        _timeout_timer = connect_cxt_->engine_cxt_->io_cxt.make_shared<io::Timer>();
        _timeout_timer->start(std::bind(&RelayStream::on_timeout,this,std::placeholders::_1),1000 * 30,0);
    }
    void RelayStream::stop_timeout_timer()
    {
        if(!_timeout_timer)
            return;
        _timeout_timer->stop();
        _timeout_timer.reset();
    }
    void RelayStream::on_timeout(io::Timer* t)
    {
        auto model = comm::locator::inst()->get<relay::relay_model>();
        if(model)
        {
            model.value().get().remove_waiting(weak_from_this(), _token);
        }
        close();
    }

    void RelayStream::on_close() 
    {
        if (std::exchange(_closed, true)) return;
        stop_timeout_timer();
        auto model = comm::locator::inst()->get<relay::relay_model>();
        if(model && _joined)
        {
            if(_id > 0)
                model->get().remove_relay(_id);
            else
                model->get().remove_waiting(weak_from_this(), _token);
        }
        auto ptr = _other_peer.lock();
        if(ptr)
            ptr->close();
        if(_on_recv_datagram_conn)
            _on_recv_datagram_conn.disconnect();
        StreamBase::on_close();
    }

    void RelayStream::reg_on_recv_datagram()
    {
        if(_on_recv_datagram_conn)
            return;
        auto conn = connect.lock();
        if (!conn) return;
        _on_recv_datagram_conn = conn->on_recv_datagram_signal.connect(sigc::mem_fun(*this,&RelayStream::on_recv_datagram));
        auto min_size = try_load_datagram_min_size();
        if (!_virtual_self_port && min_size) conn->set_min_datagram_size(*min_size);
    }

    void RelayStream::on_recv_datagram(const uint8_t* buf,size_t size)
    {
        if (_closed || !size || size > (_virtual_self_port ? 1200 : INT16_MAX)) return;
        std::span<uint8_t> packet(const_cast<uint8_t*>(buf), size);
        if (_virtual_self_port && size == 1200 && std::all_of(packet.begin(), packet.end(), [](auto b) { return b == 0; })) {
            _probe_received = true;
            if (auto conn = connect.lock(); conn && conn->write_datagram(packet, _datagram_queue_limit))
                (void)conn->flush_datagram();
            return;
        }
        const auto peer = _other_peer.lock();
        if (!_ready || !peer || !peer->_ready) return;
        const auto conn = peer->connect.lock();
        if (!conn) { close(); return; }
        if (conn->write_datagram(packet, peer->_datagram_queue_limit)) (void)conn->flush_datagram();
    }

    std::optional<uint16_t> RelayStream::try_load_datagram_min_size() const
    {
        auto e = connect_cxt_->engine_cxt_->engine.lock();
        const auto config = connect_cxt_->config ? connect_cxt_->config : e->get_config();
        auto size = toml::find_or<int>(*config,"relay","datagram_min_size",-1);
        if (size < 0 || size > UINT16_MAX)
            return {};
        else
            return { (uint16_t)size };
    }
}