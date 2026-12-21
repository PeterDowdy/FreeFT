// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/entity.h"
#include "game/mp_options.h"
#include "game/world.h"
#include "net/base.h"
#include "net/host.h"
#include <fwk/bit_vector.h>

namespace net {

class ServerConfig {
  public:
	ServerConfig();
	ServerConfig(const CXmlNode &);
	void save(XmlNode &);

	bool isValid() const;

	bool m_console_mode;
	string m_map_name;
	string m_server_name;
	string m_password;
	// "auto": the game type declared by the map's retail <mph> header
	string m_game_mode_name = "auto";
	int m_port, m_max_players;
	// Retail defaults (core/bos.cfg): net.maxSquadMembers 6, net.gameTimeLimit 900 (0 = none),
	// net.pointsLimit 3, net.gamePoints 10000 per character (1.27)
	int m_squad_size = 6;
	float m_time_limit = 900.0f;
	int m_score_limit = 3;
	// game.turnBasedMulti (core/bos.cfg default 0): 0 Off (CTB), 1 Individual, 2 Squad
	int m_turn_based = 0;
	// Clients connecting from 127.0.0.1 may use host commands (set by the GUI HOST dialog)
	bool m_local_admin = false;
	int m_point_budget = game::mp_default_game_points;
	game::MpServerOptions m_options;

	// Resolves "auto" against the map header (FreeFT "deathmatch" for maps without one)
	string resolvedGameMode() const;
	// The game_setup view of the config and its inverse (the port is kept)
	game::MpGameSetup gameSetup() const;
	void applyGameSetup(const game::MpGameSetup &);
};

class Server : public net::LocalHost, game::Replicator {
  public:
	Server(const ServerConfig &config);
	~Server();

	static constexpr int client_timeout = 10;
	static constexpr u16 lan_discovery_port = 27151;

	enum class ClientMode {
		invalid,
		connecting,
		connected,
		to_be_removed,
	};

	struct ClientInfo {
		ClientInfo()
			: mode(ClientMode::invalid), host_id(-1), notify_others(false),
			  is_loading_level(false), ping_ms(0), last_ping_sent(0.0) {}
		bool isValid() const { return host_id != -1 && mode != ClientMode::invalid; }

		string nick_name;
		ClientMode mode;
		BitVector update_map;
		vector<u64> entity_hashes;
		vector<u8> entity_hash_valid;
		int host_id;

		bool notify_others;
		bool is_loading_level;
		int ping_ms;
		double last_ping_sent;
	};

	int numActiveClients() const;
	int maxPlayers() const { return min(m_config.m_max_players, (int)max_remote_hosts); }

	void disconnectClient(int client_id);
	bool kickClient(int client_id, const string &reason = "");
	bool banClient(int client_id, const string &reason = "");
	bool isLocalAdmin(int client_id) const;
	bool unbanIp(const string &ip);
	bool isIpBanned(u32 ip) const;
	const vector<string> &bannedIps() const { return m_banned_ips; }
	size_t deltaSkippedUpdates() const { return m_delta_skipped_updates; }

	int clientPingMs(int client_id) const;
	int pingMs() const;

	void beginFrame();
	void finishFrame();

	void setWorld(game::PWorld);
	game::PWorld world() { return m_world; }
	// Hosted game (retail): Start Game in game_setup reloads the mission with the host's
	// settings. The world is replaced at the start of the next beginFrame(); every connected
	// client gets a level_info chunk and reloads the map (the squads are carried over).
	void requestLevelReload() { m_reload_pending = true; }
	int levelReloads() const { return m_level_reloads; }

	const ServerConfig &config() const { return m_config; }

  private:
	void handleHostReceiving(RemoteHost &host, int client_id);
	void handleHostSending(RemoteHost &host, int client_id);
	bool isEntityRelevant(int client_id, const game::Entity &entity) const;
	void loadBans();
	void saveBans() const;
	void reloadLevel();
	void initLanDiscovery();
	void pollLanDiscovery();
	void closeLanDiscovery();

	void replicateEntity(int entity_id) override;
	void sendMessage(CSpan<char>, int target_id) override;

	ServerConfig m_config;
	vector<int> m_replication_list;
	vector<ClientInfo> m_clients; //TODO: change to map?
	vector<string> m_banned_ips;

	game::PWorld m_world;
	game::GameModeServer *m_game_mode;
	double m_current_time;
	double m_lobby_timeout;
	int m_lan_fd = -1;
	size_t m_delta_skipped_updates = 0;
	bool m_reload_pending = false;
	int m_level_reloads = 0;
};

}
