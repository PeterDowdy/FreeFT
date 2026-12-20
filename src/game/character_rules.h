// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

// Retail Fallout Tactics 1.27 character rules (catalogue §1), recovered from BOS.exe:
// race/trait modifiers @0x608300, SPECIAL->derived @0x6088d0, skill formulas @0x60f320,
// level-up @0x607b30, XP table @0x4a3e74; stat ranges from tables/races.txt.

#include "game/base.h"

namespace game {

struct SoldierRPG;

enum class RetailRace { human, ghoul, mutant, deathclaw, robot, dog };

// Damage type order used by retail Derived stats: normal, energy, fire, gas, explode, electrical
enum class RetailDamageType { normal, energy, fire, gas, explode, electrical, count };
constexpr int retail_damage_type_count = (int)RetailDamageType::count;

struct RetailRaceRules {
	RetailRace race;
	const char *id;
	int hp_base;
	int perk_rate;			// levels per perk (99 = never)
	int skill_rate_bonus;	// extra skill points per level
	int bonus_damage;		// % bonus damage
	int rad_resist;			// racial radiation resistance
	int poison_resist;		// racial poison resistance
	bool fixed_resists;		// robot: rad/poison resist are exactly the racial value (100)
	int thresh[retail_damage_type_count];
	int resist[retail_damage_type_count];
	int stat_min[7];
	int stat_median[7];
	int stat_max[7];
};

struct RetailDerivedStats {
	int max_hp = 0;
	int carry_weight = 0;
	int max_ap = 0;
	int rad_resist = 0;
	int poison_resist = 0;
	int armor_class = 0; // AG + perk/trait AC (armour not included)
	int crit_chance = 0;
	int heal_rate = 0;
	int melee_damage = 0;
	int bonus_damage = 0;
	int skill_rate = 0;
	int perk_rate = 0;
	int thresh[retail_damage_type_count] = {};
	int resist[retail_damage_type_count] = {};
};

namespace retail {

	constexpr int max_level = 50;
	constexpr int skill_cap = 300;
	constexpr int tag_bonus = 20;
	constexpr int never_perk_rate = 99;
	constexpr int num_skills = 18;

	RetailRace raceFromString(const string &race);
	const RetailRaceRules &raceRules(RetailRace race);
	const RetailRaceRules &raceRules(const string &race);

	// Experience needed to reach given level (level 1 = 0)
	int xpForLevel(int level);
	int levelForXP(int xp);

	// Base value of skill (SkillId order) derived from SPECIAL {S,P,E,C,I,A,L}
	int skillBase(int skill, const int special[7]);
	// Skill % gained per skill point bought
	inline int skillGainPerPoint(bool tagged) { return tagged ? 2 : 1; }
	// Skill points needed to raise a skill by one step (exe 0x60f9f0)
	int skillPointCost(int current_skill);

	inline int baseActionPoints(int agi) { return 5 + agi / 2; }
	int hpPerLevel(int end, bool brutish_hulk, int lifegiver_ranks);

	// Brotherhood ranks (exe @0x4a8f30): 0 Civilian, 1 Initiate ... 13 General
	constexpr int rank_count = 14;
	const char *rankName(int idx);
	int rankIndex(const string &name); // -1 if not a retail rank
	// Retail rank, computed live (BOS.exe Actor rank update 0x56cae0; FINDINGS R3.2):
	// the player's own character:
	//   clamp(trunc((trunc(CH/2) + missionscom + clamp(trunc(Rep/300), -3, 3) - 1) / 2)
	//         + Brown Noser, 1, 13)
	// any other unit (recruits): clamp(trunc(ESH Rank + missionscom * 0.5) + Brown Noser, 1, 13).
	int playerRankIndex(int charisma, int missions_completed, int reputation, int brown_noser);
	int recruitRankIndex(int esh_rank, int missions_completed, int brown_noser);

	// Retail skill roll (BOS.exe 0x60fd60): d100 = rand % 100 + 1 succeeds iff
	// d100 <= min(skill, 95), so even 100% fails on 96..100 (FINDINGS R3.7).
	inline bool skillRollSucceeds(int skill, int d100) { return d100 <= std::min(skill, 95); }
	// First Aid heal range (0x57a0aa): a = skill*35/100, [a*75/100, a*125/100] + 4 per Healer
	// rank, doubled on a "critical" roll. The roll's critical bit comes from an uninitialised
	// stack byte (0x60fdf0); every measured heal fits only the doubled range, so FreeFT treats
	// the bit as always set (crit = true): 0.6*skill on average, as measured.
	void firstAidHealRange(int skill, int healer_ranks, bool crit, int &out_min, int &out_max);
	// Doctor heal range (0x57ac7d): a = skill*35/100, [a, a*166/100] + 4 per Healer rank.
	void doctorHealRange(int skill, int healer_ranks, int &out_min, int &out_max);
	// Vehicle repair range (Vehicle::Repair 0x58bdda): a = skill*35/100, [a*200/100, a*350/100];
	// the amount is healRoll(min, max, 1, ..) + 1 (0x58e7b0).
	void vehicleRepairRange(int skill, int &out_min, int &out_max);
	// Vehicle vfunc +0x488 (0x588d00): broken, i.e. not drivable (vfunc +0x38c), while the
	// "Requires Repair Object" flag is set or HP < 20% of max (0x80c188 = 0.2).
	inline bool vehicleBroken(int hp, int max_hp, bool requires_repair) {
		return requires_repair || double(max_hp) * 0.2 > double(hp);
	}
	// Heal amount (0x56f720): both bounds raised by max(0, 10*HealingRate - 10)% of the target,
	// then v = min + (max-min)*(0.5 + n/8), n = sqrt(-2 ln u1) * cos(pi*u2) (0x708580),
	// clamped to [min, max] and truncated. u1, u2 in (0, 1].
	int healRoll(int min_hp, int max_hp, int target_heal_rate, float u1, float u2);
	// Natural healing (BOS.exe 0x4fc84e -> Actor 0x57c770): every 3 600 000 mission ms (1 real
	// hour = 3 game hours; 30 s in multiplayer) each living actor not owned by an AI player gets
	// t = elapsed / period (>= 1): HP += trunc((healRate + 0.5) * t), bandage counter (actor+0x285)
	// -= trunc(t + 0.5), not below 0.
	constexpr double natural_heal_period = 3600.0, natural_heal_period_mp = 30.0;
	inline int naturalHealHP(int heal_rate, double t) { return int((heal_rate + 0.5) * t); }
	// HP lost by 0x57c770 with a negative healRate: HP - trunc(HP + (healRate + 0.5) t), >= 0
	inline int naturalHealLoss(int hp, int heal_rate, double t) {
		double v = double(hp) + (heal_rate + 0.5) * t;
		return v >= double(hp) ? 0 : hp - int(v);
	}
	inline int naturalHealBandages(int bandages, double t) {
		return bandages > 0 ? std::max(0, bandages - int(t + 0.5)) : 0;
	}
	// Night Person by day: PE / IN 2 below the night value (+1 -> -1), within the SPECIAL clamp
	// [1, racial max + 2] (retail bug S14: retail added the +-1 after the clamp; fixed)
	inline int nightPersonDayValue(int night_value, int racial_max) {
		return std::clamp(night_value - 2, 1, racial_max + 2);
	}
	// Recruit tier (bunker_roster min_rank_idx 0..5) -> required rank index
	int recruitTierRankIndex(int tier);
	// Reputation title (exe @0x4a8f6c, lookup 0x2300b0)
	const char *reputationTitle(int reputation);

	// SPECIAL/skill modifiers granted by a trait
	void traitModifiers(const string &trait, int special_delta[7], int skill_delta[num_skills]);

}

// SoldierRPG-aware helpers
int retailPerkRank(const SoldierRPG &rpg, const char *perk);
bool retailHasTrait(const SoldierRPG &rpg, const char *trait);
// SPECIAL rating word: locale/game/stat.txt stat_rate<value> (retail_lab FINDINGS §16: 1 "V. Bad"
// ... 10 "Heroic", 1:1); values above 10 show "Heroic", below 1 "V. Bad".
string retailStatRatingWord(int value);
RetailDerivedStats retailDerivedStats(const SoldierRPG &rpg);
// HP gained from level-ups so far (stored per soldier; estimated for old saves)
int retailLevelHP(const SoldierRPG &rpg);
// Base SPECIAL (before trait modifiers)
void retailBaseSpecial(const SoldierRPG &rpg, int out[7]);
void retailSpecial(const SoldierRPG &rpg, int out[7]);

// Skill bonuses granted directly by perks (flat retail amounts)
void retailPerkSkillBonus(const string &perk, int skill_delta[retail::num_skills]);

// Recompute all skills from SPECIAL: base + tag bonus + trait & perk modifiers (no bought points)
void retailInitSkills(SoldierRPG &rpg);
// A skill's value without bought points (what retailInitSkills sets): SPECIAL formula + tag
// bonus + trait / perk modifiers.
int retailSkillBaseline(const SoldierRPG &rpg, int skill);
// After SPECIAL changed, shift skills by the change of their SPECIAL-derived base
void retailRebaseSkills(SoldierRPG &rpg, const int old_special[7]);

struct RetailLevelUp {
	int hp_gain = 0;
	int sp_gain = 0;
	bool perk = false;
};
// Applies a single retail level-up (exe 0x607b30) to rpg (level must already be incremented)
RetailLevelUp retailApplyLevelUp(SoldierRPG &rpg);

}
