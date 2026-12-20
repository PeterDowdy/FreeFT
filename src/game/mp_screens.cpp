// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/mp_screens.h"

#include "game/mp_options.h"
#include "game/sprite_colors.h"
#include "sys/locale.h"
#include <algorithm>

namespace game {

IColor mpPlayerColor(int slot) {
	auto table = retailOtherColors();
	if(table.empty())
		return IColor(ColorId::white);
	const auto &c = table[(slot < 0 ? 0 : slot) % table.size()];
	return IColor(FColor(c.rgb.x, c.rgb.y, c.rgb.z, 1.0f));
}

bool mpSplitChatLine(Str line_str, CSpan<string> nicks, string &out_name, string &out_text) {
	string line(line_str);
	// The longest matching nick wins (names may share a prefix)
	int best = -1;
	for(int n = 0; n < nicks.size(); n++) {
		const string &nick = nicks[n];
		if(nick.empty() || line.size() < nick.size() + 2)
			continue;
		if(line.compare(0, nick.size(), nick) != 0 || line[nick.size()] != ':' ||
		   line[nick.size() + 1] != ' ')
			continue;
		if(best < 0 || nick.size() > nicks[best].size())
			best = n;
	}
	if(best < 0)
		return false;
	out_name = nicks[best];
	out_text = line.substr(nicks[best].size() + 2);
	return true;
}

vector<int> mpRecruitOrder(CSpan<CustomSoldierDef> pool) {
	vector<int> out(pool.size());
	vector<int> cost(pool.size());
	for(int i = 0; i < pool.size(); i++) {
		out[i] = i;
		cost[i] = mpSoldierCost(pool[i]);
	}
	std::stable_sort(out.begin(), out.end(), [&](int a, int b) { return cost[a] > cost[b]; });
	return out;
}

vector<int> mpRecruitOrder() {
	static vector<int> s_order = mpRecruitOrder(mpPremadePool());
	return s_order;
}

string mpRecruitName(const CustomSoldierDef &def) {
	const string &file = mpRecruitFile(def);
	return locale::get(("name_" + file).c_str(), file.c_str());
}

bool mpSquadOverCap(CSpan<CustomSoldierDef> squad, int game_points) {
	// 0x4d8230: skipped when Game Points <= 0; each member's trunc(value / 10) > Game Points
	for(const auto &def : squad)
		if(mpRecruitOverCap(mpSoldierCost(def), game_points))
			return true;
	return false;
}

string mpSquadPointsMessage(Str message, int game_points) {
	string out(message);
	if(auto pos = out.find("<num>"); pos != string::npos)
		out.replace(pos, 5, toString(game_points));
	return out;
}

string mpRecruitsTimer(int squad_select_time, double elapsed) {
	if(squad_select_time <= 0)
		return {};
	int left = max(0, squad_select_time - int(elapsed));
	return toString(left / 60) + ":" + char('0' + (left % 60) / 10) + char('0' + left % 10);
}

MpConnectStatus mpConnectStatus(bool in_game, bool has_squad, bool spawned, bool spawning) {
	if(!in_game)
		return MpConnectStatus::lobby;
	if(!has_squad)
		return MpConnectStatus::select;
	if(!spawned)
		return spawning ? MpConnectStatus::spawning : MpConnectStatus::wait;
	return MpConnectStatus::ready;
}

string mpConnectStatusText(MpConnectStatus status) {
	switch(status) {
	case MpConnectStatus::lobby:
		return locale::get("connectList_lobby", "Waiting in Lobby");
	case MpConnectStatus::select:
		return locale::get("connectList_select", "Selecting Squad");
	case MpConnectStatus::wait:
		return locale::get("connectList_wait", "Waiting to Spawn");
	case MpConnectStatus::spawning:
		return locale::get("connectList_spawn", "Spawning");
	case MpConnectStatus::ready:
		break;
	}
	return locale::get("connectList_ready", "Ready");
}

MpStartGate mpStartGateStep(MpStartGate gate, CSpan<MpGatePlayer> players) {
	if(!gate.released) {
		// 0x63e090. Retail bug P2: a held player whose RECRUITS ran out (back in the lobby, no
		// squad) held the release until he left or was kicked; fixed: he no longer holds it
		gate.released = true;
		for(const auto &p : players)
			if(!p.has_squad && !p.in_lobby)
				gate.released = false;
	}
	if(gate.released && !gate.started) {
		// 0x63e0d0: every held player's squad is in; one back in the lobby cannot spawn in this
		// game and so does not hold the start once the squads are released
		gate.started = true;
		for(const auto &p : players)
			if(!p.spawned && !p.in_lobby)
				gate.started = false;
	}
	return gate;
}

vector<MpScoreLine> mpScoreLines(CSpan<MpScoreEntry> entries, int team_count) {
	vector<MpScoreLine> out;
	if(team_count <= 0) {
		for(auto &e : entries)
			out.push_back({false, -1, &e});
		return out;
	}
	for(int t = 0; t < team_count; t++) {
		out.push_back({true, t, nullptr});
		for(auto &e : entries)
			if(e.team == t)
				out.push_back({false, t, &e});
	}
	return out;
}

string mpServerTypeLine(Str map_name_str) {
	string map_name(map_name_str);
	if(auto slash = map_name.find('/'); slash != string::npos && slash > 0)
		return map_name.substr(0, slash);
	const auto *info = findMpMap(map_name);
	switch(info ? info->type : 0) {
	case int(MpGameType::assault):
		return "Assault";
	case int(MpGameType::ctf):
		return "CTF";
	case int(MpGameType::scavenger):
		return "Scavenger";
	case int(MpGameType::skirmish):
		return "Skirmish";
	default:
		return string();
	}
}

string mpRefusedText(net::RefuseReason reason) {
	switch(reason) {
	case net::RefuseReason::wrong_password:
		return locale::get("net_incorrectPassword", "Password was not correct");
	case net::RefuseReason::server_full:
		return locale::get("net_noNewPlayers", "The game is not accepting any new players");
	default:
		return locale::get("net_initPlayer", "Could not be added to the game");
	}
}

string mpConnectFailedText() {
	return locale::get("net_connectFail", "A connection to the game failed");
}

}
