// This file is part of FreeFT. See license.txt for details.

#include "hud/prompt_dialog.h"

#include "hud/button.h"
#include "hud/edit_box.h"

#include <fwk/gfx/canvas_2d.h>

namespace hud {

HudPromptDialog::HudPromptDialog(const FRect &rect, int2 window_size, const string &title,
								 const string &label, int max_length, const string &text)
	: HudLayer(rect, HudLayer::slide_top), m_window_size(window_size) {
	setTitle(title);
	setBackTexture("back/Multi");
	m_visible_time = 0.0f;

	const float sp = (float)layer_spacing;
	const float bh = 17.0f;
	const float top = topOffset() + sp * 2.0f;
	const float w = rect.width();

	m_edit_box = make_shared<HudEditBox>(FRect(float2(sp, top), float2(w - sp, top + bh)),
										 max_length, HudEditBox::mode_normal);
	m_edit_box->setButtonStyle(HudButtonStyle::small);
	m_edit_box->setLabel(label + " ");
	m_edit_box->setText(text);
	attach(m_edit_box);

	auto makeBtn = [&](const FRect &r, const string &btn_label) -> PHudButton {
		PHudButton btn = make_shared<HudClickButton>(r);
		btn->setButtonStyle(HudButtonStyle::small);
		btn->setLabel(btn_label);
		attach(btn);
		return btn;
	};
	float by = rect.height() - sp - bh;
	m_btn_cancel = makeBtn(FRect(float2(w - sp - 90, by), float2(w - sp, by + bh)), "CANCEL");
	m_btn_ok = makeBtn(FRect(float2(w - sp * 2 - 180, by), float2(w - sp * 2 - 90, by + bh)), "OK");
	m_btn_ok->setAccelerator(InputKey::enter);
}

HudPromptDialog::~HudPromptDialog() = default;

float HudPromptDialog::backAlpha() const { return alpha() * 0.85f; }

string HudPromptDialog::text() const { return m_edit_box->text(); }

bool HudPromptDialog::onInput(const InputEvent &event) {
	if(event.keyDown(InputKey::esc)) {
		setVisible(false);
		return true;
	}
	return false;
}

bool HudPromptDialog::onEvent(const HudEvent &event) {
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
	FRect back_quad((float2)m_window_size);
	out.addFilledRect(back_quad, mulAlpha(ColorId::black, m_visible_time * 0.75f));
	HudLayer::onDraw(out);
}

}
