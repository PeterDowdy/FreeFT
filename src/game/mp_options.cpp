// This file is part of FreeFT. See license.txt for details.

#include "game/mp_options.h"

#include "res_manager.h"
#include <cctype>
#include <filesystem>
#include <fwk/io/memory_stream.h>
#include <fwk/io/xml.h>
#include <mutex>

namespace game {

const char *mpModeForGameType(int type) {
	switch(type) {
	case 2:
		return "assault";
	case 3:
		return "ctf";
	case 4:
		return "scavenger";
	default:
		return "skirmish";
	}
}

int mpGameTypeForMode(Str mode) {
	if(mode == "assault")
		return 2;
	if(mode == "ctf")
		return 3;
	if(mode == "scavenger")
		return 4;
	return 1;
}

const char *mpPointsLimitLabel(int type) {
	// gui_text optionsNet_pointsLimit* labels
	switch(type) {
	case 2:
		return "Points";
	case 3:
		return "Caps";
	case 4:
		return "Items";
	default:
		return "Frags";
	}
}

namespace {
	string lowerAscii(Str s) {
		string out(s);
		for(char &c : out)
			c = (char)std::tolower((unsigned char)c);
		for(char &c : out)
			if(c == '\\')
				c = '/';
		return out;
	}

	string mapKey(Str map_name) {
		string s = lowerAscii(map_name);
		for(const char *prefix : {"data/maps/", "maps/"})
			if(s.starts_with(prefix))
				s = s.substr(strlen(prefix));
		for(const char *suffix : {".xml", ".mod", ".mis"})
			if(s.ends_with(suffix)) {
				s.resize(s.size() - strlen(suffix));
				break;
			}
		return s;
	}

	vector<MpMapInfo> loadMpMaps() {
		vector<MpMapInfo> out;
		vector<string> candidates = {"data/mp_maps.xml"};
		if(ResManager::hasInstance())
			candidates.insert(candidates.begin(),
							  string(ResManager::instance().dataPath()) + "mp_maps.xml");
		for(const auto &path : candidates) {
			std::error_code ec;
			if(!std::filesystem::exists(path, ec))
				continue;
			auto doc = XmlDocument::load(path);
			if(!doc)
				continue;
			CXmlNode root = doc->child("mp_maps");
			for(auto node = root ? root.child("map") : CXmlNode(); node; node = node.sibling("map")) {
				MpMapInfo info;
				info.file = node.tryAttrib("file", "");
				info.type = node.tryAttrib<int>("type", 1);
				info.max_players = node.tryAttrib<int>("max_players", 16);
				string teams = node.tryAttrib("teams", "");
				size_t pos = 0;
				while(pos <= teams.size()) {
					size_t bar = teams.find('|', pos);
					if(bar == string::npos)
						bar = teams.size();
					if(bar > pos)
						info.teams.emplace_back(teams.substr(pos, bar - pos));
					pos = bar + 1;
				}
				info.name_key = node.tryAttrib("name_key", "");
				info.desc_key = node.tryAttrib("desc_key", "");
				info.author = node.tryAttrib("author", "");
				if(!info.file.empty())
					out.emplace_back(std::move(info));
			}
			break;
		}
		return out;
	}
}

namespace {
	struct MpPool {
		vector<CustomSoldierDef> soldiers;
		vector<string> store;
	};

	MpPool loadMpPool() {
		MpPool out;
		vector<string> candidates = {"data/mp_pool.xml"};
		if(ResManager::hasInstance())
			candidates.insert(candidates.begin(),
							  string(ResManager::instance().dataPath()) + "mp_pool.xml");
		for(const auto &path : candidates) {
			std::error_code ec;
			if(!std::filesystem::exists(path, ec))
				continue;
			auto doc = XmlDocument::load(path);
			if(!doc)
				continue;
			CXmlNode root = doc->child("mp_pool");
			for(auto node = root ? root.child("character") : CXmlNode(); node;
				node = node.sibling("character")) {
				CustomSoldierDef def;
				if(loadChrNode(node, def))
					out.soldiers.emplace_back(std::move(def));
			}
			if(CXmlNode store = root ? root.child("store") : CXmlNode())
				for(auto item = store.child("item"); item; item = item.sibling("item"))
					out.store.emplace_back(item.tryAttrib("path", ""));
			break;
		}
		return out;
	}

	const MpPool &mpPool() {
		static std::once_flag s_once;
		static MpPool s_pool;
		std::call_once(s_once, [] { s_pool = loadMpPool(); });
		return s_pool;
	}
}

const vector<CustomSoldierDef> &mpPremadePool() { return mpPool().soldiers; }
const vector<string> &mpStoreItems() { return mpPool().store; }

const CustomSoldierDef *findPremade(const CustomSoldierDef &def) {
	for(const auto &premade : mpPremadePool())
		if(sameSoldierSheet(premade, def))
			return &premade;
	return nullptr;
}

const vector<MpMapInfo> &mpMapInfos() {
	static std::once_flag s_once;
	static vector<MpMapInfo> s_maps;
	std::call_once(s_once, [] { s_maps = loadMpMaps(); });
	return s_maps;
}

const MpMapInfo *findMpMap(Str map_name) {
	string key = mapKey(map_name);
	for(const auto &info : mpMapInfos())
		if(mapKey(info.file) == key)
			return &info;
	return nullptr;
}

void MpServerOptions::load(CXmlNode node) {
	line_of_sight = clamp(node.tryAttrib<int>("line_of_sight", line_of_sight), 0, 2);
	time_of_day = clamp(node.tryAttrib<int>("time_of_day", time_of_day), 0, 5);
	ap_regen = clamp(node.tryAttrib<int>("ap_regen", ap_regen), 25, 200);
	num_games = clamp(node.tryAttrib<int>("num_games", num_games), 1, 100);
	allow_xp = node.tryAttrib<bool>("allow_xp", allow_xp);
	custom_chars = node.tryAttrib<bool>("custom_chars", custom_chars);
	squad_select_time = clamp(node.tryAttrib<int>("squad_select_time", squad_select_time), 0, 3600);
	team_observer = node.tryAttrib<bool>("team_observer", team_observer);
	respawning = node.tryAttrib<bool>("respawning", respawning);
	respawn_delay = clamp(node.tryAttrib<int>("respawn_delay", respawn_delay), 0, 600);
	turn_time_limit = clamp(node.tryAttrib<int>("turn_time_limit", turn_time_limit), 0, 600);
	num_teams = clamp(node.tryAttrib<int>("num_teams", num_teams), 2, mp_max_teams);
	allow_team_changes = node.tryAttrib<bool>("allow_team_changes", allow_team_changes);
	// "friendly_fire" was a bool before; accept true/false as 25% / 0%
	if(auto ff = node.tryAttrib("friendly_fire")) {
		Str s(ff);
		if(s == "true")
			friendly_fire = 25;
		else if(s == "false")
			friendly_fire = 0;
		else
			friendly_fire = clamp(node.tryAttrib<int>("friendly_fire", friendly_fire), 0, 100);
	}
}

void MpServerOptions::save(XmlNode node) const {
	node.addAttrib("line_of_sight", line_of_sight);
	node.addAttrib("time_of_day", time_of_day);
	node.addAttrib("ap_regen", ap_regen);
	node.addAttrib("num_games", num_games);
	node.addAttrib("allow_xp", allow_xp);
	node.addAttrib("custom_chars", custom_chars);
	node.addAttrib("squad_select_time", squad_select_time);
	node.addAttrib("team_observer", team_observer);
	node.addAttrib("respawning", respawning);
	node.addAttrib("respawn_delay", respawn_delay);
	node.addAttrib("turn_time_limit", turn_time_limit);
	node.addAttrib("friendly_fire", friendly_fire);
	node.addAttrib("num_teams", num_teams);
	node.addAttrib("allow_team_changes", allow_team_changes);
}

void MpServerOptions::save(MemoryStream &sr) const {
	sr.pack(line_of_sight, time_of_day, ap_regen, num_games, allow_xp, custom_chars,
			squad_select_time, team_observer, respawning, respawn_delay, turn_time_limit,
			friendly_fire, num_teams, allow_team_changes);
}

void MpServerOptions::load(MemoryStream &sr) {
	sr.unpack(line_of_sight, time_of_day, ap_regen, num_games, allow_xp, custom_chars,
			  squad_select_time, team_observer, respawning, respawn_delay, turn_time_limit,
			  friendly_fire, num_teams, allow_team_changes);
	line_of_sight = clamp(line_of_sight, 0, 2);
	time_of_day = clamp(time_of_day, 0, 5);
	num_teams = clamp(num_teams, 2, mp_max_teams);
}

int MpServerOptions::lightingHour(int random_seed) const {
	// The exact retail hours are not in data; these match the option names.
	static const int s_hours[] = {12, 5, 12, 19, 23};
	if(time_of_day == 5)
		return s_hours[1 + (random_seed & 0x7fffffff) % 4];
	return s_hours[clamp(time_of_day, 0, 4)];
}

}
