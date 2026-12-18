// This file is part of FreeFT. See license.txt for details.
//
// Retail HOST / server-options flow (catalogue §6.1-6.3): server name, password, max clients,
// mission (the map header fixes the game type) and the optionsNet_* server options.

#pragma once

#include "hud/layer.h"
#include "net/server.h"

namespace hud {

class HostSetupDialog : public HudLayer {
  public:
	HostSetupDialog(const FRect &rect, int2 window_size, const string &player_name,
					const string &password);
	~HostSetupDialog();

	float backAlpha() const override;

	// True once OK was pressed; config() then holds the server to start
	bool accepted() const { return m_accepted; }
	const net::ServerConfig &config() const { return m_config; }

  protected:
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onDraw(Canvas2D &) const override;

  private:
	enum Row {
		row_map,
		row_max_clients,
		row_squad,
		row_turn_based,
		row_los,
		row_time_of_day,
		row_friendly_fire,
		row_ap_regen,
		row_game_time,
		row_points_limit,
		row_game_points,
		row_num_games,
		row_respawning,
		row_respawn_delay,
		row_turn_time,
		row_squad_select,
		row_num_teams,
		row_custom_chars,
		row_allow_xp,
		row_team_observer,
		row_team_changes,
		row_bandwidth,
		row_count
	};

	void cycle(int row);
	string rowLabel(int row) const;
	void refreshLabels();
	void applyMapLimits();

	int2 m_window_size;
	net::ServerConfig m_config;
	int m_map_index = 0;
	bool m_accepted = false;

	PHudEditBox m_name_box;
	PHudEditBox m_password_box;
	vector<PHudButton> m_rows;
	PHudButton m_btn_ok;
	PHudButton m_btn_cancel;
};

using PHostSetupDialog = shared_ptr<HostSetupDialog>;

// Default server name: "<player> Server" (gui_text createServer default)
string defaultServerName(const string &player_name);

}
