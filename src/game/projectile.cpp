// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/projectile.h"

#include "game/actor.h"
#include "game/all_orders.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include <fwk/math/rotation.h>

namespace game {

ProjectileProto::ProjectileProto(const TupleParser &parser) : ProtoImpl(parser) {
	impact = parser("impact_id");
	blend_angles = parser.get<bool>("blend_angles");
	speed = parser.get<float>("speed");
	max_range = parser.get<float>("max_range");
}

void ProjectileProto::link() { impact.link(); }

Projectile::Projectile(const ProjectileProto &proto, float initial_angle, const float3 &dir,
					   EntityRef spawner, float damage_mod, float ammo_dr_mod, int aim_zone)
	: EntityImpl(proto), m_dir(dir), m_spawner(spawner), m_distance(0.0f), m_damage_mod(damage_mod),
	  m_ammo_dr_mod(ammo_dr_mod), m_aim_zone(aim_zone), m_impact_created(false) {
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
			  m_aim_zone, m_distance, m_impact_created);
	m_spawner.load(sr);
}

void Projectile::save(MemoryStream &sr) const {
	EntityImpl::save(sr);
	sr.pack(m_dir, m_speed, m_frame_count, m_target_angle, m_damage_mod, m_ammo_dr_mod, m_aim_zone,
			m_distance, m_impact_created);
	m_spawner.save(sr);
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

	Ray3F ray(pos(), m_dir);
	float ray_pos = m_speed * time_delta;

	if(m_speed == 0.0f) {
		makeImpact(pos());
		return;
	}

	Intersection isect =
		trace(Segment3F(ray.origin(), ray.at(ray_pos)), {Flags::all | Flags::colliding, m_spawner});
	float3 new_pos = ray.at(min(isect.distance(), ray_pos));
	m_distance += length(new_pos - pos());
	setPos(new_pos);

	if(m_distance > m_proto.max_range || !world()->tileMap().isInside(new_pos)) {
		remove();
		return;
	}

	if(isect.distance() < ray_pos) {
		if(!isClient()) {
			EntityRef hit_ref = world()->toEntityRef(isect);
			if(Actor *hit_actor = refEntity<Actor>(hit_ref)) {
				if(m_aim_zone == 1)
					m_damage_mod *= 1.25f; // head +25%
				else if(m_aim_zone == 2)
					m_damage_mod *= 1.40f; // eyes +40%
				else if(m_aim_zone == 5)
					m_damage_mod *= 1.20f; // groin +20%

				if(!hit_actor->isDead()) {
					if(m_aim_zone == 3) {
						hit_actor->applyArmCripple(8.0f);
						if(!hit_actor->isDying())
							hit_actor->setOrder(POrder(new IdleOrder()), true);
					} else if(m_aim_zone == 4) {
						hit_actor->applyLegCripple(8.0f);
					}

					if(auto *sp = SinglePlayerMode::activeInstance()) {
						float est_dmg =
							m_proto.impact.isValid() ? m_proto.impact->damage * m_damage_mod : 0.0f;
						if(est_dmg > 35.0f) {
							PCIndex pc_idx = sp->findPC(hit_ref);
							if(PlayableCharacter *pc = sp->pc(pc_idx)) {
								SoldierRPG &rpg = sp->soldierRPG(pc->character().name());
								if(random() < 0.35f) {
									if(m_aim_zone == 3 || (m_aim_zone != 4 && random() < 0.5f)) {
										if(!rpg.crippled_arm) {
											rpg.crippled_arm = true;
											sp->pushToast(pc->character().name() +
														  ": Arm crippled!");
										}
									} else {
										if(!rpg.crippled_leg) {
											rpg.crippled_leg = true;
											sp->pushToast(pc->character().name() +
														  ": Leg crippled!");
										}
									}
								}
							}
						}
					}
				}
			}
		}
		makeImpact(new_pos, isect);
		remove();
	}
}

void Projectile::onAnimFinished() { remove(); }

void Projectile::makeImpact(float3 new_pos, ObjectRef hit) {
	if(!m_impact_created && m_proto.impact.isValid()) {
		EntityRef ref = world()->toEntityRef(hit);
		addNewEntity<Impact>(new_pos, *m_proto.impact, m_spawner, ref, m_damage_mod, m_ammo_dr_mod);
		m_impact_created = true;
	}
}

}
