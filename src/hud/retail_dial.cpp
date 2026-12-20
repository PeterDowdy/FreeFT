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
		// ui27: retail centring (truncated) on the text's advance
		float w = float(res::textAdvance(font, text));
		float x = align == Align::left ? 0.0f : align == Align::right ? -w : res::retailCentre(0.0f, 0.0f, w);
		out.pushViewMatrix();
		out.mulViewMatrix(translation(anchor.x, anchor.y, 0.0f));
		out.mulViewMatrix(scaling(scale));
		res::drawText(font, out, float2(x, res::retailCentre(0.0f, 0.0f, float(font.lineHeight()))),
					  {color, shadow}, text);
		out.popViewMatrix();
	}
}

void drawRetailDialPlate(Canvas2D &out, const FRect &plate, const string &title,
						 CSpan<string> options, int value, float alpha, bool hover) {
	float k = plate.width() / 252.0f, ky = plate.height() / 87.0f;
	u8 a = (u8)(clamp(alpha, 0.0f, 1.0f) * 255);
	// Retail plate (options_game shot): yellow title ~160 px wide at y+17, yellow labels,
	// knob centre at y+54, drawn at the native 65x65 radio sprite size.
	Color gold(230, 190, 60, a), cream(225, 200, 110, a), shadow(0, 0, 0, a);
	if(hover)
		cream = Color(255, 230, 150, a);

	const auto &title_font = res::getFont("transformers_30");
	const auto &label_font = res::getFont("liberation_16");
	float title_w = max(1.0f, float(title_font.evalExtents(title).width()));
	float title_scale = min(res::textScale(0.8f) * k, (plate.width() - 60.0f * k) / title_w);
	float label_scale = min(res::textScale(0.85f), res::textScale(0.8f) * k);

	drawScaledText(out, title_font, float2(plate.center().x, plate.y() + 15.0f * ky), title_scale,
				   Align::center, gold, shadow, title);

	float2 dial_c(plate.center().x, plate.y() + 54.0f * ky);
	float dial_size = 65.0f * min(k, ky);
	int count = options.size();
	int sel = clamp(value, 0, max(count - 1, 0));
	if(count > 0) {
		auto name = format("btn/radio%", sel + 1);
		if(auto tex = res::getGuiTexture(name)) {
			// The knob sits in the upper-left of the 65x65 texture (shadow to the lower right)
			float2 tl = dial_c - float2(dial_size * 0.47f, dial_size * 0.36f);
			out.setMaterial({tex, Color(255, 255, 255, a), SimpleBlendingMode::normal});
			out.addFilledRect(FRect(tl, tl + float2(dial_size)));
			out.setMaterial({});
		}
	}

	float side = dial_size * 0.30f + 4.0f * k;
	for(int i = 0; i < count && i < 4; i++) {
		float2 pos;
		Align align = Align::left;
		if(i == 0)
			pos = float2(dial_c.x - side, dial_c.y), align = Align::right;
		else if(i == 1)
			pos = float2(dial_c.x, plate.y() + 33.0f * ky), align = Align::center;
		else if(i == 2)
			pos = float2(dial_c.x + side, dial_c.y);
		else
			pos = float2(dial_c.x + side, dial_c.y + 23.0f * ky);
		drawScaledText(out, label_font, pos, label_scale, align, cream, shadow, options[i]);
	}
}

vector<int2> retailDisplayModes(int2 current) {
	vector<int2> out = {{800, 600}, {1024, 768}, {1280, 720}, {1280, 800}, {1600, 900}, {1920, 1080}};
	if(current.x > 0 && current.y > 0 && !anyOf(out, current))
		out.emplace_back(current);
	return out;
}

string retailDisplayModeLabel(int2 res) { return format("% x % x 32", res.x, res.y); }

FRect retailDisplayModeRowRect(int idx, const FRect &body) {
	// Retail shot (05b_options_display): rows start at (56, 69) of the 800x483 body art,
	// 18 px apart, inside the CRT glass (35..422, 48..181).
	float sx = body.width() / 800.0f, sy = body.height() / 483.0f;
	float y0 = 69.0f + 18.0f * float(idx);
	return FRect(body.x() + 50.0f * sx, body.y() + y0 * sy, body.x() + 400.0f * sx,
				 body.y() + (y0 + 16.0f) * sy);
}

int retailDisplayModeAt(float2 pos, const FRect &body, int count) {
	for(int i = 0; i < count; i++)
		if(retailDisplayModeRowRect(i, body).contains(pos))
			return i;
	return -1;
}

void drawRetailDisplayModeList(Canvas2D &out, const FRect &body, CSpan<int2> modes,
							   int2 selected, float alpha) {
	u8 a = (u8)(clamp(alpha, 0.0f, 1.0f) * 255);
	const auto &font = res::getFont("liberation_16");
	float k = body.width() / 800.0f;
	for(int i = 0; i < modes.size(); i++) {
		FRect row = retailDisplayModeRowRect(i, body);
		if(row.ey() > body.y() + 181.0f * body.height() / 483.0f)
			break;
		bool sel = modes[i] == selected;
		// Retail list text is green; the chosen mode is drawn bright
		Color col = sel ? Color(200, 255, 200, a) : Color(60, 220, 60, a);
		drawScaledText(out, font, float2(row.x() + 6.0f * k, row.center().y), res::textScale(0.85f) * max(k, 0.8f),
					   Align::left, col, Color(0, 0, 0, a), retailDisplayModeLabel(modes[i]));
	}
}

}
