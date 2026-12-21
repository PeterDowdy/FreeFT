// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "base.h"
#include <map>

struct Config {
	Config(CXmlNode);
	Config(const char *config_name);

	void load(CXmlNode);
	void save(ZStr file_name = "data/config.xml") const;
	int keyForAction(const char *action, int default_key) const;

	int2 resolution = {1280, 720};
	Maybe<int2> window_pos;
	bool fullscreen_on = false;
	bool profiler_on = false;
	float master_volume = 1.0f;
	float sfx_volume = 0.8f;
	float music_volume = 0.55f;
	float voice_volume = 1.0f;
	// FreeFT-only settings without a retail option; fixed (not loaded or saved). Ambience follows
	// sfx_volume and movies the master volume.
	float ambient_volume = 0.8f;
	float movies_volume = 0.8f;
	int difficulty = 1; // 0=Easy, 1=Normal, 2=Hard, 3=Insane
	int run_mode = 1; // 0=Always Walk, 1=Smart Run, 2=Always Run
	int message_flow = 2; // 0=Very Little, 1=Few, 2=Default, 3=All
	bool formations_on = true;
	bool language_filter = false;
	int turn_based_mode = 0; // 0=Off (CTB), 1=Individual (ITB), 2=Squad (STB)
	int violence_level = 2; // 0=None, 1=Minimal, 2=Normal, 3=Maximum Blood
	bool fast_turn_based = false;
	// Not retail options either: fixed at these values (not loaded or saved)
	float gamma = 1.0f;
	float scroll_speed = 1.0f;
	bool show_tooltips = true;
	bool tough_guy = false;
	bool played_intro = false; // retail misc.playedIntro: intro auto-plays on first launch
	string player_name = "Unnamed"; // retail misc.playerName
	string last_ip; // retail misc.lastIP
	std::map<string, int> keybinds;
	string m_section_name = "default";
};
