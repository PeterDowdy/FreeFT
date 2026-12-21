// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.
//
// Retail per-actor sprite recolouring (BOS.exe). Every retail sprite collection stores four
// 256-colour palettes, one per segment: base, skin, hair, tcol (segment names at 0x8b0c18,
// looked up by 0x70b3a0). Every entity carries four ColorVectors (attributes "Base", "Skin",
// "Hair", "Team", entity offsets 0xb3 / 0xc7 / 0xdb / 0xef). Before a segment is drawn
// (0x743821 loop) its palette is transformed (0x708e70) by that segment's ColorVector
// (r, g, b, amount, desat) - set by 0x7098d0:
//     L  = 0.212671 R + 0.71516 G + 0.072169 B
//     s  = lerp(c, L, desat) * (r, g, b)
//     c' = lerp(c, s, amount)              (skipped when amount <= 0)
// and converted back to 8 bits with truncation, clamped to 0..255.
// The default ColorVector (amount 0) leaves the palette untouched.

#pragma once

#include "game/base.h"

namespace game {

DEFINE_ENUM(SpriteSegment, base, skin, hair, team);

struct SegmentColor {
	SegmentColor() = default;
	SegmentColor(float3 rgb, float amount, float desat) : rgb(rgb), amount(amount), desat(desat) {}
	// Retail colour table constructor (0x61d490): r, g, b in 0..255; tint, desat in percent
	// (stored as amount = p5 / 100, desat = p4 / 100).
	static SegmentColor retail(int r, int g, int b, int desat_pct, int amount_pct);

	bool isIdentity() const { return amount <= 0.0f; }
	Color apply(Color) const;
	// The swatch colour (retail WPullDownColorList modulates gui/misc/multiplayer_color by rgb)
	FColor swatch() const { return FColor(rgb.x, rgb.y, rgb.z, 1.0f); }

	bool operator==(const SegmentColor &rhs) const {
		return rgb == rhs.rgb && amount == rhs.amount && desat == rhs.desat;
	}

	float3 rgb = float3(1.0f, 1.0f, 1.0f);
	float amount = 0.0f;
	float desat = 0.0f;
};

struct SpriteColors {
	static constexpr int count = 4;

	bool isIdentity() const;
	bool operator==(const SpriteColors &rhs) const;
	bool operator<(const SpriteColors &rhs) const;

	SegmentColor &operator[](SpriteSegment seg) { return segs[(int)seg]; }
	const SegmentColor &operator[](SpriteSegment seg) const { return segs[(int)seg]; }

	// Compact forms: only non-identity segments are written
	void save(MemoryStream &) const;
	void load(MemoryStream &);
	// "seg r g b amount desat; ..." (empty when identity)
	string toString() const;
	static SpriteColors fromString(Str);

	SegmentColor segs[count];
};

// Retail CharCreate WPullDownColorList tables (static init 0x61d530..0x61da8e)
// HAIR: 9 entries at 0x8bd440 -> Hair; SKIN: 8 at 0x8bd2e0 -> Skin; OTHER: 16 at 0x8bd1a0 -> Team.
// Each picker starts at entry 0 (0x662be0(0) at 0x45cde9 / 0x45d07f / 0x45d2fb).
CSpan<SegmentColor> retailHairColors();
CSpan<SegmentColor> retailSkinColors();
CSpan<SegmentColor> retailOtherColors();

// Character-creation colours: HAIR -> hair segment, SKIN -> skin, OTHER -> team (tcol)
// (handler 0x45ef30 writes entity +0xdb / +0xc7 / +0xef).
SpriteColors retailCreationColors(int hair_idx, int skin_idx, int other_idx);
}
