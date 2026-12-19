// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"
#include <map>

namespace retail_messages {

// Retail text for a single-player status message (catalogue §4 messages): the message itself
// when it already is a retail locale string or carries mission text (mission_strings values),
// the retail locale string with the same meaning, or empty when retail has none.
// active_name fills <user> where the FreeFT message does not name the soldier.
string toRetail(const string &text, const std::map<string, string> &mission_strings,
				const string &active_name);

}
