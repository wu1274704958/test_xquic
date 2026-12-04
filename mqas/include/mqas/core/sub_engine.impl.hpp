#pragma once
#include <cerrno>
#include <string_view>
#include <mqas/comm/macro.h>
#include <easylogging++.h>
#include <mqas/io/ip.h>
#include <mqas/io/exception.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/x509.h>

namespace mqas::core {

	#define SUB_ENGINE_TEMPLATE_DECL								\
	template<typename E,typename ED,typename SC>					\
	requires requires												\
	{																\
		requires IsVaildEngineDriver<ED>;							\
		requires std::is_default_constructible_v<E>;				\
		requires std::is_base_of_v<IEngine, E>;						\
		requires IsVaildSocket<SC>;									\
	}

	SUB_ENGINE_TEMPLATE_DECL
	sub_engine<E,ED,SC>::sub_engine(io::Context& c):io_cxt(c), _socket(nullptr),
		_proc_conns_timer(nullptr), _engine_flags(EngineFlags::None), _local_addr({}),
		_lsquic_engine_api({})
	{ _connect_peer_context.engine = this; }

	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::init(const char* conf_file, core::EngineFlags engine_flags, std::shared_ptr<SC> socket,
		std::shared_ptr<const TlsConfiguration> tls_context) noexcept(false)
	{
		init(toml::parse(conf_file), conf_file, engine_flags, std::move(socket), std::move(tls_context));
	}

	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::init(const toml::value& config, const char* conf_file, core::EngineFlags engine_flags,
		std::shared_ptr<SC> socket, std::shared_ptr<const TlsConfiguration> tls_context) noexcept(false)
	{
		_tls_context = std::move(tls_context);
		const bool driver_ready = [&] {
			if constexpr (requires { ED::instance()->initialization(config); })
				return ED::instance()->initialization(config);
			else return ED::instance()->initialization(conf_file);
		}();
		if (!driver_ready)
			throw std::runtime_error("Initialize engine driver failed!");
		
		_engine_extern = std::make_shared<E>();

		init_config(config, conf_file, engine_flags);
		_engine_flags = engine_flags;
		if (_tls_context && _verify_server_cert)
			throw std::runtime_error("server_cert_sha256 cannot be combined with an externally supplied TLS context");

		detail::EngineTransportAccess::init(*_engine_extern, _tls_context ? &_connect_peer_context : nullptr,
			_verify_server_cert ? PeerAuthentication::CertificatePin :
			(_tls_context ? _tls_context->authentication() : PeerAuthentication::None));
		init_socket(std::move(socket));
		if constexpr (requires(const SC& value) { value.max_udp_payload(); }) {
			const auto capacity = _socket->max_udp_payload();
			auto& settings = (*_conf_origin)["lsquic_settings"];
			settings["es_base_plpmtu"] = capacity;
			settings["es_max_plpmtu"] = capacity;
			settings["es_max_udp_payload_size_rx"] = capacity;
			settings["es_dplpmtud"] = 0;
		}
		init_engine_core();
		init_context();
		
		if (!ED::instance()->register_engine(this, _engine))
			throw std::runtime_error("Register in engine driver failed!");
		_engine_extern->init(context);
		init_timer();
	}

	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::init_config(const toml::value& config, const char* conf_file, core::EngineFlags engine_flags)
	{
		_conf_origin = std::make_shared<toml::value>(config);

		engine_driver::normalize_engine_config(_conf_origin, conf_file);

		_conf = std::make_shared<engine_config>(toml::find<engine_config>(*_conf_origin, "engine_config"));
		if (!comm::contain<uint32_t>(engine_flags, EngineFlags::Server))
		{
			const auto& config = _conf_origin->at("engine_config");
			const auto pin = toml::find_or<std::string>(config, "server_cert_sha256", "");
			if (!pin.empty())
			{
				if (pin.size() != _server_cert_sha256.size() * 2)
					throw std::runtime_error("server_cert_sha256 must contain 64 hexadecimal characters");
				auto hex = [](char c) -> int {
					if (c >= '0' && c <= '9') return c - '0';
					if (c >= 'a' && c <= 'f') return c - 'a' + 10;
					if (c >= 'A' && c <= 'F') return c - 'A' + 10;
					return -1;
				};
				for (size_t i = 0; i < _server_cert_sha256.size(); ++i)
				{
					const int hi = hex(pin[i * 2]), lo = hex(pin[i * 2 + 1]);
					if (hi < 0 || lo < 0) throw std::runtime_error("invalid server_cert_sha256");
					_server_cert_sha256[i] = static_cast<unsigned char>((hi << 4) | lo);
				}
				_verify_server_cert = true;
			}
		}
	}

	SUB_ENGINE_TEMPLATE_DECL
	bool sub_engine<E,ED,SC>::has_engine_setting() const
	{
		return _conf_origin != nullptr && _conf_origin->contains("lsquic_settings");
	}

	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::init_engine_core()
	{
		_lsquic_engine_api.ea_packets_out_ctx = this;
		ED::instance()->fill_lsquic_engine_api(this, _engine_flags, _lsquic_engine_api,*_conf);

		_lsquic_engine_api.ea_packets_out = on_packets_out;
		if (_verify_server_cert)
		{
			_lsquic_engine_api.ea_verify_cert = verify_server_cert;
			_lsquic_engine_api.ea_verify_ctx = this;
		}

		engine_driver::init_settings(_conf->lsquic_settings, *_conf_origin, _engine_flags);
		_lsquic_engine_api.ea_settings = &_conf->lsquic_settings;

		if (_tls_context)
		{
			_lsquic_engine_api.ea_get_ssl_ctx = on_get_ssl_ctx;
			_ssl_ctx = detail::TlsAccess::native(*_tls_context);
		}
		else if (comm::contain<uint32_t>(_engine_flags, EngineFlags::Server))
		{ 
			_lsquic_engine_api.ea_get_ssl_ctx = on_get_ssl_ctx;
			_ssl_ctx = ED::instance()->get_ssl_or_generate(_conf->ssl_cert_path,_conf->ssl_key_path,_conf->alpn);
		}
		if (_engine_flags == EngineFlags::None)
		{
			_lsquic_engine_api.ea_alpn = _conf->alpn.c_str();
			if (_conf->alpn.empty())
				LOG(WARNING) << "Client alpn is empty!";
		}

		if (has_engine_setting())
		{
			char errbuf[512] = { 0 };
			if (0 != ::lsquic_engine_check_settings(&_conf->lsquic_settings,
				static_cast<unsigned>(_engine_flags), errbuf, sizeof(errbuf)))
			{
				LOG(ERROR) << "invalid settings: " << errbuf;
				throw std::runtime_error("Invalid settings look log file!");
			}
		}

		_engine_extern->on_new_lsquic_engine(_lsquic_engine_api, _engine_flags);
		if (!_lsquic_engine_api.ea_settings)
			::lsquic_engine_init_settings(&_conf->lsquic_settings, static_cast<unsigned>(_engine_flags));
		else if (_lsquic_engine_api.ea_settings != &_conf->lsquic_settings)
			_conf->lsquic_settings = *_lsquic_engine_api.ea_settings;
		_lsquic_engine_api.ea_settings = &_conf->lsquic_settings;
		_settings_hash = EngineSettingsHasher{}(make_engine_settings_view(_local_addr, *_conf, *_conf_origin, _engine_flags, _tls_context.get()));

		_engine = lsquic_engine_new(static_cast<unsigned>(_engine_flags), &_lsquic_engine_api);
		if (_engine == nullptr)
		{
			LOG(ERROR) << "Create engine failed!";
			throw std::runtime_error("Create engine failed!");
		}
		LOG(INFO) << "Create engine success!";
		_settings_ready = true;

		_engine_extern->on_init_config(_conf_origin);
		_engine_extern->on_init_engine_config(_conf);
		if constexpr (std::is_same_v<SC, io::UdpSocket>)
		{ 
			_engine_extern->on_init_socket(_socket);
		}
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::init_socket(std::shared_ptr<SC> sock)
	{
		if(sock == nullptr)
		{ 
			if constexpr(std::is_same_v<SC,io::UdpSocket>)
			{
				_socket = io_cxt.make_shared<SC>();
				io::SocketAddress addr{};
				io::Ip::str2addr(_conf->bind_ip.c_str(), _conf->port, addr.storage);
				_socket->bind(addr, UV_UDP_REUSEADDR | (addr.storage.ss_family == AF_INET6 ? UV_UDP_IPV6ONLY : 0));
			}
		}else
			_socket = std::move(sock);
		if (!_socket) throw std::invalid_argument("socket must be supplied for this engine");
		if constexpr (requires { _socket->get_sock_addr(_local_addr.storage); }) {
            _socket->get_sock_addr(_local_addr.storage);
        } else {
            sockaddr local{};
            _socket->get_sock_addr(local);
            _local_addr = io::SocketAddress(local);
        }

		MQAS_DBG("sub engine socket local addr = " << io::Ip::addr2str(_local_addr) << ':' << io::Ip::addr_get_port(_local_addr));

	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::init_timer()
	{
		_proc_conns_timer = io_cxt.make_handle<io::Timer>();
	}

	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::init_context()
	{
		context = std::make_shared<engine_cxt>(io_cxt, _local_addr);
		context->engine_core = _engine;
		context->engine_flags = _engine_flags;
		context->process_conns = std::bind(&sub_engine::process_conns, this);
		context->process_conns_lazy = std::bind(&sub_engine::process_conns_lazy, this);
	}

	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::close_timer()
	{
		_transport_writable.disconnect();
		retry_unsent_ = false;
		process_task_.cancel();
		if (_proc_conns_timer)
		{
			_proc_conns_timer->stop();
			io_cxt.del_handle(_proc_conns_timer);
			_proc_conns_timer = nullptr;
		}
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::close()
	{
		if (_engine_extern)
			_engine_extern->close();
		while (_engine_extern && _engine_extern->connect_count() > 0)
			io_cxt.run(mqas::io::Context::RunMode::ONCE);
		if (_engine_extern) detail::EngineTransportAccess::init(*_engine_extern, nullptr, PeerAuthentication::None);
		if (context) {
			context->engine_core = nullptr;
			context->process_conns = {};
			context->process_conns_lazy = {};
		}
		_engine_extern.reset();
		close_timer();
	}

	SUB_ENGINE_TEMPLATE_DECL
	sub_engine<E,ED,SC>::~sub_engine()
	{
		if(_engine != nullptr)
		{ 
			close();
			::lsquic_engine_destroy(_engine);
			ED::instance()->unregister_engine(this,_engine);
			if (!_tls_context) _ssl_ctx = ED::instance()->destroy_ssl_ctx(_ssl_ctx);
			if (_recv_connection.connected())
				_recv_connection.disconnect();
			_transport_closed.disconnect();
			_engine = nullptr;
		}
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::process_conns() const
	{
		if (!_proc_conns_timer || !_engine) return;
		_proc_conns_timer->stop();
		int diff;
		::lsquic_engine_process_conns(_engine);
		if (::lsquic_engine_earliest_adv_tick(_engine, &diff)) {
			int timeout;
			if (diff >= LSQUIC_DF_CLOCK_GRANULARITY)
				/* Expected case: convert to millisecond */
				timeout = diff / 1000;
			else if (diff <= 0)
				/* It should not happen often that the next tick is in the past
				 * as we just processed connections.  Avoid a busy loop by
				 * scheduling an event:
				 */
				timeout = 0.0;
			else
				/* Round up to granularity */
				timeout = LSQUIC_DF_CLOCK_GRANULARITY / 1000;
			_proc_conns_timer->start([this](io::Timer* t)
				{
					this->process_conns_lazy();
				}, timeout, 0);
		}
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::process_conns_lazy() const
	{
		if (_engine && _proc_conns_timer)
			io_cxt.queue_tick(process_task_);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::process_deferred_conns()
	{
		if (!_proc_conns_timer || !_engine) return;
		if (std::exchange(retry_unsent_, false))
			::lsquic_engine_send_unsent_packets(_engine);
		process_conns();
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::start_recv()
	{
		if (_recv_connection.connected())
			return;
		_recv_connection = _socket->on_recv_signal.connect([this](io::UdpSocket*, const std::optional<std::span<uint8_t>>& buf, ssize_t nread,
			const sockaddr* addr, unsigned flags)
			{
				if (nread == 0 || addr == nullptr)
					return;
				if (nread < 0) {
					// there seems to be no way to get an error code here (none of the udp tests do)
					LOG(ERROR) << "udp recv error unexpected nread = " << nread;
					return;
				}
				if (_engine_extern->on_recv(buf, nread, addr, flags))
				{
					const int ret = ::lsquic_engine_packet_in(_engine, reinterpret_cast<const unsigned char*>(buf->data()), nread,
						&this->_local_addr.native(), addr, (void*)&(_peer_context_mgr.get_or_create(addr,this)), 0);
					if(ret == -1)
						LOG(WARNING) << "lsquic_engine_packet_in return -1 " << " size = " << nread;
					this->process_conns();
				}
#if !NDEBUG
				else{
				
					LOG(WARNING) << "drop packet engine = " << _engine << " addr = " << io::Ip::addr2str(*addr) << ":" << io::Ip::addr_get_port(*addr) << " size = " << nread;
				}
#endif
			});
		if constexpr (requires(SC& value) { value.on_disconnected; }) {
			_transport_closed = _socket->on_disconnected.connect([this] {
				if (_engine && _engine_extern) {
					_engine_extern->abort_connections();
					process_conns_lazy();
				}
			});
		}
		if constexpr (requires(SC& value) { value.on_writable; }) {
			_transport_writable = _socket->on_writable.connect([this] {
				// The outer engine is still generating a DATAGRAM frame here.
				retry_unsent_ = true;
				process_conns_lazy();
			});
		}
		_socket->recv_start();
	}

	SUB_ENGINE_TEMPLATE_DECL
	std::shared_ptr<E> sub_engine<E,ED,SC>::get_engine() const
	{
		return _engine_extern;
	}

	SUB_ENGINE_TEMPLATE_DECL
	ssl_ctx_st* sub_engine<E,ED,SC>::on_get_ssl_ctx(void* peer_ctx, const sockaddr* local)
	{
		auto ptr = static_cast<peer_context<sub_engine<E, ED, SC>>*>(peer_ctx);
		return ptr->engine->_ssl_ctx;
	}

	SUB_ENGINE_TEMPLATE_DECL
	int sub_engine<E,ED,SC>::verify_server_cert(void* verify_ctx, struct stack_st_X509* chain)
	{
		auto* self = static_cast<sub_engine*>(verify_ctx);
		if (!self || !self->_verify_server_cert || !chain || sk_X509_num(chain) < 1)
			return -1;
		unsigned char digest[EVP_MAX_MD_SIZE];
		unsigned int size = 0;
		if (!X509_digest(sk_X509_value(chain, 0), EVP_sha256(), digest, &size) ||
			size != self->_server_cert_sha256.size())
			return -1;
		return CRYPTO_memcmp(digest, self->_server_cert_sha256.data(), size) == 0 ? 0 : -1;
	}

	SUB_ENGINE_TEMPLATE_DECL
	int sub_engine<E, ED, SC>::on_packets_out(void* packets_out_ctx, const lsquic_out_spec* out_spec,
			unsigned n_packets_out)
	{
		const auto self = static_cast<sub_engine*>(packets_out_ctx);

		std::vector<std::span<uint8_t>> bufs;
		unsigned succ_num = 0;
		for (unsigned n = 0; n < n_packets_out; ++n)
		{
			bufs.resize(out_spec[n].iovlen);
			for (unsigned i = 0; i < out_spec[n].iovlen; ++i)
			{
				bufs[i] = std::span<uint8_t>(static_cast<uint8_t*>(out_spec[n].iov[i].iov_base), out_spec[n].iov[i].iov_len);
			}
			try {
				const int sent = self->_socket->try_send(bufs, *out_spec[n].dest_sa);
				if (sent <= 0) { errno = EAGAIN; break; }
				++succ_num;
				//LOG(DEBUG) << "packets_out send success " << " size = " << bufs[0].size() << " dest = " << io::Ip::addr2str(*out_spec[n].dest_sa) << ":" << io::Ip::addr_get_port(*out_spec[n].dest_sa);
			}
			catch (io::Exception& e)
			{
				LOG(ERROR) << "packets_out send failed exception = " << e.what();
				errno = e.error_code() == UV_EAGAIN ? EAGAIN : EIO;
				break;
			}
		}
		return static_cast<int>(succ_num);
	}
	///// lsquic event
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_new_conn_s(void* stream_if_ctx, lsquic_conn_t* lsquic_conn) 
	{
		MQAS_DBG("new conn " << lsquic_conn);
		_engine_extern->on_new_conn(stream_if_ctx, lsquic_conn);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_conn_closed_s(lsquic_conn_t* lsquic_conn) 
	{
		MQAS_DBG("conn on close " << lsquic_conn);
		_engine_extern->on_conn_closed(lsquic_conn);
		::lsquic_conn_set_ctx(lsquic_conn, NULL);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_new_stream_s(void* stream_if_ctx, lsquic_stream_t* lsquic_stream) 
	{
		MQAS_DBG("new stream " << lsquic_stream);
		_engine_extern->on_new_stream(stream_if_ctx, lsquic_stream);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_read_s(lsquic_stream_t* lsquic_stream, lsquic_stream_ctx_t* lsquic_stream_ctx)
	{
		MQAS_DBG("stream on read " << lsquic_stream);
		_engine_extern->on_read(lsquic_stream, lsquic_stream_ctx);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_write_s(lsquic_stream_t* lsquic_stream, lsquic_stream_ctx_t* lsquic_stream_ctx)
	{
		MQAS_DBG("stream on write " << lsquic_stream);
		_engine_extern->on_write(lsquic_stream, lsquic_stream_ctx);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_close_s(lsquic_stream_t* lsquic_stream, lsquic_stream_ctx_t* lsquic_stream_ctx)
	{
		MQAS_DBG("stream on close " << lsquic_stream);
		_engine_extern->on_close(lsquic_stream, lsquic_stream_ctx);
	}
	//optional
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_goaway_received(lsquic_conn_t* c)
	{
		MQAS_DBG("conn on goaway received " << c);
		_engine_extern->on_goaway_received(c);
	}
	SUB_ENGINE_TEMPLATE_DECL
	ssize_t sub_engine<E,ED,SC>::on_dg_write(lsquic_conn_t* c, void* buf, size_t buf_sz) {
		MQAS_DBG("conn on dg write " << c << " buf size = " << buf_sz);
		return _engine_extern->on_dg_write(c, buf, buf_sz);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_datagram(lsquic_conn_t* c, const void* buf, size_t buf_sz)
	{
		MQAS_DBG("conn on datagram " << c << " buf size = " << buf_sz);
		_engine_extern->on_datagram(c, buf, buf_sz);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_hsk_done(lsquic_conn_t* c, enum lsquic_hsk_status s)
	{
		MQAS_DBG("conn on hsk done " << c << " status = " << s);
		_engine_extern->on_hsk_done(c, s);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_new_token(lsquic_conn_t* c, const unsigned char* token, size_t token_size)
	{
		MQAS_DBG("conn on new token " << c << " size = " << token_size);
		_engine_extern->on_new_token(c, token, token_size);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_reset(lsquic_stream_t* s, lsquic_stream_ctx_t* h, int how)
	{
		MQAS_DBG("stream on reset " << s << " how = " << how);
		_engine_extern->on_reset(s, h, how);
	}
	SUB_ENGINE_TEMPLATE_DECL
	void sub_engine<E,ED,SC>::on_conncloseframe_received(lsquic_conn_t* c, int app_error, uint64_t error_code, const char* reason, int reason_len)
	{
		std::string_view reason_str(reason,reason_len);
		MQAS_DBG("conn on conncloseframe received " << c << " error_code = " << error_code << " reason " << reason_str);
		_engine_extern->on_conncloseframe_received(c, app_error, error_code, reason, reason_len);
	}
	/////

	#undef SUB_ENGINE_TEMPLATE_DECL
	#undef MQAS_DBG
}
