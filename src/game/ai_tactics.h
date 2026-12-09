// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"
#include "game/entity.h"
#include <optional>

namespace game {

class Actor;
class ThinkingEntity;
class World;

struct EnemyTurnAP {
	float ap = 8.0f;
	float max_ap = 8.0f;
};

// Samples candidate walkable positions around the actor that break or reduce LOS
// from threat_pos and/or sit near solid wall/occluding cover.
std::optional<float3> findBestCoverSpot(const World &world, const Actor &actor, float3 threat_pos,
										float search_radius);

// Returns true when the actor is wounded (HP < 55%) or recently under fire.
bool shouldSeekCover(const Actor &actor, bool under_fire = false);

// Selects the closest visible alternate target from candidates when current_target
// is LOS-blocked. Returns true and sets out_target if a valid alternate is found.
bool selectBlockedAlternateTarget(const World &world, ThinkingEntity &entity,
								  EntityRef current_target, const vector<EntityRef> &candidates,
								  EntityRef &out_target);

} // namespace game
