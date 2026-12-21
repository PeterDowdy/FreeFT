// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.
//
// Retail HOST flow (catalogue §6.1-6.3) on the retail art:
// - page_host: the WCreateServerBox (gui/back/CreateServer, 330x329) over the Network
//   Configuration screen: HOST title, Server Name, Password (optional), Max Clients, OK / CANCEL.
// - page_options: the WGameOptionsWindow (gui/back/server_options, 800x600: title plate and
//   three column plates) with the mission and the optionsNet_* server options.
// In retail the mission and options are set later from game_setup (Mission ... / Options ...);
// a FreeFT server reads them once at start, so they are picked here before the server starts.

#pragma once

#include "hud/layer.h"
#include "net/server.h"

namespace hud {

class HostSetupDialog : public HudLayer {
  public:
	// `rect` is the whole window; the dialogs are centred in it
	HostSetupDialog(const FRect &rect, int2 window_size, const string &player_name,
					const string &password);
	enum Page { page_host, page_options };
	// In-game game_setup (Host ... / Options ...): one page of the running server's settings;
	// OK on that page accepts, CANCEL / Esc closes. The mission is not changed here (the
	// game_setup Mission ... chooser picks it).
	HostSetupDialog(const FRect &rect, int2 window_size, const net::ServerConfig &config,
					Page page);
	~HostSetupDialog();

	float backAlpha() const override;

	// True once OK was pressed on the options page; config() then holds the server to start
	bool accepted() const { return m_accepted; }
	const net::ServerConfig &config() const { return m_config; }
	bool onOptionsPage() const { return m_page == page_options; }
	// game_setup info box lines (label, value) for a server config
	static vector<pair<string, string>> infoLines(const net::ServerConfig &);

  protected:
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onDraw(Canvas2D &) const override;

  private:
	enum Row {
		row_map,
		row_turn_based,
		row_los,
		row_bandwidth,
		row_game_points,
		row_time_of_day,
		row_friendly_fire,
		row_ap_regen,
		row_team_observer,
		row_allow_xp,
		row_custom_chars,
		row_squad,
		row_num_games,
		row_respawning,
		row_respawn_delay,
		row_turn_time,
		row_game_time,
		row_points_limit,
		row_squad_select,
		row_count
	};

	void setPage(Page);
	void cycle(int row, int dir);
	string rowLabel(int row) const;
	string rowValue(int row) const;
	static string optionLabel(int row, const net::ServerConfig &);
	static string optionValue(int row, const net::ServerConfig &);
	void applyMapLimits();
	void setDefaults();
	FRect hostArt() const;
	FRect optionsArt() const;

	int2 m_window_size;
	net::ServerConfig m_config;
	int m_map_index = 0;
	bool m_accepted = false;
	bool m_single_page = false;
	Page m_page = page_host;

	PHudEditBox m_name_box, m_password_box, m_max_clients_box;
	PHudButton m_btn_ok, m_btn_cancel;
	vector<PHudButton> m_rows;
	PHudButton m_btn_opt_ok, m_btn_opt_cancel, m_btn_opt_default;
};

using PHostSetupDialog = shared_ptr<HostSetupDialog>;

// Default server name: "<player> Server" (gui_text multiplayerHostNameAppend)
string defaultServerName(const string &player_name);

}
