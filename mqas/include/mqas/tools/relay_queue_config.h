#pragma once

#include <cstddef>
#include <cstdint>
#include <toml.hpp>

namespace mqas::tools::relay
{
    inline constexpr std::size_t default_datagram_queue_limit = 64;

    inline std::size_t read_datagram_queue_limit(const toml::value& config)
    {
        const auto limit = toml::find_or<std::int64_t>(
            config, "relay", "datagram_queue_limit", default_datagram_queue_limit);
        return limit >= 1 && limit <= 65536
            ? static_cast<std::size_t>(limit) : default_datagram_queue_limit;
    }
}
