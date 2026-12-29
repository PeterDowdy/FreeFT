// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/char_icon.h"
#include "hud/main_panel.h"

#include "game/actor.h"
#include "game/world.h"
#include "gfx/drawing.h"
#include "res_manager.h"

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

void drawPortraitScanlines(Canvas2D &out, FRect rect, float alpha) {
	drawScanlines(out, rect, FColor(0, 0, 0, 0.54f * alpha));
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

	out.setMaterial({icon, IColor(mulAlpha(color, alpha()))});
	if(in_bar) {
		// The 63x72 tactical window shows rows 6 through 77 of a 63x85 portrait.
		out.addFilledRect(image_rect, FRect(0.0f, 6.0f / 85.0f, 1.0f, 78.0f / 85.0f));
		drawScanlines(out, image_rect, FColor(0.11f, 0.10f, 0.08f, 0.70f * alpha()));
	} else {
		out.addFilledRect(image_rect);
		drawPortraitScanlines(out, image_rect, alpha());
	}

	if(m_max_hp) {
		const auto &sfont = res::getFont("liberation_16");
		FRect inset = in_bar ? FRect(rect.x() + 1, rect.y(), rect.ex(), rect.ey() + 3) : rect.inset(float2(2, 1));
		if(hp_value <= 0.0f) {
			res::drawText(sfont, out, inset, {Color(255, 70, 70), ColorId::black, HAlign::left, VAlign::bottom},
					   "DEAD");
		} else {
			Color hp_col = hp_value < 0.35f ? Color(255, 90, 90) : in_bar ? Color(230, 200, 75) : Color(165, 240, 145);
			Color ac_col = in_bar ? Color(230, 200, 75) : Color(220, 215, 165);
			string hp_str = format("%HP", m_current_hp);
			if(m_ac > 0) {
				string ac_str = format("%AC", m_ac);
				res::drawText(sfont, out, FRect(inset.x(), inset.y(), inset.ex(), inset.ey() - (in_bar ? 10.0f : 14.0f)),
						   {hp_col, ColorId::black, HAlign::left, VAlign::bottom}, hp_str);
				res::drawText(sfont, out, inset, {ac_col, ColorId::black, HAlign::left, VAlign::bottom},
						   ac_str);
			} else {
				res::drawText(sfont, out, inset, {hp_col, ColorId::black, HAlign::left, VAlign::bottom},
						   hp_str);
			}
		}
	}
}

}
