// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "hud/host_setup.h"
#include "hud/layer.h"
#include "hud/mp_equip.h"
#include "hud/mp_lobby.h"
#include "hud/prompt_dialog.h"
#include "hud/squad_builder.h"
#include "net/base.h"

namespace hud {

class MultiPlayerMenu : public HudLayer {
  public:
	// True while connected (or connecting) to the server this menu started with HOST: its client
	// is the server's local admin (/start, /kick, /password; see ServerConfig::m_local_admin)
	static bool isLocalHost() { return s_local_host; }

	struct ServerInfo : public net::ServerStatusChunk {
		int ping;
		double last_seen = 0.0; // the list drops servers that stop answering (mp15)
	};

	MultiPlayerMenu(const FRect &rect, int2 window_size);
	~MultiPlayerMenu();

	float backAlpha() const override;

	bool isClientReady() const;
	net::PClient &&getClient();
	const MpLobbyState &lobbyState() const { return m_lobby_state; }
	MpLobbyState &lobbyState() { return m_lobby_state; }
	void openSquadBuilder();
	// Squad builder Create Char. / Edit Char.: the menu loop runs CharCreate and / or the review
	// sheet (MpCharSheetDialog) for it
	bool consumeCharCreateRequest(int &out_slot, game::CustomSoldierDef &out_def) {
		return m_squad_builder && m_squad_builder->consumeCharCreateRequest(out_slot, out_def);
	}
	void applyCreatedChar(int slot, const game::CustomSoldierDef &def) {
		if(m_squad_builder)
			m_squad_builder->applyCreatedChar(slot, def);
	}
	bool textFieldAt(float2 pos) const override;
	// JOIN password box / error box, drawn over the list by PopupOverlay
	void drawPopups(Canvas2D &) const;

  protected:
	class PopupOverlay;
	static inline bool s_local_host = false;
	void onUpdate(double time_diff) override;
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onDraw(Canvas2D &) const override;

	const string cellText(int server_id, int col_id) const;
	void setMessage(const string &, Color color);
	// Retail Network Configuration popups (R6.3), placed in the 800x600 frame
	void openJoinPrompt(const net::Address &);
	void openErrorBox(const string &message);
	void connectToAddress(const net::Address &address, bool as_host = false);

	void updateLobbyData();
	void updateGrid();
	void triggerLanScan();
	void hostLocalServer();
	void openHostSetup();
	void startHostedServer(const net::ServerConfig &);
	void rememberPlayer() const;
	void setMenuControlsVisible(bool visible);

	PHudGrid m_grid;
	vector<PHudButton> m_buttons;
	vector<ServerInfo> m_servers;
	net::PClient m_client;

	PHudEditBox m_nick_name;
	PHudEditBox m_password;
	PHudEditBox m_direct_address;
	PHudButton m_edit_char; // retail Edit Char. (Create Char. is button_squad_builder)

	string m_message;
	Color m_message_color;
	double m_message_time;

	bool m_please_refresh;
	bool m_waiting_for_refresh;
	bool m_waiting_to_connect;
	bool m_pending_host_connect;
	double m_last_refresh_time;
	double m_last_connect_time;
	double m_host_start_time;
	int2 m_window_size;

	MpLobbyState m_lobby_state;
	PSquadBuilderDialog m_squad_builder;
	PHostSetupDialog m_host_setup;
	// Retail JOIN "Requires Password:" prompt (Multi-take) for passworded servers
	PHudPromptDialog m_join_prompt;
	// Retail error box (back/Error): "Password was not correct", refused / failed joins
	PHudErrorBox m_error_box;
	std::unique_ptr<MpEquipScreen> m_mp_equip;
	net::Address m_join_address;
};

}
