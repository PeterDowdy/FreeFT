// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "audio/ambient.h"
#include <fwk/io/file_system.h>

namespace audio {

AmbientManager::~AmbientManager() { clear(); }

void AmbientManager::clear() {
	for(auto &state : m_emitters) {
		if(state.playback) {
			state.playback->stop(0.0f);
			state.playback.reset();
		}
	}
	m_emitters.clear();
}

void AmbientManager::addEmitter(const AmbientEmitter &emitter) {
	EmitterState state;
	state.emitter = emitter;
	state.emitter.volume = clamp(emitter.volume, 0.0f, 1.0f);
	m_emitters.push_back(std::move(state));
}

void AmbientManager::addEmitter(float3 pos, float radius, float volume, const string &sound_path) {
	addEmitter(AmbientEmitter{pos, radius, volume, sound_path});
}

float AmbientManager::computeGain(const AmbientEmitter &emitter, float3 listener_pos) {
	if(emitter.radius <= 0.0f || emitter.volume <= 0.0f)
		return 0.0f;

	float dist = distance(listener_pos, emitter.pos);
	if(dist >= emitter.radius)
		return 0.0f;

	float t = 1.0f - dist / emitter.radius;
	float attenuation = t * t;
	return clamp(emitter.volume * attenuation * audio::ambientVolume(), 0.0f, 1.0f);
}

void AmbientManager::update(float3 listener_pos, float dt) {
	float clamped_dt = max(dt, 0.0f);
	bool audio_ready = isInitialized();

	for(auto &state : m_emitters) {
		state.current_gain = computeGain(state.emitter, listener_pos);

		if(state.cooldown > 0.0f)
			state.cooldown = max(0.0f, state.cooldown - clamped_dt);

		if(!audio_ready || state.emitter.sound_path.empty())
			continue;

		if(state.current_gain <= 0.001f) {
			if(state.playback) {
				state.playback->stop(0.25f);
				state.playback.reset();
			}
			continue;
		}

		if(state.playback && state.playback->isPlaying())
			continue;

		string lower_path = toLower(state.emitter.sound_path);
		if(lower_path.size() > 4 && lower_path.substr(lower_path.size() - 4) == ".mp3") {
			if(access(state.emitter.sound_path))
				state.playback = playAmbient(state.emitter.sound_path, state.current_gain);
		} else if(state.cooldown <= 0.0f) {
			SoundIndex idx = findSound(lower_path.c_str());
			if((int)idx >= 0) {
				playSound((int)idx, state.current_gain);
				state.cooldown = 2.0f;
			}
		}
	}
}

}
