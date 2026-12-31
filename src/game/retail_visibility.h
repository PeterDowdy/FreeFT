// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/combat_rules.h"

namespace game {

// BOS 1.27 0x4ff3d3..0x4ff466 compares 3-D distance between points
// at 90% of unit height. Exactly 50 tiles is still in range.
constexpr float retail_los_range = 50.0f * world_units_per_retail_tile;

inline float3 retailSightPoint(const FBox &box) {
	return asXZY(box.center().xz(), box.y() + 0.9f * box.height());
}

inline bool retailSightInRange(float3 from, float3 to) {
	float3 d = to - from;
	return dot(d, d) <= retail_los_range * retail_los_range;
}

// The AI search sphere (0x51fb1e, 0x62f500) is distinct from direct LOS
// and from the short-range sense check used by the squad view.
struct RetailSightSphere {
	float3 center;
	float radius;

	bool contains(float3 point) const { return distance(center, point) <= radius; }
};

inline RetailSightSphere retailSightSphere(float3 feet, float2 dir, int pe, bool sleeping) {
	if(sleeping)
		return {feet, ai_sleeping_sight_tiles * world_units_per_retail_tile};
	float r = (2.5f * pe + 2.0f) * world_units_per_retail_tile;
	return {feet + asXZY(dir, 0.0f) * (0.4f * r), r};
}

// Retail visibility of an entity in one client's view (BOS.exe 1.27, fin18).
// The view pass 0x6e3260 runs 0x6e5910 for every entity. It asks 0x508ff0 whether the
// local player's squad sees it. 0x508ff0 asks 0x5e3210(member, target, sense = 1, 0) for
// every living member. The answer is 1 if any member has it in line of sight (0x553790), else
// 2 if any member only senses it, else 0.
// 0x5e3210 gives 0 at once for a concealed target (vfunc 0x3b8: sneaking / in a vehicle) that is
// not an ally (0x5e6ac0). It gives 2 when the target is not dead (vfunc 0xf8) and lies within
// 1.2 x the member's current Perception (stats +0x5 +0x8 = +0xd) retail tiles of the member's
// position (+0x9a, 3-D; constant 0x80c110), with a height difference target - member in
// (-1, 2.5) tiles (0x809e54 / 0x80c174). A line of sight (0x553790) makes it 1.
enum class RetailSight { none = 0, seen = 1, sensed = 2 };

// The sense term of 0x5e3210 in FreeFT units (1 retail tile = 4 units, height included:
// tile_map_legacy scales retail y by 4 too). Positions are the units' feet (bbox bottom
// centre). Perception <= 0 senses nothing.
inline bool retailSenses(const float3 &member_pos, const float3 &target_pos, int perception) {
	if(perception <= 0)
		return false;
	float3 d = (target_pos - member_pos) * (1.0f / world_units_per_retail_tile);
	if(!(d.y > -1.0f && d.y < 2.5f))
		return false;
	float r = float(perception) * 1.2f;
	return d.x * d.x + d.y * d.y + d.z * d.z < r * r;
}

// Entity flags +0xb2 kept by 0x6e5910:
//  0x10 "drawn": the fade alpha moved this frame or the entity is visible (seen or sensed);
//       the entity is drawn only with it set (0x6e32ed).
//  0x20 "sensed only": set when the answer is 2, cleared when it is 1; when it is 0 the bit is
//       kept while the entity is still drawn (fading out), else cleared.
// A sensed-only entity is drawn but gets no hover name (0x4a2787), no hit-% box (0x4a1580) and
// no Say: text over it (ClientWindow 0x4776e0 needs 0x10 set and 0x20 clear).
inline bool retailSensedOnly(bool was_sensed, RetailSight sight, bool still_drawn) {
	if(sight == RetailSight::sensed)
		return true;
	if(sight == RetailSight::seen)
		return false;
	return still_drawn && was_sensed;
}

}
