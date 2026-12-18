// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/mp_lobby.h"

#include "game/mp_options.h"

#include <algorithm>

namespace hud {

int MpLobbyPlayer::totalSquadCost() const {
	int total = 0;
	for(const auto &s : squad)
		total += game::mpSoldierCost(s);
	return total;
}

int MpLobbyPlayer::maxUnitCost() const {
	int out = 0;
	for(const auto &s : squad)
		out = max(out, game::mpSoldierCost(s));
	return out;
}

MpLobbyState::MpLobbyState() {
	auto &local = ensurePlayer(0, "LocalPlayer");
	local.squad.push_back(game::CustomSoldierDef());
}

MpLobbyPlayer &MpLobbyState::ensurePlayer(int client_id, const string &nick_name) {
	if(auto *existing = findPlayer(client_id)) {
		if(!nick_name.empty())
			existing->nick_name = nick_name;
		return *existing;
	}
	MpLobbyPlayer player;
	player.client_id = client_id;
	player.nick_name = nick_name.empty() ? format("Player%", client_id) : nick_name;
	player.team = client_id & 1;
	player.ready = false;
	m_players.push_back(std::move(player));
	return m_players.back();
}

MpLobbyPlayer *MpLobbyState::findPlayer(int client_id) {
	for(auto &p : m_players) {
		if(p.client_id == client_id)
			return &p;
	}
	return nullptr;
}

const MpLobbyPlayer *MpLobbyState::findPlayer(int client_id) const {
	for(const auto &p : m_players) {
		if(p.client_id == client_id)
			return &p;
	}
	return nullptr;
}

void MpLobbyState::removePlayer(int client_id) {
	m_players.erase(std::remove_if(m_players.begin(), m_players.end(),
								   [client_id](const MpLobbyPlayer &p) {
									   return p.client_id == client_id;
								   }),
					m_players.end());
}

void MpLobbyState::setNumTeams(int num_teams) {
	m_num_teams = clamp(num_teams, 2, game::mp_max_teams);
	for(auto &player : m_players)
		player.team = clamp(player.team, 0, m_num_teams - 1);
}

string MpLobbyState::teamName(int team) const { return game::mpTeamName(m_map_name, team); }

bool MpLobbyState::setTeam(int client_id, int team) {
	auto *p = findPlayer(client_id);
	if(!p || team < 0 || team >= m_num_teams)
		return false;
	p->team = team;
	return true;
}

bool MpLobbyState::toggleTeam(int client_id) {
	auto *p = findPlayer(client_id);
	if(!p)
		return false;
	p->team = (p->team + 1) % m_num_teams;
	return true;
}

bool MpLobbyState::setReady(int client_id, bool ready) {
	auto *p = findPlayer(client_id);
	if(!p)
		return false;
	if(ready && !isPlayerSquadValid(client_id))
		return false;
	p->ready = ready;
	return true;
}

bool MpLobbyState::toggleReady(int client_id) {
	auto *p = findPlayer(client_id);
	if(!p)
		return false;
	if(!p->ready && !isPlayerSquadValid(client_id))
		return false;
	p->ready = !p->ready;
	return true;
}

bool MpLobbyState::setPlayerSquad(int client_id, const vector<game::CustomSoldierDef> &squad) {
	auto *p = findPlayer(client_id);
	if(!p)
		return false;
	if(squad.empty() || (int)squad.size() > m_max_squad_size)
		return false;
	p->squad = squad;
	if(!isPlayerSquadValid(client_id))
		p->ready = false;
	return true;
}

bool MpLobbyState::isPlayerSquadValid(int client_id) const {
	const auto *p = findPlayer(client_id);
	if(!p || p->squad.empty() || (int)p->squad.size() > m_max_squad_size)
		return false;
	return p->maxUnitCost() <= m_point_budget;
}

bool MpLobbyState::allPlayersReady() const {
	if(m_players.empty())
		return false;
	for(const auto &p : m_players) {
		if(!p.ready || !isPlayerSquadValid(p.client_id))
			return false;
	}
	return true;
}

}
