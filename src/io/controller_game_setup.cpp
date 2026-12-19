// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// MP game setup screen (catalogue §4d.12): retail gui/back/game_setup.zar (800x600) with the
// gui_text gameSetup* strings: the local player's Team: (with a lamp in the player's colour) and
// Player: drop-downs, the Name / Player / Team list (a check mark in the player's colour when
// ready, the host always; the Player pick and a colour bar + Team pick under each name; r5_mpB2,
// r5_mp_team), Chat: (dot + name + text lines), the game info box, Kick (confirm_kick WarningBox),
// Ready, Start Game and Leave Game, and for the host Mission ... / Options ... / Host ....
//
// Retail flow (BOS.exe 0x637cf0 / 0x638000): game_setup is the lobby before every game and the
// players return to it after the end screen; a player who joins during a game sees it with
// game_setup_panel.zar (447x94 at (3,52), gameSetupWait1 / gameSetupWait2) until the game
// ends. FreeFT: a hosted server (DeathMatch::isHostedGame) waits in the lobby; the screen is
// shown while the server is in the lobby, while the local client waits, and after the end
// screen; it closes when the next game starts. It has no close button (the old DONE overlay
// button and the "/setup" chat command are gone).
//
// Widget positions are the WGameSetup ones from BOS.exe (wgame_setup.cpp): Kick (280,390),
// Mission ... (480,340), Options ... (480,370), Host ... (620,370), Start Game (508,443) for the
// host; for other players the ready_txt plate (466,443) and the Ready_Up / Ready_Dn switch
// (606,402); Leave Game (508,538); START GAME / LEAVE GAME are btn/big plates, and other
// players see none of the host's buttons. The Team: drop-down lists Auto-Select and the map's
// teams (/team auto, /team N); Player: lists Auto-Select only.
// Mission ... opens the mission chooser (retail WLoadMission 0x4c1340 on back/saveload:
// loadMission_loadTitle, folders, mission_folderPrevious, "<Cg>%s:<Cy> %s" info lines);
// Options ... the server_options page and Host ... the CreateServer box (WCreateServerBox,
// 0x48566d), both hud::HostSetupDialog pages. The changed settings go to the server
// (DeathMatchClient::sendGameSetup); Start Game reloads the mission with them.

#include "io/controller.h"
#include "io/retail_widgets.h"

#include "game/death_match.h"
#include "game/mp_options.h"
#include "game/mp_screens.h"
#include "game/world.h"
#include "hud/host_setup.h"
#include "hud/multi_player_menu.h"
#include "net/server.h"
#include "sys/gfx_device.h"
#include "sys/retail_markup.h"
#include "game/actor.h"
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

namespace io {

namespace {
	using namespace retail_ui;

	// Regions of back/game_setup.zar (800x600 pixels). Team: is the top field with the lamp in
	// the local player's colour, Player: the second one (r5_mpB2, r5_mp_team)
	const FRect s_gs_title(222.0f, 6.0f, 578.0f, 46.0f);
	const FRect s_gs_team_label(18.0f, 62.0f, 144.0f, 90.0f);
	const FRect s_gs_team_field(156.0f, 61.0f, 399.0f, 89.0f);
	const FRect s_gs_team_lamp(407.0f, 61.0f, 430.0f, 89.0f);
	const FRect s_gs_player_label(18.0f, 102.0f, 144.0f, 130.0f);
	const FRect s_gs_player_field(156.0f, 104.0f, 432.0f, 128.0f);
	// Drop-down list under the Team: / Player: field (r5_mp_team: 160..298 x 94..392, 16 px rows
	// from y 104)
	const FRect s_gs_dropdown(160.0f, 94.0f, 298.0f, 392.0f);
	const float s_gs_dropdown_row = 16.0f;
	const FRect s_gs_grid(26.0f, 164.0f, 404.0f, 402.0f);
	const FRect s_gs_chat_label(36.0f, 433.0f, 134.0f, 466.0f);
	const FRect s_gs_chat_field(142.0f, 438.0f, 412.0f, 466.0f);
	const FRect s_gs_chat_log(22.0f, 498.0f, 428.0f, 588.0f);
	const FRect s_gs_info(510.0f, 98.0f, 756.0f, 292.0f);
	const FRect s_gs_ready_plate(466.0f, 443.0f, 615.0f, 495.0f); // btn/ready_txt 149x52
	const FRect s_gs_ready_switch(606.0f, 402.0f, 800.0f, 535.0f); // btn/Ready_Up / Ready_Dn
	// Player list (r5_mpB2): header Name (41) / Player (156) / Team (286) centred on y 172 with a
	// green rule at 183 (33..405); each player is a 22 px entry from y 188: "check Name" and
	// below it the Player pick and the colour bar (263..281) + team pick, a rule under it
	const float s_gs_hdr_y = 172.0f, s_gs_rule_y = 183.0f, s_gs_list_top = 188.0f;
	const float s_gs_row_h = 22.0f;
	const int s_gs_rows = 9; // the last entry stays clear of Kick (280,390)
	const float s_gs_col_x[3] = {41.0f, 156.0f, 286.0f};

	enum GsButton { gs_kick, gs_mission, gs_options, gs_host, gs_start, gs_leave, gs_count };

	struct GsLayout {
		float2 origin;
		float scale = 1.0f;
		FRect map(const FRect &r) const { return FRect(origin + r.min() * scale, origin + r.max() * scale); }
	};

	GsLayout gsLayout(float2 vp) {
		GsLayout out;
		out.scale = min(1.0f, min(vp.x / 800.0f, vp.y / 600.0f));
		out.origin = (vp - float2(800.0f, 600.0f) * out.scale) * 0.5f;
		return out;
	}

	// btn/small (125x24) at the retail positions; START GAME / LEAVE GAME are btn/big plates
	// (240x40, r5_mp_team)
	FRect gsButtonRect(const GsLayout &l, int idx) {
		static const float2 pos[gs_count] = {{280, 390}, {480, 340}, {480, 370},
											 {620, 370}, {508, 443}, {508, 538}};
		bool big = idx == gs_start || idx == gs_leave;
		return l.map(FRect(pos[idx], pos[idx] + (big ? float2(240, 40) : float2(125, 24))));
	}

	void drawBigButton(Canvas2D &canvas, const FRect &r, const string &label, bool hover,
					   float scale) {
		if(!drawGui(canvas, "btn/big/1", r))
			drawSmallButton(canvas, r, label, hover);
		float led_w = r.width() * (43.0f / 240.0f);
		if(PVImageView led = res::getGuiTexture(hover ? "btn/big/Dn" : "btn/big/Up")) {
			float led_h = float(led->size2D().y) * scale;
			drawGui(canvas, hover ? "btn/big/Dn" : "btn/big/Up",
					FRect(r.x(), r.y(), r.x() + led_w, r.y() + led_h));
		}
		string up = label;
		for(char &c : up)
			c = (char)std::toupper((unsigned char)c);
		res::getFont(res::retailFonts() ? "bos_large" : "transformers_20")
			.draw(canvas, FRect(r.x() + led_w + 4.0f, r.y(), r.ex(), r.ey()),
				  {Color(230, 200, 75), ColorId::black, HAlign::center, VAlign::center}, up);
	}

	FRect gsRowRect(const GsLayout &l, int row) {
		float top = s_gs_list_top + row * s_gs_row_h;
		return l.map(FRect(35.0f, top, 392.0f, top + s_gs_row_h));
	}

	FRect gsDropdownRow(const GsLayout &l, int row) {
		float top = 104.0f + row * s_gs_dropdown_row;
		return l.map(FRect(s_gs_dropdown.x() + 4.0f, top, s_gs_dropdown.ex() - 4.0f,
						   top + s_gs_dropdown_row));
	}

	// game_setup_panel.zar (447x94) over the Player: / Team: rows
	const FRect s_gs_panel(3.0f, 52.0f, 450.0f, 146.0f);
	const float s_gs_info_lh = 11.0f; // r5_mpB2 info lines

	// Mission chooser on back/saveload.zar (800x600): title plate (53,31)-(303,64), list
	// (63,73)-(358,554), the paper (458,52)-(738,226) for the mission info, LOAD (463,411),
	// CANCEL (603,411)
	const FRect s_mc_title(53.0f, 31.0f, 303.0f, 64.0f);
	const FRect s_mc_list(63.0f, 73.0f, 358.0f, 554.0f);
	const FRect s_mc_info(462.0f, 56.0f, 736.0f, 224.0f);
	const float s_mc_row_h = 20.0f;
	FRect mcButtonRect(const GsLayout &l, int idx) {
		float x = idx == 0 ? 463.0f : 603.0f;
		return l.map(FRect(x, 411.0f, x + 125.0f, 435.0f));
	}
	int mcVisibleRows() { return int(s_mc_list.height() / s_mc_row_h); }

	string mapFolder(const string &file) {
		auto slash = file.find('/');
		return slash == string::npos ? string() : file.substr(0, slash);
	}
	string mapStem(const string &file) {
		string stem = file.substr(file.rfind('/') == string::npos ? 0 : file.rfind('/') + 1);
		if(stem.size() > 4 && stem.ends_with(".xml"))
			stem.resize(stem.size() - 4);
		return stem;
	}
	string missionLabel(const MpMapInfo &info) {
		string stem = mapStem(info.file);
		return info.name_key.empty() ? stem : text(info.name_key.c_str(), stem.c_str());
	}

	net::ServerConfig setupConfig(const MpGameSetup &setup) {
		net::ServerConfig cfg;
		cfg.applyGameSetup(setup);
		cfg.m_map_name = setup.map_name;
		return cfg;
	}

	string teamLabel(const DeathMatch &dm, const string &map_name, int client_id) {
		if(!dm.isTeamMode())
			return text("gameSetupNoTeam", "No Team");
		int team = dm.clientTeam(client_id);
		if(team < 0)
			return text("gameSetupNoTeam", "No Team");
		return mpTeamName(map_name, team);
	}
}

vector<Controller::GameSetupRow> Controller::gameSetupRows() const {
	vector<GameSetupRow> out;
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	if(!dm)
		return out;
	for(const auto &stat : dm->stats()) {
		GameSetupRow row;
		row.client_id = stat.client_id;
		row.name = stat.nick_name.empty() ? format("Player%", stat.client_id) : stat.nick_name;
		row.team_auto = dm->isClientTeamAuto(stat.client_id);
		row.team = row.team_auto ? text("gameSetupAutoSelect", "Auto-Select") :
								   teamLabel(*dm, string(m_world->mapName()), stat.client_id);
		row.ready = dm->isClientReady(stat.client_id);
		row.host = dm->isClientHost(stat.client_id);
		row.slot = (int)out.size();
		out.push_back(row);
	}
	return out;
}

bool Controller::gameSetupIsHost() const {
	// The menu's Host game, or the server's admin (local_admin) as the list shows it
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	return hud::MultiPlayerMenu::isLocalHost() ||
		   (dm && dm->isClientHost(dm->currentClientId()));
}

void Controller::openGameSetup() {
	if(!dynamic_cast<const DeathMatchClient *>(m_game_mode))
		return;
	m_game_setup.open = true;
	m_game_setup.text_mode = 0;
	m_game_setup.buf.clear();
	m_game_setup.dropdown = 0;
	m_game_setup.selected = m_game_mode->currentClientId();
	m_mp_chat_open = false;
}

void Controller::updateGameSetup(double time_diff) {
	auto *dm = dynamic_cast<DeathMatchClient *>(m_game_mode);
	if(!dm) {
		m_game_setup.open = false;
		return;
	}
	auto &gs = m_game_setup;
	int own = m_game_mode->currentClientId();
	bool waiting = dm->isClientWaiting(own);
	if(!dm->isMatchOver())
		m_mp_end_closed = false;
	else if(waiting)
		m_mp_end_closed = true; // a waiting player did not play: no end screen
	bool want = dm->hasJoined() && ((dm->isLobby() && !dm->isMatchOver()) || waiting ||
									(dm->isMatchOver() && m_mp_end_closed));
	if(want && !gs.open)
		openGameSetup();
	if(!want && gs.open) {
		gs.open = false;
		gs.mission_open = false;
		gs.dialog.reset();
	}

	if(gs.dialog) {
		gs.dialog->update(time_diff);
		if(!gs.dialog->isVisible() && !gs.dialog->isShowing()) {
			if(gs.dialog->accepted()) {
				MpGameSetup setup = gs.dialog->config().gameSetup();
				setup.map_name = dm->gameSetup().map_name;
				dm->sendGameSetup(setup);
			}
			gs.dialog.reset();
		}
	}
}

void Controller::sendGameSetupCommand(const string &cmd) {
	if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode))
		dm->sendChatMessage(cmd);
}

vector<pair<string, int>> Controller::missionChooserEntries() const {
	vector<pair<string, int>> out;
	const auto &maps = mpMapInfos();
	const string &folder = m_game_setup.mission_folder;
	if(folder.empty()) {
		vector<string> folders;
		for(const auto &info : maps) {
			string f = mapFolder(info.file);
			if(!f.empty() && !isOneOf(f, folders))
				folders.push_back(f);
		}
		std::sort(folders.begin(), folders.end());
		for(auto &f : folders)
			out.emplace_back(f, -1);
		for(int i = 0; i < (int)maps.size(); i++)
			if(mapFolder(maps[i].file).empty())
				out.emplace_back(missionLabel(maps[i]), i);
		return out;
	}
	out.emplace_back(text("mission_folderPrevious", "Previous"), -2);
	for(int i = 0; i < (int)maps.size(); i++)
		if(mapFolder(maps[i].file) == folder)
			out.emplace_back(missionLabel(maps[i]), i);
	return out;
}

bool Controller::handleMissionChooserInput(const InputEvent &event) {
	auto &gs = m_game_setup;
	auto *dm = dynamic_cast<DeathMatchClient *>(m_game_mode);
	float2 vp = float2(m_gfx_device.window_ref->size());
	GsLayout l = gsLayout(vp);
	auto entries = missionChooserEntries();
	int count = (int)entries.size();
	gs.mission_cursor = clamp(gs.mission_cursor, 0, max(0, count - 1));
	auto enterFolder = [&](const string &folder) {
		gs.mission_folder = folder;
		gs.mission_cursor = 0;
		gs.mission_scroll = 0;
	};
	auto activate = [&](bool load) {
		if(gs.mission_cursor >= count)
			return;
		int idx = entries[gs.mission_cursor].second;
		if(idx == -1) {
			enterFolder(entries[gs.mission_cursor].first);
		} else if(idx == -2) {
			enterFolder("");
		} else if(load && dm) {
			MpGameSetup setup = dm->gameSetup();
			setup.map_name = mpMapInfos()[idx].file;
			setup.game_mode = "auto"; // the mission's retail game type
			dm->sendGameSetup(setup);
			gs.mission_open = false;
		}
	};
	if(event.keyDown(InputKey::esc)) {
		gs.mission_open = false;
		return true;
	}
	if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) {
		activate(true);
		return true;
	}
	if(event.keyDownAuto(InputKey::up) || event.keyDownAuto(InputKey::down)) {
		gs.mission_cursor = clamp(gs.mission_cursor + (event.keyDownAuto(InputKey::up) ? -1 : 1),
								  0, max(0, count - 1));
		if(gs.mission_cursor < gs.mission_scroll)
			gs.mission_scroll = gs.mission_cursor;
		if(gs.mission_cursor >= gs.mission_scroll + mcVisibleRows())
			gs.mission_scroll = gs.mission_cursor - mcVisibleRows() + 1;
		return true;
	}
	if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
		gs.mission_scroll = clamp(gs.mission_scroll + (event.mouseWheel() > 0 ? -1 : 1), 0,
								  max(0, count - mcVisibleRows()));
		return true;
	}
	if(!event.mouseButtonDown(InputButton::left))
		return event.isMouseEvent() || event.isKeyEvent();
	float2 mp = float2(event.mousePos());
	FRect list = l.map(s_mc_list);
	if(inRect(mp, list)) {
		int row = gs.mission_scroll + int((mp.y - list.y()) / (s_mc_row_h * l.scale));
		if(row < count) {
			bool again = row == gs.mission_cursor; // a second click on the entry loads it
			gs.mission_cursor = row;
			if(again || entries[row].second < 0)
				activate(again);
		}
		return true;
	}
	if(inRect(mp, mcButtonRect(l, 0)))
		activate(true);
	else if(inRect(mp, mcButtonRect(l, 1)))
		gs.mission_open = false;
	return true;
}

bool Controller::handleGameSetupInput(const InputEvent &event) {
	if(!m_game_setup.open)
		return false;
	auto &gs = m_game_setup;
	auto *dm = dynamic_cast<DeathMatchClient *>(m_game_mode);
	if(!dm)
		return false;
	if(gs.dialog) {
		gs.dialog->handleInput(event);
		return true;
	}
	if(gs.mission_open)
		return handleMissionChooserInput(event);
	float2 vp = float2(m_gfx_device.window_ref->size());
	GsLayout l = gsLayout(vp);
	bool host = gameSetupIsHost();
	bool lobby = dm->isLobby();
	auto rows = gameSetupRows();
	const GameSetupRow *sel = nullptr;
	for(auto &row : rows)
		if(row.client_id == gs.selected)
			sel = &row;
	// The local client (also before its squad has spawned)
	int own_id = m_game_mode ? m_game_mode->currentClientId() : -1;

	// Chat field
	if(gs.text_mode != 0) {
		if(event.keyDown(InputKey::esc)) {
			gs.text_mode = 0;
			gs.buf.clear();
			return true;
		}
		if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) {
			if(!gs.buf.empty())
				sendGameSetupCommand(gs.buf);
			gs.text_mode = 0;
			gs.buf.clear();
			return true;
		}
		if(event.keyDownAuto(InputKey::backspace)) {
			if(!gs.buf.empty())
				gs.buf.pop_back();
			return true;
		}
		if(event.type() == InputEventType::key_char) {
			int ch = (int)event.keyChar();
			if(ch >= 32 && ch < 127 && (int)gs.buf.size() < 160)
				gs.buf.push_back((char)ch);
			return true;
		}
		// A click elsewhere drops the focus and is handled below
		if(!event.mouseButtonDown(InputButton::left))
			return event.isMouseEvent() || event.isKeyEvent();
		gs.text_mode = 0;
	}

	bool waiting = dm->isClientWaiting(own_id);
	// Team: / Player: drop-downs (r5_mp_team): Team lists Auto-Select and the map's teams
	// (/team auto, /team N; honours net.allowTeamChanges), Player only Auto-Select
	if(gs.dropdown != 0) {
		if(event.keyDown(InputKey::esc)) {
			gs.dropdown = 0;
			return true;
		}
		if(!event.mouseButtonDown(InputButton::left))
			return event.isMouseEvent() || event.isKeyEvent();
		float2 mp = float2(event.mousePos());
		int count = gs.dropdown == 1 ? 1 + max(0, dm->teamCount()) : 1;
		for(int i = 0; i < count; i++)
			if(inRect(mp, gsDropdownRow(l, i))) {
				if(gs.dropdown == 1)
					sendGameSetupCommand(i == 0 ? string("/team auto") : format("/team %", i - 1));
				break;
			}
		gs.dropdown = 0;
		return true;
	}
	if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) {
		gs.text_mode = 1;
		return true;
	}
	if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
		gs.scroll = clamp(gs.scroll + (event.mouseWheel() > 0 ? -1 : 1), 0,
						  max(0, (int)rows.size() - s_gs_rows));
		return true;
	}
	if(!event.mouseButtonDown(InputButton::left))
		return event.isMouseEvent() || event.isKeyEvent();

	float2 mp = float2(event.mousePos());
	for(int row = 0; row < s_gs_rows; row++) {
		int idx = gs.scroll + row;
		if(idx < (int)rows.size() && inRect(mp, gsRowRect(l, row))) {
			gs.selected = rows[idx].client_id;
			return true;
		}
	}
	if(inRect(mp, l.map(s_gs_chat_field))) {
		gs.text_mode = 1;
		return true;
	}
	if(!waiting && inRect(mp, l.map(s_gs_team_field))) {
		if(dm->isTeamMode() && dm->teamCount() > 0 && own_id >= 0)
			gs.dropdown = 1;
		return true;
	}
	if(!waiting && inRect(mp, l.map(s_gs_player_field))) {
		gs.dropdown = 2;
		return true;
	}
	if(!host && inRect(mp, l.map(s_gs_ready_switch))) {
		sendGameSetupCommand("/ready");
		return true;
	}
	auto openDialog = [&](hud::HostSetupDialog::Page page) {
		int2 ws = m_gfx_device.window_ref->size();
		gs.dialog = make_shared<hud::HostSetupDialog>(FRect(float2(ws)), ws,
													  setupConfig(dm->gameSetup()), page);
		gs.dialog->layout();
	};
	for(int b = 0; b < gs_count; b++) {
		if(!inRect(mp, gsButtonRect(l, b)))
			continue;
		switch(b) {
		case gs_kick:
			if(host && sel && sel->client_id != own_id) { // shown only then
				string msg = text("confirm_kick", "Are you sure you wish to kick player <name>?");
				if(auto pos = msg.find("<name>"); pos != string::npos)
					msg.replace(pos, 6, sel->name);
				int cid = sel->client_id;
				openWarningBox(msg, [this, cid]() { sendGameSetupCommand(format("/kick %", cid)); });
			}
			break;
		case gs_mission:
			if(host && lobby) {
				const string &cur = dm->gameSetup().map_name;
				gs.mission_open = true;
				gs.mission_folder = mapFolder(cur);
				gs.mission_cursor = 0;
				auto entries = missionChooserEntries();
				for(int i = 0; i < (int)entries.size(); i++)
					if(entries[i].second >= 0 && mpMapInfos()[entries[i].second].file == cur)
						gs.mission_cursor = i;
				gs.mission_scroll = max(0, gs.mission_cursor - mcVisibleRows() + 1);
			}
			break;
		case gs_options:
			if(host && lobby)
				openDialog(hud::HostSetupDialog::page_options);
			break;
		case gs_host:
			if(host && lobby)
				openDialog(hud::HostSetupDialog::page_host);
			break;
		case gs_start:
			if(host && lobby)
				sendGameSetupCommand("/start");
			break;
		case gs_leave:
			openWarningBox(text("menu_quit", "Are you sure you want to quit?"),
						   [this]() { m_is_exiting = 1; });
			break;
		}
		return true;
	}
	return true;
}

bool Controller::gameSetupTextFieldAt(float2 pos) const {
	if(!m_game_setup.open || m_game_setup.mission_open)
		return false;
	if(m_game_setup.dialog)
		return m_game_setup.dialog->textFieldAt(pos);
	float2 vp = float2(m_last_viewport_size);
	return inRect(pos, gsLayout(vp).map(s_gs_chat_field));
}

void Controller::drawMissionChooser(Canvas2D &canvas) const {
	const auto &gs = m_game_setup;
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	float2 vp = float2(m_last_viewport_size);
	GsLayout l = gsLayout(vp);
	float2 mp = float2(m_last_mouse_pos);
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(), vp), FColor(0.0f, 0.0f, 0.0f, 1.0f));
	canvas.setMaterial({});
	FRect back = l.map(FRect(0.0f, 0.0f, 800.0f, 600.0f));
	if(!drawGui(canvas, "back/saveload", back)) {
		canvas.addFilledRect(back, FColor(0.22f, 0.19f, 0.12f, 0.97f));
		canvas.addFilledRect(l.map(s_mc_list), FColor(0.0f, 0.0f, 0.0f, 1.0f));
	}
	auto &font = res::getFont("liberation_16");
	auto &title_font = res::getFont("transformers_20");
	const Color yellow(214, 180, 60), green(30, 240, 45), white_yellow(236, 230, 150);
	res::drawText(title_font, canvas, l.map(s_mc_title),
					{yellow, ColorId::black, HAlign::center, VAlign::center},
					text("loadMission_loadTitle", "LOAD MISSION"));

	auto entries = missionChooserEntries();
	FRect list = l.map(s_mc_list);
	canvas.setScissorRect(IRect(list));
	float rh = s_mc_row_h * l.scale;
	for(int r = 0; r < mcVisibleRows(); r++) {
		int idx = gs.mission_scroll + r;
		if(idx >= (int)entries.size())
			break;
		FRect row(list.x(), list.y() + r * rh, list.ex(), list.y() + (r + 1) * rh);
		if(idx == gs.mission_cursor) {
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(row, FColor(0.0f, 0.22f, 0.02f, 0.85f));
			canvas.setMaterial({});
		}
		// Retail list icons: gui/misc/folder, folder_up, file
		int kind = entries[idx].second;
		const char *icon = kind == -1 ? "misc/folder" : kind == -2 ? "misc/folder_up" : "misc/file";
		drawGui(canvas, icon, FRect(row.x() + 2.0f, row.y() + 2.0f, row.x() + rh - 2.0f, row.ey() - 2.0f));
		Color c = idx == gs.mission_cursor || inRect(mp, row) ? white_yellow : green;
		res::drawText(font, canvas, FRect(row.x() + rh + 2.0f, row.y(), row.ex(), row.ey()),
				  {c, ColorId::black, HAlign::left, VAlign::center}, entries[idx].first);
	}
	canvas.setScissorRect(none);

	// "<Cg>%s:<Cy> %s" lines of the selected entry
	FRect info = l.map(s_mc_info);
	canvas.setScissorRect(IRect(info));
	float y = info.y() + 2.0f, lh = float(font.lineHeight()) + 1.0f;
	// "<Cg>%s:<Cy> %s": the retail text-box colour table (sys/retail_markup.h)
	const Color cg(*retail_markup::tagColor("Cg", IColor())), cy(*retail_markup::tagColor("Cy", IColor()));
	auto line = [&](const string &label, const string &value) {
		string lab = label + ": ";
		res::drawText(font, canvas, float2(info.x() + 4.0f, y), {cg, ColorId::black}, lab);
		float lw = float(font.evalExtents(lab).width());
		string wrapped = wrap(font, value, max(40.0f, info.width() - 8.0f - lw));
		for(const string &part : tokenize(wrapped, '\n')) {
			res::drawText(font, canvas, float2(info.x() + 4.0f + lw, y), {cy, ColorId::black}, part);
			y += lh;
		}
		if(wrapped.empty())
			y += lh;
	};
	if(gs.mission_cursor < (int)entries.size()) {
		int kind = entries[gs.mission_cursor].second;
		if(kind == -1) {
			line(text("mission_folder", "Folder"), entries[gs.mission_cursor].first);
		} else if(kind == -2) {
			line(text("mission_folder", "Folder"), text("mission_folderPrevious", "Previous"));
		} else {
			MpGameSetup setup = dm ? dm->gameSetup() : MpGameSetup();
			setup.map_name = mpMapInfos()[kind].file;
			auto lines = hud::HostSetupDialog::infoLines(setupConfig(setup));
			for(int i = 0; i < min(5, (int)lines.size()); i++) // the mission part
				line(lines[i].first, lines[i].second);
		}
	}
	canvas.setScissorRect(none);

	FRect load = mcButtonRect(l, 0), cancel = mcButtonRect(l, 1);
	drawSmallButton(canvas, load, text("saveLoad_load", "LOAD"), inRect(mp, load));
	drawSmallButton(canvas, cancel, text("genericGui_cancel", "CANCEL"), inRect(mp, cancel));
}

void Controller::drawGameSetup(Canvas2D &canvas) const {
	if(!m_game_setup.open)
		return;
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	if(!dm)
		return;
	const auto &gs = m_game_setup;
	if(gs.mission_open) {
		drawMissionChooser(canvas);
		return;
	}
	float2 vp = float2(m_last_viewport_size);
	GsLayout l = gsLayout(vp);
	bool host = gameSetupIsHost();
	bool lobby = dm->isLobby();
	auto rows = gameSetupRows();
	const GameSetupRow *sel = nullptr;
	for(auto &row : rows)
		if(row.client_id == gs.selected)
			sel = &row;
	// The local client (also before its squad has spawned)
	int own_id = m_game_mode ? m_game_mode->currentClientId() : -1;
	bool waiting = dm->isClientWaiting(own_id);
	float2 mp = float2(m_last_mouse_pos);

	// A screen of its own: nothing of the world shows through
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(), vp), FColor(0.0f, 0.0f, 0.0f, 1.0f));
	canvas.setMaterial({});
	FRect back = l.map(FRect(0.0f, 0.0f, 800.0f, 600.0f));
	if(!drawGui(canvas, "back/game_setup", back)) {
		canvas.addFilledRect(back, FColor(0.22f, 0.19f, 0.12f, 0.97f));
		for(auto *r : {&s_gs_grid, &s_gs_info, &s_gs_chat_log, &s_gs_player_field, &s_gs_team_field})
			canvas.addFilledRect(l.map(*r), FColor(0.0f, 0.0f, 0.0f, 1.0f));
	}

	auto &font = res::getFont("liberation_16");
	// Plate labels: def_style color_buttonYellow; CRT text: the retail markup table (Fg green,
	// Fy pale yellow labels, sys/retail_markup.h)
	const Color yellow(196, 160, 40), white(255, 255, 255);
	const Color green(*retail_markup::tagColor("Fg", IColor())), label_col(retail_markup::labelColor());
	auto left = [&](const FRect &r, Color c, const string &s) {
		res::drawText(font, canvas, r + float2(4.0f, 0.0f), {c, ColorId::black, HAlign::left, VAlign::center}, s);
	};
	auto center = [&](const FRect &r, Color c, const string &s) {
		res::drawText(font, canvas, r, {c, ColorId::black, HAlign::center, VAlign::center}, s);
	};
	auto fill = [&](const FRect &r, FColor c) {
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(r, c);
		canvas.setMaterial({});
	};
	const GameSetupRow *own_row = nullptr;
	for(auto &row : rows)
		if(row.client_id == own_id)
			own_row = &row;
	const string auto_select = text("gameSetupAutoSelect", "Auto-Select");

	// Plate titles in the stencil fonts (r5_mpB2: GAME CONFIGURATION, Team:, Player:, Chat:)
	auto &plate_big = res::getFont(res::retailFonts() ? "bos_large" : "transformers_30");
	auto &plate_med = res::getFont(res::retailFonts() ? "bos_medium" : "transformers_20");
	auto plate = [&](const Font &f, const FRect &r, const string &s) {
		res::drawText(f, canvas, r, {yellow, ColorId::black, HAlign::center, VAlign::center}, s);
	};
	{
		string title = text("gameSetupTitle", "Game Configuration");
		for(char &c : title)
			c = (char)std::toupper((unsigned char)c);
		plate(plate_big, l.map(s_gs_title), title);
	}
	if(waiting) {
		// game_setup_panel: "Game already in progress. Please wait until it finishes."
		FRect panel = l.map(s_gs_panel);
		drawGui(canvas, "back/game_setup_panel", panel);
		float half = panel.height() * 0.5f;
		center(FRect(panel.x(), panel.y() + 8.0f * l.scale, panel.ex(), panel.y() + half), yellow,
			   text("gameSetupWait1", "Game already in progress."));
		center(FRect(panel.x(), panel.y() + half, panel.ex(), panel.ey() - 8.0f * l.scale), yellow,
			   text("gameSetupWait2", "Please wait until it finishes."));
	} else {
		// The local player's own picks (r5_mpB2: the client's lamp is its orange)
		plate(plate_med, l.map(s_gs_team_label), text("gameSetupSetTeamTitle", "Team:"));
		plate(plate_med, l.map(s_gs_player_label), text("gameSetupSetPlayerTitle", "Player:"));
		left(l.map(s_gs_team_field), green, own_row ? own_row->team : auto_select);
		left(l.map(s_gs_player_field), green, auto_select);
		if(own_row)
			fill(l.map(s_gs_team_lamp).inset(float2(4.0f * l.scale)),
				 FColor(mpPlayerColor(own_row->slot)));
	}

	// Name / Player / Team list
	auto at = [&](float x, float y0, float y1) { return l.map(FRect(x, y0, 405.0f, y1)); };
	const char *hdr_keys[3] = {"gameSetupNameTitle", "gameSetupPlayerTitle", "gameSetupTeamTitle"};
	const char *hdr_def[3] = {"Name", "Player", "Team"};
	for(int c = 0; c < 3; c++) {
		string h = text(hdr_keys[c], hdr_def[c]);
		if(!h.empty() && h.back() == ':')
			h.pop_back();
		left(at(s_gs_col_x[c] - 4.0f, s_gs_hdr_y - 8.0f, s_gs_hdr_y + 8.0f), green, h);
	}
	FColor rule_col(0.24f, 0.97f, 0.0f, 1.0f);
	fill(l.map(FRect(33.0f, s_gs_rule_y, 405.0f, s_gs_rule_y + 1.0f)), rule_col);
	int scroll = clamp(gs.scroll, 0, max(0, (int)rows.size() - s_gs_rows));
	for(int r = 0; r < s_gs_rows; r++) {
		int idx = scroll + r;
		if(idx >= (int)rows.size())
			break;
		const auto &row = rows[idx];
		FRect rr = gsRowRect(l, r);
		float top = s_gs_list_top + r * s_gs_row_h;
		bool is_sel = row.client_id == gs.selected;
		if(is_sel)
			fill(rr, FColor(0.05f, 0.20f, 0.02f, 1.0f));
		fill(l.map(FRect(35.0f, top + 21.0f, 392.0f, top + 22.0f)), FColor(0.12f, 0.45f, 0.0f, 1.0f));
		Color c = is_sel ? white : green;
		IColor pcol = mpPlayerColor(row.slot);
		// Ready: a check mark in the player's colour before the name (the host always has one)
		if(row.ready || row.host)
			drawMpCheckMark(canvas, l.map(FRect(35.0f, top + 2.0f, 41.0f, top + 9.0f)), pcol);
		left(at(41.0f, top, top + 11.0f), c, row.name);
		left(at(s_gs_col_x[1] - 4.0f, top + 10.0f, top + 21.0f), green, auto_select);
		if(dm->isTeamMode()) {
			fill(l.map(FRect(263.0f, top + 13.0f, 281.0f, top + 19.0f)), FColor(pcol));
			left(at(280.0f, top + 10.0f, top + 21.0f), green, row.team);
		}
	}

	// Game info CRT: the next game's mission and options ("<Fy>%s:<C-> %s", 0x485f20)
	FRect info = l.map(s_gs_info);
	canvas.setScissorRect(IRect(info));
	float y = info.y() + 4.0f;
	float lh = s_gs_info_lh * l.scale;
	float info_w = info.width() - 12.0f;
	// A long value wraps back to the left margin (r5_mpB2: "Description: An uphill battle to /
	// destroy the fuel supplies.")
	for(auto &[label, value] : hud::HostSetupDialog::infoLines(setupConfig(dm->gameSetup()))) {
		string lab = label + ":";
		float lw = float(font.evalExtents(lab + " ").width());
		string wrapped = wrap(font, lab + " " + value, max(40.0f, info_w));
		bool first = true;
		for(const string &part : tokenize(wrapped, '\n')) {
			if(first && part.size() >= lab.size()) {
				res::drawText(font, canvas, float2(info.x() + 6.0f, y), {label_col, ColorId::black}, lab);
				string rest = part.substr(min(part.size(), lab.size() + 1));
				res::drawText(font, canvas, float2(info.x() + 6.0f + lw, y), {green, ColorId::black}, rest);
			} else {
				res::drawText(font, canvas, float2(info.x() + 6.0f, y), {green, ColorId::black}, string(part));
			}
			first = false;
			y += lh;
		}
	}
	canvas.setScissorRect(none);

	// Chat input and log: "Name: text" lines of a player get a dot in the player's colour and
	// the name in pale yellow (r5_mp_team)
	plate(plate_med, l.map(s_gs_chat_label), text("gameSetupChatTitle", "Chat:"));
	FRect chat_field = l.map(s_gs_chat_field);
	string chat_line =
		gs.text_mode == 1 ? gs.buf + ((int(getTime() * 2.0) & 1) ? "_" : " ") : string();
	left(chat_field, green, chat_line);
	drawMpChatLog(canvas, l.map(s_gs_chat_log), dm->chatLog());

	// Buttons (the host's ones greyed for other players and during a game)
	struct ButtonDef {
		string label;
		bool disabled;
	};
	ButtonDef defs[gs_count] = {
		{text("gameSetupKickPlayer", "Kick"), !host || !sel || sel->client_id == own_id},
		{text("gameSetupChooseMission", "Mission ..."), !host || !lobby},
		{text("optionsNet_options", "Options ..."), !host || !lobby},
		{text("gameSetupHost", "Host ..."), !host || !lobby},
		{text("gameSetupStartGame", "Start Game"), !host || !lobby},
		{text("gameSetupLeaveGame", "Leave Game"), false},
	};
	for(int b = 0; b < gs_count; b++) {
		// Other players get the Ready plate and switch, and none of the host's buttons
		// (r5_mpB2); Kick shows for another player picked in the list
		if(b != gs_leave && !host)
			continue;
		if(b == gs_kick && defs[b].disabled)
			continue;
		FRect br = gsButtonRect(l, b);
		if(b == gs_start || b == gs_leave)
			drawBigButton(canvas, br, defs[b].label, inRect(mp, br) && !defs[b].disabled, l.scale);
		else
			drawSmallButton(canvas, br, defs[b].label, inRect(mp, br) && !defs[b].disabled,
							defs[b].disabled);
	}

	if(!host) {
		bool own_ready = false;
		for(auto &row : rows)
			if(row.client_id == own_id)
				own_ready = row.ready;
		FRect plate = l.map(s_gs_ready_plate);
		drawGui(canvas, "btn/ready_txt", plate);
		auto &plate_font = res::getFont("transformers_20");
		res::drawText(plate_font, canvas, plate, {yellow, ColorId::black, HAlign::center, VAlign::center},
						text("gameSetupReady", "Ready:"));
		drawGui(canvas, own_ready ? "btn/Ready_Dn" : "btn/Ready_Up", l.map(s_gs_ready_switch));
	}

	// Open Team: / Player: drop-down (r5_mp_team)
	if(gs.dropdown != 0) {
		FRect box = l.map(s_gs_dropdown);
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(box, FColor(0.0f, 0.0f, 0.0f, 1.0f));
		canvas.addRect(box, FColor(0.45f, 0.42f, 0.36f, 1.0f));
		canvas.addRect(box.inset(float2(3.0f * l.scale)), FColor(0.30f, 0.28f, 0.24f, 1.0f));
		canvas.setMaterial({});
		vector<string> items = {text("gameSetupAutoSelect", "Auto-Select")};
		if(gs.dropdown == 1)
			for(int t = 0; t < dm->teamCount(); t++)
				items.push_back(mpTeamName(string(m_world->mapName()), t));
		for(int i = 0; i < (int)items.size(); i++) {
			FRect r = gsDropdownRow(l, i);
			left(r + float2(4.0f * l.scale, 0.0f), inRect(mp, r) ? white : green, items[i]);
		}
	}

	// Host ... / Options ... page
	if(gs.dialog)
		gs.dialog->draw(canvas);
}

}
