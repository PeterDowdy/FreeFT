// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"

namespace hud {

enum class TacticalCursor {
	move_ok,
	move_far,
	attack,
	aimed,
	burst,
	grenade,
	loot,
	talk,
	lockpick,
	traps,
	science,
	repair,
	heal,
	steal,
	vehicle,
	exit_grid,
	blocked
};

const char *tacticalCursorName(TacticalCursor mode);
void drawTacticalCursor(Canvas2D &canvas, float2 pos, TacticalCursor mode, const string &label = "");

} // namespace hud
