// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/retail_dial.h"

#include "res_manager.h"
#include "sys/locale.h"
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/math/matrix4.h>

namespace hud {

FRect retailOptionPlateRect(int idx, const FRect &body) {
	// Plate extents measured on back/options_game.zar
	static const float s_cols[2][2] = {{75.0f, 327.0f}, {403.0f, 655.0f}};
	static const float s_rows[4][2] = {{50.0f, 137.0f}, {150.0f, 237.0f}, {252.0f, 339.0f},
									   {352.0f, 439.0f}};
	idx = clamp(idx, 0, 7);
	const float *col = s_cols[idx / 4], *row = s_rows[idx % 4];
	float sx = body.width() / 800.0f, sy = body.height() / 483.0f;
	return FRect(body.x() + col[0] * sx, body.y() + row[0] * sy, body.x() + col[1] * sx,
				 body.y() + row[1] * sy);
}

RetailDialDef retailGameOptionDial(int idx) {
	auto loc = [](const char *key, const char *fallback) { return locale::get(key, fallback); };
	auto upper = [](string s) {
		for(auto &c : s)
			c = (char)toupper((unsigned char)c);
		return s;
	};
	switch(idx) {
	case 0:
		return {upper(loc("optionsGame_gameDifficulty", "GAME DIFFICULTY")),
				{loc("optionsGame_gameDifficulty_easy", "Easy"),
				 loc("optionsGame_gameDifficulty_normal", "Normal"),
				 loc("optionsGame_gameDifficulty_hard", "Hard"),
				 loc("optionsGame_gameDifficulty_insane", "Insane")}};
	case 1:
		return {upper(loc("optionsGame_messageFlow", "MESSAGE FLOW")),
				{loc("optionsGame_messageFlow_1", "Very Little"),
				 loc("optionsGame_messageFlow_2", "Few"), loc("optionsGame_messageFlow_3", "Default"),
				 loc("optionsGame_messageFlow_4", "All")}};
	case 2:
		return {upper(loc("optionsGame_languageFilter", "LANGUAGE FILTER")),
				{loc("optionsGame_languageFilter_off", "Off"),
				 loc("optionsGame_languageFilter_on", "On")}};
	case 3:
		return {upper(loc("optionsGame_violenceLevel", "VIOLENCE LEVEL")),
				{loc("optionsGame_violenceLevel_1", "None"),
				 loc("optionsGame_violenceLevel_2", "Minimal"),
				 loc("optionsGame_violenceLevel_3", "Normal"),
				 loc("optionsGame_violenceLevel_4", "Maximum Blood")}};
	case 4:
		return {upper(loc("optionsGame_runMode", "RUN MODE")),
				{loc("optionsGame_runMode_walk", "Always Walk"),
				 loc("optionsGame_runMode_smart", "Smart Run"),
				 loc("optionsGame_runMode_run", "Always Run")}};
	case 5:
		return {upper(loc("optionsGame_formationMode", "FORMATIONS")),
				{loc("optionsGame_formationMode_off", "Off"),
				 loc("optionsGame_formationMode_on", "On")}};
	case 6:
		return {upper(loc("optionsGame_turnBased", "TURN BASED")),
				{loc("optionsGame_turnBased_off", "Off (CTB)"),
				 loc("optionsGame_turnBased_on", "Individual"),
				 loc("optionsGame_turnBased_team", "Squad")}};
	default:
		return {upper(loc("optionsGame_fastTB", "FAST TURN BASED")),
				{loc("optionsGame_fastTB_off", "Off"), loc("optionsGame_fastTB_on", "On")}};
	}
}

namespace {
	enum class Align { left, center, right };

	void drawScaledText(Canvas2D &out, const Font &font, float2 anchor, float scale, Align align,
						Color color, Color shadow, const string &text) {
		if(text.empty())
			return;
		float2 size(font.evalExtents(text).size());
		float x = align == Align::left ? 0.0f : align == Align::right ? -size.x : -size.x * 0.5f;
		out.pushViewMatrix();
		out.mulViewMatrix(translation(anchor.x, anchor.y, 0.0f));
		out.mulViewMatrix(scaling(scale));
		font.draw(out, float2(x, -font.lineHeight() * 0.5f), {color, shadow}, text);
		out.popViewMatrix();
	}
}

void drawRetailDialPlate(Canvas2D &out, const FRect &plate, const string &title,
						 CSpan<string> options, int value, float alpha, bool hover) {
	float k = plate.width() / 252.0f, ky = plate.height() / 87.0f;
	u8 a = (u8)(clamp(alpha, 0.0f, 1.0f) * 255);
	Color gold(255, 200, 0, a), cream(225, 215, 190, a), shadow(0, 0, 0, a);
	if(hover)
		cream = Color(255, 235, 170, a);

	const auto &title_font = res::getFont("transformers_20");
	const auto &label_font = res::getFont("liberation_16");
	float title_scale = min(1.0f, k);
	float label_scale = min(0.85f, 0.8f * k);

	drawScaledText(out, title_font, float2(plate.center().x, plate.y() + 13.0f * ky), title_scale,
				   Align::center, gold, shadow, title);

	float2 dial_c(plate.center().x, plate.y() + 50.0f * ky);
	float dial_size = 50.0f * min(k, ky);
	int count = options.size();
	int sel = clamp(value, 0, max(count - 1, 0));
	if(count > 0) {
		auto name = format("btn/radio%", sel + 1);
		if(auto tex = res::getGuiTexture(name)) {
			// The knob sits in the upper-left of the 65x65 texture (shadow to the lower right)
			float2 tl = dial_c - float2(dial_size * 0.44f);
			out.setMaterial({tex, Color(255, 255, 255, a), SimpleBlendingMode::normal});
			out.addFilledRect(FRect(tl, tl + float2(dial_size)));
			out.setMaterial({});
		}
	}

	float side = dial_size * 0.5f + 4.0f * k;
	for(int i = 0; i < count && i < 4; i++) {
		float2 pos;
		Align align = Align::left;
		if(i == 0)
			pos = float2(dial_c.x - side, dial_c.y - 2.0f * ky), align = Align::right;
		else if(i == 1)
			pos = float2(dial_c.x, plate.y() + 28.0f * ky), align = Align::center;
		else if(i == 2)
			pos = float2(dial_c.x + side, dial_c.y - 2.0f * ky);
		else
			pos = float2(dial_c.x + side * 0.6f, dial_c.y + 22.0f * ky);
		drawScaledText(out, label_font, pos, label_scale, align, cream, shadow, options[i]);
	}
}

}
