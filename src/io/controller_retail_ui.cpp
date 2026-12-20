// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail Fallout Tactics UI layer for the tactical Controller:
// - core/keys.cfg hotkeys (catalogue 4a / help.txt)
// - WarningBox confirmations (catalogue 4d.11)

#include "io/controller.h"

#include "game/actor.h"
#include "game/retail_formulas.h"
#include "game/all_orders.h"
#include "game/pc_controller.h"
#include "game/single_player_mode.h"
#include "hud/hud.h"
#include "res_manager.h"
#include "sys/gfx_device.h"
#include "sys/locale.h"
#include "sys/retail_keys.h"

#include <cmath>
#include <filesystem>
#include <fwk/gfx/canvas_2d.h>
#include "game/combat_text.h"
#include "game/death_match.h"
#include "game/mp_screens.h"
#include "hud/main_panel.h"
#include <fwk/gfx/font.h>
#include <map>
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

namespace io {

namespace {

	// Retail locale string with "\n" escapes expanded.
	string retailText(const char *key, const char *fallback) {
		string text = locale::get(key, fallback);
		string out;
		for(size_t i = 0; i < text.size(); i++) {
			if(text[i] == '\\' && i + 1 < text.size() && text[i + 1] == 'n') {
				out.push_back('\n');
				i++;
			} else {
				out.push_back(text[i]);
			}
		}
		return out;
	}

	bool inRect(float2 p, const FRect &r) {
		return p.x >= r.x() && p.x < r.ex() && p.y >= r.y() && p.y < r.ey();
	}

	CombatMode s_pre_tb_mode = CombatMode::real_time;

	// WarningBox layout (generic retail window: panelFace body + WarningBox title strip)
	FRect warningBoxRect(float2 vp) {
		float w = 360.0f, h = 170.0f;
		float2 tl(std::floor((vp.x - w) * 0.5f), std::floor((vp.y - h) * 0.5f));
		return FRect(tl, tl + float2(w, h));
	}
	FRect warningButtonRect(const FRect &box, int idx, bool ok_only) {
		float bw = 125.0f, bh = 24.0f;
		float y = box.ey() - bh - 14.0f;
		if(ok_only)
			return FRect(float2(box.center().x - bw * 0.5f, y), float2(box.center().x + bw * 0.5f, y + bh));
		float gap = 24.0f;
		float x0 = box.center().x - bw - gap * 0.5f;
		float x = x0 + idx * (bw + gap);
		return FRect(float2(x, y), float2(x + bw, y + bh));
	}

	void drawSmallButton(Canvas2D &canvas, const FRect &r, const string &label, bool hover) {
		if(auto bar = res::getGuiTexture("btn/small/0")) {
			canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(r);
		} else {
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(r, FColor(0.25f, 0.22f, 0.15f, 1.0f));
		}
		float led_w = 27.0f * r.height() / 24.0f;
		if(auto led = res::getGuiTexture(hover ? "btn/small/dn" : "btn/small/up")) {
			canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(r.x(), r.y(), r.x() + led_w, r.y() + r.height() * 22.0f / 24.0f));
		}
		canvas.setMaterial({});
		// Retail small-plate labels: fnt_medium, fill #E6C84B, no hover change, 32 px into the
		// plate (retail4: r4_encounter_raiders, r4_mp2)
		auto &font = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
		res::drawText(font, canvas, FRect(r.x() + 32.0f * r.height() / 24.0f, r.y(), r.ex(), r.ey()),
				  {Color(230, 200, 75), ColorId::black, HAlign::left, VAlign::center}, label);
	}

}

// ---------------------------------------------------------------------------------------------
// WarningBox

void Controller::openWarningBox(string text, std::function<void()> on_yes, bool ok_only) {
	m_warning_box.open = true;
	m_warning_box.ok_only = ok_only;
	m_warning_box.text = std::move(text);
	m_warning_box.on_yes = std::move(on_yes);
}

bool Controller::handleWarningBoxInput(const InputEvent &event) {
	if(!m_warning_box.open)
		return false;
	auto accept = [&]() {
		auto cb = std::move(m_warning_box.on_yes);
		m_warning_box = {};
		if(cb)
			cb();
	};
	auto reject = [&]() { m_warning_box = {}; };

	if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
	   event.keyDown('y') || event.keyDown('Y')) {
		accept();
		return true;
	}
	if(event.keyDown(InputKey::esc) || event.keyDown('n') || event.keyDown('N')) {
		if(m_warning_box.ok_only)
			accept();
		else
			reject();
		return true;
	}
	if(event.mouseButtonDown(InputButton::left)) {
		float2 vp = float2(m_gfx_device.window_ref->size());
		FRect box = warningBoxRect(vp);
		float2 mpos = float2(event.mousePos());
		if(inRect(mpos, warningButtonRect(box, 0, m_warning_box.ok_only)))
			accept();
		else if(!m_warning_box.ok_only && inRect(mpos, warningButtonRect(box, 1, false)))
			reject();
		return true;
	}
	// Modal: swallow everything else
	return event.isKeyEvent() || event.isMouseEvent() || event.type() == InputEventType::key_char;
}

void Controller::drawWarningBox(Canvas2D &canvas) const {
	if(!m_warning_box.open)
		return;
	float2 vp = float2(canvas.viewport().size());
	FRect box = warningBoxRect(vp);

	// def_style.cfg panel colours: light 128, face 64, shadow 32, dark shadow 0
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0, 0), vp), FColor(0.0f, 0.0f, 0.0f, 0.35f));
	canvas.addFilledRect(box, FColor(Color(64, 64, 64)));
	canvas.addFilledRect(FRect(box.x(), box.y(), box.ex(), box.y() + 1), FColor(Color(128, 128, 128)));
	canvas.addFilledRect(FRect(box.x(), box.y(), box.x() + 1, box.ey()), FColor(Color(128, 128, 128)));
	canvas.addFilledRect(FRect(box.x(), box.ey() - 1, box.ex(), box.ey()), FColor(Color(0, 0, 0)));
	canvas.addFilledRect(FRect(box.ex() - 1, box.y(), box.ex(), box.ey()), FColor(Color(0, 0, 0)));
	canvas.addFilledRect(FRect(box.x() + 1, box.ey() - 2, box.ex() - 1, box.ey() - 1),
						 FColor(Color(32, 32, 32)));

	// Title strip (back/WarningBox.zar, 132x22) stretched across the top
	FRect title(box.x() + 4, box.y() + 4, box.ex() - 4, box.y() + 26);
	if(auto strip = res::getGuiTexture("back/WarningBox")) {
		canvas.setMaterial({strip, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(title);
	} else {
		canvas.addFilledRect(title, FColor(Color(0, 255, 0)));
	}
	canvas.setMaterial({});

	auto &font = res::getFont("liberation_16");
	res::drawText(font, canvas, title, {Color(255, 200, 0), ColorId::black, HAlign::center, VAlign::center},
			  m_warning_box.ok_only ? locale::get("genericGui_error", "Error") :
									  locale::get("genericGui_warning", "Warning"));

	// Message (def_style color_buttonText = (60,248,0))
	FRect text_rect(box.x() + 16, title.ey() + 8, box.ex() - 16, box.ey() - 48);
	float line_h = 18.0f;
	vector<string> lines;
	{
		string cur;
		for(char c : m_warning_box.text) {
			if(c == '\n') {
				lines.push_back(cur);
				cur.clear();
			} else {
				cur.push_back(c);
			}
		}
		lines.push_back(cur);
	}
	// Word-wrap long lines
	vector<string> wrapped;
	for(auto &line : lines) {
		string cur;
		string word;
		auto flushWord = [&]() {
			string test = cur.empty() ? word : cur + " " + word;
			if(!cur.empty() && font.evalExtents(test).width() > text_rect.width()) {
				wrapped.push_back(cur);
				cur = word;
			} else {
				cur = test;
			}
			word.clear();
		};
		for(char c : line) {
			if(c == ' ')
				flushWord();
			else
				word.push_back(c);
		}
		flushWord();
		wrapped.push_back(cur);
	}
	float total_h = line_h * wrapped.size();
	float y = text_rect.y() + max(0.0f, (text_rect.height() - total_h) * 0.5f);
	for(auto &line : wrapped) {
		res::drawText(font, canvas, FRect(text_rect.x(), y, text_rect.ex(), y + line_h),
				  {Color(60, 248, 0), ColorId::black, HAlign::center, VAlign::center}, line);
		y += line_h;
	}

	float2 mpos = float2(m_last_mouse_pos);
	if(m_warning_box.ok_only) {
		FRect b = warningButtonRect(box, 0, true);
		drawSmallButton(canvas, b, locale::get("genericGui_ok", "OK"), inRect(mpos, b));
	} else {
		FRect yes = warningButtonRect(box, 0, false), no = warningButtonRect(box, 1, false);
		drawSmallButton(canvas, yes, locale::get("genericGui_yes", "YES"), inRect(mpos, yes));
		drawSmallButton(canvas, no, locale::get("genericGui_no", "NO"), inRect(mpos, no));
	}
}

void Controller::drawRetailUiOverlays(Canvas2D &canvas) const {
	drawEndTurnPanel(canvas);
	drawAccuracyGauge(canvas);
	drawTargetWindow(canvas);
	drawPerkWindow(canvas);
	drawTagPicker(canvas);
	drawMpScores(canvas);
	drawMpRecruits(canvas);
	drawGameSetup(canvas);
	drawWarningBox(canvas);
}

void Controller::appendCombatLog(string line) {
	if(line.empty())
		return;
	m_combat_log.push_back(std::move(line));
	while(m_combat_log.size() > 40)
		m_combat_log.pop_front();
	m_combat_log_scroll = 0;
}

template <class Vec, class Pred> static void eraseIf(Vec &vec, Pred pred) {
	vec.erase(std::remove_if(vec.begin(), vec.end(), pred), vec.end());
}

// Retail floating text (BOS.exe 0x4a04a3..0x4a050e): lifetime clamp(400 ms x length, 1 s, 6 s)
static float popupLife(const string &text) { return retailFloatingTextSeconds(int(text.size())); }

void Controller::updateRetailCombatText(double time_diff) {
	combat_text::setOptions(m_config.message_flow, m_config.language_filter,
							m_config.violence_level);
	for(auto &msg : combat_text::drainMessages()) {
		if(!combat_text::passesMessageFlow(msg.cls, m_config.message_flow))
			continue;
		appendCombatLog(m_config.language_filter ? combat_text::filterLanguage(msg.text) :
												   std::move(msg.text));
	}
	for(auto &p : combat_text::drainPopups()) {
		// One bark per speaker; a new status popup replaces an older bark
		eraseIf(m_combat_popups, [&](const CombatPopup &old) {
			return old.target == p.target && (old.is_bark || p.is_bark);
		});
		CombatPopup popup;
		popup.target = p.target;
		popup.text = std::move(p.text);
		popup.is_bark = p.is_bark;
		m_combat_popups.push_back(std::move(popup));
	}
	if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode)) {
		// MP Say: floating text over the speaker's unit in the speaker's colour (retail
		// 0x4776e0 -> 0x4a0420: the lifetime of all floating text, one text per unit)
		// Slot = the speaker's place in the player list, as the lobby colours it
		vector<GameClientStats> stats;
		if(auto *gmc = dynamic_cast<GameModeClient *>(m_game_mode))
			stats = gmc->stats();
		for(auto &say : dm->drainSayEvents()) {
			int slot = 0;
			for(int i = 0; i < (int)stats.size(); i++)
				if(stats[i].client_id == say.client_id)
					slot = i;
			eraseIf(m_combat_popups,
					[&](const CombatPopup &old) { return old.target == say.speaker; });
			CombatPopup popup;
			popup.target = say.speaker;
			popup.text = m_config.language_filter ? combat_text::filterLanguage(say.text) :
													std::move(say.text);
			popup.is_say = true;
			popup.color = mpPlayerColor(slot);
			m_combat_popups.push_back(std::move(popup));
		}
	}
	for(auto &p : m_combat_popups)
		p.age += float(time_diff);
	eraseIf(m_combat_popups, [&](const CombatPopup &p) {
		const Actor *a = m_world->refEntity<Actor>(p.target);
		return !a || p.age > popupLife(p.text) ||
			   (p.is_bark && (a->isDead() || a->isDying()));
	});
	if(m_combat_popups.size() > 24)
		m_combat_popups.erase(m_combat_popups.begin(),
							  m_combat_popups.begin() + (m_combat_popups.size() - 24));
}

void Controller::drawCombatPopups(Canvas2D &canvas) const {
	if(m_combat_popups.empty())
		return;
	// Retail (retail4, r4_popup_stunned): fnt_monitor_outline, pure red #FF0000 with a black
	// outline (taunts / speech white), fixed above the head, no fade until it disappears
	bool retail_font = res::retailFonts();
	auto &font = res::getFont(retail_font ? "bos_monitor_outline" : "liberation_16");
	float line_h = retail_font ? float(font.lineHeight()) + 1.0f : 16.0f;
	std::map<int, int> stack; // per-actor line offset
	for(int i = (int)m_combat_popups.size() - 1; i >= 0; i--) {
		const auto &p = m_combat_popups[i];
		const Actor *a = m_world->refEntity<Actor>(p.target);
		if(!a)
			continue;
		// A Say: shows only while this view draws the speaker as seen, not only sensed
		// (mpSayShow; retail 0x4776e0: +0xb2 0x10 set and 0x20 clear)
		if(p.is_say &&
		   mpSayShow(true, m_viewer.isEntitySeen(p.target)) != MpSayShow::label)
			continue;
		FBox bbox = a->boundingBox();
		float3 top((bbox.x() + bbox.ex()) * 0.5f, bbox.ey(), (bbox.z() + bbox.ez()) * 0.5f);
		float2 pos = worldToViewport(top);
		int line = stack[p.target.index()]++;
		pos.y -= 14.0f + float(line) * line_h;
		// Retail colours (0x8be1c8 / 0x8be1cc): taunts and speech white, combat popups red
		Color col = p.is_say ? Color(p.color) : p.is_bark ? Color(255, 255, 255) : Color(255, 0, 0);
		FRect rect(pos.x - 200.0f, pos.y - 10.0f, pos.x + 200.0f, pos.y + 10.0f);
		if(!retail_font) // the TTF fallback has no outline glyphs: draw one
			for(int dy = -1; dy <= 1; dy++)
				for(int dx = -1; dx <= 1; dx++)
					if(dx || dy)
						res::drawText(font, canvas, rect + float2(dx, dy),
								  {Color(0, 0, 0), HAlign::center, VAlign::center}, p.text);
		res::drawText(font, canvas, rect, {col, HAlign::center, VAlign::center}, p.text);
	}
}

// ---------------------------------------------------------------------------------------------
// keys.cfg hotkeys

void Controller::beginSkilldexSkill(int row_idx) {
	// 8 retail Skilldex active skills, keys 1-8 (keys.cfg: sneak, lockpick, steal, traps,
	// firstAid, doctor, science, repair) mapped onto the 18-skill SoldierRPG indices.
	static constexpr int s_skilldex_ids[8] = {8, 9, 10, 11, 6, 7, 12, 13};
	static const char *s_skilldex_names[8] = {
		"Sneak", "Lockpick", "Steal", "Traps", "First Aid", "Doctor", "Science", "Repair",
	};
	auto *sp = singlePlayerMode();
	// MP: the server runs the Skilldex skills (DeathMatchServer::useMpSkill / useMedicalSkill)
	auto *dmc = sp ? nullptr : dynamic_cast<DeathMatchClient *>(m_game_mode);
	if((!sp && !dmc) || row_idx < 0 || row_idx >= 8)
		return;
	if(m_hub_modal == HubModal::skilldex)
		closeHubModal();
	if(row_idx == 0) { // Sneak toggles immediately (retail)
		if(sp)
			sp->toggleSneak();
		else if(const Actor *actor = getActor(); actor && !actor->isDead())
			dmc->sendSkill(actor->ref(), actor->ref(), s_skilldex_ids[0]);
		return;
	}
	m_cursor_mode = CursorMode::skill_target;
	m_active_skill_id = s_skilldex_ids[row_idx];
	m_pending_skill_target_ref = EntityRef();
	m_pending_skill_id = -1;
	showHudNotification(stdFormat("Select target for %s.", s_skilldex_names[row_idx]), 3.5f,
						false);
}

// --- mp30: the commanded squad, SP and MP ------------------------------------------------------
int Controller::squadCount() const {
	if(const auto *sp = singlePlayerMode())
		return sp->pcCount();
	const GameClient *client = m_game_mode ? m_game_mode->currentClient() : nullptr;
	return client ? (int)client->pcs.size() : 0;
}

const PlayableCharacter *Controller::squadPC(int idx) const {
	if(const auto *sp = singlePlayerMode())
		return sp->pcAt(idx);
	const GameClient *client = m_game_mode ? m_game_mode->currentClient() : nullptr;
	return client && idx >= 0 && idx < (int)client->pcs.size() ? &client->pcs[idx] : nullptr;
}

const Actor *Controller::squadActor(int idx) const {
	const PlayableCharacter *member = squadPC(idx);
	const Actor *act = member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
	return act && !act->isDead() && !act->isDying() ? act : nullptr;
}

int Controller::squadActiveIndex() const {
	if(const auto *sp = singlePlayerMode())
		return sp->activePCIndex();
	int count = squadCount();
	return count > 0 ? clamp(m_mp_active_pc, 0, count - 1) : 0;
}

void Controller::squadSelect(int idx) {
	if(auto *sp = singlePlayerMode())
		sp->selectPC(idx);
	else
		m_mp_active_pc = idx;
	updatePC();
}

bool Controller::squadSelectRefused(int idx) const {
	if(const auto *sp = singlePlayerMode())
		return sp->combatMode() == CombatMode::itb && idx != sp->activePCIndex();
	// MP Individual mode (world+0x427 = 1): the unit whose turn it is has the selection bit
	// (0x509bd0 / 0x50abd0); the others wait for their own turn
	const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode);
	if(!dm || dm->turnBasedMode() != 1)
		return false;
	const PlayableCharacter *member = squadPC(idx);
	return !member || member->entityRef() != dm->activeTurnUnit();
}

vector<EntityRef> Controller::mpSelectedUnits() const {
	vector<EntityRef> out;
	if(singlePlayerMode() || !dynamic_cast<const DeathMatchClient *>(m_game_mode))
		return out;
	auto add = [&](int idx) {
		if(const Actor *act = squadActor(idx); act && !isOneOf(act->ref(), out))
			out.push_back(act->ref());
	};
	add(squadActiveIndex());
	if(m_command_all_squad) {
		for(int i = 0; i < squadCount(); i++)
			add(i);
	} else {
		for(int idx : m_selected_pcs)
			add(idx);
	}
	return out;
}

void Controller::mpFollowTurnUnit() {
	const auto *dm = dynamic_cast<const DeathMatchClient *>(m_game_mode);
	if(!dm || singlePlayerMode() || dm->turnBasedMode() != 1) {
		m_mp_followed_turn_unit = EntityRef();
		return;
	}
	EntityRef unit = dm->activeTurnUnit();
	if(unit == m_mp_followed_turn_unit)
		return;
	m_mp_followed_turn_unit = unit;
	for(int i = 0; i < squadCount(); i++)
		if(const PlayableCharacter *member = squadPC(i); member && member->entityRef() == unit) {
			squadSelect(i);
			m_command_all_squad = false;
			m_selected_pcs = {i};
			return;
		}
}

void Controller::retailSelectMember(int idx, bool modify) {
	if(idx < 0 || idx >= squadCount() || !squadActor(idx))
		return;
	if(squadSelectRefused(idx)) {
		showHudNotification(singlePlayerMode() ? "ITB: finish active soldier's turn first" :
												 "It is not this soldier's turn.");
		return;
	}
	if(modify) { // modSelect: add to / remove from the current selection
		if(m_command_all_squad) {
			m_command_all_squad = false;
			m_selected_pcs.clear();
			for(int i = 0; i < squadCount(); i++)
				m_selected_pcs.push_back(i);
		}
		auto it = std::find(m_selected_pcs.begin(), m_selected_pcs.end(), idx);
		if(it != m_selected_pcs.end()) {
			if(m_selected_pcs.size() > 1)
				m_selected_pcs.erase(it);
		} else {
			m_selected_pcs.push_back(idx);
		}
		if(!m_selected_pcs.empty() &&
		   std::find(m_selected_pcs.begin(), m_selected_pcs.end(), squadActiveIndex()) ==
			   m_selected_pcs.end())
			squadSelect(m_selected_pcs[0]);
		return;
	}
	squadSelect(idx);
	m_command_all_squad = false;
	m_selected_pcs = {idx};
}

void Controller::retailSelectAll() {
	if(squadCount() <= 1)
		return;
	for(int i = 0; i < squadCount(); i++)
		if(squadActor(i) && squadSelectRefused(i)) {
			showHudNotification(singlePlayerMode() ? "ITB: finish active soldier's turn first" :
													 "It is not this soldier's turn.");
			return;
		}
	m_command_all_squad = true;
	m_selected_pcs.clear();
	for(int i = 0; i < squadCount(); i++)
		if(squadActor(i))
			m_selected_pcs.push_back(i);
}

void Controller::retailToggleTurnBased() {
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	CombatMode cur = sp->combatMode();
	if(cur == CombatMode::turn_based || cur == CombatMode::itb) {
		sp->setCombatMode(s_pre_tb_mode);
	} else {
		s_pre_tb_mode = cur;
		// Game option TURN BASED: Individual -> ITB, Squad (or Off) -> squad TB
		CombatMode next = m_config.turn_based_mode == 1 ? CombatMode::itb : CombatMode::turn_based;
		sp->setCombatMode(next);
		if(next == CombatMode::itb) {
			m_command_all_squad = false;
			m_selected_pcs = {sp->activePCIndex()};
		}
	}
}

// keys.cfg back = {characterEndTurn/stop}: ends the character's turn in TB, stops otherwise.
void Controller::retailEndCharacterTurn() {
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	CombatMode cm = sp->combatMode();
	if(cm == CombatMode::itb) {
		sp->endTurn();
		m_selected_pcs = {sp->activePCIndex()};
		return;
	}
	if(cm == CombatMode::turn_based) {
		// Squad TB: spend this character's remaining AP and move to the next member who has AP;
		// once nobody has AP left the squad turn ends.
		if(SoldierRPG *rpg = sp->activeSoldierRPG())
			rpg->ap = 0.0f;
		int count = sp->pcCount(), cur = sp->activePCIndex();
		for(int step = 1; step < count; step++) {
			int idx = (cur + step) % count;
			const PlayableCharacter *member = sp->pcAt(idx);
			const Actor *act = member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
			const SoldierRPG *mrpg = member ? sp->soldierRPGForEntity(member->entityRef()) : nullptr;
			if(act && !act->isDead() && mrpg && !mrpg->unconscious && mrpg->ap >= 1.0f) {
				retailSelectMember(idx, false);
				centerCameraOnPC();
				return;
			}
		}
		sp->endTurn();
		m_selected_pcs = {sp->activePCIndex()};
		return;
	}
	// Stop
	vector<int> sel = m_selected_pcs;
	if(sel.empty())
		sel = {sp->activePCIndex()};
	for(int idx : sel)
		if(const PlayableCharacter *member = sp->pcAt(idx))
			if(const Actor *act = m_world->refEntity<Actor>(member->entityRef()); act && !act->isDead())
				m_world->sendOrder(new IdleOrder(), member->entityRef());
}

bool Controller::handleRetailHotkey(const InputEvent &event) {
	if(handleEndTurnPanelInput(event) || handleAccuracyGaugeInput(event))
		return true;
	if(event.type() != InputEventType::key_down)
		return false;
	bool alt = event.pressed(InputModifier::lalt) || event.pressed(InputModifier::ralt);
	bool ctrl = event.pressed(InputModifier::lctrl) || event.pressed(InputModifier::rctrl);
	bool shift = event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
	const char *fn_ptr = retail_keys::match(event.key(), alt, ctrl, shift);
	if(!fn_ptr)
		return false;
	string fn = fn_ptr;
	auto *sp = singlePlayerMode();
	Actor *actor = getActor();
	if(actor && actor->isDead())
		actor = nullptr;
	bool enemy_turn = sp && sp->isEnemyTurn();
	bool pc_unconscious = false;
	if(sp)
		if(const auto *rpg = sp->activeSoldierRPG(); rpg && rpg->unconscious)
			pc_unconscious = true;
	auto blocked = [&]() {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
			return true;
		}
		if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
			return true;
		}
		return false;
	};
	auto numSuffix = [&](const char *prefix) -> int {
		if(!fn.starts_with(prefix))
			return 0;
		return atoi(fn.c_str() + strlen(prefix));
	};

	// Functions handled by the pre-existing FreeFT code paths (same keys as retail):
	// scrolling (arrows), menu (Esc), stand/crouch/prone (Q/A/Z), reload (R).
	if(fn.starts_with("scroll") || fn == "menu" || fn == "stand" || fn == "crouch" ||
	   fn == "prone" || fn == "reload")
		return false;

	static const char *s_skill_fns[8] = {"sneak",	 "lockpick", "steal",	"traps",
										 "firstAid", "doctor",	 "science", "repair"};
	for(int i = 0; i < 8; i++) {
		if(fn == s_skill_fns[i]) {
			if(!blocked())
				beginSkilldexSkill(i); // MP: the server runs the skill
			return true;
		}
	}

	if(int n = numSuffix("select"); n >= 1 && fn.size() == 7) {
		// mp30: MP squads too (retail's selection has no MP test)
		retailSelectMember(n - 1, false);
		centerCameraOnPC();
		return true;
	}
	if(int n = numSuffix("modSelect"); n >= 1) {
		retailSelectMember(n - 1, true);
		return true;
	}
	if(fn == "selectAll") {
		retailSelectAll();
		return true;
	}
	if(int n = numSuffix("setGroup"); n >= 1 && n <= 5) {
		if(sp) {
			vector<int> sel = m_selected_pcs;
			if(sel.empty())
				sel = {sp->activePCIndex()};
			m_select_groups[n - 1] = sel;
		}
		return true;
	}
	if(int n = numSuffix("recallGroup"); n >= 1 && n <= 5) {
		if(!sp)
			return true;
		vector<int> group;
		for(int idx : m_select_groups[n - 1]) {
			const PlayableCharacter *member = sp->pcAt(idx);
			const Actor *act = member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
			if(idx < sp->pcCount() && act && !act->isDead())
				group.push_back(idx);
		}
		if(group.empty())
			return true;
		if(sp->combatMode() == CombatMode::itb &&
		   (group.size() > 1 || group[0] != sp->activePCIndex())) {
			showHudNotification("ITB: finish active soldier's turn first");
			return true;
		}
		m_command_all_squad = false;
		m_selected_pcs = group;
		if(std::find(group.begin(), group.end(), sp->activePCIndex()) == group.end()) {
			sp->selectPC(group[0]);
			updatePC();
		}
		return true;
	}

	if(fn == "inventory") {
		m_hud->showLayer(hud::layer_inventory);
		return true;
	}
	if(fn == "skilldex") {
		if(sp || dynamic_cast<DeathMatchClient *>(m_game_mode)) {
			if(m_hub_modal == HubModal::skilldex)
				closeHubModal();
			else
				openHubModal(HubModal::skilldex);
		} else {
			m_hud->showLayer(hud::layer_stats);
		}
		return true;
	}
	if(fn == "character") {
		// Retail opens panel 3 (0x471aa0(3)) in a net game as well: level-up spending
		if(sp || dynamic_cast<DeathMatchClient *>(m_game_mode))
			openHubModal(HubModal::char_sheet);
		else
			m_hud->showLayer(hud::layer_character);
		return true;
	}
	if(fn == "pipboy" || fn == "pipboyMap") {
		if(!sp)
			return false;
		if(fn == "pipboyMap" && isBunkerMap()) {
			// FreeFT has no walk-out exit grid in the bunker: M opens the world map there
			openHubModal(HubModal::world_map);
			return true;
		}
		if(m_dialogue_open && isPipBoyDialogue()) {
			dismissDialogue();
			return true;
		}
		m_hud->requestPipboy();
		m_pending_pipboy_tab = fn == "pipboyMap" ? 2 : 0;
		return true;
	}
	if(fn == "options") {
		m_hud->showLayer(hud::layer_options);
		return true;
	}
	if(fn == "scores") {
		if(sp)
			return true; // MP only
		m_hud->showLayer(hud::layer_stats);
		return true;
	}
	if(fn == "help") {
		m_hud->showQuickKeys();
		return true;
	}
	if(fn == "quit") {
		openWarningBox(retailText("menu_quit", "Are you sure you want to quit?"),
					   [this]() { m_is_exiting = 2; });
		return true;
	}
	if(fn == "save" || fn == "load") {
		if(sp)
			openSaveScreen(fn == "load");
		return true;
	}
	if(fn == "quickSave") {
		if(sp)
			quickSaveCampaign();
		return true;
	}
	if(fn == "quickLoad") {
		if(sp)
			quickLoadCampaign();
		return true;
	}
	if(fn == "pause") {
		if(sp)
			m_tactical_pause = !m_tactical_pause;
		return true;
	}
	if(fn == "toggleMinimap") {
		m_show_radar_in_crt = !m_show_radar_in_crt;
		return true;
	}
	if(fn == "zoomInMinimap" || fn == "zoomOutMinimap") {
		m_radar_zoom = clamp(fn == "zoomInMinimap" ? m_radar_zoom * 1.25f : m_radar_zoom / 1.25f,
							 0.5f, 3.0f);
		return true;
	}
	if(fn == "characterEndTurn/stop") {
		if(auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode); dmc && !sp) {
			// mp30: 0x477a80(0): in TB on our group's turn, command 0x0d for every selected
			// unit (+0xb2 0x40) of ours; outside TB it stops them
			for(EntityRef unit : mpSelectedUnits()) {
				if(!dmc->isTurnBased())
					m_world->sendOrder(new IdleOrder(), unit);
				else if(dmc->activeTurnClient() == dmc->currentClientId() && dmc->unitOwnTurn(unit))
					dmc->sendEndUnitTurn(unit);
			}
			return true;
		}
		if(sp && !enemy_turn)
			retailEndCharacterTurn();
		return true;
	}
	if(fn == "squadEndTurn") {
		if(auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode); dmc && !sp) {
			// mp30: 0x477a80(1): command 0x22, the group's turn ends (0x507610)
			if(dmc->isTurnBased() && dmc->activeTurnClient() == dmc->currentClientId())
				dmc->sendChatMessage("/endturn");
			return true;
		}
		if(sp && !enemy_turn &&
		   (sp->combatMode() == CombatMode::turn_based || sp->combatMode() == CombatMode::itb)) {
			sp->endTurn();
			m_selected_pcs = {sp->activePCIndex()};
		}
		return true;
	}
	if(fn == "stop") {
		if(sp) {
			// W = stop movement in every mode (characterEndTurn is Backspace's TB meaning)
			vector<int> sel = m_selected_pcs;
			if(sel.empty())
				sel = {sp->activePCIndex()};
			for(int idx : sel)
				if(const PlayableCharacter *member = sp->pcAt(idx))
					if(const Actor *act = m_world->refEntity<Actor>(member->entityRef());
					   act && !act->isDead())
						m_world->sendOrder(new IdleOrder(), member->entityRef());
		} else if(actor) {
			// mp30: every selected unit of the MP squad
			for(EntityRef unit : mpSelectedUnits())
				m_world->sendOrder(new IdleOrder(), unit);
		}
		return true;
	}
	if(fn == "toggleTargettedShot") {
		if(!sp || !actor || blocked())
			return true;
		int cur = sp->aimZone(actor);
		sp->setAimZone(cur != 0 ? 0 : max(1, m_default_aim_zone), actor);
		m_aim_zone = sp->aimZone(actor);
		showHudNotification(m_aim_zone != 0 ? "Targeted Shot: On" : "Targeted Shot: Off", 2.0f,
							false);
		return true;
	}
	if(fn == "cycleWeaponModes") {
		if(!actor || blocked())
			return true;
		auto modes = actor->inventory().weapon().attackModes();
		bool has_single = bool(modes & AttackMode::single), has_burst = bool(modes & AttackMode::burst);
		if(has_single && has_burst) {
			m_prefer_burst = !m_prefer_burst;
			m_hud->setPreferBurst(m_prefer_burst);
		}
		return true;
	}
	if(fn == "swapHands") {
		if(actor && !blocked())
			trySwapActiveWeapon(actor);
		return true;
	}
	if(fn == "toggleFormation") {
		if(!sp)
			return false; // MP: FreeFT vehicle cannon key
		m_formation_key_held = true; // released in the key_up handler
		return true;
	}
	if(fn == "printDate") {
		if(sp) {
			const auto &cs = SinglePlayerMode::campaignState();
			// BOS.exe printDate format "%s - %d:%02d" with the campaign date ("Jan 1 2197")
			string msg = stdFormat("%s - %d:%02d", retailDateText(cs.campaign_days - 1).c_str(),
								   cs.campaign_hours, clamp(cs.campaign_minutes, 0, 59));
			m_combat_log.push_back(msg);
			while(m_combat_log.size() > 40)
				m_combat_log.pop_front();
			m_combat_log_scroll = 0;
		}
		return true;
	}
	if(fn == "cycleMembers") {
		if(squadCount() <= 1)
			return sp ? true : false; // MP with one soldier: centre camera
		int count = squadCount(), cur = squadActiveIndex();
		if(squadSelectRefused((cur + 1) % count) && !squadSelectRefused(cur)) {
			showHudNotification(sp ? "ITB: finish active soldier's turn first" :
									 "It is not this soldier's turn.");
			return true;
		}
		for(int step = 1; step < count; step++) {
			int idx = (cur + step) % count;
			if(squadActor(idx) && !squadSelectRefused(idx)) {
				retailSelectMember(idx, false);
				centerCameraOnPC();
				break;
			}
		}
		return true;
	}
	if(fn == "sentryOff" || fn == "sentryScout" || fn == "sentryOn") {
		// mp29: the same keys in MP (key handler 0x4734f0 has no MP test for them)
		if(fn == "sentryOn" && retailSentryCommandsBlocked()) {
			// help_text: overwatch = "Enter Overwatch Mode (/)" replaces sentry in TB (0x49ec70)
			if(!blocked())
				retailOverwatch();
			return true;
		}
		// 0x49eb60: nothing in TB / ITB
		if(retailSentryCommandsBlocked())
			return true;
		// Per-character sentry (catalogue §3.14): applies to the selected soldiers
		retailSetSentry(fn == "sentryOff" ? 0 : fn == "sentryScout" ? 1 : 2);
		const char *key = fn == "sentryOff" ? "sentry1" : fn == "sentryScout" ? "sentry2" : "sentry3";
		string label = locale::get(key, "");
		// strip "(~,)" hotkey suffix
		if(auto p = label.find(" ("); p != string::npos)
			label.resize(p);
		if(!label.empty())
			showHudNotification(label, 2.0f, false);
		return true;
	}
	if(fn == "rotateLeft" || fn == "rotateRight") {
		if(!actor || blocked())
			return true;
		float step = (fn == "rotateLeft" ? -1.0f : 1.0f) * (pi / 4.0f);
		float2 d = actor->dir();
		float c = std::cos(step), s = std::sin(step);
		float2 nd(d.x * c - d.y * s, d.x * s + d.y * c);
		float3 target = actor->pos() + float3(nd.x, 0.0f, nd.y) * 4.0f;
		m_world->sendOrder(new LookAtOrder(target), m_actor_ref);
		return true;
	}
	if(fn == "useHand1" || fn == "useHand2") {
		if(!actor || blocked())
			return true;
		// Retail useHand1 / useHand2 (BOS.exe 0x49efa0 with hand 0 / 1): use that hand's item.
		// A weapon arms the attack cursor for that hand without changing the active hand (the
		// attack order carries the hand). Other items: "USE ON" (skill targeting / use).
		int hand = fn == "useHand2" ? 1 : 0;
		const auto &inv = actor->inventory();
		if(!inv.handEmpty(hand) && inv.handItem(hand).type() != ItemType::weapon) {
			useHandItem(actor, hand);
			return true;
		}
		m_attack_hand = inv.activeHand() != hand ? hand : -1;
		m_cursor_mode = CursorMode::attack;
		return true;
	}
	if(fn == "shout/toggleTurnBased") {
		if(!sp)
			return false; // MP: chat (handled by the existing chat code)
		if(!enemy_turn) {
			// help_text end_combat "End Combat (Enter)": in turn-based combat Enter is END
			// CMBT (Manual p.18); otherwise it switches to the Turn Based option's mode.
			CombatMode cm = sp->combatMode();
			if(cm == CombatMode::turn_based || cm == CombatMode::itb)
				retailRequestEndCombat();
			else
				retailToggleTurnBased();
		}
		return true;
	}
	if(fn == "teamChat" || fn == "whisper") {
		return !sp ? false : true;
	}
	return false;
}

}

namespace io {

hud::TacticalCursor Controller::refineRetailCursor(hud::TacticalCursor tc) const {
	using TC = hud::TacticalCursor;
	const auto *sp = singlePlayerMode();
	if(sp && sp->isEnemyTurn())
		return tc;
	const Actor *hover = m_isect.isEntity() ? m_world->refEntity<Actor>(m_isect) : nullptr;
	if(hover && !hover->isDead()) {
		bool own = sp && sp->isValidIndex(sp->findPC(hover->ref()));
		if(own && m_cursor_mode == CursorMode::move)
			return TC::select;
		// attackFriendly over anything the squad is not hostile to (squad side or neutral team).
		bool friendly = sp ? !m_world->factionsHostile(0, hover->factionId()) : hover->factionId() == 0;
		if((tc == TC::attack || tc == TC::aimed || tc == TC::burst) && friendly)
			return TC::attack_friendly;
	}
	if(m_cursor_mode == CursorMode::skill_target && tc == TC::blocked)
		return TC::use_cancel;
	if(tc == TC::move_ok) {
		bool uses_ap = sp && sp->combatMode() != CombatMode::real_time;
		bool multi_all = sp && m_command_all_squad && sp->pcCount() > 1;
		if(multi_all && !uses_ap && m_config.formations_on != m_formation_key_held)
			return TC::move_formation;
		if(const Actor *actor = m_world->refEntity<Actor>(m_actor_ref)) {
			const auto &input = m_gfx_device.window_ref->inputState();
			bool shift = input.isKeyPressed(InputKey::lshift) || input.isKeyPressed(InputKey::rshift);
			bool base_run = m_config.run_mode >= 2;
			if(m_config.run_mode == 1) {
				const SoldierRPG *rpg = sp ? sp->activeSoldierRPG() : nullptr;
				base_run = actor->stance() == Stance::stand && !(rpg && rpg->sneaking);
			}
			if(base_run != shift)
				return TC::run;
		}
	}
	return tc;
}

void Controller::drawRetailPointer(Canvas2D &canvas) const {
	auto &window = m_gfx_device.window_ref;
	if(!m_mouse_seen_inside) {
		window->showCursor(true);
		return;
	}
	using RC = hud::RetailCursor;
	RC cursor = RC::normal;
	int2 res = m_last_viewport_size;
	int2 mp = m_last_mouse_pos;
	bool modal = m_hub_modal != HubModal::none || m_dialogue_open || m_warning_box.open ||
				 m_video_player.isPlaying() || m_game_setup.open;
	bool no_hud_layer = !m_hud || m_hud->selectedLayer() == hud::layer_none;
	if(!modal && no_hud_layer && !m_mp_chat_open && res.x > 20 && res.y > 20 && mp.x >= 0 &&
	   mp.y >= 0 && mp.x < res.x && mp.y < res.y) {
		// same 10px band as the edge-scroll code in Controller::update
		constexpr int edge_px = 10;
		int dx = mp.x < edge_px ? -1 : mp.x >= res.x - edge_px ? 1 : 0;
		int dy = mp.y < edge_px ? -1 : mp.y >= res.y - edge_px ? 1 : 0;
		static const RC dirs[3][3] = {{RC::scroll0, RC::scroll1, RC::scroll2},
									  {RC::scroll7, RC::normal, RC::scroll3},
									  {RC::scroll6, RC::scroll5, RC::scroll4}};
		cursor = dirs[dy + 1][dx + 1];
	}
	if(m_hud && m_hud->isDraggingItem())
		cursor = RC::drag; // retail cursors.cfg cursor_drag while an item is dragged
	// Retail caret (def_style.cfg cursor_caret) over text fields
	if(cursor == RC::normal &&
	   ((m_hud && m_hud->textFieldAt(float2(mp))) || gameSetupTextFieldAt(float2(mp))))
		cursor = RC::caret;
	if(cursor == RC::normal && m_tactical_cursor_drawn && !modal) {
		window->showCursor(false);
		return;
	}
	bool drawn = hud::drawRetailCursor(canvas, float2(mp), cursor);
	window->showCursor(!drawn);
}

}

namespace io {

// back/end_turn.zar is 119x52: a title strip, a small left well (MP turn timer) and two 32x24
// wells that take the 33x23 btn/endtrn_up/dn stones. Labels misc_turn ("TURN") and
// misc_scombat ("CMBT"), tooltips help_text end_turn / end_combat. Placement (above the
// right end of the main panel) is a FreeFT choice: no retail layout source.
namespace {
	const float2 s_et_size(119.0f, 52.0f);
	const FRect s_et_buttons[2] = {FRect(40.0f, 21.0f, 73.0f, 44.0f),
								   FRect(78.0f, 21.0f, 111.0f, 44.0f)};
	const FRect s_et_title(8.0f, 4.0f, 111.0f, 17.0f);
}

// Turn-based multiplayer match (game.turnBasedMulti), or null
static const DeathMatch *mpTurnBasedMatch(const GameMode *mode) {
	auto *dm = dynamic_cast<const DeathMatch *>(mode);
	return dm && dm->isTurnBased() ? dm : nullptr;
}

bool Controller::endTurnPanelVisible() const {
	const auto *sp = singlePlayerMode();
	const auto *mp = sp ? nullptr : mpTurnBasedMatch(m_game_mode);
	if((!sp && !mp) || !m_hud || m_hub_modal != HubModal::none || m_dialogue_open ||
	   m_warning_box.open)
		return false;
	if(m_hud->selectedLayer() != hud::layer_none)
		return false;
	if(mp)
		return true;
	return sp->combatMode() == CombatMode::turn_based || sp->combatMode() == CombatMode::itb;
}

FRect Controller::endTurnPanelRect() const {
	FRect panel = m_hud && m_hud->mainPanel() ? m_hud->mainPanel()->rect() : FRect();
	float2 vp = float2(m_last_viewport_size);
	// The 1024-wide bar is centred and clipped on narrower screens: stay on screen (at 800x600
	// retail draws the end_turn panel flush with the right edge, retail_lab/shots/tb1)
	float ex = panel.empty() ? vp.x : min(panel.ex(), vp.x);
	float y = panel.empty() ? vp.y - 140.0f : panel.y();
	float2 tl(std::floor(ex - s_et_size.x), std::floor(y - s_et_size.y));
	return FRect(tl, tl + s_et_size);
}

void Controller::drawEndTurnPanel(Canvas2D &canvas) const {
	if(!endTurnPanelVisible())
		return;
	const auto *sp = singlePlayerMode();
	const auto *mpm = sp ? nullptr : mpTurnBasedMatch(m_game_mode);
	FRect r = endTurnPanelRect();
	if(PVImageView tex = res::getGuiTexture("back/end_turn")) {
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(r);
	} else {
		canvas.setMaterial({});
		canvas.addFilledRect(r, FColor(0.25f, 0.2f, 0.12f, 0.95f));
	}
	auto &font = res::getFont("liberation_16");
	bool enemy = sp ? sp->isEnemyTurn() : false;
	string title = enemy ? retailText("misc_computer", "Turn: Computer") :
						   retailText("misc_yourturn", "Your Turn");
	if(mpm) {
		// MP: "Your Turn" / "Turn: <player>"; the left well shows the turn timer
		// (net.turnTimeLimit) when the server sets one
		auto *gm = dynamic_cast<const GameModeClient *>(m_game_mode);
		int active = mpm->activeTurnClient();
		enemy = !gm || active != gm->currentClientId();
		if(enemy) {
			const GameClient *other = gm ? gm->client(active) : nullptr;
			title = retailText("misc_otherturn", "Turn:") + " " +
					(other ? other->nick_name : string("-"));
		}
		if(mpm->serverOptions().turn_time_limit > 0) {
			int secs = (int)std::ceil(mpm->turnTimeRemaining());
			FRect well = FRect(6.0f, 21.0f, 36.0f, 44.0f) + r.min();
			res::drawText(font, canvas, well,
					  {secs <= 5 ? Color(255, 80, 60) : Color(60, 248, 0), ColorId::black,
					   HAlign::center, VAlign::center},
					  format("%", secs));
		}
	}
	// Retail prints "Your Turn:" (retail_lab/shots/tb1)
	if(!enemy && !title.empty() && title.back() != ':')
		title += ":";
	res::drawText(font, canvas, s_et_title + r.min(),
			  {enemy ? Color(255, 80, 60) : Color(196, 160, 40), ColorId::black, HAlign::center,
			   VAlign::center},
			  title);

	float2 mp = float2(m_last_mouse_pos);
	bool lmb = m_gfx_device.window_ref->inputState().isMouseButtonPressed(InputButton::left);
	static const char *labels[2] = {"misc_turn", "misc_scombat"};
	static const char *fallback[2] = {"TURN", "CMBT"};
	static const char *tips[2] = {"end_turn", "end_combat"};
	int hovered = -1;
	for(int i = 0; i < 2; i++) {
		FRect b = s_et_buttons[i] + r.min();
		bool hover = inRect(mp, b);
		if(hover)
			hovered = i;
		bool down = hover && lmb && !enemy;
		if(PVImageView tex = res::getGuiTexture(down ? "btn/endtrn_dn" : "btn/endtrn_up")) {
			canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(b);
		}
		bool greyed = enemy || (mpm && i == 1); // MP: turn-based is a server option
		// Retail (retail_lab/shots/tb1): two small light-grey lines "END" / "TURN" ("CMBT")
		Color col = greyed ? Color(110, 110, 110) : Color(215, 215, 205);
		float2 off(down ? 1.0f : 0.0f, down ? 1.0f : 0.0f);
		const string lines[2] = {retailText("misc_end", "END"), retailText(labels[i], fallback[i])};
		for(int l = 0; l < 2; l++) {
			float2 size(font.evalExtents(lines[l]).size());
			float scale = min(res::textScale(0.72f), (b.width() - 4.0f) / max(1.0f, size.x));
			float2 anchor(b.center().x + off.x, b.y() + 6.0f + l * 11.0f + off.y);
			canvas.pushViewMatrix();
			canvas.mulViewMatrix(translation(anchor.x, anchor.y, 0.0f));
			canvas.mulViewMatrix(scaling(scale));
			res::drawText(font, canvas, float2(-size.x * 0.5f, -font.lineHeight() * 0.5f),
					  {col, ColorId::black}, lines[l]);
			canvas.popViewMatrix();
		}
	}
	if(hovered >= 0) {
		string tip = locale::helpText(tips[hovered], hovered ? "End Combat (Enter)" :
															   "End Turn (Ctrl-Space)");
		float2 ts = float2(font.evalExtents(tip).size());
		float2 tl(clamp(mp.x - ts.x * 0.5f, 2.0f, float(m_last_viewport_size.x) - ts.x - 6.0f),
				  r.y() - ts.y - 8.0f);
		FRect box(tl, tl + ts + float2(6.0f, 4.0f));
		canvas.setMaterial({});
		canvas.addFilledRect(box, FColor(0.0f, 0.0f, 0.0f, 0.85f));
		res::drawText(font, canvas, tl + float2(3.0f, 2.0f), {Color(60, 248, 0), ColorId::black}, tip);
	}
}

bool Controller::handleEndTurnPanelInput(const InputEvent &event) {
	if(!event.mouseButtonDown(InputButton::left) || !endTurnPanelVisible())
		return false;
	FRect r = endTurnPanelRect();
	float2 mp = float2(event.mousePos());
	if(!inRect(mp, r))
		return false;
	auto *sp = singlePlayerMode();
	if(!sp) {
		auto *dm = dynamic_cast<DeathMatch *>(m_game_mode);
		auto *gm = dynamic_cast<GameModeClient *>(m_game_mode);
		if(dm && gm && dm->activeTurnClient() == gm->currentClientId() &&
		   inRect(mp, s_et_buttons[0] + r.min()))
			dm->sendChatMessage("/endturn");
		return true;
	}
	if(sp->isEnemyTurn())
		return true;
	if(inRect(mp, s_et_buttons[0] + r.min())) { // TURN = keys.cfg squadEndTurn
		sp->endTurn();
		m_selected_pcs = {sp->activePCIndex()};
	} else if(inRect(mp, s_et_buttons[1] + r.min())) { // CMBT = END CMBT (Enter)
		retailRequestEndCombat();
	}
	return true;
}

}

namespace io {

// Hit chance per aimed location for the targeting window: the same retail roll the attack
// uses (Actor::retailHitChance, catalogue §3.3).
static float computeRetailAttackHitChance(const Actor *attacker, const Actor *target,
										  const SinglePlayerMode *, World &, const LightingSystem &,
										  int aim_zone, bool prefer_burst) {
	if(!attacker || !target)
		return 0.0f;
	return attacker->retailHitChance(attacker->inventory().weapon(), target, prefer_burst,
									 aim_zone);
}

// back/Target.zar (502x302): CRT well at (68,30) 366x220 holding the gui/target/<species>
// silhouette, whose leader lines run to 4 sockets per side. Line order read off
// gui/target/Humanoid.zar: left = head, right arm, right leg, groin; right = eyes, torso,
// left arm, left leg. Click a socket to fire at that location, right-click to make it the
// default (help_text right_target). FreeFT aim zones: 0 torso 1 head 2 eyes 3 arms 4 legs 5 groin.
namespace {
	const float2 s_tw_size(502.0f, 302.0f);
	const float2 s_tw_crt(68.0f, 30.0f);
	const float s_tw_rows[4] = {42.0f, 106.0f, 170.0f, 235.0f};
	struct TargetSlot {
		int retail_loc; // combat.txt CombatLocation index
		int zone;		// FreeFT aim zone
	};
	const TargetSlot s_tw_slots[8] = {{2, 1}, {4, 3}, {8, 4}, {6, 5},	// left column
									  {3, 2}, {1, 0}, {5, 3}, {7, 4}}; // right column
	FRect targetSocketRect(int slot) {
		float x = slot < 4 ? 26.0f : 448.0f;
		float y = s_tw_rows[slot % 4];
		return FRect(x, y - 12.0f, x + 27.0f, y + 12.0f);
	}
	const char *targetSilhouette(const string &race) {
		static const std::map<string, const char *> names = {
			{"Deathclaw", "target/DeathClaw"},	   {"DeathclawEgg", "target/DeathClawEgg"},
			{"Dog", "target/Dog"},				   {"GiantRat", "target/GiantRat"},
			{"Radscorpion", "target/RadScorpion"}, {"Wasp", "target/Wasp"},
			{"Brahmin", "target/Brahmin"},		   {"Komodo", "target/Komodo"},
			{"Cockroach", "target/Cockroach"},	   {"RobotHumanoid", "target/RobotHumanoid"},
			{"RobotBehemoth", "target/RobotBehemoth"}};
		auto it = names.find(race);
		return it != names.end() ? it->second : "target/Humanoid";
	}
}

bool Controller::maybeOpenTargetWindow(game::Entity *entity, const InputEvent &event) {
	if(m_target_window_replay || !entity)
		return false;
	auto *sp = singlePlayerMode();
	Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	const Actor *target = dynamic_cast<const Actor *>(entity);
	if(!sp || !actor || !target || target->isDead() || sp->aimZone(actor) == 0)
		return false;
	bool multi = (m_command_all_squad && sp->pcCount() > 1) || m_selected_pcs.size() > 1;
	// (Shift no longer picks a burst, fin21: it is the attack command's run bit)
	if(multi || m_prefer_burst)
		return false; // targeted shots are single-shot, single-soldier
	m_target_window.open = true;
	m_target_window.target = target->ref();
	m_target_window.attack_event = event;
	return true;
}

static FRect targetWindowRect(int2 vp) {
	float2 tl(std::floor((float(vp.x) - s_tw_size.x) * 0.5f),
			  std::floor((float(vp.y) - s_tw_size.y) * 0.5f));
	return FRect(tl, tl + s_tw_size);
}

bool Controller::handleTargetWindowInput(const InputEvent &event) {
	if(!m_target_window.open || m_target_window_replay)
		return false;
	auto *sp = singlePlayerMode();
	Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	const Actor *target = m_world->refEntity<Actor>(m_target_window.target);
	if(!sp || !actor || !target || target->isDead() || sp->isEnemyTurn()) {
		m_target_window = {};
		return false;
	}
	if(event.keyDown(InputKey::esc)) {
		m_target_window = {};
		return true;
	}
	bool lmb = event.mouseButtonDown(InputButton::left);
	bool rmb = event.mouseButtonDown(InputButton::right);
	if(!lmb && !rmb)
		return event.isMouseEvent() || event.isKeyEvent(); // modal
	FRect r = targetWindowRect(m_last_viewport_size);
	float2 mp = float2(event.mousePos());
	if(!inRect(mp, r)) {
		if(lmb || rmb)
			m_target_window = {};
		return true;
	}
	for(int s = 0; s < 8; s++) {
		if(!inRect(mp, targetSocketRect(s) + r.min()))
			continue;
		int zone = s_tw_slots[s].zone;
		if(rmb) {
			// "Right Click - Set default target location"
			if(zone != 0)
				m_default_aim_zone = zone;
			return true;
		}
		sp->setAimZone(zone, actor);
		m_aim_zone = zone;
		InputEvent replay = m_target_window.attack_event;
		Intersection target_isect(ObjectRef(m_target_window.target), 0.0f);
		m_target_window = {};
		auto saved_isect = m_isect, saved_full = m_full_isect;
		m_isect = m_full_isect = target_isect;
		m_target_window_replay = true;
		onInput(replay);
		m_target_window_replay = false;
		m_isect = saved_isect;
		m_full_isect = saved_full;
		return true;
	}
	return true;
}

void Controller::drawTargetWindow(Canvas2D &canvas) const {
	if(!m_target_window.open)
		return;
	const auto *sp = singlePlayerMode();
	const Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	const Actor *target = m_world->refEntity<Actor>(m_target_window.target);
	if(!sp || !actor || !target)
		return;
	FRect r = targetWindowRect(m_last_viewport_size);
	if(PVImageView tex = res::getGuiTexture("back/Target")) {
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(r);
	} else {
		canvas.setMaterial({});
		canvas.addFilledRect(r, FColor(0.2f, 0.16f, 0.1f, 0.97f));
	}
	string race = combat_text::combatRace(target);
	if(PVImageView sil = res::getGuiTexture(targetSilhouette(race))) {
		float2 tl = r.min() + s_tw_crt;
		canvas.setMaterial({sil, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(tl, tl + float2(sil->size2D())));
	}
	auto &font = res::getFont("liberation_16");
	res::drawText(font, canvas, FRect(r.x() + 68.0f, r.y() + 4.0f, r.x() + 434.0f, r.y() + 28.0f),
			  {Color(196, 160, 40), ColorId::black, HAlign::center, VAlign::center},
			  combat_text::actorName(target));
	float2 mp = float2(m_last_mouse_pos);
	for(int s = 0; s < 8; s++) {
		const auto &slot = s_tw_slots[s];
		float chance = computeRetailAttackHitChance(actor, target, sp, *m_world, m_lighting,
													slot.zone, false);
		int pct = int(std::lround(clamp(chance, 0.0f, 0.95f) * 100.0f));
		string label = stdFormat("%s %d%%",
								 combat_text::locationName(race, slot.retail_loc).c_str(), pct);
		FRect sock = targetSocketRect(s) + r.min();
		bool hover = inRect(mp, sock);
		if(hover) {
			canvas.setMaterial({});
			canvas.addRect(sock, FColor(0.24f, 0.97f, 0.0f, 1.0f));
		}
		bool left = s < 4;
		float y = r.y() + s_tw_rows[s % 4] - 20.0f;
		FRect text_r = left ? FRect(r.x() + 72.0f, y, r.x() + 250.0f, y + 16.0f) :
							  FRect(r.x() + 252.0f, y, r.x() + 430.0f, y + 16.0f);
		Color col = hover ? Color(255, 255, 255) : Color(60, 248, 0);
		res::drawText(font, canvas, text_r, {col, ColorId::black, left ? HAlign::left : HAlign::right,
								   VAlign::center},
				  label);
	}
	string hint = locale::helpText("right_target", "Right Click - Set default target location");
	res::drawText(font, canvas, FRect(r.x() + 68.0f, r.ey() - 34.0f, r.x() + 434.0f, r.ey() - 4.0f),
			  {Color(60, 248, 0), ColorId::black, HAlign::center, VAlign::center}, hint);
}

}

namespace io {

// Tag! perk skill picker: 18 skills in two columns, already-tagged ones greyed out.
namespace {
	FRect tagPickerRect(int2 vp) {
		float2 sz(420.0f, 300.0f);
		float2 tl(std::floor((float(vp.x) - sz.x) * 0.5f), std::floor((float(vp.y) - sz.y) * 0.5f));
		return FRect(tl, tl + sz);
	}
	FRect tagPickerRow(const FRect &r, int idx) {
		int col = idx / 9, row = idx % 9;
		float x = r.x() + 14.0f + col * 198.0f, y = r.y() + 40.0f + row * 26.0f;
		return FRect(x, y, x + 190.0f, y + 22.0f);
	}
}

bool Controller::handleTagPickerInput(const InputEvent &event) {
	if(!m_tag_picker_open)
		return false;
	auto *sp = singlePlayerMode();
	SoldierRPG *rpg = sp ? sp->activeSoldierRPG() : nullptr;
	if(!rpg || rpg->pending_perk_points <= 0) {
		m_tag_picker_open = false;
		return false;
	}
	if(event.keyDown(InputKey::esc)) {
		m_tag_picker_open = false;
		return true;
	}
	if(!event.mouseButtonDown(InputButton::left))
		return event.isMouseEvent() || event.isKeyEvent();
	FRect r = tagPickerRect(m_last_viewport_size);
	float2 mp = float2(event.mousePos());
	for(int idx = 0; idx < SoldierRPG::skill_count; idx++) {
		if(!inRect(mp, tagPickerRow(r, idx)))
			continue;
		if(std::find(rpg->tag_skills.begin(), rpg->tag_skills.end(), idx) != rpg->tag_skills.end())
			return true;
		m_tag_picker_open = false;
		if(sp->choosePerk("Tag!", idx))
			m_modal_status = stdFormat("Acquired Perk: Tag! (%s) (%d perk pt left)",
									   string(SoldierRPG::skillName(idx)).c_str(),
									   rpg->pending_perk_points);
		else
			m_modal_status = "Cannot acquire perk: Tag! (already owned or reqs unmet)";
		return true;
	}
	return true;
}

void Controller::drawTagPicker(Canvas2D &canvas) const {
	if(!m_tag_picker_open)
		return;
	const auto *sp = singlePlayerMode();
	const SoldierRPG *rpg = sp ? sp->activeSoldierRPG() : nullptr;
	if(!rpg)
		return;
	FRect r = tagPickerRect(m_last_viewport_size);
	canvas.setMaterial({});
	canvas.addFilledRect(r, FColor(0.0f, 0.0f, 0.0f, 0.95f));
	canvas.addRect(r, FColor(0.5f, 0.5f, 0.5f, 1.0f));
	auto &font = res::getFont("liberation_16");
	res::drawText(font, canvas, FRect(r.x(), r.y() + 6.0f, r.ex(), r.y() + 30.0f),
			  {Color(196, 160, 40), ColorId::black, HAlign::center, VAlign::center},
			  retailText("char_pickTag", "PICK TAG SKILL"));
	float2 mp = float2(m_last_mouse_pos);
	for(int idx = 0; idx < SoldierRPG::skill_count; idx++) {
		FRect row = tagPickerRow(r, idx);
		bool tagged = std::find(rpg->tag_skills.begin(), rpg->tag_skills.end(), idx) !=
					  rpg->tag_skills.end();
		bool hover = !tagged && inRect(mp, row);
		if(hover) {
			canvas.setMaterial({});
			canvas.addRect(row, FColor(0.24f, 0.97f, 0.0f, 1.0f));
		}
		Color col = tagged ? Color(110, 110, 110) : hover ? Color(255, 255, 255) : Color(60, 248, 0);
		res::drawText(font, canvas, row + float2(6.0f, 0.0f),
				  {col, ColorId::black, HAlign::left, VAlign::center},
				  stdFormat("%s  %d%%", string(SoldierRPG::skillName(idx)).c_str(),
							rpg->skills[idx]));
	}
}

}
