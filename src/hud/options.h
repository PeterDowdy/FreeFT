// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "hud/layer.h"
#include "sys/config.h"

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
	void applyAudioPreview(const Config &cfg);
	void refreshOptionLabels();
	void refreshKeybindLabel();
	void rebuildQuickKeys();
	void updatePageVisibility();

	Page m_page = Page::menu;
	int m_opt_tab = 0; // 0=Game, 1=Display, 2=Sound
	FRect m_menu_rect;
	FRect m_options_rect;

	// Transactional options editing state
	Config m_initial_config{"game"};
	Config m_pending_config{"game"};
	bool m_options_session_active = false;
	vector<string> m_quick_keys_lines; // "KEY\tDESC" rows or "#HEADER" (help.txt)
	int m_quick_keys_scroll = 0;

	// Retail 6-bar in-game MENU buttons
	PHudButton m_btn_quick_keys;
	PHudButton m_btn_save_game;
	PHudButton m_btn_load_game;
	PHudButton m_btn_options;
	PHudButton m_btn_exit_main;
	PHudButton m_btn_done;

	// Back button for quick_keys sub-page
	PHudButton m_btn_back;

	// Retail 3-tab Options header & footer buttons
	PHudButton m_tab_game;
	PHudButton m_tab_display;
	PHudButton m_tab_sound;
	PHudButton m_btn_opt_default;
	PHudButton m_btn_opt_done;
	PHudButton m_btn_opt_cancel;

	// Game tab: 8 retail riveted plate switches (2 cols x 4 rows)
	PHudButton m_btn_difficulty;
	PHudButton m_btn_message_flow;
	PHudButton m_btn_language_filter;
	PHudButton m_btn_violence_level;
	PHudButton m_btn_run_mode;
	PHudButton m_btn_formations;
	PHudButton m_btn_turn_based;
	PHudButton m_btn_fast_turn_based;

	// Display tab controls (Gamma, Scroll Speed, Tooltips + Keybinds)
	PHudButton m_gamma_dec;
	PHudButton m_gamma_label;
	PHudButton m_gamma_inc;
	PHudButton m_scroll_dec;
	PHudButton m_scroll_label;
	PHudButton m_scroll_inc;
	PHudButton m_btn_tooltips;

	PHudButton m_kb_prev;
	PHudButton m_kb_label;
	PHudButton m_kb_next;
	PHudButton m_kb_rebind;
	PHudButton m_kb_reset;

	// Sound tab: 6 retail volume slider rows
	PHudButton m_master_dec;
	PHudButton m_master_label;
	PHudButton m_master_inc;
	PHudButton m_sfx_dec;
	PHudButton m_sfx_label;
	PHudButton m_sfx_inc;
	PHudButton m_voice_dec;
	PHudButton m_voice_label;
	PHudButton m_voice_inc;
	PHudButton m_music_dec;
	PHudButton m_music_label;
	PHudButton m_music_inc;
	PHudButton m_movies_dec;
	PHudButton m_movies_label;
	PHudButton m_movies_inc;
	PHudButton m_ambient_dec;
	PHudButton m_ambient_label;
	PHudButton m_ambient_inc;

	int m_selected_action = 0;
	bool m_awaiting_keybind = false;
};

}
