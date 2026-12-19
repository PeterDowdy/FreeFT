// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"
#include "game/proto.h"
#include <set>

namespace game {

// One of the 66 recruits in the retail bos.cam recruit pool (recruits/*.ent).
struct RetailRecruit {
	string name;
	string race;
	string actor_proto;
	string bio;
	string pool_tag;		// available once "Modify RecruitPool list" adds this tag
	int rank_idx = 1;		// the recruit's own ESH Rank (rank index, 0 = Civilian)
	int min_rank_idx = 1;	// retail rank index (character_rules: 1 = Initiate .. 13 = General)
	int cost = 0;			// Brotherhood recruits are free
	int special[7] = {5, 5, 5, 5, 5, 5, 5}; // S, P, E, C, I, A, L
	int tag_skills[3] = {-1, -1, -1};		// SkillId indices
	int skill_bonus[18] = {};				// retail skill point additions
	int hit_points = 0;
	int xp = 0;
	string armour;							// retail armour stem worn by the recruit
	string portrait; // gui/char portrait (CORE_rec_<ent stem>, e.g. CORE_rec_hm01)
	string colors;	 // .ent Base / Skin / Hair / Team sprite colours (SpriteColors string)
};

struct DynamicStockItem {
	string label;
	string proto_id;
	ProtoId proto_type = ProtoId::other;
	int count = 1;
};

struct BunkerRoster {
	static const vector<RetailRecruit> &allRecruits();
	static bool isRecruitAvailable(const RetailRecruit &, const std::set<string> &pool_tags);
	static vector<const RetailRecruit *> availableRecruits(const std::set<string> &pool_tags,
														   int player_rank_idx,
														   const std::set<string> &hired_names = {});
	static const RetailRecruit *findRecruit(const string &name);

	// Retail quartermasterTags stock for the tags added by "Add items to QuarterMaster list",
	// plus items unlocked in play.
	static vector<DynamicStockItem> buildQuartermasterStock(const std::set<string> &qm_tags,
															const vector<string> &unlocked_items);
};

} // namespace game
