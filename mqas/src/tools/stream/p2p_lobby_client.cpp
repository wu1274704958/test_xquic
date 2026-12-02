#include "mqas/tools/stream/p2p_lobby_client.h"
#include "mqas/core/protobuf_msg.h"
#include "p2p_probe_path.hpp"
#include "mqas/tools/model/session_credential.h"

namespace mqas::tools::p2p {
	void P2PLobbyClientStream::on_read_msg_s(const std::shared_ptr<proto::p2p::NotifyP2PServerReady>& msg) {
		LOG(INFO) << "p2p_ready client_received path=lobby self=" << id << " peer=" << (msg ? msg->peer_id() : 0)
			<< " negotiation_id=" << (msg ? format_negotiation_id(msg->negotiation_id()) : "-");
		on_server_ready.emit(msg);
	}
	bool P2PLobbyClientStream::notify_server_ready(uint32_t peer, const std::string& negotiation) {
		proto::p2p::ReqP2PServerReady msg; msg.set_peer_id(peer); msg.set_negotiation_id(negotiation);
		const auto queued = send<ReqP2PServerReadyPair>(msg);
		LOG(INFO) << "p2p_ready client_send self=" << id << " peer=" << peer
			<< " negotiation_id=" << format_negotiation_id(negotiation) << " queued=" << queued;
		return queued;
	}


	core::StreamVariantErrcode mqas::tools::p2p::P2PLobbyClientStream::on_local_change_msg_s(const std::shared_ptr<proto::p2p::ReqRegistePeer>& msg, std::vector<uint8_t>& ret)
	{
		if (msg->name().empty())
		{
			auto engine = connect_cxt_->engine_cxt_->engine.lock();
			const auto config = connect_cxt_->config ? connect_cxt_->config : engine->get_config();
			name = toml::find<std::string>(*config, "p2p", "name");
			msg->set_name(name);
		}else
			name = msg->name();
		if(name.empty())
			return core::StreamVariantErrcode::failed;
		core::ProtoBufMsg::write_msg<ReqRegistePeerPair>( ret,*msg );
		return core::StreamVariantErrcode::ok;
	}

	P2PLobbyClientStream::~P2PLobbyClientStream()
	{
		connect_cxt_->set_cxt<int>(nullptr);
	}

	void P2PLobbyClientStream::on_peer_change_ack_msg_s(core::StreamVariantErrcode code, const std::shared_ptr<proto::p2p::RespondRegistePeer>& msg)
	{
		if (code == core::StreamVariantErrcode::ok && msg->ret() == proto::p2p::RetCode::ok)
		{
			id = msg->id();
			connect_cxt_->set_cxt(&id);
		}
		if (code != core::StreamVariantErrcode::ok)
			msg->set_ret(proto::p2p::RetCode::failed);
		on_register_signal.emit(msg);
	}

	void P2PLobbyClientStream::on_read_msg_s(const std::shared_ptr<proto::p2p::RespondPeerList>& msg)
	{
		peer_list = msg;
		on_get_peer_list();
		return;
	}

	void P2PLobbyClientStream::req_peer_list()
	{
		proto::p2p::ReqPeerList msg;
		send<ReqPeerListPair>(msg);
	}

	bool P2PLobbyClientStream::req_connect(uint32_t peer_id, proto::p2p::ServerPreference preference)
	{
		auto conn = connect.lock();
		if (!conn || conn->security_info().handshake != core::HandshakeState::Succeeded ||
			conn->security_info().authentication != core::PeerAuthentication::CertificatePin) return false;
		proto::p2p::ReqConnectPeer msg;
		msg.set_peer_id(peer_id);
		msg.set_auth_version(1);
		msg.set_server_preference(preference);
		pending_preferences[peer_id] = preference;
		send<ReqConnectPeerPair>(msg);
		return true;
	}

	void P2PLobbyClientStream::on_get_peer_list() 
	{
		on_peer_list_signal.emit(peer_list);
	}

	void P2PLobbyClientStream::on_read_msg_s(const std::shared_ptr<proto::p2p::NotifyPeerWantConnect>& msg)
	{
		on_request_connect_signal.emit(msg->peer());
		waiting_respond.insert(msg->peer().id());
		return;
	}

	void P2PLobbyClientStream::on_read_msg_s(const std::shared_ptr<proto::p2p::RespondConnectPeer>& msg)
	{
		on_connect_response_signal.emit(msg);
		if(msg->ret() == proto::p2p::RetCode::ok)
		{ 
			proto::p2p::ReqConnectPeer req_msg;
			req_msg.set_peer_id(msg->peer_id());
			req_msg.set_auth_version(1);
			if (const auto it = pending_preferences.find(msg->peer_id()); it != pending_preferences.end()) {
				req_msg.set_server_preference(it->second);
				pending_preferences.erase(it);
			}
			proto::p2p::ClientIpList* ip_list = req_msg.mutable_ip_list();
			if (!get_ip_list(*ip_list))
			{
				LOG(ERROR) << "p2p lobby client ReqConnectPeer get ip failed";
				return;
			}
			if (on_change_helper_by_req)
				on_change_helper_by_req(req_msg);
			else
				LOG(ERROR) << "p2p lobby client on_change_helper_by_req not set";
		} else pending_preferences.erase(msg->peer_id());
	}

	bool P2PLobbyClientStream::get_ip_list(proto::p2p::ClientIpList& res) const
	{
		const auto conn = connect.lock();
		if (!conn)
			return false;

		const sockaddr *local = nullptr, *peer = nullptr;
		if (!conn->get_sockaddr(&local, &peer) || !local) return false;
		LobbySocketProbePath::describe(*local, res);
		return true;
	}

	void P2PLobbyClientStream::req_respond(uint32_t id, bool agree, proto::p2p::ServerPreference preference)
	{
		auto conn = connect.lock();
		if (agree && (!conn || conn->security_info().handshake != core::HandshakeState::Succeeded ||
			conn->security_info().authentication != core::PeerAuthentication::CertificatePin)) agree = false;
		if (waiting_respond.find(id) == waiting_respond.end())
			return;

		proto::p2p::ReqRespondPeerReqConnect ret;
		ret.set_peer_id(id);
		ret.set_auth_version(1);
		ret.set_server_preference(preference);
		auto ip_list = ret.mutable_ip_list();
		if (agree)
		{
			if(!get_ip_list(*ip_list))
				agree = false;
		}
		ret.set_agree(agree);
		if (!agree)
			send<ReqRespondPeerReqConnectPair>(ret);
		else {
			if (on_change_helper)
				on_change_helper(ret);
			else
				LOG(ERROR) << "p2p lobby client on_change_helper not set";
		}
	}

}
