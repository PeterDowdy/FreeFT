// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "sys/config.h"

#include <cstdio>
#include <filesystem>
#include <fwk/io/file_system.h>

Config::Config(CXmlNode node) { load(node); }

Config::Config(const char *config_name) {
	// TODO: load XML files through ResManager?
	auto file_name = "data/config.xml";
	if(auto doc = XmlDocument::load(file_name)) {
		auto node = doc->child(config_name);
		if(!node)
			node = doc->child("default");
		if(node)
			load(node);
	}
}

void Config::load(CXmlNode node) {
	DASSERT(node);
	resolution = node.attrib<int2>("res", resolution);
	if(node.hasAttrib("window_pos"))
		window_pos = node.attrib<int2>("window_pos", int2(0, 0));
	fullscreen_on = node.attrib<bool>("fullscreen", fullscreen_on);
	profiler_on = node.attrib<bool>("profiler", profiler_on);
	sfx_volume = clamp(node.attrib<float>("sfx_volume", sfx_volume), 0.0f, 1.0f);
	music_volume = clamp(node.attrib<float>("music_volume", music_volume), 0.0f, 1.0f);
	difficulty = clamp(node.attrib<int>("difficulty", difficulty), 0, 2);
	tough_guy = node.attrib<bool>("tough_guy", tough_guy);
}

void Config::save(ZStr file_name) const {
	std::error_code ec;
	std::filesystem::path p(file_name.c_str());
	if(p.has_parent_path())
		std::filesystem::create_directories(p.parent_path(), ec);

	XmlDocument doc;
	auto node = doc.addChild("default");
	node.addAttrib("res", resolution);
	if(window_pos)
		node.addAttrib("window_pos", *window_pos);
	node.addAttrib("fullscreen", fullscreen_on);
	node.addAttrib("profiler", profiler_on);
	node.addAttrib("sfx_volume", sfx_volume);
	node.addAttrib("music_volume", music_volume);
	node.addAttrib("difficulty", difficulty);
	node.addAttrib("tough_guy", tough_guy);
	if(auto res = doc.save(file_name); !res)
		printf("Warning: failed to save config to %s\n", file_name.c_str());
}
