// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/weapon.h"
#include "hud/main_panel.h"

#include "game/actor.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "gfx/drawing.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/vulkan/vulkan_image.h>

namespace hud {

HudWeapon::HudWeapon(const FRect &target_rect) : HudButton(target_rect) {
	setClickSound(HudSound::none);
}

void HudWeapon::onDraw(Canvas2D &out) const {
	FRect rect = this->rect();
	if(m_highlighted_time > 0.02f) {
		out.setMaterial({});
		out.addFilledRect(rect, FColor(0.22f, 0.36f, 0.22f, 0.22f * m_highlighted_time));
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
		out.setMaterial({texture, ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(FRect(pos, pos + size), uv_rect);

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

		const char *mode_label = "Single";
		switch(active_mode) {
		case AttackMode::single:
			mode_label = "Single";
			break;
		case AttackMode::burst:
			mode_label = "Burst";
			break;
		case AttackMode::throwing:
			mode_label = "Throw";
			break;
		case AttackMode::thrust:
		case AttackMode::slash:
		case AttackMode::swing:
		case AttackMode::punch:
		case AttackMode::kick:
			mode_label = "Melee";
			break;
		}

		const Actor *actor = nullptr;
		if(const auto *panel = dynamic_cast<const HudMainPanel *>(parent()))
			actor = panel->activeActor();

		int aim_zone = 0;
		const auto *sp = game::SinglePlayerMode::activeInstance();
		if(sp)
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
			ap_cost = sp->weaponAPCost(actor, active_mode, clamped_aim);

		FRect label_rect(rect.min() + float2(4.0f, 2.0f), rect.max() - float2(4.0f, 2.0f));
		FontStyle mode_style{m_style.enabled_color, ColorId::black, HAlign::left, VAlign::bottom};
		m_font->draw(out, label_rect, mode_style, mode_text);

		FontStyle ap_style{(IColor)FColor(1.0f, 0.88f, 0.42f, 1.0f), ColorId::black, HAlign::right,
						   VAlign::bottom};
		m_font->draw(out, label_rect, ap_style, format("% AP", ap_cost));

		if(m_weapon.proto().max_ammo) {
			//TODO: alpha for shadow color
			FontStyle style{m_style.enabled_color, ColorId::black, HAlign::right, VAlign::top};
			m_font->draw(out, label_rect, style, format("%/%", m_ammo_count, m_weapon.proto().max_ammo));
		}
	}
}

bool HudWeapon::onInput(const InputEvent &event) {
	if(isVisible() && !isGreyed() && event.mouseButtonDown(InputButton::right) &&
	   rect().contains((float2)event.mousePos())) {
		playSound(m_click_sound);
		handleEvent(this, HudEvent::button_clicked, 1);
		return true;
	}
	return HudButton::onInput(event);
}

}
