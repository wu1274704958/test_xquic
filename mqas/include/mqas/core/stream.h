//
// Created by Administrator on 2023/3/1.
//

#ifndef MQAS_STREAM_H
#define MQAS_STREAM_H
#ifdef __clang__
#pragma clang diagnostic push
#pragma ide diagnostic ignored "HidingNonVirtualFunction"
#endif

#include <variant>
#include <stack>
#include <mqas/core/connect.h>
#include <mqas/core/protobuf_msg.h>
#include <sigc++/sigc++.h>

namespace mqas::core {


    class IStreamVariant;

    class MQAS_EXTERN IStreamVariantMgr : public IStream {
    public:
        virtual void on_req_quit() = 0;
        [[nodiscard]] virtual bool is_current_stream(const IStreamVariant& stream) const = 0;
        [[nodiscard]] virtual bool is_active_stream(const IStreamVariant& stream) const = 0;
        //-1 error; 0 success; 1 success but not write;2 write but failed
        virtual int on_send_sv_msg(const stream_variant_msg& msg, std::vector<uint8_t>& buf, bool lazy = false) = 0;
        virtual size_t on_read(const std::span<const uint8_t>& current) = 0;
    };

    class MQAS_EXTERN IStreamVariant : public StreamBase {
    public:
        size_t do_read();
        void do_write();
        bool write(const std::span<uint8_t>& data);
        void write_buf(const std::span<uint8_t>& data);
        bool write_lazy(const std::span<uint8_t>& data);
        void want_write_lazy(bool enabled);
        bool want_read(bool enabled) const;
        bool want_write(bool enabled) const;
        bool flush() const;
        bool shutdown(StreamAspect how);
        bool close();
        [[nodiscard]] size_t pending_write_size() const;
        [[nodiscard]] bool has_unread_data() const;
        [[nodiscard]] size_t unread_size() const;
        [[nodiscard]] std::span<const uint8_t> read_all_not_move() const;
        std::span<const uint8_t> read(size_t size);
        std::span<const uint8_t> read_all();
        void clear_read_buf();
        size_t on_read(const std::span<const uint8_t>& data);

        //interface
        StreamVariantErrcode on_change(const std::span<uint8_t> &params,
                                                   std::vector<uint8_t> &ret_buf);
        StreamVariantErrcode on_local_change(const std::span<uint8_t>& params,
                                                    std::vector<uint8_t>& ret_buf);
        void on_peer_change_ack(StreamVariantErrcode code, const std::span<uint8_t> &params);
        StreamVariantErrcode on_peer_quit(const std::span<uint8_t>&,std::vector<uint8_t>&);
        void on_peer_quit_ack(StreamVariantErrcode,const std::span<uint8_t>&);
        bool req_quit(const std::span<uint8_t> &d={},bool lazy = false);
        [[nodiscard]] bool isWaitingPeerChangeAck() const;
        void setWaitingPeerChangeAck(bool isWaitPeerChangeRet);
        [[nodiscard]] bool is_active() const {
            const auto outer = _outer.lock();
            return outer && outer->is_active_stream(*this);
        }
        [[nodiscard]] size_t getStreamTag() const;
        void setStreamTag(size_t streamTag);
        virtual void on_req_quit();
        [[nodiscard]] std::shared_ptr<IStreamVariantMgr> get_outer() const;
        void set_outer(std::weak_ptr<IStreamVariantMgr> outer);
    private:
        [[nodiscard]] std::shared_ptr<IStreamVariantMgr> current_outer() const;

    protected:
        bool _is_waiting_peer_change_ack:1 = false;
        size_t _stream_tag = 0;
        std::weak_ptr<IStreamVariantMgr> _outer;
    };

    static_assert(StreamInterface<IStreamVariant>);

    template<typename T>
    concept variability_stream_pair_require = requires {
        requires std::is_default_constructible_v<typename T::STREAM_TYPE>;
        requires std::is_base_of_v<IStreamVariant, typename T::STREAM_TYPE> && StreamInterface<typename T::STREAM_TYPE>;
        requires HasStreamTag<T>;
    };
    template<typename T>
    concept variability_stream_require = requires {
        requires std::is_default_constructible_v<T>;
        requires std::is_base_of_v<IStreamVariant, T> && StreamInterface<T>;
    };

    enum class variant_stream_state : uint8_t
    {
        none = 0,
        req_wait_ack = 1,
        half_req = 2,
        active = 3,
        half_active = 4, // skip and after manual send ack
        quit_wait_ack = 5,
        half_quit = 6, // skip and after manual send ack
        negotiating,
        closing
    };

    template<typename ... S>
    requires requires{
        requires (variability_stream_pair_require<S> && ...);
    }
    class StreamVariant : public IStreamVariantMgr,public std::enable_shared_from_this<StreamVariant<S...>> {
    public:
        sigc::signal<void(std::shared_ptr<IStreamVariant>)> on_change_stream_signal;
        sigc::signal<void(std::shared_ptr<IStreamVariant>)> on_quit_stream_signal;
        sigc::signal<void(std::shared_ptr<IStreamVariant>)> on_resume_stream_signal;
        sigc::signal<void(std::shared_ptr<IStreamVariant>)> on_pause_stream_signal;
        sigc::signal<void(std::shared_ptr<IStreamVariant>)> on_close_signal;
        size_t do_read();
        void drain_held_data();
        void do_write();
        void on_close();
        void on_reset(StreamAspect how);
        //operator functions
        template <bool Lazy = false>
        bool write(const std::span<uint8_t>&);

        [[nodiscard]] void* get_cxt() const;
        void set_cxt(void*);
        size_t on_read(const std::span<const uint8_t>& current) override;
        void on_peer_change_ack(StreamVariantErrcode code,const std::span<uint8_t>& params);
        StreamVariantErrcode change_to(size_t tag,const std::span<uint8_t>& change_params,
                                       std::vector<uint8_t>& ret_buf);

        void clear_curr_stream();
        template<typename CS>
        requires variability_stream_require<CS>
        bool req_change(const std::span<uint8_t>& change_params = {});
        template<typename CS,typename MP>
        requires variability_stream_require<CS> && IsProtoBufMsgConf<MP>
        bool req_change(const typename MP::PB_MSG_TYPE&);
        template<typename CS>
        requires variability_stream_require<CS>
        StreamVariantErrcode change_self(const std::span<uint8_t>& change_params,
                                         std::vector<uint8_t>& ret_buf);

        template<class CS>
        requires variability_stream_require<CS>
        std::shared_ptr<CS> get_holds_stream();
        std::shared_ptr<IStreamVariant> get_holds_stream(size_t stream_tag);
        [[nodiscard]] bool has_holds_stream() const;
        StreamVariantErrcode on_peer_quit(const std::span<uint8_t> &,std::vector<uint8_t>&);
        void on_peer_quit_ack(StreamVariantErrcode,const std::span<uint8_t>&);
        bool req_quit(const std::span<uint8_t> &d={},bool lazy = false);
        [[nodiscard]] bool isWaitingPeerChangeAck() const;
        void setWaitingPeerChangeAck(bool v);
        [[nodiscard]] size_t get_current_stream_tag() const { return _stream_tag; }
    protected:
        template<typename CS, typename F,typename ... Ss>
        requires requires{
            requires variability_stream_require<CS> && variability_stream_pair_require<F>;
            requires (variability_stream_pair_require<Ss> && ...);
        }
        StreamVariantErrcode change_self_inside(const std::span<uint8_t>& change_params,
                                                std::vector<uint8_t>& ret_buf);
        template<typename CS>
        requires variability_stream_require<CS>
        StreamVariantErrcode change_self_inside([[maybe_unused]] const std::span<uint8_t>& change_params);
        template<typename CS,bool IS_LOCAL>
        requires variability_stream_pair_require<CS>
        StreamVariantErrcode change_to_uncheck(const std::span<uint8_t>& change_params,
                                               std::vector<uint8_t>& ret_buf);
        template<typename CS, typename F,typename ... Ss>
        requires requires{
            requires variability_stream_require<CS> && variability_stream_pair_require<F>;
            requires (variability_stream_pair_require<Ss> && ...);
        }
        bool req_change_to([[maybe_unused]] const std::span<uint8_t>& change_params);
        template<typename CS>
        requires variability_stream_require<CS>
        bool req_change_to([[maybe_unused]] const std::span<uint8_t>& change_params);
        StreamVariantErrcode try_push_curr_stream();
        
        template<typename SP>
        requires variability_stream_pair_require<SP>
        void push_stream(std::shared_ptr<typename SP::STREAM_TYPE> stream);
        bool try_pop_stream();
        template<typename SP>
        requires variability_stream_pair_require<SP>
        void set_curr_stream(std::shared_ptr<IStreamVariant> stream);

        void dispatch_read_buffer();
        [[nodiscard]] bool is_current_stream(const IStreamVariant& stream) const override;
        [[nodiscard]] bool is_active_stream(const IStreamVariant& stream) const override;
        void abort_change();
        void on_req_quit() override;
        //-1 error; 0 success; 1 success but not write;2 write but failed
        int on_send_sv_msg(const stream_variant_msg& msg,std::vector<uint8_t>& buf,bool lazy) override;
    protected:
            std::variant<std::monostate,typename std::shared_ptr<typename S::STREAM_TYPE> ...> _stream_var;
            std::stack<std::pair<size_t,std::shared_ptr<IStreamVariant>>> _stack;
            size_t _stream_tag = 0;
            variant_stream_state _current_state = variant_stream_state::none;
    };
}
#include "stream.impl.hpp"

#ifdef __clang__
#pragma clang diagnostic pop
#endif
#endif //MQAS_STREAM_H
