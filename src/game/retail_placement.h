// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

// Retail free-spot placement of an arriving vehicle (BOS.exe 0x4f6720 -> 0x506820 -> 0x505c20)

#include "base.h"
#include "game/combat_rules.h"
#include <cmath>
#include <functional>

namespace game {

// Retail vehicle footprint (entities/vehicles/*.ent Width, Length, Height, retail units):
// Buggy 1.6 x 3.25 x 1.5, APC / Nuke APC 3.0 x 4.5 x 3.25, Hummer 2.05 x 4.0 x 2.25,
// Scouter 1.6 x (Length unset: 0x585376 default 3.5) x 2.25, Tank 2.0 x 4.25 x 1.75.
// Returned in FreeFT units (x 4) as the axis-aligned box of the hull turned by dir_angle
// (same convention as VehicleInstance::boundingBox: width along x at angle 0).

inline float3 retailVehicleFootprint(const string &type, float dir_angle) {
	string t = toLower(type);
	float w = 3.0f, l = 4.5f, h = 3.25f; // APC, Nuke APC and the default
	if(t.find("buggy") != string::npos)
		w = 1.6f, l = 3.25f, h = 1.5f;
	else if(t.find("hummer") != string::npos)
		w = 2.05f, l = 4.0f, h = 2.25f;
	else if(t.find("scout") != string::npos)
		w = 1.6f, l = 3.5f, h = 2.25f;
	else if(t.find("tank") != string::npos)
		w = 2.0f, l = 4.25f, h = 1.75f;
	float hx = w * world_units_per_retail_tile * 0.5f, hz = l * world_units_per_retail_tile * 0.5f;
	float c = std::abs(std::cos(dir_angle)), s = std::abs(std::sin(dir_angle));
	return float3(2.0f * (hx * c + hz * s), h * world_units_per_retail_tile,
				  2.0f * (hx * s + hz * c));
}

// Free-cell test of BOS.exe 0x505c20 (called by the ring search 0x506820). The entity's own
// box (size from its bbox, centred on the cell in x / z, bottom at the cell's y) must hold
// nothing (query 0x6e73e0, the entity itself excluded), and the same box 0.25 retail units
// (1 FreeFT unit) lower must hit something (a floor under it). Heights tried, in order: y,
// y - 0.25, y - 0.5, then y + 0.25, y + 0.5, y + 0.75 (step 0x7fd598 = 0.25). Box corners are
// truncated to the quarter grid (fistp with chop). Returns the accepted position or false.
inline bool retailFreeCellTest(const float3 &cell_pos, const float3 &size,
						const std::function<bool(const FBox &)> &occupied, float3 &out_pos) {
	auto boxAt = [&](float y) {
		float3 bmin(std::trunc(cell_pos.x - size.x * 0.5f), std::trunc(y),
					std::trunc(cell_pos.z - size.z * 0.5f));
		return FBox(bmin, bmin + size);
	};
	static const float dys[6] = {0.0f, -1.0f, -2.0f, 1.0f, 2.0f, 3.0f};
	for(float dy : dys) {
		float y = cell_pos.y + dy;
		if(occupied(boxAt(y)))
			continue;
		if(occupied(boxAt(y - 1.0f))) {
			out_pos = float3(cell_pos.x, y, cell_pos.z);
			return true;
		}
	}
	return false;
}

}
