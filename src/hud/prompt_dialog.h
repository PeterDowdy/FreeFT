// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.
//
// Retail popups of the Network Configuration screen (retail_lab R6.3, mp15):
// - HudPromptDialog: the JOIN "Requires Password:" box (gui_text multiplayerJoinTitle /
//   multiplayerJoinPassword) on gui/back/input_single (330x175): title on the plate, the prompt
//   on the steel strip, a black edit well, OK / CANCEL btn/small plates (r6_mpB_pwprompt).
// - HudErrorBox: the network error box on gui/back/Error (402x199): the message centred in
//   orange (252,156,72) in the CRT, one OK plate (r6_mpB_wrongpw "Password was not correct").

#pragma once

#include "hud/layer.h"

namespace hud {

class HudPromptDialog : public HudLayer {
  public:
	// `rect` is the whole window; `box_pos` the box's top-left corner in it
	HudPromptDialog(const FRect &rect, float2 box_pos, const string &title, const string &label,
					int max_length, const string &text = {});
	~HudPromptDialog();

	float backAlpha() const override;

	// True once OK (or Enter) was pressed; text() then holds the entered value
	bool accepted() const { return m_accepted; }
	string text() const;

	static constexpr float width = 330.0f, height = 175.0f;

  protected:
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onDraw(Canvas2D &) const override;

  private:
	FRect boxRect() const;

	float2 m_box_pos;
	string m_title, m_label;
	PHudEditBox m_edit_box;
	PHudButton m_btn_ok, m_btn_cancel;
	bool m_accepted = false;
};

using PHudPromptDialog = shared_ptr<HudPromptDialog>;

class HudErrorBox : public HudLayer {
  public:
	HudErrorBox(const FRect &rect, float2 box_pos, const string &message);
	~HudErrorBox();

	float backAlpha() const override;
	const string &message() const { return m_message; }

	static constexpr float width = 402.0f, height = 199.0f;

  protected:
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onDraw(Canvas2D &) const override;

  private:
	FRect boxRect() const;

	float2 m_box_pos;
	string m_message;
	PHudButton m_btn_ok;
};

using PHudErrorBox = shared_ptr<HudErrorBox>;

}
