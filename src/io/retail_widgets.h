// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

// Small drawing helpers shared by the retail screens (io/controller_retail_*.cpp).

#pragma once

#include "base.h"
#include "res_manager.h"
#include "sys/locale.h"

#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/vulkan/vulkan_image.h>

namespace io::retail_ui {

inline bool inRect(float2 p, const FRect &r) {
	return p.x >= r.x() && p.y >= r.y() && p.x < r.ex() && p.y < r.ey();
}

// Retail locale string with "\n" escapes expanded.
inline string text(const char *key, const char *fallback) {
	string src = locale::get(key, fallback), out;
	for(size_t i = 0; i < src.size(); i++) {
		if(src[i] == '\\' && i + 1 < src.size() && src[i + 1] == 'n') {
			out.push_back('\n');
			i++;
		} else {
			out.push_back(src[i]);
		}
	}
	return out;
}

// Word-wraps `src` to `max_width` pixels (keeps explicit newlines).
inline string wrap(const Font &font, const string &src, float max_width) {
	vector<string> lines;
	size_t start = 0;
	while(true) {
		size_t nl = src.find('\n', start);
		string para = nl == string::npos ? src.substr(start) : src.substr(start, nl - start);
		string line;
		size_t p = 0;
		while(p < para.size()) {
			while(p < para.size() && para[p] == ' ')
				p++;
			size_t e = min(para.find(' ', p), para.size());
			if(e == p)
				break;
			string word = para.substr(p, e - p);
			p = e;
			string cand = line.empty() ? word : line + " " + word;
			if(!line.empty() && float(font.evalExtents(cand).width()) > max_width) {
				lines.push_back(line);
				line = word;
			} else {
				line = std::move(cand);
			}
		}
		lines.push_back(line);
		if(nl == string::npos)
			break;
		start = nl + 1;
	}
	string out;
	for(size_t n = 0; n < lines.size(); n++)
		out += (n ? "\n" : "") + lines[n];
	return out;
}

// btn/small/0 bar + up/dn LED, label in def_style.cfg color_buttonYellow (196,160,40).
inline void drawSmallButton(Canvas2D &canvas, const FRect &r, const string &label, bool hover,
							bool disabled = false, const char *plate = "btn/small/0",
							const char *up = "btn/small/up", const char *down = "btn/small/dn",
							bool native_label = false) {
	if(auto bar = res::getGuiTexture(plate)) {
		canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(r);
	} else {
		canvas.setMaterial({});
		canvas.addFilledRect(r, FColor(0.25f, 0.22f, 0.15f, 1.0f));
	}
	float led_w = 27.0f * r.height() / 24.0f;
	if(auto led = res::getGuiTexture(hover && !disabled ? down : up)) {
		canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(r.x(), r.y(), r.x() + led_w, r.y() + r.height() * 22.0f / 24.0f));
	}
	canvas.setMaterial({});
	// Retail small-plate labels (Pip-Boy BRIEFINGS ... DONE) are fnt_medium
	auto &font = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
	// Measured (retail4: r4_encounter_raiders, r4_mp2): fill #E6C84B, no hover change, the label
	// starts 32 px into the plate
	Color col = disabled ? Color(110, 100, 70) : Color(230, 200, 75);
	FRect text_rect(r.x() + 32.0f * r.height() / 24.0f, r.y(), r.ex(), r.ey());
	float text_w = float(font.evalExtents(label).width());
	float label_scale = r.height() / 24.0f;
	if(native_label && res::retailFonts() && text_w * label_scale <= text_rect.width() - 4.0f) {
		canvas.pushViewMatrix();
		canvas.mulViewMatrix(translation(text_rect.x(), r.y() + 2.0f * label_scale, 0.0f) *
							 scaling(label_scale));
		res::drawText(font, canvas, float2(0, 0), {col, ColorId::transparent}, label);
		canvas.popViewMatrix();
		return;
	}
	if(text_w > text_rect.width() - 4.0f && text_w > 0.0f) {
		// Long labels (e.g. CHANGE PASSWORD) are scaled down to fit the 125-px plate
		float scale = max(0.6f, (text_rect.width() - 4.0f) / text_w);
		float2 c = text_rect.center();
		canvas.pushViewMatrix();
		canvas.mulViewMatrix(translation(c.x, c.y, 0.0f));
		canvas.mulViewMatrix(scaling(scale));
		font.draw(canvas, float2(-text_w * 0.5f, -font.lineHeight() * 0.5f), {col, ColorId::black},
				  label);
		canvas.popViewMatrix();
		return;
	}
	font.draw(canvas, text_rect, {col, ColorId::black, HAlign::left, VAlign::center}, label);
}

// Draws a gui/ texture at `r`; returns false (and draws nothing) if it is missing.
inline bool drawGui(Canvas2D &canvas, const char *name, const FRect &r,
					FColor tint = FColor(1.0f, 1.0f, 1.0f, 1.0f)) {
	if(PVImageView tex = res::getGuiTexture(name)) {
		canvas.setMaterial({tex, IColor(tint), SimpleBlendingMode::normal});
		canvas.addFilledRect(r);
		canvas.setMaterial({});
		return true;
	}
	return false;
}

// Native pixel size of a gui/ texture (0,0 if missing).
inline float2 guiSize(const char *name) {
	if(PVImageView tex = res::getGuiTexture(name))
		return float2(tex->size2D());
	return float2();
}

inline FRect centered(float2 vp, float2 size) {
	float2 tl(std::floor((vp.x - size.x) * 0.5f), std::floor((vp.y - size.y) * 0.5f));
	return FRect(tl, tl + size);
}

}
