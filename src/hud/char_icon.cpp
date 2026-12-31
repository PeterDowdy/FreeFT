// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/char_icon.h"
#include "hud/main_panel.h"

#include "game/actor.h"
#include "game/world.h"
#include "gfx/drawing.h"
#include "res_manager.h"

#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

HudCharIcon::HudCharIcon(const FRect &target_rect)
	: HudButton(target_rect), m_current_hp(0), m_max_hp(0) {
	setClickSound(HudSound::none);
}

HudCharIcon::~HudCharIcon() {}

static void drawScanlines(Canvas2D &out, FRect rect, FColor tint) {
	out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	for(float y = rect.y() + 1; y < rect.ey(); y += 2)
		out.addFilledRect(FRect(rect.x(), y, rect.ex(), y + 1), tint);
	out.setMaterial({});
}

void drawInterlacedPortrait(Canvas2D &out, PVImageView icon, FRect rect, FRect uv, FColor tint,
							bool first_row_dark, float scanline_opacity) {
	// The tactical CRT samples a single source row per scanline. Average two
	// horizontal samples across the footprint of each reduced portrait pixel.
	const int height = int(rect.height());
	const bool reduced = icon && icon->size2D() == int2(75, 100) && rect.width() < 75;
	const float offset = reduced ? uv.width() * (5.0f / 16.0f) / rect.width() : 0.0f;
	for(int parity = 0; parity < 2; ++parity) {
		float alpha = tint.a * ((parity == 0) == first_row_dark ? scanline_opacity : 1.0f);
		for(int pass = 0; pass < (reduced ? 2 : 1); ++pass) {
			// For the opaque retail art, two source-over draws with these
			// weights leave (1-alpha) of the CRT and alpha/2 of each sample.
			FColor color = tint;
			color.a = !reduced ? alpha : pass ? alpha * 0.5f : alpha / (2.0f - alpha);
			out.setMaterial({icon, IColor(color), SimpleBlendingMode::normal});
			float dx = pass ? offset : -offset;
			for(int y = parity; y < height; y += 2) {
				FRect row(rect.x(), rect.y() + y, rect.ex(), rect.y() + y + 1);
				float v = uv.y() + uv.height() * (y + 0.5f) / height;
				if(reduced)
					v = (std::floor(v * 100.0f + 0.0001f) + 0.5f) / 100.0f;
				float half = uv.height() * 0.5f / height;
				out.addFilledRect(row, FRect(uv.x() + dx, v - half, uv.ex() + dx, v + half));
			}
		}
	}
	out.setMaterial({});
}

void HudCharIcon::onDraw(Canvas2D &out) const {
	FRect rect = this->rect();
	if(m_highlighted_time > 0.02f) {
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(rect, FColor(0.22f, 0.36f, 0.22f, 0.22f * m_highlighted_time));
	}

	PVImageView icon = m_character ? m_character->icon() : Character::emptyIcon();
	bool in_bar = dynamic_cast<const HudMainPanel *>(parent()) != nullptr;
	FRect image_rect = rect;
	if(!in_bar) {
		float2 size(icon->size2D());
		size *= min(1.0f, min(rect.width() / size.x, rect.height() / size.y));
		image_rect = FRect(rect.center() - size * 0.5f, rect.center() + size * 0.5f);
	}
	float hp_value = m_max_hp ? clamp(float(m_current_hp) / m_max_hp, 0.0f, 1.0f) : 1.0f;
	FColor color(lerp(FColor(ColorId::red), FColor(ColorId::green), hp_value));
	color = lerp(color, in_bar ? FColor(0.84f, 0.96f, 0.48f) : FColor(m_style.enabled_color), 0.5f);

	if(in_bar) {
		// The 63x72 tactical window shows rows 6 through 77 of a 63x85 portrait.
		// The tactical monitor renders its portrait at reduced intensity.
		color = FColor(color.r * 0.98f, color.g * 0.98f, color.b * 0.98f, color.a);
		drawInterlacedPortrait(out, icon, image_rect, FRect(0, 6.0f / 85.0f, 1, 78.0f / 85.0f),
							  mulAlpha(color, alpha()), false, 0.39f);
	} else {
		out.setMaterial({icon, IColor(mulAlpha(color, alpha()))});
		out.addFilledRect(image_rect);
		drawScanlines(out, image_rect, FColor(0, 0, 0, 0.54f * alpha()));
	}

	if(m_max_hp) {
		bool retail_label = in_bar && res::retailFonts();
		const auto &sfont = res::getFont(retail_label ? "bos_lite" : "liberation_16");
		const auto shadow = retail_label ? ColorId::transparent : ColorId::black;
		float baseline_offset = retail_label ? 4.0f : 3.0f;
		FRect inset = in_bar ? FRect(rect.x() + 1, rect.y(), rect.ex(), rect.ey() + baseline_offset) :
							 rect.inset(float2(2, 1));
		if(hp_value <= 0.0f) {
			res::drawText(sfont, out, inset, {Color(255, 70, 70), shadow, HAlign::left, VAlign::bottom},
					   "DEAD");
		} else {
			Color hp_col = hp_value < 0.35f ? Color(255, 90, 90) : in_bar ? Color(230, 200, 75) : Color(165, 240, 145);
			Color ac_col = in_bar ? Color(230, 200, 75) : Color(220, 215, 165);
			string hp_str = format("%HP", m_current_hp);
			if(m_ac > 0) {
				string ac_str = format("%AC", m_ac);
				res::drawText(sfont, out, FRect(inset.x(), inset.y(), inset.ex(), inset.ey() - (in_bar ? 10.0f : 14.0f)),
						   {hp_col, shadow, HAlign::left, VAlign::bottom}, hp_str);
				res::drawText(sfont, out, inset, {ac_col, shadow, HAlign::left, VAlign::bottom},
						   ac_str);
			} else {
				res::drawText(sfont, out, inset, {hp_col, shadow, HAlign::left, VAlign::bottom},
						   hp_str);
			}
		}
	}
}

}
