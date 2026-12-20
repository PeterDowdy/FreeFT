// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
//
// Data behind the retail MP screens (mp12, retail_lab R5.6): the lobby's player colours and
// chat lines, the RECRUITS grid (premade pool by price, Game Points cap) and the Tab SCORES
// list (Teams / Frags / Alive). Pure helpers so the layout rules can be unit tested.

#pragma once

#include "game/base.h"
#include "game/chr_format.h"
#include "net/base.h"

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
// Row draw 0x6420f0 (FINDINGS R7.2, shots r7_A_conn1 / r7_B_c1 / r7_B_conn2): one dot left of
// the name on the local player's row, then status-code (+0x13c) many dots in the player's colour
// at row x 300 + 10 i: 0 lobby, 1 selecting, 2 waiting, 3 spawning, 4 ready. FreeFT's row is the
// r5_mpA_store2 layout (first dot measured at 331), so the dots step 10 px from there.
inline int mpConnectStatusDots(MpConnectStatus s) { return (int)s; }
inline float mpConnectDotX(int i) { return 331.0f + 10.0f * float(i); }

// Retail all-squads-ready spawn gate (server, BOS.exe 1.27). The players in the game at its
// start (record+5, set by Start Game 0x63f0b0 for every Ready player) are held:
// - a squad (client 0xcc, 0x63df00) sets record+2; 0x63e090 then sends every squad to every
//   client in one 0xcc once each held player has one ("released": the squads spawn);
// - a client reporting its squad in (0xcd, 0x63e010) sets record+3; 0x63e0d0 then sends the
//   start message 0xce once (session+0xa6) when each held player has it: the CONNECTING lists
//   close (client 0x632c50).
// A player leaving before the start (0x63da00) is dropped and both checks run again. Retail
// bug P2: nothing else cleared record+5 before the game ended (0x63efe0), so a player whose
// RECRUITS ran out (squad_outOfTime, result 0x10: no squad sent, back to the game setup lobby)
// held the others until he left or the host kicked him; fixed: such a player (in_lobby) holds
// neither check.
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

// ---- Network Configuration (mp15, retail_lab R6.3) ----
// Active Servers row: two lines, the server name, then the game type indented under it
// ("Assault" for Assault/Uphill Battle.xml): the mission folder, else the <mph> type name
string mpServerTypeLine(Str map_name);
// The list refreshes by itself (no refresh button, R6.3): FreeFT asks the lobby and the LAN
// again every mp_server_probe_time seconds and drops a server not heard from for
// mp_server_expire_time (the retail DirectPlay enumeration period is not decoded)
constexpr double mp_server_probe_time = 2.0, mp_server_expire_time = 6.5;
inline bool mpServerExpired(double last_seen, double now) {
	return now - last_seen > mp_server_expire_time;
}

// The Network Configuration error box text for a refused join (locale errors/network.txt):
// a wrong password is net_incorrectPassword "Password was not correct" (r6_mpB_wrongpw); a
// full server net_noNewPlayers, other refusals net_initPlayer
string mpRefusedText(net::RefuseReason);
// No answer from the server: net_connectFail "A connection to the game failed"
string mpConnectFailedText();

// ---- Say: (whisper, ', mp15) ----
// BOS.exe 1.27: the Say: bar (chat window 0x469c60 with +0x109 set) sends message 0x12e with
// the handle of the player's current unit (0x46a0b0 -> 0x6347f0). The server (0x63e1a0 ->
// 0x63e860, no team filter) relays it to every player in the game, with no range check.
// A client (0x632fe2) whose world has that unit calls ClientWindow 0x4776e0, which shows the
// text as floating text over the unit (0x4a0420: only when the unit is on screen, 0x4a0180,
// and drawn: entity flags +0xb2 0x10 set / 0x20 clear) in the speaker's colour; without the
// unit the line goes to the chat log as plain chat (0x6330a0). 0x10 is "drawn in this view"
// and 0x20 "only sensed" (fin18, game/retail_visibility.h): a unit the squad senses within
// 1.2 x PE tiles but has no line of sight to is drawn without the text.
// `speaker_visible` = WorldViewer::isEntitySeen.
enum class MpSayShow { label, chat_line, nothing };
inline MpSayShow mpSayShow(bool speaker_exists, bool speaker_visible) {
	return !speaker_exists ? MpSayShow::chat_line :
							 speaker_visible ? MpSayShow::label : MpSayShow::nothing;
}

}
