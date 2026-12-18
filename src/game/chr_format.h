// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"

namespace game {

struct CustomSoldierDef {
	static constexpr int kNumSpecial = 7;
	static constexpr int kNumSkills = 15;
	static constexpr int kMinSpecial = 1;
	static constexpr int kMaxSpecial = 10;
	static constexpr int kMinSkill = 0;
	static constexpr int kMaxSkill = 200;
	static constexpr int kMaxItems = 40;

	string name = "Recruit";
	string race = "human";
	string actor_proto = "male";
	int special[kNumSpecial] = {5, 5, 5, 5, 5, 5, 5};
	vector<string> traits;
	int skills[kNumSkills] = {35, 25, 25, 30, 30, 25, 20, 20, 20, 15, 15, 15, 15, 15, 15};
	vector<string> perks;
	string weapon_id = "pistol_9mm";
	string armour_id = "leather";
	string ammo_id = "ammo_9mm";
	int ammo_count = 30;
	// Extra max HP from levels (retail attribute 18); only premade pool soldiers have it
	int hp_bonus = 0;
	// Retail item entity paths carried into the match (premade kit + MP store purchases,
	// e.g. "entities/weapons/Rifles/ak47Rifle.ent"). When set they replace weapon/armour/ammo.
	vector<string> items;
	// Experience carried between MP maps (net.allowXP, 1.27)
	int xp = 0;
};

const char *specialStatName(int index);
const char *specialStatShortName(int index);
const char *skillName(int index);
int evaluatePointBuyCost(const CustomSoldierDef &s);
bool saveChrFile(const string &path, const CustomSoldierDef &s);
bool loadChrFile(const string &path, CustomSoldierDef &out);
// Parses a <character> node (the .chr XML format, also used by data/mp_pool.xml)
bool loadChrNode(CXmlNode, CustomSoldierDef &out);
vector<string> listChrFiles(const string &dir = "data/characters");

// Network form of a soldier (MP squads keep SPECIAL / skills / perks on the server).
// load() clamps every value into its legal range.
void saveSoldier(MemoryStream &, const CustomSoldierDef &);
void loadSoldier(MemoryStream &, CustomSoldierDef &);
// Retail hit points: 15 + STR + 2 x END + level bonus
int soldierMaxHitPoints(const CustomSoldierDef &);
// Same SPECIAL, skills, perks, traits and race (name and equipment may differ)
bool sameSoldierSheet(const CustomSoldierDef &, const CustomSoldierDef &);
// Splits "a;b;c" retail item lists
vector<string> splitItemList(Str list);

}
