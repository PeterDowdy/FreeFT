// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/ai_tactics.h"
#include "game/actor.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "navi_map.h"
#include <cmath>

namespace game {

static bool isStealthHidden(const World &world, const ThinkingEntity &observer, EntityRef target) {
	const auto *sp = SinglePlayerMode::activeInstance();
	if(!sp || !target)
		return false;
	const Actor *target_actor = const_cast<World &>(world).refEntity<Actor>(target);
	if(!target_actor || target_actor->factionId() == observer.factionId())
		return false;
	return sp->sneakHidden(&observer, target);
}

bool selectBlockedAlternateTarget(const World &world, ThinkingEntity &entity,
								  EntityRef current_target, const vector<EntityRef> &candidates,
								  EntityRef &out_target) {
	if(candidates.empty())
		return false;

	// If current target is still valid, detectable, and directly visible, no need to switch
	if(current_target && !isStealthHidden(world, entity, current_target) &&
	   entity.canSee(current_target))
		return false;

	EntityRef best;
	float best_dist = inf;
	FBox my_box = entity.boundingBox();

	for(const EntityRef &cand : candidates) {
		if(!cand || cand == current_target)
			continue;
		if(isStealthHidden(world, entity, cand))
			continue;
		if(!entity.canSee(cand))
			continue;
		float d = distance(my_box, world.refBBox(cand));
		if(d < best_dist) {
			best_dist = d;
			best = cand;
		}
	}

	if(!best)
		return false;
	out_target = best;
	return true;
}

} // namespace game
