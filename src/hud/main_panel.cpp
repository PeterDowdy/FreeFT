// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/main_panel.h"
#include "hud/button.h"
#include "hud/char_icon.h"
#include "hud/weapon.h"

#include "game/actor.h"
#include "game/combat_rules.h"
#include "game/death_match.h"
#include "game/game_mode.h"
#include "game/pc_controller.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "res_manager.h"
#include "sys/locale.h"

#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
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
		const char *help_key; // locale/gui/help_text.txt
		const char *sp_label;
		const char *mp_label;
		const char *sp_tooltip;
		const char *mp_tooltip;
		int mp_layer_id;
	};

	static const RightButtonDef s_right_buttons[] = {
		{rbtn_skilldex, "skilldex", "SKL", "CLS", "Skilldex", "Class", layer_class},
		{rbtn_inventory, "inventory", "INV", "INV", "Inventory", "Inventory", layer_inventory},
		{rbtn_character, "character", "CHR", "CHR", "Character Screen", "Character Screen", layer_character},
		{rbtn_pipboy, "pipboy", "PIP", "STS", "Pipboy 2000BE", "Stats", layer_stats},
		{rbtn_menu, "menu", "MNU", "MNU", "Menu (Esc)", "Menu (Esc)", layer_options},
	};

	struct StanceButton {
		Stance stance_id;
		HudIcon icon_id;
		const char *help_key;
		const char *tooltip;
	};

	static const StanceButton s_stance_buttons[] = {
		{Stance::stand, HudIcon::stance_stand, "stand", "Stand (Q)"},
		{Stance::crouch, HudIcon::stance_crouch, "crouch", "Crouch (A)"},
		{Stance::prone, HudIcon::stance_prone, "prone", "Prone (Z)"},
	};

	// Retail order top to bottom: Sentry Off (Sentry1), Defensive (Sentry2), Aggressive (Sentry3)
	static const HudIcon s_ai_stance_icons[3] = {
		HudIcon::sentry_passive,
		HudIcon::sentry_defensive,
		HudIcon::sentry_aggressive,
	};

	static const char *s_ai_stance_help_keys[3] = {"sentry1", "sentry2", "sentry3"};
	static const char *s_ai_stance_tooltips[3] = {
		"Sentry Mode Off (,)",
		"Sentry Mode Defensive (.)",
		"Sentry Mode Aggressive (/)",
	};

	// Sentry buttons: LMB selects the mode, RMB opens the accuracy threshold
	// (help_text right_accuracy "Right Click - Set accuracy threshold").
	class HudSentryButton : public HudRadioButton {
	  public:
		using HudRadioButton::HudRadioButton;

	  protected:
		bool onInput(const InputEvent &event) override {
			if(event.mouseButtonDown(InputButton::right)) {
				m_armed = isVisible() && !isGreyed() && isMouseOver(event);
				if(m_armed)
					return true;
			}
			if(event.mouseButtonUp(InputButton::right) && m_armed) {
				m_armed = false;
				if(isVisible() && !isGreyed() && isMouseOver(event)) {
					playSound(m_click_sound);
					handleEvent(this, HudEvent::sentry_threshold, m_id);
				}
				return true;
			}
			return HudRadioButton::onInput(event);
		}
		bool m_armed = false;
	};

	// Invisible hover zone that only carries a tooltip (e.g. the AP pip strip).
	class HudTooltipZone : public HudButton {
	  public:
		using HudButton::HudButton;

	  protected:
		void onDraw(Canvas2D &) const override {}
		bool onInput(const InputEvent &event) override {
			if(event.isMouseOverEvent())
				m_is_highlighted = isMouseOver(event);
			return false;
		}
	};

	static bool s_mp_aimed = false;

	class HudBayIconButton : public HudClickButton {
	  public:
		enum class IconKind { radar, log };

		HudBayIconButton(const FRect &rect, IconKind kind)
			: HudClickButton(rect), m_kind(kind) {
			setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
		}

		void onDraw(Canvas2D &out) const override {
			HudClickButton::onDraw(out);
			FRect r = this->rect();
			float a = alpha();
			bool active = isEnabled() || isHighlighted();

			FRect inner = r.inset(float2(4.0f, 4.0f));
			FColor bg_col = active ? FColor(0.04f, 0.14f, 0.05f, 0.94f * a) :
									 FColor(0.02f, 0.08f, 0.03f, 0.92f * a);
			FColor border_col = active ? FColor(0.42f, 0.96f, 0.46f, 0.96f * a) :
										 FColor(0.22f, 0.68f, 0.26f, 0.90f * a);

			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(inner, bg_col);
			out.addRect(inner, border_col);

			if(m_kind == IconKind::radar) {
				// Crisp green radar grid + blips
				FColor grid_col = active ? FColor(0.28f, 0.84f, 0.34f, 0.85f * a) :
										   FColor(0.18f, 0.62f, 0.22f, 0.78f * a);
				float cx = floor(inner.center().x);
				float cy = floor(inner.center().y);
				float qx1 = floor(inner.x() + inner.width() * 0.28f);
				float qx2 = floor(inner.x() + inner.width() * 0.72f);
				float qy1 = floor(inner.y() + inner.height() * 0.30f);
				float qy2 = floor(inner.y() + inner.height() * 0.70f);

				// Vertical & horizontal grid lines
				out.addFilledRect(FRect(cx, inner.y() + 1.0f, cx + 1.0f, inner.ey() - 1.0f),
								  grid_col);
				out.addFilledRect(FRect(inner.x() + 1.0f, cy, inner.ex() - 1.0f, cy + 1.0f),
								  grid_col);
				out.addFilledRect(FRect(qx1, inner.y() + 1.0f, qx1 + 1.0f, inner.ey() - 1.0f),
								  mulAlpha(grid_col, 0.55f));
				out.addFilledRect(FRect(qx2, inner.y() + 1.0f, qx2 + 1.0f, inner.ey() - 1.0f),
								  mulAlpha(grid_col, 0.55f));
				out.addFilledRect(FRect(inner.x() + 1.0f, qy1, inner.ex() - 1.0f, qy1 + 1.0f),
								  mulAlpha(grid_col, 0.55f));
				out.addFilledRect(FRect(inner.x() + 1.0f, qy2, inner.ex() - 1.0f, qy2 + 1.0f),
								  mulAlpha(grid_col, 0.55f));

				// Bright radar blips
				FColor blip_col(0.60f, 1.0f, 0.62f, 0.98f * a);
				out.addFilledRect(FRect(cx - 1.0f, cy - 1.0f, cx + 1.0f, cy + 1.0f), blip_col);
				out.addFilledRect(FRect(qx2 - 2.0f, qy1 - 1.0f, qx2, qy1 + 1.0f), blip_col);
				out.addFilledRect(FRect(qx1, qy2, qx1 + 2.0f, qy2 + 2.0f),
								  FColor(1.0f, 0.85f, 0.30f, 0.95f * a));
			} else {
				// Crisp document / message log lines
				FColor line_col = active ? FColor(0.55f, 1.0f, 0.58f, 0.96f * a) :
										   FColor(0.36f, 0.88f, 0.40f, 0.90f * a);
				float lx = inner.x() + 2.5f;
				float max_w = max(4.0f, inner.width() - 5.0f);
				static const float s_fracs[4] = {0.92f, 0.72f, 0.96f, 0.62f};
				float ly = floor(inner.y() + 2.5f);
				for(int i = 0; i < 4; i++) {
					float lw = floor(max_w * s_fracs[i]);
					out.addFilledRect(FRect(lx, ly, lx + lw, ly + 1.5f), line_col);
					ly += 3.0f;
				}
			}
			out.setMaterial({});
		}

	  private:
		IconKind m_kind;
	};

	class HudTooltipOverlay : public HudWidget {
	  public:
		HudTooltipOverlay() : HudWidget(FRect(0.0f, 0.0f, 0.0f, 0.0f)) {}

		void setSuppressed(bool suppressed) { m_suppressed = suppressed; }

		void onDraw(Canvas2D &out) const override {
			if(m_suppressed || !parent())
				return;
			float panel_w = parent()->rect().width();
			for(const auto &child : parent()->children()) {
				const auto *btn = dynamic_cast<const HudButton *>(child.get());
				if(btn && btn->isVisible() && btn->isHighlighted() && !btn->tooltip().empty()) {
					HudButton::drawTooltipBox(out, btn->rect(), btn->tooltip(), btn->alpha(),
											  365.0f, panel_w - 4.0f);
					break;
				}
			}
		}

	  private:
		bool m_suppressed = false;
	};

}

// AP shown under "USE ON" for a hand item: the skill's cost for SkillConsumables (retail lab:
// firstAidKit / fieldMedicKit 10, doctorsBag / paramedicsBag / toolKit / superToolKit 15),
// none for lockpicks. A stimpak bay shows "USE ON" and no AP, active or not (retail R6.1,
// r6_bays_q2 / r6_u_bays); the other Consumables (chems) and books are drawn the same way.
int handItemUseAP(const Item &item) {
	if(item.isDummy() || item.type() != ItemType::other)
		return -1;
	auto &proto = static_cast<const OtherItemProto &>(item.proto());
	if(proto.skill_use == "firstAid")
		return ap_cost::firstAid();
	if(proto.skill_use == "doctor")
		return ap_cost::doctor();
	if(proto.skill_use == "repair")
		return ap_cost::repair();
	if(proto.category == "lockpick" || proto.trap || proto.category == "detonator" ||
	   proto.category == "key" || proto.category == "holodisk")
		return -1;
	return -1;
}

FRect HudMainPanel::weaponBayRect(int hand) const {
	return (hand == 0 ? s_weapon1_bay : s_weapon2_bay) + rect().min();
}

HudMainPanel::HudMainPanel(const FRect &rect) : HudLayer(rect) {
	m_bar_tex = res::getGuiTexture("back/game_bar_long");
	m_panel_tex = res::getGuiTexture("back/game_bar_panel");
	m_ap_front = res::getGuiTexture("misc/ap_dot_front");
	m_ap_back = res::getGuiTexture("misc/ap_dot_back");

	m_hud_char_icon = make_shared<HudCharIcon>(s_portrait_bay);
	m_hud_weapon = make_shared<HudWeapon>(s_weapon1_bay);
	m_hud_weapon2 = make_shared<HudWeapon>(s_weapon2_bay);

	// Stacked retail Radar / Log icon buttons left of the portrait bay (x=351..377, y=42..92)
	m_btn_radar = make_shared<HudBayIconButton>(FRect(351.0f, 42.0f, 377.0f, 66.0f),
												HudBayIconButton::IconKind::radar);
	m_btn_radar->setTooltip(locale::helpText("mmmap", "Minimap (Numpad Enter)").c_str());
	m_btn_log = make_shared<HudBayIconButton>(FRect(351.0f, 68.0f, 377.0f, 92.0f),
											  HudBayIconButton::IconKind::log);
	m_btn_log->setTooltip(locale::helpText("mmtext", "Text Log (Numpad Enter)").c_str());

	// 3 Vault-Boy AI Aggression buttons (Aggressive / Defensive / Passive) on LEFT at x=767
	{
		float y = 45.0f;
		for(int n = 0; n < 3; n++) {
			FRect sr(float2(767.0f, y), float2(767.0f, y) + s_hud_stance_size);
			PHudButton btn(new HudSentryButton(sr, n, 2));
			btn->setIcon(s_ai_stance_icons[n]);
			btn->setTooltip(locale::helpText(s_ai_stance_help_keys[n], s_ai_stance_tooltips[n]).c_str());
			m_hud_ai_stances.push_back(std::move(btn));
			y += s_hud_stance_size.y + 3.0f;
		}
		// mp29: the overwatch button sits where Sentry Off is (0x47f420 moves +0x19b and +0x1a7
		// to the same spot); the game bar update 0x4803a0 shows it only in TB / ITB
		// (world+0x427 1 / 2) and the sentry buttons only outside, SP and MP alike
		m_hud_overwatch = make_shared<HudClickButton>(
			FRect(float2(767.0f, 45.0f), float2(767.0f, 45.0f) + s_hud_stance_size), 3);
		m_hud_overwatch->setIcon(HudIcon::overwatch);
		m_hud_overwatch->setTooltip(
			locale::helpText("overwatch", "Enter Overwatch Mode (/)").c_str());
		m_hud_overwatch->setVisible(false, false);
	}

	// 3 Posture buttons (Stand / Crouch / Prone) on RIGHT at x=799
	{
		float y = 45.0f;
		for(int n = 0; n < arraySize(s_stance_buttons); n++) {
			FRect sr(float2(799.0f, y), float2(799.0f, y) + s_hud_stance_size);
			PHudButton stance(new HudRadioButton(sr, (int)s_stance_buttons[n].stance_id, 1));
			stance->setIcon(s_stance_buttons[n].icon_id);
			stance->setTooltip(
				locale::helpText(s_stance_buttons[n].help_key, s_stance_buttons[n].tooltip).c_str());
			m_hud_stances.push_back(std::move(stance));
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
			button->setTooltip(
				locale::helpText(s_right_buttons[n].help_key, s_right_buttons[n].sp_tooltip).c_str());
			button->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
			m_hud_buttons.emplace_back(std::move(button));
			y += s_right_btn_size.y + s_right_btn_gap;
		}
	}

	m_tooltip_overlay = make_shared<HudTooltipOverlay>();

	attach(m_hud_weapon);
	attach(m_hud_weapon2);
	m_ap_zone = make_shared<HudTooltipZone>(FRect(480.0f, 35.0f, 741.0f, 43.0f));
	attach(m_ap_zone);
	attach(m_hud_char_icon);
	attach(m_btn_radar);
	attach(m_btn_log);
	for(auto &b : m_hud_buttons)
		attach(b);
	for(auto &a : m_hud_ai_stances)
		attach(a);
	attach(m_hud_overwatch);
	for(auto &s : m_hud_stances)
		attach(s);
	// Attach tooltip overlay last so tooltips always render on top of all buttons
	attach(m_tooltip_overlay);
}

HudMainPanel::~HudMainPanel() {}

bool HudMainPanel::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::button_clicked) {
		HudButton *source = dynamic_cast<HudButton *>(event.source);
		bool is_sp = m_world && m_world->mode() == World::Mode::single_player;

		if(source == m_btn_radar.get() || source == m_btn_log.get()) {
			handleEvent(HudEvent::toggle_radar);
			return true;
		}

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
		if(source == m_hud_overwatch.get()) {
			handleEvent(HudEvent::ai_stance_changed, 3); // overwatch (0x47f7c0 -> 0x49ec70)
			return true;
		}

		if(!m_pc_controller)
			return false;

		if(m_hud_char_icon.get() == source) {
			handleEvent(HudEvent::center_camera);
		}
		if(isOneOf(source, m_hud_stances) && m_pc_controller->canChangeStance()) {
			if(m_pc_controller->targetStance() == event.value)
				return true;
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
					const Actor *st_actor = m_pc_controller->actor();
					float stance_ap = st_actor ? SinglePlayerMode::stanceChangeAPCost(
													 st_actor->stance(), (Stance)event.value) :
												 2.0f;
					if(sp->combatMode() != CombatMode::real_time && !sp->spendAP(stance_ap)) {
						sp->pushToast(stdFormat("Not enough AP to change stance (%.0f AP)", stance_ap));
						return true;
					}
				}
			}
			m_pc_controller->setStance((Stance)event.value);
		}
		if(m_hud_weapon2.get() == source) {
			m_reload_mode = false;
			s_mp_aimed = false;
			handleEvent(HudEvent::swap_hands);
			return true;
		}
		if(m_hud_weapon.get() == source) {
			const Actor *actor = m_pc_controller->actor();
			if(!actor || actor->isDead())
				return true;
			{
				// A kit / stimpak / book in the active hand: "USE ON" (retail hud_fieldMedicKit)
				const auto &hinv = actor->inventory();
				int hand = hinv.activeHand();
				if(!hinv.handEmpty(hand) && hinv.handItem(hand).type() != ItemType::weapon) {
					if(event.value == 0)
						handleEvent(HudEvent::use_hand, hand);
					return true;
				}
			}
			const auto &w = actor->inventory().weapon();
			auto *sp = m_world ? dynamic_cast<SinglePlayerMode *>(m_world->gameMode()) : nullptr;
			auto modes = w.attackModes();
			bool has_single = bool(modes & AttackMode::single);
			auto alt_melee = w.proto().alternateMeleeMode();
			bool has_burst = bool(modes & AttackMode::burst) || bool(alt_melee);
			bool has_aimed = !w.isDummy() && has_single;
			bool has_reload = w.proto().max_ammo > 0;

			auto doReload = [&]() {
				m_reload_mode = false;
				if(w.proto().max_ammo <= 0)
					return;
				if(sp) {
					if(sp->isEnemyTurn()) {
						sp->pushToast("Enemy turn in progress!");
						return;
					}
					if(const auto *rpg = sp->activeSoldierRPG(); rpg && rpg->unconscious) {
						sp->pushToast("Active soldier is unconscious!");
						return;
					}
				}
				int reload_ap = 2;
				bool mag_full = false;
				if(!m_pc_controller->canReload(&reload_ap, &mag_full)) {
					if(sp)
						sp->pushToast(mag_full ? "Magazine is already full." :
												 "No spare ammunition in inventory.");
					else
						playSound(HudSound::error);
					return;
				}
				if(sp && sp->combatMode() != CombatMode::real_time &&
				   !sp->spendAP(float(reload_ap))) {
					sp->pushToast(
						sp->combatMode() == CombatMode::turn_based ?
							format("Not enough AP to reload (% AP) - Press ENTER to End Turn",
								   reload_ap) :
							format("Not enough AP to reload (% AP)", reload_ap));
					return;
				}
				m_pc_controller->reload();
				if(!sp)
					playSound(HudSound::button);
			};

			// Right-click cycles weapon modes: Single -> Aimed -> Burst -> Reload -> Single
			if(event.value == 1) {
				int cur_aim = sp ? sp->aimZone(actor) : (s_mp_aimed ? 1 : 0);
				enum CycleState { st_single, st_aimed, st_burst, st_reload };
				CycleState cur = st_single;
				if(m_reload_mode)
					cur = st_reload;
				else if(m_prefer_burst && has_burst)
					cur = st_burst;
				else if(cur_aim != 0 && has_aimed)
					cur = st_aimed;
				else
					cur = st_single;

				CycleState next = cur;
				if(cur == st_single) {
					if(has_aimed)
						next = st_aimed;
					else if(has_burst)
						next = st_burst;
					else if(has_reload)
						next = st_reload;
				} else if(cur == st_aimed) {
					if(has_burst)
						next = st_burst;
					else if(has_reload)
						next = st_reload;
					else
						next = st_single;
				} else if(cur == st_burst) {
					if(has_reload)
						next = st_reload;
					else if(has_single || alt_melee)
						next = st_single;
				} else if(cur == st_reload) {
					if(has_single)
						next = st_single;
					else if(has_burst)
						next = st_burst;
				}

				if(next == cur) {
					if(sp)
						sp->pushToast("No alternate fire mode for this weapon");
					else
						playSound(HudSound::error);
					return true;
				}

				m_reload_mode = (next == st_reload);
				m_prefer_burst = (next == st_burst);
				if(sp) {
					sp->setAimZone(next == st_aimed ? 1 : 0, actor);
					if(next == st_single)
						sp->pushToast("Fire Mode: Single");
					else if(next == st_aimed)
						sp->pushToast("Fire Mode: Aimed (Head)");
					else if(next == st_burst && alt_melee && !(modes & AttackMode::burst))
						sp->pushToast("Attack Mode: " + w.proto().findMode(*alt_melee)->name);
					else if(next == st_burst)
						sp->pushToast("Fire Mode: Burst");
					else if(next == st_reload)
						sp->pushToast("Weapon Mode: Reload (LMB to reload)");
				} else {
					s_mp_aimed = (next == st_aimed);
					playSound(HudSound::button);
				}
				return true;
			}

			// Left-click: reload only if in Reload mode or magazine is empty; otherwise toggle Burst/Single
			if(m_reload_mode || (has_reload && actor->inventory().ammo().count == 0)) {
				doReload();
				return true;
			}

			if((has_single || alt_melee) && has_burst) {
				m_prefer_burst = !m_prefer_burst;
				if(sp) {
					if(m_prefer_burst)
						sp->setAimZone(0, actor);
					if(alt_melee && !(modes & AttackMode::burst)) {
						auto mode = m_prefer_burst ? *alt_melee : *actor->validateAttackMode(none);
						const auto *wmode = w.proto().findMode(mode);
						sp->pushToast("Attack Mode: " + (wmode ? wmode->name : string("melee")));
					} else
						sp->pushToast(m_prefer_burst ? "Fire Mode: Burst" : "Fire Mode: Single");
				} else {
					if(m_prefer_burst)
						s_mp_aimed = false;
					playSound(HudSound::button);
				}
			}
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
	// With the inventory open the hand bays are its drag-and-drop slots
	bool inv = layer_id == layer_inventory;
	m_hud_weapon->setPassMouseInput(inv);
	m_hud_weapon2->setPassMouseInput(inv);
}

void HudMainPanel::applyCompactButtonStyle() {
	HudStyle btn_style = defaultStyle();
	btn_style.font_name = "liberation_16";
	for(auto &button : m_hud_buttons)
		button->setStyle(btn_style);
	if(m_btn_radar)
		m_btn_radar->setStyle(btn_style);
	if(m_btn_log)
		m_btn_log->setStyle(btn_style);
}

void HudMainPanel::setTooltipsSuppressed(bool suppressed) {
	m_tooltips_suppressed = suppressed;
	if(auto *overlay = dynamic_cast<HudTooltipOverlay *>(m_tooltip_overlay.get()))
		overlay->setSuppressed(suppressed);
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

	// Dark recessed housing behind stacked Radar / Log icon buttons (covers stray white bar on game_bar_long.zar)
	if(m_btn_radar && m_btn_radar->isVisible()) {
		FRect housing = FRect(350.0f, 41.0f, 378.0f, 93.0f) + r.min();
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(housing, FColor(0.09f, 0.10f, 0.08f, 0.96f * alpha()));
		out.addRect(housing, FColor(0.28f, 0.25f, 0.18f, 0.90f * alpha()));
		out.setMaterial({});
	}

	// Reload / aimed badge on the active hand's bay (retail marks the active hand only by its
	// label brightness, see HudWeapon)
	if(m_has_living_actor) {
		FRect pri_bay = m_hud_weapon->rect() + r.min();
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		const bool mp_aimed_badge =
			!m_reload_mode && s_mp_aimed && (!m_world || m_world->mode() != World::Mode::single_player);
		if(m_reload_mode || mp_aimed_badge) {
			FRect badge(pri_bay.x() + 4.0f, pri_bay.y() + 4.0f, pri_bay.x() + 62.0f,
						pri_bay.y() + 22.0f);
			out.addFilledRect(badge, FColor(0.05f, 0.16f, 0.05f, 0.92f * alpha()));
			out.addRect(badge, m_reload_mode ? FColor(0.32f, 0.94f, 0.38f, 0.92f * alpha()) :
											   FColor(0.95f, 0.78f, 0.25f, 0.92f * alpha()));
			const Font &sfont = res::getFont("liberation_16");
			res::drawText(sfont, out, badge,
					   {m_reload_mode ? Color(145, 250, 145, (u8)(255 * alpha())) :
										Color(255, 220, 110, (u8)(255 * alpha())),
						Color(0, 0, 0, (u8)(255 * alpha())), HAlign::center, VAlign::center},
					   m_reload_mode ? "RELOAD" : "AIMED");
		}
		out.setMaterial({});
	}

	// The 800-wide retail bar is centred in game_bar_long. Its first 8x8 lamp
	// starts at (368, 34) in the inner bar, with one pixel between lamps.
	if(m_group_icons.empty() && m_has_living_actor && m_ap_front && m_ap_back) {
		const int count = clamp(m_max_ap, 0, 29);
		for(int i = 0; i < count; i++) {
			const auto &lamp = i < m_cur_ap ? m_ap_front : m_ap_back;
			float2 pos = r.min() + float2(480 + 9 * i, 34);
			out.setMaterial({lamp, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(FRect(pos, pos + float2(lamp->size2D())), FColor(1, 1, 1, alpha()));
		}
		out.setMaterial({});
	}

	// Retail WGameBar (0x47ef33 / 0x47f420 / 0x4803a0): with no living unit selected the
	// game_bar_panel picture (389x97) covers the unit-info area at (bar_x + 261, 29)
	if((!m_has_living_actor || !m_group_icons.empty()) && m_panel_tex) {
		FRect panel = FRect(float2(373.0f, 29.0f), float2(373.0f, 29.0f) +
													   float2(m_panel_tex->size2D())) +
					  r.min();
		out.setMaterial({m_panel_tex, ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(panel, FColor(1.0f, 1.0f, 1.0f, alpha()));
		for(int i = 0; i < min(6, int(m_group_icons.size())); i++) {
			if(!m_group_icons[i])
				continue;
			float2 pos = r.min() + float2(403 + 57 * i, 47);
			out.setMaterial({m_group_icons[i], Color(110, 255, 47), SimpleBlendingMode::normal});
			out.addFilledRect(FRect(pos, pos + float2(49, 65)));
			drawPortraitScanlines(out, FRect(pos, pos + float2(49, 65)), alpha());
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
		m_hud_buttons[n]->setTooltip(is_sp ? locale::helpText(s_right_buttons[n].help_key,
															   s_right_buttons[n].sp_tooltip)
												 .c_str() :
											 s_right_buttons[n].mp_tooltip);
		m_hud_buttons[n]->setVisible(true, false);
	}
	if(m_btn_radar)
		m_btn_radar->setVisible(true, false);
	if(m_btn_log)
		m_btn_log->setVisible(true, false);

	const auto *sp = is_sp ? game::SinglePlayerMode::activeInstance() : nullptr;
	const auto *dm = is_sp || !m_world ? nullptr : dynamic_cast<const DeathMatch *>(m_world->gameMode());
	int ai_idx = 0;
	if(sp) // per-character sentry of the selected (active) soldier (catalogue §3.14)
		ai_idx = clamp((int)sp->sentryMode(sp->activePCIndex()), 0, 2);
	else if(dm && m_pc_controller) // mp29: the server's SentryAI state of the soldier
		ai_idx = dm->sentryView(m_pc_controller->pc().entityRef()).mode;
	// mp29: 0x4803a0 shows the sentry buttons outside TB / ITB, the overwatch button in it
	bool tb = sp ? (sp->combatMode() == CombatMode::turn_based || sp->combatMode() == CombatMode::itb) :
				   dm && dm->isTurnBased();
	int threshold = sp ? sp->sentryThreshold(sp->activePCIndex()) :
					dm && m_pc_controller ?
						sentryThresholdPercent(dm->sentryView(m_pc_controller->pc().entityRef()).threshold) : 33;
	FColor tint = threshold >= 95 ? FColor(0.7f, 1, 0) : threshold >= 66 ? FColor(0.74f, 0.74f, 0) :
				  threshold >= 33 ? FColor(0.83f, 0.47f, 0) : FColor(1, 0, 0);
	for(int n = 0; n < (int)m_hud_ai_stances.size(); n++) {
		m_hud_ai_stances[n]->setIconTint(n == ai_idx ? tint : FColor(1, 1, 1));
		m_hud_ai_stances[n]->setVisible(!tb, false);
		m_hud_ai_stances[n]->setEnabled(n == ai_idx);
	}
	if(m_hud_overwatch)
		m_hud_overwatch->setVisible(tb, false);

	const Character *character = m_pc_controller ? &m_pc_controller->pc().character() : nullptr;
	const Actor *actor = m_pc_controller ? m_pc_controller->actor() : nullptr;
	m_has_living_actor = actor && !actor->isDead();
	// The unit-info widgets give way to game_bar_panel (see onDraw)
	m_group_icons.clear();
	if(sp && m_selection.size() > 1) {
		for(int idx : m_selection)
			if(idx >= 0 && idx < sp->pcCount())
				if(auto *pc = sp->pcAt(idx))
					m_group_icons.push_back(pc->character().icon());
	}
	bool single = m_has_living_actor && m_group_icons.empty();
	m_hud_char_icon->setVisible(single, false);
	m_hud_weapon->setVisible(single, false);
	m_hud_weapon2->setVisible(single, false);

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
		if(actor->ref() != m_last_actor_ref || weapon.id() != m_last_weapon_id) {
			m_last_actor_ref = actor->ref();
			m_last_weapon_id = weapon.id();
			m_reload_mode = false;
			s_mp_aimed = false;
		}
		if(weapon.proto().max_ammo <= 0)
			m_reload_mode = false;

		int max_hp = actor->proto().actor->hit_points;
		int base_agi = 7;
		if(sp) {
			max_hp = sp->soldierMaxHPForEntity(actor->ref());
			if(const auto *rpg = sp->activeSoldierRPG()) {
				m_cur_ap = (int)std::floor(rpg->ap + 0.01f);
				m_max_ap = (int)std::floor(rpg->max_ap + 0.01f);
				base_agi = rpg->agi;
			} else {
				m_cur_ap = actor->isDead() ? 0 : 10;
				m_max_ap = actor->isDead() ? 0 : 10;
			}
		} else {
			// mp29: the server's AP of the soldier (its state message)
			auto view = dm ? dm->sentryView(actor->ref()) : DeathMatch::SentryView();
			if(!actor->isDead() && view.max_ap > 0) {
				m_cur_ap = max(0, view.ap);
				m_max_ap = view.max_ap;
			} else if(!actor->isDead()) {
				m_cur_ap = 10;
				m_max_ap = 10;
			} else {
				m_cur_ap = 0;
				m_max_ap = 0;
			}
		}
		int ac = base_agi;
		if(!actor->inventory().armour().isDummy())
			ac += actor->inventory().armour().proto().armor_class;
		if(actor->stance() == Stance::prone)
			ac += 4;
		m_hud_char_icon->setHP(actor->hitPoints(), max_hp);
		m_hud_char_icon->setAC(ac);
		// Retail hands: bay 1 = Hand1, bay 2 = Hand2. m_hud_weapon is the active hand (weapon
		// modes, reload, USE ON), m_hud_weapon2 the other one (a click makes it active).
		const auto &inv = actor->inventory();
		int active = inv.activeHand();
		auto setupBay = [&](HudWeapon &bay, int hand) {
			bay.setRect(hand == 0 ? s_weapon1_bay : s_weapon2_bay);
			bay.setActiveHand(hand == active);
			bay.setStackCount(inv.handEmpty(hand) ? 1 : inv.handCount(hand));
			const Item &item = inv.handItem(hand);
			// Retail WIIHand 0x4924b0: CanUseItem on the hand's item (red), Broken (dark)
			bool held = !inv.handEmpty(hand);
			bay.setUsable(!held || actor->retailCanUse(item, hand) == RetailUseReason::ok,
						  held && item.isBroken());
			if(!inv.handEmpty(hand) && item.type() != ItemType::weapon) {
				bay.setWeapon(Item::dummyWeapon());
				bay.setHandItem(item, handItemUseAP(item));
				return false;
			}
			Weapon hw = inv.handWeapon(hand);
			const auto *sp = SinglePlayerMode::activeInstance();
			if(inv.handEmpty(hand)) {
				// Retail 0x5581a0: an empty Hand1 holds the unit's punch weapon (+0xf9e), an
				// empty Hand2 its kick weapon (+0xfa6); the bay shows that weapon's first mode
				// and its AP, no picture (R6.1 r6_bays_after: empty Hand2 "STRONG KICK" "4AP")
				const WeaponProto *natural = hand == 1 && actor->kickWeapon() ?
												 actor->kickWeapon() :
												 actor->punchWeapon();
				bool kick = hand == 1 && actor->kickWeapon();
				AttackMode nmode = kick ? AttackMode::kick : AttackMode::punch;
				string label;
				if(natural && !natural->modes.empty())
					label = locale::get(("mode_" + natural->modes[0].name).c_str(), "");
				if(label.empty())
					label = kick ? locale::get("mode_kick", "Kick") : locale::get("mode_punch", "Punch");
				Weapon nweapon = natural ? Weapon(*natural) : Weapon();
				int ap = sp ? sp->weaponAPCost(actor, nmode, 0, false, &nweapon) : (kick ? 4 : 3);
				bay.setWeapon(Item::dummyWeapon());
				bay.setUnarmed(label, ap);
				bay.setAmmoCount(0);
				return true;
			}
			bay.setUnarmed({}, -1);
			bay.setWeapon(hw);
			bay.setAmmoCount(inv.handAmmo(hand).count);
			return true;
		};
		if(setupBay(*m_hud_weapon, active)) {
			if(m_prefer_burst && (weapon.attackModes() & AttackMode::burst))
				m_hud_weapon->setAttackMode(AttackMode::burst);
			else if(auto alt = weapon.proto().alternateMeleeMode(); m_prefer_burst && alt)
				m_hud_weapon->setAttackMode(*alt);
			else if(auto mode = actor->validateAttackMode(none))
				m_hud_weapon->setAttackMode(*mode);
			else if(weapon.attackModes() & AttackMode::single)
				m_hud_weapon->setAttackMode(AttackMode::single);
			else if(weapon.attackModes() & AttackMode::burst)
				m_hud_weapon->setAttackMode(AttackMode::burst);
		}

		if(setupBay(*m_hud_weapon2, 1 - active)) {
			Weapon sec_weapon = inv.handWeapon(1 - active);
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

		// Retail help_text tooltips: weapon bay (status + hand_* actions), swap bay,
		// portrait (HP / AC) and AP pips.
		{
			string tip;
			auto addLine = [&](const string &line) {
				if(line.empty())
					return;
				if(!tip.empty())
					tip += "\n";
				tip += line;
			};
			string wname = weapon.isDummy() ? string() : weapon.name();
			addLine(wname);
			if(weapon.isBroken())
				addLine(locale::helpText("hand_broken", "Broken"));
			bool uses_ammo = weapon.proto().max_ammo > 0;
			if(uses_ammo && actor->inventory().ammo().count <= 0)
				addLine(locale::helpText("hand_outammo", "Out of Ammo"));
			if(!weapon.isDummy() && (weapon.attackModes() & AttackMode::single))
				addLine(locale::helpText("hand_target", "Toggle Targetted Shot (T)"));
			if(uses_ammo)
				addLine(locale::helpText("hand_reload", "Left Click - Reload (R)"));
			if(countBits(weapon.attackModes()) > 1 || weapon.proto().alternateMeleeMode())
				addLine(locale::helpText("hand_cyclem", "Right Click - Cycle Mode (Y)"));
			m_hud_weapon->setTooltip(tip.c_str());
			m_hud_weapon2->setTooltip(locale::helpText("hand_swap", "Swap Weapons (U)").c_str());
			m_hud_char_icon->setTooltip(
				stdFormat("%s: %d/%d\n%s: %d",
						  locale::helpText("hitPoints", "Hit Points").c_str(), actor->hitPoints(),
						  max_hp, locale::helpText("armorClass", "Armor Class").c_str(), ac)
					.c_str());
			if(m_ap_zone)
				m_ap_zone->setTooltip(
					stdFormat("%s: %d/%d", locale::helpText("actionPoints", "Action Points").c_str(),
							  m_cur_ap, m_max_ap)
						.c_str());
		}
	} else {
		m_last_actor_ref = EntityRef();
		m_last_weapon_id.clear();
		m_reload_mode = false;
		s_mp_aimed = false;
		m_cur_ap = 0;
		m_max_ap = 0;
		m_hud_char_icon->setHP(0, 0);
		m_hud_char_icon->setAC(0);
		m_hud_weapon->setRect(s_weapon1_bay);
		m_hud_weapon2->setRect(s_weapon2_bay);
		m_hud_weapon->setWeapon(Item::dummyWeapon());
		m_hud_weapon->setAmmoCount(0);
		m_hud_weapon->setAttackMode(AttackMode::single);
		m_hud_weapon->setStackCount(1);
		m_hud_weapon2->setWeapon(Item::dummyWeapon());
		m_hud_weapon2->setAmmoCount(0);
		m_hud_weapon2->setStackCount(1);
		m_hud_weapon->setUsable(true, false);
		m_hud_weapon2->setUsable(true, false);
		m_hud_weapon->setTooltip("");
		m_hud_weapon2->setTooltip("");
		m_hud_char_icon->setTooltip("");
		if(m_ap_zone)
			m_ap_zone->setTooltip("");
	}
}

}
