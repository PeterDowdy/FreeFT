// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"

struct Config {
	Config(CXmlNode);
	Config(const char *config_name);

	void load(CXmlNode);
	void save(ZStr file_name = "data/config.xml") const;

	int2 resolution = {1280, 720};
	Maybe<int2> window_pos;
	bool fullscreen_on = false;
	bool profiler_on = false;
	float sfx_volume = 0.8f;
	float music_volume = 0.55f;
	float voice_volume = 1.0f;
	float ambient_volume = 0.8f;
	int difficulty = 1; // 0=Easy, 1=Normal, 2=Hard
	bool tough_guy = false;
	string m_section_name = "default";
};
