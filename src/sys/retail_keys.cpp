// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "sys/retail_keys.h"

#include <cctype>
#include <fstream>
#include <fwk/sys/input.h>
#include <mutex>

namespace retail_keys {

namespace {

	// Verbatim binding section of retail Fallout Tactics v1.27 core/keys.cfg.
	const char *s_builtin_keys_cfg = R"(
up = {scrollUp}
down = {scrollDown}
right = {scrollRight}
left = {scrollLeft}
1 = {sneak}
2 = {lockpick}
3 = {steal}
4 = {traps}
5 = {firstAid}
6 = {doctor}
7 = {science}
8 = {repair}
F1 = {select1}
F2 = {select2}
F3 = {select3}
F4 = {select4}
F5 = {select5}
F6 = {select6}
<shift>F1 = {modSelect1}
<shift>F2 = {modSelect2}
<shift>F3 = {modSelect3}
<shift>F4 = {modSelect4}
<shift>F5 = {modSelect5}
<shift>F6 = {modSelect6}
F12 = {selectAll}
<ctrl>F7 = {setGroup1}
<ctrl>F8 = {setGroup2}
<ctrl>F9 = {setGroup3}
<ctrl>F10 = {setGroup4}
<ctrl>F11 = {setGroup5}
F7 = {recallGroup1}
F8 = {recallGroup2}
F9 = {recallGroup3}
F10 = {recallGroup4}
F11 = {recallGroup5}
I = {inventory}
S = {skilldex}
C = {character}
P = {pipboy}
M = {pipboyMap}
O = {options}
escape = {menu}
tab = {scores}
H = {help}
<alt>X = {quit}
<ctrl>S = {save}
<alt>S = {quickSave}
<ctrl>L = {load}
<alt>L = {quickLoad}
pause = {pause}
npenter = {toggleMinimap}
add = {zoomInMinimap}
subtract = {zoomOutMinimap}
back = {characterEndTurn/stop}
<ctrl>space = {squadEndTurn}
Q = {stand}
A = {crouch}
Z = {prone}
W = {stop}
R = {reload}
T = {toggleTargettedShot}
Y = {cycleWeaponModes}
U = {swapHands}
F = {toggleFormation}
D = {printDate}
space = {cycleMembers}
comma = {sentryOff}
period = {sentryScout}
slash = {sentryOn}
minus = {rotateLeft}
equals = {rotateRight}
lbracket = {useHand1}
bracket = {useHand2}
<shift>return = {teamChat}
return = {shout/toggleTurnBased}
apostrophe = {whisper}
)";

	std::once_flag s_init_flag;
	vector<Binding> s_bindings;

	struct NamedKey {
		const char *name;
		int code;
	};

	// fwk has no Pause / PrintScreen / ScrollLock key codes. Its SDL key map resolves
	// unmapped SDL keycodes to the next mapped one, so SDLK_PAUSE (0x40000048) arrives as
	// InputKey::insert (SDLK_INSERT = 0x40000049); we bind retail "pause" to that code.
	const NamedKey s_named_keys[] = {
		{"back", InputKey::backspace},
		{"tab", InputKey::tab},
		{"return", InputKey::enter},
		{"escape", InputKey::esc},
		{"insert", InputKey::insert},
		{"pause", InputKey::insert},
		{"delete", InputKey::del},
		{"left", InputKey::left},
		{"right", InputKey::right},
		{"up", InputKey::up},
		{"down", InputKey::down},
		{"pgup", InputKey::pageup},
		{"pgdn", InputKey::pagedown},
		{"home", InputKey::home},
		{"end", InputKey::end},
		{"space", ' '},
		{"apostrophe", '\''},
		{"comma", ','},
		{"minus", '-'},
		{"period", '.'},
		{"slash", '/'},
		{"semicolon", ';'},
		{"equals", '='},
		{"lbracket", '['},
		{"backslash", '\\'},
		{"bracket", ']'},
		{"grave", '`'},
		{"npenter", InputKey::kp_enter},
		{"divide", InputKey::kp_divide},
		{"multiply", InputKey::kp_multiply},
		{"subtract", InputKey::kp_subtract},
		{"add", InputKey::kp_add},
		{"decimal", InputKey::kp_period},
		{"lshift", InputKey::lshift},
		{"rshift", InputKey::rshift},
		{"lcontrol", InputKey::lctrl},
		{"rcontrol", InputKey::rctrl},
		{"lalt", InputKey::lalt},
		{"ralt", InputKey::ralt},
	};

	string lower(Str s) {
		string out(s);
		for(auto &c : out)
			c = (char)std::tolower((unsigned char)c);
		return out;
	}

	string trim(Str s) {
		int b = 0, e = s.size();
		while(b < e && std::isspace((unsigned char)s[b]))
			b++;
		while(e > b && std::isspace((unsigned char)s[e - 1]))
			e--;
		return string(s.substr(b, e - b));
	}

	vector<Binding> loadFromDisk() {
		for(const char *path : {"data/keys.cfg", "keys.cfg"}) {
			std::ifstream file(path, std::ios::binary);
			if(!file)
				continue;
			string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			auto out = parse(text);
			if(!out.empty())
				return out;
		}
		return parse(s_builtin_keys_cfg);
	}

	void ensureLoaded() {
		std::call_once(s_init_flag, [] {
			if(s_bindings.empty())
				s_bindings = loadFromDisk();
		});
	}

	string keyName(int code) {
		if(code >= InputKey::f1 && code <= InputKey::f12)
			return format("F%", code - InputKey::f1 + 1);
		switch(code) {
		case InputKey::backspace:
			return "Backspace";
		case InputKey::tab:
			return "Tab";
		case InputKey::enter:
			return "Enter";
		case InputKey::esc:
			return "Esc";
		case InputKey::insert:
			return "Pause";
		case InputKey::kp_enter:
			return "Numpad Enter";
		case InputKey::kp_add:
			return "Numpad +";
		case InputKey::kp_subtract:
			return "Numpad -";
		case InputKey::up:
			return "Up";
		case InputKey::down:
			return "Down";
		case InputKey::left:
			return "Left";
		case InputKey::right:
			return "Right";
		case ' ':
			return "Space";
		}
		if(code > 32 && code < 127)
			return string(1, (char)std::toupper(code));
		return format("#%", code);
	}

}

int keyCode(Str name_in) {
	string name = lower(trim(name_in));
	if(name.empty())
		return -1;
	if(name.size() == 1) {
		char c = name[0];
		if((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
			return c;
		return -1;
	}
	if(name[0] == 'f' && name.size() <= 3) {
		int num = atoi(name.c_str() + 1);
		if(num >= 1 && num <= 12)
			return InputKey::f1 + num - 1;
	}
	if(name.starts_with("numpad") && name.size() == 7 && std::isdigit((unsigned char)name[6]))
		return InputKey::kp_0 + (name[6] - '0');
	for(auto &nk : s_named_keys)
		if(name == nk.name)
			return nk.code;
	return -1;
}

vector<Binding> parse(Str text) {
	vector<Binding> out;
	int pos = 0, n = text.size();
	while(pos < n) {
		int eol = pos;
		while(eol < n && text[eol] != '\n')
			eol++;
		string line(text.substr(pos, eol - pos));
		pos = eol + 1;

		if(auto cpos = line.find("//"); cpos != string::npos)
			line.resize(cpos);
		auto eq = line.find('=');
		auto lb = line.find('{'), rb = line.find('}');
		// "equals = {...}" is fine; a bare '=' key name does not exist in keys.cfg
		if(eq == string::npos || lb == string::npos || rb == string::npos || lb > rb || eq > lb)
			continue;

		string lhs = trim(Str(line).substr(0, eq));
		Binding b;
		while(!lhs.empty() && lhs[0] == '<') {
			auto close = lhs.find('>');
			if(close == string::npos)
				break;
			string mod = lower(Str(lhs).substr(1, close - 1));
			if(mod == "alt")
				b.alt = true;
			else if(mod == "ctrl")
				b.ctrl = true;
			else if(mod == "shift")
				b.shift = true;
			lhs = trim(Str(lhs).substr(close + 1));
		}
		b.key = keyCode(lhs);
		b.function = trim(Str(line).substr(lb + 1, rb - lb - 1));
		if(b.key < 0 || b.function.empty())
			continue;
		out.emplace_back(std::move(b));
	}
	return out;
}

const vector<Binding> &bindings() {
	ensureLoaded();
	return s_bindings;
}

void reload() {
	ensureLoaded();
	s_bindings = loadFromDisk();
}

void setBindings(vector<Binding> list) {
	ensureLoaded();
	s_bindings = std::move(list);
}

int normalizeKey(int key) {
	if(key >= 'A' && key <= 'Z')
		return key - 'A' + 'a';
	switch(key) {
	case '<':
		return ',';
	case '>':
		return '.';
	case '?':
		return '/';
	case '+':
		return '=';
	case '_':
		return '-';
	case '{':
		return '[';
	case '}':
		return ']';
	case '"':
		return '\'';
	case '~':
		return '`';
	case ':':
		return ';';
	case '|':
		return '\\';
	case '!':
		return '1';
	case '@':
		return '2';
	case '#':
		return '3';
	case '$':
		return '4';
	case '%':
		return '5';
	case '^':
		return '6';
	case '&':
		return '7';
	case '*':
		return '8';
	case '(':
		return '9';
	case ')':
		return '0';
	}
	return key;
}

const char *match(int key, bool alt, bool ctrl, bool shift) {
	key = normalizeKey(key);
	for(auto &b : bindings())
		if(b.key == key && b.alt == alt && b.ctrl == ctrl && b.shift == shift)
			return b.function.c_str();
	return nullptr;
}

string keyLabel(Str function) {
	for(auto &b : bindings()) {
		if(b.function != function)
			continue;
		string out;
		if(b.alt)
			out += "Alt+";
		if(b.ctrl)
			out += "Ctrl+";
		if(b.shift)
			out += "Shift+";
		return out + keyName(b.key);
	}
	return {};
}

}
