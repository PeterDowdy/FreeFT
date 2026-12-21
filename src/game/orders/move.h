// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/orders.h"
#include "game/path.h"

namespace game {

class MoveOrder : public OrderImpl<MoveOrder, OrderTypeId::move> {
  public:
	MoveOrder(const int3 &target_pos, bool run);
	MoveOrder(MemoryStream &);

	void save(MemoryStream &) const;

	int3 m_target_pos;
	Path m_path;
	PathPos m_path_pos;
	bool m_please_run;
	// fin22 / fin23: the Alt-click move's AP reserve (retail +0x102f, set by 0x546100 to the
	// active weapon mode's AP): a TB / ITB step that would leave less stops the move (0x55ba20)
	float m_ap_reserve = 0.0f;
	// fin19b: a SentryAI walk-up step (0x53e58d; runtime only, not saved / replicated)
	bool m_sentry_walkup = false;
};

}
