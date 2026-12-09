// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/options.h"
#include "audio/device.h"
#include "hud/button.h"
#include "sys/config.h"
#include <cmath>

namespace hud {

namespace {

	const float2 s_button_size(240, 24);
	const float s_step_btn_width = 36.0f;
	const float s_row_gap = 4.0f;

}

HudOptions::HudOptions(const FRect &target_rect) : HudLayer(target_rect) {
	setTitle("Options:");

	const float left_x = (rect().width() - s_button_size.x) * 0.5f;
	const float label_w = s_button_size.x - 2.0f * (s_step_btn_width + s_row_gap);
	float2 pos(left_x, spacing + topOffset());

	m_sfx_dec = make_shared<HudClickButton>(FRect(float2(s_step_btn_width, s_button_size.y)) + pos);
	m_sfx_dec->setLabel("-");
	m_sfx_label = make_shared<HudButton>(
		FRect(float2(label_w, s_button_size.y)) + pos + float2(s_step_btn_width + s_row_gap, 0.0f));
	m_sfx_inc = make_shared<HudClickButton>(
		FRect(float2(s_step_btn_width, s_button_size.y)) + pos +
		float2(s_step_btn_width + s_row_gap + label_w + s_row_gap, 0.0f));
	m_sfx_inc->setLabel("+");

	pos += float2(0.0f, s_button_size.y + spacing);
	m_music_dec =
		make_shared<HudClickButton>(FRect(float2(s_step_btn_width, s_button_size.y)) + pos);
	m_music_dec->setLabel("-");
	m_music_label = make_shared<HudButton>(
		FRect(float2(label_w, s_button_size.y)) + pos + float2(s_step_btn_width + s_row_gap, 0.0f));
	m_music_inc = make_shared<HudClickButton>(
		FRect(float2(s_step_btn_width, s_button_size.y)) + pos +
		float2(s_step_btn_width + s_row_gap + label_w + s_row_gap, 0.0f));
	m_music_inc->setLabel("+");

	pos += float2(0.0f, s_button_size.y + spacing);
	m_exit_to_menu = make_shared<HudClickButton>(FRect(s_button_size) + pos);
	m_exit_to_menu->setLabel("Exit to menu");

	pos += float2(0.0f, s_button_size.y + spacing);
	m_exit_to_system = make_shared<HudClickButton>(FRect(s_button_size) + pos);
	m_exit_to_system->setLabel("Exit to system");

	attach(m_sfx_dec);
	attach(m_sfx_label);
	attach(m_sfx_inc);
	attach(m_music_dec);
	attach(m_music_label);
	attach(m_music_inc);
	attach(m_exit_to_menu);
	attach(m_exit_to_system);

	refreshVolumeLabels();
}

void HudOptions::refreshVolumeLabels() {
	int sfx_pct = (int)std::lround(audio::sfxVolume() * 100.0f);
	int music_pct = (int)std::lround(audio::musicVolume() * 100.0f);
	if(m_sfx_label)
		m_sfx_label->setLabel(format("SFX: %%", sfx_pct, "%"));
	if(m_music_label)
		m_music_label->setLabel(format("Music: %%", music_pct, "%"));
}

bool HudOptions::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::button_clicked) {
		if(event.source == m_sfx_dec || event.source == m_sfx_inc) {
			float delta = (event.source == m_sfx_inc) ? 0.1f : -0.1f;
			audio::setSfxVolume(audio::sfxVolume() + delta);
			Config cfg("game");
			cfg.sfx_volume = audio::sfxVolume();
			cfg.music_volume = audio::musicVolume();
			cfg.save();
			refreshVolumeLabels();
			return true;
		} else if(event.source == m_music_dec || event.source == m_music_inc) {
			float delta = (event.source == m_music_inc) ? 0.1f : -0.1f;
			audio::setMusicVolume(audio::musicVolume() + delta);
			Config cfg("game");
			cfg.sfx_volume = audio::sfxVolume();
			cfg.music_volume = audio::musicVolume();
			cfg.save();
			refreshVolumeLabels();
			return true;
		} else if(event.source == m_exit_to_menu)
			handleEvent(HudEvent::exit, 0);
		else if(event.source == m_exit_to_system)
			handleEvent(HudEvent::exit, 1);
	}
	return false;
}

}
