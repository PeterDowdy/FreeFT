// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/game_mode.h"
#include <map>

namespace game {

struct ReplicatedVehicle {
	int client_id = -1;
	string type;
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	float dir_angle = 0.0f;
	int hp = 250;
	int seat = 0;
	int vehicle_id = 0;
	bool has_cannon = false;
	float cannon_cooldown = 0.0f;
};

class DeathMatch {
  public:
	using ReplicatedVehicle = ::game::ReplicatedVehicle;

	virtual ~DeathMatch() = default;
	virtual vector<ReplicatedVehicle> activeVehicles() const = 0;
	virtual bool fireClientVehicleCannon(int client_id, const float3 &target_pos) { return false; }
};

class DeathMatchServer : public GameModeServer, public DeathMatch {
  public:
	static constexpr int respawn_delay = 5;
	static constexpr double objective_cooldown = 5.0;
	static constexpr int objective_score = 5;

	//TODO: decrease data sent over the net
	DeathMatchServer(World &world, string mode = "deathmatch", int squad_size = 1);

	GameModeId typeId() const override { return GameModeId::death_match; }
	const string &modeName() const { return m_mode_name; }
	int squadSize() const { return m_squad_size; }
	bool isTeamMode() const;

	void tick(double time_diff) override;
	void onMessage(MemoryStream &, MessageId, int source_id) override;
	vector<ReplicatedVehicle> activeVehicles() const override;
	bool fireClientVehicleCannon(int client_id, const float3 &target_pos) override;

	struct ClientInfo {
		ClientInfo();
		void save(MemoryStream &) const;
		void load(MemoryStream &);

		double next_respawn_time;
		int kills, self_kills, deaths;
		int team_id;
		int max_pcs;
		bool is_respawning;
		bool in_vehicle = false;
		string vehicle_type;
		float vehicle_angle = 0.0f;
		int vehicle_hp = 250;
		int vehicle_seat = 0;
		int vehicle_id = 0;
		float vehicle_cannon_cooldown = 0.0f;
	};

  private:
	struct ScavengerTrack {
		EntityRef actor_ref;
		int max_item_count = 0;
	};

	int clientTeamFaction(int client_id) const;
	int findOpenSeat(int vehicle_id) const;
	void dismountClient(int client_id, bool replicate_self);
	void onClientConnected(int client_id, const string &nick_name) override;
	void onClientDisconnected(int client_id) override;
	void onKill(EntityRef target, EntityRef killer) override;
	void replicateClientInfo(int client_id, int target_id);

	string m_mode_name;
	int m_squad_size;
	int m_next_vehicle_id = 1;
	std::map<int, ClientInfo> m_client_infos;
	std::map<int, double> m_objective_cooldowns;
	std::map<pair<int, int>, ScavengerTrack> m_scavenger_tracks;
	std::map<int, EntityRef> m_vehicle_drivers;
	std::map<int, double> m_vehicle_ram_cooldowns;
	std::map<int, double> m_vehicle_sync_timers;
	std::map<int, float3> m_vehicle_last_pos;
};

class DeathMatchClient : public GameModeClient, public DeathMatch {
  public:
	typedef DeathMatchServer::ClientInfo ClientInfo;

	DeathMatchClient(World &world, int client_id, const string &nick_name);

	GameModeId typeId() const override { return GameModeId::death_match; }
	void tick(double time_diff) override;
	void onMessage(MemoryStream &, MessageId, int source_id) override;
	vector<ReplicatedVehicle> activeVehicles() const override;
	bool fireClientVehicleCannon(int client_id, const float3 &target_pos) override;

	const vector<GameClientStats> stats() const override;
	const UserMessage userMessage(UserMessageType) override;

  private:
	void onClientDisconnected(int client_id) override;

	ClientInfo m_current_info;
	std::map<int, ClientInfo> m_client_infos;
};

}
