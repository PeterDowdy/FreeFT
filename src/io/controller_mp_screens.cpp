// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail MP screens (mp12, retail_lab FINDINGS R5.6):
// - RECRUITS (back/RecruitMulti, r5_mpA_s1 / r5_mpB2_s): the squad picker of a net game when
//   the server's Custom Characters is off. The premade pool (tables/mplayer.txt) by price in a
//   4-column grid with "N Pts." under each portrait; a recruit dearer than Game Points is tinted
//   red with a red price (Game Points cap each recruit, they are not a squad budget); -> / <-
//   move the selected recruit into / out of the 2x3 squad panel ("10000 Pts." over it); hired
//   recruits are greyed in the grid; VIEW opens the char sheet (r5_mpA2_view); the countdown at
//   the top is net.squadSelectTime; chat log and Chat: field; EXIT asks to quit, DONE hires the
//   squad. Recruits come with their own kit (no equipment step).
// - SCORES (back/player_list, r5_mpA_scores): held Tab in a net game. Teams / Frags / Alive
//   headers, a team bar per team (the local player's team green, the others red) with the team
//   name in dark text, then its players: name, frags, alive soldiers "a/t"; a dot in the player's
//   colour marks the local player.

#include "io/controller.h"
#include "io/retail_widgets.h"

#include "game/actor.h"
#include "game/death_match.h"
#include "game/mp_options.h"
#include "game/mp_screens.h"
#include "game/world.h"
#include "sys/gfx_device.h"
#include "sys/retail_markup.h"
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

namespace io {

namespace {
	using namespace retail_ui;

	// Positions on back/RecruitMulti (800x600), measured on r5_mpA_s1
	struct MpRecruitsLayout {
		float2 o;
		static constexpr int cols = 4, rows = 4; // 3 full rows and a part of the 4th
		FRect at(float x, float y, float w, float h) const {
			return FRect(o + float2(x, y), o + float2(x + w, y + h));
		}
		FRect grid(int i) const { return at(39 + 75 * (i % cols), 101 + 100 * (i / cols), 75, 100); }
		FRect gridArea() const { return at(39, 101, 300, 341); }
		FRect scrollbar() const { return at(361, 101, 11, 337); }
		FRect squad(int j) const { return at(625 + 78 * (j % 2), 93 + 130 * (j / 2), 75, 100); }
		FRect preview() const { return at(463, 93, 75, 100); }
		FRect hire() const { return at(417, 103, 28, 20); }
		FRect dismiss() const { return at(417, 148, 28, 20); }
		FRect view() const { return at(437, 63, 125, 24); }
		FRect exit() const { return at(471, 556, 125, 24); }
		FRect done() const { return at(651, 556, 125, 24); }
		FRect chatLog() const { return at(28, 512, 402, 78); }
		FRect chatLabel() const { return at(490, 512, 54, 24); }
		FRect chatField() const { return at(545, 512, 238, 24); }
	};
	MpRecruitsLayout mpRecruitsLayout(float2 vp) {
		return {float2(std::floor((vp.x - 800.0f) * 0.5f), std::floor((vp.y - 600.0f) * 0.5f))};
	}

	const CustomSoldierDef *recruitDef(int grid_idx) {
		const auto &pool = mpPremadePool();
		auto order = mpRecruitOrder();
		if(grid_idx < 0 || grid_idx >= (int)order.size())
			return nullptr;
		return &pool[order[grid_idx]];
	}
}

void Controller::drawMpCheckMark(Canvas2D &canvas, const FRect &r, IColor color) {
	// A small tick: down-right stroke then the long up-right one (2 px thick)
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	float sx = r.width() / 7.0f, sy = r.height() / 7.0f;
	static const int2 pts[] = {{0, 3}, {1, 4}, {2, 5}, {3, 4}, {4, 3}, {5, 2}, {6, 1}, {7, 0}};
	for(auto p : pts) {
		float x = r.x() + p.x * sx, y = r.y() + p.y * sy;
		canvas.addFilledRect(FRect(x, y, x + max(1.0f, sx), y + max(2.0f, sy * 2.0f)), FColor(color));
	}
	canvas.setMaterial({});
}

void Controller::drawMpChatLog(Canvas2D &canvas, const FRect &log,
							   const std::deque<string> &chat) const {
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	auto &font = res::getFont("liberation_16");
	const Color green(*retail_markup::tagColor("Fg", IColor())), name_col(retail_markup::labelColor());
	vector<string> nicks;
	if(dm)
		for(const auto &stat : dm->stats())
			nicks.push_back(stat.nick_name.empty() ? format("Player%", stat.client_id) : stat.nick_name);
	float clh = float(font.lineHeight());
	int max_lines = max(1, int(log.height() / (clh + 1.0f)));
	// Lines word-wrapped to the CRT; the first part of a player's line carries the dot and name
	struct Part {
		int slot = -1;
		string name, text;
	};
	vector<Part> parts;
	for(int n = max(0, (int)chat.size() - max_lines); n < (int)chat.size(); n++) {
		Part first;
		string body = chat[n];
		string name, rest;
		if(mpSplitChatLine(chat[n], nicks, name, rest)) {
			for(int i = 0; i < (int)nicks.size(); i++)
				if(nicks[i] == name)
					first.slot = i;
			first.name = name + ": ";
			body = rest;
		}
		float indent = 6.0f + float(font.evalExtents(first.name).width());
		string wrapped = wrap(font, body, max(40.0f, log.width() - 8.0f - indent));
		bool is_first = true;
		for(const string &line : tokenize(wrapped, '\n')) {
			Part p = is_first ? first : Part();
			p.text = line;
			parts.push_back(p);
			is_first = false;
		}
		if(wrapped.empty())
			parts.push_back(first);
	}
	int first = max(0, (int)parts.size() - max_lines);
	float y = log.y();
	for(int n = first; n < (int)parts.size(); n++, y += clh + 1.0f) {
		const auto &p = parts[n];
		float x = log.x() + 2.0f;
		if(!p.name.empty()) {
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			float cy = y + clh * 0.5f;
			canvas.addFilledRect(FRect(x, cy - 2.0f, x + 4.0f, cy + 2.0f),
								 FColor(mpPlayerColor(p.slot)));
			canvas.setMaterial({});
			x += 6.0f;
			res::drawText(font, canvas, float2(x, y), {name_col, ColorId::black}, p.name);
			x += float(font.evalExtents(p.name).width());
		}
		res::drawText(font, canvas, float2(x, y), {green, ColorId::black}, p.text);
	}
}

void Controller::updateMpScreens(double time_diff) {
	auto *dm = dynamic_cast<DeathMatchClient *>(m_game_mode);
	auto &rs = m_mp_recruits;
	if(!dm) {
		rs = {};
		m_mp_recruit_view = -1;
		m_mp_scores_held = false;
		return;
	}
	// r7_A_st1: START GAME with a player not ready -> "Not all players were ready" (OK)
	for(auto &msg : dm->drainNoticeBoxes())
		openWarningBox(msg, {}, true);
	int own = dm->currentClientId();
	const GameClient *client = dm->currentClient();
	bool has_squad = client && !client->pcs.empty();
	bool in_game = dm->hasJoined() && !dm->isLobby() && !dm->isMatchOver() &&
				   !dm->isClientWaiting(own) && !m_game_setup.open;
	if(has_squad || !in_game || dm->isLocalSpectator())
		rs.done = false;
	if(!in_game)
		rs.timed_out = false;
	bool want = in_game && !has_squad && !rs.done && !rs.timed_out && !dm->isLocalSpectator() &&
				!dm->serverOptions().custom_chars && !mpPremadePool().empty();
	if(want && !rs.open) {
		rs = {};
		rs.open = true;
		m_mp_recruit_view = -1;
		m_mp_chat_open = false;
	} else if(!want && rs.open) {
		rs.open = false;
		m_mp_recruit_view = -1;
	}
	if(rs.open) {
		rs.elapsed += time_diff;
		// Out of time (0x4d8520): squad_outOfTime in a message box; RECRUITS closes with 0x10
		// and sends nothing. The server puts the player back in the game setup lobby.
		int limit = dm->serverOptions().squad_select_time;
		if(limit > 0 && rs.elapsed >= double(limit)) {
			rs.open = false;
			rs.timed_out = true;
			m_mp_recruit_view = -1;
			openWarningBox(text("squad_outOfTime", "You have run out of time."), {}, true);
		}
	}

	const auto &input = m_gfx_device.window_ref->inputState();
	// CONNECTING (0x63fc50 titled Connecting) is up from the squad pick until the start
	// message; only then does held Tab show SCORES (session+0x24d, 0x476041)
	m_mp_connecting = in_game && !rs.open && dm->isConnecting();
	m_mp_scores_held = in_game && !rs.open && !m_mp_connecting && !m_mp_chat_open &&
					   m_hub_modal == HubModal::none && input.isKeyPressed(InputKey::tab);
}

bool Controller::handleMpRecruitsInput(const InputEvent &event) {
	auto &rs = m_mp_recruits;
	auto *dm = dynamic_cast<DeathMatchClient *>(m_game_mode);
	if(!rs.open && rs.swallow_up && event.mouseButtonUp(InputButton::left)) {
		rs.swallow_up = false;
		return true;
	}
	if(!rs.open || !dm)
		return false;
	float2 vp = float2(m_gfx_device.window_ref->size());
	MpRecruitsLayout lay = mpRecruitsLayout(vp);
	int count = (int)mpRecruitOrder().size();
	int max_squad = clamp(dm->maxSquadSize(), 1, 6);
	int cap = dm->pointBudget();

	// VIEW: the char sheet over the screen until its DONE
	if(m_mp_recruit_view >= 0) {
		if(event.keyDown(InputKey::esc)) {
			m_mp_recruit_view = -1;
			return true;
		}
		if(event.mouseButtonDown(InputButton::left))
			handleMpCharSheetClick(float2(event.mousePos()));
		return event.isMouseEvent() || event.isKeyEvent();
	}
	if(rs.chat_focus) {
		if(event.keyDown(InputKey::esc)) {
			rs.chat_focus = false;
			rs.buf.clear();
			return true;
		}
		if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) {
			if(!rs.buf.empty())
				dm->sendChatMessage(rs.buf);
			rs.buf.clear();
			rs.chat_focus = false;
			return true;
		}
		if(event.keyDownAuto(InputKey::backspace)) {
			if(!rs.buf.empty())
				rs.buf.pop_back();
			return true;
		}
		if(event.type() == InputEventType::key_char) {
			int ch = (int)event.keyChar();
			if(ch >= 32 && ch < 127 && (int)rs.buf.size() < 160)
				rs.buf.push_back((char)ch);
			return true;
		}
		if(!event.mouseButtonDown(InputButton::left))
			return event.isMouseEvent() || event.isKeyEvent();
		rs.chat_focus = false;
	}
	if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) {
		rs.chat_focus = true;
		return true;
	}
	int grid_rows = (count + MpRecruitsLayout::cols - 1) / MpRecruitsLayout::cols;
	int max_scroll = max(0, grid_rows - 3);
	if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
		rs.scroll = clamp(rs.scroll + (event.mouseWheel() > 0 ? -1 : 1), 0, max_scroll);
		return true;
	}
	if(!event.mouseButtonDown(InputButton::left))
		return event.isMouseEvent() || event.isKeyEvent();

	float2 mp = float2(event.mousePos());
	auto selectedGridIdx = [&]() {
		if(rs.sel >= 0)
			return rs.sel;
		int j = -1 - rs.sel;
		return j < (int)rs.squad.size() ? rs.squad[j] : -1;
	};
	if(inRect(mp, lay.gridArea())) {
		for(int i = 0; i < MpRecruitsLayout::cols * MpRecruitsLayout::rows; i++) {
			int idx = rs.scroll * MpRecruitsLayout::cols + i;
			if(idx < count && inRect(mp, lay.grid(i)))
				rs.sel = idx;
		}
		return true;
	}
	if(inRect(mp, lay.scrollbar())) {
		float t = (mp.y - lay.scrollbar().y()) / max(1.0f, lay.scrollbar().height());
		rs.scroll = clamp(int(t * float(max_scroll + 1)), 0, max_scroll);
		return true;
	}
	for(int j = 0; j < (int)rs.squad.size(); j++)
		if(inRect(mp, lay.squad(j))) {
			rs.sel = -1 - j;
			return true;
		}
	if(inRect(mp, lay.hire())) {
		const auto *def = recruitDef(rs.sel);
		// Retail lets a recruit dearer than Game Points into the squad (-> is lit for HR2999 in
		// r5_mpA_s1); DONE refuses it
		if(def && rs.sel >= 0 && !isOneOf(rs.sel, rs.squad) && (int)rs.squad.size() < max_squad)
			rs.squad.push_back(rs.sel);
		return true;
	}
	if(inRect(mp, lay.dismiss())) {
		int idx = selectedGridIdx();
		auto it = std::find(rs.squad.begin(), rs.squad.end(), idx);
		if(it != rs.squad.end()) {
			rs.squad.erase(it);
			rs.sel = idx;
		}
		return true;
	}
	if(inRect(mp, lay.view())) {
		int idx = selectedGridIdx();
		if(recruitDef(idx)) {
			m_mp_recruit_view = idx;
			m_charsheet_tab = 0;
		}
		return true;
	}
	if(inRect(mp, lay.chatField())) {
		rs.chat_focus = true;
		return true;
	}
	if(inRect(mp, lay.exit())) {
		openWarningBox(text("menu_quit", "Are you sure you want to quit?"),
					   [this]() { m_is_exiting = 1; });
		return true;
	}
	if(inRect(mp, lay.done()) && !rs.squad.empty()) {
		vector<CustomSoldierDef> squad;
		for(int idx : rs.squad)
			if(const auto *def = recruitDef(idx))
				squad.push_back(*def);
		// DONE (0x4d8230): a member dearer than Game Points shows squad_pointsMessage (<num> =
		// Game Points) in a message box and RECRUITS stays open; nothing is sent
		if(mpSquadOverCap(squad, cap)) {
			openWarningBox(mpSquadPointsMessage(text("squad_pointsMessage",
													 "You must choose a squad with less than "
													 "<num> points."),
												cap),
						   {}, true);
			return true;
		}
		int own = dm->currentClientId();
		dm->submitSquad(squad, dm->isTeamMode() ? dm->clientTeam(own) : 0);
		rs.done = true;
		rs.open = false;
		rs.swallow_up = true;
		return true;
	}
	return true;
}

void Controller::drawMpRecruits(Canvas2D &canvas) const {
	const auto &rs = m_mp_recruits;
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	if(!rs.open || !dm)
		return;
	float2 vp = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	MpRecruitsLayout lay = mpRecruitsLayout(vp);
	auto &crt_font = res::getFont("liberation_16");
	const Color green(60, 248, 0), red(220, 30, 30), label(230, 200, 75);
	int cap = dm->pointBudget();
	const auto order = mpRecruitOrder();
	const auto &pool = mpPremadePool();
	int count = (int)order.size();

	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp), FColor(0.0f, 0.0f, 0.0f, 1.0f));
	canvas.setMaterial({});
	drawGui(canvas, "back/RecruitMulti", lay.at(0, 0, 800, 600));
	auto &title_font = res::getFont(res::retailFonts() ? "bos_large" : "transformers_30");
	res::drawText(title_font, canvas, lay.at(0, 16, 800, 24),
					{label, ColorId::black, HAlign::center, VAlign::center},
					text("singleMenu_recruit", "RECRUITS"));
	string timer = mpRecruitsTimer(dm->serverOptions().squad_select_time, rs.elapsed);
	if(!timer.empty())
		res::drawText(title_font, canvas, lay.at(626, 16, 80, 28),
						{label, ColorId::black, HAlign::center, VAlign::center}, timer);

	// Portraits: green CRT tint with scan lines (as the SP recruit screen); over the Game Points
	// cap red, hired ones grey
	auto drawPortrait = [&](const string &file, const FRect &r, FColor tint) {
		if(auto tex = res::getGuiTexture("char/" + file)) {
			canvas.setMaterial({tex, IColor(tint), SimpleBlendingMode::normal});
			canvas.addFilledRect(r);
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			for(float y = r.y() + float(int(r.y() - lay.o.y + 1) % 2); y < r.ey(); y += 2.0f)
				canvas.addFilledRect(FRect(r.x(), y, r.ex(), y + 1.0f), FColor(0.0f, 0.0f, 0.0f, 0.55f));
			canvas.setMaterial({});
		}
	};
	const FColor tint_sel(0.40f, 1.0f, 0.25f, 1.0f), tint_norm(0.52f, 0.70f, 0.44f, 1.0f),
		tint_red(1.0f, 0.42f, 0.38f, 1.0f), tint_grey(0.40f, 0.40f, 0.40f, 1.0f);
	auto pts = [](int cost) { return format("% %", cost, text("name_points", "Pts.")); };

	canvas.setScissorRect(IRect(lay.gridArea()));
	for(int i = 0; i < MpRecruitsLayout::cols * MpRecruitsLayout::rows; i++) {
		int idx = rs.scroll * MpRecruitsLayout::cols + i;
		if(idx >= count)
			break;
		const auto &def = pool[order[idx]];
		FRect r = lay.grid(i);
		int cost = mpSoldierCost(def);
		bool over = mpRecruitOverCap(cost, cap);
		bool hired = isOneOf(idx, rs.squad);
		drawPortrait(mpRecruitFile(def), r,
					 hired ? tint_grey : over ? tint_red : idx == rs.sel ? tint_sel : tint_norm);
		// r5_mpA2_three: a hired recruit's price is grey
		res::drawText(crt_font, canvas, FRect(r.x(), r.ey() - 14.0f, r.ex(), r.ey()),
					  {hired ? Color(170, 170, 170) : over ? red : green, ColorId::black,
					   HAlign::center, VAlign::center},
					  pts(cost));
	}
	canvas.setScissorRect(none);
	// Scrollbar thumb
	{
		int grid_rows = (count + MpRecruitsLayout::cols - 1) / MpRecruitsLayout::cols;
		FRect bar = lay.scrollbar();
		float frac = grid_rows > 0 ? min(1.0f, 3.4f / float(grid_rows)) : 1.0f;
		float th = bar.height() * frac;
		float t = grid_rows > 3 ? float(rs.scroll) / float(grid_rows - 3) : 0.0f;
		float ty = bar.y() + (bar.height() - th) * t;
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(bar.x() + 3.0f, ty, bar.ex() - 3.0f, ty + th),
							 FColor(0.10f, 0.55f, 0.05f, 1.0f));
		canvas.setMaterial({});
	}

	// Squad panel
	res::drawText(crt_font, canvas, lay.at(640, 70, 140, 12).min(), {green, ColorId::black}, pts(cap));
	for(int j = 0; j < (int)rs.squad.size() && j < 6; j++) {
		const auto &def = pool[order[rs.squad[j]]];
		drawPortrait(mpRecruitFile(def), lay.squad(j), rs.sel == -1 - j ? tint_sel : tint_norm);
		FRect r = lay.squad(j);
		if(rs.sel == -1 - j) { // the picked squad member has a green frame (r5_mpA2_three)
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addRect(r, FColor(green));
			canvas.setMaterial({});
		}
		res::drawText(crt_font, canvas, FRect(r.x(), r.ey() - 14.0f, r.ex(), r.ey()),
					  {green, ColorId::black, HAlign::center, VAlign::center},
					  pts(mpSoldierCost(def)));
	}

	// Selection: preview, name, description and price
	int sel_idx = rs.sel >= 0 ? rs.sel : (-1 - rs.sel < (int)rs.squad.size() ? rs.squad[-1 - rs.sel] : -1);
	auto drawArrow = [&](const FRect &r, const char *tex_name, bool enabled) {
		if(auto tex = res::getGuiTexture(tex_name)) {
			IColor tint = enabled ? IColor(ColorId::white) : IColor(FColor(0.45f, 0.45f, 0.45f, 1.0f));
			canvas.setMaterial({tex, tint, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(r.min(), r.min() + float2(tex->size2D())));
			canvas.setMaterial({});
		}
	};
	int max_squad = clamp(dm->maxSquadSize(), 1, 6);
	bool can_hire = false;
	if(sel_idx >= 0 && sel_idx < count && rs.sel >= 0)
		can_hire = !isOneOf(sel_idx, rs.squad) && (int)rs.squad.size() < max_squad;
	drawArrow(lay.hire(), "btn/ArrowR_Up", can_hire);
	drawArrow(lay.dismiss(), "btn/ArrowL_Up", isOneOf(sel_idx, rs.squad));
	auto drawPlate = [&](const FRect &btn, const string &label_text) {
		drawGui(canvas, "btn/small/1", btn);
		drawGui(canvas, inRect(mpos, btn) ? "btn/small/dn" : "btn/small/up",
				FRect(btn.x(), btn.y(), btn.x() + 27.0f, btn.y() + 22.0f));
		res::getFont(res::retailFonts() ? "bos_medium" : "transformers_20")
			.draw(canvas, FRect(btn.x() + 32.0f, btn.y(), btn.ex(), btn.ey()),
				  {label, ColorId::black, HAlign::left, VAlign::center}, label_text);
	};
	drawPlate(lay.view(), text("char_view", "VIEW"));
	drawPlate(lay.exit(), text("genericGui_exit", "EXIT"));
	drawPlate(lay.done(), text("genericGui_done", "DONE"));
	if(sel_idx >= 0 && sel_idx < count) {
		const auto &def = pool[order[sel_idx]];
		drawPortrait(mpRecruitFile(def), lay.preview(), tint_sel);
		FRect t = lay.at(426, 201, 150, 242);
		res::drawText(crt_font, canvas, t.min(), {green, ColorId::black}, mpRecruitName(def));
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(t.x(), t.y() + 11, t.x() + 150.0f, t.y() + 12), FColor(green));
		canvas.addFilledRect(FRect(t.x(), t.ey() - 6, t.x() + 150.0f, t.ey() - 5), FColor(green));
		canvas.setMaterial({});
		float y = t.y() + 14.0f, lh = float(crt_font.lineHeight()) + 1.0f;
		string desc = locale::get(("desc_" + mpRecruitFile(def)).c_str(), "");
		string wrapped = wrap(crt_font, retail_markup::strip(desc), t.width());
		for(auto &line : tokenize(wrapped, '\n'))
			if(y + lh <= t.ey() - 8.0f) {
				res::drawText(crt_font, canvas, float2(t.x(), y), {green, ColorId::black}, line);
				y += lh;
			}
		int cost = mpSoldierCost(def);
		res::drawText(crt_font, canvas, float2(t.x(), t.ey() - 4.0f),
					  {mpRecruitOverCap(cost, cap) ? red : green, ColorId::black}, pts(cost));
	}

	// Chat
	drawMpChatLog(canvas, lay.chatLog(), dm->chatLog());
	res::getFont(res::retailFonts() ? "bos_medium" : "transformers_20")
		.draw(canvas, lay.chatLabel(), {label, ColorId::black, HAlign::right, VAlign::center},
			  text("gameSetupChatTitle", "Chat:"));
	if(rs.chat_focus)
		res::drawText(crt_font, canvas, lay.chatField() + float2(4.0f, 0.0f),
					  {green, ColorId::black, HAlign::left, VAlign::center},
					  rs.buf + ((int(getTime() * 2.0) & 1) ? "_" : " "));

	if(m_mp_recruit_view >= 0)
		drawCharSheetModal(canvas);
}

// back/player_list (607x468) over the map, centred above the HUD
static float2 playerListOrigin(float2 vp) {
	float2 size(607.0f, 468.0f);
	return float2(std::floor((vp.x - size.x) * 0.5f),
				  max(4.0f, std::floor((vp.y - 128.0f - size.y) * 0.5f)));
}

// CONNECTING rows (measured on r5_mpA_store2, widget at its top left): 18-px rows from y 122;
// the local player's dot at x 37 and the name at 47; a dot in the player's colour at 331; the
// status at 378; Kick at 514 on the other players' rows for the host
static FRect connectKickRect(float2 o, int row) {
	float y = 122.0f + 18.0f * float(row);
	return FRect(o + float2(510.0f, y - 2.0f), o + float2(560.0f, y + 15.0f));
}

bool Controller::handleMpConnectingInput(const InputEvent &event) {
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	if(!m_mp_connecting || !dm || !event.mouseButtonDown(InputButton::left))
		return false;
	float2 vp = float2(m_gfx_device.window_ref->size());
	float2 o = playerListOrigin(vp);
	float2 mp = float2(event.mousePos());
	if(!inRect(mp, FRect(o, o + float2(607.0f, 468.0f))))
		return false;
	// Kick column: the host only (session+0x248 is the host's player manager)
	if(gameSetupIsHost()) {
		int own = dm->currentClientId(), row = 0;
		for(const auto &st : dm->stats()) {
			if(st.client_id != own && inRect(mp, connectKickRect(o, row))) {
				string name = st.nick_name.empty() ? format("Player%", st.client_id) : st.nick_name;
				string msg = text("confirm_kick", "Are you sure you wish to kick player <name>?");
				if(auto pos = msg.find("<name>"); pos != string::npos)
					msg.replace(pos, 6, name);
				int cid = st.client_id;
				openWarningBox(msg, [this, cid]() { sendGameSetupCommand(format("/kick %", cid)); });
			}
			row++;
		}
	}
	return true;
}

void Controller::drawMpScores(Canvas2D &canvas) const {
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	if((!m_mp_scores_held && !m_mp_connecting) || !dm)
		return;
	float2 vp = float2(canvas.viewport().size());
	float2 size(607.0f, 468.0f);
	float2 o = playerListOrigin(vp);
	auto at = [&](float x0, float y0, float x1, float y1) { return FRect(o + float2(x0, y0), o + float2(x1, y1)); };
	if(!drawGui(canvas, "back/player_list", FRect(o, o + size))) {
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(o, o + size), FColor(0.05f, 0.05f, 0.05f, 0.95f));
		canvas.setMaterial({});
	}
	const Color plate(225, 190, 80), white(255, 255, 255), dark(16, 16, 16);
	auto &title_font = res::getFont(res::retailFonts() ? "bos_large" : "transformers_30");
	auto &hdr_font = res::getFont(res::retailFonts() ? "bos_medium" : "transformers_20");
	auto &font = res::getFont("liberation_16");
	auto upper = [](string s) {
		for(char &c : s)
			c = (char)std::toupper((unsigned char)c);
		return s;
	};
	if(m_mp_connecting) {
		// The same widget titled Connecting (session+0x24d == 0): Players / Status
		res::drawText(title_font, canvas, at(200, 18, 406, 46),
						{plate, ColorId::black, HAlign::center, VAlign::center},
						upper(text("connectList_connect", "Connecting")));
		res::drawText(hdr_font, canvas, at(40, 62, 200, 84),
					  {plate, ColorId::black, HAlign::left, VAlign::center},
					  text("connectList_players", "Players"));
		res::drawText(hdr_font, canvas, at(328, 62, 480, 84),
					  {plate, ColorId::black, HAlign::left, VAlign::center},
					  text("connectList_status", "Status"));
		int own = dm->currentClientId(), slot = 0;
		bool host = gameSetupIsHost();
		float y = 122.0f;
		canvas.setScissorRect(IRect(at(28, 118, 580, 440)));
		for(const auto &st : dm->stats()) {
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			auto status = dm->connectListStatus(st.client_id);
			if(st.client_id == own)
				canvas.addFilledRect(at(37, y + 4, 42, y + 9), FColor(mpPlayerColor(slot)));
			// Row draw 0x6420f0 (FINDINGS R7.2): status-code many dots (0 lobby .. 4 ready)
			for(int i = 0; i < mpConnectStatusDots(status); i++)
				canvas.addFilledRect(at(mpConnectDotX(i), y + 4, mpConnectDotX(i) + 5, y + 9),
									 FColor(mpPlayerColor(slot)));
			canvas.setMaterial({});
			string name = st.nick_name.empty() ? format("Player%", st.client_id) : st.nick_name;
			res::drawText(font, canvas, at(47, y, 320, y + 13),
					  {white, ColorId::black, HAlign::left, VAlign::center}, name);
			res::drawText(font, canvas, at(378, y, 510, y + 13),
					  {white, ColorId::black, HAlign::left, VAlign::center},
					  mpConnectStatusText(status));
			if(host && st.client_id != own)
				res::drawText(font, canvas, at(514, y, 570, y + 13),
						  {white, ColorId::black, HAlign::left, VAlign::center},
						  text("connectList_kick", "Kick"));
			y += 18.0f;
			slot++;
		}
		canvas.setScissorRect(none);
		return;
	}
	res::drawText(title_font, canvas, at(200, 18, 406, 46), {plate, ColorId::black, HAlign::center, VAlign::center},
					upper(text("scoreList_score", "Scores")));
	res::drawText(hdr_font, canvas, at(40, 62, 200, 84), {plate, ColorId::black, HAlign::left, VAlign::center},
				  text("scoreList_teams", "Teams"));
	res::drawText(hdr_font, canvas, at(332, 62, 432, 84), {plate, ColorId::black, HAlign::center, VAlign::center},
				  text("scoreList_frags", "Frags"));
	res::drawText(hdr_font, canvas, at(432, 62, 532, 84), {plate, ColorId::black, HAlign::center, VAlign::center},
				  text("scoreList_alive", "Alive"));

	int own = dm->currentClientId();
	vector<MpScoreEntry> entries;
	vector<int> slots;
	for(const auto &st : dm->stats()) {
		MpScoreEntry e;
		e.client_id = st.client_id;
		e.name = st.nick_name.empty() ? format("Player%", st.client_id) : st.nick_name;
		e.team = dm->isTeamMode() ? dm->clientTeam(st.client_id) : -1;
		e.frags = st.kills;
		if(const GameClient *gc = dm->client(st.client_id)) {
			e.total = (int)gc->pcs.size();
			for(const auto &pc : gc->pcs)
				if(const Actor *a = m_world->refEntity<Actor>(pc.entityRef()); a && !a->isDead())
					e.alive++;
		}
		slots.push_back((int)entries.size());
		entries.push_back(e);
	}
	int own_team = dm->isTeamMode() ? dm->clientTeam(own) : -1;
	auto lines = mpScoreLines(entries, dm->teamCount());
	float y = 122.0f;
	canvas.setScissorRect(IRect(at(28, 118, 580, 440)));
	for(const auto &line : lines) {
		if(line.team_bar) {
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(at(32, y, 534, y + 13), line.team == own_team ? FColor(0.0f, 1.0f, 0.0f, 1.0f)
																			  : FColor(1.0f, 0.0f, 0.0f, 1.0f));
			canvas.setMaterial({});
			res::drawText(font, canvas, at(37, y, 300, y + 13), {dark, ColorId::transparent, HAlign::left, VAlign::center},
					  mpTeamName(string(m_world->mapName()), line.team));
		} else {
			const auto &e = *line.entry;
			if(e.client_id == own) {
				int slot = int(&e - entries.data());
				canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
				FRect dot = at(37, y + 4, 42, y + 9);
				canvas.addFilledRect(dot, FColor(mpPlayerColor(slots[slot])));
				canvas.setMaterial({});
			}
			res::drawText(font, canvas, at(47, y, 330, y + 13), {white, ColorId::black, HAlign::left, VAlign::center},
					  e.name);
			res::drawText(font, canvas, at(332, y, 432, y + 13), {white, ColorId::black, HAlign::center, VAlign::center},
					  toString(e.frags));
			res::drawText(font, canvas, at(439, y, 539, y + 13), {white, ColorId::black, HAlign::center, VAlign::center},
					  format("%/%", e.alive, e.total));
		}
		y += 18.0f;
	}
	canvas.setScissorRect(none);
}

}
