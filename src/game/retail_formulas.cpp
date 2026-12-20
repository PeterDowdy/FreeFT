// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/retail_formulas.h"

#include "sys/locale.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#ifdef _WIN32
#include <string.h>
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

namespace game {

float retailKnockoverChance(float mode_mult, float target_chance) {
	return 100.0f * mode_mult * target_chance;
}

float retailStunAfterHit(float remaining_seconds, float damage) {
	return std::max(remaining_seconds, 0.0f) + std::max(damage, 0.0f);
}

float retailBlastFalloff(float distance, float radius) {
	float d = std::max(distance, 0.2f);
	if(radius <= 0.0f)
		return 1.2f;
	return std::clamp(1.2f - d / radius, 0.75f, 1.2f);
}

float retailBlastHitMult(int margin) {
	if(margin < -50)
		return 0.0f;
	if(margin <= 0)
		return float(margin + 75) / 100.0f;
	return 1.0f;
}

float retailSneakDetectRange(const SneakDetectParams &p) {
	if(p.sneak <= 0)
		return -1.0f;
	if(p.running && !p.silent_running)
		return -1.0f;
	float sneak = float(p.sneak);
	if(p.ghost && p.light < 0.6f)
		sneak *= 1.2f;
	float posture = p.posture == 1 ? 0.8f : p.posture == 2 ? 0.6f : 1.0f;
	float move = p.walking ? 1.5f : 1.0f;
	float light = (p.light + 0.5f) * 2.0f / 3.0f;
	float angle = std::fabs(p.facing_angle);
	if(angle > 180.0f)
		angle = 360.0f - std::fmod(angle, 360.0f);
	float facing = angle <= 60.0f ? 1.0f : 1.0f - (angle - 60.0f) / 120.0f;
	float per = float(p.observer_per) * (p.death_sense ? 1.25f : 1.0f);
	float denom = sneak - 0.5f * float(p.observer_sneak) + 100.0f;
	float skill = denom > 0.0f ? 80.0f / denom : 1000.0f;
	float range = (per + 4.0f) * 3.0f * facing * skill * light * move * posture;
	if(p.multiplayer)
		range *= 2.0f;
	return std::max(range, 0.0f);
}

bool retailSneakDetected(const SneakDetectParams &p, float distance) {
	if(p.burrowed && distance > retail_sneak_burrowed_range)
		return false;
	if(distance > retail_sneak_observer_range)
		return false;
	float range = retailSneakDetectRange(p);
	return range < 0.0f || range > distance;
}

float retailTauntBaseChance(RetailTaunt taunt) {
	switch(taunt) {
	case RetailTaunt::advance:
		return 0.4f;
	case RetailTaunt::attack:
		return 0.2f;
	case RetailTaunt::missed:
		return 0.3f;
	case RetailTaunt::flee:
		return 0.8f;
	case RetailTaunt::damage:
		return 0.5f;
	case RetailTaunt::torso:
	case RetailTaunt::head:
	case RetailTaunt::groin:
		return 1.0f;
	case RetailTaunt::eyes:
	case RetailTaunt::arm:
	case RetailTaunt::leg:
		return 0.0f;
	}
	return 0.0f;
}

float retailTauntChance(float base, double seconds_since_last, bool same_unit) {
	if(base >= 1.0f)
		return 1.0f;
	float chance = std::clamp(base * 0.5f * float(seconds_since_last - 2.0), 0.0f, 1.0f);
	return same_unit ? chance * 0.25f : chance;
}

int retailRadImpactPoints(int damage, int rad_resist) {
	float amount = float(std::max(damage, 0));
	return int(amount * float(100 - std::clamp(rad_resist, 0, 100)) / 100.0f);
}

int retailRadChildHeal(int rads_added) { return rads_added > 0 ? int(0.2 * rads_added) : 0; }

float retailRabidKillAP(int victim_level) {
	return std::min(2.0f + float(victim_level) / 3.0f, 10.0f);
}

int retailForceMemberLevel(int line_level, int main_level) {
	int diff = std::clamp(main_level - line_level, -3, 6);
	return std::max(1, line_level + diff);
}

int retailForceMemberCount(int min_units, int max_units, int rand15) {
	return int(float(min_units) +
			   float(max_units - min_units + 1) * float(rand15 & 0x7fff) / 32768.0f);
}

float retailLongSkillAPAfter(float ap, float cost) {
	if(ap < cost)
		return 0.0f;
	return std::max(0.0f, ap - 2.0f * cost);
}

float retailFloatingTextSeconds(int text_length) {
	return float(std::clamp(400 * text_length, 1000, 6000)) / 1000.0f;
}

RetailDate retailDate(int day_index) {
	static const int days_in_month[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	day_index = std::max(day_index, 0);
	RetailDate out{1, 1, 2197 + day_index / 365};
	int day = day_index % 365;
	int month = 0;
	while(month < 11 && day >= days_in_month[month])
		day -= days_in_month[month++];
	out.month = month + 1;
	out.day = day + 1;
	return out;
}

int retailMonthImageIndex(int month) { return std::clamp(month, 1, 12); }

const char *retailMonthAbbrev(int month) {
	static const char *names[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
									"JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
	return names[std::clamp(month, 1, 12) - 1];
}

std::string retailDateText(int day_index) {
	static const char *fallback[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
									   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	RetailDate date = retailDate(day_index);
	std::string key = "month_abbrev_" + std::to_string(date.month);
	std::string out = locale::get(key.c_str(), fallback[date.month - 1]);
	return out + " " + std::to_string(date.day) + " " + std::to_string(date.year);
}

}

namespace game {

int retailStealDifficulty(const RetailStealParams &p) {
	// 0x5599f7: fild PE, fmul 0.1 (double), fimul Steal, ftol (x87 extended precision)
	long double base = (long double)p.victim_per * 0.1 * (long double)p.victim_steal;
	int difficulty = int(base);
	if(!p.pickpocket) {
		// 0x559a5f..0x559b0e: n = max(count - reserved, 0), unit weight max(W / n, 0.1)
		int n = std::max(p.stack_count, 0);
		float unit = n > 0 ? p.stack_weight / float(n) : 0.1f;
		if(!(unit >= 0.1f))
			unit = 0.1f;
		long double v = (long double)n * unit;
		difficulty = int(v + v + (long double)difficulty);
		// 0x559c85..0x559c98
		if(p.facing_angle >= 90.0f)
			difficulty += 25;
	}
	if(p.thief_sneaking)
		difficulty -= 25;
	if(p.victim_out)
		difficulty -= 100;
	else if(p.victim_knocked_down)
		difficulty -= 20;
	return difficulty;
}

bool retailStealSucceeds(int thief_steal, int difficulty, int rand100) {
	return std::min(thief_steal - difficulty, 95) - rand100 >= 0;
}

bool retailBluffMasterRoll(int charisma, int rand15) {
	float top = float(std::max(charisma + 1, 10));
	int roll = int(top * float(rand15) / 32768.0f);
	return charisma >= 0 && charisma >= roll;
}

int retailStealCaughtAlignment(int alignment) {
	return retailAlignmentChange(alignment, retail_alignment_steal);
}

int retailAlignmentChange(int alignment, int amount) {
	int a = alignment > 3 ? alignment / 2 : alignment;
	return std::clamp(a - amount, -10, 10);
}

RetailUseReason retailCanUseItem(const RetailUseParams &p) {
	using R = RetailUseReason;
	if(!p.allowed)
		return R::item_not_allowed;
	if(p.strength >= 0) {
		int st = p.strength;
		if(p.weapon) {
			st += 3 * p.weapon_handling;
			if(p.bracing && p.standing && p.big_guns_skill)
				st += 2;
		}
		if(st < p.min_strength)
			return R::bad_requirements;
	}
	if(p.broken)
		return R::broken_item;
	switch(p.slot) {
	case RetailUseParams::hand1:
	case RetailUseParams::punch:
		return p.left_arm_crippled ? R::left_arm_broken : R::ok;
	case RetailUseParams::hand2:
		return p.right_arm_crippled ? R::right_arm_broken : R::ok;
	case RetailUseParams::kick:
		return p.leg_crippled ? R::leg_broken : R::ok;
	}
	return R::ok;
}

RetailBayTint retailHandBayTint(bool usable, bool broken) {
	RetailBayTint t;
	if(!usable) {
		t.r *= 1.5f;
		t.g = t.b = 0.0f;
	}
	if(broken) {
		t.r *= 0.3f;
		t.g *= 0.3f;
		t.b *= 0.3f;
	}
	return t;
}

const char *retailUseReasonKey(RetailUseReason reason) {
	switch(reason) {
	case RetailUseReason::ok:
		return "";
	case RetailUseReason::item_not_allowed:
		return "log_itemNotAllowed";
	case RetailUseReason::bad_requirements:
		return "log_badRequirements";
	case RetailUseReason::broken_item:
		return "log_brokenItem";
	case RetailUseReason::left_arm_broken:
		return "log_leftArmBroken";
	case RetailUseReason::right_arm_broken:
		return "log_rightArmBroken";
	case RetailUseReason::leg_broken:
		return "log_legBroken";
	}
	return "";
}

const char *retailUseReasonText(RetailUseReason reason) {
	switch(reason) {
	case RetailUseReason::ok:
		return "";
	case RetailUseReason::item_not_allowed:
	case RetailUseReason::bad_requirements:
		return "Cannot use that item.";
	case RetailUseReason::broken_item:
		return "That item is broken.";
	case RetailUseReason::left_arm_broken:
		return "Left arm broken.";
	case RetailUseReason::right_arm_broken:
		return "Right arm broken.";
	case RetailUseReason::leg_broken:
		return "Leg broken.";
	}
	return "";
}


const char *retailRacialTaunt(const char *race_type) {
	// 0x8a6db0, column 5 (taunt) of each race row
	static const char *const table[][2] = {
		{"BOS", "Generic"},			   {"Ghoul", "Ghoul"},
		{"Tribal", "Tribal"},		   {"TribalLarge", "Tribal"},
		{"Raider", "Generic"},		   {"RaiderLarge", "Generic"},
		{"RaiderHuge", "Generic"},	   {"Reaver", "Reaver"},
		{"ReaverHuge", "Reaver"},	   {"Mutant", "Mutant"},
		{"BOSScribe", "Generic"},	   {"BOSElder", "Generic"},
		{"CitizenAlpha", "Wimpy"},	   {"CitizenThin", "Wimpy"},
		{"CitizenMedium", "Wimpy"},	   {"VaultZero", "Wimpy"},
		{"Deathclaw", "Deathclaw"},	   {"DeathclawBaby", "None"},
		{"BDCSmall", "None"},		   {"BDCLarge", "None"},
		{"RobotHumanoid", "Robot"},	   {"RobotPacification", "None"},
		{"RobotLifter", "None"},	   {"RobotHover", "None"},
		{"RobotTank", "None"},		   {"RobotBehemoth", "None"},
		{"RobotSecurity", "None"},	   {"RobotScurry", "None"},
		{"Dog", "None"},			   {"Wasp", "None"},
		{"Radscorpion", "None"},	   {"Rat", "None"},
		{"Brahmin", "None"},		   {"Komodo", "None"},
		{"GunTurret01", "None"},	   {"Tank", "None"},
		{"Hummer", "None"},			   {"Scouter", "None"},
		{"APC", "None"},			   {"DuneBuggy", "None"},
		{"PipBoy", "None"},			   {"Wolf", "None"},
		{"Dummy", "None"},			   {"Object", "None"},
		{"UniqueHumanoid", "Generic"}, {"UniqueOther", "None"},
	};
	if(!race_type || !*race_type)
		return "Generic";
	for(auto &row : table)
		if(strcasecmp(row[0], race_type) == 0)
			return row[1];
	return "None";
}

const char *retailUnitTaunt(const char *baseai_taunts, const char *race_type) {
	if(!baseai_taunts || !*baseai_taunts || strcasecmp(baseai_taunts, "Racial") == 0)
		return retailRacialTaunt(race_type);
	return baseai_taunts;
}

}
