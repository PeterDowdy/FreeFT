// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "gfx/lighting.h"

void LightingSystem::clear() { m_lights.clear(); }

void LightingSystem::addStaticLight(float3 pos, FColor color, float radius, float intensity) {
	if(radius <= 0.0f || intensity <= 0.0f)
		return;
	m_lights.push_back(PointLight{pos, color, radius, intensity, -1.0f});
}

void LightingSystem::addDynamicFlash(float3 pos, FColor color, float radius, float ttl,
									 float intensity) {
	if(radius <= 0.0f || ttl <= 0.0f || intensity <= 0.0f)
		return;
	m_lights.push_back(PointLight{pos, color, radius, intensity, ttl});
}

void LightingSystem::setTimeOfDay(int hour) { m_hour = ((hour % 24) + 24) % 24; }

void LightingSystem::tick(float dt) {
	if(dt <= 0.0f)
		return;

	int write_idx = 0;
	for(int i = 0; i < (int)m_lights.size(); i++) {
		PointLight &light = m_lights[i];
		if(light.ttl >= 0.0f) {
			light.ttl -= dt;
			if(light.ttl <= 0.0f)
				continue;
		}
		if(write_idx != i)
			m_lights[write_idx] = light;
		write_idx++;
	}
	m_lights.resize(write_idx);
}

FColor LightingSystem::sampleAmbient() const {
	// 24-hour ambient palette: cool dark night, warm dawn/dusk, neutral white midday.
	switch(m_hour) {
	case 5:
		return FColor(0.55f, 0.50f, 0.56f, 1.0f);
	case 6:
		return FColor(0.80f, 0.68f, 0.60f, 1.0f);
	case 7:
		return FColor(0.92f, 0.86f, 0.80f, 1.0f);
	case 18:
		return FColor(0.95f, 0.82f, 0.70f, 1.0f);
	case 19:
		return FColor(0.82f, 0.62f, 0.52f, 1.0f);
	case 20:
		return FColor(0.58f, 0.48f, 0.55f, 1.0f);
	case 21:
		return FColor(0.42f, 0.42f, 0.52f, 1.0f);
	default:
		if(m_hour >= 8 && m_hour <= 17)
			return FColor(1.0f, 1.0f, 1.0f, 1.0f);
		return FColor(0.32f, 0.36f, 0.48f, 1.0f);
	}
}

FColor LightingSystem::sampleLightAt(float3 pos) const {
	FColor result = sampleAmbient();

	for(const PointLight &light : m_lights) {
		if(light.radius <= 0.0f || light.intensity <= 0.0f)
			continue;

		float dist = distance(pos, light.pos);
		if(dist >= light.radius)
			continue;

		float t = 1.0f - dist / light.radius;
		float atten = t * t * light.intensity;
		result.r += light.color.r * atten;
		result.g += light.color.g * atten;
		result.b += light.color.b * atten;
	}

	result.r = clamp(result.r, 0.0f, 1.0f);
	result.g = clamp(result.g, 0.0f, 1.0f);
	result.b = clamp(result.b, 0.0f, 1.0f);
	result.a = 1.0f;
	return result;
}
