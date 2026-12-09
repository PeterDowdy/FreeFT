// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"

namespace game {

enum class WorldTerrain {
	road,
	wasteland,
	desert,
	mountain,
	city,
	river,
};

struct WorldLocation {
	string id;
	string name;
	string map_file;
	float2 norm_pos;
	int act = 1;
	bool is_bunker = false;
	string prereq_mission;
};

struct SpecialEncounterDef {
	string id;
	string title;
	string desc;
	string map_file;
	int min_luck = 5;
	int scrip_reward = 0;
	int xp_reward = 0;
	string item_reward;
};

struct WorldFogOfWar {
	static constexpr int kCols = 48;
	static constexpr int kRows = 32;

	float cells[kRows][kCols];

	WorldFogOfWar();

	void reset();
	void revealAround(float2 norm_pos, float radius, bool has_scout);
	float sampleVisibility(float2 norm_pos) const;
	float exploredFraction() const;

	string serialize() const;
	bool deserialize(const string &data);
};

const char *terrainName(WorldTerrain terrain);
WorldTerrain sampleTerrain(float2 norm_pos);
float terrainSpeedMult(WorldTerrain terrain);
float terrainEncounterRate(WorldTerrain terrain);
bool rollOutdoorsmanAvoid(int outdoorsman_skill, int luck);

const vector<WorldLocation> &midwestWorldLocations();
const WorldLocation *findWorldLocationById(const string &id);
const WorldLocation *findWorldLocationByMap(const string &map_file);

const vector<SpecialEncounterDef> &specialEncounters();
vector<string> discoverSpecialEncounterMaps(const string &maps_dir = "data/maps");
const SpecialEncounterDef *rollSpecialEncounter(int leader_luck, const vector<string> &seen_ids,
												const string &maps_dir = "data/maps");

} // namespace game
