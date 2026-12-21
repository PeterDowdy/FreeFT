// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/orders/move.h"
#include "game/actor.h"
#include "game/character_rules.h"
#include "game/ladders.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "net/socket.h"

namespace game {

MoveOrder::MoveOrder(const int3 &target_pos, bool run)
	: m_target_pos(target_pos), m_please_run(run) {}

MoveOrder::MoveOrder(MemoryStream &sr) : OrderImpl(sr) {
	m_target_pos = net::decodeInt3(sr);
	sr >> m_please_run;
	sr >> m_ap_reserve;
	m_path.load(sr);
	m_path_pos.load(sr);
}

void MoveOrder::save(MemoryStream &sr) const {
	OrderImpl::save(sr);
	net::encodeInt3(sr, m_target_pos);
	sr << m_please_run;
	sr << m_ap_reserve;
	m_path.save(sr);
	m_path_pos.save(sr);
}

bool Actor::handleOrder(MoveOrder &order, EntityEvent event, const EntityEventParams &params) {
	if(event == EntityEvent::init_order) {
		// Retail 0x55d808, first thing of every move: the unit's run flag (+0x102e) = the move
		// runs and the unit can run (0x38c); a run in a stance without one is a walk (0x541430)
		m_retail_run = order.m_please_run && !isImmobile() &&
					   m_proto.simpleAnimId(Action::run, m_stance) != -1;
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
		bool on_ladder = order.m_path.nearClimb(order.m_path_pos);
		// fin25: every command first empties the unit's queue (0x5747e0 -> 0x545a10). Stop
		// (command 1) calls 0x290(1) = 0x55cf90 at once, climbing or not: the path is freed and a
		// climber's idle animation is Climb (0x542ac0), so it hangs where it is. A move
		// (command 0 -> 0x546100 -> 0x545a80 -> 0x55d660) drops the old path (0x290(0)) and paths
		// from where the unit is. An attack (0x546760) or a stance change (0x5464d0) is refused
		// while climbing (Actor::setOrder) and the climb goes on; other FreeFT orders still wait
		// for the climb to end as before.
		if(order.needCancel() && (!isClimbing() || climbCancelledBy(pendingOrderType()))) {
			if(on_ladder) // on / next to a ladder: not lifted out of the wall by fixPosition
				setPos(float3(int3(pos() + float3(0.5f, 0.5f, 0.5f))));
			else
				fixPosition();
			return false;
		}
		auto result = followPath(order.m_path, order.m_path_pos,
								 order.m_please_run && !on_ladder, order.m_ap_reserve);
		if(result != FollowPathResult::moved) {
			// fin25: only a stop on the ladder (out of AP) leaves the unit hanging there in its
			// climb animation (0x55cf90 -> 0x542ac0); a move that ended (at the foot,
			// fixPosition may lift the unit by up to 2) or was blocked stands
			if(result != FollowPathResult::out_of_ap && isClimbing())
				m_action = Action::idle;
			return false;
		}

		// Retail 0x55b5e0: on a ladder the sprite plays StandClimbup while moving up and
		// StandClimbdown while moving down (18-entry loops), StandClimb (one still frame)
		// while it hangs there; then back to walking / running
		int climb_dir = order.m_path.climbDir(order.m_path_pos);
		bool in_climb_anim = isOneOf(m_action, Action::climb, Action::climb_up, Action::climb_down);
		if(climb_dir != 0) {
			Action::Type want = climb_dir > 0 ? Action::climb_up : Action::climb_down;
			if(m_action != want) {
				int anim_id = m_proto.climbAnimId(want);
				if(anim_id == -1)
					anim_id = m_proto.climbAnimId(Action::climb);
				if(anim_id != -1) {
					playSequence(anim_id);
					m_action = want;
				}
			}
		} else if(in_climb_anim) {
			animate(order.m_please_run ? Action::run : Action::walk);
		}
	}
	if(event == EntityEvent::anim_finished &&
	   isOneOf(m_action, Action::climb, Action::climb_up, Action::climb_down)) {
		int anim_id = m_proto.climbAnimId(m_action);
		if(anim_id == -1)
			anim_id = m_proto.climbAnimId(Action::climb);
		if(anim_id != -1)
			playSequence(anim_id);
	} else if(event == EntityEvent::anim_finished && m_stance == Stance::crouch) {
		animate(m_action);
	}
	if(event == EntityEvent::step) {
		// Retail 0x55bf81: a badly wounded unit drips blood on 11 % of its steps
		if(!isClient() && world())
			world()->bloodEvent(BloodFx::Event::wounded_step, *this);
		SurfaceId standing_surface = surfaceUnder();
		playSound(m_proto.step_sounds[m_stance][standing_surface], pos());
	}

	return true;
}

bool Actor::isAttackApproach() const {
	return m_order && m_order->typeId() == OrderTypeId::move && m_order->followup() &&
		   m_order->followup()->typeId() == OrderTypeId::attack;
}

bool Actor::isSentryWalkUp() const {
	return m_order && m_order->typeId() == OrderTypeId::move &&
		   static_cast<const MoveOrder *>(m_order.get())->m_sentry_walkup;
}

}
