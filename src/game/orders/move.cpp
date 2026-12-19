// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/orders/move.h"
#include "game/actor.h"
#include "game/character_rules.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "net/socket.h"

namespace game {

MoveOrder::MoveOrder(const int3 &target_pos, bool run)
	: m_target_pos(target_pos), m_please_run(run) {}

MoveOrder::MoveOrder(MemoryStream &sr) : OrderImpl(sr) {
	m_target_pos = net::decodeInt3(sr);
	sr >> m_please_run;
	m_path.load(sr);
	m_path_pos.load(sr);
}

void MoveOrder::save(MemoryStream &sr) const {
	OrderImpl::save(sr);
	net::encodeInt3(sr, m_target_pos);
	sr << m_please_run;
	m_path.save(sr);
	m_path_pos.save(sr);
}

bool Actor::handleOrder(MoveOrder &order, EntityEvent event, const EntityEventParams &params) {
	if(event == EntityEvent::init_order) {
		int3 cur_pos = (int3)pos();
		if(cur_pos == order.m_target_pos)
			return false;
		if(isImmobile()) // both legs crippled: "you cannot walk"
			return false;

		if(!world()->findPath(order.m_path, cur_pos, order.m_target_pos, ref()))
			return false;

		// Retail sneak.txt: "You cannot run and sneak at the same time"; perk.txt Silent Running:
		// "Without this Perk, you would automatically stop Sneaking if you ran."
		if(order.m_please_run)
			if(auto *sp = SinglePlayerMode::activeInstance())
				if(SoldierRPG *rpg = sp->soldierRPGForEntity(ref());
				   rpg && rpg->sneaking && retailPerkRank(*rpg, "Silent Running") <= 0) {
					rpg->sneaking = false;
					if(m_stance == Stance::crouch &&
					   m_proto.simpleAnimId(Action::run, Stance::stand) != -1)
						m_stance = Stance::stand;
					sp->pushToast("Exited Sneak mode: you cannot run and sneak at the same time.");
				}

		if(order.m_please_run && m_proto.simpleAnimId(Action::run, m_stance) == -1)
			order.m_please_run = 0;

		if(!animate(order.m_please_run ? Action::run : Action::walk)) {
			// Sprites with StandRun but no walk sequence (Phil's bike, B-1000) run
			if(order.m_please_run || !animate(Action::run))
				return false;
			order.m_please_run = 1;
		}
	}
	if(event == EntityEvent::think) {
		// A unit on a ladder finishes the climb before it takes a new order
		bool on_ladder = order.m_path.nearClimb(order.m_path_pos);
		if(order.needCancel() && !on_ladder) {
			fixPosition();
			return false;
		}
		if(followPath(order.m_path, order.m_path_pos, order.m_please_run && !on_ladder) !=
		   FollowPathResult::moved)
			return false;

		// Retail StandClimb while on the ladder, then back to walking / running
		bool climbing = order.m_path.isClimb(order.m_path_pos);
		if(climbing && m_action != Action::climb) {
			if(int anim_id = m_proto.climbAnimId(Action::climb); anim_id != -1) {
				playSequence(anim_id);
				m_action = Action::climb;
			}
		} else if(!climbing && m_action == Action::climb) {
			animate(order.m_please_run ? Action::run : Action::walk);
		}
	}
	if(event == EntityEvent::anim_finished && m_action == Action::climb) {
		if(int anim_id = m_proto.climbAnimId(Action::climb); anim_id != -1)
			playSequence(anim_id);
	} else if(event == EntityEvent::anim_finished && m_stance == Stance::crouch) {
		animate(m_action);
	}
	if(event == EntityEvent::step) {
		// Retail 0x55bf81: a badly wounded unit drips blood on 11 % of its steps
		if(!isClient() && world())
			world()->bloodFx().onWoundedStep(*this, world()->currentTime());
		SurfaceId standing_surface = surfaceUnder();
		playSound(m_proto.step_sounds[m_stance][standing_surface], pos());
	}

	return true;
}

}
