// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"
#include "game/combat_rules.h"
#include "game/entity.h"
#include <optional>

namespace game {

class Actor;
class ThinkingEntity;
class World;

struct EnemyTurnAP {
	float ap = 8.0f;
	float max_ap = 8.0f;
	AITurnProgress progress; // fin24: BaseAI 0x5128f0 turn-end bookkeeping
};

// Selects the closest visible alternate target from candidates when current_target
// is LOS-blocked. Returns true and sets out_target if a valid alternate is found.
bool selectBlockedAlternateTarget(const World &world, ThinkingEntity &entity,
								  EntityRef current_target, const vector<EntityRef> &candidates,
								  EntityRef &out_target);

} // namespace game
