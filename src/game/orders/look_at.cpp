// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/orders/look_at.h"
#include "game/actor.h"
#include "game/turret.h"

namespace game {

LookAtOrder::LookAtOrder(float3 target) : m_target(target) {}

LookAtOrder::LookAtOrder(float3 target, int action) : m_target(target), m_action(action) {}

LookAtOrder::LookAtOrder(MemoryStream &sr) { sr >> m_target >> m_action; }

void LookAtOrder::save(MemoryStream &sr) const { sr << m_target << m_action; }

bool Actor::handleOrder(LookAtOrder &order, EntityEvent event, const EntityEventParams &params) {
	float3 center = boundingBox().center();
	if(order.m_action < 0) {
		if(length(order.m_target - center) >= 1.0f)
			lookAt(order.m_target);
		return false;
	}
	if(event == EntityEvent::init_order) {
		if(length(order.m_target - center) >= 1.0f)
			lookAt(order.m_target, true);
		auto action = Action::Type(order.m_action);
		if(action == Action::attack) {
			// Waypoint Action "Punch" (0x5243c0 -> actor vfunc 0xc): the named sequence, no target
			int seq_id = m_sprite.findSequence("StandAttackUnarmedOne");
			if(seq_id == -1)
				return false;
			playSequence(seq_id);
			m_action = Action::idle;
			return true;
		}
		// Magiclow falls back to Magic (actor_proto: magic_low needs the standing sequence)
		if(!animate(action) && !(action == Action::magic_low && animate(Action::magic)))
			return false;
		return true;
	}
	return event != EntityEvent::anim_finished;
}

bool Turret::handleOrder(LookAtOrder &order, EntityEvent event, const EntityEventParams &params) {
	float3 center = boundingBox().center();
	if(length(order.m_target - center) >= 1.0f)
		lookAt(order.m_target);
	return false;
}

}
