// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "io/controller.h"

#include "audio/device.h"
#include "game/actor.h"
#include "game/all_orders.h"
#include "game/bunker_roster.h"
#include "game/container.h"
#include "game/retail_campaign.h"
#include "game/death_match.h"
#include "game/door.h"
#include "game/game_mode.h"
#include "game/impact.h"
#include "game/item.h"
#include "game/pc_controller.h"
#include "game/perks.h"
#include "game/projectile.h"
#include "game/character_rules.h"
#include "game/single_player_mode.h"
#include "game/sprite.h"
#include "game/trigger.h"
#include "game/turret.h"
#include "game/vehicle.h"
#include "game/visibility.h"
#include "game/world_map.h"
#include "gfx/scene_renderer.h"
#include "game/combat_text.h"
#include "hud/button.h"
#include "hud/hud.h"
#include "hud/options.h"
#include "hud/target_info.h"
#include "res_manager.h"
#include "sys/gfx_device.h"
#include "sys/locale.h"
#include "sys/retail_keys.h"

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
static const float2 target_info_size(260.0f, 84.0f);

static int s_loot_left_scroll = 0;
static int s_loot_right_scroll = 0;

namespace fs = std::filesystem;

// Hover / click hostility towards the squad (converter2 faction encoding: 0 squad, 2+t hostile
// team, -2-t neutral team, -1 set dressing). SP uses the retail team alignment; MP keeps the
// team-faction rule (every faction but 0 is an enemy of the local side).
static bool hostileToSquad(const World &world, int faction_id) {
	if(game::SinglePlayerMode::activeInstance())
		return world.factionsHostile(0, faction_id);
	return faction_id != 0;
}

// Target info faction badge: 0 friendly (squad side), 1 hostile, 2 neutral.
static int squadRelation(const World &world, int faction_id) {
	if(faction_id == 0)
		return 0;
	return hostileToSquad(world, faction_id) ? 1 : 2;
}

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
		return "Quartermaster Caligari";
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

static WorldMapNode s_world_map_pages[s_world_map_pages_count][s_world_map_nodes_per_page] = {
	{
		{"Bunker Alpha", "Act I Base", "bunker01.xml", 0.09f, 0.27f},
		{"Brahmin Wood", "Mission 01", "mission01.xml", 0.19f, 0.50f},
		{"Freeport", "Mission 02", "mission02.xml", 0.23f, 0.14f},
		{"Rock Falls", "Mission 03", "mission03.xml", 0.36f, 0.42f},
		{"Macomb", "Mission 04", "mission04.xml", 0.27f, 0.76f},
		{"Bunker Beta", "Act II Base", "bunker02.xml", 0.45f, 0.28f},
		{"Preoria", "Mission 05", "mission05.xml", 0.49f, 0.72f},
		{"Quincy", "Mission 06", "mission06.xml", 0.60f, 0.48f},
		{"Mardin", "Mission 07", "mission07.xml", 0.71f, 0.16f},
	},
	{
		{"Springfield", "Mission 08", "mission08.xml", 0.09f, 0.22f},
		{"Bunker Gamma", "Act III Base", "bunker03.xml", 0.19f, 0.52f},
		{"St.Louis", "Mission 09", "mission09.xml", 0.27f, 0.20f},
		{"Jefferson", "Mission 10", "mission10.xml", 0.36f, 0.48f},
		{"Kansas City", "Mission 11", "mission11.xml", 0.29f, 0.78f},
		{"Osceolla", "Mission 12", "mission12.xml", 0.45f, 0.74f},
		{"Bunker Delta", "Act IV Base", "bunker04.xml", 0.48f, 0.24f},
		{"Junction City", "Mission 15", "mission15.xml", 0.60f, 0.52f},
		{"Great Bend", "Mission 16", "mission16.xml", 0.69f, 0.24f},
	},
	{
		{"Coldwater", "Mission 17", "mission17.xml", 0.09f, 0.24f},
		{"Newton", "Mission 19", "mission19.xml", 0.19f, 0.56f},
		{"Bunker Epsilon", "Act V Base", "bunker05.xml", 0.29f, 0.22f},
		{"Canyon City", "Mission 21", "mission21.xml", 0.34f, 0.76f},
		{"Beuna Vista", "Mission 22", "mission22.xml", 0.45f, 0.48f},
		{"Scott City", "Mission 23", "mission23.xml", 0.52f, 0.20f},
		{"Cheyenne Mtn", "Mission 24", "mission24.xml", 0.57f, 0.76f},
		{"Vault 0", "Mission 25", "mission25.xml", 0.66f, 0.50f},
		{"Vault 0", "Mission 26", "mission26.xml", 0.70f, 0.18f},
	},
};

// Retail world map (catalogue 5b.7): the locations sit at their bos.cam pixel positions on the
// continuous Midwest map (gui/back/bos.png = the bos.cam tile map). Each act page is a view
// (window, in normalized map coordinates) of that one map framing the page's locations;
// node positions are relative to the page's window.
static FRect s_world_map_views[s_world_map_pages_count];

static const bool s_world_map_retail_positions = [] {
	constexpr float view_aspect = 605.0f / 565.0f; // map viewport of back/WorldMap.zar
	const float map_w = float(game::retail::world_map_width);
	const float map_h = float(game::retail::world_map_height);
	for(int p = 0; p < s_world_map_pages_count; p++) {
		vector<pair<WorldMapNode *, float2>> placed;
		for(auto &node : s_world_map_pages[p])
			for(int i = 0; i < game::retail::g_location_count; i++) {
				const auto &loc = game::retail::g_locations[i];
				if(loc.loc_x >= 0 && strcmp(loc.map_file, node.map_file) == 0)
					placed.emplace_back(&node, float2(float(loc.loc_x), float(loc.loc_y)));
			}
		if(placed.empty()) {
			s_world_map_views[p] = FRect(0, 0, 1, 1);
			continue;
		}
		float2 lo = placed[0].second, hi = placed[0].second;
		for(auto &[node, pos] : placed)
			lo = vmin(lo, pos), hi = vmax(hi, pos);
		float2 size = hi - lo + float2(300.0f, 300.0f); // margin for the labels
		size = float2(max(size.x, size.y * view_aspect), max(size.y, size.x / view_aspect));
		size = vmin(size, float2(map_w, map_h));
		float2 center = (lo + hi) * 0.5f;
		float2 origin = vmin(vmax(center - size * 0.5f, float2(0.0f, 0.0f)),
							 float2(map_w, map_h) - size);
		s_world_map_views[p] = FRect(origin / float2(map_w, map_h),
									 (origin + size) / float2(map_w, map_h));
		for(auto &[node, pos] : placed) {
			node->nx = (pos.x - origin.x) / size.x;
			node->ny = (pos.y - origin.y) / size.y;
		}
	}
	return true;
}();

// Free scrolling of the continuous retail map (catalogue 5b.7): offset of the visible window
// from the act page's window, in fractions of the page window (0 = the page's own framing).
// Clamped so the window stays on the map; reset when the map opens or the page changes.
static float2 s_world_map_scroll;

static void scrollWorldMap(int page, float2 delta) {
	const FRect &view = s_world_map_views[clamp(page, 0, s_world_map_pages_count - 1)];
	float2 lo = -view.min() / view.size(), hi = (float2(1.0f) - view.max()) / view.size();
	s_world_map_scroll = vclamp(s_world_map_scroll + delta, vmin(lo, float2(0.0f)), vmax(hi, float2(0.0f)));
}

// The page window shifted by the scroll offset (normalized map coordinates)
static FRect worldMapVisibleView(int page) {
	const FRect &view = s_world_map_views[clamp(page, 0, s_world_map_pages_count - 1)];
	return view + s_world_map_scroll * view.size();
}

// Normalized position on the continuous retail map of a point in a page's view
static float2 worldMapGlobalPos(int page, float2 norm_pos) {
	const FRect &view = s_world_map_views[clamp(page, 0, s_world_map_pages_count - 1)];
	return view.min() + view.size() * vclamp(norm_pos, float2(0.0f), float2(1.0f));
}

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

// World map screen = back/WorldMap.zar (800x600) at native size (scaled down only on smaller
// screens). Frame pixels: map viewport (25,15)-(630,580), counter strip + hour dial top right,
// black info pane (652,123)-(787,370), plain brass below it for FreeFT's page / mode buttons.
static FRect worldMapPanelRect(float2 vp_size) {
	float s = min(1.0f, min(vp_size.x / 800.0f, vp_size.y / 600.0f));
	float2 size(800.0f * s, 600.0f * s);
	float2 tl = vfloor((vp_size - size) * 0.5f);
	return FRect(tl, tl + size);
}

static FRect worldMapFramePx(const FRect &panel, float x0, float y0, float x1, float y1) {
	float s = panel.width() / 800.0f;
	return FRect(panel.x() + x0 * s, panel.y() + y0 * s, panel.x() + x1 * s, panel.y() + y1 * s);
}

static FRect worldMapAreaRect(const FRect &panel) {
	return worldMapFramePx(panel, 25.0f, 15.0f, 630.0f, 580.0f);
}

static FRect worldMapSideButtonRect(const FRect &panel, int idx) {
	float y = 384.0f + float(idx) * 27.0f;
	return worldMapFramePx(panel, 657.0f, y, 782.0f, y + 24.0f);
}

static FRect worldMapPageButtonRect(const FRect &panel, int page) {
	return worldMapSideButtonRect(panel, page);
}

static FRect worldMapFreeRoamButtonRect(const FRect &panel) {
	return worldMapSideButtonRect(panel, 3);
}

static FRect worldMapRestButtonRect(const FRect &panel) {
	return worldMapSideButtonRect(panel, 4);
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

static FRect charSheetPanelRect(const float2 &vp_size) {
	// Retail (16_mission1_charsheet): CharReview (800x472) unscaled right above the game bar
	float avail_h = max(320.0f, vp_size.y - 128.0f);
	float w = min(vp_size.x, 800.0f);
	float h = min(avail_h, w * (472.0f / 800.0f));
	w = h * (800.0f / 472.0f);
	float2 tl((vp_size.x - w) * 0.5f, (avail_h - h) * 0.5f);
	return FRect(tl, tl + float2(w, h));
}

static FRect charSheetPerksBoxRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * (12.0f / 800.0f), panel.y() + h * (356.0f / 472.0f),
				 panel.x() + w * (290.0f / 800.0f), panel.y() + h * (462.0f / 472.0f));
}

static FRect charSheetPerkPrevRect(const FRect &panel) {
	FRect perks_box = charSheetPerksBoxRect(panel);
	float nav_h = 18.0f;
	float nav_y = perks_box.ey() - nav_h - 2.0f;
	return FRect(float2(perks_box.x() + 4.0f, nav_y),
				 float2(perks_box.x() + 68.0f, nav_y + nav_h));
}

static FRect charSheetPerkNextRect(const FRect &panel) {
	FRect perks_box = charSheetPerksBoxRect(panel);
	float nav_h = 18.0f;
	float nav_y = perks_box.ey() - nav_h - 2.0f;
	return FRect(float2(perks_box.ex() - 68.0f, nav_y),
				 float2(perks_box.ex() - 4.0f, nav_y + nav_h));
}

static FRect charSheetPerkRowRect(const FRect &panel, int idx) {
	FRect perks_box = charSheetPerksBoxRect(panel);
	float top_y = perks_box.y() + 18.0f;
	float bot_y = charSheetPerkPrevRect(panel).y() - 2.0f;
	float avail = max(48.0f, bot_y - top_y);
	constexpr int perks_per_page = 4;
	float step = avail / float(perks_per_page);
	float row_h = max(14.0f, step - 2.0f);
	float y = top_y + float(idx) * step;
	return FRect(float2(perks_box.x() + 4.0f, y), float2(perks_box.ex() - 4.0f, y + row_h));
}

static FRect charSheetTabRect(const FRect &panel, int tab_idx) {
	float w = panel.width(), h = panel.height();
	float x0 = panel.x() + w * (12.0f / 800.0f);
	float x1 = panel.x() + w * (290.0f / 800.0f);
	float tab_w = (x1 - x0) / 3.0f;
	float y0 = panel.y() + h * (332.0f / 472.0f);
	float y1 = panel.y() + h * (354.0f / 472.0f);
	float tx = x0 + float(tab_idx) * tab_w;
	return FRect(tx, y0, tx + tab_w - 2.0f, y1);
}

static FRect charSheetDoneBtnRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * (322.0f / 800.0f), panel.y() + h * (434.0f / 472.0f),
				 panel.x() + w * (452.0f / 800.0f), panel.y() + h * (462.0f / 472.0f));
}

static FRect charSheetCancelBtnRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * (462.0f / 800.0f), panel.y() + h * (434.0f / 472.0f),
				 panel.x() + w * (584.0f / 800.0f), panel.y() + h * (462.0f / 472.0f));
}

static FRect charSheetSkillPlusRect(const FRect &row) {
	float sz = min(14.0f, max(11.0f, row.height() - 2.0f));
	float cy = row.center().y;
	return FRect(row.ex() - sz - 1.0f, cy - sz * 0.5f, row.ex() - 1.0f, cy + sz * 0.5f);
}

static FRect charSheetSkillMinusRect(const FRect &row) {
	float sz = min(14.0f, max(11.0f, row.height() - 2.0f));
	float cy = row.center().y;
	float x1 = row.ex() - sz - 3.0f;
	return FRect(x1 - sz, cy - sz * 0.5f, x1, cy + sz * 0.5f);
}

static FRect skilldexPanelRect(float2 vp_size) {
	float bar_x = floor((vp_size.x - 1024.0f) * 0.5f);
	float h = min(vp_size.y - 144.0f, 440.0f);
	float w = h * (200.0f / 472.0f);
	float px = clamp(bar_x + 842.0f + 60.0f - w, 12.0f, vp_size.x - w - 12.0f);
	float py = vp_size.y - 128.0f - h - 6.0f;
	return FRect(px, py, px + w, py + h);
}

static FRect skilldexCloseBtnRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * (28.0f / 200.0f), panel.y() + h * (406.0f / 472.0f),
				 panel.x() + w * (172.0f / 200.0f), panel.y() + h * (446.0f / 472.0f));
}

static string titleCaseIdentifier(const string &raw) {
	if(raw.empty())
		return "Unknown";
	string out;
	out.reserve(raw.size());
	bool cap = true;
	for(char c : raw) {
		if(c == '_' || c == '-') {
			out.push_back(' ');
			cap = true;
		} else if(std::isspace((unsigned char)c)) {
			out.push_back(' ');
			cap = true;
		} else if(cap) {
			out.push_back((char)std::toupper((unsigned char)c));
			cap = false;
		} else {
			out.push_back(c);
		}
	}
	return out;
}

static string formatActorDisplayName(const Actor *actor) {
	if(!actor)
		return "Unknown";
	string tag_low = actor->tag();
	for(char &c : tag_low)
		c = (char)std::tolower((unsigned char)c);
	string proto_low = actor->proto().id;
	for(char &c : proto_low)
		c = (char)std::tolower((unsigned char)c);
	if(tag_low.starts_with("room1dummy") || tag_low.find("dummy") != string::npos ||
	   proto_low.find("dummy") != string::npos)
		return "Target Dummy";
	return titleCaseIdentifier(actor->proto().id);
}

static const char *formatHealthStatusLabel(HealthStatus status) {
	return describe(status); // retail misc.txt healthStatus0..4
}

static FRect charSheetSquadSlotRect(const FRect &panel, int idx) {
	float w = panel.width(), h = panel.height();
	int col_idx = idx % 2;
	int row_idx = idx / 2;
	float sx = panel.x() + w * ((614.0f + col_idx * 88.0f) / 800.0f);
	float sy = panel.y() + h * ((40.0f + row_idx * 126.0f) / 472.0f);
	return FRect(sx, sy, sx + w * (80.0f / 800.0f), sy + h * (110.0f / 472.0f));
}

static FRect charSheetSkillRowRect(const FRect &panel, int idx, int count) {
	float w = panel.width(), h = panel.height();
	float crt_x = panel.x() + w * (322.0f / 800.0f);
	float crt_ex = panel.x() + w * (586.0f / 800.0f);
	float crt_y = panel.y() + h * (64.0f / 472.0f);
	float crt_ey = panel.y() + h * (246.0f / 472.0f);
	int half = (max(1, count) + 1) / 2;
	int col = idx / half;
	int row = idx % half;
	float col_w = (crt_ex - crt_x) * 0.5f;
	float row_h = (crt_ey - crt_y) / float(max(1, half));
	float rx = crt_x + col * col_w + 2.0f;
	float ry = crt_y + row * row_h;
	return FRect(rx, ry, rx + col_w - 4.0f, ry + max(14.0f, row_h - 1.0f));
}

static FRect hudCrtRect(float2 vp_size) {
	float bar_x = floor((vp_size.x - 1024.0f) * 0.5f);
	float bar_y = vp_size.y - 128.0f;
	return FRect(bar_x + 126.0f, bar_y + 18.0f, bar_x + 336.0f, bar_y + 110.0f);
}

static FRect hudRadarToggleRect(float2 vp_size) {
	float bar_x = floor((vp_size.x - 1024.0f) * 0.5f);
	float bar_y = vp_size.y - 128.0f;
	return FRect(bar_x + 340.0f, bar_y + 42.0f, bar_x + 378.0f, bar_y + 72.0f);
}

static FRect hudRadarZoomInRect(const FRect &crt) {
	return FRect(crt.ex() - 20.0f, crt.y() + 4.0f, crt.ex() - 4.0f, crt.y() + 20.0f);
}

static FRect hudRadarZoomOutRect(const FRect &crt) {
	return FRect(crt.ex() - 20.0f, crt.y() + 22.0f, crt.ex() - 4.0f, crt.y() + 38.0f);
}

// Retail squad tabs (btn/squad_Up / squad_Dn, 80x30) sit in the recessed slot along the top of
// the game bar: six tabs fill bar x 347..839 (retail shot 12_mission1_live at 800x600).
static FRect squadTabRect(float2 vp_size, int idx) {
	float bar_x = floor((vp_size.x - 1024.0f) * 0.5f);
	float bar_y = vp_size.y - 128.0f;
	constexpr float tab_w = 80.0f;
	constexpr float tab_h = 30.0f;
	constexpr float step = 82.0f;
	float x = bar_x + 347.0f + float(idx) * step;
	float y = bar_y - 2.0f;
	return FRect(x, y, x + tab_w, y + tab_h);
}

static FRect squadAllTabRect(float2 vp_size, int pc_count) {
	// FreeFT extra (command the whole squad): next free place in the slot
	FRect r = squadTabRect(vp_size, pc_count);
	return FRect(r.x(), r.y(), r.x() + 54.0f, r.ey());
}

static FRect pipboyPanelRect(float2 vp_size) {
	// Retail: back/Pipboy (800x472) sits right above the 128-px game bar, unscaled at 800x600
	float avail_h = max(320.0f, vp_size.y - 128.0f);
	float w = min(vp_size.x, 800.0f);
	float h = min(avail_h, w * (472.0f / 800.0f));
	w = h * (800.0f / 472.0f);
	float2 tl((vp_size.x - w) * 0.5f, (avail_h - h) * 0.5f);
	return FRect(tl, tl + float2(w, h));
}

static FRect pipboyButtonRect(const FRect &panel, int idx) {
	float w = panel.width(), h = panel.height();
	// Retail shot 11_mission1_briefing: btn/small plates (125x24) at x 21, y 322 + 30 * idx
	float by = panel.y() + h * ((322.0f + idx * 30.0f) / 472.0f);
	float bx = panel.x() + w * (21.0f / 800.0f);
	float bw = w * (125.0f / 800.0f);
	float bh = h * (24.0f / 472.0f);
	return FRect(bx, by, bx + bw, by + bh);
}

static FRect pipboyCrtRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * 0.285f, panel.y() + h * 0.075f,
				 panel.x() + w * 0.955f, panel.y() + h * 0.905f);
}

// BRIEFINGS text column inside the Pip-Boy CRT (retail: x 280..680, from y 70 at 800x600)
static FRect pipboyBriefingTextRect(const FRect &crt) {
	float sx = crt.width() / 536.0f, sy = crt.height() / 392.0f;
	return FRect(crt.x() + 44.0f * sx, crt.y() + 27.0f * sy, crt.ex() - 64.0f * sx,
				 crt.ey() - 6.0f * sy);
}

static FRect pipboyStartMissionRect(const FRect &crt) {
	float cx = crt.x() + (crt.width() - 18.0f) * 0.5f;
	return FRect(cx - 96.0f, crt.ey() - 32.0f, cx + 96.0f, crt.ey() - 4.0f);
}

// Pip-Boy ARCHIVES: replayable movie rows at the bottom of the CRT (retail Archive Title Key)
static constexpr float s_archive_row_h = 18.0f;
static float pipboyArchiveListHeight(int count) {
	return count > 0 ? 24.0f + count * s_archive_row_h : 0.0f;
}
static FRect pipboyArchiveRowRect(const FRect &crt, int idx, int count) {
	float top = crt.ey() - pipboyArchiveListHeight(count) + 20.0f;
	return FRect(crt.x() + 14.0f, top + idx * s_archive_row_h, crt.ex() - 24.0f,
				 top + (idx + 1) * s_archive_row_h);
}

static FRect crtScrollUpBtnRect(const FRect &crt) {
	return FRect(crt.ex() - 16.0f, crt.y() + 6.0f, crt.ex() - 3.0f, crt.y() + 20.0f);
}

static FRect crtScrollDownBtnRect(const FRect &crt) {
	return FRect(crt.ex() - 16.0f, crt.ey() - 20.0f, crt.ex() - 3.0f, crt.ey() - 6.0f);
}

static FRect tutorialPanelRect(float2 vp_size, float aspect = 400.0f / 472.0f) {
	float avail_h = max(320.0f, vp_size.y - 132.0f);
	float h = min(avail_h - 16.0f, 456.0f);
	float w = h * aspect;
	float2 tl((vp_size.x - w) * 0.5f, (avail_h - h) * 0.5f);
	return FRect(tl, tl + float2(w, h));
}

static FRect tutorialCrtRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * 0.08f, panel.y() + h * 0.055f,
				 panel.x() + w * 0.91f, panel.y() + h * 0.635f);
}

static FRect tutorialDoneBtnRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * (212.0f / 400.0f), panel.y() + h * (414.0f / 472.0f),
				 panel.x() + w * (368.0f / 400.0f), panel.y() + h * (446.0f / 472.0f));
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
	return float2(map_rect.x() + (n.nx - s_world_map_scroll.x) * map_rect.width(),
				  map_rect.y() + (n.ny - s_world_map_scroll.y) * map_rect.height());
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
	// Retail: locations are uncovered by the bunker "Open Mission" / "Set Mission State"
	// triggers (keys such as mission_name_04, stored as map files); only Brahmin Wood starts
	// visited. Bunker Alpha is kept reachable as the FreeFT campaign hub.
	if(game::retail::startsUnlocked(node.map_file) || mapNamesMatch(node.map_file, "bunker01.xml"))
		return true;
	for(const auto &key : state.unlocked_missions) {
		string map = game::retail::mapForKey(key);
		if(!map.empty() && mapNamesMatch(map, node.map_file))
			return true;
	}
	return false;
}

static void nextUncompletedMissionBriefing(const CampaignState &state, int bunker_tier,
										   string &out_officer, string &out_text) {
	out_officer = bunker_tier >= 3 ? "General Dekker" : "General Barnaky";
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
	// Retail keys.cfg bindings for the actions that have one
	auto retailKey = [](const char *fn) { return retail_keys::keyLabel(fn); };

	struct Spec {
		string label;
		int id;
		bool active;
	};
	vector<Spec> specs = {
		{stdFormat("[%s] Swap (%s)", retailKey("swapHands").c_str(),
				   sec_name.c_str()),
		 0, sec_name != "None"},
		{stdFormat("[%s] Mode (%s)", retailKey("shout/toggleTurnBased").c_str(),
				   combatModeShortName(sp->combatMode())),
		 1, sp->combatMode() != CombatMode::real_time},
		{stdFormat("[%s] Aim (%s)", retailKey("toggleTargettedShot").c_str(), aimZoneName(cur_aim)), 2,
		 cur_aim != 0},
		{stdFormat("[%s] Sneak", retailKey("sneak").c_str()), 3, rpg && rpg->sneaking},
		{stdFormat("[%s] Overwatch", retailKey("sentryOn").c_str()), 4, rpg && rpg->overwatch},
		{stdFormat("[%s] Grenade", keyName("grenade", 'g').c_str()), 5, false},
		{stdFormat("Form (%s)",
				   SinglePlayerMode::formationName(sp->squadFormation())),
		 6, false},
		{stdFormat("[,./] AI (%s)",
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

static string tacticalMapTitle(Str map_name) {
	auto toUpperStr = [](string s) {
		for(char &c : s)
			c = (char)std::toupper((unsigned char)c);
		return s;
	};
	for(int p = 0; p < s_world_map_pages_count; p++) {
		for(int i = 0; i < s_world_map_nodes_per_page; i++) {
			const auto &node = s_world_map_pages[p][i];
			if(mapNamesMatch(map_name, node.map_file))
				return toUpperStr(node.name);
		}
	}
	string stem = mapStem(map_name);
	if(stem == "tut1")
		return "BASIC TRAINING";
	if(stem == "tut2a")
		return "SQUAD COMBAT";
	if(stem == "tut2b")
		return "TACTICAL MANEUVERS";
	if(stem == "tut2c")
		return "COMBINED ARMS";
	return toUpperStr(titleCaseIdentifier(stem));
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
// Retail recruits carry their real rank index (recruit .ent Rank field)
static int recruitMinRankToBrotherhoodIdx(int min_rank_idx) { return min_rank_idx; }

static const char *recruitMinRankName(int min_rank_idx) {
	return game::retail::rankName(min_rank_idx);
}

// Recruiter list: recruits whose pool tag was added by "Modify RecruitPool list" (plus anyone
// already hired), in bos.cam order.
static vector<RetailRecruit> recruiterList(const CampaignState &state) {
	vector<RetailRecruit> out;
	for(const auto &r : BunkerRoster::allRecruits())
		if(state.unlock_all_missions || state.hired_recruits.count(r.name) ||
		   BunkerRoster::isRecruitAvailable(r, state.recruit_pool_tags))
			out.push_back(r);
	return out;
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

Controller::Controller(GfxDevice &gfx_device, PWorld world)
	: m_gfx_device(gfx_device), m_world(world), m_viewer(world), m_view_pos(0, 0),
	  m_last_mouse_pos(-1, -1), m_cursor_mode(CursorMode::move),
	  m_show_cursor_hit_chance(false), m_cursor_hit_chance(0.0f),
	  m_screen_ray(float3(), float3(0, 0, 1)), m_is_exiting(0), m_config("game") {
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
			m_pipboy_is_premission = true;
			showDialogue(
				"Tutorial 1 - Basic Training",
				lookupLocale("MISSION_TUTORIAL1_BRIEF",
							 "Welcome to Brotherhood of Steel Basic Training. Move through the "
							 "training rooms, practice shooting targets, and speak to Paladin "
							 "Ziskele before stepping into the Exit Grid."));
			tryPlayBriefingVoiceover(map_name);
		} else if(map_name == "tut2a.xml") {
			m_pipboy_is_premission = true;
			showDialogue(
				"Tutorial 2A - Squad Combat",
				lookupLocale("MISSION_TUT2A_BRIEF",
							 "Eliminate all hostile targets using your squad. Press 1-6 to select "
							 "squad members, 0 to command all, and P for Tactical Pause."));
			tryPlayBriefingVoiceover(map_name);
		} else if(map_name == "tut2b.xml") {
			m_pipboy_is_premission = true;
			showDialogue(
				"Tutorial 2B - Tactical Maneuvers",
				lookupLocale("MISSION_TUT2B_BRIEF",
							 "Use tactical positioning, stances (Q/A/Z), and squad coordination to "
							 "neutralize all hostiles."));
			tryPlayBriefingVoiceover(map_name);
		} else if(map_name == "tut2c.xml") {
			m_pipboy_is_premission = true;
			showDialogue(
				"Tutorial 2C - Combined Arms",
				lookupLocale("MISSION_TUT2C_BRIEF",
							 "Eliminate all enemy forces to complete tactical training and report "
							 "to Bunker Alpha."));
			tryPlayBriefingVoiceover(map_name);
		} else if(mapStem(map_name).starts_with("mission")) {
			m_pipboy_is_premission = true;
			string title = missionDisplayTitle(map_name);
			string fallback = stdFormat(
				"%s\n\nObjective: Neutralize all hostile forces in the sector and reach the Exit "
				"Grid to return to your Brotherhood Bunker.\n\nControls: [U] Use Stimpak | [P] "
				"Tactical Pause | [F2] Combat Mode | [Y] Aim Zone | [X] Sneak | [W] Overwatch | "
				"[G] Grenade | [E] Interact | [L] Char Sheet | [M] Radar | [F9/F10] Save/Load",
				title.c_str());
			showDialogue(title, lookupLocaleContaining("BRIEF", fallback));
			tryPlayBriefingVoiceover(map_name);
		}
	}
}

Controller::~Controller() {
	m_gfx_device.window_ref->showCursor(true); // hidden while drawRetailPointer is active
	m_video_player.close();
	stopVoiceover();
	stopBackgroundMusic(0.4f);
}

bool Controller::isSimulationPaused() const {
	const auto *sp = singlePlayerMode();
	return m_tactical_pause || m_dialogue_open || m_hub_modal != HubModal::none ||
		   m_video_player.isPlaying() || (sp && (sp->isDebriefPending() || sp->isMissionFailed())) ||
		   (m_hud && (m_hud->selectedLayer() == hud::layer_options ||
					  (sp && m_hud->selectedLayer() == hud::layer_inventory)));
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

void Controller::trySwapActiveWeapon(Actor *actor) {
	if(!actor)
		return;
	auto *sp = singlePlayerMode();
	float swap_ap_cost = 0.0f;
	if(sp) {
		const SoldierRPG *rpg = sp->soldierRPGForEntity(actor->ref());
		CombatMode cm = sp->combatMode();
		// Retail `equip` 2 AP is charged in CTB as well as TB (catalogue row 41).
		if(cm != CombatMode::real_time) {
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
	m_pipboy_is_premission = false;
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
		m_charsheet_tab = 0;
		snapshotCharSheetSkills();
		if(mutatePending())
			openMutateWindow(); // unfinished Mutate! swap (char_loseTrait / char_pickTrait)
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
		s_world_map_scroll = float2();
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
	m_charsheet_has_snapshot = false;
	m_charsheet_alloc_history.clear();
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

void Controller::snapshotCharSheetSkills() {
	m_charsheet_has_snapshot = false;
	m_charsheet_alloc_history.clear();
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	const auto *rpg = asPtr(sp->activeSoldierRPG());
	if(!rpg)
		return;
	static_assert(SoldierRPG::skill_count <= 18, "m_charsheet_saved_skills capacity");
	m_charsheet_saved_soldier = m_pc ? m_pc->character().name() : string("Rex");
	for(int i = 0; i < SoldierRPG::skill_count; i++)
		m_charsheet_saved_skills[i] = rpg->skills[i];
	m_charsheet_saved_sp = rpg->skill_points;
	m_charsheet_has_snapshot = true;
}

void Controller::revertCharSheetSkills() {
	if(!m_charsheet_has_snapshot)
		return;
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	auto *rpg = asPtr(sp->activeSoldierRPG());
	string cur_name = m_pc ? m_pc->character().name() : string("Rex");
	if(!rpg || cur_name != m_charsheet_saved_soldier)
		return;
	for(int i = 0; i < SoldierRPG::skill_count; i++)
		rpg->skills[i] = m_charsheet_saved_skills[i];
	rpg->skill_points = m_charsheet_saved_sp;
	m_charsheet_alloc_history.clear();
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
		const auto recruits = recruiterList(state);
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
		auto stock = BunkerRoster::buildQuartermasterStock(state.quartermaster_tags,
															sp->unlockedQuartermasterItems());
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
			s_world_map_scroll = float2();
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
			FRect panel = worldMapPanelRect(vp_size);
			for(int p = 0; p < s_world_map_pages_count; p++) {
				if(pointInRect(mpos, worldMapPageButtonRect(panel, p))) {
					m_world_map_page = p;
					s_world_map_scroll = float2();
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
					m_free_roam_target = float2(nx, ny) + s_world_map_scroll;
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
	} else if(m_hub_modal == HubModal::skilldex) {
		if(event.keyDown('s') || event.keyDown(InputKey::esc)) {
			closeHubModal();
			return;
		}
		// 8 retail Skilldex active skills matching back/Skilldex.zar (200x472) & 18-skill SoldierRPG
		auto triggerSkilldex = [&](int row_idx) { beginSkilldexSkill(row_idx); };
		for(int i = 0; i < 8; i++) {
			if(event.keyDown('1' + i)) {
				triggerSkilldex(i);
				return;
			}
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = skilldexPanelRect(vp_size);
			float w = panel.width(), h = panel.height();
			if(!pointInRect(mpos, panel) || pointInRect(mpos, skilldexCloseBtnRect(panel))) {
				closeHubModal();
				return;
			}
			for(int i = 0; i < 8; i++) {
				float ry = panel.y() + h * ((84.0f + i * 38.0f) / 472.0f);
				float rh = h * (30.0f / 472.0f);
				FRect row(panel.x() + w * 0.08f, ry, panel.ex() - w * 0.08f, ry + rh);
				if(pointInRect(mpos, row)) {
					triggerSkilldex(i);
					return;
				}
			}
		}
	} else if(m_hub_modal == HubModal::char_sheet) {
		if(event.keyDown('l') || event.keyDown('c')) {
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
			snapshotCharSheetSkills();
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
			int old_val = rpg->skills[idx];
			int old_sp = rpg->skill_points;
			if(sp->spendSkillPoint(soldier_name, idx)) {
				int delta_skill = rpg->skills[idx] - old_val;
				int delta_sp = old_sp - rpg->skill_points;
				if(delta_skill > 0 || delta_sp > 0)
					m_charsheet_alloc_history.push_back({idx, delta_skill, delta_sp});
				m_modal_status = stdFormat("Raised %s by +%d! (%d SP left)",
										   string(rpg->skillName(idx)).c_str(), max(1, delta_skill),
										   rpg->skill_points);
			}
		};
		auto undoOnSkill = [&](int idx) {
			if(!rpg || !m_charsheet_has_snapshot || soldier_name != m_charsheet_saved_soldier)
				return;
			if(idx < 0 || idx >= rpg->skill_count)
				return;
			if(rpg->skills[idx] <= m_charsheet_saved_skills[idx])
				return;
			for(int k = (int)m_charsheet_alloc_history.size() - 1; k >= 0; k--) {
				if(m_charsheet_alloc_history[k].skill_idx == idx) {
					rpg->skills[idx] = max(m_charsheet_saved_skills[idx],
										   rpg->skills[idx] - m_charsheet_alloc_history[k].skill_delta);
					rpg->skill_points += m_charsheet_alloc_history[k].sp_cost;
					m_charsheet_alloc_history.erase(m_charsheet_alloc_history.begin() + k);
					m_modal_status = stdFormat("Undid %s allocation (%d SP left)",
											   string(rpg->skillName(idx)).c_str(),
											   rpg->skill_points);
					return;
				}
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
			if(pname == "Tag!") {
				m_tag_picker_open = true; // char_pickTag picker (controller_retail_ui.cpp)
				return;
			}
			openPerkWindow(pname); // retail Perks.zar screen (controller_retail_screens.cpp)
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
			FRect panel = charSheetPanelRect(vp_size);
			if(pointInRect(mpos, charSheetCancelBtnRect(panel))) {
				revertCharSheetSkills();
				closeHubModal();
				return;
			}
			if(pointInRect(mpos, charSheetDoneBtnRect(panel))) {
				closeHubModal();
				return;
			}
			for(int t = 0; t < 3; t++) {
				if(pointInRect(mpos, charSheetTabRect(panel, t))) {
					m_charsheet_tab = t;
					return;
				}
			}
			for(int i = 0; i < sp->pcCount() && i < 6; i++) {
				if(pointInRect(mpos, charSheetSquadSlotRect(panel, i))) {
					if(sp->combatMode() == CombatMode::itb && i != sp->activePCIndex()) {
						m_modal_status = "ITB: finish active soldier's turn first";
						return;
					}
					sp->selectPC(i);
					updatePC();
					snapshotCharSheetSkills();
					m_modal_status.clear();
					return;
				}
			}
			if(m_charsheet_tab == 0 && rpg->pending_perk_points > 0) {
				if(pointInRect(mpos, charSheetPerkPrevRect(panel))) {
					m_perk_scroll = max(0, m_perk_scroll - perks_per_page);
					return;
				}
				if(pointInRect(mpos, charSheetPerkNextRect(panel))) {
					m_perk_scroll = min(max_perk_scroll, m_perk_scroll + perks_per_page);
					return;
				}
				int pcount = min(4, max(0, (int)sorted_perks.size() - m_perk_scroll));
				for(int i = 0; i < pcount; i++) {
					if(pointInRect(mpos, charSheetPerkRowRect(panel, i))) {
						pickPerk(m_perk_scroll + i);
						return;
					}
				}
			}
			int count = min(18, (int)rpg->skill_count);
			for(int i = 0; i < count; i++) {
				FRect row = charSheetSkillRowRect(panel, i, count);
				if(pointInRect(mpos, row)) {
					bool can_undo = m_charsheet_has_snapshot &&
									soldier_name == m_charsheet_saved_soldier &&
									rpg->skills[i] > m_charsheet_saved_skills[i];
					if(can_undo && pointInRect(mpos, charSheetSkillMinusRect(row)))
						undoOnSkill(i);
					else
						spendOnSkill(i);
					return;
				}
			}
		}
	} else if(m_hub_modal == HubModal::char_create) {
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
				for(int i = 0; i < rpg->skill_count; i++) {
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
			if(confirmSaveSlotAction('s', m_save_slot_cursor))
				doSaveSlot(m_save_slot_cursor);
			return;
		}
		if(event.keyDown('l') || event.keyDown(InputKey::enter) ||
		   event.keyDown(InputKey::kp_enter)) {
			if(confirmSaveSlotAction('l', m_save_slot_cursor))
				doLoadSlot(m_save_slot_cursor);
			return;
		}
		if(event.keyDown('d')) {
			if(confirmSaveSlotAction('d', m_save_slot_cursor))
				doDeleteSlot(m_save_slot_cursor);
			return;
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = centeredPanelRect(vp_size, 680.0f, 490.0f);
			for(int i = 0; i < 6; i++) {
				FRect row = saveSlotRowRect(panel, i);
				if(pointInRect(mpos, saveSlotSaveBtnRect(row))) {
					if(confirmSaveSlotAction('s', i))
						doSaveSlot(i);
					return;
				}
				if(pointInRect(mpos, saveSlotLoadBtnRect(row))) {
					if(confirmSaveSlotAction('l', i))
						doLoadSlot(i);
					return;
				}
				if(pointInRect(mpos, saveSlotDelBtnRect(row))) {
					if(confirmSaveSlotAction('d', i))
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

	bool exclude_debrief = (upper_needle.find("BRIEF") != string::npos &&
							upper_needle.find("DEBRIEF") == string::npos);

	if(exclude_debrief && m_world) {
		string stem = toLowerCopy(mapStem(m_world->mapName()));
		if(stem.starts_with("mission") && stem.size() > 7) {
			string num = stem.substr(7);
			for(char &c : num)
				c = (char)std::toupper((unsigned char)c);
			vector<string> explicit_keys = {
				"M" + num + "_BRIEF",
				"MISSION_" + num + "_BRIEF",
				"MISSION" + num + "_BRIEF",
				"MIS_" + num + "_BRIEF",
				"MIS" + num + "_BRIEF",
			};
			for(const string &ek : explicit_keys) {
				for(const auto &kv : m_locale_strings) {
					if(kv.second.empty())
						continue;
					string uk = kv.first;
					for(char &c : uk)
						c = (char)std::toupper((unsigned char)c);
					if(uk == ek)
						return kv.second;
				}
				const char *gv = locale::get(ek.c_str(), "");
				if(gv && gv[0] != '\0')
					return string(gv);
			}
		}
	}

	for(const auto &kv : m_locale_strings) {
		if(kv.second.empty())
			continue;
		string upper_key = kv.first;
		for(char &c : upper_key)
			c = (char)std::toupper((unsigned char)c);
		if(exclude_debrief && upper_key.find("DEBRIEF") != string::npos)
			continue;
		if(upper_key.find(upper_needle) != string::npos)
			return kv.second;
	}
	return fallback;
}

static bool isTransientUiToast(const string &text) {
	return text.starts_with("Camera Zoom:") || text.starts_with("Interface:") ||
		   text.starts_with("Selected ") || text.starts_with("Fire Mode:") ||
		   text.starts_with("Aim Zone:") || text.starts_with("HUD ") ||
		   text.starts_with("Fog of War:");
}

static string stripRetailColorTags(const string &in) {
	if(in.find('<') == string::npos)
		return in;
	string out;
	out.reserve(in.size());
	for(size_t i = 0; i < in.size(); ) {
		if(in[i] == '<' && i + 2 < in.size() && (in[i + 1] == 'C' || in[i + 1] == 'c')) {
			size_t close = in.find('>', i + 2);
			if(close != string::npos && close - i <= 8) {
				i = close + 1;
				continue;
			}
		}
		out.push_back(in[i++]);
	}
	return out;
}

void Controller::showHudNotification(string text, float duration, bool log_to_combat) {
	if(text.starts_with("Interface: "))
		return;
	text = stripRetailColorTags(text);
	// Message Flow option: FreeFT's own status messages are classified like retail messages
	if(!text.empty() && log_to_combat && !isTransientUiToast(text) &&
	   combat_text::passesMessageFlow(combat_text::classifyStatusMessage(text),
									  m_config.message_flow)) {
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
		float radius = 22.0f + float(clamp(pe, 1, 10)) * 2.5f;
		float radius_sq = radius * radius;
		FBox abox = a->boundingBox();
		float eye_y = abox.y() + max(2.2f, abox.height() * 0.85f);
		float target_y = (a->stance() == Stance::prone) ? (pos.y + 2.2f) : (pos.y + 5.5f);
		float3 eye(pos.x, eye_y, pos.z);

		int pc_cx = clamp(int(std::floor(pos.x / s_fow_cell_size)), 0, m_fow_w - 1);
		int pc_cz = clamp(int(std::floor(pos.z / s_fow_cell_size)), 0, m_fow_h - 1);
		for(int cz = max(0, pc_cz - 2); cz <= min(m_fow_h - 1, pc_cz + 2); cz++) {
			for(int cx = max(0, pc_cx - 2); cx <= min(m_fow_w - 1, pc_cx + 2); cx++)
				m_fow_grid[size_t(cz) * size_t(m_fow_w) + size_t(cx)] = 2;
		}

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
				if(dist_sq <= 4.0f) {
					cell = 2;
					continue;
				}
				float3 target(wx, target_y, wz);
				float3 ray_start = eye;
				bool blocked = false;
				for(int step = 0; step < 4; step++) {
					Intersection hit = m_world->trace(
						Segment3F(ray_start, target), {Flags::wall_tile | Flags::door, a->ref()});
					if(hit.empty())
						break;
					const Door *door = m_world->refEntity<Door>(hit);
					if(door && door->isOpened()) {
						float3 dir = target - ray_start;
						float seg_len = length(dir);
						if(seg_len <= 0.6f || hit.distance() + 0.6f >= seg_len)
							break;
						ray_start = ray_start + (dir / seg_len) * (hit.distance() + 0.6f);
						continue;
					}
					blocked = true;
					break;
				}
				if(!blocked)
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

	// 1-pass border expansion so interior walls bordering visible rooms show cleanly
	// without FoW quads clipping characters standing next to them.
	vector<uint8_t> prev_grid = m_fow_grid;
	for(int cz = 0; cz < m_fow_h; cz++) {
		for(int cx = 0; cx < m_fow_w; cx++) {
			size_t idx = size_t(cz) * size_t(m_fow_w) + size_t(cx);
			if(prev_grid[idx] == 2)
				continue;
			bool adj_visible = false;
			for(int dz = -1; dz <= 1 && !adj_visible; dz++) {
				int nz = cz + dz;
				if(nz < 0 || nz >= m_fow_h)
					continue;
				for(int dx = -1; dx <= 1; dx++) {
					int nx = cx + dx;
					if(nx < 0 || nx >= m_fow_w)
						continue;
					if(prev_grid[size_t(nz) * size_t(m_fow_w) + size_t(nx)] == 2) {
						adj_visible = true;
						break;
					}
				}
			}
			if(adj_visible)
				m_fow_grid[idx] = 2;
		}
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
		sp->worldFogOfWar().revealAround(worldMapGlobalPos(p, norm_pos), 0.05f, has_scout);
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

static bool containsCIHelper(const string &hay, const char *needle) {
	string h = hay, n = needle;
	for(char &c : h)
		c = (char)std::tolower((unsigned char)c);
	for(char &c : n)
		c = (char)std::tolower((unsigned char)c);
	return h.find(n) != string::npos;
}

bool Controller::isPipBoyDialogue() const {
	if(!m_dialogue_open)
		return false;
	return m_pipboy_is_premission ||
		   containsCIHelper(m_dialogue_title, "pip-boy") ||
		   containsCIHelper(m_dialogue_title, "briefing") ||
		   containsCIHelper(m_dialogue_title, "mission complete");
}

bool Controller::isTutorialDialogue() const {
	if(!m_dialogue_open || isPipBoyDialogue())
		return false;
	return containsCIHelper(m_dialogue_title, "training") ||
		   containsCIHelper(m_dialogue_title, "tutor") ||
		   (m_world && m_world->mapName() && strncmp(m_world->mapName(), "tut", 3) == 0);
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
	if(!containsCIHelper(title, "pip-boy")) {
		if(m_dialogue_history.empty() || m_dialogue_history.back().second != cleaned) {
			m_dialogue_history.push_back({title, cleaned});
			while(m_dialogue_history.size() > 30)
				m_dialogue_history.pop_front();
		}
	}
	m_dialogue_title = std::move(title);
	m_dialogue_text = std::move(cleaned);
	m_dialogue_scroll = 0;
	m_pipboy_tab = 0;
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
	m_pipboy_is_premission = false;
	m_dialogue_open = false;
	stopVoiceover();
}

bool Controller::executeTargetedSkill(int skill_id, Entity *target) {
	auto *sp = singlePlayerMode();
	Actor *actor = getActor();
	if(!sp || !actor || actor->isDead())
		return false;
	if(sp->isEnemyTurn()) {
		showHudNotification("Enemy turn in progress!");
		return false;
	}
	SoldierRPG *rpg = sp->soldierRPGForEntity(actor->ref());
	if(!rpg)
		return false;
	if(rpg->unconscious) {
		showHudNotification("Active soldier is unconscious!");
		return false;
	}

	// Walk into range if target is far away (and not self)
	if(target && target->ref() != actor->ref()) {
		float dist = distance(actor->pos().xz(), target->pos().xz());
		if(dist > 30.0f) {
			m_pending_skill_target_ref = target->ref();
			m_pending_skill_id = skill_id;
			m_world->sendOrder(new MoveOrder(int3(target->pos()), true), m_actor_ref);
			showHudNotification("Moving into range to use skill...");
			return true;
		}
	}

	bool uses_ap = sp->combatMode() != CombatMode::real_time;
	int skill_val = (skill_id >= 0 && skill_id < SoldierRPG::skill_count) ? rpg->skills[skill_id] : 30;
	int chance = clamp(skill_val, 5, 95);

	auto spendSkillAP = [&]() -> bool {
		// Retail ActionTypes table (catalogue §3.2 rows 51-58).
		float cost = float(sp->skillAPCost(skill_id));
		if(uses_ap && !sp->spendAP(cost, false)) {
			string msg = stdFormat("Not enough AP to use skill (%d AP)", int(cost));
			showHudNotification(sp->combatMode() == CombatMode::turn_based ?
									msg + " - Press ENTER to End Turn" :
									msg);
			return false;
		}
		return true;
	};

	if(skill_id == 6) { // FIRST AID
		Actor *tgt_actor = dynamic_cast<Actor *>(target);
		if(!tgt_actor || tgt_actor->isDead()) {
			showHudNotification("First Aid must be used on a living character.");
			return false;
		}
		int max_hp = sp->soldierMaxHPForEntity(tgt_actor->ref());
		if(max_hp <= 0)
			max_hp = int(tgt_actor->proto().actor->hit_points);
		if(tgt_actor->hitPoints() >= max_hp) {
			showHudNotification("Target is already at full health."); // log_healDoesntNeed
			return false;
		}
		// Retail (reason.txt log_healBandaged / log_healRequiresFirstAid, Manual: "A First Aid
		// kit is required"): no cooldown, but a kit use per attempt and a Bandaged limit.
		SoldierRPG *tgt_rpg = sp->soldierRPGForEntity(tgt_actor->ref());
		if(tgt_rpg && tgt_rpg->bandaged) {
			showHudNotification("Target is fully Bandaged.");
			return false;
		}
		if(rpg->first_aid_kit_uses <= 0 &&
		   actor->inventory().find(Item(findProto("first_aid_kit", ProtoId::other))) == -1) {
			showHudNotification("Requires a First Aid item.");
			return false;
		}
		if(!spendSkillAP())
			return false;
		sp->consumeSkillKitUse(actor, *rpg, skill_id);
		if((rand() % 100) < chance) {
			// Heal amount undocumented in retail data (catalogue row 191 ❓); FreeFT formula.
			int raw_heal = 8 + skill_val / 4 + (rand() % 7);
			// Healer: "+4-10 HP per level" (gui/pip/healer.txt)
			for(int r = 0; r < game::retailPerkRank(*rpg, "Healer"); r++)
				raw_heal += 4 + rand() % 7;
			int delta = min(raw_heal, max_hp - int(tgt_actor->hitPoints()));
			tgt_actor->adjustHitPoints(delta);
			if(tgt_rpg)
				tgt_rpg->bandaged = true;
			sp->awardXP(15, "First Aid");
			showHudNotification(stdFormat("First Aid succeeded: healed +%d HP.", delta));
		} else {
			showHudNotification("First Aid failed to heal the target.");
		}
		return true;
	}

	if(skill_id == 7) { // DOCTOR
		Actor *tgt_actor = dynamic_cast<Actor *>(target);
		if(!tgt_actor || tgt_actor->isDead()) {
			showHudNotification("Doctor must be used on a living character.");
			return false;
		}
		int max_hp = sp->soldierMaxHPForEntity(tgt_actor->ref());
		if(max_hp <= 0)
			max_hp = int(tgt_actor->proto().actor->hit_points);
		SoldierRPG *trpg = sp->soldierRPGForEntity(tgt_actor->ref());
		bool needs_hp = tgt_actor->hitPoints() < max_hp;
		bool needs_limb = trpg && (trpg->crippled_arm || trpg->crippled_leg || trpg->injuries);
		bool needs_poison = trpg && trpg->poison > 0;
		if(!needs_hp && !needs_limb && !needs_poison) {
			showHudNotification("Target does not require medical treatment.");
			return false;
		}
		// Retail: "A Doctor's Bag is required" (log_healRequiresDoctor); no cooldown.
		if(rpg->doctors_bag_uses <= 0 &&
		   actor->inventory().find(Item(findProto("doctors_bag", ProtoId::other))) == -1) {
			showHudNotification("Requires a Doctor item.");
			return false;
		}
		if(!spendSkillAP())
			return false;
		sp->consumeSkillKitUse(actor, *rpg, skill_id);
		if((rand() % 100) < chance) {
			int delta = 0;
			if(needs_hp) {
				int raw_heal = 16 + skill_val / 3 + (rand() % 11);
				for(int r = 0; r < game::retailPerkRank(*rpg, "Healer"); r++)
					raw_heal += 4 + rand() % 7; // Healer
				delta = min(raw_heal, max_hp - int(tgt_actor->hitPoints()));
				tgt_actor->adjustHitPoints(delta);
			}
			bool cured_limb = false;
			if(trpg && (trpg->crippled_arm || trpg->crippled_leg || trpg->injuries)) {
				trpg->crippled_arm = false;
				trpg->crippled_leg = false;
				trpg->injuries = 0;
				cured_limb = true;
			}
			if(trpg && trpg->poison > 0)
				trpg->poison = max(0, trpg->poison - 15);
			sp->awardXP(25, "Doctor");
			if(cured_limb && delta > 0)
				showHudNotification(
					stdFormat("Doctor succeeded: +%d HP and cured crippled limbs.", delta));
			else if(cured_limb)
				showHudNotification("Doctor succeeded: crippled limbs treated.");
			else
				showHudNotification(stdFormat("Doctor succeeded: healed +%d HP.", delta));
		} else {
			showHudNotification("Doctor treatment failed.");
		}
		return true;
	}

	if(skill_id == 9) { // LOCKPICK
		if(!spendSkillAP())
			return false;
		if(Door *door = dynamic_cast<Door *>(target)) {
			if(!door->isLocked()) {
				showHudNotification("Door is not locked.");
			} else if((rand() % 100) < clamp(skill_val - door->lockDifficulty(), 5, 95)) {
				door->setLocked(false);
				door->interact(actor);
				sp->awardXP(25, "Lockpick");
				showHudNotification("Lockpick succeeded: door unlocked!");
			} else {
				showHudNotification("Failed to pick the door lock.");
			}
			return true;
		}
		if(Container *cont = dynamic_cast<Container *>(target)) {
			if(!cont->isLocked()) {
				showHudNotification("Container is not locked.");
			} else if((rand() % 100) < clamp(skill_val - cont->lockDifficulty(), 5, 95)) {
				cont->setLocked(false);
				cont->open();
				sp->awardXP(25, "Lockpick");
				showHudNotification("Lockpick succeeded: container unlocked!");
			} else {
				showHudNotification("Failed to pick the container lock.");
			}
			return true;
		}
		if(!sp->disarmOrInteract())
			showHudNotification("Lockpick requires a locked door or container.");
		return true;
	}

	if(skill_id == 10) { // STEAL
		if(!spendSkillAP())
			return false;
		sp->tryStealNearby();
		return true;
	}

	if(skill_id == 11) { // TRAPS
		if(!spendSkillAP())
			return false;
		if(!sp->disarmNearbyTrap())
			showHudNotification("No detectable trap in range.");
		return true;
	}

	if(skill_id == 12) { // SCIENCE
		if(!spendSkillAP())
			return false;
		if(sp->sabotageNearbyObjective() || sp->toggleNearbySwitch())
			return true;
		if((rand() % 100) < chance)
			showHudNotification("Science scan complete: no active terminal nearby.");
		else
			showHudNotification("Science check failed.");
		return true;
	}

	if(skill_id == 13) { // REPAIR
		if(!spendSkillAP())
			return false;
		if(sp->repairCampaignVehicle()) {
			showHudNotification("Repair succeeded: vehicle hull restored.");
			return true;
		}
		if(!sp->disarmOrInteract()) {
			if((rand() % 100) < chance)
				showHudNotification("Repair check: target requires no mechanical repair.");
			else
				showHudNotification("Repair failed.");
		}
		return true;
	}

	return false;
}

void Controller::handleSpeechTag(const string &tag) {
	if(tag == "OPEN_WORLD_MAP") {
		openHubModal(HubModal::world_map);
		return;
	}
	if(tag == "MISSION_COMPLETE" && SinglePlayerMode::isTutorialMap(m_world->mapName())) {
		showDialogue(tacticalMapTitle(m_world->mapName()), "Tutorial complete.");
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
		// Retail: mission26 triggers pick the ending (end_A..end_D movie) and go to the Win
		// Screen; there is no ending choice.
		auto *sp = singlePlayerMode();
		char ending = sp ? sp->retailEnding() : 0;
		showDialogue(ending ? stdFormat("VICTORY (Ending %c)", ending) : string("VICTORY"),
					 "The Brotherhood of Steel campaign is complete.");
		return;
	}
	Str map_name = m_world->mapName();
	if(map_name == "tut1.xml") {
		// Tutorial step voice-over (Tuto1_Tutor_1_*.mp3)
		static const pair<const char *, const char *> s_tut1_vo[] = {
			{"Room1Dummy2", "TUTO1_TUTOR_1_C"}, {"Room2", "TUTO1_TUTOR_1_E"},
			{"Room3", "TUTO1_TUTOR_1_G"},		{"Room4", "TUTO1_TUTOR_1_I"},
			{"SneakZone", "TUTO1_TUTOR_1_M"},	{"BOSElder", "TUTO1_TUTOR_1_Q"}};
		bool played = false;
		for(auto [step_tag, vo_key] : s_tut1_vo)
			if(tag == step_tag)
				played = playKeyVoiceover(vo_key);
		if(!played && m_locale_strings.count(tag))
			playKeyVoiceover(tag);
	}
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
		playKeyVoiceover(key);
		showDialogue("Mission Complete", text);
	} else if(m_locale_strings.count(tag)) {
		playKeyVoiceover(tag);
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

	if(m_video_player.isPlaying()) {
		if(event.keyDown(InputKey::esc) || event.keyDown(InputKey::space) ||
		   event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
		   event.mouseButtonDown(InputButton::left)) {
			m_video_player.close();
		}
		return;
	}

	if(handleWarningBoxInput(event) || handleGameSetupInput(event) || handleTargetWindowInput(event) ||
	   handleTagPickerInput(event) || handlePerkWindowInput(event))
		return;

	if(auto *sp = singlePlayerMode(); sp && sp->isMissionFailed()) {
		// Retail Tough Guy has no permadeath: failure offers the normal retry/bunker choice
		auto retryMission = [&]() {
			sp->dismissMissionFail();
			m_requested_map = string(m_world->mapName());
		};
		auto returnToBunker = [&]() {
			sp->dismissMissionFail();
			if(SinglePlayerMode::isTutorialMap(m_world->mapName())) {
				m_is_exiting = 1; // standalone tutorial: back to the main menu
				return;
			}
			string bunker = SinglePlayerMode::nextCampaignMap(m_world->mapName());
			if(!bunker.starts_with("bunker") || !mapFileExists(bunker))
				bunker = "bunker01.xml";
			m_requested_map = std::move(bunker);
		};
		if(event.keyDown('r') || event.keyDown(InputKey::enter) ||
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
		if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
		   event.keyDown(InputKey::space) || event.keyDown(InputKey::esc) ||
		   event.mouseButtonDown(InputButton::left)) {
			sp->dismissDebrief();
		}
		return;
	}

	if(m_dialogue_open) {
		if(event.keyDown(InputKey::up) || event.mouseWheel() > 0) {
			m_dialogue_scroll = max(0, m_dialogue_scroll - 2);
			return;
		}
		if(event.keyDown(InputKey::down) || event.mouseWheel() < 0) {
			m_dialogue_scroll += 2;
			return;
		}
		if(isPipBoyDialogue()) {
			if(event.keyDown(InputKey::esc)) {
				dismissDialogue();
				return;
			}
			if((m_pipboy_is_premission || !m_dialogue_launch_map.empty()) &&
			   (event.keyDown('l') || event.keyDown('L') || event.keyDown(InputKey::enter) ||
				event.keyDown(InputKey::kp_enter))) {
				if(!m_dialogue_launch_map.empty()) {
					m_requested_map = m_dialogue_launch_map;
					m_dialogue_launch_map.clear();
					m_hub_modal = HubModal::none;
				}
				dismissDialogue();
				return;
			}
			if(event.mouseButtonDown(InputButton::left)) {
				float2 vp_size = float2(m_gfx_device.window_ref->size());
				float2 mpos = float2(event.mousePos());
				FRect panel = pipboyPanelRect(vp_size);
				for(int i = 0; i < 5; i++) {
					if(pointInRect(mpos, pipboyButtonRect(panel, i))) {
						if(i < 4) {
							m_pipboy_tab = i;
							m_dialogue_scroll = 0;
						} else {
							dismissDialogue();
						}
						return;
					}
				}
				FRect crt = pipboyCrtRect(panel);
				FRect scroll_crt = m_pipboy_tab == 0 ? pipboyBriefingTextRect(crt) : crt;
				if(pointInRect(mpos, crtScrollUpBtnRect(scroll_crt))) {
					m_dialogue_scroll = max(0, m_dialogue_scroll - 3);
					return;
				}
				if(pointInRect(mpos, crtScrollDownBtnRect(scroll_crt))) {
					m_dialogue_scroll += 3;
					return;
				}
				if(m_pipboy_tab == 2 && handlePipboyBriefingMapClick(crt, mpos))
					return;
				if(m_pipboy_tab == 3 && singlePlayerMode()) {
					auto movies = archiveMovies();
					for(int i = 0; i < (int)movies.size(); i++)
						if(pointInRect(mpos, pipboyArchiveRowRect(crt, i, (int)movies.size()))) {
							playMovie(movies[i]);
							return;
						}
				}
				if((m_pipboy_is_premission || !m_dialogue_launch_map.empty()) &&
				   m_pipboy_tab == 0 &&
				   pointInRect(mpos, pipboyStartMissionRect(pipboyBriefingTextRect(crt)))) {
					if(!m_dialogue_launch_map.empty()) {
						m_requested_map = m_dialogue_launch_map;
						m_dialogue_launch_map.clear();
						m_hub_modal = HubModal::none;
					}
					dismissDialogue();
					return;
				}
			}
			return;
		}
		if(isTutorialDialogue() && event.mouseButtonDown(InputButton::left)) {
			float2 vp_size = float2(m_gfx_device.window_ref->size());
			float2 mpos = float2(event.mousePos());
			float aspect = 400.0f / 472.0f;
			if(auto tut_tex = res::getGuiTexture("back/Tutor"))
				aspect = float(tut_tex->size2D().x) / max(1.0f, float(tut_tex->size2D().y));
			FRect panel = tutorialPanelRect(vp_size, aspect);
			FRect crt = tutorialCrtRect(panel);
			if(pointInRect(mpos, crtScrollUpBtnRect(crt))) {
				m_dialogue_scroll = max(0, m_dialogue_scroll - 3);
				return;
			}
			if(pointInRect(mpos, crtScrollDownBtnRect(crt))) {
				m_dialogue_scroll += 3;
				return;
			}
			if(pointInRect(mpos, tutorialDoneBtnRect(panel))) {
				dismissDialogue();
				return;
			}
			// Keep tutorial open if clicking inside CRT text area; dismiss otherwise
			if(pointInRect(mpos, crt))
				return;
		}
		if(!m_dialogue_launch_map.empty() &&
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
			if(m_mp_chat_buf == "/setup") {
				openGameSetup(); // MP game setup screen (controller_game_setup.cpp)
			} else if(!m_mp_chat_buf.empty()) {
				// Team: and Say: (whisper) channels go through the server's /t and /w commands
				static const char *const s_prefix[3] = {"", "/t ", "/w "};
				bool command = m_mp_chat_buf[0] == '/';
				if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode))
					dm->sendChatMessage(
						(command ? string() : string(s_prefix[clamp(m_mp_chat_mode, 0, 2)])) +
						m_mp_chat_buf);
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
			if(m_mp_chat_ignore_backtick && (ch == '`' || ch == '\'')) {
				m_mp_chat_ignore_backtick = false;
				return;
			}
			m_mp_chat_ignore_backtick = false;
			if(ch >= 32 && ch < 127 && m_mp_chat_buf.size() < 160)
				m_mp_chat_buf.push_back((char)ch);
			return;
		}
		if(!s_chat_seen_key_char && event.type() == InputEventType::key_down &&
		   event.key() >= 32 && event.key() < 127) {
			int ch = event.key();
			if(m_mp_chat_ignore_backtick && (ch == '`' || ch == '\'')) {
				m_mp_chat_ignore_backtick = false;
				return;
			}
			m_mp_chat_ignore_backtick = false;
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

	if(event.mouseButtonDown(InputButton::left)) {
		bool shift_held =
			event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
		if(handleSquadBarClick(float2(event.mousePos()), false, shift_held) ||
		   handleMinimapClick(float2(event.mousePos())))
			return;
	}
	if(event.mouseButtonDown(InputButton::right)) {
		bool shift_held =
			event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
		if(handleSquadBarClick(float2(event.mousePos()), true, shift_held))
			return;
	}

	if(m_hud->handleInput(event)) {
		m_prefer_burst = m_hud->preferBurst();
		return;
	}

	if(event.mouseButtonPressed(InputButton::middle)) {
		float2 pan_delta = float2(event.mouseMove()) / m_camera_zoom;
		m_view_pos -= int2((int)std::lround(pan_delta.x), (int)std::lround(pan_delta.y));
	}

	bool mouse_over_hud = m_hud->isMouseOver(event);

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

	if(event.type() == InputEventType::key_up &&
	   (event.key() == 'f' || event.key() == 'F'))
		m_formation_key_held = false;
	if(handleRetailHotkey(event))
		return;

	if(event.keyDown(InputKey::esc)) {
		if(m_cursor_mode == CursorMode::skill_target) {
			m_cursor_mode = CursorMode::move;
			m_active_skill_id = -1;
			return;
		}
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
			int reload_ap = 2;
			bool mag_full = false;
			if(!m_pc_controller->canReload(&reload_ap, &mag_full)) {
				showHudNotification(mag_full ? "Magazine is already full." :
											   "No spare ammunition in inventory.");
				return;
			}
			if(auto *sp = singlePlayerMode()) {
				using CM = std::decay_t<decltype(sp->combatMode())>;
				if(sp->combatMode() != CM::real_time && !sp->spendAP(float(reload_ap))) {
					showHudNotification(
						sp->combatMode() == CM::turn_based ?
							stdFormat("Not enough AP to reload (%d AP) - Press ENTER to End Turn",
									  reload_ap) :
							stdFormat("Not enough AP to reload (%d AP)", reload_ap));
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
	else if(event.keyDown('m')) {
		if(isBunkerMap())
			openHubModal(HubModal::world_map);
		else
			m_show_radar_in_crt = !m_show_radar_in_crt;
	}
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
	else if(event.keyDown('c')) {
		if(singlePlayerMode())
			openHubModal(HubModal::char_sheet);
		else
			m_hud->showLayer(hud::layer_character);
	}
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
	else if(event.keyDown('s')) {
		if(singlePlayerMode()) {
			if(m_hub_modal == HubModal::skilldex)
				closeHubModal();
			else
				openHubModal(HubModal::skilldex);
		} else {
			m_hud->showLayer(hud::layer_stats);
		}
	}
	else if(event.keyDown('q') || event.keyDown('a') || event.keyDown('z')) {
		Stance target_stance = event.keyDown('q') ? Stance::stand :
							   event.keyDown('a') ? Stance::crouch :
													Stance::prone;
		if(enemy_turn) {
			showHudNotification("Enemy turn in progress!");
		} else if(pc_unconscious) {
			showHudNotification("Active soldier is unconscious!");
		} else if(m_pc_controller) {
			if(actor && actor->stance() == target_stance)
				return;
			if(auto *sp = singlePlayerMode()) {
				using CM = std::decay_t<decltype(sp->combatMode())>;
				float stance_ap =
					actor ? SinglePlayerMode::stanceChangeAPCost(actor->stance(), target_stance) : 2.0f;
				if(sp->combatMode() != CM::real_time && !sp->spendAP(stance_ap)) {
					showHudNotification(
						sp->combatMode() == CM::turn_based ?
							stdFormat("Not enough AP to change stance (%.0f AP) - Press ENTER to "
									  "End Turn", stance_ap) :
							stdFormat("Not enough AP to change stance (%.0f AP)", stance_ap));
					return;
				}
			}
			m_pc_controller->setStance(target_stance);
		}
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
	} else if((event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
			   event.keyDown('`') || event.keyDown('\'')) &&
			  !singlePlayerMode()) {
		if(dynamic_cast<DeathMatch *>(m_game_mode)) {
			// Retail keys.cfg: return = shout, <shift>return = teamChat, apostrophe = whisper
			bool shifted =
				event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
			m_mp_chat_mode = event.keyDown('\'') ? 2 : (shifted && !event.keyDown('`')) ? 1 : 0;
			m_mp_chat_open = true;
			m_mp_chat_ignore_backtick = event.keyDown('`') || event.keyDown('\'');
			m_mp_chat_buf.clear();
		}
	} else if(event.keyDown(InputKey::space) || event.keyDown(InputKey::home)) {
		centerCameraOnPC();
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
	} else if(event.keyDown('=') || event.keyDown('+')) {
		m_camera_zoom = clamp(m_camera_zoom + 0.125f, 0.5f, 2.0f);
		showHudNotification(stdFormat("Camera Zoom: %.0f%%", m_camera_zoom * 100.0f), 2.0f, false);
	} else if(event.keyDown('-')) {
		m_camera_zoom = clamp(m_camera_zoom - 0.125f, 0.5f, 2.0f);
		showHudNotification(stdFormat("Camera Zoom: %.0f%%", m_camera_zoom * 100.0f), 2.0f, false);
	}

	if(!mouse_over_hud && event.isMouseOverEvent() && event.mouseWheel() != 0) {
		float delta = event.mouseWheel() > 0 ? 0.125f : -0.125f;
		float prev = m_camera_zoom;
		m_camera_zoom = clamp(m_camera_zoom + delta, 0.5f, 2.0f);
		if(m_camera_zoom != prev)
			showHudNotification(stdFormat("Camera Zoom: %.0f%%", m_camera_zoom * 100.0f), 2.0f,
								false);
	}

	if(m_drag_selecting && (event.isMouseEvent() || event.isMouseOverEvent()))
		m_drag_end = event.mousePos();

	auto fireWeaponAtWorldTarget = [&](Entity *explicit_entity) {
		if(!actor)
			return;
		bool shift_held =
			event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
		bool want_burst = m_prefer_burst || shift_held;
		auto pickAttackMode = [&](const Actor *a) -> Maybe<AttackMode> {
			if(!a || !want_burst)
				return none;
			const Weapon &weapon = a->inventory().weapon();
			if(weapon.proto().attack_modes & AttackMode::burst)
				return AttackMode::burst;
			if(shift_held && weapon.canKick())
				return AttackMode::kick;
			// retail second melee mode (thrust, overload, jab ...) in place of burst
			if(auto alt = weapon.proto().alternateMeleeMode(); alt && m_prefer_burst)
				return *alt;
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
		// Shift + alternate-mode toggle: retail special kick (hip / hook / piercing kick)
		auto kickSpecial = [&](const Actor *a, Maybe<AttackMode> m) {
			return a && m && *m == AttackMode::kick && m_prefer_burst && a->kickWeapon() &&
				   a->kickWeapon()->alternateMeleeMode();
		};
		auto makeAttack = [&](const Actor *a, Maybe<AttackMode> m, auto target) {
			auto *order = new AttackOrder(m, target);
			order->m_kick_special = kickSpecial(a, m);
			return order;
		};

		const Intersection &target_isect = !m_isect.empty() ? m_isect : m_full_isect;
		Entity *entity = explicit_entity ? explicit_entity :
										   (!target_isect.empty() ? m_world->refEntity(target_isect) : nullptr);
		if(!entity && target_isect.empty())
			return;
		if(entity && maybeOpenTargetWindow(entity, event))
			return;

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

		auto *sp = singlePlayerMode();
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
			int out_of_ammo_count = 0;
			int bad_stance_count = 0;
			bool low_ap = false;
			for(int pc_idx : firing_indices) {
				PlayableCharacter *member = sp->pcAt(pc_idx);
				Actor *member_actor =
					member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
				if(!member_actor || member_actor->isDead())
					continue;
				const auto &mw = member_actor->inventory().weapon();
				if(mw.needAmmo() && member_actor->inventory().ammo().count == 0) {
					out_of_ammo_count++;
					continue;
				}
				if(!mw.isDummy() &&
				   !member_actor->proto().canUseWeapon(mw.classId(), member_actor->stance())) {
					bad_stance_count++;
					continue;
				}
				Maybe<AttackMode> member_mode = pickAttackMode(member_actor);
				if(uses_ap) {
					SoldierRPG *mrpg = sp->soldierRPGForEntity(member->entityRef());
					AttackMode eff_mode = resolveAttackMode(member_actor, member_mode);
					float ap_cost =
						float(sp->weaponAPCost(member_actor, eff_mode, sp->aimZone(member_actor),
											   kickSpecial(member_actor, member_mode)));
					if(!mrpg || mrpg->unconscious || mrpg->ap < ap_cost) {
						low_ap = true;
						continue;
					}
					mrpg->ap = max(0.0f, mrpg->ap - ap_cost);
				}
				if(entity)
					m_world->sendOrder(makeAttack(member_actor, member_mode, entity->ref()),
									   member->entityRef());
				else
					m_world->sendOrder(makeAttack(member_actor, member_mode, target_pos),
									   member->entityRef());
				fired_count++;
			}
			if(fired_count == 0) {
				if(low_ap && uses_ap) {
					showHudNotification(
						sp->combatMode() == CM::turn_based ?
							"Not enough AP to attack - Press ENTER to End Turn" :
							"Not enough AP to attack");
				} else if(out_of_ammo_count > 0) {
					showHudNotification("Out of ammo! Press R to reload.");
				} else if(bad_stance_count > 0) {
					showHudNotification("Cannot use weapon in current stance.");
				}
			}
		} else {
			const auto &w = actor->inventory().weapon();
			if(w.needAmmo() && actor->inventory().ammo().count == 0) {
				showHudNotification("Out of ammo! Press R to reload.");
				return;
			}
			if(!w.isDummy() && !actor->proto().canUseWeapon(w.classId(), actor->stance())) {
				showHudNotification("Cannot use weapon in current stance.");
				return;
			}
			int click_ap_cost = 0;
			if(sp) {
				using CM = std::decay_t<decltype(sp->combatMode())>;
				int cur_aim = sp->aimZone(actor);
				m_aim_zone = cur_aim;
				AttackMode eff_mode = resolveAttackMode(actor, mode);
				int ap_cost = sp->weaponAPCost(actor, eff_mode, cur_aim, kickSpecial(actor, mode));
				click_ap_cost = ap_cost;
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
				m_world->sendOrder(makeAttack(actor, mode, entity->ref()), m_actor_ref);
			else
				m_world->sendOrder(makeAttack(actor, mode, target_pos), m_actor_ref);
			// Retail CTB: the soldier keeps attacking as AP refill (FINDINGS §1)
			if(sp && entity && entity->typeId() == EntityId::actor)
				sp->setAutoAttack(m_actor_ref, entity->ref(), mode, kickSpecial(actor, mode),
								  float(click_ap_cost));
		}
	};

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
		m_pending_loot_ref = EntityRef();

		// 1. Skill targeting mode: apply active Skilldex skill to clicked world entity
		if(m_cursor_mode == CursorMode::skill_target) {
			int sid = m_active_skill_id;
			m_cursor_mode = CursorMode::move;
			m_active_skill_id = -1;
			executeTargetedSkill(sid, entity);
			return;
		}

		// 2. Attack cursor mode: fire active weapon at clicked actor or ground position
		if(m_cursor_mode == CursorMode::attack) {
			fireWeaponAtWorldTarget(entity);
			return;
		}

		// 3. Move / Default cursor mode
		// Ctrl+LMB = force move (help.txt / manual p.15): walk to the spot without using the
		// object there (e.g. stop behind a closed door).
		if(entity && (event.pressed(InputModifier::lctrl) || event.pressed(InputModifier::rctrl))) {
			auto *ca = dynamic_cast<Actor *>(entity);
			bool hostile = ca && !ca->isDead() && hostileToSquad(*m_world, ca->factionId());
			if(!hostile) {
				Segment3F ray(m_screen_ray.origin(), m_screen_ray.at(2048.0f));
				Intersection ground = m_viewer.trace(ray, {Flags::walkable_tile, m_actor_ref});
				if(!ground.empty() && ground.isTile()) {
					m_isect = ground;
					entity = nullptr;
				}
			}
		}
		if(entity) {
			auto *clicked_actor = dynamic_cast<Actor *>(entity);
			auto *clicked_turret = dynamic_cast<Turret *>(entity);
			auto *clicked_container = dynamic_cast<Container *>(entity);

			// Retail behavior: left-clicking a living hostile attacks! (neutrals: TALK)
			if(actor &&
			   ((clicked_actor && !clicked_actor->isDead() &&
				 m_world->factionsHostile(0, clicked_actor->factionId())) ||
				(clicked_turret && !clicked_turret->isDead() &&
				 hostileToSquad(*m_world, clicked_turret->factionId())))) {
				fireWeaponAtWorldTarget(entity);
				return;
			}

			// Retail behavior: left-clicking a corpse or container opens loot transfer (walking over if needed)
			if(singlePlayerMode() && actor &&
			   ((clicked_actor && clicked_actor->isDead()) || clicked_container)) {
				float dist = distance(actor->pos().xz(), entity->pos().xz());
				if(dist <= 30.0f) {
					m_loot_target_ref = entity->ref();
					openHubModal(HubModal::loot_transfer);
				} else {
					m_pending_loot_ref = entity->ref();
					m_world->sendOrder(new InteractOrder(entity->ref()), m_actor_ref);
				}
				return;
			}

			if(clicked_actor && !m_world->factionsHostile(0, clicked_actor->factionId()) &&
			   !clicked_actor->isDead() &&
			   !m_game_mode->isValidIndex(m_game_mode->findPC(clicked_actor->ref()))) {
				const string &npc_tag = clicked_actor->tag();
				// Retail: clicking a unit plays its bound Click Speech node, which the bunker
				// triggers test with "Speech Occured" (e.g. Barnaky_Z00_W moves the squad to the
				// next bunker).
				string click_speech, click_text;
				if(auto *sp = singlePlayerMode(); sp && !npc_tag.empty()) {
					click_speech = trySpeechForActor(sp->triggerVM(), npc_tag);
					if(!click_speech.empty()) {
						sp->triggerVM().noteSpeechOccurred(click_speech);
						click_text = lookupLocale(click_speech, "");
						string stem = toLowerCopy(mapStem(m_world->mapName()));
						if(click_text.empty() && stem.starts_with("bunker") && stem.size() >= 8)
							click_text = lookupLocale("B" + stem.substr(6, 2) + "_" + click_speech, "");
					}
				}
				if(npc_tag == "Recruits") {
					openHubModal(HubModal::recruit);
				} else if(npc_tag == "Octavius" || npc_tag == "Kerr" ||
						  npc_tag == "IncMerchant" || npc_tag.starts_with("QM")) {
					openHubModal(HubModal::merchant);
				} else if(npc_tag == "Celsius" || npc_tag == "Timothy" ||
						  npc_tag == "Patches" || npc_tag.starts_with("Med")) {
					triggerBunkerMedic();
				} else if(npc_tag == "Barnaky" || npc_tag == "GenDekker") {
					if(!click_text.empty())
						showDialogue(npc_tag == "Barnaky" ? "General Barnaky" : "General Dekker",
									 click_text);
					else
						triggerBunkerBriefing();
				} else if(npc_tag == "Smith" || npc_tag.starts_with("Mech")) {
					openHubModal(HubModal::mechanic);
				} else if(m_world->mapName() == "tut1.xml") {
					string text = lookupLocale("TUTO1_TUTOR_1_Q", "");
					playKeyVoiceover("TUTO1_TUTOR_1_Q");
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
						if(!vm_speech.empty()) {
							// Retail speech node -> Mxx_<NPC>_xxx(_W) line key + VO
							string key = resolveSpeechNodeKey(vm_speech);
							speech_text = lookupLocale(key, key == vm_speech ? vm_speech : "");
							if(!speech_text.empty())
								playKeyVoiceover(key);
						}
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
			// Game option RUN MODE (Always Walk / Smart Run / Always Run); Shift inverts it
			bool run = false;
			if(actor) {
				bool shift_held =
					event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
				bool base_run = m_config.run_mode >= 2;
				if(m_config.run_mode == 1) { // "Run only when standing and not sneaking."
					const SoldierRPG *rpg =
						singlePlayerMode() ? singlePlayerMode()->activeSoldierRPG() : nullptr;
					base_run = actor->stance() == Stance::stand && !(rpg && rpg->sneaking);
				}
				run = base_run != shift_held;
			}
			auto *sp = singlePlayerMode();
			bool multi_all = sp && m_command_all_squad && sp->pcCount() > 1;
			bool multi_sel = sp && !multi_all && m_selected_pcs.size() > 1;
			// Manual p.13: in CTB "Walking and Running do not cost Action Points"; movement is
			// charged only in the turn-based modes (catalogue row 9).
			bool uses_ap = sp && (sp->combatMode() == CombatMode::turn_based ||
								  sp->combatMode() == CombatMode::itb);

			// Game option FORMATIONS, inverted while F is held
			bool use_formation = m_config.formations_on != m_formation_key_held;
			if(multi_all && !uses_ap && use_formation) {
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
	} else if(event.mouseButtonDown(InputButton::right) && !mouse_over_hud) {
		// Retail mouse model (help.txt "Right Click: Fire", "Ctrl-Right Click: Force Fire";
		// manual p.15; retail_lab FINDINGS §1): RMB fires at an enemy, Ctrl+RMB force-fires at
		// a neutral or allied character or at the ground. Plain RMB on empty ground does
		// nothing (it does not fire or cycle the cursor). RMB cancels a pending Skilldex skill.
		if(m_cursor_mode == CursorMode::skill_target) {
			m_cursor_mode = CursorMode::move;
			m_active_skill_id = -1;
		} else if(actor && !enemy_turn && !pc_unconscious) {
			bool ctrl_held =
				event.pressed(InputModifier::lctrl) || event.pressed(InputModifier::rctrl);
			Entity *entity = !m_isect.empty() ? m_world->refEntity(m_isect) : nullptr;
			auto *ent_actor = dynamic_cast<Actor *>(entity);
			auto *ent_turret = dynamic_cast<Turret *>(entity);
			bool hostile = (ent_actor && !ent_actor->isDead() &&
							hostileToSquad(*m_world, ent_actor->factionId())) ||
						   (ent_turret && !ent_turret->isDead() &&
							hostileToSquad(*m_world, ent_turret->factionId()));
			if(hostile || (ctrl_held && entity && (ent_actor || ent_turret))) {
				fireWeaponAtWorldTarget(entity);
			} else if(ctrl_held) {
				Segment3F ray(m_screen_ray.origin(), m_screen_ray.at(2048.0f));
				Intersection ground = m_viewer.trace(ray, {Flags::walkable_tile, m_actor_ref});
				if(!ground.empty()) {
					Intersection saved_isect = m_isect, saved_full = m_full_isect;
					m_isect = m_full_isect = ground;
					fireWeaponAtWorldTarget(nullptr);
					m_isect = saved_isect;
					m_full_isect = saved_full;
				}
			}
		}
	}
}

void Controller::update(double time_diff) {
	updatePC();
	updateRetailCombatText(time_diff);
	updateGameSetup();
	if(m_hub_modal == HubModal::world_map && !m_travel_active)
		updateWorldMapScroll(time_diff);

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

	if(auto *sp_gui = singlePlayerMode()) {
		// Feeds the retail "Gui Open" trigger condition (tut1 Loot / Char / Inv screens)
		string gui, other;
		if(m_hub_modal == HubModal::loot_transfer) {
			gui = "Loot";
			if(auto *cont = m_world->refEntity<Container>(m_loot_target_ref))
				other = cont->tag();
			else if(auto *dead = m_world->refEntity<Actor>(m_loot_target_ref))
				other = dead->tag();
		} else if(m_hub_modal == HubModal::char_sheet ||
				  (m_hud && m_hud->selectedLayer() == hud::layer_character)) {
			gui = "Char";
		} else if(m_hud && m_hud->selectedLayer() == hud::layer_inventory) {
			gui = "Inv";
		}
		sp_gui->setOpenGui(std::move(gui), std::move(other));
	}

	if(actor && actor->isDead())
		actor = nullptr;

	if(!singlePlayerMode() && !m_mp_camera_centered && actor) {
		m_view_pos = int2(worldToScreen(actor->pos())) - resolution / 2;
		m_mp_camera_centered = true;
	}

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

	// Standalone retail tutorials: once finished (and the dialogues are closed), back to the menu
	if(auto *sp = singlePlayerMode(); sp && !m_is_exiting && sp->returnToMenuRequested() &&
	   !m_dialogue_open && !sp->isDebriefPending() && m_hub_modal == HubModal::none &&
	   !m_video_player.isPlaying())
		m_is_exiting = 1;

	if(!m_is_exiting) {
		for(auto event : m_gfx_device.window_ref->inputEvents())
			onInput(event);
		if(!m_is_exiting && m_hud->exitRequested()) {
			// Manual p.23: EXIT TO MAIN must be confirmed (WarningBox, menu_quit text)
			int req = m_hud->exitRequested();
			m_hud->clearExitRequest();
			openWarningBox(locale::get("menu_quit", "Are you sure you want to quit?"),
						   [this, req]() { m_is_exiting = req; });
		}
	}

	if(auto *sp = singlePlayerMode(); sp && sp->hasPendingCameraTarget()) {
		float3 cam_target = sp->consumePendingCameraTarget();
		m_view_pos = int2(worldToScreen(cam_target)) - resolution / 2;
	}

	// Smooth camera panning with Arrow keys or screen-edge cursor when no modal/dialogue is active
	{
		bool can_pan = !m_video_player.isPlaying() && m_hub_modal == HubModal::none &&
					   !m_dialogue_open && !m_mp_chat_open && !m_game_setup.open;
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
				float pan_speed = 650.0f * clamp(m_config.scroll_speed, 0.25f, 4.0f);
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
	} else if(const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode)) {
		// MP line of sight: squad / team shared vision or off (catalogue §6.3)
		vector<EntityRef> vision;
		bool limited = dm->visionRefs(vision);
		m_viewer.setSeeAll(!limited);
		if(limited && !vision.empty())
			trySetSpectators(m_viewer, vision);
	}

	if(m_video_player.isPlaying())
		m_video_player.update(time_diff);
	updateMediaQueues();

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
	// Retail Turn Based (Off/Individual/Squad) and Fast Turn Based game options.
	if(auto *sp_opts = singlePlayerMode(); sp_opts && m_config.turn_based_mode != m_applied_tb_mode) {
		m_applied_tb_mode = m_config.turn_based_mode;
		sp_opts->setTurnBasedOptions(m_config.turn_based_mode, m_config.fast_turn_based);
	} else if(sp_opts && sp_opts->fastTurnBased() != m_config.fast_turn_based) {
		sp_opts->setTurnBasedOptions(sp_opts->turnBasedPreference(), m_config.fast_turn_based);
	}

	// Dynamic lighting & spatial ambient emitter update
	{
		float dt = float(min(time_diff, 0.1));
		if(singlePlayerMode())
			m_lighting.setTimeOfDay(SinglePlayerMode::campaignState().campaign_hours);
		else if(const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode))
			m_lighting.setTimeOfDay(dm->lightingHour()); // net.timeOfDay (§6.3)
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
							for(int i = 0; i < rpg->skill_count; i++) {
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
			m_free_roam_pos.x = clamp(m_free_roam_pos.x, 0.05f + s_world_map_scroll.x,
									  0.75f + s_world_map_scroll.x);
			m_free_roam_pos.y = clamp(m_free_roam_pos.y, 0.08f + s_world_map_scroll.y,
									  0.92f + s_world_map_scroll.y);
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
								for(int i = 0; i < rpg->skill_count; i++) {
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

	m_hud->setTooltipsSuppressed(m_dialogue_open || m_hub_modal != HubModal::none ||
								 m_hud->selectedLayer() != hud::layer_none);
	m_hud->update(time_diff);
	if(m_hud->consumeCenterCameraRequest())
		centerCameraOnPC();
	if(m_hud->consumeCharSheetRequest() && singlePlayerMode()) {
		if(m_hub_modal == HubModal::char_sheet)
			closeHubModal();
		else
			openHubModal(HubModal::char_sheet);
	}
	if(m_hud->consumeSaveGameRequest() && singlePlayerMode())
		openHubModal(HubModal::save_slots);
	if(m_hud->consumeLoadGameRequest() && singlePlayerMode())
		openHubModal(HubModal::save_slots);
	if(m_hud->consumePipboyRequest() && singlePlayerMode()) {
		if(m_dialogue_open) {
			dismissDialogue();
		} else {
			m_pipboy_is_premission = false;
			if(isBunkerMap())
				triggerBunkerBriefing();
			else {
				// Open current mission Pip-Boy briefing / objectives overview
				string title = "PIP-BOY 2000 B.E. - MISSION BRIEFING";
				string body;
				Str map_name = m_world->mapName();
				if(auto *sp = singlePlayerMode()) {
					const auto &objs = sp->scriptObjectives();
					if(!objs.empty()) {
						body += "ACTIVE OBJECTIVES:\n\n";
						for(const auto &o : objs) {
							string label = lookupLocale(o, o);
							body += stdFormat("  - %s\n", label.c_str());
						}
					} else if(map_name == "tut1.xml") {
						body = lookupLocale(
							"MISSION_TUTORIAL1_BRIEF",
							"Paladin Ziskele's Briefing:\n\n"
							"Welcome to Brotherhood of Steel Basic Training, Initiate. Move through "
							"the training rooms, practice movement, stances (Q/A/Z), combat on the "
							"target dummies, and stealth before speaking with Paladin Ziskele and "
							"stepping into the Exit Grid.");
					} else {
						body = lookupLocaleContaining(
							"BRIEF",
							"No active mission objectives recorded.\n\nUse the tactical map or "
							"follow your squad leader's orders.");
					}
				}
				showDialogue(title, body);
			}
		}
		// keys.cfg M = {pipboyMap}: open straight on the MAP tab
		if(m_pending_pipboy_tab >= 0 && m_dialogue_open)
			m_pipboy_tab = m_pending_pipboy_tab;
		m_pending_pipboy_tab = -1;
	}
	if(m_hud->consumeSkilldexRequest() && singlePlayerMode()) {
		if(m_hub_modal == HubModal::skilldex)
			closeHubModal();
		else
			openHubModal(HubModal::skilldex);
	}
	if(m_hud->consumeToggleRadarRequest()) {
		m_show_radar_in_crt = !m_show_radar_in_crt;
	}
	{
		game::Item used_item;
		if(m_hud->consumeUseItemRequest(used_item) && singlePlayerMode()) {
			auto *sp = singlePlayerMode();
			EntityRef pc_ref = m_pc_controller ? m_pc_controller->pc().entityRef() : EntityRef();
			Actor *actor = pc_ref ? m_world->refEntity<Actor>(pc_ref) : nullptr;
			if(actor && !used_item.isDummy()) {
				string iname = used_item.name();
				string low = iname;
				for(char &c : low)
					c = (char)std::tolower((unsigned char)c);
				bool ok = false, handled = false;
				// Retail data-driven items first (timed chems, books, traps)
				ok = sp->useRetailItem(actor, used_item, handled);
				if(handled) {
				} else if(low.find("stimpak") != string::npos || low.find("stimpack") != string::npos)
					ok = sp->useStimpak(actor);
				else
					ok = sp->useUtilityItem(actor);
				if(!ok)
					showHudNotification(stdFormat("Cannot use %s right now.", iname.c_str()), 2.0f, true);
			}
		}
	}
	// Complete walk-then-skill once actor arrives near target entity
	if(m_pending_skill_target_ref && m_hub_modal == HubModal::none && singlePlayerMode()) {
		const Actor *pc_act = m_world->refEntity<Actor>(m_actor_ref);
		Entity *tgt = m_world->refEntity(m_pending_skill_target_ref);
		if(!pc_act || pc_act->isDead() || !tgt) {
			m_pending_skill_target_ref = EntityRef();
			m_pending_skill_id = -1;
		} else if(distance(pc_act->pos().xz(), tgt->pos().xz()) <= 30.0f) {
			int sid = m_pending_skill_id;
			m_pending_skill_target_ref = EntityRef();
			m_pending_skill_id = -1;
			executeTargetedSkill(sid, tgt);
		}
	}
	// Complete walk-then-loot once actor arrives near corpse or container
	if(m_pending_loot_ref && m_hub_modal == HubModal::none && singlePlayerMode()) {
		const Actor *pc_act = m_world->refEntity<Actor>(m_actor_ref);
		const Entity *tgt = m_world->refEntity(m_pending_loot_ref);
		if(!pc_act || pc_act->isDead() || !tgt) {
			m_pending_loot_ref = EntityRef();
		} else if(distance(pc_act->pos().xz(), tgt->pos().xz()) <= 30.0f) {
			m_loot_target_ref = m_pending_loot_ref;
			m_pending_loot_ref = EntityRef();
			openHubModal(HubModal::loot_transfer);
		}
	}
	if(m_hud->consumeSwapHandsRequest() && singlePlayerMode()) {
		if(auto *sp = singlePlayerMode()) {
			if(const auto *pc = sp->pcAt(sp->activePCIndex())) {
				if(Actor *actor = m_world->refEntity<Actor>(pc->entityRef()))
					trySwapActiveWeapon(actor);
			}
		}
	}
	int req_ai_stance = -1;
	if(m_hud->consumeAiStanceRequest(req_ai_stance)) {
		// HUD sentry buttons: 0 = Off, 1 = Defensive, 2 = Aggressive (retail order)
		if(singlePlayerMode())
			retailSetSentry(clamp(req_ai_stance, 0, 2));
	}
	if(m_hud->consumeSentryThresholdRequest() && singlePlayerMode())
		retailCycleSentryThreshold();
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
				toast = "New Objective: " + lookupLocale(key, key);
			} else if(toast.starts_with("Objective Complete: ")) {
				string key = toast.substr(20);
				toast = "Objective Complete: " + lookupLocale(key, key);
			} else if(toast.starts_with("[Radio] ")) {
				size_t colon = toast.rfind(": ");
				if(colon != string::npos && colon + 2 < toast.size()) {
					string key = resolveSpeechNodeKey(toast.substr(colon + 2));
					playKeyVoiceover(key);
					toast = toast.substr(0, colon + 2) + lookupLocale(key, key);
				} else if(toast.find(' ', 8) == string::npos) {
					string key = toast.substr(8);
					playKeyVoiceover(key);
					toast = "[Radio] " + lookupLocale(key, key);
				}
			} else if(toast.find(' ') == string::npos && toast.find('_') != string::npos) {
				string key = resolveSpeechNodeKey(toast);
				playKeyVoiceover(key); // Mxx_SUCCESSx, TUT2x_BEGIN/SUCCESS/FAILURE...
				toast = lookupLocale(key, key);
			}
			showHudNotification(std::move(toast));
		}
		string pending_movie = tryConsumePendingMovie(sp->triggerVM());
		if(!pending_movie.empty())
			playMovie(pending_movie, true);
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

	if(m_hud) {
		m_hud->setTooltipsSuppressed(m_dialogue_open || m_hub_modal != HubModal::none ||
									 m_hud->selectedLayer() != hud::layer_none);
	}

	{
		Entity *target_entity = m_world->refEntity(m_isect);
		Actor *target_actor = dynamic_cast<Actor *>(target_entity);
		Actor *full_actor = dynamic_cast<Actor *>(m_world->refEntity(m_full_isect));
		bool hovering_dead_actor = target_actor && target_actor->isDead();
		Actor *hover_actor =
			hovering_dead_actor ?
				nullptr :
			(target_actor && !target_actor->isDead() && target_actor->ref() != m_actor_ref) ?
				target_actor :
			(full_actor && !full_actor->isDead() && full_actor->ref() != m_actor_ref) ?
				full_actor :
				nullptr;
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
			if(hover_actor) {
				int cur_aim = m_aim_zone;
				if(const auto *sp = singlePlayerMode())
					cur_aim = sp->aimZone(actor);
				// Same retail roll the attack uses (Actor::retailHitChance, catalogue §3.3).
				bool burst = m_prefer_burst && weapon.hasRangedAttack() &&
							 (weapon.attackModes() & AttackMode::burst);
				hit_chance = actor->retailHitChance(weapon, hover_actor, burst, burst ? 0 : cur_aim);
				if(hit_chance > 0.0f && singlePlayerMode() &&
				   actor->estimateHitChance(weapon, hover_actor) <= 0.0f)
					hit_chance = 0.0f; // line of fire fully blocked
			} else if(!m_isect.empty() && has_ranged_weapon) {
				if(target_entity) {
					hit_chance = actor->estimateHitChance(weapon, target_entity);
				} else {
					FBox bbox = m_viewer.refBBox(m_isect);
					hit_chance = actor->estimateHitChance(weapon, bbox);
				}
				hit_chance = clamp(hit_chance, 0.0f, 0.95f);
			}
		}

		const PlayableCharacter *pc =
			target_actor ? m_game_mode->pc(m_game_mode->findPC(target_actor->ref())) : nullptr;
		const GameModeClient *gm_client = dynamic_cast<const GameModeClient *>(m_game_mode);
		int mp_kills = 0, mp_deaths = 0;
		if(gm_client && target_actor) {
			auto stats = gm_client->stats();
			for(const auto &stat : stats)
				if(stat.client_id == target_actor->clientId()) {
					m_target_info->setStats(stat);
					mp_kills = stat.kills;
					mp_deaths = stat.deaths;
					break;
				}
		}

		bool show_target_info = false;
		bool is_sp_target = singlePlayerMode() != nullptr;
		if(pc && target_actor) {
			auto pc_char = make_shared<Character>(pc->character());
			float max_hp = target_actor->maxHitPoints() > 0 ?
							   float(target_actor->maxHitPoints()) :
							   target_actor->proto().actor->hit_points;
			float hp_frac = max_hp > 0.0f ? float(target_actor->hitPoints()) / max_hp : 0.0f;
			const GameClient *target_client = m_game_mode->client(target_actor->clientId());
			string display_name = is_sp_target ? pc->character().name() :
								  target_client ? target_client->nick_name :
												  formatActorDisplayName(target_actor);
			m_target_info->setCharacter(pc_char);
			if(is_sp_target)
				m_target_info->setStats({target_actor->proto().id, -1, target_actor->armorClass(), 0});
			m_target_info->setHealth(hp_frac);
			m_target_info->setHitChance(hit_chance);
			m_target_info->setName(display_name);

			m_target_tip.name = display_name;
			m_target_tip.health = hp_frac;
			m_target_tip.hit_chance = hit_chance;
			m_target_tip.ac_or_kills = is_sp_target ? target_actor->armorClass() : mp_kills;
			m_target_tip.faction_or_deaths = is_sp_target ? 0 : mp_deaths;
			m_target_tip.is_sp = is_sp_target;
			m_target_tip.character = pc_char;
			show_target_info = true;
		} else if(target_actor && !target_actor->isDead()) {
			string display_name = formatActorDisplayName(target_actor);
			float max_hp = target_actor->maxHitPoints() > 0 ?
							   float(target_actor->maxHitPoints()) :
							   target_actor->proto().actor->hit_points;
			float hp_frac = max_hp > 0.0f ? float(target_actor->hitPoints()) / max_hp : 0.0f;
			int ac = is_sp_target ? target_actor->armorClass() : mp_kills;
			int faction = is_sp_target ? squadRelation(*m_world, target_actor->factionId()) : mp_deaths;
			m_target_info->setCharacter(nullptr);
			m_target_info->setStats({target_actor->proto().id, -1, ac, faction});
			m_target_info->setHealth(hp_frac);
			m_target_info->setHitChance(hit_chance);
			m_target_info->setName(display_name);

			m_target_tip.name = display_name;
			m_target_tip.health = hp_frac;
			m_target_tip.hit_chance = hit_chance;
			m_target_tip.ac_or_kills = ac;
			m_target_tip.faction_or_deaths = faction;
			m_target_tip.is_sp = is_sp_target;
			m_target_tip.character.reset();
			show_target_info = true;
		} else if(target_turret && !target_turret->isDead()) {
			string display_name = titleCaseIdentifier(target_turret->proto().id);
			float max_hp = target_turret->proto().hit_points;
			float hp_frac = max_hp > 0.0f ? float(target_turret->hitPoints()) / max_hp : 0.0f;
			int ac = is_sp_target ? 10 : 0;
			int faction = is_sp_target ? squadRelation(*m_world, target_turret->factionId()) : 0;
			m_target_info->setCharacter(nullptr);
			m_target_info->setStats({target_turret->proto().id, -1, ac, faction});
			m_target_info->setHealth(hp_frac);
			m_target_info->setHitChance(hit_chance);
			m_target_info->setName(display_name);

			m_target_tip.name = display_name;
			m_target_tip.health = hp_frac;
			m_target_tip.hit_chance = hit_chance;
			m_target_tip.ac_or_kills = ac;
			m_target_tip.faction_or_deaths = faction;
			m_target_tip.is_sp = is_sp_target;
			m_target_tip.character.reset();
			show_target_info = true;
		}

		m_target_info->setVisible(show_target_info);

		bool is_hostile_hover = false;
		if(hover_actor) {
			if(singlePlayerMode()) {
				is_hostile_hover = m_world->factionsHostile(0, hover_actor->factionId());
			} else {
				const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode);
				bool same_team = dm && dm->isTeamMode() && actor &&
								 dm->clientTeam(hover_actor->clientId()) ==
									 dm->clientTeam(actor->clientId());
				is_hostile_hover = !same_team;
			}
		}
		bool is_hostile_turret =
			target_turret && !target_turret->isDead() &&
			hostileToSquad(*m_world, target_turret->factionId());
		bool is_destructible = target_entity && (target_entity->flags() & Flags::door);

		bool show_actor_pct =
			actor && hover_actor &&
			(m_cursor_mode == CursorMode::attack ||
			 (m_cursor_mode == CursorMode::move && is_hostile_hover));
		bool show_other_pct =
			actor && has_ranged_weapon &&
			(is_hostile_turret || (m_cursor_mode == CursorMode::attack && is_destructible));

		m_show_cursor_hit_chance = !hovering_dead_actor && (show_actor_pct || show_other_pct);
		m_cursor_hit_chance = m_show_cursor_hit_chance ? clamp(hit_chance, 0.0f, 0.95f) : 0.0f;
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

	scene_renderer.render(canvas);
	drawLightingOverlay(canvas);
	drawFogOfWar(canvas);
	drawWorldOverlays(canvas);
	drawDragSelectionBox(canvas);
	drawCombatPopups(canvas);

	// Squad tabs sit in the slot at the top of the HUD bar, so they go over it
	m_hud->draw(canvas);
	drawSquadBar(canvas);
	drawTargetTooltip(canvas);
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
	drawRetailUiOverlays(canvas);
	m_tactical_cursor_drawn = false;
	drawCursorIndicator(canvas);

	if(m_video_player.isPlaying()) {
		float2 vp_size = float2(viewport.size());
		// Blended: the default material draws alpha colours opaque
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.94f));
		canvas.setMaterial({});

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

	if(!m_main_message.empty()) {
		auto &font = res::getFont("transformers_48");
		FRect rect(float2(0.0f, 58.0f), float2(float(viewport.width()), 116.0f));
		auto text_color = (IColor)mulAlpha(ColorId::white, m_main_message.anim_time);
		auto shadow_color = (IColor)mulAlpha(ColorId::black, m_main_message.anim_time);
		font.draw(canvas, rect, {text_color, shadow_color, HAlign::center}, m_main_message.text());
	}
	drawRetailPointer(canvas);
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
		// Blended: the default material draws alpha colours opaque
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), tint);
		canvas.setMaterial({});
	}
}

hud::TacticalCursor Controller::computeTacticalCursor(string &out_label) const {
	out_label.clear();
	const auto *sp = singlePlayerMode();
	if(sp && sp->isEnemyTurn()) {
		out_label = "ENEMY TURN";
		return hud::TacticalCursor::blocked;
	}

	// Explicit Skill Targeting cursor mode (from Skilldex)
	if(m_cursor_mode == CursorMode::skill_target) {
		switch(m_active_skill_id) {
		case 6:
			out_label = "FIRST AID";
			return hud::TacticalCursor::heal;
		case 7:
			out_label = "DOCTOR";
			return hud::TacticalCursor::heal;
		case 9:
			out_label = "LOCKPICK";
			return hud::TacticalCursor::lockpick;
		case 10:
			out_label = "STEAL";
			return hud::TacticalCursor::steal;
		case 11:
			out_label = "TRAPS";
			return hud::TacticalCursor::traps;
		case 12:
			out_label = "SCIENCE";
			return hud::TacticalCursor::science;
		case 13:
			out_label = "REPAIR";
			return hud::TacticalCursor::repair;
		default:
			out_label = "SKILL";
			return hud::TacticalCursor::science;
		}
	}

	const Actor *pc_actor = m_world->refEntity<Actor>(m_actor_ref);
	const Entity *target_entity = m_isect.empty() ? nullptr : m_world->refEntity(m_isect);
	const Actor *target_actor = dynamic_cast<const Actor *>(target_entity);
	const Turret *target_turret = dynamic_cast<const Turret *>(target_entity);

	// Corpses are always lootable, never shootable (even in explicit Attack mode)
	if(target_actor && target_actor->isDead()) {
		out_label = "LOOT";
		return hud::TacticalCursor::loot;
	}

	// Explicit Attack cursor mode (cycled via RMB)
	if(m_cursor_mode == CursorMode::attack) {
		int cur_aim = sp ? sp->aimZone(pc_actor) : m_aim_zone;
		if(cur_aim != 0)
			return hud::TacticalCursor::aimed;
		if(m_prefer_burst)
			return hud::TacticalCursor::burst;
		return hud::TacticalCursor::attack;
	}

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
		if(!m_world->factionsHostile(0, target_actor->factionId()) && !is_pc) {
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
			// The squad rides in this vehicle: retail vehicleOut cursor (E disembarks)
			out_label = "VEHICLE";
			return hud::TacticalCursor::vehicle_out;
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
		if(sp && (sp->combatMode() == CombatMode::turn_based || sp->combatMode() == CombatMode::itb)) {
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
	if(!enemy_turn && m_cursor_mode == CursorMode::move && !m_show_cursor_hit_chance &&
	   m_isect.empty())
		return;

	float2 center = float2(m_last_mouse_pos);
	string cursor_label;
	hud::TacticalCursor tcur = refineRetailCursor(computeTacticalCursor(cursor_label));
	if(enemy_turn || m_cursor_mode != CursorMode::move || m_isect.isTile() || m_isect.isEntity()) {
		hud::drawTacticalCursor(canvas, center, tcur, cursor_label);
		m_tactical_cursor_drawn = true;
	}

	const Actor *hover_dead_check = m_isect.empty() ? nullptr : m_world->refEntity<Actor>(m_isect);
	if(m_show_cursor_hit_chance && !(hover_dead_check && hover_dead_check->isDead())) {
		auto &font = res::getFont("liberation_16");
		float clamped = clamp(m_cursor_hit_chance, 0.0f, 0.95f);
		int pct_int = clamp((int)std::lround(clamped * 100.0f), 5, 95);
		int cur_aim = m_aim_zone;
		if(const auto *sp = singlePlayerMode())
			cur_aim = sp->aimZone(m_world->refEntity<Actor>(m_actor_ref));
		string pct_text = cur_aim != 0 ?
							  stdFormat("%d%% [%s]", pct_int, aimZoneShort(cur_aim)) :
							  stdFormat("%d%%", pct_int);
		float2 text_size = float2(font.evalExtents(pct_text).size());
		float2 vp_size = float2(canvas.viewport().size());

		float2 badge_pos = center + float2(18.0f, -text_size.y * 0.5f - 2.0f);
		badge_pos.x = clamp(badge_pos.x, 4.0f, max(4.0f, vp_size.x - text_size.x - 10.0f));
		badge_pos.y = clamp(badge_pos.y, 4.0f, max(4.0f, vp_size.y - text_size.y - 6.0f));

		FRect badge_rect(badge_pos - float2(4.0f, 2.0f), badge_pos + text_size + float2(4.0f, 2.0f));
		// Retail red/yellow hit percentage beside attack crosshair
		FColor badge_accent = pct_int >= 50 ? FColor(1.0f, 0.88f, 0.18f, 0.98f) :
											  FColor(1.0f, 0.28f, 0.18f, 0.98f);

		canvas.setMaterial({});
		canvas.addFilledRect(badge_rect, FColor(0.04f, 0.04f, 0.04f, 0.78f));
		canvas.addRect(badge_rect, mulAlpha(badge_accent, 0.82f));
		font.draw(canvas, badge_pos, {(IColor)badge_accent, ColorId::black}, pct_text);
	}

	// Awareness perk: show exact HP and equipped weapon when hovering a hostile Actor
	if(const auto *sp = singlePlayerMode(); sp && sp->hasAwareness() && !m_isect.empty()) {
		const Actor *target_actor = m_world->refEntity<Actor>(m_isect);
		if(target_actor && !target_actor->isDead() &&
		   hostileToSquad(*m_world, target_actor->factionId()) &&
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

void Controller::drawTargetTooltip(Canvas2D &canvas) const {
	if(!m_target_info || m_target_info->alpha() <= 0.01f)
		return;
	if(m_hub_modal != HubModal::none || m_dialogue_open || m_video_player.isPlaying())
		return;

	float a = clamp(m_target_info->alpha(), 0.0f, 1.0f);
	const Font &font = res::getFont("liberation_16");
	HealthStatus health = healthStatusFromHP(m_target_tip.health);
	const char *health_label = formatHealthStatusLabel(health);

	static const EnumMap<HealthStatus, Color> s_health_colors = {
		{ColorId::white, ColorId::green, ColorId::yellow, Color(255, 150, 0), ColorId::red,
		 Color(220, 120, 110)}};

	string line1 = m_target_tip.name;
	string line2, line3;
	Color line3_col;
	if(m_target_tip.is_sp) {
		int hp_pct = (int)std::lround(clamp(m_target_tip.health, 0.0f, 1.0f) * 100.0f);
		line2 = stdFormat("%s (%d%% HP)", health_label, hp_pct);
		int rel = m_target_tip.faction_or_deaths;
		line3 = stdFormat("AC: %d | %s", m_target_tip.ac_or_kills,
						  rel == 0 ? "Friendly" : rel == 2 ? "Neutral" : "Hostile");
		line3_col = (Color)mulAlpha(rel == 0   ? Color(100, 240, 130) :
									rel == 2 ? Color(235, 225, 120) :
											   Color(255, 110, 95),
									a);
	} else {
		line2 = health_label;
		line3 = stdFormat("k/d: %d/%d", m_target_tip.ac_or_kills, m_target_tip.faction_or_deaths);
		line3_col = (Color)mulAlpha(ColorId::white, a);
	}
	string line4 = (m_target_tip.is_sp && health == HealthStatus::dead) ?
					   string("Click to Loot") :
					   stdFormat("Hit chance: %.0f%%", clamp(m_target_tip.hit_chance, 0.0f, 1.0f) * 100.0f);

	PVImageView icon_tex = m_target_tip.character ? m_target_tip.character->icon() : PVImageView();
	float icon_w = icon_tex ? 52.0f : 0.0f;
	float icon_h = 70.0f;
	float pad = 8.0f;
	float max_w = max(max(float(font.evalExtents(line1).width()),
						  float(font.evalExtents(line2).width())),
					  max(float(font.evalExtents(line3).width()),
						  float(font.evalExtents(line4).width())));
	float box_w = max(196.0f, max_w + pad * 2.0f + (icon_tex ? (icon_w + pad) : 0.0f));
	float box_h = 84.0f;

	float2 vp_size = float2(canvas.viewport().size());
	float2 pos = float2(m_last_mouse_pos) - float2(box_w * 0.5f, box_h + 30.0f);
	pos.x = clamp(pos.x, 4.0f, max(4.0f, vp_size.x - box_w - 4.0f));
	if(pos.y < 4.0f)
		pos.y = min(vp_size.y - box_h - 4.0f, float(m_last_mouse_pos.y) + 40.0f);
	FRect box(pos, pos + float2(box_w, box_h));

	canvas.setMaterial({});
	canvas.addFilledRect(box, FColor(0.03f, 0.06f, 0.04f, 0.88f * a));
	canvas.addRect(box, FColor(0.38f, 0.72f, 0.42f, 0.92f * a));

	if(icon_tex) {
		FRect icon_rect(float2(box.ex() - icon_w - pad, box.center().y - icon_h * 0.5f),
						float2(box.ex() - pad, box.center().y + icon_h * 0.5f));
		canvas.setMaterial({icon_tex, (Color)mulAlpha(ColorId::white, a), SimpleBlendingMode::normal});
		canvas.addFilledRect(icon_rect);
		canvas.setMaterial({});
	}

	Color text_col = (Color)mulAlpha(ColorId::white, a);
	Color shadow_col = (Color)mulAlpha(ColorId::black, a);
	Color health_col = (Color)mulAlpha(s_health_colors[health], a);

	float text_x = box.x() + pad;
	float text_ex = box.ex() - pad - (icon_tex ? (icon_w + pad) : 0.0f);
	float row_h = (box_h - 8.0f) * 0.25f;
	FRect row(float2(text_x, box.y() + 4.0f), float2(text_ex, box.y() + 4.0f + row_h));
	float2 step(0.0f, row_h);

	font.draw(canvas, row, {text_col, shadow_col, HAlign::left, VAlign::center}, line1);
	row += step;
	font.draw(canvas, row, {health_col, shadow_col, HAlign::left, VAlign::center}, line2);
	row += step;
	font.draw(canvas, row, {line3_col, shadow_col, HAlign::left, VAlign::center}, line3);
	row += step;
	font.draw(canvas, row, {text_col, shadow_col, HAlign::left, VAlign::center}, line4);
}

bool Controller::handleSquadBarClick(float2 pos, bool right_click, bool shift_held) {
	if(!m_hud || !m_hud->isVisible())
		return false;
	int2 resolution = m_gfx_device.window_ref->size();
	float2 vp_size = float2(resolution);
	auto *sp = singlePlayerMode();
	if(!sp) {
		if(m_actor_ref && pointInRect(pos, squadTabRect(vp_size, 0))) {
			centerCameraOnPC();
			return true;
		}
		return false;
	}
	if(sp->pcCount() <= 0)
		return false;

	int count = min(6, sp->pcCount());

	for(int i = 0; i < count; i++) {
		const PlayableCharacter *member = sp->pcAt(i);
		if(!member)
			continue;
		FRect card = squadTabRect(vp_size, i);
		if(!pointInRect(pos, card))
			continue;

		Actor *member_actor = m_world->refEntity<Actor>(member->entityRef());

		// RMB on squad tab centers camera on that squadmate
		if(right_click) {
			if(member_actor)
				m_view_pos = int2(worldToScreen(member_actor->pos())) - resolution / 2;
			return true;
		}

		// LMB in Skill Target mode with First Aid (6) or Doctor (7) heals that squadmate!
		if(m_cursor_mode == CursorMode::skill_target &&
		   (m_active_skill_id == 6 || m_active_skill_id == 7)) {
			int sid = m_active_skill_id;
			m_cursor_mode = CursorMode::move;
			m_active_skill_id = -1;
			if(member_actor)
				executeTargetedSkill(sid, member_actor);
			return true;
		}

		if(sp->combatMode() == CombatMode::itb && i != sp->activePCIndex()) {
			showHudNotification("ITB: finish active soldier's turn first");
			return true;
		}

		if(shift_held && count > 1) {
			m_command_all_squad = false;
			auto it = std::find(m_selected_pcs.begin(), m_selected_pcs.end(), i);
			if(it != m_selected_pcs.end()) {
				if(m_selected_pcs.size() > 1)
					m_selected_pcs.erase(it);
			} else {
				m_selected_pcs.push_back(i);
			}
			if(!m_selected_pcs.empty()) {
				sp->selectPC(m_selected_pcs[0]);
				updatePC();
			}
			return true;
		}

		sp->selectPC(i);
		updatePC();
		m_command_all_squad = false;
		m_selected_pcs = {i};
		return true;
	}

	if(!right_click && count > 1) {
		FRect all_rect = squadAllTabRect(vp_size, count);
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
					const Actor *act =
						member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
					if(act && !act->isDead())
						m_selected_pcs.push_back(i);
				}
			} else {
				m_selected_pcs.push_back(sp->activePCIndex());
			}
			return true;
		}
	}

	return false;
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
	if(!m_hud || !m_hud->isVisible())
		return false;
	if(m_hub_modal != HubModal::none || m_dialogue_open || m_video_player.isPlaying())
		return false;
	const auto *sp = singlePlayerMode();
	if(sp && (sp->isDebriefPending() || sp->isMissionFailed()))
		return false;

	int2 resolution = m_gfx_device.window_ref->size();
	float2 vp_size = float2(resolution);

	// Radar toggle button next to portrait in bottom HUD bar
	if(pointInRect(pos, hudRadarToggleRect(vp_size))) {
		m_show_radar_in_crt = !m_show_radar_in_crt;
		return true;
	}

	if(!m_show_radar_in_crt)
		return false;

	FRect crt = hudCrtRect(vp_size);
	if(!pointInRect(pos, crt))
		return false;

	if(pointInRect(pos, hudRadarZoomInRect(crt))) {
		m_radar_zoom = clamp(m_radar_zoom * 1.25f, 0.5f, 3.0f);
		return true;
	}
	if(pointInRect(pos, hudRadarZoomOutRect(crt))) {
		m_radar_zoom = clamp(m_radar_zoom / 1.25f, 0.5f, 3.0f);
		return true;
	}

	// Click inside isometric CRT radar to pan camera toward clicked offset
	if(!sp || !sp->isMinimapJammed()) {
		const Actor *a = m_world->refEntity<Actor>(m_actor_ref);
		float3 center_w = a ? a->pos() : float3(0.0f, 0.0f, 0.0f);
		float scale = 1.6f * m_radar_zoom;
		float2 rel = pos - crt.center();
		// Inverse of iso_x = (dx - dz)*scale, iso_y = (dx + dz)*0.5*scale
		float dx_minus_dz = rel.x / max(0.1f, scale);
		float dx_plus_dz = (rel.y * 2.0f) / max(0.1f, scale);
		float dx = 0.5f * (dx_plus_dz + dx_minus_dz);
		float dz = 0.5f * (dx_plus_dz - dx_minus_dz);
		float3 world_pos(center_w.x + dx, center_w.y, center_w.z + dz);
		m_view_pos = int2(worldToScreen(world_pos)) - resolution / 2;
	}
	return true;
}

void Controller::drawSquadBar(Canvas2D &canvas) const {
	if(!m_hud || !m_hud->isVisible())
		return;
	if(m_hub_modal != HubModal::none || m_dialogue_open || m_video_player.isPlaying())
		return;
	const auto *sp = singlePlayerMode();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);

	// One retail tab: squad_Dn (raised) for the active soldier, squad_Up otherwise; yellow name
	// above the green HP bar in the tab's groove.
	auto drawTab = [&](const FRect &card, bool active, Color name_col, const string &name,
					   bool alive, float hp_frac, FColor tint) {
		if(auto tex = res::getGuiTexture(active ? "btn/squad_Dn" : "btn/squad_Up")) {
			canvas.setMaterial({tex, IColor(tint), SimpleBlendingMode::normal});
			canvas.addFilledRect(card);
		} else {
			canvas.setMaterial({});
			canvas.addFilledRect(card, FColor(0.25f, 0.24f, 0.20f, 0.95f));
		}
		canvas.setMaterial({});
		float k = card.height() / 30.0f;
		FRect name_rect(card.x() + 3.0f, card.y() + 1.0f * k, card.ex() - 3.0f, card.y() + 19.0f * k);
		font.draw(canvas, name_rect, {name_col, ColorId::black, HAlign::center, VAlign::center},
				  name);
		if(alive && hp_frac > 0.0f) {
			FRect hp_bg(card.x() + 8.0f, card.y() + 20.0f * k, card.ex() - 8.0f, card.y() + 24.0f * k);
			FColor hp_col = hp_frac > 0.5f	? FColor(0.05f, 0.70f, 0.08f, 1.0f) :
							hp_frac > 0.25f ? FColor(0.90f, 0.75f, 0.15f, 1.0f) :
											  FColor(0.90f, 0.20f, 0.12f, 1.0f);
			canvas.addFilledRect(
				FRect(hp_bg.x(), hp_bg.y(), hp_bg.x() + hp_bg.width() * hp_frac, hp_bg.ey()), hp_col);
		}
	};
	const Color tab_yellow(215, 205, 100), tab_dead(200, 80, 70);

	// Multiplayer: the active MP character's tab
	if(!sp) {
		if(!m_actor_ref)
			return;
		const Actor *mp_actor = m_world->refEntity<Actor>(m_actor_ref);
		if(!mp_actor)
			return;

		bool alive = !mp_actor->isDead();
		int hp = alive ? int(mp_actor->hitPoints()) : 0;
		int max_hp = mp_actor->maxHitPoints() > 0 ?
						 mp_actor->maxHitPoints() :
						 max(1, int(mp_actor->proto().actor->hit_points));
		float hp_frac = alive ? clamp(float(hp) / float(max_hp), 0.0f, 1.0f) : 0.0f;

		FRect card = squadTabRect(vp_size, 0);

		string name;
		if(m_pc && !m_pc->character().name().empty())
			name = m_pc->character().name();
		else if(const GameClient *client = m_game_mode->client(mp_actor->clientId());
				client && !client->nick_name.empty())
			name = client->nick_name;
		else
			name = formatActorDisplayName(mp_actor);
		if(name.size() > 8)
			name = name.substr(0, 8);
		drawTab(card, true, alive ? tab_yellow : tab_dead, name, alive, hp_frac,
				FColor(1.0f, 1.0f, 1.0f, 1.0f));
		return;
	}

	if(sp->pcCount() <= 0)
		return;
	if(sp->isDebriefPending() || sp->isMissionFailed())
		return;

	int count = min(6, sp->pcCount());

	for(int i = 0; i < count; i++) {
		const PlayableCharacter *member = sp->pcAt(i);
		if(!member)
			continue;

		const Actor *member_actor = m_world->refEntity<Actor>(member->entityRef());
		bool alive = member_actor && !member_actor->isDead();
		int hp = alive ? int(member_actor->hitPoints()) : 0;
		int max_hp = alive ? max(1, sp->soldierMaxHPForEntity(member_actor->ref())) : 1;
		float hp_frac = alive ? clamp(float(hp) / float(max_hp), 0.0f, 1.0f) : 0.0f;

		FRect card = squadTabRect(vp_size, i);
		bool hovered = pointInRect(mpos, card);
		bool in_subset = alive && std::find(m_selected_pcs.begin(), m_selected_pcs.end(), i) !=
									  m_selected_pcs.end();
		bool is_active = (i == sp->activePCIndex());
		bool selected = is_active || (m_command_all_squad && alive) || in_subset;

		// FreeFT extras on top of the retail tab: outline for squad subsets / ALL / hover,
		// red tint while a sentry has spotted a target
		FColor tint(1.0f, 1.0f, 1.0f, 1.0f);
		if(alive && squadTabAlertFlash(i))
			tint = FColor(1.0f, 0.45f, 0.40f, 1.0f);
		string name = member->character().name();
		if(name.size() > 8)
			name = name.substr(0, 8);
		Color name_col = !alive ? tab_dead : is_active ? Color(255, 240, 130) : tab_yellow;
		drawTab(card, is_active, name_col, name, alive, hp_frac, tint);
		FColor outline = m_command_all_squad && alive ? FColor(1.0f, 0.85f, 0.25f, 0.9f) :
						 in_subset && !is_active	   ? FColor(0.32f, 0.92f, 0.80f, 0.9f) :
						 hovered					   ? FColor(0.86f, 0.78f, 0.36f, 0.7f) :
														 FColor();
		if(outline.a > 0.0f) {
			canvas.setMaterial({});
			canvas.addRect(card.inset(1.0f), outline);
		}
		(void)selected;
	}

	if(m_config.show_tooltips)
		for(int i = 0; i < count; i++)
			if(FRect card = squadTabRect(vp_size, i); pointInRect(mpos, card)) {
				hud::HudButton::drawTooltipBox(canvas, card, squadTabTooltip(i), 1.0f, 2.0f,
											   vp_size.x - 2.0f);
				break;
			}

	if(count > 1) {
		FRect all_rect = squadAllTabRect(vp_size, count);
		bool hov = pointInRect(mpos, all_rect);
		FColor all_border = m_command_all_squad ? FColor(1.0f, 0.85f, 0.25f, 0.96f) :
							hov					? FColor(0.86f, 0.78f, 0.36f, 0.94f) :
												  FColor(0.42f, 0.38f, 0.28f, 0.88f);
		FColor all_text = m_command_all_squad ? FColor(1.0f, 0.90f, 0.35f, 1.0f) :
												FColor(0.80f, 0.84f, 0.78f, 0.94f);
		if(auto tex = res::getGuiTexture(m_command_all_squad ? "btn/squad_Dn" : "btn/squad_Up")) {
			canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(all_rect);
		}
		canvas.setMaterial({});
		if(hov || m_command_all_squad)
			canvas.addRect(all_rect.inset(1.0f), all_border);
		font.draw(canvas, all_rect,
				  {(IColor)all_text, ColorId::black, HAlign::center, VAlign::center},
				  m_command_all_squad ? "ALL*" : "ALL");
	}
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
	// Top-right 2D minimap removed; retail isometric wireframe radar renders inside the
	// bottom-left HUD CRT bay via drawIsometricRadarInCrt().
	(void)canvas;
}

void Controller::drawIsometricRadarInCrt(Canvas2D &canvas, const FRect &crt) const {
	const auto *sp = singlePlayerMode();
	auto &small_font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	int sx0 = clamp(int(std::floor(crt.x())), 0, int(vp_size.x));
	int sy0 = clamp(int(std::floor(crt.y())), 0, int(vp_size.y));
	int sx1 = clamp(int(std::ceil(crt.ex())), 0, int(vp_size.x));
	int sy1 = clamp(int(std::ceil(crt.ey())), 0, int(vp_size.y));
	if(sx1 <= sx0 || sy1 <= sy0)
		return;

	canvas.setScissorRect(IRect(sx0, sy0, sx1, sy1));
	canvas.setMaterial({});
	canvas.addFilledRect(crt, FColor(0.01f, 0.04f, 0.01f, 0.96f));

	if(sp && sp->isMinimapJammed()) {
		double t = m_world->currentTime();
		for(int b = 0; b < 10; b++) {
			float phase = std::sin(float(t * 9.0 + b * 2.7));
			float alpha = 0.14f + 0.24f * (0.5f + 0.5f * phase);
			float y0 = crt.y() + float(b) * (crt.height() / 10.0f);
			canvas.addFilledRect(FRect(crt.x(), y0 + 1.0f, crt.ex(), y0 + 7.0f),
								 FColor(0.35f, 0.85f, 0.42f, alpha));
		}
		small_font.draw(canvas, crt,
						{Color(255, 110, 80), ColorId::black, HAlign::center, VAlign::center},
						"[SIGNAL JAMMED]");
		canvas.setScissorRect(none);
		return;
	}

	const Actor *active_pc = m_world->refEntity<Actor>(m_actor_ref);
	float3 center_w = active_pc ? active_pc->pos() : float3(0.0f, 0.0f, 0.0f);
	float scale = 1.6f * m_radar_zoom;
	float max_r = 95.0f / max(0.4f, m_radar_zoom);
	float max_r_sq = max_r * max_r;
	float2 crt_center = crt.center();

	auto toRadar = [&](float wx, float wz) -> float2 {
		float dx = wx - center_w.x;
		float dz = wz - center_w.z;
		return float2(crt_center.x + (dx - dz) * scale,
					  crt_center.y + (dx + dz) * 0.5f * scale);
	};

	auto fowStateAt = [&](float wx, float wz) -> uint8_t {
		if(!m_fow_enabled || m_fow_grid.empty() || m_fow_w <= 0 || m_fow_h <= 0)
			return 2;
		int cx = clamp(int(std::floor(wx / s_fow_cell_size)), 0, m_fow_w - 1);
		int cz = clamp(int(std::floor(wz / s_fow_cell_size)), 0, m_fow_h - 1);
		return m_fow_grid[size_t(cz) * size_t(m_fow_w) + size_t(cx)];
	};

	// Subtle isometric gridlines
	FColor grid_col(0.07f, 0.22f, 0.09f, 0.42f);
	for(int g = -3; g <= 3; g++) {
		float off = float(g) * 16.0f;
		canvas.addSegment(toRadar(center_w.x + off, center_w.z - 64.0f),
						  toRadar(center_w.x + off, center_w.z + 64.0f), grid_col);
		canvas.addSegment(toRadar(center_w.x - 64.0f, center_w.z + off),
						  toRadar(center_w.x + 64.0f, center_w.z + off), grid_col);
	}

	// Green isometric wireframe wall segments from TileMap
	FColor wall_col(0.16f, 0.78f, 0.22f, 0.88f);
	int tcount = m_world->tileCount();
	for(int i = 0; i < tcount; i++) {
		const auto *desc = m_world->refTileDesc(i);
		if(!desc || !desc->ptr || !(desc->flags & Flags::wall_tile))
			continue;
		const FBox &bb = desc->bbox;
		float3 c = bb.center();
		float dx = c.x - center_w.x;
		float dz = c.z - center_w.z;
		if(dx * dx + dz * dz > max_r_sq)
			continue;
		if(fowStateAt(c.x, c.z) == 0)
			continue;
		float2 p0, p1;
		if(bb.width() >= bb.depth()) {
			p0 = toRadar(bb.min().x, c.z);
			p1 = toRadar(bb.max().x, c.z);
		} else {
			p0 = toRadar(c.x, bb.min().z);
			p1 = toRadar(c.x, bb.max().z);
		}
		canvas.addSegment(p0, p1, wall_col);
	}

	// Doors & Actors
	for(int n = 0; n < m_world->entityCount(); n++) {
		if(const Door *d = m_world->refEntity<Door>(n)) {
			float3 c = d->boundingBox().center();
			float dx = c.x - center_w.x, dz = c.z - center_w.z;
			if(dx * dx + dz * dz > max_r_sq || fowStateAt(c.x, c.z) == 0)
				continue;
			const FBox &bb = d->boundingBox();
			float2 p0 = toRadar(bb.min().x, bb.min().z);
			float2 p1 = toRadar(bb.max().x, bb.max().z);
			canvas.addSegment(p0, p1,
							  d->isOpened() ? FColor(0.20f, 0.55f, 0.22f, 0.70f) :
											  FColor(0.85f, 0.92f, 0.28f, 0.95f));
		} else if(const Actor *act = m_world->refEntity<Actor>(n)) {
			if(act->isDead())
				continue;
			if(sp) {
				if(m_game_mode->isValidIndex(m_game_mode->findPC(act->ref())))
					continue;
			} else if(act->ref() == m_actor_ref) {
				continue;
			}
			float3 p = act->pos();
			float dx = p.x - center_w.x, dz = p.z - center_w.z;
			if(dx * dx + dz * dz > max_r_sq)
				continue;
			if(sp) {
				if(act->factionId() == 0) {
					canvas.addFilledEllipse(toRadar(p.x, p.z), float2(2.2f, 2.2f),
											FColor(0.25f, 0.90f, 1.0f, 0.95f), 8);
				} else if(fowStateAt(p.x, p.z) == 2) {
					canvas.addFilledEllipse(toRadar(p.x, p.z), float2(2.4f, 2.4f),
											FColor(1.0f, 0.24f, 0.20f, 0.98f), 8);
				}
			} else {
				const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode);
				bool same_team = dm && dm->isTeamMode() && active_pc &&
								 dm->clientTeam(act->clientId()) ==
									 dm->clientTeam(active_pc->clientId());
				canvas.addFilledEllipse(toRadar(p.x, p.z), float2(2.4f, 2.4f),
										same_team ? FColor(0.25f, 0.90f, 1.0f, 0.95f) :
													FColor(1.0f, 0.24f, 0.20f, 0.98f),
										8);
			}
		}
	}

	// Squad PCs (SP) or local active player (MP) on top
	if(sp) {
		for(int i = 0; i < sp->pcCount(); i++) {
			const PlayableCharacter *member = sp->pcAt(i);
			const Actor *act = member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
			if(!act || act->isDead())
				continue;
			float2 pt = toRadar(act->pos().x, act->pos().z);
			canvas.addFilledEllipse(pt, float2(2.8f, 2.8f), FColor(0.35f, 1.0f, 0.42f, 1.0f), 10);
			if(act->ref() == m_actor_ref)
				canvas.addEllipse(pt, float2(4.8f, 4.8f), FColor(1.0f, 0.94f, 0.42f, 0.98f), 12);
		}
	} else if(active_pc && !active_pc->isDead()) {
		float2 pt = toRadar(active_pc->pos().x, active_pc->pos().z);
		canvas.addFilledEllipse(pt, float2(2.8f, 2.8f), FColor(0.35f, 1.0f, 0.42f, 1.0f), 10);
		canvas.addEllipse(pt, float2(4.8f, 4.8f), FColor(1.0f, 0.94f, 0.42f, 0.98f), 12);
	}

	// Compact '+' and '-' zoom buttons in top-right of CRT
	float2 mpos = float2(m_last_mouse_pos);
	FRect zin = hudRadarZoomInRect(crt);
	FRect zout = hudRadarZoomOutRect(crt);
	auto drawZoomBtn = [&](const FRect &r, const char *sym) {
		bool hov = pointInRect(mpos, r);
		canvas.setMaterial({});
		canvas.addFilledRect(r, hov ? FColor(0.12f, 0.30f, 0.14f, 0.95f) :
									  FColor(0.03f, 0.10f, 0.04f, 0.90f));
		canvas.addRect(r, FColor(0.25f, 0.85f, 0.30f, 0.92f));
		small_font.draw(canvas, r,
						{Color(80, 255, 95), ColorId::black, HAlign::center, VAlign::center}, sym);
	};
	drawZoomBtn(zin, "+");
	drawZoomBtn(zout, "-");
	canvas.setScissorRect(none);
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
	if(!m_hud || !m_hud->isVisible())
		return;
	if(m_hub_modal != HubModal::none || m_dialogue_open || m_video_player.isPlaying())
		return;
	const auto *sp = singlePlayerMode();
	if(sp && (sp->isDebriefPending() || sp->isMissionFailed()))
		return;

	float2 vp_size = float2(canvas.viewport().size());
	auto &small_font = res::getFont("liberation_16");

	// Dock inside the curved CRT monitor of retail gui/back/game_bar_long.zar (1024x128)
	FRect crt = hudCrtRect(vp_size);
	if(m_show_radar_in_crt) {
		drawIsometricRadarInCrt(canvas, crt);
		return;
	}

	if(!m_show_combat_log || m_combat_log.empty())
		return;

	float bx = crt.x();
	float by = crt.y();
	float box_w = crt.width();
	float box_h = crt.height();
	float line_h = max(17.0f, float(small_font.lineHeight()));
	int max_visible = max(1, int((box_h - 4.0f) / line_h));

	int sx0 = clamp(int(std::floor(bx)), 0, int(vp_size.x));
	int sy0 = clamp(int(std::floor(by)), 0, int(vp_size.y));
	int sx1 = clamp(int(std::ceil(bx + box_w)), 0, int(vp_size.x));
	int sy1 = clamp(int(std::ceil(by + box_h)), 0, int(vp_size.y));
	if(sx1 <= sx0 || sy1 <= sy0)
		return;

	// Word-wrap all combat log entries into individual display lines (no "..." truncation)
	float max_text_w = box_w - 10.0f;
	struct WrappedLine {
		string text;
		bool is_newest;
	};
	vector<WrappedLine> wrapped_lines;
	int entry_count = (int)m_combat_log.size();
	for(int i = max(0, entry_count - 24); i < entry_count; i++) {
		string raw = m_combat_log[size_t(i)];
		for(char &c : raw) {
			if(c == '\n' || c == '\r' || c == '\t')
				c = ' ';
		}
		string wtext = wrapText(small_font, raw, max_text_w);
		bool newest = (i == entry_count - 1);
		size_t pos = 0;
		while(pos <= wtext.size()) {
			size_t nl = wtext.find('\n', pos);
			string seg = (nl == string::npos) ? wtext.substr(pos) : wtext.substr(pos, nl - pos);
			if(!seg.empty())
				wrapped_lines.push_back({std::move(seg), newest});
			if(nl == string::npos)
				break;
			pos = nl + 1;
		}
	}

	int total = (int)wrapped_lines.size();
	int max_scroll = max(0, total - max_visible);
	int scroll = clamp(m_combat_log_scroll, 0, max_scroll);
	int end_idx = total - scroll;
	int start_idx = max(0, end_idx - max_visible);

	canvas.setScissorRect(IRect(sx0, sy0, sx1, sy1));
	float ty = by + 2.0f;
	for(int i = start_idx; i < end_idx; i++) {
		if(ty + line_h > by + box_h)
			break;
		const auto &wl = wrapped_lines[size_t(i)];
		bool is_newest = (wl.is_newest && scroll == 0);
		FColor col = is_newest ? FColor(0.70f, 1.0f, 0.65f, 0.98f) :
								 FColor(0.42f, 0.76f, 0.44f, 0.85f);
		small_font.draw(canvas, float2(bx + 5.0f, ty), {(IColor)col, ColorId::black}, wl.text);
		ty += line_h;
	}
	canvas.setScissorRect(none);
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

	// gui_text chatWindow_chat / chatWindow_team / chatWindow_whisper
	static const char *const s_labels[3] = {"Shout: ", "Team: ", "Say: "};
	const string label = s_labels[clamp(m_mp_chat_mode, 0, 2)];
	string text = label + m_mp_chat_buf + "_";
	float max_w = bar_w - 16.0f;
	if(float(font.evalExtents(text).width()) > max_w) {
		string visible = m_mp_chat_buf;
		while(visible.size() > 1 &&
			  float(font.evalExtents(label + "..." + visible + "_").width()) > max_w)
			visible.erase(visible.begin());
		text = label + "..." + visible + "_";
	}
	font.draw(canvas, float2(bx + 8.0f, by + 5.0f),
			  {(IColor)FColor(0.88f, 1.0f, 0.86f, 1.0f), ColorId::black}, text);
}

void Controller::drawHudNotification(Canvas2D &canvas) const {
	// Retail Fallout Tactics displays all game notifications inside the bottom-left HUD CRT
	// (drawCombatLog), never as a floating green toast box over the playfield.
	(void)canvas;
}

static void drawRetailPanel(Canvas2D &canvas, const FRect &panel, const char *gui_tex,
							FColor border_col = FColor(0.42f, 0.36f, 0.25f, 0.94f),
							float veil_alpha = 0.34f) {
	bool disallowed = !gui_tex || gui_tex[0] == '\0' ||
					  string(gui_tex) == "back/game_bar_long" ||
					  string(gui_tex) == "back/speech";
	if(auto back = disallowed ? PVImageView() : res::getGuiTexture(gui_tex)) {
		canvas.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(panel);
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		if(veil_alpha > 0.0f)
			canvas.addFilledRect(panel, FColor(0.03f, 0.04f, 0.03f, min(veil_alpha, 0.36f)));
		canvas.addRect(panel, border_col);
	} else {
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(panel, FColor(0.05f, 0.07f, 0.06f, 0.96f));
		canvas.addRect(panel, border_col);
		canvas.addRect(panel.inset(float2(3.0f, 3.0f)), FColor(0.24f, 0.28f, 0.22f, 0.72f));
	}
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

	drawRetailPanel(canvas, box, "back/pause", FColor(0.75f, 0.62f, 0.28f, 0.95f), 0.35f);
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

	drawRetailPanel(canvas, box, "back/other_turn", FColor(0.88f, 0.28f, 0.22f, 0.98f), 0.38f);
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

	// 0c. Ranged weapon fire uses native 3D projectile sprites + dynamic lighting (no 2D debug circles)

	const auto *sp = singlePlayerMode();
	if(sp) {
		// Retail tactical unit foot rings (green for squad, red for visible hostiles, amber for NPCs)
		canvas.setMaterial({});
		float prev_w = canvas.segmentWidth();
		canvas.setSegmentWidth(2.0f * z);
		FRect vp(canvas.viewport());
		EntityRef active_ref = sp->pcAt(sp->activePCIndex()) ?
								   sp->pcAt(sp->activePCIndex())->entityRef() :
								   EntityRef();
		for(int n = 0; n < m_world->entityCount(); n++) {
			const Actor *act = m_world->refEntity<Actor>(n);
			if(!act || act->isDead())
				continue;
			float3 pos = act->pos();
			bool is_pc = false;
			for(int i = 0; i < sp->pcCount(); i++) {
				if(const auto *pc = sp->pcAt(i); pc && pc->entityRef() == act->ref()) {
					is_pc = true;
					break;
				}
			}
			// Hide non-PC rings in fog of war or out of line of sight
			if(!is_pc && m_fow_enabled && m_fow_w > 0 && m_fow_h > 0) {
				int cx = clamp((int)std::floor(pos.x / s_fow_cell_size), 0, m_fow_w - 1);
				int cz = clamp((int)std::floor(pos.z / s_fow_cell_size), 0, m_fow_h - 1);
				if(m_fow_grid[cz * m_fow_w + cx] < 2)
					continue;
				bool seen_by_pc = false;
				for(int i = 0; i < sp->pcCount(); i++) {
					const auto *pc = sp->pcAt(i);
					Actor *pc_act = pc ? m_world->refEntity<Actor>(pc->entityRef()) : nullptr;
					if(pc_act && !pc_act->isDead() && pc_act->canSee(act->ref())) {
						seen_by_pc = true;
						break;
					}
				}
				if(!seen_by_pc)
					continue;
			}
			float2 pt = worldToViewport(pos);
			float rx = 18.0f * z, ry = 10.0f * z;
			if(pt.x + rx < vp.x() || pt.x - rx > vp.ex() || pt.y + ry < vp.y() ||
			   pt.y - ry > vp.ey())
				continue;
			FColor ring_col;
			if(act->ref() == active_ref)
				ring_col = FColor(0.22f, 0.98f, 0.30f, 0.92f);
			else if(is_pc)
				ring_col = FColor(0.18f, 0.72f, 0.24f, 0.75f);
			else if(m_world->factionsHostile(0, act->factionId()))
				ring_col = FColor(0.92f, 0.14f, 0.14f, 0.88f);
			else
				ring_col = FColor(0.85f, 0.78f, 0.25f, 0.65f);
			canvas.addEllipse(pt, float2(rx, ry), ring_col, 24);
		}
		canvas.setSegmentWidth(prev_w);
	}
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

	auto cellAlpha = [&](int x, int z) -> int {
		if(x < 0 || z < 0 || x >= m_fow_w || z >= m_fow_h)
			return 255;
		uint8_t st = m_fow_grid[size_t(z) * size_t(m_fow_w) + size_t(x)];
		return st == 2 ? 0 : (st == 1 ? 110 : 255);
	};
	auto cornerAlpha = [&](int gx, int gz) -> int {
		int sum = cellAlpha(gx - 1, gz - 1) + cellAlpha(gx, gz - 1) +
				  cellAlpha(gx - 1, gz) + cellAlpha(gx, gz);
		return sum / 4;
	};

	for(int cz = cz0; cz <= cz1; cz++) {
		float z0 = float(cz) * s_fow_cell_size;
		float z1 = z0 + s_fow_cell_size;
		for(int cx = cx0; cx <= cx1; cx++) {
			int a0 = cornerAlpha(cx, cz);
			int a1 = cornerAlpha(cx + 1, cz);
			int a2 = cornerAlpha(cx + 1, cz + 1);
			int a3 = cornerAlpha(cx, cz + 1);
			if(a0 == 0 && a1 == 0 && a2 == 0 && a3 == 0)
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

			quad_verts.push_back(p0);
			quad_verts.push_back(p1);
			quad_verts.push_back(p2);
			quad_verts.push_back(p3);
			quad_colors.push_back(IColor(0, 0, 0, a0));
			quad_colors.push_back(IColor(0, 0, 0, a1));
			quad_colors.push_back(IColor(0, 0, 0, a2));
			quad_colors.push_back(IColor(0, 0, 0, a3));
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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.55f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/Pipboy", FColor(0.72f, 0.62f, 0.30f, 0.96f), 0.54f);
	canvas.addRect(inner_panel, FColor(0.38f, 0.55f, 0.36f, 0.50f));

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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.68f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/Error", FColor(0.88f, 0.30f, 0.24f, 0.98f), 0.50f);
	canvas.addRect(inner_panel, FColor(0.75f, 0.52f, 0.24f, 0.50f));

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
	{
		bool is_raw_token = reason.find(' ') == string::npos && reason.find('_') != string::npos;
		if(is_raw_token) {
			for(char c : reason) {
				if(!(std::isupper((unsigned char)c) || std::isdigit((unsigned char)c) || c == '_')) {
					is_raw_token = false;
					break;
				}
			}
		}
		if(is_raw_token) {
			string loc = lookupLocale(reason, "");
			if(!loc.empty() && loc != reason) {
				reason = std::move(loc);
			} else if(reason == "M01_FAILUREA") {
				reason = "You have failed to protect the tribal elders of Brahmin Wood. The "
						 "Brotherhood of Steel cannot tolerate such failure. Return to Bunker "
						 "Alpha or retry the mission.";
			} else {
				reason = "Your squad failed to complete a critical mission objective. Return to "
						 "your Brotherhood Bunker or retry the operation.";
			}
		}
	}
	string wrapped = wrapText(font, reason, panel.width() - 48.0f);
	font.draw(canvas, float2(panel.x() + 24.0f, panel.y() + 64.0f),
			  {(IColor)FColor(0.96f, 0.92f, 0.88f, 1.0f), ColorId::black}, wrapped);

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
	float2 mpos = float2(m_last_mouse_pos);

	bool is_pipboy = isPipBoyDialogue();
	bool is_tutorial = isTutorialDialogue();

	auto drawTriangleArrow = [&](const FRect &box, bool up, bool hovered) {
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(box, hovered ? FColor(0.08f, 0.28f, 0.10f, 0.96f) :
											FColor(0.03f, 0.14f, 0.04f, 0.94f));
		canvas.addRect(box, FColor(0.18f, 0.85f, 0.24f, 0.95f));
		FColor tri_col = hovered ? FColor(0.45f, 1.0f, 0.50f, 1.0f) :
								   FColor(0.20f, 0.94f, 0.28f, 0.98f);
		float cx = box.center().x;
		float top_y = box.y() + 3.0f;
		float bot_y = box.ey() - 3.0f;
		int steps = max(3, int(bot_y - top_y));
		for(int s = 0; s < steps; s++) {
			float t = float(s) / float(max(1, steps - 1));
			float half_w = (up ? t : (1.0f - t)) * (box.width() * 0.34f);
			float y = top_y + float(s);
			canvas.addFilledRect(FRect(cx - half_w, y, cx + half_w + 1.0f, y + 1.0f), tri_col);
		}
		canvas.setMaterial({});
	};

	auto drawScrollableCrtLines = [&](const FRect &crt, const string &text, bool show_start_link,
									  bool always_show_arrows) {
		string wrapped = wrapText(font, text, max(120.0f, crt.width() - 32.0f));
		vector<string> lines;
		size_t pos = 0;
		while(pos <= wrapped.size()) {
			size_t nl = wrapped.find('\n', pos);
			if(nl == string::npos) {
				lines.push_back(wrapped.substr(pos));
				break;
			}
			lines.push_back(wrapped.substr(pos, nl - pos));
			pos = nl + 1;
		}

		float line_h = float(font.lineHeight()) + 2.0f;
		float text_area_h = crt.height() - (show_start_link ? 40.0f : 14.0f);
		int vis_lines = max(1, (int)std::floor(text_area_h / line_h));
		int max_scroll = max(0, (int)lines.size() - vis_lines);
		int scroll = clamp(m_dialogue_scroll, 0, max_scroll);

		canvas.setScissorRect(
			IRect((int)crt.x(), (int)crt.y(), (int)crt.ex(), (int)crt.ey()));
		float y = crt.y() + 8.0f;
		Color phosphor(30, 240, 45);
		for(int i = scroll; i < (int)lines.size() && i < scroll + vis_lines; i++) {
			font.draw(canvas, float2(crt.x() + 10.0f, y), {phosphor, ColorId::black}, lines[i]);
			y += line_h;
		}

		if(show_start_link) {
			FRect link_rect = pipboyStartMissionRect(crt);
			bool lhov = pointInRect(mpos, link_rect);
			const char *link =
				!m_dialogue_launch_map.empty() ? "START MISSION [L]" : "START MISSION";
			float2 lsz = float2(font.evalExtents(link).size());
			float lx = link_rect.center().x - lsz.x * 0.5f;
			float ly = link_rect.center().y - lsz.y * 0.5f;
			Color lcol = lhov ? Color(140, 255, 140) : Color(50, 255, 65);
			font.draw(canvas, float2(lx, ly), {lcol, ColorId::black}, link);
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addSegment(float2(lx, ly + lsz.y + 1.0f), float2(lx + lsz.x, ly + lsz.y + 1.0f),
							  FColor(0.25f, 1.0f, 0.32f, 0.95f));
		}
		canvas.setScissorRect(none);

		// Retail green vertical scrollbar with top/bottom green triangle arrow buttons
		if(max_scroll > 0 || always_show_arrows) {
			FRect up_btn = crtScrollUpBtnRect(crt);
			FRect dn_btn = crtScrollDownBtnRect(crt);
			FRect track(up_btn.x() + 2.0f, up_btn.ey() + 2.0f, up_btn.ex() - 2.0f,
						dn_btn.y() - 2.0f);
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(track, FColor(0.03f, 0.12f, 0.04f, 0.92f));
			canvas.addRect(track, FColor(0.12f, 0.45f, 0.16f, 0.85f));
			if(max_scroll > 0) {
				float thumb_frac = clamp(float(vis_lines) / float(lines.size()), 0.16f, 1.0f);
				float thumb_h = max(12.0f, track.height() * thumb_frac);
				float thumb_y =
					track.y() + (track.height() - thumb_h) * (float(scroll) / float(max_scroll));
				canvas.addFilledRect(FRect(track.x() + 1.0f, thumb_y, track.ex() - 1.0f,
										   thumb_y + thumb_h),
									 FColor(0.18f, 0.92f, 0.24f, 0.95f));
			}
			drawTriangleArrow(up_btn, true, pointInRect(mpos, up_btn));
			drawTriangleArrow(dn_btn, false, pointInRect(mpos, dn_btn));
		}
	};

	if(is_pipboy) {
		if(auto pip_tex = res::getGuiTexture("back/Pipboy")) {
			FRect panel = pipboyPanelRect(vp_size);

			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.50f));
			canvas.setMaterial({pip_tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(panel);

			// Left Pip-Boy 5 metal buttons aligned to back/Pipboy.zar (800x472) lower panel
			static const char *s_pip_labels[5] = {"BRIEFINGS", "DIALOGUE", "MAP", "ARCHIVES", "DONE"};
			const auto &bf = res::getFont("transformers_20");
			for(int i = 0; i < 5; i++) {
				FRect br = pipboyButtonRect(panel, i);
				bool is_active = (i < 4 && i == m_pipboy_tab);
				bool is_hov = pointInRect(mpos, br);
				if(auto bar = res::getGuiTexture("btn/small/1")) {
					canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
					canvas.addFilledRect(br);
				}
				float led_w = br.width() * (27.0f / 125.0f);
				if(auto led = res::getGuiTexture(is_active ? "btn/small/dn" : "btn/small/up")) {
					float led_h = br.height() * (float(led->size2D().y) / 24.0f);
					canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
					canvas.addFilledRect(FRect(br.x(), br.y(), br.x() + led_w, br.y() + led_h));
				}
				canvas.setMaterial({});
				Color col = is_active ? Color(255, 235, 90) :
							is_hov	  ? Color(255, 220, 80) :
										Color(235, 190, 45);
				bf.draw(canvas, FRect(br.x() + led_w + 4.0f, br.y(), br.ex(), br.ey()),
						{col, ColorId::black, HAlign::left, VAlign::center}, s_pip_labels[i]);
			}

			// Green CRT area on right side of Pip-Boy 2000 B.E.
			FRect crt = pipboyCrtRect(panel);
			const auto *sp = singlePlayerMode();

			if(m_pipboy_tab == 0) { // BRIEFINGS
				// Retail shot 11_mission1_briefing: no title line, one blank line between
				// paragraphs, text column x 280..680 / y 70.. with the scroll bar right of it
				string full_text;
				for(char c : m_dialogue_text)
					if(!(c == '\n' && full_text.size() >= 2 && full_text.back() == '\n' &&
						 full_text[full_text.size() - 2] == '\n'))
						full_text += c;
				while(!full_text.empty() && full_text[0] == '\n')
					full_text.erase(0, 1);
				bool show_start = m_pipboy_is_premission || !m_dialogue_launch_map.empty();
				drawScrollableCrtLines(pipboyBriefingTextRect(crt), full_text, show_start, false);
			} else if(m_pipboy_tab == 1) { // DIALOGUE
				string body = "PIP-BOY 2000 B.E. - DIALOGUE & RADIO LOG\n\n";
				bool any = false;
				for(const auto &entry : m_dialogue_history) {
					body += "[" + entry.first + "]\n" + entry.second + "\n\n";
					any = true;
				}
				for(const auto &line : m_combat_log) {
					if(line.starts_with("[Radio]") || line.find(":") != string::npos) {
						body += "> " + line + "\n";
						any = true;
					}
				}
				if(!any)
					body += "No dialogue or radio transmissions recorded yet.";
				drawScrollableCrtLines(crt, body, false, false);
			} else if(m_pipboy_tab == 2 &&
					  drawPipboyBriefingMap(canvas, crt, tacticalMapTitle(m_world->mapName()))) {
				// MAP: retail pre-rendered briefing map with intel markers
			} else if(m_pipboy_tab == 2) { // MAP (no retail briefing map: live FoW map)
				canvas.setScissorRect(
					IRect((int)crt.x(), (int)crt.y(), (int)crt.ex(), (int)crt.ey()));
				canvas.setMaterial({});
				canvas.addFilledRect(crt, FColor(0.01f, 0.05f, 0.02f, 0.96f));
				font.draw(canvas, float2(crt.x() + 10.0f, crt.y() + 6.0f),
						  {Color(50, 245, 65), ColorId::black},
						  stdFormat("TACTICAL MAP - %s", tacticalMapTitle(m_world->mapName()).c_str()));
				font.draw(canvas,
						  FRect(crt.ex() - 62.0f, crt.y() + 5.0f, crt.ex() - 12.0f, crt.y() + 25.0f),
						  {Color(70, 255, 85), ColorId::black, HAlign::right, VAlign::center},
						  "N ^");

				FRect map_box(crt.x() + 12.0f, crt.y() + 28.0f, crt.ex() - 12.0f, crt.ey() - 12.0f);
				canvas.addRect(map_box, FColor(0.18f, 0.65f, 0.24f, 0.85f));
				int2 dims = m_world->tileMap().dimensions();
				if(dims.x > 0 && dims.y > 0) {
					auto toMap = [&](float wx, float wz) -> float2 {
						float nx = clamp(wx / float(dims.x), 0.0f, 1.0f);
						float nz = clamp(wz / float(dims.y), 0.0f, 1.0f);
						return float2(map_box.x() + nx * map_box.width(),
									  map_box.y() + nz * map_box.height());
					};
					// Draw explored FoW terrain cells
					if(m_fow_enabled && !m_fow_grid.empty() && m_fow_w > 0 && m_fow_h > 0) {
						float cw = map_box.width() / float(m_fow_w);
						float ch = map_box.height() / float(m_fow_h);
						for(int cz = 0; cz < m_fow_h; cz++) {
							for(int cx = 0; cx < m_fow_w; cx++) {
								uint8_t st = m_fow_grid[size_t(cz) * size_t(m_fow_w) + size_t(cx)];
								if(st == 0)
									continue;
								FRect cell(map_box.x() + cx * cw, map_box.y() + cz * ch,
										   map_box.x() + (cx + 1) * cw + 0.5f,
										   map_box.y() + (cz + 1) * ch + 0.5f);
								canvas.addFilledRect(cell, st == 2 ? FColor(0.08f, 0.30f, 0.10f, 0.85f) :
																	 FColor(0.04f, 0.16f, 0.05f, 0.75f));
							}
						}
					}
					auto fowAt = [&](float wx, float wz) -> uint8_t {
						if(!m_fow_enabled || m_fow_grid.empty() || m_fow_w <= 0 || m_fow_h <= 0)
							return 2;
						int cx = clamp(int(std::floor(wx / s_fow_cell_size)), 0, m_fow_w - 1);
						int cz = clamp(int(std::floor(wz / s_fow_cell_size)), 0, m_fow_h - 1);
						return m_fow_grid[size_t(cz) * size_t(m_fow_w) + size_t(cx)];
					};
					// Wall tiles in explored terrain
					int tcount = m_world->tileCount();
					for(int i = 0; i < tcount; i++) {
						const auto *desc = m_world->refTileDesc(i);
						if(!desc || !desc->ptr || !(desc->flags & Flags::wall_tile))
							continue;
						float3 c = desc->bbox.center();
						if(fowAt(c.x, c.z) == 0)
							continue;
						float2 pt = toMap(c.x, c.z);
						canvas.addFilledRect(FRect(pt - float2(1.0f, 1.0f), pt + float2(1.5f, 1.5f)),
											 FColor(0.22f, 0.85f, 0.28f, 0.88f));
					}
					// Exit & Objective markers + Actors (masked by FoW for non-squad markers)
					for(int n = 0; n < m_world->entityCount(); n++) {
						if(const Trigger *trig = m_world->refEntity<Trigger>(n);
						   trig && trig->isActive()) {
							auto cid = trig->classId();
							float3 tc = trig->boundingBox().center();
							if(fowAt(tc.x, tc.z) == 0)
								continue;
							if(cid == TriggerClassId::exit_zone) {
								float2 pt = toMap(tc.x, tc.z);
								canvas.addFilledRect(
									FRect(pt - float2(4.0f, 4.0f), pt + float2(4.0f, 4.0f)),
									FColor(0.25f, 1.0f, 0.35f, 0.95f));
							} else if(cid == TriggerClassId::objective_zone) {
								float2 pt = toMap(tc.x, tc.z);
								canvas.addFilledEllipse(pt, float2(4.0f, 4.0f),
														FColor(1.0f, 0.82f, 0.20f, 0.98f), 10);
							}
						} else if(const Actor *act = m_world->refEntity<Actor>(n);
								  act && !act->isDead()) {
							float3 p = act->pos();
							bool is_pc =
								m_game_mode &&
								m_game_mode->isValidIndex(m_game_mode->findPC(act->ref()));
							if(is_pc) {
								float2 pt = toMap(p.x, p.z);
								canvas.addFilledEllipse(pt, float2(3.5f, 3.5f),
														FColor(0.35f, 1.0f, 0.45f, 1.0f), 10);
								if(act->ref() == m_actor_ref)
									canvas.addEllipse(pt, float2(6.0f, 6.0f),
													  FColor(1.0f, 0.94f, 0.40f, 0.98f), 12);
							} else if(act->factionId() == 0) {
								if(fowAt(p.x, p.z) > 0) {
									float2 pt = toMap(p.x, p.z);
									canvas.addFilledEllipse(pt, float2(2.8f, 2.8f),
															FColor(0.25f, 0.92f, 1.0f, 0.95f), 8);
								}
							} else {
								if(fowAt(p.x, p.z) == 2) {
									float2 pt = toMap(p.x, p.z);
									canvas.addFilledEllipse(pt, float2(2.8f, 2.8f),
															FColor(1.0f, 0.25f, 0.20f, 0.98f), 8);
								}
							}
						}
					}
				}
				canvas.setScissorRect(none);
			} else { // ARCHIVES (3)
				string body = "PIP-BOY 2000 B.E. - MISSION ARCHIVES\n\n";
				if(sp) {
					const auto &state = SinglePlayerMode::campaignState();
					body += stdFormat("Brotherhood Rank: %s\nScrip: %d   |   Karma: %d\n\n",
									  sp->brotherhoodRank().c_str(), state.scrip, state.karma);
					body += "ACTIVE OBJECTIVES:\n";
					const auto &objs = sp->scriptObjectives();
					if(objs.empty()) {
						if(string(m_world->mapName()) == "tut1.xml")
							body += "  - Complete Basic Training & report to Paladin Ziskele\n";
						else
							body += "  - Neutralize hostiles & reach the Exit Grid\n";
					} else {
						for(const auto &o : objs)
							body += stdFormat("  - %s\n", lookupLocale(o, o).c_str());
					}
					body += "\nCOMPLETED OPERATIONS:\n";
					if(state.completed_missions.empty()) {
						body += "  (None recorded yet)\n";
					} else {
						for(const auto &cm : state.completed_missions)
							body += stdFormat("  [DONE] %s\n", missionDisplayTitle(cm).c_str());
					}
				}
				vector<string> movies = sp ? archiveMovies() : vector<string>();
				FRect text_crt = crt;
				if(!movies.empty()) {
					int count = (int)movies.size();
					text_crt = FRect(crt.x(), crt.y(), crt.ex(), crt.ey() - pipboyArchiveListHeight(count));
					float hdr_y = crt.ey() - pipboyArchiveListHeight(count);
					canvas.setMaterial({});
					canvas.addSegment(float2(crt.x() + 10.0f, hdr_y + 2.0f),
									  float2(crt.ex() - 22.0f, hdr_y + 2.0f),
									  FColor(0.18f, 0.92f, 0.24f, 0.6f));
					font.draw(canvas, float2(crt.x() + 14.0f, hdr_y + 4.0f),
							  {Color(90, 255, 110), ColorId::black}, "MOVIES (click to replay):");
					for(int i = 0; i < count; i++) {
						FRect row = pipboyArchiveRowRect(crt, i, count);
						bool hov = pointInRect(mpos, row);
						if(hov) {
							canvas.setMaterial({});
							canvas.addFilledRect(row, FColor(0.10f, 0.45f, 0.14f, 0.55f));
						}
						font.draw(canvas, row,
								  {hov ? Color(220, 255, 140) : Color(110, 235, 120), ColorId::black,
								   HAlign::left, VAlign::center},
								  "  > " + movieArchiveTitle(movies[i]));
					}
				}
				drawScrollableCrtLines(text_crt, body, false, false);
			}
			return;
		}
	}

	if(is_tutorial) {
		if(auto tut_tex = res::getGuiTexture("back/Tutor")) {
			float aspect = float(tut_tex->size2D().x) / max(1.0f, float(tut_tex->size2D().y));
			FRect panel = tutorialPanelRect(vp_size, aspect);

			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.35f));
			canvas.setMaterial({tut_tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(panel);

			FRect crt = tutorialCrtRect(panel);
			string full_text = m_dialogue_title + "\n\n" + m_dialogue_text;
			drawScrollableCrtLines(crt, full_text, false, true);

			// Riveted DONE bar at bottom-right matching retail back/Tutor.zar (400x472)
			FRect done_btn = tutorialDoneBtnRect(panel);
			if(auto bar = res::getGuiTexture("btn/big/1")) {
				canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(done_btn);
			}
			float led_w = done_btn.width() * (43.0f / 240.0f);
			if(auto led = res::getGuiTexture("btn/big/Up")) {
				float led_h = done_btn.height() * (float(led->size2D().y) / 40.0f);
				canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(
					FRect(done_btn.x(), done_btn.y(), done_btn.x() + led_w, done_btn.y() + led_h));
			}
			canvas.setMaterial({});
			const auto &bf = res::getFont("transformers_20");
			bf.draw(canvas,
					FRect(done_btn.x() + led_w + 6.0f, done_btn.y(), done_btn.ex(), done_btn.ey()),
					{Color(255, 200, 0), ColorId::black, HAlign::left, VAlign::center}, "DONE");
			return;
		}
	}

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

	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.28f));
	const char *dlg_bg = (panel.height() > panel.width() * 0.75f) ? "back/Tutor" : "back/Menu";
	drawRetailPanel(canvas, panel, dlg_bg, FColor(0.68f, 0.58f, 0.30f, 0.95f), 0.34f);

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
	case HubModal::skilldex:
		drawSkilldexModal(canvas);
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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.52f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/RecruitSingle", FColor(0.72f, 0.60f, 0.28f, 0.96f), 0.56f);

	constexpr int rows_per_page = 6;
	int bunker_tier = clamp(currentBunkerTier(m_world->mapName()) + state.recruit_pool_tier, 1, 5);
	int player_rank = sp->brotherhoodRankIndex();
	const auto recruits = recruiterList(state);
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
		bool bunker_locked = false;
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
		string tag0 = rec.tag_skills[0] < 0 ? string("General") :
												 string(SoldierRPG::skillName(rec.tag_skills[0]));
		string left_text = stdFormat("[%d] %s [%s] - %s (%s)", i + 1, rec.name.c_str(),
									 rec.race.c_str(), tag0.c_str(), cost_str.c_str());
		// Retail recruit portrait (gui/char/CORE_rec_<ent>, 75x100) at the left of the row
		float text_x = row.x() + 12.0f;
		if(!rec.portrait.empty())
			if(auto ptex = res::getGuiTexture("char/" + rec.portrait)) {
				float ph = row.height() - 4.0f, pw = ph * 0.75f;
				FRect pr(row.x() + 3.0f, row.y() + 2.0f, row.x() + 3.0f + pw, row.y() + 2.0f + ph);
				canvas.setMaterial({ptex, locked ? IColor(140, 140, 140) : IColor(ColorId::white),
									SimpleBlendingMode::normal});
				canvas.addFilledRect(pr);
				canvas.setMaterial({});
				text_x = pr.ex() + 8.0f;
			}
		font.draw(canvas, float2(text_x, row.y() + 6.0f),
				  {(IColor)(locked ? FColor(0.60f, 0.62f, 0.60f, 0.90f) :
									 FColor(0.94f, 0.96f, 0.92f, 1.0f)),
				   ColorId::black},
				  left_text);

		string sub_text =
			stdFormat("S:%d P:%d E:%d C:%d I:%d A:%d L:%d | %s", rec.special[0], rec.special[1],
					  rec.special[2], rec.special[3], rec.special[4], rec.special[5],
					  rec.special[6], recruitMinRankName(rec.min_rank_idx));
		font.draw(canvas, float2(text_x, row.y() + 26.0f),
				  {(IColor)FColor(0.68f, 0.80f, 0.70f, 0.90f), ColorId::black}, sub_text);

		string action_text = in_squad	   ? "[IN SQUAD: Dismiss]" :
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
	FRect pg_pill(float2(panel.center().x - pg_sz.x * 0.5f - 10.0f, nav_y + 1.0f),
				  float2(panel.center().x + pg_sz.x * 0.5f + 10.0f, nav_y + 25.0f));
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(pg_pill, FColor(0.02f, 0.05f, 0.03f, 0.85f));
	canvas.addRect(pg_pill, FColor(0.28f, 0.45f, 0.30f, 0.75f));
	font.draw(canvas, float2(panel.center().x - pg_sz.x * 0.5f, nav_y + 5.0f),
			  {(IColor)FColor(0.82f, 0.94f, 0.82f, 0.98f), ColorId::black}, pg_info);

	if(!m_modal_status.empty()) {
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 34.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	}
	string footer = "[1-6/Click] Hire | [PgUp/PgDn] Page | [ESC] Close";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 20.0f, panel.ey() - 34.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

// Draws the item's small inventory sprite fitted into the left square of a list row and
// returns the x where row text should start.
static float drawBarterItemIcon(Canvas2D &canvas, const Item &item, const FRect &row) {
	float x = row.x() + 8.0f;
	if(item.isDummy())
		return x;
	FRect uv_rect;
	auto texture = item.guiImage(true, uv_rect);
	if(!texture)
		return x;
	auto tex_size = texture->size2D();
	float2 size(tex_size.x * uv_rect.width(), tex_size.y * uv_rect.height());
	float box = row.height() - 2.0f;
	float scale = min(1.0f, min(box * 1.6f / max(size.x, 1.0f), box / max(size.y, 1.0f)));
	size *= scale;
	float2 center(row.x() + 4.0f + box * 0.8f, row.center().y);
	FRect r(center - size * 0.5f, center + size * 0.5f);
	canvas.setMaterial({texture, ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(r, uv_rect);
	canvas.setMaterial({});
	return row.x() + 8.0f + box * 1.6f + 4.0f;
}

void Controller::drawMerchantModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	const auto &state = SinglePlayerMode::campaignState();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = centeredPanelRect(vp_size, 860.0f, 580.0f);

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.56f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/BarterNew", FColor(0.72f, 0.60f, 0.28f, 0.96f), 0.58f);

	int base_bunker_tier = currentBunkerTier(m_world->mapName());
	int bunker_tier = clamp(base_bunker_tier, 1, 5);
	auto stock = BunkerRoster::buildQuartermasterStock(
		state.quartermaster_tags, sp ? sp->unlockedQuartermasterItems() : vector<string>{});
	int barter_skill = sp ? sp->activeBarterSkill() : 0;
	string title = stdFormat("%s — %s  |  Scrip: %d  |  Barter: %d%%",
							 quartermasterNameForTier(bunker_tier),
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

	// The key hints are in the footer line; on the 350-px panes they ran into the other pane
	string left_hdr = stdFormat("QUARTERMASTER STOCK (%d)", (int)stock.size());
	string right_hdr = stdFormat("SQUAD INVENTORY (%d)", inv_size);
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
		float text_x = pidx.isValid() && isItem(pidx.type()) ? drawBarterItemIcon(canvas, Item(pidx), row) :
														 row.x() + 8.0f;
		font.draw(canvas, float2(text_x, row.y() + 6.0f),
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
			float text_x = drawBarterItemIcon(canvas, entry.item, row);
			font.draw(canvas, float2(text_x, row.y() + 6.0f),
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
		font.draw(canvas, float2(panel.x() + 20.0f, panel.ey() - 52.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	}
	string footer = "[1-5/L-Clk] Instant | [R-Clk/SPACE] Offer | [ENTER] Confirm | [C] Clear | [ESC]";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	font.draw(canvas, float2(panel.ex() - footer_sz.x - 20.0f, panel.ey() - 30.0f),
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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.52f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/game_setup", FColor(0.72f, 0.60f, 0.28f, 0.96f), 0.56f);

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

// Free scrolling of the continuous world map: arrow keys, or the mouse at the map's edge
// (retail scroll cursors), at 60% of the window per second.
void Controller::updateWorldMapScroll(double time_diff) {
	const auto &input = m_gfx_device.window_ref->inputState();
	float2 vp_size = float2(m_gfx_device.window_ref->size());
	FRect map_rect = worldMapAreaRect(worldMapPanelRect(vp_size));
	float2 dir;
	if(input.isKeyPressed(InputKey::left))
		dir.x -= 1.0f;
	if(input.isKeyPressed(InputKey::right))
		dir.x += 1.0f;
	if(input.isKeyPressed(InputKey::up))
		dir.y -= 1.0f;
	if(input.isKeyPressed(InputKey::down))
		dir.y += 1.0f;
	float2 mp = float2(m_last_mouse_pos);
	const float edge = 14.0f;
	if(pointInRect(mp, map_rect)) {
		if(mp.x < map_rect.x() + edge)
			dir.x -= 1.0f;
		if(mp.x > map_rect.ex() - edge)
			dir.x += 1.0f;
		if(mp.y < map_rect.y() + edge)
			dir.y -= 1.0f;
		if(mp.y > map_rect.ey() - edge)
			dir.y += 1.0f;
	}
	if(dir != float2())
		scrollWorldMap(m_world_map_page, vclamp(dir, float2(-1.0f), float2(1.0f)) * float(0.6 * time_diff));
}

void Controller::drawWorldMapModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	const auto &state = SinglePlayerMode::campaignState();
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = worldMapPanelRect(vp_size);
	FRect map_rect = worldMapAreaRect(panel);
	int page = clamp(m_world_map_page, 0, s_world_map_pages_count - 1);

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.85f));
	canvas.setMaterial({});
	if(m_world_map_tex) {
		canvas.setMaterial({m_world_map_tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(panel);
		canvas.setMaterial({});
	} else {
		canvas.addFilledRect(panel, FColor(0.03f, 0.06f, 0.04f, 0.96f));
	}

	float2 header_pos = m_free_roam_pos;
	if(m_travel_active) {
		int from_i = clamp(m_travel_from_idx, 0, s_world_map_nodes_per_page - 1);
		int to_i = clamp(m_travel_to_idx, 0, s_world_map_nodes_per_page - 1);
		float2 p0(s_world_map_pages[page][from_i].nx, s_world_map_pages[page][from_i].ny);
		float2 p1(s_world_map_pages[page][to_i].nx, s_world_map_pages[page][to_i].ny);
		header_pos = lerp(p0, p1, clamp(m_travel_progress, 0.0f, 1.0f));
	}
	const char *terrain_str = game::terrainName(game::sampleTerrain(header_pos));

	// FreeFT page / mode buttons: retail btn/small plates on the brass below the info pane
	auto drawSideButton = [&](const FRect &btn, const char *label, bool active, bool hovered) {
		if(auto bar = res::getGuiTexture("btn/small/1")) {
			canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(btn);
		}
		float led_w = btn.width() * (27.0f / 125.0f);
		if(auto led = res::getGuiTexture(active ? "btn/small/dn" : "btn/small/up")) {
			canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(btn.x(), btn.y(), btn.x() + led_w, btn.y() + btn.height() * 22.0f / 24.0f));
		}
		canvas.setMaterial({});
		Color col = active ? Color(255, 235, 90) : hovered ? Color(255, 220, 80) : Color(196, 160, 40);
		font.draw(canvas, FRect(btn.x() + led_w, btn.y(), btn.ex() - 2.0f, btn.ey()),
				  {col, ColorId::black, HAlign::center, VAlign::center}, label);
	};
	static const char *s_page_labels[s_world_map_pages_count] = {"Act I-II", "Act II-IV",
																 "Vault 0"};
	for(int p = 0; p < s_world_map_pages_count; p++) {
		FRect btn = worldMapPageButtonRect(panel, p);
		drawSideButton(btn, s_page_labels[p], p == page, !m_travel_active && pointInRect(mpos, btn));
	}
	{
		FRect btn = worldMapFreeRoamButtonRect(panel);
		drawSideButton(btn, "Free-Roam", m_world_free_roam,
					   !m_travel_active && pointInRect(mpos, btn));
	}
	{
		FRect btn = worldMapRestButtonRect(panel);
		drawSideButton(btn, "Camp / Rest", false, !m_travel_active && pointInRect(mpos, btn));
	}

	// Decoded bos.cam terrain in the frame's map viewport
	canvas.setScissorRect(IRect(map_rect));
	if(m_world_terrain_tex) {
		// This page's window of the continuous retail map (bos.cam tiles)
		FColor tint(0.92f, 0.98f, 0.92f, 0.96f);
		FColor tints[4] = {tint, tint, tint, tint};
		canvas.setMaterial(m_world_terrain_tex);
		canvas.addFilledRect(map_rect, worldMapVisibleView(page), tints);
		canvas.setMaterial({});
	}
	// Retail world map frame corners (gui/back/wm_TL/TR 44x50, wm_BL/BR 44x44) round off
	// the scrolling terrain viewport inside the WorldMap frame.
	if(m_world_terrain_tex) {
		FRect vp_rect = map_rect;
		struct Corner {
			const char *tex;
			float2 size;
			bool right, bottom;
		};
		static const Corner s_corners[4] = {{"back/wm_TL", {44, 50}, false, false},
											{"back/wm_TR", {44, 50}, true, false},
											{"back/wm_BL", {44, 44}, false, true},
											{"back/wm_BR", {44, 44}, true, true}};
		for(const auto &c : s_corners)
			if(auto tex = res::getGuiTexture(c.tex)) {
				float2 tl(c.right ? vp_rect.ex() - c.size.x : vp_rect.x(),
						  c.bottom ? vp_rect.ey() - c.size.y : vp_rect.y());
				canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(FRect(tl, tl + c.size));
			}
		canvas.setMaterial({});
	}

	FRect grid_rect = map_rect;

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
			constexpr int cols_per_page = game::WorldFogOfWar::kCols;
			constexpr int rows = game::WorldFogOfWar::kRows;
			float cell_w = grid_rect.width() / float(cols_per_page);
			float cell_h = grid_rect.height() / float(rows);
			for(int gy = 0; gy < rows; gy++) {
				for(int gx = 0; gx < cols_per_page; gx++) {
					float nx = (float(gx) + 0.5f) / float(cols_per_page);
					float ny = (float(gy) + 0.5f) / float(rows);
					float2 sample_pt = worldMapGlobalPos(page, float2(nx, ny) + s_world_map_scroll);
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
		float2 cur_px(map_rect.x() + (m_free_roam_pos.x - s_world_map_scroll.x) * map_rect.width(),
					  map_rect.y() + (m_free_roam_pos.y - s_world_map_scroll.y) * map_rect.height());
		float2 tgt_px(map_rect.x() + (m_free_roam_target.x - s_world_map_scroll.x) * map_rect.width(),
					  map_rect.y() + (m_free_roam_target.y - s_world_map_scroll.y) * map_rect.height());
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
		float crt_left = map_rect.x() + 4.0f;
		float crt_right = map_rect.ex() - 4.0f;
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

	// Retail date / clock cluster of back/WorldMap.zar (top right, 800x600 frame pixels
	// (640,8)-(800,116)) at native size: hour dial gui/misc/hourdial/<HH> in the dial glass
	// (696,52)-(744,76) and the counter strip windows (648-670 day, 673-706 month, 707-750
	// year, 752-794 time; y 16-38). FreeFT's campaign clock has a day count and the hour only,
	// so the day window shows the campaign day and the month / year windows stay empty (the
	// retail start date is not in the data).
	canvas.setScissorRect(none);
	{
		auto frame_px = [&](float x0, float y0, float x1, float y1) {
			return worldMapFramePx(panel, x0, y0, x1, y1);
		};
		int hour = clamp(state.campaign_hours, 0, 23);
		if(auto dial = res::getGuiTexture(stdFormat("misc/hourdial/%02d", hour))) {
			canvas.setMaterial({dial, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(frame_px(696.0f, 52.0f, 744.0f, 76.0f));
			canvas.setMaterial({});
		}
		Color digit_col(230, 200, 120);
		font.draw(canvas, frame_px(648.0f, 16.0f, 670.0f, 38.0f),
				  {digit_col, ColorId::black, HAlign::center, VAlign::center},
				  stdFormat("%02d", clamp(state.campaign_days, 0, 99)));
		font.draw(canvas, frame_px(752.0f, 16.0f, 794.0f, 38.0f),
				  {digit_col, ColorId::black, HAlign::center, VAlign::center},
				  stdFormat("%02d00", hour));
	}

	// Right-hand World Map CRT readout panel (inside the black CRT box below the compass dial)
	{
		FRect info_crt = worldMapFramePx(panel, 652.0f, 123.0f, 787.0f, 370.0f);
		canvas.setScissorRect(IRect(info_crt));
		int focus_idx = -1;
		for(int i = 0; i < s_world_map_nodes_per_page; i++) {
			float2 npos = worldMapNodePos(map_rect, page, i);
			if(distance(float2(m_last_mouse_pos), npos) <= 24.0f) {
				focus_idx = i;
				break;
			}
		}
		if(focus_idx < 0 && m_travel_active && m_travel_to_idx >= 0)
			focus_idx = m_travel_to_idx;
		if(focus_idx < 0) {
			for(int i = 0; i < s_world_map_nodes_per_page; i++) {
				if(m_world && m_world->mapName() == s_world_map_pages[page][i].map_file) {
					focus_idx = i;
					break;
				}
			}
		}
		if(focus_idx < 0)
			focus_idx = 0;
		const auto &fnode = s_world_map_pages[page][focus_idx];
		bool funlocked = isWorldNodeUnlocked(state, page, focus_idx, cur_map);
		bool fdone = state.completed_missions.count(fnode.map_file) > 0;
		float iy = info_crt.y() + 6.0f;
		float ix = info_crt.x() + 8.0f;
		Color c_gold(240, 215, 110);
		Color c_green(135, 240, 145);
		Color c_dim(170, 190, 170);
		font.draw(canvas, float2(ix, iy), {c_gold, ColorId::black}, fnode.name);
		iy += 18.0f;
		font.draw(canvas, float2(ix, iy), {c_dim, ColorId::black}, fnode.subtitle);
		iy += 18.0f;
		font.draw(canvas, float2(ix, iy), {funlocked ? c_green : Color(210, 110, 100), ColorId::black},
				  fdone ? "Status: CLEARED" : (funlocked ? "Status: OPEN" : "Status: LOCKED"));
		iy += 22.0f;
		font.draw(canvas, float2(ix, iy), {c_green, ColorId::black},
				  stdFormat("Squad: %d / 6", sp ? sp->pcCount() : 1));
		iy += 18.0f;
		font.draw(canvas, float2(ix, iy), {c_dim, ColorId::black},
				  stdFormat("Region: Act %d", page + 1));
		iy += 18.0f;
		font.draw(canvas, float2(ix, iy), {c_dim, ColorId::black},
				  m_travel_active ? "Transit: EN ROUTE" :
									(m_world_free_roam ? "Mode: Free-Roam" : "Mode: Waypoint"));
		iy += 26.0f;
		font.draw(canvas, float2(ix, iy), {c_dim, ColorId::black}, state.vehicle);
		iy += 18.0f;
		font.draw(canvas, float2(ix, iy), {c_dim, ColorId::black}, terrain_str);
		iy += 18.0f;
		font.draw(canvas, float2(ix, iy), {c_gold, ColorId::black},
				  stdFormat("Scrip: %d", state.scrip));
		canvas.setScissorRect(none);
	}

	string status_line = m_modal_status;
	if(m_world_free_roam && m_free_roam_near_node >= 0 && !m_travel_active) {
		status_line = stdFormat("Near %s - [ENTER] or Click to Enter",
								s_world_map_pages[page][m_free_roam_near_node].name);
	}
	string footer = m_world_free_roam ?
						"[Click] Drive | [ENTER] Enter | [R] Rest | [F] Mode | [TAB] Region" :
						"[1-9/Click] Travel | [R] Rest | [F] Free-Roam | [TAB] Region | [ESC] Close";
	// Status and key help along the bottom of the map viewport
	auto drawMapLine = [&](float y, const string &text, Color col) {
		float2 sz = float2(font.evalExtents(text).size());
		float x = map_rect.x() + (map_rect.width() - sz.x) * 0.5f;
		canvas.setMaterial({});
		canvas.addFilledRect(FRect(x - 6.0f, y - 1.0f, x + sz.x + 6.0f, y + sz.y + 1.0f),
							 FColor(0.0f, 0.0f, 0.0f, 0.65f));
		font.draw(canvas, float2(x, y), {col, ColorId::black}, text);
	};
	if(!status_line.empty())
		drawMapLine(map_rect.ey() - 62.0f, status_line, Color(242, 230, 115));
	drawMapLine(map_rect.ey() - 40.0f, footer, Color(153, 217, 153));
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

	string swap_key = retail_keys::keyLabel("swapHands");

	string form_txt = SinglePlayerMode::formationName(sp->squadFormation());
	string stance_txt =
		stdFormat("[,./] %s", SinglePlayerMode::stanceName(sp->squadStance()));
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

void Controller::drawSkilldexModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp)
		return;
	const auto *rpg = asPtr(sp->activeSoldierRPG());
	if(!rpg)
		return;

	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = skilldexPanelRect(vp_size);
	float w = panel.width(), h = panel.height();

	if(auto tex = res::getGuiTexture("back/Skilldex")) {
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(panel);
	} else {
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(panel, FColor(0.08f, 0.09f, 0.06f, 0.95f));
	}
	canvas.setMaterial({});

	const auto &tfont = res::getFont("transformers_20");
	tfont.draw(canvas,
			   FRect(panel.x() + w * 0.16f, panel.y() + h * (26.0f / 472.0f),
					 panel.x() + w * 0.84f, panel.y() + h * (62.0f / 472.0f)),
			   {Color(255, 200, 0), ColorId::black, HAlign::center, VAlign::center}, "SKILLDEX");

	struct SkilldexRow {
		const char *label;
		int skill_idx;
	};
	static const SkilldexRow s_rows[8] = {
		{"Sneak", 8},	  {"Lockpick", 9}, {"Steal", 10},	{"Traps", 11},
		{"First Aid", 6}, {"Doctor", 7},   {"Science", 12}, {"Repair", 13},
	};
	const auto &font = res::getFont("liberation_16");
	for(int i = 0; i < 8; i++) {
		float ry = panel.y() + h * ((86.0f + i * 38.0f) / 472.0f);
		float rh = h * (28.0f / 472.0f);
		FRect name_box(panel.x() + w * (20.0f / 200.0f), ry, panel.x() + w * (104.0f / 200.0f),
					   ry + rh);
		FRect val_box(panel.x() + w * (112.0f / 200.0f), ry, panel.x() + w * (158.0f / 200.0f),
					  ry + rh);
		FRect hit_box(name_box.x(), ry, val_box.ex(), ry + rh);
		bool hovered = pointInRect(mpos, hit_box);
		bool active = (i == 0 && rpg->sneaking) ||
					  (m_cursor_mode == CursorMode::skill_target &&
					   m_active_skill_id == s_rows[i].skill_idx);
		if(hovered || active) {
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(name_box, active ? FColor(0.22f, 0.42f, 0.16f, 0.55f) :
													FColor(0.18f, 0.32f, 0.14f, 0.45f));
			canvas.setMaterial({});
		}
		Color label_col = (hovered || active) ? Color(255, 232, 110) : Color(214, 186, 116);
		font.draw(canvas, name_box, {label_col, ColorId::black, HAlign::center, VAlign::center},
				  s_rows[i].label);
		int pct = (s_rows[i].skill_idx >= 0 && s_rows[i].skill_idx < SoldierRPG::skill_count) ?
					  rpg->skills[s_rows[i].skill_idx] :
					  0;
		font.draw(canvas, val_box, {Color(235, 235, 220), ColorId::black, HAlign::center, VAlign::center},
				  stdFormat("%03d", pct));
	}
	// Retail help_text useskill = "Use %s Skill (%d)" (skill name, Skilldex hotkey 1..8)
	if(m_config.show_tooltips)
		for(int i = 0; i < 8; i++) {
			float ry = panel.y() + h * ((86.0f + i * 38.0f) / 472.0f);
			FRect hit_box(panel.x() + w * (20.0f / 200.0f), ry, panel.x() + w * (158.0f / 200.0f),
						  ry + h * (28.0f / 472.0f));
			if(!pointInRect(mpos, hit_box))
				continue;
			string templ = locale::helpText("useskill", "Use %s Skill (%d)");
			string tip;
			for(size_t c = 0; c < templ.size(); c++) {
				if(templ[c] == '%' && c + 1 < templ.size() && templ[c + 1] == 's')
					tip += s_rows[i].label, c++;
				else if(templ[c] == '%' && c + 1 < templ.size() && templ[c + 1] == 'd')
					tip += toString(i + 1), c++;
				else
					tip += templ[c];
			}
			hud::HudButton::drawTooltipBox(canvas, hit_box, tip, 1.0f, 2.0f, vp_size.x - 2.0f);
			break;
		}

	// Clickable retail CLOSE button at bottom of Skilldex
	{
		FRect close_btn = skilldexCloseBtnRect(panel);
		bool chov = pointInRect(mpos, close_btn);
		if(auto bar = res::getGuiTexture("btn/big/1")) {
			canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(close_btn);
		} else {
			canvas.setMaterial({});
			canvas.addFilledRect(close_btn, chov ? FColor(0.18f, 0.22f, 0.14f, 0.96f) :
												   FColor(0.10f, 0.12f, 0.08f, 0.94f));
			canvas.addRect(close_btn, FColor(0.65f, 0.58f, 0.30f, 0.95f));
		}
		float led_w = close_btn.width() * (43.0f / 240.0f);
		if(auto led = res::getGuiTexture(chov ? "btn/big/Dn" : "btn/big/Up")) {
			float led_h = close_btn.height() * (float(led->size2D().y) / 40.0f);
			canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(
				FRect(close_btn.x(), close_btn.y(), close_btn.x() + led_w, close_btn.y() + led_h));
		}
		canvas.setMaterial({});
		tfont.draw(canvas,
				   FRect(close_btn.x() + led_w + 4.0f, close_btn.y(), close_btn.ex(),
						 close_btn.ey()),
				   {chov ? Color(255, 235, 95) : Color(255, 200, 0), ColorId::black, HAlign::left,
					VAlign::center},
				   "CLOSE");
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
	FRect panel = charSheetPanelRect(vp_size);
	float w = panel.width(), h = panel.height();

	// Dim the map around the sheet, not the game bar below it (blended: the default material
	// draws alpha colours opaque)
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(0.0f, 0.0f, vp_size.x, max(panel.ey(), vp_size.y - 128.0f)),
						 FColor(0.0f, 0.0f, 0.0f, 0.55f));
	canvas.setMaterial({});
	if(auto tex = res::getGuiTexture("back/CharReview")) {
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(panel);
		// The game bar stays visible below the sheet in retail (16_mission1_charsheet), so
		// back/char_filler is not drawn over it.
	} else {
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(panel, FColor(0.06f, 0.08f, 0.06f, 0.95f));
	}
	canvas.setMaterial({});

	Color phosphor(40, 240, 55);
	Color gold(255, 210, 60);
	Color ink(32, 24, 14);

	auto capitalizeWords = [](string s) {
		bool cap = true;
		for(char &c : s) {
			if(std::isspace((unsigned char)c) || c == '_' || c == '-') {
				cap = true;
			} else if(cap) {
				c = (char)std::toupper((unsigned char)c);
				cap = false;
			}
		}
		return s;
	};

	// Retail sheet labels (16_mission1_charsheet) are yellow stencil type on the plates
	auto &stencil = res::getFont("transformers_20");
	auto &stencil_big = res::getFont("transformers_30");
	Color plate_yellow(225, 190, 70);

	// Top header tabs: Name | Race | Rank (upper case, as retail prints them)
	string name = m_pc ? m_pc->character().name() : string("Rex");
	string race_str = rpg->race.empty() ? string("Human") : capitalizeWords(rpg->race);
	string rank_str = sp->brotherhoodRank();
	if(rank_str.empty())
		rank_str = formatRank(state.rank);
	auto upper = [](string s) {
		for(char &c : s)
			c = (char)std::toupper((unsigned char)c);
		return s;
	};
	stencil_big.draw(canvas,
			  FRect(panel.x() + w * (12.0f / 800.0f), panel.y() + h * (4.0f / 472.0f),
					panel.x() + w * (130.0f / 800.0f), panel.y() + h * (28.0f / 472.0f)),
			  {plate_yellow, ColorId::black, HAlign::center, VAlign::center}, upper(name));
	stencil.draw(canvas,
			  FRect(panel.x() + w * (136.0f / 800.0f), panel.y() + h * (4.0f / 472.0f),
					panel.x() + w * (212.0f / 800.0f), panel.y() + h * (28.0f / 472.0f)),
			  {plate_yellow, ColorId::black, HAlign::center, VAlign::center}, upper(race_str));
	stencil.draw(canvas,
			  FRect(panel.x() + w * (218.0f / 800.0f), panel.y() + h * (4.0f / 472.0f),
					panel.x() + w * (495.0f / 800.0f), panel.y() + h * (28.0f / 472.0f)),
			  {plate_yellow, ColorId::black, HAlign::center, VAlign::center}, upper(rank_str));

	string hover_desc;

	// Left 7 SPECIAL odometers
	static const char *s_special_descs[7] = {
		"STRENGTH: Raw physical power. Modifies Hit Points, Carry Weight, and Melee Damage.",
		"PERCEPTION: Keenness of senses. Governs vision range, Sequence, and ranged accuracy.",
		"ENDURANCE: Stamina and toughness. Increases Hit Points, Heal Rate, Poison and Rad Resist.",
		"CHARISMA: Leadership and presence. Reduces recruit costs and improves Barter prices.",
		"INTELLIGENCE: Cunning and knowledge. Determines Skill Points gained per level.",
		"AGILITY: Coordination and reflexes. Governs Armor Class and Action Points.",
		"LUCK: Fate and fortune. Directly increases Critical Hit Chance and wasteland fortunes.",
	};
	const pair<const char *, int> specials[7] = {
		{"STR", rpg->str},   {"PER", rpg->per}, {"END", rpg->end}, {"CHR", rpg->cha},
		{"INT", rpg->intel}, {"AGL", rpg->agi}, {"LCK", rpg->lck},
	};
	auto specialRatingWord = [](int val) { return game::retailStatRatingWord(val); };
	for(int i = 0; i < 7; i++) {
		float sy = panel.y() + h * ((40.0f + i * 31.0f) / 472.0f);
		float sh = h * (22.0f / 472.0f);
		FRect drum(panel.x() + w * (38.0f / 800.0f), sy, panel.x() + w * (70.0f / 800.0f), sy + sh);
		FRect lbl(panel.x() + w * (76.0f / 800.0f), sy, panel.x() + w * (148.0f / 800.0f), sy + sh);
		FRect hit(drum.x(), sy, lbl.ex(), sy + sh);
		bool hov = pointInRect(mpos, hit);
		if(hov)
			hover_desc = s_special_descs[i];
		static const char *s_special_abbr[7] = {"ST", "PE", "EN", "CH", "IN", "AG", "LK"};
		stencil_big.draw(canvas,
						 FRect(panel.x() + w * (6.0f / 800.0f), sy - 3.0f,
							   panel.x() + w * (36.0f / 800.0f), sy + sh),
						 {plate_yellow, ColorId::black, HAlign::center, VAlign::center},
						 s_special_abbr[i]);
		font.draw(canvas, drum, {Color(240, 240, 225), ColorId::black, HAlign::center, VAlign::center},
				  stdFormat("%02d", specials[i].second));
		font.draw(canvas, lbl,
				  {hov ? Color(255, 245, 130) : phosphor, ColorId::black, HAlign::center,
				   VAlign::center},
				  specialRatingWord(specials[i].second));
	}

	// Level / XP box below SPECIAL
	FRect lvl_box(panel.x() + w * (14.0f / 800.0f), panel.y() + h * (268.0f / 472.0f),
				  panel.x() + w * (148.0f / 800.0f), panel.y() + h * (324.0f / 472.0f));
	int next_lv_xp = game::retail::xpForLevel(min(rpg->level + 1, game::retail::max_level));
	font.draw(canvas, float2(lvl_box.x() + 4.0f, lvl_box.y() + 0.0f), {phosphor, ColorId::black},
			  stdFormat("Level: %d", rpg->level));
	font.draw(canvas, float2(lvl_box.x() + 4.0f, lvl_box.y() + 14.0f), {phosphor, ColorId::black},
			  stdFormat("XP: %d", rpg->xp));
	font.draw(canvas, float2(lvl_box.x() + 4.0f, lvl_box.y() + 28.0f), {phosphor, ColorId::black},
			  stdFormat("Next Lv: %d", next_lv_xp));

	// Center column: HP/Status (top) + Complete Derived Stats (middle)
	const Actor *pc_actor = m_pc ? m_world->refEntity<Actor>(m_pc->entityRef()) : nullptr;
	int cur_hp = pc_actor ? pc_actor->hitPoints() : 0;
	int max_hp = pc_actor ? sp->soldierMaxHPForEntity(pc_actor->ref()) : 100;
	bool has_armour = pc_actor && !pc_actor->inventory().armour().isDummy();
	auto rd = game::retailDerivedStats(*rpg);
	int ac = rd.armor_class + (has_armour ? pc_actor->inventory().armour().proto().armor_class : 0) +
			 (pc_actor && pc_actor->stance() == Stance::prone ? 4 : 0);
	int dmg_res = has_armour ?
					  int(std::lround(
						  pc_actor->inventory().armour().proto().damageResistance(DamageType::bullet) *
						  100.0f)) :
					  0;
	int melee_dmg = rd.melee_damage;
	int heal_rate = rd.heal_rate;
	int poison_res = rd.poison_resist;
	int rad_res = rd.rad_resist;
	// (Sequence is not shown, see below)
	float cw = pc_actor ? sp->carryWeight(pc_actor) : 0.0f;
	float max_cw = sp->maxCarryWeight(*rpg);

	float cx = panel.x() + w * (162.0f / 800.0f);
	float cex = panel.x() + w * (304.0f / 800.0f);
	float cy = panel.y() + h * (40.0f / 472.0f);
	font.draw(canvas, float2(cx, cy), {phosphor, ColorId::black},
			  stdFormat("HP: %d/%d", cur_hp, max_hp));
	font.draw(canvas, float2(cx, cy + 17.0f), {phosphor, ColorId::black},
			  stdFormat("Poison: %d  Rad: %d", int(rpg->poison), int(rpg->radiation)));
	font.draw(canvas, float2(cx, cy + 34.0f), {phosphor, ColorId::black},
			  stdFormat("Karma: %d", state.karma));

	struct DerivedRow {
		string text;
		const char *desc;
	};
	vector<DerivedRow> derived_rows = {
		{stdFormat("Armor Class: %d", ac),
		 "ARMOR CLASS: Reduces the chance for enemies to hit this soldier."},
		{stdFormat("Action Pts: %d", int(rpg->max_ap)),
		 "ACTION POINTS: Points available each turn for movement, attacks, and skills."},
		{stdFormat("Carry Wt: %.0f/%.0f", cw, max_cw),
		 "CARRY WEIGHT: Maximum equipment weight before becoming encumbered."},
		{stdFormat("Melee Dmg: %d", melee_dmg),
		 "MELEE DAMAGE: Bonus damage dealt with unarmed and melee weapons."},
		{stdFormat("Damage Res: %d%%", dmg_res),
		 "DAMAGE RESISTANCE: Percentage of incoming physical damage absorbed by armor."},
		{stdFormat("Poison Res: %d%%", poison_res),
		 "POISON RESISTANCE: Reduces incoming poison accumulation (5% per END + race)."},
		{stdFormat("Rad Res: %d%%", rad_res),
		 "RADIATION RESISTANCE: Reduces radiation exposure (2% per END + race)."},
		// No Sequence row: retail does not show Sequence, Fallover or Camouflage on the
		// character sheet (retail_lab FINDINGS §17)
		{stdFormat("Heal Rate: %d", heal_rate),
		 "HEAL RATE: Passive HP recovered while resting or traveling overland."},
		{stdFormat("Crit Chance: %d%%", rd.crit_chance),
		 "CRITICAL CHANCE: Base percentage chance to score a critical hit."},
	};

	for(int i = 0; i < (int)derived_rows.size(); i++) {
		float ry = (i < 2) ? (panel.y() + h * ((112.0f + float(i) * 19.0f) / 472.0f)) :
							 (panel.y() + h * ((168.0f + float(i - 2) * 17.5f) / 472.0f));
		float rh = (i < 2) ? (h * (19.0f / 472.0f)) : (h * (17.5f / 472.0f));
		FRect rbox(cx, ry, cex, ry + rh);
		bool hov = pointInRect(mpos, rbox);
		if(hov)
			hover_desc = derived_rows[i].desc;
		font.draw(canvas, float2(cx, ry), {hov ? gold : phosphor, ColorId::black},
				  derived_rows[i].text);
	}

	// Clickable metal tabs above bottom-left bay: PERKS | STATUS | KILLS
	static const char *s_tab_labels[3] = {"PERKS", "STATUS", "KILLS"};
	for(int t = 0; t < 3; t++) {
		FRect tr = charSheetTabRect(panel, t);
		bool active = (t == m_charsheet_tab);
		bool hov = pointInRect(mpos, tr);
		// The tab plates are part of CharReview; retail only prints the stencil label
		stencil_big.draw(canvas, tr,
						 {active ? Color(255, 215, 70) :
								   (hov ? Color(240, 210, 110) : Color(170, 140, 60)),
						  ColorId::black, HAlign::center, VAlign::center},
						 s_tab_labels[t]);
	}

	// Bottom-left black bay: Perks / Status / Kills tab content
	FRect perks_box = charSheetPerksBoxRect(panel);
	if(m_charsheet_tab == 0) {
		bool picking_perk = rpg->pending_perk_points > 0;
		if(picking_perk) {
			auto sorted_perks = sortedPerksForPicker(sp, rpg);
			constexpr int perks_per_page = 4;
			int total_perks = (int)sorted_perks.size();
			int pscroll = clamp(m_perk_scroll, 0, max(0, total_perks - perks_per_page));
			int pcount = min(perks_per_page, max(0, total_perks - pscroll));
			font.draw(canvas, float2(perks_box.x() + 6.0f, perks_box.y() + 2.0f),
					  {gold, ColorId::black}, "PICK A PERK (Click)");
			for(int i = 0; i < pcount; i++) {
				const string &pname = sorted_perks[pscroll + i];
				FRect prow = charSheetPerkRowRect(panel, i);
				bool hov = pointInRect(mpos, prow);
				font.draw(canvas, float2(prow.x() + 4.0f, prow.y()),
						  {hov ? gold : phosphor, ColorId::black}, pname);
			}
		} else {
			float py = perks_box.y() + 4.0f;
			for(const auto &perk : rpg->perks) {
				if(py > perks_box.ey() - 18.0f)
					break;
				font.draw(canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
						  "* " + perk);
				py += 18.0f;
			}
			if(rpg->perks.empty()) {
				font.draw(canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
						  "No Perks acquired.");
			}
		}
	} else if(m_charsheet_tab == 1) {
		// STATUS tab: Poison, Radiation, Crippled limbs, Karma, and acquired Traits
		float py = perks_box.y() + 4.0f;
		Color warn_col(255, 110, 75);
		bool has_tox = (int(rpg->poison) > 0 || int(rpg->radiation) > 0);
		font.draw(canvas, float2(perks_box.x() + 6.0f, py),
				  {has_tox ? warn_col : phosphor, ColorId::black},
				  stdFormat("Poison: %d  |  Radiation: %d", int(rpg->poison), int(rpg->radiation)));
		py += 17.0f;
		bool has_crip = rpg->crippled_arm || rpg->crippled_leg;
		string limb_str = (rpg->crippled_arm && rpg->crippled_leg) ? "Crippled: Arm, Leg" :
						  rpg->crippled_arm						   ? "Crippled: Arm" :
						  rpg->crippled_leg						   ? "Crippled: Leg" :
																	 "Limbs: Healthy";
		font.draw(canvas, float2(perks_box.x() + 6.0f, py),
				  {has_crip ? warn_col : phosphor, ColorId::black}, limb_str);
		py += 17.0f;
		const char *rep_title = game::retail::reputationTitle(state.karma);
		font.draw(canvas, float2(perks_box.x() + 6.0f, py), {gold, ColorId::black},
				  stdFormat("Karma: %d (%s)", state.karma, rep_title));
		py += 18.0f;
		if(rpg->traits.empty()) {
			font.draw(canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
					  "Traits: None");
		} else {
			string traits_line = "Traits: ";
			for(size_t i = 0; i < rpg->traits.size(); i++) {
				if(i > 0)
					traits_line += ", ";
				traits_line += rpg->traits[i];
			}
			font.draw(canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
					  wrapText(font, traits_line, perks_box.width() - 12.0f));
		}
	} else {
		// KILLS tab: Enemies eliminated, Operations completed, Rank & XP progress
		int sector_kills = max(0, sp->initialEnemies() - sp->livingEnemies());
		float py = perks_box.y() + 4.0f;
		string kills_str = sp->initialEnemies() > 0 ?
							   stdFormat("Hostiles Eliminated: %d / %d", sector_kills,
										 sp->initialEnemies()) :
							   stdFormat("Hostiles Eliminated: %d", sector_kills);
		font.draw(canvas, float2(perks_box.x() + 6.0f, py), {gold, ColorId::black}, kills_str);
		py += 19.0f;
		font.draw(canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
				  stdFormat("Operations Complete: %d", (int)state.completed_missions.size()));
		py += 19.0f;
		font.draw(canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
				  stdFormat("Rank: %s", rank_str.c_str()));
		py += 19.0f;
		font.draw(canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
				  stdFormat("XP: %d  (Level %d)", rpg->xp, rpg->level));
	}

	// Skill Points drum above upper-right CRT
	FRect sp_drum(panel.x() + w * (484.0f / 800.0f), panel.y() + h * (38.0f / 472.0f),
				  panel.x() + w * (522.0f / 800.0f), panel.y() + h * (56.0f / 472.0f));
	font.draw(canvas, sp_drum, {Color(240, 240, 225), ColorId::black, HAlign::center, VAlign::center},
			  stdFormat("%02d", rpg->skill_points));
	stencil_big.draw(canvas,
					 FRect(panel.x() + w * (322.0f / 800.0f), sp_drum.y() - 4.0f,
						   panel.x() + w * (400.0f / 800.0f), sp_drum.ey() + 2.0f),
					 {plate_yellow, ColorId::black, HAlign::left, VAlign::center}, "SKILLS");
	stencil_big.draw(canvas,
					 FRect(panel.x() + w * (528.0f / 800.0f), sp_drum.y() - 4.0f,
						   panel.x() + w * (580.0f / 800.0f), sp_drum.ey() + 2.0f),
					 {plate_yellow, ColorId::black, HAlign::left, VAlign::center}, "PTS.");

	// Upper-right CRT: All 18 Skills in 2 clean columns (9 per column)
	static const char *s_skill_descs[18] = {
		"SMALL GUNS: Pistols, SMGs, rifles, and shotguns.",
		"BIG GUNS: Miniguns, rocket launchers, flamethrowers, and heavy machine guns.",
		"ENERGY WEAPONS: Laser, plasma, and pulse weaponry.",
		"UNARMED: Martial arts, boxing, and hand-to-hand combat.",
		"MELEE WEAPONS: Knives, spears, sledgehammers, and cattle prods.",
		"THROWING: Grenades, throwing knives, and explosives.",
		"FIRST AID: General healing skill for minor wounds and abrasions.",
		"DOCTOR: Advanced trauma care; heals heavy wounds and crippled limbs.",
		"SNEAK: Quiet movement to stay hidden from enemy sightlines.",
		"LOCKPICK: Opening locked doors and containers without keys.",
		"STEAL: Pickpocketing items from unsuspecting targets.",
		"TRAPS: Detecting, disarming, and placing landmines and traps.",
		"SCIENCE: Operating terminals, hacking security, and sabotage.",
		"REPAIR: Mechanical repair of vehicles, turrets, and equipment.",
		"PILOT: Driving armored vehicles and firing mounted cannons.",
		"BARTER: Negotiating better buy and sell prices with Quartermasters.",
		"GAMBLING: Games of chance and wasteland wagers.",
		"OUTDOORSMAN: Avoiding random wasteland encounters and wilderness survival.",
	};
	int count = min(18, (int)rpg->skill_count);
	for(int i = 0; i < count; i++) {
		FRect row = charSheetSkillRowRect(panel, i, count);
		bool hovered = pointInRect(mpos, row);
		bool can_spend = rpg->skill_points > 0;
		bool can_undo = m_charsheet_has_snapshot && name == m_charsheet_saved_soldier &&
						rpg->skills[i] > m_charsheet_saved_skills[i];
		Color col = hovered ? gold : phosphor;
		string full_name = string(rpg->skillName(i));
		string sname = full_name;
		string val = stdFormat("%d%%", rpg->skills[i]);
		FRect plus_r = charSheetSkillPlusRect(row);
		FRect minus_r = charSheetSkillMinusRect(row);
		float btn_reserve = (can_spend || can_undo) ? (can_undo ? 34.0f : 17.0f) : 0.0f;
		float val_w = float(font.evalExtents(val).width()) + 4.0f;
		float max_name_w = max(32.0f, row.width() - val_w - btn_reserve - 4.0f);
		if(float(font.evalExtents(sname).width()) > max_name_w) {
			if(sname == "Energy Weapons")
				sname = "Energy Wpn";
			else if(sname == "Melee Weapons")
				sname = "Melee Wpn";
			else if(sname == "Outdoorsman")
				sname = "Outdoors";
			while(sname.size() > 3 && float(font.evalExtents(sname).width()) > max_name_w)
				sname.pop_back();
		}
		if(hovered) {
			hover_desc = stdFormat("%s (%d%%)\n%s", full_name.c_str(), rpg->skills[i],
								   (i < 18) ? s_skill_descs[i] : "");
			if(can_spend)
				hover_desc += "\nClick [+] to invest Skill Points.";
			if(can_undo)
				hover_desc += " Click [-] to undo.";
		}
		font.draw(canvas, float2(row.x() + 2.0f, row.y()), {col, ColorId::black}, sname);
		FRect val_rect(row.x(), row.y(), row.ex() - btn_reserve, row.ey());
		font.draw(canvas, val_rect, {col, ColorId::black, HAlign::right, VAlign::top}, val);

		if(can_undo) {
			bool mhov = pointInRect(mpos, minus_r);
			canvas.setMaterial({});
			canvas.addFilledRect(minus_r, mhov ? FColor(0.32f, 0.14f, 0.10f, 0.96f) :
												 FColor(0.14f, 0.08f, 0.06f, 0.90f));
			canvas.addRect(minus_r, mhov ? FColor(1.0f, 0.78f, 0.30f, 0.98f) :
										   FColor(0.88f, 0.42f, 0.30f, 0.92f));
			font.draw(canvas, minus_r,
					  {mhov ? gold : Color(255, 165, 110), ColorId::black, HAlign::center,
					   VAlign::center},
					  "-");
		}
		if(can_spend) {
			bool phov = pointInRect(mpos, plus_r);
			canvas.setMaterial({});
			canvas.addFilledRect(plus_r, phov ? FColor(0.18f, 0.38f, 0.16f, 0.96f) :
												FColor(0.06f, 0.18f, 0.07f, 0.90f));
			canvas.addRect(plus_r, phov ? FColor(1.0f, 0.88f, 0.30f, 0.98f) :
										  FColor(0.32f, 0.95f, 0.40f, 0.92f));
			font.draw(canvas, plus_r,
					  {phov ? gold : phosphor, ColorId::black, HAlign::center, VAlign::center},
					  "+");
		}
	}

	// Bottom-right parchment note: Dynamic hover descriptions or retail soldier bio
	FRect note(panel.x() + w * (318.0f / 800.0f), panel.y() + h * (272.0f / 472.0f),
			   panel.x() + w * (584.0f / 800.0f), panel.y() + h * (428.0f / 472.0f));
	string note_txt;
	if(!hover_desc.empty()) {
		note_txt = hover_desc;
	} else if(!m_modal_status.empty()) {
		note_txt = m_modal_status;
	} else if(rpg->skill_points > 0) {
		note_txt = stdFormat("%s has %d unspent Skill Points.\nClick [+] beside any skill to invest.",
							 name.c_str(), rpg->skill_points);
	} else if(toLowerCopy(name) == "rex") {
		note_txt =
			"Rex - Brotherhood of Steel Initiate. Seasoned wasteland recruit trained in small "
			"arms, stealth, and tactical squad combat.";
	} else {
		note_txt = stdFormat(
			"%s - Brotherhood of Steel %s. Field-ready squad operative deployed across the "
			"Midwest Wasteland.",
			name.c_str(), rank_str.c_str());
	}
	font.draw(canvas, float2(note.x(), note.y()), {ink, ColorId::transparent},
			  wrapText(font, note_txt, note.width()));

	// Clickable retail CANCEL and DONE buttons at bottom-right
	auto drawCharSheetBtn = [&](const FRect &btn_rect, const char *label) {
		bool bhov = pointInRect(mpos, btn_rect);
		if(auto bar = res::getGuiTexture("btn/big/1")) {
			canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(btn_rect);
		} else {
			canvas.setMaterial({});
			canvas.addFilledRect(btn_rect, FColor(0.10f, 0.12f, 0.08f, 0.94f));
			canvas.addRect(btn_rect, FColor(0.65f, 0.58f, 0.30f, 0.95f));
		}
		float led_w = btn_rect.width() * (43.0f / 240.0f);
		if(auto led = res::getGuiTexture(bhov ? "btn/big/Dn" : "btn/big/Up")) {
			float led_h = btn_rect.height() * (float(led->size2D().y) / 40.0f);
			canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(
				FRect(btn_rect.x(), btn_rect.y(), btn_rect.x() + led_w, btn_rect.y() + led_h));
		}
		canvas.setMaterial({});
		const auto &bf = res::getFont("transformers_20");
		bf.draw(canvas,
				FRect(btn_rect.x() + led_w + 4.0f, btn_rect.y(), btn_rect.ex(), btn_rect.ey()),
				{bhov ? Color(255, 235, 95) : Color(255, 200, 0), ColorId::black, HAlign::left,
				 VAlign::center},
				label);
	};
	drawCharSheetBtn(charSheetCancelBtnRect(panel), "CANCEL");
	drawCharSheetBtn(charSheetDoneBtnRect(panel), "DONE");

	// Far-right squad column (6 slots) with actual character portrait textures
	for(int i = 0; i < sp->pcCount() && i < 6; i++) {
		const auto *pc = sp->pcAt(i);
		if(!pc)
			continue;
		FRect sbox = charSheetSquadSlotRect(panel, i);
		bool active = (i == sp->activePCIndex());
		bool hov = pointInRect(mpos, sbox);

		FRect img_area(sbox.x() + 3.0f, sbox.y() + 3.0f, sbox.ex() - 3.0f, sbox.ey() - 18.0f);
		PVImageView icon = pc->character().icon();
		if(!icon)
			icon = Character::emptyIcon();
		if(icon) {
			float2 isz = float2(icon->size2D());
			float scale = min(img_area.width() / max(1.0f, isz.x),
							  img_area.height() / max(1.0f, isz.y));
			float2 draw_sz = isz * scale;
			float2 draw_pos = img_area.center() - draw_sz * 0.5f;
			canvas.setMaterial({icon, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(draw_pos, draw_pos + draw_sz));
			canvas.setMaterial({});
		}
		if(active || hov) {
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addRect(sbox, active ? FColor(0.25f, 0.95f, 0.32f, 0.98f) :
										  FColor(0.95f, 0.85f, 0.35f, 0.92f));
			canvas.setMaterial({});
		}
		font.draw(canvas, sbox,
				  {active ? gold : phosphor, ColorId::black, HAlign::center, VAlign::bottom},
				  pc->character().name());
	}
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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.62f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/CharCreate", FColor(0.76f, 0.64f, 0.28f, 0.96f), 0.58f);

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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.62f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/Pipboy", FColor(0.86f, 0.60f, 0.24f, 0.98f), 0.52f);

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
			for(int i = 0; i < rpg->skill_count; i++) {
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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.68f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/Pipboy", FColor(0.86f, 0.72f, 0.30f, 0.98f), 0.56f);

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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.62f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/saveload", FColor(0.76f, 0.64f, 0.28f, 0.96f), 0.56f);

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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.58f));
	canvas.setMaterial({});
	{
		float mid_x = panel.x() + panel.width() * 0.5f;
		FRect left_half(panel.min(), float2(mid_x, panel.ey()));
		FRect right_half(float2(mid_x, panel.y()), panel.max());
		auto left_tex = res::getGuiTexture("back/lequip");
		auto right_tex = res::getGuiTexture("back/rloot");
		if(left_tex && right_tex) {
			canvas.setMaterial({left_tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(left_half);
			canvas.setMaterial({right_tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(right_half);
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(panel, FColor(0.03f, 0.04f, 0.03f, 0.24f));
			canvas.addRect(panel, FColor(0.45f, 0.72f, 0.42f, 0.95f));
		} else {
			drawRetailPanel(canvas, panel, "back/rloot", FColor(0.45f, 0.72f, 0.42f, 0.95f), 0.24f);
		}
	}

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
			float text_x = drawBarterItemIcon(canvas, e.item, row);
			font.draw(canvas, float2(text_x, row.y() + 6.0f),
					  {(IColor)FColor(0.92f, 0.96f, 0.90f, 1.0f), ColorId::black}, lbl);
		}
	}

	// Right pane: Container or Corpse items
	struct LootRow {
		string name;
		int count;
		Item item;
	};
	vector<LootRow> right_items;
	if(container) {
		const Inventory &cinv = container->inventory();
		for(int i = 0; i < cinv.size(); i++) {
			if(!cinv[i].item.isDummy() && cinv[i].count > 0) {
				string nm = cinv[i].item.name().empty() ? cinv[i].item.id() : cinv[i].item.name();
				right_items.push_back({std::move(nm), cinv[i].count, cinv[i].item});
			}
		}
	} else if(corpse) {
		const ActorInventory &cinv = corpse->inventory();
		if(!cinv.weapon().isDummy()) {
			string nm = cinv.weapon().name().empty() ? cinv.weapon().id() : cinv.weapon().name();
			right_items.push_back({std::move(nm), 1, cinv.weapon()});
		}
		if(!cinv.armour().isDummy()) {
			string nm = cinv.armour().name().empty() ? cinv.armour().id() : cinv.armour().name();
			right_items.push_back({std::move(nm), 1, cinv.armour()});
		}
		if(!cinv.ammo().item.isDummy() && cinv.ammo().count > 0) {
			string nm =
				cinv.ammo().item.name().empty() ? cinv.ammo().item.id() : cinv.ammo().item.name();
			right_items.push_back({std::move(nm), cinv.ammo().count, cinv.ammo().item});
		}
		for(int i = 0; i < cinv.size(); i++) {
			if(!cinv[i].item.isDummy() && cinv[i].count > 0) {
				string nm = cinv[i].item.name().empty() ? cinv[i].item.id() : cinv[i].item.name();
				right_items.push_back({std::move(nm), cinv[i].count, cinv[i].item});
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
			string lbl = stdFormat("[%d] %s x%d", i + 1, ri.name.c_str(), ri.count);
			float text_x = drawBarterItemIcon(canvas, ri.item, row);
			font.draw(canvas, float2(text_x, row.y() + 6.0f),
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

	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.58f));
	canvas.setMaterial({});
	drawRetailPanel(canvas, panel, "back/rloot", FColor(0.45f, 0.72f, 0.78f, 0.95f), 0.54f);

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
