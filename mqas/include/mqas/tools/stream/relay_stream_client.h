#pragma once

#include <mqas/macro.h>
#include <mqas/tools/relay_queue_config.h>
#include <mqas/tools/stream/MsgDef.h>
#include <mqas/core/pb_stream.h>
#include <sigc++/sigc++.h>
#include <mqas/tools/datagram_buffer.h>
#include <mqas/io/timer.h>

namespace mqas::tools{

class MQAS_EXTERN RelayStreamClient : public core::ProtoBufStream<RelayStreamClient,
relay::ReqRelayPair,relay::RespondRelayPair,
relay::ReqReadyPair,relay::RespondReadyPair> 
{
public://udp same
RelayStreamClient(){}
void bind(const sockaddr& addr,unsigned int flags);
void get_sock_addr(sockaddr& addr) const;
void get_peer_addr(sockaddr& name) const;
void get_sock_addr(sockaddr_storage& addr) const;
void get_peer_addr(sockaddr_storage& addr) const;
int try_send(const std::vector<std::span<uint8_t>>& d, const sockaddr& addr);
int try_send(const std::span<uint8_t>& d, const sockaddr& addr);
void recv_start();
void on_read_msg_s(const std::shared_ptr<proto::relay::RespondReady>& m);
public:
sigc::signal<void(io::UdpSocket*, const std::optional<std::span<uint8_t>>&, ssize_t nread, const sockaddr*, unsigned)> on_recv_signal;
sigc::signal<void(core::StreamVariantErrcode,std::optional<proto::relay::RespondRelay_Code>)> on_connect_result;
sigc::signal<void()> on_ready;
sigc::signal<void()> on_writable;
sigc::signal<void()> on_disconnected;
public:
core::StreamVariantErrcode on_local_change_msg_s(const std::shared_ptr<proto::relay::ReqRelay>& req,std::vector<uint8_t> &ret_buf);
void on_peer_change_ack_msg_s(mqas::core::StreamVariantErrcode code,const std::shared_ptr<proto::relay::RespondRelay>& msg);
void on_peer_change_ack_msg(core::StreamVariantErrcode code, size_t,const std::shared_ptr<google::protobuf::Message>&);
void on_close();
protected:
void on_recv_datagram(const uint8_t* buf,size_t size);
std::optional<uint16_t> try_load_datagram_min_size() const;
void drain_receive();
void send_probe(io::Timer*);
void send_ready();
inline void emit_msg(const std::span<uint8_t>&) const;

private:
    uint32_t _id = 0;
    size_t _datagram_queue_limit = relay::default_datagram_queue_limit;
    bool _ready = false;
    bool _receiving = false;
    bool _closed = false;
    bool _signed_ticket = false;
    bool _sent_ready = false;
    std::shared_ptr<io::Timer> _probe_timer;
    io::SocketAddress _peer_addr;
    io::SocketAddress _bind_addr;
    sigc::connection _on_recv_datagram_conn;
    sigc::connection _on_datagram_writable_conn;
    std::vector<uint8_t> _buffer;
    datagram_buffer _recv_buffer;
};

}