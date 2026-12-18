// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"
#include "game/proto.h"
#include <set>

namespace game {

struct RetailRecruit {
	string name;
	string race;
	string actor_proto;
	string bio;
	int min_bunker = 1;   // 1=Alpha .. 5=Epsilon
	int min_rank_idx = 0; // tier, see retail::recruitTierRankIndex (Initiate..Paladin Commander)
	int cost = 400;
	int special[7] = {6, 6, 6, 5, 6, 6, 5}; // S, P, E, C, I, A, L
	string tag_skills[3];
	string starter_weapon;
};

struct DynamicStockItem {
	string label;
	string proto_id;
	ProtoId proto_type = ProtoId::other;
	int count = 1;
	int min_bunker = 1;
};

struct BunkerRoster {
	static const vector<RetailRecruit> &allRecruits();
	static vector<const RetailRecruit *> availableRecruits(int bunker_tier, int player_rank_idx,
														   const std::set<string> &hired_names = {});
	static const RetailRecruit *findRecruit(const string &name);

	static vector<DynamicStockItem> buildQuartermasterStock(int bunker_tier, int bonus_tier,
															const vector<string> &unlocked_items);
};

} // namespace game
