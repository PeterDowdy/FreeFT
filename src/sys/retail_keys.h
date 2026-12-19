// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"

// Retail Fallout Tactics hotkey table (core/keys.cfg).
//
// Bindings use the retail format `[<alt>][<ctrl>][<shift>]key = {function}`.
// The table is loaded from data/keys.cfg when present (the converter copies the
// retail core/keys.cfg there); otherwise a built-in copy of the retail v1.27
// keys.cfg is used, so the defaults always match retail.
namespace retail_keys {

struct Binding {
	int key = 0; // fwk InputKey code (lowercase ascii for letters)
	bool alt = false, ctrl = false, shift = false;
	string function; // e.g. "select1", "characterEndTurn/stop"
};

// Parses keys.cfg text; unknown key names are skipped.
vector<Binding> parse(Str text);

// Retail key name (as used in keys.cfg) -> fwk key code; -1 if unsupported.
int keyCode(Str name);

// Active bindings (lazy loaded).
const vector<Binding> &bindings();
// Reloads from disk (data/keys.cfg) or the built-in retail table.
void reload();
// Overrides the active table (unit tests).
void setBindings(vector<Binding>);

// Normalises a raw key code from an SDL key event (shifted letters / symbols
// back to their unshifted keys.cfg key).
int normalizeKey(int key);

// Returns the retail function bound to key+modifiers, or nullptr.
// Modifiers must match exactly (retail semantics).
const char *match(int key, bool alt, bool ctrl, bool shift);

// Human-readable key label for a function, e.g. "Alt+S", "Ctrl+F7", "Backspace";
// empty if unbound. When a function has several bindings the first is used.
string keyLabel(Str function);

}
