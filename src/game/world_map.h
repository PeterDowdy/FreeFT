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


vector<string> discoverSpecialEncounterMaps(const string &maps_dir = "data/maps");


} // namespace game
