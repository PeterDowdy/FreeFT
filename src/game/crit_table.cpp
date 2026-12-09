// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/crit_table.h"

#include <algorithm>

namespace game {

namespace {

// Fallout 1.27 6-zone x 6-tier Critical Hit Table:
// Zones: 0=Torso, 1=Head, 2=Eyes, 3=Arms, 4=Legs, 5=Groin
// Columns: { dmg_mult, armor_bypass, knockdown, knockout, blind, cripple_arm, cripple_leg, instant_kill, desc }
static constexpr CritResult s_crit_table[kCritZoneCount][kCritTierCount] = {
	// 0: Torso
	{
		{1.5f, 0.00f, false, false, false, false, false, false,
		 "Critical hit! Clean strike to the torso."},
		{1.5f, 0.50f, false, false, false, false, false, false,
		 "Critical hit! Torso shot bypasses armor."},
		{2.0f, 0.50f, true, false, false, false, false, false,
		 "Critical hit! Torso blast knocks target down."},
		{2.0f, 0.75f, true, false, false, false, false, false,
		 "Critical hit! Heavy torso impact bypasses armor and knocks target down."},
		{3.0f, 1.00f, true, false, false, false, false, false,
		 "Critical hit! Devastating torso strike bypasses all armor!"},
		{3.0f, 1.00f, true, false, false, false, false, true,
		 "Critical hit! Lethal strike straight through the vitals!"},
	},
	// 1: Head
	{
		{1.5f, 0.25f, false, false, false, false, false, false,
		 "Critical hit! Glancing critical blow to the head."},
		{2.0f, 0.50f, true, false, false, false, false, false,
		 "Critical hit! Head shot bypasses armor and knocks target down."},
		{2.0f, 0.50f, true, true, false, false, false, false,
		 "Critical hit! Concussive head shot knocks target out!"},
		{2.5f, 0.75f, true, true, false, false, false, false,
		 "Critical hit! Severe head trauma bypasses armor and knocks target out!"},
		{3.0f, 1.00f, true, true, true, false, false, false,
		 "Critical hit! Crushing skull hit blinds and knocks target out!"},
		{4.0f, 1.00f, true, true, true, false, false, true,
		 "Critical hit! Instant-kill headshot!"},
	},
	// 2: Eyes
	{
		{1.5f, 0.25f, false, false, true, false, false, false,
		 "Critical hit! Target blinded by eye strike."},
		{2.0f, 0.50f, false, false, true, false, false, false,
		 "Critical hit! Eye shot bypasses armor and blinds target!"},
		{2.5f, 0.75f, true, false, true, false, false, false,
		 "Critical hit! Blinding eye shot knocks target down!"},
		{3.0f, 0.75f, true, true, true, false, false, false,
		 "Critical hit! Piercing eye shot blinds and knocks target out!"},
		{3.5f, 1.00f, true, true, true, false, false, false,
		 "Critical hit! Devastating eye shot bypasses all armor!"},
		{4.0f, 1.00f, true, true, true, false, false, true,
		 "Critical hit! Lethal shot straight through the eyes!"},
	},
	// 3: Arms
	{
		{1.5f, 0.00f, false, false, false, false, false, false,
		 "Critical hit! Painful strike to the arm."},
		{1.5f, 0.25f, false, false, false, true, false, false,
		 "Critical hit! Target's arm is crippled!"},
		{2.0f, 0.50f, false, false, false, true, false, false,
		 "Critical hit! Armor bypassed and arm crippled!"},
		{2.0f, 0.75f, true, false, false, true, false, false,
		 "Critical hit! Arm shattered and target knocked down!"},
		{2.5f, 1.00f, true, false, false, true, false, false,
		 "Critical hit! Armor-piercing strike mangles the arm!"},
		{3.0f, 1.00f, true, true, false, true, false, false,
		 "Critical hit! Catastrophic arm wound knocks target out!"},
	},
	// 4: Legs
	{
		{1.5f, 0.00f, true, false, false, false, false, false,
		 "Critical hit! Leg swept out from under target."},
		{1.5f, 0.25f, true, false, false, false, true, false,
		 "Critical hit! Target's leg is crippled!"},
		{2.0f, 0.50f, true, false, false, false, true, false,
		 "Critical hit! Armor bypassed and leg crippled!"},
		{2.0f, 0.75f, true, false, false, false, true, false,
		 "Critical hit! Leg shattered, target sent sprawling!"},
		{2.5f, 1.00f, true, true, false, false, true, false,
		 "Critical hit! Devastating leg strike knocks target out!"},
		{3.0f, 1.00f, true, true, false, false, true, false,
		 "Critical hit! Catastrophic leg injury bypasses all armor!"},
	},
	// 5: Groin
	{
		{1.5f, 0.00f, false, false, false, false, false, false,
		 "Critical hit! Painful blow to the groin."},
		{1.5f, 0.25f, true, false, false, false, false, false,
		 "Critical hit! Groin strike doubles target over!"},
		{2.0f, 0.50f, true, false, false, false, false, false,
		 "Critical hit! Armor bypassed, target knocked down!"},
		{2.0f, 0.75f, true, true, false, false, false, false,
		 "Critical hit! Agonizing groin hit knocks target out!"},
		{2.5f, 1.00f, true, true, false, false, false, false,
		 "Critical hit! Brutal armor-bypassing groin strike!"},
		{3.0f, 1.00f, true, true, false, false, false, true,
		 "Critical hit! Fatal internal trauma from groin strike!"},
	},
};

}

const CritResult &critTableEntry(int aim_zone, int tier) {
	int z = std::clamp(aim_zone, 0, kCritZoneCount - 1);
	int t = std::clamp(tier, 0, kCritTierCount - 1);
	return s_crit_table[z][t];
}

int critRollToTier(int roll, int better_criticals_rank, bool heavy_handed) {
	int clamped_roll = std::clamp(roll, 0, 100);
	int rank = std::max(0, better_criticals_rank);
	int eff = clamped_roll + rank * 20 - (heavy_handed ? 30 : 0);

	if(eff < 20)
		return 0;
	if(eff < 40)
		return 1;
	if(eff < 60)
		return 2;
	if(eff < 80)
		return 3;
	if(eff < 95)
		return 4;
	return 5;
}

CritResult rollCritTable(int aim_zone, int roll, int better_criticals_rank, bool heavy_handed) {
	int tier = critRollToTier(roll, better_criticals_rank, heavy_handed);
	return critTableEntry(aim_zone, tier);
}

FumbleResult rollFumbleTable(int roll, bool jinxed) {
	int clamped_roll = std::clamp(roll, 0, 100);
	int eff = clamped_roll + (jinxed ? 25 : 0);

	if(eff < 20) {
		return {false, false, false, false, true,
				"Critical miss! Lost balance and forfeited the rest of the turn."};
	}
	if(eff < 40) {
		return {false, true, false, false, true,
				"Critical miss! Fumbled the shot and lost ammunition."};
	}
	if(eff < 60) {
		return {true, false, false, false, true, "Critical miss! Dropped weapon!"};
	}
	if(eff < 80) {
		return {false, true, true, false, true,
				"Critical miss! Weapon jammed and ammunition was lost!"};
	}
	if(eff < 95) {
		return {true, true, true, false, true,
				"Critical miss! Severe jam - dropped weapon and lost ammunition!"};
	}
	return {false, true, false, true, true, "Critical miss! Weapon backfired - hit yourself!"};
}

}
