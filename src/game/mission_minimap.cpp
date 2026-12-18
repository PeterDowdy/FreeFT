// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/mission_minimap.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <fwk/io/xml.h>
#include <map>

namespace game {

namespace fs = std::filesystem;

int MinimapMarker::number() const {
	size_t end = key.size(), start = end;
	while(start > 0 && isdigit((unsigned char)key[start - 1]))
		start--;
	return start < end ? atoi(key.c_str() + start) : 0;
}

static string missionStem(Str map_name) {
	string s(map_name);
	if(auto slash = s.find_last_of("/\\"); slash != string::npos)
		s = s.substr(slash + 1);
	if(auto dot = s.find('.'); dot != string::npos)
		s.resize(dot);
	for(auto &c : s)
		c = (char)tolower((unsigned char)c);
	return s;
}

vector<MissionMinimap> parseMissionMinimaps(Str xml_text) {
	vector<MissionMinimap> out;
	auto doc = XmlDocument::make(cspan(xml_text.data(), xml_text.size()));
	if(!doc)
		return out;
	CXmlNode root = doc->child("mission_minimaps");
	for(auto mnode = root ? root.child("mission") : CXmlNode(); mnode;
		mnode = mnode.sibling("mission")) {
		MissionMinimap map;
		map.mission = missionStem(mnode.tryAttrib("name", ""));
		map.image_size = {mnode.tryAttrib<int>("width", 0), mnode.tryAttrib<int>("height", 0)};
		for(auto node = mnode.child("marker"); node; node = node.sibling("marker")) {
			MinimapMarker marker;
			marker.key = node.tryAttrib("key", "");
			marker.pos = {node.tryAttrib<int>("x", 0), node.tryAttrib<int>("y", 0)};
			marker.size = clamp(node.tryAttrib<int>("size", 0), 0, 2);
			marker.kind = clamp(node.tryAttrib<int>("kind", 0), 0, 2);
			marker.step = node.tryAttrib<int>("step", 0);
			map.markers.emplace_back(std::move(marker));
		}
		if(!map.mission.empty() && map.image_size.x > 0 && map.image_size.y > 0)
			out.emplace_back(std::move(map));
	}
	return out;
}

const MissionMinimap *findMissionMinimap(Str map_name, Str data_root) {
	static std::map<string, vector<MissionMinimap>> s_cache;
	string root(data_root);
	auto it = s_cache.find(root);
	if(it == s_cache.end()) {
		vector<MissionMinimap> maps;
		std::error_code ec;
		for(auto path : {fs::path(root) / "mission_minimaps.xml",
						 fs::path("data/mission_minimaps.xml")}) {
			if(!fs::is_regular_file(path, ec))
				continue;
			std::ifstream file(path, std::ios::binary);
			string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			maps = parseMissionMinimaps(text);
			break;
		}
		it = s_cache.emplace(root, std::move(maps)).first;
	}
	string stem = missionStem(map_name);
	for(auto &map : it->second)
		if(map.mission == stem)
			return &map;
	return nullptr;
}

}
