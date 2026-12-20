// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"

namespace game {

// Retail world-map exploration (BOS.exe 0x6a3e60, called from the travel step 0x6ba780 with
// the squad's bos.cam cell; 65 x 34 cells of 75 px): cells have 3 states. The squad's cell
// becomes explored (2) and the cells within 1 seen (1); with the Scout perk (any squad member,
// stats+0x1dd -> campaign+0x20) explored within 1 and seen within 2. The world map
// (0x6bbd1d..0x6bbe67) leaves state 0 black, draws seen cells at half colour (0x8bde38 =
// 0.5, 0.5, 0.5) and explored ones in full.
struct WorldFogOfWar {
	static constexpr int kCols = 65;
	static constexpr int kRows = 34;

	float cells[kRows][kCols];

	WorldFogOfWar();

	void reset();
	void revealAround(float2 norm_pos, bool has_scout);
	// Seen or explored (drawn at all)
	bool isExplored(int col, int row) const;
	// Fully explored (state 2); a seen-only cell is drawn at half colour
	bool isFullyExplored(int col, int row) const;
	float sampleVisibility(float2 norm_pos) const;
	float exploredFraction() const;

	string serialize() const;
	bool deserialize(const string &data);
};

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
// Speed factor S: V * T * 1.75 (x1.25 Pathfinder) (0x6ba8ad); the squad moves 30 * S px per
// real second (dt capped at 0.1 s) and S is also passed to the encounter roll.
float retailWorldMapSpeedFactor(float vehicle_speed, bool pathfinder, float terrain = 1.0f);
// Random-force roll per frame (0x6bb0b1..): (clamp(maxW, 5, 50) / 10) * 0.004 * S, where maxW
// is the largest enabled force weight of the squad's bos.cam cell.
float retailEncounterChancePerFrame(float speed_factor, int max_weight = 50);
// Each of up to 4 extra forces joins with clamp(sumW, 5, 50) * 0.004.
float retailExtraForceChance(int weight_sum = 50);
// The YES/NO prompt is shown only if rand15 % M < the squad's best Outdoorsman (0x6bcaa0),
// M = 50 when every chosen force is "good", else 100; otherwise the squad is pulled in.
bool retailEncounterAsks(int rand15, int best_outdoorsman, bool all_good);

// Retail bos.cam world-map cells and terrain (converted by `convert` into data/campaign/
// world_cells.txt and world_terrain.png; see convertCampaignData in convert.cpp).
struct RetailWorldCell {
	// (index, weight) pairs, indices into retail::g_forces / the specials of retail::g_locations
	// (campaign.txt order) / retail::g_landscapes
	vector<Pair<int>> forces, specials, landscapes;
};
class RetailWorldData {
  public:
	static const RetailWorldData &instance(); // loads data/campaign/* on first use
	bool loadCells(const string &text);
	bool hasCells() const { return m_cols > 0; }
	bool hasTerrain() const { return !m_terrain.empty(); }
	void setTerrain(int2 size, vector<u8> values) { m_terrain_size = size, m_terrain = std::move(values); }
	// Cell under a world-map pixel position (0x6badda: x / 75, y / 75); null outside the grid
	const RetailWorldCell *cell(float2 world_px) const;
	// Terrain factor T at a world-map pixel (0x6ba987: map pixel at (x/2, y/2) / 255); 1 when
	// there is no terrain map or the point is off it. T < 0.05 is impassable (0x6ba9da).
	float terrain(float2 world_px) const;

  private:
	int m_cols = 0, m_rows = 0, m_cell_px = 75;
	vector<RetailWorldCell> m_cells; // column-major like bos.cam
	int2 m_terrain_size;
	vector<u8> m_terrain;
};
constexpr float retail_wm_impassable_terrain = 0.05f;

// Special encounter roll per frame (0x6bae15..0x6baf37): r = rand15 % min(sumW, 100);
// walking the cell's special weights, acc += w / 10 * F with F = 0.4 * S (0.004 * S * 100), or
// 1.5 with the Explorer perk; the first special with acc > r fires. Returns its index or -1.
int retailSpecialRoll(const vector<Pair<int>> &weights, int rand15, float speed_factor,
					  bool explorer);
// Weighted pick of a force among the enabled ones (0x6bb244..): r = rand15 % sumW, the first
// with running sum > r. `enabled` filters indices; returns -1 if none.
template <class Enabled>
int retailForcePick(const vector<Pair<int>> &weights, int rand15, const Enabled &enabled) {
	int sum = 0;
	for(auto &[idx, w] : weights)
		if(enabled(idx))
			sum += w;
	int r = (sum & 0xffff) ? rand15 % (sum & 0xffff) : 0;
	int acc = 0;
	for(auto &[idx, w] : weights)
		if(enabled(idx) && (acc += w) > r)
			return idx;
	return -1;
}
// Landscape pick (0x6bab20): r = rand15 % sumW; the first landscape whose running sum > r, as
// the force pick does; -1 when the weights sum to 0. Retail bug W3: retail picked the first
// running sum >= r and returned landscape 0 (missionY01) on r == 0, so a zero-weight landscape
// could be chosen; fixed. `count` is the number of landscapes in the cell vector.
int retailLandscapePick(const vector<Pair<int>> &weights, int count, int rand15);


// Encounter flash (0x6bb06f / 0x6bcaa0): when a special or a force fires, a repeating 180 ms
// timer (0x8aeb28) bumps a counter starting at 1; the squad icon is gui/misc/worldm/encounter
// on odd counts and encounterALT on even ones (0x6bc20b); once the counter passes 7 the
// special map loads (0x6bcbb2) or the force prompt / pull-in runs. So the flash lasts 7 ticks.
constexpr float retail_wm_flash_tick = 0.18f;
constexpr int retail_wm_flash_last_count = 7;
inline int retailEncounterFlashCount(float seconds) {
	return 1 + int(std::max(0.0f, seconds) / retail_wm_flash_tick);
}
inline bool retailEncounterFlashDone(float seconds) {
	return retailEncounterFlashCount(seconds) > retail_wm_flash_last_count;
}

vector<string> discoverSpecialEncounterMaps(const string &maps_dir = "data/maps");


} // namespace game
