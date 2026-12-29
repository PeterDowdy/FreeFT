// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

// Retail HUD wiring for combat's per-character APIs (catalogue §4 / §3.14): sentry buttons and
// hotkeys per selected soldier, accuracy threshold gauge (gui/back/accuracy.zar), END CMBT.

#include "io/controller.h"

#include "game/actor.h"
#include "game/combat_rules.h"
#include "game/death_match.h"
#include "game/single_player_mode.h"
#include "hud/hud.h"
#include "hud/button.h"
#include "hud/main_panel.h"
#include "res_manager.h"
#include "sys/gfx_device.h"
#include "sys/locale.h"

#include <fwk/gfx/canvas_2d.h>
#include <cmath>
#include <fwk/gfx/font.h>
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

namespace io {

vector<int> Controller::retailSentryTargets() const {
	const auto *sp = singlePlayerMode();
	if(!sp)
		return {};
	vector<int> out;
	auto alive = [&](int idx) {
		const PlayableCharacter *pc = sp->pcAt(idx);
		const Actor *act = pc ? m_world->refEntity<Actor>(pc->entityRef()) : nullptr;
		return act && !act->isDead();
	};
	for(int idx : m_selected_pcs)
		if(idx >= 0 && idx < sp->pcCount() && alive(idx) && !isOneOf(idx, out))
			out.push_back(idx);
	if(out.empty() && sp->pcAt(sp->activePCIndex()))
		out.push_back(sp->activePCIndex());
	return out;
}

// mp29: the sentry command 0x49eb60 returns at once in TB / ITB (world+0x427 1 / 2; the game bar
// 0x4803a0 hides the sentry buttons there and shows the overwatch button), SP and MP alike
bool Controller::retailSentryCommandsBlocked() const {
	if(const auto *sp = singlePlayerMode())
		return sp->combatMode() == CombatMode::turn_based || sp->combatMode() == CombatMode::itb;
	const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode);
	return !dm || dm->isTurnBased();
}

// mp29 / mp30: the MP client's active unit (the HUD shows it; overwatch 0x49ec70 is for it)
EntityRef Controller::mpSentryUnit() const {
	if(singlePlayerMode() || !dynamic_cast<const DeathMatchClient *>(m_game_mode))
		return {};
	const Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	return actor && !actor->isDead() ? m_actor_ref : EntityRef();
}

void Controller::retailSetSentry(int mode) {
	if(retailSentryCommandsBlocked())
		return;
	if(auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode); dmc && !singlePlayerMode()) {
		// commands 0x0e for the selected living units; no MP test (dispatcher 0x5763fd)
		for(EntityRef unit : mpSelectedUnits())
			dmc->sendSentry(unit, clamp(mode, 0, 2), -1);
		return;
	}
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	for(int idx : retailSentryTargets())
		sp->setSentryMode(idx, SentryMode(clamp(mode, 0, 2)));
}

void Controller::retailSetSentryThreshold(int level) {
	if(retailSentryCommandsBlocked() || level < 0 || level >= sentry_threshold_count)
		return;
	if(auto *sp = singlePlayerMode()) {
		for(int idx : retailSentryTargets())
			sp->setSentryThreshold(idx, level);
	} else if(auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode)) {
		for(EntityRef unit : mpSelectedUnits())
			dmc->sendSentry(unit, -1, level);
	}
}

// mp29: the overwatch button / the sentryOn key in TB (0x49ec70): only in TB / ITB, for the
// active unit on its turn; SP toggleOverwatch, MP command 0x20 to the server
void Controller::retailOverwatch() {
	if(auto *sp = singlePlayerMode()) {
		CombatMode cm = sp->combatMode();
		if(cm == CombatMode::turn_based || cm == CombatMode::itb)
			sp->toggleOverwatch();
		return;
	}
	auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode);
	EntityRef unit = mpSentryUnit();
	if(dmc && unit && dmc->isTurnBased() && dmc->unitOwnTurn(unit))
		dmc->sendOverwatch(unit);
}

void Controller::retailRequestEndCombat() {
	auto *sp = singlePlayerMode();
	if(!sp || sp->isEnemyTurn())
		return;
	sp->requestEndCombat();
	m_selected_pcs = {sp->activePCIndex()};
}

// Retail replaces the stance column with a temporary four-row picker.
bool Controller::accuracyGaugeVisible() const {
	const auto *sp = singlePlayerMode();
	if(!m_accuracy_open || !m_hud || !m_hud->isVisible() || m_hub_modal != HubModal::none || m_dialogue_open ||
	   m_warning_box.open || m_video_player.isPlaying())
		return false;
	if(m_hud->selectedLayer() != hud::layer_none)
		return false;
	// mp29: the threshold is set with the sentry buttons, which the game bar hides in TB / ITB
	if(retailSentryCommandsBlocked())
		return false;
	if(!sp)
		return bool(mpSentryUnit());
	return sp->pcAt(sp->activePCIndex()) && !sp->isDebriefPending() &&
		   !sp->isMissionFailed();
}

FRect Controller::accuracyGaugeRect() const {
	// Client (683,520) at 800x600, relative to the centred 1024x128 bar.
	float2 tl = m_hud->mainPanel()->rect().min() + float2(795, 48);
	return FRect(tl, tl + float2(44, 75));
}

void Controller::drawAccuracyGauge(Canvas2D &canvas) const {
	if(!accuracyGaugeVisible())
		return;
	FRect r = accuracyGaugeRect();
	if(auto tex = res::getGuiTexture("back/accuracy")) {
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(r);
	} else {
		canvas.setMaterial({});
		canvas.addFilledRect(r, FColor(0.15f, 0.10f, 0.05f));
	}
	const Color colors[] = {Color(190, 222, 0), Color(255, 220, 0), Color(255, 130, 0),
							Color(255, 0, 0)};
	auto &font = res::getFont("bos_monitor_outline");
	for(int i = 0; i < sentry_threshold_count; i++) {
		float y = r.y() + 9 + 14 * i;
		res::drawText(font, canvas, FRect(r.x(), y, r.ex(), y + 14),
					  {colors[i], ColorId::black, HAlign::center, VAlign::center},
					  std::to_string(sentryThresholdPercent(i)) + "%");
	}
	canvas.setMaterial({});
}

bool Controller::handleAccuracyGaugeInput(const InputEvent &event) {
	if(!accuracyGaugeVisible())
		return false;
	if(event.keyDown(InputKey::esc)) {
		m_accuracy_open = false;
		return true;
	}
	if(!event.isMouseEvent() && !event.isMouseOverEvent())
		return false;
	auto r = accuracyGaugeRect();
	float2 p = float2(event.mousePos()) - r.min();
	if(event.mouseButtonDown(InputButton::left) || event.mouseButtonDown(InputButton::right)) {
		m_accuracy_open = false;
		if(event.mouseButtonDown(InputButton::left) && p.x >= 6 && p.x < 38 &&
		   p.y >= 9 && p.y < 65)
			retailSetSentryThreshold(int(p.y - 9) / 14);
	}
	// The click must not reach a stance button or issue an order underneath.
	return true;
}

// Squad tab flash while a soldier's sentry has spotted a target (combat sentryAlert()).
bool Controller::squadTabAlertFlash(int pc_index) const {
	const auto *sp = singlePlayerMode();
	if(!sp || !sp->sentryAlert(pc_index))
		return false;
	return std::fmod(getTime(), 0.5) < 0.25;
}

// Retail help_text squadmember = "%s, HP: %d/%d\n(F%d)" / squadmember_dead = "%s, Dead".
string Controller::squadTabTooltip(int pc_index) const {
	const auto *sp = singlePlayerMode();
	if(!sp || pc_index < 0 || pc_index >= sp->pcCount())
		return {};
	const auto *member = sp->pcAt(pc_index);
	if(!member)
		return {};
	const Actor *actor = m_world->refEntity<Actor>(member->entityRef());
	bool alive = actor && !actor->isDead();
	string templ = alive ? locale::helpText("squadmember", "%s, HP: %d/%d\\n(F%d)") :
						   locale::helpText("squadmember_dead", "%s, Dead");
	// Substitute the printf-style tokens in order without trusting the data as a format string
	string args_s[1] = {member->character().name()};
	int args_d[3] = {alive ? int(actor->hitPoints()) : 0,
					 alive ? sp->soldierMaxHPForEntity(actor->ref()) : 0, pc_index + 1};
	string out;
	int si = 0, di = 0;
	for(size_t i = 0; i < templ.size(); i++) {
		if(templ[i] == '%' && i + 1 < templ.size()) {
			char c = templ[i + 1];
			if(c == 's' && si < 1) {
				out += args_s[si++];
				i++;
				continue;
			}
			if(c == 'd' && di < 3) {
				out += toString(args_d[di++]);
				i++;
				continue;
			}
		}
		out += templ[i];
	}
	return out;
}

}
