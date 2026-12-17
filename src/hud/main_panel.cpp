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

#include <fwk/gfx/canvas_2d.h>
#include <fwk/vulkan/vulkan_image.h>

namespace hud {

namespace {

	// Exact riveted bay coordinates inside retail gui/back/game_bar_long.zar (1024x128)
	const FRect s_portrait_bay(381, 44, 453, 122);
	const FRect s_weapon1_bay(458, 44, 604, 122);
	const float2 s_hud_button_size(58, 24);
	const float2 s_hud_stance_size(25, 23);

	struct Button {
		int layer_id;
		const char *name;
	};

	static Button s_buttons[] = {{layer_inventory, "INV"},
								 {layer_character, "CHAR"},
								 {layer_class, "CLASS"},
								 {layer_stats, "STATS"},
								 {layer_options, "OPT"}};

	struct StanceButton {
		Stance stance_id;
		HudIcon icon_id;
	};

	static StanceButton s_stance_buttons[] = {{Stance::prone, HudIcon::stance_prone},
											  {Stance::crouch, HudIcon::stance_crouch},
											  {Stance::stand, HudIcon::stance_stand}};

}

HudMainPanel::HudMainPanel(const FRect &rect) : HudLayer(rect) {
	m_bar_tex = res::getGuiTexture("back/game_bar_long");

	m_hud_char_icon = make_shared<HudCharIcon>(s_portrait_bay);
	m_hud_weapon = make_shared<HudWeapon>(s_weapon1_bay);

	{
		FRect stance_rect(float2(767.0f, 97.0f), float2(767.0f, 97.0f) + s_hud_stance_size);

		for(int n = 0; n < arraySize(s_stance_buttons); n++) {
			PHudButton stance(
				new HudRadioButton(stance_rect, (int)s_stance_buttons[n].stance_id, 1));
			stance->setIcon(s_stance_buttons[n].icon_id);
			m_hud_stances.push_back(std::move(stance));

			stance_rect += float2(0.0f, -(s_hud_stance_size.y + 3.0f));
		}
	}

	{
		FRect button_rect(float2(381.0f, 6.0f), float2(381.0f, 6.0f) + s_hud_button_size);

		for(int n = 0; n < arraySize(s_buttons); n++) {
			PHudButton button(new HudToggleButton(button_rect, s_buttons[n].layer_id));
			button->setLabel(s_buttons[n].name);
			m_hud_buttons.emplace_back(std::move(button));
			button_rect += float2(button_rect.width() + 6.0f, 0.0f);
		}
	}

	attach(m_hud_weapon);
	attach(m_hud_char_icon);
	for(int n = 0; n < (int)m_hud_buttons.size(); n++)
		attach(m_hud_buttons[n]);
	for(int n = 0; n < (int)m_hud_stances.size(); n++)
		attach(m_hud_stances[n]);
}

HudMainPanel::~HudMainPanel() {}

bool HudMainPanel::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::button_clicked) {
		HudButton *source = dynamic_cast<HudButton *>(event.source);
		if(isOneOf(source, m_hud_buttons)) {
			handleEvent(HudEvent::layer_changed, source->id());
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
}

void HudMainPanel::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);

	bool is_sp = m_world && m_world->mode() == World::Mode::single_player;
	float bx = 381.0f;
	float by = 6.0f;
	for(auto &button : m_hud_buttons) {
		bool visible = !(is_sp && (button->id() == layer_class || button->id() == layer_stats));
		button->setVisible(visible, false);
		if(visible) {
			button->setPos(float2(bx, by));
			bx += s_hud_button_size.x + 6.0f;
		}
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

	m_hud_char_icon->setCharacter(character ? make_shared<Character>(*character) : PCharacter());

	if(actor) {
		const Weapon &weapon = actor->inventory().weapon();
		int max_hp = actor->proto().actor->hit_points;
		if(const auto *sp = game::SinglePlayerMode::activeInstance())
			max_hp = sp->soldierMaxHPForEntity(actor->ref());
		m_hud_char_icon->setHP(actor->hitPoints(), max_hp);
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
	} else {
		m_hud_char_icon->setHP(0, 0);
		m_hud_weapon->setWeapon(Item::dummyWeapon());
		m_hud_weapon->setAmmoCount(0);
		m_hud_weapon->setAttackMode(AttackMode::single);
	}
}

}
