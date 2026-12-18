// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/chr_format.h"
#include "hud/base.h"

namespace hud {

struct MpLobbyPlayer {
	int client_id = 0;
	string nick_name = "Player";
	int team = 0; // 0..numTeams()-1; names from mpTeamName(mapName(), team)
	bool ready = false;
	vector<game::CustomSoldierDef> squad;

	int totalSquadCost() const;
	// Retail 1.27 applies net.gamePoints per character
	int maxUnitCost() const;
};

class MpLobbyState {
  public:
	static constexpr int kMinSquadSize = 1;
	static constexpr int kMaxSquadSize = 6;

	MpLobbyState();

	void setMapName(const string &map_name) { m_map_name = map_name; }
	const string &mapName() const { return m_map_name; }

	void setGameMode(const string &mode) { m_game_mode = mode; }
	const string &gameMode() const { return m_game_mode; }

	void setPointBudget(int budget) { m_point_budget = clamp(budget, 500, 100000); }
	int pointBudget() const { return m_point_budget; }

	void setMaxSquadSize(int size) {
		m_max_squad_size = clamp(size, kMinSquadSize, kMaxSquadSize);
	}
	int maxSquadSize() const { return m_max_squad_size; }

	// Teams offered by the team toggle (net.numTeams / the map's <mph> team list, 2..8)
	void setNumTeams(int num_teams);
	int numTeams() const { return m_num_teams; }
	string teamName(int team) const;

	void setTurnBased(bool turn_based) { m_turn_based = turn_based; }
	bool isTurnBased() const { return m_turn_based; }

	MpLobbyPlayer &ensurePlayer(int client_id, const string &nick_name = "Player");
	MpLobbyPlayer *findPlayer(int client_id);
	const MpLobbyPlayer *findPlayer(int client_id) const;
	void removePlayer(int client_id);
	const vector<MpLobbyPlayer> &players() const { return m_players; }

	bool setTeam(int client_id, int team);
	bool toggleTeam(int client_id);
	bool setReady(int client_id, bool ready);
	bool toggleReady(int client_id);
	bool setPlayerSquad(int client_id, const vector<game::CustomSoldierDef> &squad);

	bool isPlayerSquadValid(int client_id) const;
	bool allPlayersReady() const;

  private:
	string m_map_name;
	string m_game_mode = "deathmatch";
	int m_point_budget = 10000; // net.gamePoints, per character
	int m_max_squad_size = 6;
	bool m_turn_based = false;
	int m_num_teams = 2;
	vector<MpLobbyPlayer> m_players;
};

}
