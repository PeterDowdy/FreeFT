// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "sys/config.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fwk/io/file_system.h>

Config::Config(CXmlNode node) {
	if(node && !node.name().empty())
		m_section_name = string(node.name());
	load(node);
}

Config::Config(const char *config_name) {
	// TODO: load XML files through ResManager?
	auto file_name = "data/config.xml";
	if(auto doc = XmlDocument::load(file_name)) {
		auto node = doc->child(config_name);
		if(node)
			m_section_name = config_name;
		else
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
	master_volume = clamp(node.attrib<float>("master_volume", master_volume), 0.0f, 1.0f);
	sfx_volume = clamp(node.attrib<float>("sfx_volume", sfx_volume), 0.0f, 1.0f);
	music_volume = clamp(node.attrib<float>("music_volume", music_volume), 0.0f, 1.0f);
	voice_volume = clamp(node.attrib<float>("voice_volume", voice_volume), 0.0f, 1.0f);
	ambient_volume = clamp(node.attrib<float>("ambient_volume", ambient_volume), 0.0f, 1.0f);
	movies_volume = clamp(node.attrib<float>("movies_volume", movies_volume), 0.0f, 1.0f);
	difficulty = clamp(node.attrib<int>("difficulty", difficulty), 0, 3);
	run_mode = clamp(node.attrib<int>("run_mode", run_mode), 0, 2);
	message_flow = clamp(node.attrib<int>("message_flow", message_flow), 0, 3);
	formations_on = node.attrib<bool>("formations_on", formations_on);
	language_filter = node.attrib<bool>("language_filter", language_filter);
	turn_based_mode = clamp(node.attrib<int>("turn_based_mode", turn_based_mode), 0, 2);
	violence_level = clamp(node.attrib<int>("violence_level", violence_level), 0, 3);
	fast_turn_based = node.attrib<bool>("fast_turn_based", fast_turn_based);
	gamma = clamp(node.attrib<float>("gamma", gamma), 0.5f, 1.5f);
	scroll_speed = clamp(node.attrib<float>("scroll_speed", scroll_speed), 0.5f, 2.0f);
	show_tooltips = node.attrib<bool>("show_tooltips", show_tooltips);
	tough_guy = node.attrib<bool>("tough_guy", tough_guy);
	played_intro = node.attrib<bool>("played_intro", played_intro);
	if(auto v = node.tryAttrib("player_name"); v && !Str(v).empty())
		player_name = string(v);
	if(auto v = node.tryAttrib("last_ip"))
		last_ip = string(v);

	keybinds.clear();
	if(CXmlNode kb = node.child("keybinds")) {
		for(const auto &attr : kb.allAttribs()) {
			string action(attr.first);
			string val_str(attr.second);
			if(action.empty() || val_str.empty())
				continue;
			char *end = nullptr;
			long parsed = std::strtol(val_str.c_str(), &end, 10);
			if(end && *end == '\0' && parsed > 0) {
				if(parsed >= 'A' && parsed <= 'Z')
					parsed = parsed - 'A' + 'a';
				keybinds[action] = (int)parsed;
			}
			else if(val_str.size() == 1 && (unsigned char)val_str[0] >= 32) {
				unsigned char ch = (unsigned char)val_str[0];
				if(ch >= 'A' && ch <= 'Z')
					ch = (unsigned char)(ch - 'A' + 'a');
				keybinds[action] = (int)ch;
			}
		}
	}
}

int Config::keyForAction(const char *action, int default_key) const {
	if(!action || !*action)
		return default_key;
	auto it = keybinds.find(action);
	if(it != keybinds.end() && it->second > 0)
		return it->second;
	return default_key;
}

namespace {

void copyXmlSubtree(CXmlNode src, XmlNode dst, XmlDocument &out_doc) {
	if(ZStr val = src.value(); !val.empty())
		dst.setValue(out_doc.own(val));
	for(const auto &attr : src.allAttribs())
		dst.addAttrib(out_doc.own(attr.first), out_doc.own(attr.second));
	for(CXmlNode child = src.child(); child; child = child.sibling()) {
		XmlNode new_child = dst.addChild(out_doc.own(child.name()));
		copyXmlSubtree(child, new_child, out_doc);
	}
}

}

void Config::save(ZStr file_name) const {
	std::error_code ec;
	std::filesystem::path p(file_name.c_str());
	if(p.has_parent_path())
		std::filesystem::create_directories(p.parent_path(), ec);

	auto writeDefaultAttrs = [&](XmlNode node) {
		node.addAttrib("res", resolution);
		if(window_pos)
			node.addAttrib("window_pos", *window_pos);
		node.addAttrib("fullscreen", fullscreen_on);
		node.addAttrib("profiler", profiler_on);
		node.addAttrib("master_volume", master_volume);
		node.addAttrib("sfx_volume", sfx_volume);
		node.addAttrib("music_volume", music_volume);
		node.addAttrib("voice_volume", voice_volume);
		node.addAttrib("ambient_volume", ambient_volume);
		node.addAttrib("movies_volume", movies_volume);
		node.addAttrib("difficulty", difficulty);
		node.addAttrib("run_mode", run_mode);
		node.addAttrib("message_flow", message_flow);
		node.addAttrib("formations_on", formations_on);
		node.addAttrib("language_filter", language_filter);
		node.addAttrib("turn_based_mode", turn_based_mode);
		node.addAttrib("violence_level", violence_level);
		node.addAttrib("fast_turn_based", fast_turn_based);
		node.addAttrib("gamma", gamma);
		node.addAttrib("scroll_speed", scroll_speed);
		node.addAttrib("show_tooltips", show_tooltips);
		node.addAttrib("tough_guy", tough_guy);
		node.addAttrib("played_intro", played_intro);
		node.addAttrib("player_name", node.own(player_name));
		node.addAttrib("last_ip", node.own(last_ip));
	};

	XmlDocument doc;
	auto writeKeybinds = [&](XmlNode node) {
		if(keybinds.empty())
			return;
		XmlNode kb = node.addChild("keybinds");
		for(const auto &kv : keybinds)
			kb.addAttrib(doc.own(kv.first), kv.second);
	};

	auto updateSectionNode = [&](CXmlNode child) {
		XmlNode node = doc.addChild(doc.own(child.name()));
		for(const auto &attr : child.allAttribs()) {
			Str k = attr.first;
			if(k == "res" || k == "window_pos" || k == "fullscreen" || k == "profiler" ||
			   k == "master_volume" || k == "sfx_volume" || k == "music_volume" ||
			   k == "voice_volume" || k == "ambient_volume" || k == "movies_volume" ||
			   k == "difficulty" || k == "run_mode" || k == "message_flow" ||
			   k == "formations_on" || k == "language_filter" || k == "turn_based_mode" ||
			   k == "violence_level" || k == "fast_turn_based" || k == "gamma" ||
			   k == "scroll_speed" || k == "show_tooltips" || k == "tough_guy" ||
			   k == "played_intro" || k == "player_name" || k == "last_ip")
				continue;
			node.addAttrib(doc.own(k), doc.own(attr.second));
		}
		writeDefaultAttrs(node);
		for(CXmlNode sub = child.child(); sub; sub = sub.sibling()) {
			if(sub.name() == "keybinds")
				continue;
			XmlNode new_sub = node.addChild(doc.own(sub.name()));
			copyXmlSubtree(sub, new_sub, doc);
		}
		writeKeybinds(node);
	};

	bool wrote_default = false;
	if(auto existing = XmlDocument::load(file_name)) {
		for(CXmlNode child = existing->child(); child; child = child.sibling()) {
			if(child.name() == "default") {
				updateSectionNode(child);
				wrote_default = true;
			} else if(child.name() == m_section_name || child.name() == "game") {
				updateSectionNode(child);
			} else {
				XmlNode node = doc.addChild(doc.own(child.name()));
				copyXmlSubtree(child, node, doc);
			}
		}
	}

	if(!wrote_default) {
		XmlNode node = doc.addChild("default");
		writeDefaultAttrs(node);
		writeKeybinds(node);
	}

	if(auto res = doc.save(file_name); !res)
		printf("Warning: failed to save config to %s\n", file_name.c_str());
}
