// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "hud/layer.h"

namespace hud {

class HudOptions : public HudLayer {
  public:
	HudOptions(const FRect &target_rect);
	~HudOptions() {}

	static uint32_t keybindRevision();

  protected:
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void refreshVolumeLabels();
	void refreshKeybindLabel();

	PHudButton m_sfx_dec;
	PHudButton m_sfx_label;
	PHudButton m_sfx_inc;
	PHudButton m_music_dec;
	PHudButton m_music_label;
	PHudButton m_music_inc;
	PHudButton m_voice_dec;
	PHudButton m_voice_label;
	PHudButton m_voice_inc;
	PHudButton m_ambient_dec;
	PHudButton m_ambient_label;
	PHudButton m_ambient_inc;

	PHudButton m_kb_prev;
	PHudButton m_kb_label;
	PHudButton m_kb_next;
	PHudButton m_kb_rebind;
	PHudButton m_kb_reset;

	PHudButton m_exit_to_menu;
	PHudButton m_exit_to_system;

	int m_selected_action = 0;
	bool m_awaiting_keybind = false;
};

}
