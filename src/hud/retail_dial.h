// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"

namespace hud {

// Retail Game Options plates: the 8 riveted plates of back/options_game.zar (800x483),
// mapped into `body` (where that texture is drawn). idx 0..3 = left column, 4..7 = right.
FRect retailOptionPlateRect(int idx, const FRect &body);

// Title and option labels (gui_text.txt optionsGame_*) of the dial on plate idx:
// 0 difficulty, 1 message flow, 2 language filter, 3 violence, 4 run mode, 5 formations,
// 6 turn based, 7 fast turn based. Option order matches the Config values.
struct RetailDialDef {
	string title;
	vector<string> options;
};
RetailDialDef retailGameOptionDial(int idx);

// Retail rotary option dial on a plate: title on top, option labels at W / N / E / SE around
// a btn/radio1..4 knob that points at the selected option (option i -> radio<i+1>).
void drawRetailDialPlate(Canvas2D &, const FRect &plate, const string &title,
						 CSpan<string> options, int value, float alpha = 1.0f, bool hover = false);

}
