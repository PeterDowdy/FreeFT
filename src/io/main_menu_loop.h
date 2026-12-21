// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "hud/layer.h"
#include "hud/mp_lobby.h"
#include "io/loop.h"
#include "io/video_player.h"
#include "net/server.h"
#include "ui/loading_bar.h"
#include "ui/window.h"
#include <future>

namespace io {

class MainMenuLoop : public ui::Window, public Loop {
  public:
	MainMenuLoop(GfxDevice &);
	~MainMenuLoop();

	void stopMusic();
	void startMusic();

  private:
	bool onTick(double) override;
	bool onEvent(const ui::Event &ev) override;
	void onDraw(Canvas2D &) override;
	void onTransitionFinished() override;
	void launchMap(const string &map_name, bool fresh_campaign);
	void launchNewCampaign();
	void openCharCreate(int premade_idx);
	void launchFirstMission();
	void launchSavedSlot(const string &slot_name);
	void playIntroMovie(bool start_campaign_after, const char *movie = "intro.bik");
	void rebuildMenuButtons();
	void setMenuButtonsVisible(bool visible);

	enum class MenuPage { root, single_player, tutorials };
	MenuPage m_menu_page = MenuPage::root;
	bool m_intro_starts_campaign = false;
	vector<string> m_intro_queue; // movies after the current one (intro.bik -> ss00.bik)

	void drawMenuCursor(Canvas2D &) const;
	GfxDevice &m_gfx_device;
	vector<ui::PImageButton> m_menu_buttons;

	ui::PMessageBox m_message_box;
	ui::PFileDialog m_file_dialog;
	ui::PWindow m_options_dialog;
	ui::PWindow m_select_char_dialog;
	ui::PWindow m_char_create_dialog;
	// MP squad builder Create Char. / Edit Char. (CharCreate in MP mode) and its target slot
	ui::PWindow m_mp_char_create;
	int m_mp_char_slot = -1;
	void openMpCharCreate(int slot, const game::CustomSoldierDef &def);
	ui::PWindow m_credits_dialog;
	ui::PWindow m_load_dialog;
	vector<string> m_load_slots;

	hud::PMultiPlayerMenu m_multi_menu;
	hud::MpLobbyState m_mp_lobby_state;
	//	hud::PSinglePlayerMenu m_single_menu;
	//	hud::PServerMenu m_server_menu;
	hud::PHudLayer m_sub_menu;

	enum Mode {
		mode_normal,
		mode_transitioning,
		mode_intro_video,
		mode_starting_multi,
		mode_loading,
		mode_dialog,
		mode_quitting,
	} m_mode,
		m_next_mode;

	audio::PPlayback m_music;
	VideoPlayer m_intro_video;

	PVImageView m_back;
	IRect m_back_rect;

	std::future<game::PWorld> m_future_world;
	net::PClient m_client;
	net::PServer m_server;
	PLoop m_sub_loop;
	ui::LoadingBar m_loading;

	double m_blend_time;
	double m_start_music_time;
	bool m_loaded_from_save = false;
	bool m_esc_blocked = false; // Esc consumed by a dialog popup, until released
};

}
