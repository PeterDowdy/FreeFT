// This file is part of FreeFT. See license.txt for details.
//
// Small retail text-prompt popup: a title, one labelled edit field and OK / CANCEL. Used for the
// MP JOIN password prompt (gui_text multiplayerJoinTitle / multiplayerJoinPassword, the retail
// "Multi-take" screen) and CHANGE PASSWORD (multiplayerPCTitle / multiplayerPCNew).

#pragma once

#include "hud/layer.h"

namespace hud {

class HudPromptDialog : public HudLayer {
  public:
	HudPromptDialog(const FRect &rect, int2 window_size, const string &title, const string &label,
					int max_length, const string &text = {});
	~HudPromptDialog();

	float backAlpha() const override;

	// True once OK (or Enter) was pressed; text() then holds the entered value
	bool accepted() const { return m_accepted; }
	string text() const;

  protected:
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onDraw(Canvas2D &) const override;

  private:
	int2 m_window_size;
	PHudEditBox m_edit_box;
	PHudButton m_btn_ok, m_btn_cancel;
	bool m_accepted = false;
};

using PHudPromptDialog = shared_ptr<HudPromptDialog>;

}
