// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/weapon.h"
#include "hud/main_panel.h"

#include "game/actor.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "gfx/drawing.h"
#include "res_manager.h"
#include "sys/locale.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/vulkan/vulkan_image.h>

namespace hud {

HudWeapon::HudWeapon(const FRect &target_rect) : HudButton(target_rect) {
	setClickSound(HudSound::none);
}

FColor HudWeapon::pictureColor() const {
	auto tint = retailHandBayTint(m_usable, m_broken);
	return FColor(min(tint.r, 1.0f), min(tint.g, 1.0f), min(tint.b, 1.0f), 1.0f);
}

void HudWeapon::onDraw(Canvas2D &out) const {
	FRect rect = this->rect();
	if(m_highlighted_time > 0.02f) {
		out.setMaterial({});
		out.addFilledRect(rect, FColor(0.22f, 0.36f, 0.22f, 0.22f * m_highlighted_time));
	}

	const Actor *actor = nullptr;
	if(const auto *panel = dynamic_cast<const HudMainPanel *>(parent()))
		actor = panel->activeActor();

	bool is_melee = m_weapon.isDummy();
	// Retail bay labels (r3_inv, hud_fieldMedicKit): (230, 200, 75) on the active hand, exactly
	// half of it on the other one
	FColor label_color = m_active_hand ? FColor(Color(230, 200, 75)) : FColor(Color(115, 100, 37));
	const auto &label_font = res::getFont(res::retailFonts() ? "bos_large" : "liberation_16");
	FRect label_area(rect.min() + float2(4.0f, 2.0f), rect.max() - float2(11.0f, 2.0f));
	auto drawStackCount = [&] {
		if(m_stack_count > 1)
			res::drawText(label_font, out, label_area,
							{(IColor)label_color, ColorId::black, HAlign::left, VAlign::top},
							format("x%", m_stack_count));
	};

	if(!m_item.isDummy()) {
		// Non-weapon hand item: picture, "USE ON" and the skill's AP cost (hud_fieldMedicKit
		// "USE ON 10AP"; lockpicks show no AP)
		FRect uv_rect;
		auto texture = m_item.guiImage(false, uv_rect);
		float2 size(texture->size2D().x * uv_rect.width(), texture->size2D().y * uv_rect.height());
		float max_w = max(16.0f, rect.width() - 8.0f);
		float max_h = max(16.0f, rect.height() - 22.0f);
		if(size.x > max_w || size.y > max_h)
			size *= min(max_w / max(1.0f, size.x), max_h / max(1.0f, size.y));
		float2 pos = (float2)(int2)(rect.center() - size / 2);
		// weapon.txt item modes: books "Read", traps "Activate", the detonator "Trigger",
		// everything else "Use On"
		string use_label = locale::get("mode_useOn", "Use On");
		if(m_item.type() == ItemType::other) {
			auto &proto = static_cast<const OtherItemProto &>(m_item.proto());
			if(!proto.book_skill.empty())
				use_label = locale::get("mode_read", "Read");
			else if(proto.category == "detonator")
				use_label = locale::get("mode_trigger", "Trigger");
			else if(proto.trap)
				use_label = locale::get("mode_activate", "Activate");
		}
		if(res::retailFonts())
			use_label = toUpper(use_label);
		// The item picture is drawn over the bay's texts (r3_inv, r6_bays_q2: the stimpak over
		// "USE ON"). Kits show their AP in either bay, at the bay's intensity (R6.1: an inactive
		// First Aid kit "USE ON" "10AP"); stimpaks never show AP (m_use_ap -1).
		res::drawText(label_font, out, label_area,
						{(IColor)label_color, ColorId::black, HAlign::right, VAlign::top},
						use_label);
		if(m_use_ap >= 0)
			res::drawText(label_font, out, label_area,
							{(IColor)label_color, ColorId::black, HAlign::left, VAlign::bottom},
							format("%AP", m_use_ap));
		drawStackCount();
		out.setMaterial({texture, (IColor)pictureColor(), SimpleBlendingMode::normal});
		out.addFilledRect(FRect(pos, pos + size), uv_rect);
		out.setMaterial({});
		return;
	}

	if(!m_weapon.isDummy()) {
		FRect uv_rect;
		auto texture = m_weapon.guiImage(false, uv_rect);
		float2 size(texture->size2D().x * uv_rect.width(), texture->size2D().y * uv_rect.height());
		float max_w = max(16.0f, rect.width() - 8.0f);
		float max_h = max(16.0f, rect.height() - 22.0f);
		if(size.x > max_w || size.y > max_h) {
			float scale = min(max_w / max(1.0f, size.x), max_h / max(1.0f, size.y));
			size *= scale;
		}

		float2 pos = (float2)(int2)(rect.center() - size / 2);
		// The inactive bay draws its texts first and the weapon over them (r6_bays_fs_crop:
		// the knife over "3AP")
		auto drawPicture = [&] {
			out.setMaterial({texture, (IColor)pictureColor(), SimpleBlendingMode::normal});
			out.addFilledRect(FRect(pos, pos + size), uv_rect);
		};
		if(m_active_hand)
			drawPicture();

		// Render current attack mode (+ aimed zone if active) and AP cost
		AttackMode active_mode = AttackMode::single;
		if(m_attack_mode) {
			active_mode = *m_attack_mode;
		} else {
			auto modes = m_weapon.attackModes();
			if(modes & AttackMode::single)
				active_mode = AttackMode::single;
			else if(modes & AttackMode::burst)
				active_mode = AttackMode::burst;
			else if(modes & AttackMode::throwing)
				active_mode = AttackMode::throwing;
			else if(modes & AttackMode::slash)
				active_mode = AttackMode::slash;
			else if(modes & AttackMode::thrust)
				active_mode = AttackMode::thrust;
			else if(modes & AttackMode::swing)
				active_mode = AttackMode::swing;
			else if(modes & AttackMode::punch)
				active_mode = AttackMode::punch;
			else if(modes & AttackMode::kick)
				active_mode = AttackMode::kick;
		}

		// Retail bay (12_mission1_live "THRUST", r3_inv "BURST"): the weapon.txt mode name in
		// capitals
		string mode_label = locale::get("mode_single", "Single");
		switch(active_mode) {
		case AttackMode::single:
			break;
		case AttackMode::burst:
			mode_label = locale::get("mode_burst", "Burst");
			break;
		case AttackMode::throwing:
			mode_label = locale::get("mode_throw", "Throw");
			break;
		case AttackMode::thrust:
			mode_label = locale::get("mode_thrust", "Thrust");
			is_melee = true;
			break;
		case AttackMode::slash:
		case AttackMode::swing:
			mode_label = locale::get("mode_swing", "Swing");
			is_melee = true;
			break;
		case AttackMode::punch:
			mode_label = locale::get("mode_punch", "Punch");
			is_melee = true;
			break;
		case AttackMode::kick:
			mode_label = locale::get("mode_kick", "Kick");
			is_melee = true;
			break;
		}
		if(res::retailFonts())
			mode_label = toUpper(mode_label);

		int aim_zone = 0;
		const auto *sp = game::SinglePlayerMode::activeInstance();
		if(sp && m_active_hand)
			aim_zone = sp->aimZone(actor);
		static const char *s_aim_names[6] = {"", "Head", "Eyes", "Arms", "Legs", "Groin"};
		int clamped_aim = clamp(aim_zone, 0, 5);
		string mode_text = clamped_aim != 0 ?
							   format("% (%)", mode_label, s_aim_names[clamped_aim]) :
							   string(mode_label);

		int ap_cost = (clamped_aim != 0 || active_mode == AttackMode::burst) ? 5 : 4;
		if(active_mode != AttackMode::single && active_mode != AttackMode::burst)
			ap_cost = clamped_aim != 0 ? 4 : 3;

		if(sp)
			ap_cost = m_active_hand ?
						  sp->weaponAPCost(actor, active_mode, clamped_aim) :
						  sp->weaponAPCost(actor, active_mode, 0, false, &m_weapon);

		FRect label_rect(rect.min() + float2(4.0f, 2.0f), rect.max() - float2(11.0f, 2.0f));
		// Retail draws the mode and AP cost in fnt_large
		const auto &sfont = res::getFont(res::retailFonts() ? "bos_large" : "liberation_16");
		FontStyle mode_style{(IColor)label_color, ColorId::black, HAlign::right, VAlign::top};
		res::drawText(sfont, out, label_rect, mode_style, mode_text);

		// The inactive bay shows its own weapon's AP too, at half intensity (retail R6.1:
		// Farsight's Hand2 knife "SWING" "3AP")
		FontStyle ap_style{(IColor)label_color, ColorId::black, HAlign::left, VAlign::bottom};
		res::drawText(sfont, out, label_rect, ap_style, format("%AP", ap_cost));
		drawStackCount();
		if(!m_active_hand) {
			drawPicture();
			out.setMaterial({});
		}

		if(m_weapon.proto().max_ammo > 0) {
			// Retail vertical ammo bar inside a recessed dark channel along the right edge
			FRect bar_bg(rect.ex() - 8.0f, rect.y() + 5.0f, rect.ex() - 2.0f, rect.ey() - 5.0f);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			if(m_ammo_count <= 0) {
				out.addFilledRect(bar_bg, FColor(0.08f, 0.03f, 0.03f, 0.92f));
				out.addRect(bar_bg, FColor(0.92f, 0.22f, 0.18f, 0.95f));
				out.setMaterial({});
				FontStyle empty_style{(IColor)FColor(0.98f, 0.26f, 0.22f, 1.0f), ColorId::black,
									  HAlign::right, VAlign::bottom};
				res::drawText(sfont, out, label_rect, empty_style, "EMPTY");
			} else {
				float frac =
					clamp(float(m_ammo_count) / float(m_weapon.proto().max_ammo), 0.0f, 1.0f);
				out.addFilledRect(bar_bg, FColor(0.04f, 0.07f, 0.04f, 0.92f));
				float inner_h = max(0.0f, bar_bg.height() - 2.0f);
				float fill_h = inner_h * frac;
				if(fill_h > 0.5f) {
					FColor bar_col = frac > 0.25f ? FColor(0.22f, 0.88f, 0.28f, 0.95f) :
													FColor(0.92f, 0.28f, 0.20f, 0.95f);
					out.addFilledRect(FRect(bar_bg.x() + 1.0f, bar_bg.ey() - 1.0f - fill_h,
											bar_bg.ex() - 1.0f, bar_bg.ey() - 1.0f),
									  bar_col);
				}
				out.addRect(bar_bg, FColor(0.32f, 0.36f, 0.28f, 0.90f));
				out.setMaterial({});
			}
		}
	} else {
		const auto &sfont = res::getFont(res::retailFonts() ? "bos_large" : "liberation_16");
		FRect label_rect(rect.min() + float2(6.0f, 4.0f), rect.max() - float2(6.0f, 4.0f));
		// Empty hand: the natural weapon (Hand1 punch, Hand2 kick) and its AP in either bay
		// (R6.1 r6_bays_after: "STRONG KICK" "4AP")
		string label = m_unarmed_label.empty() ? string(locale::get("mode_punch", "Punch")) :
												 m_unarmed_label;
		res::drawText(sfont, out, label_rect,
				   {(IColor)label_color, ColorId::black, HAlign::left, VAlign::top},
				   toUpper(label));
		res::drawText(sfont, out, label_rect,
				   {(IColor)label_color, ColorId::black, HAlign::left, VAlign::bottom},
				   format("%AP", m_unarmed_ap >= 0 ? m_unarmed_ap : 3));
	}

	if(actor && !actor->isDead() && actor->stance() == Stance::prone && is_melee) {
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(rect.inset(float2(1.0f, 1.0f)),
						  FColor(0.75f, 0.08f, 0.06f, 0.36f * alpha()));
		out.addRect(rect, FColor(0.92f, 0.22f, 0.18f, 0.80f * alpha()));
		out.setMaterial({});
	}
}

bool HudWeapon::onInput(const InputEvent &event) {
	if(m_pass_mouse_input && event.isMouseEvent() && !event.isMouseOverEvent())
		return false;
	if(isVisible() && !isGreyed() && event.mouseButtonDown(InputButton::right) &&
	   rect().contains((float2)event.mousePos())) {
		playSound(m_click_sound);
		handleEvent(this, HudEvent::button_clicked, 1);
		return true;
	}
	return HudButton::onInput(event);
}

}
