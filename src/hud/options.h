// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "hud/layer.h"

namespace hud {

class HudOptions : public HudLayer {
  public:
	HudOptions(const FRect &target_rect);
	~HudOptions() {}

  protected:
	bool onEvent(const HudEvent &) override;
	void refreshVolumeLabels();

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
	PHudButton m_exit_to_menu;
	PHudButton m_exit_to_system;
};

}
