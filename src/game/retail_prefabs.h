// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.
//
// Retail campaign starting characters ("PREFABS - STARTING CHARACTERS", locale/game/characters.txt):
// entities/Special/prefab/prefab1..5.ent (Mick, Snake, Peter, Betty, Wilma). Base SPECIAL, age,
// sex, tag skills and optional traits come from the decoded .ent (extracted/entities.jsonl);
// the select-character screen (back/sel_char) cycles them and MODIFY opens them in CharCreate.

#pragma once

#include "base.h"
#include "game/sprite_colors.h"

namespace game {

struct SoldierRPG;

struct RetailPrefab {
	const char *key; // CORE_prefabN: name_/desc_ locale keys, char/ and char/big/ portraits
	const char *name;
	const char *story;
	bool female;
	int age;
	int special[7]; // base S P E C I A L (before trait modifiers)
	int tags[3];	// SkillId
	const char *traits[2];
};

CSpan<RetailPrefab> retailPrefabs();
// Localized name / story (locale/game/characters.txt name_/desc_<key>)
string retailPrefabName(const RetailPrefab &);
string retailPrefabStory(const RetailPrefab &);
// The prefab's retail Skin / Hair / Team colours
SpriteColors retailPrefabColors(const RetailPrefab &);
// Finalized starting soldier: base SPECIAL, tags and traits with the retail creation rules
SoldierRPG retailPrefabSoldier(const RetailPrefab &);

}
