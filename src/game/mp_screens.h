// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
//
// Data behind the retail MP screens (mp12, retail_lab R5.6): the lobby's player colours and
// chat lines, the RECRUITS grid (premade pool by price, Game Points cap) and the Tab SCORES
// list (Teams / Frags / Alive). Pure helpers so the layout rules can be unit tested.

#pragma once

#include "game/base.h"
#include "game/chr_format.h"

namespace game {

// A player's colour in the lobby list (check mark, team bar, chat dot): the CharCreate OTHER
// table entry of the player's slot (r5_mpB2: host red, second player orange)
IColor mpPlayerColor(int slot);

// "Name: text" chat lines of a known player: the name and the text (false for server lines)
bool mpSplitChatLine(Str line, CSpan<string> nicks, string &out_name, string &out_text);

// RECRUITS grid order: pool indices by price (mpSoldierCost), highest first (r5_mpA_s1:
// 15468, 11214, 10946, 10846, 9049 ...); equal prices keep the pool order
vector<int> mpRecruitOrder(CSpan<CustomSoldierDef> pool);
vector<int> mpRecruitOrder(); // of mpPremadePool()
// Display name: characters.txt name_<file> (name_mp_robby2 = HR2999), else the file name
string mpRecruitName(const CustomSoldierDef &);
inline const string &mpRecruitFile(const CustomSoldierDef &def) { return def.name; }
// Game Points act as a per-recruit price cap (R5.6: 10000 never went down, a 13483 squad of
// three was accepted); over the cap the portrait is tinted red and the price red
inline bool mpRecruitOverCap(int cost, int game_points) {
	return game_points > 0 && cost > game_points;
}
// RECRUITS DONE (0x4d8230): true if a member costs more than Game Points (the squad is not
// sent), and the squad_pointsMessage text with <num> = Game Points
bool mpSquadOverCap(CSpan<CustomSoldierDef> squad, int game_points);
string mpSquadPointsMessage(Str message, int game_points);
// RECRUITS countdown text "m:ss" (net.squadSelectTime, r5_mpA_s1 "1:50"); empty without a limit
string mpRecruitsTimer(int squad_select_time, double elapsed);

// SCORES lines: a team bar per team (team order), then its players
struct MpScoreEntry {
	int client_id = -1;
	string name;
	int team = 0; // < 0: no team (free-for-all)
	int frags = 0, alive = 0, total = 0;
};
struct MpScoreLine {
	bool team_bar = false;
	int team = -1;
	const MpScoreEntry *entry = nullptr;
};
vector<MpScoreLine> mpScoreLines(CSpan<MpScoreEntry>, int team_count);

// CONNECTING list (mp14, BOS.exe 1.27): the SCORES widget (0x63fc50, back/player_list) titled
// connectList_connect "Connecting" with Players / Status columns while session+0x24d is 0.
// Row status (row ctor 0x641900, filled by 0x640ad0 from the session's player records):
//   record+5 == 0 (not in the game)        -> connectList_lobby  "Waiting in Lobby"
//   record+2 == 0 (no squad picked)        -> connectList_select "Selecting Squad"
//   record+3 == 0 (squad not spawned yet)  -> connectList_spawn  "Spawning" while the local
//                                             client loads ([session+0xfe]+0x1f4), else
//                                             connectList_wait   "Waiting to Spawn"
//   otherwise                              -> connectList_ready  "Ready"
enum class MpConnectStatus { lobby, select, wait, spawning, ready };
MpConnectStatus mpConnectStatus(bool in_game, bool has_squad, bool spawned, bool spawning);
string mpConnectStatusText(MpConnectStatus);

// Retail all-squads-ready spawn gate (server, BOS.exe 1.27). The players in the game at its
// start (record+5, set by Start Game 0x63f0b0 for every Ready player) are held:
// - a squad (client 0xcc, 0x63df00) sets record+2; 0x63e090 then sends every squad to every
//   client in one 0xcc once each held player has one ("released": the squads spawn);
// - a client reporting its squad in (0xcd, 0x63e010) sets record+3; 0x63e0d0 then sends the
//   start message 0xce once (session+0xa6) when each held player has it: the CONNECTING lists
//   close (client 0x632c50).
// A player leaving before the start (0x63da00) is dropped and both checks run again. Nothing
// else clears record+5 before the game ends (0x63efe0), so a player whose RECRUITS ran out
// (squad_outOfTime, result 0x10: no squad sent, back to the game setup lobby) still holds the
// others until he leaves or the host kicks him from the list (retail quirk, kept).
struct MpGatePlayer {
	bool has_squad = false; // record+2
	bool spawned = false;	// record+3 (its squad is in the world)
	bool in_lobby = false;	// back in the game setup lobby (cannot spawn in this game)
};
struct MpStartGate {
	bool released = true; // 0xcc sent: held squads spawn
	bool started = true;  // 0xce sent: CONNECTING closed
};
// One check of the gate over the held players still connected; returns the new state
MpStartGate mpStartGateStep(MpStartGate, CSpan<MpGatePlayer>);

}
