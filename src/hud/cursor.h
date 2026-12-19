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
	blocked,
	// retail cursors.cfg extras
	select,			 // hovering an own squad member
	attack_friendly, // attack cursor over a non-hostile target (Ctrl+RMB force fire)
	move_formation,	 // move with formation on and several soldiers selected
	run,			 // move that will be executed running (Run Mode / Shift)
	use_cancel,		 // skill/use cursor over an invalid target
	vehicle_out,	 // hovering the vehicle the squad is riding in (E disembarks)
	climb_up,		 // over a ladder the unit is below (WGameWorld cursor table +0x34)
	climb_down		 // over a ladder the unit is above (+0x38)
};

// Every cursor defined in retail gui/cursors.cfg + def_style.cfg, with its hotspot
enum class RetailCursor {
	normal,
	hand,
	skill,
	use,
	attack,
	attack_friendly,
	move,
	move_formation,
	move_bad,
	run,
	cancel_use,
	select,
	speech,
	drag,
	climb_up,
	climb_down,
	vehicle_in,
	vehicle_out,
	loot,
	scroll0,
	scroll1,
	scroll2,
	scroll3,
	scroll4,
	scroll5,
	scroll6,
	scroll7,
	caret,
	count
};

int2 retailCursorHotspot(RetailCursor);
const char *retailCursorTexture(RetailCursor);
RetailCursor retailCursorFor(TacticalCursor);
// Draws the cursor so that its hotspot lands on pos; returns false if the texture is missing
bool drawRetailCursor(Canvas2D &canvas, float2 pos, RetailCursor);

const char *tacticalCursorName(TacticalCursor mode);
void drawTacticalCursor(Canvas2D &canvas, float2 pos, TacticalCursor mode, const string &label = "");

} // namespace hud
