// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/button.h"

#include "gfx/drawing.h"
#include "res_manager.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

namespace {
	struct IconInfo {
		FRect uv_rect;
		const char *up_tex;
		const char *dn_tex;
	};

	static const EnumMap<HudIcon, IconInfo> s_icons = {{
		{FRect(0.00f, 0.00f, 0.25f, 0.25f), "btn/Stand_Up", "btn/Stand_Dn"},
		{FRect(0.25f, 0.00f, 0.50f, 0.25f), "btn/Crouch_Up", "btn/Crouch_Dn"},
		{FRect(0.50f, 0.00f, 0.75f, 0.25f), "btn/Prone_Up", "btn/Prone_Dn"},

		{FRect(0.00f, 0.25f, 0.25f, 0.50f), "btn/scrolld_up", "btn/scrolld_dn"},
		{FRect(0.25f, 0.25f, 0.50f, 0.50f), "btn/scrollu_up", "btn/scrollu_dn"},
		{FRect(0.50f, 0.25f, 0.75f, 0.50f), "btn/ArrowL_Up", "btn/ArrowL_Dn"},
		{FRect(0.75f, 0.25f, 1.00f, 0.50f), "btn/ArrowR_Up", "btn/ArrowR_Dn"},

		{FRect(0.00f, 0.50f, 0.25f, 0.75f), "btn/roundsm_up", "btn/roundsm_dn"},
		// help_text.txt: sentry1 = Off, sentry2 = Defensive, sentry3 = Aggressive
		{FRect(0.00f, 0.00f, 1.00f, 1.00f), "btn/Sentry3_Up", "btn/Sentry3_Dn"}, // aggressive
		{FRect(0.00f, 0.00f, 1.00f, 1.00f), "btn/Sentry2_Up", "btn/Sentry2_Dn"}, // defensive
		{FRect(0.00f, 0.00f, 1.00f, 1.00f), "btn/Sentry1_Up", "btn/Sentry1_Dn"}, // passive/off
		// mp29: gui/btn/overwatch_up / _dn (game bar +0x1a7, 0x47c3b0)
		{FRect(0.00f, 0.00f, 1.00f, 1.00f), "btn/Overwatch_Up", "btn/Overwatch_Dn"},
	}};
}

HudButton::HudButton(const FRect &rect, int id)
	: HudWidget(rect), m_button_style(HudButtonStyle::normal), m_label_style(HudLabelStyle::center),
	  m_id(id) {
	m_icons_tex = res::getTexture("icons.png", true);
}

HudButton::~HudButton() {}

void HudButton::setRetailTextures(const char *back_tex, const char *up_tex, const char *dn_tex,
								  bool big_bar_style) {
	m_retail_back_tex = back_tex ? back_tex : "";
	m_retail_up_tex = up_tex ? up_tex : "";
	m_retail_dn_tex = dn_tex ? dn_tex : "";
	m_retail_big_bar = big_bar_style;
}

void HudButton::drawTooltipBox(Canvas2D &out, const FRect &anchor_rect, const string &text,
							   float alpha, float clamp_min_x, float clamp_max_x) {
	if(text.empty() || alpha <= 0.01f)
		return;
	const Font &font = res::getFont("liberation_16");
	// Multi-line tooltips (retail help_text entries such as squadmember use '\n')
	vector<string> lines;
	for(size_t start = 0;;) {
		size_t end = text.find('\n', start);
		lines.emplace_back(text.substr(start, end == string::npos ? string::npos : end - start));
		if(end == string::npos)
			break;
		start = end + 1;
	}
	float text_w = 0.0f;
	for(auto &line : lines)
		text_w = max(text_w, float(font.evalExtents(line).width()));
	float line_h = float(font.lineHeight());
	float pad_x = 7.0f;
	float pad_y = 4.0f;
	float box_w = text_w + pad_x * 2.0f;
	float box_h = max(20.0f, line_h * lines.size() + pad_y * 2.0f);

	float x = floor(anchor_rect.center().x - box_w * 0.5f);
	if(clamp_max_x > clamp_min_x + box_w)
		x = clamp(x, clamp_min_x, clamp_max_x - box_w);
	float y = floor(anchor_rect.y() - box_h - 6.0f);
	FRect box(x, y, x + box_w, y + box_h);

	out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	out.addFilledRect(box, FColor(0.02f, 0.07f, 0.02f, 0.94f * alpha));
	out.addRect(box, FColor(0.24f, 0.78f, 0.28f, 0.96f * alpha));
	float ty = box.y() + (box_h - line_h * lines.size()) * 0.5f;
	for(auto &line : lines) {
		FRect line_rect(box.x(), ty, box.ex(), ty + line_h);
		res::drawText(font, out, line_rect,
				  {Color(145, 245, 145, (u8)(255 * alpha)), Color(0, 0, 0, (u8)(255 * alpha)),
				   HAlign::center, VAlign::center},
				  line);
		ty += line_h;
	}
	out.setMaterial({});
}

void HudButton::onUpdate(double time_diff) {
	animateValue(m_enabled_time, time_diff * m_anim_speed, m_is_enabled);
	animateValue(m_greyed_time, time_diff * m_anim_speed, m_is_greyed);
	animateValue(m_highlighted_time, time_diff * m_anim_speed, m_is_highlighted);
	m_highlighted_time = max(m_highlighted_time, m_enabled_time);
}

void HudButton::onDraw(Canvas2D &out) const {
	FRect rect = this->rect();

	if(!m_retail_up_tex.empty()) {
		bool pressed = retailTexturePressed();
		FColor tint = m_is_greyed ? FColor(0.55f, 0.55f, 0.55f, alpha()) :
									FColor(1.0f, 1.0f, 1.0f, alpha());
		float2 bar_size(240.0f, 40.0f);
		if(!m_retail_back_tex.empty()) {
			if(auto back_tex = res::getGuiTexture(m_retail_back_tex.c_str())) {
				out.setMaterial({back_tex, IColor(tint), SimpleBlendingMode::normal});
				out.addFilledRect(rect);
				bar_size = float2(back_tex->size2D());
			}
		}
		const char *state_tex = (pressed && !m_retail_dn_tex.empty()) ? m_retail_dn_tex.c_str() :
																		m_retail_up_tex.c_str();
		if(auto tex = res::getGuiTexture(state_tex)) {
			out.setMaterial({tex, IColor(tint), SimpleBlendingMode::normal});
			if(m_retail_big_bar) {
				// Retail btn/big/1..10 is 240x40 (btn/big/Up 43x35, Dn 43x36), btn/med/N with its
				// med/up, med/dn LED likewise: the LED is anchored at (0,0) in bar pixels
				float led_w = rect.width() * (float(tex->size2D().x) / bar_size.x);
				float led_h = rect.height() * (float(tex->size2D().y) / bar_size.y);
				out.addFilledRect(FRect(rect.x(), rect.y(), rect.x() + led_w, rect.y() + led_h));
			} else {
				out.addFilledRect(rect);
			}
		}
		out.setMaterial({});
		if(!m_label.empty() && m_label_style != HudLabelStyle::disabled) {
			if(m_retail_big_bar) {
				const auto &bf = res::getFont("transformers_20");
				bool small_plate = m_retail_back_tex.starts_with("btn/small/");
				float label_x = small_plate ? 32.0f / 125.0f : 0.21f;
				FRect text_rect(rect.x() + rect.width() * label_x, rect.y() + (small_plate ? -2.0f : 1.0f),
								rect.ex() - 6.0f, rect.ey());
				Color gold = m_is_greyed ? Color(140, 140, 140, (u8)(alpha() * 255)) :
										   Color(255, 200, 0, (u8)(alpha() * 255));
				if(!m_is_greyed && m_retail_label_color)
					gold = Color(*m_retail_label_color, u8(alpha() * 255));
				Color shadow = small_plate && res::retailFonts() ? ColorId::transparent : textShadowColor();
				res::drawText(bf, out, text_rect, {gold, shadow, HAlign::left, VAlign::center},
						m_label);
			} else {
				Color label_col =
					m_is_greyed ? Color(140, 140, 140, (u8)(alpha() * 255)) :
					pressed		? Color(255, 220, 90, (u8)(alpha() * 255)) :
								  Color(225, 215, 190, (u8)(alpha() * 255));
				if(!m_is_greyed && m_retail_label_color)
					label_col = Color(*m_retail_label_color, u8(alpha() * 255));
				res::drawText(*m_font, out, rect,
							 {label_col, textShadowColor(), HAlign::center, VAlign::center},
							 m_label);
			}
		}
		return;
	}

	if(m_icon_id) {
		const auto &info = s_icons[*m_icon_id];
		bool pressed = m_is_enabled || m_highlighted_time > 0.5f;
		PVImageView retail_tex = res::getGuiTexture(pressed ? info.dn_tex : info.up_tex);
		if(retail_tex) {
			FColor tint = m_is_greyed ? FColor(0.55f, 0.55f, 0.55f, alpha()) :
										mulAlpha(m_icon_tint, alpha());
			out.setMaterial({retail_tex, IColor(tint), SimpleBlendingMode::normal});
			out.addFilledRect(rect);
			if(m_icon_id == HudIcon::close) {
				res::drawText(*m_font, out, rect,
							 {textColor(true), textShadowColor(), HAlign::center, VAlign::center},
							 "X");
			}
			out.setMaterial({});
			return;
		}
	}

	out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	out.addFilledRect(rect, (FColor)backgroundColor());

	Color border_color = borderColor();
	float border_offset = m_button_style == HudButtonStyle::small ? 2.5f : 5.0f;
	float offset = lerp(border_offset, 0.0f, m_highlighted_time);
	drawBorder(out, rect, border_color, float2(offset, offset), 20.0f);

	if(!m_label.empty() && m_label_style != HudLabelStyle::disabled) {
		auto halign = m_label_style == HudLabelStyle::left	 ? HAlign::left :
					  m_label_style == HudLabelStyle::center ? HAlign::center :
															   HAlign::right;
		FRect font_rect = rect.inset(float2(layer_spacing, 0.0f));
		res::drawText(*m_font, out, font_rect, {textColor(), textShadowColor(), halign, VAlign::center},
					 m_label);
	}

	if(!m_retail_up_tex.empty()) {
		bool pressed = m_is_enabled || m_highlighted_time > 0.5f;
		FColor tint = m_is_greyed ? FColor(0.55f, 0.55f, 0.55f, alpha()) :
									FColor(1.0f, 1.0f, 1.0f, alpha());
		float2 bar_size(240.0f, 40.0f);
		if(!m_retail_back_tex.empty()) {
			if(auto back_tex = res::getGuiTexture(m_retail_back_tex.c_str())) {
				out.setMaterial({back_tex, IColor(tint), SimpleBlendingMode::normal});
				out.addFilledRect(rect);
				bar_size = float2(back_tex->size2D());
			}
		}
		const char *state_tex = (pressed && !m_retail_dn_tex.empty()) ? m_retail_dn_tex.c_str() :
																		m_retail_up_tex.c_str();
		if(auto tex = res::getGuiTexture(state_tex)) {
			out.setMaterial({tex, IColor(tint), SimpleBlendingMode::normal});
			if(m_retail_big_bar) {
				// Retail btn/big/1..10 is 240x40 (btn/big/Up 43x35, Dn 43x36), btn/med/N with its
				// med/up, med/dn LED likewise: the LED is anchored at (0,0) in bar pixels
				float led_w = rect.width() * (float(tex->size2D().x) / bar_size.x);
				float led_h = rect.height() * (float(tex->size2D().y) / bar_size.y);
				out.addFilledRect(FRect(rect.x(), rect.y(), rect.x() + led_w, rect.y() + led_h));
			} else {
				out.addFilledRect(rect);
			}
		}
		out.setMaterial({});
		if(!m_label.empty() && m_label_style != HudLabelStyle::disabled) {
			if(m_retail_big_bar) {
				const auto &bf = res::getFont("transformers_20");
				bool small_plate = m_retail_back_tex.starts_with("btn/small/");
				float label_x = small_plate ? 32.0f / 125.0f : 0.21f;
				FRect text_rect(rect.x() + rect.width() * label_x, rect.y() + (small_plate ? -2.0f : 1.0f),
								rect.ex() - 6.0f, rect.ey());
				Color gold = m_is_greyed ? Color(140, 140, 140, (u8)(alpha() * 255)) :
										   Color(255, 200, 0, (u8)(alpha() * 255));
				if(!m_is_greyed && m_retail_label_color)
					gold = Color(*m_retail_label_color, u8(alpha() * 255));
				Color shadow = small_plate && res::retailFonts() ? ColorId::transparent : textShadowColor();
				res::drawText(bf, out, text_rect, {gold, shadow, HAlign::left, VAlign::center},
						m_label);
			} else {
				Color label_col =
					m_is_greyed ? Color(140, 140, 140, (u8)(alpha() * 255)) :
					pressed		? Color(255, 220, 90, (u8)(alpha() * 255)) :
								  Color(225, 215, 190, (u8)(alpha() * 255));
				res::drawText(*m_font, out, rect,
							 {label_col, textShadowColor(), HAlign::center, VAlign::center},
							 m_label);
			}
		}
		return;
	}

	if(m_icon_id) {
		out.setMaterial({m_icons_tex, textColor(), SimpleBlendingMode::normal});
		out.addFilledRect(rect, s_icons[*m_icon_id].uv_rect);
	}
	out.setMaterial({});
}

bool HudButton::onInput(const InputEvent &event) {
	if(event.isMouseOverEvent())
		m_is_highlighted = isMouseOver(event);

	if(isGreyed())
		return false;

	if((event.mouseButtonDown(InputButton::left) && isMouseOver(event)) ||
	   (m_accelerator && event.keyDown(m_accelerator))) {
		onClick();
		return true;
	}

	return false;
}

void HudButton::onClick() {
	playSound(m_click_sound);
	handleEvent(this, HudEvent::button_clicked, m_id);
}

Color HudButton::textColor(bool force_enabled) const {
	auto fcolor = lerp((FColor)Color(m_style.enabled_color, 160), FColor(m_style.enabled_color),
					   force_enabled ? 1.0f : m_enabled_time);
	fcolor.a *= alpha();
	return (Color)fcolor;
}

Color HudButton::textShadowColor() const { return (Color)mulAlpha(ColorId::black, alpha()); }

Color HudButton::backgroundColor() const {
	Color color(m_style.back_color, (int)(alpha() * 127));
	return (Color)desaturate(color, m_greyed_time);
}

Color HudButton::borderColor() const {
	u8 border_alpha =
		clamp((int)(255 * alpha() * (0.3f + 0.7f * m_enabled_time * m_highlighted_time)), 0, 255);
	Color color(m_style.border_color, border_alpha);
	return (Color)desaturate(color, m_greyed_time);
}

void HudButton::setHighlighted(bool is_highlighted, bool animate) {
	m_is_highlighted = is_highlighted;
	if(!animate)
		m_highlighted_time = m_is_highlighted ? 1.0f : 0.0f;
}

void HudButton::setEnabled(bool is_enabled, bool animate) {
	m_is_enabled = is_enabled;
	if(!animate)
		m_enabled_time = m_is_enabled ? 1.0f : 0.0f;
}

void HudButton::setGreyed(bool is_greyed, bool animate) {
	m_is_greyed = is_greyed;
	if(!animate)
		m_greyed_time = m_is_greyed ? 1.0f : 0.0f;
}

HudClickButton::HudClickButton(const FRect &target_rect, int id)
	: HudButton(target_rect, id), m_is_accelerator(false) {}

bool HudClickButton::onInput(const InputEvent &event) {
	if(event.isMouseOverEvent())
		m_is_highlighted = isMouseOver(event);

	if(isEnabled()) {
		if(event.mouseButtonUp(InputButton::left) && !m_is_accelerator) {
			setEnabled(false);
			return true;
		}
		if(m_accelerator && event.keyUp(m_accelerator) && m_is_accelerator) {
			m_is_accelerator = false;
			setEnabled(false);
			return true;
		}
	} else if(!isGreyed()) {
		m_is_accelerator = m_accelerator && event.keyDown(m_accelerator);
		if(m_is_accelerator || (event.mouseButtonDown(InputButton::left) && isMouseOver(event))) {
			setEnabled(true);
			onClick();
			return true;
		}
	}

	return false;
}

HudToggleButton::HudToggleButton(const FRect &target_rect, int id) : HudButton(target_rect, id) {}

bool HudToggleButton::onInput(const InputEvent &event) {
	if(event.isMouseOverEvent())
		m_is_highlighted = isMouseOver(event);

	if(isGreyed())
		return false;

	if((event.mouseButtonDown(InputButton::left) && isMouseOver(event)) ||
	   (m_accelerator && event.keyDown(m_accelerator))) {
		setEnabled(!isEnabled());
		onClick();
		return true;
	}

	return false;
}

HudRadioButton::HudRadioButton(const FRect &target_rect, int id, int group_id)
	: HudButton(target_rect, id), m_group_id(group_id) {}

bool HudRadioButton::onInput(const InputEvent &event) {
	if(event.isMouseOverEvent())
		m_is_highlighted = isMouseOver(event);

	if(isGreyed())
		return false;

	bool clicked = (event.mouseButtonDown(InputButton::left) && isMouseOver(event)) ||
				   (m_accelerator && event.keyDown(m_accelerator));
	if(clicked && !isEnabled()) {
		setEnabled(true);

		if(parent()) {
			const vector<PHudWidget> &children = parent()->children();
			for(auto &child : children) {
				HudRadioButton *radio = dynamic_cast<HudRadioButton *>(child.get());
				if(radio && radio != this && radio->m_group_id == m_group_id)
					radio->setEnabled(false);
			}
		}

		onClick();
		return true;
	}

	return false;
}

}
