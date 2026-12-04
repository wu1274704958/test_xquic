//
// Created by Administrator on 2023/3/1.
//
#include <mqas/core/stream.h>
#include <mqas/comm/binary.hpp>
#include "mqas/core/def.h"


std::optional<std::vector<uint8_t>> mqas::core::stream_variant_msg::generate() const {
    if(extra_params.size() > EXTRA_PARAMS_MAX_SIZE) return {};
    proto::simple_pkg<uint32_t> pkg;
    std::vector<uint8_t> params;
    std::array<uint8_t,sizeof(param1)> p1{};
    comm::to_big_endian(param1,p1);
    std::array<uint8_t,sizeof(param2)> p2{};
    comm::to_big_endian(param2,p2);
    params.insert(params.end(),static_cast<uint8_t>(cmd));//1
    params.insert(params.end(),p1.begin(),p1.end());//4
    params.insert(params.end(),p2.begin(),p2.end());//2
    params.push_back(param3);                       //1
    params.push_back(static_cast<uint8_t>(errcode));//1
    if(!extra_params.empty()) {
        comm::to_big_endian((uint32_t)extra_params.size(),p1);
        params.insert(params.end(), p1.begin(), p1.end());//4
        params.insert(params.end(), extra_params.begin(), extra_params.end());//N
    }
    pkg.body = {params};
    return pkg.generate();
}

std::tuple<std::optional<mqas::core::stream_variant_msg>,size_t> mqas::core::stream_variant_msg::parse_command(const std::span<const uint8_t> &buffer) {
    auto [pkg,use_len] = proto::simple_pkg<uint32_t>::parse_command(buffer);
    if(!pkg) return {std::nullopt,0};
    std::span<uint8_t>& parameters = pkg->body;
    stream_variant_msg msg{};
    auto size = parameters.size();
    constexpr auto min_size = 9 + sizeof(uint32_t);
    if(size < 9) return {std::nullopt,0};
    else if(size > min_size){
        auto extra_size = comm::from_big_endian<uint32_t>(std::span(&parameters[9],sizeof(uint32_t))) ;
#if !NDEBUG
        assert(extra_size + min_size == parameters.size());
#endif
        if(extra_size + min_size != parameters.size())
            return {std::nullopt,0};
        msg.extra_params = std::span<uint8_t >(&parameters[min_size],extra_size);
    }
    msg.cmd = static_cast<stream_variant_cmd>(parameters[0]);
    msg.param1 = comm::from_big_endian<uint32_t>(std::span(&parameters[1],sizeof(uint32_t)));
    msg.param2 = comm::from_big_endian<uint16_t>(std::span(&parameters[5],sizeof(uint16_t)));
    msg.param3 = parameters[7];
    msg.errcode = static_cast<StreamVariantErrcode>(parameters[8]);
    return {msg,use_len};
}

std::shared_ptr<mqas::core::IStreamVariantMgr> mqas::core::IStreamVariant::current_outer() const
{
    auto outer = get_outer();
    if (!outer || !outer->is_current_stream(*this)) return {};
    return outer;
}

size_t mqas::core::IStreamVariant::do_read()
{
    if (auto outer = current_outer()) return outer->IStream::do_read();
    return 0;
}

void mqas::core::IStreamVariant::do_write()
{
    if (auto outer = current_outer()) outer->IStream::do_write();
}

bool mqas::core::IStreamVariant::write(const std::span<uint8_t>& data)
{
    if (auto outer = current_outer()) return outer->write(data);
    return false;
}

void mqas::core::IStreamVariant::write_buf(const std::span<uint8_t>& data)
{
    if (auto outer = current_outer()) outer->write_buf(data);
}

bool mqas::core::IStreamVariant::write_lazy(const std::span<uint8_t>& data)
{
    if (auto outer = current_outer()) return outer->write_lazy(data);
    return false;
}

void mqas::core::IStreamVariant::want_write_lazy(bool enabled)
{
    if (auto outer = current_outer()) outer->want_write_lazy(enabled);
}

size_t mqas::core::IStreamVariant::pending_write_size() const
{
    if (auto outer = current_outer()) return outer->pending_write_size();
    return 0;
}

bool mqas::core::IStreamVariant::want_read(bool enabled) const
{
    if (auto outer = current_outer()) return outer->want_read(enabled);
    return false;
}

bool mqas::core::IStreamVariant::want_write(bool enabled) const
{
    if (auto outer = current_outer()) return outer->want_write(enabled);
    return false;
}

bool mqas::core::IStreamVariant::flush() const
{
    if (auto outer = current_outer()) return outer->flush();
    return false;
}

bool mqas::core::IStreamVariant::shutdown(StreamAspect how)
{
    if (auto outer = current_outer()) return outer->shutdown(how);
    return false;
}

bool mqas::core::IStreamVariant::close()
{
    if (auto outer = current_outer()) return outer->close();
    return false;
}

bool mqas::core::IStreamVariant::has_unread_data() const
{
    return unread_size() != 0;
}

size_t mqas::core::IStreamVariant::unread_size() const
{
    if (auto outer = current_outer()) return outer->unread_size();
    return 0;
}

std::span<const uint8_t> mqas::core::IStreamVariant::read_all_not_move() const
{
    if (auto outer = current_outer()) return outer->read_all_not_move();
    return {};
}

std::span<const uint8_t> mqas::core::IStreamVariant::read(size_t size)
{
    if (auto outer = current_outer()) return outer->read(size);
    return {};
}

std::span<const uint8_t> mqas::core::IStreamVariant::read_all()
{
    if (auto outer = current_outer()) return outer->read_all();
    return {};
}

void mqas::core::IStreamVariant::clear_read_buf()
{
    if (auto outer = current_outer()) outer->clear_read_buf();
}

size_t mqas::core::IStreamVariant::on_read(const std::span<const uint8_t>&)
{
    return 0;
}

mqas::core::StreamVariantErrcode
mqas::core::IStreamVariant::on_change(const std::span<uint8_t>& params,
                                           std::vector<uint8_t>& ret_buf)
{
    return StreamVariantErrcode::ok;
}

mqas::core::StreamVariantErrcode 
mqas::core::IStreamVariant::on_local_change(const std::span<uint8_t>& params,
    std::vector<uint8_t>& ret_buf)
{
    return StreamVariantErrcode::not_support;
}

void mqas::core::IStreamVariant::on_peer_change_ack(mqas::core::StreamVariantErrcode code, const std::span<uint8_t> &params) {

}

bool mqas::core::IStreamVariant::isWaitingPeerChangeAck() const {
    return _is_waiting_peer_change_ack;
}

void mqas::core::IStreamVariant::setWaitingPeerChangeAck(bool isWaitPeerChangeRet) {
    _is_waiting_peer_change_ack = isWaitPeerChangeRet;
}

mqas::core::StreamVariantErrcode mqas::core::IStreamVariant::on_peer_quit(const std::span<uint8_t> &,std::vector<uint8_t>&) {
    return StreamVariantErrcode::ok;
}

bool mqas::core::IStreamVariant::req_quit(const std::span<uint8_t> &d,bool lazy) {
    stream_variant_msg msg{};
    msg.cmd = stream_variant_cmd::req_quit_hold_stream;
    msg.param1 = _stream_tag;
    msg.extra_params = d;
    auto data = msg.generate();
    if(!data)return false;
    bool ret = lazy ? write_lazy(*data) : write(*data);
    if (ret) { 
        setWaitingPeerChangeAck(true);
        on_req_quit();
    }
    return ret;
}

void mqas::core::IStreamVariant::on_peer_quit_ack(mqas::core::StreamVariantErrcode,const std::span<uint8_t> &) {}

size_t mqas::core::IStreamVariant::getStreamTag() const {
    return _stream_tag;
}

void mqas::core::IStreamVariant::setStreamTag(size_t streamTag) {
    _stream_tag = streamTag;
}


void mqas::core::IStreamVariant::on_req_quit()
{
    if (auto outer = current_outer()) outer->on_req_quit();
}
std::shared_ptr<mqas::core::IStreamVariantMgr> mqas::core::IStreamVariant::get_outer() const
{
    return _outer.lock();
}

void mqas::core::IStreamVariant::set_outer(std::weak_ptr<mqas::core::IStreamVariantMgr> outer)
{
    this->_outer = std::move(outer);
}

std::optional<std::vector<uint8_t>> mqas::core::MsgHeader::generate() const {
    PKG_T pkg;
    std::vector<uint8_t> body;
    std::array<uint8_t,sizeof (IT)> array{};
    mqas::comm::to_big_endian(msg_id,array);
    body.insert(body.end(),array.begin(),array.end());
    body.insert(body.end(),msg_body.begin(),msg_body.end());
    pkg.body = {body};
    return pkg.generate();
}

size_t mqas::core::MsgHeader::byte_size() const {
    return PKG_T::SIZE_WITHOUT_PARAMS + msg_body.size() + sizeof(IT);
}
