// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "audio/ambient.h"
#include <cmath>
#include <fwk/io/file_system.h>
#include <map>

namespace audio {

namespace {

std::map<const Playback *, float> s_playback_gains;

string normalizeSoundName(const string &raw_path) {
	string norm = toLower(raw_path);
	for(char &ch : norm) {
		if(ch == '\\')
			ch = '/';
	}
	while(!norm.empty() && norm[0] == '/')
		norm.erase(norm.begin());
	removePrefix(norm, "./");
	if(!removePrefix(norm, "data/sounds/"))
		removePrefix(norm, "sounds/");
	removeSuffix(norm, ".wav");
	return norm;
}

}

AmbientManager::~AmbientManager() { clear(); }

void AmbientManager::clear() {
	for(auto &state : m_emitters) {
		if(state.playback) {
			s_playback_gains.erase(state.playback.get());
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
	return clamp(emitter.volume * attenuation, 0.0f, 1.0f);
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
				s_playback_gains.erase(state.playback.get());
				state.playback->stop(0.25f);
				state.playback.reset();
			}
			continue;
		}

		if(state.playback) {
			if(state.playback->isPlaying()) {
				auto it = s_playback_gains.find(state.playback.get());
				float last_gain = (it != s_playback_gains.end()) ? it->second : state.current_gain;
				if(std::fabs(state.current_gain - last_gain) >= 0.08f && state.cooldown <= 0.0f) {
					s_playback_gains.erase(state.playback.get());
					state.playback->stop(0.15f);
					state.playback.reset();
				} else {
					continue;
				}
			} else {
				s_playback_gains.erase(state.playback.get());
				state.playback.reset();
			}
		}

		string lower_path = toLower(state.emitter.sound_path);
		if(lower_path.size() > 4 && lower_path.substr(lower_path.size() - 4) == ".mp3") {
			if(access(state.emitter.sound_path)) {
				state.playback = playAmbient(state.emitter.sound_path, state.current_gain);
				if(state.playback) {
					s_playback_gains[state.playback.get()] = state.current_gain;
					state.cooldown = 0.35f;
				}
			}
		} else if(state.cooldown <= 0.0f) {
			float amb_vol = audio::ambientVolume();
			if(amb_vol <= 0.001f)
				continue;
			string sound_name = normalizeSoundName(state.emitter.sound_path);
			SoundIndex idx = findSound(sound_name.c_str());
			if((int)idx < 0) {
				while(!sound_name.empty() && sound_name.back() >= '0' && sound_name.back() <= '9')
					sound_name.pop_back();
				if(!sound_name.empty())
					idx = findSound(sound_name.c_str());
			}
			if((int)idx >= 0) {
				float sfx_vol = audio::sfxVolume();
				float wav_gain = state.current_gain * amb_vol;
				if(sfx_vol > 0.01f)
					wav_gain = clamp(wav_gain / sfx_vol, 0.0f, 1.0f);
				else
					wav_gain = clamp(wav_gain, 0.0f, 1.0f);
				playSound((int)idx, wav_gain);
				state.cooldown = 2.0f;
			}
		}
	}
}

}
