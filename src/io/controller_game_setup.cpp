// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// MP game setup screen (catalogue §4d.12): retail gui/back/game_setup.zar (800x600) with the
// gui_text gameSetup* strings: Player: / Team: fields of the selected player, the
// Name / Player / Team / Ready grid, Chat:, game info, Kick (confirm_kick WarningBox), Ready,
// CHANGE PASSWORD (multiplayerPCTitle / multiplayerPCNew on back/input_single.zar),
// Start Game and Leave Game. FreeFT's lobby lives inside the running server, so the screen is
// an overlay: it opens when a match ends (lobby) and with the "/setup" chat command; Esc or
// DONE closes it. Host-only actions (Kick, Start Game, password) are sent as the server's
// /kick, /start and /password commands, which only the local GUI host may use.
//
// Widget positions are the WGameSetup ones from BOS.exe (wgame_setup.cpp): Kick (280,390),
// Mission ... (480,340), Options ... (480,370), Host ... (620,370), Start Game (508,443) for the
// host; for other players the ready_txt plate (466,443) and the Ready_Up / Ready_Dn switch
// (606,402); Leave Game (508,538). Clicking the Team: field picks the next team (/team N).
// game_setup_panel.zar (447x94) is drawn by retail at (3,52) over the Player: / Team: rows with
// gameSetupWait1 / gameSetupWait2 ("Game already in progress. Please wait until it finishes.")
// for a client that joined during a game; FreeFT lets such clients join the running game, so
// the panel has no state to show.

#include "io/controller.h"
#include "io/retail_widgets.h"

#include "game/death_match.h"
#include "game/mp_options.h"
#include "game/world.h"
#include "hud/multi_player_menu.h"
#include "sys/gfx_device.h"
#include "game/actor.h"
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

namespace io {

namespace {
	using namespace retail_ui;

	// Regions of back/game_setup.zar (800x600 pixels)
	const FRect s_gs_title(222.0f, 6.0f, 578.0f, 46.0f);
	const FRect s_gs_player_label(18.0f, 62.0f, 144.0f, 90.0f);
	const FRect s_gs_player_field(160.0f, 61.0f, 399.0f, 89.0f);
	const FRect s_gs_ready_lamp(407.0f, 61.0f, 430.0f, 89.0f);
	const FRect s_gs_team_label(18.0f, 102.0f, 144.0f, 130.0f);
	const FRect s_gs_team_field(160.0f, 104.0f, 432.0f, 128.0f);
	const FRect s_gs_grid(26.0f, 164.0f, 404.0f, 402.0f);
	const FRect s_gs_chat_label(36.0f, 433.0f, 134.0f, 466.0f);
	const FRect s_gs_chat_field(142.0f, 438.0f, 412.0f, 466.0f);
	const FRect s_gs_chat_log(22.0f, 498.0f, 428.0f, 588.0f);
	const FRect s_gs_info(510.0f, 98.0f, 756.0f, 292.0f);
	const FRect s_gs_ready_plate(466.0f, 443.0f, 615.0f, 495.0f); // btn/ready_txt 149x52
	const FRect s_gs_ready_switch(606.0f, 402.0f, 800.0f, 535.0f); // btn/Ready_Up / Ready_Dn
	const float s_gs_row_h = 19.0f;
	const int s_gs_rows = 10; // the last row stays clear of Kick (280,390)
	// Grid columns: Name, Player, Team, Ready (fractions of the grid width)
	const float s_gs_cols[5] = {0.0f, 0.40f, 0.56f, 0.84f, 1.0f};

	// gs_done is the FreeFT overlay's close button (retail game_setup is a screen of its own)
	enum GsButton { gs_kick, gs_mission, gs_options, gs_host, gs_start, gs_leave, gs_done, gs_count };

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

	// btn/small (125x24) at the retail positions
	FRect gsButtonRect(const GsLayout &l, int idx) {
		static const float2 pos[gs_count] = {{280, 390}, {480, 340}, {480, 370}, {620, 370},
											 {508, 443}, {508, 538}, {620, 340}};
		return l.map(FRect(pos[idx], pos[idx] + float2(125, 24)));
	}

	FRect gsRowRect(const GsLayout &l, int row) {
		FRect g = l.map(s_gs_grid);
		float rh = s_gs_row_h * l.scale;
		float top = g.y() + rh + 4.0f * l.scale; // below the header
		return FRect(g.x(), top + row * rh, g.ex(), top + (row + 1) * rh);
	}

	// input_single.zar 330x175 for CHANGE PASSWORD
	FRect gsPromptRect(float2 vp) { return centered(vp, float2(330.0f, 175.0f)); }
	FRect gsPromptField(const FRect &r) { return FRect(r.x() + 28.0f, r.y() + 78.0f, r.ex() - 28.0f, r.y() + 102.0f); }
	FRect gsPromptButton(const FRect &r, int idx) {
		float bw = 120.0f, gap = 20.0f, x = r.center().x - bw - gap * 0.5f + idx * (bw + gap);
		return FRect(x, r.ey() - 46.0f, x + bw, r.ey() - 22.0f);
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
		row.team = teamLabel(*dm, string(m_world->mapName()), stat.client_id);
		row.ready = dm->isClientReady(stat.client_id);
		out.push_back(row);
	}
	return out;
}

bool Controller::gameSetupIsHost() const { return hud::MultiPlayerMenu::isLocalHost(); }

void Controller::openGameSetup() {
	if(!dynamic_cast<const DeathMatchClient *>(m_game_mode))
		return;
	m_game_setup.open = true;
	m_game_setup.text_mode = 0;
	m_game_setup.buf.clear();
	if(m_game_setup.selected < 0)
		m_game_setup.selected = m_game_mode->currentClientId();
	m_mp_chat_open = false;
}

void Controller::updateGameSetup() {
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	if(!dm) {
		m_game_setup.open = false;
		return;
	}
	// The lobby between matches: open the screen once when a match ends
	bool over = dm->isMatchOver();
	if(over && !m_game_setup.seen_match_over)
		openGameSetup();
	m_game_setup.seen_match_over = over;
}

void Controller::sendGameSetupCommand(const string &cmd) {
	if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode))
		dm->sendChatMessage(cmd);
}

bool Controller::handleGameSetupInput(const InputEvent &event) {
	if(!m_game_setup.open)
		return false;
	auto &gs = m_game_setup;
	float2 vp = float2(m_gfx_device.window_ref->size());
	GsLayout l = gsLayout(vp);
	bool host = gameSetupIsHost();
	auto rows = gameSetupRows();
	const GameSetupRow *sel = nullptr;
	for(auto &row : rows)
		if(row.client_id == gs.selected)
			sel = &row;
	// The local client (also before its squad has spawned)
	int own_id = m_game_mode ? m_game_mode->currentClientId() : -1;

	// Text entry: chat (1) or CHANGE PASSWORD prompt (2)
	auto submitText = [&]() {
		if(gs.text_mode == 1 && !gs.buf.empty())
			sendGameSetupCommand(gs.buf);
		else if(gs.text_mode == 2)
			sendGameSetupCommand("/password " + gs.buf);
		gs.text_mode = 0;
		gs.buf.clear();
	};
	if(gs.text_mode != 0) {
		if(event.keyDown(InputKey::esc)) {
			gs.text_mode = 0;
			gs.buf.clear();
			return true;
		}
		if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) {
			submitText();
			return true;
		}
		if(event.keyDownAuto(InputKey::backspace)) {
			if(!gs.buf.empty())
				gs.buf.pop_back();
			return true;
		}
		if(event.type() == InputEventType::key_char) {
			int ch = (int)event.keyChar();
			int max_len = gs.text_mode == 2 ? 32 : 160;
			if(ch >= 32 && ch < 127 && (int)gs.buf.size() < max_len)
				gs.buf.push_back((char)ch);
			return true;
		}
		if(gs.text_mode == 2 && event.mouseButtonDown(InputButton::left)) {
			FRect pr = gsPromptRect(vp);
			float2 mp = float2(event.mousePos());
			if(inRect(mp, gsPromptButton(pr, 0)))
				submitText();
			else if(inRect(mp, gsPromptButton(pr, 1))) {
				gs.text_mode = 0;
				gs.buf.clear();
			}
			return true;
		}
		if(gs.text_mode == 2)
			return event.isMouseEvent() || event.isKeyEvent();
		// Chat field: a click elsewhere drops the focus and is handled below
		if(!event.mouseButtonDown(InputButton::left))
			return event.isMouseEvent() || event.isKeyEvent();
		gs.text_mode = 0;
	}

	if(event.keyDown(InputKey::esc)) {
		gs.open = false;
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
	// Team: pick the next team of the map (server /team; honours net.allowTeamChanges)
	if(inRect(mp, l.map(s_gs_team_field)) && (!sel || sel->client_id == own_id)) {
		const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
		if(dm && dm->isTeamMode() && dm->teamCount() > 0 && own_id >= 0) {
			int team = dm->clientTeam(own_id);
			sendGameSetupCommand(format("/team %", (team + 1 + dm->teamCount()) % dm->teamCount()));
		}
		return true;
	}
	if(!host && inRect(mp, l.map(s_gs_ready_switch))) {
		sendGameSetupCommand("/ready");
		return true;
	}
	for(int b = 0; b < gs_count; b++) {
		if(!inRect(mp, gsButtonRect(l, b)))
			continue;
		switch(b) {
		case gs_kick:
			if(host && sel && sel->client_id != own_id) {
				string msg = text("confirm_kick", "Are you sure you wish to kick player <name>?");
				if(auto pos = msg.find("<name>"); pos != string::npos)
					msg.replace(pos, 6, sel->name);
				int cid = sel->client_id;
				openWarningBox(msg, [this, cid]() { sendGameSetupCommand(format("/kick %", cid)); });
			}
			break;
		case gs_host: // the host settings a running FreeFT server can change: the password
			if(host) {
				gs.text_mode = 2;
				gs.buf.clear();
			}
			break;
		case gs_start:
			if(host) {
				sendGameSetupCommand("/start");
				gs.open = false;
			}
			break;
		case gs_leave:
			openWarningBox(text("menu_quit", "Are you sure you want to quit?"),
						   [this]() { m_is_exiting = 1; });
			break;
		case gs_done:
			gs.open = false;
			break;
		case gs_mission:
		case gs_options:
			// A FreeFT server reads the mission and options once at start (HOST window)
			break;
		}
		return true;
	}
	return true;
}

bool Controller::gameSetupTextFieldAt(float2 pos) const {
	if(!m_game_setup.open)
		return false;
	float2 vp = float2(m_last_viewport_size);
	if(m_game_setup.text_mode == 2)
		return inRect(pos, gsPromptField(gsPromptRect(vp)));
	return inRect(pos, gsLayout(vp).map(s_gs_chat_field));
}

void Controller::drawGameSetup(Canvas2D &canvas) const {
	if(!m_game_setup.open)
		return;
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	if(!dm)
		return;
	const auto &gs = m_game_setup;
	float2 vp = float2(m_last_viewport_size);
	GsLayout l = gsLayout(vp);
	bool host = gameSetupIsHost();
	auto rows = gameSetupRows();
	const GameSetupRow *sel = nullptr;
	for(auto &row : rows)
		if(row.client_id == gs.selected)
			sel = &row;
	// The local client (also before its squad has spawned)
	int own_id = m_game_mode ? m_game_mode->currentClientId() : -1;
	float2 mp = float2(m_last_mouse_pos);

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(), vp), FColor(0.0f, 0.0f, 0.0f, 0.6f));
	canvas.setMaterial({});
	FRect back = l.map(FRect(0.0f, 0.0f, 800.0f, 600.0f));
	if(!drawGui(canvas, "back/game_setup", back)) {
		canvas.addFilledRect(back, FColor(0.22f, 0.19f, 0.12f, 0.97f));
		for(auto *r : {&s_gs_grid, &s_gs_info, &s_gs_chat_log, &s_gs_player_field, &s_gs_team_field})
			canvas.addFilledRect(l.map(*r), FColor(0.0f, 0.0f, 0.0f, 1.0f));
	}

	auto &font = res::getFont("liberation_16");
	const Color yellow(196, 160, 40), green(60, 248, 0), dim_green(30, 120, 0), white(255, 255, 255);
	auto left = [&](const FRect &r, Color c, const string &s) {
		font.draw(canvas, r + float2(4.0f, 0.0f), {c, ColorId::black, HAlign::left, VAlign::center}, s);
	};
	auto center = [&](const FRect &r, Color c, const string &s) {
		font.draw(canvas, r, {c, ColorId::black, HAlign::center, VAlign::center}, s);
	};

	center(l.map(s_gs_title), yellow, text("gameSetupTitle", "Game Configuration"));
	center(l.map(s_gs_player_label), yellow, text("gameSetupSetPlayerTitle", "Player:"));
	center(l.map(s_gs_team_label), yellow, text("gameSetupSetTeamTitle", "Team:"));
	if(sel) {
		left(l.map(s_gs_player_field), green, sel->name);
		left(l.map(s_gs_team_field), green, sel->team);
		FRect lamp = l.map(s_gs_ready_lamp).inset(float2(5.0f * l.scale));
		canvas.setMaterial({});
		canvas.addFilledRect(lamp, sel->ready ? FColor(0.2f, 0.95f, 0.1f, 1.0f) : FColor(0.35f, 0.05f, 0.02f, 1.0f));
	}

	// Name / Player / Team / Ready grid
	FRect grid = l.map(s_gs_grid);
	auto col = [&](int c, float top, float bottom) {
		return FRect(grid.x() + grid.width() * s_gs_cols[c], top, grid.x() + grid.width() * s_gs_cols[c + 1], bottom);
	};
	float hdr_bottom = grid.y() + s_gs_row_h * l.scale;
	const char *hdr_keys[4] = {"gameSetupNameTitle", "gameSetupPlayerTitle", "gameSetupTeamTitle", "gameSetupReady"};
	const char *hdr_def[4] = {"Name", "Player", "Team", "Ready:"};
	for(int c = 0; c < 4; c++) {
		string h = text(hdr_keys[c], hdr_def[c]);
		if(!h.empty() && h.back() == ':')
			h.pop_back();
		left(col(c, grid.y(), hdr_bottom), green, h);
	}
	canvas.setMaterial({});
	canvas.addFilledRect(FRect(grid.x(), hdr_bottom + 1.0f, grid.ex(), hdr_bottom + 2.0f), FColor(0.24f, 0.97f, 0.0f, 1.0f));
	int scroll = clamp(gs.scroll, 0, max(0, (int)rows.size() - s_gs_rows));
	for(int r = 0; r < s_gs_rows; r++) {
		int idx = scroll + r;
		if(idx >= (int)rows.size())
			break;
		const auto &row = rows[idx];
		FRect rr = gsRowRect(l, r);
		bool is_sel = row.client_id == gs.selected;
		if(is_sel) {
			canvas.setMaterial({});
			canvas.addFilledRect(rr, FColor(0.1f, 0.35f, 0.0f, 0.6f));
		}
		Color c = is_sel || inRect(mp, rr) ? white : green;
		left(col(0, rr.y(), rr.ey()), c, row.name + (row.client_id == own_id ? " *" : ""));
		left(col(1, rr.y(), rr.ey()), c, toString(row.client_id + 1));
		left(col(2, rr.y(), rr.ey()), c, row.team);
		left(col(3, rr.y(), rr.ey()), c,
			 row.ready ? text("genericGui_yes", "YES") : text("genericGui_no", "NO"));
	}

	// Game info CRT
	FRect info = l.map(s_gs_info);
	float lh = float(font.lineHeight());
	float y = info.y() + 4.0f;
	auto infoLine = [&](const string &s, Color c) {
		if(y + lh <= info.ey())
			font.draw(canvas, float2(info.x() + 6.0f, y), {c, ColorId::black}, s);
		y += lh + 2.0f;
	};
	infoLine(string(m_world->mapName()), green);
	infoLine(dm->isTeamMode() ? format("Teams: %", dm->teamCount()) : string("Free for all"), green);
	infoLine(format("%: %", text("gameSetupTurnBased", "Turn based"),
					dm->isTurnBased() ? text("genericGui_yes", "YES") : text("genericGui_no", "NO")),
			 green);
	infoLine(format("Points: %", dm->pointBudget()), green);
	infoLine(format("Players: %", (int)rows.size()), green);
	if(dm->isMatchOver() && !dm->winnerText().empty())
		infoLine(dm->winnerText(), yellow);

	// Chat input and log
	center(l.map(s_gs_chat_label), yellow, text("gameSetupChatTitle", "Chat:"));
	FRect chat_field = l.map(s_gs_chat_field);
	string chat_line = gs.text_mode == 1 ? gs.buf + ((int(getTime() * 2.0) & 1) ? "_" : " ") : string();
	left(chat_field, green, chat_line);
	FRect log = l.map(s_gs_chat_log);
	const auto &chat = dm->chatLog();
	int max_lines = max(1, int(log.height() / (lh + 1.0f)));
	// Word-wrap to the CRT width: long server messages ran off the bay
	vector<string> wrapped;
	float max_w = log.width() - 8.0f;
	for(int n = max(0, (int)chat.size() - max_lines); n < (int)chat.size(); n++) {
		string line;
		for(const string &word : tokenize(chat[n], ' ')) {
			string cand = line.empty() ? word : line + " " + word;
			if(!line.empty() && float(font.evalExtents(cand).width()) > max_w) {
				wrapped.push_back(line);
				line = word;
			} else {
				line = std::move(cand);
			}
		}
		wrapped.push_back(line);
	}
	int first = max(0, (int)wrapped.size() - max_lines);
	float ly = log.y();
	for(int n = first; n < (int)wrapped.size(); n++, ly += lh + 1.0f)
		font.draw(canvas, float2(log.x() + 4.0f, ly), {green, ColorId::black}, wrapped[n]);

	// Buttons (host-only ones greyed for other players)
	struct ButtonDef {
		string label;
		bool disabled;
	};
	ButtonDef defs[gs_count] = {
		{text("gameSetupKickPlayer", "Kick"), !host || !sel || sel->client_id == own_id},
		{text("gameSetupChooseMission", "Mission ..."), true},
		{text("optionsNet_options", "Options ..."), true},
		{text("gameSetupHost", "Host ..."), !host},
		{text("gameSetupStartGame", "Start Game"), !host},
		{text("gameSetupLeaveGame", "Leave Game"), false},
		{text("genericGui_done", "DONE"), false},
	};
	for(int b = 0; b < gs_count; b++) {
		if(b == gs_start && !host)
			continue; // other players get the Ready plate and switch instead
		FRect br = gsButtonRect(l, b);
		drawSmallButton(canvas, br, defs[b].label, inRect(mp, br) && !defs[b].disabled, defs[b].disabled);
	}

	if(!host) {
		bool own_ready = false;
		for(auto &row : rows)
			if(row.client_id == own_id)
				own_ready = row.ready;
		FRect plate = l.map(s_gs_ready_plate);
		drawGui(canvas, "btn/ready_txt", plate);
		auto &plate_font = res::getFont("transformers_20");
		plate_font.draw(canvas, plate, {yellow, ColorId::black, HAlign::center, VAlign::center},
						text("gameSetupReady", "Ready:"));
		drawGui(canvas, own_ready ? "btn/Ready_Dn" : "btn/Ready_Up", l.map(s_gs_ready_switch));
	}

	// CHANGE PASSWORD prompt (back/input_single.zar), opened by Host ...
	if(gs.text_mode == 2) {
		FRect pr = gsPromptRect(vp);
		// Blended: the default material draws alpha colours opaque
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(float2(), vp), FColor(0.0f, 0.0f, 0.0f, 0.4f));
		canvas.setMaterial({});
		if(!drawGui(canvas, "back/input_single", pr)) {
			canvas.addFilledRect(pr, FColor(0.22f, 0.19f, 0.12f, 0.97f));
			canvas.addFilledRect(gsPromptField(pr), FColor(0.0f, 0.0f, 0.0f, 1.0f));
		}
		center(FRect(pr.x(), pr.y() + 10.0f, pr.ex(), pr.y() + 36.0f), yellow,
			   text("multiplayerPCTitle", "CHANGE PASSWORD"));
		left(FRect(pr.x() + 24.0f, pr.y() + 50.0f, pr.ex(), pr.y() + 74.0f), yellow,
			 text("multiplayerPCNew", "New Password:"));
		left(gsPromptField(pr), green, gs.buf + ((int(getTime() * 2.0) & 1) ? "_" : " "));
		FRect ok = gsPromptButton(pr, 0), cancel = gsPromptButton(pr, 1);
		drawSmallButton(canvas, ok, text("genericGui_ok", "OK"), inRect(mp, ok));
		drawSmallButton(canvas, cancel, text("genericGui_cancel", "CANCEL"), inRect(mp, cancel));
	}
}

}
