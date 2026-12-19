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

// Selects the closest visible alternate target from candidates when current_target
// is LOS-blocked. Returns true and sets out_target if a valid alternate is found.
bool selectBlockedAlternateTarget(const World &world, ThinkingEntity &entity,
								  EntityRef current_target, const vector<EntityRef> &candidates,
								  EntityRef &out_target);

} // namespace game
