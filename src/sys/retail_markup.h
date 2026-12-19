// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"

// Retail text box tags (BOS.exe 0x720360): "<name>" or "<name:arg>", compared by name.
// Colours (+0xc of the text box) are BGRA in retail; here RGB:
// - C- : back to the box's own colour (+0x29)
// - Fg : (60, 248, 0) green, Fy : (252, 252, 124) pale yellow (constants in the parser)
// - Cw white, Ck black, Cr red, Cg green (0, 255, 0), Cb blue, Cc cyan, Cm magenta,
//   Cy yellow (255, 255, 0): globals 0x8be1c8.. set by the initialisers 0x7087a0..0x708920
// - Co orange: the mean of Cr and Cy, truncated: (255, 127, 0)
// Other names (layout, no colour): default, tabwidth, L, D, Jl / Jr / Jc / Jj, b+ / b-,
// p+ / p-, rgb, col, img.
namespace retail_markup {

// Colour of a colour tag (name only, no "<>"); `box_color` for C-. none: not a colour tag.
inline Maybe<IColor> tagColor(Str name, IColor box_color) {
	if(name == "C-")
		return box_color;
	if(name == "Fg")
		return IColor(60, 248, 0);
	if(name == "Fy")
		return IColor(252, 252, 124);
	if(name.size() != 2 || name[0] != 'C')
		return none;
	switch(name[1]) {
	case 'w':
		return IColor(255, 255, 255);
	case 'k':
		return IColor(0, 0, 0);
	case 'r':
		return IColor(255, 0, 0);
	case 'g':
		return IColor(0, 255, 0);
	case 'b':
		return IColor(0, 0, 255);
	case 'c':
		return IColor(0, 255, 255);
	case 'm':
		return IColor(255, 0, 255);
	case 'y':
		return IColor(255, 255, 0);
	case 'o':
		return IColor(255, 127, 0);
	}
	return none;
}

// Every tag name the parser knows (the part before ':')
inline bool isTag(Str name) {
	if(name.empty())
		return false;
	if(tagColor(name, IColor(0, 0, 0)))
		return true;
	for(const char *known : {"default", "tabwidth", "L", "D", "Jl", "Jr", "Jc", "Jj", "b+", "b-",
							 "p+", "p-", "rgb", "col", "img"})
		if(name == known)
			return true;
	return false;
}

// Length of the tag starting at text[pos] ('<' up to '>' inclusive), 0 when there is none
inline int tagLength(Str text, int pos) {
	if(pos < 0 || pos >= text.size() || text[pos] != '<')
		return 0;
	for(int i = pos + 1; i < text.size(); i++)
		if(text[i] == '>') {
			Str inner = text.substr(pos + 1, i - pos - 1);
			int colon = inner.find(':');
			Str name = colon >= 0 ? inner.substr(0, colon) : inner;
			return isTag(name) ? i - pos + 1 : 0;
		}
	return 0;
}


// The text with every known tag removed (unknown tags stay: retail draws them as text)
inline string strip(Str text) {
	string out;
	for(int i = 0; i < text.size(); i++) {
		if(int len = tagLength(text, i)) {
			i += len - 1;
			continue;
		}
		out.push_back(text[i]);
	}
	return out;
}

// The text as runs of one colour each, starting in `box_color` (colour tags switch it, layout
// tags are dropped)
struct Run {
	IColor color;
	string text;
};
inline vector<Run> runs(Str text, IColor box_color) {
	vector<Run> out;
	IColor col = box_color;
	string cur;
	for(int i = 0; i < text.size(); i++) {
		if(int len = tagLength(text, i)) {
			if(auto tc = tagColor(text.substr(i + 1, len - 2), box_color)) {
				if(!cur.empty())
					out.push_back({col, std::move(cur)});
				cur.clear();
				col = *tc;
			}
			i += len - 1;
			continue;
		}
		cur.push_back(text[i]);
	}
	if(!cur.empty())
		out.push_back({col, std::move(cur)});
	return out;
}

// Label colour of the retail "<Fy>%s:<C-> %s" lines (WGameSetup 0x485f20, server options,
// mission info); the value is in the box's own colour (<C->)
inline IColor labelColor() { return *tagColor("Fy", IColor()); }

}
