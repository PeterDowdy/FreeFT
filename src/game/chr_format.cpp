// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/chr_format.h"
#include "game/save_info.h"
#include "game/character_rules.h"
#include "game/perks.h"
#include "game/single_player_mode.h"
#include "game/sprite_colors.h"
#include "sys/locale.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <fwk/io/xml.h>

namespace game {

namespace {

	const char *const s_special_names[CustomSoldierDef::kNumSpecial] = {
		"Strength", "Perception", "Endurance", "Charisma", "Intelligence", "Agility", "Luck"};

	const char *const s_special_short[CustomSoldierDef::kNumSpecial] = {
		"ST", "PE", "EN", "CH", "IN", "AG", "LK"};

	const char *const s_skill_names[CustomSoldierDef::kNumSkills] = {
		"Small Guns", "Big Guns", "Energy Weapons", "Unarmed",	 "Melee Weapons",
		"Throwing",	  "First Aid", "Doctor",		"Sneak",	 "Lockpick",
		"Steal",	  "Traps",	  "Science",		"Repair",	 "Pilot",
		"Barter",	  "Gambling",  "Outdoorsman"};

	string toLowerStr(const string &src) {
		string out;
		out.reserve(src.size());
		for(char c : src)
			out.push_back((char)std::tolower((unsigned char)c));
		return out;
	}

	int evaluateWeaponCost(const string &weapon_id) {
		if(weapon_id.empty() || weapon_id == "none" || weapon_id == "unarmed")
			return 0;
		string w = toLowerStr(weapon_id);
		if(w.find("minigun") != string::npos || w.find("gatling") != string::npos ||
		   w.find("avenger") != string::npos || w.find("vindicator") != string::npos)
			return 1400;
		if(w.find("rocket") != string::npos || w.find("bazooka") != string::npos ||
		   w.find("launcher") != string::npos)
			return 1500;
		if(w.find("gauss") != string::npos || w.find("bozar") != string::npos ||
		   w.find("plasma") != string::npos || w.find("pulse") != string::npos)
			return 1250;
		if(w.find("sniper") != string::npos || w.find("laser") != string::npos ||
		   w.find("flamer") != string::npos || w.find("browning") != string::npos ||
		   w.find("m249") != string::npos || w.find("saw") != string::npos)
			return 950;
		if(w.find("rifle") != string::npos || w.find("shotgun") != string::npos ||
		   w.find("ak") != string::npos || w.find("m16") != string::npos ||
		   w.find("fn_fal") != string::npos || w.find("p90") != string::npos)
			return 550;
		if(w.find("smg") != string::npos || w.find("mp5") != string::npos ||
		   w.find("uzi") != string::npos || w.find("thompson") != string::npos)
			return 350;
		if(w.find("pistol") != string::npos || w.find("magnum") != string::npos ||
		   w.find("deagle") != string::npos || w.find("beretta") != string::npos ||
		   w.find("9mm") != string::npos)
			return 180;
		if(w.find("knife") != string::npos || w.find("spear") != string::npos ||
		   w.find("club") != string::npos || w.find("sledge") != string::npos ||
		   w.find("baton") != string::npos)
			return 120;
		return 300;
	}

	int evaluateArmourCost(const string &armour_id) {
		if(armour_id.empty() || armour_id == "none")
			return 0;
		string a = toLowerStr(armour_id);
		if(a.find("power") != string::npos || a.find("apa") != string::npos)
			return 1400;
		if(a.find("env") != string::npos || a.find("tesla") != string::npos)
			return 950;
		if(a.find("combat") != string::npos || a.find("bos") != string::npos)
			return 700;
		if(a.find("metal") != string::npos)
			return 450;
		if(a.find("leather") != string::npos)
			return 200;
		return 300;
	}

	int evaluateAmmoUnitCost(const string &ammo_id) {
		if(ammo_id.empty() || ammo_id == "none")
			return 0;
		string a = toLowerStr(ammo_id);
		if(a.find("rocket") != string::npos || a.find("missile") != string::npos)
			return 40;
		if(a.find("micro") != string::npos || a.find("fusion") != string::npos ||
		   a.find("cell") != string::npos || a.find("2mm") != string::npos ||
		   a.find("ec") != string::npos)
			return 6;
		if(a.find("50") != string::npos || a.find("762") != string::npos ||
		   a.find("308") != string::npos || a.find("556") != string::npos ||
		   a.find("12ga") != string::npos || a.find("shell") != string::npos)
			return 4;
		return 2;
	}

}

const char *specialStatName(int index) {
	if(index < 0 || index >= CustomSoldierDef::kNumSpecial)
		return "Unknown";
	return s_special_names[index];
}

const char *specialStatShortName(int index) {
	if(index < 0 || index >= CustomSoldierDef::kNumSpecial)
		return "??";
	return s_special_short[index];
}

const char *skillName(int index) {
	if(index < 0 || index >= CustomSoldierDef::kNumSkills)
		return "Unknown";
	return s_skill_names[index];
}

CSpan<const char *> retailPortraitList(const string &race, bool female) {
	// Retail tables/*.txt, loaded by WCharacter 0x45ba70 in create mode
	static const char *const male[] = {
		"CORE_prefab1",	 "CORE_prefab2",  "CORE_prefab3",  "CORE_rec_hm01", "CORE_rec_hm02",
		"CORE_rec_hm03", "CORE_rec_hm04", "CORE_rec_hm05", "CORE_rec_hm06", "CORE_rec_hm07",
		"CORE_rec_hm08", "CORE_rec_hm09", "CORE_rec_hm10", "CORE_rec_hm11", "CORE_rec_hm12",
		"CORE_rec_hm13", "CORE_rec_hm14", "CORE_rec_hm15", "CORE_rec_hm16", "CORE_rec_ra01",
		"CORE_rec_ra02", "CORE_rec_ra04", "CORE_rec_tr01", "CORE_rec_tr03", "CORE_rec_tr05"};
	static const char *const female_list[] = {
		"CORE_prefab4",	 "CORE_prefab5",  "CORE_rec_hf01", "CORE_rec_hf02", "CORE_rec_hf03",
		"CORE_rec_hf04", "CORE_rec_hf05", "CORE_rec_hf06", "CORE_rec_hf07", "CORE_rec_hf10",
		"CORE_rec_hf11", "CORE_rec_hf12", "CORE_rec_hf13", "CORE_rec_hf15", "CORE_rec_ra03",
		"CORE_rec_ra05", "CORE_rec_rv04", "CORE_rec_tr02", "CORE_rec_tr04"};
	static const char *const ghouls[] = {"CORE_rec_go01", "CORE_rec_go02", "CORE_rec_go03",
										 "CORE_rec_go04", "CORE_rec_go05", "CORE_rec_go06"};
	static const char *const mutants[] = {"CORE_rec_sm01", "CORE_rec_sm02", "CORE_rec_sm03",
										  "CORE_rec_sm04", "CORE_rec_sm05"};
	static const char *const deathclaws[] = {"CORE_rec_dc01", "CORE_rec_dc02", "CORE_rec_dc03",
											 "CORE_rec_dc04"};
	static const char *const robots[] = {"CORE_rec_robby"};
	static const char *const dogs[] = {"mp_dg01"};
	// 0x45b650: the actor's race name (+0x14a2): Deathclaw, Mutant, Dog, Ghoul, RobotHumanoid,
	// then BOS (sex +0x174: 0 male, else female); anything else an empty list
	string r = toLowerStr(race);
	if(r == "deathclaw")
		return deathclaws;
	if(r == "mutant" || r == "super_mutant" || r == "supermutant")
		return mutants;
	if(r == "dog")
		return dogs;
	if(r == "ghoul")
		return ghouls;
	if(r == "robot" || r == "humanoid_robot")
		return robots;
	if(r == "human" || r == "bos")
		return female ? CSpan<const char *>(female_list) : CSpan<const char *>(male);
	return {};
}

string mpDefaultPortrait(const string &race, bool female) {
	auto list = retailPortraitList(race, female);
	return list.empty() ? string() : string(list[0]);
}

string soldierPortrait(const CustomSoldierDef &s) {
	return s.portrait.empty() ? mpDefaultPortrait(s.race, s.actor_proto == "female") : s.portrait;
}

bool isRetailPortraitChoice(const CustomSoldierDef &s, const string &portrait) {
	for(const char *p : retailPortraitList(s.race, s.actor_proto == "female"))
		if(portrait == p)
			return true;
	return false;
}

const MpRaceRules &mpRaceRules(const string &race) {
	static const MpRaceRules s_rules[] = {
		{"human", {5, 5, 5, 5, 5, 5, 5}, {1, 1, 1, 1, 1, 1, 1}, {10, 10, 10, 10, 10, 10, 10}, 40, 100},
		{"mutant", {8, 5, 6, 5, 3, 3, 5}, {5, 1, 4, 1, 1, 1, 1}, {13, 10, 12, 8, 8, 8, 10}, 40, 500},
		{"deathclaw", {8, 7, 5, 1, 1, 9, 4}, {6, 5, 1, 1, 1, 6, 1}, {14, 12, 13, 3, 4, 16, 10}, 40, 400},
		{"ghoul", {3, 8, 5, 4, 6, 4, 7}, {1, 4, 1, 1, 2, 1, 5}, {6, 14, 10, 9, 13, 8, 13}, 42, 100},
		{"robot", {7, 7, 7, 1, 5, 5, 5}, {7, 7, 7, 1, 1, 1, 5}, {12, 12, 12, 1, 12, 12, 5}, 42, 2000},
		{"dog", {3, 7, 3, 3, 2, 7, 5}, {1, 4, 1, 1, 1, 1, 1}, {7, 14, 6, 5, 3, 15, 10}, 35, 25},
	};
	string r = toLowerStr(race);
	if(r == "super_mutant" || r == "supermutant")
		r = "mutant";
	if(r == "humanoid_robot")
		r = "robot";
	for(const auto &rules : s_rules)
		if(r == rules.race)
			return rules;
	return s_rules[0];
}

namespace {
	// Gain perks taken on the review sheet (fin22; Gain X +1, Death Sense PE +2, as
	// DeathMatchServer::applyMpLevelUp)
	void mpGainDeltas(const CustomSoldierDef &s, int delta[7]) {
		for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
			delta[i] = 0;
		static const char *gains[7] = {"Gain Strength", "Gain Perception",	"Gain Endurance",
									   "Gain Charisma", "Gain Intelligence", "Gain Agility",
									   "Gain Luck"};
		for(const auto &id : s.perks) {
			const PerkDef *perk = PerkDatabase::instance().findPerk(id);
			string name = perk ? perk->name : id;
			for(int i = 0; i < 7; i++)
				if(name == gains[i])
					delta[i]++;
			if(name == "Death Sense")
				delta[1] += 2;
		}
	}

	void traitSpecialDelta(const vector<string> &traits, int sd[7]) {
		int kd[retail::num_skills] = {};
		for(int i = 0; i < 7; i++)
			sd[i] = 0;
		const auto &db = PerkDatabase::instance();
		for(const auto &id : traits) {
			const auto *trait = db.findTrait(id);
			retail::traitModifiers(trait ? trait->name : id, sd, kd);
		}
	}
}

void mpCreatorSpecial(const CustomSoldierDef &s, int special[7]) {
	int gain[7];
	mpGainDeltas(s, gain);
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
		special[i] = s.special[i] - gain[i];
}

void mpCreatorBaseSpecial(const CustomSoldierDef &s, int base[7]) {
	int gain[7];
	mpGainDeltas(s, gain);
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
		base[i] = s.base_special[i] - gain[i];
}

int creatorSpecialPool(const string &race) {
	const auto &rules = retail::raceRules(race);
	int pool = 5;
	for(int i = 0; i < 7; i++)
		pool += rules.stat_median[i];
	return pool;
}

bool creatorCanRaise(const int base[7], const string &race, const vector<string> &traits,
					 int stat, int points_left) {
	if(stat < 0 || stat >= 7 || points_left <= 0)
		return false;
	int sd[7];
	traitSpecialDelta(traits, sd);
	return base[stat] + sd[stat] < retail::raceRules(race).stat_max[stat];
}

bool creatorCanLower(const int base[7], const string &race, int stat) {
	return stat >= 0 && stat < 7 && base[stat] > retail::raceRules(race).stat_min[stat];
}

bool creatorStatInRange(const int base[7], const string &race, const vector<string> &traits,
						int stat) {
	if(stat < 0 || stat >= 7)
		return false;
	int cur[7];
	retailPremadeSpecial(base, race, traits, cur);
	const auto &rules = retail::raceRules(race);
	return cur[stat] >= rules.stat_min[stat] && cur[stat] <= rules.stat_max[stat];
}

bool creatorSpecialInRange(const int base[7], const string &race, const vector<string> &traits) {
	int sum = 0;
	for(int i = 0; i < 7; i++) {
		if(!creatorStatInRange(base, race, traits, i))
			return false;
		sum += base[i];
	}
	return sum <= creatorSpecialPool(race);
}

void soldierCurrentSpecial(const CustomSoldierDef &s, int out[7]) {
	retailPremadeSpecial(s.base_special, s.race, s.traits, out);
}

void soldierSetBaseSpecial(CustomSoldierDef &s, const int base[7]) {
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
		s.base_special[i] = base[i];
	soldierCurrentSpecial(s, s.special);
}

void soldierDeriveBaseSpecial(CustomSoldierDef &s) {
	int sd[7];
	traitSpecialDelta(s.traits, sd);
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
		s.base_special[i] = s.special[i] - sd[i];
}

string mpSpecialError(const CustomSoldierDef &s) {
	// ui27: the retail creator's rules (0x60ba20 / 0x60a960) on the base the creator set; the
	// current values follow from it and the traits (0x6080c0 / 0x6088d0)
	const auto &rules = retail::raceRules(s.race);
	int cur[7];
	soldierCurrentSpecial(s, cur);
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
		if(cur[i] != s.special[i])
			return format("% % does not follow from its base % and traits", s_special_short[i],
						  s.special[i], s.base_special[i]);
	int base[7];
	mpCreatorBaseSpecial(s, base);
	int total = 0;
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++) {
		if(base[i] < rules.stat_min[i] || !creatorStatInRange(base, s.race, s.traits, i))
			return format("% must be %..% for this race", s_special_short[i], rules.stat_min[i],
						  rules.stat_max[i]);
		total += base[i];
	}
	if(int pool = creatorSpecialPool(s.race); total > pool)
		return format("SPECIAL uses % of % points", total, pool);
	return {};
}

int mpCharacterValue(const CustomSoldierDef &s) {
	// BOS.exe 0x607e20: race base (Mutant 5000, Robot 20000, Deathclaw 4000, Dog 250, else
	// 1000) + trunc(sqrt(XP * 0.001) * 1000), the XP term halved for dogs. Skills, perks and
	// SPECIAL cost nothing (the SPECIAL pool is fixed per race).
	string race = toLowerStr(s.race);
	int value = mpRaceRules(s.race).value * 10;
	int xp_term = int(std::sqrt(double(max(0, s.xp)) * 0.001) * 1000.0);
	if(race == "dog")
		xp_term /= 2;
	return value + xp_term;
}

int retailActorPoints(const string &race, int xp, int items_value_base) {
	CustomSoldierDef def;
	def.race = race;
	def.xp = xp;
	return (mpCharacterValue(def) + max(0, items_value_base)) / 10;
}

int evaluatePointBuyCost(const CustomSoldierDef &s) {
	// Retail character points = character value / 10 (Human 100 ... Robot 2000, plus the
	// level term); the retail items (s.items) are priced by mpSoldierCost()
	int total = mpCharacterValue(s) / 10;
	// FreeFT gear ids of old .chr files without retail items
	if(s.items.empty()) {
		total += evaluateWeaponCost(s.weapon_id);
		total += evaluateArmourCost(s.armour_id);
		int clamped_ammo = clamp(s.ammo_count, 0, 999);
		total += clamped_ammo * evaluateAmmoUnitCost(s.ammo_id);
	}
	return total;
}

bool saveChrFile(const string &path, const CustomSoldierDef &s) {
	if(path.empty())
		return false;

	namespace fs = std::filesystem;
	std::error_code ec;
	fs::path p(path);
	if(p.has_parent_path())
		fs::create_directories(p.parent_path(), ec);

	XmlDocument doc;
	XmlNode root = doc.addChild("character");
	// 2: <tags> and display_name (ui25); 3: <special base="1"> holds the base SPECIAL (ui27)
	root.addAttrib("format_version", 3);
	root.addAttrib("name", doc.own(s.name));
	root.addAttrib("race", doc.own(s.race));
	root.addAttrib("actor_proto", doc.own(s.actor_proto));
	root.addAttrib("point_cost", evaluatePointBuyCost(s));

	// ui27: the base SPECIAL, as a retail .chr (Actor attributes 0..6); the loader adds the
	// traits (soldierCurrentSpecial). Files before format 3 hold the current values.
	XmlNode special_node = root.addChild("special");
	special_node.addAttrib("base", 1);
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
		special_node.addAttrib(s_special_short[i], clamp(s.base_special[i], 0, 99));

	XmlNode skills_node = root.addChild("skills");
	for(int i = 0; i < CustomSoldierDef::kNumSkills; i++) {
		XmlNode sk = skills_node.addChild("skill");
		sk.addAttrib("index", i);
		sk.addAttrib("name", s_skill_names[i]);
		sk.addAttrib("value", clamp(s.skills[i], CustomSoldierDef::kMinSkill,
									CustomSoldierDef::kMaxSkill));
	}

	// ui25: the tag skills (retail: a flag byte per skill at Actor attribute 62)
	if(!s.tag_skills.empty()) {
		XmlNode tags_node = root.addChild("tags");
		for(int t : s.tag_skills) {
			if(t < 0 || t >= CustomSoldierDef::kNumSkills)
				continue;
			XmlNode tn = tags_node.addChild("tag");
			tn.addAttrib("index", t);
			tn.addAttrib("name", s_skill_names[t]);
		}
	}

	if(!s.traits.empty()) {
		XmlNode traits_node = root.addChild("traits");
		for(const string &t : s.traits) {
			if(t.empty())
				continue;
			XmlNode tn = traits_node.addChild("trait");
			tn.addAttrib("id", doc.own(t));
		}
	}

	if(!s.perks.empty()) {
		XmlNode perks_node = root.addChild("perks");
		for(const string &pk : s.perks) {
			if(pk.empty())
				continue;
			XmlNode pn = perks_node.addChild("perk");
			pn.addAttrib("id", doc.own(pk));
		}
	}

	XmlNode gear_node = root.addChild("equipment");
	gear_node.addAttrib("weapon_id", doc.own(s.weapon_id));
	gear_node.addAttrib("armour_id", doc.own(s.armour_id));
	gear_node.addAttrib("ammo_id", doc.own(s.ammo_id));
	gear_node.addAttrib("ammo_count", clamp(s.ammo_count, 0, 999));
	if(!s.items.empty()) {
		string list;
		for(const auto &item : s.items)
			list += (list.empty() ? "" : ";") + item;
		root.addAttrib("retail_items", doc.own(list));
		auto ints = [&](const vector<int> &v) {
			string out;
			for(size_t n = 0; n < s.items.size(); n++)
				out += (n ? ";" : "") + std::to_string(n < v.size() ? max(0, v[n]) : 0);
			return out;
		};
		if(!s.item_counts.empty())
			root.addAttrib("retail_counts", doc.own(ints(s.item_counts)));
		if(!s.item_values.empty())
			root.addAttrib("retail_values", doc.own(ints(s.item_values)));
	}
	if(s.xp > 0)
		root.addAttrib("xp", s.xp);
	if(s.hp_bonus > 0)
		root.addAttrib("hp_bonus", s.hp_bonus);
	if(s.skill_points > 0)
		root.addAttrib("skill_points", s.skill_points);
	if(s.perk_points > 0)
		root.addAttrib("perk_points", s.perk_points);
	if(s.levels_since_perk != 1)
		root.addAttrib("levels_since_perk", s.levels_since_perk);
	if(!s.portrait.empty())
		root.addAttrib("portrait", doc.own(s.portrait));
	if(!s.display_name.empty())
		root.addAttrib("display_name", doc.own(s.display_name));
	if(s.explicit_hands)
		root.addAttrib("hands", doc.own(format("% %", s.hands[0], s.hands[1])));
	if(!s.colors.empty())
		root.addAttrib("colors", doc.own(s.colors));
	if(s.color_picks[0] >= 0 || s.color_picks[1] >= 0 || s.color_picks[2] >= 0)
		root.addAttrib("color_picks", doc.own(format("% % %", s.color_picks[0], s.color_picks[1],
													 s.color_picks[2])));

	auto res = doc.save(path);
	if(!res) {
		printf("Warning: failed to save .chr file '%s'\n", path.c_str());
		return false;
	}
	return true;
}

bool loadChrFile(const string &path, CustomSoldierDef &out) {
	if(path.empty())
		return false;

	auto doc = XmlDocument::load(path);
	if(!doc)
		return false;

	CXmlNode root = doc->child("character");
	if(!root)
		return false;
	return loadChrNode(root, out);
}

bool loadChrNode(CXmlNode root, CustomSoldierDef &out) {
	if(!root)
		return false;
	CustomSoldierDef loaded;
	loaded.hp_bonus = clamp(root.tryAttrib<int>("hp_bonus", 0), 0, 999);
	loaded.items = splitItemList(root.tryAttrib("retail_items", ""));
	auto readInts = [&](const char *attrib, vector<int> &out) {
		for(const auto &tok : splitItemList(root.tryAttrib(attrib, "")))
			out.push_back(clamp(atoi(tok.c_str()), 0, 10000000));
		if(out.size() > loaded.items.size())
			out.resize(loaded.items.size());
	};
	readInts("retail_counts", loaded.item_counts);
	readInts("retail_values", loaded.item_values);
	loaded.xp = clamp(root.tryAttrib<int>("xp", 0), 0, 10000000);
	loaded.skill_points = clamp(root.tryAttrib<int>("skill_points", 0), 0, 100000);
	loaded.perk_points = clamp(root.tryAttrib<int>("perk_points", 0), 0, 50);
	loaded.levels_since_perk = clamp(root.tryAttrib<int>("levels_since_perk", 1), 0, 50);
	if(auto hands = root.tryAttrib("hands")) {
		int h[2] = {-1, -1};
		if(sscanf(string(hands).c_str(), "%d %d", &h[0], &h[1]) == 2) {
			loaded.explicit_hands = true;
			for(int i = 0; i < 2; i++)
				loaded.hands[i] = h[i] >= 0 && h[i] < (int)loaded.items.size() ? h[i] : -1;
		}
	}
	loaded.colors = root.tryAttrib("colors", "");
	if(auto picks = root.tryAttrib("color_picks")) {
		int p[3] = {-1, -1, -1};
		if(sscanf(string(picks).c_str(), "%d %d %d", &p[0], &p[1], &p[2]) == 3)
			for(int i = 0; i < 3; i++)
				loaded.color_picks[i] = max(-1, p[i]);
	}
	if(auto a = root.tryAttrib("name"))
		loaded.name = string(a);
	if(auto a = root.tryAttrib("race"))
		loaded.race = string(a);
	if(auto a = root.tryAttrib("actor_proto"))
		loaded.actor_proto = string(a);
	loaded.portrait = root.tryAttrib("portrait", "");
	loaded.display_name = root.tryAttrib("display_name", "");

	// ui26: base="1" (data/mp_pool.xml): the retail base SPECIAL (attributes 0..6, e.g.
	// mp_dc04 ST 11, CH 0 on Gifted premades); the current values are computed below, after
	// the traits (retailPremadeSpecial, 0x6088d0)
	bool special_is_base = false;
	int base_special[CustomSoldierDef::kNumSpecial] = {};
	if(CXmlNode special_node = root.child("special")) {
		special_is_base = special_node.attrib<int>("base", 0) != 0;
		for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++) {
			int v = special_node.attrib<int>(s_special_short[i], loaded.special[i]);
			base_special[i] = clamp(v, 0, 99);
			loaded.special[i] =
				clamp(v, CustomSoldierDef::kMinSpecial, CustomSoldierDef::kMaxSpecial);
		}
	}

	bool skill_read[CustomSoldierDef::kNumSkills] = {};
	// ui25: data/mp_pool.xml gives a premade's bought points (retail attributes 44..61) instead
	// of the value: value = the skill formula with its traits, perks and tags + bought (0x60f320)
	std::optional<int> skill_bought[CustomSoldierDef::kNumSkills];
	if(CXmlNode skills_node = root.child("skills")) {
		for(CXmlNode sk = skills_node.child("skill"); sk; sk = sk.sibling("skill")) {
			int idx = sk.attrib<int>("index", -1);
			if(idx >= 0 && idx < CustomSoldierDef::kNumSkills && !sk.tryAttrib("value") &&
			   sk.tryAttrib("bought")) {
				skill_bought[idx] = clamp(sk.attrib<int>("bought", 0), -1000, 1000);
				skill_read[idx] = true;
			} else if(idx >= 0 && idx < CustomSoldierDef::kNumSkills) {
				int val = sk.attrib<int>("value", loaded.skills[idx]);
				loaded.skills[idx] =
					clamp(val, CustomSoldierDef::kMinSkill, CustomSoldierDef::kMaxSkill);
				skill_read[idx] = true;
			}
		}
	}

	// ui25: tag skills (files from before ui25 have none). Retail premades carry 3 (mp_robby1
	// 4); the net form takes up to 4
	loaded.tag_skills.clear();
	if(CXmlNode tags_node = root.child("tags")) {
		for(CXmlNode tn = tags_node.child("tag"); tn; tn = tn.sibling("tag")) {
			int idx = tn.attrib<int>("index", -1);
			if(idx >= 0 && idx < CustomSoldierDef::kNumSkills && !isOneOf(idx, loaded.tag_skills) &&
			   loaded.tag_skills.size() < 4)
				loaded.tag_skills.push_back(idx);
		}
	}

	loaded.traits.clear();
	if(CXmlNode traits_node = root.child("traits")) {
		for(CXmlNode tn = traits_node.child("trait"); tn; tn = tn.sibling("trait")) {
			if(auto id = tn.tryAttrib("id")) {
				if(!id.empty())
					loaded.traits.emplace_back(id);
			}
		}
	}

	loaded.perks.clear();
	if(CXmlNode perks_node = root.child("perks")) {
		for(CXmlNode pn = perks_node.child("perk"); pn; pn = pn.sibling("perk")) {
			if(auto id = pn.tryAttrib("id")) {
				if(!id.empty())
					loaded.perks.emplace_back(id);
			}
		}
	}

	if(CXmlNode gear_node = root.child("equipment")) {
		if(auto a = gear_node.tryAttrib("weapon_id"))
			loaded.weapon_id = string(a);
		if(auto a = gear_node.tryAttrib("armour_id"))
			loaded.armour_id = string(a);
		if(auto a = gear_node.tryAttrib("ammo_id"))
			loaded.ammo_id = string(a);
		loaded.ammo_count = clamp(gear_node.attrib<int>("ammo_count", loaded.ammo_count), 0, 999);
	}

	// ui27: every soldier keeps its base; files without base="1" (format 1 / 2: FreeFT's MP
	// creator wrote the base without the traits, the SP SAVE and premade sheets the current
	// values) load their values as the current SPECIAL, as before, and get base = current -
	// the trait modifiers
	if(special_is_base) {
		premadeBaseSpecialInRange(base_special, loaded.race);
		soldierSetBaseSpecial(loaded, base_special);
	} else
		soldierDeriveBaseSpecial(loaded);

	// ui24: files from before the 18 MP skills (or without a skill entry) get the skill's
	// SPECIAL formula value with the traits and perks (0x60f320)
	for(int i = 0; i < CustomSoldierDef::kNumSkills; i++) {
		if(!skill_read[i])
			loaded.skills[i] = mpSkillBaseline(loaded, i);
		else if(skill_bought[i])
			loaded.skills[i] = clamp(mpSkillBaseline(loaded, i) + *skill_bought[i],
									 CustomSoldierDef::kMinSkill, CustomSoldierDef::kMaxSkill);
	}

	out = std::move(loaded);
	return true;
}

int mpSkillBaseline(const CustomSoldierDef &s, int skill) {
	SoldierRPG rpg;
	int *stats[7] = {&rpg.str, &rpg.per, &rpg.end, &rpg.cha, &rpg.intel, &rpg.agi, &rpg.lck};
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
		*stats[i] = s.special[i];
	rpg.race = s.race;
	const auto &db = PerkDatabase::instance();
	for(const auto &id : s.perks) {
		const PerkDef *perk = db.findPerk(id);
		rpg.perks.push_back(perk ? perk->name : id);
	}
	for(const auto &id : s.traits) {
		const auto *trait = db.findTrait(id);
		rpg.traits.push_back(trait ? trait->name : id);
	}
	rpg.tag_skills = s.tag_skills;
	return max(0, retailSkillBaseline(rpg, skill));
}

void saveSoldier(MemoryStream &sr, const CustomSoldierDef &s) {
	sr << s.name << s.race << s.actor_proto;
	for(int v : s.special)
		encodeInt(sr, v);
	for(int v : s.skills)
		encodeInt(sr, v);
	encodeInt(sr, (int)s.traits.size());
	for(const auto &t : s.traits)
		sr << t;
	encodeInt(sr, (int)s.perks.size());
	for(const auto &p : s.perks)
		sr << p;
	sr << s.weapon_id << s.armour_id << s.ammo_id;
	encodeInt(sr, s.ammo_count);
	encodeInt(sr, (int)s.items.size());
	for(const auto &item : s.items)
		sr << item;
	encodeInt(sr, s.xp);
	encodeInt(sr, s.explicit_hands ? 1 : 0);
	encodeInt(sr, s.hands[0]);
	encodeInt(sr, s.hands[1]);
	// Tag skills: level-up points raise a tagged skill by 2 (0x60fbc3)
	encodeInt(sr, (int)s.tag_skills.size());
	for(int t : s.tag_skills)
		encodeInt(sr, t);
	// Kit stack counts and unit values (mp13)
	for(const auto *v : {&s.item_counts, &s.item_values}) {
		int n = min((int)v->size(), (int)s.items.size());
		encodeInt(sr, n);
		for(int i = 0; i < n; i++)
			encodeInt(sr, (*v)[i]);
	}
	// The review sheet's level-ups (fin22): HP from levels, unspent points, perk counter
	encodeInt(sr, s.hp_bonus);
	encodeInt(sr, s.skill_points);
	encodeInt(sr, s.perk_points);
	encodeInt(sr, s.levels_since_perk);
	sr << s.portrait; // ui24
	for(int v : s.base_special) // ui27
		encodeInt(sr, v);
}

void loadSoldier(MemoryStream &sr, CustomSoldierDef &out) {
	auto clampStr = [](string &str, int max_len) {
		if((int)str.size() > max_len)
			str.resize(max_len);
	};
	CustomSoldierDef s;
	sr >> s.name >> s.race >> s.actor_proto;
	for(int &v : s.special)
		v = clamp(decodeInt(sr), CustomSoldierDef::kMinSpecial, CustomSoldierDef::kMaxSpecial);
	for(int &v : s.skills)
		v = clamp(decodeInt(sr), CustomSoldierDef::kMinSkill, CustomSoldierDef::kMaxSkill);
	int num_traits = clamp(decodeInt(sr), 0, 2);
	s.traits.resize(num_traits);
	for(auto &t : s.traits) {
		sr >> t;
		clampStr(t, 64);
	}
	int num_perks = clamp(decodeInt(sr), 0, 32);
	s.perks.resize(num_perks);
	for(auto &p : s.perks) {
		sr >> p;
		clampStr(p, 64);
	}
	sr >> s.weapon_id >> s.armour_id >> s.ammo_id;
	s.ammo_count = clamp(decodeInt(sr), 0, 999);
	int num_items = decodeInt(sr);
	if(num_items < 0 || num_items > CustomSoldierDef::kMaxItems)
		num_items = 0;
	s.items.resize(num_items);
	for(auto &item : s.items) {
		sr >> item;
		clampStr(item, 128);
	}
	s.xp = clamp(decodeInt(sr), 0, 10000000);
	s.explicit_hands = decodeInt(sr) != 0;
	for(int &h : s.hands) {
		h = decodeInt(sr);
		if(h < 0 || h >= (int)s.items.size())
			h = -1;
	}
	if(s.explicit_hands && s.hands[0] != -1 && s.hands[0] == s.hands[1])
		s.hands[1] = -1;
	int num_tags = clamp(decodeInt(sr), 0, 4);
	for(int n = 0; n < num_tags; n++)
		if(int t = decodeInt(sr); t >= 0 && t < 18 && !isOneOf(t, s.tag_skills))
			s.tag_skills.push_back(t);
	for(auto *v : {&s.item_counts, &s.item_values}) {
		int n = decodeInt(sr);
		if(n < 0 || n > (int)s.items.size())
			n = 0;
		v->resize(n);
		for(int &x : *v)
			x = clamp(decodeInt(sr), 0, 10000000);
	}
	s.hp_bonus = clamp(decodeInt(sr), 0, 999);
	s.skill_points = clamp(decodeInt(sr), 0, 100000);
	s.perk_points = clamp(decodeInt(sr), 0, 50);
	s.levels_since_perk = clamp(decodeInt(sr), 0, 50);
	sr >> s.portrait;
	clampStr(s.portrait, 64);
	for(int &v : s.base_special) // ui27
		v = clamp(decodeInt(sr), 0, 99);
	clampStr(s.name, 32);
	clampStr(s.race, 32);
	clampStr(s.actor_proto, 64);
	out = std::move(s);
}

SpriteColors soldierColors(const CustomSoldierDef &s) {
	SpriteColors out = SpriteColors::fromString(s.colors);
	const SpriteSegment segs[3] = {SpriteSegment::hair, SpriteSegment::skin, SpriteSegment::team};
	const CSpan<SegmentColor> tables[3] = {retailHairColors(), retailSkinColors(),
										   retailOtherColors()};
	for(int i = 0; i < 3; i++)
		if(s.color_picks[i] >= 0 && s.color_picks[i] < tables[i].size())
			out[segs[i]] = tables[i][s.color_picks[i]];
	return out;
}

int soldierMaxHitPoints(const CustomSoldierDef &s) {
	return 15 + s.special[0] + 2 * s.special[2] + s.hp_bonus;
}

bool sameSoldierSheet(const CustomSoldierDef &a, const CustomSoldierDef &b) {
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
		if(a.special[i] != b.special[i])
			return false;
	for(int i = 0; i < CustomSoldierDef::kNumSkills; i++)
		if(a.skills[i] != b.skills[i])
			return false;
	auto sorted = [](vector<string> v) {
		std::sort(v.begin(), v.end());
		return v;
	};
	return a.race == b.race && sorted(a.perks) == sorted(b.perks) &&
		   sorted(a.traits) == sorted(b.traits);
}

vector<string> splitItemList(Str list) {
	vector<string> out;
	string cur;
	for(char c : list) {
		if(c == ';') {
			if(!cur.empty())
				out.emplace_back(std::move(cur));
			cur.clear();
		} else
			cur.push_back(c);
	}
	if(!cur.empty())
		out.emplace_back(std::move(cur));
	return out;
}

namespace {
	vector<char32_t> ntfsUpcaseUnits(const string &name) {
		// UTF-8 -> UTF-16 code units (invalid bytes as themselves), upper-cased
		vector<char32_t> out;
		for(size_t i = 0; i < name.size();) {
			unsigned char c = name[i];
			char32_t cp = c;
			int len = 1;
			if(c >= 0xc0 && c < 0xe0 && i + 1 < name.size())
				cp = ((c & 0x1f) << 6) | (name[i + 1] & 0x3f), len = 2;
			else if(c >= 0xe0 && c < 0xf0 && i + 2 < name.size())
				cp = ((c & 0x0f) << 12) | ((name[i + 1] & 0x3f) << 6) | (name[i + 2] & 0x3f), len = 3;
			else if(c >= 0xf0 && i + 3 < name.size())
				cp = ((c & 0x07) << 18) | ((name[i + 1] & 0x3f) << 12) | ((name[i + 2] & 0x3f) << 6) |
					 (name[i + 3] & 0x3f),
				len = 4;
			i += len;
			if(cp >= 'a' && cp <= 'z')
				cp -= 0x20;
			else if(cp >= 0xe0 && cp <= 0xfe && cp != 0xf7)
				cp -= 0x20;
			else if(cp == 0xff)
				cp = 0x178;
			if(cp >= 0x10000) { // surrogate pair
				cp -= 0x10000;
				out.push_back(0xd800 + (cp >> 10));
				out.push_back(0xdc00 + (cp & 0x3ff));
			} else
				out.push_back(cp);
		}
		return out;
	}
}

bool ntfsNameLess(const string &a, const string &b) {
	auto ua = ntfsUpcaseUnits(a), ub = ntfsUpcaseUnits(b);
	if(ua != ub)
		return std::lexicographical_compare(ua.begin(), ua.end(), ub.begin(), ub.end());
	return a < b;
}

vector<string> listChrFiles(const string &dir) {
	namespace fs = std::filesystem;
	vector<string> out;
	std::error_code ec;
	fs::path base(dir);
	if(!fs::exists(base, ec) || !fs::is_directory(base, ec))
		return out;

	for(const auto &entry : fs::directory_iterator(base, ec)) {
		if(ec || !entry.is_regular_file(ec))
			continue;
		string fname = entry.path().filename().generic_string();
		if(fname.size() > 4 && fname.compare(fname.size() - 4, 4, ".chr") == 0)
			out.push_back(entry.path().generic_string());
	}
	std::sort(out.begin(), out.end(), [](const string &a, const string &b) {
		namespace fs = std::filesystem;
		return ntfsNameLess(fs::path(a).filename().generic_string(),
							fs::path(b).filename().generic_string());
	});
	return out;
}

string soldierSheetName(const CustomSoldierDef &s) {
	if(!s.display_name.empty() && (s.name.empty() || s.name == s.display_name)) {
		string key = "name_" + s.display_name;
		return locale::get(key.c_str(), s.display_name.c_str());
	}
	return s.name;
}

CustomSoldierDef soldierChrDef(const string &name, const SoldierRPG &rpg) {
	CustomSoldierDef def;
	def.name = name;
	def.race = rpg.race.empty() ? string("human") : rpg.race == "super_mutant" ? string("mutant") : rpg.race;
	def.actor_proto = rpg.actor_proto;
	const int special[7] = {rpg.str, rpg.per, rpg.end, rpg.cha, rpg.intel, rpg.agi, rpg.lck};
	for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
		def.special[i] = special[i];
	for(int i = 0; i < CustomSoldierDef::kNumSkills; i++)
		def.skills[i] = rpg.skills[i];
	const auto &db = PerkDatabase::instance();
	for(const auto &t : rpg.traits) {
		const auto *trait = db.findTrait(t);
		def.traits.push_back(trait ? trait->id : t);
	}
	for(const auto &p : rpg.perks) {
		const auto *perk = db.findPerk(p);
		def.perks.push_back(perk ? perk->id : p);
	}
	soldierDeriveBaseSpecial(def); // ui27: SP keeps the current values (base = - traits)
	def.tag_skills = rpg.tag_skills;
	def.portrait = rpg.portrait_icon;
	def.xp = max(0, rpg.xp);
	def.hp_bonus = max(0, rpg.level_hp);
	def.skill_points = max(0, rpg.skill_points);
	def.perk_points = max(0, rpg.pending_perk_points);
	def.levels_since_perk = rpg.levels_since_perk;
	def.weapon_id = def.armour_id = def.ammo_id = "none";
	def.ammo_count = 0;
	return def;
}

vector<ChrDialogEntry> chrDialogEntries(const string &sheet_name, const string &folder) {
	vector<ChrDialogEntry> out;
	out.push_back({sheet_name, {}, sheet_name});
	for(auto &path : listChrFiles(folder)) {
		ChrDialogEntry entry;
		entry.label = entry.file = std::filesystem::path(path).stem().generic_string();
		CustomSoldierDef def;
		entry.info_name = loadChrFile(path, def) ? soldierSheetName(def) : entry.label;
		out.push_back(std::move(entry));
	}
	return out;
}

string chrDialogPath(const string &name, const string &folder) { return folder + "/" + name + ".chr"; }

ChrSaveCheck chrDialogCheck(const string &name, const string &folder) {
	if(hasInvalidSaveChars(name))
		return ChrSaveCheck::invalid_chars;
	if(name.empty())
		return ChrSaveCheck::no_name;
	std::error_code ec;
	if(std::filesystem::exists(chrDialogPath(name, folder), ec))
		return ChrSaveCheck::exists;
	return ChrSaveCheck::ok;
}

IColor chr_dialog_layout::selectedIconPixel(IColor c) {
	auto mix = [](int v, int to) {
		float f = float(v) / 255.0f, t = float(to) / 255.0f;
		return clamp(int((f + (t - f) * 0.5f) * 255.0f), 0, 255);
	};
	const IColor sel = selected_text_color;
	return IColor(mix(c.r, sel.r), mix(c.g, sel.g), mix(c.b, sel.b), c.a);
}

void premadeBaseSpecialInRange(int base[7], const string &race) {
	const auto &rules = retail::raceRules(race);
	for(int i = 0; i < 7; i++)
		base[i] = clamp(base[i], rules.stat_min[i], rules.stat_max[i]);
}

void retailPremadeSpecial(const int base[7], const string &race, const vector<string> &traits,
						  int out[7]) {
	int sd[7] = {}, kd[retail::num_skills] = {};
	const auto &db = PerkDatabase::instance();
	for(const auto &id : traits) {
		const auto *trait = db.findTrait(id);
		retail::traitModifiers(trait ? trait->name : id, sd, kd);
	}
	const auto &rules = retail::raceRules(race);
	for(int i = 0; i < 7; i++)
		out[i] = clamp(base[i] + sd[i], 1, rules.stat_max[i] + 2);
}

}
