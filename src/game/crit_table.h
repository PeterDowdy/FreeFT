// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

namespace game {

static constexpr int kCritZoneCount = 6; // 0:Torso, 1:Head, 2:Eyes, 3:Arms, 4:Legs, 5:Groin
static constexpr int kCritTierCount = 6; // 0..5 escalating severity tiers

struct CritResult {
	float dmg_mult = 1.0f;
	float armor_bypass = 0.0f;
	bool knockdown = false;
	bool knockout = false;
	bool blind = false;
	bool cripple_arm = false;
	bool cripple_leg = false;
	bool instant_kill = false;
	const char *desc = "";
};

struct FumbleResult {
	bool drop_weapon = false;
	bool lose_ammo = false;
	bool weapon_jam = false;
	bool self_hit = false;
	bool lose_turn = false;
	const char *desc = "";
};

// Direct access to the 6-zone x 6-tier Fallout 1.27 critical hit table.
// aim_zone and tier are clamped to [0, 5].
const CritResult &critTableEntry(int aim_zone, int tier);

// Converts a 0..100 roll into a 0..5 severity tier, adjusted by Better Criticals (+20/rank)
// and Heavy Handed (-30).
int critRollToTier(int roll, int better_criticals_rank = 0, bool heavy_handed = false);

// Rolls the Fallout 1.27 critical hit table for the given aim zone (0..5) and roll (0..100).
CritResult rollCritTable(int aim_zone, int roll, int better_criticals_rank = 0,
						 bool heavy_handed = false);

// Rolls the Fallout 1.27 critical miss (fumble) table for roll (0..100), scaled by Jinxed (+25).
FumbleResult rollFumbleTable(int roll, bool jinxed = false);

}
