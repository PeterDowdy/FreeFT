// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"
#include <string>
#include <unordered_map>

namespace locale {

// Lazily parses retail Fallout Tactics localization tables from
// data/locale/{game,gui,errors}/*.txt (`key = {value}` format) on first call.
// Returns the localized string for `key`, or `fallback` if not found.
const char *get(const char *key, const char *fallback = "");

// Retail popup-help text (locale/gui/help_text.txt) with its markup removed:
// '~' (hotkey underline), <b+>/<b-> (bold), <Cr>/<C-> (red) and "\n" escapes -> newline.
std::string helpText(const char *key, const char *fallback = "");
std::string stripMarkup(const std::string &text);

// Returns the number of loaded localization entries (triggers lazy init if needed).
int loadedCount();

// Every loaded `key -> value` pair (triggers lazy init if needed).
const std::unordered_map<std::string, std::string> &allEntries();

}
