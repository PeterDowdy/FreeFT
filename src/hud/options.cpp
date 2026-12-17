// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/options.h"
#include "audio/device.h"
#include "hud/button.h"
#include "sys/config.h"
#include "sys/locale.h"
#include <cctype>
#include <cmath>

namespace hud {

namespace {

	const float2 s_button_size(260, 24);
	const float s_step_btn_width = 36.0f;
	const float s_row_gap = 4.0f;
	const float s_vgap = 5.0f;

	struct TacticalActionDef {
		const char *action;
		const char *display_name;
		int default_key;
	};

	const TacticalActionDef s_tactical_actions[] = {
		{"steal", "Steal", 'k'},
		{"formation", "Formation", 'h'},
		{"stance", "Stance", 't'},
		{"reload", "Reload", 'r'},
		{"stimpak", "Stimpak", 'u'},
		{"aim", "Aim Zone", 'y'},
		{"sneak", "Sneak", 'x'},
		{"overwatch", "Overwatch", 'w'},
		{"grenade", "Grenade", 'g'},
		{"combat_mode", "Combat Mode", InputKey::f2},
		{"swap_weapon", "Swap Weapon", InputKey::f5},
	};
	constexpr int s_tactical_action_count =
		(int)(sizeof(s_tactical_actions) / sizeof(s_tactical_actions[0]));

	uint32_t s_keybind_revision = 0;

	string formatKeyName(int key) {
		if(key >= 'a' && key <= 'z')
			return string(1, (char)std::toupper((unsigned char)key));
		if(key >= 'A' && key <= 'Z')
			return string(1, (char)key);
		if(key >= '0' && key <= '9')
			return string(1, (char)key);
		if(key >= InputKey::f1 && key <= InputKey::f12)
			return stdFormat("F%d", (key - InputKey::f1) + 1);
		if(key == InputKey::space)
			return "SPACE";
		if(key == InputKey::tab)
			return "TAB";
		if(key == InputKey::enter)
			return "ENTER";
		if(key > 32 && key < 127)
			return string(1, (char)key);
		return stdFormat("#%d", key);
	}

}

uint32_t HudOptions::keybindRevision() { return s_keybind_revision; }

HudOptions::HudOptions(const FRect &target_rect) : HudLayer(target_rect) {
	setTitle(locale::get("genericGui_options", "OPTIONS"));
	setBackTexture("back/Menu");

	const float left_x = (rect().width() - s_button_size.x) * 0.5f;
	const float label_w = s_button_size.x - 2.0f * (s_step_btn_width + s_row_gap);
	float2 pos(left_x, s_vgap + topOffset());

	auto makeVolumeRow = [&](PHudButton &dec, PHudButton &label, PHudButton &inc) {
		dec = make_shared<HudClickButton>(FRect(float2(s_step_btn_width, s_button_size.y)) + pos);
		dec->setLabel("-");
		label = make_shared<HudButton>(FRect(float2(label_w, s_button_size.y)) + pos +
									   float2(s_step_btn_width + s_row_gap, 0.0f));
		inc = make_shared<HudClickButton>(
			FRect(float2(s_step_btn_width, s_button_size.y)) + pos +
			float2(s_step_btn_width + s_row_gap + label_w + s_row_gap, 0.0f));
		inc->setLabel("+");
		attach(dec);
		attach(label);
		attach(inc);
		pos += float2(0.0f, s_button_size.y + s_vgap);
	};

	makeVolumeRow(m_sfx_dec, m_sfx_label, m_sfx_inc);
	makeVolumeRow(m_music_dec, m_music_label, m_music_inc);
	makeVolumeRow(m_voice_dec, m_voice_label, m_voice_inc);
	makeVolumeRow(m_ambient_dec, m_ambient_label, m_ambient_inc);

	// Keybind selector row: [<] [Action: Key] [>]
	m_kb_prev = make_shared<HudClickButton>(FRect(float2(s_step_btn_width, s_button_size.y)) + pos);
	m_kb_prev->setLabel("<");
	m_kb_label = make_shared<HudClickButton>(FRect(float2(label_w, s_button_size.y)) + pos +
											 float2(s_step_btn_width + s_row_gap, 0.0f));
	m_kb_next = make_shared<HudClickButton>(
		FRect(float2(s_step_btn_width, s_button_size.y)) + pos +
		float2(s_step_btn_width + s_row_gap + label_w + s_row_gap, 0.0f));
	m_kb_next->setLabel(">");
	attach(m_kb_prev);
	attach(m_kb_label);
	attach(m_kb_next);
	pos += float2(0.0f, s_button_size.y + s_vgap);

	// Keybind action row: [Rebind Key] [Reset Keybinds]
	const float half_w = (s_button_size.x - s_row_gap) * 0.5f;
	m_kb_rebind = make_shared<HudClickButton>(FRect(float2(half_w, s_button_size.y)) + pos);
	m_kb_rebind->setLabel("Rebind Key");
	m_kb_reset = make_shared<HudClickButton>(FRect(float2(half_w, s_button_size.y)) + pos +
											 float2(half_w + s_row_gap, 0.0f));
	m_kb_reset->setLabel("Reset Keybinds");
	attach(m_kb_rebind);
	attach(m_kb_reset);
	pos += float2(0.0f, s_button_size.y + s_vgap);

	m_exit_to_menu = make_shared<HudClickButton>(FRect(float2(half_w, s_button_size.y)) + pos);
	m_exit_to_menu->setLabel(stdFormat("%s to menu", locale::get("genericGui_exit", "EXIT")));
	m_exit_to_system = make_shared<HudClickButton>(FRect(float2(half_w, s_button_size.y)) + pos +
												   float2(half_w + s_row_gap, 0.0f));
	m_exit_to_system->setLabel(stdFormat("%s to system", locale::get("genericGui_exit", "EXIT")));

	attach(m_exit_to_menu);
	attach(m_exit_to_system);

	refreshVolumeLabels();
	refreshKeybindLabel();
}

void HudOptions::refreshVolumeLabels() {
	int sfx_pct = (int)std::lround(audio::sfxVolume() * 100.0f);
	int music_pct = (int)std::lround(audio::musicVolume() * 100.0f);
	int voice_pct = (int)std::lround(audio::voiceVolume() * 100.0f);
	int ambient_pct = (int)std::lround(audio::ambientVolume() * 100.0f);
	if(m_sfx_label)
		m_sfx_label->setLabel(format("SFX: %%", sfx_pct, "%"));
	if(m_music_label)
		m_music_label->setLabel(format("Music: %%", music_pct, "%"));
	if(m_voice_label)
		m_voice_label->setLabel(format("Voice: %%", voice_pct, "%"));
	if(m_ambient_label)
		m_ambient_label->setLabel(format("Ambient: %%", ambient_pct, "%"));
}

void HudOptions::refreshKeybindLabel() {
	int idx = clamp(m_selected_action, 0, s_tactical_action_count - 1);
	const auto &def = s_tactical_actions[idx];
	Config cfg("game");
	int cur_key = cfg.keyForAction(def.action, def.default_key);
	if(m_kb_label) {
		if(m_awaiting_keybind)
			m_kb_label->setLabel(stdFormat("%s: [Press Key]", def.display_name));
		else
			m_kb_label->setLabel(
				stdFormat("%s: [%s]", def.display_name, formatKeyName(cur_key).c_str()));
	}
	if(m_kb_rebind)
		m_kb_rebind->setLabel(m_awaiting_keybind ?
								  stdFormat("%s [ESC]", locale::get("genericGui_cancel", "CANCEL")) :
								  "Rebind Key");
}

bool HudOptions::onInput(const InputEvent &event) {
	if(m_awaiting_keybind && isVisible() && event.type() == InputEventType::key_down) {
		int key = event.key();
		if(key == InputKey::esc) {
			m_awaiting_keybind = false;
			refreshKeybindLabel();
			return true;
		}
		if(key == InputKey::lshift || key == InputKey::rshift || key == InputKey::lctrl ||
		   key == InputKey::rctrl || key == InputKey::lalt || key == InputKey::ralt) {
			playSound(HudSound::error);
			return true;
		}
		if(key >= 'A' && key <= 'Z')
			key = key - 'A' + 'a';
		if(key > 0) {
			int idx = clamp(m_selected_action, 0, s_tactical_action_count - 1);
			const auto &target_def = s_tactical_actions[idx];
			Config cfg("game");
			int prev_key = cfg.keyForAction(target_def.action, target_def.default_key);
			for(int i = 0; i < s_tactical_action_count; i++) {
				if(i == idx)
					continue;
				const auto &other = s_tactical_actions[i];
				if(cfg.keyForAction(other.action, other.default_key) == key)
					cfg.keybinds[other.action] = prev_key;
			}
			cfg.keybinds[target_def.action] = key;
			cfg.save();
			s_keybind_revision++;
			m_awaiting_keybind = false;
			refreshKeybindLabel();
			playSound(HudSound::button);
			return true;
		}
	}
	return false;
}

bool HudOptions::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::button_clicked) {
		auto saveAudioConfig = [&]() {
			Config cfg("game");
			cfg.sfx_volume = audio::sfxVolume();
			cfg.music_volume = audio::musicVolume();
			cfg.voice_volume = audio::voiceVolume();
			cfg.ambient_volume = audio::ambientVolume();
			cfg.save();
			refreshVolumeLabels();
		};
		if(event.source == m_sfx_dec || event.source == m_sfx_inc) {
			float delta = (event.source == m_sfx_inc) ? 0.1f : -0.1f;
			audio::setSfxVolume(audio::sfxVolume() + delta);
			saveAudioConfig();
			return true;
		} else if(event.source == m_music_dec || event.source == m_music_inc) {
			float delta = (event.source == m_music_inc) ? 0.1f : -0.1f;
			audio::setMusicVolume(audio::musicVolume() + delta);
			saveAudioConfig();
			return true;
		} else if(event.source == m_voice_dec || event.source == m_voice_inc) {
			float delta = (event.source == m_voice_inc) ? 0.1f : -0.1f;
			audio::setVoiceVolume(audio::voiceVolume() + delta);
			saveAudioConfig();
			return true;
		} else if(event.source == m_ambient_dec || event.source == m_ambient_inc) {
			float delta = (event.source == m_ambient_inc) ? 0.1f : -0.1f;
			audio::setAmbientVolume(audio::ambientVolume() + delta);
			saveAudioConfig();
			return true;
		} else if(event.source == m_kb_prev) {
			m_awaiting_keybind = false;
			m_selected_action =
				(m_selected_action + s_tactical_action_count - 1) % s_tactical_action_count;
			refreshKeybindLabel();
			return true;
		} else if(event.source == m_kb_next) {
			m_awaiting_keybind = false;
			m_selected_action = (m_selected_action + 1) % s_tactical_action_count;
			refreshKeybindLabel();
			return true;
		} else if(event.source == m_kb_label || event.source == m_kb_rebind) {
			m_awaiting_keybind = !m_awaiting_keybind;
			refreshKeybindLabel();
			return true;
		} else if(event.source == m_kb_reset) {
			m_awaiting_keybind = false;
			Config cfg("game");
			cfg.keybinds.clear();
			cfg.save();
			s_keybind_revision++;
			refreshKeybindLabel();
			return true;
		} else if(event.source == m_exit_to_menu)
			handleEvent(HudEvent::exit, 0);
		else if(event.source == m_exit_to_system)
			handleEvent(HudEvent::exit, 1);
	}
	return false;
}

}
