// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/combat_rules.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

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
	int useConsumable() { return 2; }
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

float retailSurfaceDistanceTiles(float centre_distance, float radii_tiles) {
	// 0x61bbc0: |c1 - c2| - (r1 + r2), at least 0.001 (0x80a6e8)
	return std::max(0.001f, std::max(0.0f, centre_distance) / world_units_per_retail_tile -
								radii_tiles);
}

float retailCloseBonus(float distance, float radii_tiles) {
	// 0x617a01..0x617a36: d < 6 (0x80a734) -> trunc((1 - d / 6) * 30). With Mick + Farsight
	// (0.625) this is the measured 34.67 - 7.67 c (FINDINGS §4: c 1 -> 27, 2 -> 19, 3 -> 12).
	float d = retailHitDistance(distance, radii_tiles);
	if(!(d < 6.0f))
		return 0.0f;
	return float(int((1.0f - d * (1.0f / 6.0f)) * 30.0f));
}

float retailCloseBonus(float distance, RetailRangeClass range_class, float radii_tiles) {
	// MEASURED (FINDINGS R2.4b) and 0x61671a: Long / Scoped / OnlyLong set the no-bonus flag
	return range_class == RetailRangeClass::short_range ? retailCloseBonus(distance, radii_tiles) :
														  0.0f;
}

float retailRangePenalty(float distance, int perception, RetailRangeClass range_class,
						 float light, float radii_tiles) {
	// 0x6165cc..0x61676a: trunc(4 * (d - k * 2 PE * L')), k = 2 Short, 4 Long, 5 Scoped /
	// OnlyLong, floored at 0; in measured terms 4 d - L K PE with K = 8 / 16 / 20 (FINDINGS §4,
	// R2.4b, R3.5; the light L scales the PE part only).
	int pe_coeff = 8;
	if(range_class == RetailRangeClass::long_range)
		pe_coeff = 16;
	else if(range_class == RetailRangeClass::scoped || range_class == RetailRangeClass::only_long)
		pe_coeff = 20;
	float d = retailHitDistance(distance, radii_tiles);
	float free_range = std::clamp(light, 0.0f, 1.0f) * float(pe_coeff * perception);
	return float(std::max(0, int(4.0f * d - free_range)));
}

float retailRangeModifier(float distance, int perception, RetailRangeClass range_class,
						  float light, float radii_tiles) {
	return retailRangePenalty(distance, perception, range_class, light, radii_tiles) -
		   retailCloseBonus(distance, range_class, radii_tiles);
}

float retailMinimumRange(RetailRangeClass range_class) {
	// Weapon vfunc 0x6e4 = 0x5dbc30: 15.0 for an "OnlyLong" mode, else 0
	return range_class == RetailRangeClass::only_long ? 15.0f : 0.0f;
}

bool retailTooClose(float distance, RetailRangeClass range_class, float radii_tiles) {
	// 0x611470: flag 0x400 (CombatTooClose) when the minimum range > the distance (0x61bbc0,
	// retail tiles)
	return retailMinimumRange(range_class) > retailSurfaceDistanceTiles(distance, radii_tiles);
}

float retailLightFactor(float ambient, int night_vision_ranks) {
	return std::clamp(ambient + 0.2f * float(std::max(0, night_vision_ranks)), 0.0f, 1.0f);
}

int retailShooterStanceBonus(int stance) {
	// MEASURED (retail_lab/FINDINGS.md §5): crouch +5, prone +15, flat at every distance.
	if(stance == 1)
		return 5;
	if(stance == 2)
		return 15;
	return 0;
}

int retailTargetStancePenalty(int stance) {
	// MEASURED (retail_lab/FINDINGS.md §5): target crouching -2, prone -4, flat.
	if(stance == 1)
		return 2;
	if(stance == 2)
		return 4;
	return 0;
}

int retailHitChance(const HitChanceParams &p) {
	// MEASURED (retail_lab/FINDINGS.md §4/5/6/7/8/9):
	//   hit = skill - AC + closeBonus - rangePen + shooter stance - target stance - aim penalty
	// skill and AC are 1:1; burst shows the same per-bullet chance as single; capped at 95.
	// Light: p.light scales the free range (FINDINGS R3.5, see retailLightFactor); lit vs
	// shaded ground gave the same % at dawn (§8). The 37% vs 59% case was a rubble pile partly
	// on the line of fire: partial obstruction lowers the % a lot (-22 there) but is not
	// quantified (not modelled here).
	float chance = float(p.skill + p.weapon_accuracy_bonus);
	if(p.is_ranged)
		chance -= retailRangeModifier(p.distance, p.perception, p.range_class, p.light,
									  p.radii_tiles);
	chance -= float(std::max(0, p.target_ac));
	chance -= float(retailAimPenalty(p.aim_zone));
	chance += float(p.stance_bonus);
	chance -= float(p.target_stance_penalty);
	chance += float(p.other_modifier);
	chance += float(p.difficulty_modifier);
	chance += float(retailHitGeometryModifier(p));
	// The measured points fit to within +-1 with round-to-nearest.
	int rounded = int(std::floor(chance + 0.5f));
	return retailRangeEndScaling(std::clamp(rounded, 0, max_hit_chance), p.distance,
								 p.max_range_tiles, p.radii_tiles);
}

int retailAttackerStatusHitPenalty(bool right_arm_crippled, bool left_arm_crippled, bool blind,
								   bool winded_or_concussed) {
	return (right_arm_crippled || left_arm_crippled ? 20 : 0) + (blind ? 50 : 0) +
		   (winded_or_concussed ? 30 : 0);
}

bool retailCoverGate(float dx, float dy, float dz) {
	return std::sqrt(dx * dx + dy * dy + dz * dz) >= 3.0f * world_units_per_retail_tile;
}

int retailHitGeometryModifier(const HitChanceParams &p) {
	float d = retailHitDistance(p.distance, p.radii_tiles);
	int mod = 0;
	int rays = std::clamp(p.cover_rays_blocked, 0, 4);
	mod -= rays * 30 / 4;
	mod -= std::min(20, 5 * std::max(0, p.line_objects));
	if(p.is_ranged && d < 3.0f) {
		float f = 1.0f - d * (1.0f / 3.0f);
		mod -= int(float(p.target_defence_skill) * f * 0.33f);
	}
	if(d < 2.0f && p.target_prone)
		mod += 20;
	if(p.target_large)
		mod += 15;
	// Retail y is in tiles and multiplied by 4, so FreeFT units (4 per tile) are used as is
	mod += std::clamp(int(p.height_above), 0, 30);
	return mod;
}

int retailRangeEndScaling(int chance, float distance, float max_range_tiles, float radii_tiles) {
	if(max_range_tiles <= 15.0f)
		return chance;
	float r = retailSurfaceDistanceTiles(distance, radii_tiles) / max_range_tiles;
	if(r > 0.8f && double(r) < 1.001)
		return int((1.0f - r) * float(chance) * 5.0f);
	return chance;
}

float retailMoveAPPerTile(int stance) {
	// MEASURED (FINDINGS §10, stored-AP deltas in quicksaves): walk 3.00 tiles = 2.000 AP,
	// 1.25 tiles = 0.833 AP; run the same; crouched 3.00 tiles = 3.529 AP (= 20/17 per tile).
	// Prone (FINDINGS R2.10): 2.50 tiles = 3.846 AP, grid path 2.371 = 3.648 AP (= 20/13).
	if(stance == 0)
		return 20.0f / 30.0f;
	// Climbing (fin24, 0x55ba20 factor 1.0 against standing 1.5): 1.5 times the standing cost
	if(stance == retail_move_climb)
		return 1.0f;
	if(stance == 2)
		return 20.0f / 13.0f;
	return 20.0f / 17.0f;
}

float retailGridPathLength(float dx, float dz) {
	float a = std::abs(dx), b = std::abs(dz);
	float lo = std::min(a, b), hi = std::max(a, b);
	return hi - lo + 1.41421356f * lo;
}

float retailDifficultyMult(int difficulty) {
	// BOS.exe 0x61B990 jump table: 0x3f333333, 1.0, 0x3fa66666, 2.0 (and 5.0 for index 4)
	switch(difficulty) {
	case 0:
		return 0.7f;
	case 2:
		return 1.3f;
	case 3:
		return 2.0f;
	case 4:
		return 5.0f;
	default:
		return 1.0f;
	}
}

float retailDifficultyFactor(int difficulty, bool attacker_is_player, bool attacker_is_ai,
							 bool target_is_player, bool target_is_ai) {
	float m = retailDifficultyMult(difficulty);
	if(attacker_is_player && target_is_ai)
		return float(1.0 / double(m));
	if(attacker_is_ai && target_is_player)
		return m;
	return 1.0f;
}

int retailDifficultyHitModifier(float factor) {
	// 0x6179e8: (f - 1.0) * 40.0 on the x87 stack, then __ftol (truncation toward zero)
	return int((double(factor) - 1.0) * 40.0);
}

float retailArmourDamage(float damage, float dt, float dr, float armour_mult, float dr_mod) {
	float a = std::clamp(armour_mult, 0.0f, 2.0f);
	return std::max(0.0f, (damage - dt * a) * (1.0f - std::clamp(dr * a + dr_mod, 0.0f, 0.90f)));
}

int retailDamageRoll(int min_dmg, int max_dmg, float u) {
	// rand15 * 3.0518e-5 (0x808bb0) never reaches 1: the upper bound is (almost) never rolled
	double t = double(std::clamp(int(u * 32768.0f), 0, 32767)) * double(3.0518e-05f);
	return int(double(min_dmg) + double(max_dmg - min_dmg) * t);
}

int retailDamageScale(int r0, float mult) { return int(double(r0) * double(mult)); }

int retailArmourRound(int damage, float dt, int resist_pct, float a) {
	int r2 = int(double(damage) - double(dt) * double(a));
	if(r2 < 0)
		return 0;
	int r3 = int(double(r2) - double(r2) * double(resist_pct) * double(a) * 0.01);
	return std::max(r3, 0);
}

int retailCriticalFailureChance(int luck, bool jinxed, bool fear_the_reaper, bool robot_no_beta) {
	if(robot_no_beta)
		return 0;
	int c = std::clamp(int(6.0 - double(luck) * 0.5), 1, 4);
	if(jinxed || fear_the_reaper)
		c = std::clamp(c * 2, 5, 25);
	return c;
}

void retailVehicleRamRange(int pilot, bool running, bool has_driver, int &out_from, int &out_to) {
	// x87: fild Pilot, fmul 0.005f, fadd 0.5f (no float rounding in between: Pilot 100 -> 0.99999999)
	double p = has_driver ? double(pilot) * double(0.005f) + 0.5 : 1.0;
	int k = running ? 2 : 1;
	out_from = int(double(5 * k) * p);
	// Retail bug C14: retail truncated p first (trunc(p) * 10 * k), so the bound was 0 below
	// Pilot 100; fixed: trunc(10 * k * p), the same scaling as the first bound
	out_to = int(double(10 * k) * p);
}

int retailRamDamage(int pilot, bool running, float u) {
	int from = 0, to = 0;
	retailVehicleRamRange(pilot, running, true, from, to);
	// FMJ x1.0, crit x1; armour is applied by the target (Actor::onRetailRam, retail bug C13)
	return retailDamageScale(retailDamageRoll(from, to, u), 1.0f);
}

void retailBunkerArrivalOffset(bool is_buggy, float &out_x, float &out_z) {
	float rx = is_buggy ? -2.0f : -1.75f, rz = is_buggy ? 0.5f : -0.25f;
	out_x = -rz * world_units_per_retail_tile;
	out_z = -rx * world_units_per_retail_tile;
}

void retailSpawnSlotOffset(int slot, float &out_x, float &out_z) {
	// x87: cos / sin of the double 1.0471975 (pi / 3) times the double 1.5, stored as floats
	float c = float(std::cos(1.0471975430846214) * 1.5), s = float(std::sin(1.0471975430846214) * 1.5);
	float rx = 0.0f, rz = 0.0f;
	switch(slot) {
	case 0: rx = 1.5f; break;
	case 1: rx = c, rz = -s; break;
	case 2: rx = -c, rz = -s; break;
	case 3: rx = -1.5f; break;
	case 4: rx = -c, rz = s; break;
	case 5: rx = c, rz = s; break;
	default: break;
	}
	out_x = -rz * world_units_per_retail_tile;
	out_z = -rx * world_units_per_retail_tile;
}

void retailPlacementRing(int r, std::vector<std::pair<int, int>> &out) {
	out.clear();
	for(int x = -r; x <= r; x += 2)
		out.emplace_back(x, -r);
	for(int z = -r; z <= r; z += 2)
		out.emplace_back(-r, z);
	for(int x = -r; x <= r; x += 2)
		out.emplace_back(x, r);
	for(int z = -r; z <= r; z += 2)
		out.emplace_back(r, z);
}

int retailStanceChangeAP(int from_stance, int to_stance) {
	// MEASURED (FINDINGS §11): stand->crouch 2, crouch->prone 2, prone->stand 4.
	return 2 * std::abs(std::clamp(to_stance, 0, 2) - std::clamp(from_stance, 0, 2));
}

int sentryThresholdPercent(int level) {
	static const int thresholds[sentry_threshold_count] = {95, 66, 33, 1};
	return thresholds[std::clamp(level, 0, sentry_threshold_count - 1)];
}

float aiHealItemValue(bool instant_hit_points, int instant_min, int instant_max, int hp, int max_hp) {
	if(!instant_hit_points || max_hp <= 0)
		return 0.0f;
	int mean = (instant_min + instant_max) / 2, missing = max_hp - hp;
	if(mean <= missing)
		return float(mean + hp) / float(max_hp);
	return 1.0f - std::min(float(mean - missing) / float(max_hp), 0.1f);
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

int aiStartingWeight(AIDemeanour d) {
	return s_starting[std::clamp((int)d, 0, ai_demeanour_count - 1)];
}

int aiNatureWeight(AINature nature, AIDemeanour d) {
	return s_vs_nature[std::clamp((int)nature, 0, ai_nature_count - 1)]
					  [std::clamp((int)d, 0, ai_demeanour_count - 1)];
}

int aiEventWeight(AIEvent event, AIDemeanour d) {
	return s_vs_event[std::clamp((int)event, 0, ai_event_count - 1)]
					 [std::clamp((int)d, 0, ai_demeanour_count - 1)];
}

float aiDecayFactor(int move_priority) {
	return std::clamp(float(move_priority - 5) * 0.2f + 1.0f, 0.2f, 1.4f);
}

void AIDemeanourWeights::init(AINature nature) {
	for(int d = 0; d < ai_demeanour_count; d++) {
		base[d] = float(s_starting[d]) * 0.1f;
		pref[d] = float(aiNatureWeight(nature, AIDemeanour(d))) * 0.1f;
		order[d] = d;
	}
	// 0x51ec5a: a RepairBot's MiscAssistHeal starts at 1.0
	if(nature == AINature::repair_bot)
		base[(int)AIDemeanour::misc_assist_heal] = 1.0f;
	for(int d = 0; d < ai_demeanour_count; d++)
		cur[d] = base[d];
	sort();
}

void AIDemeanourWeights::bump(AIDemeanour d, float x) {
	int k = (int)d;
	cur[k] += (1.0f - cur[k]) * (x * pref[k]);
}

void AIDemeanourWeights::onEvent(AIEvent event, float magnitude) {
	for(int d = 0; d < ai_demeanour_count; d++) {
		int w = aiEventWeight(event, AIDemeanour(d));
		if(w > 0)
			bump(AIDemeanour(d), float(w) * magnitude * 0.1f);
	}
	sort();
}

static void applyAttackFloor(AIDemeanourWeights &w, bool attack_floor) {
	float &a = w.cur[(int)AIDemeanour::attack];
	if(attack_floor && a > 0.5f && a < 0.65f)
		a = 0.65f;
}

void AIDemeanourWeights::decay(float seconds, int move_priority, bool attack_floor) {
	float s = seconds * 0.04f / 7.0f;
	for(int d = 0; d < ai_demeanour_count; d++) {
		float f = d == (int)AIDemeanour::move_wander ? 1.0f : aiDecayFactor(move_priority);
		float v = std::min(cur[d] - f * s, 1.0f);
		cur[d] = std::max(base[d], v);
	}
	applyAttackFloor(*this, attack_floor);
	sort();
}

void AIDemeanourWeights::reset(AIDemeanour d, bool attack_floor) {
	cur[(int)d] = base[(int)d];
	if(d == AIDemeanour::attack)
		applyAttackFloor(*this, attack_floor);
	sort();
}

void AIDemeanourWeights::sort() {
	// 0x51f700: insertion sort, an element moves up only past strictly smaller weights
	for(int i = 1; i < ai_demeanour_count; i++) {
		int v = order[i], j = i;
		while(j > 0 && cur[v] > cur[order[j - 1]]) {
			order[j] = order[j - 1];
			j--;
		}
		order[j] = v;
	}
}

// --- ai10: demeanour execute bodies --------------------------------------------------------

AIAttackMove aiAttackMove(AITactic tactic, float range, float dist, bool in_range, bool can_hit,
						  int chance, bool reposition, float roll) {
	return aiAttackMoveFlags(tactic, range, dist, in_range ? 0 : attack_bad_range, can_hit, chance,
							 reposition, roll);
}

AIAttackMove aiAttackMoveFlags(AITactic tactic, float range, float dist, int flags, bool can_hit,
							   int chance, bool reposition, float roll) {
	using M = AIAttackMove;
	bool back_off = reposition && range > 5.0f &&
					((tactic == AITactic::hold && dist < 5.0f) ||
					 (tactic == AITactic::retreat && dist < 10.0f));
	// 0x51a8bf: no flag but the AP one. Retail bug A13: retail let the AP flag hide every other
	// flag (a unit short of AP was told "fire" out of range or without ammo); fixed: only an AP
	// shortfall alone leaves the attack clear (the attack waits for the AP)
	bool clear = (flags & ~attack_bad_ap) == 0;
	bool in_range = !(flags & attack_bad_range);
	M mode = M::fire;
	if(!(clear && chance > 29 && can_hit && !back_off)) {
		if(range >= 5.0f) {
			if(back_off || (flags & attack_too_close)) // 0x51a91a: flag 0x400
				mode = M::back_off;
			else if(tactic == AITactic::retreat && !can_hit)
				mode = M::retreat;
			// Retail bug A13: a weapon reaching 5+ tiles kept "fire" with a flag set and the
			// attack was refused; fixed: it moves up like the short-range branch does
			else if(!clear)
				mode = M::approach;
		} else {
			mode = M::approach;
		}
	}
	// 0x51a96e: out of range (check flag 0x10) without a line of fire
	if(!in_range && !can_hit)
		return M::advance_cover;
	switch(tactic) {
	case AITactic::advance:
		if(!in_range || (reposition && roll < 0.8f))
			return M::advance_cover;
		return can_hit ? mode : M::approach;
	case AITactic::hold:
		return can_hit ? mode : M::approach;
	case AITactic::flank:
		if(!can_hit)
			return M::approach;
		return reposition && roll < 0.8f ? M::flank_cover : M::flank;
	case AITactic::retreat:
	default:
		return mode;
	}
}

bool aiCorneredStarts(int move_repeats, bool reposition, float damage_fraction,
					  double since_damage, int flags) {
	return move_repeats >= 3 && !reposition && damage_fraction != 0.0f && since_damage >= 0.0 &&
		   since_damage <= 30.0 && (flags & (attack_bad_range | attack_too_close));
}

AICornered aiCorneredStep(bool has_target, double since_damage) {
	if(!has_target && since_damage < 2.0) // also -1: no tookDamage record
		return AICornered::flee;
	if(since_damage > 30.0)
		return AICornered::calm;
	return AICornered::go_on;
}

bool aiPickCoverSpot(const float unit[3], float unit_size, const float target[3], AIAttackMove mode,
					 const AICoverBox *boxes, int count, float out[3]) {
	auto dist3 = [](const float *a, const float *b) {
		float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	};
	using M = AIAttackMove;
	float d_unit_target = dist3(unit, target);
	float min_top = unit[1] + (mode == M::cornered_cover ? 20.0f : 0.3f);
	float min_target_dist = mode == M::retreat ? 16.0f : 11.0f;
	int best = -1;
	float best_score = 0.0f;
	for(int n = 0; n < count; n++) {
		const AICoverBox &b = boxes[n];
		float c[3] = {(b.min[0] + b.max[0]) * 0.5f, (b.min[1] + b.max[1]) * 0.5f,
					 (b.min[2] + b.max[2]) * 0.5f};
		if(b.max[1] < min_top)
			continue;
		float d_obj_target = dist3(c, target);
		if(d_obj_target < min_target_dist)
			continue;
		float d_obj_unit = dist3(c, unit);
		if(std::fabs(d_unit_target - d_obj_target) < 3.0f)
			continue;
		if((mode == M::advance_cover || mode == M::approach) && d_obj_unit > d_unit_target)
			continue;
		// A3 fixed: retail tested d_unit_target > d_obj_unit (the cover's distance to the unit)
		if((mode == M::back_off || mode == M::retreat) && d_obj_target < d_unit_target)
			continue;
		float score = 5.0f / std::max(d_obj_unit, 0.001f);
		if(score > best_score) {
			best_score = score;
			best = n;
		}
	}
	if(best < 0)
		return false;
	const AICoverBox &b = boxes[best];
	// Direction from the target to the unit: the side of the box facing away from the target
	float dir[3] = {unit[0] - target[0], unit[1] - target[1], unit[2] - target[2]};
	float len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
	for(int i = 0; i < 3; i++)
		dir[i] = len > 0.0f ? dir[i] / len : 0.0f;
	out[0] = dir[0] <= 0.0f ? b.min[0] : b.max[0];
	out[2] = dir[2] <= 0.0f ? b.min[2] : b.max[2];
	out[1] = b.min[1];
	// |dx| > 2 |dz|: centred along z; |dz| > 2 |dx|: centred along x. Retail bug A3: the x branch
	// tested |dx| > 2 |dz| again and could never run; fixed
	if(std::fabs(dir[0]) > 2.0f * std::fabs(dir[2]))
		out[2] = (b.min[2] + b.max[2]) * 0.5f;
	else if(std::fabs(dir[2]) > 2.0f * std::fabs(dir[0]))
		out[0] = (b.min[0] + b.max[0]) * 0.5f;
	float push = unit_size * 0.25f;
	for(int i = 0; i < 3; i++)
		out[i] += dir[i] * push;
	return true;
}

float aiWanderWaitSeconds(bool stationary, int mobility, bool rand_move, float roll) {
	if(stationary) {
		float t = 10.0f + 20.0f * roll;
		return rand_move ? t * 0.1f : t;
	}
	return 20.0f - 2.0f * float(mobility);
}

float aiWanderWaitSeconds(bool stationary, int mobility, bool rand_move, float roll, float pause) {
	if(!stationary && pause != 0.0f)
		return pause;
	return aiWanderWaitSeconds(stationary, mobility, rand_move, roll);
}

AIWanderStep aiControllerStep(const float v[3], int mobility, bool in_working_zone) {
	float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if(std::fabs(v[1]) > 1.0f)
		return {float(mobility) * 0.1f, 1.0f};
	float step = in_working_zone ? float(mobility) * (1.0f / 9.0f) * len : len;
	if(len >= 5.0f && v[1] <= 1.0f && mobility < 9) {
		float go = step <= len ? step : len;
		return {float(mobility) * 0.1f, len > 0.0f ? go / len : 0.0f};
	}
	return {1.0f, 1.0f};
}

int aiNextWaypoint(const int *next_list, int count, float roll) {
	if(count <= 0)
		return -1;
	int n = count;
	int pick = int(roll * float(n));
	return next_list[std::clamp(pick, 0, n - 1)];
}

bool aiSwapsHands(bool active_usable, bool other_usable, float active_range_tiles,
				  float other_range_tiles, float rand01) {
	if(!active_usable && other_usable)
		return true;
	if(active_range_tiles < 5.0f && other_usable)
		return other_range_tiles > 5.0f || rand01 < 0.3f;
	return false;
}

int aiGeneralModeThreshold(float rand_a, float rand_b) {
	int b = rand_a < 0.1f ? 0 : 1;
	int k = int(rand_b * rand_b * -3.0f); // __ftol truncates
	return b - k;
}

float aiBurstFireTerm(int relation, int hit_chance) {
	return float(relation) * -0.1f * float(hit_chance);
}

bool aiZoneAllowsMove(bool never_leave, bool ignore_zone, bool has_zone, const float zone_min[3],
					  const float zone_max[3], const float dest[3]) {
	if(!never_leave || ignore_zone || !has_zone)
		return true;
	for(int i = 0; i < 3; i++)
		if(dest[i] < zone_min[i] || dest[i] >= zone_max[i])
			return false;
	return true;
}

AiFireChance aiFireChanceKind(bool spray, bool burst, bool radius, bool is_target) {
	// "Radius" replaces the mode's spread name (0x5218a3)
	if(radius)
		return AiFireChance::full;
	if(spray)
		return AiFireChance::spray;
	if(burst && is_target)
		return AiFireChance::full;
	return AiFireChance::bystander;
}

bool aiTargetUpdateDropsTarget(bool flag_21b, float rand01, bool attack_floor) {
	return flag_21b && rand01 >= 0.5f && !attack_floor;
}

float aiTargetScore(float dist_tiles, int alignment, float threat_record, bool kill_unit_tag,
					bool visible) {
	// A8 fixed: a Kill Unit target scores whatever the alignment (retail: hostile ones only)
	if(alignment >= 0 && !kill_unit_tag)
		return 0.0f;
	float score = threat_record * 0.1f * (1.0f / 3.0f) + (1.0f - dist_tiles * (1.0f / 30.0f)) * 0.5f +
				  (0.5f - float(alignment) * 0.05f);
	if(kill_unit_tag)
		score += 10.0f;
	return visible ? score : score * 0.25f;
}

int retailRadiationLevel(int rads) {
	if(rads < 100)
		return 0;
	if(rads < 200)
		return 1;
	if(rads < 400)
		return 2;
	if(rads < 600)
		return 3;
	return rads > 999 ? 5 : 4;
}

RetailRadiationPenalty retailRadiationPenalty(int level) {
	// 0x8a9110: {ST, PE, EN, CH, IN, AG, LK, healRate} per level. Retail bug S6: 0x57bb50 never
	// applied the 7th column (LK -5 / -15 / -20 at levels 3..5); fixed: it lowers Luck.
	static const int table[6][8] = {{0, 0, 0, 0, 0, 0, 0, 0},		{-1, 0, 0, 0, 0, 0, 0, 0},
									{-1, 0, 0, 0, 0, -1, 0, -3},	{-2, 0, -1, 0, 0, -2, -5, -5},
									{-4, -3, -3, -3, -1, -5, -15, -10}, {-6, -5, -5, -5, -3, -6, -20, -10}};
	level = std::clamp(level, 0, 5);
	RetailRadiationPenalty out = {};
	for(int i = 0; i < 7; i++)
		out.special[i] = table[level][i];
	out.heal_rate = table[level][7];
	return out;
}

// --- ai15 ----------------------------------------------------------------------------------

const char *retailAttackFlagKey(int flags) {
	// 0x624d37..0x62504d: tested from bit 0 up, the first set one wins.
	// Retail bug U2: retail asked for "CombatBadWeapon" / "CombatBadStats" / "CombatTooInjured" /
	// "CombatTooClose", which combat.txt does not have; fixed: the CombatFail* keys combat.txt
	// defines for them.
	static const char *const keys[] = {"CombatFailIsBlocked", "CombatFailIsDead",
									   "CombatFailBadWeapon",	 "CombatFailBadAmmo",
									   "CombatFailBadRange",	 "CombatFailBadTarget",
									   "CombatFailBadSequence", "CombatFailBadAP",
									   "CombatFailBadStats",	 "CombatFailTooInjured",
									   "CombatFailTooClose"};
	for(int bit = 0; bit < 11; bit++)
		if(flags & (1 << bit))
			return keys[bit];
	return nullptr;
}

int retailAttackCheckFlags(const RetailAttackState &st) {
	int flags = 0;
	if(st.line_blocked)
		flags |= attack_blocked;
	if(!st.target_alive)
		flags |= attack_target_dead;
	if(retailAttackBadWeapon(st.is_weapon, st.mode_enabled, st.can_use))
		flags |= attack_bad_weapon;
	if(st.is_weapon && st.mode_enabled) {
		if(!st.has_ammo)
			flags |= attack_bad_ammo;
		if(st.out_of_range)
			flags |= attack_bad_range;
		if(st.ap_short)
			flags |= attack_bad_ap;
		if(st.too_close)
			flags |= attack_too_close;
	}
	if(st.target_is_self || st.target_is_own_vehicle)
		flags |= attack_bad_target;
	if(st.climbing || (!st.skip_ready && !st.ready))
		flags |= attack_bad_sequence;
	if(st.arms_crippled || st.knocked_out)
		flags |= attack_too_injured;
	return flags;
}

bool retailSentryWeaponReady(bool can_use, int attack_flags, bool reload_found) {
	if(!can_use)
		return false;
	if(attack_flags & attack_bad_sequence)
		return false;
	if(attack_flags & attack_bad_ammo)
		return reload_found;
	return true;
}

RetailHandSwap retailSentryHandSwap(bool active_ready, bool own_turn, int active_hand,
									bool active_is_weapon, bool other_ready) {
	if(active_ready || !own_turn || active_hand != 0 || !active_is_weapon)
		return RetailHandSwap::keep;
	return other_ready ? RetailHandSwap::swap : RetailHandSwap::swap_back;
}

RetailSentrySearch retailSentrySearch(int mode, bool armed, int commanded, bool commanded_ok,
									  const std::vector<RetailSentryUnit> &attackers,
									  const std::vector<RetailSentryUnit> &enemies) {
	RetailSentrySearch out;
	if(commanded_ok) {
		out.target = commanded;
		out.found = true;
		return out;
	}
	bool off = mode == 0 && !armed, defensive = mode == 1 && !armed;
	if(off)
		return out;
	// retail bug A15 fixed: the nearest unit the think can shoot, else the nearest one
	auto nearest = [](const std::vector<RetailSentryUnit> &units, bool by_gap, bool skip_hidden) {
		int target = -1;
		bool target_ready = false;
		float best = 3.4028235e38f;
		for(auto &unit : units) {
			if(!unit.alive || !unit.visible || (skip_hidden && unit.hidden_turret))
				continue;
			float d = by_gap ? unit.gap * unit.gap : unit.dist_sq;
			if(target_ready && !unit.ready)
				continue;
			if((unit.ready && !target_ready) || d < best) {
				best = d;
				target = unit.id;
				target_ready = unit.ready;
			}
		}
		return target;
	};
	if(defensive) {
		out.target = nearest(attackers, true, false);
		if(out.target != -1) {
			out.found = true;
			return out;
		}
	}
	out.target = nearest(enemies, false, true);
	if(out.target == -1)
		return out;
	out.found = true;
	if(defensive) {
		out.alert = true;
		out.target = -1;
	}
	return out;
}

float retailSentryAttackerKeepRange(float weapon_range) {
	return std::sqrt(std::min(weapon_range * weapon_range, 1600.0f));
}

RetailSentryShot retailSentryShot(int flags, int chance, int threshold, bool is_commanded,
								  bool commanded_alive, float range, float gap,
								  bool commanded_seen) {
	// retail bug A19 fixed: an unseen commanded target is walked up to
	if(is_commanded && !commanded_seen)
		return RetailSentryShot::pursue;
	if(flags & attack_bad_range) {
		if(!is_commanded)
			return RetailSentryShot::none;
	} else if(!commanded_alive && chance < threshold) {
		return RetailSentryShot::none;
	}
	if(range < 3.0f) // 0x53e4c9: melee reach, the range flag is dropped
		flags &= ~attack_bad_range;
	if(is_commanded) {
		chance = 100;
		if(range < 5.0f && range < gap) // 0x53e58d: walk up to the commanded target
			return RetailSentryShot::pursue;
	}
	if(flags == 0 && chance >= threshold)
		return RetailSentryShot::fire;
	return RetailSentryShot::face;
}

AiReactionFire aiReactionFireStep(float ap, bool is_weapon, bool has_ammo, bool can_use,
								  bool target_ok, int attack_flags) {
	if(ap < 1.0f)
		return AiReactionFire::disarm;
	if(!is_weapon || !has_ammo || !can_use || !target_ok || attack_flags != 0)
		return AiReactionFire::hold;
	return AiReactionFire::fire;
}


int retailEncounterTeam(const char *align, int &next_critter_team) {
	auto is = [align](const char *name) {
		for(int n = 0;; n++) {
			char a = align ? (char)std::tolower((unsigned char)align[n]) : 0;
			if(a != name[n])
				return false;
			if(!a)
				return true;
		}
	};
	if(is("good"))
		return 1;
	if(is("bad"))
		return 2;
	if(is("critter"))
		return std::min(next_critter_team++, 8);
	return 0;
}

bool retailCommandApproaches(float tiles) { return tiles < 3.0f && tiles > 0.5f; }

bool retailCommandRun(int run_mode, bool shift, bool standing, bool sneaking, bool silent_running) {
	bool run = shift != (run_mode == 2);
	if(!run && run_mode == 1 && standing && (!sneaking || silent_running))
		run = true;
	return run;
}

float retailMoveWalkFraction(float ap, float move_cost, float reserve) {
	float budget = ap - std::max(reserve, 0.0f);
	if(move_cost <= 0.0f || budget >= move_cost)
		return 1.0f;
	return budget > 0.0f ? budget / move_cost : 0.0f;
}

float retailAddAP(float ap, float delta, float max_ap) {
	float v = std::min(ap + delta, max_ap);
	return v < 0.05f ? 0.0f : v;
}

float retailMoveStepCost(float tiles, int stance, bool climb, bool tunnel_rat, int bonus_move) {
	if(climb)
		stance = retail_move_climb;
	else if(stance == 2 && tunnel_rat)
		stance = 0;
	float cost = std::max(0.0f, tiles) * retailMoveAPPerTile(stance);
	if(bonus_move > 0)
		cost /= 1.0f + 0.2f * float(bonus_move);
	return cost;
}

bool retailOverwatchArms(float ap, float max_ap) { return max_ap > 0.0f && ap + 0.01f >= max_ap; }

float retailTurnGroupUnitKey(int perception, float ap, float max_ap) {
	return max_ap > 0.0f ? float(perception) * (ap / max_ap) : 0.0f;
}

std::vector<int> retailTurnGroupOrder(const float *keys, int count) {
	std::vector<int> order(count);
	for(int i = 0; i < count; i++)
		order[i] = i;
	// 0x510a90 / 0x510310: insertion; a group moves in front of every group with a lower key
	std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return keys[a] > keys[b]; });
	return order;
}

int retailLeftoverApAC(float ap) { return ap > 0.0f ? int(ap) : 0; }

RetailMoveStep retailMoveStep(float ap, float max_ap, float step_cost, float reserve) {
	RetailMoveStep out;
	out.ap = ap;
	if(reserve > 0.0f && ap - step_cost < reserve) {
		out.walk = false;
		return out;
	}
	out.ap = retailAddAP(ap, -step_cost, std::max(max_ap, ap));
	out.walk = out.ap > 0.0f;
	return out;
}

int retailMoveCursorAP(float ap, float move_cost, bool has_path) {
	if(!has_path)
		return -1;
	float cost = move_cost + 0.01f; // 0x809548
	if(!(cost <= ap))
		return -1;
	// __ftol truncates; both values are >= 0 here
	return int(ap) - int(ap - cost);
}

float retailCommandDelayMax(int max_ap) { return float(15 - max_ap) * 0.04f + 0.1f; }

float retailCommandDelay(int max_ap, int rand15) {
	// 0x7084b0 on the x87 stack: min + (max - min) * (rand15 * 3.0518e-5f), compared (x87) with
	// the float 0.07 and stored as a float
	double hi = retailCommandDelayMax(max_ap);
	double r = hi * (double(rand15) * double(3.0518000130541623e-05f));
	if(!(r > double(retail_world_frame_seconds)))
		return 0.0f;
	return float(r);
}

int retailRand15(unsigned &state) {
	state = state * 0x343fdu + 0x269ec3u;
	return int((state >> 16) & 0x7fff);
}

}
