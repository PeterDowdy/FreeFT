// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/character_rules.h"
#include "game/retail_effects.h"

#include "game/single_player_mode.h"
#include "sys/locale.h"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace game {

namespace {

	using DT = RetailDamageType;

	// Racial modifiers: exe 0x6083b0-0x608601; stat ranges: tables/races.txt statbase_*
	// thresh/resist order: normal, energy, fire, gas, explode, electrical
	const RetailRaceRules s_races[] = {
		{RetailRace::human, "human", 15, 3, 0, 0, 0, 0, false,
		 {0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 10},
		 {1, 1, 1, 1, 1, 1, 1}, {5, 5, 5, 5, 5, 5, 5}, {10, 10, 10, 10, 10, 10, 10}},
		{RetailRace::ghoul, "ghoul", 10, 4, 0, 0, 40, 10, false,
		 {0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 10},
		 {1, 4, 1, 1, 2, 1, 5}, {3, 8, 5, 4, 6, 4, 7}, {6, 14, 10, 9, 13, 8, 13}},
		{RetailRace::mutant, "mutant", 25, 4, 0, 6, 20, 20, false,
		 {5, 2, 5, 5, 3, 2}, {25, 10, 15, 30, 10, 10},
		 {5, 1, 4, 1, 1, 1, 1}, {8, 5, 6, 5, 3, 3, 5}, {13, 10, 12, 8, 8, 8, 10}},
		{RetailRace::deathclaw, "deathclaw", 30, 4, 0, 3, 10, 0, false,
		 {5, 3, 0, 5, 2, 2}, {15, 10, 0, 25, 10, 10},
		 {6, 5, 1, 1, 1, 6, 1}, {8, 7, 5, 1, 1, 9, 4}, {14, 12, 13, 3, 4, 16, 10}},
		{RetailRace::robot, "robot", 0, retail::never_perk_rate, 5, 0, 100, 100, true,
		 {16, 4, 20, 0, 4, 0}, {50, 15, 55, 100, 15, -50},
		 {7, 7, 7, 1, 1, 1, 5}, {7, 7, 7, 1, 5, 5, 5}, {12, 12, 12, 1, 12, 12, 5}},
		{RetailRace::dog, "dog", 8, 2, 0, 0, 0, 0, false,
		 {0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 10},
		 {1, 4, 1, 1, 1, 1, 1}, {3, 7, 3, 3, 2, 7, 5}, {7, 14, 6, 5, 3, 15, 10}},
	};

	string lowerStr(const string &s) {
		string out = s;
		for(auto &c : out)
			c = char(std::tolower((unsigned char)c));
		return out;
	}

	int &specialRef(SoldierRPG &rpg, int idx) {
		switch(idx) {
		case 0: return rpg.str;
		case 1: return rpg.per;
		case 2: return rpg.end;
		case 3: return rpg.cha;
		case 4: return rpg.intel;
		case 5: return rpg.agi;
		default: return rpg.lck;
		}
	}

	enum { S, P, E, C, I, A, L };
	enum Sk {
		small_guns, big_guns, energy_weapons, unarmed, melee, throwing, first_aid, doctor, sneak,
		lockpick, steal, traps, science, repair, pilot, barter, gambling, outdoorsman
	};
}

namespace retail {

	RetailRace raceFromString(const string &race) {
		string r = lowerStr(race);
		if(r.find("ghoul") != string::npos)
			return RetailRace::ghoul;
		if(r.find("mutant") != string::npos)
			return RetailRace::mutant;
		if(r.find("deathclaw") != string::npos)
			return RetailRace::deathclaw;
		if(r.find("robot") != string::npos || r.find("bot") != string::npos)
			return RetailRace::robot;
		if(r.find("dog") != string::npos || r.find("wolf") != string::npos)
			return RetailRace::dog;
		return RetailRace::human;
	}

	const RetailRaceRules &raceRules(RetailRace race) {
		for(const auto &rr : s_races)
			if(rr.race == race)
				return rr;
		return s_races[0];
	}

	const RetailRaceRules &raceRules(const string &race) { return raceRules(raceFromString(race)); }

	int xpForLevel(int level) {
		// exe table @0x4a3e74 for levels 1..15
		static const int s_table[15] = {0,	   1000,  2000,	 4000,	 7000,	 10000,	 15000, 20000,
										30000, 45000, 60000, 80000, 100000, 130000, 170000};
		level = clamp(level, 1, max_level);
		if(level <= 15)
			return s_table[level - 1];
		// Beyond 15: 170000 * 1.25^(L-15), truncated to two significant digits (exe 0x607a90)
		double v = 170000.0 * std::pow(1.25, double(level - 15));
		long long iv = (long long)v;
		long long p = 1;
		while(iv / p >= 100)
			p *= 10;
		long long out = (iv / p) * p;
		return int(min(out, 1000000000LL));
	}

	int levelForXP(int xp) {
		int level = 1;
		while(level < max_level && xp >= xpForLevel(level + 1))
			level++;
		return level;
	}

	int skillBase(int skill, const int sp[7]) {
		// exe 0x60f320 (constants @0x60830e)
		switch(skill) {
		case small_guns: return 5 + 4 * sp[A];
		case big_guns: return 2 * sp[A];
		case energy_weapons: return 2 * sp[A];
		case unarmed: return 30 + 2 * (sp[S] + sp[A]);
		case melee: return 20 + 2 * (sp[S] + sp[A]);
		case throwing: return 4 * sp[A];
		case first_aid: return 30 + 2 * (sp[P] + sp[I]);
		case doctor: return sp[P] + sp[I];
		case sneak: return 3 * sp[A];
		case lockpick: return 10 + sp[P] + sp[A];
		case steal: return 3 * sp[A];
		case traps: return 10 + sp[P] + sp[A];
		case science: return 4 * sp[I];
		case repair: return 3 * sp[I];
		case pilot: return 2 * (sp[P] + sp[A]);
		case barter: return 4 * sp[C];
		case gambling: return 3 * sp[L] + 2 * sp[I];
		case outdoorsman: return 2 * (sp[E] + sp[I]);
		}
		return 0;
	}

	int skillPointCost(int cur) {
		if(cur < 100)
			return 1;
		if(cur < 125)
			return 2;
		if(cur < 150)
			return 3;
		if(cur < 175)
			return 4;
		if(cur < 200)
			return 5;
		return 6;
	}

	int hpPerLevel(int end, bool brutish_hulk, int lifegiver_ranks) {
		// exe 0x607be9..0x607c35
		int hp = 3 + end / 2;
		if(brutish_hulk)
			hp *= 2;
		return hp + 4 * lifegiver_ranks;
	}

	static const char *s_rank_names[rank_count] = {
		"Civilian",			"Initiate",			 "Senior Initiate", "Squire",		 "Senior Squire",
		"Junior Knight",	"Knight",			 "Senior Knight",	"Knight Commander", "Junior Paladin",
		"Paladin",			"Paladin Commander", "Paladin Lord",	"General",
	};

	const char *rankName(int idx) { return s_rank_names[clamp(idx, 0, rank_count - 1)]; }

	int rankIndex(const string &name) {
		for(int i = 0; i < rank_count; i++)
			if(name == s_rank_names[i])
				return i;
		return -1;
	}

	int playerRankIndex(int cha, int missions, int rep, int brown_noser) {
		// 0x56cb13..0x56cba4. C++ '/' truncates toward zero like the exe's cdq/sar pairs.
		int rep_bonus = clamp(rep / 300, -3, 3);
		int rank = (cha / 2 + missions + rep_bonus - 1) / 2 + brown_noser;
		return clamp(rank, 1, rank_count - 1);
	}

	void firstAidHealRange(int skill, int healer_ranks, bool crit, int &out_min, int &out_max) {
		int a = max(0, skill) * 35 / 100;
		out_min = a * 75 / 100 + 4 * healer_ranks;
		out_max = a * 125 / 100 + 4 * healer_ranks;
		if(crit)
			out_min *= 2, out_max *= 2;
	}

	void doctorHealRange(int skill, int healer_ranks, int &out_min, int &out_max) {
		int a = max(0, skill) * 35 / 100;
		out_min = a + 4 * healer_ranks;
		out_max = a * 166 / 100 + 4 * healer_ranks;
	}

	void vehicleRepairRange(int skill, int &out_min, int &out_max) {
		int a = skill * 35 / 100;
		out_min = a * 200 / 100;
		out_max = a * 350 / 100;
	}

	int healRoll(int min_hp, int max_hp, int heal_rate, float u1, float u2) {
		int p = max(0, 10 * heal_rate - 10);
		min_hp += min_hp * p / 100;
		max_hp += max_hp * p / 100;
		double n = std::sqrt(-2.0 * std::log(std::clamp(double(u1), 1e-6, 1.0))) *
				   std::cos(3.14159265358979 * double(u2));
		double v = double(min_hp) + double(max_hp - min_hp) * (0.5 + n / 8.0);
		v = std::clamp(v, double(min_hp), double(max_hp));
		return int(v);
	}

	int recruitRankIndex(int esh_rank, int missions, int brown_noser) {
		// 0x56cc19..0x56cc75: _ftol(rank + missionscom * 0.5)
		int rank = int(double(esh_rank) + double(missions) * 0.5) + brown_noser;
		return clamp(rank, 1, rank_count - 1);
	}

	int recruitTierRankIndex(int tier) {
		// Initiate, Senior Initiate, Squire, Knight, Paladin, Paladin Commander
		static const int s_tier_rank[6] = {1, 2, 3, 6, 10, 11};
		return s_tier_rank[clamp(tier, 0, 5)];
	}

	const char *reputationTitle(int rep) {
		// 0x6300b0 over the table at 0x8a8f68 (positive: first rep > threshold; zero and
		// negative: last rep <= threshold). Names from locale/game/misc.txt.
		if(rep > 0) {
			if(rep > 1000)
				return "Savior Of The Wasteland";
			if(rep > 600)
				return "Guardian Of The Wastes";
			if(rep > 300)
				return "Shield Of Hope";
			if(rep > 100)
				return "Defender";
			return "Warrior";
		}
		if(rep <= -1000)
			return "Demon Spawn";
		if(rep <= -600)
			return "Scourge Of The Wastes";
		if(rep <= -300)
			return "Sword Of Despair";
		if(rep <= -100)
			return "Betrayer";
		return "Warrior";
	}

	void traitModifiers(const string &t, int sd[7], int kd[num_skills]) {
		// exe 0x608607..0x6088b2
		if(t == "Bruiser")
			sd[S] += 2;
		else if(t == "Small Frame")
			sd[A] += 1;
		else if(t == "One Hander") {
			kd[small_guns] += 10;
			kd[unarmed] += 10;
			kd[throwing] += 10;
			kd[big_guns] -= 30;
		} else if(t == "Good Natured") {
			for(int k : {small_guns, big_guns, energy_weapons, unarmed, melee, throwing})
				kd[k] -= 10;
			for(int k : {first_aid, doctor, barter})
				kd[k] += 20;
		} else if(t == "Night Person") {
			// Retail: +1 PE/IN at night, -1 by day; the day switch is SinglePlayerMode::updateNightPerson
			sd[P] += 1;
			sd[I] += 1;
		} else if(t == "Gifted") {
			for(int i = 0; i < 7; i++)
				sd[i] += 1;
			for(int k = 0; k < num_skills; k++)
				kd[k] -= 10;
		} else if(t == "Tech Wizard") {
			sd[P] -= 1;
			for(int k : {science, repair, lockpick})
				kd[k] += 20;
		} else if(t == "Ham Fisted") {
			for(int k : {first_aid, doctor, steal, traps, science, repair})
				kd[k] -= 10;
		} else if(t == "Domesticated") {
			sd[I] += 2;
		} else if(t == "EMP Shielding") {
			sd[A] -= 2;
		}
	}

}

int retailPerkRank(const SoldierRPG &rpg, const char *perk) {
	int n = 0;
	for(const auto &p : rpg.perks)
		if(p == perk)
			n++;
	return n;
}

string retailStatRatingWord(int value) {
	static const char *s_fallback[10] = {"V. Bad", "Bad",	  "Poor",	   "Fair",		"Average",
										 "Good",   "V. Good", "Great", "Excellent", "Heroic"};
	int v = clamp(value, 1, 10);
	return locale::get(format("stat_rate%", v).c_str(), s_fallback[v - 1]);
}

bool retailHasTrait(const SoldierRPG &rpg, const char *trait) {
	for(const auto &t : rpg.traits)
		if(t == trait)
			return true;
	return false;
}

void retailSpecial(const SoldierRPG &rpg, int out[7]) {
	int v[7] = {rpg.str, rpg.per, rpg.end, rpg.cha, rpg.intel, rpg.agi, rpg.lck};
	for(int i = 0; i < 7; i++)
		out[i] = v[i];
}

void retailBaseSpecial(const SoldierRPG &rpg, int out[7]) {
	retailSpecial(rpg, out);
	int sd[7] = {}, kd[retail::num_skills] = {};
	for(const auto &t : rpg.traits)
		retail::traitModifiers(t, sd, kd);
	for(int i = 0; i < 7; i++)
		out[i] -= sd[i];
}

int retailLevelHP(const SoldierRPG &rpg) {
	if(rpg.level_hp >= 0)
		return rpg.level_hp;
	// Old saves: estimate from current stats
	return max(0, rpg.level - 1) *
		   retail::hpPerLevel(rpg.end, retailPerkRank(rpg, "Brutish Hulk") > 0, 0);
}

RetailDerivedStats retailDerivedStats(const SoldierRPG &rpg) {
	const auto &race = retail::raceRules(rpg.race);
	auto rank = [&](const char *p) { return retailPerkRank(rpg, p); };
	auto trait = [&](const char *t) { return retailHasTrait(rpg, t); };

	RetailDerivedStats d;
	// exe 0x6088d0..0x608c8c
	d.max_hp = race.hp_base + rpg.str + 2 * rpg.end + retailLevelHP(rpg);
	d.carry_weight = 25 + 25 * rpg.str + 50 * rank("Strong Back") + 50 * rank("Pack Rat") -
					 (trait("Small Frame") ? 50 : 0);
	d.max_ap = retail::baseActionPoints(rpg.agi) - (trait("Bruiser") ? 2 : 0) + rank("Action Boy");

	bool fast_metab = trait("Fast Metabolism");
	if(race.fixed_resists) {
		d.rad_resist = race.rad_resist;
		d.poison_resist = race.poison_resist;
	} else {
		d.rad_resist = (fast_metab ? 0 : 2 * rpg.end) + race.rad_resist +
					   15 * rank("Rad Resistance") + (trait("Glowing One") ? 35 : 0) +
					   10 * rank("Tough Hide");
		d.poison_resist = (fast_metab ? 0 : 5 * rpg.end) + race.poison_resist +
						  25 * rank("Snakeater") + 10 * rank("Tough Hide");
	}

	d.armor_class = (trait("Kamikaze") ? 0 : rpg.agi) + 5 * rank("Dodger") +
					(trait("Vat Skin") ? 10 : 0) + 15 * rank("Tough Hide");
	d.crit_chance = rpg.lck + (trait("Finesse") ? 10 : 0) + 5 * rank("More Criticals");
	d.heal_rate = 1 + max(0, (rpg.end - 3) / 3) + (fast_metab ? 2 : 0) +
				  2 * rank("Faster Healing") + 2 * rank("Cancerous Growth");
	int melee_str = trait("Domesticated") ? rpg.str - 10 : rpg.str - 6;
	d.melee_damage =
		1 + max(0, melee_str) + (trait("Heavy Handed") ? 4 : 0) + 2 * rank("Bonus HtH Damage");
	d.bonus_damage = race.bonus_damage + (trait("Finesse") ? -25 : 0) + (trait("Kamikaze") ? 25 : 0);

	d.skill_rate = 5 + 2 * rpg.intel + race.skill_rate_bonus + (trait("Skilled") ? 5 : 0) -
				   (trait("Gifted") ? 5 : 0) + 2 * rank("Educated");
	if(race.perk_rate >= retail::never_perk_rate)
		d.perk_rate = retail::never_perk_rate;
	else
		d.perk_rate = max(1, race.perk_rate + (trait("Skilled") ? 1 : 0) -
								 (trait("Fear the Reaper") ? 1 : 0) - rank("Divine Favor"));

	for(int t = 0; t < retail_damage_type_count; t++) {
		d.thresh[t] = race.thresh[t];
		d.resist[t] = race.resist[t];
	}
	d.resist[(int)RetailDamageType::normal] += 10 * rank("Toughness");
	if(trait("Tight Nuts"))
		for(int t = 0; t < (int)RetailDamageType::electrical; t++)
			d.thresh[t] += 5;
	if(trait("EMP Shielding"))
		d.resist[(int)RetailDamageType::electrical] += 30;
	for(int t = 0; t < retail_damage_type_count; t++) {
		d.resist[t] += 10 * rank("Tough Hide");
		if(t != (int)RetailDamageType::fire)
			d.resist[t] += 15 * rank("Hide of Scars");
	}
	applyTimedEffects(rpg, d); // retail chem stages, withdrawal, armour Effect attribs
	return d;
}

void retailPerkSkillBonus(const string &p, int kd[retail::num_skills]) {
	// Flat skill effects from the perk table (effect-stat/effect-amount) and locale text
	if(p == "Survivalist")
		kd[outdoorsman] += 25;
	else if(p == "Ranger")
		kd[outdoorsman] += 15;
	else if(p == "Gambler")
		kd[gambling] += 20;
	else if(p == "Harmless")
		kd[steal] += 20;
	else if(p == "Living Anatomy")
		kd[doctor] += 10;
	else if(p == "Salesman")
		kd[barter] += 20;
	else if(p == "Negotiator")
		kd[barter] += 20;
	else if(p == "Stunt Man")
		kd[pilot] += 10;
	else if(p == "Mr. Fixit") {
		kd[repair] += 10;
		kd[science] += 10;
	} else if(p == "Medic") {
		kd[first_aid] += 10;
		kd[doctor] += 10;
	} else if(p == "Master Thief") {
		kd[steal] += 15;
		kd[lockpick] += 15;
	} else if(p == "Thief") {
		for(int k : {sneak, lockpick, steal, traps})
			kd[k] += 10;
	}
}

void retailInitSkills(SoldierRPG &rpg) {
	int sp[7];
	retailSpecial(rpg, sp);
	int sd[7] = {}, kd[retail::num_skills] = {};
	for(const auto &t : rpg.traits)
		retail::traitModifiers(t, sd, kd);
	for(const auto &p : rpg.perks)
		retailPerkSkillBonus(p, kd);
	if(retailHasTrait(rpg, "Ham Fisted") &&
	   std::find(rpg.tag_skills.begin(), rpg.tag_skills.end(), (int)unarmed) == rpg.tag_skills.end())
		rpg.tag_skills.push_back((int)unarmed);
	for(int k = 0; k < retail::num_skills; k++) {
		bool tagged =
			std::find(rpg.tag_skills.begin(), rpg.tag_skills.end(), k) != rpg.tag_skills.end();
		rpg.skills[k] =
			clamp(retail::skillBase(k, sp) + (tagged ? retail::tag_bonus : 0) + kd[k], 0,
				  retail::skill_cap);
	}
}

int retailSkillBaseline(const SoldierRPG &rpg, int skill) {
	if(skill < 0 || skill >= retail::num_skills)
		return 0;
	int sp[7];
	retailSpecial(rpg, sp);
	int sd[7] = {}, kd[retail::num_skills] = {};
	for(const auto &t : rpg.traits)
		retail::traitModifiers(t, sd, kd);
	for(const auto &p : rpg.perks)
		retailPerkSkillBonus(p, kd);
	bool tagged =
		std::find(rpg.tag_skills.begin(), rpg.tag_skills.end(), skill) != rpg.tag_skills.end() ||
		(skill == (int)unarmed && retailHasTrait(rpg, "Ham Fisted"));
	return clamp(retail::skillBase(skill, sp) + (tagged ? retail::tag_bonus : 0) + kd[skill], 0,
				 retail::skill_cap);
}

void retailRebaseSkills(SoldierRPG &rpg, const int old_special[7]) {
	int sp[7];
	retailSpecial(rpg, sp);
	for(int k = 0; k < retail::num_skills; k++) {
		int delta = retail::skillBase(k, sp) - retail::skillBase(k, old_special);
		if(delta != 0)
			rpg.skills[k] = clamp(rpg.skills[k] + delta, 0, retail::skill_cap);
	}
}

RetailLevelUp retailApplyLevelUp(SoldierRPG &rpg) {
	RetailLevelUp out;
	auto derived = retailDerivedStats(rpg);
	out.hp_gain = retail::hpPerLevel(rpg.end, retailPerkRank(rpg, "Brutish Hulk") > 0,
									 retailPerkRank(rpg, "Lifegiver"));
	if(rpg.level_hp < 0)
		rpg.level_hp = max(0, rpg.level - 2) * retail::hpPerLevel(rpg.end, false, 0);
	rpg.level_hp += out.hp_gain;
	out.sp_gain = max(0, derived.skill_rate);
	rpg.skill_points += out.sp_gain;
	// levSincePerk counter (exe 0x607bf9)
	rpg.levels_since_perk++;
	if(rpg.levels_since_perk >= derived.perk_rate) {
		rpg.levels_since_perk = 0;
		rpg.pending_perk_points++;
		out.perk = true;
	}
	return out;
}

}
