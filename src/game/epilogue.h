// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"
#include <map>
#include <set>

namespace game {

struct EpilogueSlide {
	string title;
	string body;
	string movie_hint;
};

// Strictly gates General Simon Barnaky's Vault 0 ending behind Maria's Locket
// or the Barnaky locket quest flag (karma alone cannot unlock it).
bool canChooseBarnakyEnding(int karma, bool has_marias_locket, bool barnaky_flag);

// Generates the Vault 0 finale slides plus tailored per-town fate slides for all 18
// Midwestern campaign locations based on ending_idx (0=Destroy, 1=Player Merge, 2=Barnaky Merge),
// karma, Brotherhood rank, completed missions, and campaign global variables.
vector<EpilogueSlide> generateFullEpilogue(int ending_idx, int karma, const string &rank,
										   const std::set<string> &completed_missions,
										   const std::map<string, int> &global_vars);

} // namespace game
