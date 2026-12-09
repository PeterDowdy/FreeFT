// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "io/controller.h"

#include "audio/device.h"
#include "game/actor.h"
#include "game/all_orders.h"
#include "game/brain.h"
#include "game/bunker_roster.h"
#include "game/container.h"
#include "game/death_match.h"
#include "game/game_mode.h"
#include "game/impact.h"
#include "game/item.h"
#include "game/pc_controller.h"
#include "game/perks.h"
#include "game/projectile.h"
#include "game/single_player_mode.h"
#include "game/sprite.h"
#include "game/trigger.h"
#include "game/turret.h"
#include "game/vehicle.h"
#include "game/visibility.h"
#include "game/world_map.h"
#include "gfx/scene_renderer.h"
#include "hud/console.h"
#include "hud/hud.h"
#include "hud/options.h"
#include "hud/target_info.h"
#include "res_manager.h"
#include "sys/gfx_device.h"
#include "sys/locale.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <type_traits>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/gfx/image.h>
#include <fwk/vulkan/vulkan_device.h>
#include <fwk/vulkan/vulkan_image.h>
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

namespace io {

static const float s_exit_anim_length = 0.7f;
static const float2 target_info_size(200.0f, 80.0f);

static string s_profiler_stats;
static int s_loot_left_scroll = 0;
static int s_loot_right_scroll = 0;

namespace fs = std::filesystem;

static fs::path mapsRootDir() {
	std::error_code ec;
	fs::path res_maps = fs::path(ResManager::instance().dataPath()) / "maps";
	if(fs::exists(res_maps, ec) && fs::is_directory(res_maps, ec))
		return res_maps;
	fs::path local_maps("data/maps");
	if(fs::exists(local_maps, ec) && fs::is_directory(local_maps, ec))
		return local_maps;
	return res_maps;
}

bool mapFileExists(const string &map_name) {
	if(map_name.empty())
		return false;
	std::error_code ec;
	fs::path root = mapsRootDir();
	fs::path full = root / map_name;
	if(!fs::exists(full, ec) || !fs::is_regular_file(full, ec))
		return false;
	if(map_name.size() > 4 && map_name.ends_with(".mod")) {
		string base_xml = map_name.substr(0, map_name.size() - 4) + ".xml";
		fs::path base_full = root / base_xml;
		if(!fs::exists(base_full, ec) || !fs::is_regular_file(base_full, ec))
			return false;
	}
	return true;
}

vector<string> discoverMaps() {
	vector<string> maps;
	std::error_code ec;
	fs::path root = mapsRootDir();
	if(!fs::exists(root, ec) || !fs::is_directory(root, ec))
		return maps;

	for(fs::recursive_directory_iterator it(root, ec), end; it != end && !ec; it.increment(ec)) {
		if(!it->is_regular_file(ec))
			continue;
		string ext = it->path().extension().string();
		for(char &c : ext)
			c = (char)std::tolower((unsigned char)c);
		if(ext == ".mod" || ext == ".xml") {
			fs::path rel = fs::relative(it->path(), root, ec);
			if(!ec)
				maps.push_back(rel.generic_string());
		}
	}

	std::sort(maps.begin(), maps.end());
	return maps;
}

static vector<string> splitWhitespace(const string &str) {
	vector<string> out;
	size_t i = 0, n = str.size();
	while(i < n) {
		while(i < n && std::isspace((unsigned char)str[i]))
			i++;
		if(i >= n)
			break;
		size_t start = i;
		while(i < n && !std::isspace((unsigned char)str[i]))
			i++;
		out.push_back(str.substr(start, i - start));
	}
	return out;
}

static bool parseInt(const string &s, int &out) {
	if(s.empty())
		return false;
	char *end = nullptr;
	long val = std::strtol(s.c_str(), &end, 10);
	if(!end || *end != '\0')
		return false;
	out = (int)val;
	return true;
}

static bool parseFloat(const string &s, float &out) {
	if(s.empty())
		return false;
	char *end = nullptr;
	float val = std::strtof(s.c_str(), &end);
	if(!end || *end != '\0')
		return false;
	out = val;
	return true;
}

static bool parseBool(const string &s, bool &out) {
	if(s == "1" || s == "true" || s == "on") {
		out = true;
		return true;
	}
	if(s == "0" || s == "false" || s == "off") {
		out = false;
		return true;
	}
	return false;
}

static vector<string> localeFilesForMap(Str map_name) {
	if(map_name == "tut1.xml")
		return {"locale/missions/tutorial1/tutorial1.txt"};
	if(map_name == "tut2a.xml")
		return {"locale/missions/tutorial2/tut2a.txt"};
	if(map_name == "tut2b.xml")
		return {"locale/missions/tutorial2/tut2b.txt"};
	if(map_name == "tut2c.xml")
		return {"locale/missions/tutorial2/tut2c.txt"};
	string name(map_name);
	if(name.starts_with("mission")) {
		string stem = name;
		size_t dot = stem.rfind('.');
		if(dot != string::npos)
			stem = stem.substr(0, dot);
		return {
			"locale/missions/core/" + stem + ".txt",
			"locale/missions/" + stem + "/" + stem + ".txt",
		};
	}
	return {};
}

static string readLocaleFileBytes(const fs::path &path) {
	std::ifstream file(path, std::ios::binary);
	if(!file)
		return "";
	string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	if(raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
		// UTF-16LE -> ASCII/UTF-8 subset
		string ascii;
		ascii.reserve(raw.size() / 2);
		for(size_t i = 2; i + 1 < raw.size(); i += 2) {
			unsigned char lo = (unsigned char)raw[i];
			unsigned char hi = (unsigned char)raw[i + 1];
			ascii.push_back(hi == 0 ? (char)lo : '?');
		}
		return ascii;
	}
	if(raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB &&
	   (unsigned char)raw[2] == 0xBF) {
		return raw.substr(3);
	}
	return raw;
}

static void parseLocaleText(const string &text, std::map<string, string> &out) {
	size_t i = 0, n = text.size();
	auto skipWSAndComments = [&]() {
		while(i < n) {
			if(std::isspace((unsigned char)text[i])) {
				i++;
			} else if(i + 1 < n && text[i] == '/' && text[i + 1] == '/') {
				while(i < n && text[i] != '\n')
					i++;
			} else {
				break;
			}
		}
	};

	while(i < n) {
		skipWSAndComments();
		if(i >= n)
			break;

		size_t key_start = i;
		while(i < n && (std::isalnum((unsigned char)text[i]) || text[i] == '_'))
			i++;
		if(i == key_start) {
			i++;
			continue;
		}
		string key = text.substr(key_start, i - key_start);

		skipWSAndComments();
		if(i >= n || text[i] != '=')
			continue;
		i++;
		skipWSAndComments();
		if(i >= n || text[i] != '{')
			continue;
		i++;

		string value;
		while(i < n && text[i] != '}') {
			if(text[i] == '\r') {
				i++;
				continue;
			}
			if(text[i] == '\\' && i + 1 < n) {
				char next = text[i + 1];
				if(next == 'n') {
					value.push_back('\n');
					i += 2;
					continue;
				}
				if(next == 't') {
					value.push_back(' ');
					i += 2;
					continue;
				}
			}
			value.push_back(text[i++]);
		}
		if(i < n && text[i] == '}')
			i++;

		out[key] = std::move(value);
	}
}

static string wrapText(const Font &font, const string &text, float max_width) {
	string result;
	size_t start = 0;
	while(start <= text.size()) {
		size_t nl = text.find('\n', start);
		string para =
			nl == string::npos ? text.substr(start) : text.substr(start, nl - start);

		if(para.empty()) {
			if(!result.empty())
				result.push_back('\n');
		} else {
			auto words = splitWhitespace(para);
			string line;
			for(const auto &word : words) {
				string candidate = line.empty() ? word : (line + " " + word);
				if(!line.empty() && float(font.evalExtents(candidate).width()) > max_width) {
					if(!result.empty())
						result.push_back('\n');
					result += line;
					line = word;
				} else {
					line = std::move(candidate);
				}
			}
			if(!line.empty()) {
				if(!result.empty())
					result.push_back('\n');
				result += line;
			}
		}

		if(nl == string::npos)
			break;
		start = nl + 1;
	}
	return result;
}

struct RecruitDef {
	const char *name;
	const char *role;
	const char *actor_proto;
	const char *species;
	int cost;
};

static int currentBunkerTier(Str map_name) {
	if(map_name.startsWith("bunker05"))
		return 5;
	if(map_name.startsWith("bunker04"))
		return 4;
	if(map_name.startsWith("bunker03"))
		return 3;
	if(map_name.startsWith("bunker02"))
		return 2;
	return 1;
}

static const char *bunkerNameForTier(int tier) {
	switch(clamp(tier, 1, 5)) {
	case 2:
		return "Bunker Beta";
	case 3:
		return "Bunker Gamma";
	case 4:
		return "Bunker Delta";
	case 5:
		return "Bunker Epsilon";
	default:
		return "Bunker Alpha";
	}
}

static const char *quartermasterNameForTier(int tier) {
	switch(clamp(tier, 1, 5)) {
	case 2:
		return "Quartermaster Kerr";
	case 3:
		return "Quartermaster Arugula";
	case 4:
		return "Quartermaster Hassan";
	case 5:
		return "Quartermaster Foletto";
	default:
		return "Quartermaster Octavius";
	}
}

static const char *mechanicNameForTier(int tier) {
	switch(clamp(tier, 1, 5)) {
	case 2:
		return "Mechanic Peck";
	case 3:
		return "Mechanic Murdock";
	case 4:
		return "Mechanic Midas";
	case 5:
		return "Mechanic Allen";
	default:
		return "Mechanic Smith";
	}
}

static vector<RecruitDef> recruitsForTier(int tier) {
	switch(clamp(tier, 1, 5)) {
	case 2:
		return {
			{"Stitch", "Combat Medic", "male", "Human", 0},
			{"Farsight", "Recon Sniper", "female", "Human", 0},
			{"Brian", "Ghoul Field Medic", "ghoul", "Ghoul", 300},
			{"Dillon", "Heavy Gunner", "mutant", "Super Mutant", 500},
			{"Buster", "Attack Hound", "dog", "Dog", 250},
			{"Rebecca", "Energy Tech", "female", "Human", 450},
		};
	case 3:
		return {
			{"Brian", "Ghoul Field Medic", "ghoul", "Ghoul", 300},
			{"Dillon", "Heavy Gunner", "mutant", "Super Mutant", 500},
			{"Riddick", "Shock Brawler", "deathclaw", "Deathclaw", 700},
			{"Buster", "Attack Hound", "dog", "Dog", 250},
			{"Mandy", "Ghoul Marksman", "ghoul", "Ghoul", 400},
			{"Goliath", "Big Guns Brute", "mutant", "Super Mutant", 650},
		};
	case 4:
		return {
			{"Riddick", "Shock Brawler", "deathclaw", "Deathclaw", 700},
			{"Dillon", "Heavy Gunner", "mutant", "Super Mutant", 500},
			{"Brian", "Ghoul Field Medic", "ghoul", "Ghoul", 300},
			{"BOS-Bot", "Security Drone", "robot", "Robot", 850},
			{"Kerrigan", "Plasma Specialist", "female", "Human", 650},
			{"Buster", "Attack Hound", "dog", "Dog", 250},
		};
	case 5:
		return {
			{"BOS-Bot", "Security Drone", "robot", "Robot", 850},
			{"Riddick", "Shock Brawler", "deathclaw", "Deathclaw", 700},
			{"Dillon", "Heavy Gunner", "mutant", "Super Mutant", 500},
			{"Brian", "Ghoul Field Medic", "ghoul", "Ghoul", 300},
			{"Omega-7", "Assault Automaton", "robot", "Robot", 1000},
			{"Valkyrie", "Elite Paladin", "female", "Human", 900},
		};
	default:
		return {
			{"Stitch", "Combat Medic", "male", "Human", 0},
			{"Farsight", "Recon Sniper", "female", "Human", 0},
			{"Jax", "Heavy Weapons", "male", "Human", 300},
			{"Ice", "Assault Trooper", "male", "Human", 400},
			{"Fargo", "Stealth Scout", "male", "Human", 350},
			{"Rebecca", "Energy Tech", "female", "Human", 500},
		};
	}
}

struct MerchantItemDef {
	const char *display_name;
	const char *proto_id;
	ProtoId proto_type;
	int count;
	int cost;
};

static constexpr int s_merchant_item_count = 11;

static vector<MerchantItemDef> quartermasterStockForTier(int tier) {
	switch(clamp(tier, 1, 5)) {
	case 2:
		return {
			{"AK-47", "ak47", ProtoId::weapon, 1, 400},
			{"M16 Assault Rifle", "m16", ProtoId::weapon, 1, 550},
			{"Sniper Rifle", "sniper_rifle", ProtoId::weapon, 1, 750},
			{"Pancor Jackhammer", "pancor_jackhammer", ProtoId::weapon, 1, 650},
			{"Metal Armour", "metal_armour", ProtoId::armour, 1, 600},
			{"7.62mm Ammo (x100)", "762mm", ProtoId::ammo, 100, 150},
			{"9mm AP Ammo (x100)", "9mm_ap", ProtoId::ammo, 100, 120},
			{"Stimpak", "stimpak", ProtoId::other, 1, 100},
			{"Super Stimpak", "super_stimpak", ProtoId::other, 1, 200},
			{"Doctor's Bag", "doctors_bag", ProtoId::other, 1, 250},
			{"Buffout", "buffout", ProtoId::other, 1, 180},
			{"Healing Powder", "healing_powder", ProtoId::other, 1, 60},
			{"Afterburner Gum", "afterburner_gum", ProtoId::other, 1, 160},
		};
	case 3:
		return {
			{"M16 Assault Rifle", "m16", ProtoId::weapon, 1, 550},
			{"M249 SAW", "m249_saw", ProtoId::weapon, 1, 950},
			{"Laser Rifle", "laser_rifle", ProtoId::weapon, 1, 900},
			{"Rocket Launcher", "rocket_launcher", ProtoId::weapon, 1, 1200},
			{"Environmental Armour", "environmental_armour", ProtoId::armour, 1, 1100},
			{"7.62mm Ammo (x100)", "762mm", ProtoId::ammo, 100, 150},
			{"Fusion Cell (x100)", "fusion_cell", ProtoId::ammo, 100, 250},
			{"AP Rockets (x10)", "rocket_ap", ProtoId::ammo, 10, 320},
			{"Super Stimpak", "super_stimpak", ProtoId::other, 1, 200},
			{"Mentats", "mentats", ProtoId::other, 1, 180},
			{"Rad-X", "rad_x", ProtoId::other, 1, 150},
			{"Mutie", "mutie", ProtoId::other, 1, 220},
			{"Afterburner Gum", "afterburner_gum", ProtoId::other, 1, 160},
		};
	case 4:
		return {
			{"Heavy Laser Rifle", "heavy_laser_rifle", ProtoId::weapon, 1, 1250},
			{"Plasma Rifle", "plasma_rifle", ProtoId::weapon, 1, 1400},
			{"Browning M2", "browning_m2", ProtoId::weapon, 1, 1500},
			{"Bozar", "bozar", ProtoId::weapon, 1, 1650},
			{"Power Armour", "power_armour", ProtoId::armour, 1, 1800},
			{"Fusion Cell (x100)", "fusion_cell", ProtoId::ammo, 100, 250},
			{"7.62mm Ammo (x100)", "762mm", ProtoId::ammo, 100, 150},
			{"Plasma Grenade", "plasma_grenade", ProtoId::other, 1, 220},
			{"Super Stimpak", "super_stimpak", ProtoId::other, 1, 200},
			{"Trauma Kit", "trauma_kit", ProtoId::other, 1, 300},
			{"Stealth Boy", "stealth_boy", ProtoId::other, 1, 350},
			{"Mutie", "mutie", ProtoId::other, 1, 220},
			{"Afterburner Gum", "afterburner_gum", ProtoId::other, 1, 160},
		};
	case 5:
		return {
			{"Gauss Rifle", "gauss_rifle", ProtoId::weapon, 1, 1900},
			{"Pulse Rifle", "pulse_rifle", ProtoId::weapon, 1, 2100},
			{"Gatling Laser", "gatling_laser", ProtoId::weapon, 1, 2200},
			{"Gauss Minigun", "gauss_minigun", ProtoId::weapon, 1, 2500},
			{"Vindicator Minigun", "vindicator", ProtoId::weapon, 1, 2400},
			{"Power Armour", "power_armour", ProtoId::armour, 1, 1800},
			{"Fusion Cell (x100)", "fusion_cell", ProtoId::ammo, 100, 250},
			{"Plasma Grenade", "plasma_grenade", ProtoId::other, 1, 220},
			{"Super Stimpak", "super_stimpak", ProtoId::other, 1, 200},
			{"Trauma Kit", "trauma_kit", ProtoId::other, 1, 300},
			{"Stealth Boy", "stealth_boy", ProtoId::other, 1, 350},
			{"Mutie", "mutie", ProtoId::other, 1, 220},
			{"Afterburner Gum", "afterburner_gum", ProtoId::other, 1, 160},
		};
	default:
		return {
			{"Hunting Rifle", "hunting_rifle", ProtoId::weapon, 1, 220},
			{"MP5 SMG", "mp5", ProtoId::weapon, 1, 300},
			{"AK-47", "ak47", ProtoId::weapon, 1, 400},
			{"Leather Armour", "leather_armour", ProtoId::armour, 1, 250},
			{"Metal Armour", "metal_armour", ProtoId::armour, 1, 600},
			{"9mm AP Ammo (x100)", "9mm_ap", ProtoId::ammo, 100, 120},
			{"7.62mm Ammo (x100)", "762mm", ProtoId::ammo, 100, 150},
			{"Stimpak", "stimpak", ProtoId::other, 1, 100},
			{"RadAway", "rad_away", ProtoId::other, 1, 140},
			{"Frag Grenade", "frag_grenade", ProtoId::other, 1, 120},
			{"Frag Mine", "mine_frag", ProtoId::other, 1, 150},
			{"Healing Powder", "healing_powder", ProtoId::other, 1, 60},
			{"Mutie", "mutie", ProtoId::other, 1, 220},
			{"Afterburner Gum", "afterburner_gum", ProtoId::other, 1, 160},
		};
	}
}

struct VehicleDef {
	const char *label;
	const char *vehicle_name;
	int cost;
	int min_tier;
};

static constexpr int s_vehicle_count = 5;

static constexpr VehicleDef s_vehicles[s_vehicle_count] = {
	{"On Foot", "None (On Foot)", 0, 1},
	{"Hummer (Free Requisition)", "Hummer", 0, 1},
	{"Dune Buggy / Scouter", "Dune Buggy", 350, 2},
	{"Armored Personnel Carrier", "Armored Personnel Carrier", 600, 3},
	{"Brotherhood Tank", "Brotherhood Tank", 1200, 4},
};

struct WorldMapNode {
	const char *name;
	const char *subtitle;
	const char *map_file;
	float nx, ny;
};

static constexpr int s_world_map_pages_count = 3;
static constexpr int s_world_map_nodes_per_page = 9;

static constexpr WorldMapNode s_world_map_pages[s_world_map_pages_count][s_world_map_nodes_per_page] = {
	{
		{"Bunker Alpha", "Act I Base", "bunker01.xml", 0.09f, 0.27f},
		{"Brahmin Wood", "Mission 01", "mission01.xml", 0.19f, 0.50f},
		{"Freeport", "Mission 02", "mission02.xml", 0.28f, 0.15f},
		{"Rock Falls", "Mission 03", "mission03.xml", 0.36f, 0.42f},
		{"Macomb", "Mission 04", "mission04.xml", 0.27f, 0.76f},
		{"Bunker Beta", "Act II Base", "bunker02.xml", 0.48f, 0.18f},
		{"Peoria", "Mission 05", "mission05.xml", 0.49f, 0.72f},
		{"Quincy", "Mission 06", "mission06.xml", 0.60f, 0.48f},
		{"Mardin", "Mission 07", "mission07.xml", 0.69f, 0.22f},
	},
	{
		{"St. Louis", "Mission 08", "mission08.xml", 0.09f, 0.22f},
		{"Bunker Gamma", "Act III Base", "bunker03.xml", 0.19f, 0.52f},
		{"Jefferson", "Mission 09", "mission09.xml", 0.27f, 0.20f},
		{"Kansas City", "Mission 10", "mission10.xml", 0.36f, 0.48f},
		{"Osceola", "Mission 11", "mission11.xml", 0.29f, 0.78f},
		{"Junction City", "Mission 12", "mission12.xml", 0.45f, 0.74f},
		{"Bunker Delta", "Act IV Base", "bunker04.xml", 0.48f, 0.24f},
		{"Springfield", "Mission 15", "mission15.xml", 0.60f, 0.52f},
		{"Coldwater", "Mission 16", "mission16.xml", 0.69f, 0.24f},
	},
	{
		{"Newton", "Mission 17", "mission17.xml", 0.09f, 0.24f},
		{"Canyon City", "Mission 19", "mission19.xml", 0.19f, 0.56f},
		{"Bunker Epsilon", "Act V Base", "bunker05.xml", 0.29f, 0.22f},
		{"Buena Vista", "Mission 21", "mission21.xml", 0.34f, 0.76f},
		{"Scott City", "Mission 22", "mission22.xml", 0.45f, 0.48f},
		{"Great Bend", "Mission 23", "mission23.xml", 0.52f, 0.20f},
		{"Gunnison", "Mission 24", "mission24.xml", 0.57f, 0.76f},
		{"Cheyenne Mtn", "Mission 25", "mission25.xml", 0.66f, 0.50f},
		{"Vault 0", "Mission 26", "mission26.xml", 0.70f, 0.18f},
	},
};

static constexpr int s_world_map_routes[s_world_map_pages_count][10][2] = {
	{{0, 1}, {1, 2}, {2, 3}, {1, 3}, {3, 4}, {3, 5}, {4, 6}, {5, 7}, {6, 7}, {7, 8}},
	{{0, 1}, {0, 2}, {1, 3}, {2, 3}, {3, 4}, {4, 5}, {3, 6}, {5, 7}, {6, 7}, {7, 8}},
	{{0, 1}, {1, 2}, {1, 3}, {2, 4}, {3, 4}, {4, 5}, {4, 6}, {5, 7}, {6, 7}, {7, 8}},
};

static bool pointInRect(float2 p, const FRect &r) {
	return p.x >= r.x() && p.x <= r.ex() && p.y >= r.y() && p.y <= r.ey();
}

static FRect centeredPanelRect(float2 vp_size, float desired_w, float desired_h) {
	float w = min(desired_w, max(320.0f, vp_size.x - 40.0f));
	float h = min(desired_h, max(240.0f, vp_size.y - 40.0f));
	float2 tl((vp_size.x - w) * 0.5f, (vp_size.y - h) * 0.5f);
	return FRect(tl, tl + float2(w, h));
}

static FRect worldMapAreaRect(const FRect &panel) {
	return FRect(float2(panel.x() + 20.0f, panel.y() + 94.0f),
				 float2(panel.ex() - 20.0f, panel.ey() - 60.0f));
}

static FRect worldMapPageButtonRect(const FRect &panel, int page) {
	float btn_w = 136.0f;
	float x = panel.x() + 20.0f + float(page) * (btn_w + 6.0f);
	return FRect(float2(x, panel.y() + 60.0f), float2(x + btn_w, panel.y() + 86.0f));
}

static FRect worldMapFreeRoamButtonRect(const FRect &panel) {
	float x = panel.x() + 20.0f + 3.0f * (136.0f + 6.0f) + 4.0f;
	return FRect(float2(x, panel.y() + 60.0f), float2(x + 152.0f, panel.y() + 86.0f));
}

static FRect worldMapRestButtonRect(const FRect &panel) {
	float x = panel.x() + 20.0f + 3.0f * (136.0f + 6.0f) + 162.0f;
	return FRect(float2(x, panel.y() + 60.0f), float2(panel.ex() - 20.0f, panel.y() + 86.0f));
}

static FRect charCreateNameBoxRect(const FRect &panel) {
	return FRect(float2(panel.x() + 368.0f, panel.y() + 12.0f),
				 float2(panel.ex() - 24.0f, panel.y() + 40.0f));
}

static FRect saveSlotRowRect(const FRect &panel, int idx) {
	float y = panel.y() + 86.0f + float(idx) * 58.0f;
	return FRect(float2(panel.x() + 24.0f, y), float2(panel.ex() - 24.0f, y + 50.0f));
}

static FRect saveSlotSaveBtnRect(const FRect &row) {
	return FRect(float2(row.ex() - 266.0f, row.y() + 9.0f),
				 float2(row.ex() - 184.0f, row.ey() - 9.0f));
}

static FRect saveSlotLoadBtnRect(const FRect &row) {
	return FRect(float2(row.ex() - 178.0f, row.y() + 9.0f),
				 float2(row.ex() - 96.0f, row.ey() - 9.0f));
}

static FRect saveSlotDelBtnRect(const FRect &row) {
	return FRect(float2(row.ex() - 90.0f, row.y() + 9.0f),
				 float2(row.ex() - 8.0f, row.ey() - 9.0f));
}

static FRect charCreateStatMinusRect(const FRect &panel, int idx) {
	float y = panel.y() + 126.0f + float(idx) * 38.0f;
	return FRect(float2(panel.x() + 220.0f, y), float2(panel.x() + 252.0f, y + 28.0f));
}

static FRect charCreateStatPlusRect(const FRect &panel, int idx) {
	float y = panel.y() + 126.0f + float(idx) * 38.0f;
	return FRect(float2(panel.x() + 298.0f, y), float2(panel.x() + 330.0f, y + 28.0f));
}

static FRect charCreateTagRowRect(const FRect &panel, int slot) {
	float y = panel.y() + 112.0f + float(slot) * 38.0f;
	return FRect(float2(panel.x() + 368.0f, y), float2(panel.ex() - 24.0f, y + 32.0f));
}

static FRect charCreateTraitRect(const FRect &panel, int idx) {
	int col = idx % 2;
	int row = idx / 2;
	float total_w = (panel.ex() - 24.0f) - (panel.x() + 368.0f);
	float gap_x = 8.0f;
	float cell_w = (total_w - gap_x) * 0.5f;
	float x = panel.x() + 368.0f + float(col) * (cell_w + gap_x);
	float y = panel.y() + 266.0f + float(row) * 34.0f;
	return FRect(float2(x, y), float2(x + cell_w, y + 28.0f));
}

static FRect charCreateTraitPrevRect(const FRect &panel) {
	return FRect(float2(panel.x() + 368.0f, panel.y() + 404.0f),
				 float2(panel.x() + 452.0f, panel.y() + 428.0f));
}

static FRect charCreateTraitNextRect(const FRect &panel) {
	return FRect(float2(panel.ex() - 108.0f, panel.y() + 404.0f),
				 float2(panel.ex() - 24.0f, panel.y() + 428.0f));
}

static FRect charCreateApplyButtonRect(const FRect &panel) {
	return FRect(float2(panel.x() + 368.0f, panel.ey() - 88.0f),
				 float2(panel.ex() - 24.0f, panel.ey() - 48.0f));
}

static FRect charSheetPerkRowRect(const FRect &panel, int idx) {
	float left_x = panel.x() + 20.0f;
	float left_w = 250.0f;
	float y = panel.y() + 312.0f + float(idx) * 23.0f;
	return FRect(float2(left_x + 8.0f, y), float2(left_x + left_w - 8.0f, y + 20.0f));
}

static FRect charSheetPerkPrevRect(const FRect &panel) {
	float left_x = panel.x() + 20.0f;
	return FRect(float2(left_x + 8.0f, panel.y() + 500.0f),
				 float2(left_x + 82.0f, panel.y() + 524.0f));
}

static FRect charSheetPerkNextRect(const FRect &panel) {
	float left_x = panel.x() + 20.0f;
	float left_w = 250.0f;
	return FRect(float2(left_x + left_w - 82.0f, panel.y() + 500.0f),
				 float2(left_x + left_w - 8.0f, panel.y() + 524.0f));
}

static int defaultStockFallbackCost(ProtoId proto_type) {
	switch(proto_type) {
	case ProtoId::weapon:
		return 400;
	case ProtoId::armour:
		return 500;
	case ProtoId::ammo:
		return 120;
	default:
		return 120;
	}
}

static float2 worldMapNodePos(const FRect &map_rect, int page, int idx) {
	int p = clamp(page, 0, s_world_map_pages_count - 1);
	int i = clamp(idx, 0, s_world_map_nodes_per_page - 1);
	const auto &n = s_world_map_pages[p][i];
	return float2(map_rect.x() + n.nx * map_rect.width(), map_rect.y() + n.ny * map_rect.height());
}

static string mapStem(Str map_name) {
	string s(map_name);
	size_t slash = s.find_last_of("/\\");
	if(slash != string::npos)
		s = s.substr(slash + 1);
	size_t dot = s.rfind('.');
	if(dot != string::npos)
		s = s.substr(0, dot);
	for(char &c : s)
		c = (char)std::tolower((unsigned char)c);
	return s;
}

static bool mapNamesMatch(Str a, Str b) {
	if(a == b)
		return true;
	return !a.empty() && !b.empty() && mapStem(a) == mapStem(b);
}

static bool isMissionCompleted(const std::set<string> &completed, const char *map_file) {
	if(completed.count(map_file) > 0)
		return true;
	string stem = mapStem(map_file);
	for(const auto &c : completed) {
		if(mapStem(c) == stem)
			return true;
	}
	return false;
}

static bool isWorldNodeUnlocked(const CampaignState &state, int page, int idx, Str cur_map) {
	if(state.unlock_all_missions)
		return true;
	int p = clamp(page, 0, s_world_map_pages_count - 1);
	int i = clamp(idx, 0, s_world_map_nodes_per_page - 1);
	const auto &node = s_world_map_pages[p][i];
	if(mapNamesMatch(cur_map, node.map_file) ||
	   isMissionCompleted(state.completed_missions, node.map_file) ||
	   isMissionCompleted(state.unlocked_missions, node.map_file))
		return true;
	int flat = p * s_world_map_nodes_per_page + i;
	if(flat <= 1) // bunker01 & mission01 start unlocked
		return true;
	for(int k = flat - 1; k >= 0; k--) {
		const auto &prev =
			s_world_map_pages[k / s_world_map_nodes_per_page][k % s_world_map_nodes_per_page];
		if(Str(prev.map_file).startsWith("mission"))
			return isMissionCompleted(state.completed_missions, prev.map_file);
	}
	return true;
}

static void nextUncompletedMissionBriefing(const CampaignState &state, int bunker_tier,
										   string &out_officer, string &out_text) {
	out_officer = bunker_tier >= 4 ? "General Dekker" : "General Barnaky";
	for(int p = 0; p < s_world_map_pages_count; p++) {
		for(int i = 0; i < s_world_map_nodes_per_page; i++) {
			const auto &node = s_world_map_pages[p][i];
			if(!Str(node.map_file).startsWith("mission"))
				continue;
			if(!isMissionCompleted(state.completed_missions, node.map_file)) {
				string stem = mapStem(node.map_file);
				const char *summary =
					"Hostile forces control the sector. Eliminate all enemy resistance, protect "
					"allied personnel, and complete mission objectives.";
				if(stem == "mission01")
					summary = "Raiders have overrun the tribal settlement at Brahmin Wood. "
							  "Recruit your squad, gear up, and eliminate the raider leaders.";
				else if(stem == "mission02")
					summary = "Freeport has fallen to Raider forces. Rescue the village elders "
							  "and clear the town.";
				else if(stem == "mission03")
					summary = "The Raider stronghold at Rock Falls holds our missing scouts. "
							  "Assault the compound and recover all prisoners.";
				else if(stem == "mission04")
					summary = "Intercept and destroy the Raider supply convoy passing through "
							  "Macomb before they reinforce the region.";
				else if(stem == "mission05")
					summary = "Investigate the ancient Peoria vault complex and neutralize the "
							  "automated defenses.";
				else if(stem == "mission06")
					summary = "Beastlords have laid siege to Quincy. Defend the Ghoul Mayor "
							  "and drive the Beastlords back.";
				else if(stem == "mission07")
					summary = "Track the Beastlord elders to their lair at Mardin and eliminate "
							  "their leadership.";
				else if(stem == "mission08")
					summary = "Super Mutants have ambushed a Brotherhood patrol in St. Louis. "
							  "Rescue General Barnaky's unit and hold the ruins.";
				else if(stem == "mission09")
					summary = "Disable the Super Mutant power generators in Jefferson before "
							  "their armored assault launches.";
				else if(stem == "mission10")
					summary = "Protect the nuclear warhead in Kansas City from Super Mutant "
							  "raiders led by Gammorin's lieutenants.";
				else if(stem == "mission11")
					summary = "Assault the Super Mutant fortress at Osceola and confront "
							  "Gammorin's inner guard.";
				else if(stem == "mission12")
					summary = "Investigate the Reaver stronghold at Junction City and recover "
							  "their energy technology.";
				else if(stem == "mission15")
					summary = "Reavers in Springfield are under attack by the Calculator's "
							  "robot legions. Secure the town and salvage intelligence.";
				else if(stem == "mission16")
					summary = "Clear the robotic patrols occupying Coldwater and secure the "
							  "western approach.";
				else if(stem == "mission17")
					summary = "Free the Reaver elders trapped in Newton and sabotage the "
							  "Calculator's relay installations.";
				else if(stem == "mission19")
					summary = "Destroy the Calculator's robot repair facility in Canyon City "
							  "to cut off enemy reinforcements.";
				else if(stem == "mission21")
					summary = "Infiltrate the Buena Vista power plant and shut down the "
							  "Calculator's regional power grid.";
				else if(stem == "mission22")
					summary = "Eliminate the Behemoth robot divisions staging at Scott City.";
				else if(stem == "mission23")
					summary = "Recover the EMP schematics from Great Bend while fending off "
							  "heavy robotic resistance.";
				else if(stem == "mission24")
					summary = "Push through the Gunnison industrial sector to clear the path "
							  "to Cheyenne Mountain.";
				else if(stem == "mission25")
					summary = "Breach the outer bunker defenses of Cheyenne Mountain and open "
							  "the blast doors to Vault 0.";
				else if(stem == "mission26")
					summary = "Enter Vault 0, defeat the Calculator's final guardians, and "
							  "decide the fate of the Midwest Wasteland.";

				out_text = stdFormat(
					"%s: %s\n\n%s\n\nGear up with %s, check your squad at the Recruitmaster, "
					"and deploy via [M] World Map.",
					node.subtitle, node.name, summary, quartermasterNameForTier(bunker_tier));
				return;
			}
		}
	}
	out_text = "Outstanding work, Soldier. All 22 Midwest Brotherhood operations are complete! "
			   "You may revisit any sector via [M] World Map.";
}

template <class VM> static string trySpeechForActor(const VM &vm, const string &tag) {
	if constexpr(requires { vm.speechForActor(tag); })
		return vm.speechForActor(tag);
	else
		return {};
}

template <class VM> static string tryConsumePendingMovie(VM &vm) {
	if constexpr(requires { vm.consumePendingMovie(); })
		return vm.consumePendingMovie();
	else
		return {};
}

template <class Viewer>
static void trySetSpectators(Viewer &viewer, const vector<EntityRef> &refs) {
	if constexpr(requires { viewer.setSpectators(refs); })
		viewer.setSpectators(refs);
}

template <class Viewer>
static void trySetRoofSliceOffset(Viewer &viewer, float offset) {
	if constexpr(requires { viewer.setRoofSliceOffset(offset); })
		viewer.setRoofSliceOffset(offset);
}

template <class SP> static int tryCampaignDay(const SP *sp) {
	if(!sp)
		return 1;
	const auto &st = SP::campaignState();
	if constexpr(requires { sp->campaignDay(); })
		return sp->campaignDay();
	else if constexpr(requires { st.campaign_days; })
		return st.campaign_days;
	else if constexpr(requires { st.campaign_day; })
		return st.campaign_day;
	else if constexpr(requires { st.day; })
		return st.day;
	else
		return 1;
}

template <class SP> static int tryCampaignHour(const SP *sp) {
	if(!sp)
		return 8;
	const auto &st = SP::campaignState();
	if constexpr(requires { sp->campaignHour(); })
		return sp->campaignHour();
	else if constexpr(requires { st.campaign_hours; })
		return ((st.campaign_hours % 24) + 24) % 24;
	else if constexpr(requires { st.campaign_hour; })
		return st.campaign_hour;
	else if constexpr(requires { st.hour; })
		return st.hour;
	else
		return 8;
}

static string extractXmlTagValue(const string &xml, const char *tag) {
	string open = stdFormat("<%s>", tag);
	string close = stdFormat("</%s>", tag);
	size_t p0 = xml.find(open);
	if(p0 == string::npos)
		return {};
	p0 += open.size();
	size_t p1 = xml.find(close, p0);
	if(p1 == string::npos || p1 < p0)
		return {};
	return xml.substr(p0, p1 - p0);
}

static string parseSaveSlotMetadata(const fs::path &path) {
	std::ifstream f(path, std::ios::binary);
	if(!f)
		return {};
	string xml((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	if(xml.empty())
		return {};
	string map = extractXmlTagValue(xml, "map");
	if(map.empty())
		map = extractXmlTagValue(xml, "current_map");
	string day = extractXmlTagValue(xml, "day");
	if(day.empty())
		day = extractXmlTagValue(xml, "campaign_days");
	if(day.empty())
		day = extractXmlTagValue(xml, "campaign_day");
	string karma = extractXmlTagValue(xml, "karma");
	string scrip = extractXmlTagValue(xml, "scrip");

	string out;
	if(!map.empty())
		out += map;
	if(!day.empty())
		out += (out.empty() ? "" : " | ") + stdFormat("Day %s", day.c_str());
	if(!scrip.empty())
		out += (out.empty() ? "" : " | ") + stdFormat("Scrip %s", scrip.c_str());
	if(!karma.empty())
		out += (out.empty() ? "" : " | ") + stdFormat("Karma %s", karma.c_str());
	return out.empty() ? string("Saved") : out;
}

static string secondaryWeaponShortName(const Actor *actor) {
	if(!actor)
		return "None";
	const auto &inv = actor->inventory();
	string wname;
	if(!inv.secondaryWeapon().isDummy()) {
		const Weapon &sec = inv.secondaryWeapon();
		wname = sec.name().empty() ? sec.id() : sec.name();
	} else {
		for(int i = 0; i < inv.size(); i++) {
			if(inv[i].item.type() == ItemType::weapon && !inv[i].item.isDummy()) {
				wname = inv[i].item.name().empty() ? inv[i].item.id() : inv[i].item.name();
				break;
			}
		}
	}
	if(wname.empty())
		return "None";
	if(wname.size() > 14)
		wname = wname.substr(0, 12) + "..";
	return wname;
}

static const char *combatModeShortName(CombatMode m) {
	switch(m) {
	case CombatMode::real_time:
		return "RT";
	case CombatMode::ctb:
		return "CTB";
	case CombatMode::turn_based:
		return "STB";
	case CombatMode::itb:
		return "ITB";
	}
	return "RT";
}

struct TacticalToolbarBtn {
	FRect rect;
	string label;
	int action_id; // 0=Swap, 1=Mode, 2=Aim, 3=Sneak, 4=Overwatch, 5=Grenade, 6=Form, 7=AI, 8=Steal
	bool active;
};

static const char *aimZoneName(int zone);

static string formatToolbarKeyName(int key) {
	if(key >= 'a' && key <= 'z')
		return string(1, (char)std::toupper((unsigned char)key));
	if(key >= 'A' && key <= 'Z')
		return string(1, (char)key);
	if(key >= '0' && key <= '9')
		return string(1, (char)key);
	if(key >= InputKey::f1 && key <= InputKey::f12)
		return stdFormat("F%d", (key - InputKey::f1) + 1);
	if(key == InputKey::space)
		return "SPACE";
	if(key == InputKey::tab)
		return "TAB";
	if(key == InputKey::enter)
		return "ENTER";
	if(key > 32 && key < 127)
		return string(1, (char)key);
	return stdFormat("#%d", key);
}

static vector<TacticalToolbarBtn> layoutTacticalToolbar(float2 vp_size, const Font &font,
														const SinglePlayerMode *sp,
														const Actor *actor, const Config &cfg,
														bool has_combat_log,
														bool show_steal = true) {
	vector<TacticalToolbarBtn> out;
	if(!sp)
		return out;
	const auto *rpg = sp->activeSoldierRPG();
	string sec_name = secondaryWeaponShortName(actor);
	int cur_aim = sp->aimZone(actor);

	auto keyName = [&](const char *action, int def_key) {
		return formatToolbarKeyName(cfg.keyForAction(action, def_key));
	};

	struct Spec {
		string label;
		int id;
		bool active;
	};
	vector<Spec> specs = {
		{stdFormat("[%s] Swap (%s)", keyName("swap_weapon", InputKey::f5).c_str(),
				   sec_name.c_str()),
		 0, sec_name != "None"},
		{stdFormat("[%s] Mode (%s)", keyName("combat_mode", InputKey::f2).c_str(),
				   combatModeShortName(sp->combatMode())),
		 1, sp->combatMode() != CombatMode::real_time},
		{stdFormat("[%s] Aim (%s)", keyName("aim", 'y').c_str(), aimZoneName(cur_aim)), 2,
		 cur_aim != 0},
		{stdFormat("[%s] Sneak", keyName("sneak", 'x').c_str()), 3, rpg && rpg->sneaking},
		{stdFormat("[%s] Overwatch", keyName("overwatch", 'w').c_str()), 4, rpg && rpg->overwatch},
		{stdFormat("[%s] Grenade", keyName("grenade", 'g').c_str()), 5, false},
		{stdFormat("[%s] Form (%s)", keyName("formation", 'h').c_str(),
				   SinglePlayerMode::formationName(sp->squadFormation())),
		 6, false},
		{stdFormat("[%s] AI (%s)", keyName("stance", 't').c_str(),
				   SinglePlayerMode::stanceName(sp->squadStance())),
		 7, false},
	};
	if(show_steal)
		specs.push_back({stdFormat("[%s] Steal", keyName("steal", 'k').c_str()), 8, false});

	float combat_log_w = has_combat_log ? min(340.0f, max(220.0f, vp_size.x * 0.28f)) + 20.0f : 12.0f;
	float start_x = 384.0f;
	float max_x = max(start_x + 260.0f, vp_size.x - combat_log_w);
	float pad_x = 7.0f, pad_y = 4.0f, gap_x = 5.0f, gap_y = 5.0f;
	float row_h = float(font.evalExtents("Ag").height()) + pad_y * 2.0f;

	// Arrange buttons into rows wrapping at max_x, then anchor rows near bottom of screen
	vector<vector<pair<Spec, float>>> rows;
	rows.emplace_back();
	float cur_x = start_x;
	for(const auto &s : specs) {
		float w = float(font.evalExtents(s.label).width()) + pad_x * 2.0f;
		if(!rows.back().empty() && cur_x + w > max_x) {
			rows.emplace_back();
			cur_x = start_x;
		}
		rows.back().push_back({s, w});
		cur_x += w + gap_x;
	}

	float total_h = float(rows.size()) * row_h + float(max(0, (int)rows.size() - 1)) * gap_y;
	float base_y = vp_size.y - total_h - 12.0f;

	for(size_t r = 0; r < rows.size(); r++) {
		float rx = start_x;
		float ry = base_y + float(r) * (row_h + gap_y);
		for(const auto &entry : rows[r]) {
			float w = entry.second;
			out.push_back({FRect(float2(rx, ry), float2(rx + w, ry + row_h)), entry.first.label,
						   entry.first.id, entry.first.active});
			rx += w + gap_x;
		}
	}
	return out;
}

template <class SP> static bool tryCanChoosePerk(const SP *sp, const string &perk_name) {
	if(!sp)
		return false;
	if constexpr(requires { sp->canChoosePerk(perk_name); })
		return sp->canChoosePerk(perk_name);
	else
		return true;
}

static vector<string> sortedPerksForPicker(const SinglePlayerMode *sp, const SoldierRPG *rpg) {
	(void)rpg;
	vector<string> eligible_list, other_list;
	for(const auto &pname : SinglePlayerMode::availablePerks()) {
		if(tryCanChoosePerk(sp, pname))
			eligible_list.push_back(pname);
		else
			other_list.push_back(pname);
	}
	eligible_list.insert(eligible_list.end(), other_list.begin(), other_list.end());
	return eligible_list;
}

static void loadMapLightsAndAmbients(Str map_name, LightingSystem &lighting,
									 audio::AmbientManager &ambient) {
	string mstr(map_name);
	if(mstr.empty())
		return;
	fs::path root = mapsRootDir();
	vector<fs::path> candidates;
	if(mstr.ends_with(".xml")) {
		candidates.push_back(root / mstr);
		candidates.push_back(root / (mstr.substr(0, mstr.size() - 4) + ".sp.xml"));
	} else if(mstr.ends_with(".mod")) {
		string base = mstr.substr(0, mstr.size() - 4);
		candidates.push_back(root / (base + ".xml"));
		candidates.push_back(root / (base + ".sp.xml"));
	} else {
		candidates.push_back(root / (mstr + ".xml"));
		candidates.push_back(root / (mstr + ".sp.xml"));
	}

	auto parseSection = [&](CXmlNode parent) {
		if(!parent)
			return;
		if(auto lnode = parent.child("lights")) {
			for(auto child = lnode.child("light"); child; child = child.sibling("light")) {
				float3 pos(0.0f, 0.0f, 0.0f);
				if(auto maybe_pos = child.maybeAttrib<float3>("pos"))
					pos = *maybe_pos;
				FColor col(1.0f, 0.92f, 0.78f, 1.0f);
				if(auto maybe_col = child.maybeAttrib<float4>("color"))
					col = FColor(maybe_col->x, maybe_col->y, maybe_col->z, maybe_col->w);
				else if(auto maybe_rgb = child.maybeAttrib<float3>("color"))
					col = FColor(maybe_rgb->x, maybe_rgb->y, maybe_rgb->z, 1.0f);
				float radius = max(1.0f, child.tryAttrib<float>("radius", 12.0f));
				float intensity = child.tryAttrib<float>("intensity", 1.0f);
				lighting.addStaticLight(pos, col, radius, intensity);
			}
		}
		if(auto anode = parent.child("ambient_emitters")) {
			for(auto child = anode.child(); child; child = child.sibling()) {
				Str cname = child.name();
				if(cname != "ambient_emitter" && cname != "emitter")
					continue;
				float3 pos(0.0f, 0.0f, 0.0f);
				if(auto maybe_pos = child.maybeAttrib<float3>("pos"))
					pos = *maybe_pos;
				float radius = max(1.0f, child.tryAttrib<float>("radius", 40.0f));
				float volume = clamp(child.tryAttrib<float>("volume", 0.6f), 0.0f, 1.0f);
				string sound = string(child.tryAttrib("sound", ""));
				if(!sound.empty())
					ambient.addEmitter(pos, radius, volume, sound);
			}
		}
	};

	std::error_code ec;
	for(const auto &path : candidates) {
		if(!fs::exists(path, ec) || !fs::is_regular_file(path, ec))
			continue;
		if(auto doc = XmlDocument::load(path.generic_string())) {
			parseSection(doc->child());
			if(auto lnode = doc->child("lights")) {
				for(auto child = lnode.child("light"); child; child = child.sibling("light")) {
					float3 pos(0.0f, 0.0f, 0.0f);
					if(auto maybe_pos = child.maybeAttrib<float3>("pos"))
						pos = *maybe_pos;
					FColor col(1.0f, 0.92f, 0.78f, 1.0f);
					if(auto maybe_col = child.maybeAttrib<float4>("color"))
						col = FColor(maybe_col->x, maybe_col->y, maybe_col->z, maybe_col->w);
					else if(auto maybe_rgb = child.maybeAttrib<float3>("color"))
						col = FColor(maybe_rgb->x, maybe_rgb->y, maybe_rgb->z, 1.0f);
					float radius = max(1.0f, child.tryAttrib<float>("radius", 12.0f));
					float intensity = child.tryAttrib<float>("intensity", 1.0f);
					lighting.addStaticLight(pos, col, radius, intensity);
				}
			}
			if(auto anode = doc->child("ambient_emitters")) {
				for(auto child = anode.child(); child; child = child.sibling()) {
					Str cname = child.name();
					if(cname != "ambient_emitter" && cname != "emitter")
						continue;
					float3 pos(0.0f, 0.0f, 0.0f);
					if(auto maybe_pos = child.maybeAttrib<float3>("pos"))
						pos = *maybe_pos;
					float radius = max(1.0f, child.tryAttrib<float>("radius", 40.0f));
					float volume = clamp(child.tryAttrib<float>("volume", 0.6f), 0.0f, 1.0f);
					string sound = string(child.tryAttrib("sound", ""));
					if(!sound.empty())
						ambient.addEmitter(pos, radius, volume, sound);
				}
			}
		}
	}
}

template <class SP> static string tryRestSquadOnWorldMap(SP *sp) {
	if(!sp)
		return {};
	if constexpr(requires { sp->restSquadOnWorldMap(); })
		return sp->restSquadOnWorldMap();
	else {
		sp->healSquad();
		return "Squad camped and rested. Health restored.";
	}
}

template <class SP>
static bool trySaveCampaignSlot(SP *sp, const string &slot, const string &map_name) {
	if(!sp)
		return false;
	if constexpr(requires { sp->saveCampaignSlot(slot, map_name); })
		return sp->saveCampaignSlot(slot, map_name);
	else
		return SP::saveCampaign(map_name);
}

template <class SP>
static bool tryLoadCampaignSlot(SP *sp, const string &slot, string &out_map) {
	if(!sp)
		return false;
	if constexpr(requires { sp->loadCampaignSlot(slot, out_map); })
		return sp->loadCampaignSlot(slot, out_map);
	else
		return SP::loadCampaign(out_map);
}

template <class SP> static std::map<string, string> tryListSaveSlotsInfo(const SP *sp) {
	std::map<string, string> out;
	if(!sp)
		return out;
	if constexpr(requires { sp->listSaveSlots(); }) {
		auto slots = sp->listSaveSlots();
		for(const auto &entry : slots) {
			using T = std::decay_t<decltype(entry)>;
			if constexpr(std::is_same_v<T, string>) {
				out[entry] = "Saved";
			} else if constexpr(requires {
									entry.first;
									entry.second;
								}) {
				out[string(entry.first)] = string(entry.second);
			} else if constexpr(requires {
									entry.name;
									entry.map;
								}) {
				out[string(entry.name)] = string(entry.map);
			} else if constexpr(requires {
									entry.slot;
									entry.map;
								}) {
				out[string(entry.slot)] = string(entry.map);
			}
		}
	}
	return out;
}

static int findWorldMapPageForMap(Str map_name) {
	for(int p = 0; p < s_world_map_pages_count; p++) {
		for(int i = 0; i < s_world_map_nodes_per_page; i++) {
			if(mapNamesMatch(map_name, s_world_map_pages[p][i].map_file))
				return p;
		}
	}
	return 0;
}

static int findCurrentWorldMapNode(Str map_name, int page) {
	int p = clamp(page, 0, s_world_map_pages_count - 1);
	for(int i = 0; i < s_world_map_nodes_per_page; i++) {
		if(mapNamesMatch(map_name, s_world_map_pages[p][i].map_file))
			return i;
	}
	return 0;
}

static string missionDisplayTitle(Str map_name) {
	for(int p = 0; p < s_world_map_pages_count; p++) {
		for(int i = 0; i < s_world_map_nodes_per_page; i++) {
			const auto &node = s_world_map_pages[p][i];
			if(mapNamesMatch(map_name, node.map_file))
				return stdFormat("%s - %s", node.subtitle, node.name);
		}
	}
	return stdFormat("Mission Briefing - %s", string(map_name).c_str());
}

static int itemSellPrice(ItemType type) {
	switch(type) {
	case ItemType::weapon:
		return 200;
	case ItemType::armour:
		return 250;
	case ItemType::ammo:
		return 50;
	default:
		return 50;
	}
}

template <class T> static T *asPtr(T *p) { return p; }
template <class T> static T *asPtr(T &r) { return &r; }
template <class T> static const T *asPtr(const T *p) { return p; }
template <class T> static const T *asPtr(const T &r) { return &r; }

static string formatRank(const string &rank) { return rank.empty() ? "Initiate" : rank; }
static string formatRank(int rank) {
	static const char *s_ranks[] = {"Initiate", "Apprentice", "Junior Knight", "Knight",
									"Senior Knight", "Paladin", "Senior Paladin", "General"};
	return s_ranks[clamp(rank, 0, 7)];
}

static int recruitMinRankToBrotherhoodIdx(int min_rank_idx) {
	static constexpr int kTierToRankIdx[6] = {0, 1, 2, 4, 7, 10};
	return kTierToRankIdx[clamp(min_rank_idx, 0, 5)];
}

static const char *recruitMinRankName(int min_rank_idx) {
	static const char *kTierRankNames[6] = {"Initiate", "Apprentice", "Squire",
											"Knight",   "Paladin",    "Elder"};
	return kTierRankNames[clamp(min_rank_idx, 0, 5)];
}

static const char *aimZoneName(int zone) {
	switch(zone) {
	case 1:
		return "Head";
	case 2:
		return "Eyes";
	case 3:
		return "Arms";
	case 4:
		return "Legs";
	case 5:
		return "Groin";
	default:
		return "Torso";
	}
}

static const char *aimZoneShort(int zone) {
	switch(zone) {
	case 1:
		return "HEAD";
	case 2:
		return "EYES";
	case 3:
		return "ARMS";
	case 4:
		return "LEGS";
	case 5:
		return "GROIN";
	default:
		return "";
	}
}

static const char *aimZoneDetail(int zone) {
	switch(zone) {
	case 1:
		return "Head (+50% dmg, -20% hit)";
	case 2:
		return "Eyes (+80% dmg, -35% hit)";
	case 3:
		return "Arms (-15% hit)";
	case 4:
		return "Legs (-15% hit)";
	case 5:
		return "Groin (+30% dmg, -20% hit)";
	default:
		return "Torso (Standard)";
	}
}

static string toLowerCopy(const string &s) {
	string out = s;
	for(char &c : out)
		c = (char)std::tolower((unsigned char)c);
	return out;
}

static vector<string> discoverRandomEncounterMaps() {
	vector<string> out;
	for(const auto &m : discoverMaps()) {
		string low = toLowerCopy(m);
		size_t slash = low.rfind('/');
		string base = slash == string::npos ? low : low.substr(slash + 1);
		if(base.starts_with("missiony") || base.starts_with("missionz"))
			out.push_back(m);
	}
	return out;
}

static string findBriefingVoiceoverPath(Str map_name) {
	string name(map_name);
	string stem = mapStem(name);
	string low_stem = toLowerCopy(stem);
	vector<string> candidates;

	if(low_stem == "tut1") {
		candidates = {
			"music/locale/missions/tutorial1/Tutorial1_Brief.mp3",
			"music/locale/missions/tutorial1/tutorial1_brief.mp3",
			"music/locale/missions/tutorial1/Tut1_Brief.mp3",
		};
	} else if(low_stem == "tut2a" || low_stem == "tut2b" || low_stem == "tut2c") {
		string cap = low_stem;
		cap[0] = (char)std::toupper((unsigned char)cap[0]);
		candidates = {
			"music/locale/missions/tutorial2/" + cap + "_Brief.mp3",
			"music/locale/missions/tutorial2/" + low_stem + "_brief.mp3",
		};
	} else if(low_stem.starts_with("mission")) {
		string cap = low_stem;
		cap[0] = (char)std::toupper((unsigned char)cap[0]);
		candidates = {
			"music/locale/missions/core/" + cap + "_Brief.mp3",
			"music/locale/missions/core/" + low_stem + "_brief.mp3",
			"music/locale/missions/" + low_stem + "/" + cap + "_Brief.mp3",
			"music/locale/missions/" + low_stem + "/" + low_stem + "_brief.mp3",
		};
	}

	std::error_code ec;
	vector<fs::path> data_roots = {fs::path(ResManager::instance().dataPath()), fs::path("data")};
	for(const auto &root : data_roots) {
		for(const auto &rel : candidates) {
			fs::path full = root / rel;
			if(fs::exists(full, ec) && fs::is_regular_file(full, ec))
				return full.generic_string();
		}
	}

	// Fallback: case-insensitive scan under music/locale/missions/ for matching stem + "brief"
	string needle = low_stem == "tut1" ? "tutorial1" : low_stem;
	if(!needle.empty()) {
		for(const auto &root : data_roots) {
			fs::path dir = root / "music" / "locale" / "missions";
			if(!fs::exists(dir, ec) || !fs::is_directory(dir, ec))
				continue;
			for(fs::recursive_directory_iterator it(dir, ec), end; it != end && !ec;
				it.increment(ec)) {
				if(!it->is_regular_file(ec))
					continue;
				string fname = toLowerCopy(it->path().filename().string());
				if(fname.ends_with(".mp3") && fname.find("brief") != string::npos &&
				   (fname.find(needle) != string::npos || fname.find(low_stem) != string::npos)) {
					return it->path().generic_string();
				}
			}
		}
	}
	return "";
}

struct TopBarItem {
	FRect rect;
	string label;
	int action_id; // 0=map, 1=recruit, 2=merchant, 3=medic, 4=briefing, -1=scrip badge
};

static vector<TopBarItem> layoutBunkerTopBar(float2 vp_size, const Font &font, int scrip,
											 bool has_squad_bar) {
	vector<pair<string, int>> specs = {
		{"[M] World Map", 0},
		{"[B] Recruit", 1},
		{"[K] Merchant", 2},
		{"[N] Medic", 3},
		{"[J] Briefing", 4},
		{stdFormat("Scrip: %d", scrip), -1},
	};
	float pad_x = 10.0f, pad_y = 5.0f, gap = 6.0f;
	float total_w = 0.0f;
	vector<float2> sizes;
	sizes.reserve(specs.size());
	for(const auto &s : specs) {
		float2 sz = float2(font.evalExtents(s.first).size());
		sizes.push_back(sz);
		total_w += sz.x + pad_x * 2.0f;
	}
	total_w += gap * float((int)specs.size() - 1);

	float x = max(12.0f, (vp_size.x - total_w) * 0.5f);
	float y = has_squad_bar ? 46.0f : 12.0f;

	vector<TopBarItem> out;
	out.reserve(specs.size());
	for(size_t i = 0; i < specs.size(); i++) {
		float w = sizes[i].x + pad_x * 2.0f;
		float h = sizes[i].y + pad_y * 2.0f;
		out.push_back({FRect(float2(x, y), float2(x + w, y + h)), specs[i].first, specs[i].second});
		x += w + gap;
	}
	return out;
}

void Controller::setProfilerStats(string stats) { s_profiler_stats = std::move(stats); }

Controller::Controller(GfxDevice &gfx_device, PWorld world, bool debug_info)
	: m_gfx_device(gfx_device), m_world(world), m_viewer(world), m_view_pos(0, 0),
	  m_last_mouse_pos(-1, -1), m_time_multiplier(1.0), m_debug_ai(false), m_debug_navi(false),
	  m_show_debug_info(debug_info), m_peek_occluders(false), m_cursor_mode(CursorMode::none),
	  m_show_cursor_hit_chance(false), m_cursor_hit_chance(0.0f),
	  m_screen_ray(float3(), float3(0, 0, 1)), m_is_exiting(0), m_god_mode(false),
	  m_hud_cycle_step(0), m_config("game") {
	DASSERT(world);
	m_game_mode = m_world->gameMode();
	ASSERT(m_game_mode);
	m_ground_decals.clear();
	m_known_dead_actors.clear();
	m_known_impacts.clear();
	m_keybind_revision = hud::HudOptions::keybindRevision();
	audio::setUnits(16.0f);
	m_lighting.clear();
	m_lighting.setTimeOfDay(singlePlayerMode() ? SinglePlayerMode::campaignState().campaign_hours : 12);
	m_ambient.clear();
	loadMapLightsAndAmbients(m_world->mapName(), m_lighting, m_ambient);
	if(m_ambient.emitterCount() == 0) {
		int2 map_dims = m_world->tileMap().dimensions();
		float3 map_center(float(map_dims.x) * 0.5f, 0.0f, float(map_dims.y) * 0.5f);
		string amb_path = isBunkerMap() ? "sounds/ambient/bunker_hum.wav" :
										  "sounds/ambient/wasteland_wind.wav";
		m_ambient.addEmitter(map_center, max(120.0f, float(max(map_dims.x, map_dims.y))), 0.45f,
							 amb_path);
	}
	for(int n = 0; n < m_world->entityCount(); n++) {
		if(const Actor *a = m_world->refEntity<Actor>(n); a && (a->isDead() || a->isDying()))
			m_known_dead_actors.insert(n);
	}
	int2 resolution = m_gfx_device.window_ref->size();
	m_last_viewport_size = resolution;
	m_console = std::make_shared<hud::HudConsole>(resolution);
	m_hud = std::make_shared<hud::Hud>(world, resolution);
	m_target_info = make_shared<hud::HudTargetInfo>(FRect(target_info_size));
	m_target_info->setVisible(false, false);
	m_world_map_tex = res::getGuiTexture("back/WorldMap");
	{
		std::error_code ec;
		vector<fs::path> terrain_candidates = {
			fs::path(ResManager::instance().dataPath()) / "gui" / "back" / "bos.png",
			fs::path("data/gui/back/bos.png"),
		};
		for(const auto &cand : terrain_candidates) {
			if(!fs::exists(cand, ec) || !fs::is_regular_file(cand, ec))
				continue;
			auto img = fwk::Image::load(cand.generic_string());
			if(img && m_gfx_device.device_ref) {
				auto vk_img = VulkanImage::createAndUpload(*m_gfx_device.device_ref, *img);
				if(vk_img) {
					m_world_terrain_tex = VulkanImageView::create(*vk_img);
					if(m_world_terrain_tex)
						break;
				}
			}
		}
	}

	m_game_mode = m_world->gameMode();
	ASSERT(m_game_mode);
	m_viewer.setRoofCutaway(true);
	updatePC();

	centerCameraOnPC();
	m_last_look_at = float3(0, 0, 0);

	if(m_world->isClient())
		m_hud->showLayer(hud::layer_character);

	if(singlePlayerMode()) {
		m_fow_enabled = true;
		initFogOfWar();
		updateFogOfWar();
		loadLocaleStrings();
		Str map_name = m_world->mapName();
		if(map_name == "tut1.xml") {
			showDialogue(
				"Tutorial 1 - Basic Training",
				lookupLocale("MISSION_TUTORIAL1_BRIEF",
							 "Welcome to Brotherhood of Steel Basic Training. Move through the "
							 "training rooms, practice shooting targets, and speak to Paladin "
							 "Ziskele before stepping into the Exit Grid."));
			tryPlayBriefingVoiceover(map_name);
		} else if(map_name == "tut2a.xml") {
			showDialogue(
				"Tutorial 2A - Squad Combat",
				lookupLocale("MISSION_TUT2A_BRIEF",
							 "Eliminate all hostile targets using your squad. Press 1-6 to select "
							 "squad members, 0 to command all, and P for Tactical Pause."));
			tryPlayBriefingVoiceover(map_name);
		} else if(map_name == "tut2b.xml") {
			showDialogue(
				"Tutorial 2B - Tactical Maneuvers",
				lookupLocale("MISSION_TUT2B_BRIEF",
							 "Use tactical positioning, stances (Q/A/Z), and squad coordination to "
							 "neutralize all hostiles."));
			tryPlayBriefingVoiceover(map_name);
		} else if(map_name == "tut2c.xml") {
			showDialogue(
				"Tutorial 2C - Combined Arms",
				lookupLocale("MISSION_TUT2C_BRIEF",
							 "Eliminate all enemy forces to complete tactical training and report "
							 "to Bunker Alpha."));
			tryPlayBriefingVoiceover(map_name);
		} else if(mapStem(map_name).starts_with("mission")) {
			string title = missionDisplayTitle(map_name);
			string fallback = stdFormat(
				"%s\n\nObjective: Neutralize all hostile forces in the sector and reach the Exit "
				"Grid to return to your Brotherhood Bunker.\n\nControls: [U] Use Stimpak | [P] "
				"Tactical Pause | [F2] Combat Mode | [Y] Aim Zone | [X] Sneak | [W] Overwatch | "
				"[G] Grenade | [E] Interact | [L] Char Sheet | [M] World Map | [F9/F10] Save/Load",
				title.c_str());
			showDialogue(title, lookupLocaleContaining("BRIEF", fallback));
			tryPlayBriefingVoiceover(map_name);
		}
	}
}

Controller::~Controller() {
	m_video_player.close();
	stopVoiceover();
	stopBackgroundMusic(0.4f);
}

double Controller::timeMultiplier() const {
	const auto *sp = singlePlayerMode();
	if(m_tactical_pause || m_dialogue_open || m_hub_modal != HubModal::none ||
	   m_video_player.isPlaying() || (sp && (sp->isDebriefPending() || sp->isMissionFailed())) ||
	   (m_hud && m_hud->selectedLayer() == hud::layer_options))
		return 0.0;
	return m_time_multiplier;
}

string Controller::consumeRequestedMap() {
	string out = std::move(m_requested_map);
	m_requested_map.clear();
	return out;
}

bool Controller::consumeSkipSyncOnMapSwitch() {
	bool out = m_skip_sync_on_map_switch;
	m_skip_sync_on_map_switch = false;
	return out;
}

void Controller::healActor(Actor *actor) {
	if(!actor || actor->isDead())
		return;
	int max_hp = int(actor->proto().actor->hit_points);
	int missing = max_hp - actor->hitPoints();
	if(missing > 0) {
		float damage_res =
			clamp(1.0f - actor->inventory().armour().proto().damage_resistance, 0.01f, 1.0f);
		float heal_damage = -(float(missing) + 0.5f) / damage_res;
		actor->onImpact(DamageType::laser, heal_damage, float3(0, 0, 0), actor->ref());
		if(actor->currentOrder() == OrderTypeId::get_hit)
			actor->setOrder(POrder(new IdleOrder()), true);
	}
}

void Controller::trySwapActiveWeapon(Actor *actor) {
	if(!actor)
		return;
	auto *sp = singlePlayerMode();
	float swap_ap_cost = 0.0f;
	if(sp) {
		const SoldierRPG *rpg = sp->soldierRPGForEntity(actor->ref());
		CombatMode cm = sp->combatMode();
		if(cm == CombatMode::turn_based || cm == CombatMode::itb) {
			swap_ap_cost = 2.0f;
			if(rpg) {
				for(const auto &perk : rpg->perks) {
					if(perk == "Quick Pockets") {
						swap_ap_cost = 1.0f;
						break;
					}
				}
			}
			if(rpg && rpg->ap < swap_ap_cost) {
				showHudNotification(
					stdFormat("Not enough AP to swap weapon (%.0f AP)", swap_ap_cost));
				return;
			}
		}
	}
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	if(inv.swapWeapons()) {
		if(sp && swap_ap_cost > 0.0f)
			sp->spendAP(swap_ap_cost, false);
		const Weapon &w = inv.weapon();
		string wname = w.name().empty() ? w.id() : w.name();
		showHudNotification(stdFormat("Swapped weapon: %s", wname.c_str()));
	} else {
		showHudNotification("No secondary weapon available in inventory");
	}
}

void Controller::cycleMap(int delta) {
	if(m_world->mode() != World::Mode::single_player) {
		printf("Map switching is only available in single player mode\n");
		return;
	}
	auto maps = discoverMaps();
	if(maps.empty()) {
		printf("No maps found under data/maps/\n");
		return;
	}
	string current = m_world->mapName();
	int cur_idx = -1;
	for(int i = 0; i < (int)maps.size(); i++) {
		if(maps[i] == current) {
			cur_idx = i;
			break;
		}
	}
	int next_idx = cur_idx >= 0 ? (cur_idx + delta + (int)maps.size()) % (int)maps.size() :
								  (delta >= 0 ? 0 : (int)maps.size() - 1);
	m_requested_map = maps[next_idx];
	printf("Switching to map [%d/%d]: %s\n", next_idx, (int)maps.size(), m_requested_map.c_str());
}

void Controller::cycleHudLayer() {
	static const int s_cycle_layers[] = {hud::layer_inventory, hud::layer_character,
										 hud::layer_class, hud::layer_options, hud::layer_none};
	static const int s_cycle_count = (int)(sizeof(s_cycle_layers) / sizeof(s_cycle_layers[0]));
	int layer = s_cycle_layers[m_hud_cycle_step % s_cycle_count];
	m_hud_cycle_step = (m_hud_cycle_step + 1) % s_cycle_count;
	m_hud->showLayer(layer);
}

void Controller::centerCameraOnPC() {
	if(const Actor *actor = getActor()) {
		int2 resolution = m_gfx_device.window_ref->size();
		m_view_pos = int2(worldToScreen(actor->pos())) - resolution / 2;
	}
}

SinglePlayerMode *Controller::singlePlayerMode() const {
	return dynamic_cast<SinglePlayerMode *>(m_game_mode);
}

bool Controller::isBunkerMap() const {
	return singlePlayerMode() != nullptr && string(m_world->mapName()).starts_with("bunker");
}

void Controller::openHubModal(HubModal modal) {
	if(!singlePlayerMode())
		return;
	m_dialogue_open = false;
	m_drag_selecting = false;
	m_cc_editing_name = false;
	m_hub_modal = modal;
	m_modal_status.clear();
	if(modal != HubModal::encounter_prompt) {
		m_travel_active = false;
		m_travel_encounter_checked = false;
		m_travel_progress = 0.0f;
	}
	if(modal == HubModal::recruit) {
		m_recruit_scroll = 0;
	}
	if(modal == HubModal::char_sheet) {
		m_perk_scroll = 0;
	}
	if(modal == HubModal::char_create) {
		m_trait_scroll = 0;
	}
	if(modal == HubModal::merchant) {
		m_merchant_sell_mode = false;
		m_merchant_buy_scroll = 0;
		m_merchant_sell_scroll = 0;
		m_barter.clearOffers();
	}
	if(modal == HubModal::loot_transfer) {
		s_loot_left_scroll = 0;
		s_loot_right_scroll = 0;
	}
	if(modal == HubModal::world_map) {
		m_world_map_page = findWorldMapPageForMap(m_world->mapName());
		int cur_idx = findCurrentWorldMapNode(m_world->mapName(), m_world_map_page);
		const auto &node = s_world_map_pages[m_world_map_page][cur_idx];
		m_free_roam_pos = float2(clamp(node.nx, 0.05f, 0.75f), clamp(node.ny, 0.08f, 0.92f));
		m_free_roam_target = m_free_roam_pos;
		m_free_roam_enc_dist = 0.0f;
		m_free_roam_near_node = cur_idx;
		revealWorldFogAround(m_world_map_page, m_free_roam_pos);
		const auto &state = SinglePlayerMode::campaignState();
		for(int i = 0; i < s_world_map_nodes_per_page; i++) {
			if(isMissionCompleted(state.completed_missions,
								  s_world_map_pages[m_world_map_page][i].map_file)) {
				revealWorldFogAround(m_world_map_page,
									 float2(s_world_map_pages[m_world_map_page][i].nx,
											s_world_map_pages[m_world_map_page][i].ny));
			}
		}
	}
	if(modal == HubModal::char_create) {
		auto *sp = singlePlayerMode();
		m_cc_name = (sp && sp->pcAt(0)) ? sp->pcAt(0)->character().name() : string("Rex");
		if(m_cc_name.empty())
			m_cc_name = "Rex";
		if(sp) {
			const auto &rpg = sp->soldierRPG(m_cc_name);
			int base_s = rpg.str;
			int base_p = rpg.per;
			int base_e = rpg.end;
			int base_c = rpg.cha;
			int base_i = rpg.intel;
			int base_a = rpg.agi;
			int base_l = rpg.lck;
			for(const auto &tr : rpg.traits) {
				if(tr == "Gifted") {
					base_s--;
					base_p--;
					base_e--;
					base_c--;
					base_i--;
					base_a--;
					base_l--;
				} else if(tr == "Bruiser") {
					base_s -= 2;
				} else if(tr == "Small Frame") {
					base_a -= 1;
				} else if(tr == "Vat Skin") {
					base_p += 1;
					base_c += 1;
				} else if(tr == "Tech Wizard") {
					base_p += 1;
				} else if(tr == "Domesticated") {
					base_i -= 2;
					base_c -= 2;
				}
			}
			m_cc_special[0] = clamp(base_s, 1, 10);
			m_cc_special[1] = clamp(base_p, 1, 10);
			m_cc_special[2] = clamp(base_e, 1, 10);
			m_cc_special[3] = clamp(base_c, 1, 10);
			m_cc_special[4] = clamp(base_i, 1, 10);
			m_cc_special[5] = clamp(base_a, 1, 10);
			m_cc_special[6] = clamp(base_l, 1, 10);
		}
		int sum = 0;
		for(int s : m_cc_special)
			sum += s;
		while(sum > 40) {
			int best = 0;
			for(int i = 1; i < 7; i++) {
				if(m_cc_special[i] > m_cc_special[best])
					best = i;
			}
			if(m_cc_special[best] <= 1)
				break;
			m_cc_special[best]--;
			sum--;
		}
		m_cc_tags[0] = 0;
		m_cc_tags[1] = 4;
		m_cc_tags[2] = 8;
		m_cc_tag_cursor = 0;
	}
}

void Controller::closeHubModal() {
	m_hub_modal = HubModal::none;
	m_cc_editing_name = false;
	m_modal_status.clear();
	m_travel_active = false;
	m_travel_encounter_checked = false;
	m_travel_progress = 0.0f;
	m_travel_target_map.clear();
	m_encounter_map.clear();
	m_loot_target_ref = EntityRef();
	m_loot_left_focus = false;
	m_trunk_left_focus = false;
	m_trunk_left_scroll = 0;
	m_trunk_right_scroll = 0;
}

void Controller::triggerBunkerMedic() {
	if(auto *sp = singlePlayerMode())
		sp->healSquad();
	showDialogue("Bunker Medic", "Squad patched up and cleared for duty, Initiate.");
}

void Controller::triggerBunkerBriefing() {
	int tier = currentBunkerTier(m_world->mapName());
	string officer, text;
	nextUncompletedMissionBriefing(SinglePlayerMode::campaignState(), tier, officer, text);
	showDialogue(std::move(officer), std::move(text));
}

bool Controller::handleBunkerTopBarClick(float2 pos) {
	if(!isBunkerMap())
		return false;
	auto *sp = singlePlayerMode();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(m_gfx_device.window_ref->size());
	auto items = layoutBunkerTopBar(vp_size, font, SinglePlayerMode::campaignState().scrip,
									sp && sp->pcCount() > 1);
	for(const auto &item : items) {
		if(item.action_id >= 0 && pointInRect(pos, item.rect)) {
			switch(item.action_id) {
			case 0:
				openHubModal(HubModal::world_map);
				break;
			case 1:
				openHubModal(HubModal::recruit);
				break;
			case 2:
				openHubModal(HubModal::merchant);
				break;
			case 3:
				triggerBunkerMedic();
				break;
			case 4:
				triggerBunkerBriefing();
				break;
			}
			return true;
		}
	}
	return false;
}

void Controller::handleHubModalInput(const InputEvent &event) {
	if(event.keyDown('`') || event.keyDown('~') || event.keyDown(InputKey::f1)) {
		m_console->setVisible(m_console->isVisible() ^ 1);
		return;
	}
	if(event.keyDown(InputKey::esc)) {
		if(m_hub_modal == HubModal::char_create && m_cc_editing_name) {
			m_cc_editing_name = false;
			if(m_cc_name.empty())
				m_cc_name = "Rex";
			m_modal_status.clear();
			return;
		}
		if(m_hub_modal == HubModal::encounter_prompt) {
			// Do not allow free auto-evasion on ESC; player must choose [1] Engage or [2] Evade
			return;
		}
		closeHubModal();
		return;
	}

	auto *sp = singlePlayerMode();
	if(!sp) {
		closeHubModal();
		return;
	}
	auto &state = SinglePlayerMode::campaignState();
	float2 vp_size = float2(m_gfx_device.window_ref->size());

	if(m_hub_modal == HubModal::recruit) {
		constexpr int rows_per_page = 6;
		int bunker_tier = clamp(currentBunkerTier(m_world->mapName()) + state.recruit_pool_tier, 1, 5);
		const auto &recruits = BunkerRoster::allRecruits();
		int max_scroll = max(0, (int)recruits.size() - rows_per_page);
		m_recruit_scroll = clamp(m_recruit_scroll, 0, max_scroll);

		if(event.keyDown(InputKey::pageup) || event.keyDown(InputKey::left)) {
			m_recruit_scroll = max(0, m_recruit_scroll - rows_per_page);
			return;
		}
		if(event.keyDown(InputKey::pagedown) || event.keyDown(InputKey::right)) {
			m_recruit_scroll = min(max_scroll, m_recruit_scroll + rows_per_page);
			return;
		}
		if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
			int delta = event.mouseWheel() > 0 ? -3 : 3;
			m_recruit_scroll = clamp(m_recruit_scroll + delta, 0, max_scroll);
			return;
		}

		auto toggleRecruit = [&](int idx) {
			if(idx < 0 || idx >= (int)recruits.size())
				return;
			const auto &rec = recruits[idx];
			bool in_squad = std::find(state.squad_roster.begin(), state.squad_roster.end(),
									  rec.name) != state.squad_roster.end();
			if(in_squad) {
				if(sp->dismissMember(rec.name)) {
					updatePC();
					m_modal_status = stdFormat("Dismissed %s from squad.", rec.name.c_str());
				}
			} else {
				if(rec.min_bunker > bunker_tier && !state.unlock_all_missions) {
					m_modal_status = stdFormat("%s requires %s or higher.", rec.name.c_str(),
											   bunkerNameForTier(rec.min_bunker));
					return;
				}
				int req_rank_idx = recruitMinRankToBrotherhoodIdx(rec.min_rank_idx);
				if(req_rank_idx > sp->brotherhoodRankIndex() && !state.unlock_all_missions) {
					m_modal_status = stdFormat("%s requires rank %s or higher.", rec.name.c_str(),
											   recruitMinRankName(rec.min_rank_idx));
					return;
				}
				bool rehired = state.hired_recruits.count(rec.name) > 0;
				int final_cost = rehired ? 0 : sp->recruitCost(rec.cost);
				if(sp->pcCount() >= 6) {
					m_modal_status = "Squad is full (6/6).";
				} else if(state.scrip < final_cost) {
					m_modal_status = "Insufficient scrip.";
				} else if(sp->recruitMember(rec.name, final_cost, rec.actor_proto)) {
					updatePC();
					m_modal_status =
						final_cost > 0 ?
							stdFormat("Recruited %s (%s) for %d scrip!", rec.name.c_str(),
									  rec.race.c_str(), final_cost) :
						rehired ?
							stdFormat("Re-hired %s (%s) for free!", rec.name.c_str(),
									  rec.race.c_str()) :
							stdFormat("Recruited %s (%s)!", rec.name.c_str(), rec.race.c_str());
				}
			}
		};

		for(int i = 0; i < rows_per_page; i++) {
			if(event.keyDown('1' + i)) {
				toggleRecruit(m_recruit_scroll + i);
				return;
			}
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 700.0f, 490.0f);
			float nav_y = panel.ey() - 72.0f;
			FRect btn_prev(float2(panel.x() + 20.0f, nav_y),
						   float2(panel.x() + 110.0f, nav_y + 26.0f));
			FRect btn_next(float2(panel.ex() - 110.0f, nav_y),
						   float2(panel.ex() - 20.0f, nav_y + 26.0f));
			if(pointInRect(mpos, btn_prev)) {
				m_recruit_scroll = max(0, m_recruit_scroll - rows_per_page);
				return;
			}
			if(pointInRect(mpos, btn_next)) {
				m_recruit_scroll = min(max_scroll, m_recruit_scroll + rows_per_page);
				return;
			}

			float row_y = panel.y() + 74.0f;
			float row_h = 48.0f;
			for(int i = 0; i < rows_per_page; i++) {
				FRect row(float2(panel.x() + 20.0f, row_y + i * (row_h + 6.0f)),
						  float2(panel.ex() - 20.0f, row_y + i * (row_h + 6.0f) + row_h));
				if(pointInRect(mpos, row)) {
					toggleRecruit(m_recruit_scroll + i);
					return;
				}
			}
		}
	} else if(m_hub_modal == HubModal::merchant) {
		constexpr int rows_per_page = 5;
		int base_bunker_tier = currentBunkerTier(m_world->mapName());
		auto stock = BunkerRoster::buildQuartermasterStock(
			base_bunker_tier, state.quartermaster_tier, sp->unlockedQuartermasterItems());
		Actor *actor = getActor();
		int inv_size = (actor && !actor->isDead()) ? actor->inventory().size() : 0;
		int max_buy_scroll = max(0, (int)stock.size() - rows_per_page);
		int max_sell_scroll = max(0, inv_size - rows_per_page);
		m_merchant_buy_scroll = clamp(m_merchant_buy_scroll, 0, max_buy_scroll);
		m_merchant_sell_scroll = clamp(m_merchant_sell_scroll, 0, max_sell_scroll);

		auto computeStockPrice = [&](const auto &item_def) -> int {
			int buy_price = 0;
			ProtoIndex pidx = findProto(item_def.proto_id, item_def.proto_type);
			if(pidx.isValid()) {
				buy_price = sp->itemBuyPrice(Item(pidx));
				if(buy_price > 0 && item_def.proto_type == ProtoId::ammo && item_def.count > 1)
					buy_price *= max(1, item_def.count / 10);
			}
			if(buy_price <= 0)
				buy_price = sp->barterBuyPrice(defaultStockFallbackCost(item_def.proto_type));
			return buy_price;
		};

		auto computeInvSellPrice = [&](const ActorInventory::Entry &entry) -> int {
			int price = sp->itemSellPrice(entry.item);
			if(price <= 0)
				price = sp->barterSellPrice(itemSellPrice(entry.item.type()));
			if(entry.item.type() == ItemType::ammo && entry.count > 1)
				price *= max(1, entry.count / 10);
			return price;
		};

		auto stageTraderItem = [&](int stock_idx) {
			if(stock_idx < 0 || stock_idx >= (int)stock.size())
				return;
			const auto &item_def = stock[stock_idx];
			hud::BarterOfferEntry oe;
			oe.label = item_def.label;
			oe.proto_id = item_def.proto_id;
			oe.proto_type = item_def.proto_type;
			oe.count = item_def.count;
			oe.unit_value = computeStockPrice(item_def);
			oe.source_index = stock_idx;
			m_barter.addTraderOffer(oe);
			m_modal_status = stdFormat("Staged trader item: %s (%d Sc)", item_def.label.c_str(),
									   oe.unit_value);
		};

		auto stagePlayerItem = [&](int inv_idx) {
			if(!actor || actor->isDead())
				return;
			const auto &inv = actor->inventory();
			if(inv_idx < 0 || inv_idx >= inv.size())
				return;
			const auto &entry = inv[inv_idx];
			hud::BarterOfferEntry oe;
			oe.label = entry.item.name().empty() ? entry.item.id() : entry.item.name();
			oe.proto_id = entry.item.id();
			oe.proto_type = entry.item.proto().protoId();
			oe.count = entry.item.type() == ItemType::ammo ? entry.count : 1;
			oe.unit_value = computeInvSellPrice(entry);
			oe.source_index = inv_idx;
			m_barter.addPlayerOffer(oe);
			m_modal_status =
				stdFormat("Staged player offer: %s (+%d Sc)", oe.label.c_str(), oe.unit_value);
		};

		auto confirmBarterTrade = [&]() {
			if(!m_barter.hasOffers()) {
				m_modal_status = "No items staged on the barter table.";
				return;
			}
			if(!actor || actor->isDead()) {
				m_modal_status = "No living active squad member.";
				return;
			}
			int net = m_barter.netBalance();
			if(net < 0 && state.scrip < -net) {
				m_modal_status =
					stdFormat("Need %d more Scrip to balance trade.", -net - state.scrip);
				return;
			}
			auto &inv = const_cast<ActorInventory &>(actor->inventory());
			if(inv.size() + (int)m_barter.trader_offer.size() >= Inventory::max_entries) {
				m_modal_status = "Inventory full: cannot fit all traded items.";
				return;
			}
			// Remove player offered items from highest index down to keep indices valid.
			vector<hud::BarterOfferEntry> sorted_player = m_barter.player_offer;
			std::sort(sorted_player.begin(), sorted_player.end(),
					  [](const hud::BarterOfferEntry &a, const hud::BarterOfferEntry &b) {
						  return a.source_index > b.source_index;
					  });
			for(const auto &po : sorted_player) {
				if(po.source_index >= 0 && po.source_index < inv.size())
					inv.remove(po.source_index, po.count);
			}
			int added = 0;
			for(const auto &to : m_barter.trader_offer) {
				ProtoIndex pidx = findProto(to.proto_id, to.proto_type);
				if(pidx.isValid() && inv.add(Item(pidx), to.count) != -1)
					added++;
			}
			state.scrip += net;
			m_barter.clearOffers();
			m_merchant_sell_scroll =
				clamp(m_merchant_sell_scroll, 0, max(0, inv.size() - rows_per_page));
			m_modal_status = stdFormat("Balanced trade complete! (%d received, Net: %+d Scrip)",
									   added, net);
		};

		if(event.keyDown(InputKey::tab)) {
			m_merchant_sell_mode = !m_merchant_sell_mode;
			m_modal_status.clear();
			return;
		}
		if(event.keyDown(InputKey::enter)) {
			confirmBarterTrade();
			return;
		}
		if(event.keyDown('c')) {
			m_barter.clearOffers();
			m_modal_status = "Cleared barter offer tables.";
			return;
		}
		if(event.keyDown(InputKey::space)) {
			if(!m_merchant_sell_mode)
				stageTraderItem(m_merchant_buy_scroll);
			else
				stagePlayerItem(m_merchant_sell_scroll);
			return;
		}
		if(event.keyDown(InputKey::pageup)) {
			if(!m_merchant_sell_mode)
				m_merchant_buy_scroll = max(0, m_merchant_buy_scroll - rows_per_page);
			else
				m_merchant_sell_scroll = max(0, m_merchant_sell_scroll - rows_per_page);
			return;
		}
		if(event.keyDown(InputKey::pagedown)) {
			if(!m_merchant_sell_mode)
				m_merchant_buy_scroll = min(max_buy_scroll, m_merchant_buy_scroll + rows_per_page);
			else
				m_merchant_sell_scroll =
					min(max_sell_scroll, m_merchant_sell_scroll + rows_per_page);
			return;
		}
		if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
			int delta = event.mouseWheel() > 0 ? -2 : 2;
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 860.0f, 580.0f);
			if(mpos.x < panel.center().x)
				m_merchant_buy_scroll = clamp(m_merchant_buy_scroll + delta, 0, max_buy_scroll);
			else
				m_merchant_sell_scroll = clamp(m_merchant_sell_scroll + delta, 0, max_sell_scroll);
			return;
		}

		auto buyStockItem = [&](int stock_idx) {
			if(!actor || actor->isDead()) {
				m_modal_status = "No living active squad member.";
				return;
			}
			if(stock_idx < 0 || stock_idx >= (int)stock.size())
				return;
			const auto &item_def = stock[stock_idx];
			ProtoIndex pidx = findProto(item_def.proto_id, item_def.proto_type);
			if(!pidx.isValid()) {
				m_modal_status = stdFormat("Item unavailable: %s", item_def.label.c_str());
				return;
			}
			Item item(pidx);
			int buy_price = computeStockPrice(item_def);
			if(state.scrip < buy_price) {
				m_modal_status = "Insufficient scrip.";
				return;
			}
			auto &inv = const_cast<ActorInventory &>(actor->inventory());
			if(inv.add(item, item_def.count) == -1) {
				m_modal_status = "Inventory full.";
				return;
			}
			state.scrip -= buy_price;
			m_modal_status =
				stdFormat("Purchased %s for %d scrip!", item_def.label.c_str(), buy_price);
		};

		auto sellInvItem = [&](int inv_idx) {
			if(!actor || actor->isDead()) {
				m_modal_status = "No living active squad member.";
				return;
			}
			auto &inv = const_cast<ActorInventory &>(actor->inventory());
			if(inv_idx < 0 || inv_idx >= inv.size())
				return;
			const auto &entry = inv[inv_idx];
			int price = computeInvSellPrice(entry);
			string item_name = entry.item.name().empty() ? entry.item.id() : entry.item.name();
			int remove_count = entry.item.type() == ItemType::ammo ? entry.count : 1;
			inv.remove(inv_idx, remove_count);
			state.scrip += price;
			m_barter.clearOffers();
			m_modal_status = stdFormat("Sold %s for %d scrip!", item_name.c_str(), price);
			int new_max = max(0, inv.size() - rows_per_page);
			m_merchant_sell_scroll = clamp(m_merchant_sell_scroll, 0, new_max);
		};

		for(int i = 0; i < rows_per_page; i++) {
			if(event.keyDown('1' + i)) {
				if(!m_merchant_sell_mode)
					buyStockItem(m_merchant_buy_scroll + i);
				else
					sellInvItem(m_merchant_sell_scroll + i);
				return;
			}
		}

		FRect panel = centeredPanelRect(vp_size, 860.0f, 580.0f);
		float pane_w = (panel.width() - 56.0f) * 0.5f;
		float left_x = panel.x() + 20.0f;
		float right_x = left_x + pane_w + 16.0f;
		float list_y = panel.y() + 80.0f;
		float row_h = 30.0f;
		float nav_y = list_y + rows_per_page * (row_h + 4.0f) + 4.0f;
		float offer_top = nav_y + 34.0f;
		float offer_list_y = offer_top + 28.0f;
		float action_y = panel.ey() - 72.0f;

		if(event.mouseButtonDown(InputButton::right)) {
			float2 mpos = float2(event.mousePos());
			for(int i = 0; i < rows_per_page; i++) {
				FRect lrow(float2(left_x + 6.0f, list_y + i * (row_h + 4.0f)),
						   float2(left_x + pane_w - 6.0f, list_y + i * (row_h + 4.0f) + row_h));
				if(pointInRect(mpos, lrow)) {
					m_merchant_sell_mode = false;
					stageTraderItem(m_merchant_buy_scroll + i);
					return;
				}
				FRect rrow(float2(right_x + 6.0f, list_y + i * (row_h + 4.0f)),
						   float2(right_x + pane_w - 6.0f, list_y + i * (row_h + 4.0f) + row_h));
				if(pointInRect(mpos, rrow)) {
					m_merchant_sell_mode = true;
					stagePlayerItem(m_merchant_sell_scroll + i);
					return;
				}
			}
		}

		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());

			// Pagination buttons
			FRect l_prev(float2(left_x + 8.0f, nav_y), float2(left_x + 92.0f, nav_y + 24.0f));
			FRect l_next(float2(left_x + pane_w - 92.0f, nav_y),
						 float2(left_x + pane_w - 8.0f, nav_y + 24.0f));
			FRect r_prev(float2(right_x + 8.0f, nav_y), float2(right_x + 92.0f, nav_y + 24.0f));
			FRect r_next(float2(right_x + pane_w - 92.0f, nav_y),
						 float2(right_x + pane_w - 8.0f, nav_y + 24.0f));
			if(pointInRect(mpos, l_prev)) {
				m_merchant_sell_mode = false;
				m_merchant_buy_scroll = max(0, m_merchant_buy_scroll - rows_per_page);
				return;
			}
			if(pointInRect(mpos, l_next)) {
				m_merchant_sell_mode = false;
				m_merchant_buy_scroll = min(max_buy_scroll, m_merchant_buy_scroll + rows_per_page);
				return;
			}
			if(pointInRect(mpos, r_prev)) {
				m_merchant_sell_mode = true;
				m_merchant_sell_scroll = max(0, m_merchant_sell_scroll - rows_per_page);
				return;
			}
			if(pointInRect(mpos, r_next)) {
				m_merchant_sell_mode = true;
				m_merchant_sell_scroll =
					min(max_sell_scroll, m_merchant_sell_scroll + rows_per_page);
				return;
			}

			// Barter action buttons: [Offer] [Confirm Trade] [Clear]
			FRect btn_offer(float2(panel.ex() - 360.0f, action_y),
							float2(panel.ex() - 256.0f, action_y + 28.0f));
			FRect btn_confirm(float2(panel.ex() - 248.0f, action_y),
							  float2(panel.ex() - 108.0f, action_y + 28.0f));
			FRect btn_clear(float2(panel.ex() - 100.0f, action_y),
							float2(panel.ex() - 20.0f, action_y + 28.0f));
			if(pointInRect(mpos, btn_offer)) {
				if(!m_merchant_sell_mode)
					stageTraderItem(m_merchant_buy_scroll);
				else
					stagePlayerItem(m_merchant_sell_scroll);
				return;
			}
			if(pointInRect(mpos, btn_confirm)) {
				confirmBarterTrade();
				return;
			}
			if(pointInRect(mpos, btn_clear)) {
				m_barter.clearOffers();
				m_modal_status = "Cleared barter offer tables.";
				return;
			}

			// Click offer table rows to unstage (up to 8 visible rows)
			for(int i = 0; i < min(8, (int)m_barter.trader_offer.size()); i++) {
				FRect orow(float2(left_x + 6.0f, offer_list_y + i * 22.0f),
						   float2(left_x + pane_w - 6.0f, offer_list_y + i * 22.0f + 20.0f));
				if(pointInRect(mpos, orow)) {
					m_barter.removeTraderOffer(i);
					return;
				}
			}
			for(int i = 0; i < min(8, (int)m_barter.player_offer.size()); i++) {
				FRect orow(float2(right_x + 6.0f, offer_list_y + i * 22.0f),
						   float2(right_x + pane_w - 6.0f, offer_list_y + i * 22.0f + 20.0f));
				if(pointInRect(mpos, orow)) {
					m_barter.removePlayerOffer(i);
					return;
				}
			}

			for(int i = 0; i < rows_per_page; i++) {
				FRect lrow(float2(left_x + 6.0f, list_y + i * (row_h + 4.0f)),
						   float2(left_x + pane_w - 6.0f, list_y + i * (row_h + 4.0f) + row_h));
				if(pointInRect(mpos, lrow)) {
					m_merchant_sell_mode = false;
					buyStockItem(m_merchant_buy_scroll + i);
					return;
				}
				FRect rrow(float2(right_x + 6.0f, list_y + i * (row_h + 4.0f)),
						   float2(right_x + pane_w - 6.0f, list_y + i * (row_h + 4.0f) + row_h));
				if(pointInRect(mpos, rrow)) {
					m_merchant_sell_mode = true;
					sellInvItem(m_merchant_sell_scroll + i);
					return;
				}
			}
		}
	} else if(m_hub_modal == HubModal::mechanic) {
		int bunker_tier = currentBunkerTier(m_world->mapName());
		auto selectVehicle = [&](int idx) {
			if(idx < 0 || idx >= s_vehicle_count)
				return;
			const auto &v = s_vehicles[idx];
			if(bunker_tier < v.min_tier && !state.unlock_all_missions) {
				m_modal_status = stdFormat("%s requires %s or higher.", v.vehicle_name,
										   bunkerNameForTier(v.min_tier));
				return;
			}
			bool owned = v.cost == 0 || state.owned_vehicles.count(v.vehicle_name) > 0 ||
						 (string(v.vehicle_name) == "Armored Personnel Carrier" && state.owns_apc);
			int cost = owned ? 0 : sp->barterBuyPrice(v.cost);
			if(state.scrip < cost) {
				m_modal_status =
					stdFormat("Insufficient scrip for %s (%d scrip).", v.vehicle_name, cost);
				return;
			}
			state.scrip -= cost;
			if(v.cost > 0)
				state.owned_vehicles.insert(v.vehicle_name);
			if(string(v.vehicle_name) == "Armored Personnel Carrier")
				state.owns_apc = true;
			string cur_canon = SinglePlayerMode::canonicalVehicleType(state.vehicle);
			string new_canon = SinglePlayerMode::canonicalVehicleType(v.vehicle_name);
			if(cur_canon != new_canon) {
				state.vehicle_hp = -1;
				state.vehicle_fuel = -1.0f;
			}
			state.vehicle = v.vehicle_name;
			m_modal_status = stdFormat("Assigned transport: %s", state.vehicle.c_str());
		};

		auto doRepairVehicle = [&]() {
			if(sp->repairCampaignVehicle())
				m_modal_status = "Vehicle hull repaired to full integrity!";
			else
				m_modal_status = "No repair needed, no vehicle assigned, or insufficient scrip.";
		};
		auto doRefuelVehicle = [&]() {
			if(sp->refuelCampaignVehicle())
				m_modal_status = "Vehicle fuel tank topped off!";
			else
				m_modal_status = "Fuel already full, no vehicle assigned, or insufficient scrip.";
		};
		auto doOpenTrunk = [&]() {
			bool has_veh = !state.vehicle.empty() && state.vehicle != "None (On Foot)";
			if(!has_veh) {
				m_modal_status = "Assign a vehicle first to access its trunk.";
				return;
			}
			m_trunk_left_focus = false;
			m_trunk_left_scroll = 0;
			m_trunk_right_scroll = 0;
			openHubModal(HubModal::vehicle_trunk);
		};

		if(event.keyDown('r')) {
			doRepairVehicle();
			return;
		}
		if(event.keyDown('f')) {
			doRefuelVehicle();
			return;
		}
		if(event.keyDown('t')) {
			doOpenTrunk();
			return;
		}
		for(int i = 0; i < s_vehicle_count; i++) {
			if(event.keyDown('1' + i)) {
				selectVehicle(i);
				return;
			}
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 620.0f, 480.0f);
			float row_y = panel.y() + 102.0f;
			float row_h = 44.0f;
			for(int i = 0; i < s_vehicle_count; i++) {
				FRect row(float2(panel.x() + 20.0f, row_y + i * (row_h + 7.0f)),
						  float2(panel.ex() - 20.0f, row_y + i * (row_h + 7.0f) + row_h));
				if(pointInRect(mpos, row)) {
					selectVehicle(i);
					return;
				}
			}
			float btn_y = panel.ey() - 88.0f;
			float third_w = (panel.width() - 60.0f) / 3.0f;
			FRect repair_btn(float2(panel.x() + 20.0f, btn_y),
							 float2(panel.x() + 20.0f + third_w, btn_y + 38.0f));
			FRect refuel_btn(float2(panel.x() + 30.0f + third_w, btn_y),
							 float2(panel.x() + 30.0f + 2.0f * third_w, btn_y + 38.0f));
			FRect trunk_btn(float2(panel.x() + 40.0f + 2.0f * third_w, btn_y),
							float2(panel.ex() - 20.0f, btn_y + 38.0f));
			if(pointInRect(mpos, repair_btn)) {
				doRepairVehicle();
				return;
			}
			if(pointInRect(mpos, refuel_btn)) {
				doRefuelVehicle();
				return;
			}
			if(pointInRect(mpos, trunk_btn)) {
				doOpenTrunk();
				return;
			}
		}
	} else if(m_hub_modal == HubModal::world_map) {
		if(event.keyDown('m') && !m_travel_active) {
			closeHubModal();
			return;
		}
		if(m_travel_active)
			return;

		auto toggleFreeRoam = [&]() {
			m_world_free_roam = !m_world_free_roam;
			m_free_roam_target = m_free_roam_pos;
			m_free_roam_enc_dist = 0.0f;
			if(m_world_free_roam) {
				revealWorldFogAround(m_world_map_page, m_free_roam_pos);
				m_modal_status = "Free-Roam ON: Click anywhere on the grid to drive.";
			} else {
				m_modal_status = "Free-Roam OFF: Click a location node to travel.";
			}
		};

		auto enterNodeImmediately = [&](int target_idx) {
			if(target_idx < 0 || target_idx >= s_world_map_nodes_per_page)
				return;
			const auto &dest = s_world_map_pages[m_world_map_page][target_idx];
			if(!isWorldNodeUnlocked(state, m_world_map_page, target_idx, m_world->mapName())) {
				m_modal_status = stdFormat("%s is LOCKED. Complete previous mission first.",
										   dest.name);
				return;
			}
			if(mapNamesMatch(m_world->mapName(), dest.map_file)) {
				m_modal_status = stdFormat("Already at %s.", dest.name);
				return;
			}
			string resolved_map = dest.map_file;
			if(!mapFileExists(resolved_map)) {
				string alt = mapStem(resolved_map) +
							 (resolved_map.ends_with(".mod") ? ".xml" : ".mod");
				if(mapFileExists(alt)) {
					resolved_map = alt;
				} else {
					m_modal_status =
						stdFormat("Map '%s' not found under data/maps/.", dest.map_file);
					return;
				}
			}
			closeHubModal();
			m_requested_map = resolved_map;
		};

		auto restOnWorldMap = [&]() {
			string res = tryRestSquadOnWorldMap(sp);
			if(res.empty())
				res = "Squad camped and rested.";
			m_modal_status = res;
			showHudNotification(res);
		};

		if(event.keyDown('f')) {
			toggleFreeRoam();
			return;
		}

		if(event.keyDown('r')) {
			restOnWorldMap();
			return;
		}

		if(event.keyDown(InputKey::tab)) {
			m_world_map_page = (m_world_map_page + 1) % s_world_map_pages_count;
			m_free_roam_near_node = -1;
			revealWorldFogAround(m_world_map_page, m_free_roam_pos);
			m_modal_status.clear();
			return;
		}

		if(m_world_free_roam &&
		   (event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter))) {
			if(m_free_roam_near_node >= 0) {
				enterNodeImmediately(m_free_roam_near_node);
				return;
			}
		}

		auto startTravel = [&](int target_idx) {
			if(target_idx < 0 || target_idx >= s_world_map_nodes_per_page)
				return;
			const auto &dest = s_world_map_pages[m_world_map_page][target_idx];
			if(!isWorldNodeUnlocked(state, m_world_map_page, target_idx, m_world->mapName())) {
				m_modal_status = stdFormat("%s is LOCKED. Complete previous mission first.",
										   dest.name);
				return;
			}
			if(mapNamesMatch(m_world->mapName(), dest.map_file)) {
				m_modal_status = stdFormat("Already at %s.", dest.name);
				return;
			}
			string resolved_map = dest.map_file;
			if(!mapFileExists(resolved_map)) {
				string alt = mapStem(resolved_map) +
							 (resolved_map.ends_with(".mod") ? ".xml" : ".mod");
				if(mapFileExists(alt)) {
					resolved_map = alt;
				} else {
					m_modal_status =
						stdFormat("Map '%s' not found under data/maps/.", dest.map_file);
					return;
				}
			}
			m_travel_from_idx = findCurrentWorldMapNode(m_world->mapName(), m_world_map_page);
			m_travel_to_idx = target_idx;
			m_travel_target_map = resolved_map;
			m_travel_progress = 0.0f;
			m_travel_encounter_checked = false;
			m_encounter_map.clear();
			m_travel_active = true;
			m_modal_status = stdFormat("Traveling to %s...", dest.name);
		};

		for(int i = 0; i < s_world_map_nodes_per_page; i++) {
			if(event.keyDown('1' + i)) {
				startTravel(i);
				return;
			}
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 780.0f, 540.0f);
			for(int p = 0; p < s_world_map_pages_count; p++) {
				if(pointInRect(mpos, worldMapPageButtonRect(panel, p))) {
					m_world_map_page = p;
					m_free_roam_near_node = -1;
					revealWorldFogAround(m_world_map_page, m_free_roam_pos);
					m_modal_status.clear();
					return;
				}
			}
			if(pointInRect(mpos, worldMapFreeRoamButtonRect(panel))) {
				toggleFreeRoam();
				return;
			}
			if(pointInRect(mpos, worldMapRestButtonRect(panel))) {
				restOnWorldMap();
				return;
			}
			FRect map_rect = worldMapAreaRect(panel);
			if(m_world_free_roam) {
				if(m_free_roam_near_node >= 0) {
					float2 npos = worldMapNodePos(map_rect, m_world_map_page, m_free_roam_near_node);
					FRect hit_box(npos - float2(24.0f, 24.0f), npos + float2(24.0f, 24.0f));
					FRect label_box(npos + float2(-64.0f, 12.0f), npos + float2(64.0f, 44.0f));
					if(pointInRect(mpos, hit_box) || pointInRect(mpos, label_box)) {
						enterNodeImmediately(m_free_roam_near_node);
						return;
					}
				}
				if(pointInRect(mpos, map_rect)) {
					float nx = clamp((mpos.x - map_rect.x()) / max(1.0f, map_rect.width()), 0.05f,
									 0.75f);
					float ny = clamp((mpos.y - map_rect.y()) / max(1.0f, map_rect.height()), 0.08f,
									 0.92f);
					m_free_roam_target = float2(nx, ny);
					m_modal_status = "Driving across the Midwest Wasteland...";
					return;
				}
			} else {
				for(int i = 0; i < s_world_map_nodes_per_page; i++) {
					float2 npos = worldMapNodePos(map_rect, m_world_map_page, i);
					FRect hit_box(npos - float2(24.0f, 24.0f), npos + float2(24.0f, 24.0f));
					FRect label_box(npos + float2(-64.0f, 12.0f), npos + float2(64.0f, 44.0f));
					if(pointInRect(mpos, hit_box) || pointInRect(mpos, label_box)) {
						startTravel(i);
						return;
					}
				}
			}
		}
	} else if(m_hub_modal == HubModal::char_sheet) {
		if(event.keyDown('l')) {
			closeHubModal();
			return;
		}
		if(event.keyDown(InputKey::tab) && sp->pcCount() > 1) {
			if(sp->combatMode() == CombatMode::itb) {
				m_modal_status = "ITB: finish active soldier's turn first";
				return;
			}
			sp->selectPC((sp->activePCIndex() + 1) % sp->pcCount());
			updatePC();
			m_modal_status.clear();
			return;
		}
		auto *rpg = asPtr(sp->activeSoldierRPG());
		string soldier_name = m_pc ? m_pc->character().name() : string("Rex");
		auto spendOnSkill = [&](int idx) {
			if(!rpg)
				return;
			if(idx < 0 || idx >= rpg->skill_count)
				return;
			if(rpg->skill_points <= 0) {
				m_modal_status = "No unspent skill points available.";
				return;
			}
			if(sp->spendSkillPoint(soldier_name, idx)) {
				m_modal_status = stdFormat("Raised %s by +5! (%d SP left)",
										   string(rpg->skillName(idx)).c_str(), rpg->skill_points);
			}
		};

		auto sorted_perks = sortedPerksForPicker(sp, rpg);
		constexpr int perks_per_page = 8;
		int max_perk_scroll = max(0, (int)sorted_perks.size() - perks_per_page);
		m_perk_scroll = clamp(m_perk_scroll, 0, max_perk_scroll);

		auto pickPerk = [&](int idx) {
			if(!rpg || rpg->pending_perk_points <= 0)
				return;
			if(idx < 0 || idx >= (int)sorted_perks.size())
				return;
			const string &pname = sorted_perks[idx];
			if(sp->choosePerk(pname)) {
				m_modal_status = stdFormat("Acquired Perk: %s! (%d perk pt left)", pname.c_str(),
										   rpg->pending_perk_points);
			} else {
				m_modal_status = stdFormat("Cannot acquire perk: %s (already owned or reqs unmet)",
										   pname.c_str());
			}
		};

		if(rpg && rpg->pending_perk_points > 0) {
			if(event.keyDown(InputKey::pageup)) {
				m_perk_scroll = max(0, m_perk_scroll - perks_per_page);
				return;
			}
			if(event.keyDown(InputKey::pagedown)) {
				m_perk_scroll = min(max_perk_scroll, m_perk_scroll + perks_per_page);
				return;
			}
			if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
				int delta = event.mouseWheel() > 0 ? -4 : 4;
				m_perk_scroll = clamp(m_perk_scroll + delta, 0, max_perk_scroll);
				return;
			}
			int pcount = min(perks_per_page, max(0, (int)sorted_perks.size() - m_perk_scroll));
			for(int i = 0; i < pcount; i++) {
				if(event.keyDown('1' + i)) {
					pickPerk(m_perk_scroll + i);
					return;
				}
			}
		} else {
			for(int i = 0; i < 9; i++) {
				if(event.keyDown('1' + i)) {
					spendOnSkill(i);
					return;
				}
			}
		}
		if(event.mouseButtonDown(InputButton::left) && rpg) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 760.0f, 580.0f);
			if(rpg->pending_perk_points > 0) {
				if(pointInRect(mpos, charSheetPerkPrevRect(panel))) {
					m_perk_scroll = max(0, m_perk_scroll - perks_per_page);
					return;
				}
				if(pointInRect(mpos, charSheetPerkNextRect(panel))) {
					m_perk_scroll = min(max_perk_scroll, m_perk_scroll + perks_per_page);
					return;
				}
				int pcount = min(perks_per_page, max(0, (int)sorted_perks.size() - m_perk_scroll));
				for(int i = 0; i < pcount; i++) {
					if(pointInRect(mpos, charSheetPerkRowRect(panel, i))) {
						pickPerk(m_perk_scroll + i);
						return;
					}
				}
			}
			float right_x = panel.x() + 286.0f;
			float right_ex = panel.ex() - 20.0f;
			float row_y = panel.y() + 100.0f;
			float row_h = 25.0f;
			int count = min(15, (int)rpg->skill_count);
			for(int i = 0; i < count; i++) {
				FRect row(float2(right_x, row_y + i * (row_h + 2.0f)),
						  float2(right_ex, row_y + i * (row_h + 2.0f) + row_h));
				if(pointInRect(mpos, row)) {
					spendOnSkill(i);
					return;
				}
			}
		}
	} else if(m_hub_modal == HubModal::char_create) {
		if(event.keyDown(InputKey::f4)) {
			closeHubModal();
			return;
		}
		auto remainingPool = [&]() {
			int sum = 0;
			for(int v : m_cc_special)
				sum += v;
			return 40 - sum;
		};
		auto adjustStat = [&](int idx, int delta) {
			if(idx < 0 || idx >= 7)
				return;
			if(delta > 0) {
				if(remainingPool() <= 0) {
					m_modal_status = "No SPECIAL pool points remaining (40/40 used).";
					return;
				}
				if(m_cc_special[idx] >= 10) {
					m_modal_status = "Attribute already at maximum (10).";
					return;
				}
				m_cc_special[idx]++;
				m_modal_status.clear();
			} else if(delta < 0) {
				if(m_cc_special[idx] <= 1) {
					m_modal_status = "Attribute already at minimum (1).";
					return;
				}
				m_cc_special[idx]--;
				m_modal_status.clear();
			}
		};
		auto cycleTag = [&](int slot) {
			if(slot < 0 || slot >= 3)
				return;
			int n = SoldierRPG::skill_count;
			int next = m_cc_tags[slot];
			for(int tries = 0; tries < n; tries++) {
				next = (next + 1) % n;
				bool dup = false;
				for(int k = 0; k < 3; k++) {
					if(k != slot && m_cc_tags[k] == next) {
						dup = true;
						break;
					}
				}
				if(!dup)
					break;
			}
			m_cc_tags[slot] = next;
			m_modal_status =
				stdFormat("Tag Skill %d: %s", slot + 1, SoldierRPG::skillName(next));
		};
		auto applyCreation = [&]() {
			sp->customizeLeader(m_cc_name, m_cc_special[0], m_cc_special[1], m_cc_special[2],
								m_cc_special[3], m_cc_special[4], m_cc_special[5], m_cc_special[6],
								m_cc_tags[0], m_cc_tags[1], m_cc_tags[2]);
			updatePC();
			string leader = m_cc_name;
			closeHubModal();
			showHudNotification(stdFormat("Applied SPECIAL & Tag Skills to %s!", leader.c_str()));
		};

		auto toggleTraitIdx = [&](int idx) {
			const auto &traits = SinglePlayerMode::availableTraits();
			if(idx < 0 || idx >= (int)traits.size())
				return;
			const string &tname = traits[idx];
			if(sp->toggleTrait(tname)) {
				const auto *cur_rpg = asPtr(sp->activeSoldierRPG());
				bool now_on = cur_rpg &&
							  std::find(cur_rpg->traits.begin(), cur_rpg->traits.end(), tname) !=
								  cur_rpg->traits.end();
				m_modal_status = stdFormat("Trait %s: %s", now_on ? "selected" : "removed",
										   tname.c_str());
			} else {
				m_modal_status = "Maximum 2 traits allowed (deselect one first).";
			}
		};

		if(m_cc_editing_name) {
			if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
			   event.keyDown(InputKey::tab)) {
				m_cc_editing_name = false;
				if(m_cc_name.empty())
					m_cc_name = "Rex";
				m_modal_status = stdFormat("Leader name set to: %s", m_cc_name.c_str());
				return;
			}
			if(event.keyDownAuto(InputKey::backspace)) {
				if(!m_cc_name.empty())
					m_cc_name.pop_back();
				return;
			}
			static bool s_cc_seen_key_char = false;
			auto isValidNameChar = [](int ch) {
				return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
					   (ch >= '0' && ch <= '9') || ch == ' ' || ch == '-' || ch == '_' ||
					   ch == '\'' || ch == '.';
			};
			if(event.type() == InputEventType::key_char) {
				s_cc_seen_key_char = true;
				int ch = (int)event.keyChar();
				if(isValidNameChar(ch) && m_cc_name.size() < 20)
					m_cc_name.push_back((char)ch);
				return;
			}
			if(!s_cc_seen_key_char && event.type() == InputEventType::key_down &&
			   event.key() >= 32 && event.key() < 127) {
				int ch = event.key();
				bool shifted =
					event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
				if(shifted) {
					if(ch >= 'a' && ch <= 'z')
						ch = ch - 'a' + 'A';
					else if(ch == '-')
						ch = '_';
				}
				if(isValidNameChar(ch) && m_cc_name.size() < 20)
					m_cc_name.push_back((char)ch);
				return;
			}
			if(event.mouseButtonDown(InputButton::left)) {
				float2 mpos = float2(event.mousePos());
				FRect panel = centeredPanelRect(vp_size, 760.0f, 560.0f);
				if(pointInRect(mpos, charCreateNameBoxRect(panel)))
					return;
				m_cc_editing_name = false;
				if(m_cc_name.empty())
					m_cc_name = "Rex";
			} else if(event.isKeyEvent()) {
				return;
			}
		}

		if(event.keyDown('n')) {
			m_cc_editing_name = true;
			m_modal_status = "Editing Leader Name: type letters, Backspace to delete, ENTER/ESC when done.";
			return;
		}
		if(event.keyDownAuto(InputKey::backspace)) {
			m_cc_editing_name = true;
			if(!m_cc_name.empty())
				m_cc_name.pop_back();
			m_modal_status = "Editing Leader Name: type letters, Backspace to delete, ENTER/ESC when done.";
			return;
		}

		bool shift_held =
			event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
		for(int i = 0; i < 7; i++) {
			if(event.keyDown('1' + i)) {
				adjustStat(i, shift_held ? -1 : 1);
				return;
			}
		}
		{
			const auto &traits = SinglePlayerMode::availableTraits();
			constexpr int traits_per_page = 8;
			int max_trait_scroll = max(0, (int)traits.size() - traits_per_page);
			m_trait_scroll = clamp(m_trait_scroll, 0, max_trait_scroll);
			if(event.keyDown(InputKey::pageup)) {
				m_trait_scroll = max(0, m_trait_scroll - traits_per_page);
				return;
			}
			if(event.keyDown(InputKey::pagedown)) {
				m_trait_scroll = min(max_trait_scroll, m_trait_scroll + traits_per_page);
				return;
			}
			if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
				int delta = event.mouseWheel() > 0 ? -4 : 4;
				m_trait_scroll = clamp(m_trait_scroll + delta, 0, max_trait_scroll);
				return;
			}
			int tcount = min(traits_per_page, max(0, (int)traits.size() - m_trait_scroll));
			for(int i = 0; i < tcount; i++) {
				if(event.keyDown('a' + i)) {
					toggleTraitIdx(m_trait_scroll + i);
					return;
				}
			}
		}
		if(event.keyDown(InputKey::tab)) {
			cycleTag(m_cc_tag_cursor);
			m_cc_tag_cursor = (m_cc_tag_cursor + 1) % 3;
			return;
		}
		if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) {
			applyCreation();
			return;
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 760.0f, 560.0f);
			if(pointInRect(mpos, charCreateNameBoxRect(panel))) {
				m_cc_editing_name = true;
				m_modal_status =
					"Editing Leader Name: type letters, Backspace to delete, ENTER/ESC when done.";
				return;
			}
			for(int i = 0; i < 7; i++) {
				if(pointInRect(mpos, charCreateStatMinusRect(panel, i))) {
					adjustStat(i, -1);
					return;
				}
				if(pointInRect(mpos, charCreateStatPlusRect(panel, i))) {
					adjustStat(i, 1);
					return;
				}
			}
			for(int slot = 0; slot < 3; slot++) {
				if(pointInRect(mpos, charCreateTagRowRect(panel, slot))) {
					m_cc_tag_cursor = slot;
					cycleTag(slot);
					return;
				}
			}
			const auto &traits = SinglePlayerMode::availableTraits();
			constexpr int traits_per_page = 8;
			int max_trait_scroll = max(0, (int)traits.size() - traits_per_page);
			m_trait_scroll = clamp(m_trait_scroll, 0, max_trait_scroll);
			if(pointInRect(mpos, charCreateTraitPrevRect(panel))) {
				m_trait_scroll = max(0, m_trait_scroll - traits_per_page);
				return;
			}
			if(pointInRect(mpos, charCreateTraitNextRect(panel))) {
				m_trait_scroll = min(max_trait_scroll, m_trait_scroll + traits_per_page);
				return;
			}
			int tcount = min(traits_per_page, max(0, (int)traits.size() - m_trait_scroll));
			for(int i = 0; i < tcount; i++) {
				if(pointInRect(mpos, charCreateTraitRect(panel, i))) {
					toggleTraitIdx(m_trait_scroll + i);
					return;
				}
			}
			if(pointInRect(mpos, charCreateApplyButtonRect(panel))) {
				applyCreation();
				return;
			}
		}
	} else if(m_hub_modal == HubModal::encounter_prompt) {
		auto engageEncounter = [&]() {
			string enc_map = m_encounter_map;
			closeHubModal();
			if(!enc_map.empty() && mapFileExists(enc_map))
				m_requested_map = enc_map;
		};
		auto evadeEncounter = [&]() {
			int outdoorsman = 30;
			int luck = 5;
			if(const auto *rpg = asPtr(sp->activeSoldierRPG())) {
				luck = rpg->lck;
				for(int i = 0; i < rpg->skill_count && i < 15; i++) {
					if(toLowerCopy(string(rpg->skillName(i))).find("outdoors") != string::npos) {
						outdoorsman = rpg->skills[i];
						break;
					}
				}
			}
			if(!game::rollOutdoorsmanAvoid(outdoorsman, luck)) {
				showHudNotification(
					stdFormat("Evade FAILED! (Outdoorsman %d, LCK %d) Ambushed!", outdoorsman,
							  luck));
				engageEncounter();
				return;
			}
			if(!m_travel_target_map.empty()) {
				m_hub_modal = HubModal::world_map;
				m_travel_active = true;
				m_encounter_map.clear();
				m_modal_status =
					stdFormat("Evaded encounter! (Outdoorsman %d, LCK %d) Resuming route...",
							  outdoorsman, luck);
			} else if(m_world_free_roam) {
				m_hub_modal = HubModal::world_map;
				m_encounter_map.clear();
				m_modal_status =
					stdFormat("Evaded encounter! (Outdoorsman %d, LCK %d) Resuming patrol.",
							  outdoorsman, luck);
			} else {
				closeHubModal();
			}
		};

		if(event.keyDown('1')) {
			engageEncounter();
			return;
		}
		if(event.keyDown('2')) {
			evadeEncounter();
			return;
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 580.0f, 290.0f);
			FRect btn1(float2(panel.x() + 24.0f, panel.ey() - 104.0f),
					   float2(panel.ex() - 24.0f, panel.ey() - 62.0f));
			FRect btn2(float2(panel.x() + 24.0f, panel.ey() - 54.0f),
					   float2(panel.ex() - 24.0f, panel.ey() - 12.0f));
			if(pointInRect(mpos, btn1)) {
				engageEncounter();
				return;
			}
			if(pointInRect(mpos, btn2)) {
				evadeEncounter();
				return;
			}
		}
	} else if(m_hub_modal == HubModal::ending_choice) {
		auto chooseEnding = [&](int choice) {
			if(choice == 2 && !sp->canChooseBarnakyEnding()) {
				m_modal_status =
					"Requires General Barnaky's Brain / Locket to unlock this ending.";
				return;
			}
			closeHubModal();
			if(choice >= 0 && choice <= 2) {
				static const char *s_titles[3] = {
					"ENDING I: DESTROY THE CALCULATOR",
					"ENDING II: MERGE WITH THE CALCULATOR",
					"ENDING III: SACRIFICE GENERAL BARNAKY",
				};
				auto slides = sp->buildEndingSlides(choice);
				if(!slides.empty()) {
					m_ending_title = s_titles[choice];
					m_ending_slides = std::move(slides);
					m_ending_slide_idx = 0;
					string slide_title = stdFormat("%s  (Slide 1/%d)", m_ending_title.c_str(),
												   (int)m_ending_slides.size());
					showDialogue(std::move(slide_title), m_ending_slides[0]);
				} else {
					showDialogue(s_titles[choice],
								 "The fate of the Midwest Brotherhood of Steel has been decided.");
				}
				string ending_movie = sp->endingMovieForChoice(choice);
				if(!ending_movie.empty())
					playMovie(ending_movie);
			} else if(choice == 3) {
				if(mapFileExists("bunker01.xml"))
					m_requested_map = "bunker01.xml";
				else
					openHubModal(HubModal::world_map);
			}
		};

		for(int i = 0; i < 4; i++) {
			if(event.keyDown('1' + i)) {
				chooseEnding(i);
				return;
			}
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 700.0f, 430.0f);
			float row_y = panel.y() + 128.0f;
			float row_h = 56.0f;
			for(int i = 0; i < 4; i++) {
				FRect row(float2(panel.x() + 24.0f, row_y + i * (row_h + 10.0f)),
						  float2(panel.ex() - 24.0f, row_y + i * (row_h + 10.0f) + row_h));
				if(pointInRect(mpos, row)) {
					chooseEnding(i);
					return;
				}
			}
		}
	} else if(m_hub_modal == HubModal::save_slots) {
		if(event.keyDown(InputKey::f11)) {
			closeHubModal();
			return;
		}
		static const char *s_slot_ids[6] = {"quicksave", "slot1", "slot2",
											"slot3",	 "slot4", "slot5"};
		static const char *s_slot_labels[6] = {"QuickSave", "Slot 1", "Slot 2",
											   "Slot 3",	"Slot 4", "Slot 5"};

		auto doSaveSlot = [&](int idx) {
			idx = clamp(idx, 0, 5);
			m_save_slot_cursor = idx;
			if(idx == 0) {
				if(quickSaveCampaign()) {
					m_modal_status = "Saved to QuickSave.";
				} else {
					const auto &cs = SinglePlayerMode::campaignState();
					m_modal_status = (cs.tough_guy && !isBunkerMap()) ?
										 "Tough Guy mode: saving only allowed in Bunkers!" :
										 "Failed to save to QuickSave.";
				}
				return;
			}
			if(const auto &cs = SinglePlayerMode::campaignState();
			   cs.tough_guy && !isBunkerMap()) {
				m_modal_status = "Tough Guy mode: saving only allowed in Bunkers!";
				return;
			}
			sp->syncSquadToCampaignState();
			sp->saveWorldDelta();
			if(trySaveCampaignSlot(sp, s_slot_ids[idx], string(m_world->mapName()))) {
				string msg = stdFormat("Saved campaign to %s (%s)", s_slot_labels[idx],
									   string(m_world->mapName()).c_str());
				m_modal_status = msg;
				showHudNotification(std::move(msg));
			} else {
				const auto &cs = SinglePlayerMode::campaignState();
				m_modal_status = (cs.tough_guy && !isBunkerMap()) ?
									 "Tough Guy mode: saving only allowed in Bunkers!" :
									 stdFormat("Failed to save to %s.", s_slot_labels[idx]);
			}
		};

		auto doLoadSlot = [&](int idx) {
			idx = clamp(idx, 0, 5);
			m_save_slot_cursor = idx;
			if(idx == 0) {
				closeHubModal();
				quickLoadCampaign();
				return;
			}
			string target_map;
			if(!tryLoadCampaignSlot(sp, s_slot_ids[idx], target_map)) {
				m_modal_status = stdFormat("%s is empty or failed to load.", s_slot_labels[idx]);
				return;
			}
			if(!mapFileExists(target_map)) {
				m_modal_status =
					stdFormat("Saved map '%s' not found under data/maps/.", target_map.c_str());
				return;
			}
			closeHubModal();
			m_skip_sync_on_map_switch = true;
	m_requested_map = target_map;
			showHudNotification(
				stdFormat("Loaded %s: %s", s_slot_labels[idx], target_map.c_str()));
		};

		auto doDeleteSlot = [&](int idx) {
			idx = clamp(idx, 0, 5);
			m_save_slot_cursor = idx;
			fs::path p = (idx == 0) ? fs::path("data/campaign_save.xml") :
									  fs::path("data/saves") / (string(s_slot_ids[idx]) + ".xml");
			std::error_code ec;
			if(!fs::exists(p, ec)) {
				m_modal_status = stdFormat("%s is already empty.", s_slot_labels[idx]);
				return;
			}
			if(fs::remove(p, ec) && !ec) {
				string msg = stdFormat("Deleted %s.", s_slot_labels[idx]);
				m_modal_status = msg;
				showHudNotification(std::move(msg));
			} else {
				m_modal_status = stdFormat("Failed to delete %s.", s_slot_labels[idx]);
			}
		};

		if(event.keyDown(InputKey::up)) {
			m_save_slot_cursor = (m_save_slot_cursor + 5) % 6;
			return;
		}
		if(event.keyDown(InputKey::down)) {
			m_save_slot_cursor = (m_save_slot_cursor + 1) % 6;
			return;
		}
		for(int i = 0; i < 6; i++) {
			if(event.keyDown('0' + i)) {
				m_save_slot_cursor = i;
				m_modal_status.clear();
				return;
			}
		}
		if(event.keyDown('s')) {
			doSaveSlot(m_save_slot_cursor);
			return;
		}
		if(event.keyDown('l') || event.keyDown(InputKey::enter) ||
		   event.keyDown(InputKey::kp_enter)) {
			doLoadSlot(m_save_slot_cursor);
			return;
		}
		if(event.keyDown('d')) {
			doDeleteSlot(m_save_slot_cursor);
			return;
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 680.0f, 490.0f);
			for(int i = 0; i < 6; i++) {
				FRect row = saveSlotRowRect(panel, i);
				if(pointInRect(mpos, saveSlotSaveBtnRect(row))) {
					doSaveSlot(i);
					return;
				}
				if(pointInRect(mpos, saveSlotLoadBtnRect(row))) {
					doLoadSlot(i);
					return;
				}
				if(pointInRect(mpos, saveSlotDelBtnRect(row))) {
					doDeleteSlot(i);
					return;
				}
				if(pointInRect(mpos, row)) {
					m_save_slot_cursor = i;
					m_modal_status.clear();
					return;
				}
			}
		}
	} else if(m_hub_modal == HubModal::loot_transfer) {
		Actor *pc_actor = getActor();
		Container *container = m_world->refEntity<Container>(m_loot_target_ref);
		Actor *corpse = container ? nullptr : m_world->refEntity<Actor>(m_loot_target_ref);
		if(corpse && !corpse->isDead())
			corpse = nullptr;
		if(!pc_actor || pc_actor->isDead() || (!container && !corpse)) {
			closeHubModal();
			return;
		}

		struct LootEntryRef {
			int kind; // 0=backpack idx, 1=corpse weapon, 2=corpse armour, 3=corpse ammo
			int idx;
			Item item;
			int count;
		};
		auto gatherTargetEntries = [&]() {
			vector<LootEntryRef> out;
			if(container) {
				const Inventory &cinv = container->inventory();
				for(int i = 0; i < cinv.size(); i++) {
					if(!cinv[i].item.isDummy() && cinv[i].count > 0)
						out.push_back({0, i, cinv[i].item, cinv[i].count});
				}
			} else if(corpse) {
				const ActorInventory &cinv = corpse->inventory();
				if(!cinv.weapon().isDummy())
					out.push_back({1, -1, cinv.weapon(), 1});
				if(!cinv.armour().isDummy())
					out.push_back({2, -1, cinv.armour(), 1});
				if(!cinv.ammo().item.isDummy() && cinv.ammo().count > 0)
					out.push_back({3, -1, cinv.ammo().item, cinv.ammo().count});
				for(int i = 0; i < cinv.size(); i++) {
					if(!cinv[i].item.isDummy() && cinv[i].count > 0)
						out.push_back({0, i, cinv[i].item, cinv[i].count});
				}
			}
			return out;
		};

		auto takeTargetEntry = [&](int slot) -> bool {
			auto entries = gatherTargetEntries();
			if(slot < 0 || slot >= (int)entries.size())
				return false;
			const auto &e = entries[slot];
			string item_name = e.item.name().empty() ? e.item.id() : e.item.name();
			auto &pc_inv = const_cast<ActorInventory &>(pc_actor->inventory());
			if(pc_inv.add(e.item, e.count) == -1) {
				m_modal_status = "Inventory full.";
				return false;
			}
			if(container) {
				container->inventory().remove(e.idx, e.count);
			} else if(corpse) {
				auto &cinv = const_cast<ActorInventory &>(corpse->inventory());
				if(e.kind == 1) {
					int id = cinv.unequip(ItemType::weapon);
					if(cinv.isValidId(id))
						cinv.remove(id, 1);
				} else if(e.kind == 2) {
					int id = cinv.unequip(ItemType::armour);
					if(cinv.isValidId(id))
						cinv.remove(id, 1);
				} else if(e.kind == 3) {
					int id = cinv.unequip(ItemType::ammo);
					if(cinv.isValidId(id))
						cinv.remove(id, e.count);
				} else if(cinv.isValidId(e.idx)) {
					cinv.remove(e.idx, e.count);
				}
			}
			m_modal_status = stdFormat("Took %s (x%d).", item_name.c_str(), e.count);
			return true;
		};

		auto storePcEntry = [&](int slot) {
			auto &pc_inv = const_cast<ActorInventory &>(pc_actor->inventory());
			if(slot < 0 || slot >= pc_inv.size())
				return;
			Item item = pc_inv[slot].item;
			int cnt = pc_inv[slot].count;
			if(item.isDummy() || cnt <= 0)
				return;
			string item_name = item.name().empty() ? item.id() : item.name();
			int added = -1;
			if(container)
				added = container->inventory().add(item, cnt);
			else if(corpse)
				added = const_cast<ActorInventory &>(corpse->inventory()).add(item, cnt);
			if(added == -1) {
				m_modal_status = "Target inventory full.";
				return;
			}
			pc_inv.remove(slot, cnt);
			m_modal_status = stdFormat("Stored %s (x%d).", item_name.c_str(), cnt);
		};

		auto takeAll = [&]() {
			bool looted_any = false;
			bool any_failed = false;
			if(container)
				looted_any = sp->lootNearbyContainer();
			else if(corpse)
				looted_any = sp->lootNearbyCorpse();
			// Ensure the specific open target is also drained if another was closer
			auto remaining = gatherTargetEntries();
			for(int i = (int)remaining.size() - 1; i >= 0; i--) {
				if(takeTargetEntry(i))
					looted_any = true;
				else
					any_failed = true;
			}
			if(any_failed || !gatherTargetEntries().empty())
				m_modal_status = "Inventory full — some items remain.";
			else if(looted_any)
				m_modal_status = "Looted all items.";
			else
				m_modal_status = "Nothing left to take.";
		};

		constexpr int rows_per_page = 9;
		int left_count = pc_actor->inventory().size();
		int right_count = (int)gatherTargetEntries().size();
		int max_left_scroll = max(0, left_count - rows_per_page);
		int max_right_scroll = max(0, right_count - rows_per_page);
		s_loot_left_scroll = clamp(s_loot_left_scroll, 0, max_left_scroll);
		s_loot_right_scroll = clamp(s_loot_right_scroll, 0, max_right_scroll);

		if(event.keyDown(InputKey::tab)) {
			m_loot_left_focus = !m_loot_left_focus;
			return;
		}
		if(event.keyDown(InputKey::pageup)) {
			if(m_loot_left_focus)
				s_loot_left_scroll = max(0, s_loot_left_scroll - rows_per_page);
			else
				s_loot_right_scroll = max(0, s_loot_right_scroll - rows_per_page);
			return;
		}
		if(event.keyDown(InputKey::pagedown)) {
			if(m_loot_left_focus)
				s_loot_left_scroll = min(max_left_scroll, s_loot_left_scroll + rows_per_page);
			else
				s_loot_right_scroll = min(max_right_scroll, s_loot_right_scroll + rows_per_page);
			return;
		}
		if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
			int delta = event.mouseWheel() > 0 ? -3 : 3;
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 760.0f, 500.0f);
			if(mpos.x < panel.center().x)
				s_loot_left_scroll = clamp(s_loot_left_scroll + delta, 0, max_left_scroll);
			else
				s_loot_right_scroll = clamp(s_loot_right_scroll + delta, 0, max_right_scroll);
			return;
		}
		if(event.keyDown('a')) {
			takeAll();
			return;
		}
		for(int i = 0; i < 9; i++) {
			if(event.keyDown('1' + i)) {
				if(m_loot_left_focus)
					storePcEntry(s_loot_left_scroll + i);
				else
					takeTargetEntry(s_loot_right_scroll + i);
				return;
			}
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 760.0f, 500.0f);
			float pane_w = (panel.width() - 60.0f) * 0.5f;
			float left_x = panel.x() + 20.0f;
			float right_x = left_x + pane_w + 20.0f;
			float list_y = panel.y() + 82.0f;
			float row_h = 34.0f;

			for(int i = 0; i < 9; i++) {
				FRect lrow(float2(left_x + 6.0f, list_y + i * row_h),
						   float2(left_x + pane_w - 6.0f, list_y + i * row_h + row_h - 4.0f));
				if(pointInRect(mpos, lrow)) {
					m_loot_left_focus = true;
					storePcEntry(s_loot_left_scroll + i);
					return;
				}
				FRect rrow(float2(right_x + 6.0f, list_y + i * row_h),
						   float2(right_x + pane_w - 6.0f, list_y + i * row_h + row_h - 4.0f));
				if(pointInRect(mpos, rrow)) {
					m_loot_left_focus = false;
					takeTargetEntry(s_loot_right_scroll + i);
					return;
				}
			}

			FRect take_all_btn(float2(panel.ex() - 280.0f, panel.ey() - 48.0f),
							   float2(panel.ex() - 150.0f, panel.ey() - 16.0f));
			FRect close_btn(float2(panel.ex() - 140.0f, panel.ey() - 48.0f),
							float2(panel.ex() - 20.0f, panel.ey() - 16.0f));
			if(pointInRect(mpos, take_all_btn)) {
				takeAll();
				return;
			}
			if(pointInRect(mpos, close_btn)) {
				closeHubModal();
				return;
			}
		}
	} else if(m_hub_modal == HubModal::vehicle_trunk) {
		Actor *pc_actor = getActor();
		if(!pc_actor || pc_actor->isDead()) {
			closeHubModal();
			return;
		}
		if(event.keyDown('v')) {
			closeHubModal();
			return;
		}
		constexpr int rows_per_page = 9;
		int left_count = pc_actor->inventory().size();
		int right_count = (int)state.vehicle_trunk.size();
		int max_left_scroll = max(0, left_count - rows_per_page);
		int max_right_scroll = max(0, right_count - rows_per_page);
		m_trunk_left_scroll = clamp(m_trunk_left_scroll, 0, max_left_scroll);
		m_trunk_right_scroll = clamp(m_trunk_right_scroll, 0, max_right_scroll);

		auto storeEntry = [&](int inv_idx) {
			if(inv_idx < 0 || inv_idx >= pc_actor->inventory().size())
				return;
			const auto &entry = pc_actor->inventory()[inv_idx];
			string nm = entry.item.name().empty() ? entry.item.id() : entry.item.name();
			if(sp->storeInVehicleTrunk(inv_idx))
				m_modal_status = stdFormat("Stored %s in vehicle trunk.", nm.c_str());
			else
				m_modal_status = "Could not store item in vehicle trunk.";
		};
		auto takeEntry = [&](int trunk_idx) {
			if(trunk_idx < 0 || trunk_idx >= (int)state.vehicle_trunk.size())
				return;
			string nm = state.vehicle_trunk[trunk_idx];
			if(sp->takeFromVehicleTrunk(trunk_idx))
				m_modal_status = stdFormat("Took %s from vehicle trunk.", nm.c_str());
			else
				m_modal_status = "Inventory full — could not take item.";
		};

		if(event.keyDown(InputKey::tab)) {
			m_trunk_left_focus = !m_trunk_left_focus;
			return;
		}
		if(event.keyDown(InputKey::pageup)) {
			if(m_trunk_left_focus)
				m_trunk_left_scroll = max(0, m_trunk_left_scroll - rows_per_page);
			else
				m_trunk_right_scroll = max(0, m_trunk_right_scroll - rows_per_page);
			return;
		}
		if(event.keyDown(InputKey::pagedown)) {
			if(m_trunk_left_focus)
				m_trunk_left_scroll = min(max_left_scroll, m_trunk_left_scroll + rows_per_page);
			else
				m_trunk_right_scroll = min(max_right_scroll, m_trunk_right_scroll + rows_per_page);
			return;
		}
		if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
			int delta = event.mouseWheel() > 0 ? -3 : 3;
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 760.0f, 500.0f);
			if(mpos.x < panel.center().x)
				m_trunk_left_scroll = clamp(m_trunk_left_scroll + delta, 0, max_left_scroll);
			else
				m_trunk_right_scroll = clamp(m_trunk_right_scroll + delta, 0, max_right_scroll);
			return;
		}
		for(int i = 0; i < 9; i++) {
			if(event.keyDown('1' + i)) {
				if(m_trunk_left_focus)
					storeEntry(m_trunk_left_scroll + i);
				else
					takeEntry(m_trunk_right_scroll + i);
				return;
			}
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 760.0f, 500.0f);
			float pane_w = (panel.width() - 60.0f) * 0.5f;
			float left_x = panel.x() + 20.0f;
			float right_x = left_x + pane_w + 20.0f;
			float list_y = panel.y() + 82.0f;
			float row_h = 34.0f;

			for(int i = 0; i < 9; i++) {
				FRect lrow(float2(left_x + 6.0f, list_y + i * row_h),
						   float2(left_x + pane_w - 6.0f, list_y + i * row_h + row_h - 4.0f));
				if(pointInRect(mpos, lrow)) {
					m_trunk_left_focus = true;
					storeEntry(m_trunk_left_scroll + i);
					return;
				}
				FRect rrow(float2(right_x + 6.0f, list_y + i * row_h),
						   float2(right_x + pane_w - 6.0f, list_y + i * row_h + row_h - 4.0f));
				if(pointInRect(mpos, rrow)) {
					m_trunk_left_focus = false;
					takeEntry(m_trunk_right_scroll + i);
					return;
				}
			}

			FRect close_btn(float2(panel.ex() - 140.0f, panel.ey() - 48.0f),
							float2(panel.ex() - 20.0f, panel.ey() - 16.0f));
			if(pointInRect(mpos, close_btn)) {
				closeHubModal();
				return;
			}
		}
	}
}

void Controller::loadLocaleStrings() {
	m_locale_strings.clear();
	auto candidates = localeFilesForMap(m_world->mapName());

	std::error_code ec;
	auto loadFileIfPresent = [&](const fs::path &p) {
		if(fs::exists(p, ec) && fs::is_regular_file(p, ec)) {
			string content = readLocaleFileBytes(p);
			if(!content.empty())
				parseLocaleText(content, m_locale_strings);
		}
	};

	for(const auto &rel : candidates) {
		fs::path p1 = fs::path(ResManager::instance().dataPath()) / rel;
		if(fs::exists(p1, ec) && fs::is_regular_file(p1, ec))
			loadFileIfPresent(p1);
		else
			loadFileIfPresent(fs::path("data") / rel);
	}

	// Also load all mission-directory locale .txt files (e.g. MIS_01_Speech.txt for objectives/failures)
	string stem = mapStem(m_world->mapName());
	if(!stem.empty()) {
		fs::path mission_dirs[2] = {
			fs::path(ResManager::instance().dataPath()) / "locale" / "missions" / stem,
			fs::path("data") / "locale" / "missions" / stem,
		};
		for(const fs::path &dir : mission_dirs) {
			if(fs::exists(dir, ec) && fs::is_directory(dir, ec)) {
				for(const auto &entry : fs::directory_iterator(dir, ec)) {
					if(ec || !entry.is_regular_file(ec))
						continue;
					string ext = toLowerCopy(entry.path().extension().string());
					if(ext == ".txt")
						loadFileIfPresent(entry.path());
				}
				break;
			}
		}
	}
}

string Controller::lookupLocale(const string &key, const string &fallback) const {
	auto it = m_locale_strings.find(key);
	if(it != m_locale_strings.end() && !it->second.empty())
		return it->second;
	const char *global_val = locale::get(key.c_str(), "");
	if(global_val && global_val[0] != '\0')
		return string(global_val);
	return fallback;
}

string Controller::lookupLocaleContaining(const string &needle, const string &fallback) const {
	string upper_needle = needle;
	for(char &c : upper_needle)
		c = (char)std::toupper((unsigned char)c);

	for(const auto &kv : m_locale_strings) {
		if(kv.second.empty())
			continue;
		string upper_key = kv.first;
		for(char &c : upper_key)
			c = (char)std::toupper((unsigned char)c);
		if(upper_key.find(upper_needle) != string::npos)
			return kv.second;
	}
	return fallback;
}

void Controller::showHudNotification(string text, float duration) {
	if(!text.empty()) {
		if(m_combat_log.empty() || m_combat_log.back() != text) {
			m_combat_log.push_back(text);
			while(m_combat_log.size() > 40)
				m_combat_log.pop_front();
		}
		m_combat_log_scroll = 0;
	}
	m_hud_toast = std::move(text);
	m_hud_toast_timer = duration;
}

void Controller::stopVoiceover() {
	if(m_voiceover) {
		m_voiceover->stop(0.15f);
		m_voiceover.reset();
	}
}

void Controller::stopBackgroundMusic(float blend_out) {
	if(m_bgm) {
		m_bgm->stop(blend_out);
		m_bgm.reset();
	}
	m_bgm_track.clear();
}

static string resolveMusicPath(const string &rel_path) {
	if(rel_path.empty())
		return {};
	std::error_code ec;
	if(fs::exists(rel_path, ec) && fs::is_regular_file(rel_path, ec))
		return rel_path;
	if(rel_path.starts_with("data/")) {
		fs::path alt = fs::path(ResManager::instance().dataPath()) / rel_path.substr(5);
		if(fs::exists(alt, ec) && fs::is_regular_file(alt, ec))
			return alt.generic_string();
	}
	return {};
}

string Controller::selectDesiredMusicTrack() const {
	if(m_hub_modal == HubModal::world_map)
		return "data/music/gui/MX_MENU_WORLDMAP1.mp3";

	if(isBunkerMap())
		return "data/music/mission/MX_ENV_BOS1.mp3";

	string low = toLowerCopy(string(m_world->mapName()));
	auto hasAny = [&](std::initializer_list<const char *> needles) {
		for(const char *n : needles)
			if(low.find(n) != string::npos)
				return true;
		return false;
	};

	if(const auto *sp = singlePlayerMode(); sp && sp->isInCombat()) {
		if(hasAny({"mut", "mission10", "mission11", "mission12", "mission13", "mission14",
				   "osceola", "stlouis", "jefferson", "kansas"}))
			return "data/music/battle/MX_BA_MUT.mp3";
		if(hasAny({"rob", "calc", "mission18", "mission19", "mission20", "mission21", "mission22",
				   "cheyenne", "vault0"}))
			return "data/music/battle/MX_BA_ROB.mp3";
		if(hasAny({"reav", "mission15", "mission16", "mission17", "newton", "coldwater", "canyon"}))
			return "data/music/battle/MX_BA_REA.mp3";
		if(hasAny({"raid", "mission01", "mission02", "mission03", "mission04", "brahmin",
				   "freeport", "rockfalls", "macomb"}))
			return "data/music/battle/MX_BA_RAI.mp3";
		if(hasAny({"gho", "mission05", "mission06", "mission07", "quincy", "gravestone"}))
			return "data/music/battle/MX_BA_GHO.mp3";
		return "data/music/battle/MX_BA_GEN.mp3";
	}

	if(hasAny({"calc", "vault", "mission20", "mission21", "mission22"}))
		return "data/music/mission/MX_ENV_CAL1.mp3";
	if(hasAny({"mnt", "cheyenne", "canyon", "mission17", "mission18", "mission19"}))
		return "data/music/mission/MX_ENV_MNT1.mp3";
	if(hasAny({"fac", "coldwater", "newton", "peoria", "mission08", "mission09", "mission14",
			   "mission15", "mission16"}))
		return "data/music/mission/MX_ENV_FAC1.mp3";
	if(hasAny({"urb", "quincy", "stlouis", "kansas", "jefferson", "macomb", "mission05",
			   "mission06", "mission07", "mission10", "mission11", "mission12", "mission13"}))
		return "data/music/mission/MX_ENV_URB1.mp3";
	return "data/music/mission/MX_ENV_DES1.mp3";
}

void Controller::updateBackgroundMusic(double /*time_diff*/) {
	if(!audio::isInitialized())
		return;
	if(m_video_player.isPlaying()) {
		if(m_bgm)
			stopBackgroundMusic(0.4f);
		return;
	}

	string desired = selectDesiredMusicTrack();
	auto playTrack = [](const string &track, const string &path) {
		if(track.find("MX_ENV_") != string::npos)
			return audio::playAmbient(path, 0.55f);
		return audio::playMusic(path, 0.55f);
	};
	if(desired != m_bgm_track) {
		if(m_bgm) {
			m_bgm->stop(0.8f);
			m_bgm.reset();
		}
		m_bgm_track = desired;
		string path = resolveMusicPath(desired);
		if(!path.empty())
			m_bgm = playTrack(desired, path);
	} else if(!m_bgm || !m_bgm->isPlaying()) {
		string path = resolveMusicPath(m_bgm_track);
		if(!path.empty())
			m_bgm = playTrack(m_bgm_track, path);
	}
}

void Controller::initFogOfWar() {
	if(!m_world)
		return;
	int2 dims = m_world->tileMap().dimensions();
	if(dims.x <= 0 || dims.y <= 0) {
		m_fow_w = 0;
		m_fow_h = 0;
		m_fow_grid.clear();
		return;
	}
	m_fow_w = clamp(int(std::ceil(float(dims.x) / s_fow_cell_size)), 1, 512);
	m_fow_h = clamp(int(std::ceil(float(dims.y) / s_fow_cell_size)), 1, 512);
	m_fow_grid.assign(size_t(m_fow_w) * size_t(m_fow_h), uint8_t(0));
	m_fow_accum = 1.0;
}

void Controller::updateFogOfWar() {
	if(!m_fow_enabled || !m_world)
		return;
	if(m_fow_grid.empty()) {
		initFogOfWar();
		if(m_fow_grid.empty())
			return;
	}

	for(uint8_t &cell : m_fow_grid)
		if(cell == 2)
			cell = 1;

	auto revealFromActor = [&](const Actor *a, int pe) {
		if(!a || a->isDead())
			return;
		float3 pos = a->pos();
		m_fow_ground_y = pos.y;
		float radius = 18.0f + float(clamp(pe, 1, 10)) * 2.2f;
		float radius_sq = radius * radius;
		float3 eye = pos + float3(0.0f, 3.0f, 0.0f);

		int min_cx = clamp(int(std::floor((pos.x - radius) / s_fow_cell_size)), 0, m_fow_w - 1);
		int max_cx = clamp(int(std::floor((pos.x + radius) / s_fow_cell_size)), 0, m_fow_w - 1);
		int min_cz = clamp(int(std::floor((pos.z - radius) / s_fow_cell_size)), 0, m_fow_h - 1);
		int max_cz = clamp(int(std::floor((pos.z + radius) / s_fow_cell_size)), 0, m_fow_h - 1);

		for(int cz = min_cz; cz <= max_cz; cz++) {
			float wz = (float(cz) + 0.5f) * s_fow_cell_size;
			float dz = wz - pos.z;
			float dz2 = dz * dz;
			for(int cx = min_cx; cx <= max_cx; cx++) {
				uint8_t &cell = m_fow_grid[size_t(cz) * size_t(m_fow_w) + size_t(cx)];
				if(cell == 2)
					continue;
				float wx = (float(cx) + 0.5f) * s_fow_cell_size;
				float dx = wx - pos.x;
				float dist_sq = dx * dx + dz2;
				if(dist_sq > radius_sq)
					continue;
				if(dist_sq <= 25.0f) {
					cell = 2;
					continue;
				}
				float3 target(wx, pos.y + 1.5f, wz);
				Intersection hit =
					m_world->trace(Segment3F(eye, target), {Flags::wall_tile, a->ref()});
				if(hit.empty())
					cell = 2;
			}
		}
	};

	if(auto *sp = singlePlayerMode()) {
		for(int i = 0; i < sp->pcCount(); i++) {
			const PlayableCharacter *member = sp->pcAt(i);
			const Actor *a = member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
			if(!a || a->isDead())
				continue;
			const auto &rpg = sp->soldierRPG(member->character().name());
			int pe = rpg.per;
			revealFromActor(a, pe);
		}
	} else if(const Actor *a = getActor()) {
		revealFromActor(a, 6);
	}
}

void Controller::tryPlayBriefingVoiceover(Str map_name) {
	stopVoiceover();
	string path = findBriefingVoiceoverPath(map_name);
	if(path.empty())
		return;
	std::error_code ec;
	if(fs::exists(path, ec) && fs::is_regular_file(path, ec))
		m_voiceover = audio::playVoice(path, 1.0f);
}

bool Controller::playMovie(const string &movie_name) {
	if(movie_name.empty())
		return false;

	std::error_code ec;
	vector<fs::path> movie_dirs = {
		fs::path(ResManager::instance().dataPath()) / "movies",
		fs::path("data/movies"),
	};

	string found_path;
	const vector<string> direct_names = {
		movie_name,
		movie_name + ".bik",
		movie_name + ".BIK",
	};

	for(const auto &dir : movie_dirs) {
		if(!fs::exists(dir, ec) || !fs::is_directory(dir, ec))
			continue;
		for(const auto &cand : direct_names) {
			fs::path p = dir / cand;
			if(fs::exists(p, ec) && fs::is_regular_file(p, ec)) {
				found_path = p.generic_string();
				break;
			}
		}
		if(!found_path.empty())
			break;

		// Case-insensitive search in data/movies/
		string low_target = toLowerCopy(movie_name);
		string low_target_bik =
			low_target.ends_with(".bik") ? low_target : (low_target + ".bik");
		for(fs::directory_iterator it(dir, ec), end; it != end && !ec; it.increment(ec)) {
			if(!it->is_regular_file(ec))
				continue;
			string low_fname = toLowerCopy(it->path().filename().string());
			if(low_fname == low_target || low_fname == low_target_bik) {
				found_path = it->path().generic_string();
				break;
			}
		}
		if(!found_path.empty())
			break;
	}

	if(found_path.empty())
		return false;

	stopVoiceover();
	return m_video_player.open(found_path);
}

void Controller::revealWorldFogAround(int page, float2 norm_pos) {
	int p = clamp(page, 0, s_world_map_pages_count - 1);
	float cx = norm_pos.x * 10.0f;
	float cy = norm_pos.y * 6.0f;
	for(int gx = 0; gx < 10; gx++) {
		for(int gy = 0; gy < 6; gy++) {
			float dx = (float(gx) + 0.5f) - cx;
			float dy = (float(gy) + 0.5f) - cy;
			if(dx * dx + dy * dy <= 2.25f)
				m_world_fog_revealed[p][gx][gy] = true;
		}
	}
	if(auto *sp = singlePlayerMode()) {
		bool has_scout = false;
		for(int i = 0; i < sp->pcCount() && !has_scout; i++) {
			if(const auto *pc = sp->pcAt(i)) {
				if(const auto *rpg = sp->soldierRPGForEntity(pc->entityRef())) {
					for(const auto &perk : rpg->perks) {
						if(perk == "Scout") {
							has_scout = true;
							break;
						}
					}
				}
			}
		}
		float x_global =
			(float(p) + clamp(norm_pos.x, 0.0f, 1.0f)) / float(s_world_map_pages_count);
		float y_global = clamp(norm_pos.y, 0.0f, 1.0f);
		sp->worldFogOfWar().revealAround(float2(x_global, y_global), 0.055f, has_scout);
	}
}

bool Controller::quickSaveCampaign() {
	const auto &cs = SinglePlayerMode::campaignState();
	if(cs.tough_guy && !isBunkerMap()) {
		showHudNotification("Tough Guy mode: saving only allowed in Bunkers!");
		return false;
	}
	if(auto *sp = singlePlayerMode()) {
		sp->syncSquadToCampaignState();
		sp->saveWorldDelta();
	}
	if(SinglePlayerMode::saveCampaign(m_world->mapName())) {
		printf("Campaign saved to data/campaign_save.xml\n");
		showHudNotification("Campaign saved to data/campaign_save.xml");
		return true;
	}
	printf("Error: failed to save campaign to data/campaign_save.xml\n");
	showHudNotification("Failed to save campaign to data/campaign_save.xml");
	return false;
}

void Controller::quickLoadCampaign() {
	string target_map;
	if(!SinglePlayerMode::loadCampaign(target_map)) {
		printf("No saved campaign found at data/campaign_save.xml\n");
		showHudNotification("No saved campaign found at data/campaign_save.xml");
		return;
	}
	if(!mapFileExists(target_map)) {
		string msg = stdFormat("Saved map '%s' not found under data/maps/", target_map.c_str());
		printf("%s\n", msg.c_str());
		showHudNotification(std::move(msg));
		return;
	}
	m_skip_sync_on_map_switch = true;
	m_requested_map = target_map;
	string msg = stdFormat("Loaded campaign: %s", target_map.c_str());
	printf("%s\n", msg.c_str());
	showHudNotification(std::move(msg));
}

void Controller::showDialogue(string title, string text) {
	if(text.empty())
		return;
	m_drag_selecting = false;
	string cleaned;
	cleaned.reserve(text.size());
	for(size_t i = 0; i < text.size(); i++) {
		if(text[i] == '<' && i + 2 < text.size() && (text[i + 1] == 'C' || text[i + 1] == 'c')) {
			size_t close = text.find('>', i + 2);
			if(close != string::npos && close - i <= 8) {
				i = close;
				continue;
			}
		}
		cleaned.push_back(text[i]);
	}
	m_dialogue_title = std::move(title);
	m_dialogue_text = std::move(cleaned);
	m_dialogue_open = true;
}

void Controller::dismissDialogue() {
	if(!m_ending_slides.empty() && m_ending_slide_idx + 1 < (int)m_ending_slides.size()) {
		m_ending_slide_idx++;
		string slide_title = stdFormat("%s  (Slide %d/%d)", m_ending_title.c_str(),
									   m_ending_slide_idx + 1, (int)m_ending_slides.size());
		showDialogue(std::move(slide_title), m_ending_slides[m_ending_slide_idx]);
		return;
	}
	m_ending_slides.clear();
	m_ending_slide_idx = 0;
	m_ending_title.clear();
	m_dialogue_launch_map.clear();
	m_dialogue_open = false;
	stopVoiceover();
}

void Controller::handleSpeechTag(const string &tag) {
	if(tag == "OPEN_WORLD_MAP") {
		openHubModal(HubModal::world_map);
		return;
	}
	if(tag == "MISSION_COMPLETE") {
		string title = missionDisplayTitle(m_world->mapName()) + " - Mission Complete";
		string debrief = lookupLocaleContaining(
			"DEBRIEF",
			"All hostile forces in the sector have been neutralized! Outstanding work, Warrior.");
		debrief += "\n\nReward: +500 Brotherhood Scrip awarded!\nStep into the Exit Grid or press "
				   "[M] to open the World Map and return to your Bunker.";
		showDialogue(std::move(title), std::move(debrief));
		return;
	}
	if(tag == "CAMPAIGN_VICTORY") {
		openHubModal(HubModal::ending_choice);
		return;
	}
	Str map_name = m_world->mapName();
	if(map_name == "tut1.xml") {
		if(tag == "Room1Dummy2") {
			showDialogue("Basic Training - Combat",
						 lookupLocale("TUTO1_TUTOR_1_C",
									  "Right-click on the target dummy to attack. Hold Shift + "
									  "right-click for burst or special attacks."));
		} else if(tag == "Room2") {
			showDialogue("Basic Training - Stances",
						 lookupLocale("TUTO1_TUTOR_1_E",
									  "Press Q to stand, A to crouch, and Z to go prone. Crouching "
									  "and prone improve accuracy and reduce your profile."));
		} else if(tag == "Room3") {
			showDialogue("Basic Training - Interaction",
						 lookupLocale("TUTO1_TUTOR_1_G",
									  "Left-click doors and containers to interact with them. "
									  "Press I to open your inventory."));
		} else if(tag == "Room4") {
			showDialogue("Basic Training - Weapons & Reload",
						 lookupLocale("TUTO1_TUTOR_1_I",
									  "Watch your line of sight and ammunition. Press R to reload "
									  "your equipped weapon."));
		} else if(tag == "SneakZone") {
			showDialogue("Basic Training - Stealth",
						 lookupLocale("TUTO1_TUTOR_1_M",
									  "Use crouch (A) or prone (Z) to stay concealed when "
									  "approaching hostile targets."));
		} else if(tag == "BOSElder") {
			showDialogue("Paladin Ziskele",
						 lookupLocale("TUTO1_TUTOR_1_Q",
									  "Well done, Initiate. Speak with Paladin Ziskele or step "
									  "into the Exit Grid to advance to Tactical Training."));
		} else if(m_locale_strings.count(tag)) {
			showDialogue("Training Instructor", m_locale_strings[tag]);
		}
	} else if(tag == "SUCCESS") {
		string key = map_name == "tut2a.xml" ? "TUT2A_SUCCESS" :
					 map_name == "tut2b.xml" ? "TUT2B_SUCCESS" :
					 map_name == "tut2c.xml" ? "TUT2C_SUCCESS" :
											   "";
		string text = key.empty() ?
						  "Mission Complete! All hostiles neutralized. Advancing..." :
						  lookupLocale(key, "Mission Complete! All hostiles neutralized. Advancing...");
		showDialogue("Mission Complete", text);
	} else if(m_locale_strings.count(tag)) {
		showDialogue("Briefing", m_locale_strings[tag]);
	}
}

// TODO: better name
void Controller::updatePC() {
	const GameClient *client = m_game_mode->currentClient();
	const vector<PlayableCharacter> &pcs = client ? client->pcs : vector<PlayableCharacter>();

	if(pcs.empty()) {
		if(!m_pc)
			return;
		m_pc.reset();
		m_pc_controller.reset();
		m_actor_ref = EntityRef();
		m_viewer.setSpectator(m_actor_ref);
		m_hud->setPCController(m_pc_controller);
		return;
	}

	int idx = 0;
	if(const auto *sp = singlePlayerMode())
		idx = clamp(sp->activePCIndex(), 0, (int)pcs.size() - 1);

	if(m_pc && pcs[idx] == *m_pc)
		return;

	m_pc = make_shared<PlayableCharacter>(pcs[idx]);
	m_pc_controller = m_pc ? make_shared<PCController>(*m_world, *m_pc) : nullptr;

	m_actor_ref = m_pc ? m_pc->entityRef() : EntityRef();
	m_viewer.setSpectator(m_actor_ref);
	m_hud->setPCController(m_pc_controller);
	if(const auto *sp = singlePlayerMode())
		m_aim_zone = sp->aimZone(m_world->refEntity<Actor>(m_actor_ref));
}

Actor *Controller::getActor() {
	Actor *actor = nullptr;
	if(m_pc)
		actor = m_world->refEntity<Actor>(m_pc->entityRef());
	return actor;
}

void Controller::sendOrder(game::POrder &&order) {
	if(m_pc && m_world)
		m_world->sendOrder(std::move(order), m_pc->entityRef());
}

void Controller::onInput(const InputEvent &event) {
	if(event.isMouseEvent() || event.isMouseOverEvent()) {
		m_last_mouse_pos = event.mousePos();
		int2 res = m_gfx_device.window_ref->size();
		if(m_last_mouse_pos.x >= 10 && m_last_mouse_pos.y >= 10 &&
		   m_last_mouse_pos.x < res.x - 10 && m_last_mouse_pos.y < res.y - 10)
			m_mouse_seen_inside = true;
	}

	if(m_console->handleInput(event))
		return;

	if(m_video_player.isPlaying()) {
		if(event.keyDown(InputKey::esc) || event.keyDown(InputKey::space) ||
		   event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
		   event.mouseButtonDown(InputButton::left)) {
			m_video_player.close();
		}
		return;
	}

	if(auto *sp = singlePlayerMode(); sp && sp->isMissionFailed()) {
		bool tough_guy = SinglePlayerMode::campaignState().tough_guy;
		auto retryMission = [&]() {
			sp->dismissMissionFail();
			m_requested_map = string(m_world->mapName());
		};
		auto returnToBunker = [&]() {
			sp->dismissMissionFail();
			string bunker = SinglePlayerMode::nextCampaignMap(m_world->mapName());
			if(!bunker.starts_with("bunker") || !mapFileExists(bunker))
				bunker = "bunker01.xml";
			m_requested_map = std::move(bunker);
		};
		auto exitToMainMenuToughGuy = [&]() {
			sp->deleteCampaignSaves();
			sp->dismissMissionFail();
			m_is_exiting = 1;
		};
		if(event.keyDown('`') || event.keyDown('~') || event.keyDown(InputKey::f1)) {
			m_console->setVisible(m_console->isVisible() ^ 1);
		} else if(tough_guy) {
			if(event.keyDown(InputKey::esc)) {
				exitToMainMenuToughGuy();
			} else if(event.mouseButtonDown(InputButton::left)) {
				float2 vp_size = float2(m_gfx_device.window_ref->size());
				float2 mpos = float2(event.mousePos());
				FRect panel = centeredPanelRect(vp_size, 560.0f, 270.0f);
				FRect menu_btn(float2(panel.x() + 24.0f, panel.ey() - 56.0f),
							   float2(panel.ex() - 24.0f, panel.ey() - 14.0f));
				if(pointInRect(mpos, menu_btn))
					exitToMainMenuToughGuy();
			}
		} else if(event.keyDown('r') || event.keyDown(InputKey::enter) ||
				  event.keyDown(InputKey::kp_enter)) {
			retryMission();
		} else if(event.keyDown('b') || event.keyDown(InputKey::esc)) {
			returnToBunker();
		} else if(event.mouseButtonDown(InputButton::left)) {
			float2 vp_size = float2(m_gfx_device.window_ref->size());
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 560.0f, 270.0f);
			FRect retry_btn(float2(panel.x() + 24.0f, panel.ey() - 102.0f),
							float2(panel.ex() - 24.0f, panel.ey() - 60.0f));
			FRect bunker_btn(float2(panel.x() + 24.0f, panel.ey() - 52.0f),
							 float2(panel.ex() - 24.0f, panel.ey() - 10.0f));
			if(pointInRect(mpos, retry_btn))
				retryMission();
			else if(pointInRect(mpos, bunker_btn))
				returnToBunker();
		}
		return;
	}

	if(auto *sp = singlePlayerMode(); sp && sp->isDebriefPending()) {
		if(event.keyDown('`') || event.keyDown('~') || event.keyDown(InputKey::f1)) {
			m_console->setVisible(m_console->isVisible() ^ 1);
		} else if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
				  event.keyDown(InputKey::space) || event.keyDown(InputKey::esc) ||
				  event.mouseButtonDown(InputButton::left)) {
			sp->dismissDebrief();
		}
		return;
	}

	if(m_dialogue_open) {
		if(event.keyDown('`') || event.keyDown('~') || event.keyDown(InputKey::f1)) {
			m_console->setVisible(m_console->isVisible() ^ 1);
		} else if(!m_dialogue_launch_map.empty() &&
				  (event.keyDown('l') || event.keyDown('L'))) {
			m_requested_map = m_dialogue_launch_map;
			m_dialogue_launch_map.clear();
			m_hub_modal = HubModal::none;
			dismissDialogue();
		} else if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
				  event.keyDown(InputKey::esc) || event.mouseButtonDown(InputButton::left)) {
			dismissDialogue();
			if(m_hub_modal == HubModal::world_map && !m_travel_target_map.empty() &&
			   m_travel_progress > 0.0f && m_travel_progress < 1.0f)
				m_travel_active = true;
		}
		return;
	}

	if(m_hub_modal != HubModal::none) {
		handleHubModalInput(event);
		return;
	}

	if(m_mp_chat_open && !singlePlayerMode()) {
		if(event.keyDown(InputKey::esc)) {
			m_mp_chat_open = false;
			m_mp_chat_buf.clear();
			return;
		}
		if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) {
			if(!m_mp_chat_buf.empty()) {
				if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode))
					dm->sendChatMessage(m_mp_chat_buf);
			}
			m_mp_chat_open = false;
			m_mp_chat_buf.clear();
			return;
		}
		if(event.keyDownAuto(InputKey::backspace)) {
			if(!m_mp_chat_buf.empty())
				m_mp_chat_buf.pop_back();
			return;
		}
		static bool s_chat_seen_key_char = false;
		if(event.type() == InputEventType::key_char) {
			s_chat_seen_key_char = true;
			int ch = (int)event.keyChar();
			if(ch >= 32 && ch < 127 && m_mp_chat_buf.size() < 160)
				m_mp_chat_buf.push_back((char)ch);
			return;
		}
		if(!s_chat_seen_key_char && event.type() == InputEventType::key_down &&
		   event.key() >= 32 && event.key() < 127) {
			int ch = event.key();
			bool shifted =
				event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
			if(shifted) {
				if(ch >= 'a' && ch <= 'z')
					ch = ch - 'a' + 'A';
				else if(ch == '-')
					ch = '_';
				else if(ch == '/')
					ch = '?';
			}
			if(m_mp_chat_buf.size() < 160)
				m_mp_chat_buf.push_back((char)ch);
			return;
		}
		if(event.isKeyEvent())
			return;
	}

	if(isBunkerMap() && event.mouseButtonDown(InputButton::left) &&
	   handleBunkerTopBarClick(float2(event.mousePos())))
		return;

	if(event.mouseButtonDown(InputButton::left) &&
	   (handleSquadBarClick(float2(event.mousePos())) ||
		handleMinimapClick(float2(event.mousePos())) ||
		handleTacticalToolbarClick(float2(event.mousePos()))))
		return;

	if(m_hud->handleInput(event))
		return;

	if((event.mouseButtonPressed(InputButton::left) && event.pressed(InputModifier::lctrl)) ||
	   event.mouseButtonPressed(InputButton::middle)) {
		float2 pan_delta = float2(event.mouseMove()) / m_camera_zoom;
		m_view_pos -= int2((int)std::lround(pan_delta.x), (int)std::lround(pan_delta.y));
	}

	bool mouse_over_hud = m_console->isMouseOver(event) || m_hud->isMouseOver(event);

	Actor *actor = getActor();
	if(actor && actor->isDead())
		actor = nullptr;

	bool pc_unconscious = false;
	bool enemy_turn = false;
	if(const auto *sp = singlePlayerMode()) {
		if(const auto *rpg = asPtr(sp->activeSoldierRPG()); rpg && rpg->unconscious)
			pc_unconscious = true;
		enemy_turn = sp->isEnemyTurn();
	}

	if(m_god_mode && m_world->mode() == World::Mode::single_player && actor)
		healActor(actor);

	if(event.keyDown('`') || event.keyDown('~') || event.keyDown(InputKey::f1))
		m_console->setVisible(m_console->isVisible() ^ 1);
	else if(event.keyDown(InputKey::esc)) {
		if(m_hud->selectedLayer() != hud::layer_none && m_hud->selectedLayer() != hud::layer_options)
			m_hud->showLayer(m_hud->selectedLayer());
		else
			m_hud->showLayer(hud::layer_options);
	}
	else if(event.keyDown(InputKey::pageup)) {
		int max_scroll = max(0, (int)m_combat_log.size() - 4);
		m_combat_log_scroll = clamp(m_combat_log_scroll + 1, 0, max_scroll);
	} else if(event.keyDown(InputKey::pagedown)) {
		int max_scroll = max(0, (int)m_combat_log.size() - 4);
		m_combat_log_scroll = clamp(m_combat_log_scroll - 1, 0, max_scroll);
	} else if(int steal_key = m_config.keyForAction("steal", 'k');
			  event.keyDown(steal_key) && singlePlayerMode() &&
			  (!isBunkerMap() || steal_key != 'k')) {
		if(enemy_turn)
			showHudNotification("Enemy turn in progress!");
		else if(pc_unconscious)
			showHudNotification("Active soldier is unconscious!");
		else if(auto *sp = singlePlayerMode())
			sp->tryStealNearby();
	} else if(event.keyDown(m_config.keyForAction("formation", 'h')) && singlePlayerMode()) {
		if(auto *sp = singlePlayerMode()) {
			sp->cycleSquadFormation();
			showHudNotification(
				stdFormat("Squad Formation: %s",
						  SinglePlayerMode::formationName(sp->squadFormation())));
		}
	} else if(event.keyDown(m_config.keyForAction("stance", 't')) && singlePlayerMode()) {
		if(auto *sp = singlePlayerMode()) {
			sp->cycleSquadStance();
			showHudNotification(
				stdFormat("Squad Stance: %s", SinglePlayerMode::stanceName(sp->squadStance())));
		}
	} else if(event.keyDown(m_config.keyForAction("reload", 'r'))) {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
		} else if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
		} else if(m_pc_controller) {
			if(auto *sp = singlePlayerMode()) {
				using CM = std::decay_t<decltype(sp->combatMode())>;
				if(sp->combatMode() != CM::real_time && !sp->spendAP(2)) {
					showHudNotification(sp->combatMode() == CM::turn_based ?
											"Not enough AP to reload (2 AP) - Press ENTER to End Turn" :
											"Not enough AP to reload (2 AP)");
					return;
				}
			}
			m_pc_controller->reload();
		}
	} else if(event.keyDown(m_config.keyForAction("stimpak", 'u')) && singlePlayerMode()) {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
		} else if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
		} else if(auto *sp = singlePlayerMode()) {
			int healed = 0;
			string item_name;
			if(sp->useStimpak(actor, &healed, &item_name)) {
				string msg = stdFormat("Used %s (+%d HP)", item_name.c_str(), healed);
				printf("%s\n", msg.c_str());
				showHudNotification(std::move(msg));
			} else {
				string msg = "No Stimpaks in inventory / already at full HP";
				printf("%s\n", msg.c_str());
				showHudNotification(std::move(msg));
			}
		}
	} else if(event.keyDown(m_config.keyForAction("aim", 'y')) && singlePlayerMode()) {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
		} else if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
		} else if(auto *sp = singlePlayerMode()) {
			int requested_zone = (sp->aimZone(actor) + 1) % 6;
			sp->setAimZone(requested_zone, actor);
			m_aim_zone = sp->aimZone(actor);
			if(requested_zone != 0 && m_aim_zone == 0)
				showHudNotification("Aim Zone: Torso (Fast Shot)");
			else
				showHudNotification(stdFormat("Aim Zone: %s", aimZoneDetail(m_aim_zone)));
		}
	} else if(event.keyDown(m_config.keyForAction("sneak", 'x')) && singlePlayerMode()) {
		if(enemy_turn)
			showHudNotification("Enemy turn in progress!");
		else if(pc_unconscious)
			showHudNotification("Active soldier is unconscious!");
		else if(auto *sp = singlePlayerMode())
			sp->toggleSneak();
	} else if(event.keyDown(m_config.keyForAction("overwatch", 'w')) && singlePlayerMode()) {
		if(enemy_turn)
			showHudNotification("Enemy turn in progress!");
		else if(pc_unconscious)
			showHudNotification("Active soldier is unconscious!");
		else if(auto *sp = singlePlayerMode())
			sp->toggleOverwatch();
	} else if(event.keyDown(m_config.keyForAction("grenade", 'g')) && singlePlayerMode()) {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
		} else if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
		} else if(auto *sp = singlePlayerMode()) {
			const Intersection &isect = !m_isect.empty() ? m_isect : m_full_isect;
			float3 target_pos = actor ? actor->pos() + float3(6.0f, 0.0f, 0.0f) : float3(0, 0, 0);
			if(!isect.empty() && isect.distance() < (float)inf && isect.distance() > (float)-inf)
				target_pos = m_screen_ray.at(isect.distance());
			sp->throwGrenade(target_pos);
		}
	} else if(event.keyDown(m_config.keyForAction("combat_mode", InputKey::f2)) &&
			  singlePlayerMode()) {
		if(auto *sp = singlePlayerMode()) {
			CombatMode next = sp->cycleCombatMode();
			if(next == CombatMode::itb) {
				m_command_all_squad = false;
				m_selected_pcs = {sp->activePCIndex()};
			}
		}
	} else if(event.keyDown(m_config.keyForAction("swap_weapon", InputKey::f5)) &&
			  m_world->mode() == World::Mode::single_player) {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
		} else if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
		} else if(actor) {
			trySwapActiveWeapon(actor);
		}
	} else if(event.keyDown('p') && m_world->mode() == World::Mode::single_player)
		m_tactical_pause = !m_tactical_pause;
	else if(event.keyDown('m') && singlePlayerMode())
		openHubModal(HubModal::world_map);
	else if(event.keyDown('b') && isBunkerMap())
		openHubModal(HubModal::recruit);
	else if(event.keyDown('b') && singlePlayerMode()) {
		m_prefer_burst = !m_prefer_burst;
		if(m_hud)
			m_hud->setPreferBurst(m_prefer_burst);
		showHudNotification(m_prefer_burst ? "Fire Mode: Burst" : "Fire Mode: Single");
	} else if(event.keyDown('k') && isBunkerMap())
		openHubModal(HubModal::merchant);
	else if(event.keyDown('n') && isBunkerMap())
		triggerBunkerMedic();
	else if(event.keyDown('j') && isBunkerMap())
		triggerBunkerBriefing();
	else if(event.keyDown('0')) {
		if(auto *sp = singlePlayerMode(); sp && sp->pcCount() > 1) {
			if(sp->combatMode() == CombatMode::itb) {
				showHudNotification("ITB: finish active soldier's turn first");
			} else {
				m_command_all_squad = !m_command_all_squad;
				m_selected_pcs.clear();
				if(m_command_all_squad) {
					for(int i = 0; i < sp->pcCount(); i++) {
						const PlayableCharacter *member = sp->pcAt(i);
						const Actor *act =
							member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
						if(act && !act->isDead())
							m_selected_pcs.push_back(i);
					}
				} else {
					m_selected_pcs.push_back(sp->activePCIndex());
				}
			}
		}
	} else if(event.keyDown('1') || event.keyDown('2') || event.keyDown('3') ||
			  event.keyDown('4') || event.keyDown('5') || event.keyDown('6')) {
		if(auto *sp = singlePlayerMode(); sp && sp->pcCount() > 1) {
			int idx = event.key() - '1';
			if(idx >= 0 && idx < sp->pcCount()) {
				if(sp->combatMode() == CombatMode::itb && idx != sp->activePCIndex()) {
					showHudNotification("ITB: finish active soldier's turn first");
				} else {
					sp->selectPC(idx);
					updatePC();
					m_command_all_squad = false;
					m_selected_pcs = {idx};
					centerCameraOnPC();
				}
			}
		}
	} else if(event.keyDown('h') && !singlePlayerMode()) {
		m_hud->setVisible(m_hud->isVisible() ^ 1);
	} else if(event.keyDown('i'))
		m_hud->showLayer(hud::layer_inventory);
	else if(event.keyDown('c'))
		m_hud->showLayer(hud::layer_character);
	else if(event.keyDown('o'))
		m_hud->showLayer(hud::layer_options);
	else if(event.keyDown('v')) {
		bool opened_trunk = false;
		if(auto *sp = singlePlayerMode(); sp && actor) {
			const auto &vs = sp->vehicleState();
			const auto &cstate = SinglePlayerMode::campaignState();
			bool has_campaign_veh =
				!cstate.vehicle.empty() && cstate.vehicle != "None (On Foot)";
			bool near_vehicle = vs.active;
			if(!near_vehicle && vs.hp > 0 && length(vs.pos) > 0.1f &&
			   distance(actor->pos(), vs.pos) <= 18.0f) {
				near_vehicle = true;
			}
			if(!near_vehicle && has_campaign_veh) {
				for(int n = 0; n < m_world->entityCount(); n++) {
					const Trigger *trig = m_world->refEntity<Trigger>(n);
					if(trig && trig->isActive() &&
					   trig->classId() == TriggerClassId::vehicle_zone &&
					   distance(actor->pos(), trig->boundingBox().center()) <= 18.0f) {
						near_vehicle = true;
						break;
					}
				}
			}
			if(near_vehicle) {
				if(enemy_turn) {
					showHudNotification("Enemy turn in progress!");
					return;
				}
				if(pc_unconscious) {
					showHudNotification("Active soldier is unconscious!");
					return;
				}
				m_trunk_left_focus = false;
				m_trunk_left_scroll = 0;
				m_trunk_right_scroll = 0;
				openHubModal(HubModal::vehicle_trunk);
				opened_trunk = true;
			}
		}
		if(!opened_trunk)
			m_hud->showLayer(hud::layer_class);
	}
	else if(event.keyDown('s'))
		m_hud->showLayer(hud::layer_stats);
	else if(event.keyDown('q')) {
		if(enemy_turn)
			showHudNotification("Enemy turn in progress!");
		else if(pc_unconscious)
			showHudNotification("Active soldier is unconscious!");
		else if(m_pc_controller)
			m_pc_controller->setStance(Stance::stand);
	} else if(event.keyDown('a')) {
		if(enemy_turn)
			showHudNotification("Enemy turn in progress!");
		else if(pc_unconscious)
			showHudNotification("Active soldier is unconscious!");
		else if(m_pc_controller)
			m_pc_controller->setStance(Stance::crouch);
	} else if(event.keyDown('z')) {
		if(enemy_turn)
			showHudNotification("Enemy turn in progress!");
		else if(pc_unconscious)
			showHudNotification("Active soldier is unconscious!");
		else if(m_pc_controller)
			m_pc_controller->setStance(Stance::prone);
	} else if(event.keyDown('l') && singlePlayerMode()) {
		openHubModal(HubModal::char_sheet);
	} else if(event.keyDown('e') && singlePlayerMode()) {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
		} else if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
		} else if(auto *sp = singlePlayerMode()) {
			bool handled = sp->disarmNearbyTrap() || sp->toggleNearbySwitch();
			if(!handled && actor) {
				EntityRef best_loot_ref;
				Container *best_container = nullptr;
				float best_dist = 12.0f;
				for(int n = 0; n < m_world->entityCount(); n++) {
					if(Container *c = m_world->refEntity<Container>(n)) {
						if(!c->inventory().empty()) {
							float d = min(distance(actor->pos(), c->pos()),
										  distance(actor->pos(), c->boundingBox().center()));
							if(d <= best_dist) {
								best_dist = d;
								best_loot_ref = c->ref();
								best_container = c;
							}
						}
					} else if(Actor *a = m_world->refEntity<Actor>(n)) {
						if(a->isDead() && a->factionId() > 0 && !a->inventory().empty()) {
							float d = distance(actor->pos(), a->pos());
							if(d <= best_dist) {
								best_dist = d;
								best_loot_ref = a->ref();
								best_container = nullptr;
							}
						}
					}
				}
				if(best_loot_ref) {
					if(best_container && best_container->isLocked()) {
						showHudNotification("Container is locked!");
						handled = true;
					} else {
						if(best_container && !best_container->isOpened())
							best_container->open();
						m_loot_target_ref = best_loot_ref;
						m_loot_left_focus = false;
						openHubModal(HubModal::loot_transfer);
						handled = true;
					}
				}
			}
			if(!handled && !sp->boardNearbyVehicle())
				showHudNotification("No trap, switch, vehicle, container, or corpse nearby");
		}
	} else if(event.keyDown(InputKey::f3) && singlePlayerMode()) {
		if(enemy_turn)
			showHudNotification("Enemy turn in progress!");
		else if(pc_unconscious)
			showHudNotification("Active soldier is unconscious!");
		else if(auto *sp = singlePlayerMode())
			sp->useRadAway(actor);
	} else if(event.keyDown(InputKey::f4) && singlePlayerMode()) {
		openHubModal(HubModal::char_create);
	} else if((event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) &&
			  singlePlayerMode()) {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
		} else if(auto *sp = singlePlayerMode()) {
			using CM = std::decay_t<decltype(sp->combatMode())>;
			if(sp->combatMode() == CM::turn_based || sp->combatMode() == CM::itb) {
				sp->endTurn();
				m_selected_pcs = {sp->activePCIndex()};
			}
		}
	} else if((event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) &&
			  !singlePlayerMode()) {
		if(dynamic_cast<DeathMatch *>(m_game_mode)) {
			m_mp_chat_open = true;
			m_mp_chat_buf.clear();
		}
	} else if(event.keyDown(InputKey::space) || event.keyDown(InputKey::home)) {
		centerCameraOnPC();
	} else if(event.keyDown(InputKey::tab)) {
		m_peek_occluders = !m_peek_occluders;
		m_viewer.setHideOccluders(m_peek_occluders);
	} else if(event.keyDown(InputKey::lalt)) {
		m_viewer.setHideOccluders(true);
	} else if(event.keyUp(InputKey::lalt)) {
		m_viewer.setHideOccluders(m_peek_occluders);
	} else if(event.keyDown(InputKey::f6) && m_world->mode() == World::Mode::single_player) {
		m_show_minimap = !m_show_minimap;
		showHudNotification(m_show_minimap ? "Tactical Radar: ON" : "Tactical Radar: OFF");
	} else if(event.keyDown(InputKey::f7)) {
		m_fow_enabled = !m_fow_enabled;
		if(m_fow_enabled) {
			if(m_fow_grid.empty())
				initFogOfWar();
			updateFogOfWar();
		}
		showHudNotification(m_fow_enabled ? "Fog of War: ON" : "Fog of War: OFF");
	} else if(event.keyDown('e') && !singlePlayerMode()) {
		if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode)) {
			int local_client_id = -1;
			if(actor)
				local_client_id = actor->clientId();
			else if(m_actor_ref)
				local_client_id = m_game_mode->findPC(m_actor_ref).client_id;
			if(local_client_id >= 0) {
				if(dm->dismountClientVehicle(local_client_id))
					showHudNotification("Dismounted vehicle");
				else
					showHudNotification("Not currently inside a vehicle");
			}
		}
	} else if(event.keyDown('f') && !singlePlayerMode()) {
		if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode)) {
			int local_client_id = -1;
			if(actor)
				local_client_id = actor->clientId();
			else if(m_actor_ref)
				local_client_id = m_game_mode->findPC(m_actor_ref).client_id;
			if(local_client_id >= 0) {
				bool in_armed_vehicle = false;
				for(const auto &rv : dm->activeVehicles()) {
					if(rv.client_id == local_client_id && rv.has_cannon) {
						in_armed_vehicle = true;
						break;
					}
				}
				if(in_armed_vehicle) {
					const Intersection &isect = !m_isect.empty() ? m_isect : m_full_isect;
					float3 target_pos =
						actor ? actor->pos() + float3(8.0f, 0.0f, 0.0f) : float3(0, 0, 0);
					if(!isect.empty() && isect.distance() < (float)inf &&
					   isect.distance() > (float)-inf)
						target_pos = m_screen_ray.at(isect.distance());
					if(dm->fireClientVehicleCannon(local_client_id, target_pos))
						showHudNotification("Vehicle cannon fired!");
					else
						showHudNotification("Vehicle cannon recharging");
				}
			}
		}
	} else if(event.keyDown(InputKey::f8) && singlePlayerMode()) {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
		} else if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
		} else if(auto *sp = singlePlayerMode()) {
			if(!sp->useUtilityItem(getActor()))
				showHudNotification("No utility item (book/mine/chem/stealth boy) in inventory");
		}
	} else if(event.keyDown(InputKey::f9) && singlePlayerMode()) {
		quickSaveCampaign();
	} else if(event.keyDown(InputKey::f10) && singlePlayerMode()) {
		quickLoadCampaign();
	} else if(event.keyDown(InputKey::f11) && singlePlayerMode()) {
		openHubModal(HubModal::save_slots);
	} else if(event.keyDown('[')) {
		m_roof_slice_offset = clamp(m_roof_slice_offset - 10.0f, -40.0f, 40.0f);
		applyRoofSlice();
	} else if(event.keyDown(']')) {
		m_roof_slice_offset = clamp(m_roof_slice_offset + 10.0f, -40.0f, 40.0f);
		applyRoofSlice();
	} else if(event.keyDown('\\')) {
		m_roof_slice_offset = 0.0f;
		applyRoofSlice();
	} else if(event.keyDown('=') || event.keyDown('+')) {
		m_camera_zoom = clamp(m_camera_zoom + 0.125f, 0.5f, 2.0f);
		showHudNotification(stdFormat("Camera Zoom: %.0f%%", m_camera_zoom * 100.0f));
	} else if(event.keyDown('-')) {
		m_camera_zoom = clamp(m_camera_zoom - 0.125f, 0.5f, 2.0f);
		showHudNotification(stdFormat("Camera Zoom: %.0f%%", m_camera_zoom * 100.0f));
	}

	if(!mouse_over_hud && event.isMouseOverEvent() && event.mouseWheel() != 0) {
		float delta = event.mouseWheel() > 0 ? 0.125f : -0.125f;
		float prev = m_camera_zoom;
		m_camera_zoom = clamp(m_camera_zoom + delta, 0.5f, 2.0f);
		if(m_camera_zoom != prev)
			showHudNotification(stdFormat("Camera Zoom: %.0f%%", m_camera_zoom * 100.0f));
	}

	if(m_drag_selecting && (event.isMouseEvent() || event.isMouseOverEvent()))
		m_drag_end = event.mousePos();

	auto handleLeftClickWorld = [&]() {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
			return;
		}
		if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
			return;
		}
		Entity *entity = m_world->refEntity(m_isect);

		if(entity) {
			if(auto *clicked_actor = dynamic_cast<Actor *>(entity);
			   clicked_actor && clicked_actor->factionId() == 0 && !clicked_actor->isDead() &&
			   !m_game_mode->isValidIndex(m_game_mode->findPC(clicked_actor->ref()))) {
				const string &npc_tag = clicked_actor->tag();
				if(npc_tag == "Recruits") {
					openHubModal(HubModal::recruit);
				} else if(npc_tag == "Octavius" || npc_tag == "Kerr" ||
						  npc_tag == "IncMerchant" || npc_tag.starts_with("QM")) {
					openHubModal(HubModal::merchant);
				} else if(npc_tag == "Celsius" || npc_tag == "Timothy" ||
						  npc_tag == "Patches" || npc_tag.starts_with("Med")) {
					triggerBunkerMedic();
				} else if(npc_tag == "Barnaky" || npc_tag == "GenDekker") {
					triggerBunkerBriefing();
				} else if(npc_tag == "Smith" || npc_tag.starts_with("Mech")) {
					openHubModal(HubModal::mechanic);
				} else if(m_world->mapName() == "tut1.xml") {
					string text = lookupLocale("TUTO1_TUTOR_1_Q", "");
					if(text.empty())
						text = lookupLocale(
							"TUTO1_TUTOR_1_R",
							"Good work, Initiate! Step into the Exit Grid nearby to advance to "
							"Tactical Training.");
					showDialogue("Paladin Ziskele", text);
				} else {
					string title = npc_tag.empty() ? string(clicked_actor->proto().id) : npc_tag;
					if(title.empty())
						title = "Wasteland Ally";
					string speech_text;
					if(auto *sp = singlePlayerMode(); sp && !npc_tag.empty()) {
						string vm_speech = trySpeechForActor(sp->triggerVM(), npc_tag);
						if(!vm_speech.empty())
							speech_text = lookupLocale(vm_speech, vm_speech);
					}
					if(speech_text.empty() && !npc_tag.empty())
						speech_text = lookupLocale(npc_tag, "");
					if(speech_text.empty()) {
						speech_text =
							isBunkerMap() ?
								stdFormat("%s salutes. \"Stay sharp, Soldier. The Brotherhood "
										  "counts on your squad out there.\"",
										  title.c_str()) :
								stdFormat("%s nods grimly. \"Watch your flanks and clear the "
										  "hostiles in this sector.\"",
										  title.c_str());
					}
					showDialogue(title, speech_text);
				}
			} else {
				m_world->sendOrder(new InteractOrder(entity->ref()), m_actor_ref);
			}
		} else if(m_isect.isTile()) {
			// TODO: pixel intersect always returns distance == 0
			int3 wpos = int3(m_screen_ray.at(m_isect.distance()) + float3(0, 0.5f, 0));
			bool run =
				actor &&
				!event.pressed(
					InputModifier::lshift); // && distance(float3(wpos), actor->pos()) > 10.0f;
			auto *sp = singlePlayerMode();
			bool multi_all = sp && m_command_all_squad && sp->pcCount() > 1;
			bool multi_sel = sp && !multi_all && m_selected_pcs.size() > 1;
			bool uses_ap = sp && sp->combatMode() != CombatMode::real_time;

			if(multi_all && !uses_ap) {
				sp->moveSquadInFormation(float3(wpos), run);
			} else if(multi_all || multi_sel) {
				vector<int> move_indices;
				if(multi_all) {
					for(int i = 0; i < sp->pcCount(); i++)
						move_indices.push_back(i);
				} else {
					move_indices = m_selected_pcs;
				}

				int slot = 0;
				int moved_count = 0;
				for(int pc_idx : move_indices) {
					PlayableCharacter *member = sp->pcAt(pc_idx);
					Actor *member_actor =
						member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
					if(!member_actor || member_actor->isDead())
						continue;
					int3 offset(0, 0, 0);
					if(slot > 0) {
						int ring = (slot + 1) / 2;
						int side = (slot % 2 == 1) ? 1 : -1;
						offset = int3(side * ring * 3, 0, -ring * 2);
					}
					if(uses_ap) {
						SoldierRPG *mrpg = sp->soldierRPGForEntity(member->entityRef());
						if(!mrpg || mrpg->unconscious ||
						   (mrpg->in_vehicle && pc_idx != sp->activePCIndex()))
							continue;
						float member_ap = sp->movementAPCost(
							distance(member_actor->pos().xz(), float3(wpos + offset).xz()));
						if(mrpg->ap < member_ap)
							continue;
						mrpg->ap = max(0.0f, mrpg->ap - member_ap);
					}
					m_world->sendOrder(new MoveOrder(wpos + offset, run), member->entityRef());
					slot++;
					moved_count++;
				}
				if(uses_ap && moved_count == 0) {
					showHudNotification(
						sp->combatMode() == CombatMode::turn_based ?
							"Not enough AP to move - Press ENTER to End Turn" :
							"Not enough AP to move");
					return;
				}
			} else {
				if(sp) {
					float move_ap = 2.0f;
					if(actor) {
						float3 target_pos = float3(wpos);
						move_ap =
							sp->movementAPCost(distance(actor->pos().xz(), target_pos.xz()));
					}
					if(uses_ap && !sp->spendAP(move_ap)) {
						showHudNotification(
							sp->combatMode() == CombatMode::turn_based ?
								stdFormat(
									"Not enough AP to move (%.1f AP) - Press ENTER to End Turn",
									move_ap) :
								stdFormat("Not enough AP to move (%.1f AP)", move_ap));
						return;
					}
				}
				m_world->sendOrder(new MoveOrder(wpos, run), m_actor_ref);
			}
		}
	};

	if(event.isMouseOverEvent() && mouse_over_hud) {
		m_isect = m_full_isect = Intersection();
	} else if(event.isMouseOverEvent() && !mouse_over_hud) {
		int2 pick_pos = mouseToWorldScreen((int2)event.mousePos());
		m_screen_ray = screenRay(pick_pos);

		FlagsType flags = Flags::walkable_tile |
						  (Flags::entity & ~(Flags::projectile | Flags::impact | Flags::trigger));
		m_isect = m_viewer.pixelIntersect(pick_pos, {flags, m_actor_ref});
		Segment3F screen_ray(m_screen_ray.origin(), m_screen_ray.at(2048.0f));
		if(m_isect.empty() || m_isect.isTile())
			m_isect = m_viewer.trace(screen_ray, {flags, m_actor_ref});

		// TODO: pixel intersect may find an intersection, but the ray doesn't necessarily
		// has to intersect bounding box of the object
		m_full_isect = m_viewer.pixelIntersect(pick_pos, m_actor_ref);
		if(m_full_isect.empty())
			m_full_isect = m_viewer.trace(screen_ray, m_actor_ref);

		if(!m_full_isect.empty() && actor && !pc_unconscious) {
			// TODO: send it only, when no other order is in progress (or has been sent and
			// wasn't finished)
			if(m_full_isect.distance() < (float)inf && m_full_isect.distance() > (float)-inf) {
				float3 look_at = m_screen_ray.at(m_full_isect.distance());
				if(look_at != m_last_look_at &&
				   distance(look_at.xz(), actor->boundingBox().center().xz()) > 5.0f) {
					m_world->sendOrder(new LookAtOrder(look_at), m_actor_ref);
					m_last_look_at = look_at;
				}
			}
		}
	} else if(event.mouseButtonDown(InputButton::left) && !event.pressed(InputModifier::lctrl)) {
		if(singlePlayerMode() && !mouse_over_hud) {
			m_drag_selecting = true;
			m_drag_start = m_drag_end = event.mousePos();
		} else {
			handleLeftClickWorld();
		}
	} else if(event.mouseButtonUp(InputButton::left) && m_drag_selecting) {
		m_drag_selecting = false;
		m_drag_end = event.mousePos();
		int dx = std::abs(m_drag_end.x - m_drag_start.x);
		int dy = std::abs(m_drag_end.y - m_drag_start.y);
		if(max(dx, dy) > 12) {
			if(auto *sp = singlePlayerMode()) {
				FRect sel_rect(float2(float(min(m_drag_start.x, m_drag_end.x)),
									  float(min(m_drag_start.y, m_drag_end.y))),
							   float2(float(max(m_drag_start.x, m_drag_end.x)),
									  float(max(m_drag_start.y, m_drag_end.y))));
				vector<int> selected_pcs;
				int living_count = 0;
				for(int i = 0; i < sp->pcCount(); i++) {
					PlayableCharacter *member = sp->pcAt(i);
					Actor *act = member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
					if(!act || act->isDead())
						continue;
					living_count++;
					float2 center_scr = worldToViewport(act->boundingBox().center());
					float2 feet_scr = worldToViewport(act->pos());
					if(pointInRect(center_scr, sel_rect) || pointInRect(feet_scr, sel_rect))
						selected_pcs.push_back(i);
				}
				if(sp->combatMode() == CombatMode::itb && !selected_pcs.empty() &&
				   (selected_pcs.size() > 1 || selected_pcs[0] != sp->activePCIndex())) {
					showHudNotification("ITB: finish active soldier's turn first");
				} else if(selected_pcs.size() >= 2 && (int)selected_pcs.size() >= living_count &&
				   living_count > 1) {
					m_selected_pcs = selected_pcs;
					sp->selectPC(selected_pcs[0]);
					updatePC();
					m_command_all_squad = true;
					showHudNotification(stdFormat("Selected %d squad members (ALL SQUAD)",
												  (int)selected_pcs.size()));
				} else if(selected_pcs.size() >= 2) {
					m_selected_pcs = selected_pcs;
					sp->selectPC(selected_pcs[0]);
					updatePC();
					m_command_all_squad = false;
					showHudNotification(stdFormat("Selected %d of %d squad members",
												  (int)selected_pcs.size(), living_count));
				} else if(selected_pcs.size() == 1) {
					m_selected_pcs = selected_pcs;
					sp->selectPC(selected_pcs[0]);
					updatePC();
					m_command_all_squad = false;
					string name = sp->pcAt(selected_pcs[0]) ?
									  sp->pcAt(selected_pcs[0])->character().name() :
									  string("Soldier");
					showHudNotification(stdFormat("Selected %s", name.c_str()));
				}
			}
		} else if(!mouse_over_hud) {
			handleLeftClickWorld();
		}
	} else if(event.mouseButtonDown(InputButton::right) && actor) {
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
			return;
		}
		if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
			return;
		}
		bool shift_held = event.pressed(InputModifier::lshift);
		bool want_burst = m_prefer_burst || shift_held;
		auto pickAttackMode = [&](const Actor *a) -> Maybe<AttackMode> {
			if(!a || !want_burst)
				return none;
			const Weapon &weapon = a->inventory().weapon();
			if(weapon.proto().attack_modes & AttackMode::burst)
				return AttackMode::burst;
			if(shift_held && weapon.canKick())
				return AttackMode::kick;
			return none;
		};
		auto resolveAttackMode = [&](const Actor *a, Maybe<AttackMode> req_mode) -> AttackMode {
			if(req_mode)
				return *req_mode;
			if(a) {
				if(auto valid = a->validateAttackMode(none))
					return *valid;
				auto modes = a->inventory().weapon().attackModes();
				if(modes & AttackMode::single)
					return AttackMode::single;
				if(modes & AttackMode::burst)
					return AttackMode::burst;
				if(modes & AttackMode::throwing)
					return AttackMode::throwing;
			}
			return AttackMode::punch;
		};
		Maybe<AttackMode> mode = pickAttackMode(actor);

		const Intersection &target_isect = !m_isect.empty() ? m_isect : m_full_isect;
		if(!target_isect.empty()) {
			Entity *entity = m_world->refEntity(target_isect);
			float3 target_pos;
			if(!entity) {
				float dist = target_isect.distance();
				target_pos = (dist < (float)inf && dist > (float)-inf) ?
								 m_screen_ray.at(dist) :
								 m_viewer.refBBox(target_isect).center();
			} else {
				target_pos = entity->pos();
			}

			if(auto *sp = singlePlayerMode()) {
				if(const auto *rpg = asPtr(sp->activeSoldierRPG()); rpg && rpg->in_vehicle) {
					const auto &vinst = sp->activeVehicleInstance();
					const auto &vspec = vinst.spec();
					bool has_cannon = vspec.has_turret && sp->vehicleState().cannon_ammo > 0;
					if(has_cannon) {
						sp->fireVehicleCannon(target_pos);
						return;
					}
					bool can_port_fire = actor && vinst.canFireFromPort(actor->ref());
					if(!can_port_fire && actor && vinst.seatOf(actor->ref()) == -1 &&
					   !vinst.destroyed && vspec.firing_ports > 0) {
						const auto &pp = sp->vehicleState().passenger_pcs;
						int active_pc = sp->activePCIndex();
						for(int s = 0; s < (int)pp.size(); s++) {
							if(pp[s] == active_pc) {
								int first_port_seat = vspec.has_turret ? 2 : 1;
								if(s >= first_port_seat &&
								   (s - first_port_seat) < vspec.firing_ports)
									can_port_fire = true;
								break;
							}
						}
					}
					if(!can_port_fire) {
						showHudNotification("Cannot fire from this vehicle seat!");
						return;
					}
				}
			}

			auto sp = singlePlayerMode();
			bool multi_all = sp && m_command_all_squad && sp->pcCount() > 1;
			bool multi_sel = sp && !multi_all && m_selected_pcs.size() > 1;

			if(multi_all || multi_sel) {
				using CM = std::decay_t<decltype(sp->combatMode())>;
				bool uses_ap = sp->combatMode() != CM::real_time;

				vector<int> firing_indices;
				if(multi_all) {
					for(int i = 0; i < sp->pcCount(); i++)
						firing_indices.push_back(i);
				} else {
					firing_indices = m_selected_pcs;
				}

				int fired_count = 0;
				for(int pc_idx : firing_indices) {
					PlayableCharacter *member = sp->pcAt(pc_idx);
					Actor *member_actor =
						member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
					if(!member_actor || member_actor->isDead())
						continue;
					Maybe<AttackMode> member_mode = pickAttackMode(member_actor);
					if(uses_ap) {
						SoldierRPG *mrpg = sp->soldierRPGForEntity(member->entityRef());
						AttackMode eff_mode = resolveAttackMode(member_actor, member_mode);
						float ap_cost =
							float(sp->weaponAPCost(member_actor, eff_mode, sp->aimZone(member_actor)));
						if(!mrpg || mrpg->unconscious || mrpg->ap < ap_cost)
							continue;
						mrpg->ap = max(0.0f, mrpg->ap - ap_cost);
					}
					if(entity)
						m_world->sendOrder(new AttackOrder(member_mode, entity->ref()),
										   member->entityRef());
					else
						m_world->sendOrder(new AttackOrder(member_mode, target_pos),
										   member->entityRef());
					fired_count++;
				}
				if(uses_ap && fired_count == 0) {
					showHudNotification(
						sp->combatMode() == CM::turn_based ?
							"Not enough AP to attack - Press ENTER to End Turn" :
							"Not enough AP to attack");
				}
			} else {
				if(sp) {
					using CM = std::decay_t<decltype(sp->combatMode())>;
					int cur_aim = sp->aimZone(actor);
					m_aim_zone = cur_aim;
					AttackMode eff_mode = resolveAttackMode(actor, mode);
					int ap_cost = sp->weaponAPCost(actor, eff_mode, cur_aim);
					if(sp->combatMode() != CM::real_time && !sp->spendAP(float(ap_cost))) {
						showHudNotification(
							sp->combatMode() == CM::turn_based ?
								stdFormat("Not enough AP to attack (%d AP) - Press ENTER to End Turn",
										  ap_cost) :
								stdFormat("Not enough AP to attack (%d AP)", ap_cost));
						return;
					}
				}
				if(entity)
					m_world->sendOrder(new AttackOrder(mode, entity->ref()), m_actor_ref);
				else
					m_world->sendOrder(new AttackOrder(mode, target_pos), m_actor_ref);
			}
		}
	}
}

void Controller::update(double time_diff) {
	updatePC();

	auto resolution = m_gfx_device.window_ref->size();
	if(resolution != m_last_viewport_size && resolution.x > 0 && resolution.y > 0) {
		m_last_viewport_size = resolution;
		if(m_hud)
			m_hud->onResize(resolution);
	}
	Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	if(actor)
		audio::setListener(actor->pos(), actor->estimateMove(1.0f), normalize(float3(-1, 0, -1)));
	else {
		Ray3F mid_ray = screenRay(m_view_pos + resolution / 2);
		auto isect = m_world->trace(Segment3F(mid_ray.origin(), mid_ray.at(2048.0f)));
		if(isect) {
			float3 listener_pos = mid_ray.at(isect.distance());
			audio::setListener(listener_pos, float3(0, 0, 0), normalize(float3(-1, 0, -1)));
		}
	}

	if(actor && actor->isDead())
		actor = nullptr;

	if(const auto *sp = singlePlayerMode()) {
		m_aim_zone = sp->aimZone(actor);
		if(sp->combatMode() == CombatMode::itb) {
			int active_idx = sp->activePCIndex();
			if(m_selected_pcs.size() != 1 || m_selected_pcs[0] != active_idx)
				m_selected_pcs = {active_idx};
			m_command_all_squad = false;
		}
	}
	if(m_hud)
		m_hud->setPreferBurst(m_prefer_burst);

	if(m_god_mode && m_world->mode() == World::Mode::single_player && actor)
		healActor(actor);

	if(!m_is_exiting) {
		for(auto event : m_gfx_device.window_ref->inputEvents())
			onInput(event);
		if(!m_is_exiting)
			m_is_exiting = m_hud->exitRequested();
	}

	if(auto *sp = singlePlayerMode(); sp && sp->hasPendingCameraTarget()) {
		float3 cam_target = sp->consumePendingCameraTarget();
		m_view_pos = int2(worldToScreen(cam_target)) - resolution / 2;
	}

	// Smooth camera panning with Arrow keys or screen-edge cursor when no modal/dialogue/console is active
	{
		bool can_pan = !m_console->isVisible() && !m_video_player.isPlaying() &&
					   m_hub_modal == HubModal::none && !m_dialogue_open && !m_mp_chat_open;
		if(const auto *sp = singlePlayerMode();
		   sp && (sp->isDebriefPending() || sp->isMissionFailed()))
			can_pan = false;
		if(can_pan) {
			const auto &input = m_gfx_device.window_ref->inputState();
			float2 pan(0.0f, 0.0f);
			if(input.isKeyPressed(InputKey::left))
				pan.x -= 1.0f;
			if(input.isKeyPressed(InputKey::right))
				pan.x += 1.0f;
			if(input.isKeyPressed(InputKey::up))
				pan.y -= 1.0f;
			if(input.isKeyPressed(InputKey::down))
				pan.y += 1.0f;

			// Screen-edge scrolling when no HUD layer is open and mouse is within 10px of viewport border
			bool no_hud_layer = !m_hud || m_hud->selectedLayer() == hud::layer_none;
			if(m_mouse_seen_inside && no_hud_layer && !m_drag_selecting && resolution.x > 20 &&
			   resolution.y > 20) {
				int2 mp = m_last_mouse_pos;
				if(mp.x >= 0 && mp.y >= 0 && mp.x < resolution.x && mp.y < resolution.y) {
					constexpr int edge_px = 10;
					if(mp.x < edge_px)
						pan.x -= 1.0f;
					else if(mp.x >= resolution.x - edge_px)
						pan.x += 1.0f;
					if(mp.y < edge_px)
						pan.y -= 1.0f;
					else if(mp.y >= resolution.y - edge_px)
						pan.y += 1.0f;
				}
			}

			if(pan.x != 0.0f || pan.y != 0.0f) {
				pan = float2(clamp(pan.x, -1.0f, 1.0f), clamp(pan.y, -1.0f, 1.0f));
				constexpr float pan_speed = 650.0f;
				float step = pan_speed * float(min(time_diff, 0.1));
				m_view_pos += int2(int(std::round(pan.x * step)), int(std::round(pan.y * step)));
			}
		}
	}

	// Clamp camera within map world bounds (with 400px margin)
	if(int2 dims = m_world->tileMap().dimensions(); dims.x > 0 && dims.y > 0) {
		IRect map_rect = worldToScreen(IBox(int3(0, 0, 0), asXZY(dims, 256)));
		constexpr int margin = 400;
		int2 min_pos = map_rect.min() - int2(margin, margin);
		int2 max_pos = map_rect.max() - resolution + int2(margin, margin);
		if(min_pos.x > max_pos.x)
			min_pos.x = max_pos.x = (min_pos.x + max_pos.x) / 2;
		if(min_pos.y > max_pos.y)
			min_pos.y = max_pos.y = (min_pos.y + max_pos.y) / 2;
		m_view_pos = vclamp(m_view_pos, min_pos, max_pos);
	}

	// Squad-wide WorldViewer spectator sync
	if(auto *sp = singlePlayerMode()) {
		vector<EntityRef> alive_refs;
		for(int i = 0; i < sp->pcCount(); i++) {
			const PlayableCharacter *member = sp->pcAt(i);
			const Actor *act = member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
			if(act && !act->isDead())
				alive_refs.push_back(member->entityRef());
		}
		if(!alive_refs.empty())
			trySetSpectators(m_viewer, alive_refs);
	}

	if(m_video_player.isPlaying())
		m_video_player.update(time_diff);

	updateBackgroundMusic(time_diff);

	if(m_fow_enabled) {
		m_fow_accum += time_diff;
		if(m_fow_accum >= 0.2) {
			m_fow_accum = 0.0;
			updateFogOfWar();
		}
	}

	// Live keybind reload when updated in HudOptions
	if(uint32_t rev = hud::HudOptions::keybindRevision(); rev != m_keybind_revision) {
		m_keybind_revision = rev;
		m_config = Config("game");
	}

	// Dynamic lighting & spatial ambient emitter update
	{
		float dt = float(min(time_diff, 0.1));
		if(singlePlayerMode())
			m_lighting.setTimeOfDay(SinglePlayerMode::campaignState().campaign_hours);
		m_lighting.tick(dt);

		float3 listener_pos(0.0f, 0.0f, 0.0f);
		if(const Actor *act = m_world->refEntity<Actor>(m_actor_ref))
			listener_pos = act->pos();
		m_ambient.update(listener_pos, dt);
	}

	// Muzzle Flash & Tracer VFX: track newly spawned ranged projectiles
	{
		float dt = float(min(time_diff, 0.1));
		for(size_t i = 0; i < m_visual_tracers.size();) {
			m_visual_tracers[i].ttl -= dt;
			if(m_visual_tracers[i].ttl <= 0.0f) {
				m_visual_tracers[i] = m_visual_tracers.back();
				m_visual_tracers.pop_back();
			} else {
				i++;
			}
		}

		std::map<int, float3> next_proj_starts;
		for(int n = 0; n < m_world->entityCount(); n++) {
			const Projectile *proj = m_world->refEntity<Projectile>(n);
			if(!proj)
				continue;
			float3 ppos = proj->pos();
			auto it = m_active_projectile_starts.find(n);
			if(it == m_active_projectile_starts.end()) {
				next_proj_starts[n] = ppos;
				string pid = toLowerCopy(string(proj->proto().id));
				FColor col(1.0f, 0.92f, 0.45f, 1.0f);
				if(pid.find("plasma") != string::npos || pid.find("pulse") != string::npos)
					col = FColor(0.28f, 1.0f, 0.48f, 1.0f);
				else if(pid.find("laser") != string::npos)
					col = FColor(1.0f, 0.25f, 0.22f, 1.0f);
				else if(pid.find("gauss") != string::npos)
					col = FColor(0.45f, 0.85f, 1.0f, 1.0f);
				else if(pid.find("rocket") != string::npos || pid.find("flame") != string::npos)
					col = FColor(1.0f, 0.56f, 0.16f, 1.0f);

				float3 dir = proj->dir();
				VisualTracer tr;
				tr.from = ppos;
				tr.to = ppos + dir * 10.0f;
				tr.color = col;
				tr.max_ttl = 0.22f;
				tr.ttl = 0.22f;
				tr.proj_id = n;
				m_visual_tracers.push_back(tr);
				m_lighting.addDynamicFlash(ppos, col, 18.0f, 0.16f, 1.25f);
			} else {
				next_proj_starts[n] = it->second;
				for(auto &tr : m_visual_tracers) {
					if(tr.proj_id == n) {
						tr.to = ppos;
						tr.ttl = max(tr.ttl, 0.12f);
						break;
					}
				}
			}
		}
		m_active_projectile_starts = std::move(next_proj_starts);
	}

	// Ground Blood & Scorch Decals: track newly dying/dead actors & explosion impacts
	{
		auto addDecal = [&](const float3 &pos, const FColor &col, float radius) {
			if(m_ground_decals.size() >= s_max_ground_decals)
				m_ground_decals.pop_front();
			m_ground_decals.push_back({pos, col, radius});
		};

		std::set<int> cur_impacts;
		for(int n = 0; n < m_world->entityCount(); n++) {
			if(const Actor *a = m_world->refEntity<Actor>(n)) {
				if((a->isDead() || a->isDying()) && m_known_dead_actors.insert(n).second) {
					addDecal(a->pos(), FColor(0.38f, 0.04f, 0.04f, 0.62f), 11.0f);
					addDecal(a->pos() + float3(1.2f, 0.0f, -0.8f),
							 FColor(0.28f, 0.02f, 0.02f, 0.52f), 7.5f);
				}
			} else if(const Impact *imp = m_world->refEntity<Impact>(n)) {
				cur_impacts.insert(n);
				if(m_known_impacts.find(n) == m_known_impacts.end()) {
					const auto &ip = imp->proto();
					bool is_blast = (ip.type == ImpactType::area ||
									 ip.type == ImpactType::area_safe ||
									 ip.damage_type == DamageType::explosive ||
									 ip.damage_type == DamageType::fire ||
									 ip.damage_type == DamageType::plasma);
					if(is_blast) {
						float r = clamp(ip.range * 1.4f, 12.0f, 26.0f);
						addDecal(imp->pos(), FColor(0.06f, 0.05f, 0.04f, 0.62f), r);
						addDecal(imp->pos(), FColor(0.14f, 0.09f, 0.05f, 0.42f), r * 0.55f);
						m_lighting.addDynamicFlash(imp->pos(), FColor(1.0f, 0.65f, 0.25f, 1.0f),
												   clamp(ip.range * 2.5f, 24.0f, 56.0f), 0.35f,
												   1.8f);
					}
				}
			}
		}
		m_known_impacts = std::move(cur_impacts);
	}

	if(m_travel_active) {
		auto *sp = singlePlayerMode();
		float dt = float(time_diff);
		if(sp)
			sp->consumeWorldMapFuel(dt * 4.0f);
		int page = clamp(m_world_map_page, 0, s_world_map_pages_count - 1);
		int from_i = clamp(m_travel_from_idx, 0, s_world_map_nodes_per_page - 1);
		int to_i = clamp(m_travel_to_idx, 0, s_world_map_nodes_per_page - 1);
		float2 p0(s_world_map_pages[page][from_i].nx, s_world_map_pages[page][from_i].ny);
		float2 p1(s_world_map_pages[page][to_i].nx, s_world_map_pages[page][to_i].ny);
		float2 cur_pos = lerp(p0, p1, clamp(m_travel_progress, 0.0f, 1.0f));
		revealWorldFogAround(m_world_map_page, cur_pos);
		game::WorldTerrain terrain = game::sampleTerrain(cur_pos);
		m_travel_progress += (dt / 0.7f) * game::terrainSpeedMult(terrain);
		if(m_travel_progress >= 0.5f && !m_travel_encounter_checked) {
			m_travel_encounter_checked = true;
			string sp_title, sp_desc, enc_map;
			if(sp && sp->tryTriggerSpecialEncounter(sp_title, sp_desc, &enc_map)) {
				m_travel_active = false;
				if(!enc_map.empty() && !mapFileExists(enc_map))
					enc_map.clear();
				m_dialogue_launch_map = enc_map;
				showDialogue(std::move(sp_title), std::move(sp_desc));
			} else {
				auto enc_maps = discoverRandomEncounterMaps();
				string regional = sp ? sp->pickRegionalRandomEncounter() : string();
				if(!regional.empty() && !mapFileExists(regional))
					regional.clear();
				if(!regional.empty() || !enc_maps.empty()) {
					int outdoorsman = 0;
					if(sp) {
						if(auto *rpg = asPtr(sp->activeSoldierRPG())) {
							for(int i = 0; i < rpg->skill_count && i < 15; i++) {
								if(toLowerCopy(string(rpg->skillName(i))).find("outdoors") !=
								   string::npos) {
									outdoorsman = rpg->skills[i];
									break;
								}
							}
						}
					}
					float terrain_rate = game::terrainEncounterRate(terrain);
					float enc_chance =
						clamp(0.25f * terrain_rate - float(outdoorsman) * 0.002f, 0.04f, 0.45f);
					float roll = float(rand() % 1000) / 1000.0f;
					if(roll < enc_chance) {
						m_encounter_map =
							!regional.empty() ? regional : enc_maps[rand() % enc_maps.size()];
						m_travel_active = false;
						m_hub_modal = HubModal::encounter_prompt;
						m_modal_status.clear();
					}
				}
			}
		}
		if(m_travel_active && m_travel_progress >= 1.0f) {
			m_travel_progress = 1.0f;
			m_travel_active = false;
			m_travel_encounter_checked = false;
			m_hub_modal = HubModal::none;
			m_requested_map = m_travel_target_map;
			m_travel_target_map.clear();
		}
	} else if(m_hub_modal == HubModal::world_map && m_world_free_roam) {
		float2 delta = m_free_roam_target - m_free_roam_pos;
		float dist = distance(m_free_roam_target, m_free_roam_pos);
		auto *sp = singlePlayerMode();
		const auto &state = SinglePlayerMode::campaignState();
		string veh_low = toLowerCopy(state.vehicle);
		bool has_vehicle = veh_low.find("hummer") != string::npos ||
						   veh_low.find("armored") != string::npos ||
						   veh_low.find("apc") != string::npos ||
						   veh_low.find("buggy") != string::npos ||
						   veh_low.find("scouter") != string::npos ||
						   veh_low.find("tank") != string::npos ||
						   veh_low.find("nuke") != string::npos;
		game::WorldTerrain terrain = game::sampleTerrain(m_free_roam_pos);
		float terrain_mult = game::terrainSpeedMult(terrain);
		float speed = (has_vehicle ? 0.28f : 0.14f) * terrain_mult;

		if(dist > 0.002f) {
			float step = min(dist, speed * float(time_diff));
			if(sp) {
				bool had_fuel = sp->consumeWorldMapFuel(step * 40.0f);
				if(has_vehicle && !had_fuel) {
					speed = 0.14f * terrain_mult;
					step = min(dist, speed * float(time_diff));
					m_modal_status = "Out of fuel! Moving on foot (refuel at Bunker Mechanic).";
				}
			}
			m_free_roam_pos += (delta / dist) * step;
			m_free_roam_pos.x = clamp(m_free_roam_pos.x, 0.05f, 0.75f);
			m_free_roam_pos.y = clamp(m_free_roam_pos.y, 0.08f, 0.92f);
			revealWorldFogAround(m_world_map_page, m_free_roam_pos);
			m_free_roam_enc_dist += step;

			if(m_free_roam_enc_dist >= 0.16f) {
				m_free_roam_enc_dist = 0.0f;
				string sp_title, sp_desc, enc_map;
				if(sp && sp->tryTriggerSpecialEncounter(sp_title, sp_desc, &enc_map)) {
					m_free_roam_target = m_free_roam_pos;
					if(!enc_map.empty() && !mapFileExists(enc_map))
						enc_map.clear();
					m_dialogue_launch_map = enc_map;
					showDialogue(std::move(sp_title), std::move(sp_desc));
				} else {
					auto enc_maps = discoverRandomEncounterMaps();
					string regional = sp ? sp->pickRegionalRandomEncounter() : string();
					if(!regional.empty() && !mapFileExists(regional))
						regional.clear();
					if(!regional.empty() || !enc_maps.empty()) {
						int outdoorsman = 0;
						if(sp) {
							if(auto *rpg = asPtr(sp->activeSoldierRPG())) {
								for(int i = 0; i < rpg->skill_count && i < 15; i++) {
									if(toLowerCopy(string(rpg->skillName(i))).find("outdoors") !=
									   string::npos) {
										outdoorsman = rpg->skills[i];
										break;
									}
								}
							}
						}
						float terrain_rate = game::terrainEncounterRate(terrain);
						float enc_chance =
							clamp(0.25f * terrain_rate - float(outdoorsman) * 0.002f, 0.04f, 0.45f);
						float roll = float(rand() % 1000) / 1000.0f;
						if(roll < enc_chance) {
							m_free_roam_target = m_free_roam_pos;
							m_travel_target_map.clear();
							m_encounter_map = !regional.empty() ?
												  regional :
												  enc_maps[rand() % enc_maps.size()];
							m_hub_modal = HubModal::encounter_prompt;
							m_modal_status.clear();
						}
					}
				}
			}
		}

		// Snap/highlight nearest node if within proximity
		int page = clamp(m_world_map_page, 0, s_world_map_pages_count - 1);
		int best_node = -1;
		float best_dist = 0.065f;
		for(int i = 0; i < s_world_map_nodes_per_page; i++) {
			float2 npos(s_world_map_pages[page][i].nx, s_world_map_pages[page][i].ny);
			float d = distance(npos, m_free_roam_pos);
			if(d < best_dist) {
				best_dist = d;
				best_node = i;
			}
		}
		m_free_roam_near_node = best_node;
	}

	if(m_hud_toast_timer > 0.0f) {
		m_hud_toast_timer = max(0.0f, m_hud_toast_timer - float(time_diff));
		if(m_hud_toast_timer <= 0.0f)
			m_hud_toast.clear();
	}

	m_console->update(time_diff);
	m_hud->update(time_diff);
	if(m_hud->consumeCenterCameraRequest())
		centerCameraOnPC();
	m_target_info->update(time_diff);

	if(GameMode *game_mode = m_world->gameMode()) {
		UserMessage message = game_mode->userMessage(UserMessageType::main);

		bool not_empty = !message.text.empty();
		hud::animateValue(m_main_message.anim_time, time_diff * 10.0f, not_empty);
		if(not_empty || m_main_message.anim_time < 0.01f)
			m_main_message.message = message;
	}

	if(auto *sp = singlePlayerMode()) {
		string speech_tag = sp->consumeSpeechTag();
		if(!speech_tag.empty())
			handleSpeechTag(speech_tag);
		string toast = sp->consumeToast();
		if(!toast.empty()) {
			if(toast.starts_with("New Objective: ")) {
				string key = toast.substr(15);
				string resolved = lookupLocale(key, key);
				if(resolved.size() > 96)
					resolved = resolved.substr(0, 93) + "...";
				toast = "New Objective: " + resolved;
			} else if(toast.starts_with("Objective Complete: ")) {
				string key = toast.substr(20);
				string resolved = lookupLocale(key, key);
				if(resolved.size() > 96)
					resolved = resolved.substr(0, 93) + "...";
				toast = "Objective Complete: " + resolved;
			} else if(toast.starts_with("[Radio] ")) {
				size_t colon = toast.rfind(": ");
				if(colon != string::npos && colon + 2 < toast.size()) {
					string key = toast.substr(colon + 2);
					string resolved = lookupLocale(key, key);
					if(resolved.size() > 96)
						resolved = resolved.substr(0, 93) + "...";
					toast = toast.substr(0, colon + 2) + resolved;
				}
			} else if(toast.find(' ') == string::npos && toast.find('_') != string::npos) {
				string resolved = lookupLocale(toast, toast);
				if(resolved.size() > 110)
					resolved = resolved.substr(0, 107) + "...";
				toast = resolved;
			}
			showHudNotification(std::move(toast));
		}
		string pending_movie = tryConsumePendingMovie(sp->triggerVM());
		if(!pending_movie.empty())
			playMovie(pending_movie);
		string pending_gui = sp->consumePendingGuiOpen();
		if(!pending_gui.empty()) {
			string low_gui = toLowerCopy(pending_gui);
			if(low_gui.find("world") != string::npos || low_gui == "map")
				openHubModal(HubModal::world_map);
			else if(low_gui.find("merchant") != string::npos ||
					low_gui.find("barter") != string::npos ||
					low_gui.find("quartermaster") != string::npos)
				openHubModal(HubModal::merchant);
			else if(low_gui.find("recruit") != string::npos)
				openHubModal(HubModal::recruit);
			else if(low_gui.find("mechanic") != string::npos)
				openHubModal(HubModal::mechanic);
		}
	} else if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode)) {
		static const DeathMatch *s_chat_dm = nullptr;
		static size_t s_chat_seen = 0;
		static string s_chat_last_line;

		if(dm != s_chat_dm) {
			s_chat_dm = dm;
			s_chat_seen = 0;
			s_chat_last_line.clear();
		}

		const auto &chat_log = dm->chatLog();
		if(chat_log.empty()) {
			s_chat_seen = 0;
			s_chat_last_line.clear();
		} else if(chat_log.size() > s_chat_seen) {
			for(size_t i = s_chat_seen; i < chat_log.size(); i++)
				showHudNotification(chat_log[i], 4.5f);
			s_chat_seen = chat_log.size();
			s_chat_last_line = chat_log.back();
		} else if(chat_log.size() == s_chat_seen && chat_log.back() != s_chat_last_line) {
			size_t start_idx = chat_log.size() - 1;
			for(size_t i = chat_log.size(); i > 0; i--) {
				if(chat_log[i - 1] == s_chat_last_line) {
					start_idx = i;
					break;
				}
			}
			for(size_t i = start_idx; i < chat_log.size(); i++)
				showHudNotification(chat_log[i], 4.5f);
			s_chat_last_line = chat_log.back();
		} else if(chat_log.size() < s_chat_seen) {
			for(const auto &line : chat_log)
				showHudNotification(line, 4.5f);
			s_chat_seen = chat_log.size();
			s_chat_last_line = chat_log.back();
		}
	}

	{
		Entity *target_entity = m_world->refEntity(m_isect);
		Actor *target_actor = dynamic_cast<Actor *>(target_entity);
		Turret *target_turret = dynamic_cast<Turret *>(target_entity);
		float2 info_size = m_target_info->rect().size();
		float2 pos = (float2)m_last_mouse_pos - float2(info_size.x * 0.5f, info_size.y + 30.0f);
		pos.x = clamp(pos.x, 0.0f, (float)resolution.x - info_size.x);
		if(pos.y < 0.0f)
			pos.y = m_last_mouse_pos.y + 40.0f;
		m_target_info->setPos(pos);

		float hit_chance = 0.0f;
		bool has_ranged_weapon = false;
		if(actor) {
			const Weapon &weapon = actor->inventory().weapon();
			has_ranged_weapon = weapon.hasRangedAttack();
			if(!m_isect.empty() && has_ranged_weapon) {
				if(target_entity) {
					hit_chance = actor->estimateHitChance(weapon, target_entity);
				} else {
					FBox bbox = m_viewer.refBBox(m_isect);
					hit_chance = actor->estimateHitChance(weapon, bbox);
				}
			}
		}

		const PlayableCharacter *pc =
			target_actor ? m_game_mode->pc(m_game_mode->findPC(target_actor->ref())) : nullptr;
		const GameModeClient *gm_client = dynamic_cast<const GameModeClient *>(m_game_mode);
		if(gm_client && target_actor) {
			auto stats = gm_client->stats();
			for(const auto &stat : stats)
				if(stat.client_id == target_actor->clientId()) {
					m_target_info->setStats(stat);
					break;
				}
		}

		bool show_target_info = false;
		bool is_sp_target = singlePlayerMode() != nullptr;
		if(pc && target_actor) {
			m_target_info->setCharacter(make_shared<Character>(pc->character()));
			if(is_sp_target)
				m_target_info->setStats({target_actor->proto().id, -1, target_actor->armorClass(), 0});
			m_target_info->setHealth(target_actor->hitPoints() /
									 target_actor->proto().actor->hit_points);
			m_target_info->setHitChance(hit_chance);
			const GameClient *target_client = m_game_mode->client(target_actor->clientId());
			m_target_info->setName(is_sp_target ? pc->character().name() :
								   target_client ? target_client->nick_name :
												   target_actor->proto().id);
			show_target_info = true;
		} else if(target_actor && !target_actor->isDead()) {
			m_target_info->setCharacter(nullptr);
			m_target_info->setStats({target_actor->proto().id, -1,
									 is_sp_target ? target_actor->armorClass() : 0,
									 is_sp_target ? (target_actor->factionId() == 0 ? 0 : 1) : 0});
			float max_hp = target_actor->proto().actor->hit_points;
			m_target_info->setHealth(max_hp > 0.0f ? target_actor->hitPoints() / max_hp : 0.0f);
			m_target_info->setHitChance(hit_chance);
			m_target_info->setName(target_actor->proto().id);
			show_target_info = true;
		} else if(target_turret && !target_turret->isDead()) {
			m_target_info->setCharacter(nullptr);
			m_target_info->setStats({target_turret->proto().id, -1, is_sp_target ? 10 : 0,
									 is_sp_target ? 1 : 0});
			float max_hp = target_turret->proto().hit_points;
			m_target_info->setHealth(max_hp > 0.0f ? target_turret->hitPoints() / max_hp : 0.0f);
			m_target_info->setHitChance(hit_chance);
			m_target_info->setName(target_turret->proto().id);
			show_target_info = true;
		}

		m_target_info->setVisible(show_target_info);

		bool is_attackable =
			(target_actor && !target_actor->isDead()) || (target_turret && !target_turret->isDead());
		bool is_interactable =
			target_entity &&
			(target_entity->flags() & (Flags::door | Flags::container | Flags::item));
		bool is_destructible = target_entity && (target_entity->flags() & Flags::door);

		if(is_attackable)
			m_cursor_mode = CursorMode::attack;
		else if(is_interactable)
			m_cursor_mode = CursorMode::interact;
		else
			m_cursor_mode = CursorMode::none;

		m_show_cursor_hit_chance = has_ranged_weapon && (is_attackable || is_destructible);
		m_cursor_hit_chance = m_show_cursor_hit_chance ? hit_chance : 0.0f;
	}

	while(true) {
		string command = m_console->getCommand();
		if(command.empty())
			break;

		auto strings = splitWhitespace(command);
		if(strings.empty())
			continue;

		const string &cmd = strings[0];
		bool is_sp = m_world->mode() == World::Mode::single_player;

		if(cmd == "help") {
			printf("Available commands:\n"
				   "  help                      - show this help\n"
				   "  maps                      - list discovered maps with 0-based index\n"
				   "  map <name_or_index>       - switch to map by name or index (SP)\n"
				   "  mission <N>               - switch to missionNN.mod or missionNN.xml (SP)\n"
				   "  bunker <N>                - switch to bunkerNN.xml (SP)\n"
				   "  tut <id>                  - switch to tut<id>.xml (SP)\n"
				   "  next_map / prev_map       - cycle to next/previous map (SP, F5/F6)\n"
				   "  ui <target>               - inv|char|class|stats|options|none|hud_on|hud_off|menu\n"
				   "  spawn <proto_id> [count]  - spawn 1..10 enemy actors near cursor/player (SP)\n"
				   "  tp <x> <y> <z>            - teleport player to coordinates (SP)\n"
				   "  kill_all                  - kill all non-player living actors (SP)\n"
				   "  god [0|1]                 - toggle invulnerability (SP)\n"
				   "  heal                      - restore player HP to max (SP)\n"
				   "  use_item                  - use utility item (book/mine/chem/stealth boy) (F8, SP)\n"
				   "  save / load               - save or load campaign (F9/F10, SP)\n"
				   "  saves                     - open Save/Load Slots modal (F11, SP)\n"
				   "  log [0|1]                 - toggle combat/event log ticker (SP)\n"
				   "  unlock_all                - unlock all 22 missions, 5 bunkers & vehicles (SP)\n"
				   "  play_movie <name>         - play Bink .bik cutscene from data/movies/\n"
				   "  center                    - center camera on player\n"
				   "  debug <0|1>               - toggle debug overlay\n"
				   "  navi_debug <0|1>          - toggle navigation debug\n"
				   "  ai_debug <0|1>            - toggle AI debug\n"
				   "  time_mul <float>          - set simulation time multiplier (0..10)\n"
				   "  see_all <0|1>             - toggle visibility fog-of-war\n"
				   "  fow [0|1]                 - toggle Fog of War shroud overlay (F7)\n"
				   "  minimap [0|1]             - toggle tactical radar minimap (F6, SP)\n"
				   "  say <msg>                 - send multiplayer chat message (MP)\n"
				   "SP hotkeys: F2=combat mode, ENTER=end turn, Y=aim zone, X=sneak, W=overwatch,\n"
				   "  H=formation, T=stance, G=grenade, E=trap/switch/vehicle, F3=RadAway, F4=char create,\n"
				   "  U=stimpak, L=char sheet, M=world map, F5=swap weapon, F6=minimap, F7=FoW, F8=use item,\n"
				   "  F9/F10=quicksave/load, F11=save slots, Arrows=pan camera\n");
		} else if(cmd == "maps") {
			auto maps = discoverMaps();
			if(maps.empty()) {
				printf("No maps found under data/maps/\n");
			} else {
				for(int i = 0; i < (int)maps.size(); i++)
					printf("[%d] %s\n", i, maps[i].c_str());
			}
		} else if(cmd == "map") {
			if(!is_sp) {
				printf("map is only available in single player mode\n");
			} else if(strings.size() != 2) {
				printf("Usage: map <name_or_index>\n");
			} else {
				int idx = -1;
				if(parseInt(strings[1], idx)) {
					auto maps = discoverMaps();
					if(idx >= 0 && idx < (int)maps.size()) {
						m_requested_map = maps[idx];
						printf("Switching to map [%d]: %s\n", idx, m_requested_map.c_str());
					} else {
						printf("Error: map index %d out of range (0..%d)\n", idx,
							   (int)maps.size() - 1);
					}
				} else if(mapFileExists(strings[1])) {
					m_requested_map = strings[1];
				} else if(mapFileExists(strings[1] + ".mod")) {
					m_requested_map = strings[1] + ".mod";
				} else if(mapFileExists(strings[1] + ".xml")) {
					m_requested_map = strings[1] + ".xml";
				} else {
					printf("Error: map '%s' not found under data/maps/\n", strings[1].c_str());
				}
			}
		} else if(cmd == "mission") {
			int num = -1;
			if(!is_sp) {
				printf("mission is only available in single player mode\n");
			} else if(strings.size() != 2 || !parseInt(strings[1], num) || num < 0) {
				printf("Usage: mission <N>\n");
			} else {
				string mod_name = stdFormat("mission%02d.mod", num);
				string xml_name = stdFormat("mission%02d.xml", num);
				if(mapFileExists(mod_name))
					m_requested_map = mod_name;
				else if(mapFileExists(xml_name))
					m_requested_map = xml_name;
				else
					printf("Error: neither '%s' nor '%s' found under data/maps/\n",
						   mod_name.c_str(), xml_name.c_str());
			}
		} else if(cmd == "bunker") {
			int num = -1;
			if(!is_sp) {
				printf("bunker is only available in single player mode\n");
			} else if(strings.size() != 2 || !parseInt(strings[1], num) || num < 0) {
				printf("Usage: bunker <N>\n");
			} else {
				string xml_name = stdFormat("bunker%02d.xml", num);
				if(mapFileExists(xml_name))
					m_requested_map = xml_name;
				else
					printf("Error: '%s' not found under data/maps/\n", xml_name.c_str());
			}
		} else if(cmd == "tut") {
			if(!is_sp) {
				printf("tut is only available in single player mode\n");
			} else if(strings.size() != 2) {
				printf("Usage: tut <id>\n");
			} else {
				string xml_name = "tut" + strings[1] + ".xml";
				if(mapFileExists(xml_name))
					m_requested_map = xml_name;
				else
					printf("Error: '%s' not found under data/maps/\n", xml_name.c_str());
			}
		} else if(cmd == "next_map") {
			cycleMap(1);
		} else if(cmd == "prev_map") {
			cycleMap(-1);
		} else if(cmd == "ui") {
			if(strings.size() != 2) {
				printf("Usage: ui <inv|char|class|stats|options|none|hud_on|hud_off|menu>\n");
			} else {
				const string &target = strings[1];
				if(target == "inv")
					m_hud->showLayer(hud::layer_inventory);
				else if(target == "char")
					m_hud->showLayer(hud::layer_character);
				else if(target == "class")
					m_hud->showLayer(hud::layer_class);
				else if(target == "stats")
					m_hud->showLayer(hud::layer_stats);
				else if(target == "options")
					m_hud->showLayer(hud::layer_options);
				else if(target == "none") {
					m_hud_cycle_step = 0;
					m_hud->showLayer(hud::layer_none);
				} else if(target == "hud_on")
					m_hud->setVisible(true);
				else if(target == "hud_off")
					m_hud->setVisible(false);
				else if(target == "menu")
					m_is_exiting = 1;
				else
					printf("Invalid ui target: %s\n", target.c_str());
			}
		} else if(cmd == "spawn") {
			if(!is_sp) {
				printf("spawn is only available in single player mode\n");
			} else if(strings.size() < 2 || strings.size() > 3) {
				printf("Usage: spawn <proto_id> [count]\n");
			} else {
				int count = 1;
				if(strings.size() == 3) {
					if(!parseInt(strings[2], count)) {
						printf("Invalid spawn count: %s\n", strings[2].c_str());
						continue;
					}
					count = clamp(count, 1, 10);
				}
				ProtoIndex proto_idx = findProto(strings[1], ProtoId::actor);
				if(!proto_idx.isValid()) {
					printf("Error: unknown actor proto '%s'\n", strings[1].c_str());
					continue;
				}
				const Proto &proto = getProto(proto_idx);

				float3 base_pos(0.0f, 0.0f, 0.0f);
				bool have_pos = false;
				if(!m_isect.empty() && m_isect.distance() < (float)inf &&
				   m_isect.distance() > (float)-inf) {
					base_pos = m_screen_ray.at(m_isect.distance());
					have_pos = true;
				} else if(actor) {
					base_pos = actor->pos() + float3(6.0f, 0.0f, 6.0f);
					have_pos = true;
				}
				if(!have_pos) {
					printf("Error: no valid cursor or player position to spawn at\n");
					continue;
				}

				int spawned_count = 0;
				for(int i = 0; i < count; i++) {
					float3 offset(float(i % 3) * 4.0f, 0.0f, float(i / 3) * 4.0f);
					float3 spawn_pos = base_pos + offset;
					EntityRef ref = m_world->addNewEntity<Actor>(spawn_pos, proto);
					if(Actor *spawned = m_world->refEntity<Actor>(ref)) {
						spawned->setFactionId(1);
						spawned->fixPosition();
						spawned->attachAI<ActorBrain>(m_world.get());
						spawned_count++;
					}
				}
				printf("Spawned %d '%s' actor(s) near (%.1f, %.1f, %.1f)\n", spawned_count,
					   strings[1].c_str(), base_pos.x, base_pos.y, base_pos.z);
			}
		} else if(cmd == "tp") {
			float x = 0.0f, y = 0.0f, z = 0.0f;
			if(!is_sp || !actor) {
				printf("tp is only available for a living player in single player mode\n");
			} else if(strings.size() != 4 || !parseFloat(strings[1], x) ||
					  !parseFloat(strings[2], y) || !parseFloat(strings[3], z)) {
				printf("Usage: tp <x> <y> <z>\n");
			} else {
				actor->setPos(float3(x, y, z));
				actor->fixPosition();
				centerCameraOnPC();
				printf("Teleported player to (%.1f, %.1f, %.1f)\n", actor->pos().x, actor->pos().y,
					   actor->pos().z);
			}
		} else if(cmd == "kill_all" || cmd == "killall") {
			if(!is_sp) {
				printf("kill_all is only available in single player mode\n");
			} else {
				int killed = 0;
				for(int n = 0; n < m_world->entityCount(); n++) {
					Actor *other = m_world->refEntity<Actor>(n);
					if(!other || other->ref() == m_actor_ref ||
					   m_game_mode->isValidIndex(m_game_mode->findPC(other->ref())) ||
					   other->isDead() || other->isDying())
						continue;
					other->onImpact(DamageType::laser, 1e6f, float3(0, 0, 0), m_actor_ref);
					if(!other->isDead() && !other->isDying())
						m_world->removeEntity(other->ref());
					killed++;
				}
				printf("Killed %d non-player actor(s)\n", killed);
			}
		} else if(cmd == "god") {
			if(!is_sp) {
				printf("god is only available in single player mode\n");
			} else if(strings.size() == 1) {
				m_god_mode = !m_god_mode;
				printf("God mode: %s\n", m_god_mode ? "ON" : "OFF");
			} else if(strings.size() == 2) {
				bool enabled = false;
				if(!parseBool(strings[1], enabled)) {
					printf("Usage: god [0|1]\n");
				} else {
					m_god_mode = enabled;
					printf("God mode: %s\n", m_god_mode ? "ON" : "OFF");
				}
			} else {
				printf("Usage: god [0|1]\n");
			}
		} else if(cmd == "heal") {
			if(is_sp && actor) {
				int max_hp = int(actor->proto().actor->hit_points);
				healActor(actor);
				printf("Player healed to %d/%d HP\n", actor->hitPoints(), max_hp);
			} else {
				printf("heal is only available for a living player in single player mode\n");
			}
		} else if(cmd == "use_item") {
			if(auto *sp = singlePlayerMode(); is_sp && sp) {
				if(!sp->useUtilityItem(getActor())) {
					printf("No utility item (book/mine/chem/stealth boy) in inventory\n");
					showHudNotification("No utility item (book/mine/chem/stealth boy) in inventory");
				}
			} else {
				printf("use_item is only available in single player mode\n");
			}
		} else if(cmd == "save") {
			if(is_sp && singlePlayerMode())
				quickSaveCampaign();
			else
				printf("save is only available in single player mode\n");
		} else if(cmd == "load") {
			if(is_sp && singlePlayerMode())
				quickLoadCampaign();
			else
				printf("load is only available in single player mode\n");
		} else if(cmd == "saves") {
			if(is_sp && singlePlayerMode()) {
				m_console->setVisible(false);
				openHubModal(HubModal::save_slots);
			} else {
				printf("saves is only available in single player mode\n");
			}
		} else if(cmd == "log") {
			if(strings.size() == 1) {
				m_show_combat_log = !m_show_combat_log;
			} else if(strings.size() == 2) {
				bool enabled = false;
				if(!parseBool(strings[1], enabled)) {
					printf("Usage: log [0|1]\n");
					continue;
				}
				m_show_combat_log = enabled;
			} else {
				printf("Usage: log [0|1]\n");
				continue;
			}
			printf("Combat Log: %s\n", m_show_combat_log ? "ON" : "OFF");
		} else if(cmd == "unlock_all") {
			SinglePlayerMode::campaignState().unlock_all_missions = true;
			printf("Unlocked all 22 missions, 5 bunkers, and all vehicles!\n");
			showHudNotification("All 22 missions, 5 bunkers & vehicles unlocked!");
		} else if(cmd == "play_movie" || cmd == "movie") {
			if(strings.size() != 2) {
				printf("Usage: play_movie <name>\n");
			} else if(playMovie(strings[1])) {
				printf("Playing movie: %s\n", strings[1].c_str());
			} else {
				printf("Error: movie '%s' not found under data/movies/ or failed to open\n",
					   strings[1].c_str());
			}
		} else if(cmd == "center") {
			centerCameraOnPC();
		} else if(cmd == "say") {
			if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode); dm && !is_sp) {
				size_t pos = command.find("say");
				string msg;
				if(pos != string::npos) {
					pos += 3;
					while(pos < command.size() && std::isspace((unsigned char)command[pos]))
						pos++;
					msg = command.substr(pos);
				}
				while(!msg.empty() && std::isspace((unsigned char)msg.back()))
					msg.pop_back();
				if(msg.empty())
					printf("Usage: say <message>\n");
				else
					dm->sendChatMessage(msg);
			} else {
				printf("say is only available in multiplayer mode\n");
			}
		} else if(cmd == "fow") {
			if(strings.size() == 1) {
				m_fow_enabled = !m_fow_enabled;
			} else if(strings.size() == 2) {
				bool enabled = false;
				if(!parseBool(strings[1], enabled)) {
					printf("Usage: fow [0|1]\n");
					continue;
				}
				m_fow_enabled = enabled;
			} else {
				printf("Usage: fow [0|1]\n");
				continue;
			}
			if(m_fow_enabled) {
				if(m_fow_grid.empty())
					initFogOfWar();
				updateFogOfWar();
			}
			printf("Fog of War: %s\n", m_fow_enabled ? "ON" : "OFF");
			showHudNotification(m_fow_enabled ? "Fog of War: ON" : "Fog of War: OFF");
		} else if(cmd == "minimap") {
			if(strings.size() == 1) {
				m_show_minimap = !m_show_minimap;
			} else if(strings.size() == 2) {
				bool enabled = false;
				if(!parseBool(strings[1], enabled)) {
					printf("Usage: minimap [0|1]\n");
					continue;
				}
				m_show_minimap = enabled;
			} else {
				printf("Usage: minimap [0|1]\n");
				continue;
			}
			printf("Tactical Radar: %s\n", m_show_minimap ? "ON" : "OFF");
			showHudNotification(m_show_minimap ? "Tactical Radar: ON" : "Tactical Radar: OFF");
		} else if(strings.size() == 2) {
			const char *param = strings[1].c_str();
			if(cmd == "debug")
				m_show_debug_info = fromString<bool>(param);
			else if(cmd == "navi_debug")
				m_debug_navi = fromString<bool>(param);
			else if(cmd == "ai_debug")
				m_debug_ai = fromString<bool>(param);
			else if(cmd == "time_mul")
				m_time_multiplier = clamp(fromString<float>(param), 0.0f, 10.0f);
			else if(cmd == "see_all")
				m_viewer.setSeeAll(fromString<bool>(param));
			else
				printf("Invalid command: %s\n", cmd.c_str());
		} else {
			printf("Invalid command: %s\n", command.c_str());
		}
	}
}

void Controller::updateView(double time_diff) { m_viewer.update(time_diff); }

static string vehicleSpriteNameForType(const string &type) {
	string low = toLowerCopy(type);
	if(low == "hummer" || low.find("hummer") != string::npos)
		return "Vehicles/Hummer";
	if(low == "nukeapc" || low.find("nuke") != string::npos)
		return "Vehicles/NukeAPC";
	if(low == "apc" || low.find("armored") != string::npos)
		return "Vehicles/APC";
	if(low == "buggy" || low.find("buggy") != string::npos)
		return "Vehicles/Buggy";
	if(low == "scouter" || low.find("scout") != string::npos)
		return "Vehicles/Scouter";
	if(low == "tank" || low.find("tank") != string::npos)
		return "Vehicles/Tank";
	return type.empty() ? "" : ("Vehicles/" + type);
}

static bool tryAddVehicleSpriteToScene(SceneRenderer &scene_renderer, const string &vehicle_type,
									   const float3 &pos, float dir_angle) {
	string sprite_name = vehicleSpriteNameForType(vehicle_type);
	if(sprite_name.empty())
		return false;

	std::error_code ec;
	fs::path sp_path = fs::path("data/sprites") / (sprite_name + ".sprite");
	fs::path res_sp_path =
		fs::path(ResManager::instance().dataPath()) / "sprites" / (sprite_name + ".sprite");
	if(!fs::exists(sp_path, ec) && !fs::exists(res_sp_path, ec))
		return false;

	int idx = Sprite::find(sprite_name);
	if(!Sprite::isValidIndex(idx))
		return false;

	(void)Sprite::getPartial(sprite_name);
	const Sprite &spr = Sprite::get(idx);
	if(spr.isPartial() || spr.size() <= 0 || spr.imageCount() <= 0 || spr.paletteCount() <= 0)
		return false;

	int seq_id = spr.findSequence("Stand");
	if(seq_id < 0)
		seq_id = spr.findSequence("Idle");
	if(seq_id < 0)
		seq_id = 0;

	int chosen_seq = -1;
	int chosen_frame = -1;
	auto trySeq = [&](int s) -> bool {
		if(s < 0 || s >= spr.size())
			return false;
		if(spr.dirCount(s) <= 0 || spr.frameCount(s) <= 0)
			return false;
		int pal_id = spr[s].palette_id;
		if(pal_id < 0 || pal_id >= spr.paletteCount())
			return false;
		for(int f = 0; f < spr.frameCount(s); f++) {
			int img_base = spr.frame(s, f).id;
			if(img_base >= 0 && img_base < spr.imageCount()) {
				chosen_seq = s;
				chosen_frame = f;
				return true;
			}
		}
		return false;
	};

	if(!trySeq(seq_id)) {
		for(int s = 0; s < spr.size(); s++) {
			if(trySeq(s))
				break;
		}
	}
	if(chosen_seq < 0 || chosen_frame < 0)
		return false;

	int dir_count = spr.dirCount(chosen_seq);
	int dir_id = spr.findDir(chosen_seq, dir_angle);
	dir_id = ((dir_id % dir_count) + dir_count) % dir_count;
	if(spr.frame(chosen_seq, chosen_frame).id + dir_id >= spr.imageCount())
		dir_id = 0;

	IRect rect = spr.getRect(chosen_seq, chosen_frame, dir_id);
	if(rect.empty())
		return false;
	FRect tex_rect;
	auto tex = spr.getFrame(chosen_seq, chosen_frame, dir_id, tex_rect);
	if(!tex)
		return false;

	int3 bsz = spr.bboxSize();
	FBox bbox(float3(0.0f, 0.0f, 0.0f),
			  float3(float(max(1, bsz.x)), float(max(1, bsz.y)), float(max(1, bsz.z))));
	return scene_renderer.add(tex, rect, pos, bbox, ColorId::white, tex_rect, false);
}

void Controller::draw(Canvas2D &canvas) const {
	auto viewport = canvas.viewport();
	SceneRenderer scene_renderer(viewport, m_view_pos);
	scene_renderer.setZoom(m_camera_zoom);
	m_viewer.addToRender(scene_renderer);

	if(const auto *sp = singlePlayerMode(); sp && sp->vehicleState().active) {
		const auto &vs = sp->vehicleState();
		tryAddVehicleSpriteToScene(scene_renderer, vs.type, vs.pos, vs.dir_angle);
	} else if(const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode)) {
		for(const auto &rv : dm->activeVehicles())
			tryAddVehicleSpriteToScene(scene_renderer, rv.type, rv.pos, rv.dir_angle);
	}

	if(!m_isect.empty())
		scene_renderer.addBox(m_world->refBBox(m_isect), ColorId::yellow);

	if(m_debug_navi) {
		const NaviMap *navi_map = m_world->naviMap(m_actor_ref);
		if(navi_map)
			navi_map->visualize(scene_renderer, false);
	}
	m_last_path.visualize(3, scene_renderer);
	scene_renderer.render(canvas);
	drawLightingOverlay(canvas);
	drawFogOfWar(canvas);
	drawWorldOverlays(canvas);
	drawDragSelectionBox(canvas);

	if(m_show_debug_info)
		drawDebugInfo(canvas);

	m_hud->draw(canvas);
	m_target_info->draw(canvas);
	drawSquadBar(canvas);
	drawTacticalStatusStrip(canvas);
	drawTacticalToolbar(canvas);
	drawObjectiveHud(canvas);
	drawMinimap(canvas);
	drawCombatLog(canvas);
	drawMpChatBar(canvas);
	drawBunkerTopBar(canvas);
	drawHudNotification(canvas);
	drawTacticalPauseBadge(canvas);
	drawEnemyTurnBanner(canvas);
	drawHubModal(canvas);
	drawDialogueOverlay(canvas);
	drawDebriefModal(canvas);
	drawMissionFailedModal(canvas);
	drawCursorIndicator(canvas);

	if(m_video_player.isPlaying()) {
		float2 vp_size = float2(viewport.size());
		canvas.setMaterial({});
		canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.94f));

		float avail_w = max(160.0f, vp_size.x - 48.0f);
		float avail_h = max(120.0f, vp_size.y - 72.0f);
		float aspect = 4.0f / 3.0f;
		float draw_w = avail_w;
		float draw_h = draw_w / aspect;
		if(draw_h > avail_h) {
			draw_h = avail_h;
			draw_w = draw_h * aspect;
		}
		float2 tl((vp_size.x - draw_w) * 0.5f, (vp_size.y - draw_h) * 0.5f - 8.0f);
		FRect dest_rect(tl, tl + float2(draw_w, draw_h));
		m_video_player.draw(canvas, dest_rect);
		canvas.setMaterial({});
	}

	m_console->draw(canvas);

	if(!m_main_message.empty()) {
		auto &font = res::getFont("transformers_48");
		FRect rect(float2(viewport.width(), 30.0f));
		rect += float2(0.0f, m_console->rect().height());
		auto text_color = (IColor)mulAlpha(ColorId::white, m_main_message.anim_time);
		auto shadow_color = (IColor)mulAlpha(ColorId::black, m_main_message.anim_time);
		font.draw(canvas, rect, {text_color, shadow_color, HAlign::center}, m_main_message.text());
	}
}

int2 Controller::mouseToWorldScreen(int2 mouse_pos) const {
	if(m_camera_zoom == 1.0f || m_last_viewport_size.x <= 0 || m_last_viewport_size.y <= 0)
		return mouse_pos + m_view_pos;
	float2 vp_half = float2(m_last_viewport_size) * 0.5f;
	float2 world_center = float2(m_view_pos) + vp_half;
	float2 ws = world_center + (float2(mouse_pos) - vp_half) / m_camera_zoom;
	return int2((int)std::lround(ws.x), (int)std::lround(ws.y));
}

float2 Controller::worldToViewport(const float3 &world_pos) const {
	float2 ws = worldToScreen(world_pos);
	if(m_camera_zoom == 1.0f || m_last_viewport_size.x <= 0 || m_last_viewport_size.y <= 0)
		return ws - float2(m_view_pos);
	float2 vp_half = float2(m_last_viewport_size) * 0.5f;
	float2 world_center = float2(m_view_pos) + vp_half;
	return vp_half + (ws - world_center) * m_camera_zoom;
}

void Controller::drawLightingOverlay(Canvas2D &canvas) const {
	float2 vp_size = float2(canvas.viewport().size());
	FColor amb = m_lighting.sampleAmbient();
	float luma = 0.299f * amb.r + 0.587f * amb.g + 0.114f * amb.b;
	if(luma < 0.92f) {
		float darkness = clamp((1.0f - luma) * 0.42f, 0.0f, 0.34f);
		FColor tint(clamp(amb.r * 0.25f, 0.0f, 0.2f), clamp(amb.g * 0.25f, 0.0f, 0.2f),
					clamp(amb.b * 0.35f, 0.0f, 0.28f), darkness);
		canvas.setMaterial({});
		canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), tint);
	}

	for(const auto &light : m_lighting.lights()) {
		if(light.intensity > 0.05f) {
			float2 sp = worldToViewport(light.pos);
			float r = clamp(light.radius * 2.2f * m_camera_zoom, 16.0f, 140.0f);
			float base_alpha = (light.ttl < 0.0f) ? 0.14f : 0.18f;
			float alpha = clamp(light.intensity * base_alpha, 0.04f, 0.28f);
			canvas.setMaterial({});
			canvas.addFilledEllipse(sp, float2(r, r * 0.65f), mulAlpha(light.color, alpha), 18);
		}
	}
}

hud::TacticalCursor Controller::computeTacticalCursor(string &out_label) const {
	out_label.clear();
	const auto *sp = singlePlayerMode();
	if(sp && sp->isEnemyTurn()) {
		out_label = "ENEMY TURN";
		return hud::TacticalCursor::blocked;
	}

	const Actor *pc_actor = m_world->refEntity<Actor>(m_actor_ref);
	const Entity *target_entity = m_isect.empty() ? nullptr : m_world->refEntity(m_isect);
	const Actor *target_actor = dynamic_cast<const Actor *>(target_entity);
	const Turret *target_turret = dynamic_cast<const Turret *>(target_entity);

	// Ctrl held in combat with a grenade in inventory -> grenade targeting cursor
	if(pc_actor && sp && sp->isInCombat() && !m_isect.empty()) {
		const auto &input = m_gfx_device.window_ref->inputState();
		if(input.isKeyPressed(InputKey::lctrl) || input.isKeyPressed(InputKey::rctrl)) {
			const auto &inv = pc_actor->inventory();
			bool has_grenade = false;
			for(int i = 0; i < inv.size(); i++) {
				string id_low = toLowerCopy(inv[i].item.id());
				string nm_low = toLowerCopy(inv[i].item.name());
				if(id_low.find("grenade") != string::npos ||
				   nm_low.find("grenade") != string::npos) {
					has_grenade = true;
					break;
				}
			}
			if(has_grenade) {
				out_label = "GRENADE";
				return hud::TacticalCursor::grenade;
			}
		}
	}

	if(target_actor) {
		if(target_actor->isDead()) {
			out_label = "LOOT";
			return hud::TacticalCursor::loot;
		}
		bool is_pc = m_game_mode && m_game_mode->isValidIndex(m_game_mode->findPC(target_actor->ref()));
		const SoldierRPG *pc_rpg = sp ? sp->soldierRPGForEntity(m_actor_ref) : nullptr;
		if(!is_pc && pc_rpg && pc_rpg->sneaking) {
			out_label = "STEAL";
			return hud::TacticalCursor::steal;
		}
		if(target_actor->factionId() == 0 && !is_pc) {
			out_label = "TALK";
			return hud::TacticalCursor::talk;
		}
		if(is_pc) {
			float max_hp = target_actor->proto().actor->hit_points;
			if(max_hp > 0.0f && target_actor->hitPoints() < max_hp * 0.75f) {
				out_label = "HEAL";
				return hud::TacticalCursor::heal;
			}
			out_label = "ALLY";
			return hud::TacticalCursor::talk;
		}
		int cur_aim = sp ? sp->aimZone(pc_actor) : m_aim_zone;
		if(cur_aim != 0)
			return hud::TacticalCursor::aimed;
		if(m_prefer_burst)
			return hud::TacticalCursor::burst;
		return hud::TacticalCursor::attack;
	}

	if(target_turret && !target_turret->isDead()) {
		if(target_turret->factionId() == 0) {
			if(target_turret->hitPoints() < int(target_turret->proto().hit_points)) {
				out_label = "REPAIR";
				return hud::TacticalCursor::repair;
			}
			out_label = "ALLY";
			return hud::TacticalCursor::talk;
		}
		int cur_aim = sp ? sp->aimZone(pc_actor) : m_aim_zone;
		if(cur_aim != 0)
			return hud::TacticalCursor::aimed;
		if(m_prefer_burst)
			return hud::TacticalCursor::burst;
		return hud::TacticalCursor::attack;
	}

	if(target_entity) {
		if(target_entity->flags() & Flags::door) {
			out_label = "DOOR";
			return hud::TacticalCursor::lockpick;
		}
		if(target_entity->flags() & (Flags::container | Flags::item)) {
			out_label = "LOOT";
			return hud::TacticalCursor::loot;
		}
	}

	if(!m_isect.empty()) {
		float3 isect_pos = m_screen_ray.at(m_isect.distance());
		if(sp && sp->vehicleState().active &&
		   distance(isect_pos.xz(), sp->vehicleState().pos.xz()) < 14.0f) {
			if(sp->vehicleState().passenger_pcs.empty() &&
			   sp->vehicleState().hp < sp->vehicleState().max_hp) {
				out_label = "REPAIR";
				return hud::TacticalCursor::repair;
			}
			out_label = "VEHICLE";
			return hud::TacticalCursor::vehicle;
		}

		for(int n = 0; n < m_world->entityCount(); n++) {
			const Trigger *trig = m_world->refEntity<Trigger>(n);
			if(!trig || !trig->isActive())
				continue;
			FBox bb = trig->boundingBox();
			float half_r = max(bb.width(), bb.depth()) * 0.5f;
			float dist_xz = distance(isect_pos.xz(), bb.center().xz());
			auto cid = trig->classId();
			if(cid == TriggerClassId::trap_zone && sp && sp->isTrapDetected(trig->ref()) &&
			   dist_xz <= max(8.0f, half_r + 3.0f)) {
				out_label = "TRAP";
				return hud::TacticalCursor::traps;
			}
			if(cid == TriggerClassId::switch_zone && dist_xz <= max(8.0f, half_r + 3.0f)) {
				out_label = "SCIENCE";
				return hud::TacticalCursor::science;
			}
			if(cid == TriggerClassId::vehicle_zone && sp && !sp->vehicleState().active &&
			   dist_xz <= max(12.0f, half_r + 4.0f)) {
				const auto &cs = SinglePlayerMode::campaignState();
				int max_hp = 250, seats = 4;
				float max_fuel = 100.0f;
				SinglePlayerMode::vehicleStatsForType(cs.vehicle, max_hp, max_fuel, seats);
				if(cs.vehicle_hp > 0 && cs.vehicle_hp < max_hp) {
					out_label = "REPAIR";
					return hud::TacticalCursor::repair;
				}
				if(cs.vehicle != "None (On Foot)") {
					out_label = "VEHICLE";
					return hud::TacticalCursor::vehicle;
				}
			}
			if(cid == TriggerClassId::exit_zone && dist_xz <= max(10.0f, half_r + 2.0f)) {
				out_label = "EXIT";
				return hud::TacticalCursor::exit_grid;
			}
		}
	}

	if(m_isect.isTile() && pc_actor) {
		float3 wpos = m_screen_ray.at(m_isect.distance());
		if(sp && sp->combatMode() != CombatMode::real_time) {
			float ap_cost = sp->movementAPCost(distance(pc_actor->pos().xz(), wpos.xz()));
			const SoldierRPG *rpg = sp->soldierRPGForEntity(m_actor_ref);
			if(rpg && ap_cost > rpg->ap) {
				out_label = stdFormat("%.0f AP", ap_cost);
				return hud::TacticalCursor::move_far;
			}
		}
		return hud::TacticalCursor::move_ok;
	}

	return hud::TacticalCursor::blocked;
}

void Controller::drawCursorIndicator(Canvas2D &canvas) const {
	if(m_hub_modal != HubModal::none || m_dialogue_open)
		return;
	if(const auto *sp = singlePlayerMode(); sp && sp->isDebriefPending())
		return;
	const auto *sp_cur = singlePlayerMode();
	bool enemy_turn = sp_cur && sp_cur->isEnemyTurn();
	if(!enemy_turn && m_cursor_mode == CursorMode::none && !m_show_cursor_hit_chance &&
	   m_isect.empty())
		return;

	float2 center = float2(m_last_mouse_pos);
	string cursor_label;
	hud::TacticalCursor tcur = computeTacticalCursor(cursor_label);
	if(enemy_turn || m_cursor_mode != CursorMode::none || m_isect.isTile() || m_isect.isEntity())
		hud::drawTacticalCursor(canvas, center, tcur, cursor_label);

	if(m_show_cursor_hit_chance) {
		auto &font = res::getFont("liberation_16");
		float clamped = clamp(m_cursor_hit_chance, 0.0f, 1.0f);
		int cur_aim = m_aim_zone;
		if(const auto *sp = singlePlayerMode())
			cur_aim = sp->aimZone(m_world->refEntity<Actor>(m_actor_ref));
		string pct_text = cur_aim != 0 ?
							  stdFormat("%.0f%% [%s]", clamped * 100.0f, aimZoneShort(cur_aim)) :
							  stdFormat("%.0f%%", clamped * 100.0f);
		float2 text_size = float2(font.evalExtents(pct_text).size());
		float2 vp_size = float2(canvas.viewport().size());

		float2 badge_pos = center + float2(14.0f, -text_size.y - 8.0f);
		badge_pos.x = clamp(badge_pos.x, 4.0f, max(4.0f, vp_size.x - text_size.x - 12.0f));
		badge_pos.y = clamp(badge_pos.y, 4.0f, max(4.0f, vp_size.y - text_size.y - 8.0f));

		FRect badge_rect(badge_pos - float2(4.0f, 2.0f), badge_pos + text_size + float2(4.0f, 2.0f));
		FColor badge_accent = clamped >= 0.7f  ? FColor(0.35f, 1.0f, 0.45f, 0.95f) :
							  clamped >= 0.35f ? FColor(1.0f, 0.85f, 0.25f, 0.95f) :
												 FColor(1.0f, 0.35f, 0.25f, 0.95f);

		canvas.setMaterial({});
		canvas.addFilledRect(badge_rect, FColor(0.05f, 0.05f, 0.08f, 0.78f));
		canvas.addRect(badge_rect, mulAlpha(badge_accent, 0.75f));
		font.draw(canvas, badge_pos, {(IColor)badge_accent, ColorId::black}, pct_text);
	}

	// Awareness perk: show exact HP and equipped weapon when hovering a hostile Actor
	if(const auto *sp = singlePlayerMode(); sp && sp->hasAwareness() && !m_isect.empty()) {
		const Actor *target_actor = m_world->refEntity<Actor>(m_isect);
		if(target_actor && !target_actor->isDead() && target_actor->factionId() != 0 &&
		   !m_game_mode->isValidIndex(m_game_mode->findPC(target_actor->ref()))) {
			auto &font = res::getFont("liberation_16");
			int cur_hp = int(target_actor->hitPoints());
			int max_hp = int(target_actor->proto().actor->hit_points);
			const Weapon &tw = target_actor->inventory().weapon();
			string wname = tw.isDummy() ? string("Unarmed") :
										  (!tw.name().empty() ? tw.name() : tw.id());
			string aware_text = stdFormat("HP: %d/%d | %s", cur_hp, max_hp, wname.c_str());
			float2 text_size = float2(font.evalExtents(aware_text).size());
			float2 vp_size = float2(canvas.viewport().size());

			float2 pos = center + float2(14.0f, 10.0f);
			pos.x = clamp(pos.x, 4.0f, max(4.0f, vp_size.x - text_size.x - 12.0f));
			pos.y = clamp(pos.y, 4.0f, max(4.0f, vp_size.y - text_size.y - 8.0f));

			FRect rect(pos - float2(5.0f, 3.0f), pos + text_size + float2(5.0f, 3.0f));
			canvas.setMaterial({});
			canvas.addFilledRect(rect, FColor(0.04f, 0.07f, 0.05f, 0.88f));
			canvas.addRect(rect, FColor(1.0f, 0.78f, 0.25f, 0.92f));
			font.draw(canvas, pos, {(IColor)FColor(1.0f, 0.92f, 0.55f, 1.0f), ColorId::black},
					  aware_text);
		}
	}
}

void Controller::drawDebugInfo(Canvas2D &out) const {
	auto &font = res::getFont("liberation_16");

	if(m_debug_ai) {
		for(int n = 0; n < m_world->entityCount(); n++) {
			const ThinkingEntity *entity = m_world->refEntity<ThinkingEntity>(n);
			const Brain *ai = entity ? entity->AI() : nullptr;
			if(ai) {
				string status = ai->status();
				FBox bbox = entity->boundingBox();
				float2 top_pt = worldToViewport(float3(bbox.center().x, bbox.max().y, bbox.center().z));
				FRect text_rect = FRect(float2(200, 50)) + top_pt;
				text_rect -= float2(text_rect.width() * 0.5f, 0.0f);
				font.draw(out, text_rect, {ColorId::white, ColorId::black, HAlign::center}, status);
			}
		}
	}

	Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	Actor *target_actor = m_world->refEntity<Actor>(m_isect);
	float3 isect_pos = m_screen_ray.at(m_isect.distance());

	const char *navi_status = "";
	if(m_debug_navi) {
		const NaviMap *navi_map = m_world->naviMap(m_actor_ref);
		if(navi_map) {
			int src = navi_map->findQuad((int3)actor->pos(), actor->ref().index());
			int dst = navi_map->findQuad((int3)isect_pos);
			navi_status = navi_map->isReachable(src, dst) ? "reachable" : "unreachable";
		}
	}

	TextFormatter fmt;
	fmt("View:(%)\nRay:(%) %\n", m_view_pos, isect_pos, navi_status);

	if(actor) {
		float3 actor_pos = actor->pos();
		fmt("Actor pos:(%)\nHP: % ", int3(actor_pos), actor->hitPoints());
		if(target_actor)
			fmt("Target HP: %", target_actor->hitPoints());

		const Weapon &weapon = actor->inventory().weapon();
		if(!m_isect.empty() && weapon.hasRangedAttack()) {
			const Entity *target_entity = m_world->refEntity(m_isect);
			float hit_chance = target_entity ?
								   actor->estimateHitChance(weapon, target_entity) :
								   actor->estimateHitChance(weapon, m_viewer.refBBox(m_isect));
			fmt.stdFormat("\nHit chance: %.0f%%", hit_chance * 100.0f);
		}
		fmt("\n\n");
	}

	fmt("%", s_profiler_stats);

	int2 extents = font.evalExtents(fmt.text()).size();
	extents.y = (extents.y + 19) / 20 * 20;
	int2 pos = out.viewport().max() - extents - int2(4, 4);
	out.addFilledRect(FRect((float2)pos, (float2)out.viewport().size()),
					  FColor(0.0f, 0.0f, 0.0f, 0.3f));
	font.draw(out, (float2)(pos + int2(2, 2)), {ColorId::white, ColorId::black}, fmt.text());
}

bool Controller::handleSquadBarClick(float2 pos) {
	auto *sp = singlePlayerMode();
	if(!sp || sp->pcCount() <= 1)
		return false;

	auto &font = res::getFont("liberation_16");
	float x = 12.0f;
	float y = 12.0f;
	float pad_x = 8.0f;
	float pad_y = 4.0f;

	for(int i = 0; i < sp->pcCount(); i++) {
		const PlayableCharacter *member = sp->pcAt(i);
		if(!member)
			continue;

		const Actor *member_actor = m_world->refEntity<Actor>(member->entityRef());
		bool alive = member_actor && !member_actor->isDead();
		int hp = alive ? int(member_actor->hitPoints()) : 0;
		string label = alive ? stdFormat("[%d] %s %dHP", i + 1, member->character().name().c_str(), hp) :
							   stdFormat("[%d] %s DEAD", i + 1, member->character().name().c_str());

		float2 text_size = float2(font.evalExtents(label).size());
		FRect card(float2(x, y), float2(x + text_size.x + pad_x * 2.0f, y + text_size.y + pad_y * 2.0f));
		if(pointInRect(pos, card)) {
			if(sp->combatMode() == CombatMode::itb && i != sp->activePCIndex()) {
				showHudNotification("ITB: finish active soldier's turn first");
				return true;
			}
			sp->selectPC(i);
			updatePC();
			m_command_all_squad = false;
			m_selected_pcs = {i};
			centerCameraOnPC();
			return true;
		}
		x = card.ex() + 6.0f;
	}

	string all_label = m_command_all_squad ? "[0] ALL: ON" : "[0] All";
	float2 all_size = float2(font.evalExtents(all_label).size());
	FRect all_rect(float2(x, y), float2(x + all_size.x + pad_x * 2.0f, y + all_size.y + pad_y * 2.0f));
	if(pointInRect(pos, all_rect)) {
		if(sp->combatMode() == CombatMode::itb) {
			showHudNotification("ITB: finish active soldier's turn first");
			return true;
		}
		m_command_all_squad = !m_command_all_squad;
		m_selected_pcs.clear();
		if(m_command_all_squad) {
			for(int i = 0; i < sp->pcCount(); i++) {
				const PlayableCharacter *member = sp->pcAt(i);
				const Actor *act = member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
				if(act && !act->isDead())
					m_selected_pcs.push_back(i);
			}
		} else {
			m_selected_pcs.push_back(sp->activePCIndex());
		}
		return true;
	}

	return false;
}

void Controller::applyRoofSlice() {
	trySetRoofSliceOffset(m_viewer, m_roof_slice_offset);
	m_viewer.setRoofCutaway(true);
	m_viewer.setHideOccluders(m_peek_occluders);
	if(m_roof_slice_offset < -0.5f) {
		showHudNotification(stdFormat("Roof Slice: %.0f", m_roof_slice_offset));
	} else if(m_roof_slice_offset > 0.5f) {
		showHudNotification(stdFormat("Roof Slice: +%.0f", m_roof_slice_offset));
	} else {
		showHudNotification("Roof Slice: Reset (Auto Cutaway)");
	}
}

bool Controller::handleTacticalToolbarClick(float2 pos) {
	if(m_hub_modal != HubModal::none || m_dialogue_open || m_video_player.isPlaying())
		return false;
	auto *sp = singlePlayerMode();
	if(!sp || sp->isDebriefPending() || sp->isMissionFailed())
		return false;

	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(m_gfx_device.window_ref->size());
	Actor *actor = getActor();
	if(actor && actor->isDead())
		actor = nullptr;
	bool has_log = m_show_combat_log && !m_combat_log.empty();
	bool show_steal = !isBunkerMap() || m_config.keyForAction("steal", 'k') != 'k';
	auto btns = layoutTacticalToolbar(vp_size, font, sp, actor, m_config, has_log, show_steal);

	bool pc_unconscious = false;
	if(const auto *rpg = asPtr(sp->activeSoldierRPG()); rpg && rpg->unconscious)
		pc_unconscious = true;

	for(const auto &btn : btns) {
		if(!pointInRect(pos, btn.rect))
			continue;
		if(sp->isEnemyTurn() && btn.action_id != 1) {
			showHudNotification("Enemy turn in progress!");
			return true;
		}
		switch(btn.action_id) {
		case 0: // [F5] Swap
			if(pc_unconscious) {
				showHudNotification("Active soldier is unconscious!");
			} else if(actor) {
				trySwapActiveWeapon(actor);
			}
			break;
		case 1: { // [F2] Mode
			CombatMode next = sp->cycleCombatMode();
			if(next == CombatMode::itb) {
				m_command_all_squad = false;
				m_selected_pcs = {sp->activePCIndex()};
			}
			break;
		}
		case 2: // [Y] Aim
			if(pc_unconscious) {
				showHudNotification("Active soldier is unconscious!");
			} else {
				int requested_zone = (sp->aimZone(actor) + 1) % 6;
				sp->setAimZone(requested_zone, actor);
				m_aim_zone = sp->aimZone(actor);
				if(requested_zone != 0 && m_aim_zone == 0)
					showHudNotification("Aim Zone: Torso (Fast Shot)");
				else
					showHudNotification(stdFormat("Aim Zone: %s", aimZoneDetail(m_aim_zone)));
			}
			break;
		case 3: // [X] Sneak
			if(pc_unconscious)
				showHudNotification("Active soldier is unconscious!");
			else
				sp->toggleSneak();
			break;
		case 4: // [W] Overwatch
			if(pc_unconscious)
				showHudNotification("Active soldier is unconscious!");
			else
				sp->toggleOverwatch();
			break;
		case 5: // [G] Grenade
			if(pc_unconscious) {
				showHudNotification("Active soldier is unconscious!");
			} else {
				const Intersection &isect = !m_isect.empty() ? m_isect : m_full_isect;
				float3 target_pos =
					actor ? actor->pos() + float3(6.0f, 0.0f, 0.0f) : float3(0, 0, 0);
				if(!isect.empty() && isect.distance() < (float)inf &&
				   isect.distance() > (float)-inf)
					target_pos = m_screen_ray.at(isect.distance());
				sp->throwGrenade(target_pos);
			}
			break;
		case 6: // [H] Form
			sp->cycleSquadFormation();
			showHudNotification(
				stdFormat("Squad Formation: %s",
						  SinglePlayerMode::formationName(sp->squadFormation())));
			break;
		case 7: // [T] AI
			sp->cycleSquadStance();
			showHudNotification(
				stdFormat("Squad Stance: %s", SinglePlayerMode::stanceName(sp->squadStance())));
			break;
		case 8: // [K] Steal
			if(pc_unconscious)
				showHudNotification("Active soldier is unconscious!");
			else
				sp->tryStealNearby();
			break;
		}
		return true;
	}
	return false;
}

void Controller::drawTacticalToolbar(Canvas2D &canvas) const {
	if(m_hub_modal != HubModal::none || m_dialogue_open || m_video_player.isPlaying())
		return;
	const auto *sp = singlePlayerMode();
	if(!sp || sp->isDebriefPending() || sp->isMissionFailed())
		return;

	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	const Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	if(actor && actor->isDead())
		actor = nullptr;
	bool has_log = m_show_combat_log && !m_combat_log.empty();
	bool show_steal = !isBunkerMap() || m_config.keyForAction("steal", 'k') != 'k';
	auto btns = layoutTacticalToolbar(vp_size, font, sp, actor, m_config, has_log, show_steal);

	const TacticalToolbarBtn *hovered_btn = nullptr;
	for(const auto &btn : btns) {
		bool hovered = pointInRect(mpos, btn.rect);
		if(hovered)
			hovered_btn = &btn;
		FColor bg = btn.active ? FColor(0.11f, 0.22f, 0.11f, 0.90f) :
					hovered	   ? FColor(0.10f, 0.16f, 0.10f, 0.90f) :
								 FColor(0.03f, 0.06f, 0.04f, 0.84f);
		FColor border = hovered	   ? FColor(1.0f, 0.90f, 0.38f, 0.98f) :
						btn.active ? FColor(0.45f, 1.0f, 0.52f, 0.95f) :
						btn.action_id == 0 ? FColor(0.85f, 0.72f, 0.30f, 0.88f) :
											 FColor(0.36f, 0.65f, 0.40f, 0.82f);
		FColor text_col = btn.active ? FColor(1.0f, 0.96f, 0.55f, 1.0f) :
						  hovered	 ? FColor(1.0f, 0.98f, 0.85f, 1.0f) :
									   FColor(0.86f, 0.94f, 0.86f, 0.96f);

		canvas.setMaterial({});
		canvas.addFilledRect(btn.rect, bg);
		canvas.addRect(btn.rect, border);
		font.draw(canvas, float2(btn.rect.x() + 7.0f, btn.rect.y() + 4.0f),
				  {(IColor)text_col, ColorId::black}, btn.label);
	}

	if(hovered_btn) {
		const char *tip = "";
		switch(hovered_btn->action_id) {
		case 0:
			tip = "Swap active and secondary weapon";
			break;
		case 1:
			tip = "Cycle combat mode: RT / CTB / Squad TB / Individual TB";
			break;
		case 2:
			tip = "Cycle aimed shot body zone (Torso / Head / Eyes / Arms / Legs / Groin)";
			break;
		case 3:
			tip = "Toggle Sneak mode to reduce enemy detection range";
			break;
		case 4:
			tip = "Toggle Overwatch to auto-fire on enemies entering sight";
			break;
		case 5:
			tip = "Throw equipped grenade toward cursor location";
			break;
		case 6:
			tip = "Cycle squad formation (Line / Wedge / Column / Box)";
			break;
		case 7:
			tip = "Cycle squad AI stance (Aggressive / Defensive / Guard / Follow)";
			break;
		case 8:
			tip = "Attempt to pickpocket a nearby character";
			break;
		default:
			break;
		}
		if(tip[0] != '\0') {
			float2 tsz = float2(font.evalExtents(tip).size());
			float pad_x = 8.0f, pad_y = 4.0f;
			float tw = tsz.x + pad_x * 2.0f;
			float th = tsz.y + pad_y * 2.0f;
			float tx = clamp(hovered_btn->rect.center().x - tw * 0.5f, 8.0f,
							 max(8.0f, vp_size.x - tw - 8.0f));
			float ty = max(8.0f, hovered_btn->rect.y() - th - 6.0f);
			FRect tip_rect(float2(tx, ty), float2(tx + tw, ty + th));
			canvas.setMaterial({});
			canvas.addFilledRect(tip_rect, FColor(0.02f, 0.05f, 0.03f, 0.94f));
			canvas.addRect(tip_rect, FColor(0.95f, 0.86f, 0.35f, 0.95f));
			font.draw(canvas, float2(tx + pad_x, ty + pad_y),
					  {(IColor)FColor(0.98f, 0.96f, 0.80f, 1.0f), ColorId::black}, tip);
		}
	}
}

bool Controller::handleMinimapClick(float2 pos) {
	if(!m_show_minimap || m_hub_modal != HubModal::none || m_dialogue_open ||
	   m_video_player.isPlaying())
		return false;
	const auto *sp = singlePlayerMode();
	if(!sp || sp->isDebriefPending() || sp->isMissionFailed())
		return false;

	int2 dims = m_world->tileMap().dimensions();
	if(dims.x <= 0 || dims.y <= 0)
		return false;

	int2 resolution = m_gfx_device.window_ref->size();
	float2 vp_size = float2(resolution);
	string map_name = m_world->mapName();
	bool has_obj_hud = map_name.starts_with("tut") || map_name.starts_with("mission");

	constexpr float radar_size = 150.0f;
	float rx = vp_size.x - radar_size - 12.0f;
	float ry = has_obj_hud ? 50.0f : 12.0f;
	FRect frame(float2(rx, ry), float2(rx + radar_size, ry + radar_size));
	if(!pointInRect(pos, frame))
		return false;

	FRect inner(frame.min() + float2(6.0f, 18.0f), frame.max() - float2(6.0f, 6.0f));
	if(!sp->isMinimapJammed() && pointInRect(pos, inner)) {
		float nx = clamp((pos.x - inner.x()) / inner.width(), 0.0f, 1.0f);
		float nz = clamp((pos.y - inner.y()) / inner.height(), 0.0f, 1.0f);
		float ground_y = 0.0f;
		if(const Actor *a = m_world->refEntity<Actor>(m_actor_ref))
			ground_y = a->pos().y;
		float3 world_pos(nx * float(dims.x), ground_y, nz * float(dims.y));
		m_view_pos = int2(worldToScreen(world_pos)) - resolution / 2;
	}
	return true;
}

void Controller::drawSquadBar(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp || sp->pcCount() <= 1)
		return;

	auto &font = res::getFont("liberation_16");
	float x = 12.0f;
	float y = 12.0f;
	float pad_x = 8.0f;
	float pad_y = 4.0f;

	for(int i = 0; i < sp->pcCount(); i++) {
		const PlayableCharacter *member = sp->pcAt(i);
		if(!member)
			continue;

		const Actor *member_actor = m_world->refEntity<Actor>(member->entityRef());
		bool alive = member_actor && !member_actor->isDead();
		int hp = alive ? int(member_actor->hitPoints()) : 0;
		string label = alive ? stdFormat("[%d] %s %dHP", i + 1, member->character().name().c_str(), hp) :
							   stdFormat("[%d] %s DEAD", i + 1, member->character().name().c_str());

		float2 text_size = float2(font.evalExtents(label).size());
		FRect card(float2(x, y), float2(x + text_size.x + pad_x * 2.0f, y + text_size.y + pad_y * 2.0f));

		bool in_subset = alive && std::find(m_selected_pcs.begin(), m_selected_pcs.end(), i) !=
									  m_selected_pcs.end();
		bool selected = (i == sp->activePCIndex()) || (m_command_all_squad && alive) || in_subset;
		FColor bg = selected ? FColor(0.08f, 0.14f, 0.08f, 0.86f) : FColor(0.05f, 0.06f, 0.07f, 0.78f);
		FColor border = !alive ? FColor(0.65f, 0.25f, 0.25f, 0.85f) :
						m_command_all_squad ? FColor(1.0f, 0.85f, 0.25f, 0.95f) :
						(i == sp->activePCIndex()) ? FColor(0.35f, 1.0f, 0.45f, 0.95f) :
						in_subset ? FColor(0.30f, 0.92f, 0.78f, 0.95f) :
									FColor(0.45f, 0.5f, 0.48f, 0.7f);
		FColor text_col = !alive ? FColor(0.75f, 0.4f, 0.4f, 0.9f) :
						  selected ? FColor(1.0f, 0.95f, 0.65f, 1.0f) :
									 FColor(0.85f, 0.88f, 0.85f, 0.95f);

		canvas.setMaterial({});
		canvas.addFilledRect(card, bg);
		canvas.addRect(card, border);
		font.draw(canvas, float2(x + pad_x, y + pad_y), {(IColor)text_col, ColorId::black}, label);
		x = card.ex() + 6.0f;
	}

	string all_label = m_command_all_squad ? "[0] ALL: ON" : "[0] All";
	float2 all_size = float2(font.evalExtents(all_label).size());
	FRect all_rect(float2(x, y), float2(x + all_size.x + pad_x * 2.0f, y + all_size.y + pad_y * 2.0f));
	FColor all_border = m_command_all_squad ? FColor(1.0f, 0.85f, 0.25f, 0.95f) :
											  FColor(0.45f, 0.5f, 0.48f, 0.7f);
	FColor all_text = m_command_all_squad ? FColor(1.0f, 0.9f, 0.35f, 1.0f) :
											FColor(0.75f, 0.78f, 0.75f, 0.9f);
	canvas.setMaterial({});
	canvas.addFilledRect(all_rect, FColor(0.05f, 0.06f, 0.07f, 0.82f));
	canvas.addRect(all_rect, all_border);
	font.draw(canvas, float2(x + pad_x, y + pad_y), {(IColor)all_text, ColorId::black}, all_label);
}

void Controller::drawObjectiveHud(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp)
		return;

	string map_name = m_world->mapName();
	bool is_tut = map_name.starts_with("tut");
	bool is_mission = map_name.starts_with("mission");
	if(!is_tut && !is_mission)
		return;

	string obj_text;
	if(map_name == "tut1.xml") {
		if(sp->initialEnemies() > 0)
			obj_text = stdFormat("Targets: %d/%d remaining | Reach Exit Grid", sp->livingEnemies(),
								 sp->initialEnemies());
		else
			obj_text = "Objective: Reach Exit Grid";
	} else if(is_mission) {
		if(sp->isMissionComplete()) {
			obj_text = "Mission Complete! (+500 Scrip) - [M] World Map";
		} else if(sp->initialEnemies() > 0) {
			obj_text = stdFormat("Enemies: %d/%d remaining | Reach Exit Grid", sp->livingEnemies(),
								 sp->initialEnemies());
		} else {
			obj_text = "Objective: Reach Exit Grid";
		}
	} else if(sp->isMissionComplete()) {
		obj_text = "Mission Complete! Advancing...";
	} else {
		obj_text = stdFormat("Enemies: %d/%d remaining", sp->livingEnemies(), sp->initialEnemies());
	}

	auto &font = res::getFont("liberation_16");
	float2 text_size = float2(font.evalExtents(obj_text).size());
	float2 vp_size = float2(canvas.viewport().size());
	float pad_x = 10.0f, pad_y = 5.0f;
	float w = text_size.x + pad_x * 2.0f;
	float h = text_size.y + pad_y * 2.0f;
	FRect box(float2(vp_size.x - w - 12.0f, 12.0f), float2(vp_size.x - 12.0f, 12.0f + h));

	FColor border = sp->isMissionComplete() ? FColor(0.35f, 1.0f, 0.45f, 0.95f) :
											  FColor(0.75f, 0.68f, 0.30f, 0.9f);
	canvas.setMaterial({});
	canvas.addFilledRect(box, FColor(0.04f, 0.06f, 0.05f, 0.84f));
	canvas.addRect(box, border);
	font.draw(canvas, float2(box.x() + pad_x, box.y() + pad_y),
			  {(IColor)FColor(0.95f, 0.95f, 0.85f, 1.0f), ColorId::black}, obj_text);
}

void Controller::drawMinimap(Canvas2D &canvas) const {
	if(!m_show_minimap || m_hub_modal != HubModal::none || m_dialogue_open ||
	   m_video_player.isPlaying())
		return;
	const auto *sp = singlePlayerMode();
	const auto *dm = sp ? nullptr : dynamic_cast<const DeathMatch *>(m_game_mode);
	if(!sp && !dm)
		return;
	if(sp && sp->isDebriefPending())
		return;

	int2 dims = m_world->tileMap().dimensions();
	if(dims.x <= 0 || dims.y <= 0)
		return;

	float2 vp_size = float2(canvas.viewport().size());
	string map_name = m_world->mapName();
	bool has_obj_hud = map_name.starts_with("tut") || map_name.starts_with("mission");

	constexpr float radar_size = 150.0f;
	float rx = vp_size.x - radar_size - 12.0f;
	float ry = has_obj_hud ? 50.0f : 12.0f;
	FRect frame(float2(rx, ry), float2(rx + radar_size, ry + radar_size));
	FRect inner(frame.min() + float2(6.0f, 18.0f), frame.max() - float2(6.0f, 6.0f));

	canvas.setMaterial({});
	canvas.addFilledRect(frame, FColor(0.02f, 0.06f, 0.03f, 0.88f));
	canvas.addRect(frame, FColor(0.35f, 0.85f, 0.42f, 0.92f));
	canvas.addFilledRect(inner, FColor(0.01f, 0.04f, 0.02f, 0.94f));
	canvas.addRect(inner, FColor(0.22f, 0.55f, 0.28f, 0.80f));

	auto &small_font = res::getFont("liberation_16");
	small_font.draw(canvas, float2(frame.x() + 6.0f, frame.y() + 3.0f),
					{(IColor)FColor(0.55f, 0.95f, 0.55f, 0.95f), ColorId::black}, "RADAR [F6]");

	// Subtle CRT gridlines
	FColor grid_col(0.14f, 0.36f, 0.18f, 0.42f);
	for(int g = 1; g < 4; g++) {
		float t = float(g) * 0.25f;
		float gx = inner.x() + t * inner.width();
		float gy = inner.y() + t * inner.height();
		canvas.addSegment(float2(gx, inner.y()), float2(gx, inner.ey()), grid_col);
		canvas.addSegment(float2(inner.x(), gy), float2(inner.ex(), gy), grid_col);
	}

	if(sp && sp->isMinimapJammed()) {
		double t = m_world->currentTime();
		int band_count = 14;
		float band_h = inner.height() / float(band_count);
		for(int b = 0; b < band_count; b++) {
			float phase = std::sin(float(t * 9.0 + b * 2.7));
			float alpha = 0.14f + 0.24f * (0.5f + 0.5f * phase);
			float x_off = std::sin(float(t * 17.0 + b * 4.1)) * 6.0f;
			float y0 = inner.y() + float(b) * band_h;
			FRect bar(float2(max(inner.x(), inner.x() + x_off), y0 + 1.0f),
					  float2(min(inner.ex(), inner.ex() + x_off), min(inner.ey(), y0 + band_h - 1.0f)));
			FColor bar_col = (b % 3 == 0) ? FColor(0.85f, 0.35f, 0.20f, alpha) :
											FColor(0.35f, 0.85f, 0.42f, alpha);
			canvas.addFilledRect(bar, bar_col);
		}
		string jammed_txt = "[SIGNAL JAMMED]";
		float2 jsz = float2(small_font.evalExtents(jammed_txt).size());
		FRect jbox(float2(inner.center().x - jsz.x * 0.5f - 4.0f,
						  inner.center().y - jsz.y * 0.5f - 3.0f),
				   float2(inner.center().x + jsz.x * 0.5f + 4.0f,
						  inner.center().y + jsz.y * 0.5f + 3.0f));
		canvas.addFilledRect(jbox, FColor(0.10f, 0.02f, 0.02f, 0.88f));
		canvas.addRect(jbox, FColor(1.0f, 0.30f, 0.22f, 0.95f));
		small_font.draw(canvas,
						float2(inner.center().x - jsz.x * 0.5f, inner.center().y - jsz.y * 0.5f),
						{(IColor)FColor(1.0f, 0.42f, 0.32f, 1.0f), ColorId::black}, jammed_txt);
		return;
	}

	auto worldToRadar = [&](const float3 &pos) -> float2 {
		float nx = clamp(pos.x / float(dims.x), 0.0f, 1.0f);
		float nz = clamp(pos.z / float(dims.y), 0.0f, 1.0f);
		return float2(inner.x() + nx * inner.width(), inner.y() + nz * inner.height());
	};

	auto isPosVisibleInFoW = [&](const float3 &pos) -> bool {
		if(!m_fow_enabled || m_fow_grid.empty() || m_fow_w <= 0 || m_fow_h <= 0)
			return true;
		int cx = clamp(int(std::floor(pos.x / s_fow_cell_size)), 0, m_fow_w - 1);
		int cz = clamp(int(std::floor(pos.z / s_fow_cell_size)), 0, m_fow_h - 1);
		return m_fow_grid[size_t(cz) * size_t(m_fow_w) + size_t(cx)] == 2;
	};

	// Pass 1: Active triggers (exit, objective, switch, force barrier, detected traps, parked vehicles)
	if(sp) {
		bool minimap_vehicle_plotted = false;
		const auto &vs_mm = sp->vehicleState();
		if(!vs_mm.active && vs_mm.hp > 0 && length(vs_mm.pos) > 0.1f) {
			float2 pt = worldToRadar(vs_mm.pos);
			FRect vrect(pt - float2(4.0f, 3.0f), pt + float2(4.0f, 3.0f));
			canvas.addFilledRect(vrect, FColor(0.88f, 0.78f, 0.28f, 0.90f));
			canvas.addRect(vrect, FColor(1.0f, 0.96f, 0.65f, 0.98f));
			minimap_vehicle_plotted = true;
		}
		for(int n = 0; n < m_world->entityCount(); n++) {
			const Trigger *trig = m_world->refEntity<Trigger>(n);
			if(!trig || !trig->isActive())
				continue;
			auto cid = trig->classId();
			if(cid == TriggerClassId::exit_zone) {
				float2 pt = worldToRadar(trig->boundingBox().center());
				FRect sq(pt - float2(3.5f, 3.5f), pt + float2(3.5f, 3.5f));
				canvas.addFilledRect(sq, FColor(0.25f, 0.95f, 0.35f, 0.85f));
				canvas.addRect(sq, FColor(0.75f, 1.0f, 0.78f, 0.95f));
			} else if(cid == TriggerClassId::objective_zone) {
				float2 pt = worldToRadar(trig->boundingBox().center());
				float r = 4.0f;
				FColor amber(1.0f, 0.78f, 0.18f, 0.98f);
				float2 top(pt.x, pt.y - r), right(pt.x + r, pt.y);
				float2 bot(pt.x, pt.y + r), left(pt.x - r, pt.y);
				canvas.addSegment(top, right, amber);
				canvas.addSegment(right, bot, amber);
				canvas.addSegment(bot, left, amber);
				canvas.addSegment(left, top, amber);
				canvas.addFilledEllipse(pt, float2(2.0f, 2.0f), amber, 8);
			} else if(cid == TriggerClassId::switch_zone) {
				float2 pt = worldToRadar(trig->boundingBox().center());
				float r = 3.2f;
				FColor cyan(0.22f, 0.92f, 1.0f, 0.95f);
				canvas.addSegment(float2(pt.x, pt.y - r), float2(pt.x + r, pt.y), cyan);
				canvas.addSegment(float2(pt.x + r, pt.y), float2(pt.x, pt.y + r), cyan);
				canvas.addSegment(float2(pt.x, pt.y + r), float2(pt.x - r, pt.y), cyan);
				canvas.addSegment(float2(pt.x - r, pt.y), float2(pt.x, pt.y - r), cyan);
			} else if(cid == TriggerClassId::force_barrier) {
				FBox bb = trig->boundingBox();
				float2 p0 = worldToRadar(bb.min());
				float2 p1 = worldToRadar(bb.max());
				if(distance(p0, p1) < 3.0f) {
					p0 -= float2(3.0f, 0.0f);
					p1 += float2(3.0f, 0.0f);
				}
				canvas.addSegment(p0, p1, FColor(1.0f, 0.22f, 0.22f, 0.95f));
			} else if(cid == TriggerClassId::trap_zone && sp->isTrapDetected(trig->ref())) {
				float2 pt = worldToRadar(trig->boundingBox().center());
				FColor orange(1.0f, 0.56f, 0.14f, 0.95f);
				canvas.addSegment(float2(pt.x, pt.y - 3.0f), float2(pt.x + 3.0f, pt.y + 2.5f),
								  orange);
				canvas.addSegment(float2(pt.x + 3.0f, pt.y + 2.5f),
								  float2(pt.x - 3.0f, pt.y + 2.5f), orange);
				canvas.addSegment(float2(pt.x - 3.0f, pt.y + 2.5f), float2(pt.x, pt.y - 3.0f),
								  orange);
			} else if(cid == TriggerClassId::vehicle_zone && !vs_mm.active &&
					  !minimap_vehicle_plotted) {
				float2 pt = worldToRadar(trig->boundingBox().center());
				FRect vrect(pt - float2(4.0f, 3.0f), pt + float2(4.0f, 3.0f));
				canvas.addFilledRect(vrect, FColor(0.88f, 0.78f, 0.28f, 0.90f));
				canvas.addRect(vrect, FColor(1.0f, 0.96f, 0.65f, 0.98f));
				minimap_vehicle_plotted = true;
			}
		}
	}
	if(dm) {
		float tag_pulse = 0.5f + 0.5f * std::sin(float(getTime()) * 5.0f);
		FColor gold(1.0f, 0.84f, 0.18f, 0.85f + 0.15f * tag_pulse);
		float r = 3.5f + tag_pulse * 1.2f;
		for(const auto &tag : dm->scavengerTags()) {
			if(tag.collected)
				continue;
			float2 pt = worldToRadar(tag.pos);
			canvas.addSegment(float2(pt.x, pt.y - r), float2(pt.x + r, pt.y), gold);
			canvas.addSegment(float2(pt.x + r, pt.y), float2(pt.x, pt.y + r), gold);
			canvas.addSegment(float2(pt.x, pt.y + r), float2(pt.x - r, pt.y), gold);
			canvas.addSegment(float2(pt.x - r, pt.y), float2(pt.x, pt.y - r), gold);
			canvas.addFilledEllipse(pt, float2(2.0f, 2.0f), FColor(1.0f, 0.96f, 0.55f, 1.0f), 8);
		}
	}

	// Pass 2: Actors (friendly NPCs, hostiles subject to FoW, and player squad PCs on top)
	for(int n = 0; n < m_world->entityCount(); n++) {
		const Actor *act = m_world->refEntity<Actor>(n);
		if(!act || act->isDead())
			continue;
		if(m_game_mode->isValidIndex(m_game_mode->findPC(act->ref())))
			continue;
		float3 pos = act->pos();
		if(act->factionId() == 0) {
			float2 pt = worldToRadar(pos);
			canvas.addFilledEllipse(pt, float2(2.5f, 2.5f), FColor(0.20f, 0.90f, 1.0f, 0.95f), 10);
		} else if(isPosVisibleInFoW(pos)) {
			float2 pt = worldToRadar(pos);
			canvas.addFilledEllipse(pt, float2(2.5f, 2.5f), FColor(1.0f, 0.24f, 0.20f, 0.95f), 10);
		}
	}

	// Pass 3: Player squad PCs (bright green dots, active PC highlighted)
	if(sp) {
		for(int i = 0; i < sp->pcCount(); i++) {
			const PlayableCharacter *member = sp->pcAt(i);
			const Actor *act = member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
			if(!act || act->isDead())
				continue;
			float2 pt = worldToRadar(act->pos());
			bool is_active = (act->ref() == m_actor_ref);
			canvas.addFilledEllipse(pt, float2(3.0f, 3.0f), FColor(0.35f, 1.0f, 0.40f, 1.0f), 12);
			if(is_active)
				canvas.addEllipse(pt, float2(5.2f, 5.2f), FColor(1.0f, 0.94f, 0.42f, 0.98f), 14);
		}
	} else if(const Actor *act = m_world->refEntity<Actor>(m_actor_ref); act && !act->isDead()) {
		float2 pt = worldToRadar(act->pos());
		canvas.addFilledEllipse(pt, float2(3.0f, 3.0f), FColor(0.35f, 1.0f, 0.40f, 1.0f), 12);
		canvas.addEllipse(pt, float2(5.2f, 5.2f), FColor(1.0f, 0.94f, 0.42f, 0.98f), 14);
	}
}

void Controller::drawDragSelectionBox(Canvas2D &canvas) const {
	if(!m_drag_selecting || m_hub_modal != HubModal::none || m_dialogue_open ||
	   m_video_player.isPlaying())
		return;
	int dx = std::abs(m_drag_end.x - m_drag_start.x);
	int dy = std::abs(m_drag_end.y - m_drag_start.y);
	if(max(dx, dy) <= 6)
		return;
	FRect sel(float2(float(min(m_drag_start.x, m_drag_end.x)),
					 float(min(m_drag_start.y, m_drag_end.y))),
			  float2(float(max(m_drag_start.x, m_drag_end.x)),
					 float(max(m_drag_start.y, m_drag_end.y))));
	canvas.setMaterial({});
	canvas.addFilledRect(sel, FColor(0.20f, 0.88f, 0.32f, 0.18f));
	canvas.addRect(sel, FColor(0.42f, 1.0f, 0.48f, 0.94f));
}

void Controller::drawCombatLog(Canvas2D &canvas) const {
	if(!m_show_combat_log || m_combat_log.empty() || m_hub_modal != HubModal::none ||
	   m_dialogue_open || m_video_player.isPlaying())
		return;
	const auto *sp = singlePlayerMode();
	if(sp && (sp->isDebriefPending() || sp->isMissionFailed()))
		return;

	float2 vp_size = float2(canvas.viewport().size());
	auto &small_font = res::getFont("liberation_16");

	constexpr int max_visible = 4;
	float box_w = min(340.0f, max(220.0f, vp_size.x * 0.28f));
	float line_h = 16.0f;
	float header_h = 18.0f;
	float box_h = header_h + float(max_visible) * line_h + 8.0f;
	float bx = vp_size.x - box_w - 12.0f;
	float by = vp_size.y - box_h - 12.0f;
	FRect frame(float2(bx, by), float2(bx + box_w, by + box_h));

	canvas.setMaterial({});
	canvas.addFilledRect(frame, FColor(0.02f, 0.05f, 0.03f, 0.78f));
	canvas.addRect(frame, FColor(0.30f, 0.72f, 0.36f, 0.82f));
	canvas.addSegment(float2(bx + 4.0f, by + header_h), float2(bx + box_w - 4.0f, by + header_h),
					  FColor(0.24f, 0.54f, 0.28f, 0.65f));

	string hdr = stdFormat("COMBAT LOG (%d)", (int)m_combat_log.size());
	small_font.draw(canvas, float2(bx + 8.0f, by + 3.0f),
					{(IColor)FColor(0.55f, 0.95f, 0.55f, 0.92f), ColorId::black}, hdr);

	int total = (int)m_combat_log.size();
	int max_scroll = max(0, total - max_visible);
	int scroll = clamp(m_combat_log_scroll, 0, max_scroll);
	int end_idx = total - scroll;
	int start_idx = max(0, end_idx - max_visible);

	float max_text_w = box_w - 16.0f;
	float ty = by + header_h + 4.0f;
	for(int i = start_idx; i < end_idx; i++) {
		string line = m_combat_log[size_t(i)];
		if(float(small_font.evalExtents(line).width()) > max_text_w) {
			while(line.size() > 4 &&
				  float(small_font.evalExtents(line + "...").width()) > max_text_w)
				line.pop_back();
			line += "...";
		}
		bool is_newest = (i == end_idx - 1 && scroll == 0);
		FColor col = is_newest ? FColor(0.82f, 1.0f, 0.80f, 0.98f) :
								 FColor(0.62f, 0.82f, 0.64f, 0.84f);
		small_font.draw(canvas, float2(bx + 8.0f, ty), {(IColor)col, ColorId::black}, line);
		ty += line_h;
	}
}

void Controller::drawMpChatBar(Canvas2D &canvas) const {
	if(!m_mp_chat_open || singlePlayerMode() || m_video_player.isPlaying())
		return;
	if(!dynamic_cast<const DeathMatch *>(m_game_mode))
		return;

	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float bar_w = min(520.0f, max(280.0f, vp_size.x - 24.0f));
	float bar_h = 28.0f;
	float bx = 12.0f;
	float hud_bottom_offset = (m_hud && m_hud->isVisible()) ? 178.0f : 12.0f;
	float by = max(12.0f, vp_size.y - bar_h - hud_bottom_offset);
	FRect bar(float2(bx, by), float2(bx + bar_w, by + bar_h));

	canvas.setMaterial({});
	canvas.addFilledRect(bar, FColor(0.03f, 0.07f, 0.04f, 0.92f));
	canvas.addRect(bar, FColor(0.45f, 0.98f, 0.50f, 0.96f));

	string text = "Say: " + m_mp_chat_buf + "_";
	float max_w = bar_w - 16.0f;
	if(float(font.evalExtents(text).width()) > max_w) {
		string visible = m_mp_chat_buf;
		while(visible.size() > 1 &&
			  float(font.evalExtents("Say: ..." + visible + "_").width()) > max_w)
			visible.erase(visible.begin());
		text = "Say: ..." + visible + "_";
	}
	font.draw(canvas, float2(bx + 8.0f, by + 5.0f),
			  {(IColor)FColor(0.88f, 1.0f, 0.86f, 1.0f), ColorId::black}, text);
}

void Controller::drawHudNotification(Canvas2D &canvas) const {
	if(m_hud_toast.empty() || m_hud_toast_timer <= 0.0f)
		return;

	auto &font = res::getFont("liberation_16");
	float alpha = clamp(m_hud_toast_timer / 0.5f, 0.0f, 1.0f);
	float2 text_size = float2(font.evalExtents(m_hud_toast).size());
	float2 vp_size = float2(canvas.viewport().size());
	float pad_x = 14.0f, pad_y = 6.0f;
	float w = text_size.x + pad_x * 2.0f;
	float h = text_size.y + pad_y * 2.0f;
	float x = (vp_size.x - w) * 0.5f;
	float y = vp_size.y - h - 110.0f;
	FRect box(float2(x, y), float2(x + w, y + h));

	canvas.setMaterial({});
	canvas.addFilledRect(box, FColor(0.04f, 0.07f, 0.05f, 0.88f * alpha));
	canvas.addRect(box, FColor(0.45f, 0.95f, 0.55f, 0.95f * alpha));
	font.draw(canvas, float2(x + pad_x, y + pad_y),
			  {(IColor)FColor(0.95f, 0.98f, 0.88f, alpha), (IColor)FColor(0.0f, 0.0f, 0.0f, alpha)},
			  m_hud_toast);
}

void Controller::drawTacticalPauseBadge(Canvas2D &canvas) const {
	if(!m_tactical_pause)
		return;

	auto &font = res::getFont("liberation_16");
	string label = "[TACTICAL PAUSE - Press P to resume]";
	float2 text_size = float2(font.evalExtents(label).size());
	float2 vp_size = float2(canvas.viewport().size());
	float pad_x = 14.0f, pad_y = 6.0f;
	float w = text_size.x + pad_x * 2.0f;
	float h = text_size.y + pad_y * 2.0f;
	float x = (vp_size.x - w) * 0.5f;
	float y = 12.0f;
	FRect box(float2(x, y), float2(x + w, y + h));

	canvas.setMaterial({});
	canvas.addFilledRect(box, FColor(0.12f, 0.08f, 0.02f, 0.90f));
	canvas.addRect(box, FColor(1.0f, 0.78f, 0.2f, 0.95f));
	font.draw(canvas, float2(x + pad_x, y + pad_y),
			  {(IColor)FColor(1.0f, 0.88f, 0.35f, 1.0f), ColorId::black}, label);
}

void Controller::drawEnemyTurnBanner(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp || !sp->isEnemyTurn())
		return;

	auto &font = res::getFont("liberation_16");
	string label = stdFormat("[ENEMY TURN - %.1fs]", max(0.0f, sp->enemyTurnRemaining()));
	float2 text_size = float2(font.evalExtents(label).size());
	float2 vp_size = float2(canvas.viewport().size());
	float pad_x = 18.0f, pad_y = 7.0f;
	float w = text_size.x + pad_x * 2.0f;
	float h = text_size.y + pad_y * 2.0f;
	float x = (vp_size.x - w) * 0.5f;
	float y = m_tactical_pause ? 50.0f : 12.0f;
	FRect box(float2(x, y), float2(x + w, y + h));

	canvas.setMaterial({});
	canvas.addFilledRect(box, FColor(0.32f, 0.03f, 0.03f, 0.94f));
	canvas.addRect(box, FColor(1.0f, 0.25f, 0.20f, 0.98f));
	font.draw(canvas, float2(x + pad_x, y + pad_y),
			  {(IColor)FColor(1.0f, 0.90f, 0.86f, 1.0f), ColorId::black}, label);
}

void Controller::drawWorldOverlays(Canvas2D &canvas) const {
	const float z = m_camera_zoom;

	// 0a. Ground Blood & Scorch Decals (both SP & MP)
	if(!m_ground_decals.empty()) {
		canvas.setMaterial({});
		FRect vp(canvas.viewport());
		for(const auto &d : m_ground_decals) {
			float2 pt = worldToViewport(d.pos);
			float r = d.radius * z;
			if(pt.x + r < vp.x() || pt.x - r > vp.ex() || pt.y + r < vp.y() || pt.y - r > vp.ey())
				continue;
			canvas.addFilledEllipse(pt, float2(r, r * 0.52f), d.color, 16);
		}
	}

	// 0c. Muzzle Flash & Tracer VFX (both SP & MP)
	if(!m_visual_tracers.empty()) {
		canvas.setMaterial({});
		float prev_w = canvas.segmentWidth();
		for(const auto &tr : m_visual_tracers) {
			float frac = tr.max_ttl > 0.0f ? clamp(tr.ttl / tr.max_ttl, 0.0f, 1.0f) : 0.0f;
			float2 p_from = worldToViewport(tr.from);
			float2 p_to = worldToViewport(tr.to);
			canvas.setSegmentWidth(2.4f * z);
			canvas.addSegment(p_from, p_to, mulAlpha(tr.color, frac * 0.92f));
			canvas.setSegmentWidth(1.0f * z);
			canvas.addSegment(p_from, p_to, FColor(1.0f, 1.0f, 0.95f, frac * 0.85f));
			if(frac > 0.45f) {
				float mf = (frac - 0.45f) / 0.55f;
				float r1 = (7.0f * mf + 2.0f) * z;
				float r2 = (3.5f * mf + 1.0f) * z;
				canvas.addFilledEllipse(p_from, float2(r1, r1), mulAlpha(tr.color, mf * 0.65f), 14);
				canvas.addFilledEllipse(p_from, float2(r2, r2),
										FColor(1.0f, 1.0f, 0.90f, mf * 0.95f), 12);
			}
		}
		canvas.setSegmentWidth(prev_w);
	}

	const auto *sp = singlePlayerMode();
	if(!sp) {
		const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode);
		if(!dm)
			return;
		auto &font = res::getFont("liberation_16");
		for(const auto &rv : dm->activeVehicles()) {
			float2 veh_center = worldToViewport(rv.pos);
			FRect hull(veh_center - float2(44.0f * z, 24.0f * z),
					   veh_center + float2(44.0f * z, 24.0f * z));
			FRect inner_hull(hull.min() + float2(4.0f * z, 4.0f * z),
							 hull.max() - float2(4.0f * z, 4.0f * z));

			canvas.setMaterial({});
			canvas.addFilledRect(hull, FColor(0.14f, 0.22f, 0.12f, 0.34f));
			float prev_w = canvas.segmentWidth();
			canvas.setSegmentWidth(2.0f * z);
			canvas.addRect(hull, FColor(0.55f, 0.92f, 0.42f, 0.95f));
			canvas.addRect(inner_hull, FColor(0.85f, 0.78f, 0.30f, 0.82f));
			float2 dir_vec(std::cos(rv.dir_angle), std::sin(rv.dir_angle) * 0.5f);
			canvas.addSegment(veh_center, veh_center + dir_vec * (28.0f * z),
							  FColor(0.98f, 0.86f, 0.35f, 0.95f));
			canvas.setSegmentWidth(prev_w);

			float2 wh(8.0f * z, 6.0f * z);
			float2 wpad(2.0f * z, 2.0f * z);
			FColor wheel_col(0.20f, 0.24f, 0.18f, 0.92f);
			canvas.addFilledRect(FRect(hull.min() - wpad, hull.min() + wh), wheel_col);
			canvas.addFilledRect(
				FRect(float2(hull.ex() - wh.x, hull.y() - wpad.y),
					  float2(hull.ex() + wpad.x, hull.y() + wh.y)),
				wheel_col);
			canvas.addFilledRect(
				FRect(float2(hull.x() - wpad.x, hull.ey() - wh.y),
					  float2(hull.x() + wh.x, hull.ey() + wpad.y)),
				wheel_col);
			canvas.addFilledRect(FRect(hull.max() - wh, hull.max() + wpad), wheel_col);

			string type_upper = rv.type.empty() ? string("VEHICLE") : rv.type;
			for(char &c : type_upper)
				c = (char)std::toupper((unsigned char)c);
			const char *seat_role = (rv.seat == 0) ? "DRIVER" : "PASSENGER";
			string cannon_suffix;
			if(rv.has_cannon) {
				if(rv.cannon_cooldown > 0.05f)
					cannon_suffix = stdFormat(" | CANNON %.1fs", rv.cannon_cooldown);
				else
					cannon_suffix = " | [F] CANNON";
			}
			string badge = stdFormat("[%s | %s | HP %d/250%s]", type_upper.c_str(), seat_role,
									 rv.hp, cannon_suffix.c_str());
			float2 bsz = float2(font.evalExtents(badge).size());
			float bx = hull.center().x - bsz.x * 0.5f;
			float by = hull.y() - bsz.y - 12.0f;
			FRect brect(float2(bx - 6.0f, by - 3.0f), float2(bx + bsz.x + 6.0f, by + bsz.y + 3.0f));
			canvas.addFilledRect(brect, FColor(0.05f, 0.09f, 0.05f, 0.92f));
			canvas.addRect(brect, FColor(0.95f, 0.84f, 0.32f, 0.95f));
			font.draw(canvas, float2(bx, by),
					  {(IColor)FColor(1.0f, 0.92f, 0.45f, 1.0f), ColorId::black}, badge);
		}

		// CTF flag poles + world-space badges
		float flag_pulse = 0.5f + 0.5f * std::sin(float(getTime()) * 5.0f);
		for(const auto &flag : dm->ctfFlags()) {
			bool is_red = (flag.team == 0);
			FColor flag_col = is_red ? FColor(0.96f, 0.24f, 0.20f, 0.96f) :
									   FColor(0.24f, 0.56f, 0.98f, 0.96f);
			FColor glow_col = is_red ? FColor(1.0f, 0.36f, 0.28f, 0.42f + 0.36f * flag_pulse) :
									   FColor(0.32f, 0.68f, 1.0f, 0.42f + 0.36f * flag_pulse);
			FColor text_col = is_red ? FColor(1.0f, 0.52f, 0.46f, 1.0f) :
									   FColor(0.54f, 0.80f, 1.0f, 1.0f);

			canvas.setMaterial({});
			if(!flag.at_home) {
				float2 home_pt = worldToViewport(flag.home_pos);
				canvas.addEllipse(home_pt, float2(12.0f * z, 7.0f * z),
								  FColor(flag_col.r, flag_col.g, flag_col.b, 0.45f), 16);
			}

			float2 base_pt = worldToViewport(flag.pos);
			float2 pole_top = base_pt - float2(0.0f, 44.0f * z);

			canvas.addFilledEllipse(base_pt, float2(9.0f * z, 5.0f * z),
									FColor(0.04f, 0.06f, 0.04f, 0.68f), 16);
			canvas.addEllipse(base_pt,
							  float2((13.0f + flag_pulse * 5.0f) * z,
									 (7.5f + flag_pulse * 3.0f) * z),
							  glow_col, 20);

			float prev_w = canvas.segmentWidth();
			canvas.setSegmentWidth(2.5f * z);
			canvas.addSegment(base_pt, pole_top, FColor(0.86f, 0.90f, 0.86f, 0.96f));
			canvas.setSegmentWidth(prev_w);

			float wave = std::sin(float(getTime()) * 6.5f) * 2.5f;
			FRect pennant(pole_top + float2(1.0f * z, 1.0f * z),
						  pole_top + float2(24.0f * z, (15.0f + wave * 0.4f) * z));
			canvas.addFilledRect(pennant, flag_col);
			canvas.addRect(pennant, FColor(1.0f, 0.96f, 0.88f, 0.88f));

			string badge = is_red ? "[RED FLAG]" : "[BLU FLAG]";
			if(flag.carrier_client >= 0)
				badge += " CARRIED";
			else if(!flag.at_home)
				badge += " DROPPED";

			float2 bsz = float2(font.evalExtents(badge).size());
			float bx = pole_top.x - bsz.x * 0.5f;
			float by = pole_top.y - bsz.y - 8.0f;
			FRect brect(float2(bx - 6.0f, by - 3.0f), float2(bx + bsz.x + 6.0f, by + bsz.y + 3.0f));
			canvas.addFilledRect(brect, FColor(0.04f, 0.06f, 0.04f, 0.90f));
			canvas.addRect(brect, flag_col);
			font.draw(canvas, float2(bx, by), {(IColor)text_col, ColorId::black}, badge);
		}

		// Scavenger tags (pulsing golden diamonds + "TAG" label)
		for(const auto &tag : dm->scavengerTags()) {
			if(tag.collected)
				continue;
			float2 pt = worldToViewport(tag.pos);
			float r = (10.0f + flag_pulse * 3.5f) * z;
			FColor gold(1.0f, 0.84f, 0.18f, 0.88f + 0.12f * flag_pulse);
			FColor glow(1.0f, 0.92f, 0.42f, 0.35f + 0.30f * flag_pulse);
			canvas.setMaterial({});
			canvas.addFilledEllipse(pt, float2(r * 1.15f, r * 0.72f), glow, 16);
			float prev_w = canvas.segmentWidth();
			canvas.setSegmentWidth(2.2f * z);
			canvas.addSegment(float2(pt.x, pt.y - r), float2(pt.x + r, pt.y), gold);
			canvas.addSegment(float2(pt.x + r, pt.y), float2(pt.x, pt.y + r), gold);
			canvas.addSegment(float2(pt.x, pt.y + r), float2(pt.x - r, pt.y), gold);
			canvas.addSegment(float2(pt.x - r, pt.y), float2(pt.x, pt.y - r), gold);
			canvas.setSegmentWidth(prev_w);
			canvas.addFilledEllipse(pt, float2(3.5f * z, 3.5f * z),
									FColor(1.0f, 0.96f, 0.65f, 1.0f), 12);
			string tlbl = tag.carrier_client >= 0 ? "TAG (CARRIED)" : "TAG";
			float2 tsz = float2(font.evalExtents(tlbl).size());
			font.draw(canvas, float2(pt.x - tsz.x * 0.5f, pt.y - r - tsz.y - 4.0f),
					  {(IColor)FColor(1.0f, 0.92f, 0.42f, 1.0f), ColorId::black}, tlbl);
		}

		// Compact MP match timer / team score strip when match is active
		float2 vp_size = float2(canvas.viewport().size());
		if(!dm->isMatchOver()) {
			double rem = dm->matchTimeRemaining();
			int red_score = dm->teamScore(0);
			int blu_score = dm->teamScore(1);
			if(rem > 0.0 || !dm->ctfFlags().empty() || red_score > 0 || blu_score > 0) {
				int total_sec = max(0, (int)std::ceil(rem));
				int mins = total_sec / 60;
				int secs = total_sec % 60;
				string strip = stdFormat("RED %d  |  %02d:%02d  |  BLU %d", red_score, mins, secs,
										 blu_score);
				float2 ssz = float2(font.evalExtents(strip).size());
				float sx = (vp_size.x - ssz.x) * 0.5f;
				float sy = 12.0f;
				FRect srect(float2(sx - 12.0f, sy - 5.0f),
							float2(sx + ssz.x + 12.0f, sy + ssz.y + 5.0f));
				canvas.setMaterial({});
				canvas.addFilledRect(srect, FColor(0.04f, 0.08f, 0.04f, 0.88f));
				canvas.addRect(srect, FColor(0.45f, 0.88f, 0.42f, 0.92f));
				font.draw(canvas, float2(sx, sy),
						  {(IColor)FColor(0.92f, 0.98f, 0.84f, 1.0f), ColorId::black}, strip);
			}
		} else {
			// Centered Fallout-styled Match Over banner
			auto &title_font = res::getFont("liberation_24");
			string title = "MATCH OVER";
			string winner = dm->winnerText().empty() ? string("Match Complete") : dm->winnerText();
			int red_score = dm->teamScore(0);
			int blu_score = dm->teamScore(1);
			string score_line =
				(red_score > 0 || blu_score > 0) ?
					stdFormat("RED %d  -  BLU %d", red_score, blu_score) :
					string();
			string hint = "Press [ESC] for menu";

			float2 tsz = float2(title_font.evalExtents(title).size());
			float2 wsz = float2(font.evalExtents(winner).size());
			float2 ssz = score_line.empty() ? float2(0.0f, 0.0f) :
											  float2(font.evalExtents(score_line).size());
			float2 hsz = float2(font.evalExtents(hint).size());

			float panel_w = max(380.0f, max(max(tsz.x, wsz.x), max(ssz.x, hsz.x)) + 64.0f);
			float panel_h = score_line.empty() ? 132.0f : 160.0f;
			FRect panel = centeredPanelRect(vp_size, panel_w, panel_h);
			FRect inner(panel.min() + float2(5.0f, 5.0f), panel.max() - float2(5.0f, 5.0f));

			canvas.setMaterial({});
			canvas.addFilledRect(panel, FColor(0.03f, 0.07f, 0.03f, 0.94f));
			float prev_w = canvas.segmentWidth();
			canvas.setSegmentWidth(2.5f);
			canvas.addRect(panel, FColor(0.96f, 0.80f, 0.28f, 0.98f));
			canvas.setSegmentWidth(1.5f);
			canvas.addRect(inner, FColor(0.36f, 0.86f, 0.38f, 0.86f));
			canvas.setSegmentWidth(prev_w);

			float cy = panel.y() + 18.0f;
			title_font.draw(canvas, float2(panel.center().x - tsz.x * 0.5f, cy),
							{(IColor)FColor(1.0f, 0.86f, 0.32f, 1.0f), ColorId::black}, title);
			cy += tsz.y + 12.0f;

			font.draw(canvas, float2(panel.center().x - wsz.x * 0.5f, cy),
					  {(IColor)FColor(0.76f, 1.0f, 0.72f, 1.0f), ColorId::black}, winner);
			cy += wsz.y + 10.0f;

			if(!score_line.empty()) {
				font.draw(canvas, float2(panel.center().x - ssz.x * 0.5f, cy),
						  {(IColor)FColor(0.94f, 0.94f, 0.86f, 0.96f), ColorId::black}, score_line);
				cy += ssz.y + 10.0f;
			}

			font.draw(canvas, float2(panel.center().x - hsz.x * 0.5f, panel.ey() - hsz.y - 14.0f),
					  {(IColor)FColor(0.58f, 0.78f, 0.58f, 0.85f), ColorId::black}, hint);
		}
		return;
	}

	// 1. Arcing grenades (bright pulsing green/orange projectile + ground shadow)
	for(const auto &g : sp->activeGrenades()) {
		float2 ground_pt = worldToViewport(float3(g.cur_pos.x, g.target_pos.y, g.cur_pos.z));
		float2 proj_pt = worldToViewport(g.cur_pos);
		float pulse = 0.5f + 0.5f * std::sin(g.elapsed * 22.0f);

		canvas.setMaterial({});
		canvas.addFilledEllipse(ground_pt, float2(7.0f * z, 4.0f * z),
								FColor(0.0f, 0.0f, 0.0f, 0.55f), 16);
		FColor glow = pulse > 0.5f ? FColor(1.0f, 0.55f, 0.15f, 0.90f) :
									 FColor(0.35f, 1.0f, 0.40f, 0.90f);
		FColor core = pulse > 0.5f ? FColor(1.0f, 0.80f, 0.25f, 1.0f) :
									 FColor(0.55f, 1.0f, 0.55f, 1.0f);
		canvas.addEllipse(proj_pt, float2((7.5f + pulse * 3.0f) * z, (7.5f + pulse * 3.0f) * z),
						  glow, 16);
		canvas.addFilledEllipse(proj_pt, float2(4.5f * z, 4.5f * z), core, 16);
	}

	// 1b. Placed proximity landmines (tactical ground marker + armed indicator)
	if(!sp->placedMines().empty()) {
		auto &mine_font = res::getFont("liberation_16");
		for(const auto &m : sp->placedMines()) {
			float2 pt = worldToViewport(m.pos);
			bool friendly = (m.owner_faction == 0);
			FColor ring_col = friendly ?
								  (m.armed ? FColor(1.0f, 0.72f, 0.18f, 0.92f) :
											 FColor(0.45f, 0.90f, 0.45f, 0.85f)) :
								  FColor(1.0f, 0.25f, 0.20f, 0.92f);
			canvas.setMaterial({});
			canvas.addFilledEllipse(pt, float2(7.0f * z, 4.5f * z),
									FColor(0.08f, 0.10f, 0.08f, 0.85f), 14);
			canvas.addEllipse(pt, float2(7.5f * z, 5.0f * z), ring_col, 14);
			canvas.addFilledEllipse(pt, float2(2.5f * z, 2.0f * z), ring_col, 10);
			const char *lbl = friendly ? (m.armed ? "[MINE]" : "[ARM]") : "[!]";
			mine_font.draw(canvas, pt + float2(-16.0f, -16.0f),
						   {(IColor)ring_col, ColorId::black}, lbl);
		}
	}

	// 1b2. Active smoke clouds (translucent layered billowing smoke ellipses)
	if(!sp->activeSmokeClouds().empty()) {
		canvas.setMaterial({});
		float t = float(getTime());
		FRect vp(canvas.viewport());
		for(const auto &sc : sp->activeSmokeClouds()) {
			float2 pt = worldToViewport(sc.pos);
			float screen_r = max(18.0f, sc.radius * 3.8f) * z;
			if(pt.x + screen_r * 1.4f < vp.x() || pt.x - screen_r * 1.4f > vp.ex() ||
			   pt.y + screen_r * 1.4f < vp.y() || pt.y - screen_r * 1.4f > vp.ey())
				continue;
			float fade = clamp(sc.ttl / 2.0f, 0.15f, 1.0f);
			float drift = std::sin(t * 1.4f + sc.pos.x * 0.3f) * 3.5f * z;
			canvas.addFilledEllipse(pt, float2(screen_r * 1.15f, screen_r * 0.68f),
									FColor(0.62f, 0.65f, 0.62f, 0.22f * fade), 24);
			canvas.addFilledEllipse(pt + float2(-screen_r * 0.28f + drift, -screen_r * 0.10f),
									float2(screen_r * 0.72f, screen_r * 0.48f),
									FColor(0.72f, 0.75f, 0.72f, 0.28f * fade), 20);
			canvas.addFilledEllipse(pt + float2(screen_r * 0.26f - drift * 0.8f, screen_r * 0.08f),
									float2(screen_r * 0.68f, screen_r * 0.44f),
									FColor(0.68f, 0.71f, 0.68f, 0.26f * fade), 20);
			canvas.addFilledEllipse(pt + float2(drift * 0.4f, -screen_r * 0.06f),
									float2(screen_r * 0.50f, screen_r * 0.34f),
									FColor(0.82f, 0.85f, 0.82f, 0.34f * fade), 18);
		}
	}

	// 1c. World-space isometric markers for active interactive triggers
	{
		const Actor *active_pc = m_world->refEntity<Actor>(m_actor_ref);

		auto &lbl_font = res::getFont("liberation_16");
		float pulse = 0.5f + 0.5f * std::sin(float(getTime()) * 5.0f);
		const auto &vs_tr = sp->vehicleState();
		bool drew_parked_vehicle = false;

		auto drawParkedVehicleMarker = [&](const float3 &vpos, const string &vtype, int vhp,
										   int vmax_hp, float vangle) {
			float2 vc = worldToViewport(vpos);
			FRect hull(vc - float2(38.0f * z, 20.0f * z), vc + float2(38.0f * z, 20.0f * z));
			FRect inner_hull(hull.min() + float2(4.0f * z, 4.0f * z),
							 hull.max() - float2(4.0f * z, 4.0f * z));
			canvas.setMaterial({});
			canvas.addFilledRect(hull, FColor(0.12f, 0.16f, 0.12f, 0.45f));
			float prev_w = canvas.segmentWidth();
			canvas.setSegmentWidth(2.0f * z);
			canvas.addRect(hull, FColor(0.86f, 0.78f, 0.30f, 0.92f));
			canvas.addRect(inner_hull, FColor(0.48f, 0.78f, 0.45f, 0.82f));
			float2 dir_vec(std::cos(vangle), std::sin(vangle) * 0.5f);
			canvas.addSegment(vc, vc + dir_vec * (22.0f * z), FColor(0.95f, 0.85f, 0.35f, 0.92f));
			canvas.setSegmentWidth(prev_w);

			// Corner wheels
			float2 wh(7.0f * z, 5.0f * z);
			float2 wpad(2.0f * z, 2.0f * z);
			FColor wcol(0.18f, 0.22f, 0.16f, 0.92f);
			canvas.addFilledRect(FRect(hull.min() - wpad, hull.min() + wh), wcol);
			canvas.addFilledRect(
				FRect(float2(hull.ex() - wh.x, hull.y() - wpad.y),
					  float2(hull.ex() + wpad.x, hull.y() + wh.y)),
				wcol);
			canvas.addFilledRect(
				FRect(float2(hull.x() - wpad.x, hull.ey() - wh.y),
					  float2(hull.x() + wh.x, hull.ey() + wpad.y)),
				wcol);
			canvas.addFilledRect(FRect(hull.max() - wh, hull.max() + wpad), wcol);

			// HP bar above parked vehicle
			float hp_frac = vmax_hp > 0 ? clamp(float(vhp) / float(vmax_hp), 0.0f, 1.0f) : 1.0f;
			FRect hp_bg(float2(hull.x(), hull.y() - 10.0f), float2(hull.ex(), hull.y() - 4.0f));
			FRect hp_fill(hp_bg.min(),
						  float2(hp_bg.x() + hp_bg.width() * hp_frac, hp_bg.ey()));
			canvas.addFilledRect(hp_bg, FColor(0.08f, 0.08f, 0.08f, 0.88f));
			canvas.addFilledRect(hp_fill, hp_frac > 0.35f ? FColor(0.32f, 0.92f, 0.38f, 0.95f) :
															FColor(0.96f, 0.30f, 0.22f, 0.95f));
			canvas.addRect(hp_bg, FColor(0.75f, 0.80f, 0.72f, 0.85f));

			string vname = vtype.empty() || vtype == "None (On Foot)" ? string("VEHICLE") : vtype;
			string vlbl =
				stdFormat("[%s %d/%d HP] [E] Board [V] Trunk", vname.c_str(), vhp, vmax_hp);
			float2 lsz = float2(lbl_font.evalExtents(vlbl).size());
			lbl_font.draw(canvas, float2(vc.x - lsz.x * 0.5f, hull.y() - 24.0f),
						  {(IColor)FColor(0.98f, 0.90f, 0.45f, 1.0f), ColorId::black}, vlbl);
		};

		if(!vs_tr.active && vs_tr.hp > 0 && length(vs_tr.pos) > 0.1f) {
			drawParkedVehicleMarker(vs_tr.pos, vs_tr.type, vs_tr.hp, max(1, vs_tr.max_hp),
									vs_tr.dir_angle);
			drew_parked_vehicle = true;
		}

		for(int n = 0; n < m_world->entityCount(); n++) {
			const Trigger *trig = m_world->refEntity<Trigger>(n);
			if(!trig || !trig->isActive())
				continue;
			FBox bb = trig->boundingBox();
			float3 center = bb.center();
			float2 pt = worldToViewport(float3(center.x, bb.min().y, center.z));
			auto cid = trig->classId();

			if(cid == TriggerClassId::switch_zone) {
				float rx = 14.0f * z, ry = 8.0f * z;
				FColor cyan(0.22f, 0.92f, 1.0f, 0.78f + 0.20f * pulse);
				canvas.setMaterial({});
				canvas.addSegment(float2(pt.x, pt.y - ry), float2(pt.x + rx, pt.y), cyan);
				canvas.addSegment(float2(pt.x + rx, pt.y), float2(pt.x, pt.y + ry), cyan);
				canvas.addSegment(float2(pt.x, pt.y + ry), float2(pt.x - rx, pt.y), cyan);
				canvas.addSegment(float2(pt.x - rx, pt.y), float2(pt.x, pt.y - ry), cyan);
				canvas.addFilledEllipse(pt, float2(3.5f * z, 2.2f * z), cyan, 10);
				if(active_pc && !active_pc->isDead() &&
				   distance(active_pc->pos(), center) <= 28.0f) {
					lbl_font.draw(canvas, pt + float2(-10.0f, -22.0f),
								  {(IColor)FColor(0.55f, 0.98f, 1.0f, 1.0f), ColorId::black}, "[E]");
				}
			} else if(cid == TriggerClassId::force_barrier) {
				float2 c0 = worldToViewport(float3(bb.min().x, bb.min().y, bb.min().z));
				float2 c1 = worldToViewport(float3(bb.max().x, bb.min().y, bb.max().z));
				float2 c2 = worldToViewport(float3(bb.min().x, bb.max().y, bb.min().z));
				float2 c3 = worldToViewport(float3(bb.max().x, bb.max().y, bb.max().z));
				FColor red(1.0f, 0.18f + 0.18f * pulse, 0.18f, 0.65f + 0.30f * pulse);
				canvas.setMaterial({});
				float prev_w = canvas.segmentWidth();
				canvas.setSegmentWidth(2.2f * z);
				for(int k = 0; k < 4; k++) {
					float t = float(k) / 3.0f;
					float2 a = c0 + (c2 - c0) * t;
					float2 b = c1 + (c3 - c1) * t;
					canvas.addSegment(a, b, red);
				}
				canvas.addSegment(c0, c2, red);
				canvas.addSegment(c1, c3, red);
				canvas.setSegmentWidth(prev_w);
			} else if(cid == TriggerClassId::trap_zone && sp->isTrapDetected(trig->ref())) {
				FColor orange(1.0f, 0.56f, 0.12f, 0.85f + 0.15f * pulse);
				float2 top(pt.x, pt.y - 11.0f * z);
				float2 br(pt.x + 11.0f * z, pt.y + 7.0f * z);
				float2 bl(pt.x - 11.0f * z, pt.y + 7.0f * z);
				canvas.setMaterial({});
				float prev_w = canvas.segmentWidth();
				canvas.setSegmentWidth(2.0f * z);
				canvas.addSegment(top, br, orange);
				canvas.addSegment(br, bl, orange);
				canvas.addSegment(bl, top, orange);
				canvas.setSegmentWidth(prev_w);
				lbl_font.draw(canvas, pt + float2(-18.0f, -24.0f),
							  {(IColor)orange, ColorId::black}, "[TRAP]");
			} else if(cid == TriggerClassId::radiation_zone) {
				float rx = (20.0f + pulse * 3.0f) * z;
				float ry = (11.0f + pulse * 1.5f) * z;
				FColor rad(0.32f, 1.0f, 0.25f, 0.55f + 0.30f * pulse);
				canvas.setMaterial({});
				canvas.addSegment(float2(pt.x, pt.y - ry), float2(pt.x + rx, pt.y), rad);
				canvas.addSegment(float2(pt.x + rx, pt.y), float2(pt.x, pt.y + ry), rad);
				canvas.addSegment(float2(pt.x, pt.y + ry), float2(pt.x - rx, pt.y), rad);
				canvas.addSegment(float2(pt.x - rx, pt.y), float2(pt.x, pt.y - ry), rad);
				canvas.addEllipse(pt, float2(rx * 0.55f, ry * 0.55f), rad, 14);
				lbl_font.draw(canvas, pt + float2(-16.0f, -20.0f),
							  {(IColor)FColor(0.45f, 1.0f, 0.35f, 0.92f), ColorId::black}, "[RAD]");
			} else if(cid == TriggerClassId::exit_zone) {
				float rx = (22.0f + pulse * 2.5f) * z;
				float ry = (12.0f + pulse * 1.5f) * z;
				FColor exit_col(0.28f, 0.98f, 0.42f, 0.72f + 0.22f * pulse);
				canvas.setMaterial({});
				canvas.addEllipse(pt, float2(rx, ry), exit_col, 18);
				// Exit chevron inside ring
				canvas.addSegment(pt + float2(-8.0f * z, -3.0f * z), pt + float2(0.0f, 4.0f * z),
								  exit_col);
				canvas.addSegment(pt + float2(0.0f, 4.0f * z), pt + float2(8.0f * z, -3.0f * z),
								  exit_col);
				lbl_font.draw(canvas, pt + float2(-18.0f, -24.0f),
							  {(IColor)FColor(0.55f, 1.0f, 0.60f, 0.96f), ColorId::black}, "[EXIT]");
			} else if(cid == TriggerClassId::vehicle_zone && !vs_tr.active && !drew_parked_vehicle) {
				int vhp = vs_tr.hp > 0 ? vs_tr.hp : 250;
				int vmax_hp = vs_tr.max_hp > 0 ? vs_tr.max_hp : 250;
				drawParkedVehicleMarker(center, SinglePlayerMode::campaignState().vehicle, vhp,
										vmax_hp, vs_tr.dir_angle);
				drew_parked_vehicle = true;
			}
		}
	}

	// 2. Active vehicle entity armored silhouette/hull + rich tactical HUD badge
	const auto &vs = sp->vehicleState();
	if(vs.active) {
		float2 veh_center = worldToViewport(vs.pos);
		FRect hull(veh_center - float2(44.0f * z, 24.0f * z),
				   veh_center + float2(44.0f * z, 24.0f * z));
		FRect inner_hull(hull.min() + float2(4.0f * z, 4.0f * z),
						 hull.max() - float2(4.0f * z, 4.0f * z));

		bool occupied = !vs.passenger_pcs.empty();
		canvas.setMaterial({});
		canvas.addFilledRect(hull, occupied ? FColor(0.14f, 0.22f, 0.12f, 0.34f) :
											  FColor(0.12f, 0.16f, 0.14f, 0.28f));
		float prev_w = canvas.segmentWidth();
		canvas.setSegmentWidth(2.0f * z);
		canvas.addRect(hull, occupied ? FColor(0.55f, 0.92f, 0.42f, 0.95f) :
										FColor(0.55f, 0.78f, 0.65f, 0.85f));
		canvas.addRect(inner_hull, FColor(0.85f, 0.78f, 0.30f, 0.82f));
		float2 dir_vec(std::cos(vs.dir_angle), std::sin(vs.dir_angle) * 0.5f);
		canvas.addSegment(veh_center, veh_center + dir_vec * (28.0f * z),
						  FColor(0.98f, 0.86f, 0.35f, 0.95f));

		const auto &vinst = sp->activeVehicleInstance();
		string canon_veh = SinglePlayerMode::canonicalVehicleType(vs.type);
		bool has_turret = vinst.spec().has_turret || canon_veh == "Tank" ||
						  canon_veh == "APC" || canon_veh == "NukeAPC";
		if(has_turret) {
			float turret_ang = vinst.turret_angle;
			float2 turret_dir(std::cos(turret_ang), std::sin(turret_ang) * 0.5f);
			canvas.addFilledEllipse(veh_center, float2(11.0f * z, 7.5f * z),
									FColor(0.18f, 0.28f, 0.16f, 0.94f), 16);
			canvas.addEllipse(veh_center, float2(11.0f * z, 7.5f * z),
							  FColor(0.95f, 0.86f, 0.38f, 0.96f), 16);
			canvas.setSegmentWidth(4.0f * z);
			canvas.addSegment(veh_center, veh_center + turret_dir * (36.0f * z),
							  FColor(0.92f, 0.94f, 0.78f, 0.98f));
			canvas.setSegmentWidth(2.0f * z);
			canvas.addSegment(veh_center, veh_center + turret_dir * (38.0f * z),
							  FColor(0.35f, 0.42f, 0.30f, 0.95f));
		}
		canvas.setSegmentWidth(prev_w);

		// Corner wheel / armor plate blocks
		float2 wh(8.0f * z, 6.0f * z);
		float2 wpad(2.0f * z, 2.0f * z);
		FColor wheel_col(0.20f, 0.24f, 0.18f, 0.92f);
		canvas.addFilledRect(FRect(hull.min() - wpad, hull.min() + wh), wheel_col);
		canvas.addFilledRect(
			FRect(float2(hull.ex() - wh.x, hull.y() - wpad.y),
				  float2(hull.ex() + wpad.x, hull.y() + wh.y)),
			wheel_col);
		canvas.addFilledRect(
			FRect(float2(hull.x() - wpad.x, hull.ey() - wh.y),
				  float2(hull.x() + wh.x, hull.ey() + wpad.y)),
			wheel_col);
		canvas.addFilledRect(FRect(hull.max() - wh, hull.max() + wpad), wheel_col);

		string type_upper = vs.type.empty() ? string("VEHICLE") : vs.type;
		for(char &c : type_upper)
			c = (char)std::toupper((unsigned char)c);
		string badge = stdFormat("[%s: %d/%d seats | HP %d/%d | RMB Cannon]", type_upper.c_str(),
								 (int)vs.passenger_pcs.size(), vs.seat_capacity, vs.hp, vs.max_hp);
		auto &font = res::getFont("liberation_16");
		float2 bsz = float2(font.evalExtents(badge).size());
		float bx = hull.center().x - bsz.x * 0.5f;
		float by = hull.y() - bsz.y - 12.0f;
		FRect brect(float2(bx - 6.0f, by - 3.0f), float2(bx + bsz.x + 6.0f, by + bsz.y + 3.0f));
		canvas.addFilledRect(brect, FColor(0.05f, 0.09f, 0.05f, 0.92f));
		canvas.addRect(brect, FColor(0.95f, 0.84f, 0.32f, 0.95f));
		font.draw(canvas, float2(bx, by),
				  {(IColor)FColor(1.0f, 0.92f, 0.45f, 1.0f), ColorId::black}, badge);
	} else if(const auto *rpg = asPtr(sp->activeSoldierRPG()); rpg && rpg->in_vehicle && m_pc) {
		const Actor *pc_actor = m_world->refEntity<Actor>(m_pc->entityRef());
		if(pc_actor && !pc_actor->isDead()) {
			FBox pc_bb = pc_actor->boundingBox();
			float2 v_center = worldToViewport(pc_bb.center());
			float2 half_sz = worldToScreen(pc_bb).size() * 0.5f * z;
			FRect bbox_screen(v_center - half_sz, v_center + half_sz);
			FRect hull(bbox_screen.min() - float2(26.0f * z, 12.0f * z),
					   bbox_screen.max() + float2(26.0f * z, 12.0f * z));
			FRect inner_hull(hull.min() + float2(4.0f * z, 4.0f * z),
							 hull.max() - float2(4.0f * z, 4.0f * z));

			canvas.setMaterial({});
			canvas.addFilledRect(hull, FColor(0.14f, 0.20f, 0.12f, 0.38f));
			float prev_w = canvas.segmentWidth();
			canvas.setSegmentWidth(2.0f * z);
			canvas.addRect(hull, FColor(0.55f, 0.90f, 0.42f, 0.95f));
			canvas.addRect(inner_hull, FColor(0.85f, 0.78f, 0.30f, 0.85f));
			canvas.setSegmentWidth(prev_w);

			// Corner wheel / armor plate blocks
			float2 wh(7.0f * z, 5.0f * z);
			float2 wpad(2.0f * z, 2.0f * z);
			FColor wheel_col(0.20f, 0.24f, 0.18f, 0.92f);
			canvas.addFilledRect(FRect(hull.min() - wpad, hull.min() + wh), wheel_col);
			canvas.addFilledRect(
				FRect(float2(hull.ex() - wh.x, hull.y() - wpad.y),
					  float2(hull.ex() + wpad.x, hull.y() + wh.y)),
				wheel_col);
			canvas.addFilledRect(
				FRect(float2(hull.x() - wpad.x, hull.ey() - wh.y),
					  float2(hull.x() + wh.x, hull.ey() + wpad.y)),
				wheel_col);
			canvas.addFilledRect(FRect(hull.max() - wh, hull.max() + wpad), wheel_col);

			string veh_low = toLowerCopy(SinglePlayerMode::campaignState().vehicle);
			string badge = (veh_low.find("apc") != string::npos ||
							veh_low.find("armored") != string::npos) ?
							   "[APC MOUNTED]" :
							   (veh_low.find("hummer") != string::npos ? "[HUMMER MOUNTED]" :
																		 "[HUMMER / APC MOUNTED]");
			auto &font = res::getFont("liberation_16");
			float2 bsz = float2(font.evalExtents(badge).size());
			float bx = hull.center().x - bsz.x * 0.5f;
			float by = hull.y() - bsz.y - 10.0f;
			FRect brect(float2(bx - 6.0f, by - 3.0f), float2(bx + bsz.x + 6.0f, by + bsz.y + 3.0f));
			canvas.addFilledRect(brect, FColor(0.05f, 0.09f, 0.05f, 0.90f));
			canvas.addRect(brect, FColor(0.95f, 0.84f, 0.32f, 0.95f));
			font.draw(canvas, float2(bx, by),
					  {(IColor)FColor(1.0f, 0.92f, 0.45f, 1.0f), ColorId::black}, badge);
		}
	}
}

void Controller::drawFogOfWar(Canvas2D &canvas) const {
	if(!m_fow_enabled || m_fow_grid.empty() || m_fow_w <= 0 || m_fow_h <= 0)
		return;

	int2 vp_i = canvas.viewport().size();
	float2 vp_size = float2(vp_i);

	// Project 4 viewport corners (zoom-aware, compensating for ground height gy) to world XZ plane
	float gy = m_fow_ground_y;
	float2 gy_off(0.0f, 7.0f * gy);
	float2 wc[4] = {
		screenToWorld(float2(mouseToWorldScreen(int2(0, 0))) + gy_off),
		screenToWorld(float2(mouseToWorldScreen(int2(vp_i.x, 0))) + gy_off),
		screenToWorld(float2(mouseToWorldScreen(int2(0, vp_i.y))) + gy_off),
		screenToWorld(float2(mouseToWorldScreen(int2(vp_i.x, vp_i.y))) + gy_off),
	};
	float min_wx = min(min(wc[0].x, wc[1].x), min(wc[2].x, wc[3].x)) - s_fow_cell_size * 4.0f;
	float max_wx = max(max(wc[0].x, wc[1].x), max(wc[2].x, wc[3].x)) + s_fow_cell_size * 4.0f;
	float min_wz = min(min(wc[0].y, wc[1].y), min(wc[2].y, wc[3].y)) - s_fow_cell_size * 4.0f;
	float max_wz = max(max(wc[0].y, wc[1].y), max(wc[2].y, wc[3].y)) + s_fow_cell_size * 4.0f;

	int cx0 = clamp(int(std::floor(min_wx / s_fow_cell_size)), 0, m_fow_w - 1);
	int cx1 = clamp(int(std::floor(max_wx / s_fow_cell_size)), 0, m_fow_w - 1);
	int cz0 = clamp(int(std::floor(min_wz / s_fow_cell_size)), 0, m_fow_h - 1);
	int cz1 = clamp(int(std::floor(max_wz / s_fow_cell_size)), 0, m_fow_h - 1);
	if(cx0 > cx1 || cz0 > cz1)
		return;

	vector<float2> quad_verts;
	vector<IColor> quad_colors;
	int approx_cells = (cx1 - cx0 + 1) * (cz1 - cz0 + 1);
	quad_verts.reserve(size_t(min(approx_cells, 4096)) * 4);
	quad_colors.reserve(size_t(min(approx_cells, 4096)) * 4);

	const IColor unexplored_col(6, 10, 8, 185);
	const IColor explored_col(6, 10, 8, 90);

	for(int cz = cz0; cz <= cz1; cz++) {
		float z0 = float(cz) * s_fow_cell_size;
		float z1 = z0 + s_fow_cell_size;
		size_t row_off = size_t(cz) * size_t(m_fow_w);
		for(int cx = cx0; cx <= cx1; cx++) {
			uint8_t state = m_fow_grid[row_off + size_t(cx)];
			if(state == 2)
				continue;

			float x0 = float(cx) * s_fow_cell_size;
			float x1 = x0 + s_fow_cell_size;
			float2 p0 = worldToViewport(float3(x0, gy, z0));
			float2 p1 = worldToViewport(float3(x1, gy, z0));
			float2 p2 = worldToViewport(float3(x1, gy, z1));
			float2 p3 = worldToViewport(float3(x0, gy, z1));

			float sx_min = min(min(p0.x, p1.x), min(p2.x, p3.x));
			float sx_max = max(max(p0.x, p1.x), max(p2.x, p3.x));
			float sy_min = min(min(p0.y, p1.y), min(p2.y, p3.y));
			float sy_max = max(max(p0.y, p1.y), max(p2.y, p3.y));
			if(sx_max < 0.0f || sx_min > vp_size.x || sy_max < 0.0f || sy_min > vp_size.y)
				continue;

			IColor col = (state == 0) ? unexplored_col : explored_col;
			quad_verts.push_back(p0);
			quad_verts.push_back(p1);
			quad_verts.push_back(p2);
			quad_verts.push_back(p3);
			quad_colors.push_back(col);
			quad_colors.push_back(col);
			quad_colors.push_back(col);
			quad_colors.push_back(col);
		}
	}

	if(!quad_verts.empty()) {
		canvas.setMaterial({{}, ColorId::white, SimpleBlendingMode::normal});
		canvas.addQuads(quad_verts, {}, quad_colors);
		canvas.setMaterial({});
	}
}

void Controller::drawDebriefModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp || !sp->isDebriefPending())
		return;

	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float pad = 22.0f;
	float panel_w = clamp(vp_size.x - 100.0f, 380.0f, 700.0f);
	float inner_w = panel_w - pad * 2.0f;

	string title = sp->debriefTitle().empty() ? string("MISSION DEBRIEFING") : sp->debriefTitle();
	float2 title_size = float2(font.evalExtents(title).size());

	vector<string> wrapped_lines;
	float body_h = 0.0f;
	for(const string &raw : sp->debriefLines()) {
		string resolved = raw;
		if(!raw.empty() && !m_locale_strings.empty()) {
			auto it = m_locale_strings.find(toLower(raw));
			if(it != m_locale_strings.end() && !it->second.empty())
				resolved = it->second;
		}
		string w = resolved.empty() ? string(" ") : wrapText(font, resolved, inner_w);
		float2 sz = float2(font.evalExtents(w).size());
		body_h += max(18.0f, sz.y) + 6.0f;
		wrapped_lines.push_back(std::move(w));
	}
	if(wrapped_lines.empty()) {
		wrapped_lines.push_back("Mission complete. Return to Brotherhood Bunker.");
		body_h = 24.0f;
	}

	string footer = "[ENTER / SPACE] Continue";
	float2 footer_size = float2(font.evalExtents(footer).size());

	float panel_h =
		min(vp_size.y - 72.0f, pad + title_size.y + 16.0f + body_h + 22.0f + footer_size.y + pad);
	float2 top_left((vp_size.x - panel_w) * 0.5f, (vp_size.y - panel_h) * 0.5f);
	FRect panel(top_left, top_left + float2(panel_w, panel_h));
	FRect inner_panel(panel.min() + float2(4.0f, 4.0f), panel.max() - float2(4.0f, 4.0f));

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.55f));
	canvas.addFilledRect(panel, FColor(0.04f, 0.06f, 0.05f, 0.95f));
	canvas.addRect(panel, FColor(0.85f, 0.74f, 0.32f, 0.98f));
	canvas.addRect(inner_panel, FColor(0.38f, 0.72f, 0.40f, 0.60f));

	float title_y = panel.y() + pad;
	font.draw(canvas, float2(panel.x() + pad, title_y),
			  {(IColor)FColor(1.0f, 0.88f, 0.35f, 1.0f), ColorId::black}, title);

	float sep_y = title_y + title_size.y + 8.0f;
	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + pad, sep_y), float2(panel.ex() - pad, sep_y),
					  FColor(0.75f, 0.65f, 0.28f, 0.85f));

	float cur_y = sep_y + 12.0f;
	float max_body_y = panel.ey() - pad - footer_size.y - 12.0f;
	for(size_t i = 0; i < wrapped_lines.size(); i++) {
		if(cur_y >= max_body_y)
			break;
		const string &line = wrapped_lines[i];
		float2 sz = float2(font.evalExtents(line).size());
		FColor col = (line.find("XP") != string::npos || line.find("Scrip") != string::npos ||
					  line.find("Rank") != string::npos || line.find("VICTORY") != string::npos) ?
						 FColor(0.65f, 0.96f, 0.62f, 1.0f) :
						 FColor(0.90f, 0.94f, 0.88f, 1.0f);
		font.draw(canvas, float2(panel.x() + pad, cur_y), {(IColor)col, ColorId::black}, line);
		cur_y += max(18.0f, sz.y) + 6.0f;
	}

	float footer_x = panel.ex() - pad - footer_size.x;
	float footer_y = panel.ey() - pad - footer_size.y;
	font.draw(canvas, float2(footer_x, footer_y),
			  {(IColor)FColor(0.55f, 0.95f, 0.55f, 0.98f), ColorId::black}, footer);
}

void Controller::drawMissionFailedModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp || !sp->isMissionFailed())
		return;

	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 560.0f, 270.0f);
	FRect inner_panel(panel.min() + float2(4.0f, 4.0f), panel.max() - float2(4.0f, 4.0f));

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.68f));
	canvas.addFilledRect(panel, FColor(0.07f, 0.03f, 0.03f, 0.96f));
	canvas.addRect(panel, FColor(0.95f, 0.28f, 0.22f, 0.98f));
	canvas.addRect(inner_panel, FColor(0.85f, 0.62f, 0.26f, 0.55f));

	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 18.0f),
			  {(IColor)FColor(1.0f, 0.35f, 0.28f, 1.0f), ColorId::black},
			  "MISSION FAILED - BROTHERHOOD OF STEEL");

	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + 24.0f, panel.y() + 48.0f),
					  float2(panel.ex() - 24.0f, panel.y() + 48.0f),
					  FColor(0.88f, 0.32f, 0.24f, 0.85f));

	string reason = sp->missionFailReason().empty() ?
						string("Your squad failed to complete the mission.") :
						sp->missionFailReason();
	string wrapped = wrapText(font, reason, panel.width() - 48.0f);
	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 64.0f),
			  {(IColor)FColor(0.96f, 0.92f, 0.88f, 1.0f), ColorId::black}, wrapped);

	bool tough_guy = SinglePlayerMode::campaignState().tough_guy;
	if(tough_guy) {
		string permadeath_msg =
			"TOUGH GUY PERMADEATH — Campaign Save Deleted. Press [ESC] for Main Menu.";
		string wrapped_pd = wrapText(font, permadeath_msg, panel.width() - 48.0f);
		font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 124.0f),
				  {(IColor)FColor(1.0f, 0.42f, 0.30f, 1.0f), ColorId::black}, wrapped_pd);

		FRect menu_btn(float2(panel.x() + 24.0f, panel.ey() - 56.0f),
					   float2(panel.ex() - 24.0f, panel.ey() - 14.0f));
		bool hovered = pointInRect(mpos, menu_btn);
		canvas.setMaterial({});
		canvas.addFilledRect(menu_btn, hovered ? FColor(0.24f, 0.08f, 0.08f, 0.96f) :
												 FColor(0.11f, 0.05f, 0.05f, 0.92f));
		canvas.addRect(menu_btn, hovered ? FColor(1.0f, 0.45f, 0.35f, 0.98f) :
										   FColor(0.90f, 0.30f, 0.24f, 0.92f));
		font.draw(canvas, float2(menu_btn.x() + 14.0f, menu_btn.y() + 12.0f),
				  {(IColor)FColor(1.0f, 0.92f, 0.88f, 1.0f), ColorId::black},
				  "[ESC] Return to Main Menu");
		return;
	}

	FRect retry_btn(float2(panel.x() + 24.0f, panel.ey() - 102.0f),
					float2(panel.ex() - 24.0f, panel.ey() - 60.0f));
	FRect bunker_btn(float2(panel.x() + 24.0f, panel.ey() - 52.0f),
					 float2(panel.ex() - 24.0f, panel.ey() - 10.0f));

	auto drawBtn = [&](const FRect &r, const char *label, FColor accent) {
		bool hovered = pointInRect(mpos, r);
		canvas.setMaterial({});
		canvas.addFilledRect(r, hovered ? FColor(0.20f, 0.12f, 0.08f, 0.96f) :
										  FColor(0.09f, 0.06f, 0.05f, 0.90f));
		canvas.addRect(r, hovered ? FColor(1.0f, 0.88f, 0.35f, 0.98f) : accent);
		font.draw(canvas, float2(r.x() + 14.0f, r.y() + 12.0f),
				  {(IColor)FColor(0.96f, 0.96f, 0.90f, 1.0f), ColorId::black}, label);
	};

	drawBtn(retry_btn, "[R / ENTER] Retry Mission", FColor(0.95f, 0.72f, 0.28f, 0.92f));
	drawBtn(bunker_btn, "[B / ESC] Return to Bunker", FColor(0.45f, 0.85f, 0.50f, 0.92f));
}

void Controller::drawDialogueOverlay(Canvas2D &canvas) const {
	if(!m_dialogue_open)
		return;

	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float pad = 18.0f;
	float panel_w = clamp(vp_size.x - 100.0f, 340.0f, 680.0f);
	float inner_w = panel_w - pad * 2.0f;

	string wrapped = wrapText(font, m_dialogue_text, inner_w);
	float2 title_size = float2(font.evalExtents(m_dialogue_title).size());
	float2 body_size = float2(font.evalExtents(wrapped).size());
	string footer = !m_dialogue_launch_map.empty() ?
						"[L] Load Encounter Map  |  [ENTER / ESC / Click] Continue" :
						"[Press ENTER / ESC or Click to continue]";
	float2 footer_size = float2(font.evalExtents(footer).size());

	float panel_h =
		min(vp_size.y - 80.0f, pad + title_size.y + 12.0f + body_size.y + 18.0f + footer_size.y + pad);
	float2 top_left((vp_size.x - panel_w) * 0.5f, (vp_size.y - panel_h) * 0.5f);
	FRect panel(top_left, top_left + float2(panel_w, panel_h));

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.38f));
	canvas.addFilledRect(panel, FColor(0.04f, 0.06f, 0.05f, 0.93f));
	canvas.addRect(panel, FColor(0.80f, 0.70f, 0.32f, 0.95f));

	float title_y = panel.y() + pad;
	font.draw(canvas, float2(panel.x() + pad, title_y),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, m_dialogue_title);

	float sep_y = title_y + title_size.y + 6.0f;
	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + pad, sep_y), float2(panel.ex() - pad, sep_y),
					  FColor(0.65f, 0.58f, 0.28f, 0.75f));

	font.draw(canvas, float2(panel.x() + pad, sep_y + 8.0f),
			  {(IColor)FColor(0.92f, 0.94f, 0.90f, 1.0f), ColorId::black}, wrapped);

	float footer_x = panel.ex() - pad - footer_size.x;
	float footer_y = panel.ey() - pad - footer_size.y;
	font.draw(canvas, float2(footer_x, footer_y),
			  {(IColor)FColor(0.55f, 0.85f, 0.55f, 0.95f), ColorId::black}, footer);
}

void Controller::drawBunkerTopBar(Canvas2D &canvas) const {
	if(!isBunkerMap())
		return;
	const auto *sp = singlePlayerMode();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	auto items = layoutBunkerTopBar(vp_size, font, SinglePlayerMode::campaignState().scrip,
									sp && sp->pcCount() > 1);

	for(const auto &item : items) {
		bool is_badge = item.action_id < 0;
		bool hovered = !is_badge && m_hub_modal == HubModal::none && !m_dialogue_open &&
					   pointInRect(mpos, item.rect);
		FColor bg = is_badge ? FColor(0.08f, 0.07f, 0.03f, 0.88f) :
					hovered	 ? FColor(0.14f, 0.20f, 0.12f, 0.92f) :
							   FColor(0.04f, 0.06f, 0.05f, 0.85f);
		FColor border = is_badge ? FColor(0.90f, 0.76f, 0.28f, 0.95f) :
						hovered	 ? FColor(0.45f, 1.0f, 0.55f, 0.98f) :
								   FColor(0.65f, 0.60f, 0.28f, 0.85f);
		FColor text_col = is_badge ? FColor(1.0f, 0.88f, 0.35f, 1.0f) :
						  hovered  ? FColor(1.0f, 1.0f, 0.80f, 1.0f) :
									 FColor(0.88f, 0.92f, 0.86f, 0.98f);

		canvas.setMaterial({});
		canvas.addFilledRect(item.rect, bg);
		canvas.addRect(item.rect, border);
		font.draw(canvas, float2(item.rect.x() + 10.0f, item.rect.y() + 5.0f),
				  {(IColor)text_col, ColorId::black}, item.label);
	}
}

void Controller::drawHubModal(Canvas2D &canvas) const {
	switch(m_hub_modal) {
	case HubModal::recruit:
		drawRecruitModal(canvas);
		break;
	case HubModal::merchant:
		drawMerchantModal(canvas);
		break;
	case HubModal::mechanic:
		drawMechanicModal(canvas);
		break;
	case HubModal::world_map:
		drawWorldMapModal(canvas);
		break;
	case HubModal::char_sheet:
		drawCharSheetModal(canvas);
		break;
	case HubModal::char_create:
		drawCharCreateModal(canvas);
		break;
	case HubModal::encounter_prompt:
		drawEncounterPromptModal(canvas);
		break;
	case HubModal::ending_choice:
		drawEndingChoiceModal(canvas);
		break;
	case HubModal::save_slots:
		drawSaveSlotsModal(canvas);
		break;
	case HubModal::loot_transfer:
		drawLootTransferModal(canvas);
		break;
	case HubModal::vehicle_trunk:
		drawVehicleTrunkModal(canvas);
		break;
	case HubModal::none:
		break;
	}
}

void Controller::drawRecruitModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp)
		return;
	const auto &state = SinglePlayerMode::campaignState();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 700.0f, 490.0f);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.52f));
	canvas.addFilledRect(panel, FColor(0.04f, 0.06f, 0.05f, 0.95f));
	canvas.addRect(panel, FColor(0.85f, 0.72f, 0.30f, 0.98f));

	constexpr int rows_per_page = 6;
	int bunker_tier = clamp(currentBunkerTier(m_world->mapName()) + state.recruit_pool_tier, 1, 5);
	int player_rank = sp->brotherhoodRankIndex();
	const auto &recruits = BunkerRoster::allRecruits();
	int total = (int)recruits.size();
	int scroll = clamp(m_recruit_scroll, 0, max(0, total - rows_per_page));
	int cur_page = (scroll / rows_per_page) + 1;
	int total_pages = max(1, (total + rows_per_page - 1) / rows_per_page);

	string title = stdFormat("%s (%s) - Squad (%d/6) | Scrip: %d | Roster: %d",
							 locale::get("charSelectMenu_title", "CHARACTER SELECTION"),
							 bunkerNameForTier(bunker_tier), sp->pcCount(), state.scrip, total);
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 16.0f),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, title);

	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + 20.0f, panel.y() + 44.0f),
					  float2(panel.ex() - 20.0f, panel.y() + 44.0f),
					  FColor(0.65f, 0.58f, 0.28f, 0.8f));

	string leader_note = stdFormat("Squad Leader: Rex (Permanent)  |  Page %d / %d", cur_page,
								   total_pages);
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 50.0f),
			  {(IColor)FColor(0.65f, 0.85f, 0.65f, 0.95f), ColorId::black}, leader_note);

	float row_y = panel.y() + 74.0f;
	float row_h = 48.0f;
	for(int i = 0; i < rows_per_page; i++) {
		int idx = scroll + i;
		if(idx >= total)
			break;
		const auto &rec = recruits[idx];
		bool in_squad = std::find(state.squad_roster.begin(), state.squad_roster.end(), rec.name) !=
						state.squad_roster.end();
		bool bunker_locked = rec.min_bunker > bunker_tier && !state.unlock_all_missions;
		bool rank_locked =
			recruitMinRankToBrotherhoodIdx(rec.min_rank_idx) > player_rank &&
			!state.unlock_all_missions;
		bool locked = bunker_locked || rank_locked;
		FRect row(float2(panel.x() + 20.0f, row_y + i * (row_h + 6.0f)),
				  float2(panel.ex() - 20.0f, row_y + i * (row_h + 6.0f) + row_h));
		bool hovered = pointInRect(mpos, row);

		FColor row_bg = in_squad ? FColor(0.08f, 0.16f, 0.09f, 0.90f) :
						locked	 ? FColor(0.05f, 0.05f, 0.06f, 0.82f) :
						hovered	 ? FColor(0.11f, 0.14f, 0.12f, 0.92f) :
								   FColor(0.06f, 0.08f, 0.07f, 0.85f);
		FColor row_border = hovered	 ? FColor(0.95f, 0.84f, 0.38f, 0.95f) :
							in_squad ? FColor(0.35f, 0.90f, 0.45f, 0.85f) :
							locked	 ? FColor(0.35f, 0.28f, 0.28f, 0.65f) :
									   FColor(0.35f, 0.42f, 0.38f, 0.75f);

		canvas.setMaterial({});
		canvas.addFilledRect(row, row_bg);
		canvas.addRect(row, row_border);

		bool rehired = state.hired_recruits.count(rec.name) > 0;
		int final_cost = rehired ? 0 : sp->recruitCost(rec.cost);
		string cost_str = rehired			  ? "Free (Re-hire)" :
						  final_cost == 0	  ? "Free" :
						  final_cost < rec.cost ?
							  stdFormat("%d Sc (CHA -%d)", final_cost, rec.cost - final_cost) :
							  stdFormat("%d Sc", final_cost);
		string tag0 = rec.tag_skills[0].empty() ? string("General") : rec.tag_skills[0];
		string left_text = stdFormat("[%d] %s [%s] - %s (%s)", i + 1, rec.name.c_str(),
									 rec.race.c_str(), tag0.c_str(), cost_str.c_str());
		font.draw(canvas, float2(row.x() + 12.0f, row.y() + 6.0f),
				  {(IColor)(locked ? FColor(0.60f, 0.62f, 0.60f, 0.90f) :
									 FColor(0.94f, 0.96f, 0.92f, 1.0f)),
				   ColorId::black},
				  left_text);

		string sub_text =
			stdFormat("S:%d P:%d E:%d C:%d I:%d A:%d L:%d | %s", rec.special[0], rec.special[1],
					  rec.special[2], rec.special[3], rec.special[4], rec.special[5],
					  rec.special[6], bunkerNameForTier(rec.min_bunker));
		font.draw(canvas, float2(row.x() + 12.0f, row.y() + 26.0f),
				  {(IColor)FColor(0.68f, 0.80f, 0.70f, 0.90f), ColorId::black}, sub_text);

		string action_text = in_squad	   ? "[IN SQUAD: Dismiss]" :
							 bunker_locked ? stdFormat("[%s]", bunkerNameForTier(rec.min_bunker)) :
							 rank_locked   ? stdFormat("[Req: %s]",
													   recruitMinRankName(rec.min_rank_idx)) :
											 "[RECRUIT]";
		float2 action_sz = float2(font.evalExtents(action_text).size());
		FColor action_col = in_squad ? FColor(1.0f, 0.55f, 0.40f, 1.0f) :
							locked	 ? FColor(0.75f, 0.52f, 0.42f, 0.88f) :
									   FColor(0.45f, 1.0f, 0.55f, 1.0f);
		font.draw(canvas, float2(row.ex() - action_sz.x - 12.0f, row.y() + 14.0f),
				  {(IColor)action_col, ColorId::black}, action_text);
	}

	float nav_y = panel.ey() - 72.0f;
	auto drawRecruitNav = [&](const FRect &r, const char *lbl, bool enabled) {
		bool hov = enabled && pointInRect(mpos, r);
		canvas.setMaterial({});
		canvas.addFilledRect(r, hov ? FColor(0.14f, 0.24f, 0.14f, 0.96f) :
									  FColor(0.05f, 0.09f, 0.06f, 0.88f));
		canvas.addRect(r, hov	  ? FColor(1.0f, 0.88f, 0.35f, 0.98f) :
						  enabled ? FColor(0.40f, 0.65f, 0.42f, 0.88f) :
									FColor(0.24f, 0.30f, 0.26f, 0.55f));
		font.draw(canvas, float2(r.x() + 14.0f, r.y() + 5.0f),
				  {(IColor)(enabled ? FColor(0.88f, 0.96f, 0.86f, 1.0f) :
									  FColor(0.45f, 0.50f, 0.45f, 0.70f)),
				   ColorId::black},
				  lbl);
	};
	FRect btn_prev(float2(panel.x() + 20.0f, nav_y), float2(panel.x() + 110.0f, nav_y + 26.0f));
	FRect btn_next(float2(panel.ex() - 110.0f, nav_y), float2(panel.ex() - 20.0f, nav_y + 26.0f));
	drawRecruitNav(btn_prev, "< Prev", scroll > 0);
	drawRecruitNav(btn_next, "Next >", scroll + rows_per_page < total);

	string pg_info = stdFormat("Showing %d-%d of %d Recruits", total == 0 ? 0 : scroll + 1,
							   min(total, scroll + rows_per_page), total);
	float2 pg_sz = float2(font.evalExtents(pg_info).size());
	font.draw(canvas, float2(panel.center().x - pg_sz.x * 0.5f, nav_y + 5.0f),
			  {(IColor)FColor(0.75f, 0.88f, 0.76f, 0.94f), ColorId::black}, pg_info);

	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 34.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	}
	string footer = "[1-6/Click] Hire | [PgUp/PgDn] Page | [ESC] Close";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 20.0f, panel.ey() - 34.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

void Controller::drawMerchantModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	const auto &state = SinglePlayerMode::campaignState();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 860.0f, 580.0f);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.56f));
	canvas.addFilledRect(panel, FColor(0.04f, 0.06f, 0.05f, 0.96f));
	canvas.addRect(panel, FColor(0.85f, 0.72f, 0.30f, 0.98f));

	int base_bunker_tier = currentBunkerTier(m_world->mapName());
	int bunker_tier = clamp(base_bunker_tier + state.quartermaster_tier, 1, 5);
	auto stock = BunkerRoster::buildQuartermasterStock(
		base_bunker_tier, state.quartermaster_tier,
		sp ? sp->unlockedQuartermasterItems() : vector<string>{});
	int barter_skill = sp ? sp->activeBarterSkill() : 0;
	string title = stdFormat("%s (Tier %d) — %s  |  Scrip: %d  |  Barter: %d%%",
							 quartermasterNameForTier(bunker_tier), bunker_tier,
							 locale::get("equipMenu_barter", "BARTER"), state.scrip, barter_skill);
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 14.0f),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, title);

	constexpr int rows_per_page = 5;
	float pane_w = (panel.width() - 56.0f) * 0.5f;
	float left_x = panel.x() + 20.0f;
	float right_x = left_x + pane_w + 16.0f;
	float pane_top = panel.y() + 46.0f;
	float list_y = panel.y() + 80.0f;
	float row_h = 30.0f;
	float nav_y = list_y + rows_per_page * (row_h + 4.0f) + 4.0f;
	float top_pane_bot = nav_y + 28.0f;
	float offer_top = nav_y + 34.0f;
	float offer_bot = panel.ey() - 80.0f;
	float action_y = panel.ey() - 72.0f;

	FRect left_pane(float2(left_x, pane_top), float2(left_x + pane_w, top_pane_bot));
	FRect right_pane(float2(right_x, pane_top), float2(right_x + pane_w, top_pane_bot));
	FRect offer_left_pane(float2(left_x, offer_top), float2(left_x + pane_w, offer_bot));
	FRect offer_right_pane(float2(right_x, offer_top), float2(right_x + pane_w, offer_bot));

	canvas.setMaterial({});
	canvas.addFilledRect(left_pane, FColor(0.02f, 0.05f, 0.03f, 0.90f));
	canvas.addRect(left_pane, !m_merchant_sell_mode ? FColor(1.0f, 0.86f, 0.35f, 0.98f) :
													  FColor(0.32f, 0.52f, 0.36f, 0.82f));
	canvas.addFilledRect(right_pane, FColor(0.02f, 0.05f, 0.03f, 0.90f));
	canvas.addRect(right_pane, m_merchant_sell_mode ? FColor(1.0f, 0.86f, 0.35f, 0.98f) :
													  FColor(0.32f, 0.52f, 0.36f, 0.82f));
	canvas.addFilledRect(offer_left_pane, FColor(0.03f, 0.05f, 0.04f, 0.90f));
	canvas.addRect(offer_left_pane, FColor(0.45f, 0.65f, 0.42f, 0.85f));
	canvas.addFilledRect(offer_right_pane, FColor(0.03f, 0.05f, 0.04f, 0.90f));
	canvas.addRect(offer_right_pane, FColor(0.45f, 0.65f, 0.42f, 0.85f));

	const Actor *actor = m_pc ? m_world->refEntity<Actor>(m_pc->entityRef()) : nullptr;
	int inv_size = (actor && !actor->isDead()) ? actor->inventory().size() : 0;
	int buy_scroll = clamp(m_merchant_buy_scroll, 0, max(0, (int)stock.size() - rows_per_page));
	int sell_scroll = clamp(m_merchant_sell_scroll, 0, max(0, inv_size - rows_per_page));

	string left_hdr = stdFormat("QUARTERMASTER STOCK (%d)%s", (int)stock.size(),
								!m_merchant_sell_mode ? " [1-5 BUY / R-CLK OFFER]" : "");
	string right_hdr = stdFormat("SQUAD INVENTORY (%d)%s", inv_size,
								 m_merchant_sell_mode ? " [1-5 SELL / R-CLK OFFER]" : "");
	font.draw(canvas, float2(left_x + 10.0f, pane_top + 7.0f),
			  {(IColor)(!m_merchant_sell_mode ? FColor(1.0f, 0.92f, 0.45f, 1.0f) :
												FColor(0.75f, 0.90f, 0.78f, 0.95f)),
			   ColorId::black},
			  left_hdr);
	font.draw(canvas, float2(right_x + 10.0f, pane_top + 7.0f),
			  {(IColor)(m_merchant_sell_mode ? FColor(1.0f, 0.92f, 0.45f, 1.0f) :
											   FColor(0.75f, 0.90f, 0.78f, 0.95f)),
			   ColorId::black},
			  right_hdr);

	// Pane 1 (Top-Left): Quartermaster Stock
	for(int i = 0; i < rows_per_page; i++) {
		int idx = buy_scroll + i;
		if(idx >= (int)stock.size())
			break;
		const auto &item_def = stock[idx];
		int buy_price = 0;
		ProtoIndex pidx = findProto(item_def.proto_id, item_def.proto_type);
		if(sp && pidx.isValid()) {
			buy_price = sp->itemBuyPrice(Item(pidx));
			if(buy_price > 0 && item_def.proto_type == ProtoId::ammo && item_def.count > 1)
				buy_price *= max(1, item_def.count / 10);
		}
		if(buy_price <= 0)
			buy_price = sp ? sp->barterBuyPrice(defaultStockFallbackCost(item_def.proto_type)) :
							 defaultStockFallbackCost(item_def.proto_type);

		FRect row(float2(left_x + 6.0f, list_y + i * (row_h + 4.0f)),
				  float2(left_x + pane_w - 6.0f, list_y + i * (row_h + 4.0f) + row_h));
		bool hovered = pointInRect(mpos, row);
		bool can_afford = state.scrip >= buy_price;

		canvas.setMaterial({});
		canvas.addFilledRect(row, hovered ? FColor(0.12f, 0.19f, 0.12f, 0.94f) :
											FColor(0.05f, 0.08f, 0.06f, 0.88f));
		canvas.addRect(row, hovered ? FColor(0.95f, 0.84f, 0.38f, 0.96f) :
									  FColor(0.32f, 0.44f, 0.36f, 0.75f));

		string left = stdFormat("[%d] %s", i + 1, item_def.label.c_str());
		string right = stdFormat("%d Sc", buy_price);
		float2 right_sz = float2(font.evalExtents(right).size());
		font.draw(canvas, float2(row.x() + 8.0f, row.y() + 6.0f),
				  {(IColor)FColor(0.92f, 0.95f, 0.90f, 1.0f), ColorId::black}, left);
		font.draw(canvas, float2(row.ex() - right_sz.x - 8.0f, row.y() + 6.0f),
				  {(IColor)(can_afford ? FColor(0.45f, 1.0f, 0.55f, 1.0f) :
										 FColor(0.95f, 0.40f, 0.35f, 1.0f)),
				   ColorId::black},
				  right);
	}

	// Pane 2 (Top-Right): Active PC Inventory
	if(!actor || actor->isDead() || inv_size == 0) {
		font.draw(canvas, float2(right_x + 12.0f, list_y + 10.0f),
				  {(IColor)FColor(0.68f, 0.75f, 0.68f, 0.90f), ColorId::black},
				  "No unequipped items in active pack.");
	} else {
		const auto &inv = actor->inventory();
		for(int i = 0; i < rows_per_page; i++) {
			int idx = sell_scroll + i;
			if(idx >= inv.size())
				break;
			const auto &entry = inv[idx];
			FRect row(float2(right_x + 6.0f, list_y + i * (row_h + 4.0f)),
					  float2(right_x + pane_w - 6.0f, list_y + i * (row_h + 4.0f) + row_h));
			bool hovered = pointInRect(mpos, row);

			canvas.setMaterial({});
			canvas.addFilledRect(row, hovered ? FColor(0.16f, 0.15f, 0.09f, 0.94f) :
												FColor(0.05f, 0.08f, 0.06f, 0.88f));
			canvas.addRect(row, hovered ? FColor(0.95f, 0.84f, 0.38f, 0.96f) :
										  FColor(0.32f, 0.44f, 0.36f, 0.75f));

			string iname = entry.item.name().empty() ? entry.item.id() : entry.item.name();
			if(iname.size() > 22)
				iname = iname.substr(0, 20) + "..";
			string left = entry.count > 1 ?
							  stdFormat("[%d] %s x%d", i + 1, iname.c_str(), entry.count) :
							  stdFormat("[%d] %s", i + 1, iname.c_str());
			int sell_price = sp ? sp->itemSellPrice(entry.item) : 0;
			if(sell_price <= 0)
				sell_price = sp ? sp->barterSellPrice(itemSellPrice(entry.item.type())) :
								  itemSellPrice(entry.item.type());
			if(entry.item.type() == ItemType::ammo && entry.count > 1)
				sell_price *= max(1, entry.count / 10);
			string right = stdFormat("+%d Sc", sell_price);
			float2 right_sz = float2(font.evalExtents(right).size());
			font.draw(canvas, float2(row.x() + 8.0f, row.y() + 6.0f),
					  {(IColor)FColor(0.92f, 0.95f, 0.90f, 1.0f), ColorId::black}, left);
			font.draw(canvas, float2(row.ex() - right_sz.x - 8.0f, row.y() + 6.0f),
					  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, right);
		}
	}

	// Pagination controls on both top panes
	auto drawBtn = [&](const FRect &r, const char *lbl, bool enabled, FColor accent) {
		bool hov = enabled && pointInRect(mpos, r);
		canvas.setMaterial({});
		canvas.addFilledRect(r, hov ? FColor(0.14f, 0.24f, 0.14f, 0.96f) :
									  FColor(0.05f, 0.09f, 0.06f, 0.88f));
		canvas.addRect(r, hov	  ? FColor(1.0f, 0.88f, 0.35f, 0.98f) :
						  enabled ? accent :
									FColor(0.24f, 0.30f, 0.26f, 0.55f));
		float2 tsz = float2(font.evalExtents(lbl).size());
		font.draw(canvas, float2(r.center().x - tsz.x * 0.5f, r.y() + 4.0f),
				  {(IColor)(enabled ? FColor(0.90f, 0.96f, 0.88f, 1.0f) :
									  FColor(0.45f, 0.50f, 0.45f, 0.70f)),
				   ColorId::black},
				  lbl);
	};
	FRect l_prev(float2(left_x + 8.0f, nav_y), float2(left_x + 92.0f, nav_y + 24.0f));
	FRect l_next(float2(left_x + pane_w - 92.0f, nav_y),
				 float2(left_x + pane_w - 8.0f, nav_y + 24.0f));
	FRect r_prev(float2(right_x + 8.0f, nav_y), float2(right_x + 92.0f, nav_y + 24.0f));
	FRect r_next(float2(right_x + pane_w - 92.0f, nav_y),
				 float2(right_x + pane_w - 8.0f, nav_y + 24.0f));
	drawBtn(l_prev, "< Prev", buy_scroll > 0, FColor(0.40f, 0.65f, 0.42f, 0.88f));
	drawBtn(l_next, "Next >", buy_scroll + rows_per_page < (int)stock.size(),
			FColor(0.40f, 0.65f, 0.42f, 0.88f));
	drawBtn(r_prev, "< Prev", sell_scroll > 0, FColor(0.40f, 0.65f, 0.42f, 0.88f));
	drawBtn(r_next, "Next >", sell_scroll + rows_per_page < inv_size,
			FColor(0.40f, 0.65f, 0.42f, 0.88f));

	string l_pg = stdFormat("%d-%d / %d", stock.empty() ? 0 : buy_scroll + 1,
							min((int)stock.size(), buy_scroll + rows_per_page), (int)stock.size());
	string r_pg = stdFormat("%d-%d / %d", inv_size == 0 ? 0 : sell_scroll + 1,
							min(inv_size, sell_scroll + rows_per_page), inv_size);
	float2 l_pg_sz = float2(font.evalExtents(l_pg).size());
	float2 r_pg_sz = float2(font.evalExtents(r_pg).size());
	font.draw(canvas, float2(left_pane.center().x - l_pg_sz.x * 0.5f, nav_y + 4.0f),
			  {(IColor)FColor(0.70f, 0.84f, 0.72f, 0.92f), ColorId::black}, l_pg);
	font.draw(canvas, float2(right_pane.center().x - r_pg_sz.x * 0.5f, nav_y + 4.0f),
			  {(IColor)FColor(0.70f, 0.84f, 0.72f, 0.92f), ColorId::black}, r_pg);

	// Pane 3 (Bottom-Left): Trader Offer Table (up to 8 visible rows)
	string to_hdr = stdFormat("TRADER OFFER (%d) — %d Sc", (int)m_barter.trader_offer.size(),
							  m_barter.traderOfferValue());
	font.draw(canvas, float2(left_x + 10.0f, offer_top + 6.0f),
			  {(IColor)FColor(0.95f, 0.78f, 0.35f, 1.0f), ColorId::black}, to_hdr);
	float offer_list_y = offer_top + 28.0f;
	for(int i = 0; i < min(8, (int)m_barter.trader_offer.size()); i++) {
		const auto &oe = m_barter.trader_offer[i];
		FRect orow(float2(left_x + 6.0f, offer_list_y + i * 22.0f),
				   float2(left_x + pane_w - 6.0f, offer_list_y + i * 22.0f + 20.0f));
		bool hov = pointInRect(mpos, orow);
		canvas.setMaterial({});
		canvas.addFilledRect(orow, hov ? FColor(0.18f, 0.12f, 0.08f, 0.92f) :
										 FColor(0.05f, 0.08f, 0.06f, 0.86f));
		string txt = stdFormat("- %s (%d Sc)", oe.label.c_str(), oe.totalValue());
		font.draw(canvas, float2(orow.x() + 6.0f, orow.y() + 2.0f),
				  {(IColor)FColor(0.90f, 0.94f, 0.88f, 1.0f), ColorId::black}, txt);
	}

	// Pane 4 (Bottom-Right): Player Offer Table (up to 8 visible rows)
	string po_hdr = stdFormat("PLAYER OFFER (%d) — +%d Sc", (int)m_barter.player_offer.size(),
							  m_barter.playerOfferValue());
	font.draw(canvas, float2(right_x + 10.0f, offer_top + 6.0f),
			  {(IColor)FColor(0.48f, 1.0f, 0.56f, 1.0f), ColorId::black}, po_hdr);
	for(int i = 0; i < min(8, (int)m_barter.player_offer.size()); i++) {
		const auto &oe = m_barter.player_offer[i];
		FRect orow(float2(right_x + 6.0f, offer_list_y + i * 22.0f),
				   float2(right_x + pane_w - 6.0f, offer_list_y + i * 22.0f + 20.0f));
		bool hov = pointInRect(mpos, orow);
		canvas.setMaterial({});
		canvas.addFilledRect(orow, hov ? FColor(0.18f, 0.12f, 0.08f, 0.92f) :
										 FColor(0.05f, 0.08f, 0.06f, 0.86f));
		string txt = stdFormat("+ %s (+%d Sc)", oe.label.c_str(), oe.totalValue());
		font.draw(canvas, float2(orow.x() + 6.0f, orow.y() + 2.0f),
				  {(IColor)FColor(0.90f, 0.94f, 0.88f, 1.0f), ColorId::black}, txt);
	}

	// Balanced Trade Summary & Action Buttons
	int net = m_barter.netBalance();
	bool can_confirm = m_barter.canConfirm(state.scrip);
	string bal_str = net >= 0 ? stdFormat("Net Balance: +%d Scrip (You Receive)", net) :
								stdFormat("Net Balance: %d Scrip (You Pay)", net);
	FColor bal_col = net >= 0			 ? FColor(0.45f, 1.0f, 0.55f, 1.0f) :
					 state.scrip >= -net ? FColor(1.0f, 0.86f, 0.35f, 1.0f) :
										   FColor(1.0f, 0.35f, 0.30f, 1.0f);
	font.draw(canvas, float2(panel.x() + 20.0f, action_y + 5.0f),
			  {(IColor)bal_col, ColorId::black}, bal_str);

	FRect btn_offer(float2(panel.ex() - 360.0f, action_y),
					float2(panel.ex() - 256.0f, action_y + 28.0f));
	FRect btn_confirm(float2(panel.ex() - 248.0f, action_y),
					  float2(panel.ex() - 108.0f, action_y + 28.0f));
	FRect btn_clear(float2(panel.ex() - 100.0f, action_y),
					float2(panel.ex() - 20.0f, action_y + 28.0f));
	drawBtn(btn_offer, "[SPACE] Offer", true, FColor(0.55f, 0.78f, 0.45f, 0.92f));
	drawBtn(btn_confirm, "[ENTER] Trade", can_confirm, FColor(0.45f, 1.0f, 0.55f, 0.96f));
	drawBtn(btn_clear, "[C] Clear", m_barter.hasOffers(), FColor(0.90f, 0.55f, 0.35f, 0.92f));

	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 32.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	}
	string footer = "[1-5/L-Clk] Instant | [R-Clk/SPACE] Offer | [ENTER] Confirm | [C] Clear | [ESC]";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 20.0f, panel.ey() - 32.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

void Controller::drawMechanicModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	const auto &state = SinglePlayerMode::campaignState();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 620.0f, 480.0f);
	int bunker_tier = currentBunkerTier(m_world->mapName());

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.52f));
	canvas.addFilledRect(panel, FColor(0.04f, 0.06f, 0.05f, 0.95f));
	canvas.addRect(panel, FColor(0.85f, 0.72f, 0.30f, 0.98f));

	string title = stdFormat("%s (%s) - Motor Pool | Scrip: %d",
							 mechanicNameForTier(bunker_tier), bunkerNameForTier(bunker_tier),
							 state.scrip);
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 14.0f),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, title);

	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + 20.0f, panel.y() + 42.0f),
					  float2(panel.ex() - 20.0f, panel.y() + 42.0f),
					  FColor(0.65f, 0.58f, 0.28f, 0.8f));

	bool has_veh = !state.vehicle.empty() && state.vehicle != "None (On Foot)";
	int max_hp = 250;
	float max_fuel = 100.0f;
	int seats = 4;
	if(has_veh)
		SinglePlayerMode::vehicleStatsForType(state.vehicle, max_hp, max_fuel, seats);
	bool active_matches =
		sp && SinglePlayerMode::canonicalVehicleType(sp->vehicleState().type) ==
				  SinglePlayerMode::canonicalVehicleType(state.vehicle);
	int cur_hp = state.vehicle_hp >= 0 ? state.vehicle_hp :
				 (active_matches && sp->vehicleState().hp > 0 ? sp->vehicleState().hp : max_hp);
	float cur_fuel = state.vehicle_fuel >= 0.0f ? state.vehicle_fuel :
					 (active_matches ? sp->vehicleState().fuel : max_fuel);

	string cur_str = stdFormat("Current Transport: %s", state.vehicle.c_str());
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 50.0f),
			  {(IColor)FColor(0.55f, 0.95f, 0.60f, 1.0f), ColorId::black}, cur_str);
	string stat_str = has_veh ? stdFormat("Hull Integrity: %d / %d HP   |   Fuel: %.0f / %.0f",
										  cur_hp, max_hp, cur_fuel, max_fuel) :
								string("Assign a vehicle below to enable Repair & Refuel.");
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 72.0f),
			  {(IColor)(has_veh ? FColor(0.92f, 0.90f, 0.55f, 1.0f) :
								  FColor(0.65f, 0.72f, 0.66f, 0.90f)),
			   ColorId::black},
			  stat_str);

	float row_y = panel.y() + 102.0f;
	float row_h = 44.0f;
	for(int i = 0; i < s_vehicle_count; i++) {
		const auto &v = s_vehicles[i];
		bool locked = bunker_tier < v.min_tier && !state.unlock_all_missions;
		bool equipped = SinglePlayerMode::canonicalVehicleType(state.vehicle) ==
						SinglePlayerMode::canonicalVehicleType(v.vehicle_name);
		bool owned = v.cost == 0 || state.owned_vehicles.count(v.vehicle_name) > 0 ||
					 (string(v.vehicle_name) == "Armored Personnel Carrier" && state.owns_apc);
		FRect row(float2(panel.x() + 20.0f, row_y + i * (row_h + 7.0f)),
				  float2(panel.ex() - 20.0f, row_y + i * (row_h + 7.0f) + row_h));
		bool hovered = !locked && pointInRect(mpos, row);

		canvas.setMaterial({});
		canvas.addFilledRect(row, locked   ? FColor(0.04f, 0.05f, 0.04f, 0.72f) :
								  equipped ? FColor(0.08f, 0.16f, 0.09f, 0.92f) :
								  hovered  ? FColor(0.12f, 0.16f, 0.12f, 0.92f) :
											 FColor(0.06f, 0.08f, 0.07f, 0.85f));
		canvas.addRect(row, locked	 ? FColor(0.28f, 0.30f, 0.28f, 0.60f) :
							hovered	 ? FColor(0.95f, 0.84f, 0.38f, 0.95f) :
							equipped ? FColor(0.35f, 0.90f, 0.45f, 0.90f) :
									   FColor(0.35f, 0.42f, 0.38f, 0.75f));

		string label;
		if(locked) {
			label = stdFormat("[%d] %s (%s+)", i + 1, v.vehicle_name,
							  bunkerNameForTier(v.min_tier));
		} else if(v.cost > 0 && owned) {
			label = stdFormat("[%d] %s (Owned)", i + 1, v.vehicle_name);
		} else if(v.cost > 0) {
			int v_cost = sp ? sp->barterBuyPrice(v.cost) : v.cost;
			label = stdFormat("[%d] %s (%d Scrip)", i + 1, v.vehicle_name, v_cost);
		} else {
			label = stdFormat("[%d] %s", i + 1, v.label);
		}
		font.draw(canvas, float2(row.x() + 12.0f, row.y() + 13.0f),
				  {(IColor)(locked ? FColor(0.50f, 0.54f, 0.50f, 0.85f) :
									 FColor(0.94f, 0.96f, 0.92f, 1.0f)),
				   ColorId::black},
				  label);

		string tag = locked	  ? "[LOCKED]" :
					 equipped ? "[ASSIGNED]" :
								"[SELECT]";
		float2 tag_sz = float2(font.evalExtents(tag).size());
		font.draw(canvas, float2(row.ex() - tag_sz.x - 12.0f, row.y() + 13.0f),
				  {(IColor)(locked	 ? FColor(0.65f, 0.45f, 0.40f, 0.85f) :
							equipped ? FColor(0.45f, 1.0f, 0.55f, 1.0f) :
									   FColor(1.0f, 0.86f, 0.35f, 1.0f)),
				   ColorId::black},
				  tag);
	}

	// [R] Repair Vehicle, [F] Refuel Vehicle & [T] Vehicle Trunk action buttons
	float btn_y = panel.ey() - 88.0f;
	float third_w = (panel.width() - 60.0f) / 3.0f;
	FRect repair_btn(float2(panel.x() + 20.0f, btn_y),
					 float2(panel.x() + 20.0f + third_w, btn_y + 38.0f));
	FRect refuel_btn(float2(panel.x() + 30.0f + third_w, btn_y),
					 float2(panel.x() + 30.0f + 2.0f * third_w, btn_y + 38.0f));
	FRect trunk_btn(float2(panel.x() + 40.0f + 2.0f * third_w, btn_y),
					float2(panel.ex() - 20.0f, btn_y + 38.0f));

	auto drawActionBtn = [&](const FRect &r, const string &lbl, FColor accent) {
		bool hov = has_veh && pointInRect(mpos, r);
		canvas.setMaterial({});
		canvas.addFilledRect(r, !has_veh ? FColor(0.04f, 0.05f, 0.04f, 0.72f) :
								hov		 ? FColor(0.14f, 0.24f, 0.14f, 0.96f) :
										   FColor(0.07f, 0.12f, 0.08f, 0.92f));
		canvas.addRect(r, !has_veh ? FColor(0.28f, 0.30f, 0.28f, 0.60f) :
						  hov	   ? FColor(1.0f, 0.90f, 0.38f, 0.98f) :
									 accent);
		float2 lsz = float2(font.evalExtents(lbl).size());
		font.draw(canvas, float2(r.center().x - lsz.x * 0.5f, r.y() + 10.0f),
				  {(IColor)(has_veh ? FColor(0.94f, 0.98f, 0.88f, 1.0f) :
									  FColor(0.50f, 0.54f, 0.50f, 0.78f)),
				   ColorId::black},
				  lbl);
	};
	drawActionBtn(repair_btn, stdFormat("[R] Repair (%d/%d)", cur_hp, max_hp),
				  FColor(0.45f, 0.90f, 0.50f, 0.92f));
	drawActionBtn(refuel_btn, stdFormat("[F] Refuel (%.0f/%.0f)", cur_fuel, max_fuel),
				  FColor(0.95f, 0.78f, 0.30f, 0.92f));
	drawActionBtn(trunk_btn, stdFormat("[T] Trunk (%d)", (int)state.vehicle_trunk.size()),
				  FColor(0.45f, 0.80f, 0.95f, 0.92f));

	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 34.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	}
	string footer = "[1-5] Assign | [R] Repair | [F] Refuel | [T] Trunk | [ESC] Close";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 20.0f, panel.ey() - 34.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

void Controller::drawWorldMapModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	const auto &state = SinglePlayerMode::campaignState();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 780.0f, 540.0f);
	FRect map_rect = worldMapAreaRect(panel);
	int page = clamp(m_world_map_page, 0, s_world_map_pages_count - 1);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.58f));
	canvas.addFilledRect(panel, FColor(0.03f, 0.06f, 0.04f, 0.96f));
	canvas.addRect(panel, FColor(0.85f, 0.72f, 0.30f, 0.98f));

	string title = "Midwest Tactical World Map - Brotherhood of Steel";
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 14.0f),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, title);

	float2 header_pos = m_free_roam_pos;
	if(m_travel_active) {
		int from_i = clamp(m_travel_from_idx, 0, s_world_map_nodes_per_page - 1);
		int to_i = clamp(m_travel_to_idx, 0, s_world_map_nodes_per_page - 1);
		float2 p0(s_world_map_pages[page][from_i].nx, s_world_map_pages[page][from_i].ny);
		float2 p1(s_world_map_pages[page][to_i].nx, s_world_map_pages[page][to_i].ny);
		header_pos = lerp(p0, p1, clamp(m_travel_progress, 0.0f, 1.0f));
	}
	const char *terrain_str = game::terrainName(game::sampleTerrain(header_pos));
	string info = stdFormat("Transport: %s  |  Terrain: %s  |  Squad: %d/6  |  Scrip: %d",
							state.vehicle.c_str(), terrain_str, sp ? sp->pcCount() : 1, state.scrip);
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 36.0f),
			  {(IColor)FColor(0.55f, 0.92f, 0.55f, 1.0f), ColorId::black}, info);

	// Page / Region toggle buttons
	static const char *s_page_labels[s_world_map_pages_count] = {
		"[P1: Act I-II]",
		"[P2: Act II-IV]",
		"[P3: Vault 0]",
	};
	for(int p = 0; p < s_world_map_pages_count; p++) {
		FRect btn = worldMapPageButtonRect(panel, p);
		bool active = (p == page);
		bool hovered = !m_travel_active && pointInRect(mpos, btn);
		canvas.setMaterial({});
		canvas.addFilledRect(btn, active  ? FColor(0.14f, 0.24f, 0.13f, 0.96f) :
								  hovered ? FColor(0.10f, 0.16f, 0.10f, 0.92f) :
											FColor(0.05f, 0.08f, 0.06f, 0.85f));
		canvas.addRect(btn, active	? FColor(1.0f, 0.86f, 0.35f, 0.98f) :
							hovered ? FColor(0.55f, 0.92f, 0.55f, 0.90f) :
									  FColor(0.35f, 0.45f, 0.38f, 0.80f));
		font.draw(canvas, float2(btn.x() + 10.0f, btn.y() + 5.0f),
				  {(IColor)(active ? FColor(1.0f, 0.94f, 0.55f, 1.0f) :
									 FColor(0.75f, 0.82f, 0.75f, 0.92f)),
				   ColorId::black},
				  s_page_labels[p]);
	}
	// Free-Roam mode toggle button
	{
		FRect fr_btn = worldMapFreeRoamButtonRect(panel);
		bool hovered = !m_travel_active && pointInRect(mpos, fr_btn);
		canvas.setMaterial({});
		canvas.addFilledRect(fr_btn, m_world_free_roam ? FColor(0.24f, 0.20f, 0.05f, 0.96f) :
									 hovered		   ? FColor(0.10f, 0.16f, 0.10f, 0.92f) :
														 FColor(0.05f, 0.08f, 0.06f, 0.85f));
		canvas.addRect(fr_btn, m_world_free_roam ? FColor(1.0f, 0.88f, 0.25f, 0.98f) :
							   hovered			 ? FColor(0.55f, 0.92f, 0.55f, 0.90f) :
												   FColor(0.35f, 0.45f, 0.38f, 0.80f));
		string fr_label = m_world_free_roam ? "[F] Free-Roam: ON" : "[F] Free-Roam";
		font.draw(canvas, float2(fr_btn.x() + 10.0f, fr_btn.y() + 5.0f),
				  {(IColor)(m_world_free_roam ? FColor(1.0f, 0.94f, 0.40f, 1.0f) :
												FColor(0.75f, 0.82f, 0.75f, 0.92f)),
				   ColorId::black},
				  fr_label);
	}
	// Camp / Rest button
	{
		FRect rest_btn = worldMapRestButtonRect(panel);
		bool hovered = !m_travel_active && pointInRect(mpos, rest_btn);
		canvas.setMaterial({});
		canvas.addFilledRect(rest_btn, hovered ? FColor(0.14f, 0.26f, 0.14f, 0.95f) :
												 FColor(0.06f, 0.12f, 0.07f, 0.90f));
		canvas.addRect(rest_btn, hovered ? FColor(0.55f, 1.0f, 0.60f, 0.98f) :
										   FColor(0.38f, 0.72f, 0.42f, 0.88f));
		font.draw(canvas, float2(rest_btn.x() + 10.0f, rest_btn.y() + 5.0f),
				  {(IColor)(hovered ? FColor(0.75f, 1.0f, 0.72f, 1.0f) :
									  FColor(0.60f, 0.92f, 0.62f, 0.96f)),
				   ColorId::black},
				  "[R] Camp / Rest");
	}

	// Dark green Pip-Boy grid background + retail WorldMap artwork + decoded bos.cam terrain
	canvas.setMaterial({});
	canvas.addFilledRect(map_rect, FColor(0.02f, 0.09f, 0.04f, 0.95f));
	if(m_world_map_tex) {
		canvas.setMaterial(m_world_map_tex);
		canvas.addFilledRect(map_rect, FColor(0.85f, 0.92f, 0.85f, 0.95f));
		canvas.setMaterial({});
	}
	if(m_world_terrain_tex) {
		FRect terrain_rect(
			float2(map_rect.x() + map_rect.width() * 0.04f,
				   map_rect.y() + map_rect.height() * 0.06f),
			float2(map_rect.x() + map_rect.width() * 0.77f,
				   map_rect.y() + map_rect.height() * 0.94f));
		canvas.setMaterial(m_world_terrain_tex);
		canvas.addFilledRect(terrain_rect, FColor(0.92f, 0.98f, 0.92f, 0.96f));
		canvas.setMaterial({});
		canvas.addRect(terrain_rect, FColor(0.24f, 0.62f, 0.30f, 0.75f));
	}
	canvas.addRect(map_rect, FColor(0.28f, 0.75f, 0.35f, 0.85f));

	FRect grid_rect =
		m_world_terrain_tex ?
			FRect(float2(map_rect.x() + map_rect.width() * 0.04f,
						 map_rect.y() + map_rect.height() * 0.06f),
				  float2(map_rect.x() + map_rect.width() * 0.77f,
						 map_rect.y() + map_rect.height() * 0.94f)) :
			map_rect;

	FColor grid_col(0.10f, 0.32f, 0.14f, 0.45f);
	for(int gx = 1; gx < 10; gx++) {
		float x = grid_rect.x() + grid_rect.width() * (float(gx) / 10.0f);
		canvas.addSegment(float2(x, grid_rect.y()), float2(x, grid_rect.ey()), grid_col);
	}
	for(int gy = 1; gy < 6; gy++) {
		float y = grid_rect.y() + grid_rect.height() * (float(gy) / 6.0f);
		canvas.addSegment(float2(grid_rect.x(), y), float2(grid_rect.ex(), y), grid_col);
	}

	// Free-Roam continuous WorldFogOfWar smooth shading overlay (clipped inside CRT grid_rect)
	if(m_world_free_roam) {
		canvas.setMaterial({{}, ColorId::white, SimpleBlendingMode::normal});
		if(sp) {
			const auto &wfow = const_cast<SinglePlayerMode *>(sp)->worldFogOfWar();
			constexpr int cols_per_page = game::WorldFogOfWar::kCols / s_world_map_pages_count;
			constexpr int rows = game::WorldFogOfWar::kRows;
			float cell_w = grid_rect.width() / float(cols_per_page);
			float cell_h = grid_rect.height() / float(rows);
			for(int gy = 0; gy < rows; gy++) {
				for(int gx = 0; gx < cols_per_page; gx++) {
					float nx = (float(gx) + 0.5f) / float(cols_per_page);
					float ny = (float(gy) + 0.5f) / float(rows);
					float2 sample_pt((float(page) + nx) / float(s_world_map_pages_count), ny);
					float vis = clamp(wfow.sampleVisibility(sample_pt), 0.0f, 1.0f);
					float fog_alpha = (1.0f - vis) * 0.62f;
					if(fog_alpha > 0.02f) {
						FRect cell(float2(grid_rect.x() + gx * cell_w, grid_rect.y() + gy * cell_h),
								   float2(grid_rect.x() + (gx + 1) * cell_w,
										  grid_rect.y() + (gy + 1) * cell_h));
						canvas.addFilledRect(cell, FColor(0.01f, 0.03f, 0.02f, fog_alpha));
					}
				}
			}
		} else {
			float cell_w = grid_rect.width() / 10.0f;
			float cell_h = grid_rect.height() / 6.0f;
			for(int gx = 0; gx < 10; gx++) {
				for(int gy = 0; gy < 6; gy++) {
					if(!m_world_fog_revealed[page][gx][gy]) {
						FRect cell(float2(grid_rect.x() + gx * cell_w, grid_rect.y() + gy * cell_h),
								   float2(grid_rect.x() + (gx + 1) * cell_w,
										  grid_rect.y() + (gy + 1) * cell_h));
						canvas.addFilledRect(cell, FColor(0.01f, 0.03f, 0.02f, 0.60f));
					}
				}
			}
		}
		canvas.setMaterial({});
	}

	// Route lines connecting locations on current page
	float prev_w = canvas.segmentWidth();
	canvas.setSegmentWidth(1.5f);
	for(const auto &edge : s_world_map_routes[page]) {
		float2 p0 = worldMapNodePos(map_rect, page, edge[0]);
		float2 p1 = worldMapNodePos(map_rect, page, edge[1]);
		canvas.addSegment(p0, p1, FColor(0.22f, 0.62f, 0.28f, 0.65f));
	}

	// Active overland travel route + moving green squad dot
	if(m_travel_active) {
		float2 p_from = worldMapNodePos(map_rect, page, m_travel_from_idx);
		float2 p_to = worldMapNodePos(map_rect, page, m_travel_to_idx);
		float t = clamp(m_travel_progress, 0.0f, 1.0f);
		float2 cur_pos = p_from + (p_to - p_from) * t;
		canvas.setSegmentWidth(2.5f);
		canvas.addSegment(p_from, cur_pos, FColor(0.45f, 1.0f, 0.50f, 0.95f));
		canvas.addFilledRect(FRect(cur_pos - float2(5.0f, 5.0f), cur_pos + float2(5.0f, 5.0f)),
							 FColor(0.45f, 1.0f, 0.50f, 1.0f));
		canvas.addEllipse(cur_pos, float2(10.0f, 10.0f), FColor(0.55f, 1.0f, 0.60f, 0.95f), 20);
	}
	// Free-Roam yellow squad marker + target path
	if(m_world_free_roam && !m_travel_active) {
		float2 cur_px(map_rect.x() + m_free_roam_pos.x * map_rect.width(),
					  map_rect.y() + m_free_roam_pos.y * map_rect.height());
		float2 tgt_px(map_rect.x() + m_free_roam_target.x * map_rect.width(),
					  map_rect.y() + m_free_roam_target.y * map_rect.height());
		if(distance(tgt_px, cur_px) > 4.0f) {
			canvas.setSegmentWidth(2.0f);
			canvas.addSegment(cur_px, tgt_px, FColor(1.0f, 0.88f, 0.25f, 0.75f));
			canvas.addEllipse(tgt_px, float2(6.0f, 6.0f), FColor(1.0f, 0.90f, 0.30f, 0.90f), 16);
		}
		canvas.addFilledRect(FRect(cur_px - float2(5.5f, 5.5f), cur_px + float2(5.5f, 5.5f)),
							 FColor(1.0f, 0.92f, 0.20f, 1.0f));
		canvas.addEllipse(cur_px, float2(11.0f, 11.0f), FColor(1.0f, 0.85f, 0.20f, 0.95f), 20);
	}
	canvas.setSegmentWidth(prev_w);

	// Location nodes
	Str cur_map = m_world->mapName();
	for(int i = 0; i < s_world_map_nodes_per_page; i++) {
		const auto &node = s_world_map_pages[page][i];
		float2 npos = worldMapNodePos(map_rect, page, i);
		bool is_current = mapNamesMatch(cur_map, node.map_file);
		bool is_target = m_travel_active && m_travel_to_idx == i;
		bool is_near = m_world_free_roam && m_free_roam_near_node == i;
		bool is_done = isMissionCompleted(state.completed_missions, node.map_file);
		bool is_unlocked = isWorldNodeUnlocked(state, page, i, cur_map);
		FRect hit_box(npos - float2(24.0f, 24.0f), npos + float2(24.0f, 24.0f));
		FRect label_box(npos + float2(-64.0f, 12.0f), npos + float2(64.0f, 44.0f));
		bool hovered = !m_travel_active && is_unlocked &&
					   (pointInRect(mpos, hit_box) || pointInRect(mpos, label_box));

		FColor node_col = !is_unlocked ? FColor(0.68f, 0.72f, 0.68f, 0.88f) :
						  is_near	   ? FColor(1.0f, 0.95f, 0.30f, 1.0f) :
						  is_current   ? FColor(1.0f, 0.88f, 0.30f, 1.0f) :
						  is_target	   ? FColor(0.45f, 1.0f, 0.55f, 1.0f) :
						  is_done	   ? FColor(0.35f, 1.0f, 0.65f, 1.0f) :
						  hovered	   ? FColor(0.75f, 1.0f, 0.70f, 1.0f) :
										 FColor(0.32f, 0.85f, 0.40f, 0.95f);

		canvas.setMaterial({});
		canvas.addFilledRect(FRect(npos - float2(6.0f, 6.0f), npos + float2(6.0f, 6.0f)), node_col);
		if(is_unlocked && (is_current || hovered || is_target || is_done || is_near))
			canvas.addEllipse(npos, float2(is_near ? 17.0f : 13.0f, is_near ? 17.0f : 13.0f),
							  node_col, 20);

		string label = !is_unlocked ? stdFormat("[%d] %s [LOCKED]", i + 1, node.name) :
					   is_done		? stdFormat("[%d] %s [DONE]", i + 1, node.name) :
									  stdFormat("[%d] %s", i + 1, node.name);
		float2 label_sz = float2(font.evalExtents(label).size());
		float crt_left = map_rect.x() + map_rect.width() * 0.045f;
		float crt_right = map_rect.x() + map_rect.width() * 0.765f;
		float lx = clamp(npos.x - label_sz.x * 0.5f, crt_left,
						 max(crt_left, crt_right - label_sz.x));
		float ly = npos.y + 12.0f;
		string sub = is_current ? stdFormat("%s (HERE)", node.subtitle) : string(node.subtitle);
		float2 sub_sz = float2(font.evalExtents(sub).size());
		float sx = clamp(npos.x - sub_sz.x * 0.5f, crt_left,
						 max(crt_left, crt_right - sub_sz.x));
		float pill_x0 = min(lx, sx) - 4.0f;
		float pill_x1 = max(lx + label_sz.x, sx + sub_sz.x) + 4.0f;
		canvas.addFilledRect(FRect(float2(pill_x0, ly - 1.0f), float2(pill_x1, ly + 33.0f)),
							 FColor(0.02f, 0.05f, 0.03f, 0.72f));
		font.draw(canvas, float2(lx, ly), {(IColor)node_col, ColorId::black}, label);
		font.draw(canvas, float2(sx, ly + 16.0f),
				  {(IColor)(is_unlocked ? FColor(0.65f, 0.88f, 0.68f, 0.95f) :
										  FColor(0.58f, 0.64f, 0.58f, 0.82f)),
				   ColorId::black},
				  sub);
	}

	string status_line = m_modal_status;
	if(m_world_free_roam && m_free_roam_near_node >= 0 && !m_travel_active) {
		status_line = stdFormat("Near %s - [ENTER] or Click to Enter",
								s_world_map_pages[page][m_free_roam_near_node].name);
	}
	if(!status_line.empty()) {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 36.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, status_line);
	}
	string footer = m_world_free_roam ?
						"[Click] Drive | [ENTER] Enter | [R] Rest | [F] Mode | [TAB] Region" :
						"[1-9/Click] Travel | [R] Rest | [F] Free-Roam | [TAB] Region | [ESC] Close";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 20.0f, panel.ey() - 36.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

void Controller::drawTacticalStatusStrip(Canvas2D &canvas) const {
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	const auto *rpg = asPtr(sp->activeSoldierRPG());
	if(!rpg)
		return;

	CombatMode mode = sp->combatMode();
	const char *mode_str = combatModeShortName(mode);

	int cur_aim = sp->aimZone(m_world->refEntity<Actor>(m_actor_ref));
	string line = stdFormat("Mode: %s | AP: %d/%d | Aim: %s | Lv.%d (%d XP)", mode_str,
							int(rpg->ap), int(rpg->max_ap), aimZoneName(cur_aim), rpg->level,
							rpg->xp);
	if(rpg->sneaking)
		line += " | [SNEAK]";
	if(rpg->overwatch)
		line += " | [OW]";
	if(rpg->in_vehicle)
		line += " | [VEH]";
	if(int(rpg->radiation) > 0)
		line += stdFormat(" | [RAD:%d]", int(rpg->radiation));
	if(rpg->crippled_arm)
		line += " | [CRIP-ARM]";
	if(rpg->crippled_leg)
		line += " | [CRIP-LEG]";
	if(rpg->skill_points > 0)
		line += stdFormat(" | [+%d SP!]", rpg->skill_points);
	if(rpg->pending_perk_points > 0)
		line += stdFormat(" | [+%d PERK!]", rpg->pending_perk_points);
	if(mode == CombatMode::turn_based || mode == CombatMode::itb)
		line += " | [ENTER] End Turn";
	line += " | [L] Char Sheet";

	auto &font = res::getFont("liberation_16");
	float2 text_sz = float2(font.evalExtents(line).size());
	float pad_x = 10.0f, pad_y = 4.0f;
	bool has_squad_bar = sp->pcCount() > 1;
	float x = 12.0f;
	float y = isBunkerMap() ? (has_squad_bar ? 80.0f : 46.0f) : (has_squad_bar ? 46.0f : 12.0f);
	FRect box(float2(x, y), float2(x + text_sz.x + pad_x * 2.0f, y + text_sz.y + pad_y * 2.0f));

	FColor border = int(rpg->radiation) > 0		? FColor(0.95f, 0.35f, 0.25f, 0.92f) :
					rpg->pending_perk_points > 0 ? FColor(1.0f, 0.86f, 0.32f, 0.98f) :
					rpg->skill_points > 0		? FColor(1.0f, 0.86f, 0.32f, 0.95f) :
					(mode == CombatMode::turn_based || mode == CombatMode::itb) ?
												  FColor(0.45f, 0.85f, 1.0f, 0.90f) :
												  FColor(0.38f, 0.72f, 0.45f, 0.85f);
	canvas.setMaterial({});
	canvas.addFilledRect(box, FColor(0.03f, 0.06f, 0.04f, 0.84f));
	canvas.addRect(box, border);
	font.draw(canvas, float2(x + pad_x, y + pad_y),
			  {(IColor)FColor(0.88f, 0.95f, 0.86f, 1.0f), ColorId::black}, line);

	// Compact tactical badges row: Formation [H], AI Stance [T], Carry Weight (CW)
	const Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	float cw = actor ? sp->carryWeight(actor) : 0.0f;
	float max_cw = sp->maxCarryWeight(*rpg);
	bool encumbered = actor && sp->isEncumbered(actor);

	string form_key = formatToolbarKeyName(m_config.keyForAction("formation", 'h'));
	string stance_key = formatToolbarKeyName(m_config.keyForAction("stance", 't'));
	string swap_key = formatToolbarKeyName(m_config.keyForAction("swap_weapon", InputKey::f5));

	string form_txt = stdFormat("[%s] %s", form_key.c_str(),
								SinglePlayerMode::formationName(sp->squadFormation()));
	string stance_txt =
		stdFormat("[%s] %s", stance_key.c_str(), SinglePlayerMode::stanceName(sp->squadStance()));
	string cw_txt = encumbered ? stdFormat("CW %.0f/%.0f [ENC]", cw, max_cw) :
								 stdFormat("CW %.0f/%.0f", cw, max_cw);
	string swap_txt = stdFormat("[%s] Swap", swap_key.c_str());

	struct BadgeSpec {
		string label;
		FColor bg, border, text;
	};
	BadgeSpec badges[4] = {
		{form_txt, FColor(0.03f, 0.06f, 0.04f, 0.84f), FColor(0.45f, 0.82f, 0.50f, 0.88f),
		 FColor(0.86f, 0.96f, 0.84f, 1.0f)},
		{stance_txt, FColor(0.03f, 0.06f, 0.06f, 0.84f), FColor(0.40f, 0.78f, 0.92f, 0.88f),
		 FColor(0.82f, 0.95f, 1.0f, 1.0f)},
		{cw_txt,
		 encumbered ? FColor(0.22f, 0.04f, 0.04f, 0.90f) : FColor(0.03f, 0.06f, 0.04f, 0.84f),
		 encumbered ? FColor(1.0f, 0.28f, 0.22f, 0.98f) : FColor(0.42f, 0.72f, 0.45f, 0.85f),
		 encumbered ? FColor(1.0f, 0.45f, 0.40f, 1.0f) : FColor(0.86f, 0.95f, 0.85f, 1.0f)},
		{swap_txt, FColor(0.05f, 0.06f, 0.03f, 0.84f), FColor(0.88f, 0.76f, 0.32f, 0.88f),
		 FColor(1.0f, 0.92f, 0.58f, 1.0f)},
	};

	float bx = x;
	float by = box.ey() + 4.0f;
	float bpad_x = 8.0f, bpad_y = 3.0f;
	for(const auto &b : badges) {
		float2 bsz = float2(font.evalExtents(b.label).size());
		FRect brect(float2(bx, by), float2(bx + bsz.x + bpad_x * 2.0f, by + bsz.y + bpad_y * 2.0f));
		canvas.setMaterial({});
		canvas.addFilledRect(brect, b.bg);
		canvas.addRect(brect, b.border);
		font.draw(canvas, float2(bx + bpad_x, by + bpad_y), {(IColor)b.text, ColorId::black},
				  b.label);
		bx = brect.ex() + 6.0f;
	}
}

void Controller::drawCharSheetModal(Canvas2D &canvas) const {
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	const auto *rpg = asPtr(sp->activeSoldierRPG());
	if(!rpg)
		return;

	const auto &state = SinglePlayerMode::campaignState();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 760.0f, 580.0f);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.58f));
	canvas.addFilledRect(panel, FColor(0.03f, 0.06f, 0.04f, 0.96f));
	canvas.addRect(panel, FColor(0.85f, 0.72f, 0.30f, 0.98f));

	string name = m_pc ? m_pc->character().name() : string("Rex");
	string rank_str = sp->brotherhoodRank();
	if(rank_str.empty())
		rank_str = formatRank(state.rank);
	int cal_day = tryCampaignDay(sp);
	int cal_hour = tryCampaignHour(sp);
	string title = stdFormat("Character Sheet - %s (Lv.%d) | Rank: %s | Day %d %02d:00",
							 name.c_str(), rpg->level, rank_str.c_str(), cal_day, cal_hour);
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 12.0f),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, title);

	const Actor *pc_actor = m_pc ? m_world->refEntity<Actor>(m_pc->entityRef()) : nullptr;
	int ac = pc_actor ? pc_actor->armorClass() : 0;
	int seq = rpg->sequence();
	float cw = pc_actor ? sp->carryWeight(pc_actor) : 0.0f;
	float max_cw = sp->maxCarryWeight(*rpg);

	string stats_line = stdFormat(
		"AC: %d | Seq: %d | AP: %d/%d | CW: %.0f/%.0f | Rad: %d | Poison: %d | Karma: %d | SP: %d",
		ac, seq, int(rpg->ap), int(rpg->max_ap), cw, max_cw, int(rpg->radiation), int(rpg->poison),
		state.karma, rpg->skill_points);
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 36.0f),
			  {(IColor)(rpg->skill_points > 0 ? FColor(0.45f, 1.0f, 0.55f, 1.0f) :
												FColor(0.75f, 0.88f, 0.75f, 1.0f)),
			   ColorId::black},
			  stats_line);

	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + 20.0f, panel.y() + 64.0f),
					  float2(panel.ex() - 20.0f, panel.y() + 64.0f),
					  FColor(0.65f, 0.58f, 0.28f, 0.8f));

	// Left column: S.P.E.C.I.A.L. + Status + Perks
	float left_x = panel.x() + 20.0f;
	float left_w = 250.0f;
	FRect special_box(float2(left_x, panel.y() + 76.0f), float2(left_x + left_w, panel.y() + 276.0f));
	canvas.setMaterial({});
	canvas.addFilledRect(special_box, FColor(0.05f, 0.09f, 0.06f, 0.90f));
	canvas.addRect(special_box, FColor(0.35f, 0.65f, 0.40f, 0.85f));
	font.draw(canvas, float2(special_box.x() + 12.0f, special_box.y() + 8.0f),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, "S.P.E.C.I.A.L.");

	const pair<const char *, int> specials[7] = {
		{"Strength", rpg->str},		{"Perception", rpg->per}, {"Endurance", rpg->end},
		{"Charisma", rpg->cha},		{"Intelligence", rpg->intel}, {"Agility", rpg->agi},
		{"Luck", rpg->lck},
	};
	for(int i = 0; i < 7; i++) {
		float sy = special_box.y() + 34.0f + float(i) * 23.0f;
		font.draw(canvas, float2(special_box.x() + 14.0f, sy),
				  {(IColor)FColor(0.88f, 0.92f, 0.86f, 1.0f), ColorId::black}, specials[i].first);
		string val = stdFormat("%d", specials[i].second);
		float2 vsz = float2(font.evalExtents(val).size());
		font.draw(canvas, float2(special_box.ex() - vsz.x - 14.0f, sy),
				  {(IColor)FColor(0.45f, 1.0f, 0.55f, 1.0f), ColorId::black}, val);
	}

	// Status + Perks box (or interactive Perk Picker when pending_perk_points > 0)
	FRect perks_box(float2(left_x, panel.y() + 286.0f), float2(left_x + left_w, panel.ey() - 48.0f));
	bool picking_perk = rpg->pending_perk_points > 0;
	canvas.setMaterial({});
	canvas.addFilledRect(perks_box, picking_perk ? FColor(0.08f, 0.11f, 0.05f, 0.94f) :
												   FColor(0.05f, 0.09f, 0.06f, 0.90f));
	canvas.addRect(perks_box, picking_perk ? FColor(1.0f, 0.86f, 0.30f, 0.98f) :
											 FColor(0.35f, 0.65f, 0.40f, 0.85f));

	if(picking_perk) {
		auto &small_font = res::getFont("liberation_16");
		auto sorted_perks = sortedPerksForPicker(sp, rpg);
		constexpr int perks_per_page = 8;
		int total_perks = (int)sorted_perks.size();
		int pscroll = clamp(m_perk_scroll, 0, max(0, total_perks - perks_per_page));
		int pcount = min(perks_per_page, max(0, total_perks - pscroll));
		small_font.draw(canvas, float2(perks_box.x() + 8.0f, perks_box.y() + 5.0f),
						{(IColor)FColor(1.0f, 0.90f, 0.32f, 1.0f), ColorId::black},
						stdFormat("[%s: 1-8 / PgUp-Dn]",
								  locale::get("char_pickPerk", "PICK A PERK")));
		for(int i = 0; i < pcount; i++) {
			const string &pname = sorted_perks[pscroll + i];
			FRect prow = charSheetPerkRowRect(panel, i);
			int cur_rank = (int)std::count(rpg->perks.begin(), rpg->perks.end(), pname);
			const PerkDef *pdef = PerkDatabase::instance().findPerk(pname);
			int max_ranks = pdef ? max(1, pdef->max_ranks) : 1;
			bool maxed = cur_rank >= max_ranks;
			bool can_choose = !maxed && tryCanChoosePerk(sp, pname);
			bool hov = pointInRect(mpos, prow);
			canvas.setMaterial({});
			canvas.addFilledRect(prow, maxed	   ? FColor(0.06f, 0.14f, 0.07f, 0.85f) :
									   !can_choose ? FColor(0.07f, 0.05f, 0.05f, 0.80f) :
									   hov		   ? FColor(0.18f, 0.24f, 0.10f, 0.96f) :
													 FColor(0.05f, 0.08f, 0.06f, 0.88f));
			canvas.addRect(prow, maxed		 ? FColor(0.35f, 0.72f, 0.40f, 0.75f) :
								 !can_choose ? FColor(0.45f, 0.28f, 0.28f, 0.65f) :
								 hov		 ? FColor(1.0f, 0.88f, 0.35f, 0.98f) :
											   FColor(0.45f, 0.55f, 0.35f, 0.80f));
			string plbl = maxed ? stdFormat("[%d] %s (Owned)", i + 1, pname.c_str()) :
						  (cur_rank > 0 && cur_rank < max_ranks) ?
							  (can_choose ? stdFormat("[%d] %s (Rank %d/%d)", i + 1, pname.c_str(),
													  cur_rank, max_ranks) :
											stdFormat("[%d] %s (Rank %d/%d Req)", i + 1,
													  pname.c_str(), cur_rank, max_ranks)) :
						  !can_choose ? stdFormat("[%d] %s (Req)", i + 1, pname.c_str()) :
										stdFormat("[%d] %s", i + 1, pname.c_str());
			small_font.draw(canvas, float2(prow.x() + 6.0f, prow.y() + 2.0f),
							{(IColor)(maxed		  ? FColor(0.55f, 0.78f, 0.58f, 0.9f) :
									  !can_choose ? FColor(0.55f, 0.46f, 0.46f, 0.85f) :
									  hov		  ? FColor(1.0f, 0.96f, 0.65f, 1.0f) :
													FColor(0.92f, 0.95f, 0.88f, 1.0f)),
							 ColorId::black},
							plbl);
		}
		auto drawPerkNav = [&](const FRect &r, const char *lbl, bool enabled) {
			bool hov = enabled && pointInRect(mpos, r);
			canvas.setMaterial({});
			canvas.addFilledRect(r, hov ? FColor(0.14f, 0.24f, 0.14f, 0.96f) :
										  FColor(0.05f, 0.09f, 0.06f, 0.88f));
			canvas.addRect(r, hov	  ? FColor(1.0f, 0.88f, 0.35f, 0.98f) :
							  enabled ? FColor(0.40f, 0.65f, 0.42f, 0.88f) :
										FColor(0.24f, 0.30f, 0.26f, 0.55f));
			float2 tsz = float2(small_font.evalExtents(lbl).size());
			small_font.draw(canvas, float2(r.center().x - tsz.x * 0.5f, r.y() + 3.0f),
							{(IColor)(enabled ? FColor(0.88f, 0.96f, 0.86f, 1.0f) :
												FColor(0.45f, 0.50f, 0.45f, 0.70f)),
							 ColorId::black},
							lbl);
		};
		drawPerkNav(charSheetPerkPrevRect(panel), "< Prev", pscroll > 0);
		drawPerkNav(charSheetPerkNextRect(panel), "Next >", pscroll + perks_per_page < total_perks);
		int cur_pg = (pscroll / perks_per_page) + 1;
		int tot_pg = max(1, (total_perks + perks_per_page - 1) / perks_per_page);
		string pg_lbl = stdFormat("%d/%d", cur_pg, tot_pg);
		float2 pg_sz = float2(small_font.evalExtents(pg_lbl).size());
		small_font.draw(canvas, float2(perks_box.center().x - pg_sz.x * 0.5f, panel.y() + 503.0f),
						{(IColor)FColor(0.75f, 0.88f, 0.76f, 0.95f), ColorId::black}, pg_lbl);
	} else {
		font.draw(canvas, float2(perks_box.x() + 12.0f, perks_box.y() + 8.0f),
				  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, "Perks & Conditions");

		float py = perks_box.y() + 34.0f;
		if(rpg->crippled_arm) {
			font.draw(canvas, float2(perks_box.x() + 12.0f, py),
					  {(IColor)FColor(1.0f, 0.42f, 0.35f, 1.0f), ColorId::black}, "- Crippled Arm");
			py += 20.0f;
		}
		if(rpg->crippled_leg) {
			font.draw(canvas, float2(perks_box.x() + 12.0f, py),
					  {(IColor)FColor(1.0f, 0.42f, 0.35f, 1.0f), ColorId::black}, "- Crippled Leg");
			py += 20.0f;
		}
		for(const auto &tr : rpg->traits) {
			if(py > perks_box.ey() - 22.0f)
				break;
			font.draw(canvas, float2(perks_box.x() + 12.0f, py),
					  {(IColor)FColor(0.45f, 0.88f, 1.0f, 1.0f), ColorId::black}, "Trait: " + tr);
			py += 20.0f;
		}
		if(rpg->perks.empty()) {
			if(py <= perks_box.ey() - 22.0f) {
				font.draw(canvas, float2(perks_box.x() + 12.0f, py),
						  {(IColor)FColor(0.62f, 0.72f, 0.64f, 0.95f), ColorId::black},
						  "No perks earned yet");
			}
		} else {
			for(const auto &perk : rpg->perks) {
				if(py > perks_box.ey() - 22.0f)
					break;
				font.draw(canvas, float2(perks_box.x() + 12.0f, py),
						  {(IColor)FColor(0.55f, 0.95f, 0.62f, 1.0f), ColorId::black}, "* " + perk);
				py += 20.0f;
			}
		}
	}

	// Right column: 15 Skills
	float right_x = panel.x() + 286.0f;
	float right_ex = panel.ex() - 20.0f;
	string skills_hdr = rpg->skill_points > 0 ?
							stdFormat("Skills (%d SP - Click or [1-9] for +5)", rpg->skill_points) :
							"Skills";
	font.draw(canvas, float2(right_x, panel.y() + 74.0f),
			  {(IColor)(rpg->skill_points > 0 ? FColor(1.0f, 0.88f, 0.35f, 1.0f) :
												FColor(0.85f, 0.90f, 0.82f, 1.0f)),
			   ColorId::black},
			  skills_hdr);

	float row_y = panel.y() + 100.0f;
	float row_h = 25.0f;
	int count = min(15, (int)rpg->skill_count);
	for(int i = 0; i < count; i++) {
		FRect row(float2(right_x, row_y + i * (row_h + 2.0f)),
				  float2(right_ex, row_y + i * (row_h + 2.0f) + row_h));
		bool hovered = pointInRect(mpos, row);
		bool can_spend = rpg->skill_points > 0;

		canvas.setMaterial({});
		canvas.addFilledRect(row, hovered && can_spend ? FColor(0.14f, 0.24f, 0.14f, 0.95f) :
								  hovered			   ? FColor(0.09f, 0.12f, 0.10f, 0.90f) :
														 FColor(0.05f, 0.08f, 0.06f, 0.85f));
		canvas.addRect(row, hovered && can_spend ? FColor(1.0f, 0.86f, 0.35f, 0.98f) :
												   FColor(0.28f, 0.42f, 0.32f, 0.78f));

		string sname = string(rpg->skillName(i));
		string left = i < 9 ? stdFormat("[%d] %s", i + 1, sname.c_str()) :
							  stdFormat("    %s", sname.c_str());
		font.draw(canvas, float2(row.x() + 10.0f, row.y() + 4.0f),
				  {(IColor)FColor(0.92f, 0.95f, 0.90f, 1.0f), ColorId::black}, left);

		string right = can_spend ? stdFormat("%d%%  [+5]", rpg->skills[i]) :
								   stdFormat("%d%%", rpg->skills[i]);
		float2 rsz = float2(font.evalExtents(right).size());
		font.draw(canvas, float2(row.ex() - rsz.x - 10.0f, row.y() + 4.0f),
				  {(IColor)(can_spend ? FColor(0.45f, 1.0f, 0.55f, 1.0f) :
										FColor(0.80f, 0.90f, 0.80f, 1.0f)),
				   ColorId::black},
				  right);
	}

	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 34.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	}
	string footer =
		picking_perk ?
			(sp->pcCount() > 1 ? "[1-8/Click] Pick Perk | [TAB] Next Soldier | [L/ESC] Close" :
								 "[1-8/Click] Pick Perk | [Click Skill] Spend SP | [L/ESC] Close") :
			(sp->pcCount() > 1 ? "[1-9/Click] Spend SP | [TAB] Next Soldier | [L/ESC] Close" :
								 "[1-9/Click] Spend SP | [L/ESC] Close");
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 20.0f, panel.ey() - 34.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

void Controller::drawCharCreateModal(Canvas2D &canvas) const {
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 760.0f, 560.0f);

	int sum = 0;
	for(int v : m_cc_special)
		sum += v;
	int remaining = 40 - sum;

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.62f));
	canvas.addFilledRect(panel, FColor(0.03f, 0.06f, 0.04f, 0.97f));
	canvas.addRect(panel, FColor(0.88f, 0.74f, 0.30f, 0.98f));

	string title = "Character Creation - Squad Leader";
	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 16.0f),
			  {(IColor)FColor(1.0f, 0.88f, 0.35f, 1.0f), ColorId::black}, title);

	// Editable Leader Name box (click or press [N] / Backspace)
	{
		FRect name_box = charCreateNameBoxRect(panel);
		bool nhov = pointInRect(mpos, name_box);
		canvas.setMaterial({});
		canvas.addFilledRect(name_box, m_cc_editing_name ? FColor(0.12f, 0.24f, 0.12f, 0.96f) :
									   nhov				 ? FColor(0.09f, 0.16f, 0.10f, 0.94f) :
														   FColor(0.05f, 0.10f, 0.06f, 0.90f));
		canvas.addRect(name_box, m_cc_editing_name ? FColor(0.45f, 1.0f, 0.52f, 1.0f) :
								 nhov			   ? FColor(1.0f, 0.88f, 0.35f, 0.96f) :
													 FColor(0.38f, 0.60f, 0.42f, 0.88f));
		string name_txt = m_cc_editing_name ?
							  stdFormat("Name: %s_", m_cc_name.c_str()) :
							  stdFormat("Name: %s  [N]", m_cc_name.c_str());
		font.draw(canvas, float2(name_box.x() + 10.0f, name_box.y() + 6.0f),
				  {(IColor)(m_cc_editing_name ? FColor(0.55f, 1.0f, 0.60f, 1.0f) :
												FColor(0.95f, 0.98f, 0.90f, 1.0f)),
				   ColorId::black},
				  name_txt);
	}

	string pool_str = stdFormat("SPECIAL Pool Remaining: %d / 40  (Range 1-10 per stat)", remaining);
	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 42.0f),
			  {(IColor)(remaining > 0 ? FColor(0.45f, 1.0f, 0.55f, 1.0f) :
										FColor(0.85f, 0.90f, 0.75f, 1.0f)),
			   ColorId::black},
			  pool_str);

	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + 24.0f, panel.y() + 68.0f),
					  float2(panel.ex() - 24.0f, panel.y() + 68.0f),
					  FColor(0.65f, 0.58f, 0.28f, 0.80f));

	// Left column: S.P.E.C.I.A.L.
	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 86.0f),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black},
			  "S.P.E.C.I.A.L.  ([1-7] +1 / [Shift+1-7] -1)");

	static const char *s_stat_names[7] = {
		"Strength", "Perception", "Endurance", "Charisma", "Intelligence", "Agility", "Luck",
	};

	for(int i = 0; i < 7; i++) {
		float y = panel.y() + 126.0f + float(i) * 38.0f;
		FRect row_bg(float2(panel.x() + 24.0f, y - 2.0f), float2(panel.x() + 340.0f, y + 30.0f));
		FRect minus_btn = charCreateStatMinusRect(panel, i);
		FRect plus_btn = charCreateStatPlusRect(panel, i);

		canvas.setMaterial({});
		canvas.addFilledRect(row_bg, FColor(0.05f, 0.09f, 0.06f, 0.88f));
		canvas.addRect(row_bg, FColor(0.30f, 0.45f, 0.34f, 0.75f));

		string label = stdFormat("[%d] %s", i + 1, s_stat_names[i]);
		font.draw(canvas, float2(row_bg.x() + 10.0f, y + 5.0f),
				  {(IColor)FColor(0.92f, 0.95f, 0.90f, 1.0f), ColorId::black}, label);

		bool m_hov = pointInRect(mpos, minus_btn);
		bool p_hov = pointInRect(mpos, plus_btn);
		bool can_dec = m_cc_special[i] > 1;
		bool can_inc = m_cc_special[i] < 10 && remaining > 0;

		canvas.setMaterial({});
		canvas.addFilledRect(minus_btn, m_hov && can_dec ? FColor(0.24f, 0.14f, 0.10f, 0.95f) :
														   FColor(0.08f, 0.11f, 0.09f, 0.90f));
		canvas.addRect(minus_btn, m_hov && can_dec ? FColor(1.0f, 0.75f, 0.35f, 0.98f) :
													 FColor(0.42f, 0.50f, 0.44f, 0.85f));
		font.draw(canvas, float2(minus_btn.x() + 8.0f, minus_btn.y() + 5.0f),
				  {(IColor)(can_dec ? FColor(1.0f, 0.80f, 0.55f, 1.0f) :
									  FColor(0.45f, 0.48f, 0.45f, 0.8f)),
				   ColorId::black},
				  "[-]");

		string val_str = stdFormat("%2d", m_cc_special[i]);
		font.draw(canvas, float2(panel.x() + 266.0f, y + 5.0f),
				  {(IColor)FColor(0.45f, 1.0f, 0.55f, 1.0f), ColorId::black}, val_str);

		canvas.setMaterial({});
		canvas.addFilledRect(plus_btn, p_hov && can_inc ? FColor(0.14f, 0.26f, 0.14f, 0.95f) :
														  FColor(0.08f, 0.11f, 0.09f, 0.90f));
		canvas.addRect(plus_btn, p_hov && can_inc ? FColor(0.45f, 1.0f, 0.55f, 0.98f) :
													FColor(0.42f, 0.50f, 0.44f, 0.85f));
		font.draw(canvas, float2(plus_btn.x() + 7.0f, plus_btn.y() + 5.0f),
				  {(IColor)(can_inc ? FColor(0.55f, 1.0f, 0.60f, 1.0f) :
									  FColor(0.45f, 0.48f, 0.45f, 0.8f)),
				   ColorId::black},
				  "[+]");
	}

	// Right column: 3 Tag Skills + Apply button
	font.draw(canvas, float2(panel.x() + 368.0f, panel.y() + 86.0f),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black},
			  "Tag Skills (+20% each, Click or [TAB])");

	for(int slot = 0; slot < 3; slot++) {
		FRect row = charCreateTagRowRect(panel, slot);
		bool hovered = pointInRect(mpos, row);
		bool selected = (slot == m_cc_tag_cursor);

		canvas.setMaterial({});
		canvas.addFilledRect(row, hovered  ? FColor(0.14f, 0.22f, 0.14f, 0.95f) :
								  selected ? FColor(0.08f, 0.15f, 0.09f, 0.92f) :
											 FColor(0.05f, 0.09f, 0.06f, 0.88f));
		canvas.addRect(row, hovered	 ? FColor(1.0f, 0.88f, 0.35f, 0.98f) :
							selected ? FColor(0.45f, 0.95f, 0.52f, 0.95f) :
									   FColor(0.32f, 0.48f, 0.36f, 0.80f));

		string tag_lbl = stdFormat("Tag Skill %d: %s", slot + 1,
								   SoldierRPG::skillName(m_cc_tags[slot]));
		font.draw(canvas, float2(row.x() + 10.0f, row.y() + 7.0f),
				  {(IColor)FColor(0.94f, 0.97f, 0.90f, 1.0f), ColorId::black}, tag_lbl);

		string cycle_hint = "[Cycle]";
		float2 csz = float2(font.evalExtents(cycle_hint).size());
		font.draw(canvas, float2(row.ex() - csz.x - 10.0f, row.y() + 7.0f),
				  {(IColor)FColor(1.0f, 0.86f, 0.35f, 0.95f), ColorId::black}, cycle_hint);
	}

	// Traits (max 2) selectable paginated grid
	const auto *sp = singlePlayerMode();
	const auto *rpg = sp ? asPtr(sp->activeSoldierRPG()) : nullptr;
	int selected_trait_count = rpg ? (int)rpg->traits.size() : 0;
	auto &small_font = res::getFont("liberation_16");
	const auto &avail_traits = SinglePlayerMode::availableTraits();
	constexpr int traits_per_page = 8;
	int total_traits = (int)avail_traits.size();
	int tscroll = clamp(m_trait_scroll, 0, max(0, total_traits - traits_per_page));
	int tcount = min(traits_per_page, max(0, total_traits - tscroll));
	string traits_hdr = stdFormat("Traits (%d/2 Max - [A-H] / PgUp-Dn)", selected_trait_count);
	font.draw(canvas, float2(panel.x() + 368.0f, panel.y() + 240.0f),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, traits_hdr);

	for(int i = 0; i < tcount; i++) {
		const string &tname = avail_traits[tscroll + i];
		FRect trect = charCreateTraitRect(panel, i);
		bool is_sel = rpg &&
					  std::find(rpg->traits.begin(), rpg->traits.end(), tname) != rpg->traits.end();
		bool hov = pointInRect(mpos, trect);
		canvas.setMaterial({});
		canvas.addFilledRect(trect, is_sel ? FColor(0.14f, 0.28f, 0.16f, 0.96f) :
									hov	   ? FColor(0.12f, 0.16f, 0.12f, 0.92f) :
											 FColor(0.05f, 0.09f, 0.06f, 0.88f));
		canvas.addRect(trect, is_sel ? FColor(0.45f, 1.0f, 0.55f, 0.98f) :
							  hov	 ? FColor(1.0f, 0.88f, 0.35f, 0.95f) :
									   FColor(0.32f, 0.48f, 0.36f, 0.80f));
		string tlbl = stdFormat("[%c] %s%s", 'A' + i, tname.c_str(), is_sel ? " *" : "");
		small_font.draw(canvas, float2(trect.x() + 7.0f, trect.y() + 7.0f),
						{(IColor)(is_sel ? FColor(1.0f, 0.96f, 0.62f, 1.0f) :
								  hov	 ? FColor(0.96f, 0.98f, 0.92f, 1.0f) :
										   FColor(0.84f, 0.90f, 0.84f, 0.95f)),
						 ColorId::black},
						tlbl);
	}
	{
		auto drawTraitNav = [&](const FRect &r, const char *lbl, bool enabled) {
			bool hov = enabled && pointInRect(mpos, r);
			canvas.setMaterial({});
			canvas.addFilledRect(r, hov ? FColor(0.14f, 0.24f, 0.14f, 0.96f) :
										  FColor(0.05f, 0.09f, 0.06f, 0.88f));
			canvas.addRect(r, hov	  ? FColor(1.0f, 0.88f, 0.35f, 0.98f) :
							  enabled ? FColor(0.40f, 0.65f, 0.42f, 0.88f) :
										FColor(0.24f, 0.30f, 0.26f, 0.55f));
			float2 tsz = float2(small_font.evalExtents(lbl).size());
			small_font.draw(canvas, float2(r.center().x - tsz.x * 0.5f, r.y() + 3.0f),
							{(IColor)(enabled ? FColor(0.88f, 0.96f, 0.86f, 1.0f) :
												FColor(0.45f, 0.50f, 0.45f, 0.70f)),
							 ColorId::black},
							lbl);
		};
		drawTraitNav(charCreateTraitPrevRect(panel), "< Prev", tscroll > 0);
		drawTraitNav(charCreateTraitNextRect(panel), "Next >",
					 tscroll + traits_per_page < total_traits);
		string tpg = stdFormat("%d-%d / %d", total_traits == 0 ? 0 : tscroll + 1,
							   min(total_traits, tscroll + traits_per_page), total_traits);
		float2 tpg_sz = float2(small_font.evalExtents(tpg).size());
		float trait_mid_x = ((panel.x() + 368.0f) + (panel.ex() - 24.0f)) * 0.5f;
		small_font.draw(canvas, float2(trait_mid_x - tpg_sz.x * 0.5f, panel.y() + 407.0f),
						{(IColor)FColor(0.75f, 0.88f, 0.76f, 0.95f), ColorId::black}, tpg);
	}

	// Derived preview note
	int preview_ap = 5 + m_cc_special[5] / 2;
	string derived = stdFormat("Derived Preview: Max AP %d  |  Skill Pts/Lv %d", preview_ap,
							   5 + m_cc_special[4] * 2);
	font.draw(canvas, float2(panel.x() + 368.0f, panel.ey() - 118.0f),
			  {(IColor)FColor(0.65f, 0.88f, 0.70f, 0.95f), ColorId::black}, derived);

	// Apply button
	FRect apply_btn = charCreateApplyButtonRect(panel);
	bool apply_hov = pointInRect(mpos, apply_btn);
	canvas.setMaterial({});
	canvas.addFilledRect(apply_btn, apply_hov ? FColor(0.16f, 0.32f, 0.16f, 0.98f) :
												FColor(0.09f, 0.20f, 0.10f, 0.94f));
	canvas.addRect(apply_btn, apply_hov ? FColor(1.0f, 0.92f, 0.38f, 1.0f) :
										  FColor(0.45f, 0.95f, 0.52f, 0.95f));
	string apply_txt = "[Apply / Enter]";
	float2 asz = float2(font.evalExtents(apply_txt).size());
	font.draw(canvas,
			  float2(apply_btn.center().x - asz.x * 0.5f, apply_btn.center().y - asz.y * 0.5f),
			  {(IColor)FColor(1.0f, 0.96f, 0.65f, 1.0f), ColorId::black}, apply_txt);

	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 24.0f, panel.ey() - 34.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	}
	string footer =
		m_cc_editing_name ?
			"[Type] Leader Name | [Backspace] Delete | [ENTER/ESC] Done Editing" :
			"[N/Click] Name | [1-7/Shift] Stats | [TAB] Tags | [A-H] Traits | [ENTER] Apply";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 24.0f, panel.ey() - 34.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

void Controller::drawEncounterPromptModal(Canvas2D &canvas) const {
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 580.0f, 290.0f);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.62f));
	canvas.addFilledRect(panel, FColor(0.05f, 0.06f, 0.04f, 0.96f));
	canvas.addRect(panel, FColor(1.0f, 0.68f, 0.25f, 0.98f));

	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 18.0f),
			  {(IColor)FColor(1.0f, 0.78f, 0.28f, 1.0f), ColorId::black},
			  "WASTELAND ENCOUNTER DETECTED!");

	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + 24.0f, panel.y() + 48.0f),
					  float2(panel.ex() - 24.0f, panel.y() + 48.0f),
					  FColor(0.80f, 0.58f, 0.24f, 0.80f));

	string body = stdFormat(
		"Your squad's scouts have spotted an unexpected contact in the Wasteland!\n\n"
		"Encounter Map: %s\nDestination: %s",
		m_encounter_map.c_str(),
		!m_travel_target_map.empty() ? m_travel_target_map.c_str() :
		m_world_free_roam			 ? "Free-Roam Patrol" :
									   "Unknown");
	string wrapped = wrapText(font, body, panel.width() - 48.0f);
	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 62.0f),
			  {(IColor)FColor(0.92f, 0.95f, 0.88f, 1.0f), ColorId::black}, wrapped);

	FRect btn1(float2(panel.x() + 24.0f, panel.ey() - 104.0f),
			   float2(panel.ex() - 24.0f, panel.ey() - 62.0f));
	FRect btn2(float2(panel.x() + 24.0f, panel.ey() - 54.0f),
			   float2(panel.ex() - 24.0f, panel.ey() - 12.0f));

	auto drawBtn = [&](const FRect &r, const char *label, FColor accent) {
		bool hovered = pointInRect(mpos, r);
		canvas.setMaterial({});
		canvas.addFilledRect(r, hovered ? FColor(0.14f, 0.20f, 0.12f, 0.95f) :
										  FColor(0.06f, 0.09f, 0.06f, 0.88f));
		canvas.addRect(r, hovered ? FColor(1.0f, 0.88f, 0.35f, 0.98f) : accent);
		font.draw(canvas, float2(r.x() + 14.0f, r.y() + 12.0f),
				  {(IColor)FColor(0.95f, 0.98f, 0.90f, 1.0f), ColorId::black}, label);
	};

	int outdoorsman = 30;
	if(const auto *sp = singlePlayerMode()) {
		if(const auto *rpg = asPtr(sp->activeSoldierRPG())) {
			for(int i = 0; i < rpg->skill_count && i < 15; i++) {
				if(toLowerCopy(string(rpg->skillName(i))).find("outdoors") != string::npos) {
					outdoorsman = rpg->skills[i];
					break;
				}
			}
		}
	}
	int evade_pct = (int)std::lround(clamp(25.0f + float(outdoorsman) * 0.7f, 25.0f, 95.0f));
	string evade_lbl =
		stdFormat("[2] Evade (Outdoorsman %d%%) - Continue to Destination", evade_pct);

	drawBtn(btn1, "[1] Engage Encounter", FColor(0.95f, 0.45f, 0.30f, 0.90f));
	drawBtn(btn2, evade_lbl.c_str(), FColor(0.40f, 0.88f, 0.48f, 0.90f));
}

void Controller::drawEndingChoiceModal(Canvas2D &canvas) const {
	const auto &state = SinglePlayerMode::campaignState();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 700.0f, 430.0f);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.68f));
	canvas.addFilledRect(panel, FColor(0.03f, 0.05f, 0.04f, 0.97f));
	canvas.addRect(panel, FColor(0.95f, 0.80f, 0.32f, 0.98f));

	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 18.0f),
			  {(IColor)FColor(1.0f, 0.88f, 0.35f, 1.0f), ColorId::black},
			  "VAULT 0 - THE CALCULATOR'S CHAMBER (CHOOSE YOUR ENDING)");

	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + 24.0f, panel.y() + 46.0f),
					  float2(panel.ex() - 24.0f, panel.y() + 46.0f),
					  FColor(0.75f, 0.64f, 0.28f, 0.85f));

	string intro = stdFormat(
		"You stand before the Calculator's neural core inside Cheyenne Mountain (Karma: %d). "
		"Decide the fate of the Midwest Brotherhood of Steel:",
		state.karma);
	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 58.0f),
			  {(IColor)FColor(0.90f, 0.94f, 0.88f, 1.0f), ColorId::black},
			  wrapText(font, intro, panel.width() - 48.0f));

	struct EndingOpt {
		const char *title;
		const char *desc;
	};
	static constexpr EndingOpt s_endings[4] = {
		{"[1] Destroy the Calculator", "Classic Brotherhood Victory - End the machine threat"},
		{"[2] Merge with the Calculator", "Benevolent Machine Mind - High Karma Ascension"},
		{"[3] Sacrifice General Barnaky", "Human-Machine Dominion - Iron Brotherhood Rule"},
		{"[4] Return to Bunker Alpha (Free Play)", "Continue exploring the Midwest Wasteland"},
	};

	const auto *sp = singlePlayerMode();
	bool can_barnaky = sp && sp->canChooseBarnakyEnding();

	float row_y = panel.y() + 128.0f;
	float row_h = 56.0f;
	for(int i = 0; i < 4; i++) {
		FRect row(float2(panel.x() + 24.0f, row_y + i * (row_h + 10.0f)),
				  float2(panel.ex() - 24.0f, row_y + i * (row_h + 10.0f) + row_h));
		bool locked = (i == 2 && !can_barnaky);
		bool hovered = !locked && pointInRect(mpos, row);

		canvas.setMaterial({});
		canvas.addFilledRect(row, locked  ? FColor(0.04f, 0.05f, 0.04f, 0.78f) :
								  hovered ? FColor(0.14f, 0.22f, 0.13f, 0.96f) :
											FColor(0.06f, 0.09f, 0.07f, 0.90f));
		canvas.addRect(row, locked	? FColor(0.35f, 0.32f, 0.30f, 0.65f) :
							hovered ? FColor(1.0f, 0.88f, 0.35f, 0.98f) :
									  FColor(0.45f, 0.62f, 0.42f, 0.85f));

		string row_title = locked ? stdFormat("%s [LOCKED]", s_endings[i].title) :
									string(s_endings[i].title);
		string row_desc = locked ? "Requires General Barnaky's Brain / Locket" :
								   string(s_endings[i].desc);
		font.draw(canvas, float2(row.x() + 14.0f, row.y() + 8.0f),
				  {(IColor)(locked ? FColor(0.52f, 0.54f, 0.50f, 0.85f) :
									 FColor(1.0f, 0.92f, 0.48f, 1.0f)),
				   ColorId::black},
				  row_title);
		font.draw(canvas, float2(row.x() + 14.0f, row.y() + 30.0f),
				  {(IColor)(locked ? FColor(0.55f, 0.45f, 0.42f, 0.85f) :
									 FColor(0.76f, 0.86f, 0.78f, 0.95f)),
				   ColorId::black},
				  row_desc);
	}

	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 24.0f, panel.ey() - 30.0f),
				  {(IColor)FColor(1.0f, 0.65f, 0.35f, 1.0f), ColorId::black}, m_modal_status);
	}

	string footer = "[1-4 or Click] Choose Ending | [ESC] Close";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 24.0f, panel.ey() - 30.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

void Controller::drawSaveSlotsModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 680.0f, 490.0f);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.62f));
	canvas.addFilledRect(panel, FColor(0.03f, 0.06f, 0.04f, 0.97f));
	canvas.addRect(panel, FColor(0.88f, 0.74f, 0.30f, 0.98f));

	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 16.0f),
			  {(IColor)FColor(1.0f, 0.88f, 0.35f, 1.0f), ColorId::black},
			  "Campaign Save / Load Slots [F11]");
	string sub = stdFormat("Current Sector: %s  |  [0-5] Select, [S] Save, [L] Load, [D] Delete",
						   string(m_world->mapName()).c_str());
	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 42.0f),
			  {(IColor)FColor(0.60f, 0.90f, 0.62f, 0.95f), ColorId::black}, sub);

	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + 24.0f, panel.y() + 70.0f),
					  float2(panel.ex() - 24.0f, panel.y() + 70.0f),
					  FColor(0.65f, 0.58f, 0.28f, 0.80f));

	auto slot_info = tryListSaveSlotsInfo(sp);
	std::error_code ec;
	bool quicksave_exists = fs::exists("data/campaign_save.xml", ec);

	static const char *s_slot_ids[6] = {"quicksave", "slot1", "slot2", "slot3", "slot4", "slot5"};
	static const char *s_slot_labels[6] = {"[0] QuickSave", "[1] Slot 1", "[2] Slot 2",
										   "[3] Slot 3",	"[4] Slot 4", "[5] Slot 5"};

	for(int i = 0; i < 6; i++) {
		FRect row = saveSlotRowRect(panel, i);
		FRect save_btn = saveSlotSaveBtnRect(row);
		FRect load_btn = saveSlotLoadBtnRect(row);
		FRect del_btn = saveSlotDelBtnRect(row);
		bool selected = (i == m_save_slot_cursor);
		bool row_hov = pointInRect(mpos, row);
		bool save_hov = pointInRect(mpos, save_btn);
		bool load_hov = pointInRect(mpos, load_btn);
		bool del_hov = pointInRect(mpos, del_btn);

		string status_txt = "Empty";
		bool has_save = false;
		if(i == 0) {
			if(quicksave_exists) {
				has_save = true;
				string meta = parseSaveSlotMetadata("data/campaign_save.xml");
				status_txt = meta.empty() ? string("data/campaign_save.xml") : meta;
			}
		} else {
			fs::path slot_path = fs::path("data/saves") / (string(s_slot_ids[i]) + ".xml");
			if(fs::exists(slot_path, ec)) {
				has_save = true;
				string meta = parseSaveSlotMetadata(slot_path);
				status_txt = meta.empty() ? string("Saved") : meta;
			} else if(auto it = slot_info.find(s_slot_ids[i]); it != slot_info.end()) {
				has_save = true;
				status_txt = it->second.empty() ? "Saved" : it->second;
			}
		}

		canvas.setMaterial({});
		canvas.addFilledRect(row, selected ? FColor(0.09f, 0.17f, 0.10f, 0.95f) :
								  row_hov  ? FColor(0.07f, 0.13f, 0.08f, 0.92f) :
											 FColor(0.04f, 0.08f, 0.05f, 0.88f));
		canvas.addRect(row, selected ? FColor(1.0f, 0.88f, 0.35f, 0.98f) :
							row_hov	 ? FColor(0.45f, 0.88f, 0.50f, 0.90f) :
									   FColor(0.30f, 0.45f, 0.34f, 0.78f));

		font.draw(canvas, float2(row.x() + 14.0f, row.y() + 8.0f),
				  {(IColor)(selected ? FColor(1.0f, 0.94f, 0.55f, 1.0f) :
									   FColor(0.90f, 0.95f, 0.88f, 1.0f)),
				   ColorId::black},
				  s_slot_labels[i]);
		font.draw(canvas, float2(row.x() + 14.0f, row.y() + 28.0f),
				  {(IColor)(has_save ? FColor(0.50f, 0.95f, 0.55f, 0.95f) :
									   FColor(0.55f, 0.62f, 0.55f, 0.80f)),
				   ColorId::black},
				  status_txt);

		// [SAVE] button
		canvas.setMaterial({});
		canvas.addFilledRect(save_btn, save_hov ? FColor(0.16f, 0.32f, 0.16f, 0.98f) :
												  FColor(0.08f, 0.18f, 0.09f, 0.92f));
		canvas.addRect(save_btn, save_hov ? FColor(0.55f, 1.0f, 0.60f, 1.0f) :
											FColor(0.38f, 0.75f, 0.42f, 0.88f));
		font.draw(canvas, float2(save_btn.x() + 10.0f, save_btn.y() + 8.0f),
				  {(IColor)FColor(0.85f, 1.0f, 0.82f, 1.0f), ColorId::black},
				  stdFormat("[S] %s", locale::get("genericGui_save", "SAVE")));

		// [LOAD] button
		canvas.setMaterial({});
		canvas.addFilledRect(load_btn, load_hov ? FColor(0.24f, 0.22f, 0.08f, 0.98f) :
												  FColor(0.10f, 0.12f, 0.08f, 0.92f));
		canvas.addRect(load_btn, load_hov ? FColor(1.0f, 0.90f, 0.35f, 1.0f) :
											FColor(0.65f, 0.60f, 0.32f, 0.85f));
		font.draw(canvas, float2(load_btn.x() + 10.0f, load_btn.y() + 8.0f),
				  {(IColor)(has_save ? FColor(1.0f, 0.94f, 0.58f, 1.0f) :
									   FColor(0.60f, 0.62f, 0.58f, 0.80f)),
				   ColorId::black},
				  "[L] Load");

		// [DEL] button
		canvas.setMaterial({});
		canvas.addFilledRect(del_btn, del_hov && has_save ? FColor(0.34f, 0.10f, 0.10f, 0.98f) :
															FColor(0.12f, 0.06f, 0.06f, 0.90f));
		canvas.addRect(del_btn, del_hov && has_save ? FColor(1.0f, 0.40f, 0.32f, 1.0f) :
								has_save			? FColor(0.75f, 0.30f, 0.26f, 0.85f) :
													  FColor(0.35f, 0.26f, 0.26f, 0.55f));
		font.draw(canvas, float2(del_btn.x() + 12.0f, del_btn.y() + 8.0f),
				  {(IColor)(has_save ? FColor(1.0f, 0.68f, 0.62f, 1.0f) :
									   FColor(0.55f, 0.50f, 0.50f, 0.70f)),
				   ColorId::black},
				  "[D] Del");
	}

	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 24.0f, panel.ey() - 34.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	}
	string footer = "[S] Save | [L/Enter] Load | [D] Delete | [F11/ESC] Close";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 24.0f, panel.ey() - 34.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

void Controller::drawLootTransferModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp)
		return;
	const Actor *pc_actor = m_pc ? m_world->refEntity<Actor>(m_pc->entityRef()) : nullptr;
	const Container *container = m_world->refEntity<Container>(m_loot_target_ref);
	const Actor *corpse = container ? nullptr : m_world->refEntity<Actor>(m_loot_target_ref);
	if(corpse && !corpse->isDead())
		corpse = nullptr;
	if(!pc_actor || (!container && !corpse))
		return;

	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 760.0f, 500.0f);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.58f));
	canvas.addFilledRect(panel, FColor(0.03f, 0.06f, 0.04f, 0.95f));
	canvas.addRect(panel, FColor(0.45f, 0.92f, 0.48f, 0.96f));

	string target_title = container ? string("CONTAINER") : string("CORPSE");
	if(container && !container->proto().name.empty())
		target_title = container->proto().name;
	else if(corpse && !corpse->proto().id.empty())
		target_title = stdFormat("CORPSE (%s)", corpse->proto().id.c_str());

	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 14.0f),
			  {(IColor)FColor(1.0f, 0.90f, 0.42f, 1.0f), ColorId::black},
			  stdFormat("LOOT TRANSFER — %s", target_title.c_str()));

	float pane_w = (panel.width() - 60.0f) * 0.5f;
	float left_x = panel.x() + 20.0f;
	float right_x = left_x + pane_w + 20.0f;
	float pane_top = panel.y() + 48.0f;
	float pane_bot = panel.ey() - 60.0f;
	FRect left_pane(float2(left_x, pane_top), float2(left_x + pane_w, pane_bot));
	FRect right_pane(float2(right_x, pane_top), float2(right_x + pane_w, pane_bot));

	canvas.setMaterial({});
	canvas.addFilledRect(left_pane, FColor(0.02f, 0.05f, 0.03f, 0.90f));
	canvas.addRect(left_pane, m_loot_left_focus ? FColor(1.0f, 0.88f, 0.35f, 0.96f) :
												  FColor(0.32f, 0.58f, 0.36f, 0.85f));
	canvas.addFilledRect(right_pane, FColor(0.02f, 0.05f, 0.03f, 0.90f));
	canvas.addRect(right_pane, !m_loot_left_focus ? FColor(1.0f, 0.88f, 0.35f, 0.96f) :
													FColor(0.32f, 0.58f, 0.36f, 0.85f));

	float cur_w = sp->carryWeight(pc_actor);
	float max_w = 150.0f;
	if(const auto *rpg = sp->activeSoldierRPG())
		max_w = sp->maxCarryWeight(*rpg);

	string left_hdr = stdFormat("PC INVENTORY (%.0f / %.0f lb)%s", cur_w, max_w,
								m_loot_left_focus ? " [1-9 STORE]" : "");
	string right_hdr = stdFormat("%s%s", target_title.c_str(),
								 !m_loot_left_focus ? " [1-9 TAKE]" : "");
	font.draw(canvas, float2(left_x + 10.0f, pane_top + 8.0f),
			  {(IColor)(m_loot_left_focus ? FColor(1.0f, 0.92f, 0.45f, 1.0f) :
											FColor(0.75f, 0.92f, 0.78f, 0.95f)),
			   ColorId::black},
			  left_hdr);
	font.draw(canvas, float2(right_x + 10.0f, pane_top + 8.0f),
			  {(IColor)(!m_loot_left_focus ? FColor(1.0f, 0.92f, 0.45f, 1.0f) :
											 FColor(0.75f, 0.92f, 0.78f, 0.95f)),
			   ColorId::black},
			  right_hdr);

	float list_y = panel.y() + 82.0f;
	float row_h = 34.0f;

	// Left pane: Active PC inventory
	const ActorInventory &pc_inv = pc_actor->inventory();
	int left_scroll = clamp(s_loot_left_scroll, 0, max(0, pc_inv.size() - 9));
	int left_shown = min(9, pc_inv.size() - left_scroll);
	if(left_shown <= 0) {
		font.draw(canvas, float2(left_x + 12.0f, list_y + 6.0f),
				  {(IColor)FColor(0.55f, 0.65f, 0.55f, 0.85f), ColorId::black}, "(Backpack empty)");
	} else {
		for(int i = 0; i < left_shown; i++) {
			const auto &e = pc_inv[left_scroll + i];
			FRect row(float2(left_x + 6.0f, list_y + i * row_h),
					  float2(left_x + pane_w - 6.0f, list_y + i * row_h + row_h - 4.0f));
			bool hov = pointInRect(mpos, row);
			canvas.setMaterial({});
			canvas.addFilledRect(row, hov ? FColor(0.12f, 0.22f, 0.13f, 0.94f) :
											FColor(0.05f, 0.09f, 0.06f, 0.88f));
			canvas.addRect(row, hov ? FColor(0.95f, 0.86f, 0.35f, 0.95f) :
									  FColor(0.28f, 0.48f, 0.32f, 0.75f));
			string nm = e.item.name().empty() ? e.item.id() : e.item.name();
			string lbl = stdFormat("[%d] %s x%d (%.1flb)", i + 1, nm.c_str(), e.count, e.weight());
			font.draw(canvas, float2(row.x() + 8.0f, row.y() + 6.0f),
					  {(IColor)FColor(0.92f, 0.96f, 0.90f, 1.0f), ColorId::black}, lbl);
		}
	}

	// Right pane: Container or Corpse items
	vector<Pair<string, int>> right_items;
	if(container) {
		const Inventory &cinv = container->inventory();
		for(int i = 0; i < cinv.size(); i++) {
			if(!cinv[i].item.isDummy() && cinv[i].count > 0) {
				string nm = cinv[i].item.name().empty() ? cinv[i].item.id() : cinv[i].item.name();
				right_items.emplace_back(std::move(nm), cinv[i].count);
			}
		}
	} else if(corpse) {
		const ActorInventory &cinv = corpse->inventory();
		if(!cinv.weapon().isDummy()) {
			string nm = cinv.weapon().name().empty() ? cinv.weapon().id() : cinv.weapon().name();
			right_items.emplace_back(std::move(nm), 1);
		}
		if(!cinv.armour().isDummy()) {
			string nm = cinv.armour().name().empty() ? cinv.armour().id() : cinv.armour().name();
			right_items.emplace_back(std::move(nm), 1);
		}
		if(!cinv.ammo().item.isDummy() && cinv.ammo().count > 0) {
			string nm =
				cinv.ammo().item.name().empty() ? cinv.ammo().item.id() : cinv.ammo().item.name();
			right_items.emplace_back(std::move(nm), cinv.ammo().count);
		}
		for(int i = 0; i < cinv.size(); i++) {
			if(!cinv[i].item.isDummy() && cinv[i].count > 0) {
				string nm = cinv[i].item.name().empty() ? cinv[i].item.id() : cinv[i].item.name();
				right_items.emplace_back(std::move(nm), cinv[i].count);
			}
		}
	}

	int right_scroll = clamp(s_loot_right_scroll, 0, max(0, (int)right_items.size() - 9));
	int right_shown = min(9, (int)right_items.size() - right_scroll);
	if(right_shown <= 0) {
		font.draw(canvas, float2(right_x + 12.0f, list_y + 6.0f),
				  {(IColor)FColor(0.55f, 0.65f, 0.55f, 0.85f), ColorId::black}, "(Empty)");
	} else {
		for(int i = 0; i < right_shown; i++) {
			FRect row(float2(right_x + 6.0f, list_y + i * row_h),
					  float2(right_x + pane_w - 6.0f, list_y + i * row_h + row_h - 4.0f));
			bool hov = pointInRect(mpos, row);
			canvas.setMaterial({});
			canvas.addFilledRect(row, hov ? FColor(0.14f, 0.24f, 0.14f, 0.94f) :
											FColor(0.05f, 0.10f, 0.06f, 0.88f));
			canvas.addRect(row, hov ? FColor(1.0f, 0.90f, 0.38f, 0.96f) :
									  FColor(0.32f, 0.58f, 0.36f, 0.80f));
			const auto &ri = right_items[right_scroll + i];
			string lbl = stdFormat("[%d] %s x%d", i + 1, ri.first.c_str(), ri.second);
			font.draw(canvas, float2(row.x() + 8.0f, row.y() + 6.0f),
					  {(IColor)FColor(0.95f, 0.98f, 0.88f, 1.0f), ColorId::black}, lbl);
		}
	}

	// Footer buttons + status
	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 40.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	} else {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 40.0f),
				  {(IColor)FColor(0.65f, 0.85f, 0.65f, 0.92f), ColorId::black},
				  "[Click/1-9] Transfer | [TAB] Pane | [PgUp/PgDn] Scroll");
	}

	FRect take_all_btn(float2(panel.ex() - 280.0f, panel.ey() - 48.0f),
					   float2(panel.ex() - 150.0f, panel.ey() - 16.0f));
	FRect close_btn(float2(panel.ex() - 140.0f, panel.ey() - 48.0f),
					float2(panel.ex() - 20.0f, panel.ey() - 16.0f));

	bool ta_hov = pointInRect(mpos, take_all_btn);
	canvas.setMaterial({});
	canvas.addFilledRect(take_all_btn, ta_hov ? FColor(0.16f, 0.32f, 0.16f, 0.98f) :
												FColor(0.08f, 0.18f, 0.09f, 0.92f));
	canvas.addRect(take_all_btn, ta_hov ? FColor(0.55f, 1.0f, 0.60f, 1.0f) :
										  FColor(0.38f, 0.78f, 0.42f, 0.90f));
	font.draw(canvas, float2(take_all_btn.x() + 14.0f, take_all_btn.y() + 7.0f),
			  {(IColor)FColor(0.90f, 1.0f, 0.86f, 1.0f), ColorId::black}, "[A] Take All");

	bool cl_hov = pointInRect(mpos, close_btn);
	canvas.setMaterial({});
	canvas.addFilledRect(close_btn, cl_hov ? FColor(0.24f, 0.14f, 0.10f, 0.98f) :
											 FColor(0.10f, 0.08f, 0.07f, 0.92f));
	canvas.addRect(close_btn, cl_hov ? FColor(1.0f, 0.82f, 0.35f, 1.0f) :
									   FColor(0.65f, 0.55f, 0.35f, 0.88f));
	font.draw(canvas, float2(close_btn.x() + 16.0f, close_btn.y() + 7.0f),
			  {(IColor)FColor(0.96f, 0.94f, 0.86f, 1.0f), ColorId::black}, "[ESC] Close");
}

void Controller::drawVehicleTrunkModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp)
		return;
	const Actor *pc_actor = m_pc ? m_world->refEntity<Actor>(m_pc->entityRef()) : nullptr;
	if(!pc_actor)
		return;

	const auto &state = SinglePlayerMode::campaignState();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 760.0f, 500.0f);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.58f));
	canvas.addFilledRect(panel, FColor(0.03f, 0.06f, 0.04f, 0.95f));
	canvas.addRect(panel, FColor(0.45f, 0.85f, 0.92f, 0.96f));

	string veh_title = state.vehicle.empty() || state.vehicle == "None (On Foot)" ?
						   string("VEHICLE") :
						   state.vehicle;
	font.draw(canvas, float2(panel.x() + 20.0f, panel.y() + 14.0f),
			  {(IColor)FColor(1.0f, 0.90f, 0.42f, 1.0f), ColorId::black},
			  stdFormat("VEHICLE TRUNK — %s (%d items)", veh_title.c_str(),
						(int)state.vehicle_trunk.size()));

	float pane_w = (panel.width() - 60.0f) * 0.5f;
	float left_x = panel.x() + 20.0f;
	float right_x = left_x + pane_w + 20.0f;
	float pane_top = panel.y() + 48.0f;
	float pane_bot = panel.ey() - 60.0f;
	FRect left_pane(float2(left_x, pane_top), float2(left_x + pane_w, pane_bot));
	FRect right_pane(float2(right_x, pane_top), float2(right_x + pane_w, pane_bot));

	canvas.setMaterial({});
	canvas.addFilledRect(left_pane, FColor(0.02f, 0.05f, 0.03f, 0.90f));
	canvas.addRect(left_pane, m_trunk_left_focus ? FColor(1.0f, 0.88f, 0.35f, 0.96f) :
												   FColor(0.32f, 0.58f, 0.36f, 0.85f));
	canvas.addFilledRect(right_pane, FColor(0.02f, 0.05f, 0.03f, 0.90f));
	canvas.addRect(right_pane, !m_trunk_left_focus ? FColor(1.0f, 0.88f, 0.35f, 0.96f) :
													 FColor(0.32f, 0.58f, 0.36f, 0.85f));

	float cur_w = sp->carryWeight(pc_actor);
	float max_w = 150.0f;
	if(const auto *rpg = sp->activeSoldierRPG())
		max_w = sp->maxCarryWeight(*rpg);

	string left_hdr = stdFormat("PC INVENTORY (%.0f / %.0f lb)%s", cur_w, max_w,
								m_trunk_left_focus ? " [1-9 STORE]" : "");
	string right_hdr = stdFormat("VEHICLE TRUNK%s", !m_trunk_left_focus ? " [1-9 TAKE]" : "");
	font.draw(canvas, float2(left_x + 10.0f, pane_top + 8.0f),
			  {(IColor)(m_trunk_left_focus ? FColor(1.0f, 0.92f, 0.45f, 1.0f) :
											 FColor(0.75f, 0.92f, 0.78f, 0.95f)),
			   ColorId::black},
			  left_hdr);
	font.draw(canvas, float2(right_x + 10.0f, pane_top + 8.0f),
			  {(IColor)(!m_trunk_left_focus ? FColor(1.0f, 0.92f, 0.45f, 1.0f) :
											  FColor(0.75f, 0.92f, 0.78f, 0.95f)),
			   ColorId::black},
			  right_hdr);

	float list_y = panel.y() + 82.0f;
	float row_h = 34.0f;

	// Left pane: Active PC inventory
	const ActorInventory &pc_inv = pc_actor->inventory();
	int left_scroll = clamp(m_trunk_left_scroll, 0, max(0, pc_inv.size() - 9));
	int left_shown = min(9, pc_inv.size() - left_scroll);
	if(left_shown <= 0) {
		font.draw(canvas, float2(left_x + 12.0f, list_y + 6.0f),
				  {(IColor)FColor(0.55f, 0.65f, 0.55f, 0.85f), ColorId::black}, "(Backpack empty)");
	} else {
		for(int i = 0; i < left_shown; i++) {
			const auto &e = pc_inv[left_scroll + i];
			FRect row(float2(left_x + 6.0f, list_y + i * row_h),
					  float2(left_x + pane_w - 6.0f, list_y + i * row_h + row_h - 4.0f));
			bool hov = pointInRect(mpos, row);
			canvas.setMaterial({});
			canvas.addFilledRect(row, hov ? FColor(0.12f, 0.22f, 0.13f, 0.94f) :
											FColor(0.05f, 0.09f, 0.06f, 0.88f));
			canvas.addRect(row, hov ? FColor(0.95f, 0.86f, 0.35f, 0.95f) :
									  FColor(0.28f, 0.48f, 0.32f, 0.75f));
			string nm = e.item.name().empty() ? e.item.id() : e.item.name();
			string lbl = stdFormat("[%d] %s x%d (%.1flb)", i + 1, nm.c_str(), e.count, e.weight());
			font.draw(canvas, float2(row.x() + 8.0f, row.y() + 6.0f),
					  {(IColor)FColor(0.92f, 0.96f, 0.90f, 1.0f), ColorId::black}, lbl);
		}
	}

	// Right pane: Vehicle Trunk items
	int trunk_count = (int)state.vehicle_trunk.size();
	int right_scroll = clamp(m_trunk_right_scroll, 0, max(0, trunk_count - 9));
	int right_shown = min(9, trunk_count - right_scroll);
	if(right_shown <= 0) {
		font.draw(canvas, float2(right_x + 12.0f, list_y + 6.0f),
				  {(IColor)FColor(0.55f, 0.65f, 0.55f, 0.85f), ColorId::black}, "(Trunk empty)");
	} else {
		for(int i = 0; i < right_shown; i++) {
			FRect row(float2(right_x + 6.0f, list_y + i * row_h),
					  float2(right_x + pane_w - 6.0f, list_y + i * row_h + row_h - 4.0f));
			bool hov = pointInRect(mpos, row);
			canvas.setMaterial({});
			canvas.addFilledRect(row, hov ? FColor(0.14f, 0.24f, 0.18f, 0.94f) :
											FColor(0.05f, 0.10f, 0.08f, 0.88f));
			canvas.addRect(row, hov ? FColor(1.0f, 0.90f, 0.38f, 0.96f) :
									  FColor(0.32f, 0.58f, 0.52f, 0.80f));
			const string &item_str = state.vehicle_trunk[right_scroll + i];
			ProtoIndex proto = findProto(item_str, ProtoId::other);
			if(!proto.isValid())
				proto = findProto(item_str, ProtoId::weapon);
			if(!proto.isValid())
				proto = findProto(item_str, ProtoId::armour);
			if(!proto.isValid())
				proto = findProto(item_str, ProtoId::ammo);
			string display_name = item_str;
			if(proto.isValid()) {
				Item tmp_item(proto);
				if(!tmp_item.name().empty())
					display_name = tmp_item.name();
			}
			string lbl = stdFormat("[%d] %s", i + 1, display_name.c_str());
			font.draw(canvas, float2(row.x() + 8.0f, row.y() + 6.0f),
					  {(IColor)FColor(0.95f, 0.98f, 0.88f, 1.0f), ColorId::black}, lbl);
		}
	}

	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 40.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	} else {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 40.0f),
				  {(IColor)FColor(0.65f, 0.85f, 0.65f, 0.92f), ColorId::black},
				  "[Click/1-9] Transfer | [TAB] Pane | [PgUp/PgDn] Scroll");
	}

	FRect close_btn(float2(panel.ex() - 140.0f, panel.ey() - 48.0f),
					float2(panel.ex() - 20.0f, panel.ey() - 16.0f));
	bool cl_hov = pointInRect(mpos, close_btn);
	canvas.setMaterial({});
	canvas.addFilledRect(close_btn, cl_hov ? FColor(0.24f, 0.14f, 0.10f, 0.98f) :
											 FColor(0.10f, 0.08f, 0.07f, 0.92f));
	canvas.addRect(close_btn, cl_hov ? FColor(1.0f, 0.82f, 0.35f, 1.0f) :
									   FColor(0.65f, 0.55f, 0.35f, 0.88f));
	font.draw(canvas, float2(close_btn.x() + 16.0f, close_btn.y() + 7.0f),
			  {(IColor)FColor(0.96f, 0.94f, 0.86f, 1.0f), ColorId::black}, "[ESC] Close");
}
}
