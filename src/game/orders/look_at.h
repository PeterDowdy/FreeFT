// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/orders.h"

namespace game {

class LookAtOrder : public OrderImpl<LookAtOrder, OrderTypeId::look_at> {
  public:
	LookAtOrder(float3);
	// Faces the point, then plays a simple animation (Action::Type: waypoint Actions "Magic
	// Low" / "Magic High", the Investigate arrival "Magiclow"; Action::attack: "Punch" =
	// StandAttackUnarmedOne); the order ends with it
	LookAtOrder(float3, int action);
	LookAtOrder(MemoryStream &);
	void save(MemoryStream &) const;

	float3 m_target;
	int m_action = -1;
};

}
