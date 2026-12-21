// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#include "hud/prompt_dialog.h"

#include "hud/button.h"
#include "hud/edit_box.h"
#include "io/retail_widgets.h"
#include "res_manager.h"
#include "sys/locale.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

namespace {
	Color ma(Color c, float a) { return (Color)mulAlpha((FColor)c, a); }

	// btn/small plate with its LED (retail OK / CANCEL)
	class SmallPlate : public HudClickButton {
	  public:
		SmallPlate(const FRect &rect, string label) : HudClickButton(rect) {
			setLabel(std::move(label));
		}

	  protected:
		void onDraw(Canvas2D &out) const override {
			io::retail_ui::drawSmallButton(out, rect(), label(), isHighlighted() || isEnabled());
		}
	};

	// Green text in the art's black well; remembers whether Enter ended the editing
	class WellBox : public HudEditBox {
	  public:
		using HudEditBox::HudEditBox;
		Color textColor(bool = false) const override { return ma(Color(64, 255, 64), alpha()); }
		Color backgroundColor() const override { return Color(0, 0, 0, 0); }
		Color borderColor() const override { return Color(0, 0, 0, 0); }
		bool enter_pressed = false;

	  protected:
		void onUpdate(double time_diff) override {
			m_font = &res::getFont("liberation_16");
			HudEditBox::onUpdate(time_diff);
		}
		bool onInput(const InputEvent &event) override {
			if(isEnabled() && (event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)))
				enter_pressed = true;
			return HudEditBox::onInput(event);
		}
	};

	string loc(const char *key, const char *def) { return locale::get(key, def); }
}

// ---- JOIN "Requires Password:" (input_single.zar, r6_mpB_pwprompt) --------------------------

HudPromptDialog::HudPromptDialog(const FRect &rect, float2 box_pos, const string &title,
								 const string &label, int max_length, const string &value)
	: HudLayer(rect, HudLayer::slide_top), m_box_pos(box_pos), m_title(title), m_label(label) {
	m_visible_time = 0.0f;
	float2 box = box_pos - rect.min();
	// r6_mpB_pwprompt (box at 362,275 on the 1024x768 shot): the prompt on the steel strip
	// (glyphs from +25, 74), the black well at y 96..113, OK / CANCEL plates at y 133
	auto well = make_shared<WellBox>(FRect(box + float2(26, 96), box + float2(304, 114)),
									 max_length, HudEditBox::mode_normal);
	well->setText(value);
	m_edit_box = well;
	attach(m_edit_box);
	m_btn_ok = make_shared<SmallPlate>(FRect(box + float2(30, 133), box + float2(155, 157)),
									   loc("genericGui_ok", "OK"));
	m_btn_cancel = make_shared<SmallPlate>(FRect(box + float2(175, 133), box + float2(300, 157)),
										   loc("genericGui_cancel", "CANCEL"));
	m_btn_ok->setAccelerator(InputKey::enter);
	attach(m_btn_ok);
	attach(m_btn_cancel);
	// The field has the focus at once (R6.6 / R6.3: typing goes straight into it)
	m_edit_box->setInputFocus(true);
}

HudPromptDialog::~HudPromptDialog() = default;

float HudPromptDialog::backAlpha() const { return alpha() * 0.85f; }

string HudPromptDialog::text() const { return m_edit_box->text(); }

FRect HudPromptDialog::boxRect() const {
	float2 slide = rect().min() - targetRect().min();
	return FRect(m_box_pos + slide, m_box_pos + slide + float2(width, height));
}

bool HudPromptDialog::onInput(const InputEvent &event) {
	if(event.keyDown(InputKey::esc)) {
		setVisible(false);
		return true;
	}
	return false;
}

bool HudPromptDialog::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::text_modified && event.source == m_edit_box.get()) {
		auto *well = static_cast<WellBox *>(m_edit_box.get());
		if(well->enter_pressed) { // Enter in the field = OK
			well->enter_pressed = false;
			m_accepted = true;
			setVisible(false);
		}
		return true;
	}
	if(event.type != HudEvent::button_clicked)
		return false;
	if(event.source == m_btn_cancel.get()) {
		setVisible(false);
		return true;
	}
	if(event.source == m_btn_ok.get()) {
		m_accepted = true;
		setVisible(false);
		return true;
	}
	return false;
}

void HudPromptDialog::onDraw(Canvas2D &out) const {
	float a = alpha();
	FRect box = boxRect();
	io::retail_ui::drawGui(out, "back/input_single", box, FColor(1, 1, 1, a));
	out.setMaterial({});
	Color shadow = ma(Color(ColorId::black), a);
	// Title on the plate (39,18)-(291,52), the prompt on the strip, as the HOST box draws them
	res::getFont("transformers_30")
		.draw(out, FRect(box.min() + float2(39, 18), box.min() + float2(291, 52)),
			  {ma(Color(255, 200, 0), a), shadow, HAlign::center, VAlign::center}, m_title);
	res::getFont("liberation_24")
		.draw(out, FRect(box.min() + float2(25, 66), box.min() + float2(304, 95)),
			  {ma(Color(225, 200, 120), a), shadow, HAlign::left, VAlign::center}, m_label);
}

// ---- Network error box (Error.zar, r6_mpB_wrongpw) --------------------------------------------

HudErrorBox::HudErrorBox(const FRect &rect, float2 box_pos, const string &message)
	: HudLayer(rect, HudLayer::slide_top), m_box_pos(box_pos), m_message(message) {
	m_visible_time = 0.0f;
	float2 box = box_pos - rect.min();
	// r6_mpB_wrongpw (box at 311,238): one OK plate at (154,166)
	m_btn_ok = make_shared<SmallPlate>(FRect(box + float2(154, 166), box + float2(279, 190)),
									   loc("genericGui_ok", "OK"));
	m_btn_ok->setAccelerator(InputKey::enter);
	attach(m_btn_ok);
}

HudErrorBox::~HudErrorBox() = default;

float HudErrorBox::backAlpha() const { return alpha() * 0.85f; }

FRect HudErrorBox::boxRect() const {
	float2 slide = rect().min() - targetRect().min();
	return FRect(m_box_pos + slide, m_box_pos + slide + float2(width, height));
}

bool HudErrorBox::onInput(const InputEvent &event) {
	if(event.keyDown(InputKey::esc)) {
		setVisible(false);
		return true;
	}
	return false;
}

bool HudErrorBox::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::button_clicked && event.source == m_btn_ok.get()) {
		setVisible(false);
		return true;
	}
	return false;
}

void HudErrorBox::onDraw(Canvas2D &out) const {
	float a = alpha();
	FRect box = boxRect();
	io::retail_ui::drawGui(out, "back/Error", box, FColor(1, 1, 1, a));
	out.setMaterial({});
	// The text centred on x 200 in the CRT (20,30)-(382,118), orange (252,156,72), one line per
	// row (the world map's encounter box uses the same art)
	auto &font = res::getFont("liberation_16");
	FRect crt(box.min() + float2(20, 30), box.min() + float2(382, 118));
	string body = io::retail_ui::wrap(font, m_message, crt.width() - 8.0f);
	vector<string> lines(1);
	for(char c : body) {
		if(c == '\n')
			lines.emplace_back();
		else
			lines.back().push_back(c);
	}
	float line_h = font.lineHeight() + 1.0f;
	float y0 = std::floor(crt.center().y - line_h * lines.size() * 0.5f);
	for(int l = 0; l < (int)lines.size(); l++)
		res::drawText(font, out, FRect(crt.x(), y0 + l * line_h, crt.ex(), y0 + (l + 1) * line_h),
				  {ma(Color(252, 156, 72), a), ma(Color(ColorId::black), a), HAlign::center,
				   VAlign::top},
				  lines[l]);
}

}
