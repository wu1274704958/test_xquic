//
// Created by wws on 2023/2/28.
//
#ifndef MQAS_CONNECT_H
#define MQAS_CONNECT_H
#ifdef __clang__
#pragma clang diagnostic push
#pragma ide diagnostic ignored "HidingNonVirtualFunction"
#endif

#include <mqas/macro.h>
#include <mqas/core/engine.h>
#include <mqas/core/stream_interface.h>
#include <sigc++/sigc++.h>
#include <deque>
#include <algorithm>

namespace mqas::core{

    struct connect_cxt;
    class MQAS_EXTERN StreamBase {
    public:
        void on_init(::lsquic_stream_t*, connect_cxt*, std::weak_ptr<IConnect>);
        void on_close();
        void on_reset(StreamAspect how);
        bool want_read(bool) const;
        bool want_write(bool) const;
        bool flush() const;
        bool shutdown(StreamAspect how);
        bool close();
        [[nodiscard]] void* get_cxt() const;
        [[nodiscard]] ::lsquic_stream_t* get_origin() const;
        void set_cxt(void*);

    protected:
        ::lsquic_stream_t* _stream = nullptr;
        StreamAspect reset_val_ = StreamAspect::None;
        connect_cxt* connect_cxt_ = nullptr;
        void* cxt_ = nullptr;
        bool is_closed_ : 1 = false;
        bool want_read_on_init_ : 1 = true;
        std::weak_ptr<IConnect> connect;
    };

    class MQAS_EXTERN IStream : public StreamBase {
    public:
        void on_init(::lsquic_stream_t*, connect_cxt*, std::weak_ptr<IConnect>);
        void on_close();
        size_t do_read();
        void do_write();
        bool write(const std::span<uint8_t>&);
        void write_buf(const std::span<uint8_t>&);
        void want_write_lazy(bool);
        bool write_lazy(const std::span<uint8_t>&);
        [[nodiscard]] size_t pending_write_size() const;

        size_t on_read(const std::span<const uint8_t>& current);
        void clear_read_buf();
        [[nodiscard]] bool has_unread_data() const;
        std::span<const uint8_t> read(size_t sz);
        std::span<const uint8_t> read_all();
        [[nodiscard]] std::span<const uint8_t> read_all_not_move() const;
        [[nodiscard]] size_t unread_size() const;
        void move_read_pos_uncheck(size_t sz);

    private:
        std::span<const uint8_t> read_uncheck(size_t sz);
        static size_t reader_read(void*, void*, size_t);
        static size_t reader_size(void*);
        static size_t read_func(void*, const unsigned char*, size_t, int);

        std::vector<uint8_t> buf_;
        std::vector<uint8_t> read_buf_;
        size_t buf_write_pos = 0;
        size_t buf_read_pos = 0;
        ::lsquic_reader reader_{};
        void apply_want_write();
        bool deferred_want_write_ = false;
        io::detail::TickTask want_write_task_{
            io::detail::TickPriority::ApplyWantWrite, this,
            [](void* owner) { static_cast<IStream*>(owner)->apply_want_write(); }
        };
    };
    static_assert(StreamInterface<IStream>);

    struct connect_cxt{
        std::shared_ptr<engine_cxt> engine_cxt_;
        std::shared_ptr<const toml::value> config;
        std::function<bool(lsquic_stream_t*)> has_stream;
        std::function<bool(lsquic_stream_t*,const std::span<uint8_t>&)> write_stream;
        void* cxt;
        template<typename T>
        void set_cxt(const T* t){ cxt = static_cast<void*>(const_cast<T*>(t));}
        template<typename T>
        [[nodiscard]] T* get_cxt() { return static_cast<T*>(cxt); }
    };
    template<typename S>
    requires requires{
        requires std::is_default_constructible_v<S>;
        requires std::is_base_of_v<IStream, S> && StreamInterface<S>;
    }
    class Connect : public IConnect,public std::enable_shared_from_this<Connect<S>>{
    public:
        using StreamType = S;
        sigc::signal<void(std::shared_ptr<S>)> on_new_stream_signal;
        sigc::signal<void(std::shared_ptr<S>)> on_stream_close_signal;
        void init(::lsquic_conn_t* conn, std::shared_ptr<engine_cxt> cxt);
        void set_connection_config(std::shared_ptr<const toml::value> config) { _connect_cxt.config = std::move(config); }
        [[nodiscard]] const auto& get_connection_config() const { return _connect_cxt.config; }
        void on_close();
        void on_new_stream(::lsquic_stream_t* lsquic_stream);
        void on_stream_read(::lsquic_stream_t* lsquic_stream);
        void on_stream_write(::lsquic_stream_t* lsquic_stream);
        void on_stream_close(::lsquic_stream_t* lsquic_stream);
        void on_stream_reset(lsquic_stream_t* s, int how);
        bool has_stream(lsquic_stream_t*) const;
        bool write_stream(::lsquic_stream_t*,const std::span<uint8_t>&);
        // Requests are completed in submission order for locally initiated
        // bidirectional streams. The callback may run before this method returns.
        // cancel_pending_streams removes the newest pending requests first;
        // cancelled requests complete once with a null stream.
        // Creation and cancellation must run on the connection's I/O thread.
        using StreamRequestId = uint64_t;
        StreamRequestId make_stream(std::function<void(StreamRequestId, std::shared_ptr<S>)> on_ready);
        void close();
        std::shared_ptr<S> get_stream(::lsquic_stream_t*) const;
        [[nodiscard]] std::unordered_map<size_t ,std::shared_ptr<S>>::const_iterator enumerate_stream() const { return _stream_map.begin(); }
        [[nodiscard]] std::unordered_map<size_t ,std::shared_ptr<S>>::const_iterator enumerate_stream_end() const { return _stream_map.end(); }
    protected:
        std::unordered_map<size_t ,std::shared_ptr<S>> _stream_map;
        unsigned int pending_stream_cancel_limit(unsigned int count) const;
        void on_pending_streams_cancelled(unsigned int count);
        struct StreamRequest {
            StreamRequestId id;
            std::function<void(StreamRequestId, std::shared_ptr<S>)> callback;
        };
        std::deque<StreamRequest> _stream_requests;
        StreamRequestId _next_stream_request = 1;
        bool _stream_requests_closed = false;
        connect_cxt _connect_cxt = {};
    };

}
#include "connect.impl.hpp"
#ifdef __clang__
#pragma clang diagnostic pop
#endif
#endif //MQAS_CONNECT_H
