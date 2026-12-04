#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <lsquic.h>

namespace mqas::core {

enum class StreamAspect : unsigned char;
struct connect_cxt;
class IConnect;

// The common stream contract is checked at compile time. The concrete type
// controls storage, transport ownership and dispatch.
template<typename Stream>
concept StreamInterface = requires(Stream& stream, const Stream& view,
    ::lsquic_stream_t* transport, connect_cxt* context,
    std::weak_ptr<IConnect> connection, StreamAspect aspect, void* user,
    const std::span<uint8_t>& output, const std::span<const uint8_t>& input,
    size_t size, bool enabled) {
    { stream.on_init(transport, context, connection) } -> std::same_as<void>;
    { stream.on_close() } -> std::same_as<void>;
    { stream.on_reset(aspect) } -> std::same_as<void>;
    { view.get_origin() } -> std::same_as<::lsquic_stream_t*>;
    { view.get_cxt() } -> std::same_as<void*>;
    { stream.set_cxt(user) } -> std::same_as<void>;

    { stream.do_read() } -> std::same_as<size_t>;
    { stream.on_read(input) } -> std::same_as<size_t>;
    { view.want_read(enabled) } -> std::same_as<bool>;
    { view.has_unread_data() } -> std::same_as<bool>;
    { view.unread_size() } -> std::same_as<size_t>;
    { view.read_all_not_move() } -> std::same_as<std::span<const uint8_t>>;
    { stream.read(size) } -> std::same_as<std::span<const uint8_t>>;
    { stream.read_all() } -> std::same_as<std::span<const uint8_t>>;
    { stream.clear_read_buf() } -> std::same_as<void>;

    { stream.do_write() } -> std::same_as<void>;
    { stream.write(output) } -> std::same_as<bool>;
    { stream.write_buf(output) } -> std::same_as<void>;
    { stream.write_lazy(output) } -> std::same_as<bool>;
    { stream.want_write_lazy(enabled) } -> std::same_as<void>;
    { view.want_write(enabled) } -> std::same_as<bool>;
    { view.pending_write_size() } -> std::same_as<size_t>;
    { view.flush() } -> std::same_as<bool>;
    { stream.shutdown(aspect) } -> std::same_as<bool>;
    { stream.close() } -> std::same_as<bool>;
};

} // namespace mqas::core
