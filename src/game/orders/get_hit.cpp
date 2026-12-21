// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/orders/get_hit.h"

#include "game/actor.h"
#include "game/single_player_mode.h"
#include <algorithm>
#include <fwk/math/rotation.h>

namespace game {

GetHitOrder::GetHitOrder(bool has_dodged) : fall_time(0.0f), force_angle(0.0f), force(0.0f) {
	mode = has_dodged ? Mode::dodge : Mode::recoil;
}

GetHitOrder::GetHitOrder(const float3 &force_vec, float fall_time) : fall_time(fall_time) {
	mode = Mode::fall;
	force = length(force_vec);
	// A straight-up push (a unit standing on the blast centre: player-set traps) has no
	// direction on the ground
	float2 dir = force_vec.xz();
	force_angle = length(dir) > 1e-4f ? vectorToAngle(normalize(dir)) : 0.0f;
}

GetHitOrder::GetHitOrder(MemoryStream &sr) : OrderImpl(sr) {
	sr.unpack(mode, force, force_angle, fall_time);
}

void GetHitOrder::save(MemoryStream &sr) const {
	Order::save(sr);
	sr.pack(mode, force, force_angle, fall_time);
}

bool Actor::handleOrder(GetHitOrder &order, EntityEvent event, const EntityEventParams &params) {
	typedef GetHitOrder::Mode Mode;

	if(event == EntityEvent::init_order) {
		if(order.mode == Mode::fall) {
			if(const auto *sp = SinglePlayerMode::activeInstance()) {
				if(const SoldierRPG *rpg = sp->soldierRPGForEntity(ref())) {
					if(std::find(rpg->perks.begin(), rpg->perks.end(), string("Stonewall")) !=
						   rpg->perks.end() &&
					   random() < 0.15f) {
						order.mode = Mode::recoil;
						order.fall_time = 0.0f;
						order.force = 0.0f;
					}
				}
			}
		}
		if(order.mode == Mode::fall) {
			float angle_diff = angleDistance(dirAngle(), order.force_angle);
			animate(angle_diff < pi * 0.5 ? Action::fall_forward : Action::fall_back);
			order.mode = Mode::fall;
			if(order.force >= 10.0f)
				m_target_angle = vectorToAngle(-angleToVector(order.force_angle));
		} else {
			if(order.mode == Mode::dodge) {
				Action::Type action = rand() % 2 == 0 ? Action::dodge1 : Action::dodge2;
				if(!animate(action))
					animate(Action::dodge1);
			} else
				animate(Action::recoil);
		}
	} else if(event == EntityEvent::anim_finished) {
		if(order.mode == Mode::fall) {
			fixPosition();
			animate(m_action == Action::fall_back ? Action::fallen_back : Action::fallen_forward);
			order.mode = Mode::fallen;
		} else if(order.mode != Mode::fallen)
			return false;
	} else if(event == EntityEvent::think && order.mode == Mode::fall) {
		float3 vec = asXZY(angleToVector(order.force_angle), 0.0f);
		float len = timeDelta() * order.force;
		order.force -= timeDelta() * order.force * 4.0f;
		if(order.force < 0.0f)
			order.force = 0.0f;

		if(len > 0.1f) {
			len = min(len, (float)(30.0f * timeDelta()));

			while(len > 0.0f) {
				float tlen = min(len, 1.0f);
				len -= tlen;
				float3 move = vec * tlen;

				FBox new_bbox = boundingBox() + move;
				if(!findAny(new_bbox, {Flags::all | Flags::colliding, ref()}))
					setPos(pos() + move);
				else {
					order.force = 0.0f;
					break;
				}
			}
		}
	} else if(event == EntityEvent::think && order.mode == Mode::fallen) {

		order.fall_time -= timeDelta();
		if(order.fall_time < 0.0f) {
			if(auto *sp = SinglePlayerMode::activeInstance()) {
				if(sp->combatMode() != CombatMode::real_time) {
					if(SoldierRPG *rpg = sp->soldierRPGForEntity(ref())) {
						bool has_quick_recovery =
							std::find(rpg->perks.begin(), rpg->perks.end(),
									  string("Quick Recovery")) != rpg->perks.end();
						float getup_ap = has_quick_recovery ? 1.0f : 2.0f;
						bool is_tb = sp->combatMode() == CombatMode::turn_based ||
									 sp->combatMode() == CombatMode::itb;
						if(is_tb && rpg->ap < getup_ap)
							return true;
						const PlayableCharacter *active_pc = sp->pcAt(sp->activePCIndex());
						if(active_pc && active_pc->entityRef() == ref()) {
							if(rpg->ap >= getup_ap)
								sp->spendAP(getup_ap);
							else
								rpg->ap = 0.0f;
						} else {
							rpg->ap = max(0.0f, rpg->ap - getup_ap);
						}
					}
				}
			}
			animate(m_action == Action::fallen_back ? Action::getup_back : Action::getup_forward);
			order.mode = Mode::getup;
		}
	} else if(event == EntityEvent::sound) {
		if(order.mode == Mode::recoil)
			playSound(m_actor.sounds[m_sound_variation].hit, pos());
		else if(order.mode == Mode::fall)
			playSound(m_proto.fall_sound, pos());
		else if(order.mode == Mode::getup)
			playSound(m_actor.sounds[m_sound_variation].get_up, pos());
	}

	return true;
}

}
