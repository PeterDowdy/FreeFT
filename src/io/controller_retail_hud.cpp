// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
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

void Controller::retailCycleSentryThreshold() {
	if(retailSentryCommandsBlocked())
		return;
	if(auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode); dmc && !singlePlayerMode()) {
		// command 0x0f (brain 0x2d0, +0x1b1) for the selected units: all move to the level
		// after the active one's
		if(EntityRef lead = mpSentryUnit()) {
			int want = (dmc->sentryView(lead).threshold + 1) % sentry_threshold_count;
			for(EntityRef unit : mpSelectedUnits())
				dmc->sendSentry(unit, -1, want);
		}
		return;
	}
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	auto targets = retailSentryTargets();
	if(targets.empty())
		return;
	// All selected soldiers move to the level after the active one's, so a mixed
	// selection converges instead of cycling out of step.
	int lead = targets[0];
	sp->cycleSentryThreshold(lead);
	int want = sp->sentryThreshold(lead);
	for(int n = 1; n < (int)targets.size(); n++) {
		for(int step = 0; step < 4 && sp->sentryThreshold(targets[n]) != want; step++)
			sp->cycleSentryThreshold(targets[n]);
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

// The active soldier's sentry accuracy threshold (percent)
int Controller::activeSentryThreshold() const {
	if(const auto *sp = singlePlayerMode())
		return sp->sentryThreshold(sp->activePCIndex());
	if(const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode))
		return sentryThresholdPercent(dm->sentryView(mpSentryUnit()).threshold);
	return sentryThresholdPercent(2);
}

void Controller::retailRequestEndCombat() {
	auto *sp = singlePlayerMode();
	if(!sp || sp->isEnemyTurn())
		return;
	sp->requestEndCombat();
	m_selected_pcs = {sp->activePCIndex()};
}

// gui/back/accuracy.zar (44x75): four lamps top to bottom green / yellow / orange / red for the
// sentry accuracy threshold levels 95 / 66 / 33 / 1 % (combat_rules sentryThresholdPercent).
// The lit lamp is the active soldier's level. Placement (stacked above the end_turn panel slot
// at the right end of the main bar) is a FreeFT choice: no retail layout source.
namespace {
	const float2 s_acc_size(44.0f, 75.0f);
	const float s_acc_lamp_y[4] = {10.0f, 24.0f, 38.0f, 52.0f};
	const float s_acc_lamp_h = 13.0f;
	const float s_acc_lamp_x0 = 6.0f, s_acc_lamp_x1 = 38.0f;
	const FColor s_acc_lamp_col[4] = {FColor(0.55f, 1.0f, 0.1f), FColor(1.0f, 0.85f, 0.1f),
									  FColor(1.0f, 0.5f, 0.05f), FColor(1.0f, 0.12f, 0.08f)};

	bool inRect(float2 p, const FRect &r) {
		return p.x >= r.x() && p.y >= r.y() && p.x < r.ex() && p.y < r.ey();
	}

	int thresholdLevel(int percent) {
		return percent >= 95 ? 0 : percent >= 66 ? 1 : percent >= 33 ? 2 : 3;
	}
}

bool Controller::accuracyGaugeVisible() const {
	const auto *sp = singlePlayerMode();
	if(!m_hud || !m_hud->isVisible() || m_hub_modal != HubModal::none || m_dialogue_open ||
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
	FRect panel = m_hud && m_hud->mainPanel() ? m_hud->mainPanel()->rect() : FRect();
	float2 vp = float2(m_last_viewport_size);
	// The 1024-wide bar is centred and clipped on narrower screens: stay on screen (at 800x600
	// retail draws the end_turn panel flush with the right edge, retail_lab/shots/tb1)
	float ex = panel.empty() ? vp.x : min(panel.ex(), vp.x);
	float y = panel.empty() ? vp.y - 140.0f : panel.y();
	// end_turn panel is 52 px tall; leave its slot free whether or not it is shown
	float2 tl(std::floor(ex - s_acc_size.x), std::floor(y - 52.0f - 2.0f - s_acc_size.y));
	return FRect(tl, tl + s_acc_size);
}

void Controller::drawAccuracyGauge(Canvas2D &canvas) const {
	if(!accuracyGaugeVisible())
		return;
	FRect r = accuracyGaugeRect();
	int level = thresholdLevel(activeSentryThreshold());
	if(PVImageView tex = res::getGuiTexture("back/accuracy")) {
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(r);
	} else {
		canvas.setMaterial({});
		canvas.addFilledRect(r, FColor(0.2f, 0.15f, 0.1f, 0.95f));
	}
	// Blended: the default material draws the 0.55 alpha lamp opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	for(int n = 0; n < 4; n++) {
		FRect lamp(r.x() + s_acc_lamp_x0, r.y() + s_acc_lamp_y[n], r.x() + s_acc_lamp_x1,
				   r.y() + s_acc_lamp_y[n] + s_acc_lamp_h);
		if(n == level) {
			FColor c = s_acc_lamp_col[n];
			canvas.addFilledRect(lamp, FColor(c.r, c.g, c.b, 0.55f));
			canvas.addRect(lamp, FColor(1.0f, 1.0f, 0.8f, 0.9f));
		}
	}
	float2 mp = float2(m_last_mouse_pos);
	if(inRect(mp, r)) {
		auto &font = res::getFont("liberation_16");
		string tip = stdFormat("%d%% - ", activeSentryThreshold()) +
					 locale::helpText("right_accuracy", "Right Click - Set accuracy threshold");
		float2 ts = float2(font.evalExtents(tip).size());
		float2 tl(clamp(mp.x - ts.x, 2.0f, float(m_last_viewport_size.x) - ts.x - 6.0f),
				  r.y() - ts.y - 8.0f);
		FRect box(tl, tl + ts + float2(6.0f, 4.0f));
		canvas.addFilledRect(box, FColor(0.0f, 0.0f, 0.0f, 0.85f));
		res::drawText(font, canvas, tl + float2(3.0f, 2.0f), {Color(60, 248, 0), ColorId::black}, tip);
	}
}

bool Controller::handleAccuracyGaugeInput(const InputEvent &event) {
	if(!(event.mouseButtonDown(InputButton::right) || event.mouseButtonDown(InputButton::left)) ||
	   !accuracyGaugeVisible())
		return false;
	if(!inRect(float2(event.mousePos()), accuracyGaugeRect()))
		return false;
	retailCycleSentryThreshold();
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
