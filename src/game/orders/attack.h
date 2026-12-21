// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/burst_rules.h"
#include "game/item.h"
#include "game/orders.h"

namespace game {

class AttackOrder : public OrderImpl<AttackOrder, OrderTypeId::attack> {
  public:
	//TODO: better attack targets (more user friendly, it's hard to click on moving characters)
	AttackOrder(Maybe<AttackMode>, EntityRef target);
	AttackOrder(Maybe<AttackMode>, const float3 &target_pos);
	AttackOrder(MemoryStream &);

	void save(MemoryStream &) const;

	EntityRef m_target;
	Maybe<AttackMode> m_mode;
	float3 m_target_pos;
	bool m_is_kick_weapon;
	bool m_is_followup;
	// Retail special kick (hip / hook / piercing kick): the kick weapon's second mode
	bool m_kick_special = false;

	// Hand to attack with (retail `[` / `]` useHand1 / useHand2): -1 = the active hand. The hand
	// is used for this attack only; the active hand comes back when the next order starts.
	int m_hand = -1;
	int m_restore_hand = -1;
	// Aim zone of this attack (-1: the attacker's current one). The SentryAI fires aimed shots
	// at its own location (+0x1b5, 0x53df00 -> 0x54a980 arg 3), e.g. the aimed Torso (zone 6).
	int m_aim_zone = -1;

	// A player's attack command (retail 0x546760). Out of reach, a melee weapon (retail range
	// in (0.5, 3.0) tiles) first moves to where the target stands at the click (0x546100: one
	// move, run = the command's run bit +0x17 bit 0), then attacks; any other weapon is refused
	// (0x54a980 -> 0x610d20 0x10000000, "Target out of range."). Other attack orders (AI, the
	// CTB persistent attack) keep FreeFT's tracking approach.
	bool m_player_command = false;
	bool m_command_run = false;
	// fin21: the click's AP charge was given back when the approach began; the attack after the
	// move pays its AP itself (retail charges at 0x54a980)
	bool m_command_ap = false;

	int m_burst_mode;
	// Rounds of a retail multi-round attack still to fire (Actor::planRetailRounds); saved with
	// the order, so a burst cut by a save/load resumes with the same planned outcome.
	vector<RetailRound> m_retail_rounds;
};

}
