// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/combat_rules.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace game {

// Dumped from BOS.exe (1.27) VA 0x8A8A30..0x8A8CB0, in table order.
static const RetailActionType s_action_types[] = {
	{1, 1, "H2H (Jab)", 6},
	{1, 1, "H2H (Kick)", 4},
	{1, 1, "H2H (Punch)", 3},
	{1, 1, "H2H (Side Kick)", 4},
	{1, 1, "H2H Expensive (Jab)", 8},
	{1, 1, "H2H Expensive (Punch)", 4},
	{1, 1, "H2H Expensive (Side Kick)", 6},
	{1, 2, "Melee Cheap", 3},
	{1, 2, "Melee", 4},
	{1, 2, "Melee Expensive", 5},
	{1, 5, "Ranged Burst", 5},
	{1, 5, "Ranged Spray", 6},
	{1, 4, "Ranged Single Cheap", 3},
	{1, 4, "Ranged Single", 4},
	{1, 4, "Ranged Single Expensive", 6},
	{1, 4, "Set Trap", 4},
	{1, 3, "Throw", 3},
	{1, 3, "Throw Expensive", 6},
	{0, 0, "drop", 1},
	{0, 0, "pickup", 1},
	{0, 0, "moveItem", 1},
	{0, 0, "reload", 2},
	{0, 0, "useItem", 1},
	{0, 0, "activate", 2},
	{0, 6, "equip", 2},
	{0, 6, "unEquip", 2},
	{0, 0, "disembark", 0},
	{0, 0, "embark", 2},
	{0, 0, "driver", 3},
	{0, 0, "getup", 2},
	{0, 0, "stance", 2},
	{0, 0, "targeted", 1},
	{2, 0, "firstAid", 10},
	{2, 0, "doctor", 15},
	{0, 0, "sneak", 2},
	{0, 0, "lockpick", 2},
	{0, 0, "steal", 2},
	{0, 0, "traps", 4},
	{0, 0, "science", 2},
	{2, 0, "repair", 15},
};

int retailActionTypeCount() { return int(sizeof(s_action_types) / sizeof(s_action_types[0])); }

const RetailActionType &retailActionType(int index) {
	index = std::clamp(index, 0, retailActionTypeCount() - 1);
	return s_action_types[index];
}

static bool equalNoCase(const char *a, const char *b) {
	for(; *a && *b; a++, b++)
		if(std::tolower((unsigned char)*a) != std::tolower((unsigned char)*b))
			return false;
	return *a == *b;
}

const RetailActionType *findRetailActionType(const char *name) {
	if(!name || !name[0])
		return nullptr;
	for(const auto &type : s_action_types)
		if(equalNoCase(type.name, name))
			return &type;
	return nullptr;
}

int retailActionCost(const char *name, int fallback) {
	const RetailActionType *type = findRetailActionType(name);
	return type ? type->cost : fallback;
}

namespace ap_cost {
	// Fallbacks are only used if the table above were edited; they equal the table values.
	int reload() { return retailActionCost("reload", 2); }
	int stance() { return retailActionCost("stance", 2); }
	int getup() { return retailActionCost("getup", 2); }
	int equip() { return retailActionCost("equip", 2); }
	int useItem() { return retailActionCost("useItem", 1); }
	int pickup() { return retailActionCost("pickup", 1); }
	int drop() { return retailActionCost("drop", 1); }
	int moveItem() { return retailActionCost("moveItem", 1); }
	int activate() { return retailActionCost("activate", 2); }
	int targeted() { return retailActionCost("targeted", 1); }
	int firstAid() { return retailActionCost("firstAid", 10); }
	int doctor() { return retailActionCost("doctor", 15); }
	int repair() { return retailActionCost("repair", 15); }
	int sneak() { return retailActionCost("sneak", 2); }
	int lockpick() { return retailActionCost("lockpick", 2); }
	int steal() { return retailActionCost("steal", 2); }
	int traps() { return retailActionCost("traps", 4); }
	int science() { return retailActionCost("science", 2); }
	int setTrap() { return retailActionCost("Set Trap", 4); }
}

int retailAimPenalty(int aim_zone) {
	// BOS.exe body table VA 0x8A8DAC, first numeric column.
	switch(aim_zone) {
	case 1:
		return 20; // Head
	case 2:
		return 30; // Eyes
	case 3:
		return 15; // Right/Left Arm
	case 4:
		return 10; // Left/Right Leg
	case 5:
		return 15; // Groin
	default:
		return 0; // Torso
	}
}

int retailRangeModifier(float distance, int perception, RetailRangeClass range_class) {
	// UNDOCUMENTED CONSTANTS: the Manual (p.30) only says the chance is "reduced by the range
	// penalty ... offset by a higher Perception and the weapon range". No coefficients ship in
	// retail data or strings (catalogue row 70 ❓). The constants below are the Fallout 2
	// determine-to-hit rules that FoT's engine derives from:
	//  - perception multiplier 2 (short), 4 (long range), 5 (scoped),
	//  - -4% per tile beyond multiplier*PE,
	//  - point-blank bonus capped at +4% * 2*PE.
	int mult = 2;
	if(range_class == RetailRangeClass::long_range || range_class == RetailRangeClass::only_long)
		mult = 4;
	else if(range_class == RetailRangeClass::scoped)
		mult = 5;

	int tiles = int(std::floor(std::max(0.0f, distance) / world_units_per_retail_tile));
	int pe = std::max(1, perception);
	int dist_mod = tiles - mult * pe;
	dist_mod = std::max(dist_mod, -2 * pe);
	return 4 * dist_mod;
}

int retailShooterStanceBonus(int stance) {
	// UNDOCUMENTED: Manual p.30 says the chance is "improved ... by your stance" but gives no
	// numbers (catalogue rows 79/268 ❓). Placeholder FreeFT values, additive percentage points.
	if(stance == 1)
		return 5;
	if(stance == 2)
		return 10;
	return 0;
}

int retailHitChance(const HitChanceParams &p) {
	// Manual p.30: "Your base chance to hit is your weapon skill", then modifiers.
	int chance = p.skill + p.weapon_accuracy_bonus;
	if(p.is_ranged)
		chance -= retailRangeModifier(p.distance, p.perception, p.range_class);
	// Target armour class subtracts directly (Fallout rule; catalogue row 76 ❓ for exact scale).
	chance -= std::max(0, p.target_ac);
	chance -= retailAimPenalty(p.aim_zone);
	chance += p.stance_bonus;
	chance += p.other_modifier;
	return std::clamp(chance, 0, max_hit_chance);
}

int sentryThresholdPercent(int level) {
	static const int thresholds[sentry_threshold_count] = {95, 66, 33, 1};
	return thresholds[std::clamp(level, 0, sentry_threshold_count - 1)];
}

int retailStimpakHeal(float roll) {
	constexpr int min_heal = 5, max_heal = 20; // stimPack.ent Minimum/Maximum
	int span = max_heal - min_heal + 1;
	int v = min_heal + int(std::clamp(roll, 0.0f, 0.99999f) * float(span));
	return std::clamp(v, min_heal, max_heal);
}

}

namespace game {

static const char *s_nature_names[ai_nature_count] = {
	"Default", "Dummy", "Critter", "Coward", "Aggressor",
	"Squeeler", "Patrol", "RepairBot", "Turret", "Looter"};

// aitable.txt: starting_demeanours
static const int s_starting[ai_demeanour_count] = {4, 2, 3, 5, 2, 0, 0, 3, 4, 3};
// aitable.txt: demeanours_versus_natures (rows = natures)
static const int s_vs_nature[ai_nature_count][ai_demeanour_count] = {
	{5, 5, 0, 0, 0, 0, 0, 0, 0, 0},	 // Default
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0},	 // Dummy
	{5, 5, 0, 0, 0, 0, 0, 0, 0, 0},	 // Critter
	{2, 5, 0, 0, 0, 0, 0, 0, 0, 0},	 // Coward
	{8, 4, 0, 0, 0, 0, 0, 0, 0, 0},	 // Aggressor
	{4, 3, 0, 0, 0, 0, 0, 0, 10, 0}, // Squeeler
	{8, 3, 0, 0, 0, 0, 0, 0, 0, 7},	 // Patrol
	{0, 0, 0, 0, 10, 0, 0, 0, 0, 0}, // Repair Only
	{10, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // Turret
	{8, 3, 0, 0, 0, 8, 0, 0, 0, 7},	 // Looter
};
// aitable.txt: demeanours_versus_events (rows = events)
static const int s_vs_event[ai_event_count][ai_demeanour_count] = {
	{8, 4, 0, 0, 0, 0, 0, 0, 8, 0},	 // tookDamage
	{6, 2, 0, 0, 0, 0, 0, 0, 7, 0},	 // seeTarget
	{0, 0, 0, 0, 0, 8, 0, 0, 0, 8},	 // seeCorpse
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0},	 // seeTrap
	{6, 2, 0, 0, 0, 0, 0, 0, 10, 0}, // hearCombat
	{8, 0, 0, 0, 0, 0, 0, 0, 8, 0},	 // caughtThief
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0},	 // overridePassify
	{0, 20, 0, 0, 0, 0, 0, 0, 0, 0}, // overrideFlee
	{20, 0, 0, 0, 0, 0, 0, 0, 8, 0}, // overrideAttack
};

AINature aiNatureFromName(const char *name) {
	if(name)
		for(int n = 0; n < ai_nature_count; n++)
			if(equalNoCase(s_nature_names[n], name))
				return AINature(n);
	return AINature::def;
}

const char *aiNatureName(AINature nature) {
	return s_nature_names[std::clamp((int)nature, 0, ai_nature_count - 1)];
}

int aiDemeanourWeight(AINature nature, AIEvent event, AIDemeanour d) {
	int n = std::clamp((int)nature, 0, ai_nature_count - 1);
	int e = std::clamp((int)event, 0, ai_event_count - 1);
	int k = std::clamp((int)d, 0, ai_demeanour_count - 1);
	// Dummy (all-zero preferences) never acts.
	if(nature == AINature::dummy)
		return 0;
	return s_starting[k] + s_vs_nature[n][k] + s_vs_event[e][k];
}

AIDemeanour aiChooseDemeanour(AINature nature, AIEvent event, float roll,
							  const bool allowed[ai_demeanour_count]) {
	int total = 0;
	for(int d = 0; d < ai_demeanour_count; d++)
		if(allowed[d])
			total += aiDemeanourWeight(nature, event, AIDemeanour(d));
	if(total <= 0)
		return AIDemeanour::count;
	int pick = std::clamp(int(roll * float(total)), 0, total - 1);
	for(int d = 0; d < ai_demeanour_count; d++) {
		if(!allowed[d])
			continue;
		pick -= aiDemeanourWeight(nature, event, AIDemeanour(d));
		if(pick < 0)
			return AIDemeanour(d);
	}
	return AIDemeanour::count;
}

}
