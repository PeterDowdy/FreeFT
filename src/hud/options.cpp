// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/options.h"
#include "audio/device.h"
#include "hud/button.h"
#include "res_manager.h"
#include "sys/config.h"
#include "sys/locale.h"
#include <cctype>
#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

namespace {

	const float2 s_menu_bar_size(240.0f, 40.0f);
	const float s_menu_bar_gap = 10.0f;

	const float2 s_button_size(276.0f, 26.0f);
	const float s_step_btn_width = 36.0f;
	const float s_row_gap = 4.0f;
	const float s_vgap = 6.0f;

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

HudOptions::HudOptions(const FRect &target_rect) : HudLayer(target_rect), m_menu_rect(target_rect) {
	float2 center = m_menu_rect.center();
	const float2 opt_sz(640.0f, 386.0f); // Exact 800x483 aspect ratio of back/options_*.zar
	float ox = max(16.0f, floor(center.x - opt_sz.x * 0.5f));
	float oy = max(16.0f, floor(center.y - opt_sz.y * 0.5f));
	m_options_rect = FRect(float2(ox, oy), float2(ox + opt_sz.x, oy + opt_sz.y));

	setTitle("");
	setBackTexture("back/Menu");

	// Retail 6-bar centered pause menu inside native 316x416 back/Menu.zar
	const float bar_x = (rect().width() - s_menu_bar_size.x) * 0.5f;
	float bar_y = 78.0f;
	auto makeMenuBar = [&](const char *label, int bar_idx) -> PHudButton {
		auto btn = make_shared<HudClickButton>(
			FRect(float2(bar_x, bar_y), float2(bar_x + s_menu_bar_size.x, bar_y + s_menu_bar_size.y)));
		btn->setLabel(label);
		char back_tex[32];
		snprintf(back_tex, sizeof(back_tex), "btn/big/%d", (bar_idx % 10) + 1);
		btn->setRetailTextures(back_tex, "btn/big/Up", "btn/big/Dn", true);
		attach(btn);
		bar_y += s_menu_bar_size.y + s_menu_bar_gap;
		return btn;
	};

	m_btn_quick_keys = makeMenuBar("QUICK KEYS", 1);
	m_btn_save_game = makeMenuBar("SAVE GAME", 2);
	m_btn_load_game = makeMenuBar("LOAD GAME", 3);
	m_btn_options = makeMenuBar(locale::get("genericGui_options", "OPTIONS"), 4);
	m_btn_exit_main = makeMenuBar("EXIT TO MAIN", 5);
	m_btn_done = makeMenuBar(locale::get("genericGui_done", "DONE"), 6);

	// Retail 3-tab In-Game Options (Game / Display / Sound) inside 640x386 back/options_*
	const float opt_w = m_options_rect.width();
	const float opt_h = m_options_rect.height();
	const float tab_w = 112.0f;
	m_tab_game = make_shared<HudClickButton>(FRect(14.0f, 8.0f, 14.0f + tab_w, 34.0f));
	m_tab_game->setLabel("Game");
	m_tab_game->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	m_tab_display =
		make_shared<HudClickButton>(FRect(14.0f + tab_w + 4.0f, 8.0f, 14.0f + tab_w * 2.0f + 4.0f, 34.0f));
	m_tab_display->setLabel("Display");
	m_tab_display->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	m_tab_sound = make_shared<HudClickButton>(
		FRect(14.0f + (tab_w + 4.0f) * 2.0f, 8.0f, 14.0f + tab_w * 3.0f + 8.0f, 34.0f));
	m_tab_sound->setLabel("Sound");
	m_tab_sound->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	attach(m_tab_game);
	attach(m_tab_display);
	attach(m_tab_sound);

	// Fit inside top two brown riveted plates of back/options_game.zar
	m_btn_difficulty = make_shared<HudClickButton>(FRect(64.0f, 78.0f, 286.0f, 120.0f));
	m_btn_difficulty->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	m_btn_tough_guy = make_shared<HudClickButton>(FRect(326.0f, 78.0f, 548.0f, 120.0f));
	m_btn_tough_guy->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	attach(m_btn_difficulty);
	attach(m_btn_tough_guy);

	// Retail footer: DEFAULT | DONE | CANCEL
	m_btn_opt_default = make_shared<HudClickButton>(FRect(18.0f, opt_h - 38.0f, 134.0f, opt_h - 10.0f));
	m_btn_opt_default->setLabel("DEFAULT");
	m_btn_opt_default->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	m_btn_opt_done =
		make_shared<HudClickButton>(FRect(opt_w - 252.0f, opt_h - 38.0f, opt_w - 136.0f, opt_h - 10.0f));
	m_btn_opt_done->setLabel("DONE");
	m_btn_opt_done->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	m_btn_opt_cancel =
		make_shared<HudClickButton>(FRect(opt_w - 130.0f, opt_h - 38.0f, opt_w - 18.0f, opt_h - 10.0f));
	m_btn_opt_cancel->setLabel("CANCEL");
	m_btn_opt_cancel->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	attach(m_btn_opt_default);
	attach(m_btn_opt_done);
	attach(m_btn_opt_cancel);

	// Sound tab: fit inside left slider rack of back/options_sound.zar (x=26..368)
	const float sx0 = 26.0f, sx1 = 368.0f;
	float sy = 96.0f;
	auto makeVolumeRow = [&](PHudButton &dec, PHudButton &label, PHudButton &inc) {
		dec = make_shared<HudClickButton>(FRect(sx0, sy, sx0 + 36.0f, sy + 28.0f));
		dec->setLabel("-");
		label = make_shared<HudButton>(FRect(sx0 + 42.0f, sy, sx1 - 42.0f, sy + 28.0f));
		inc = make_shared<HudClickButton>(FRect(sx1 - 36.0f, sy, sx1, sy + 28.0f));
		inc->setLabel("+");
		attach(dec);
		attach(label);
		attach(inc);
		sy += 44.0f;
	};

	makeVolumeRow(m_sfx_dec, m_sfx_label, m_sfx_inc);
	makeVolumeRow(m_music_dec, m_music_label, m_music_inc);
	makeVolumeRow(m_voice_dec, m_voice_label, m_voice_inc);
	makeVolumeRow(m_ambient_dec, m_ambient_label, m_ambient_inc);

	// Display / Keybind tab: fit inside left panel of back/options_display.zar (x=26..368)
	m_kb_prev = make_shared<HudClickButton>(FRect(sx0, 96.0f, sx0 + 36.0f, 124.0f));
	m_kb_prev->setLabel("<");
	m_kb_label = make_shared<HudClickButton>(FRect(sx0 + 42.0f, 96.0f, sx1 - 42.0f, 124.0f));
	m_kb_next = make_shared<HudClickButton>(FRect(sx1 - 36.0f, 96.0f, sx1, 124.0f));
	m_kb_next->setLabel(">");
	attach(m_kb_prev);
	attach(m_kb_label);
	attach(m_kb_next);

	const float half_w = (sx1 - sx0 - 6.0f) * 0.5f;
	m_kb_rebind = make_shared<HudClickButton>(FRect(sx0, 140.0f, sx0 + half_w, 168.0f));
	m_kb_rebind->setLabel("Rebind Key");
	m_kb_reset = make_shared<HudClickButton>(FRect(sx0 + half_w + 6.0f, 140.0f, sx1, 168.0f));
	m_kb_reset->setLabel("Reset Keybinds");
	attach(m_kb_rebind);
	attach(m_kb_reset);

	// Shared BACK button at bottom of sub-pages
	float back_y = rect().height() - 52.0f;
	m_btn_back = make_shared<HudClickButton>(
		FRect(float2(bar_x, back_y), float2(bar_x + s_menu_bar_size.x, back_y + 36.0f)));
	m_btn_back->setLabel("BACK");
	m_btn_back->setRetailTextures("btn/big/7", "btn/big/Up", "btn/big/Dn", true);
	attach(m_btn_back);

	refreshVolumeLabels();
	refreshKeybindLabel();
	updatePageVisibility();
}

void HudOptions::setVisible(bool is_visible, bool animate) {
	if(is_visible && !this->isVisible())
		setPage(Page::menu);
	HudLayer::setVisible(is_visible, animate);
}

void HudOptions::setPage(Page page) {
	m_page = page;
	m_awaiting_keybind = false;
	setTitle("");
	setRect(page == Page::options ? m_options_rect : m_menu_rect);
	if(page == Page::options) {
		const char *tex = m_opt_tab == 1 ? "back/options_display" :
						  m_opt_tab == 2 ? "back/options_sound" :
										   "back/options_game";
		setBackTexture(tex);
	} else {
		setBackTexture("back/Menu");
	}
	updatePageVisibility();
}

void HudOptions::updatePageVisibility() {
	bool is_menu = (m_page == Page::menu);
	bool is_opts = (m_page == Page::options);
	bool is_game_tab = is_opts && (m_opt_tab == 0);
	bool is_sound_tab = is_opts && (m_opt_tab == 2);
	bool is_disp_tab = is_opts && (m_opt_tab == 1);

	for(auto &b : {m_btn_quick_keys, m_btn_save_game, m_btn_load_game, m_btn_options,
				   m_btn_exit_main, m_btn_done}) {
		if(b)
			b->setVisible(is_menu, false);
	}
	for(auto &b : {m_tab_game, m_tab_display, m_tab_sound, m_btn_opt_default, m_btn_opt_done,
				   m_btn_opt_cancel}) {
		if(b)
			b->setVisible(is_opts, false);
	}
	if(m_tab_game)
		m_tab_game->setEnabled(is_game_tab);
	if(m_tab_display)
		m_tab_display->setEnabled(is_disp_tab);
	if(m_tab_sound)
		m_tab_sound->setEnabled(is_sound_tab);

	if(m_btn_difficulty)
		m_btn_difficulty->setVisible(is_game_tab, false);
	if(m_btn_tough_guy)
		m_btn_tough_guy->setVisible(is_game_tab, false);

	for(auto &b : {m_sfx_dec, m_sfx_label, m_sfx_inc, m_music_dec, m_music_label, m_music_inc,
				   m_voice_dec, m_voice_label, m_voice_inc, m_ambient_dec, m_ambient_label,
				   m_ambient_inc}) {
		if(b)
			b->setVisible(is_sound_tab, false);
	}
	for(auto &b : {m_kb_prev, m_kb_label, m_kb_next, m_kb_rebind, m_kb_reset}) {
		if(b)
			b->setVisible(is_disp_tab, false);
	}
	if(m_btn_back)
		m_btn_back->setVisible(m_page == Page::quick_keys, false);
}

void HudOptions::onDraw(Canvas2D &out) const {
	HudLayer::onDraw(out);
	FRect r = rect();
	if(m_page != Page::options) {
		// Draw title centered inside the top riveted nameplate of back/Menu.zar (316x416)
		const auto &tfont = res::getFont("transformers_20");
		const char *plate_title = m_page == Page::menu ? "MENU" : "QUICK KEYS";
		FRect plate_rect(r.x() + 72.0f, r.y() + 12.0f, r.ex() - 72.0f, r.y() + 44.0f);
		tfont.draw(out, plate_rect,
				   {Color(255, 200, 0, (int)(255 * alpha())), Color(0, 0, 0, (int)(255 * alpha())),
					HAlign::center, VAlign::center},
				   plate_title);
	} else {
		const auto &tfont = res::getFont("transformers_20");
		const char *opt_title = m_opt_tab == 1 ? "DISPLAY OPTIONS" :
								m_opt_tab == 2 ? "SOUND OPTIONS" :
												 "GAME OPTIONS";
		FRect title_rect(r.ex() - 250.0f, r.y() + 8.0f, r.ex() - 16.0f, r.y() + 36.0f);
		tfont.draw(out, title_rect,
				   {Color(255, 200, 0, (int)(255 * alpha())), Color(0, 0, 0, (int)(255 * alpha())),
					HAlign::right, VAlign::center},
				   opt_title);
	}

	if(m_page == Page::quick_keys) {
		const auto &font = res::getFont("liberation_16");
		FRect crt(r.x() + 20.0f, r.y() + 62.0f, r.ex() - 20.0f, r.ey() - 62.0f);
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(crt, FColor(0.02f, 0.06f, 0.02f, 0.90f * alpha()));
		out.addRect(crt, FColor(0.24f, 0.60f, 0.24f, 0.90f * alpha()));

		static const char *s_keys[] = {
			"ESC         In-Game Menu",
			"I           Inventory",
			"C           Character Sheet",
			"B / P       Pip-Boy Briefing",
			"S           Skilldex",
			"1 - 6       Select Squad Member",
			"F5 / RMB    Swap Weapon / Fire Mode",
			"R           Reload Weapon",
			"T / X       Stance / Sneak",
			"W / U       Overwatch / Stimpak",
			"F9 / F10    QuickSave / QuickLoad",
			"SPACE       Pause / End Turn",
		};
		float y = crt.y() + 8.0f;
		Color green(140, 245, 140, (u8)(255 * alpha()));
		Color shadow(0, 0, 0, (u8)(255 * alpha()));
		for(const char *line : s_keys) {
			if(y + 18.0f > crt.ey() - 4.0f)
				break;
			font.draw(out, float2(crt.x() + 12.0f, y), {green, shadow}, line);
			y += 20.0f;
		}
		out.setMaterial({});
	}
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
	Config cfg("game");
	const char *dname = cfg.difficulty == 0 ? "Easy" : cfg.difficulty == 2 ? "Hard" : "Normal";
	if(m_btn_difficulty)
		m_btn_difficulty->setLabel(stdFormat("DIFFICULTY: %s", dname));
	if(m_btn_tough_guy)
		m_btn_tough_guy->setLabel(
			stdFormat("TOUGH GUY: %s", cfg.tough_guy ? "On" : "Off"));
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
		if(event.source == m_btn_quick_keys) {
			setPage(Page::quick_keys);
			return true;
		} else if(event.source == m_btn_save_game) {
			handleEvent(HudEvent::save_game, 0);
			handleEvent(HudEvent::layer_changed, layer_none);
			return true;
		} else if(event.source == m_btn_load_game) {
			handleEvent(HudEvent::load_game, 0);
			handleEvent(HudEvent::layer_changed, layer_none);
			return true;
		} else if(event.source == m_btn_options) {
			setPage(Page::options);
			return true;
		} else if(event.source == m_btn_exit_main) {
			handleEvent(HudEvent::exit, 0);
			return true;
		} else if(event.source == m_btn_done) {
			handleEvent(HudEvent::layer_changed, layer_none);
			return true;
		} else if(event.source == m_btn_back || event.source == m_btn_opt_done ||
				  event.source == m_btn_opt_cancel) {
			setPage(Page::menu);
			return true;
		} else if(event.source == m_tab_game) {
			m_opt_tab = 0;
			setPage(Page::options);
			return true;
		} else if(event.source == m_tab_display) {
			m_opt_tab = 1;
			setPage(Page::options);
			return true;
		} else if(event.source == m_tab_sound) {
			m_opt_tab = 2;
			setPage(Page::options);
			return true;
		} else if(event.source == m_btn_difficulty) {
			Config cfg("game");
			cfg.difficulty = (cfg.difficulty + 1) % 3;
			cfg.save();
			refreshVolumeLabels();
			return true;
		} else if(event.source == m_btn_tough_guy) {
			Config cfg("game");
			cfg.tough_guy = !cfg.tough_guy;
			cfg.save();
			refreshVolumeLabels();
			return true;
		} else if(event.source == m_btn_opt_default) {
			Config cfg("game");
			cfg.difficulty = 1;
			cfg.tough_guy = false;
			cfg.sfx_volume = 0.8f;
			cfg.music_volume = 0.55f;
			cfg.voice_volume = 1.0f;
			cfg.ambient_volume = 0.8f;
			cfg.keybinds.clear();
			cfg.save();
			audio::setSfxVolume(cfg.sfx_volume);
			audio::setMusicVolume(cfg.music_volume);
			audio::setVoiceVolume(cfg.voice_volume);
			audio::setAmbientVolume(cfg.ambient_volume);
			refreshVolumeLabels();
			refreshKeybindLabel();
			return true;
		}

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
		}
	}
	return false;
}

}
