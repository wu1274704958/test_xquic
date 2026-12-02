#pragma once

#include <mqas/io/udp.h>

namespace mqas::core{

template<typename T>
concept IsVaildSocket = requires(T& socket, const std::vector<std::span<uint8_t>>& buffers,
    const sockaddr& destination) {
    socket.recv_start();
    requires std::is_same_v<
        sigc::signal<void(io::UdpSocket*, const std::optional<std::span<uint8_t>>&, ssize_t, const sockaddr*, unsigned)>,
        std::remove_cv_t<decltype(T::on_recv_signal)>>;
    requires std::is_same_v<decltype(socket.try_send(buffers, destination)), int>;
} && (requires(T& socket, sockaddr_storage& address) { socket.get_sock_addr(address); } ||
      requires(T& socket, sockaddr& address) { socket.get_sock_addr(address); });

}
