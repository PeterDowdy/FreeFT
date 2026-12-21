// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/entity.h"
#include "game/world.h"
#include "net/base.h"
#include "net/host.h"
#include <map>

namespace net {

class Client : public net::LocalHost, public game::Replicator {
  public:
	enum class Mode {
		disconnected,
		connecting,
		refused,
		timeout,

		waiting_for_world_update,
		world_updated,
		playing,
	};

	static constexpr int timeout = 5;
	static constexpr u16 lan_discovery_port = 27151;

	Client(int port = 0);
	~Client();

	bool getLobbyData(vector<ServerStatusChunk> &out);
	void requestLobbyData();

	void sendLanProbe();
	void sendDirectLanProbe(const Address &address);
	bool pollLanResponses(vector<pair<ServerStatusChunk, int>> &out);

	void connect(Address address, const string &nick_name, const string &password);
	void disconnect();

	Mode mode() const { return m_mode; }
	int pingMs() const { return m_ping_ms; }

	void beginFrame();
	void finishFrame();

	const LevelInfoChunk &levelInfo() const { return m_level_info; }
	void setWorld(game::PWorld);
	bool needWorldUpdate() const { return m_mode == Mode::waiting_for_world_update; }

	game::PWorld world() { return m_world; }

	RefuseReason refuseReason() const {
		DASSERT(m_mode == Mode::refused);
		return m_refuse_reason;
	}

	struct RemoteInterpState {
		float3 prev_pos = float3(0, 0, 0);
		float3 target_pos = float3(0, 0, 0);
		float3 visual_pos = float3(0, 0, 0);
		float elapsed = 0.0f;
		float duration = 0.1f;
	};

	void updateRemoteInterpolation(double time_diff);
	float3 interpolatedActorPos(int entity_id, const float3 &fallback) const;

  protected:
	void entityUpdate(InChunk &chunk);
	void sendMessage(CSpan<char>, int target_id) override;

  private:
	bool ensureLanSocket();
	void closeLanSocket();

	LevelInfoChunk m_level_info;
	game::PWorld m_world;

	string m_nick_name;
	Address m_server_address;
	int m_server_id, m_client_id;
	RefuseReason m_refuse_reason;
	Mode m_mode;
	int m_ping_ms = 0;
	double m_last_ping_sent = 0.0;
	int m_lan_fd = -1;
	std::map<int, RemoteInterpState> m_remote_interp;
};

}
