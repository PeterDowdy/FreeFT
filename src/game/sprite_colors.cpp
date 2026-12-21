// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#include "game/sprite_colors.h"

#include <cstring>
#include <fwk/io/memory_stream.h>
#include <sstream>

namespace game {

SegmentColor SegmentColor::retail(int r, int g, int b, int desat_pct, int amount_pct) {
	// 0x61d490: rgb * (1/255), [+0xc] = arg5 / 100, [+0x10] = arg4 / 100
	const float inv255 = 1.0f / 255.0f;
	return SegmentColor(float3(float(r & 255) * inv255, float(g & 255) * inv255, float(b & 255) * inv255),
						float(amount_pct) * 0.01f, float(desat_pct) * 0.01f);
}

static int toByte(float v) {
	// retail: fistp with the truncating rounding mode, then clamped to 0..255
	int i = int(v * 255.0f);
	return i < 0 ? 0 : i > 255 ? 255 : i;
}

Color SegmentColor::apply(Color col) const {
	if(isIdentity())
		return col;
	const float inv255 = 1.0f / 255.0f;
	float c[3] = {col.r * inv255, col.g * inv255, col.b * inv255};
	float lum = 0.212671f * c[0] + 0.71516f * c[1] + 0.072169f * c[2];
	float tint[3] = {rgb.x, rgb.y, rgb.z};
	int out[3];
	for(int i = 0; i < 3; i++) {
		float s = (c[i] + (lum - c[i]) * desat) * tint[i];
		out[i] = toByte(c[i] + (s - c[i]) * amount);
	}
	return Color(out[0], out[1], out[2], col.a);
}

bool SpriteColors::isIdentity() const {
	for(auto &seg : segs)
		if(!seg.isIdentity())
			return false;
	return true;
}

bool SpriteColors::operator==(const SpriteColors &rhs) const {
	for(int n = 0; n < count; n++)
		if(!(segs[n] == rhs.segs[n]))
			return false;
	return true;
}

bool SpriteColors::operator<(const SpriteColors &rhs) const {
	for(int n = 0; n < count; n++) {
		const float a[5] = {segs[n].rgb.x, segs[n].rgb.y, segs[n].rgb.z, segs[n].amount, segs[n].desat};
		const float b[5] = {rhs.segs[n].rgb.x, rhs.segs[n].rgb.y, rhs.segs[n].rgb.z,
							rhs.segs[n].amount, rhs.segs[n].desat};
		for(int i = 0; i < 5; i++)
			if(a[i] != b[i])
				return a[i] < b[i];
	}
	return false;
}

void SpriteColors::save(MemoryStream &sr) const {
	u8 mask = 0;
	for(int n = 0; n < count; n++)
		if(!segs[n].isIdentity())
			mask |= u8(1 << n);
	sr << mask;
	for(int n = 0; n < count; n++)
		if(mask & (1 << n))
			sr.pack(segs[n].rgb.x, segs[n].rgb.y, segs[n].rgb.z, segs[n].amount, segs[n].desat);
}

void SpriteColors::load(MemoryStream &sr) {
	u8 mask = 0;
	sr >> mask;
	for(int n = 0; n < count; n++) {
		segs[n] = SegmentColor();
		if(mask & (1 << n))
			sr.unpack(segs[n].rgb.x, segs[n].rgb.y, segs[n].rgb.z, segs[n].amount, segs[n].desat);
	}
}

string SpriteColors::toString() const {
	string out;
	for(int n = 0; n < count; n++) {
		if(segs[n].isIdentity())
			continue;
		auto &s = segs[n];
		if(!out.empty())
			out += "; ";
		out += stdFormat("%s %.9g %.9g %.9g %.9g %.9g", fwk::toString((SpriteSegment)n), s.rgb.x, s.rgb.y,
						 s.rgb.z, s.amount, s.desat);
	}
	return out;
}

SpriteColors SpriteColors::fromString(Str str) {
	SpriteColors out;
	std::stringstream ss{string(str)};
	string item;
	while(std::getline(ss, item, ';')) {
		std::stringstream is(item);
		string name;
		SegmentColor col;
		if(!(is >> name >> col.rgb.x >> col.rgb.y >> col.rgb.z >> col.amount >> col.desat))
			continue;
		if(auto seg = maybeFromString<SpriteSegment>(name))
			out[*seg] = col;
	}
	return out;
}

namespace {
	using C = SegmentColor;
	// push order in the exe is (p5, p4, b, g, r, this): retail(r, g, b, p4, p5)
	const SegmentColor s_hair[] = {
		C::retail(255, 240, 20, 50, 75),  C::retail(220, 200, 100, 50, 75), C::retail(150, 110, 50, 50, 75),
		C::retail(100, 80, 35, 50, 75),	  C::retail(255, 70, 35, 50, 75),	C::retail(255, 145, 20, 50, 75),
		C::retail(45, 35, 15, 50, 75),	  C::retail(0, 0, 0, 100, 100),		C::retail(255, 255, 255, 100, 100),
	};
	const SegmentColor s_skin[] = {
		C::retail(255, 200, 120, 50, 75), C::retail(200, 150, 90, 50, 75),	C::retail(125, 80, 20, 50, 75),
		C::retail(50, 30, 10, 50, 75),	  C::retail(255, 255, 125, 50, 75), C::retail(255, 130, 130, 50, 75),
		C::retail(160, 255, 130, 50, 75), C::retail(255, 255, 255, 100, 100),
	};
	const SegmentColor s_other[] = {
		C::retail(255, 0, 0, 50, 75),	  C::retail(255, 135, 0, 50, 100),	C::retail(255, 255, 45, 50, 75),
		C::retail(0, 255, 0, 50, 75),	  C::retail(0, 255, 255, 50, 50),	C::retail(0, 0, 255, 50, 75),
		C::retail(135, 90, 255, 50, 75),  C::retail(255, 160, 175, 50, 100), C::retail(255, 255, 255, 100, 75),
		C::retail(128, 67, 0, 50, 100),	  C::retail(90, 90, 90, 100, 75),	C::retail(0, 65, 0, 50, 75),
		C::retail(0, 65, 128, 50, 75),	  C::retail(255, 128, 120, 100, 75), C::retail(62, 0, 128, 50, 75),
		C::retail(128, 0, 62, 50, 100),
	};
}

CSpan<SegmentColor> retailHairColors() { return s_hair; }
CSpan<SegmentColor> retailSkinColors() { return s_skin; }
CSpan<SegmentColor> retailOtherColors() { return s_other; }

SpriteColors retailCreationColors(int hair_idx, int skin_idx, int other_idx) {
	auto pick = [](CSpan<SegmentColor> table, int idx) {
		return table[idx >= 0 && idx < table.size() ? idx : 0];
	};
	SpriteColors out;
	out[SpriteSegment::hair] = pick(retailHairColors(), hair_idx);
	out[SpriteSegment::skin] = pick(retailSkinColors(), skin_idx);
	out[SpriteSegment::team] = pick(retailOtherColors(), other_idx);
	return out;
}
}
