// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/options.h"
#include "audio/device.h"
#include "hud/button.h"
#include "sys/config.h"
#include <cmath>

namespace hud {

namespace {

	const float2 s_button_size(260, 24);
	const float s_step_btn_width = 36.0f;
	const float s_row_gap = 4.0f;
	const float s_vgap = 5.0f;

}

HudOptions::HudOptions(const FRect &target_rect) : HudLayer(target_rect) {
	setTitle("Options:");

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

	const float exit_w = (s_button_size.x - s_row_gap) * 0.5f;
	m_exit_to_menu = make_shared<HudClickButton>(FRect(float2(exit_w, s_button_size.y)) + pos);
	m_exit_to_menu->setLabel("Exit to menu");
	m_exit_to_system = make_shared<HudClickButton>(
		FRect(float2(exit_w, s_button_size.y)) + pos + float2(exit_w + s_row_gap, 0.0f));
	m_exit_to_system->setLabel("Exit to system");

	attach(m_exit_to_menu);
	attach(m_exit_to_system);

	refreshVolumeLabels();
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
		} else if(event.source == m_exit_to_menu)
			handleEvent(HudEvent::exit, 0);
		else if(event.source == m_exit_to_system)
			handleEvent(HudEvent::exit, 1);
	}
	return false;
}

}
