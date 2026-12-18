// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/retail_campaign.h"

#include <algorithm>
#include <cctype>

namespace game::retail {

namespace {

string lowerStr(Str s) {
	string out(s.data(), s.size());
	for(char &c : out)
		c = (char)std::tolower((unsigned char)c);
	return out;
}

// "campaigns/missions/core/Mission25.mis" -> "mission25"
string mapStem(Str map) {
	string s = lowerStr(map);
	size_t slash = s.find_last_of("/\\");
	if(slash != string::npos)
		s = s.substr(slash + 1);
	size_t dot = s.rfind('.');
	if(dot != string::npos)
		s = s.substr(0, dot);
	return s;
}

const char *const s_rank_ids[rank_count] = {
	"Initiate",		   "SeniorInitiate", "Squire",	  "SeniorSquire",	  "JuniorKnight",
	"Knight",		   "SeniorKnight",	 "KnightCommander", "JuniorPaladin", "Paladin",
	"PaladinCommander", "PaladinLord",	 "General",
};
const char *const s_rank_names[rank_count] = {
	"Initiate",			"Senior Initiate", "Squire",			"Senior Squire",  "Junior Knight",
	"Knight",			"Senior Knight",   "Knight Commander", "Junior Paladin", "Paladin",
	"Paladin Commander", "Paladin Lord",	"General",
};

} // namespace

const char *rankId(int idx) { return s_rank_ids[std::clamp(idx, 0, rank_count - 1)]; }
const char *rankName(int idx) { return s_rank_names[std::clamp(idx, 0, rank_count - 1)]; }

int rankIndex(Str rank) {
	string lo = lowerStr(rank);
	for(int i = 0; i < rank_count; i++)
		if(lo == lowerStr(s_rank_ids[i]) || lo == lowerStr(s_rank_names[i]))
			return i;
	return -1;
}

const Location *findLocationByKey(Str key) {
	string lo = lowerStr(key);
	if(lo.empty())
		return nullptr;
	for(int i = 0; i < g_location_count; i++)
		if(lo == g_locations[i].name_key)
			return &g_locations[i];
	// Bunker "Mission Complete" actions use the map stem ("bunker02")
	return findLocationByMap(key);
}

const Location *findLocationByMap(Str map) {
	string stem = mapStem(map);
	if(stem.empty())
		return nullptr;
	for(int i = 0; i < g_location_count; i++)
		if(stem == mapStem(g_locations[i].map_file))
			return &g_locations[i];
	return nullptr;
}

string mapForKey(Str key) {
	const Location *loc = findLocationByKey(key);
	return loc ? string(loc->map_file) : string();
}

string bunkerForAct(char act) {
	act = (char)std::toupper((unsigned char)act);
	for(int i = 0; i < g_location_count; i++) {
		const Location &loc = g_locations[i];
		if(loc.kind == LocationKind::core && loc.is_bunker && loc.act == act)
			return loc.map_file;
	}
	return {};
}

string exitDestination(Str map) {
	string stem = mapStem(map);
	// Final chain: mission24 "Goto Mission MISSION_NAME_20", mission25 "Goto Mission
	// MISSION_NAME_21", mission26 "End Mission: Win Screen".
	if(stem == "mission24")
		return mapForKey("mission_name_20");
	if(stem == "mission25")
		return mapForKey("mission_name_21");
	if(stem == "mission26")
		return "VICTORY";
	const Location *loc = findLocationByMap(map);
	if(!loc || loc->kind != LocationKind::core || loc->is_bunker)
		return {};
	return bunkerForAct(loc->act);
}

bool startsUnlocked(Str map) {
	const Location *loc = findLocationByMap(map);
	return loc && loc->start_visited;
}

const Force *findForce(Str name) {
	string lo = lowerStr(name);
	for(int i = 0; i < g_force_count; i++)
		if(lo == lowerStr(g_forces[i].name))
			return &g_forces[i];
	return nullptr;
}

bool forceEnabled(const Force &force, const std::map<string, int> &overrides) {
	string lo = lowerStr(force.name);
	for(auto &[k, v] : overrides)
		if(lowerStr(k) == lo)
			return v != 0;
	return force.enabled;
}

vector<SpawnedUnit> rollForceUnits(const Force &force, int rand_seed) {
	// Small deterministic LCG so the roll is reproducible from one seed.
	unsigned state = (unsigned)rand_seed * 2654435761u + 12345u;
	auto next = [&]() {
		state = state * 1103515245u + 12345u;
		return (state >> 8) & 0xffffff;
	};
	vector<SpawnedUnit> out;
	if(force.member_count <= 0)
		return out;
	int span = std::max(0, force.max_units - force.min_units);
	int count = force.min_units + (int)(next() % (unsigned)(span + 1));
	int total_chance = 0;
	for(int m = 0; m < force.member_count; m++)
		total_chance += std::max(0, g_force_members[force.first_member + m].chance);
	for(int n = 0; n < count; n++) {
		const ForceMember *pick = &g_force_members[force.first_member];
		if(total_chance > 0) {
			int r = (int)(next() % (unsigned)total_chance);
			for(int m = 0; m < force.member_count; m++) {
				const ForceMember &fm = g_force_members[force.first_member + m];
				r -= std::max(0, fm.chance);
				if(r < 0) {
					pick = &fm;
					break;
				}
			}
		}
		out.push_back({pick, pick->level});
	}
	return out;
}

const char *pickLandscape(int rand_value) {
	return g_landscape_count > 0 ? g_landscapes[(unsigned)rand_value % g_landscape_count] : "";
}

vector<pair<string, int>> quartermasterStock(const std::set<string> &tags) {
	vector<pair<string, int>> stock;
	auto lowered = [](const std::set<string> &in) {
		std::set<string> out;
		for(auto &s : in)
			out.insert(lowerStr(s));
		return out;
	};
	std::set<string> ltags = lowered(tags);
	// Entries apply in table order, so later tags can remove (-1000) earlier stock.
	for(int i = 0; i < g_quartermaster_count; i++) {
		const auto &e = g_quartermaster[i];
		if(!ltags.count(lowerStr(e.tag)))
			continue;
		auto it = std::find_if(stock.begin(), stock.end(),
							   [&](auto &p) { return lowerStr(p.first) == lowerStr(e.item); });
		if(it == stock.end()) {
			if(e.count > 0)
				stock.emplace_back(e.item, e.count);
		} else {
			it->second += e.count;
			if(it->second <= 0)
				stock.erase(it);
		}
	}
	return stock;
}

const Recruit *findRecruit(Str name) {
	string lo = lowerStr(name);
	for(int i = 0; i < g_recruit_count; i++)
		if(lo == lowerStr(g_recruits[i].name))
			return &g_recruits[i];
	return nullptr;
}

vector<const Recruit *> recruitsForTags(const std::set<string> &tags) {
	std::set<string> ltags;
	for(auto &t : tags)
		ltags.insert(lowerStr(t));
	vector<const Recruit *> out;
	for(int i = 0; i < g_recruit_count; i++)
		if(ltags.count(lowerStr(g_recruits[i].pool_tag)))
			out.push_back(&g_recruits[i]);
	return out;
}

} // namespace game::retail
