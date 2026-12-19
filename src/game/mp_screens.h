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

}
