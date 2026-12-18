// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "io/retail_dialogs.h"

#include "res_manager.h"
#include "sys/locale.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace io {

namespace {
	// Measured on input_single.zar: title plate (39,18)-(291,52), steel strip (18,65)-(310,95),
	// black text well (24,97)-(304,114), empty brass area below for the buttons.
	const IRect s_title_rect(39, 18, 291, 52);
	const IRect s_prompt_rect(26, 66, 304, 95);
	const IRect s_edit_rect(24, 96, 304, 115);
}

InputSingleDialog::InputSingleDialog(int2 center, const string &title, const string &prompt,
									 const string &initial, int max_len)
	: Window(IRect(center - int2(width_px, height_px) / 2,
				   center - int2(width_px, height_px) / 2 + int2(width_px, height_px))),
	  m_title(title),
	  m_prompt(prompt) {
	if(auto back = res::getGuiTexture("back/input_single"))
		setBackground(back);
	else
		setBackgroundColor(FColor(0.25f, 0.2f, 0.12f, 0.98f));
	m_edit = make_shared<ui::EditBox>(s_edit_rect, max_len, "", FColor(0.0f, 0.0f, 0.0f, 0.0f));
	m_edit->setText(toUTF32Checked(initial));
	attach(m_edit);
	attach(make_shared<ui::Button>(IRect(30, 128, 155, 154),
								   locale::get("genericGui_done", "DONE"), 1));
	attach(make_shared<ui::Button>(IRect(175, 128, 300, 154),
								   locale::get("genericGui_cancel", "CANCEL"), 0));
	m_edit->startEditing();
}

string InputSingleDialog::text() const { return toUTF8Checked(m_edit->text()); }

bool InputSingleDialog::onEvent(const ui::Event &ev) {
	if(ev.type == ui::Event::button_clicked && ev.source != m_edit.get()) {
		close(ev.value == 1 ? 1 : 0);
		return true;
	}
	if(ev.type == ui::Event::text_modified && ev.source == m_edit.get()) {
		close(1); // Enter in the text well = DONE
		return true;
	}
	if(ev.type == ui::Event::escape) {
		close(0);
		return true;
	}
	return false;
}

void InputSingleDialog::process(const InputState &state) {
	// Esc = CANCEL even while the text well is editing (the EditBox would otherwise swallow it)
	if(state.isKeyDown(InputKey::esc)) {
		close(0);
		return;
	}
	Window::process(state);
}

void InputSingleDialog::drawContents(Canvas2D &out) const {
	auto &font = res::getFont("liberation_16");
	font.draw(out, FRect(s_title_rect),
			  {Color(196, 160, 40), ColorId::black, HAlign::center, VAlign::center}, m_title);
	font.draw(out, FRect(s_prompt_rect),
			  {Color(230, 230, 220), ColorId::black, HAlign::left, VAlign::center}, m_prompt);
}

}
