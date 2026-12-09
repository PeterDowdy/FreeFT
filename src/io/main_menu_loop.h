// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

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
	void launchNewCampaign();
	void launchSavedSlot(const string &slot_name);

	GfxDevice &m_gfx_device;
	ui::PImageButton m_new_campaign;
	ui::PImageButton m_load_campaign;
	ui::PImageButton m_single_player;
	ui::PImageButton m_multi_player;
	ui::PImageButton m_create_server;
	ui::PImageButton m_options;
	ui::PImageButton m_credits;
	ui::PImageButton m_exit;

	ui::PFileDialog m_file_dialog;
	ui::PMessageBox m_message_box;
	ui::PWindow m_options_dialog;
	ui::PWindow m_load_dialog;
	ui::PWindow m_create_server_dialog;
	net::ServerConfig m_pending_server_config;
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
		mode_starting_single,
		mode_starting_multi,
		mode_starting_server,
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
};

}
