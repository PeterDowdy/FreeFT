// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "ui/message_box.h"
#include "res_manager.h"
#include "ui/button.h"
#include "ui/text_box.h"

#include <fwk/gfx/canvas_2d.h>

namespace ui {

MessageBox::MessageBox(const IRect &rect, const char *message, MessageBoxMode mode)
	: Window(rect), m_mode(mode) {
	int w = width(), h = height();

	PTextBox text_box = make_shared<TextBox>(IRect(5, 5, w - 5, h - 30), message);
	text_box->setFont(WindowStyle::fonts[1]);
	attach(text_box);

	if(mode == MessageBoxMode::ok) {
		attach(make_shared<Button>(IRect(w / 2 - 40, h - 25, w / 2 + 40, h - 5), "ok", 0));
	} else {
		attach(make_shared<Button>(IRect(w / 2 - 50, h - 25, w / 2 - 2, h - 5),
								   mode == MessageBoxMode::yes_no ? "yes" : "ok", 1));
		attach(make_shared<Button>(IRect(w / 2 + 2, h - 25, w / 2 + 50, h - 5),
								   mode == MessageBoxMode::yes_no ? "no" : "cancel", 0));
	}
}

bool MessageBox::onEvent(const Event &event) {
	if(event.type == Event::button_clicked)
		close(event.value);
	else if(event.type == Event::escape)
		close(0);
	else
		return false;

	return true;
}

void MessageBox::drawContents(Canvas2D &out) const {
	FRect r(float2(0, 0), float2(rect().size()));
	if(auto back = res::getGuiTexture("back/Menu")) {
		out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(r);
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(r, FColor(0.03f, 0.05f, 0.03f, 0.30f));
		out.addRect(r, FColor(0.45f, 0.38f, 0.26f, 0.95f));
	} else {
		drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
	}
}

}
