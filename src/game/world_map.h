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
// Retail world-map travel (BOS.exe; see world_map.cpp for addresses).
// The clock gains 20 game minutes per rendered frame while the squad moves (0x6b5a00) and
// 20 minutes when the world map is entered or loaded (0x6b56ac); the squad moves
// 52.5 * V * T px per real second (0x6ba780; V 1 on foot, 2 or 3 in a vehicle, T terrain),
// x1.25 with Pathfinder. FreeFT replays that at a fixed nominal frame rate.
constexpr int retail_wm_minutes_per_frame = 20;
constexpr float retail_wm_px_per_second = 52.5f;
// Fitted to the measured legs (FINDINGS R3.3: 149 px in a median ~160 game hours, i.e. ~480
// frames on foot, which is ~170 fps on the lab machine).
constexpr float retail_wm_nominal_fps = 168.0f;
// World-map vehicle factor V (0x588d70): 2 for the slow vehicles ("Max Speed" 2.0: APC, tank,
// nuke carrier), 3 for the others; 1 on foot.
float retailWorldMapVehicleSpeed(const string &vehicle);
// Retail frames spent per map pixel.
float retailWorldMapFramesPerPixel(float vehicle_speed, bool pathfinder);
// Speed factor S passed to the encounter roll: V * T * 1.75 (x1.25 Pathfinder), T = 1.
float retailWorldMapSpeedFactor(float vehicle_speed, bool pathfinder);
// Random-force roll per frame (0x6bb0b1..): (clamp(maxW, 5, 50) / 10) * 0.004 * S, where maxW
// is the largest enabled force weight of the map cell. FreeFT does not decode the bos.cam cell
// weights and uses 50 (0.035 per frame on foot, which matches the measured ~3%).
float retailEncounterChancePerFrame(float speed_factor, int max_weight = 50);
// Each of up to 4 extra forces joins with clamp(sumW, 5, 50) * 0.004.
float retailExtraForceChance(int weight_sum = 50);
// The YES/NO prompt is shown only if rand15 % M < the squad's best Outdoorsman (0x6bcaa0),
// M = 50 when every chosen force is "good", else 100; otherwise the squad is pulled in.
bool retailEncounterAsks(int rand15, int best_outdoorsman, bool all_good);
// FreeFT-only Outdoorsman/Luck evade roll; retail NO always resumes travel. Unused.
bool rollOutdoorsmanAvoid(int outdoorsman_skill, int luck);


vector<string> discoverSpecialEncounterMaps(const string &maps_dir = "data/maps");


} // namespace game
