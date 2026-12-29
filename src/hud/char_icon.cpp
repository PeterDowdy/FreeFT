// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/char_icon.h"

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

void drawPortraitScanlines(Canvas2D &out, FRect rect, float alpha) {
	out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	for(float y = rect.y() + 1; y < rect.ey(); y += 2)
		out.addFilledRect(FRect(rect.x(), y, rect.ex(), y + 1), FColor(0, 0, 0, 0.54f * alpha));
	out.setMaterial({});
}

void HudCharIcon::onDraw(Canvas2D &out) const {
	FRect rect = this->rect();
	if(m_highlighted_time > 0.02f) {
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(rect, FColor(0.22f, 0.36f, 0.22f, 0.22f * m_highlighted_time));
	}

	PVImageView icon = m_character ? m_character->icon() : Character::emptyIcon();
	//TODO: use mipmapped textures

	float2 icon_size(icon->size2D());
	float scale = min(1.0f, 1.0f / max(icon_size.x / rect.width(), icon_size.y / rect.height()));
	icon_size = icon_size * scale;
	float2 pos = rect.center() - icon_size * 0.5f;

	float hp_value = m_max_hp ? clamp(float(m_current_hp) / m_max_hp, 0.0f, 1.0f) : 1.0f;
	FColor color(lerp(FColor(ColorId::red), FColor(ColorId::green), hp_value));
	color = lerp(color, FColor(m_style.enabled_color), 0.5f);

	out.setMaterial({icon, IColor(mulAlpha(color, alpha()))});
	out.addFilledRect(FRect(pos, pos + icon_size));
	drawPortraitScanlines(out, FRect(pos, pos + icon_size), alpha());

	if(m_max_hp) {
		const auto &sfont = res::getFont("liberation_16");
		FRect inset = rect.inset(float2(2.0f, 1.0f));
		if(hp_value <= 0.0f) {
			res::drawText(sfont, out, inset, {Color(255, 70, 70), ColorId::black, HAlign::left, VAlign::bottom},
					   "DEAD");
		} else {
			Color hp_col = hp_value < 0.35f ? Color(255, 90, 90) : Color(165, 240, 145);
			Color ac_col(220, 215, 165);
			string hp_str = format("%HP", m_current_hp);
			if(m_ac > 0) {
				string ac_str = format("%AC", m_ac);
				res::drawText(sfont, out, FRect(inset.x(), inset.y(), inset.ex(), inset.ey() - 14.0f),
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
