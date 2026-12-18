// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail popup windows built on ui::Window (catalogue §4c / §4d).

#pragma once

#include "ui/button.h"
#include "ui/edit_box.h"
#include "ui/window.h"

namespace io {

// gui/back/input_single.zar (330x175): title plate, prompt on the steel strip, black text
// well, DONE / CANCEL. Closes with 1 (DONE / Enter) or 0 (CANCEL / Esc); text() holds the
// edited string. Used for CharCreate NAME (charCreate_nameTitle / charCreate_nameSub).
class InputSingleDialog : public ui::Window {
  public:
	static constexpr int width_px = 330, height_px = 175;

	InputSingleDialog(int2 center, const string &title, const string &prompt,
					  const string &initial, int max_len);
	const char *typeName() const override { return "InputSingleDialog"; }

	string text() const;
	bool onEvent(const ui::Event &) override;
	void process(const InputState &) override;
	void drawContents(Canvas2D &) const override;

  private:
	string m_title, m_prompt;
	ui::PEditBox m_edit;
};

using PInputSingleDialog = shared_ptr<InputSingleDialog>;

}
