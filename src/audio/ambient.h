// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "audio/device.h"

namespace audio {

struct AmbientEmitter {
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	float radius = 100.0f;
	float volume = 1.0f;
	string sound_path;
};

class AmbientManager {
  public:
	AmbientManager() = default;
	~AmbientManager();

	void clear();
	void addEmitter(const AmbientEmitter &emitter);
	void addEmitter(float3 pos, float radius, float volume, const string &sound_path);
	void update(float3 listener_pos, float dt);

	int emitterCount() const { return (int)m_emitters.size(); }
	const AmbientEmitter &emitter(int index) const { return m_emitters[index].emitter; }
	float emitterGain(int index) const { return m_emitters[index].current_gain; }

	static float computeGain(const AmbientEmitter &emitter, float3 listener_pos);

  private:
	struct EmitterState {
		AmbientEmitter emitter;
		float current_gain = 0.0f;
		float cooldown = 0.0f;
		PPlayback playback;
	};

	vector<EmitterState> m_emitters;
};

}
