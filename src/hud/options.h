// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "hud/layer.h"

namespace hud {

class HudOptions : public HudLayer {
  public:
	enum class Page { menu, quick_keys, options };

	HudOptions(const FRect &target_rect);
	~HudOptions() {}

	void setVisible(bool is_visible, bool animate = true) override;
	void setPage(Page page);
	Page page() const { return m_page; }

	static uint32_t keybindRevision();

  protected:
	void onDraw(Canvas2D &) const override;
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void refreshVolumeLabels();
	void refreshKeybindLabel();
	void updatePageVisibility();

	Page m_page = Page::menu;
	int m_opt_tab = 0; // 0=Game, 1=Display, 2=Sound
	FRect m_menu_rect;
	FRect m_options_rect;

	// Retail 6-bar in-game MENU buttons
	PHudButton m_btn_quick_keys;
	PHudButton m_btn_save_game;
	PHudButton m_btn_load_game;
	PHudButton m_btn_options;
	PHudButton m_btn_exit_main;
	PHudButton m_btn_done;

	// Back button shared by quick_keys and options sub-pages
	PHudButton m_btn_back;

	// Retail 3-tab Options header & footer buttons
	PHudButton m_tab_game;
	PHudButton m_tab_display;
	PHudButton m_tab_sound;
	PHudButton m_btn_opt_default;
	PHudButton m_btn_opt_done;
	PHudButton m_btn_opt_cancel;
	PHudButton m_btn_difficulty;
	PHudButton m_btn_tough_guy;

	// Options sub-page controls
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

	int m_selected_action = 0;
	bool m_awaiting_keybind = false;
};

}
