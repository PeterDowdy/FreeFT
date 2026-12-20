// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail multi-round fire resolution (bursts, shotgun cones, shots at a spot); the rules are in
// burst_rules.h. FreeFT units: 4 per retail tile.

#include "game/actor.h"
#include "game/brain.h"
#include "game/burst_rules.h"
#include "game/character_rules.h"
#include "game/combat_rules.h"
#include "game/combat_text.h"
#include "game/faction.h"
#include "game/single_player_mode.h"
#include "game/weapon.h"
#include "game/world.h"
#include <algorithm>
#include <cmath>

namespace game {

namespace {
	RetailSpread retailSpreadOf(const WeaponMode *wmode, AttackMode mode) {
		if(wmode) {
			switch(wmode->spread) {
			case SpreadType::burst:
				return RetailSpread::burst;
			case SpreadType::cone:
				return RetailSpread::cone;
			case SpreadType::radial:
				return RetailSpread::radial;
			case SpreadType::spray:
				return RetailSpread::spray;
			default:
				return RetailSpread::none;
			}
		}
		return mode == AttackMode::burst ? RetailSpread::burst : RetailSpread::none;
	}

	float3 aimOrigin(const Actor &actor) { return actor.boundingBox().center(); }

	float fireAngle(const float3 &origin, const float3 &to_entity, const float3 &aim_point) {
		float3 u = to_entity - origin, v = aim_point - origin;
		float lu = length(u), lv = length(v);
		if(lu < 0.0001f || lv < 0.0001f)
			return 0.0f; // retail: a zero vector normalizes to 0 -> cos 0 -> angle 0.5
		return retailFireConeAngle(dot(u, v) / (lu * lv));
	}

	// Relation 0x5e6790 > 0: same team (10) or a positive alignment
	bool retailFriendly(const World &world, int self, int other) {
		if(self == other)
			return true;
		const FactionRelations &rel = world.factions();
		if(!rel.isValid())
			return false;
		auto t1 = rel.teamOf(self), t2 = rel.teamOf(other);
		return t1 && t2 && rel.alignment(*t1, *t2) > 0;
	}
}

int Actor::retailAttackSkill(const Weapon &weapon, const WeaponMode *wmode) const {
	const SinglePlayerMode *sp = SinglePlayerMode::activeInstance();
	string mode_skill = wmode ? wmode->skill : string();
	int skill = sp ? sp->weaponSkill(ref(), weapon, mode_skill) : -1;
	// Multiplayer: the soldier sheet the server stores (catalogue §6.5)
	if(const SoldierRPG *mp_sheet = sp ? nullptr : combatSheet(); skill < 0 && mp_sheet)
		skill = sheetWeaponSkill(*mp_sheet, weapon, mode_skill);
	if(int npc_unarmed = 0, npc_str = 0;
	   skill < 0 && (weapon.isDummy() || weapon.classId() == WeaponClass::unarmed) &&
	   retailNpcUnarmed(npc_unarmed, npc_str))
		skill = npc_unarmed; // converted NPC: retail Unarmed (Attributes)
	if(int npc_skill = 0;
	   skill < 0 && retailNpcSkill(weaponSkillIndex(weapon, mode_skill), npc_skill))
		skill = npc_skill; // converted NPC: retail skill (Attributes)
	if(skill < 0) {
		// Actors without retail Attributes (FreeFT maps, spawned units): fallback derived
		// from the weapon proto accuracy (0..85).
		skill = 50 + int(clamp(weapon.proto().accuracy, 0.0f, 100.0f) * 0.4f);
	}
	return skill;
}

bool Actor::retailLineOfFire(const Entity &entity) const {
	// Validator 0x610d20 flag 0x01: walls and objects between the attacker and the entity.
	// Units do not block (the distribution itself decides who stops a round).
	float3 from = aimOrigin(*this), to = entity.boundingBox().center();
	if(distance(from, to) < 1.0f)
		return true;
	Segment3F seg(from, to);
	auto filter = (Flags::all & ~(Flags::walkable_tile | Flags::actor | Flags::turret |
								  Flags::projectile | Flags::impact | Flags::item | Flags::trigger)) |
				  Flags::colliding;
	Intersection isect = trace(seg, {filter, ref()});
	if(isect.empty())
		return true;
	if(isect.isEntity() && refEntity(ObjectRef(isect)) == &entity)
		return true;
	return isect.distance() + 1.0f >= seg.length();
}

int Actor::retailSpreadChance(const Weapon &weapon, AttackMode mode, const Actor &entity,
							  const float3 &aim_point) const {
	const WeaponMode *wmode = weapon.proto().findMode(mode);
	float3 origin = aimOrigin(*this), center = entity.boundingBox().center();
	// Validator flags (0x610d20): out of range 0x10, no line of fire 0x01
	if(distance(origin, center) > weapon.range(mode) + big_epsilon)
		return -1;
	if(!retailLineOfFire(entity))
		return -1;
	// Fire cone (0x6161da..0x6163d0), flag 0x10
	if(!retailInFireCone(retailSpreadOf(wmode, mode), fireAngle(origin, center, aim_point)))
		return -1;
	float chance = retailHitChance(weapon, &entity, mode == AttackMode::burst, 0);
	return int(std::lround(chance * 100.0f));
}

int Actor::retailBystanderChance(const Weapon &weapon, AttackMode mode, const Actor &bystander,
								 const float3 &aim_point) const {
	const WeaponMode *wmode = weapon.proto().findMode(mode);
	const SinglePlayerMode *sp = SinglePlayerMode::activeInstance();
	float3 origin = aimOrigin(*this), center = bystander.boundingBox().center();
	float dist_units = distance(origin, center);
	if(dist_units > weapon.range(mode) + big_epsilon || !retailLineOfFire(bystander))
		return -1;

	BystanderHitParams p;
	// 0x61813e: the 0x61bbc0 surface distance (unscaled in 0x617b90)
	p.distance = retailSurfaceDistanceTiles(dist_units, retailRadiiTiles(&bystander));
	p.aim_distance = distance(origin, aim_point) / world_units_per_retail_tile;
	p.angle = fireAngle(origin, center, aim_point);
	if(!retailInFireCone(retailSpreadOf(wmode, mode), p.angle))
		return -1;
	if(retailBystanderExcluded(p.distance, p.aim_distance,
							   retailFriendly(*world(), factionId(), bystander.factionId()),
							   bystander.stance() == Stance::stand))
		return -1;

	p.skill = retailAttackSkill(weapon, wmode);
	if(sp)
		p.difficulty_modifier = retailDifficultyHitModifier(sp->difficultyFactor(*this, bystander));
	p.target_ac = bystander.armorClass();
	p.ranged = isRanged(mode);
	{
		// Shared geometry terms (cover rays, objects on the line, melee defence, prone, large)
		HitChanceParams geo;
		fillRetailHitGeometry(geo, &bystander, weapon.range(mode) / world_units_per_retail_tile);
		p.cover_rays_blocked = geo.cover_rays_blocked;
		p.line_objects = geo.line_objects;
		p.defence_skill = geo.target_defence_skill;
		p.prone = geo.target_prone;
		p.large = geo.target_large;
	}
	// 0x617b90 uses the attacker's height over the aim point, not over the bystander
	p.height_above = pos().y - aim_point.y;

	const SoldierRPG *rpg = sp ? sp->soldierRPGForEntity(ref()) : combatSheet();
	if(rpg) {
		p.targeting_computer = retailPerkRank(*rpg, "Targeting Computer") > 0 ||
							   std::count(rpg->traits.begin(), rpg->traits.end(),
										  "Targeting Computer");
	} else {
		p.targeting_computer = retailNpcTrait(retail_trait_targeting_computer);
	}
	// 0x618853..0x618894: the attacker's vehicle (+0x193) moving (vfunc 0x374)
	p.vehicle_moving = sp && sp->firesFromMovingVehicle(ref());
	// Retail bug C7 fixed: the light factor of 0x615e80 (light at the bystander, Night Vision,
	// Night Scope / Glowing One), where retail discarded the light
	if(sp)
		p.light = sp->hitLightFactor(ref(), &bystander, weapon);
	else if(world())
		p.light = SinglePlayerMode::mpHitLightFactor(*world(), rpg, &bystander, weapon);
	int bits = effectiveInjuries();
	p.right_arm_crippled = bits & injury_right_arm;
	p.left_arm_crippled = bits & injury_left_arm;
	p.blind = bits & injury_blinded;
	p.winded_or_concussed = bits & (injury_winded_any | injury_concussed);
	return retailBystanderHitChance(p);
}

int Actor::retailAiFireChance(const Weapon &weapon, AttackMode mode, const Actor &unit,
							  const Actor &target, bool radius) const {
	const WeaponMode *wmode = weapon.proto().findMode(mode);
	RetailSpread spread = retailSpreadOf(wmode, mode);
	float3 aim_point = target.boundingBox().center();
	switch(aiFireChanceKind(spread == RetailSpread::spray, spread == RetailSpread::burst, radius,
							&unit == &target)) {
	case AiFireChance::full:
		return retailSpreadChance(weapon, mode, unit, aim_point);
	case AiFireChance::spray: {
		// 0x619610: close friends skipped, the full chance capped at 70
		float surface = retailSurfaceDistanceTiles(
			distance(aimOrigin(*this), unit.boundingBox().center()), retailRadiiTiles(&unit));
		if(retailCloseFriendSkipped(retailFriendly(*world(), factionId(), unit.factionId()),
									unit.stance() == Stance::stand, surface))
			return -1;
		int chance = retailSpreadChance(weapon, mode, unit, aim_point);
		return chance < 0 ? -1 : retailSprayChance(chance);
	}
	default:
		return retailBystanderChance(weapon, mode, unit, aim_point);
	}
}

vector<Actor *> Actor::retailAiFireArea(const Weapon &weapon, AttackMode mode, const Actor &target,
										float blast_radius_tiles) const {
	const WeaponMode *wmode = weapon.proto().findMode(mode);
	float3 origin = aimOrigin(*this), aim_point = target.boundingBox().center();
	float radius = retailBurstSphereRadius(weapon.range(mode) / world_units_per_retail_tile) *
				   world_units_per_retail_tile;
	float3 center = origin;
	if(blast_radius_tiles > 0.0f) {
		// "Radius": the sphere is centred on the aim point, R = the blast radius
		center = aim_point;
		radius = blast_radius_tiles * world_units_per_retail_tile;
	} else if(retailSpreadOf(wmode, mode) != RetailSpread::radial) {
		float3 dir = aim_point - origin;
		dir = length(dir) > 0.0001f ? normalize(dir) : float3();
		center = origin + dir * radius;
	}
	vector<ObjectRef> objs;
	findAll(objs, FBox(center - float3(radius), center + float3(radius)), {Flags::actor, ref()});
	vector<pair<float, Actor *>> units;
	for(auto oref : objs) {
		Entity *ent = refEntity(oref);
		Actor *actor = ent && ent->typeId() == EntityId::actor ? static_cast<Actor *>(ent) : nullptr;
		if(!actor || actor == this || actor->isDead() || actor->isDying())
			continue;
		float3 c = actor->boundingBox().center();
		if(distance(c, center) > radius)
			continue;
		units.emplace_back(distance(c, origin), actor);
	}
	std::stable_sort(units.begin(), units.end(),
					 [](const auto &a, const auto &b) { return a.first < b.first; });
	vector<Actor *> out;
	for(auto &u : units)
		out.push_back(u.second);
	return out;
}

vector<RetailRound> Actor::planRetailRounds(const Weapon &weapon, AttackMode mode,
												   const Entity *target, const float3 &aim_point,
												   int rounds) {
	rounds = clamp(rounds, 1, 500);
	vector<RetailRound> out;
	// Retail critical failure (0x611730): the attack's hits are zeroed before it is dispatched
	if(rollRetailCriticalFailure(target && target->typeId() == EntityId::actor ?
									 static_cast<const Actor *>(target) :
									 nullptr))
		return vector<RetailRound>(rounds);
	const WeaponMode *wmode = weapon.proto().findMode(mode);
	RetailSpread spread = retailSpreadOf(wmode, mode);
	const Actor *target_actor = target && target->typeId() == EntityId::actor ?
									static_cast<const Actor *>(target) :
									nullptr;
	bool target_alive = target_actor && !target_actor->isDead() && !target_actor->isDying();

	// Entity list 0x526a30: sphere of radius R = range + 3 tiles, centred R ahead of the
	// attacker, nearest first.
	float3 origin = aimOrigin(*this);
	float3 dir = aim_point - origin;
	dir = length(dir) > 0.0001f ? normalize(dir) : float3();
	float radius = retailBurstSphereRadius(weapon.range(mode) / world_units_per_retail_tile) *
				   world_units_per_retail_tile;
	if(spread == RetailSpread::radial)
		dir = float3();
	float3 sphere_center = origin + dir * radius;
	vector<ObjectRef> objs;
	findAll(objs, FBox(sphere_center - float3(radius, radius, radius), sphere_center + float3(radius, radius, radius)),
			{Flags::actor, ref()});
	vector<pair<float, Actor *>> units;
	for(auto oref : objs) {
		Actor *actor = refEntity<Actor>(oref);
		if(!actor || actor == this || actor->isDead() || actor->isDying())
			continue;
		float3 center = actor->boundingBox().center();
		if(distance(center, sphere_center) > radius)
			continue;
		units.emplace_back(distance(center, origin), actor);
	}
	std::stable_sort(units.begin(), units.end(),
					 [](const auto &a, const auto &b) { return a.first < b.first; });

	auto rand_fn = [this]() { return random(); };
	vector<int> hits(units.size(), 0);
	vector<float> damage_mod(units.size(), 1.0f);

	// Surface distance (0x61bbc0) attacker -> unit, both radii
	auto surface = [&](const Actor &unit) {
		return retailSurfaceDistanceTiles(
			distance(origin, unit.boundingBox().center()), retailRadiiTiles(&unit));
	};
	auto close_friend = [&](const Actor &unit) {
		return retailCloseFriendSkipped(retailFriendly(*world(), factionId(), unit.factionId()),
										unit.stance() == Stance::stand, surface(unit));
	};
	// Units given rounds (for the miss notification, vfunc 0x4ac)
	vector<bool> shot_at(units.size(), false);

	if(spread == RetailSpread::cone || spread == RetailSpread::radial) {
		// 0x615100 / 0x6157b0: every unit rolls all rounds against its full hit chance
		float range_tiles = weapon.range(mode) / world_units_per_retail_tile;
		for(size_t i = 0; i < units.size(); i++) {
			Actor &unit = *units[i].second;
			if(&unit != target_actor && close_friend(unit))
				continue;
			int chance = retailSpreadChance(weapon, mode, unit, aim_point);
			if(chance <= 0)
				continue;
			shot_at[i] = true;
			for(int r = 0; r < rounds; r++)
				if(chance - int(random() * 100.0f) > 0)
					hits[i]++;
			damage_mod[i] = retailConeDamageMultiplier(
				units[i].first / world_units_per_retail_tile, range_tiles);
		}
	} else {
		// 0x614ac0 (Burst) / 0x614560 (Spray): share the rounds out by chance
		vector<int> chances(units.size(), -1);
		for(size_t i = 0; i < units.size(); i++) {
			Actor &unit = *units[i].second;
			if(spread == RetailSpread::spray) {
				// 0x619610: the full chance capped at 70, friendly close units skipped
				if(!close_friend(unit))
					chances[i] =
						retailSprayChance(retailSpreadChance(weapon, mode, unit, aim_point));
			} else {
				chances[i] = target_alive && &unit != target_actor ?
								 retailBystanderChance(weapon, mode, unit, aim_point) :
								 retailSpreadChance(weapon, mode, unit, aim_point);
			}
		}
		int skill = retailAttackSkill(weapon, wmode);
		if(spread == RetailSpread::spray && retailBurstTotal(chances, skill) < 1)
			return out; // 0x614739: nothing fires
		// Retail bug C8 fixed: the 70 cap is for the other units, not the aimed living target
		int primary = -1;
		if(spread != RetailSpread::spray && target_alive)
			for(size_t i = 0; i < units.size(); i++)
				if(units[i].second == target_actor)
					primary = int(i);
		hits = retailBurstHits(chances, rounds, skill, rand_fn, primary);
		// Units reached while rounds remained (0x614c80 loop order) were shot at
		int remaining = rounds, total = retailBurstTotal(chances, skill);
		for(size_t i = 0; i < units.size() && remaining > 0; i++)
			if(chances[i] > 0) {
				remaining -= retailBurstShare(chances[i], rounds, total, remaining,
											  int(i) != primary);
				shot_at[i] = true;
			}
	}

	// Missed units hear the attack (vfunc 0x4ac -> AI hearCombat; ai10's controller event log)
	for(size_t i = 0; i < units.size(); i++)
		if(shot_at[i] && !hits[i])
			if(auto *ai = dynamic_cast<ActorBrain *>(units[i].second->AI()))
				ai->onShotAt(ref());

	int hit_rounds = 0;
	for(size_t i = 0; i < units.size(); i++) {
		if(!hits[i])
			continue;
		Actor &unit = *units[i].second;
		RetailRound round;
		round.target = unit.ref();
		round.damage_mod = damage_mod[i];
		// One critical roll per damage bundle (0x613230 -> 0x612170)
		CritResult cr = rollRetailCritical(unit, weapon, 0, false);
		if(cr.any()) {
			round.damage_mod *= cr.dmg_mult;
			round.armor_bypass = cr.armor_bypass;
			applyRetailCritical(unit, cr, unit.pos() - pos());
			combat_text::noteCritical(ref(), unit.ref(), cr, 0);
		}
		for(int r = 0; r < hits[i]; r++)
			out.push_back(round);
		hit_rounds += hits[i];
	}
	for(int r = hit_rounds; r < rounds; r++)
		out.push_back(RetailRound());
	// Fire order of the rounds is not in the exe (all resolve at once): shuffle for display
	for(int i = int(out.size()) - 1; i > 0; i--)
		std::swap(out[i], out[min(i, int(random() * float(i + 1)))]);
	return out;
}

}
