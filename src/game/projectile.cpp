// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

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
			  m_armor_bypass, m_aim_zone, m_distance, m_impact_created, m_is_crit);
	m_spawner.load(sr);
}

void Projectile::save(MemoryStream &sr) const {
	EntityImpl::save(sr);
	sr.pack(m_dir, m_speed, m_frame_count, m_target_angle, m_damage_mod, m_ammo_dr_mod,
			m_armor_bypass, m_aim_zone, m_distance, m_impact_created, m_is_crit);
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
		if(!isClient()) {
			if(Actor *shooter = refEntity<Actor>(m_spawner))
				shooter->onAttackMiss(m_damage_mod < 0.5f);
		}
		remove();
		return;
	}

	if(isect.distance() < ray_pos) {
		if(!isClient()) {
			EntityRef hit_ref = world()->toEntityRef(isect);
			if(Actor *hit_actor = refEntity<Actor>(hit_ref)) {
				combat_text::noteHitLocation(m_spawner, hit_ref, m_aim_zone);
				if(m_aim_zone == 1)
					m_damage_mod *= 1.50f; // head +50%
				else if(m_aim_zone == 2)
					m_damage_mod *= 1.80f; // eyes +80%
				else if(m_aim_zone == 5)
					m_damage_mod *= 1.30f; // groin +30%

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

				if(!hit_actor->isDead() && !ff_blocked) {
					if(m_aim_zone == 2) {
						hit_actor->applyEyeCripple(8.0f);
					} else if(m_aim_zone == 3) {
						hit_actor->applyArmCripple(8.0f);
						if(!hit_actor->isDying())
							hit_actor->setOrder(POrder(new IdleOrder()), true);
					} else if(m_aim_zone == 4) {
						hit_actor->applyLegCripple(8.0f);
					} else if(m_aim_zone == 5) {
						if(!hit_actor->isDying()) {
							float3 knock_dir(m_dir.x, 0.0f, m_dir.z);
							float len = length(knock_dir);
							float3 knock_force = len > 0.01f ? (knock_dir / len) * 6.0f :
															   float3(6.0f, 0.0f, 0.0f);
							hit_actor->setOrder(POrder(new GetHitOrder(knock_force, 2.5f)), true);
						}
					}

					// Fallout 1.27 6-zone x 6-tier critical hit table
					if(m_is_crit || ((m_aim_zone == 1 || m_aim_zone == 2) && random() < 0.15f)) {
						auto *sp_crit = SinglePlayerMode::activeInstance();
						int better_crits_rank = 0;
						bool heavy_handed = false;
						if(sp_crit) {
							if(const SoldierRPG *shooter_rpg =
								   sp_crit->soldierRPGForEntity(m_spawner)) {
								for(const string &perk : shooter_rpg->perks)
									if(perk == "Better Criticals")
										better_crits_rank++;
								for(const string &trait : shooter_rpg->traits)
									if(trait == "Heavy Handed")
										heavy_handed = true;
							}
						}
						int crit_roll = clamp(int(random() * 100.0f), 0, 100);
						CritResult cr = rollCritTable(m_aim_zone, crit_roll, better_crits_rank,
													  heavy_handed);

						// rpgDamageMultiplier already applies a ~2.0x base crit multiplier when
						// m_is_crit is true, so scale relative to 2.0f; aimed-shot bonus crits
						// apply the full table multiplier.
						if(m_is_crit)
							m_damage_mod *= cr.dmg_mult * 0.5f;
						else
							m_damage_mod *= cr.dmg_mult;

						m_armor_bypass = max(m_armor_bypass, cr.armor_bypass);

						if(cr.blind)
							hit_actor->applyEyeCripple(10.0f);
						if(cr.cripple_arm)
							hit_actor->applyArmCripple(10.0f);
						if(cr.cripple_leg)
							hit_actor->applyLegCripple(10.0f);

						if(cr.instant_kill && !hit_actor->isDying()) {
							m_damage_mod *= 4.0f;
							m_armor_bypass = 1.0f;
						}

						// Bonehead: knock-out chance -50% (first rank), -25% more after (gui/pip/bonehead.txt)
						if(cr.knockout && SinglePlayerMode::activeInstance() &&
						   SinglePlayerMode::activeInstance()->resistsKnockout(hit_actor->ref(), random()))
							cr.knockout = false;
						if((cr.knockdown || cr.knockout) && !hit_actor->isDying()) {
							float3 knock_dir(m_dir.x, 0.0f, m_dir.z);
							float len = length(knock_dir);
							float force_mag = cr.knockout ? 9.0f : 7.0f;
							float3 knock_force = len > 0.01f ? (knock_dir / len) * force_mag :
															   float3(force_mag, 0.0f, 0.0f);
							float stun_time = cr.knockout ? 4.5f : 2.5f;
							hit_actor->setOrder(POrder(new GetHitOrder(knock_force, stun_time)),
												true);
						}

						combat_text::noteCritical(m_spawner, hit_ref, cr, m_aim_zone);
					}

					if(auto *sp = SinglePlayerMode::activeInstance()) {
						float est_dmg = 0.0f;
						if(m_proto.impact.isValid()) {
							float raw_dmg = m_proto.impact->damage * m_damage_mod;
							DamageType dmg_type = m_proto.impact->damage_type;
							const ArmourProto &armour_proto = hit_actor->inventory().armour().proto();
							float dt = armour_proto.damageThreshold(dmg_type);
							float dr = armour_proto.damageResistance(dmg_type);
							est_dmg = max(0.0f, (raw_dmg - dt) *
													(1.0f - clamp(dr + m_ammo_dr_mod, 0.0f, 0.90f)));
							if(est_dmg > 0.0f)
								est_dmg *= sp->rpgDefenseMultiplier(hit_ref, dmg_type);
						}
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
			} else {
				Entity *hit_ent = refEntity(hit_ref);
				if(!hit_ent ||
				   (hit_ent->typeId() != EntityId::turret && hit_ent->typeId() != EntityId::door)) {
					if(Actor *shooter = refEntity<Actor>(m_spawner))
						shooter->onAttackMiss(m_damage_mod < 0.5f);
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
		addNewEntity<Impact>(new_pos, *m_proto.impact, m_spawner, ref, m_damage_mod, m_ammo_dr_mod,
							 m_armor_bypass);
		m_impact_created = true;
	}
}

}
