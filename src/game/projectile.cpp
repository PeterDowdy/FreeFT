// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/projectile.h"
#include "game/combat_text.h"

#include "game/actor.h"
#include "game/all_orders.h"
#include "game/crit_table.h"
#include "game/death_match.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include <fwk/math/rotation.h>

namespace game {

template <class T> static void pushCombatLogHelper(T *sp, const string &msg) {
	if(!sp)
		return;
	if constexpr(requires(T *p, string s) { p->pushCombatLog(s); }) {
		sp->pushCombatLog(msg);
	} else if constexpr(requires(T *p, string s) { p->pushToast(s); }) {
		sp->pushToast(msg);
	}
}

ProjectileProto::ProjectileProto(const TupleParser &parser) : ProtoImpl(parser) {
	impact = parser("impact_id");
	blend_angles = parser.get<bool>("blend_angles");
	speed = parser.get<float>("speed");
	max_range = parser.get<float>("max_range");
}

void ProjectileProto::link() { impact.link(); }

Projectile::Projectile(const ProjectileProto &proto, float initial_angle, const float3 &dir,
					   EntityRef spawner, float damage_mod, float ammo_dr_mod, int aim_zone,
					   bool is_crit)
	: EntityImpl(proto), m_dir(dir), m_spawner(spawner), m_distance(0.0f), m_damage_mod(damage_mod),
	  m_ammo_dr_mod(ammo_dr_mod), m_aim_zone(aim_zone), m_impact_created(false),
	  m_is_crit(is_crit) {
	m_dir *= 1.0f / length(m_dir);
	setDirAngle(initial_angle);
	m_target_angle = vectorToAngle(normalize(m_dir.xz()));
	if(!proto.blend_angles)
		setDirAngle(m_target_angle);
	m_speed = proto.speed;
	m_frame_count = 0;
	//		printf("Spawning projectile at: (%.0f %.0f %.0f) -> %.2f %.2f\n",
	//				this->pos().x, this->pos().y, this->pos().z, m_dir.x, m_dir.z);
}

Projectile::Projectile(MemoryStream &sr) : EntityImpl(sr) {
	sr.unpack(m_dir, m_speed, m_frame_count, m_target_angle, m_damage_mod, m_ammo_dr_mod,
			  m_armor_bypass, m_aim_zone, m_distance, m_impact_created, m_is_crit, m_resolve,
			  m_no_crit);
	m_spawner.load(sr);
	m_forced_target.load(sr);
}

void Projectile::save(MemoryStream &sr) const {
	EntityImpl::save(sr);
	sr.pack(m_dir, m_speed, m_frame_count, m_target_angle, m_damage_mod, m_ammo_dr_mod,
			m_armor_bypass, m_aim_zone, m_distance, m_impact_created, m_is_crit, m_resolve,
			m_no_crit);
	m_spawner.save(sr);
	m_forced_target.save(sr);
}

void Projectile::setForcedHit(EntityRef target, bool no_crit, float armor_bypass) {
	m_forced_target = target;
	m_armor_bypass = max(m_armor_bypass, armor_bypass);
	m_resolve = 1;
	m_no_crit = no_crit;
}

void Projectile::setForcedMiss() {
	m_forced_target = EntityRef();
	m_resolve = 2;
}

XmlNode Projectile::save(XmlNode parent) const { return Entity::save(parent); }

void Projectile::nextFrame() {
	Entity::nextFrame();
	setDirAngle(blendAngles(dirAngle(), m_target_angle, pi * 0.01f));
	m_frame_count++;
}

void Projectile::addToRender(SceneRenderer &out, Color color) const {
	FColor fcolor(color);
	float alpha = 1.0f;
	if(m_speed != 0.0f) {
		float fade_in = clamp((m_distance - 10.0f) * 0.05f, 0.0f, 1.0f);
		float fade_out = 1.0f;
		if(m_proto.max_range > 0.0f) {
			float fade_dist = max(10.0f, m_proto.max_range * 0.15f);
			fade_out = clamp((m_proto.max_range - m_distance) / fade_dist, 0.0f, 1.0f);
		}
		alpha = min(fade_in, fade_out);
	}
	fcolor.a *= alpha;
	Entity::addToRender(out, Color(fcolor));
}

void Projectile::think() {
	float time_delta = timeDelta();
	//TODO: position in the middle of bbox?

	if(m_resolve == 1)
		if(const Entity *target = refEntity(m_forced_target)) {
			// Decided hit: follow the target if it moved
			float3 to = target->boundingBox().center() - pos();
			if(length(to) > 0.001f)
				m_dir = normalize(to);
		}
	Ray3F ray(pos(), m_dir);
	float ray_pos = m_speed * time_delta;

	if(m_speed == 0.0f) {
		if(m_resolve == 1 && refEntity(m_forced_target))
			makeImpact(pos(), m_forced_target);
		else
			makeImpact(pos());
		return;
	}

	Segment3F seg(ray.origin(), ray.at(ray_pos));
	Intersection isect;
	float isect_dist = inf;
	EntityRef forced_hit;
	if(m_resolve == 1 && !refEntity(m_forced_target))
		m_resolve = 0; // the target is gone: fly on as a normal round
	if(m_resolve == 1) {
		// Decided hit: nothing on the way stops it
		if(const Entity *target = refEntity(m_forced_target)) {
			isect_dist = isectDist(seg, target->boundingBox());
			if(isect_dist <= ray_pos)
				forced_hit = m_forced_target;
		}
	} else {
		// Decided misses pass every unit (retail: a missed round hits nobody else)
		auto filter = m_resolve == 2 ? ((Flags::all & ~(Flags::actor | Flags::turret)) | Flags::colliding)
									 : (Flags::all | Flags::colliding);
		isect = trace(seg, {filter, m_spawner});
		isect_dist = isect.distance();
	}
	float3 new_pos = ray.at(min(isect_dist, ray_pos));
	m_distance += length(new_pos - pos());
	setPos(new_pos);

	if((m_distance > m_proto.max_range && m_resolve != 1) || !world()->tileMap().isInside(new_pos)) {
		if(!isClient()) {
			if(Actor *shooter = refEntity<Actor>(m_spawner))
				shooter->onAttackMiss(m_damage_mod < 0.5f);
		}
		remove();
		return;
	}

	if(isect_dist < ray_pos) {
		if(!isClient()) {
			EntityRef hit_ref = forced_hit ? forced_hit : world()->toEntityRef(isect);
			if(Actor *hit_actor = refEntity<Actor>(hit_ref)) {
				combat_text::noteHitLocation(m_spawner, hit_ref, m_aim_zone);
				// Retail: an aimed location changes the to-hit and crit chance only; damage
				// multipliers and effects come from critical hits (catalogue rows 151-153).

				bool ff_blocked = false;
				if(m_spawner && m_spawner != hit_ref && hit_actor->clientId() >= 0) {
					if(const auto *dm =
						   world() ? dynamic_cast<const DeathMatchServer *>(world()->gameMode()) :
									 nullptr;
					   dm && dm->isTeamMode() && !dm->friendlyFire()) {
						if(const Actor *spawner_actor = refEntity<Actor>(m_spawner);
						   spawner_actor && spawner_actor->clientId() >= 0 &&
						   dm->clientTeam(spawner_actor->clientId()) ==
							   dm->clientTeam(hit_actor->clientId()))
							ff_blocked = true;
					}
				}

				if(!hit_actor->isDead() && !ff_blocked && !m_no_crit) {
					// Retail critical hit tables (crit_table.h), rolled when the shot hits.
					if(Actor *shooter = refEntity<Actor>(m_spawner)) {
						CritResult cr = shooter->rollRetailCritical(
							*hit_actor, shooter->attackWeapon(), m_aim_zone, false);
						if(cr.any()) {
							m_damage_mod *= cr.dmg_mult;
							m_armor_bypass = max(m_armor_bypass, cr.armor_bypass);
							shooter->applyRetailCritical(*hit_actor, cr, m_dir);
							combat_text::noteCritical(m_spawner, hit_ref, cr, m_aim_zone);
						}
					}
				}
			} else {
				Entity *hit_ent = refEntity(hit_ref);
				if(!hit_ent ||
				   !isOneOf(hit_ent->typeId(), EntityId::turret, EntityId::door, EntityId::breakable)) {
					if(Actor *shooter = refEntity<Actor>(m_spawner))
						shooter->onAttackMiss(m_damage_mod < 0.5f);
				}
			}
		}
		if(forced_hit)
			makeImpact(new_pos, forced_hit);
		else
			makeImpact(new_pos, m_resolve == 2 ? ObjectRef() : ObjectRef(isect));
		remove();
	}
}

void Projectile::onAnimFinished() { remove(); }

void Projectile::makeImpact(float3 new_pos, ObjectRef hit) {
	makeImpact(new_pos, world()->toEntityRef(hit));
}

void Projectile::makeImpact(float3 new_pos, EntityRef ref) {
	if(!m_impact_created && m_proto.impact.isValid()) {
		addNewEntity<Impact>(new_pos, *m_proto.impact, m_spawner, ref, m_damage_mod, m_ammo_dr_mod,
							 m_armor_bypass);
		m_impact_created = true;
	}
}

}
