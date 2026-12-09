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
	sfx_volume = clamp(node.attrib<float>("sfx_volume", sfx_volume), 0.0f, 1.0f);
	music_volume = clamp(node.attrib<float>("music_volume", music_volume), 0.0f, 1.0f);
	voice_volume = clamp(node.attrib<float>("voice_volume", voice_volume), 0.0f, 1.0f);
	ambient_volume = clamp(node.attrib<float>("ambient_volume", ambient_volume), 0.0f, 1.0f);
	difficulty = clamp(node.attrib<int>("difficulty", difficulty), 0, 2);
	tough_guy = node.attrib<bool>("tough_guy", tough_guy);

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
		node.addAttrib("sfx_volume", sfx_volume);
		node.addAttrib("music_volume", music_volume);
		node.addAttrib("voice_volume", voice_volume);
		node.addAttrib("ambient_volume", ambient_volume);
		node.addAttrib("difficulty", difficulty);
		node.addAttrib("tough_guy", tough_guy);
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
			   k == "sfx_volume" || k == "music_volume" || k == "voice_volume" ||
			   k == "ambient_volume" || k == "difficulty" || k == "tough_guy")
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
