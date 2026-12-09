// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"

struct PointLight {
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	FColor color = FColor(1.0f, 1.0f, 1.0f, 1.0f);
	float radius = 10.0f;
	float intensity = 1.0f;
	float ttl = -1.0f; /* <0 = permanent */
};

class LightingSystem {
  public:
	LightingSystem() = default;

	void clear();
	void addStaticLight(float3 pos, FColor color, float radius, float intensity = 1.0f);
	void addDynamicFlash(float3 pos, FColor color, float radius, float ttl, float intensity = 1.0f);

	void setTimeOfDay(int hour);
	int timeOfDay() const { return m_hour; }

	void tick(float dt);

	FColor sampleAmbient() const;
	FColor sampleLightAt(float3 pos) const;

	const vector<PointLight> &lights() const { return m_lights; }

  private:
	vector<PointLight> m_lights;
	int m_hour = 12;
};
