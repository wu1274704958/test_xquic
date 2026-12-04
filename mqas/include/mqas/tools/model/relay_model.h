#pragma once
#include <uv.h>
#include <memory>
#include <mqas/tools/stream/relay_stream.h>
#include <mqas/core/def.h>
#include <array>
#include <unordered_map>
#include <mqas/tools/unique_id_generator.h>
#include <mqas/io/ip.h>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_hash.hpp>
#include <boost/functional/hash.hpp>
#include <mqas/comm/uuid.h>

namespace mqas::tools::relay{

struct peer_data{
    io::SocketAddress addr;
    uint32_t holder = 0;
    uint32_t peer = 0;
    uint64_t expires = 0;
    boost::uuids::uuid token;
    std::weak_ptr<core::IStreamVariant> stream;
};

struct relay_pair{
    uint32_t id;
    std::array<peer_data,2> peers;
};

enum class RelayState : uint8_t {
    invaild = 0, 
    waiting = 1,
    relaying = 2,
    mismatching = 3,
};

class relay_model{
    public:
    std::pair<RelayState,uint32_t> try_connect(const ::sockaddr& addr,const boost::uuids::uuid& token,std::weak_ptr<core::IStreamVariant> stream,
        uint32_t holder = 0, uint32_t peer = 0, uint64_t expires = 0,
        size_t max_waiting = 1024, size_t max_active = 1024, std::shared_ptr<core::IConnect> connection = {});
    std::weak_ptr<relay_pair> get_relay_pair(uint32_t id) const;
    bool remove_relay(uint32_t);
    bool remove_waiting(const std::weak_ptr<core::IStreamVariant>& stream, const boost::uuids::uuid& token);
    template<typename T>
    std::shared_ptr<T> find_other_peer_stream(uint32_t id,std::shared_ptr<core::IStreamVariant> self) const
    {
        if(_relay_map.contains(id))
        {
            auto pair = _relay_map.at(id);
            for(auto& it : pair->peers)
            {
                auto ptr = it.stream.lock();
                if(ptr && ptr != self)
                    return std::dynamic_pointer_cast<T>(ptr);
            }
        }
        return nullptr;
    }
    protected:
    std::unordered_map<boost::uuids::uuid, peer_data, boost::hash<boost::uuids::uuid>> _waiting_map;
    std::unordered_map<boost::uuids::uuid, uint64_t, boost::hash<boost::uuids::uuid>> _used_tickets;
    std::unordered_map<const core::IConnect*, std::weak_ptr<core::IConnect>> _admitted_connections;
    std::unordered_map<uint32_t,std::shared_ptr<relay_pair>> _relay_map;
    unique_id_generator<uint32_t> _id_generator;
};

}
