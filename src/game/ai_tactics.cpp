// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/ai_tactics.h"
#include "game/actor.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "navi_map.h"
#include <cmath>

namespace game {

bool shouldSeekCover(const Actor &actor, bool under_fire) {
	if(actor.isDead() || actor.isDying())
		return false;
	float max_hp = actor.proto().actor->hit_points;
	if(max_hp > 0.0f && float(actor.hitPoints()) < max_hp * 0.55f)
		return true;
	return under_fire;
}

std::optional<float3> findBestCoverSpot(const World &world, const Actor &actor, float3 threat_pos,
										float search_radius) {
	if(search_radius <= 1.0f)
		return std::nullopt;

	const NaviMap *navi_map = world.naviMap(actor.ref());
	if(!navi_map)
		return std::nullopt;

	float3 origin = actor.pos();
	float3 threat_eye = threat_pos + float3(0.0f, 5.0f, 0.0f);
	float cur_dist_to_threat = distance(origin, threat_pos);

	constexpr int kAngleSteps = 12;
	constexpr int kRingCount = 3;
	const float ring_fracs[kRingCount] = {0.40f, 0.70f, 1.0f};
	const float3 wall_dirs[4] = {
		float3(4.0f, 0.0f, 0.0f),
		float3(-4.0f, 0.0f, 0.0f),
		float3(0.0f, 0.0f, 4.0f),
		float3(0.0f, 0.0f, -4.0f),
	};

	bool found_any = false;
	float best_score = -1e9f;
	float3 best_pos = origin;

	for(int r = 0; r < kRingCount; r++) {
		float rad = search_radius * ring_fracs[r];
		for(int a = 0; a < kAngleSteps; a++) {
			float angle = (6.2831853f * float(a)) / float(kAngleSteps);
			float3 cand = origin + float3(std::cos(angle) * rad, 0.0f, std::sin(angle) * rad);

			if(!navi_map->isReachable((int3)cand, (int3)origin))
				continue;

			float move_dist = distance(origin, cand);
			if(move_dist < 2.0f)
				continue;

			float3 cand_eye = cand + float3(0.0f, 5.0f, 0.0f);
			float threat_seg_len = distance(cand_eye, threat_eye);

			bool breaks_los = false;
			if(threat_seg_len > 1.0f) {
				Intersection hit = world.trace(
					Segment3F(cand_eye, threat_eye),
					{Flags::wall_tile | Flags::door | Flags::occluding, actor.ref()});
				if(hit && hit.distance() + 1.5f < threat_seg_len)
					breaks_los = true;
			}

			// Check for adjacent wall/occluding cover near the candidate spot
			bool near_wall = false;
			float3 cand_waist = cand + float3(0.0f, 3.0f, 0.0f);
			for(int d = 0; d < 4; d++) {
				Intersection wall_hit = world.trace(
					Segment3F(cand_waist, cand_waist + wall_dirs[d]),
					{Flags::wall_tile | Flags::occluding, actor.ref()});
				if(wall_hit && wall_hit.distance() <= 4.0f) {
					near_wall = true;
					break;
				}
			}

			if(!breaks_los && !near_wall)
				continue;

			float cand_dist_to_threat = distance(cand, threat_pos);
			float score = 0.0f;
			if(breaks_los)
				score += 50.0f;
			if(near_wall)
				score += 20.0f;
			// Prefer spots that increase distance from threat slightly and aren't too far to walk
			score += clamp((cand_dist_to_threat - cur_dist_to_threat) * 0.6f, -15.0f, 20.0f);
			score -= move_dist * 0.45f;

			if(score > best_score) {
				best_score = score;
				best_pos = cand;
				found_any = true;
			}
		}
	}

	if(!found_any)
		return std::nullopt;
	return best_pos;
}

static bool isStealthHidden(const World &world, const ThinkingEntity &observer, EntityRef target) {
	const auto *sp = SinglePlayerMode::activeInstance();
	if(!sp || !target)
		return false;
	const Actor *target_actor = const_cast<World &>(world).refEntity<Actor>(target);
	if(!target_actor || target_actor->factionId() == observer.factionId())
		return false;
	float sneak_factor = sp->rpgSneakDetectionFactor(target);
	if(sneak_factor >= 1.0f)
		return false;
	float d = distance(observer.boundingBox(), target_actor->boundingBox());
	return d > 36.0f * sneak_factor;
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
