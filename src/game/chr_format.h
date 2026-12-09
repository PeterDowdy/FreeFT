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
};

const char *specialStatName(int index);
const char *specialStatShortName(int index);
const char *skillName(int index);
int evaluatePointBuyCost(const CustomSoldierDef &s);
bool saveChrFile(const string &path, const CustomSoldierDef &s);
bool loadChrFile(const string &path, CustomSoldierDef &out);
vector<string> listChrFiles(const string &dir = "data/characters");

}
