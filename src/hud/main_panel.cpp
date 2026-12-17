// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/main_panel.h"
#include "hud/button.h"
#include "hud/char_icon.h"
#include "hud/weapon.h"

#include "game/actor.h"
#include "game/game_mode.h"
#include "game/pc_controller.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "res_manager.h"

#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/vulkan/vulkan_image.h>

namespace hud {

namespace {

	// Exact riveted bay coordinates inside retail gui/back/game_bar_long.zar (1024x128)
	const FRect s_portrait_bay(381, 44, 453, 122);
	const FRect s_weapon1_bay(458, 44, 604, 122);
	const FRect s_weapon2_bay(610, 44, 756, 122);
	const float2 s_hud_stance_size(25, 23);

	// 5 stacked retail metal buttons (SKL, INV, CHR, PIP, MNU) in right bay
	const float2 s_right_btn_origin(842.0f, 8.0f);
	const float2 s_right_btn_size(60.0f, 21.0f);
	const float s_right_btn_gap = 2.0f;

	enum RightButtonAction {
		rbtn_skilldex = 100,
		rbtn_inventory = layer_inventory,
		rbtn_character = layer_character,
		rbtn_pipboy = 101,
		rbtn_menu = layer_options,
	};

	struct RightButtonDef {
		int id;
		const char *sp_label;
		const char *mp_label;
		int mp_layer_id;
	};

	static const RightButtonDef s_right_buttons[] = {
		{rbtn_skilldex, "SKL", "CLS", layer_class},
		{rbtn_inventory, "INV", "INV", layer_inventory},
		{rbtn_character, "CHR", "CHR", layer_character},
		{rbtn_pipboy, "PIP", "STS", layer_stats},
		{rbtn_menu, "MNU", "MNU", layer_options},
	};

	struct StanceButton {
		Stance stance_id;
		HudIcon icon_id;
	};

	static const StanceButton s_stance_buttons[] = {
		{Stance::stand, HudIcon::stance_stand},
		{Stance::crouch, HudIcon::stance_crouch},
		{Stance::prone, HudIcon::stance_prone},
	};

	static const HudIcon s_ai_stance_icons[3] = {
		HudIcon::sentry_aggressive,
		HudIcon::sentry_defensive,
		HudIcon::sentry_passive,
	};

}

HudMainPanel::HudMainPanel(const FRect &rect) : HudLayer(rect) {
	m_bar_tex = res::getGuiTexture("back/game_bar_long");

	m_hud_char_icon = make_shared<HudCharIcon>(s_portrait_bay);
	m_hud_weapon = make_shared<HudWeapon>(s_weapon1_bay);
	m_hud_weapon2 = make_shared<HudWeapon>(s_weapon2_bay);

	// 3 Posture buttons (Stand / Crouch / Prone) at x=767
	{
		float y = 45.0f;
		for(int n = 0; n < arraySize(s_stance_buttons); n++) {
			FRect sr(float2(767.0f, y), float2(767.0f, y) + s_hud_stance_size);
			PHudButton stance(new HudRadioButton(sr, (int)s_stance_buttons[n].stance_id, 1));
			stance->setIcon(s_stance_buttons[n].icon_id);
			m_hud_stances.push_back(std::move(stance));
			y += s_hud_stance_size.y + 3.0f;
		}
	}

	// 3 Vault-Boy AI Stance buttons (Aggressive / Defensive / Passive) at x=799
	{
		float y = 45.0f;
		for(int n = 0; n < 3; n++) {
			FRect sr(float2(799.0f, y), float2(799.0f, y) + s_hud_stance_size);
			PHudButton btn(new HudRadioButton(sr, n, 2));
			btn->setIcon(s_ai_stance_icons[n]);
			m_hud_ai_stances.push_back(std::move(btn));
			y += s_hud_stance_size.y + 3.0f;
		}
	}

	// 5 Stacked Retail Metal Buttons (SKL, INV, CHR, PIP, MNU) at x=842
	{
		float y = s_right_btn_origin.y;
		for(int n = 0; n < arraySize(s_right_buttons); n++) {
			FRect br(float2(s_right_btn_origin.x, y),
					 float2(s_right_btn_origin.x, y) + s_right_btn_size);
			PHudButton button(new HudToggleButton(br, s_right_buttons[n].id));
			button->setLabel(s_right_buttons[n].sp_label);
			button->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
			m_hud_buttons.emplace_back(std::move(button));
			y += s_right_btn_size.y + s_right_btn_gap;
		}
	}

	attach(m_hud_weapon);
	attach(m_hud_weapon2);
	attach(m_hud_char_icon);
	for(auto &b : m_hud_buttons)
		attach(b);
	for(auto &s : m_hud_stances)
		attach(s);
	for(auto &a : m_hud_ai_stances)
		attach(a);
}

HudMainPanel::~HudMainPanel() {}

bool HudMainPanel::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::button_clicked) {
		HudButton *source = dynamic_cast<HudButton *>(event.source);
		bool is_sp = m_world && m_world->mode() == World::Mode::single_player;
		if(isOneOf(source, m_hud_buttons)) {
			int id = source->id();
			if(is_sp) {
				if(id == rbtn_skilldex)
					handleEvent(HudEvent::skilldex_requested);
				else if(id == rbtn_pipboy)
					handleEvent(HudEvent::pipboy_requested);
				else
					handleEvent(HudEvent::layer_changed, id);
			} else {
				for(int n = 0; n < (int)m_hud_buttons.size() && n < arraySize(s_right_buttons); n++) {
					if(m_hud_buttons[n].get() == source) {
						handleEvent(HudEvent::layer_changed, s_right_buttons[n].mp_layer_id);
						break;
					}
				}
			}
			return true;
		}

		if(isOneOf(source, m_hud_ai_stances)) {
			handleEvent(HudEvent::ai_stance_changed, source->id());
			return true;
		}

		if(!m_pc_controller)
			return false;

		if(m_hud_char_icon.get() == source) {
			handleEvent(HudEvent::center_camera);
		}
		if(isOneOf(source, m_hud_stances) && m_pc_controller->canChangeStance()) {
			if(m_world) {
				if(auto *sp = dynamic_cast<SinglePlayerMode *>(m_world->gameMode())) {
					if(sp->isEnemyTurn()) {
						sp->pushToast("Enemy turn in progress!");
						return true;
					}
					if(const auto *rpg = sp->activeSoldierRPG(); rpg && rpg->unconscious) {
						sp->pushToast("Active soldier is unconscious!");
						return true;
					}
				}
			}
			m_pc_controller->setStance((Stance)event.value);
		}
		if(m_hud_weapon2.get() == source) {
			handleEvent(HudEvent::swap_hands);
			return true;
		}
		if(m_hud_weapon.get() == source) {
			const Actor *actor = m_pc_controller->actor();
			if(!actor || actor->isDead())
				return true;
			const auto &w = actor->inventory().weapon();
			auto *sp = m_world ? dynamic_cast<SinglePlayerMode *>(m_world->gameMode()) : nullptr;
			bool full_or_no_ammo =
				(w.proto().max_ammo <= 0 || actor->inventory().ammo().count >= w.proto().max_ammo);

			// Right-click (event.value == 1) always cycles fire mode; left-click cycles fire mode
			// when ammo is full (and reloads when ammo < max_ammo).
			if(event.value == 1 || full_or_no_ammo) {
				auto modes = w.attackModes();
				if((modes & AttackMode::single) && (modes & AttackMode::burst)) {
					m_prefer_burst = !m_prefer_burst;
					if(sp)
						sp->pushToast(m_prefer_burst ? "Fire Mode: Burst" : "Fire Mode: Single");
				} else if(event.value == 1 && sp) {
					sp->pushToast("No alternate fire mode for this weapon");
				}
				return true;
			}

			if(sp) {
				if(sp->isEnemyTurn()) {
					sp->pushToast("Enemy turn in progress!");
					return true;
				}
				if(const auto *rpg = sp->activeSoldierRPG(); rpg && rpg->unconscious) {
					sp->pushToast("Active soldier is unconscious!");
					return true;
				}
				if(sp->combatMode() != CombatMode::real_time && !sp->spendAP(2.0f)) {
					sp->pushToast(sp->combatMode() == CombatMode::turn_based ?
									  "Not enough AP to reload (2 AP) - Press ENTER to End Turn" :
									  "Not enough AP to reload (2 AP)");
					return true;
				}
			}
			m_pc_controller->reload();
		}

		return true;
	}

	return false;
}

void HudMainPanel::setCanShowLayer(int layer_id, bool can_show) {
	for(auto &button : m_hud_buttons)
		if(button->id() == layer_id)
			button->setGreyed(!can_show);
}

void HudMainPanel::setCurrentLayer(int layer_id) {
	for(auto &button : m_hud_buttons)
		button->setEnabled(button->id() == layer_id);
}

void HudMainPanel::applyCompactButtonStyle() {
	HudStyle btn_style = defaultStyle();
	btn_style.font_name = "liberation_16";
	for(auto &button : m_hud_buttons)
		button->setStyle(btn_style);
}

const Actor *HudMainPanel::activeActor() const {
	return m_pc_controller ? m_pc_controller->actor() : nullptr;
}

void HudMainPanel::onDraw(Canvas2D &out) const {
	FRect r = this->rect();
	if(m_bar_tex) {
		out.setMaterial({m_bar_tex, ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(r);
	} else {
		HudLayer::onDraw(out);
	}

	// Retail green AP LED pips strip above the weapon bays
	if(m_max_ap > 0) {
		int pips = clamp(m_max_ap, 1, 14);
		int lit = clamp(m_cur_ap, 0, pips);
		float start_x = r.x() + 468.0f;
		float pip_y = r.y() + 33.0f;
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		for(int i = 0; i < pips; i++) {
			FRect pr(start_x + i * 10.0f, pip_y, start_x + i * 10.0f + 7.0f, pip_y + 7.0f);
			if(i < lit) {
				out.addFilledRect(pr, FColor(0.18f, 0.92f, 0.24f, 0.96f));
				out.addRect(pr, FColor(0.55f, 1.0f, 0.58f, 0.95f));
			} else {
				out.addFilledRect(pr, FColor(0.08f, 0.14f, 0.08f, 0.90f));
				out.addRect(pr, FColor(0.22f, 0.28f, 0.20f, 0.85f));
			}
		}
		out.setMaterial({});
	}
}

void HudMainPanel::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);

	bool is_sp = m_world && m_world->mode() == World::Mode::single_player;
	for(int n = 0; n < (int)m_hud_buttons.size() && n < arraySize(s_right_buttons); n++) {
		m_hud_buttons[n]->setLabel(is_sp ? s_right_buttons[n].sp_label :
										   s_right_buttons[n].mp_label);
		m_hud_buttons[n]->setVisible(true, false);
	}

	const auto *sp = is_sp ? game::SinglePlayerMode::activeInstance() : nullptr;
	int ai_idx = 2; // Passive / follow default
	if(sp) {
		if(sp->squadStance() == SquadStance::aggressive)
			ai_idx = 0;
		else if(sp->squadStance() == SquadStance::defensive ||
				sp->squadStance() == SquadStance::guard)
			ai_idx = 1;
		else
			ai_idx = 2;
	}
	for(int n = 0; n < (int)m_hud_ai_stances.size(); n++) {
		m_hud_ai_stances[n]->setVisible(is_sp, false);
		m_hud_ai_stances[n]->setEnabled(n == ai_idx);
	}

	const Character *character = m_pc_controller ? &m_pc_controller->pc().character() : nullptr;
	const Actor *actor = m_pc_controller ? m_pc_controller->actor() : nullptr;

	int stance = m_pc_controller ? m_pc_controller->targetStance() : -1;
	if(actor && actor->isDead())
		stance = (int)Stance::prone;

	for(auto &button : m_hud_stances) {
		button->setEnabled(button->id() == stance);
		button->setGreyed(stance == -1 || !actor || actor->isDead());
	}
	m_hud_weapon->setGreyed(!actor || actor->isDead());
	m_hud_weapon2->setGreyed(!actor || actor->isDead());

	m_hud_char_icon->setCharacter(character ? make_shared<Character>(*character) : PCharacter());

	if(actor) {
		const Weapon &weapon = actor->inventory().weapon();
		int max_hp = actor->proto().actor->hit_points;
		int ac = 0;
		if(sp) {
			max_hp = sp->soldierMaxHPForEntity(actor->ref());
			if(const auto *rpg = sp->activeSoldierRPG()) {
				m_cur_ap = (int)std::floor(rpg->ap + 0.01f);
				m_max_ap = (int)std::floor(rpg->max_ap + 0.01f);
				ac = rpg->agi;
				if(!actor->inventory().armour().isDummy())
					ac += actor->inventory().armour().proto().armor_class;
			}
		} else {
			m_cur_ap = 0;
			m_max_ap = 0;
		}
		m_hud_char_icon->setHP(actor->hitPoints(), max_hp);
		m_hud_char_icon->setAC(ac);
		m_hud_weapon->setWeapon(weapon);
		m_hud_weapon->setAmmoCount(actor->inventory().ammo().count);
		if(m_prefer_burst && (weapon.attackModes() & AttackMode::burst))
			m_hud_weapon->setAttackMode(AttackMode::burst);
		else if(auto mode = actor->validateAttackMode(none))
			m_hud_weapon->setAttackMode(*mode);
		else if(weapon.attackModes() & AttackMode::single)
			m_hud_weapon->setAttackMode(AttackMode::single);
		else if(weapon.attackModes() & AttackMode::burst)
			m_hud_weapon->setAttackMode(AttackMode::burst);

		// Populate secondary hand bay with first alternate weapon in backpack (or dummy/unarmed)
		Weapon sec_weapon = Item::dummyWeapon();
		const auto &inv = actor->inventory();
		for(int i = 0; i < inv.size(); i++) {
			const Item &it = inv[i].item;
			if(it.type() == ItemType::weapon && it != weapon) {
				sec_weapon = Weapon(it);
				break;
			}
		}
		m_hud_weapon2->setWeapon(sec_weapon);
		m_hud_weapon2->setAmmoCount(0);
		if(!sec_weapon.isDummy()) {
			auto m2 = sec_weapon.attackModes();
			if(m2 & AttackMode::single)
				m_hud_weapon2->setAttackMode(AttackMode::single);
			else if(m2 & AttackMode::burst)
				m_hud_weapon2->setAttackMode(AttackMode::burst);
			else if(m2 & AttackMode::throwing)
				m_hud_weapon2->setAttackMode(AttackMode::throwing);
			else if(m2 & AttackMode::slash)
				m_hud_weapon2->setAttackMode(AttackMode::slash);
			else if(m2 & AttackMode::thrust)
				m_hud_weapon2->setAttackMode(AttackMode::thrust);
			else if(m2 & AttackMode::swing)
				m_hud_weapon2->setAttackMode(AttackMode::swing);
			else
				m_hud_weapon2->setAttackMode(AttackMode::punch);
		}
	} else {
		m_cur_ap = 0;
		m_max_ap = 0;
		m_hud_char_icon->setHP(0, 0);
		m_hud_char_icon->setAC(0);
		m_hud_weapon->setWeapon(Item::dummyWeapon());
		m_hud_weapon->setAmmoCount(0);
		m_hud_weapon->setAttackMode(AttackMode::single);
		m_hud_weapon2->setWeapon(Item::dummyWeapon());
		m_hud_weapon2->setAmmoCount(0);
	}
}

}
