// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/target_info.h"

#include "game/actor.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "hud/char_icon.h"
#include "res_manager.h"
#include <cmath>
#include <fwk/gfx/font.h>

namespace hud {

namespace {
	const float2 s_char_icon_size(52.0f, 70.0f);

	static const EnumMap<HealthStatus, Color> s_health_colors = {
		{ColorId::white, ColorId::green, ColorId::yellow, Color(255, 150, 0), ColorId::red,
		 ColorId::black}};
}

HudTargetInfo::HudTargetInfo(const FRect &target_rect)
	: HudLayer(target_rect), m_hit_chance(0.0f), m_health(1.0f), m_kills(0), m_deaths(0) {
	m_anim_speed = 10.0f;
	FRect rect = this->rect();

	FRect icon_rect(s_char_icon_size);
	icon_rect += float2(rect.width() - icon_rect.width() - layer_spacing,
						rect.center().y - icon_rect.height() * 0.5f);
	m_char_icon = make_shared<HudCharIcon>(icon_rect);
	m_char_icon->setEnabled(true, false);
	attach(m_char_icon);
}

HudTargetInfo::~HudTargetInfo() {}

void HudTargetInfo::setCharacter(PCharacter character) { m_char_icon->setCharacter(character); }

void HudTargetInfo::setStats(const GameClientStats &stats) {
	m_kills = stats.kills;
	m_deaths = stats.deaths;
}

void HudTargetInfo::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);
	m_char_icon->setVisible(m_is_visible);
}

void HudTargetInfo::onDraw(Canvas2D &out) const {
	HudLayer::onDraw(out);

	HealthStatus health = healthStatusFromHP(m_health);
	const char *health_desc = describe(health);

	Color text_color = (Color)mulAlpha(ColorId::white, alpha());
	Color shadow_color = (Color)mulAlpha(ColorId::black, alpha());
	Color health_color = (Color)mulAlpha(s_health_colors[health], alpha());

	const Font &font = res::getFont("liberation_16");
	FRect base = rect();
	float text_x = base.x() + layer_spacing;
	float text_ex = max(text_x + 24.0f, base.ex() - s_char_icon_size.x - layer_spacing * 2.0f);
	float max_text_w = text_ex - text_x;
	FRect font_rect({text_x, base.y()}, {text_ex, base.y() + base.height() / 4.0f});
	float2 offset = float2(0.0f, font_rect.height());

	auto drawFit = [&](const FRect &r, Color col, string txt) {
		if(float(font.evalExtents(txt).width()) > max_text_w) {
			while(txt.size() > 3 && float(font.evalExtents(txt + "..").width()) > max_text_w)
				txt.pop_back();
			txt += "..";
		}
		res::drawText(font, out, r, {col, shadow_color, HAlign::left, VAlign::center}, txt);
	};

	drawFit(font_rect, text_color, m_name);

	font_rect += offset;
	bool is_sp = game::SinglePlayerMode::activeInstance() != nullptr;
	if(is_sp) {
		int hp_pct = (int)std::lround(clamp(m_health, 0.0f, 1.0f) * 100.0f);
		drawFit(font_rect, health_color, stdFormat("%s (%d%% HP)", health_desc, hp_pct));

		font_rect += offset;
		int rel = m_deaths; // 0 friendly, 1 hostile, 2 neutral
		Color faction_color = (Color)mulAlpha(rel == 0   ? Color(100, 240, 130) :
											  rel == 2 ? Color(235, 225, 120) :
														 Color(255, 110, 95),
											  alpha());
		drawFit(font_rect, faction_color,
				stdFormat("AC: %d | %s", m_kills,
						  rel == 0 ? "Friendly" : rel == 2 ? "Neutral" : "Hostile"));
	} else {
		drawFit(font_rect, health_color, health_desc);

		font_rect += offset;
		drawFit(font_rect, text_color, format("k/d: %/%", m_kills, m_deaths));
	}

	font_rect += offset;
	drawFit(font_rect, text_color, stdFormat("Hit chance: %.0f%%", m_hit_chance * 100.0f));
}

}
