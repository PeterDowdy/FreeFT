// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

// Retail free-spot placement of units and vehicles arriving on a map (BOS.exe 0x4f6720 ->
// 0x506660 -> 0x506820 -> 0x505c20)

#include "base.h"
#include "game/combat_rules.h"
#include <cmath>
#include <functional>

namespace game {

// The box 0x505c20 tests for an entity is its registered integer bbox (entity +0x8..+0x1c),
// whose size is the sprite's bbox (.spr header sizeX / sizeY / sizeZ, quarter units = FreeFT
// units); the hull rectangle of 0x581370 (.ent Width x Length, turned by the heading) is only
// the driving collision test (its one caller is 0x580d80). Vehicle sprites: APC / Nuke APC
// 22 x 11 x 22, Buggy 16 x 6 x 16, Hummer 21 x 8 x 21, Scouter 18 x 8 x 18, Tank 22 x 6 x 22.
// Square, so the heading never changes the box (veh17: fits all 11 retail6 B01 cases).
inline int3 retailVehicleSpriteBox(const string &type) {
	string t = toLower(type);
	if(t.find("buggy") != string::npos)
		return int3(16, 6, 16);
	if(t.find("hummer") != string::npos)
		return int3(21, 8, 21);
	if(t.find("scout") != string::npos)
		return int3(18, 8, 18);
	if(t.find("tank") != string::npos)
		return int3(22, 6, 22);
	return int3(22, 11, 22); // APC, Nuke APC and the default
}

// An entity's integer box around its position, as BOS.exe builds it: min = trunc(4 * pos -
// size / 2) on x and z, max = min + size; bottom at trunc(4 * y). The converter maps retail
// (x, z) to FreeFT (-z, -x) (tile_map_legacy.cpp), so in FreeFT units the box ends at
// ceil(p + size / 2) on x and z. Positions are positive on every map, so trunc = floor.
inline FBox retailCentredBox(const float3 &pos, const float3 &size) {
	float x1 = std::ceil(pos.x + size.x * 0.5f), z1 = std::ceil(pos.z + size.z * 0.5f);
	float y0 = std::floor(pos.y);
	return FBox(float3(x1 - size.x, y0, z1 - size.z), float3(x1, y0 + size.y, z1));
}

// Free-cell test of BOS.exe 0x505c20 (called by the ring search 0x506820). The entity's own
// box (retailCentredBox on the cell) must hold nothing (query 0x6e73e0: strict overlap with
// tiles and other entities' boxes, the entity itself excluded), and the same box 0.25 retail
// units (1 FreeFT unit) lower must hit something (a floor under it). Heights tried, in order:
// y, y - 0.25, y - 0.5, then y + 0.25, y + 0.5, y + 0.75 (step 0x7fd598 = 0.25). Returns the
// accepted position or false.
inline bool retailFreeCellTest(const float3 &cell_pos, const float3 &size,
							   const std::function<bool(const FBox &)> &occupied, float3 &out_pos) {
	static const float dys[6] = {0.0f, -1.0f, -2.0f, 1.0f, 2.0f, 3.0f};
	for(float dy : dys) {
		float3 p(cell_pos.x, cell_pos.y + dy, cell_pos.z);
		if(occupied(retailCentredBox(p, size)))
			continue;
		if(occupied(retailCentredBox(p - float3(0.0f, 1.0f, 0.0f), size))) {
			out_pos = p;
			return true;
		}
	}
	return false;
}

// Ring search of BOS.exe 0x506820 around `start` (FreeFT units): the start cell is the retail
// trunc(4 * pos) (FreeFT: ceil on the mirrored x / z, floor on y) and is itself never tested;
// rings 1..max_rings in retailPlacementRing order (retail cell (x, z) -> FreeFT (-z, -x)).
// The first cell retailFreeCellTest accepts wins. max_rings: 8, or 128 for vehicles and units
// (0x506820: 0x80 when the entity's vfunc 0xe8 or 0xdc answers yes).
// Retail bug E4: the arriving vehicle is put at formation slot 3 (0x4f6720), but the search
// always starts at ring 1, so slot 3 itself was never used; fixed: `test_start` (the vehicle's
// arrival) tests the start cell first (ring 0).
inline bool retailRingSearch(const float3 &start, const float3 &size, int max_rings,
							 const std::function<bool(const FBox &)> &occupied, float3 &out_pos,
							 bool test_start = false) {
	float3 center(std::ceil(start.x), std::floor(start.y), std::ceil(start.z));
	if(test_start && retailFreeCellTest(center, size, occupied, out_pos))
		return true;
	std::vector<std::pair<int, int>> cells;
	for(int ring = 1; ring <= max_rings; ring++) {
		retailPlacementRing(ring, cells);
		for(auto [cx, cz] : cells) {
			float3 cand(center.x - float(cz), center.y, center.z - float(cx));
			if(retailFreeCellTest(cand, size, occupied, out_pos))
				return true;
		}
	}
	return false;
}

}
