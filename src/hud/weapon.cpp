// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/weapon.h"
#include "hud/main_panel.h"

#include "game/actor.h"
#include "game/single_player_mode.h"
#include "game/sprite.h"
#include "game/world.h"
#include "gfx/drawing.h"
#include "res_manager.h"
#include "sys/locale.h"

#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/vulkan/vulkan_image.h>

namespace hud {

HudWeapon::HudWeapon(const FRect &target_rect) : HudButton(target_rect) {
	setClickSound(HudSound::none);
}

FColor HudWeapon::pictureColor() const {
	auto tint = retailHandBayTint(m_usable, m_broken);
	float gain = m_active_hand ? 1.0f : 0.5f;
	return FColor(min(tint.r, 1.0f) * gain, min(tint.g, 1.0f) * gain, min(tint.b, 1.0f) * gain, 1.0f);
}

void HudWeapon::onDraw(Canvas2D &out) const {
	FRect rect = this->rect();
	if(m_highlighted_time > 0.02f) {
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(rect, FColor(0.22f, 0.36f, 0.22f, 0.22f * m_highlighted_time));
	}

	const Actor *actor = nullptr;
	if(const auto *panel = dynamic_cast<const HudMainPanel *>(parent()))
		actor = panel->activeActor();
	const auto *sp = game::SinglePlayerMode::activeInstance();
	int aim_zone = sp && m_active_hand ? clamp(sp->aimZone(actor), 0, 5) : 0;
	bool left_hand = !actor || (actor->inventory().activeHand() == 0) == m_active_hand;
	bool can_call_shot = m_unarmed_can_call_shot;

	bool is_melee = m_weapon.isDummy();
	// Retail bay labels (r3_inv, hud_fieldMedicKit): (230, 200, 75) on the active hand, exactly
	// half of it on the other one
	FColor label_color = m_active_hand ? FColor(Color(230, 200, 75)) : FColor(Color(115, 100, 37));
	const auto &label_font = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
	FRect label_area(rect.min() + float2(7, 5), rect.max() - float2(16, 2));
	auto drawStackCount = [&] {
		if(m_stack_count > 1)
			res::drawText(label_font, out, label_area,
							{(IColor)label_color, ColorId::transparent, HAlign::left, VAlign::top},
							format("x%", m_stack_count));
	};

	auto drawPicture = [&](const Item &item) {
		const auto &proto = item.proto();
		const auto &sprite = Sprite::get(proto.sprite->index());
		int sequence = proto.seq_ids[1]; // guibig
		FRect uv;
		auto texture = sprite.getFrame(sequence, 0, 0, uv, false);
		IRect frame = sprite.authoredFrameRect(sequence, 0, 0);
		float2 size(frame.size());
		float center_y = std::floor((rect.height() - size.y) * 0.5f) - 1.0f;
		float2 pos = rect.min() + float2(frame.x(), frame.y() + center_y);
		if(!rect.contains(FRect(pos, pos + size))) {
			// Keep unusually large or offset artwork inside the hand bay.
			float2 available(max(16.0f, rect.width() - 12), max(16.0f, rect.height() - 22));
			size *= min(1.0f, min(available.x / max(1.0f, size.x), available.y / max(1.0f, size.y)));
			pos = (float2)(int2)(rect.center() - float2(6, 0) - size * 0.5f);
		}
		out.setMaterial({texture, (IColor)pictureColor(), SimpleBlendingMode::normal});
		out.addFilledRect(FRect(pos, pos + size), uv);
		out.setMaterial({});
	};

	if(!m_item.isDummy()) {
		// Non-weapon hand item: picture, "USE ON" and the skill's AP cost (hud_fieldMedicKit
		// "USE ON 10AP"; lockpicks show no AP)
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
						{(IColor)label_color, ColorId::transparent, HAlign::right, VAlign::top},
						use_label);
		if(m_use_ap >= 0)
			res::drawText(label_font, out, label_area,
							{(IColor)label_color, ColorId::transparent, HAlign::left, VAlign::bottom},
							format("%AP", m_use_ap));
		drawStackCount();
		drawPicture(m_item);
		return;
	}

	if(!m_weapon.isDummy()) {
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

		can_call_shot = m_weapon.proto().canCallShot(active_mode);
		static const char *s_aim_names[6] = {"", "Head", "Eyes", "Arms", "Legs", "Groin"};
		string mode_text = aim_zone != 0 ?
							   format("% (%)", mode_label, s_aim_names[aim_zone]) :
							   string(mode_label);

		int ap_cost = (aim_zone != 0 || active_mode == AttackMode::burst) ? 5 : 4;
		if(active_mode != AttackMode::single && active_mode != AttackMode::burst)
			ap_cost = aim_zone != 0 ? 4 : 3;

		if(sp)
			ap_cost = m_active_hand ?
						  sp->weaponAPCost(actor, active_mode, aim_zone) :
						  sp->weaponAPCost(actor, active_mode, 0, false, &m_weapon);

		FRect label_rect = label_area;
		// Retail draws the mode and AP cost in fnt_medium
		const auto &sfont = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
		FontStyle mode_style{(IColor)label_color, ColorId::transparent, HAlign::right, VAlign::top};
		res::drawText(sfont, out, label_rect, mode_style, mode_text);

		// The inactive bay shows its own weapon's AP too, at half intensity (retail R6.1:
		// Farsight's Hand2 knife "SWING" "3AP")
		FontStyle ap_style{(IColor)label_color, ColorId::transparent, HAlign::left, VAlign::bottom};
		res::drawText(sfont, out, label_rect, ap_style, format("%AP", ap_cost));
		drawStackCount();
		// Retail item art can overlap the mode or AP text in either bay.
		drawPicture(m_weapon);

		if(m_weapon.proto().max_ammo > 0) {
			// The retail cartridge scale has nineteen two-pixel marks in a 9x42 channel.
			float2 pos = rect.min() + float2(129, 5);
			if(auto channel = res::getGuiTexture(left_hand ? "btn/lhand_upa" : "btn/rhand_upa")) {
				out.setMaterial({channel, ColorId::white, SimpleBlendingMode::normal});
				out.addFilledRect(FRect(pos, pos + float2(9, 42)));
			}
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			int count = clamp((19 * m_ammo_count + m_weapon.proto().max_ammo - 1) /
								  m_weapon.proto().max_ammo, 0, 19);
			for(int i = 0; i < count; ++i) {
				float2 start = pos + float2(5, 39 - 2 * i);
				out.addFilledRect(FRect(start, start + float2(2, 1)), FColor(Color(60, 248, 0)));
			}
			out.setMaterial({});
			if(!count)
				res::drawText(sfont, out, label_rect,
							  {Color(250, 66, 25), ColorId::black, HAlign::right, VAlign::bottom}, "EMPTY");
		}
	} else {
		const auto &sfont = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
		FRect label_rect = label_area;
		// Empty hand: the natural weapon (Hand1 punch, Hand2 kick) and its AP in either bay
		// (R6.1 r6_bays_after: "STRONG KICK" "4AP")
		string label = m_unarmed_label.empty() ? string(locale::get("mode_punch", "Punch")) :
												 m_unarmed_label;
		res::drawText(sfont, out, label_rect,
				   {(IColor)label_color, ColorId::transparent, HAlign::right, VAlign::top},
				   toUpper(label));
		res::drawText(sfont, out, label_rect,
				   {(IColor)label_color, ColorId::transparent, HAlign::left, VAlign::bottom},
				   format("%AP", m_unarmed_ap >= 0 ? m_unarmed_ap : 3));
	}

	if(m_active_hand && can_call_shot) {
		auto name = left_hand ? (aim_zone ? "btn/lhand_upt1" : "btn/lhand_upt0") :
								(aim_zone ? "btn/rhand_upt1" : "btn/rhand_upt0");
		if(auto target = res::getGuiTexture(name)) {
			float2 pos = rect.min() + float2(117, 47);
			out.setMaterial({target, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(FRect(pos, pos + float2(target->size2D())));
			out.setMaterial({});
		}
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
