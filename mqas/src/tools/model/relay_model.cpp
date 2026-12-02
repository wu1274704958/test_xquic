#include <mqas/tools/model/relay_model.h>
#include <mqas/io/ip.h>
#include <chrono>

namespace mqas::tools::relay{

std::pair<RelayState, uint32_t> relay_model::try_connect(const sockaddr& addr,
    const boost::uuids::uuid& token, std::weak_ptr<core::IStreamVariant> stream,
    uint32_t holder, uint32_t peer, uint64_t expires, size_t max_waiting, size_t max_active,
    std::shared_ptr<core::IConnect> connection)
{
    if (connection) {
        std::erase_if(_admitted_connections, [](const auto& entry) { return entry.second.expired(); });
        if (_admitted_connections.contains(connection.get()) ||
            _admitted_connections.size() >= max_waiting + 2 * max_active) return {RelayState::invaild, 0};
    }
    const auto incoming = stream.lock();
    if (!incoming) return {RelayState::invaild, 0};
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (now < 0) return {RelayState::invaild, 0};
    const auto timestamp = static_cast<uint64_t>(now);
    if (expires) {
        std::erase_if(_used_tickets, [timestamp](const auto& entry) { return entry.second <= timestamp; });
        if (expires <= timestamp || _used_tickets.contains(token)) return {RelayState::mismatching, 0};
    }
    auto waiting = _waiting_map.find(token);
    if (waiting != _waiting_map.end() && (waiting->second.stream.expired() ||
        (waiting->second.expires && waiting->second.expires <= timestamp))) {
        _waiting_map.erase(waiting);
        waiting = _waiting_map.end();
    }
    peer_data current{io::SocketAddress(addr), holder, peer, expires, token, stream};
    if (waiting == _waiting_map.end()) {
        if ((expires && _used_tickets.size() + _waiting_map.size() >= 4 * max_active) ||
            _waiting_map.size() >= max_waiting) return {RelayState::invaild, 0};
        _waiting_map.emplace(token, std::move(current));
        if (connection) _admitted_connections.emplace(connection.get(), connection);
        return {RelayState::waiting, 0};
    }
    const auto& first = waiting->second;
    if (first.stream.lock() == incoming || first.holder != peer || first.peer != holder ||
        first.expires != expires) return {RelayState::mismatching, 0};
    if (_relay_map.size() >= max_active || (expires && _used_tickets.size() >= 4 * max_active))
        return {RelayState::invaild, 0};
    const auto id = _id_generator.next();
    if (!id) return {RelayState::invaild, 0};
    _relay_map.emplace(id, std::make_shared<relay_pair>(relay_pair{id, {first, std::move(current)}}));
    _waiting_map.erase(waiting);
    if (expires) _used_tickets.emplace(token, expires);
    if (connection) _admitted_connections.emplace(connection.get(), connection);
    return {RelayState::relaying, id};
}

std::weak_ptr<relay_pair> relay_model::get_relay_pair(uint32_t id) const
{
    if(_relay_map.contains(id))
        return _relay_map.at(id);
    return {};
}

bool relay_model::remove_relay(uint32_t id)
{
    if(_relay_map.contains(id))
    {
        _relay_map.erase(id);
        _id_generator.remove(id);
        return true;
    }
    return false;
}

bool relay_model::remove_waiting(const std::weak_ptr<core::IStreamVariant>& stream, const boost::uuids::uuid& token)
{
    const auto it = _waiting_map.find(token);
    if (it == _waiting_map.end() || it->second.stream.owner_before(stream) ||
        stream.owner_before(it->second.stream)) return false;
    if (it->second.expires) _used_tickets.emplace(token, it->second.expires);
    _waiting_map.erase(it);
    return true;
}
}
