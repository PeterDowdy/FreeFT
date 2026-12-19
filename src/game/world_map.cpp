// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/world_map.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <sstream>

namespace game {

namespace {

string toLowerAscii(const string &s) {
	string out = s;
	for(char &c : out)
		c = (char)std::tolower((unsigned char)c);
	return out;
}

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

} // namespace

const char *terrainName(WorldTerrain terrain) {
	switch(terrain) {
	case WorldTerrain::road:
		return "Highway";
	case WorldTerrain::wasteland:
		return "Wasteland";
	case WorldTerrain::desert:
		return "Arid Plains";
	case WorldTerrain::mountain:
		return "Rocky Mountains";
	case WorldTerrain::city:
		return "Urban Ruins";
	case WorldTerrain::river:
		return "River Basin";
	}
	return "Wasteland";
}

// Retail Fallout Tactics' world map has no terrain types: travel speed and encounter chance do
// not depend on where the squad is. FreeFT's invented terrain zones (cities, rivers, interstates,
// mountains with their own speed / encounter multipliers) were removed; these stay as neutral
// stubs because the world-map UI still calls them.
WorldTerrain sampleTerrain(float2) { return WorldTerrain::wasteland; }

float terrainSpeedMult(WorldTerrain) { return 1.0f; }

float terrainEncounterRate(WorldTerrain) { return 1.0f; }

float retailWorldMapVehicleSpeed(const string &vehicle) {
	string lo = toLower(vehicle);
	if(lo.empty() || lo.find("none") != string::npos || lo.find("foot") != string::npos)
		return 1.0f;
	if(lo.find("apc") != string::npos || lo.find("tank") != string::npos ||
	   lo.find("nuke") != string::npos)
		return 2.0f;
	return 3.0f;
}

float retailWorldMapSpeedFactor(float vehicle_speed, bool pathfinder) {
	// 0x6ba8ad..0x6ba8d1: [wm+0x23] * T * 1.75 (0x82daec), * 1.25 (0x809574) with Pathfinder
	return vehicle_speed * 1.75f * (pathfinder ? 1.25f : 1.0f);
}

float retailWorldMapFramesPerPixel(float vehicle_speed, bool pathfinder) {
	// step = dt * 30 (0x80afc0) * S px per frame, dt = 1 / fps
	float px_per_frame = 30.0f * retailWorldMapSpeedFactor(vehicle_speed, pathfinder) /
						 retail_wm_nominal_fps;
	return 1.0f / px_per_frame;
}

float retailEncounterChancePerFrame(float speed_factor, int max_weight) {
	float b = float(std::clamp(max_weight, 5, 50));
	return (b / 10.0f) * 0.004f * speed_factor;
}

float retailExtraForceChance(int weight_sum) {
	return float(std::clamp(weight_sum, 5, 50)) * 0.004f;
}

bool retailEncounterAsks(int rand15, int best_outdoorsman, bool all_good) {
	int m = all_good ? 50 : 100; // 0x6bc980
	return (rand15 % m) < best_outdoorsman;
}

bool rollOutdoorsmanAvoid(int outdoorsman_skill, int luck) {
	int skill_clamped = std::max(0, std::min(300, outdoorsman_skill));
	int luck_clamped = std::max(1, std::min(10, luck));
	// Retail-inspired formula: Outdoorsman drives primary evade chance, Luck gives a slight edge, capped at 95%
	int avoid_chance = std::min(95, (skill_clamped / 2) + luck_clamped * 2);
	int roll = std::rand() % 100;
	return roll < avoid_chance;
}

WorldFogOfWar::WorldFogOfWar() { reset(); }

void WorldFogOfWar::reset() {
	for(int r = 0; r < kRows; r++)
		for(int c = 0; c < kCols; c++)
			cells[r][c] = 0.0f;
}

void WorldFogOfWar::revealAround(float2 norm_pos, float radius, bool has_scout) {
	float eff_radius = std::max(0.02f, radius * (has_scout ? 1.45f : 1.0f));
	float inner_radius = eff_radius * 0.55f;
	float2 center(clamp01(norm_pos.x), clamp01(norm_pos.y));

	for(int r = 0; r < kRows; r++) {
		float cy = (r + 0.5f) / (float)kRows;
		for(int c = 0; c < kCols; c++) {
			float cx = (c + 0.5f) / (float)kCols;
			float dx = cx - center.x;
			float dy = cy - center.y;
			float dist = std::sqrt(dx * dx + dy * dy);
			if(dist >= eff_radius)
				continue;
			float vis = 1.0f;
			if(dist > inner_radius) {
				float t = (dist - inner_radius) / std::max(1e-4f, eff_radius - inner_radius);
				vis = 1.0f - t * t * (3.0f - 2.0f * t); // smoothstep falloff
			}
			if(vis > cells[r][c])
				cells[r][c] = vis;
		}
	}
}

float WorldFogOfWar::sampleVisibility(float2 norm_pos) const {
	float gx = clamp01(norm_pos.x) * (float)(kCols - 1);
	float gy = clamp01(norm_pos.y) * (float)(kRows - 1);
	int c0 = std::max(0, std::min(kCols - 1, (int)std::floor(gx)));
	int r0 = std::max(0, std::min(kRows - 1, (int)std::floor(gy)));
	int c1 = std::min(kCols - 1, c0 + 1);
	int r1 = std::min(kRows - 1, r0 + 1);
	float tx = gx - (float)c0;
	float ty = gy - (float)r0;

	float v00 = cells[r0][c0];
	float v10 = cells[r0][c1];
	float v01 = cells[r1][c0];
	float v11 = cells[r1][c1];
	float top = v00 + (v10 - v00) * tx;
	float bot = v01 + (v11 - v01) * tx;
	return clamp01(top + (bot - top) * ty);
}

float WorldFogOfWar::exploredFraction() const {
	float sum = 0.0f;
	for(int r = 0; r < kRows; r++)
		for(int c = 0; c < kCols; c++)
			sum += cells[r][c];
	return sum / (float)(kRows * kCols);
}

string WorldFogOfWar::serialize() const {
	// Compact hex encoding: 2 hex digits per cell (0..255)
	static const char kHex[] = "0123456789ABCDEF";
	string out;
	out.reserve((size_t)kRows * kCols * 2);
	for(int r = 0; r < kRows; r++) {
		for(int c = 0; c < kCols; c++) {
			int q = std::max(0, std::min(255, (int)std::lround(cells[r][c] * 255.0f)));
			out.push_back(kHex[(q >> 4) & 0xF]);
			out.push_back(kHex[q & 0xF]);
		}
	}
	return out;
}

bool WorldFogOfWar::deserialize(const string &data) {
	if(data.size() != (size_t)kRows * kCols * 2)
		return false;
	auto hexVal = [](char ch) -> int {
		if(ch >= '0' && ch <= '9')
			return ch - '0';
		if(ch >= 'A' && ch <= 'F')
			return 10 + (ch - 'A');
		if(ch >= 'a' && ch <= 'f')
			return 10 + (ch - 'a');
		return -1;
	};
	size_t idx = 0;
	for(int r = 0; r < kRows; r++) {
		for(int c = 0; c < kCols; c++) {
			int hi = hexVal(data[idx++]);
			int lo = hexVal(data[idx++]);
			if(hi < 0 || lo < 0)
				return false;
			cells[r][c] = (float)((hi << 4) | lo) / 255.0f;
		}
	}
	return true;
}

vector<string> discoverSpecialEncounterMaps(const string &maps_dir) {
	namespace fs = std::filesystem;
	vector<string> found;
	std::error_code ec;
	fs::path dir(maps_dir);
	if(!fs::exists(dir, ec) || !fs::is_directory(dir, ec))
		return found;

	for(const auto &entry : fs::directory_iterator(dir, ec)) {
		if(!entry.is_regular_file(ec))
			continue;
		fs::path p = entry.path();
		if(toLowerAscii(p.extension().string()) != ".xml")
			continue;
		string fname = p.filename().string();
		string low = toLowerAscii(fname);
		if(low.starts_with("missionz") || low.find("special") != string::npos)
			found.push_back(fname);
	}
	std::sort(found.begin(), found.end());
	return found;
}

} // namespace game
