#pragma once

#include <mqas/comm/binary.hpp>
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <array>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace mqas::tools::relay {
struct Ticket {
    std::string negotiation;
    uint32_t holder;
    uint32_t peer;
    uint64_t expires;
};

inline constexpr size_t ticket_payload_size = 33;
inline constexpr size_t ticket_mac_size = 32;

inline bool valid_hex_key(std::string_view key) {
    return key.size() == 64 && key.find_first_not_of("0123456789abcdefABCDEF") == key.npos;
}

inline std::optional<std::array<unsigned char, ticket_mac_size>> ticket_mac(
    std::string_view key, std::string_view instance, std::string_view payload) {
    if (!valid_hex_key(key) || instance.empty()) return {};
    std::string input(instance);
    input.push_back(0);
    input.append(payload);
    std::array<unsigned char, ticket_mac_size> mac{};
    unsigned length = 0;
    if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
              reinterpret_cast<const unsigned char*>(input.data()), input.size(),
              mac.data(), &length) || length != mac.size()) return {};
    return mac;
}

inline std::string sign_ticket(const Ticket& ticket, std::string_view key, std::string_view instance) {
    if (ticket.negotiation.size() != 16) return {};
    std::string payload(1, '\1');
    payload.append(ticket.negotiation);
    payload.resize(ticket_payload_size);
    std::span<uint8_t> bytes(reinterpret_cast<uint8_t*>(payload.data()), payload.size());
    comm::to_big_endian(ticket.holder, bytes, 17);
    comm::to_big_endian(ticket.peer, bytes, 21);
    comm::to_big_endian(ticket.expires, bytes, 25);
    const auto mac = ticket_mac(key, instance, payload);
    if (!mac) return {};
    payload.append(reinterpret_cast<const char*>(mac->data()), mac->size());
    return payload;
}

inline std::optional<Ticket> verify_ticket(std::string_view wire, std::string_view key, std::string_view instance) {
    if (wire.size() != ticket_payload_size + ticket_mac_size || wire[0] != 1) return {};
    const auto mac = ticket_mac(key, instance, wire.substr(0, ticket_payload_size));
    if (!mac || CRYPTO_memcmp(mac->data(), wire.data() + ticket_payload_size, mac->size())) return {};
    std::array<uint8_t, ticket_payload_size> payload{};
    std::memcpy(payload.data(), wire.data(), payload.size());
    std::span<uint8_t> bytes(payload);
    Ticket ticket{std::string(wire.substr(1, 16)), comm::from_big_endian<uint32_t>(bytes, 17),
                  comm::from_big_endian<uint32_t>(bytes, 21), comm::from_big_endian<uint64_t>(bytes, 25)};
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (now < 0 || ticket.expires <= static_cast<uint64_t>(now) || !ticket.holder ||
        !ticket.peer || ticket.holder == ticket.peer) return {};
    return ticket;
}
}
