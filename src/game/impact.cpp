// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/impact.h"
#include "game/actor.h"
#include "game/ammo.h"
#include "game/orders/get_hit.h"
#include "game/single_player_mode.h"
#include "game/character_rules.h"
#include "game/retail_formulas.h"
#include "game/combat_rules.h"

namespace game {

ImpactProto::ImpactProto(const TupleParser &parser) : ProtoImpl(parser) {
	damage = parser.get<float>("damage");
	damage_type = fromString<DamageType>(parser("damage_type"));
	force = parser.get<float>("force");
	range = parser.get<float>("range");
	type = fromString<ImpactType>(parser("type_id"));
	sound_idx = SoundId(parser("sound_id"));
	is_invisible = sprite_name == "impactfx/Projectile Invisi";
}

Impact::Impact(const ImpactProto &proto, EntityRef source, EntityRef target, float damage_mod,
			   float dr_mod, float armor_bypass)
	: EntityImpl(proto), m_played_sound(false), m_applied_damage(false), m_source(source),
	  m_target(target), m_damage_mod(damage_mod), m_dr_mod(dr_mod), m_armor_bypass(armor_bypass) {}

Impact::Impact(MemoryStream &sr) : EntityImpl(sr), m_played_sound(false) {
	m_source.load(sr);
	m_target.load(sr);
	sr.unpack(m_damage_mod, m_dr_mod, m_armor_bypass, m_applied_damage);
}

void Impact::save(MemoryStream &sr) const {
	EntityImpl::save(sr);
	m_source.save(sr);
	m_target.save(sr);
	sr.pack(m_damage_mod, m_dr_mod, m_armor_bypass, m_applied_damage);
}

XmlNode Impact::save(XmlNode parent) const { return Entity::save(parent); }

void Impact::addToRender(SceneRenderer &out, Color color) const {
	if(!m_target || proto().type != ImpactType::ranged)
		Entity::addToRender(out, color);
}

void Impact::onAnimFinished() { remove(); }

void Impact::applyDamage() {
	if(isClient())
		return;

	Entity *source = refEntity(m_source);

	const WeaponProto *src_weapon_proto = nullptr;
	const AmmoProto *src_ammo_proto = nullptr;
	DamageType damage_type = m_proto.damage_type;
	SpecialDamage special_damage = SpecialDamage::none;
	float armour_mult = 1.0f;
	float knockover_mult = 1.0f; // attack mode "KnockOver Multiplier" (mode+0x32)
	if(source && source->typeId() == EntityId::actor) {
		const auto &inventory = static_cast<const Actor *>(source)->inventory();
		const Weapon weapon = static_cast<const Actor *>(source)->attackWeapon();
		const WeaponProto &wp = weapon.proto();
		bool matches_impact =
			(wp.impact.isValid() && &(*wp.impact) == &m_proto) ||
			(wp.projectile.isValid() && wp.projectile->impact.isValid() &&
			 &(*wp.projectile->impact) == &m_proto);
		if(matches_impact && ((wp.max_dmg > 0.0f && wp.max_dmg >= wp.min_dmg) || wp.zero_damage))
			src_weapon_proto = &wp;

		// Retail: weapon base / special damage type, overridden by the loaded ammo's;
		// ammo variant armour multiplier scales the target's DT & DR.
		if(matches_impact) {
			const WeaponMode *wmode = nullptr;
			if(const AttackMode *mode = static_cast<const Actor *>(source)->currentAttackMode())
				wmode = wp.findMode(*mode);
			if(!wmode && !wp.modes.empty())
				wmode = &wp.modes.front();
			if(wmode)
				knockover_mult = wmode->knockover_mult;
			if(wp.damage_type)
				damage_type = *wp.damage_type;
			special_damage = wp.special_damage;
			if(weapon.needAmmo() && !inventory.ammo().item.isDummy() &&
			   weapon.canUseAmmo(inventory.ammo().item))
				src_ammo_proto = &Ammo(inventory.ammo().item).proto();
		}
		if(src_ammo_proto) {
			if(src_ammo_proto->damage_type)
				damage_type = *src_ammo_proto->damage_type;
			if(src_ammo_proto->special_damage != SpecialDamage::none)
				special_damage = src_ammo_proto->special_damage;
			armour_mult = src_ammo_proto->armour_mult;
		}
	}
	// armor_bypass scales DT/DR by (1 - bypass); fold the ammo armour multiplier into it
	float armor_bypass = 1.0f - (1.0f - m_armor_bypass) * armour_mult;

	auto roll_damage = [&](float base_dmg) -> float {
		if(base_dmg <= 0.0f || (src_weapon_proto && src_weapon_proto->zero_damage))
			return 0.0f;
		if(src_weapon_proto) {
			float nominal = m_proto.damage * src_weapon_proto->damage_mod;
			float extra_mult = nominal > 0.0f ? (base_dmg / nominal) : 1.0f;
			// Retail 0x612e8e: r0 = trunc(draw(min, max)), then trunc(r0 * multiplier) with the
			// multiplier a float (9mm Ball 0.9f: MP5 10-20 gives 8-17, FINDINGS R5.3). The
			// multiplier is rebuilt from float products here, so it is snapped back to 5 digits.
			int r0 = retailDamageRoll(int(std::lround(src_weapon_proto->min_dmg)),
									  int(std::lround(src_weapon_proto->max_dmg)), random());
			float mult = float(std::round(double(extra_mult) * 1e5) / 1e5);
			return float(retailDamageScale(r0, mult));
		}
		// Fallout-style stochastic damage roll between 0.75 * base and 1.25 * base
		float roll = 0.75f + 0.50f * random();
		return max(1.0f, base_dmg * roll);
	};

	auto deliver_impact = [&](Entity *ent, float dmg, const float3 &force) {
		dmg = roll_damage(dmg);
		if(damage_type == DamageType::electric && ent->typeId() == EntityId::turret)
			dmg *= 1.35f;
		if(ent->typeId() == EntityId::actor && (m_dr_mod != 0.0f || armor_bypass != 0.0f))
			static_cast<Actor *>(ent)->onImpact(damage_type, dmg, force, m_source, m_dr_mod,
												armor_bypass);
		else
			ent->onImpact(damage_type, dmg, force, m_source);
		if(special_damage != SpecialDamage::none && ent->typeId() == EntityId::actor)
			applySpecialDamage(static_cast<Actor *>(ent), special_damage, dmg, force,
							   knockover_mult);
	};

	if(m_proto.type == ImpactType::area || m_proto.type == ImpactType::area_safe) {
		float3 center = boundingBox().center();
		FBox bbox(center - float3(1.0f, 1.0f, 1.0f) * m_proto.range,
				  center + float3(1.0f, 1.0f, 1.0f) * m_proto.range);

		vector<ObjectRef> entities;
		findAll(entities, bbox, Flags::entity);

		for(int n = 0; n < (int)entities.size(); n++) {
			Entity *entity = refEntity(entities[n]);
			if(m_proto.type == ImpactType::area_safe && entity->ref() == m_source)
				continue;

			float dist = distance(FBox(center, center), entity->boundingBox()) / m_proto.range;
			float strength =
				(dist < 0.0f || dist >= 1.0f) ? 0.0f : (1.0f - dist) * (1.0f - dist);

			// Retail area attack (0x613836..0x6139ad): damage x clamp(1.2 - d / R, 0.75, 1.2), d
			// the 3-D distance from the blast point to the entity origin; each entity gets its own
			// hit roll (margin = hit chance - rand(0..100)); Hit the Deck x 0.5 is applied on
			// impact (rpgDefenseMultiplier). `strength` only scales the push.
			float falloff = retailBlastFalloff(distance(center, entity->pos()), m_proto.range);
			if(strength > 0.0f && source && source->typeId() == EntityId::actor &&
			   source != entity) {
				const Actor *attacker = static_cast<const Actor *>(source);
				int chance = int(attacker->retailHitChance(attacker->attackWeapon(), entity, false,
														   0) * 100.0f + 0.5f);
				int margin = chance - int(random() * 100.0f);
				falloff *= retailBlastHitMult(margin);
				if(falloff <= 0.0f)
					continue;
			}

			if(strength > 0.0f) {
				if(distance(center, entity->boundingBox().center()) < big_epsilon) {
					deliver_impact(entity, falloff * m_proto.damage * m_damage_mod, float3());
				} else {
					float3 los_origin = center + float3(0.0f, 0.25f, 0.0f);
					Segment3F segment(los_origin, entity->boundingBox().center());

					if(!trace(segment, {Flags::tile | Flags::colliding, entities[n]})) {
						//TODO: decrease damage if blocked by another entity
						//printf("dist: %f | damage: %f  | force: %f\n", dist, m_proto.damage * m_damage_mod * strength, m_proto.force * strength);
						auto ray = *segment.asRay();
						float3 force = ray.dir() * m_proto.force * strength * m_damage_mod;
						deliver_impact(entity, falloff * m_proto.damage * m_damage_mod, force);
					}
				}
			}
		}
	} else {
		Entity *target = refEntity(m_target);

		if(source && target && source != target) {
			float dist = distance(source->boundingBox(), target->boundingBox());

			if(m_proto.type == ImpactType::ranged || dist <= m_proto.range) {
				float3 force = target->boundingBox().center() - source->boundingBox().center();
				float len = length(force);
				force = len > big_epsilon ? force * (m_proto.force / len) : float3(0, 0, 0);

				deliver_impact(target, m_proto.damage * m_damage_mod, force);
			}
		}
	}
}

// Retail "Knock Down Chance" (ESH actor+0xfae, default 0.1). Turrets, General Barnaky and the
// mission 10 SM test subject have 0 (turrets are not FreeFT actors; the test subject has no
// FreeFT actor).
static float knockDownChance(const Actor &target) {
	if(target.proto().id == "cyborg_general")
		return 0.0f;
	return retail_default_knock_down_chance;
}

void Impact::applySpecialDamage(Actor *target, SpecialDamage special, float damage,
								const float3 &force, float knockover_mult) {
	if(target->isDead() || target->isDying())
		return;

	// Retail special damage (weapon "Default Special Damage Type" / ammo "Special Damage Type"),
	// dispatcher 0x619cb0 on every impact.
	switch(special) {
	case SpecialDamage::stun:
		// 0x61a1b8 -> 0x551960: no roll; stun end = max(stun end, now) + damage x 1000 ms
		target->applyStun(damage);
		break;
	case SpecialDamage::knockover: {
		// 0x61a0b3: chance % = 100 x mode KnockOver Multiplier x target Knock Down Chance
		float chance = retailKnockoverChance(knockover_mult, knockDownChance(*target));
		if(chance <= 0.0f || float(std::rand() & 0x7fff) * (100.0f / 32768.0f) >= chance)
			break;
		float3 dir(force.x, 0.0f, force.z);
		float len = length(dir);
		float mag = 7.0f;
		float3 knock = len > 0.01f ? dir * (mag / len) : float3(mag, 0.0f, 0.0f);
		target->setOrder(POrder(new GetHitOrder(knock, 2.5f)),
						 true);
		break;
	}
	case SpecialDamage::poison:
	case SpecialDamage::radiation:
		if(auto *sp = SinglePlayerMode::activeInstance())
			if(auto *rpg = sp->soldierRPGForEntity(target->ref())) {
				if(special == SpecialDamage::poison)
					rpg->poison += max(1, int(damage));
				else
					sp->addRadiation(target, *rpg, retailRadImpactPoints(int(damage),
										retailDerivedStats(*rpg).rad_resist));
			} else if(special == SpecialDamage::radiation) {
				target->addNpcRadiation(max(1, int(damage)));
			}
		break;
	default:
		break;
	}
}

void Impact::think() {
	if(!m_applied_damage) {
		applyDamage();
		m_applied_damage = true;
	}

	if(!m_played_sound) {
		playSound(m_proto.sound_idx, pos(),
				  m_proto.type == ImpactType::area ? SoundType::explosion : SoundType::normal);
		m_played_sound = true;
	}

	if(m_proto.is_invisible)
		remove();
}

}
