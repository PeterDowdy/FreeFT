// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "io/controller.h"
#include "hud/char_icon.h"
#include "sys/retail_markup.h"

#include "audio/device.h"
#include "game/actor.h"
#include "game/retail_formulas.h"
#include "game/retail_prefabs.h"
#include "game/all_orders.h"
#include "game/bunker_roster.h"
#include "game/retail_effects.h"
#include "game/container.h"
#include "game/combat_rules.h"
#include "game/path.h"
#include "game/retail_campaign.h"
#include "game/death_match.h"
#include "game/mp_screens.h"
#include "game/door.h"
#include "game/game_mode.h"
#include "game/impact.h"
#include "game/item.h"
#include "game/pc_controller.h"
#include "game/perks.h"
#include "game/projectile.h"
#include "game/character_rules.h"
#include "game/save_info.h"
#include "game/single_player_mode.h"
#include "game/sprite.h"
#include "game/trigger.h"
#include "game/turret.h"
#include "game/vehicle.h"
#include "game/visibility.h"
#include "game/retail_visibility.h"
#include "game/world_map.h"
#include "gfx/scene_renderer.h"
#include "game/combat_text.h"
#include "game/retail_list_scroll.h"
#include "hud/button.h"
#include "hud/hud.h"
#include "hud/main_panel.h"
#include "hud/inventory.h"
#include "hud/options.h"
#include "hud/target_info.h"
#include "io/save_load_screen.h"
#include "io/retail_widgets.h"
#include "res_manager.h"
#include "sys/gfx_device.h"
#include "sys/locale.h"
#include "sys/retail_messages.h"
#include "sys/frame_capture.h"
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
			// Retail breaks lines only at \n escapes: a raw line break in the file is white
			// space (r4_tutor_long_text: "recruit! \n\n<CRLF>During" has one blank line)
			if(text[i] == '\n') {
				if(!value.empty() && value.back() != '\n' && value.back() != ' ')
					value.push_back(' ');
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

static string wrapText(const Font &font, const string &text, float max_width,
					   bool use_advance = false) {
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
				float width = use_advance ? float(res::textAdvance(font, candidate)) :
										 float(font.evalExtents(candidate).width());
				if(!line.empty() && width > max_width) {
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

// Encounter prompt (retail v_r3_enc1): back/Error.zar at frame (199,214), YES / NO btn/small
// plates (125x24) at (70,167) / (235,167) inside it
static FRect encounterPromptBoxRect(const FRect &panel) {
	return worldMapFramePx(panel, 199.0f, 214.0f, 601.0f, 413.0f);
}

static FRect encounterPromptButtonRect(const FRect &box, int idx) {
	float s = box.width() / 402.0f;
	float x = (idx == 0 ? 70.0f : 235.0f) * s, y = 167.0f * s;
	return FRect(box.x() + x, box.y() + y, box.x() + x + 125.0f * s, box.y() + y + 24.0f * s);
}

static FRect worldMapSideButtonRect(const FRect &panel, int idx) {
	float y = 384.0f + float(idx) * 27.0f;
	return worldMapFramePx(panel, 657.0f, y, 782.0f, y + 24.0f);
}

static FRect worldMapPageButtonRect(const FRect &panel, int page) {
	return worldMapSideButtonRect(panel, page);
}

static FRect charCreateNameBoxRect(const FRect &panel) {
	return FRect(float2(panel.x() + 368.0f, panel.y() + 12.0f),
				 float2(panel.ex() - 24.0f, panel.y() + 40.0f));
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
	float y0 = panel.y() + h * (324.0f / 472.0f);
	float y1 = panel.y() + h * (346.0f / 472.0f);
	float tx = x0 + float(tab_idx) * tab_w;
	return FRect(tx, y0, tx + tab_w - 2.0f, y1);
}

static FRect charSheetDoneBtnRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * (320.0f / 800.0f), panel.y() + h * (442.0f / 472.0f),
				 panel.x() + w * (445.0f / 800.0f), panel.y() + h * (466.0f / 472.0f));
}

static FRect charSheetCancelBtnRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * (450.0f / 800.0f), panel.y() + h * (442.0f / 472.0f),
				 panel.x() + w * (575.0f / 800.0f), panel.y() + h * (466.0f / 472.0f));
}

// ui25: SAVE (0x458b40: genericGui_save at (base + 0x159, 0x1ba) = (645, 442), not in MP or VIEW
// mode; 0x45b0a0 shows it only for a creator-built character), as wide as DONE
static FRect charSheetSaveBtnRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * (645.0f / 800.0f), panel.y() + h * (442.0f / 472.0f),
				 panel.x() + w * (770.0f / 800.0f), panel.y() + h * (466.0f / 472.0f));
}

static FRect charSheetSkillPlusRect(const FRect &row) {
	float sx = row.width() / 254.0f;
	return FRect(row.ex() - 15.0f * sx, row.y(), row.ex() - sx, row.ey());
}

static FRect charSheetSkillMinusRect(const FRect &row) {
	float sx = row.width() / 254.0f;
	return FRect(row.ex() - 31.0f * sx, row.y(), row.ex() - 17.0f * sx, row.ey());
}

static FRect skilldexPanelRect(float2 vp_size) {
	float bar_x = floor((vp_size.x - 1024.0f) * 0.5f);
	float h = min(vp_size.y - 128.0f, 472.0f);
	float w = h * (200.0f / 472.0f);
	float px = min(vp_size.x, bar_x + 912.0f) - w;
	float py = vp_size.y - 128.0f - h;
	return FRect(px, py, px + w, py + h);
}

static FRect skilldexCloseBtnRect(const FRect &panel) {
	float w = panel.width(), h = panel.height();
	return FRect(panel.x() + w * (17.0f / 200.0f), panel.y() + h * (434.0f / 472.0f),
				 panel.x() + w * (169.0f / 200.0f), panel.y() + h * (458.0f / 472.0f));
}

static FRect skilldexRowRect(const FRect &panel, int i) {
	float sx = panel.width() / 200.0f, sy = panel.height() / 472.0f;
	float y = panel.y() + (87.0f + i * 38.0f) * sy;
	return FRect(panel.x() + 17.0f * sx, y, panel.x() + 184.0f * sx, y + 32.0f * sy);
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
	// Retail: the unit's .ent / .mis "Display Name" through characters.txt (name_CORE_raider
	// = "Raider"; r3, v_hl_*), not the FreeFT proto
	if(!actor->retailDisplayName().empty())
		if(const char *name =
			   locale::get(("name_" + actor->retailDisplayName()).c_str(), nullptr);
		   name && *name)
			return name;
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
	float sx = panel.x() + w * ((626.0f + col_idx * 80.0f) / 800.0f);
	float sy = panel.y() + h * ((36.0f + row_idx * 131.0f) / 472.0f);
	return FRect(sx, sy, sx + w * (75.0f / 800.0f), sy + h * (100.0f / 472.0f));
}

static FRect charSheetSkillRowRect(const FRect &panel, int idx) {
	float sx = panel.width() / 800.0f, sy = panel.height() / 472.0f;
	float y = panel.y() + (68.0f + idx * 10.0f) * sy;
	return FRect(panel.x() + 339.0f * sx, y, panel.x() + 593.0f * sx, y + 10.0f * sy);
}

static FRect hudCrtRect(float2 vp_size) {
	float bar_x = floor((vp_size.x - 1024.0f) * 0.5f);
	float bar_y = vp_size.y - 128.0f;
	return FRect(bar_x + 122.0f, bar_y + 15.0f, bar_x + 336.0f, bar_y + 115.0f);
}

// Retail shows the visible 800x472 world in a 102x60 blue rectangle.
// Use the same projection for drawing and click-to-pan.
static float radarScale(float zoom) { return zoom * 0.128f; }

static FRect hudRadarZoomInRect(const FRect &crt) {
	return FRect(crt.ex() - 12, crt.y(), crt.ex(), crt.y() + 12);
}

static FRect hudRadarZoomOutRect(const FRect &crt) {
	return FRect(crt.ex() - 12, crt.ey() - 13, crt.ex(), crt.ey() - 1);
}

// Retail squad tabs (btn/squad_Up / squad_Dn, 80x30) sit in the recessed slot along the top of
// the game bar: six tabs fill bar x 348..833 (retail shot 12_mission1_live at 800x600).
static FRect squadTabRect(float2 vp_size, int idx) {
	float bar_x = floor((vp_size.x - 1024.0f) * 0.5f);
	float bar_y = vp_size.y - 128.0f;
	constexpr float tab_w = 80.0f;
	constexpr float tab_h = 30.0f;
	constexpr float step = 81.0f;
	float x = bar_x + 348.0f + float(idx) * step;
	float y = bar_y;
	return FRect(x, y, x + tab_w, y + tab_h);
}

// Retail loot screen (retail_lab r3_loot): back/lequip (the soldier, left) beside back/rloot
// (the container, right), unscaled above the game bar. Both item columns are the inventory's bare
// 2-column list (rows ~36 px); DONE (lequip) and TAKE ALL (rloot) are btn/med lamp plates at the
// bottom; the left CRT is the soldier's character panel, the right one the container.
struct LootLayout {
	float2 origin;
	static constexpr int cols = 2, rows = 10, per_page = cols * rows;

	FRect lequip() const { return FRect(origin, origin + float2(401.0f, 472.0f)); }
	FRect rloot() const { return FRect(origin + float2(400.0f, 0.0f), origin + float2(801.0f, 473.0f)); }
	FRect cell(bool right, int i) const {
		float x = (right ? 626.0f : 22.0f) + float(i % cols) * 70.0f;
		float y = 46.0f + float(i / cols) * 36.0f;
		return FRect(origin + float2(x, y), origin + float2(x + 68.0f, y + 36.0f));
	}
	FRect leftCrt() const { return FRect(origin + float2(212.0f, 32.0f), origin + float2(370.0f, 276.0f)); }
	FRect rightCrt() const { return FRect(origin + float2(430.0f, 34.0f), origin + float2(584.0f, 160.0f)); }
	FRect armour() const { return FRect(origin + float2(222.0f, 330.0f), origin + float2(356.0f, 386.0f)); }
	FRect done() const { return FRect(origin + float2(220.0f, 432.0f), origin + float2(345.0f, 457.0f)); }
	FRect takeAll() const { return FRect(origin + float2(442.0f, 432.0f), origin + float2(567.0f, 457.0f)); }
	FRect scroll(bool right, bool down) const {
		float x = (right ? 742.0f : 142.0f) + (down ? 18.0f : 0.0f);
		return FRect(origin + float2(x, 434.0f), origin + float2(x + 15.0f, 449.0f));
	}
	// The item lists scroll by pixels like retail's WInventoryListBox (0x6ce000 / 0x6ce1d0,
	// game/retail_list_scroll.h): `scroll` is the pixel offset of the first row
	static constexpr int row_px = 36, page_px = rows * row_px;
	static int contentPx(int count) { return (count + cols - 1) / cols * row_px; }
	FRect list(bool right) const {
		FRect first = cell(right, 0), last = cell(right, cols - 1);
		return FRect(first.min(), float2(last.ex(), first.y() + float(page_px)));
	}
	FRect cellAt(bool right, int i, int scroll_px) const {
		FRect c = cell(right, i);
		float2 off(0.0f, float(scroll_px));
		return FRect(c.min() - off, c.max() - off);
	}
	// Index of the item cell under `p` (visible rows only), or -1
	int cellIndexAt(bool right, float2 p, int scroll_px, int count) const {
		if(!pointInRect(p, list(right)))
			return -1;
		int first_row = scroll_px / row_px;
		for(int i = first_row * cols; i < count && i < (first_row + rows + 1) * cols; i++)
			if(pointInRect(p, cellAt(right, i, scroll_px)))
				return i;
		return -1;
	}
};

// One entry of the retail item list: the bare picture centred in its cell (shrunk to fit), a
// stack's small white "x N" at the lower right (r3_inv, r3_loot, r3_barter3)
static void drawRetailItemCell(Canvas2D &canvas, const Item &item, int count, const FRect &cell) {
	FRect uv;
	if(auto tex = item.isDummy() ? PVImageView() : item.guiImage(false, uv)) {
		float2 sz(tex->size2D().x * uv.width(), tex->size2D().y * uv.height());
		float scale = min(1.0f, min(cell.width() / max(1.0f, sz.x), cell.height() / max(1.0f, sz.y)));
		sz *= scale;
		float2 pos = (float2)(int2)(cell.center() - sz * 0.5f);
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(pos, pos + sz), uv);
	}
	canvas.setMaterial({});
	if(count > 1) {
		const auto &font = res::getFont("liberation_16");
		string text = stdFormat("x %d", count);
		const float k = res::textScale(0.62f);
		float2 tp(cell.ex() - float(font.evalExtents(text).width()) * k, cell.ey() - float(font.lineHeight()) * k - 1.0f);
		canvas.pushViewMatrix();
		canvas.mulViewMatrix(translation(float3(tp.x, tp.y, 0.0f)) * scaling(float3(k, k, 1.0f)));
		res::drawText(font, canvas, float2(0.0f, 0.0f), {Color(235, 235, 235), ColorId::black}, text);
		canvas.popViewMatrix();
	}
}

// Small green CRT type (~10 px): liberation_16 at 2/3 scale
static void drawCrtLine(Canvas2D &canvas, float2 pos, const string &text, Color col = Color(110, 235, 110)) {
	const auto &font = res::getFont("liberation_16");
	const float k = res::textScale(0.66f);
	canvas.pushViewMatrix();
	canvas.mulViewMatrix(translation(float3(pos.x, pos.y, 0.0f)) * scaling(float3(k, k, 1.0f)));
	res::drawText(font, canvas, float2(0.0f, 0.0f), {col, Color(0, 0, 0, 160)}, text);
	canvas.popViewMatrix();
}

// Retail btn/med plate (125x25) with its red lamp and the gold stencil label
static void drawRetailMedButton(Canvas2D &canvas, const FRect &r, const string &label, bool hover,
								bool enabled = true) {
	FColor tint = enabled ? FColor(1.0f, 1.0f, 1.0f, 1.0f) : FColor(0.6f, 0.6f, 0.6f, 1.0f);
	float2 bar_size(125.0f, 25.0f);
	if(auto back = res::getGuiTexture("btn/med/7")) {
		canvas.setMaterial({back, IColor(tint), SimpleBlendingMode::normal});
		canvas.addFilledRect(r);
		bar_size = float2(back->size2D());
	}
	if(auto led = res::getGuiTexture(hover && enabled ? "btn/med/dn" : "btn/med/up")) {
		float2 lsz = float2(led->size2D()) * float2(r.width() / bar_size.x, r.height() / bar_size.y);
		canvas.setMaterial({led, IColor(tint), SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(r.min(), r.min() + lsz));
	}
	canvas.setMaterial({});
	res::getFont("transformers_20")
		.draw(canvas, FRect(r.x() + r.width() * 0.22f, r.y() + 1.0f, r.ex() - 4.0f, r.ey()),
			  {enabled ? Color(232, 196, 104) : Color(120, 110, 95), ColorId::black, HAlign::center,
			   VAlign::center},
			  label);
}

// The green CRT picture of an entity (container / trader / corpse): its own sprite tinted
// like the soldier figure (retail r3_loot shows the chest, r3_barter3 the trader)
static void drawGreenSpriteFigure(Canvas2D &canvas, const FRect &box, const Sprite &spr, int seq,
								  const SpriteColors *colors) {
	if(spr.isPartial() || spr.size() == 0)
		return;
	if(seq < 0 || seq >= spr.size() || spr.frameCount(seq) <= 0)
		return;
	// First real image of the sequence (frame entries with id < 0 are events)
	int frame = 0;
	while(frame < spr.frameCount(seq) && spr.frame(seq, frame).id < 0)
		frame++;
	if(frame >= spr.frameCount(seq))
		return;
	int dir = spr.dirCount(seq) > 1 ? spr.dirCount(seq) * 3 / 8 : 0;
	FRect uv;
	if(auto tex = spr.getFrame(seq, frame, dir, uv, colors)) {
		IRect srect = spr.getRect(seq, frame, dir);
		float2 sz(srect.width(), srect.height());
		float scale = min(1.5f, min(box.width() / max(1.0f, sz.x), box.height() / max(1.0f, sz.y)));
		sz *= scale;
		float2 pos = (float2)(int2)(box.center() - sz * 0.5f);
		canvas.setMaterial({tex, IColor(FColor(0.35f, 1.0f, 0.40f, 1.0f)), SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(pos, pos + sz), uv);
		canvas.setMaterial({});
	}
}

static void drawGreenEntityFigure(Canvas2D &canvas, const FRect &box, const Entity *ent) {
	if(!ent)
		return;
	int seq = 0;
	if(const auto *actor = dynamic_cast<const Actor *>(ent)) {
		seq = actor->proto().animId(Action::idle, Stance::stand, actor->inventory().weapon().classId());
		if(seq < 0)
			seq = actor->proto().simpleAnimId(Action::idle, Stance::stand);
	}
	drawGreenSpriteFigure(canvas, box, ent->sprite(), seq, ent->spriteColors());
}

static LootLayout lootLayout(float2 vp_size) {
	LootLayout out;
	out.origin = float2(floor(max(0.0f, (vp_size.x - 801.0f) * 0.5f)),
						floor(max(0.0f, vp_size.y - 128.0f - 472.0f)));
	return out;
}

// Retail barter (retail_lab ROUND 3 shot r3_barter3): the loot screen's two item columns (lequip
// x 0-190 = soldier, rloot x 612-800 = trader) and CRTs (soldier stats / trader), with
// back/Barter (422x292) over the lower centre: the soldier's offer box, the vault emblem, the
// trader's offer box with their $ totals, and OFFER / DONE.
struct BarterLayout : LootLayout {
	static constexpr int offer_cols = 2, offer_rows = 3, offer_page = offer_cols * offer_rows;
	FRect barter() const { return FRect(origin + float2(190.0f, 180.0f), origin + float2(612.0f, 472.0f)); }
	FRect offerCell(bool trader, int i) const {
		float x = (trader ? 486.0f : 200.0f) + float(i % offer_cols) * 60.0f;
		float y = 200.0f + float(i / offer_cols) * 58.0f;
		return FRect(origin + float2(x, y), origin + float2(x + 56.0f, y + 54.0f));
	}
	FRect offerValue(bool trader) const {
		float x = trader ? 498.0f : 212.0f;
		return FRect(origin + float2(x, 382.0f), origin + float2(x + 100.0f, 402.0f));
	}
	FRect offer() const { return FRect(origin + float2(223.0f, 436.0f), origin + float2(346.0f, 458.0f)); }
	FRect close() const { return FRect(origin + float2(441.0f, 436.0f), origin + float2(564.0f, 458.0f)); }
};

static BarterLayout barterLayout(float2 vp_size) {
	BarterLayout out;
	out.origin = lootLayout(vp_size).origin;
	return out;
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

// The briefing page reserves a 409-pixel text column at (280, 71) in the 800x472 frame.
static FRect pipboyBriefingTextRect(const FRect &panel) {
	float scale = panel.width() / 800.0f;
	float2 pos = panel.min() + float2(280, 71) * scale;
	return FRect(std::round(pos.x), std::round(pos.y), std::round(pos.x + 409.0f * scale),
				 std::round(pos.y + 308.0f * scale));
}

static FRect pipboyBriefingArrowRect(const FRect &text, bool up) {
	float x = text.ex();
	float y = up ? text.y() - 1.0f : text.ey() - 10.0f;
	return FRect(x, y, x + 11.0f, y + 9.0f);
}

static FRect pipboyStartMissionRect(const FRect &text) {
	float scale = text.width() / 409.0f;
	float cx = text.x() + std::round(217.0f * scale);
	float cy = text.ey() + std::round(46.0f * scale);
	return FRect(cx - 96.0f, cy - 14.0f, cx + 96.0f, cy + 14.0f);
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

// Retail message window (WTutor, back/Tutor): r3_m1p "Failure", r3_m1s "Success", r3_m1u
// "Debrief", r4_tutor_long_text / r4_tut4..8 (scrolling), r4_end_failure_window. The art is
// drawn at its native size at the top centre of the 800x600 game view (panel (200,0)); no dim.
// Offsets below are relative to the panel and were read off the retail shots.
static FRect tutorialPanelRect(float2 vp_size, float = 0.0f) {
	float2 size(400.0f, 470.0f);
	if(auto tex = res::getGuiTexture("back/Tutor"))
		size = float2(tex->size2D());
	float2 tl(std::floor((vp_size.x - size.x) * 0.5f),
			  max(0.0f, std::floor((vp_size.y - 132.0f - size.y) * 0.5f)));
	return FRect(tl, tl + size);
}

// Text clip area: lines are cut pixel-wise at y 38 and 306 (r4_tut5)
static FRect tutorialCrtRect(const FRect &panel) {
	return FRect(panel.min() + float2(40.0f, 38.0f), panel.min() + float2(350.0f, 306.0f));
}

// DONE: btn/small plate (125x24) at (220,430)
static FRect tutorialDoneBtnRect(const FRect &panel) {
	return FRect(panel.min() + float2(220.0f, 430.0f), panel.min() + float2(345.0f, 454.0f));
}

namespace {
	// Green scrollbar (r4_tutor_long_text): up arrow rows y 40..44, frame (352,49)-(363,295)
	// in (15,62,0), thumb x 354..360 travelling y 52..292 in (36,148,0) with (18,74,0) edges,
	// down arrow rows y 297..301; arrows 9 px wide centred on x 357
	constexpr float msg_text_x = 44.0f, msg_wrap_w = 305.0f;
	constexpr float msg_track_y0 = 52.0f, msg_track_y1 = 292.0f;
	struct RetailMessageScroll {
		string text;			 // text the state belongs to (reset when it changes)
		float scroll = 0.0f;	 // pixels
		float max_scroll = 0.0f; // set by the last draw
		float thumb_h = 0.0f;
		bool dragging = false;
		float drag_y = 0.0f, drag_scroll = 0.0f;
	};
	RetailMessageScroll s_msg_scroll;

	FRect msgUpArrowRect(const FRect &p) { return FRect(p.min() + float2(352, 38), p.min() + float2(363, 47)); }
	FRect msgDownArrowRect(const FRect &p) { return FRect(p.min() + float2(352, 295), p.min() + float2(363, 304)); }
	FRect msgTrackRect(const FRect &p) { return FRect(p.min() + float2(352, 49), p.min() + float2(363, 295)); }
	FRect msgThumbRect(const FRect &p) {
		const auto &st = s_msg_scroll;
		float travel = msg_track_y1 - msg_track_y0 - st.thumb_h;
		float y = msg_track_y0 + (st.max_scroll > 0.0f ? travel * st.scroll / st.max_scroll : 0.0f);
		return FRect(p.min() + float2(354.0f, y), p.min() + float2(361.0f, y + st.thumb_h));
	}
}

// Message-window text: retail keeps the spaces as written (two after a full stop) and the
// text-box tags (r4_tut5: "Now click DONE" in yellow #FFFF00 on #3CF800). The colour table is
// the parser's (BOS.exe 0x720360, sys/retail_markup.h); <C-> goes back to the box's green.
static const Color s_msg_green(60, 248, 0);

static string msgStripCodes(const string &text) {
	string out;
	for(int i = 0; i < (int)text.size(); i++) {
		if(int len = retail_markup::tagLength(text, i)) {
			i += len - 1;
			continue;
		}
		out.push_back(text[i]);
	}
	return out;
}

vector<string> msgWrapLines(const Font &font, const string &text, float max_width) {
	vector<string> lines;
	for(size_t start = 0; start <= text.size();) {
		size_t nl = text.find('\n', start);
		string para = text.substr(start, nl == string::npos ? string::npos : nl - start);
		string line;
		bool has_word = false;
		for(size_t ws = 0; ws <= para.size();) {
			size_t sp = para.find(' ', ws);
			string word = para.substr(ws, sp == string::npos ? string::npos : sp - ws);
			string candidate = has_word ? line + " " + word : word;
			if(has_word && !word.empty() &&
			   float(font.evalExtents(msgStripCodes(candidate)).width()) > max_width) {
				while(!line.empty() && line.back() == ' ')
					line.pop_back();
				lines.push_back(line);
				line = word;
			} else {
				line = std::move(candidate);
			}
			has_word = true;
			if(sp == string::npos)
				break;
			ws = sp + 1;
		}
		lines.push_back(line);
		if(nl == string::npos)
			break;
		start = nl + 1;
	}
	return lines;
}

// Draws one line, switching colour at the codes; returns the colour at the end of the line
Color msgDrawLine(Canvas2D &canvas, const Font &font, float2 pos, const string &line, Color col,
				  Color box) {
	auto width = [&](const string &t) {
		return t.empty() ? 0.0f : float(font.evalExtents(t + "|").width() - font.evalExtents("|").width());
	};
	string shown, run;
	auto flush = [&]() {
		if(!run.empty())
			res::drawText(font, canvas, pos + float2(width(shown), 0.0f), {col, ColorId::black}, run);
		shown += run;
		run.clear();
	};
	for(int i = 0; i < (int)line.size(); i++) {
		if(int len = retail_markup::tagLength(line, i)) {
			flush();
			if(auto tc = retail_markup::tagColor(Str(line).substr(i + 1, len - 2), box))
				col = *tc;
			i += len - 1;
			continue;
		}
		run.push_back(line[i]);
	}
	flush();
	return col;
}

// Draws the message window. Returns false when the art is missing.
static bool drawRetailMessageWindow(Canvas2D &canvas, const string &title, const string &body,
									bool centre_short = true) {
	auto tex = res::getGuiTexture("back/Tutor");
	if(!tex)
		return false;
	float2 vp_size = float2(canvas.viewport().size());
	FRect panel = tutorialPanelRect(vp_size);
	canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(panel);
	canvas.setMaterial({});

	const auto &font = res::getFont("liberation_16");
	FRect crt = tutorialCrtRect(panel);
	string text = title.empty() ? body : title + "\n\n" + body;
	auto &st = s_msg_scroll;
	if(st.text != text)
		st = {text};
	vector<string> lines = msgWrapLines(font, text, msg_wrap_w);
	// 11 px a line as in retail (fnt_monitor glyph height + 1)
	float line_h = float(font.lineHeight()) + 1.0f;
	float content_h = 2.0f + line_h * float(lines.size()) + 6.0f;
	float area_h = crt.height();
	st.max_scroll = max(0.0f, content_h - area_h);
	st.scroll = clamp(st.scroll, 0.0f, st.max_scroll);
	// Display World Text centres a short text vertically (r4_end_failure_window, r3_m1s); the
	// Debrief starts at the top (r4_end_debrief_window, r3_m1u); long texts start at the top
	float y = crt.y() + 2.0f - st.scroll;
	if(st.max_scroll <= 0.0f && centre_short)
		y = crt.y() + std::floor((area_h - line_h * float(lines.size())) * 0.5f) + 2.0f;
	canvas.setScissorRect(IRect((int)crt.x(), (int)crt.y(), (int)crt.ex(), (int)crt.ey()));
	Color col = s_msg_green;
	for(auto &line : lines) {
		if(y + line_h > crt.y() && y < crt.ey())
			col = msgDrawLine(canvas, font, float2(panel.x() + msg_text_x, y), line, col, s_msg_green);
		else if(line.find('<') != string::npos)
			col = msgDrawLine(canvas, font, float2(-10000.0f, y), line, col, s_msg_green);
		y += line_h;
	}
	canvas.setScissorRect(none);

	if(st.max_scroll > 0.0f) {
		float track = msg_track_y1 - msg_track_y0;
		st.thumb_h = std::floor(track * area_h / content_h);
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		float2 o = panel.min();
		const FColor arrow_col(Color(33, 137, 0)), frame_col(Color(15, 62, 0)),
			thumb_col(Color(36, 148, 0)), edge_col(Color(18, 74, 0));
		for(int r = 0; r < 5; r++) { // 1, 3, 5, 7, 9 px rows
			canvas.addFilledRect(FRect(o + float2(357 - r, 40 + r), o + float2(358 + r, 41 + r)), arrow_col);
			canvas.addFilledRect(FRect(o + float2(357 - r, 301 - r), o + float2(358 + r, 302 - r)), arrow_col);
		}
		FRect frame = msgTrackRect(panel);
		canvas.addFilledRect(FRect(frame.x(), frame.y(), frame.ex(), frame.y() + 1), frame_col);
		canvas.addFilledRect(FRect(frame.x(), frame.ey() - 1, frame.ex(), frame.ey()), frame_col);
		canvas.addFilledRect(FRect(frame.x(), frame.y(), frame.x() + 1, frame.ey()), frame_col);
		canvas.addFilledRect(FRect(frame.ex() - 1, frame.y(), frame.ex(), frame.ey()), frame_col);
		FRect thumb = msgThumbRect(panel);
		canvas.addFilledRect(thumb, edge_col);
		canvas.addFilledRect(FRect(thumb.x() + 1, thumb.y(), thumb.ex() - 1, thumb.ey()), thumb_col);
		canvas.setMaterial({});
	}

	FRect done_btn = tutorialDoneBtnRect(panel);
	if(auto bar = res::getGuiTexture("btn/small/1")) {
		canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(done_btn);
	}
	float led_w = done_btn.width() * (27.0f / 125.0f);
	if(auto led = res::getGuiTexture("btn/small/up")) {
		canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(done_btn.x(), done_btn.y(), done_btn.x() + led_w,
								   done_btn.y() + done_btn.height() * 22.0f / 24.0f));
	}
	canvas.setMaterial({});
	res::getFont(res::retailFonts() ? "bos_medium" : "transformers_20")
		.draw(canvas, FRect(done_btn.x() + 32.0f, done_btn.y(), done_btn.ex(), done_btn.ey()),
			  {Color(230, 200, 75), ColorId::black, HAlign::left, VAlign::center},
			  locale::get("genericGui_done", "DONE"));
	return true;
}

// DONE bar of the message window (drawRetailMessageWindow)
FRect retailMessageDoneRect(float2 vp_size) { return tutorialDoneBtnRect(tutorialPanelRect(vp_size)); }

// Message-window scrolling (r4_tut4..8): mouse wheel, the arrows, dragging the thumb, clicks on
// the track. Returns true when the event was used.
bool retailMessageScrollInput(const InputEvent &event, float2 vp_size) {
	auto &st = s_msg_scroll;
	if(st.max_scroll <= 0.0f)
		return false;
	FRect panel = tutorialPanelRect(vp_size);
	float2 mpos = float2(event.mousePos());
	float line_h = float(res::getFont("liberation_16").lineHeight()) + 1.0f;
	auto scrollBy = [&](float d) { st.scroll = clamp(st.scroll + d, 0.0f, st.max_scroll); };
	if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
		scrollBy(event.mouseWheel() > 0 ? -3.0f * line_h : 3.0f * line_h);
		return true;
	}
	if(st.dragging) {
		if(event.mouseButtonUp(InputButton::left)) {
			st.dragging = false;
			return true;
		}
		if(event.isMouseEvent() || event.isMouseOverEvent()) {
			float travel = max(1.0f, msg_track_y1 - msg_track_y0 - st.thumb_h);
			st.scroll = clamp(st.drag_scroll + (mpos.y - st.drag_y) * st.max_scroll / travel, 0.0f,
							  st.max_scroll);
			return true;
		}
	}
	if(!event.mouseButtonDown(InputButton::left))
		return false;
	if(pointInRect(mpos, msgUpArrowRect(panel))) {
		scrollBy(-line_h);
		return true;
	}
	if(pointInRect(mpos, msgDownArrowRect(panel))) {
		scrollBy(line_h);
		return true;
	}
	if(pointInRect(mpos, msgThumbRect(panel))) {
		st.dragging = true;
		st.drag_y = mpos.y;
		st.drag_scroll = st.scroll;
		return true;
	}
	if(pointInRect(mpos, msgTrackRect(panel))) {
		float page = tutorialCrtRect(panel).height() - line_h;
		scrollBy(mpos.y < msgThumbRect(panel).y() ? -page : page);
		return true;
	}
	return false;
}

static float2 worldMapNodePos(const FRect &map_rect, int page, int idx) {
	int p = clamp(page, 0, s_world_map_pages_count - 1);
	int i = clamp(idx, 0, s_world_map_nodes_per_page - 1);
	const auto &n = s_world_map_pages[p][i];
	return float2(map_rect.x() + (n.nx - s_world_map_scroll.x) * map_rect.width(),
				  map_rect.y() + (n.ny - s_world_map_scroll.y) * map_rect.height());
}

// Screen position of a retail world-map pixel position (bos.cam Loc space) on a page
static float2 worldMapPxToPageNorm(int page, float2 px) {
	const FRect &view = s_world_map_views[clamp(page, 0, s_world_map_pages_count - 1)];
	float2 map_size{float(game::retail::world_map_width), float(game::retail::world_map_height)};
	return (px / map_size - view.min()) / view.size();
}

static float2 worldMapPxPos(const FRect &map_rect, int page, float2 px) {
	float2 n = worldMapPxToPageNorm(page, px);
	return float2(map_rect.x() + (n.x - s_world_map_scroll.x) * map_rect.width(),
				  map_rect.y() + (n.y - s_world_map_scroll.y) * map_rect.height());
}

// Screen radius of a location circle: FreeFT draws the 37-px core locations at 22 px, so the
// fired specials (Z 20, T 25 map px; FINDINGS R7.1) are scaled alike
static float worldMapSpecialRadius(const game::retail::Location &loc) {
	return 22.0f * float(loc.radius) / 37.0f;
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

// Retail State 1 (UnCovered, "Set Mission State"): drawn as a circle labelled "Unknown"
// (mission_unknown, 0x6bc114), not in the location list; entering it makes it Visited
static bool isWorldNodeUncovered(const CampaignState &state, int page, int idx, Str cur_map) {
	if(isWorldNodeUnlocked(state, page, idx, cur_map))
		return false;
	int p = clamp(page, 0, s_world_map_pages_count - 1);
	int i = clamp(idx, 0, s_world_map_nodes_per_page - 1);
	const auto &node = s_world_map_pages[p][i];
	for(const auto &um : state.uncovered_missions) {
		string map = game::retail::mapForKey(um);
		if(mapNamesMatch(um, node.map_file) || (!map.empty() && mapNamesMatch(map, node.map_file)))
			return true;
	}
	return false;
}

// Retail CampaignMission Color (+0x10) as drawn on the world map: bos.cam gives the bunkers
// (0, 1, 0.6), every other record has the default green 0x8bde28; "Mission Complete"
// (0x6a84e0) turns a location grey (0.8, 0.8, 0.8). Screen colours measured on r4_m05_wm /
// r3_wm_t3 (green 5,220,3; bunker 4,220,132; complete 177,176,175).
static Color worldMapLocationColor(const CampaignState &state, const char *map_file) {
	if(isMissionCompleted(state.completed_missions, map_file))
		return Color(177, 176, 175);
	const auto *rloc = game::retail::findLocationByMap(map_file);
	return rloc && rloc->is_bunker ? Color(4, 220, 132) : Color(5, 220, 3);
}

// Rows of the world map's right-hand location list (BOS.exe 0x6b52be): campaign +0xcd in order
// (CampaignState::visited_locations); the "unlock all" cheat (0x6b5d60) lists every record
struct WorldMapListRow {
	string map_file, label;
	FRect rect;
};
static vector<string> worldMapListMaps(const CampaignState &state) {
	if(!state.unlock_all_missions)
		return state.visited_locations;
	vector<string> out;
	for(int i = 0; i < game::retail::g_location_count; i++)
		if(game::retail::g_locations[i].kind == game::retail::LocationKind::core)
			out.push_back(toLower(string(game::retail::g_locations[i].map_file)));
	return out;
}
static string worldMapListLabel(const string &map_file) {
	for(int p = 0; p < s_world_map_pages_count; p++)
		for(int i = 0; i < s_world_map_nodes_per_page; i++)
			if(mapNamesMatch(map_file, s_world_map_pages[p][i].map_file))
				return s_world_map_pages[p][i].name;
	const auto *loc = game::retail::findLocationByMap(map_file);
	return loc && loc->name[0] ? string(loc->name) : map_file;
}
template <class Font>
static vector<WorldMapListRow> worldMapListRows(const CampaignState &state, const FRect &crt,
												const Font &font) {
	vector<WorldMapListRow> rows;
	float iy = crt.y() + 6.0f, ix = crt.x() + 6.0f, h = float(font.lineHeight()) + 4.0f;
	for(const auto &map : worldMapListMaps(state)) {
		rows.push_back({map, worldMapListLabel(map), FRect(ix, iy, crt.ex() - 2.0f, iy + h)});
		iy += h;
	}
	return rows;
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

// The recruit screen's pool: available recruits not in the squad and allowed by the
// player's rank (retail hides the others)
static vector<RetailRecruit> recruitPool(const CampaignState &state) {
	vector<RetailRecruit> out;
	auto *sp = SinglePlayerMode::activeInstance();
	int rank = sp ? sp->brotherhoodRankIndex() : 99;
	for(auto &rec : recruiterList(state)) {
		bool in_squad = std::find(state.squad_roster.begin(), state.squad_roster.end(), rec.name) !=
						state.squad_roster.end();
		bool rank_ok = state.unlock_all_missions || recruitMinRankToBrotherhoodIdx(rec.min_rank_idx) <= rank;
		if(!in_squad && rank_ok)
			out.push_back(rec);
	}
	return out;
}

// Retail recruit screen (back/RecruitSingle, r4_recruit1..3), offsets in the 800x600 frame:
// the pool grid 4 portraits (75x100) a row from (40,100); the selected portrait at (464,93)
// with the hire / dismiss arrows at (417,103) / (417,146) and VIEW (btn/small) at (437,64);
// the name, a rule and the description from (427,201) in green; the squad 2 x 3 from
// (625,92) stepping 80 / 130; DONE (btn/small) at (652,557). The selected portrait is
// green, the others dim; hovering a pool portrait shows its name and rank.
namespace {
	struct RecruitLayout {
		float2 o;
		static constexpr int grid_cols = 4, grid_rows = 3;
		FRect at(float x, float y, float w, float h) const {
			return FRect(o + float2(x, y), o + float2(x + w, y + h));
		}
		FRect grid(int i) const { return at(40 + 75 * (i % grid_cols), 100 + 100 * (i / grid_cols), 75, 100); }
		FRect squad(int j) const { return at(625 + 80 * (j % 2), 92 + 130 * (j / 2), 75, 100); }
		FRect preview() const { return at(464, 93, 75, 100); }
		FRect hire() const { return at(417, 103, 24, 20); }
		FRect dismiss() const { return at(417, 146, 24, 20); }
		FRect view() const { return at(437, 64, 125, 24); }
		FRect done() const { return at(652, 557, 125, 24); }
		FRect gridArea() const { return at(30, 82, 350, 368); }
	};
	RecruitLayout recruitLayout(float2 vp) {
		return {float2(std::floor((vp.x - 800.0f) * 0.5f), std::floor((vp.y - 600.0f) * 0.5f))};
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

	// (FreeFT opened its class panel here on a net client; retail starts with RECRUITS, mp12)

	if(singlePlayerMode()) {
		m_fow_enabled = true;
		initFogOfWar();
		updateFogOfWar();
		loadLocaleStrings();
		Str map_name = m_world->mapName();
		// A loaded save continues the mission: no briefing
		auto restored = takeSaveJustLoaded();
		// Frame the arrival zone in the visible area above the tactical bar.
		// Keep explicit camera requests and restored games independent of arrival.
		if(restored == SaveRestore::none) {
			const auto *zone = m_world->refEntity<Trigger>(singlePlayerMode()->arrivalSpawnZone());
			if(zone && zone->tag() == "SinglePlayerSpawn") {
				FBox box = zone->boundingBox();
				float3 anchor = asXZY(box.center().xz(), box.y());
				m_view_pos = int2(worldToScreen(anchor)) - resolution / 2 + int2(0, 64);
			}
		}
		if(restored != SaveRestore::none) {
			// Saved on the world map (location Wastelands): back on it
			if(restored == SaveRestore::world_map)
				m_hub_modal = HubModal::world_map;
		} else if(map_name == "tut1.xml") {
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
							 "Eliminate all hostile targets using your squad. Press F1-F6 to select "
							 "squad members and F12 to select them all."));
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
		} else if(singlePlayerMode()->mapStateRestored() &&
				  isMissionCompleted(SinglePlayerMode::campaignState().completed_missions,
									 string(map_name).c_str())) {
			// Retail re-entry of a completed location (0x6a85d0 -> load type 3): the saved
			// map, no new briefing
		} else if(mapStem(map_name).starts_with("mission")) {
			m_pipboy_is_premission = true;
			string title = missionDisplayTitle(map_name);
			string fallback = stdFormat(
				"%s\n\nObjective: Neutralize all hostile forces in the sector and reach the Exit "
				"Grid to return to your Brotherhood Bunker.",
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
	return m_tactical_pause || m_dialogue_open || m_speech.open || m_world_text.open || m_hub_modal != HubModal::none ||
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

// Retail swapHands (U, BOS.exe 0x477cd0): the active hand index toggles; the items stay in
// their hands. No AP (retail lab: U left the AP LEDs unchanged).
void Controller::trySwapActiveWeapon(Actor *actor) {
	if(!actor || actor->isDead())
		return;
	if(auto *sp = singlePlayerMode(); sp && sp->isEnemyTurn())
		return;
	int hand = 1 - actor->inventory().activeHand();
	if(singlePlayerMode()) { // applies at once, also on the (paused) inventory screen
		const_cast<ActorInventory &>(actor->inventory()).setActiveHand(hand);
		actor->replicate();
		return;
	}
	m_world->sendOrder(EquipItemOrder::selectHand(hand), actor->ref());
}

// The item in a hand is used: skill kits and lockpicks start their skill's targeting (retail
// "USE ON"), books / chems / stimpaks / traps are used by the soldier (from the hand stack, which
// refills from the backpack when it runs out).
void Controller::useHandItem(Actor *actor, int hand) {
	auto *sp = singlePlayerMode();
	auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode);
	if((!sp && !dmc) || !actor || actor->isDead() || hand < 0 || hand >= ActorInventory::num_hands)
		return;
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	if(inv.handEmpty(hand))
		return;
	Item item = inv.handItem(hand);
	if(item.type() == ItemType::weapon)
		return;
	// Retail use-item command (type 4, 0x548c40): CanUseItem (vfunc 0x570) on the item first;
	// in a hand that needs the hand's arm (Hand1 left, Hand2 right) and an unbroken item
	if(auto why = actor->retailCanUse(item, hand); why != RetailUseReason::ok) {
		showHudNotification(locale::get(retailUseReasonKey(why), retailUseReasonText(why)));
		return;
	}
	if(item.type() == ItemType::other) {
		auto &proto = static_cast<const OtherItemProto &>(item.proto());
		// Skilldex rows: 1 lockpick, 4 firstAid, 5 doctor, 7 repair
		int row = proto.skill_use == "firstAid" ? 4 :
				  proto.skill_use == "doctor"	? 5 :
				  proto.skill_use == "repair"	? 7 :
				  proto.category == "lockpick"	? 1 :
												  -1;
		if(row != -1) {
			beginSkilldexSkill(row);
			return;
		}
	}
	if(dmc) {
		// MP: the server uses the item (traps, detonator, stimpak; DeathMatchServer::useMpHandItem)
		dmc->sendUseHandItem(actor->ref(), hand);
		return;
	}
	int count = inv.handCount(hand);
	inv.unequipHand(hand);
	bool handled = false, ok = sp->useRetailItem(actor, item, handled);
	if(!handled) {
		string low = toLower(item.id() + " " + item.name());
		ok = low.find("stimpak") != string::npos || low.find("stimpack") != string::npos ?
				 sp->useStimpak(actor) :
				 sp->useUtilityItem(actor);
	}
	if(!ok)
		showHudNotification(stdFormat("Cannot use %s right now.", item.name().c_str()), 2.0f,
							true);
	// Back into the hand: what is left of the stack, or a refill from the backpack
	if(int id = inv.find(item); id != -1 && inv.handEmpty(hand)) {
		int left = ok ? count - 1 : count;
		inv.equipHand(id, hand, left > 0 ? left : inv[id].count);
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
	// MP: only the Skilldex (the server runs the skills), the steal window and the character
	// sheet
	if(!singlePlayerMode() &&
	   !((modal == HubModal::skilldex || modal == HubModal::char_sheet ||
		  (modal == HubModal::loot_transfer && m_loot_steal)) &&
		 dynamic_cast<DeathMatchClient *>(m_game_mode)))
		return;
	m_dialogue_open = false;
	m_pipboy_is_premission = false;
	m_drag_selecting = false;
	m_cc_editing_name = false;
	if(modal == HubModal::world_map && m_hub_modal != HubModal::world_map)
		singlePlayerMode()->worldMapEntered(); // retail: +20 min on entering the world map
	m_hub_modal = modal;
	m_modal_status.clear();
	if(modal != HubModal::encounter_prompt) {
		m_travel_active = false;
		m_wm_flash = false;
		m_travel_encounter_checked = false;
		m_travel_progress = 0.0f;
	}
	if(modal == HubModal::recruit) {
		m_recruit_scroll = 0;
		m_recruit_sel = recruit_sel_squad; // the leader (r4_recruit1)
	}
	if(modal == HubModal::char_sheet && !singlePlayerMode()) {
		m_mp_levelup.clear();
		m_perk_scroll = 0;
	} else if(modal == HubModal::char_sheet) {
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
		auto squad_px = SinglePlayerMode::worldMapSquadPx(m_world->mapName());
		if(squad_px && !mapNamesMatch(m_world->mapName(), node.map_file)) {
			// At an encounter spot or a special's marker: the page whose view holds it
			for(int p = 0; p < s_world_map_pages_count; p++) {
				float2 n = worldMapPxToPageNorm(p, *squad_px);
				if(n.x >= 0.0f && n.x <= 1.0f && n.y >= 0.0f && n.y <= 1.0f) {
					m_world_map_page = p;
					break;
				}
			}
			revealWorldFogAround(m_world_map_page, worldMapPxToPageNorm(m_world_map_page, *squad_px));
		} else
			revealWorldFogAround(m_world_map_page, float2(node.nx, node.ny));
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

void Controller::openStealWindow(EntityRef victim) {
	m_loot_target_ref = victim;
	m_loot_vehicle = false;
	m_loot_steal = true;
	if(auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode))
		m_steal_caught_seen = dmc->stealCaughtCount();
	openHubModal(HubModal::loot_transfer);
	if(m_hub_modal != HubModal::loot_transfer)
		m_loot_steal = false;
}

void Controller::closeHubModal() {
	m_hub_modal = HubModal::none;
	m_recruit_view.clear();
	if(m_chr_save_screen)
		m_chr_save_screen->close();
	m_barter_drag = {};
	m_loot_drag = {};
	m_move_items = {};
	m_cc_editing_name = false;
	m_modal_status.clear();
	m_charsheet_has_snapshot = false;
	m_charsheet_alloc_history.clear();
	m_travel_active = false;
	m_wm_flash = false;
	m_travel_encounter_checked = false;
	m_travel_progress = 0.0f;
	m_travel_target_map.clear();
	m_encounter_map.clear();
	m_loot_target_ref = EntityRef();
	m_loot_left_focus = false;
	m_loot_vehicle = false;
	m_loot_steal = false;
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

// Retail: a General (Is General) opens the Pip-Boy with the briefings of the missions he has
// opened (BOS.exe 0x4cf4b0 -> WPipboy gui mode 0xb); the bunker Pip-Boy shows the same list.
void Controller::openGeneralPipboy() {
	const auto &state = SinglePlayerMode::campaignState();
	string body;
	std::set<string> seen;
	for(int p = 0; p < s_world_map_pages_count; p++)
		for(int i = 0; i < s_world_map_nodes_per_page; i++) {
			const auto &node = s_world_map_pages[p][i];
			string stem = mapStem(node.map_file);
			if(!Str(stem).startsWith("mission") || !seen.insert(stem).second)
				continue;
			if(isMissionCompleted(state.completed_missions, node.map_file) ||
			   !isWorldNodeUnlocked(state, p, i, m_world->mapName()))
				continue;
			std::map<string, string> strings;
			std::error_code ec;
			for(fs::path dir : {fs::path(ResManager::instance().dataPath()) / "locale" / "missions" / stem,
								fs::path("data") / "locale" / "missions" / stem}) {
				if(!fs::is_directory(dir, ec))
					continue;
				for(const auto &entry : fs::directory_iterator(dir, ec))
					if(entry.is_regular_file(ec) &&
					   toLowerCopy(entry.path().extension().string()) == ".txt")
						parseLocaleText(readLocaleFileBytes(entry.path()), strings);
				break;
			}
			auto it = strings.find("MISSION_BRIEF");
			if(it == strings.end() || it->second.empty())
				continue;
			if(!body.empty())
				body += "\n\n";
			body += it->second;
		}
	m_pipboy_is_premission = false;
	showDialogue("PIP-BOY 2000 B.E. - BRIEFINGS", body.empty() ? string(" ") : body);
}

void Controller::handleHubModalInput(const InputEvent &event) {
	if(!m_recruit_view.empty() && m_hub_modal != HubModal::char_sheet)
		m_recruit_view.clear();
	if(!m_recruit_view.empty()) {
		// Recruit preview sheet: read only; DONE (or Esc) goes back to the recruit screen with
		// the same selection
		FRect panel = charSheetPanelRect(float2(m_gfx_device.window_ref->size()));
		bool done = event.keyDown(InputKey::esc) ||
					(event.mouseButtonDown(InputButton::left) &&
					 pointInRect(float2(event.mousePos()), charSheetDoneBtnRect(panel)));
		if(done) {
			m_recruit_view.clear();
			int sel = m_recruit_sel, scroll = m_recruit_scroll;
			openHubModal(HubModal::recruit);
			m_recruit_sel = sel;
			m_recruit_scroll = scroll;
		}
		return;
	}
	if(m_hub_modal == HubModal::save_slots) {
		handleSaveScreenInput(event);
		return;
	}
	// keys.cfg save / load / quickSave / quickLoad also work on the world map (retail saves
	// there: "R3 WorldMap after M1", location Wastelands)
	if(m_hub_modal == HubModal::world_map && !m_travel_active &&
	   event.type() == InputEventType::key_down) {
		bool alt = event.pressed(InputModifier::lalt) || event.pressed(InputModifier::ralt);
		bool ctrl = event.pressed(InputModifier::lctrl) || event.pressed(InputModifier::rctrl);
		bool shift = event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
		if(const char *fn = retail_keys::match(event.key(), alt, ctrl, shift)) {
			string f = fn;
			if(f == "save" || f == "load") {
				openSaveScreen(f == "load");
				return;
			}
			if(f == "quickSave") {
				quickSaveCampaign();
				return;
			}
			if(f == "quickLoad") {
				quickLoadCampaign();
				return;
			}
		}
	}
	// Esc cancels an open MOVE ITEMS box only, not the screen under it
	if(m_move_items.active && event.keyDown(InputKey::esc)) {
		m_move_items.active = false;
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
	// MP: the steal window and the character sheet (level-up spending) also run on a client
	bool mp_modal = !sp && ((m_hub_modal == HubModal::loot_transfer && m_loot_steal) ||
							m_hub_modal == HubModal::char_sheet);
	if(!sp && !mp_modal) {
		closeHubModal();
		return;
	}
	auto &state = SinglePlayerMode::campaignState();
	float2 vp_size = float2(m_gfx_device.window_ref->size());

	if(m_hub_modal == HubModal::recruit) {
		// Retail recruit screen (see RecruitLayout): click a pool or squad portrait to select
		// it, the right arrow hires the selected recruit, the left arrow dismisses the selected
		// squad member (not the leader), DONE / Esc closes. Recruits are free (bos.cam).
		const auto pool = recruitPool(state);
		RecruitLayout lay = recruitLayout(vp_size);
		int page = RecruitLayout::grid_cols * RecruitLayout::grid_rows;
		int max_scroll = max(0, ((int)pool.size() - page + RecruitLayout::grid_cols - 1) /
									RecruitLayout::grid_cols * RecruitLayout::grid_cols);
		m_recruit_scroll = clamp(m_recruit_scroll, 0, max_scroll);
		if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
			int delta = event.mouseWheel() > 0 ? -RecruitLayout::grid_cols : RecruitLayout::grid_cols;
			m_recruit_scroll = clamp(m_recruit_scroll + delta, 0, max_scroll);
			return;
		}
		if(!event.mouseButtonDown(InputButton::left))
			return;
		float2 mpos = float2(event.mousePos());
		for(int i = 0; i < page && m_recruit_scroll + i < (int)pool.size(); i++)
			if(pointInRect(mpos, lay.grid(i))) {
				m_recruit_sel = m_recruit_scroll + i;
				return;
			}
		for(int j = 0; j < sp->pcCount() && j < 6; j++)
			if(pointInRect(mpos, lay.squad(j))) {
				m_recruit_sel = recruit_sel_squad + j;
				return;
			}
		if(pointInRect(mpos, lay.hire()) && m_recruit_sel >= 0 && m_recruit_sel < (int)pool.size()) {
			const auto &rec = pool[m_recruit_sel];
			if(sp->pcCount() < 6 && sp->recruitMember(rec.name, 0, rec.actor_proto)) {
				updatePC();
				m_recruit_sel = recruit_sel_squad + sp->pcCount() - 1;
			}
			return;
		}
		if(pointInRect(mpos, lay.dismiss()) && m_recruit_sel > recruit_sel_squad) {
			int j = m_recruit_sel - recruit_sel_squad; // the leader (0) stays
			if(j < (int)state.squad_roster.size() && sp->dismissMember(state.squad_roster[j])) {
				updatePC();
				m_recruit_sel = -1;
			}
			return;
		}
		if(pointInRect(mpos, lay.view()) && m_recruit_sel >= recruit_sel_squad) {
			retailSelectMember(m_recruit_sel - recruit_sel_squad, false);
			openHubModal(HubModal::char_sheet);
			return;
		}
		// VIEW on a recruit not hired yet: the full sheet of the recruit (r4_recruit3)
		if(pointInRect(mpos, lay.view()) && m_recruit_sel >= 0 && m_recruit_sel < (int)pool.size() &&
		   sp->recruitPreviewRPG(pool[m_recruit_sel].name)) {
			m_recruit_view = pool[m_recruit_sel].name;
			m_hub_modal = HubModal::char_sheet;
			m_perk_scroll = 0;
			m_charsheet_tab = 0;
			m_modal_status.clear();
			return;
		}
		if(pointInRect(mpos, lay.done()))
			closeHubModal();
	} else if(m_hub_modal == HubModal::merchant) {
		// Retail barter (WBarterTable): click an item to put its stack on (or take it off) the
		// tables; OFFER swaps the tables when the soldier's side is worth at least the trader's,
		// GAMBLE (gambling traders) bets them. Items on the tables leave their columns.
		auto stock = barterTraderStock();
		Actor *actor = getActor();
		auto player_items = barterPlayerItems();
		int inv_size = (int)player_items.size();
		const Actor *npc = m_world->refEntity<Actor>(m_barter_trader);
		bool in_scrip = !npc || (npc->retailNpc() & (Actor::npc_barter_scrip | Actor::npc_quarter_master));
		bool qm = barterTraderIsQM();

		auto offeredCount = [&](bool trader, int idx) {
			int n = 0;
			for(const auto &e : trader ? m_barter.trader_offer : m_barter.player_offer)
				if(e.source_index == idx && !e.auto_scrip)
					n += e.count;
			return n;
		};
		auto stackCount = [&](bool trader, int idx) {
			if(trader)
				return idx >= 0 && idx < (int)stock.size() ? stock[idx].count : 0;
			return idx >= 0 && idx < inv_size ? player_items[idx].second : 0;
		};
		auto offeredFrom = [&](bool trader, int idx) {
			return offeredCount(trader, idx) >= stackCount(trader, idx);
		};
		// amount < 0: ask with the retail MOVE ITEMS box when more than one would move
		auto stage = [&](bool trader, int idx, int amount = -1) {
			const Item *item = nullptr;
			int count = 0;
			if(trader) {
				if(idx < 0 || idx >= (int)stock.size())
					return;
				item = &stock[idx].item;
				count = stock[idx].count;
			} else {
				if(!actor || idx < 0 || idx >= inv_size)
					return;
				item = &player_items[idx].first;
				count = player_items[idx].second;
			}
			// Only the trader's currency is taken: pull tabs, or BOS scrip for Brotherhood
			// traders (quartermasters make their scrip change themselves)
			bool scrip = item->id() == "brotherhood_scrip", tabs = item->id() == "ringpulls";
			if((tabs && in_scrip) || (scrip && !in_scrip) || (scrip && qm)) {
				m_modal_status = locale::get("barter_badItem", "I'm not interested in that");
				return;
			}
			int remaining = count - offeredCount(trader, idx);
			if(remaining <= 0)
				return;
			if(amount < 0 && remaining > 1) {
				openMoveItems(trader, false, idx, remaining, *item);
				return;
			}
			int n = amount < 0 ? remaining : min(amount, remaining);
			if(n <= 0)
				return;
			m_modal_status.clear();
			for(auto &e : trader ? m_barter.trader_offer : m_barter.player_offer)
				if(e.source_index == idx && !e.auto_scrip) {
					e.count += n;
					refreshBarterTable();
					return;
				}
			hud::BarterOfferEntry oe;
			oe.label = item->name().empty() ? item->id() : item->name();
			oe.proto_id = item->id();
			oe.proto_type = item->proto().protoId();
			oe.count = n;
			oe.source_index = idx;
			if(trader)
				m_barter.addTraderOffer(oe);
			else
				m_barter.addPlayerOffer(oe);
			refreshBarterTable();
		};

		BarterLayout lay = barterLayout(vp_size);
		constexpr int page = BarterLayout::per_page;
		// Scroll positions are pixels (LootLayout::cellAt, retail WInventoryListBox)
		constexpr int page_px = BarterLayout::page_px, step = BarterLayout::row_px;
		auto visible = [&](bool trader) {
			vector<int> out;
			int n = trader ? (int)stock.size() : inv_size;
			for(int i = 0; i < n; i++)
				if(!offeredFrom(trader, i))
					out.push_back(i);
			return out;
		};
		auto shown = visible(false), shown_t = visible(true);
		auto content = [&](bool trader) {
			return BarterLayout::contentPx(trader ? (int)shown_t.size() : (int)shown.size());
		};
		m_merchant_sell_scroll = retail_list::clampScroll(m_merchant_sell_scroll, content(false), page_px);
		m_merchant_buy_scroll = retail_list::clampScroll(m_merchant_buy_scroll, content(true), page_px);
		auto scrollPane = [&](bool trader, int delta) {
			int &scroll = trader ? m_merchant_buy_scroll : m_merchant_sell_scroll;
			scroll = retail_list::clampScroll(scroll + delta, content(trader), page_px);
		};

		if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
			// Only over an item list (0x6ce1d0); an item icon swallows it during a drag (0x490b40)
			float2 mpos = float2(event.mousePos());
			for(bool trader : {false, true}) {
				if(!pointInRect(mpos, lay.list(trader)))
					continue;
				int &scroll = trader ? m_merchant_buy_scroll : m_merchant_sell_scroll;
				if(m_barter_drag.active &&
				   lay.cellIndexAt(trader, mpos, scroll,
								   trader ? (int)shown_t.size() : (int)shown.size()) >= 0)
					break;
				scroll = retail_list::wheelScroll(scroll, event.mouseWheel(), content(trader), page_px);
			}
			return;
		}
		auto unstage = [&](bool trader, int i, int amount = -1) {
			auto &offer = trader ? m_barter.trader_offer : m_barter.player_offer;
			if(i < 0 || i >= (int)offer.size())
				return;
			if((!trader && qm && offer[i].is_money) || (trader && offer[i].auto_scrip))
				return;
			if(amount < 0 && offer[i].count > 1) {
				ProtoIndex pidx = findProto(offer[i].proto_id, offer[i].proto_type);
				openMoveItems(trader, true, i, offer[i].count, pidx.isValid() ? Item(pidx) : Item());
				return;
			}
			int n = amount < 0 ? offer[i].count : min(amount, offer[i].count);
			if(n <= 0)
				return;
			if(n < offer[i].count)
				offer[i].count -= n;
			else if(trader)
				m_barter.removeTraderOffer(i);
			else
				m_barter.removePlayerOffer(i);
			refreshBarterTable();
		};
		// Retail MOVE ITEMS box: modal while open
		if(m_move_items.active) {
			MoveItemsBox done = m_move_items;
			if(int n = moveItemsInput(event); n > 0) {
				if(done.from_table)
					unstage(done.trader, done.index, n);
				else
					stage(done.trader, done.index, n);
			}
			return;
		}
		// Drag & drop (retail, Manual p. 24): items go from an inventory to its owner's side of
		// the table and back, "only ... into the inventory of their current owner". A press
		// without a drag keeps the click-to-move.
		if(event.mouseButtonUp(InputButton::left) && m_barter_drag.active) {
			auto drag = m_barter_drag;
			m_barter_drag = {};
			float2 mpos = float2(event.mousePos());
			bool trader = drag.pane == 1 || drag.pane == 3;
			bool from_table = drag.pane >= 2;
			FRect table(lay.offerCell(trader, 0).min() - float2(6.0f),
						lay.offerCell(trader, BarterLayout::offer_page - 1).max() + float2(6.0f, 30.0f));
			FRect column(lay.cell(trader, 0).min() - float2(10.0f, 30.0f),
						 lay.cell(trader, page - 1).max() + float2(10.0f, 30.0f));
			if(distance(mpos, drag.start) < 4.0f) {
				if(from_table)
					unstage(trader, drag.index);
				else
					stage(trader, drag.index);
			} else if(!from_table && pointInRect(mpos, table)) {
				stage(trader, drag.index);
			} else if(from_table && pointInRect(mpos, column)) {
				unstage(trader, drag.index);
			}
			return;
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			auto startDrag = [&](int pane, int index) {
				m_barter_drag.active = true;
				m_barter_drag.pane = pane;
				m_barter_drag.index = index;
				m_barter_drag.start = mpos;
			};
			for(bool trader : {false, true}) {
				if(!pointInRect(mpos, lay.list(trader)))
					continue;
				const auto &list = trader ? shown_t : shown;
				int idx = lay.cellIndexAt(trader, mpos,
										  trader ? m_merchant_buy_scroll : m_merchant_sell_scroll,
										  (int)list.size());
				if(idx >= 0)
					startDrag(trader ? 1 : 0, list[idx]);
				return;
			}
			for(int i = 0; i < BarterLayout::offer_page; i++) {
				if(pointInRect(mpos, lay.offerCell(false, i))) {
					if(i < (int)m_barter.player_offer.size())
						startDrag(2, i);
					return;
				}
				if(pointInRect(mpos, lay.offerCell(true, i))) {
					if(i < (int)m_barter.trader_offer.size())
						startDrag(3, i);
					return;
				}
			}
			for(bool trader : {false, true})
				for(bool down : {false, true})
					if(pointInRect(mpos, lay.scroll(trader, down))) {
						scrollPane(trader, down ? step : -step);
						return;
					}
			if(pointInRect(mpos, lay.offer())) {
				if(m_barter_gamble)
					executeGamble();
				else
					executeBarterOffer();
				m_merchant_sell_scroll = m_merchant_buy_scroll = 0;
				return;
			}
			if(pointInRect(mpos, lay.close())) {
				closeHubModal();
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

		if(event.keyDown(InputKey::tab)) {
			m_world_map_page = (m_world_map_page + 1) % s_world_map_pages_count;
			s_world_map_scroll = float2();
			m_modal_status.clear();
			return;
		}

		// A leg in retail map pixels from where the squad stands (a location, an encounter
		// spot or a fired special's marker) to `to_px`
		auto beginTravelLeg = [&](const string &to_map, float2 to_px) {
			int page = clamp(m_world_map_page, 0, s_world_map_pages_count - 1);
			m_travel_from_idx = findCurrentWorldMapNode(m_world->mapName(), page);
			string from_map = m_world->mapName();
			auto from_px = SinglePlayerMode::worldMapSquadPx(from_map);
			if(!from_px) {
				from_map = s_world_map_pages[page][m_travel_from_idx].map_file;
				from_px = SinglePlayerMode::worldMapLocationPx(from_map);
			}
			m_travel_from_px = from_px ? *from_px : to_px;
			m_travel_to_px = to_px;
			m_travel_progress = 0.0f;
			m_travel_encounter_checked = false;
			m_encounter_map.clear();
			m_wm_flash = false;
			m_travel_active = true;
			m_travel_leg_px = distance(m_travel_from_px, m_travel_to_px);
			sp->beginWorldMapTravelPx(m_travel_from_px, m_travel_to_px, from_map, to_map);
		};

		auto startTravel = [&](int target_idx) {
			if(target_idx < 0 || target_idx >= s_world_map_nodes_per_page)
				return;
			const auto &dest = s_world_map_pages[m_world_map_page][target_idx];
			if(!isWorldNodeUnlocked(state, m_world_map_page, target_idx, m_world->mapName()) &&
			   !isWorldNodeUncovered(state, m_world_map_page, target_idx, m_world->mapName())) {
				m_modal_status = stdFormat("%s is LOCKED. Complete previous mission first.",
										   dest.name);
				return;
			}
			bool here = mapNamesMatch(m_world->mapName(), dest.map_file);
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
			if(here) {
				// Retail 0x6ba580: the squad is on the location, so it is entered again (the
				// map as it was left, CampaignState::map_states)
				closeHubModal();
				m_requested_map = resolved_map;
				return;
			}
			m_travel_to_idx = target_idx;
			m_travel_target_map = resolved_map;
			// The page nodes are bos.cam positions
			float2 map_size(game::retail::world_map_width, game::retail::world_map_height);
			const FRect &view = s_world_map_views[m_world_map_page];
			auto to_px = SinglePlayerMode::worldMapLocationPx(dest.map_file);
			beginTravelLeg(dest.map_file, to_px ? *to_px :
												  (view.min() + float2(dest.nx, dest.ny) * view.size()) *
													  map_size);
			m_modal_status = stdFormat("Traveling to %s...", dest.name);
		};

		// A fired special's marker (FINDINGS R7.1): clicking it with the squad on it re-enters
		// the special's map; elsewhere the squad travels there and the map loads on arrival
		auto clickSpecialMarker = [&](const string &key, float2 marker_px) {
			string map = SinglePlayerMode::resolveMapFile(key);
			if(map.empty()) {
				m_modal_status = stdFormat("Map '%s' not found under data/maps/.", key.c_str());
				return;
			}
			if(mapNamesMatch(m_world->mapName(), key)) {
				closeHubModal();
				m_requested_map = map;
				return;
			}
			m_travel_to_idx = -1;
			m_travel_target_map = map;
			beginTravelLeg(key, marker_px);
		};

		// Retail travels by clicking a known location (no number-key travel)
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			FRect panel = worldMapPanelRect(vp_size);
			for(int p = 0; p < s_world_map_pages_count; p++) {
				if(pointInRect(mpos, worldMapPageButtonRect(panel, p))) {
					m_world_map_page = p;
					s_world_map_scroll = float2();
					m_modal_status.clear();
					return;
				}
			}
			FRect map_rect = worldMapAreaRect(panel);
			for(const auto &[key, marker] : state.special_markers) {
				const auto *loc = game::retail::findLocationByMap(key);
				if(!loc)
					continue;
				float2 p = worldMapPxPos(map_rect, m_world_map_page, float2(marker));
				float r = worldMapSpecialRadius(*loc) + 2.0f;
				FRect label_box(p + float2(-64.0f, r), p + float2(64.0f, r + 18.0f));
				if(pointInRect(mpos, map_rect) &&
				   (lengthSq(mpos - p) <= r * r || pointInRect(mpos, label_box))) {
					clickSpecialMarker(key, float2(marker));
					return;
				}
			}
			// A row of the location list: the squad travels there (0x6b5ba0 -> 0x6ba410 with
			// the record's Loc); its act page is shown
			{
				FRect info_crt = worldMapFramePx(panel, 652.0f, 123.0f, 787.0f, 370.0f);
				const auto &lfont = res::getFont("liberation_16");
				for(const auto &row : worldMapListRows(state, info_crt, lfont))
					if(pointInRect(mpos, row.rect) && pointInRect(mpos, info_crt)) {
						for(int p = 0; p < s_world_map_pages_count; p++)
							for(int i = 0; i < s_world_map_nodes_per_page; i++)
								if(mapNamesMatch(row.map_file, s_world_map_pages[p][i].map_file)) {
									m_world_map_page = p;
									startTravel(i);
									return;
								}
						return;
					}
			}
			for(int i = 0; i < s_world_map_nodes_per_page; i++) {
				float2 npos = worldMapNodePos(map_rect, m_world_map_page, i);
				if(!isWorldNodeUnlocked(state, m_world_map_page, i, m_world->mapName()) &&
				   !isWorldNodeUncovered(state, m_world_map_page, i, m_world->mapName()))
					continue; // Covered: not on the retail map yet
				FRect hit_box(npos - float2(24.0f, 24.0f), npos + float2(24.0f, 24.0f));
				FRect label_box(npos + float2(-64.0f, 22.0f), npos + float2(64.0f, 40.0f));
				if(pointInRect(mpos, hit_box) || pointInRect(mpos, label_box)) {
					startTravel(i);
					return;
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
			if(!pointInRect(mpos, panel) || pointInRect(mpos, skilldexCloseBtnRect(panel))) {
				closeHubModal();
				return;
			}
			for(int i = 0; i < 8; i++) {
				if(pointInRect(mpos, skilldexRowRect(panel, i))) {
					triggerSkilldex(i);
					return;
				}
			}
		}
	} else if(m_hub_modal == HubModal::char_sheet && !sp) {
		if(event.keyDown('l') || event.keyDown('c')) {
			closeHubModal();
			return;
		}
		if(event.keyDown(InputKey::up) || (event.isMouseOverEvent() && event.mouseWheel() > 0))
			m_perk_scroll = max(0, m_perk_scroll - 1);
		if(event.keyDown(InputKey::down) || (event.isMouseOverEvent() && event.mouseWheel() < 0))
			m_perk_scroll++;
		if(event.mouseButtonDown(InputButton::left))
			handleMpCharSheetClick(float2(m_last_mouse_pos));
		return;
	} else if(m_hub_modal == HubModal::char_sheet) {
		if(handleChrSaveInput(event))
			return;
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
			// ui25 / ui26: SAVE (0x45a180) opens the character file dialog (0x4c4170
			// saveChar_title; handleChrSaveInput writes the file, 0x4c4d80)
			if(rpg->creator_built && m_recruit_view.empty() &&
			   pointInRect(mpos, charSheetSaveBtnRect(panel))) {
				if(!m_chr_save_screen)
					m_chr_save_screen.emplace();
				m_chr_save_soldier = soldier_name;
				m_chr_save_screen->setCharacter(soldierSheetName(soldierChrDef(soldier_name, *rpg)));
				m_chr_save_screen->open(SaveLoadScreen::Mode::character, false);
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
				FRect row = charSheetSkillRowRect(panel, i);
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
			// Retail NO (0x6bcde3): travel simply resumes; the Outdoorsman check happened
			// before the prompt (SinglePlayerMode::worldMapTravelStep).
			sp->campaignState().pending_encounter_force.clear();
			if(!m_travel_target_map.empty()) {
				m_hub_modal = HubModal::world_map;
				m_travel_active = true;
				m_encounter_map.clear();
				m_modal_status.clear();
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
			FRect box = encounterPromptBoxRect(worldMapPanelRect(vp_size));
			FRect btn1 = encounterPromptButtonRect(box, 0);
			FRect btn2 = encounterPromptButtonRect(box, 1);
			if(pointInRect(mpos, btn1)) {
				engageEncounter();
				return;
			}
			if(pointInRect(mpos, btn2)) {
				evadeEncounter();
				return;
			}
		}
	} else if(m_hub_modal == HubModal::loot_transfer) {
		Actor *pc_actor = getActor();
		bool vehicle = m_loot_vehicle && sp && sp->vehicleState().active;
		Container *container = vehicle ? nullptr : m_world->refEntity<Container>(m_loot_target_ref);
		Actor *corpse = container || vehicle ? nullptr : m_world->refEntity<Actor>(m_loot_target_ref);
		// Steal window (WSteal, 0x4d9a60): the target is a living unit
		if(corpse && (m_loot_steal ? corpse->isDead() || corpse->isDying() : !corpse->isDead()))
			corpse = nullptr;
		if(m_loot_steal)
			container = nullptr, vehicle = false;
		if(!pc_actor || pc_actor->isDead() || (!container && !corpse && !vehicle)) {
			closeHubModal();
			return;
		}
		// One stack move of the steal window (BOS.exe 0x559920); caught closes the window
		auto stealMove = [&](int inv_idx, int count, bool plant) {
			if(sp) {
				bool caught = false;
				string msg = sp->stealItem(pc_actor, corpse, inv_idx, count, plant, caught);
				if(caught) {
					closeHubModal();
					showHudNotification(msg, 3.0f, true);
				} else if(!msg.empty()) {
					m_modal_status = msg;
				}
			} else if(auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode)) {
				dmc->sendSteal(pc_actor->ref(), corpse->ref(), inv_idx, count, plant);
			}
		};

		struct LootEntryRef {
			int kind; // 0=backpack idx, 1=corpse hand (idx), 2=corpse armour, 4=vehicle
			int idx;
			Item item;
			int count;
		};
		auto gatherTargetEntries = [&]() {
			vector<LootEntryRef> out;
			if(vehicle) {
				for(auto &st : vehicleTrunkStacks())
					out.push_back({4, -1, st.first, st.second});
			} else if(container) {
				const Inventory &cinv = container->inventory();
				for(int i = 0; i < cinv.size(); i++) {
					if(!cinv[i].item.isDummy() && cinv[i].count > 0)
						out.push_back({0, i, cinv[i].item, cinv[i].count});
				}
			} else if(corpse && m_loot_steal) {
				// The victim's backpack (its hands and armour are not offered)
				const ActorInventory &cinv = corpse->inventory();
				for(int i = 0; i < cinv.size(); i++)
					if(!cinv[i].item.isDummy() && cinv[i].count > 0)
						out.push_back({0, i, cinv[i].item, cinv[i].count});
			} else if(corpse) {
				// The hand items (a weapon keeps its loaded ammo) and the worn armour
				const ActorInventory &cinv = corpse->inventory();
				for(int h = 0; h < ActorInventory::num_hands; h++)
					if(!cinv.handEmpty(h))
						out.push_back({1, h, cinv.handItem(h), cinv.handCount(h)});
				if(!cinv.armour().isDummy())
					out.push_back({2, -1, cinv.armour(), 1});
				for(int i = 0; i < cinv.size(); i++) {
					if(!cinv[i].item.isDummy() && cinv[i].count > 0)
						out.push_back({0, i, cinv[i].item, cinv[i].count});
				}
			}
			return out;
		};

		auto takeTargetEntry = [&](int slot, int amount = -1) -> bool {
			auto entries = gatherTargetEntries();
			if(slot < 0 || slot >= (int)entries.size())
				return false;
			auto e = entries[slot];
			// Retail MOVE ITEMS box for a stack (Manual p. 21)
			if(amount < 0 && e.count > 1) {
				openMoveItems(true, false, slot, e.count, e.item);
				return false;
			}
			if(amount > 0)
				e.count = min(e.count, amount);
			if(m_loot_steal) {
				stealMove(e.idx, e.count, false);
				return true;
			}
			string item_name = e.item.name().empty() ? e.item.id() : e.item.name();
			if(e.kind == 4) { // the vehicle trunk holds one id per item
				for(int n = 0; n < e.count; n++) {
					auto &trunk = SinglePlayerMode::campaignState().vehicle_trunk;
					auto it = std::find(trunk.begin(), trunk.end(), e.item.id());
					if(it == trunk.end() || !sp->takeFromVehicleTrunk(int(it - trunk.begin())))
						return n > 0;
				}
				return true;
			}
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
					int id = cinv.unequipHand(e.idx);
					if(cinv.isValidId(id))
						cinv.remove(id, e.count);
				} else if(e.kind == 2) {
					int id = cinv.unequip(ItemType::armour);
					if(cinv.isValidId(id))
						cinv.remove(id, 1);
				} else if(cinv.isValidId(e.idx)) {
					cinv.remove(e.idx, e.count);
				}
			}
			m_modal_status = stdFormat("Took %s (x%d).", item_name.c_str(), e.count);
			return true;
		};

		auto storePcEntry = [&](int slot, int amount = -1) {
			auto &pc_inv = const_cast<ActorInventory &>(pc_actor->inventory());
			if(slot < 0 || slot >= pc_inv.size())
				return;
			Item item = pc_inv[slot].item;
			int cnt = pc_inv[slot].count;
			if(item.isDummy() || cnt <= 0)
				return;
			if(amount < 0 && cnt > 1) {
				openMoveItems(false, false, slot, cnt, item);
				return;
			}
			if(amount > 0)
				cnt = min(cnt, amount);
			if(m_loot_steal) {
				stealMove(slot, cnt, true);
				return;
			}
			string item_name = item.name().empty() ? item.id() : item.name();
			if(vehicle) {
				for(int n = 0; n < cnt; n++) {
					int id = pc_inv.find(item);
					if(id == -1 || !sp->storeInVehicleTrunk(id))
						break;
				}
				return;
			}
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
			if(m_loot_steal)
				return; // the steal window moves one stack at a time
			bool looted_any = false;
			bool any_failed = false;
			if(container)
				looted_any = sp->lootNearbyContainer();
			else if(corpse)
				looted_any = sp->lootNearbyCorpse();
			// (the vehicle trunk is drained by the loop below)
			// Ensure the specific open target is also drained if another was closer
			auto remaining = gatherTargetEntries();
			for(int i = (int)remaining.size() - 1; i >= 0; i--) {
				if(takeTargetEntry(i, remaining[i].count))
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

		LootLayout lay = lootLayout(vp_size);
		// Scroll positions are pixels (LootLayout::cellAt, retail WInventoryListBox)
		constexpr int page_px = LootLayout::page_px, step = LootLayout::row_px;
		int left_count = pc_actor->inventory().size();
		int right_count = (int)gatherTargetEntries().size();
		auto content = [&](bool right) {
			return LootLayout::contentPx(right ? right_count : left_count);
		};
		s_loot_left_scroll = retail_list::clampScroll(s_loot_left_scroll, content(false), page_px);
		s_loot_right_scroll = retail_list::clampScroll(s_loot_right_scroll, content(true), page_px);
		auto scrollPane = [&](bool right, int delta) {
			int &scroll = right ? s_loot_right_scroll : s_loot_left_scroll;
			scroll = retail_list::clampScroll(scroll + delta, content(right), page_px);
		};

		if(event.keyDown(InputKey::pageup) || event.keyDown(InputKey::pagedown)) {
			scrollPane(!m_loot_left_focus, event.keyDown(InputKey::pageup) ? -page_px : page_px);
			return;
		}
		if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
			// Only over an item list (0x6ce1d0); an item icon swallows it during a drag (0x490b40)
			float2 mpos = float2(event.mousePos());
			for(bool right : {false, true}) {
				if(!pointInRect(mpos, lay.list(right)))
					continue;
				int &scroll = right ? s_loot_right_scroll : s_loot_left_scroll;
				if(m_loot_drag.active &&
				   lay.cellIndexAt(right, mpos, scroll, right ? right_count : left_count) >= 0)
					break;
				scroll = retail_list::wheelScroll(scroll, event.mouseWheel(), content(right), page_px);
			}
			return;
		}
		// Retail MOVE ITEMS box: modal while open
		if(m_move_items.active) {
			MoveItemsBox done = m_move_items;
			if(int n = moveItemsInput(event); n > 0) {
				if(done.trader)
					takeTargetEntry(done.index, n);
				else
					storePcEntry(done.index, n);
			}
			return;
		}
		// Drag & drop as on the barter screen (Manual p. 24): an item dragged from one column
		// and dropped on the other screen moves there; a press without a drag keeps the
		// click-to-move.
		if(event.mouseButtonUp(InputButton::left) && m_loot_drag.active) {
			auto drag = m_loot_drag;
			m_loot_drag = {};
			float2 mpos = float2(event.mousePos());
			bool click = distance(mpos, drag.start) < 4.0f;
			if(drag.right && (click || pointInRect(mpos, lay.lequip())))
				takeTargetEntry(drag.slot);
			else if(!drag.right && (click || pointInRect(mpos, lay.rloot())))
				storePcEntry(drag.slot);
			return;
		}
		if(event.mouseButtonDown(InputButton::left)) {
			float2 mpos = float2(event.mousePos());
			for(bool right : {false, true}) {
				if(!pointInRect(mpos, lay.list(right)))
					continue;
				int slot = lay.cellIndexAt(right, mpos, right ? s_loot_right_scroll : s_loot_left_scroll,
										   right ? right_count : left_count);
				m_loot_left_focus = !right;
				if(slot >= 0)
					m_loot_drag = {true, right, slot, mpos};
				return;
			}
			for(bool right : {false, true})
				for(bool down : {false, true})
					if(pointInRect(mpos, lay.scroll(right, down))) {
						scrollPane(right, down ? step : -step);
						return;
					}
			if(pointInRect(mpos, lay.takeAll())) {
				takeAll();
				return;
			}
			if(pointInRect(mpos, lay.done())) {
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

float Controller::walkDistance(const Actor *actor, const float3 &target, bool *found,
							   float *climb) const {
	if(found)
		*found = false;
	if(climb)
		*climb = 0.0f;
	if(!actor)
		return 0.0f;
	// Retail grid length (straight + 45-degree segments, as SinglePlayerMode::movementAPCost(from,
	// to)); a detour around obstacles is charged for the tiles actually walked.
	float straight = retailGridPathLength(target.x - actor->pos().x, target.z - actor->pos().z);
	int3 from = (int3)actor->pos(), to = (int3)target;
	if(from == m_walk_cache_from && to == m_walk_cache_to) {
		if(found)
			*found = m_walk_cache_found;
		if(climb)
			*climb = m_walk_cache_climb;
		return m_walk_cache_len;
	}
	Path path;
	float len = straight, climb_len = 0.0f;
	// (the unit's own tile counts as reached: retail 0x55aff0 returns 0 there, no number)
	bool has_path = from == to || (m_world->findPath(path, from, to, actor->ref()) && !path.empty());
	if(has_path && !path.empty()) {
		len = max(straight, path.length());
		climb_len = min(len, path.climbLength());
	}
	m_walk_cache_from = from;
	m_walk_cache_to = to;
	m_walk_cache_len = len;
	m_walk_cache_climb = climb_len;
	m_walk_cache_found = has_path;
	if(found)
		*found = has_path;
	if(climb)
		*climb = climb_len;
	return len;
}

float Controller::moveReserveAP(const Actor *actor) const {
	auto *sp = singlePlayerMode();
	if(!actor || !sp)
		return 0.0f;
	// The mode the attack click would use (pickAttackMode / resolveAttackMode there)
	const Weapon &weapon = actor->inventory().weapon();
	Maybe<AttackMode> mode;
	if(m_prefer_burst) {
		if(weapon.proto().attack_modes & AttackMode::burst)
			mode = AttackMode::burst;
		else if(auto alt = weapon.proto().alternateMeleeMode())
			mode = *alt;
	}
	if(!mode) {
		if(auto valid = actor->validateAttackMode(none))
			mode = *valid;
		else if(auto modes = weapon.attackModes(); modes & AttackMode::single)
			mode = AttackMode::single;
		else if(modes & AttackMode::burst)
			mode = AttackMode::burst;
		else if(modes & AttackMode::throwing)
			mode = AttackMode::throwing;
		else
			mode = AttackMode::punch;
	}
	bool kick_special = *mode == AttackMode::kick && m_prefer_burst && actor->kickWeapon() &&
						actor->kickWeapon()->alternateMeleeMode();
	return float(sp->weaponAPCost(actor, *mode, sp->aimZone(actor), kick_special));
}

void Controller::showHudNotification(string text, float duration, bool log_to_combat) {
	if(text.starts_with("Interface: "))
		return;
	text = stripRetailColorTags(text);
	if(const auto *sp = singlePlayerMode()) {
		const PlayableCharacter *pc = sp->pcAt(sp->activePCIndex());
		text = retail_messages::toRetail(text, m_locale_strings,
										 pc ? pc->character().name() : string());
		if(text.empty())
			return;
	}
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
	stopMusicOverlay(blend_out);
	m_bgm_track.clear();
}

void Controller::stopMusicOverlay(float blend_out) {
	if(m_bgm_overlay) {
		m_bgm_overlay->stop(blend_out);
		m_bgm_overlay.reset();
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

	auto revealFromActor = [&](const Actor *a) {
		if(!a || a->isDead())
			return;
		const FBox box = a->boundingBox();
		float3 pos = asXZY(box.center().xz(), box.y());
		m_fow_ground_y = pos.y;
		// Approximate terrain discovery with the retail perception sphere. A
		// direct sighting beyond it is handled separately at composition time.
		auto [center, radius] = retailSightSphere(pos, a->dir(), a->currentPerception(), false);
		float radius_sq = radius * radius;
		float3 eye = retailSightPoint(box);
		float target_y = eye.y;

		int pc_cx = clamp(int(std::floor(pos.x / s_fow_cell_size)), 0, m_fow_w - 1);
		int pc_cz = clamp(int(std::floor(pos.z / s_fow_cell_size)), 0, m_fow_h - 1);
		for(int cz = max(0, pc_cz - 2); cz <= min(m_fow_h - 1, pc_cz + 2); cz++) {
			for(int cx = max(0, pc_cx - 2); cx <= min(m_fow_w - 1, pc_cx + 2); cx++)
				m_fow_grid[size_t(cz) * size_t(m_fow_w) + size_t(cx)] = 2;
		}

		int min_cx = clamp(int(std::floor((center.x - radius) / s_fow_cell_size)), 0, m_fow_w - 1);
		int max_cx = clamp(int(std::floor((center.x + radius) / s_fow_cell_size)), 0, m_fow_w - 1);
		int min_cz = clamp(int(std::floor((center.z - radius) / s_fow_cell_size)), 0, m_fow_h - 1);
		int max_cz = clamp(int(std::floor((center.z + radius) / s_fow_cell_size)), 0, m_fow_h - 1);

		for(int cz = min_cz; cz <= max_cz; cz++) {
			float wz = (float(cz) + 0.5f) * s_fow_cell_size;
			float dz = wz - center.z;
			float dz2 = dz * dz;
			for(int cx = min_cx; cx <= max_cx; cx++) {
				uint8_t &cell = m_fow_grid[size_t(cz) * size_t(m_fow_w) + size_t(cx)];
				if(cell == 2)
					continue;
				float wx = (float(cx) + 0.5f) * s_fow_cell_size;
				float dx = wx - center.x;
				float dist_sq = dx * dx + dz2;
				if(dist_sq > radius_sq)
					continue;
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
			revealFromActor(a);
		}
	} else if(const Actor *a = getActor()) {
		revealFromActor(a);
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
		sp->worldFogOfWar().revealAround(worldMapGlobalPos(p, norm_pos), has_scout);
	}
}

// Alt+S: the save waits one frame for the picture of the game view (updateSaveShot)
bool Controller::quickSaveCampaign() {
	const auto &cs = SinglePlayerMode::campaignState();
	if(cs.tough_guy && !isBunkerMap()) {
		showHudNotification("Tough Guy mode: saving only allowed in Bunkers!");
		return false;
	}
	if(frame_capture::supported()) {
		m_save_from_world_map = m_hub_modal == HubModal::world_map;
		requestSaveShot();
		m_quicksave_pending = true;
		return true;
	}
	return performQuickSave();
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
	SaveLoadScreen::setLastUsedSlot("quicksave");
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
	if(!sp && actor && !actor->isDead() && skill_id >= 6 && skill_id <= 13 && skill_id != 8) {
		auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode);
		const Actor *patient = target && target->typeId() == EntityId::actor ?
								   static_cast<const Actor *>(target) : nullptr;
		if(!dmc)
			return false;
		if(skill_id != 6 && skill_id != 7) {
			// Lockpick / Steal / Traps / Science / Repair: the server checks the target
			if(skill_id == int(SkillId::traps) && !dynamic_cast<Trigger *>(target)) {
				// Traps on a trap a player set: the server takes the nearest one this player
				// knows in reach (as the campaign's disarmNearbyTrap)
				dmc->sendSkill(actor->ref(), actor->ref(), skill_id);
				return true;
			}
			if(!target)
				return false;
			if(target->ref() != actor->ref() &&
			   distance(actor->boundingBox(), target->boundingBox()) > 24.0f) {
				m_pending_skill_target_ref = target->ref();
				m_pending_skill_id = skill_id;
				m_world->sendOrder(new MoveOrder(int3(target->pos()), true), m_actor_ref);
				showHudNotification("Moving into range to use skill...");
				return true;
			}
			// Steal on a living unit opens the steal window; the server rolls every move
			if(skill_id == int(SkillId::steal)) {
				if(!patient || patient->isDead() || patient == actor)
					return false;
				openStealWindow(patient->ref());
				return true;
			}
			dmc->sendSkill(actor->ref(), target->ref(), skill_id);
			return true;
		}
		if(!patient) {
			showHudNotification("Select a soldier.");
			return false;
		}
		if(patient->ref() != actor->ref() &&
		   distance(actor->pos().xz(), patient->pos().xz()) > 30.0f) {
			m_pending_skill_target_ref = patient->ref();
			m_pending_skill_id = skill_id;
			m_world->sendOrder(new MoveOrder(int3(patient->pos()), true), m_actor_ref);
			showHudNotification("Moving into range to use skill...");
			return true;
		}
		dmc->sendMedicalSkill(actor->ref(), patient->ref(), skill_id);
		return true;
	}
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

	// First Aid / Doctor / Lockpick: retail rules in SinglePlayerMode (AP, kit, roll, heal)
	if(skill_id == int(SkillId::first_aid) || skill_id == int(SkillId::doctor)) {
		Actor *tgt_actor = dynamic_cast<Actor *>(target);
		if(!tgt_actor || tgt_actor->isDead()) {
			showHudNotification("Must be used on a living character.");
			return false;
		}
		string msg = sp->useMedicalSkill(actor, tgt_actor, skill_id);
		if(!msg.empty())
			showHudNotification(msg);
		return !msg.empty();
	}

	if(skill_id == int(SkillId::lockpick)) {
		if(dynamic_cast<Door *>(target) || dynamic_cast<Container *>(target)) {
			string msg = sp->useLockpick(actor, target);
			if(!msg.empty())
				showHudNotification(msg);
			return true;
		}
		// (a nearby lock is picked through useLockpick, which charges the 2 AP)
		if(!sp->disarmOrInteract())
			showHudNotification("Lockpick requires a locked door or container.");
		return true;
	}

	if(skill_id == 10) { // STEAL
		// Retail: Steal on a unit opens the steal window (WSteal 0x4d9a60); every item moved
		// there pays the steal AP and rolls the caught test (SinglePlayerMode::stealItem)
		Actor *victim = dynamic_cast<Actor *>(target);
		if(!victim || victim->isDead() || victim->isDying() || victim == actor) {
			showHudNotification("Nothing nearby to steal from.");
			return false;
		}
		openStealWindow(victim->ref());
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
		if(sp->toggleNearbySwitch(true))
			return true;
		if((rand() % 100) < chance)
			showHudNotification("Science scan complete: no active terminal nearby.");
		else
			showHudNotification("Science check failed.");
		return true;
	}

	if(skill_id == 13) { // REPAIR
		// An item on the ground: its own Repair (0x5c2730), as for a carried one (the walk into
		// range is done above)
		if(auto *ground = dynamic_cast<ItemEntity *>(target)) {
			string msg = sp->repairGroundItem(actor, ground->ref());
			if(!msg.empty())
				showHudNotification(msg);
			return !msg.empty();
		}
		// Retail: the Repair skill is used on a targeted vehicle (Vehicle::Repair 0x58b4c0;
		// Manual "Vehicle Combat": a Tool Kit and the Repair skill). FreeFT's vehicles are not
		// entities, so the click position picks the squad's vehicle.
		float3 vpos;
		EntityRef zone;
		bool on_vehicle = false;
		if(target && dynamic_cast<const Trigger *>(target) &&
		   static_cast<const Trigger *>(target)->classId() == TriggerClassId::vehicle_zone) {
			zone = target->ref() == sp->parkedVehicleZone() ? EntityRef() : target->ref();
			on_vehicle = sp->vehicleZonePos(zone, vpos);
		} else if(!target && m_has_skill_click_pos) {
			on_vehicle = sp->vehicleAt(m_skill_click_pos, 14.0f, zone, vpos);
		}
		m_has_skill_click_pos = false;
		// Repair on a unit (0x579a0b): a non-living one (robot) takes the First Aid path with
		// the Repair skill (halved by the target's Tight Nuts)
		if(Actor *unit = dynamic_cast<Actor *>(target); unit && !unit->isDead() && !unit->isOrganic()) {
			string msg = sp->useMedicalSkill(actor, unit, int(SkillId::repair));
			if(!msg.empty())
				showHudNotification(msg);
			return !msg.empty();
		}
		if(on_vehicle) {
			if(distance(actor->pos().xz(), vpos.xz()) > 24.0f) {
				m_pending_vehicle_repair = true;
				m_pending_repair_zone = zone;
				m_world->sendOrder(new MoveOrder(int3(vpos), true), m_actor_ref);
				showHudNotification("Moving into range to use skill...");
				return true;
			}
			string msg = sp->repairVehicle(actor, zone);
			if(!msg.empty())
				showHudNotification(msg);
			return !msg.empty();
		}
		if(!spendSkillAP())
			return false;
		if(!sp->disarmOrInteract()) {
			string msg = locale::get("log_repairDoesntNeed", "<thing> does not need repairing.");
			if(auto pos = msg.find("<thing>"); pos != string::npos)
				msg.replace(pos, 7, "That");
			showHudNotification(msg);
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
	// Retail: the end of a mission shows only the Debrief window (r3_m1u; the mission's own
	// "Display Debrief" text). FreeFT's "Mission Complete" box with "+500 Brotherhood Scrip ...
	// press [M]" and the "Tutorial complete." box were removed.
	if(tag == "MISSION_COMPLETE")
		return;
	if(tag == "CAMPAIGN_VICTORY") {
		// Retail: mission26 triggers pick the ending (end_A..end_D movie) and go to the Win
		// Screen; there is no ending choice.
		auto *sp = singlePlayerMode();
		char ending = sp ? sp->retailEnding() : 0;
		showDialogue(ending ? stdFormat("VICTORY (Ending %c)", ending) : string("VICTORY"),
					 "The Brotherhood of Steel campaign is complete.");
		return;
	}
	// The tut1 room texts and the tutorial "SUCCESS" box are the maps' own Display World
	// Text actions (TriggerVM::UiRequest); FreeFT's speech-zone dialogs were removed.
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

	// mp30: MP squads are commanded like SP ones: the client's active soldier
	int idx = clamp(m_mp_active_pc, 0, (int)pcs.size() - 1);
	if(const auto *sp = singlePlayerMode())
		idx = clamp(sp->activePCIndex(), 0, (int)pcs.size() - 1);
	else if(const Actor *cur = m_world->refEntity<Actor>(pcs[idx].entityRef());
			!cur || cur->isDead() || cur->isDying()) {
		// the active soldier died: the first living one of the squad
		for(int i = 0; i < (int)pcs.size(); i++)
			if(const Actor *a = m_world->refEntity<Actor>(pcs[i].entityRef());
			   a && !a->isDead() && !a->isDying()) {
				idx = m_mp_active_pc = i;
				m_selected_pcs = {i};
				m_command_all_squad = false;
				break;
			}
	}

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

	if(handleAccuracyGaugeInput(event))
		return;
	if(handleEndScreenInput(event))
		return;
	if(handleWarningBoxInput(event) || handleWorldTextInput(event) || handleSpeechWindowInput(event) || handleGameSetupInput(event) || handleMpRecruitsInput(event) || handleMpConnectingInput(event) || handleTargetWindowInput(event) ||
	   handleTagPickerInput(event) || handlePerkWindowInput(event))
		return;

	if(auto *sp = singlePlayerMode(); sp && sp->isDebriefPending()) {
		float2 vp_size = float2(m_gfx_device.window_ref->size());
		bool msg_window = (bool)res::getGuiTexture("back/Tutor");
		if(msg_window && retailMessageScrollInput(event, vp_size))
			return;
		// Retail message window: only DONE (or Enter / Esc) closes it
		bool click = event.mouseButtonDown(InputButton::left) &&
					 (!msg_window ||
					  pointInRect(float2(event.mousePos()), tutorialDoneBtnRect(tutorialPanelRect(vp_size))));
		if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
		   event.keyDown(InputKey::space) || event.keyDown(InputKey::esc) || click) {
			sp->dismissDebrief();
		}
		return;
	}

	if(m_dialogue_open) {
		// Message window (tutorials, and the plain dialogue window): scrollbar / wheel, DONE;
		// other clicks do nothing
		bool msg_window = !isPipBoyDialogue() && (isTutorialDialogue() ||
						  (m_dialogue_launch_map.empty() && res::getGuiTexture("back/Tutor")));
		if(msg_window) {
			float2 vp_size = float2(m_gfx_device.window_ref->size());
			if(retailMessageScrollInput(event, vp_size))
				return;
			float2 mpos = float2(event.mousePos());
			if(event.mouseButtonDown(InputButton::left)) {
				if(pointInRect(mpos, tutorialDoneBtnRect(tutorialPanelRect(vp_size)))) {
					dismissDialogue();
					return;
				}
				return; // modal: only DONE closes it (Enter / Esc too)
			}
		}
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
				bool briefing = m_pipboy_tab == 0;
				FRect text = briefing ? pipboyBriefingTextRect(panel) : crt;
				FRect up = briefing ? pipboyBriefingArrowRect(text, true) : crtScrollUpBtnRect(crt);
				FRect down = briefing ? pipboyBriefingArrowRect(text, false) : crtScrollDownBtnRect(crt);
				if(pointInRect(mpos, up)) {
					m_dialogue_scroll = max(0, m_dialogue_scroll - 3);
					return;
				}
				if(pointInRect(mpos, down)) {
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
				   briefing && pointInRect(mpos, pipboyStartMissionRect(text))) {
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
		if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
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
			// Retail Say: (whisper, '): the text is spoken over the player's current unit
			// (0x46a0b0 sends 0x12e with its handle), seen by whoever's view shows that unit
			// (retail6 R6.6; mpSayShow). It is not a chat line.
			if(m_mp_chat_mode == 2) {
				const Actor *speaker = getActor();
				if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode); dm && !m_mp_chat_buf.empty())
					dm->sendSay(speaker ? speaker->ref() : EntityRef(), m_mp_chat_buf);
				m_mp_chat_buf.clear();
			}
			if(!m_mp_chat_buf.empty()) {
				// The Team: channel goes through the server's /t command
				static const char *const s_prefix[3] = {"", "/t ", ""};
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
	else if(event.keyDown('r')) {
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
	} else if(event.keyDown('q') || event.keyDown('a') || event.keyDown('z')) {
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
			// mp30: MP: every selected unit (the server pays each one's AP)
			for(EntityRef unit : mpSelectedUnits())
				if(unit != m_actor_ref)
					m_world->sendOrder(new ChangeStanceOrder(target_stance), unit);
		}
	} else if((event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
			   event.keyDown('\'')) &&
			  !singlePlayerMode()) {
		if(dynamic_cast<DeathMatch *>(m_game_mode)) {
			// Retail keys.cfg: return = shout, <shift>return = teamChat, apostrophe = whisper
			bool shifted =
				event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
			m_mp_chat_mode = event.keyDown('\'') ? 2 : shifted ? 1 : 0;
			m_mp_chat_open = true;
			m_mp_chat_ignore_backtick = event.keyDown('\'');
			m_mp_chat_buf.clear();
		}
	} else if(event.keyDown(InputKey::space)) {
		centerCameraOnPC();
	}

	if(m_drag_selecting && (event.isMouseEvent() || event.isMouseOverEvent()))
		m_drag_end = event.mousePos();

	auto fireWeaponAtWorldTarget = [&](Entity *explicit_entity) {
		if(!actor)
			return;
		// useHand1 / useHand2 armed the other hand: the checks below (weapon, ammo, mode, AP)
		// look at that hand while the click is handled; the active hand is put back after
		int use_hand = m_cursor_mode == CursorMode::attack && m_attack_hand >= 0 &&
							   m_attack_hand != actor->inventory().activeHand() ?
						   m_attack_hand :
						   -1;
		auto &click_inv = const_cast<ActorInventory &>(actor->inventory());
		int click_active = click_inv.activeHand();
		if(use_hand >= 0)
			click_inv.setActiveHand(use_hand);
		struct HandGuard {
			ActorInventory &inv;
			int hand;
			bool on;
			~HandGuard() {
				if(on)
					inv.setActiveHand(hand);
			}
		} hand_guard{click_inv, click_active, use_hand >= 0};
		// Retail: Shift on an attack click is the command's run bit (0x49ca56); the fire mode
		// comes from the weapon's mode button only (FreeFT's Shift-burst removed, fin21)
		bool shift_held =
			event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
		bool want_burst = m_prefer_burst;
		auto pickAttackMode = [&](const Actor *a) -> Maybe<AttackMode> {
			if(!a || !want_burst)
				return none;
			const Weapon &weapon = a->inventory().weapon();
			if(weapon.proto().attack_modes & AttackMode::burst)
				return AttackMode::burst;
			// No shift-kick with a weapon: retail kicks only with an empty Hand2 (0x5581a0),
			// whose attack item is the kick (its second mode below is the special kick)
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
			// Retail attack command (0x546760): its run bit (+0x17 bit 0) drives the approach
			// move; the click sets it from Shift and the RUN MODE option (0x49ca56 / 0x499de3)
			order->m_player_command = true;
			if(a) {
				const SoldierRPG *rpg = singlePlayerMode() ?
											singlePlayerMode()->soldierRPGForEntity(a->ref()) :
											nullptr;
				order->m_command_run = retailCommandRun(
					m_config.run_mode, shift_held, a->stance() == Stance::stand,
					rpg && rpg->sneaking, rpg && retailPerkRank(*rpg, "Silent Running") > 0);
			}
			if(a == actor && use_hand >= 0)
				order->m_hand = use_hand;
			return order;
		};

		// fin21: an attack command that will first move to its target (retail 0x546760 ->
		// 0x546100; AttackOrder's approach) pays its AP when the attack runs, after the move
		// (0x54a980), so the click charges nothing for it
		auto commandApproaches = [&](const Actor *a, AttackMode m, const Entity *target) {
			if(!a || !target)
				return false;
			Weapon w = m == AttackMode::kick && a->kickWeapon() ? Weapon(*a->kickWeapon()) :
																  a->inventory().weapon();
			return retailCommandApproaches(w.proto().retailModeRangeTiles(m)) &&
				   distance(a->boundingBox(), target->boundingBox()) > w.range(m) * 0.9f;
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
		} else if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode)) {
			// Manual p. 27: the gunner fires the vehicle's main gun by targeting as usual
			for(const auto &rv : dm->activeVehicles())
				if(rv.client_id == actor->clientId() && rv.has_cannon) {
					dm->fireClientVehicleCannon(rv.client_id, target_pos);
					return;
				}
		}

		auto *sp = singlePlayerMode();
		bool multi_all = sp && m_command_all_squad && sp->pcCount() > 1;
		bool multi_sel = sp && !multi_all && m_selected_pcs.size() > 1;

		if(vector<EntityRef> mp_units = mpSelectedUnits(); mp_units.size() > 1) {
			// mp30: MP: the attack command for each selected unit (the server checks and pays
			// each one's AP, payCtbAP; in TB only the units on their own turn)
			auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode);
			for(EntityRef unit : mp_units) {
				Actor *member_actor = m_world->refEntity<Actor>(unit);
				if(!member_actor || (dmc && dmc->isTurnBased() && !dmc->unitOwnTurn(unit)))
					continue;
				const auto &mw = member_actor->inventory().weapon();
				if(mw.needAmmo() && !mw.hasMeleeAttack() &&
				   member_actor->inventory().ammo().count == 0)
					continue;
				if(!mw.isDummy() &&
				   !member_actor->proto().canUseWeapon(mw.classId(), member_actor->stance()))
					continue;
				Maybe<AttackMode> member_mode = pickAttackMode(member_actor);
				if(entity)
					m_world->sendOrder(makeAttack(member_actor, member_mode, entity->ref()), unit);
				else
					m_world->sendOrder(makeAttack(member_actor, member_mode, target_pos), unit);
			}
			return;
		}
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
				// An empty cattle prod still swings (0 damage, FINDINGS R4.11)
				if(mw.needAmmo() && !mw.hasMeleeAttack() &&
				   member_actor->inventory().ammo().count == 0) {
					out_of_ammo_count++;
					continue;
				}
				if(!mw.isDummy() &&
				   !member_actor->proto().canUseWeapon(mw.classId(), member_actor->stance())) {
					bad_stance_count++;
					continue;
				}
				Maybe<AttackMode> member_mode = pickAttackMode(member_actor);
				float member_ap_cost = float(sp->weaponAPCost(
					member_actor, resolveAttackMode(member_actor, member_mode),
					sp->aimZone(member_actor), kickSpecial(member_actor, member_mode)));
				bool member_approach = commandApproaches(
					member_actor, resolveAttackMode(member_actor, member_mode), entity);
				if(uses_ap && !member_approach) {
					SoldierRPG *mrpg = sp->soldierRPGForEntity(member->entityRef());
					if(!mrpg || mrpg->unconscious || mrpg->ap < member_ap_cost) {
						low_ap = true;
						continue;
					}
					mrpg->ap = max(0.0f, mrpg->ap - member_ap_cost);
				}
				if(entity) {
					auto *member_order = makeAttack(member_actor, member_mode, entity->ref());
					member_order->m_command_ap = member_approach;
					m_world->sendOrder(member_order, member->entityRef());
					// Retail CTB persistent attack, as for the single-soldier click (FINDINGS §1)
					// (retail turrets are actors too)
					if(isOneOf(entity->typeId(), EntityId::actor, EntityId::turret))
						sp->setAutoAttack(member->entityRef(), entity->ref(), member_mode,
										  kickSpecial(member_actor, member_mode), member_ap_cost);
				} else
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
			if(w.isBroken()) {
				showHudNotification(locale::get("log_brokenItem", "That item is broken."));
				return;
			}
			// Retail CanUseItem reasons (ST requirement, crippled arm of the hand / legs)
			if(use_hand < 0 || use_hand == actor->inventory().activeHand())
				if(auto why = actor->retailCanAttackWith(mode && *mode == AttackMode::kick, mode);
				   why != RetailUseReason::ok) {
					showHudNotification(locale::get(retailUseReasonKey(why), retailUseReasonText(why)));
					return;
				}
			// Retail 0x610d20 flag 0x04: a non-weapon item in the active hand (retail bug U2: the
			// exe asked for the missing "CombatBadWeapon"; fixed: combat.txt CombatFailBadWeapon)
			if(!(mode && *mode == AttackMode::kick)) {
				const Item &held = actor->inventory().handItem(actor->inventory().activeHand());
				if(!held.isDummy() && held.type() != ItemType::weapon) {
					showHudNotification(locale::get("CombatFailBadWeapon",
													"Not a weapon, or valid weapon mode."));
					return;
				}
			}
			if(w.needAmmo() && !w.hasMeleeAttack() && actor->inventory().ammo().count == 0) {
				showHudNotification("Out of ammo! Press R to reload.");
				return;
			}
			if(!w.isDummy() && !actor->proto().canUseWeapon(w.classId(), actor->stance())) {
				showHudNotification("Cannot use weapon in current stance.");
				return;
			}
			if(actor->tooCloseFor(w, resolveAttackMode(actor, mode),
								  entity ? entity->pos() : target_pos)) {
				showHudNotification(locale::get("CombatFailTooClose", "Target is too close."));
				return;
			}
			int click_ap_cost = 0;
			bool approach = sp && commandApproaches(actor, resolveAttackMode(actor, mode), entity);
			if(sp) {
				using CM = std::decay_t<decltype(sp->combatMode())>;
				int cur_aim = sp->aimZone(actor);
				m_aim_zone = cur_aim;
				AttackMode eff_mode = resolveAttackMode(actor, mode);
				int ap_cost = sp->weaponAPCost(actor, eff_mode, cur_aim, kickSpecial(actor, mode));
				click_ap_cost = ap_cost;
				if(sp->combatMode() != CM::real_time && !approach && !sp->spendAP(float(ap_cost))) {
					showHudNotification(
						sp->combatMode() == CM::turn_based ?
							stdFormat("Not enough AP to attack (%d AP) - Press ENTER to End Turn",
									  ap_cost) :
							stdFormat("Not enough AP to attack (%d AP)", ap_cost));
					return;
				}
			}
			if(entity) {
				auto *order = makeAttack(actor, mode, entity->ref());
				order->m_command_ap = approach;
				m_world->sendOrder(order, m_actor_ref);
			} else
				m_world->sendOrder(makeAttack(actor, mode, target_pos), m_actor_ref);
			// Retail CTB: the soldier keeps attacking as AP refill (FINDINGS §1)
			if(sp && entity && isOneOf(entity->typeId(), EntityId::actor, EntityId::turret))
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
			m_has_skill_click_pos = !m_isect.empty();
			if(m_has_skill_click_pos)
				m_skill_click_pos = m_screen_ray.at(m_isect.distance());
			executeTargetedSkill(sid, entity);
			return;
		}

		// 2. Attack cursor mode: fire active weapon at clicked actor or ground position
		if(m_cursor_mode == CursorMode::attack) {
			fireWeaponAtWorldTarget(entity);
			return;
		}

		// 3. Move / Default cursor mode
		// Vehicles (Manual p. 26): Ctrl+LMB on a vehicle gets in; Ctrl+LMB on the ground near
		// the vehicle gets out
		if(actor && (event.pressed(InputModifier::lctrl) || event.pressed(InputModifier::rctrl)) &&
		   handleVehicleCtrlClick(actor))
			return;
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

			// mp30: MP: a click on a soldier of our own squad selects it (Shift: adds / removes)
			if(clicked_actor && !singlePlayerMode() && !clicked_actor->isDead() &&
			   dynamic_cast<DeathMatchClient *>(m_game_mode)) {
				for(int i = 0; i < squadCount(); i++)
					if(const PlayableCharacter *member = squadPC(i);
					   member && member->entityRef() == clicked_actor->ref()) {
						retailSelectMember(i, event.pressed(InputModifier::lshift) ||
												  event.pressed(InputModifier::rshift));
						return;
					}
			}
			if(clicked_actor && !m_world->factionsHostile(0, clicked_actor->factionId()) &&
			   !clicked_actor->isDead() &&
			   !m_game_mode->isValidIndex(m_game_mode->findPC(clicked_actor->ref()))) {
				// Retail (BOS.exe 0x4cf4b0): Click Speech, else the General's Pip-Boy, the
				// recruit screen, barter or gamble; other units ignore the click
				handleRetailNpcClick(*clicked_actor);
			} else {
				m_world->sendOrder(new InteractOrder(entity->ref()), m_actor_ref);
			}
		} else if(m_isect.isTile() || (actor && hoveredLadderColumn() != -1)) {
			// TODO: pixel intersect always returns distance == 0
			int3 wpos = m_isect.isTile() ?
							int3(m_screen_ray.at(m_isect.distance()) + float3(0, 0.5f, 0)) :
							int3(actor->pos());
			// Retail 0x49e840: a click on a ladder moves to its far end (the path climbs it)
			if(actor) {
				int column = hoveredLadderColumn();
				const NaviMap *navi =
					column != -1 ? m_world->naviMap(actor->boundingBox()) : nullptr;
				int3 target;
				bool going_up = false;
				if(navi &&
				   m_world->ladders().clickTarget(*navi, column, actor->pos(), target, going_up))
					wpos = target;
			}
			// Game option RUN MODE (Always Walk / Smart Run / Always Run) and Shift: the move
			// command's run bit as retail sets it (0x49ca56, 0x49a7a0; retailCommandRun)
			bool run = false;
			if(actor) {
				bool shift_held =
					event.pressed(InputModifier::lshift) || event.pressed(InputModifier::rshift);
				const SoldierRPG *rpg =
					singlePlayerMode() ? singlePlayerMode()->activeSoldierRPG() : nullptr;
				run = retailCommandRun(m_config.run_mode, shift_held, actor->stance() == Stance::stand,
									   rpg && rpg->sneaking,
									   rpg && retailPerkRank(*rpg, "Silent Running") > 0);
			}
			// Alt (click flag 0x40) is the move command's reserve bit (0x631610 +0x17 bit 2)
			bool alt_held =
				event.pressed(InputModifier::lalt) || event.pressed(InputModifier::ralt);
			auto *sp = singlePlayerMode();
			bool multi_all = sp && m_command_all_squad && sp->pcCount() > 1;
			bool multi_sel = sp && !multi_all && m_selected_pcs.size() > 1;
			// Manual p.13: in CTB "Walking and Running do not cost Action Points"; movement is
			// charged only in the turn-based modes (catalogue row 9).
			bool uses_ap = sp && (sp->combatMode() == CombatMode::turn_based ||
								  sp->combatMode() == CombatMode::itb);

			// Game option FORMATIONS, inverted while F is held
			bool use_formation = m_config.formations_on != m_formation_key_held;
			vector<EntityRef> mp_units = mpSelectedUnits();
			if(mp_units.size() > 1) {
				// mp30: MP: the move command for each selected unit (retail sends it for every
				// selected unit; the server pays each one's TB steps, 0x55ba20)
				int slot = 0;
				for(EntityRef unit : mp_units) {
					const Actor *member_actor = m_world->refEntity<Actor>(unit);
					if(!member_actor)
						continue;
					if(auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode);
					   dmc && dmc->isTurnBased() && !dmc->unitOwnTurn(unit))
						continue;
					int3 offset(0, 0, 0);
					if(slot > 0) {
						int ring = (slot + 1) / 2;
						int side = (slot % 2 == 1) ? 1 : -1;
						offset = int3(side * ring * 3, 0, -ring * 2);
					}
					auto *move = new MoveOrder(wpos + offset, run);
					move->m_ap_reserve = alt_held ? moveReserveAP(member_actor) : 0.0f;
					m_world->sendOrder(move, unit);
					slot++;
				}
			} else if(multi_all && !uses_ap && use_formation) {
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
					int3 member_target = wpos + offset;
					float reserve = 0.0f;
					if(uses_ap) {
						SoldierRPG *mrpg = sp->soldierRPGForEntity(member->entityRef());
						if(!mrpg || mrpg->unconscious ||
						   (mrpg->in_vehicle && pc_idx != sp->activePCIndex()))
							continue;
						// fin22 / fin23: each member pays his steps as he walks and stops where
						// his AP (or the Alt reserve) run out (0x55ba20)
						reserve = alt_held ? moveReserveAP(member_actor) : 0.0f;
						if(!sp->canStartMove(member->entityRef(),
											 walkDistance(member_actor, float3(member_target)),
											 reserve))
							continue;
					}
					auto *move = new MoveOrder(member_target, run);
					move->m_ap_reserve = reserve;
					m_world->sendOrder(move, member->entityRef());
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
				float reserve = 0.0f;
				if(sp && uses_ap && actor) {
					// fin22 / fin23: the move pays each step as it is taken (0x55ba20: it stops
					// at 0 AP, or before the AP drop below the Alt-click reserve of the active
					// weapon mode), so an interrupted move keeps the AP of the steps not taken
					float walk = walkDistance(actor, float3(wpos));
					float move_ap = sp->movementAPCost(walk);
					reserve = alt_held ? moveReserveAP(actor) : 0.0f;
					if(!sp->canStartMove(m_actor_ref, walk, reserve)) {
						showHudNotification(
							sp->combatMode() == CombatMode::turn_based ?
								stdFormat(
									"Not enough AP to move (%.1f AP) - Press ENTER to End Turn",
									move_ap) :
								stdFormat("Not enough AP to move (%.1f AP)", move_ap));
						return;
					}
				}
				auto *move = new MoveOrder(wpos, run);
				move->m_ap_reserve = reserve;
				m_world->sendOrder(move, m_actor_ref);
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
		// mp30: MP squads drag-select too
		if((singlePlayerMode() || (dynamic_cast<DeathMatchClient *>(m_game_mode) && squadCount() > 1)) &&
		   !mouse_over_hud) {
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
			if(singlePlayerMode() || dynamic_cast<DeathMatchClient *>(m_game_mode)) {
				FRect sel_rect(float2(float(min(m_drag_start.x, m_drag_end.x)),
									  float(min(m_drag_start.y, m_drag_end.y))),
							   float2(float(max(m_drag_start.x, m_drag_end.x)),
									  float(max(m_drag_start.y, m_drag_end.y))));
				vector<int> selected_pcs;
				int living_count = 0;
				for(int i = 0; i < squadCount(); i++) {
					const Actor *act = squadActor(i);
					if(!act)
						continue;
					living_count++;
					float2 center_scr = worldToViewport(act->boundingBox().center());
					float2 feet_scr = worldToViewport(act->pos());
					if(pointInRect(center_scr, sel_rect) || pointInRect(feet_scr, sel_rect))
						selected_pcs.push_back(i);
				}
				bool refused = false;
				for(int i : selected_pcs)
					refused |= squadSelectRefused(i);
				if(refused) {
					showHudNotification(singlePlayerMode() ?
											"ITB: finish active soldier's turn first" :
											"It is not this soldier's turn.");
				} else if(selected_pcs.size() >= 2 && (int)selected_pcs.size() >= living_count &&
				   living_count > 1) {
					m_selected_pcs = selected_pcs;
					squadSelect(selected_pcs[0]);
					m_command_all_squad = true;
					showHudNotification(stdFormat("Selected %d squad members (ALL SQUAD)",
												  (int)selected_pcs.size()));
				} else if(selected_pcs.size() >= 2) {
					m_selected_pcs = selected_pcs;
					squadSelect(selected_pcs[0]);
					m_command_all_squad = false;
					showHudNotification(stdFormat("Selected %d of %d squad members",
												  (int)selected_pcs.size(), living_count));
				} else if(selected_pcs.size() == 1) {
					m_selected_pcs = selected_pcs;
					squadSelect(selected_pcs[0]);
					m_command_all_squad = false;
					string name = squadPC(selected_pcs[0]) ?
									  squadPC(selected_pcs[0])->character().name() :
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

bool Controller::handleVehicleCtrlClick(Actor *actor) {
	Segment3F ray(m_screen_ray.origin(), m_screen_ray.at(2048.0f));
	Intersection ground = m_viewer.trace(ray, {Flags::walkable_tile, m_actor_ref});
	if(ground.empty() || !(ground.distance() < (float)inf))
		return false;
	float3 gpos = m_screen_ray.at(ground.distance());
	if(auto *sp = singlePlayerMode()) {
		const auto &vs = sp->vehicleState();
		const auto *rpg = sp->activeSoldierRPG();
		if(vs.active && !(rpg && rpg->in_vehicle))
			return false;
		if(rpg && rpg->in_vehicle) {
			float3 vpos;
			if(vs.active && sp->vehicleWorldPos(vpos) && distance(gpos.xz(), vpos.xz()) <= 40.0f) {
				sp->boardNearbyVehicle(); // the squad gets out
				return true;
			}
			return false;
		}
		EntityRef zone;
		float3 center;
		if(!sp->vehicleAt(gpos, 14.0f, zone, center))
			return false;
		if(distance(actor->pos().xz(), center.xz()) <= 24.0f) {
			sp->boardNearbyVehicle();
		} else {
			m_pending_vehicle_board = true;
			m_world->sendOrder(new MoveOrder(int3(center), true), m_actor_ref);
		}
		return true;
	}
	if(auto *dm = dynamic_cast<DeathMatch *>(m_game_mode)) {
		for(const auto &rv : dm->activeVehicles())
			if(rv.client_id == actor->clientId() && distance(gpos.xz(), rv.pos.xz()) <= 40.0f) {
				dm->dismountClientVehicle(rv.client_id);
				return true;
			}
	}
	return false;
}

void Controller::update(double time_diff) {
	if(m_cursor_mode != CursorMode::attack)
		m_attack_hand = -1; // useHand1 / useHand2 arm only the attack cursor they open
	hud::HudInventory::s_item_skill_target = m_cursor_mode == CursorMode::skill_target &&
										m_active_skill_id == 13;
	updateSaveShot(time_diff);
	mpFollowTurnUnit(); // mp30
	updatePC();
	// MP game end: the in-world won / failed line, then the end screen picture
	if(auto *dmode = dynamic_cast<const DeathMatch *>(m_game_mode); dmode && dmode->isMatchOver())
		m_mp_end_elapsed += time_diff;
	else
		m_mp_end_elapsed = 0.0;
	// MP steal window: the server caught the thief (its caught counter moved on)
	if(m_hub_modal == HubModal::loot_transfer && m_loot_steal)
		if(auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode);
		   dmc && dmc->stealCaughtCount() != m_steal_caught_seen)
			closeHubModal();
	updateRetailCombatText(time_diff);
	updateGameSetup(time_diff);
	updateMpScreens(time_diff);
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
				float pan_speed = 650.0f;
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
		applyDisplayMode(m_gfx_device); // Display tab DISPLAY MODE (options DONE)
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
		int page = clamp(m_world_map_page, 0, s_world_map_pages_count - 1);
		float2 cur_px = lerp(m_travel_from_px, m_travel_to_px, clamp(m_travel_progress, 0.0f, 1.0f));
		revealWorldFogAround(m_world_map_page, worldMapPxToPageNorm(page, cur_px));
		// Retail per-frame travel (SinglePlayerMode::worldMapTravelAdvance, BOS.exe 0x6ba780):
		// the squad moves 52.5 * V * T px per second and rolls encounters every frame
		bool arrived = !sp;
		if(m_wm_flash) {
			// 0x6bcaa0: the squad icon flashes for 7 ticks of 180 ms, then the encounter runs
			m_wm_flash_time += dt;
			if(retailEncounterFlashDone(m_wm_flash_time)) {
				m_wm_flash = false;
				m_travel_active = false;
				m_encounter_map = m_wm_flash_map;
				if(m_wm_flash_ask && !m_wm_flash_special) {
					m_hub_modal = HubModal::encounter_prompt;
					m_encounter_label = m_wm_flash_label;
				} else {
					closeHubModal();
					m_requested_map = m_wm_flash_map;
				}
			}
		} else if(sp) {
			auto travel = sp->worldMapTravelAdvance(dt);
			m_travel_progress = travel.progress;
			arrived = travel.arrived;
			if(travel.stopped) {
				// Impassable terrain: retail stops the squad there; FreeFT keeps it at the origin
				m_travel_active = false;
				m_travel_progress = 0.0f;
				m_travel_target_map.clear();
				m_modal_status = "The way is blocked.";
			} else if(travel.enc.fired) {
				// The squad stops and its icon flashes (0x6bb06f), specials and forces alike
				auto &enc = travel.enc;
				m_wm_flash = true;
				m_wm_flash_time = 0.0f;
				m_wm_flash_special = enc.special;
				m_wm_flash_ask = enc.ask;
				m_wm_flash_map = enc.map;
				m_wm_flash_label = enc.label;
			}
		}
		if(m_wm_flash)
			arrived = false;
		else if(m_travel_active && arrived)
			m_travel_progress = 1.0f;
		if(m_travel_active && !m_wm_flash && m_travel_progress >= 1.0f) {
			m_travel_progress = 1.0f;
			m_travel_active = false;
			m_travel_encounter_checked = false;
			m_hub_modal = HubModal::none;
			m_requested_map = m_travel_target_map;
			m_travel_target_map.clear();
		}
	}

	if(m_hud_toast_timer > 0.0f) {
		m_hud_toast_timer = max(0.0f, m_hud_toast_timer - float(time_diff));
		if(m_hud_toast_timer <= 0.0f)
			m_hud_toast.clear();
	}

	m_hud->setTooltipsSuppressed(m_accuracy_open || m_dialogue_open || m_hub_modal != HubModal::none ||
								 m_hud->selectedLayer() != hud::layer_none);
	if(m_accuracy_open && !accuracyGaugeVisible())
		m_accuracy_open = false;
	if(auto *panel = m_hud->mainPanel()) {
		panel->setSquadSelection(m_selected_pcs);
		panel->setRadarVisible(m_show_radar_in_crt);
	}
	m_hud->update(time_diff);
	if(m_hud->consumeCenterCameraRequest())
		centerCameraOnPC();
	if(m_hud->consumeCharSheetRequest() &&
	   (singlePlayerMode() || dynamic_cast<DeathMatchClient *>(m_game_mode))) {
		if(m_hub_modal == HubModal::char_sheet)
			closeHubModal();
		else
			openHubModal(HubModal::char_sheet);
	}
	if(m_hud->consumeSaveGameRequest() && singlePlayerMode())
		openSaveScreen(false);
	if(m_hud->consumeLoadGameRequest() && singlePlayerMode())
		openSaveScreen(true);
	if(m_hud->consumePipboyRequest() && singlePlayerMode()) {
		if(m_dialogue_open) {
			dismissDialogue();
		} else {
			m_pipboy_is_premission = false;
			if(isBunkerMap())
				openGeneralPipboy();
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
	if(m_hud->consumeSkilldexRequest() &&
	   (singlePlayerMode() || dynamic_cast<DeathMatchClient *>(m_game_mode))) {
		if(m_hub_modal == HubModal::skilldex)
			closeHubModal();
		else
			openHubModal(HubModal::skilldex);
	}
	if(m_hud->consumeToggleRadarRequest()) {
		m_show_radar_in_crt = !m_show_radar_in_crt;
	}
	if(!hud::HudInventory::s_notice.empty()) { // e.g. armour refused by CanUseItem
		showHudNotification(hud::HudInventory::s_notice);
		hud::HudInventory::s_notice.clear();
	}
	{
		game::Item used_item;
		auto *use_dmc = dynamic_cast<DeathMatchClient *>(m_game_mode);
		if(use_dmc && m_hud->consumeUseItemRequest(used_item)) {
			// MP: a chem / drink / food / book / stimpak used straight from the backpack, as SP;
			// the server runs it (DeathMatchServer::useMpBackpackItem -> useMpConsumable)
			const Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
			int idx = actor && !used_item.isDummy() && used_item.type() == ItemType::other ?
						  actor->inventory().find(used_item) :
						  -1;
			if(idx != -1) {
				if(auto why = actor->retailCanUse(used_item, RetailUseParams::not_held);
				   why != RetailUseReason::ok)
					showHudNotification(
						locale::get(retailUseReasonKey(why), retailUseReasonText(why)));
				else
					use_dmc->sendUseBackpackItem(actor->ref(), idx, used_item.proto().id);
			}
		} else if(m_hud->consumeUseItemRequest(used_item) && singlePlayerMode()) {
			auto *sp = singlePlayerMode();
			EntityRef pc_ref = m_pc_controller ? m_pc_controller->pc().entityRef() : EntityRef();
			Actor *actor = pc_ref ? m_world->refEntity<Actor>(pc_ref) : nullptr;
			if(actor && !used_item.isDummy() && m_cursor_mode == CursorMode::skill_target &&
			   m_active_skill_id == 13) {
				// Skilldex Repair, then a click on a carried item (retail item Repair 0x5c2730)
				m_cursor_mode = CursorMode::move;
				m_active_skill_id = -1;
				string msg = sp->repairItem(actor, used_item);
				if(!msg.empty())
					showHudNotification(msg);
			} else if(auto why = actor && !used_item.isDummy() ?
									 actor->retailCanUse(used_item, RetailUseParams::not_held) :
									 RetailUseReason::ok;
					  why != RetailUseReason::ok) {
				// Retail use-item command 0x548c40: CanUseItem (vfunc 0x570) refuses it
				showHudNotification(locale::get(retailUseReasonKey(why), retailUseReasonText(why)));
			} else if(actor && !used_item.isDummy()) {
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
	if(m_pending_skill_target_ref && m_hub_modal == HubModal::none &&
	   (singlePlayerMode() || dynamic_cast<DeathMatchClient *>(m_game_mode))) {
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
	// Complete walk-then-repair once the actor reaches the squad's vehicle
	if(m_pending_vehicle_repair && m_hub_modal == HubModal::none) {
		auto *sp = singlePlayerMode();
		Actor *pc_act = m_world->refEntity<Actor>(m_actor_ref);
		float3 vpos;
		if(!sp || !pc_act || pc_act->isDead() || !sp->vehicleZonePos(m_pending_repair_zone, vpos)) {
			m_pending_vehicle_repair = false;
		} else if(distance(pc_act->pos().xz(), vpos.xz()) <= 24.0f) {
			m_pending_vehicle_repair = false;
			string msg = sp->repairVehicle(pc_act, m_pending_repair_zone);
			if(!msg.empty())
				showHudNotification(msg);
		} else if(pc_act->currentOrder() == OrderTypeId::idle && !pc_act->hasPendingOrders()) {
			m_pending_vehicle_repair = false; // could not get there
		}
	}
	// Manual p. 26: "Access the inventory of a vehicle by clicking INV of a character in the
	// vehicle"
	if(auto *sp = singlePlayerMode(); sp && m_hud->selectedLayer() == hud::layer_inventory &&
	   m_hub_modal == HubModal::none && sp->vehicleState().active)
		if(const auto *rpg = sp->activeSoldierRPG(); rpg && rpg->in_vehicle) {
			// BOS.exe 0x476870: INV of an actor whose vehicle handle (+0x193) is set opens the
			// Loot window (mode 4) with the vehicle as the container
			m_hud->showLayer(hud::layer_inventory);
			m_loot_target_ref = EntityRef();
			openHubModal(HubModal::loot_transfer);
			m_loot_vehicle = true;
		}
	// Complete walk-then-board (Ctrl+LMB on a vehicle out of reach)
	if(m_pending_vehicle_board) {
		auto *sp = singlePlayerMode();
		Actor *pc_act = m_world->refEntity<Actor>(m_actor_ref);
		EntityRef zone;
		float3 vpos;
		if(!sp || !pc_act || pc_act->isDead() || m_hub_modal != HubModal::none) {
			m_pending_vehicle_board = false;
		} else if(sp->vehicleAt(pc_act->pos(), 24.0f, zone, vpos)) {
			m_pending_vehicle_board = false;
			sp->boardNearbyVehicle();
		} else if(pc_act->currentOrder() == OrderTypeId::idle && !pc_act->hasPendingOrders()) {
			m_pending_vehicle_board = false;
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
	if(int hand = m_hud->consumeUseHandRequest(); hand >= 0) {
		if(auto *sp = singlePlayerMode()) {
			if(const auto *pc = sp->pcAt(sp->activePCIndex()))
				if(Actor *actor = m_world->refEntity<Actor>(pc->entityRef()))
					useHandItem(actor, hand);
		} else if(dynamic_cast<DeathMatchClient *>(m_game_mode)) {
			if(Actor *actor = m_world->refEntity<Actor>(m_actor_ref))
				useHandItem(actor, hand);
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
		// HUD sentry buttons: 0 = Off, 1 = Defensive, 2 = Aggressive (retail order); 3 = the
		// overwatch button that replaces them in TB / ITB (mp29: SP and MP)
		if(req_ai_stance == 3)
			retailOverwatch();
		else
			retailSetSentry(clamp(req_ai_stance, 0, 2));
	}
	if(m_hud->consumeSentryThresholdRequest())
		m_accuracy_open = true;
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
			} else if(toast.find(' ') == string::npos && toast.find('_') != string::npos) {
				string key = resolveSpeechNodeKey(toast);
				playKeyVoiceover(key); // Mxx_SUCCESSx, TUT2x_BEGIN/SUCCESS/FAILURE...
				toast = lookupLocale(key, key);
			}
			showHudNotification(std::move(toast));
		}
		takeTriggerUiRequests();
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
				openBarter(EntityRef(), false);
			else if(low_gui.find("recruit") != string::npos)
				openHubModal(HubModal::recruit);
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
		m_hud->setTooltipsSuppressed(m_accuracy_open || m_dialogue_open || m_hub_modal != HubModal::none ||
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
		// Retail 0x4a2787 / 0x4a1580: a unit drawn only because the squad senses it (+0xb2
		// 0x20, game/retail_visibility.h) gets no hover name and no hit %
		bool hover_sensed = target_actor && m_viewer.isEntitySensedOnly(target_actor->ref());
		if(pc && target_actor && !hover_sensed) {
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
		} else if(target_actor && !target_actor->isDead() && !hover_sensed) {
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

		m_show_cursor_hit_chance =
			!hovering_dead_actor && !hover_sensed && (show_actor_pct || show_other_pct);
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

static bool addVehicleSprite(SceneRenderer &scene_renderer, const string &sprite_name,
							 const float3 &pos, float dir_angle, float box_bottom);

// Retail Tank: the hull (Vehicles/Tank) and its main weapon, entities/vehicles/
// vehicletankturret.ent (class VehicleWeapon, "Attached" to the vehicle), drawn with
// Vehicles/Tank Turret.spr at the vehicle's position (both sprites share the anchor: offsets
// 149,257 / 149,255). The turret sorts above the 6-high hull.
static bool tryAddVehicleSpriteToScene(SceneRenderer &scene_renderer, const string &vehicle_type,
									   const float3 &pos, float dir_angle,
									   float turret_angle = -1000.0f) {
	string sprite_name = vehicleSpriteNameForType(vehicle_type);
	if(sprite_name.empty())
		return false;
	bool ok = addVehicleSprite(scene_renderer, sprite_name, pos, dir_angle, 0.0f);
	if(ok && sprite_name == "Vehicles/Tank")
		addVehicleSprite(scene_renderer, "Vehicles/Tank Turret", pos,
						 turret_angle > -999.0f ? turret_angle : dir_angle, 6.0f);
	return ok;
}

static bool addVehicleSprite(SceneRenderer &scene_renderer, const string &sprite_name,
							 const float3 &pos, float dir_angle, float box_bottom) {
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
	FBox bbox(float3(0.0f, box_bottom, 0.0f),
			  float3(float(max(1, bsz.x)), max(box_bottom + 1.0f, float(max(1, bsz.y))),
					 float(max(1, bsz.z))));
	return scene_renderer.add(tex, rect, pos, bbox, ColorId::white, tex_rect, false);
}

void Controller::draw(Canvas2D &canvas) const {
	auto viewport = canvas.viewport();
	// Save pictures: the game view without the HUD, drawn off-screen (controller_save_load.cpp)
	if(m_save_shot_requested)
		submitSaveShot(canvas);
	drawScene(canvas);
	drawWorldOverlays(canvas);
	drawDragSelectionBox(canvas);
	drawCombatPopups(canvas);
	drawHudLayers(canvas, viewport);
}

// Retail stores a picture of the game view with each save (<saveh> zar 280x165 + 128x76): the
// map without the HUD (cropped to the view above the HUD bar), or the world map's terrain
void Controller::submitSaveShot(Canvas2D &frame) const {
	m_save_shot_requested = false;
	Canvas2D shot(frame.viewport(), Orient2D::y_down);
	float2 vp_size = float2(frame.viewport().size());
	if(m_save_from_world_map || m_hub_modal == HubModal::world_map) {
		drawWorldMapModal(shot);
		// Retail renders the map widget at 600x375 shifted by (30, 100) (0x6bd1b0): panel
		// (57, 124) - (657, 499), matched against r3_wm_first / the "R3 WorldMap after M1" save
		FRect panel = worldMapPanelRect(vp_size);
		m_save_shot_view = IRect(worldMapFramePx(panel, 57.0f, 124.0f, 657.0f, 499.0f));
		m_save_shot_content = IRect(worldMapAreaRect(panel));
	} else {
		drawScene(shot);
		// Retail renders 800x472 of the view off-screen (0x4c0090 / 0x6eabc0)
		m_save_shot_view = retailSaveShotRect(frame.viewport().size(), 128, m_camera_zoom);
		m_save_shot_content = {};
	}
	frame_capture::submit(std::move(shot));
	m_save_shot_waiting = true;
}

// misc/circle has a single frame and a flat 3x3 footprint. Sort it with the
// floor and actors so boots, scenery and walls can cover the ring.
void Controller::addUnitCircles(SceneRenderer &scene) const {
	const int index = Sprite::find("misc/circle");
	if(!Sprite::isValidIndex(index))
		return;
	(void)Sprite::getPartial("misc/circle");
	const Sprite &circle = Sprite::get(index);
	const IRect rect = circle.getRect(0, 0, 0);
	FRect uv;
	auto texture = circle.getFrame(0, 0, 0, uv);
	const float3 size(circle.bboxSize());
	const FBox footprint(float3(0), size);
	auto addCircle = [&](const Actor &actor, Color color) {
		const FBox box = actor.boundingBox();
		float3 pos = box.center() - size * 0.5f;
		pos.y = box.y();
		scene.add(texture, rect, pos, footprint, color, uv, false);
	};

	const int active = squadActiveIndex();
	for(int i = 0; i < squadCount(); i++) {
		if(i != active && !m_command_all_squad && !isOneOf(i, m_selected_pcs))
			continue;
		if(const Actor *actor = squadActor(i); actor && m_viewer.isEntityShown(actor->ref()))
			addCircle(*actor, ColorId::white);
	}

	if(singlePlayerMode()) {
		for(int i = 0; i < m_world->entityCount(); i++) {
			const Actor *actor = m_world->refEntity<Actor>(i);
			if(actor && !actor->isDead() && m_viewer.isEntitySeen(actor->ref()) &&
			   m_world->factionsHostile(0, actor->factionId()))
				addCircle(*actor, ColorId::red);
		}
	}
}

void Controller::drawScene(Canvas2D &canvas) const {
	auto viewport = canvas.viewport();
	SceneRenderer scene_renderer(viewport, m_view_pos);
	scene_renderer.setZoom(m_camera_zoom);
	m_viewer.addToRender(scene_renderer);
	addUnitCircles(scene_renderer);

	if(const auto *sp = singlePlayerMode()) {
		// Retail draws every vehicle as its sprite: the squad's (moving) vehicle and the parked
		// ones (map vehicles, the motor pool, the squad's vehicle once it is left)
		const auto &vs = sp->vehicleState();
		if(vs.active)
			tryAddVehicleSpriteToScene(scene_renderer, vs.type, vs.pos, vs.dir_angle,
									   sp->activeVehicleInstance().turret_angle);
		const auto &camp = SinglePlayerMode::campaignState();
		for(int n = 0; n < m_world->entityCount(); n++) {
			const Trigger *trig = m_world->refEntity<Trigger>(n);
			if(!trig || !trig->isActive() || trig->classId() != TriggerClassId::vehicle_zone)
				continue;
			bool squad_vehicle = trig->ref() == sp->parkedVehicleZone();
			if(vs.active && squad_vehicle)
				continue;
			string vtype = !trig->tag().empty() ? SinglePlayerMode::canonicalVehicleType(trig->tag()) :
												  camp.vehicle;
			FBox bb = trig->boundingBox();
			float angle = squad_vehicle ? vs.dir_angle : 0.0f;
			tryAddVehicleSpriteToScene(scene_renderer, vtype,
									   float3(bb.center().x, bb.min().y, bb.center().z), angle);
		}
	} else if(const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode)) {
		for(const auto &rv : dm->activeVehicles())
			tryAddVehicleSpriteToScene(scene_renderer, rv.type, rv.pos, rv.dir_angle);
	}

	scene_renderer.render(canvas);
	drawLightingOverlay(canvas);
	drawFogOfWar(canvas);
}

void Controller::drawHudLayers(Canvas2D &canvas, IRect viewport) const {
	// Squad tabs sit in the slot at the top of the HUD bar, so they go over it
	m_hud->draw(canvas);
	drawSquadBar(canvas);
	drawTargetTooltip(canvas);
	drawCombatLog(canvas);
	drawMpChatBar(canvas);
	drawHudNotification(canvas);
	drawTacticalPauseBadge(canvas);
	drawEnemyTurnBanner(canvas);
	drawSpeechWindow(canvas);
	drawHubModal(canvas);
	drawDialogueOverlay(canvas);
	drawDebriefModal(canvas);
	drawWorldTextWindow(canvas);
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
		res::drawText(font, canvas, rect, {text_color, shadow_color, HAlign::center}, m_main_message.text());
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
			// The squad rides in this vehicle: retail vehicleOut cursor (Ctrl+LMB gets out)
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
				// retail cursor_vehicleIn over any vehicle (the repair cursor only comes with the
				// Repair skill selected)
				out_label = "VEHICLE";
				return hud::TacticalCursor::vehicle;
			}
			if(cid == TriggerClassId::exit_zone && dist_xz <= max(10.0f, half_r + 2.0f)) {
				out_label = "EXIT";
				return hud::TacticalCursor::exit_grid;
			}
		}
	}

	// Retail cursor_climbUp / cursor_climbDown over a climbable tile (ladders.h); ladders are
	// not walkable, so they are found by the full (all tiles) pick
	if(pc_actor && (m_isect.empty() || m_isect.isTile())) {
		int column = hoveredLadderColumn();
		const NaviMap *navi = column != -1 ? m_world->naviMap(pc_actor->boundingBox()) : nullptr;
		int3 target;
		bool going_up = false;
		if(navi && m_world->ladders().clickTarget(*navi, column, pc_actor->pos(), target, going_up))
			return going_up ? hud::TacticalCursor::climb_up : hud::TacticalCursor::climb_down;
	}

	if(m_isect.isTile() && pc_actor) {
		float3 wpos = m_screen_ray.at(m_isect.distance());
		if(sp && (sp->combatMode() == CombatMode::turn_based || sp->combatMode() == CombatMode::itb)) {
			// fin25: retail 0x55aff0 shows int(AP) - int(AP - cost - 0.01), or no number and
			// an unreachable cursor when the AP do not cover it (retailMoveCursorAP; no Alt
			// reserve). Retail bug U4: it priced the whole path at ONE factor from the unit's
			// state now, so a ladder path from the ground showed the walking cost; fixed: the
			// path is priced as the move pays it (0x55ba20, per step): its ladder climbs at
			// the climb rate, the rest at the unit's stance rate.
			// fin26: no path to the cursor point: 0x55aff0 returns -1 (no number, unreachable)
			bool has_path = false;
			float climb = 0.0f;
			float walk = walkDistance(pc_actor, wpos, &has_path, &climb);
			float ap_cost = sp->movementAPCost(pc_actor->ref(), walk - climb, false) +
							sp->movementAPCost(pc_actor->ref(), climb, true);
			const SoldierRPG *rpg = sp->soldierRPGForEntity(pc_actor->ref());
			if(rpg) {
				int shown = retailMoveCursorAP(rpg->ap, ap_cost, has_path);
				if(shown < 0)
					return hud::TacticalCursor::move_far;
				if(shown > 0)
					out_label = stdFormat("%d", shown);
			} else {
				out_label = stdFormat("%.0f", ap_cost);
			}
		}
		return hud::TacticalCursor::move_ok;
	}

	return hud::TacticalCursor::blocked;
}

int Controller::hoveredLadderColumn() const {
	if(m_full_isect.isTile())
		if(int column = m_world->ladders().columnOfTile(ObjectRef(m_full_isect).index());
		   column != -1)
			return column;
	if(m_isect.isTile())
		return m_world->ladders().columnOfTile(ObjectRef(m_isect).index());
	return -1;
}

void Controller::drawCursorIndicator(Canvas2D &canvas) const {
	if(m_hub_modal != HubModal::none || m_dialogue_open)
		return;
	if(const auto *sp = singlePlayerMode(); sp && sp->isDebriefPending())
		return;
	const auto *sp_cur = singlePlayerMode();
	bool enemy_turn = sp_cur && sp_cur->isEnemyTurn();
	bool over_ladder = hoveredLadderColumn() != -1;
	if(!enemy_turn && m_cursor_mode == CursorMode::move && !m_show_cursor_hit_chance &&
	   m_isect.empty() && !over_ladder)
		return;

	float2 center = float2(m_last_mouse_pos);
	string cursor_label;
	hud::TacticalCursor tcur = refineRetailCursor(computeTacticalCursor(cursor_label));
	// Retail cursors carry no text labels ("TALK", "LOOT", "DOOR", ...); only the TB move cost
	if(tcur != hud::TacticalCursor::move_ok && tcur != hud::TacticalCursor::move_far)
		cursor_label.clear();
	if(enemy_turn || m_cursor_mode != CursorMode::move || m_isect.isTile() || m_isect.isEntity() ||
	   over_ladder) {
		hud::drawTacticalCursor(canvas, center, tcur, cursor_label);
		m_tactical_cursor_drawn = true;
	}

	const Actor *hover_dead_check = m_isect.empty() ? nullptr : m_world->refEntity<Actor>(m_isect);
	if(m_show_cursor_hit_chance && !(hover_dead_check && hover_dead_check->isDead())) {
		auto &font = res::getFont("liberation_16");
		float clamped = clamp(m_cursor_hit_chance, 0.0f, 0.95f);
		int pct_int = clamp((int)std::lround(clamped * 100.0f), 5, 95);
		// Retail (r3, v_hl_*): the bare percentage centred under the crosshair, white on an
		// enemy and yellow on a friendly (Ctrl-hover); no box and no aim-zone tag
		string pct_text = stdFormat("%d%%", pct_int);
		float2 text_size = float2(font.evalExtents(pct_text).size());
		float2 pos = vfloor(float2(res::retailCentre(center.x, 0.0f, float(res::textAdvance(font, pct_text))),
								   center.y + 12.0f));
		bool friendly = hover_dead_check && !hostileToSquad(*m_world, hover_dead_check->factionId());
		res::drawText(font, canvas, pos, {friendly ? Color(236, 220, 40) : Color(255, 255, 255), ColorId::black},
				  pct_text);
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
			res::drawText(font, canvas, pos, {(IColor)FColor(1.0f, 0.92f, 0.55f, 1.0f), ColorId::black},
					  aware_text);
		}
	}
}

void Controller::drawTargetTooltip(Canvas2D &canvas) const {
	if(!m_target_info || m_target_info->alpha() <= 0.01f)
		return;
	if(m_hub_modal != HubModal::none || m_dialogue_open || m_speech.open || m_video_player.isPlaying())
		return;

	float a = clamp(m_target_info->alpha(), 0.0f, 1.0f);
	const Font &font = res::getFont("liberation_16");
	HealthStatus health = healthStatusFromHP(m_target_tip.health);
	const char *health_label = formatHealthStatusLabel(health);

	static const EnumMap<HealthStatus, Color> s_health_colors = {
		{ColorId::white, ColorId::green, ColorId::yellow, Color(255, 150, 0), ColorId::red,
		 Color(220, 120, 110)}};

	// Retail hover label (r3, v_hl_*): the name and the health level in green below the
	// target, no box, AC, faction, HP percentage, portrait or hit chance (the hit chance is the
	// cursor's percentage). FreeFT's MP k/d line is gone too.
	(void)s_health_colors;
	Color col = (Color)mulAlpha(Color(130, 190, 70), a);
	float lh = float(font.lineHeight());
	float2 pos = vfloor(float2(m_last_mouse_pos) + float2(0.0f, 52.0f));
	res::drawText(font, canvas, pos, {col, Color(0, 0, 0, 0)}, m_target_tip.name);
	res::drawText(font, canvas, pos + float2(0.0f, lh + 1.0f), {col, Color(0, 0, 0, 0)}, health_label);
}

bool Controller::handleSquadBarClick(float2 pos, bool right_click, bool shift_held) {
	if(!m_hud || !m_hud->isVisible())
		return false;
	int2 resolution = m_gfx_device.window_ref->size();
	float2 vp_size = float2(resolution);
	// mp30: the MP squad's tabs work like SP's (one tab per soldier, retail selection)
	if(squadCount() <= 0)
		return false;

	int count = min(6, squadCount());

	for(int i = 0; i < count; i++) {
		const PlayableCharacter *member = squadPC(i);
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

		if(squadSelectRefused(i)) {
			showHudNotification(singlePlayerMode() ? "ITB: finish active soldier's turn first" :
													 "It is not this soldier's turn.");
			return true;
		}
		if(!member_actor || member_actor->isDead())
			return true;

		if(shift_held && count > 1) {
			m_command_all_squad = false;
			auto it = std::find(m_selected_pcs.begin(), m_selected_pcs.end(), i);
			if(it != m_selected_pcs.end()) {
				if(m_selected_pcs.size() > 1)
					m_selected_pcs.erase(it);
			} else {
				m_selected_pcs.push_back(i);
			}
			if(!m_selected_pcs.empty())
				squadSelect(m_selected_pcs[0]);
			return true;
		}

		squadSelect(i);
		m_command_all_squad = false;
		m_selected_pcs = {i};
		return true;
	}

	return false;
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

	if(!m_show_radar_in_crt)
		return false;

	FRect crt = hudCrtRect(vp_size);
	if(!pointInRect(pos, crt))
		return false;

	// The campaign radar enlarges the viewport by 3:2 per click. It has
	// one step below the initial scale and seven steps above it.
	float step = sp ? 1.5f : 1.25f;
	float min_zoom = sp ? 2.0f / 3.0f : 0.5f;
	float max_zoom = sp ? 2187.0f / 128.0f : 3.0f; // (3/2)^7
	if(pointInRect(pos, hudRadarZoomInRect(crt))) {
		m_radar_zoom = clamp(m_radar_zoom * step, min_zoom, max_zoom);
		return true;
	}
	if(pointInRect(pos, hudRadarZoomOutRect(crt))) {
		m_radar_zoom = clamp(m_radar_zoom / step, min_zoom, max_zoom);
		return true;
	}

	// The radar follows the camera. Move the clicked point to the viewport centre.
	if(!sp || !sp->isMinimapJammed())
		m_view_pos += int2((pos - crt.center()) / radarScale(m_radar_zoom));
	return true;
}

// Retail keeps the game bar live (squad tabs, minimap) under the Pip-Boy briefing and the
// character sheet, which both sit above the bar.
bool Controller::hudBarStaysLive() const {
	if(m_video_player.isPlaying())
		return false;
	bool modal_ok = m_hub_modal == HubModal::none || m_hub_modal == HubModal::char_sheet ||
					m_hub_modal == HubModal::skilldex;
	bool dialogue_ok = !m_dialogue_open || isPipBoyDialogue();
	return modal_ok && dialogue_ok;
}

void Controller::drawSquadBar(Canvas2D &canvas) const {
	if(!m_hud || !m_hud->isVisible())
		return;
	if(!hudBarStaysLive())
		return;
	const auto *sp = singlePlayerMode();
	auto &font = res::getFont(res::retailFonts() ? "bos_lite" : "liberation_16"); // retail: fnt_lite
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);

	// One retail tab: squad_Dn (raised) for the active soldier, squad_Up otherwise; yellow name
	// above the green HP bar in the tab's groove.
	auto drawTab = [&](const FRect &card, bool active, Color name_col, const string &name,
					   bool alive, float hp_frac, FColor tint) {
		if(auto tex = res::getGuiTexture(active ? "btn/squad_Dn" : "btn/squad_Up")) {
			if(!active)
				tint = FColor(tint.r * 0.7f, tint.g * 0.7f, tint.b * 0.7f, tint.a);
			canvas.setMaterial({tex, IColor(tint), SimpleBlendingMode::normal});
			canvas.addFilledRect(card);
		} else {
			canvas.setMaterial({});
			canvas.addFilledRect(card, FColor(0.25f, 0.24f, 0.20f, 0.95f));
		}
		canvas.setMaterial({});
		float k = card.height() / 30.0f;
		FRect name_rect(card.x() + 3.0f, card.y() + 1.0f * k, card.ex() - 3.0f, card.y() + 19.0f * k);
		if(sp && !active)
			name_rect = name_rect + float2(1, 1);
		const auto shadow = sp && res::retailFonts() ? ColorId::transparent : ColorId::black;
		res::drawText(font, canvas, name_rect, {name_col, shadow, HAlign::center, VAlign::center},
				  name);
		if(alive && hp_frac > 0.0f) {
			float x = card.x() + (active ? 7 : 8);
			float y = card.y() + (active ? 21 : 22) * k;
			float end = x + 67.0f * hp_frac;
			FColor col = hp_frac > 0.5f ? FColor(0, 0.67f, 0) :
						 hp_frac > 0.25f ? FColor(0.90f, 0.75f, 0.15f) : FColor(0.90f, 0.20f, 0.12f);
			float gain = active ? 1.0f : 0.7f;
			auto line = [&](float offset, float intensity) {
				float value = gain * intensity;
				canvas.addFilledRect(FRect(x, y + offset, end, y + offset + 1),
									 FColor(col.r * value, col.g * value, col.b * value));
			};
			line(-1, 0.7f);
			line(0, 1.0f);
			line(1, 0.7f);
		}
	};
	const Color tab_yellow(215, 205, 100), tab_dead(200, 80, 70);

	// mp30: Multiplayer: one tab per soldier of the client's squad, as in SP
	if(!sp) {
		int count = min(6, squadCount());
		for(int i = 0; i < count; i++) {
			const PlayableCharacter *member = squadPC(i);
			if(!member)
				continue;
			const Actor *mp_actor = m_world->refEntity<Actor>(member->entityRef());
			bool alive = mp_actor && !mp_actor->isDead();
			int hp = alive ? int(mp_actor->hitPoints()) : 0;
			int max_hp = !mp_actor ? 1 :
						 mp_actor->maxHitPoints() > 0 ?
									 mp_actor->maxHitPoints() :
									 max(1, int(mp_actor->proto().actor->hit_points));
			float hp_frac = alive ? clamp(float(hp) / float(max_hp), 0.0f, 1.0f) : 0.0f;
			FRect card = squadTabRect(vp_size, i);
			bool hovered = pointInRect(mpos, card);
			bool is_active = i == squadActiveIndex();
			bool in_subset = alive && isOneOf(i, m_selected_pcs);
			string name = member->character().name();
			if(name.empty())
				if(const GameClient *client = m_game_mode->currentClient())
					name = client->nick_name;
			if(name.size() > 8)
				name = name.substr(0, 8);
			Color name_col = !alive ? tab_dead : is_active ? Color(255, 240, 130) : tab_yellow;
			drawTab(card, is_active, name_col, name, alive, hp_frac, FColor(1.0f, 1.0f, 1.0f, 1.0f));
			FColor outline = m_command_all_squad && alive ? FColor(1.0f, 0.85f, 0.25f, 0.9f) :
							 in_subset && !is_active	   ? FColor(0.32f, 0.92f, 0.80f, 0.9f) :
							 hovered					   ? FColor(0.86f, 0.78f, 0.36f, 0.7f) :
															 FColor(0, 0, 0, 0);
			if(outline.a > 0.0f) {
				canvas.setMaterial({});
				canvas.addRect(card.inset(1.0f), outline);
			}
		}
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
		bool in_subset = alive && std::find(m_selected_pcs.begin(), m_selected_pcs.end(), i) !=
									  m_selected_pcs.end();
		bool is_active = (i == sp->activePCIndex());
		bool selected = is_active || (m_command_all_squad && alive) || in_subset;

		// Flash the tab while its sentry has spotted a target.
		FColor tint(1.0f, 1.0f, 1.0f, 1.0f);
		if(alive && squadTabAlertFlash(i))
			tint = FColor(1.0f, 0.45f, 0.40f, 1.0f);
		string name = member->character().name();
		if(name.size() > 8)
			name = name.substr(0, 8);
		Color name_col = !alive ? tab_dead : Color(255, 255, selected ? 150 : 105);
		drawTab(card, selected, name_col, name, alive, hp_frac, tint);
	}

	for(int i = 0; i < count; i++)
		if(FRect card = squadTabRect(vp_size, i); pointInRect(mpos, card)) {
				hud::HudButton::drawTooltipBox(canvas, card, squadTabTooltip(i), 1.0f, 2.0f,
											   vp_size.x - 2.0f);
				break;
			}
}

// Team alignment can change during a mission independently of the faction ID.
static FColor contactColor(const World &world, int faction_id) {
	switch(squadRelation(world, faction_id)) {
	case 0: return FColor(0.25f, 0.90f, 1.0f, 0.95f);
	case 1: return FColor(1.0f, 0.24f, 0.20f, 0.98f);
	default: return FColor(Color(127, 127, 127));
	}
}

// The authored contact marker stays seven pixels wide as the map zooms.
static void drawRadarContact(Canvas2D &canvas, const PVImageView &marker, float2 center, FColor color) {
	if(marker) {
		float2 size(marker->size2D());
		float2 pos(std::floor(center.x) - std::floor(size.x * 0.5f),
				   std::floor(center.y) - std::floor(size.y * 0.5f));
		canvas.setMaterial({marker, IColor(color), SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(pos, pos + size));
		canvas.setMaterial({});
	} else {
		canvas.addFilledEllipse(center, float2(3.1f, 3.1f), color, 12);
	}
}

void Controller::drawIsometricRadarInCrt(Canvas2D &canvas, const FRect &crt) const {
	const auto *sp = singlePlayerMode();
	float2 vp_size = float2(canvas.viewport().size());
	int sx0 = clamp(int(std::floor(crt.x())), 0, int(vp_size.x));
	int sy0 = clamp(int(std::floor(crt.y())), 0, int(vp_size.y));
	int sx1 = clamp(int(std::ceil(crt.ex())), 0, int(vp_size.x));
	int sy1 = clamp(int(std::ceil(crt.ey())), 0, int(vp_size.y));
	if(sx1 <= sx0 || sy1 <= sy0)
		return;

	canvas.setScissorRect(IRect(sx0, sy0, sx1, sy1));
	canvas.setMaterial({});
	canvas.addFilledRect(crt, FColor(0, 0, 0, 1));

	if(sp && sp->isMinimapJammed()) {
		double t = m_world->currentTime();
		for(int b = 0; b < 10; b++) {
			float phase = std::sin(float(t * 9.0 + b * 2.7));
			float alpha = 0.14f + 0.24f * (0.5f + 0.5f * phase);
			float y0 = crt.y() + float(b) * (crt.height() / 10.0f);
			canvas.addFilledRect(FRect(crt.x(), y0 + 1.0f, crt.ex(), y0 + 7.0f),
								 FColor(0.35f, 0.85f, 0.42f, alpha));
		}
		// No "[SIGNAL JAMMED]" caption: retail has no such text (gui_text has none)
		canvas.setScissorRect(none);
		return;
	}

	const Actor *active_pc = m_world->refEntity<Actor>(m_actor_ref);
	const float scale = radarScale(m_radar_zoom);
	const float2 view_center = float2(m_view_pos) + vp_size * 0.5f - float2(0, 64 / m_camera_zoom);
	const float elevation = active_pc ? active_pc->pos().y : 0.0f;
	const float2 center = screenToWorld(view_center + float2(0, 7 * elevation));
	const float3 center_w(center.x, elevation, center.y);
	const float max_r = 0.16f * max(crt.width(), crt.height()) / scale;
	const float max_r_sq = max_r * max_r;

	auto toRadar = [&](float wx, float wz) -> float2 {
		return crt.center() + (worldToScreen(float3(wx, elevation, wz)) - view_center) * scale;
	};

	// The tactical map shows terrain at the camera position, even when
	// the camera pans away from the squad. Unit contacts use squad sight.
	auto onRadar = [&](float2 lo, float2 hi) {
		return hi.x >= crt.x() && lo.x < crt.ex() && hi.y >= crt.y() && lo.y < crt.ey();
	};
	FColor wall_col(0, 1, 0, 1);
	int tcount = m_world->tileCount();
	for(int i = 0; i < tcount; i++) {
		const auto *desc = m_world->refTileDesc(i);
		if(!desc || !desc->ptr || !(desc->flags & (Flags::wall_tile | Flags::object_tile)))
			continue;
		const FBox &bb = desc->bbox;
		float3 c = bb.center();
		float dx = c.x - center_w.x;
		float dz = c.z - center_w.z;
		if(!sp && dx * dx + dz * dz > max_r_sq)
			continue;
		if(desc->flags & Flags::object_tile) {
			// Project each footprint through the same isometric transform as the walls.
			float2 corners[] = {toRadar(bb.min().x, bb.min().z), toRadar(bb.min().x, bb.max().z),
								toRadar(bb.max().x, bb.max().z), toRadar(bb.max().x, bb.min().z)};
			float2 lo = vmin(vmin(corners[0], corners[1]), vmin(corners[2], corners[3]));
			float2 hi = vmax(vmax(corners[0], corners[1]), vmax(corners[2], corners[3]));
			if(sp && !onRadar(lo, hi))
				continue;
			const IColor green(0, 100, 0);
			canvas.addQuads(corners, {}, {green, green, green, green});
			continue;
		}
		float2 p0, p1;
		if(bb.width() >= bb.depth()) {
			p0 = toRadar(bb.min().x, c.z);
			p1 = toRadar(bb.max().x, c.z);
		} else {
			p0 = toRadar(c.x, bb.min().z);
			p1 = toRadar(c.x, bb.max().z);
		}
		if(!sp || onRadar(vmin(p0, p1), vmax(p0, p1)))
			canvas.addSegment(p0, p1, wall_col);
	}

	const auto marker = sp ? res::getGuiTexture("misc/mmap/circle1") : PVImageView();

	// Doors & Actors
	for(int n = 0; n < m_world->entityCount(); n++) {
		if(const Door *d = m_world->refEntity<Door>(n)) {
			float3 c = d->boundingBox().center();
			float dx = c.x - center_w.x, dz = c.z - center_w.z;
			if(!sp && dx * dx + dz * dz > max_r_sq)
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
			if(!sp && dx * dx + dz * dz > max_r_sq)
				continue;
			if(sp) {
				if(!m_viewer.hasDirectSight(act->ref()))
					continue;
				FColor color = contactColor(*m_world, act->factionId());
				drawRadarContact(canvas, marker, toRadar(p.x, p.z), color);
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
			drawRadarContact(canvas, marker, toRadar(act->pos().x, act->pos().z), FColor(1, 1, 1));
		}
	} else if(active_pc && !active_pc->isDead()) {
		float2 pt = toRadar(active_pc->pos().x, active_pc->pos().z);
		canvas.addFilledEllipse(pt, float2(2.8f, 2.8f), FColor(0.35f, 1.0f, 0.42f, 1.0f), 10);
		canvas.addEllipse(pt, float2(4.8f, 4.8f), FColor(1.0f, 0.94f, 0.42f, 0.98f), 12);
	}

	float2 half = (vp_size - float2(0, 128)) * (0.5f * scale / m_camera_zoom);
	// The retail viewport includes both end pixels of its projected bounds.
	float2 origin = crt.center() - half;
	float2 top_left(std::floor(origin.x), std::floor(origin.y));
	float2 extent(std::round(half.x * 2), std::round(half.y * 2));
	canvas.addRect(FRect(top_left, top_left + extent + float2(1, 1)), FColor(0, 0, 1));

	// The gold zoom marks remain visible at opposite corners even off hover.
	FColor gold(Color(196, 160, 40));
	float2 plus = hudRadarZoomInRect(crt).center() - float2(0, 2);
	float2 minus = hudRadarZoomOutRect(crt).center();
	canvas.addFilledRect(FRect(plus - float2(2, 0), plus + float2(3, 1)), gold);
	canvas.addFilledRect(FRect(plus - float2(0, 2), plus + float2(1, 3)), gold);
	canvas.addFilledRect(FRect(minus - float2(3, 0), minus + float2(3, 1)), gold);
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
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addRect(sel, FColor(0.0f, 1.0f, 0.0f, 1.0f));
	canvas.setMaterial({});
}

void Controller::drawCombatLog(Canvas2D &canvas) const {
	if(!m_hud || !m_hud->isVisible())
		return;
	if(!hudBarStaysLive())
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
		res::drawText(small_font, canvas, float2(bx + 5.0f, ty), {(IColor)col, ColorId::black}, wl.text);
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
	res::drawText(font, canvas, float2(bx + 8.0f, by + 5.0f),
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
	string label = locale::get("paused", "PAUSED"); // gui_text.txt paused
	float2 text_size = float2(font.evalExtents(label).size());
	float2 vp_size = float2(canvas.viewport().size());
	float pad_x = 14.0f, pad_y = 6.0f;
	float w = text_size.x + pad_x * 2.0f;
	float h = text_size.y + pad_y * 2.0f;
	float x = (vp_size.x - w) * 0.5f;
	float y = 12.0f;
	FRect box(float2(x, y), float2(x + w, y + h));

	drawRetailPanel(canvas, box, "back/pause", FColor(0.75f, 0.62f, 0.28f, 0.95f), 0.35f);
	res::drawText(font, canvas, float2(x + pad_x, y + pad_y),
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
	res::drawText(font, canvas, float2(x + pad_x, y + pad_y),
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
	if(!sp) {
		const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode);
		if(!dm)
			return;
		// Vehicles are drawn as their sprites (draw())
		auto &font = res::getFont("liberation_16");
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
			res::drawText(font, canvas, float2(bx, by), {(IColor)text_col, ColorId::black}, badge);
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
			res::drawText(font, canvas, float2(res::retailCentre(pt.x, 0.0f, float(res::textAdvance(font, tlbl))), pt.y - r - tsz.y - 4.0f),
					  {(IColor)FColor(1.0f, 0.92f, 0.42f, 1.0f), ColorId::black}, tlbl);
		}

		// Retail match timer: "m:ss" in white at the top centre, nothing else (r5_mpA_g1; the
		// FreeFT "RED n | time | BLU n" strip is gone, the scores are on held Tab, mp12)
		float2 vp_size = float2(canvas.viewport().size());
		if(!dm->isMatchOver()) {
			double rem = dm->matchTimeRemaining();
			if(rem > 0.0) {
				int total_sec = max(0, (int)std::ceil(rem));
				string timer = stdFormat("%d:%02d", total_sec / 60, total_sec % 60);
				res::getFont(res::retailFonts() ? "bos_medium" : "transformers_20")
					.draw(canvas, FRect(0.0f, 30.0f, vp_size.x, 50.0f),
						  {Color(240, 240, 240), ColorId::black, HAlign::center, VAlign::center},
						  timer);
			}
		}
		// The match end screen is drawn by drawMissionFailedModal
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
		}
	}

	// 1c. World-space isometric markers for active interactive triggers
	{
		float pulse = 0.5f + 0.5f * std::sin(float(getTime()) * 5.0f);
		for(int n = 0; n < m_world->entityCount(); n++) {
			const Trigger *trig = m_world->refEntity<Trigger>(n);
			if(!trig || !trig->isActive())
				continue;
			FBox bb = trig->boundingBox();
			float3 center = bb.center();
			float2 pt = worldToViewport(float3(center.x, bb.min().y, center.z));
			auto cid = trig->classId();

			// Retail draws no markers or labels on switches, radiation zones or exits (FreeFT's
			// [E] / [RAD] / [TRAP] / [EXIT] labels were removed); an active exit grid tints its
			// floor tiles green (WorldViewer::addToRender, r3_m1s, r3_m1t)
			if(cid == TriggerClassId::switch_zone || cid == TriggerClassId::radiation_zone) {
				continue;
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
			}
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

	// Fog is composited after the scene. Keep the projected body of a directly
	// seen unit clear, including its head on higher ground. This transient
	// mask neither explores terrain nor draws the unit over an occluding wall.
	const int stride = cx1 - cx0 + 3;
	vector<uint8_t> visible_body(stride * (cz1 - cz0 + 3), 0);
	auto bodyCell = [&](int x, int z) { return (z - cz0 + 1) * stride + x - cx0 + 1; };
	auto project = [&](float3 point) {
		return screenToWorld(worldToScreen(point) + gy_off) / s_fow_cell_size;
	};
	for(int n = 0; n < m_world->entityCount(); ++n) {
		const auto *unit = m_world->refEntity<ThinkingEntity>(n);
		if(!unit || unit->isDead() || !m_viewer.hasDirectSight(unit->ref()))
			continue;
		FBox box = unit->boundingBox();
		float2 feet = project(asXZY(box.center().xz(), box.y()));
		float2 head = project(asXZY(box.center().xz(), box.ey()));
		float2 lo = vmin(feet, head), hi = vmax(feet, head);
		for(int z = max(cz0 - 1, int(lo.y) - 1); z <= min(cz1 + 1, int(hi.y) + 1); ++z)
			for(int x = max(cx0 - 1, int(lo.x) - 1); x <= min(cx1 + 1, int(hi.x) + 1); ++x)
				visible_body[bodyCell(x, z)] = 1;
	}
	auto cellAlpha = [&](int x, int z) -> int {
		if(visible_body[bodyCell(x, z)])
			return 0;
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

	{
		// Retail r3_m1u: "Debrief" (generic_mission.txt title_debrief) and the mission's
		// debrief text in the message window
		string body;
		for(const string &raw : sp->debriefLines()) {
			string resolved = raw;
			if(!raw.empty() && !m_locale_strings.empty()) {
				auto it = m_locale_strings.find(toLower(raw));
				if(it != m_locale_strings.end() && !it->second.empty())
					resolved = it->second;
			}
			body += (body.empty() ? "" : "\n\n") + resolved;
		}
		if(drawRetailMessageWindow(canvas, lookupLocale("title_debrief", "Debrief"), body, false))
			return;
	}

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
	res::drawText(font, canvas, float2(panel.x() + pad, title_y),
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
		res::drawText(font, canvas, float2(panel.x() + pad, cur_y), {(IColor)col, ColorId::black}, line);
		cur_y += max(18.0f, sz.y) + 6.0f;
	}

	float footer_x = panel.ex() - pad - footer_size.x;
	float footer_y = panel.ey() - pad - footer_size.y;
	res::drawText(font, canvas, float2(footer_x, footer_y),
			  {(IColor)FColor(0.55f, 0.95f, 0.55f, 0.98f), ColorId::black}, footer);
}

// End screen (BOS.exe 0x63783d, WEndScreen 0x639bc0): Fail Screen shows
// gui/back/failscreenmale.jpg or failscreenfemale.jpg by the leader's sex (0x8af0a8), Death
// Screen deathscreen.jpg or deathscreen2.jpg (rand() * 2^-15 < 0.5), with gui_text misc_failure
// in a label at (0, 50)-(800, 75) and a CLOSE button at (280, 540) in the 800x600 frame. CLOSE
// returns to the main menu.
static FRect endScreenFrame(float2 vp) {
	float scale = min(vp.x / 800.0f, vp.y / 600.0f);
	float2 size(800.0f * scale, 600.0f * scale);
	float2 tl = (vp - size) * 0.5f;
	return FRect(tl, tl + size);
}

// retail5 R5.6: on time-out the in-world line "Your team has Failed!" / "Your team was
// Victorious!" shows first; the full-screen picture follows about 10 s later
static constexpr double mp_end_line_seconds = 10.0;

static FRect endScreenCloseRect(float2 vp) {
	FRect f = endScreenFrame(vp);
	float k = f.width() / 800.0f;
	return FRect(f.x() + 280.0f * k, f.y() + 540.0f * k, f.x() + 520.0f * k, f.y() + 580.0f * k);
}

bool Controller::handleEndScreenInput(const InputEvent &event) {
	const auto *sp = singlePlayerMode();
	const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode);
	if(!(sp && (sp->isMissionFailed() || sp->isWinScreen())) && !(dm && dm->isMatchOver()))
		return false;
	bool close = event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
				 event.keyDown(InputKey::esc);
	if(event.mouseButtonDown(InputButton::left))
		close |= sp || pointInRect(float2(event.mousePos()),
								   endScreenCloseRect(float2(m_gfx_device.window_ref->size())));
	if(dm && dm->isMatchOver()) {
		// Retail MP: after the end screen the players are back in game_setup (0x638000)
		if(m_mp_end_closed || m_mp_end_elapsed < mp_end_line_seconds)
			return false;
		if(close)
			m_mp_end_closed = true;
		return true;
	}
	if(close && !m_is_exiting)
		m_is_exiting = 1;
	return true;
}

void Controller::drawMissionFailedModal(Canvas2D &canvas) const {
	if(const auto *dm = dynamic_cast<const DeathMatch *>(m_game_mode); dm && dm->isMatchOver()) {
		if(m_mp_end_closed)
			return; // game_setup is shown
		string label = dm->clientWon(m_game_mode->currentClientId()) ?
						   locale::get("misc_victory", "Your team was Victorious!") :
						   locale::get("misc_failure", "Your team has Failed!");
		if(m_mp_end_elapsed < mp_end_line_seconds) {
			// The in-world line over the running map (r5_mpA_end1 / r5_mpB_end1)
			float2 vp = float2(canvas.viewport().size());
			res::getFont("transformers_30")
				.draw(canvas, FRect(0.0f, vp.y * 0.25f, vp.x, vp.y * 0.25f + 40.0f),
					  {Color(255, 200, 0), ColorId::black, HAlign::center, VAlign::center}, label);
			return;
		}
		// Retail MP game end (WGameMain 0x476c80): the local player's record won (+0x127)
		// -> Win Screen, else Fail Screen while one of its units lives (0x4e0d20), else
		// Death Screen; the end screen lists the scores (0x639bc0)
		int own_id = m_game_mode->currentClientId();
		string name;
		if(dm->clientWon(own_id)) {
			name = "winscreen";
		} else {
			bool alive = false;
			if(const GameClient *gc = m_game_mode->currentClient())
				for(const auto &pc : gc->pcs)
					if(const Actor *a = m_world->refEntity<Actor>(pc.entityRef()); a && !a->isDead())
						alive = true;
			name = alive ? (m_end_screen_name == "failscreenfemale" ? m_end_screen_name :
														  string("failscreenmale")) :
						   (m_end_screen_name == "deathscreen2" ? m_end_screen_name :
																 string("deathscreen"));
		}
		if(m_end_screen_name != name)
			loadEndScreen(name);
		// Teams / Score / Frags (r5_mpA_end2, r5_mpB_end2): the winner's bar green, others red
		vector<EndScoreRow> scores;
		if(dm->isTeamMode())
			for(int t = 0; t < dm->teamCount(); t++)
				scores.push_back({dm->teamName(t), dm->teamScore(t), dm->teamFrags(t),
								  dm->winnerTeam() == t});
		drawEndScreen(canvas, label, scores);
		return;
	}
	const auto *sp = singlePlayerMode();
	if(sp && sp->isWinScreen() && !sp->isMissionFailed()) {
		// Retail Win Screen (0x63783d): gui/back/winscreen.jpg with misc_victory
		if(m_end_screen_name != "winscreen")
			loadEndScreen("winscreen");
		drawEndScreen(canvas, {}, {}, false);
		return;
	}
	if(!sp || !sp->isMissionFailed())
		return;
	if(m_end_screen_name.empty()) {
		if(sp->missionFailReason() == "fail") {
			bool male = true;
			if(const auto *pc = sp->pcAt(0))
				if(const auto *rpg = sp->soldierRPGForEntity(pc->entityRef()))
					male = rpg->actor_proto.find("female") == string::npos;
			loadEndScreen(male ? "failscreenmale" : "failscreenfemale");
		} else {
			loadEndScreen(std::rand() % 2 ? "deathscreen2" : "deathscreen");
		}
	}
	// MEASURED (retail4 R4.9, r4_end_death_screen): in SP the picture is shown alone, with no
	// label and no CLOSE button, until a click; then the Single Player menu
	drawEndScreen(canvas, {}, {}, false);
}

void Controller::loadEndScreen(const string &name) const {
	m_end_screen_name = name;
	m_end_screen_tex = {};
	for(auto path : {fs::path(ResManager::instance().dataPath()) / "gui" / "back" / (name + ".jpg"),
					 fs::path("data/gui/back") / (name + ".jpg")}) {
		std::error_code ec;
		if(!fs::is_regular_file(path, ec))
			continue;
		auto img = fwk::Image::load(path.generic_string());
		if(img && m_gfx_device.device_ref)
			if(auto vk_img = VulkanImage::createAndUpload(*m_gfx_device.device_ref, *img)) {
				m_end_screen_tex = VulkanImageView::create(*vk_img);
				break;
			}
	}
}

void Controller::drawEndScreen(Canvas2D &canvas, const string &label,
							   CSpan<EndScoreRow> scores, bool close_button) const {
	float2 vp = float2(canvas.viewport().size());
	FRect frame = endScreenFrame(vp);
	float k = frame.width() / 800.0f;
	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp), FColor(0.0f, 0.0f, 0.0f, 1.0f));
	if(m_end_screen_tex) {
		canvas.setMaterial({m_end_screen_tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(frame);
		canvas.setMaterial({});
	}
	if(!label.empty())
		res::getFont("transformers_20")
			.draw(canvas, FRect(frame.x(), frame.y() + 50.0f * k, frame.ex(), frame.y() + 75.0f * k),
				  {Color(255, 200, 0), ColorId::black, HAlign::center, VAlign::center}, label);

	if(!scores.empty()) {
		// 0x63a960: the score list box (125, 200)-(675, 530), black at alpha 150
		FRect box(frame.x() + 125.0f * k, frame.y() + 200.0f * k, frame.x() + 675.0f * k,
				  frame.y() + 530.0f * k);
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(box, FColor(0.0f, 0.0f, 0.0f, 150.0f / 255.0f));
		canvas.setMaterial({});
		const auto &font = res::getFont("liberation_16");
		float y = box.y() + 10.0f * k, lh = float(font.lineHeight()) + 4.0f;
		float score_x = box.x() + box.width() * 0.62f, frags_x = box.ex() - 16.0f * k;
		auto row = [&](const string &a, const string &b, const string &c, Color col) {
			res::drawText(font, canvas, float2(box.x() + 16.0f * k, y), {col, ColorId::black}, a);
			res::drawText(font, canvas, FRect(box.x(), y, score_x, y + lh),
					  {col, ColorId::black, HAlign::right, VAlign::top}, b);
			res::drawText(font, canvas, FRect(box.x(), y, frags_x, y + lh),
					  {col, ColorId::black, HAlign::right, VAlign::top}, c);
			y += lh;
		};
		row(locale::get("scoreList_teams", "Teams"), locale::get("scoreList_numGamesWon", "Score"),
			locale::get("scoreList_frags", "Frags"), Color(30, 240, 45));
		for(const auto &r : scores) {
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(box.x() + 8.0f * k, y, box.ex() - 8.0f * k, y + lh - 2.0f),
								 r.winner ? FColor(0.10f, 0.55f, 0.12f, 0.85f) :
											FColor(0.60f, 0.08f, 0.06f, 0.85f));
			canvas.setMaterial({});
			row(r.team, toString(r.score), toString(r.frags), Color(240, 240, 225));
		}
	}

	if(!close_button)
		return;
	FRect close_btn = endScreenCloseRect(vp);
	if(auto bar = res::getGuiTexture("btn/big/1")) {
		canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(close_btn);
	}
	float led_w = close_btn.width() * (43.0f / 240.0f);
	if(auto led = res::getGuiTexture("btn/big/Up")) {
		float led_h = close_btn.height() * (float(led->size2D().y) / 40.0f);
		canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(
			FRect(close_btn.x(), close_btn.y(), close_btn.x() + led_w, close_btn.y() + led_h));
	}
	canvas.setMaterial({});
	res::getFont("transformers_20")
		.draw(canvas,
			  FRect(close_btn.x() + led_w + 6.0f, close_btn.y(), close_btn.ex(), close_btn.ey()),
			  {Color(255, 200, 0), ColorId::black, HAlign::left, VAlign::center},
			  locale::get("genericGui_close", "CLOSE"));
}

void Controller::drawWorldTextWindow(Canvas2D &canvas) const {
	if(m_world_text.open)
		drawRetailMessageWindow(canvas, m_world_text.title, m_world_text.text);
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

	auto drawScrollableCrtLines = [&](const FRect &crt, const string &text, bool briefing,
									  bool show_start_link) {
		string wrapped = wrapText(font, text, max(120.0f, crt.width() - (briefing ? 0.0f : 32.0f)),
								  briefing);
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

		// Retail CRT text (fnt_monitor) advances 11 px a line: the glyph height + 1 (r3_m1)
		float line_h = float(font.lineHeight()) + 1.0f;
		float text_area_h = crt.height() - (briefing ? 0.0f : 14.0f);
		int vis_lines = max(1, (int)std::floor(text_area_h / line_h));
		int max_scroll = max(0, (int)lines.size() - vis_lines);
		int scroll = clamp(m_dialogue_scroll, 0, max_scroll);

		canvas.setScissorRect(
			IRect((int)crt.x(), (int)crt.y(), (int)crt.ex(), (int)crt.ey()));
		const float x = crt.x() + (briefing ? 0.0f : 10.0f);
		float y = crt.y() + (briefing ? 0.0f : 8.0f);
		const Color phosphor = briefing ? Color(60, 248, 0) : Color(30, 240, 45);
		const auto shadow = briefing && res::retailFonts() ? ColorId::transparent : ColorId::black;
		for(int i = scroll; i < (int)lines.size() && i < scroll + vis_lines; i++) {
			res::drawText(font, canvas, float2(x, y), {phosphor, shadow}, lines[i]);
			y += line_h;
		}

		canvas.setScissorRect(none);

		if(show_start_link) {
			FRect link_rect = pipboyStartMissionRect(crt);
			const char *link = locale::get("pipboy_startMission", "START MISSION");
			int width = res::textAdvance(font, link);
			IRect ext = font.evalExtents(link);
			float2 origin = res::retailTextOrigin(link_rect, width, ext, HAlign::center, VAlign::center);
			Color color = pointInRect(mpos, link_rect) ? Color(140, 255, 140) : phosphor;
			res::drawText(font, canvas, origin, {color, shadow}, link);
			float underline_y = origin.y + float(ext.ey());
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(origin.x, underline_y, origin.x + float(width), underline_y + 1.0f),
								 FColor(color));
			canvas.setMaterial({});
		}

		if(max_scroll > 0 && briefing) {
			FRect up = pipboyBriefingArrowRect(crt, true);
			FRect down = pipboyBriefingArrowRect(crt, false);
			auto drawArrow = [&](FRect rect, const char *texture) {
				if(auto arrow = res::getGuiTexture(texture)) {
					canvas.setMaterial({arrow, phosphor, SimpleBlendingMode::normal});
					canvas.addFilledRect(rect);
				}
			};
			drawArrow(up, pointInRect(mpos, up) ? "btn/scrollu_dn" : "btn/scrollu_up");
			drawArrow(down, pointInRect(mpos, down) ? "btn/scrolld_dn" : "btn/scrolld_up");
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::disabled});
			FRect track(up.x(), up.ey() + 2.0f, up.ex(), down.y());
			canvas.addRect(track, FColor(Color(15, 62, 0)));
			float height = std::round(track.height() * float(vis_lines) / float(lines.size()));
			height = clamp(height, 3.0f, track.height() - 4.0f);
			float top = track.y() + 2.0f + std::round((track.height() - height - 4.0f) * float(scroll) /
													float(max_scroll));
			FRect thumb(track.x() + 2.0f, top, track.ex() - 2.0f, top + height);
			canvas.addFilledRect(thumb, FColor(Color(18, 74, 0)));
			canvas.addFilledRect(FRect(thumb.min() + float2(1), thumb.max() - float2(1)),
								 FColor(Color(36, 148, 0)));
			canvas.setMaterial({});
		} else if(max_scroll > 0) {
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
				res::drawText(bf, canvas, FRect(br.x() + led_w + 4.0f, br.y(), br.ex(), br.ey()),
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
				drawScrollableCrtLines(pipboyBriefingTextRect(panel), full_text, true, show_start);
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
				res::drawText(font, canvas, float2(crt.x() + 10.0f, crt.y() + 6.0f),
						  {Color(50, 245, 65), ColorId::black},
						  stdFormat("TACTICAL MAP - %s", tacticalMapTitle(m_world->mapName()).c_str()));
				res::drawText(font, canvas,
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
							} else if(m_viewer.hasDirectSight(act->ref())) {
								float2 pt = toMap(p.x, p.z);
								FColor color = contactColor(*m_world, act->factionId());
								canvas.addFilledEllipse(pt, float2(2.8f, 2.8f), color, 8);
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
					res::drawText(font, canvas, float2(crt.x() + 14.0f, hdr_y + 4.0f),
							  {Color(90, 255, 110), ColorId::black}, "MOVIES (click to replay):");
					for(int i = 0; i < count; i++) {
						FRect row = pipboyArchiveRowRect(crt, i, count);
						bool hov = pointInRect(mpos, row);
						if(hov) {
							canvas.setMaterial({});
							canvas.addFilledRect(row, FColor(0.10f, 0.45f, 0.14f, 0.55f));
						}
						res::drawText(font, canvas, row,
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

	if(is_tutorial && drawRetailMessageWindow(canvas, m_dialogue_title, m_dialogue_text))
		return;

	if(m_dialogue_launch_map.empty() && drawRetailMessageWindow(canvas, m_dialogue_title, m_dialogue_text))
		return;

	float pad = 18.0f;
	float panel_w = clamp(vp_size.x - 100.0f, 340.0f, 680.0f);
	float inner_w = panel_w - pad * 2.0f;

	string wrapped = wrapText(font, m_dialogue_text, inner_w);
	float2 title_size = float2(font.evalExtents(m_dialogue_title).size());
	float2 body_size = float2(font.evalExtents(wrapped).size());
	string footer = "[Press ENTER / ESC or Click to continue]";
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
	res::drawText(font, canvas, float2(panel.x() + pad, title_y),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, m_dialogue_title);

	float sep_y = title_y + title_size.y + 6.0f;
	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + pad, sep_y), float2(panel.ex() - pad, sep_y),
					  FColor(0.65f, 0.58f, 0.28f, 0.75f));

	res::drawText(font, canvas, float2(panel.x() + pad, sep_y + 8.0f),
			  {(IColor)FColor(0.92f, 0.94f, 0.90f, 1.0f), ColorId::black}, wrapped);

	float footer_x = panel.ex() - pad - footer_size.x;
	float footer_y = panel.ey() - pad - footer_size.y;
	res::drawText(font, canvas, float2(footer_x, footer_y),
			  {(IColor)FColor(0.55f, 0.85f, 0.55f, 0.95f), ColorId::black}, footer);
}

void Controller::drawHubModal(Canvas2D &canvas) const {
	switch(m_hub_modal) {
	case HubModal::recruit:
		drawRecruitModal(canvas);
		break;
	case HubModal::merchant:
		drawMerchantModal(canvas);
		break;
	case HubModal::world_map:
		drawWorldMapModal(canvas);
		break;
	case HubModal::char_sheet:
		if(singlePlayerMode()) {
			drawCharSheetModal(canvas);
			// ui26: the SAVE button's character file dialog, over the sheet
			if(m_chr_save_screen && m_chr_save_screen->isOpen())
				m_chr_save_screen->draw(canvas, float2(m_last_mouse_pos));
		} else
			drawMpCharSheet(canvas);
		break;
	case HubModal::char_create:
		drawCharCreateModal(canvas);
		break;
	case HubModal::encounter_prompt:
		drawEncounterPromptModal(canvas);
		break;
	case HubModal::save_slots:
		drawSaveSlotsModal(canvas);
		break;
	case HubModal::loot_transfer:
		drawLootTransferModal(canvas);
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
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	RecruitLayout lay = recruitLayout(vp_size);
	auto &crt_font = res::getFont("liberation_16");
	const Color green(60, 248, 0), label(230, 200, 75);

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 1.0f));
	if(auto back = res::getGuiTexture("back/RecruitSingle")) {
		canvas.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(lay.o, lay.o + float2(back->size2D())));
	}
	canvas.setMaterial({});
	res::getFont(res::retailFonts() ? "bos_large" : "transformers_30")
		.draw(canvas, lay.at(0, 16, 800, 24), {label, ColorId::black, HAlign::center, VAlign::center},
			  locale::get("singleMenu_recruit", "RECRUITS"));

	// Selected portraits are green, the others a dim grey-green, both with CRT scan lines:
	// odd screen rows at ~45 % (r4_recruit1 / r4_recruit2: (80,187,47) / (44,83,26) selected,
	// (104,149,90) / (47,64,40) not)
	// The soldier's rank insignia (gui/rank/<rank>.zar, Initiate = the "-" of r4_recruit2) at
	// the portrait's bottom-right corner: WPortrait draw 0x4bccaa (overlay +0x143, set by
	// 0x4bc376 from the actor's rank, vfunc 0x340 = 0x56cae0; rank ids 0x8a8f30 without
	// spaces). Hidden when the portrait shows points instead (+0x15b).
	auto drawPortrait = [&](const string &name, const FRect &r, bool selected, int rank_idx = -1) {
		if(name.empty())
			return;
		if(auto tex = res::getGuiTexture("char/" + name)) {
			IColor tint = selected ? IColor(FColor(0.40f, 1.0f, 0.25f, 1.0f)) :
									 IColor(FColor(0.52f, 0.70f, 0.44f, 1.0f));
			canvas.setMaterial({tex, tint, SimpleBlendingMode::normal});
			canvas.addFilledRect(r);
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			for(float y = r.y() + float(int(r.y() - lay.o.y + 1) % 2); y < r.ey(); y += 2.0f)
				canvas.addFilledRect(FRect(r.x(), y, r.ex(), y + 1.0f), FColor(0.0f, 0.0f, 0.0f, 0.55f));
			canvas.setMaterial({});
		}
		if(rank_idx > 0) {
			string file = game::retail::rankName(rank_idx);
			file.erase(std::remove(file.begin(), file.end(), ' '), file.end());
			if(auto ins = res::getGuiTexture("rank/" + file)) {
				float2 sz = float2(ins->size2D());
				canvas.setMaterial({ins, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(FRect(r.max() - sz, r.max()));
				canvas.setMaterial({});
			}
		}
	};
	auto soldierRank = [&](const string &soldier) {
		const auto &soldiers = state.soldiers;
		auto it = soldiers.find(soldier);
		return it == soldiers.end() ? -1 : sp->soldierRankIndex(it->second);
	};
	auto drawPlate = [&](const FRect &btn, const string &text) {
		if(auto bar = res::getGuiTexture("btn/small/1")) {
			canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(btn);
		}
		if(auto led = res::getGuiTexture("btn/small/up")) {
			canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(btn.x(), btn.y(), btn.x() + 27.0f, btn.y() + 22.0f));
		}
		canvas.setMaterial({});
		res::getFont(res::retailFonts() ? "bos_medium" : "transformers_20")
			.draw(canvas, FRect(btn.x() + 32.0f, btn.y(), btn.ex(), btn.ey()),
				  {label, ColorId::black, HAlign::left, VAlign::center}, text);
	};
	// Arrows are greyed while they can't act (r4_recruit2: dismiss grey with a pool pick)
	auto drawArrow = [&](const FRect &r, const char *tex_name, bool enabled) {
		if(auto tex = res::getGuiTexture(tex_name)) {
			IColor tint = enabled ? IColor(ColorId::white) : IColor(FColor(0.45f, 0.45f, 0.45f, 1.0f));
			canvas.setMaterial({tex, tint, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(r.min(), r.min() + float2(tex->size2D())));
			canvas.setMaterial({});
		}
	};

	const auto pool = recruitPool(state);
	int page = RecruitLayout::grid_cols * RecruitLayout::grid_rows;
	int scroll = clamp(m_recruit_scroll, 0, max(0, (int)pool.size() - 1));
	canvas.setScissorRect(IRect(lay.gridArea()));
	int hovered = -1;
	for(int i = 0; i < page && scroll + i < (int)pool.size(); i++) {
		FRect r = lay.grid(i);
		const auto &rec = pool[scroll + i];
		int rank = soldierRank(rec.name);
		if(rank < 0)
			rank = game::retail::recruitRankIndex(rec.rank_idx, 0, 0);
		drawPortrait(rec.portrait, r, m_recruit_sel == scroll + i, rank);
		if(pointInRect(mpos, r))
			hovered = scroll + i;
	}
	canvas.setScissorRect(none);

	int squad_n = min(6, sp->pcCount());
	for(int j = 0; j < squad_n; j++)
		if(const auto *pc = sp->pcAt(j))
			drawPortrait(pc->character().iconName(), lay.squad(j), m_recruit_sel == recruit_sel_squad + j,
						 soldierRank(pc->character().name()));

	// Selection: portrait, name and description
	string sel_name, sel_portrait, sel_desc;
	int sel_rank = -1;
	if(m_recruit_sel >= 0 && m_recruit_sel < (int)pool.size()) {
		const auto &rec = pool[m_recruit_sel];
		sel_name = rec.name, sel_portrait = rec.portrait, sel_desc = rec.bio;
		sel_rank = soldierRank(rec.name);
		if(sel_rank < 0)
			sel_rank = game::retail::recruitRankIndex(rec.rank_idx, 0, 0);
	} else if(m_recruit_sel >= recruit_sel_squad && m_recruit_sel - recruit_sel_squad < squad_n) {
		int j = m_recruit_sel - recruit_sel_squad;
		if(const auto *pc = sp->pcAt(j)) {
			sel_name = pc->character().name();
			sel_portrait = pc->character().iconName();
			sel_rank = soldierRank(sel_name);
			for(const auto &rec : BunkerRoster::allRecruits())
				if(rec.name == sel_name)
					sel_desc = rec.bio;
			if(sel_desc.empty())
				sel_desc = lookupLocale("desc_" + sel_portrait, "");
		}
	}
	drawArrow(lay.hire(), "btn/ArrowR_Up", squad_n < 6);
	drawArrow(lay.dismiss(), "btn/ArrowL_Up", m_recruit_sel > recruit_sel_squad);
	drawPlate(lay.view(), locale::get("char_view", "VIEW"));
	drawPlate(lay.done(), locale::get("genericGui_done", "DONE"));
	if(!sel_name.empty()) {
		drawPortrait(sel_portrait, lay.preview(), true, sel_rank);
		FRect t = lay.at(427, 201, 150, 240);
		res::drawText(crt_font, canvas, t.min(), {green, ColorId::black}, sel_name);
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(t.x(), t.y() + 11, t.ex(), t.y() + 12), FColor(green));
		canvas.setMaterial({});
		float y = t.y() + 14.0f, lh = float(crt_font.lineHeight()) + 1.0f;
		for(auto &line : msgWrapLines(crt_font, msgStripCodes(sel_desc), t.width()))
			if(y + lh <= t.ey()) {
				res::drawText(crt_font, canvas, float2(t.x(), y), {green, ColorId::black}, line);
				y += lh;
			}
	}

	// Hover label: name and rank in a green-framed black box under the cursor (r4_recruit2)
	if(hovered >= 0) {
		const auto &rec = pool[hovered];
		string l1 = rec.name, l2 = recruitMinRankName(rec.rank_idx);
		float w = float(max(crt_font.evalExtents(l1).width(), crt_font.evalExtents(l2).width())) + 6.0f;
		FRect box(mpos.x - 8.0f, mpos.y + 25.0f, mpos.x - 8.0f + w, mpos.y + 25.0f + 24.0f);
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(box, FColor(0, 0, 0, 1));
		canvas.addRect(box, FColor(green));
		canvas.setMaterial({});
		res::drawText(crt_font, canvas, FRect(box.x(), box.y() + 1, box.ex(), box.y() + 12),
					  {green, ColorId::black, HAlign::center, VAlign::top}, l1);
		res::drawText(crt_font, canvas, FRect(box.x(), box.y() + 12, box.ex(), box.y() + 23),
					  {green, ColorId::black, HAlign::center, VAlign::top}, l2);
	}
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
	auto &stencil = res::getFont("transformers_20");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	BarterLayout lay = barterLayout(vp_size);

	auto stock = barterTraderStock();
	const Actor *actor = m_pc ? m_world->refEntity<Actor>(m_pc->entityRef()) : nullptr;
	if(actor && actor->isDead())
		actor = nullptr;

	// Retail r3_barter3: lequip / rloot, the soldier's character CRT and the trader's green
	// figure, then back/Barter over the lower centre (it hides the lower half of the CRT)
	for(auto [tex_name, rect] : {std::pair{"back/lequip", lay.lequip()}, std::pair{"back/rloot", lay.rloot()}})
		if(auto tex = res::getGuiTexture(tex_name)) {
			canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(rect);
		}
	canvas.setMaterial({});
	if(actor)
		hud::drawRetailCharacterCrt(canvas, lay.origin, actor);
	drawGreenEntityFigure(canvas, lay.rightCrt().inset(float2(20.0f, 18.0f)),
						  m_world->refEntity<Actor>(m_barter_trader));
	if(auto tex = res::getGuiTexture("back/Barter")) {
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(lay.barter());
	}
	canvas.setMaterial({});

	struct Cell {
		Item item;
		int count;
		int value = -1;
	};
	auto protoItem = [](const string &id, ProtoId type) -> Maybe<Item> {
		ProtoIndex pidx = findProto(id, type);
		if(!pidx.isValid())
			return none;
		return Item(pidx);
	};
	vector<Cell> left_items, right_items, left_offer, right_offer;
	auto player_items = barterPlayerItems();
	for(int i = 0; i < (int)player_items.size(); i++) {
		int left = player_items[i].second; // what MOVE ITEMS left in the column
		for(const auto &po : m_barter.player_offer)
			if(po.source_index == i && !po.auto_scrip)
				left -= po.count;
		if(left > 0)
			left_items.push_back({player_items[i].first, left});
	}
	for(int i = 0; i < (int)stock.size(); i++) {
		int left = stock[i].count;
		for(const auto &to : m_barter.trader_offer)
			if(to.source_index == i && !to.auto_scrip)
				left -= to.count;
		if(left > 0)
			right_items.push_back({stock[i].item, left});
	}
	for(const auto &po : m_barter.player_offer)
		if(auto item = protoItem(po.proto_id, po.proto_type))
			left_offer.push_back({*item, po.count, po.unit_value});
	for(const auto &to : m_barter.trader_offer)
		if(auto item = protoItem(to.proto_id, to.proto_type))
			right_offer.push_back({*item, to.count, to.unit_value});

	Color crt_col(110, 235, 110);
	Color count_col(230, 230, 210);
	const Cell *hovered = nullptr;
	auto drawItem = [&](const Cell &c, const FRect &cell) {
		if(pointInRect(mpos, cell))
			hovered = &c;
		drawRetailItemCell(canvas, c.item, c.count, cell);
	};
	// Pixel-scrolled lists clipped to their box (retail WInventoryListBox 0x6ce200)
	auto drawColumn = [&](bool trader, const vector<Cell> &items, int scroll) {
		scroll = retail_list::clampScroll(scroll, BarterLayout::contentPx((int)items.size()),
										  BarterLayout::page_px);
		FRect area = lay.list(trader);
		canvas.setScissorRect(IRect((int)area.x(), (int)area.y(), (int)area.ex(), (int)area.ey()));
		for(int i = 0; i < (int)items.size(); i++) {
			FRect cell = lay.cellAt(trader, i, scroll);
			if(cell.ey() <= area.y() || cell.y() >= area.ey())
				continue;
			if(pointInRect(mpos, area))
				drawItem(items[i], cell);
			else
				drawRetailItemCell(canvas, items[i].item, items[i].count, cell);
		}
		canvas.setScissorRect(none);
	};
	drawColumn(false, left_items, m_merchant_sell_scroll);
	drawColumn(true, right_items, m_merchant_buy_scroll);
	for(int i = 0; i < BarterLayout::offer_page; i++) {
		if(i < (int)left_offer.size())
			drawItem(left_offer[i], lay.offerCell(false, i));
		if(i < (int)right_offer.size())
			drawItem(right_offer[i], lay.offerCell(true, i));
	}

	for(bool trader : {false, true})
		for(bool down : {false, true})
			if(auto tex = res::getGuiTexture(down ? "btn/scrolld_up" : "btn/scrollu_up")) {
				canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(lay.scroll(trader, down));
			}
	canvas.setMaterial({});

	// Values under the offer tables (retail manual: "the values are shown under the tables")
	res::drawText(font, canvas, lay.offerValue(false), {crt_col, ColorId::black, HAlign::center, VAlign::center},
			  stdFormat("$%d", m_barter.playerOfferValue()));
	res::drawText(font, canvas, lay.offerValue(true), {crt_col, ColorId::black, HAlign::center, VAlign::center},
			  stdFormat("$%d", m_barter.traderOfferValue()));

	// "All" over both columns, Total Wt under the soldier's (the trader's CRT shows only his figure)
	drawCrtLine(canvas, lay.origin + float2(30.0f, 15.0f), "All");
	drawCrtLine(canvas, lay.origin + float2(636.0f, 15.0f), "All");
	FRect rcrt = lay.rightCrt();
	if(actor && sp)
		if(const auto *rpg = sp->soldierRPGForEntity(actor->ref()))
			drawCrtLine(canvas, lay.origin + float2(24.0f, 424.0f),
						stdFormat("%s %.0f/%.0f", locale::get("equipMenu_weight", "Total Wt:"),
								  sp->carryWeight(actor), sp->maxCarryWeight(*rpg)));
	string info_text = m_modal_status;
	if(hovered) {
		info_text = hovered->item.name().empty() ? hovered->item.id() : hovered->item.name();
		if(hovered->value >= 0)
			info_text += stdFormat("\n$%d", hovered->value);
	}
	if(!info_text.empty())
		res::drawText(font, canvas, FRect(rcrt.x() + 4.0f, rcrt.ey() - 44.0f, rcrt.ex() - 4.0f, rcrt.ey() - 2.0f),
				  {crt_col, ColorId::black, HAlign::left, VAlign::top},
				  wrapText(font, info_text, rcrt.width() - 8.0f));

	auto drawButton = [&](const FRect &r, const string &label, bool enabled) {
		drawRetailMedButton(canvas, r, label, pointInRect(mpos, r), enabled);
	};
	// OFFER lights up only when the soldier's table covers the trader's (BOS.exe 0x4554e7)
	bool can_offer = m_barter.hasOffers() &&
					 (m_barter_gamble || m_barter.playerOfferValue() >= m_barter.traderOfferValue());
	drawButton(lay.offer(), m_barter_gamble ? locale::get("barterGUI_gamble", "GAMBLE") :
											  locale::get("barterGUI_offer", "OFFER"), can_offer);
	drawButton(lay.close(), locale::get("genericGui_done", "DONE"), true);

	// The item being dragged follows the cursor
	if(m_barter_drag.active && distance(mpos, m_barter_drag.start) >= 4.0f) {
		Maybe<Item> dragged;
		int idx = m_barter_drag.index;
		switch(m_barter_drag.pane) {
		case 0:
			if(idx >= 0 && idx < (int)player_items.size())
				dragged = player_items[idx].first;
			break;
		case 1:
			if(idx >= 0 && idx < (int)stock.size())
				dragged = stock[idx].item;
			break;
		case 2:
			if(idx >= 0 && idx < (int)left_offer.size())
				dragged = left_offer[idx].item;
			break;
		case 3:
			if(idx >= 0 && idx < (int)right_offer.size())
				dragged = right_offer[idx].item;
			break;
		}
		FRect uv;
		if(dragged && !dragged->isDummy())
			if(auto tex = dragged->guiImage(false, uv)) {
				float2 sz(tex->size2D().x * uv.width(), tex->size2D().y * uv.height());
				float2 pos = (float2)(int2)(mpos - sz * 0.5f);
				canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(FRect(pos, pos + sz), uv);
				canvas.setMaterial({});
			}
	}
	drawMoveItemsBox(canvas);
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
		auto &btn_font = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
		res::drawText(btn_font, canvas, FRect(btn.x() + led_w, btn.y(), btn.ex() - 2.0f, btn.ey()),
				  {col, ColorId::black, HAlign::center, VAlign::center}, label);
	};
	static const char *s_page_labels[s_world_map_pages_count] = {"Act I-II", "Act II-IV",
																 "Vault 0"};
	for(int p = 0; p < s_world_map_pages_count; p++) {
		FRect btn = worldMapPageButtonRect(panel, p);
		drawSideButton(btn, s_page_labels[p], p == page, !m_travel_active && pointInRect(mpos, btn));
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
	// Retail exploration (r3_bw_wm, 0x6bbd1d): unexplored bos.cam cells are black, seen ones
	// half colour, explored ones full; both carry the olive cell grid
	{
		FRect view = worldMapVisibleView(page);
		const auto &fow = SinglePlayerMode::campaignState().world_fow;
		constexpr int cols = WorldFogOfWar::kCols, rows = WorldFogOfWar::kRows;
		auto cellRect = [&](int c, int r) {
			float2 g0(float(c) / cols, float(r) / rows), g1(float(c + 1) / cols, float(r + 1) / rows);
			float2 s0 = map_rect.min() + (g0 - view.min()) / view.size() * map_rect.size();
			float2 s1 = map_rect.min() + (g1 - view.min()) / view.size() * map_rect.size();
			return FRect(s0, s1);
		};
		int c_lo = clamp((int)std::floor(view.x() * cols), 0, cols - 1);
		int c_hi = clamp((int)std::ceil(view.ex() * cols), 0, cols - 1);
		int r_lo = clamp((int)std::floor(view.y() * rows), 0, rows - 1);
		int r_hi = clamp((int)std::ceil(view.ey() * rows), 0, rows - 1);
		FColor grid_col(126.0f / 255.0f, 114.0f / 255.0f, 20.0f / 255.0f, 0.55f);
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		for(int r = r_lo; r <= r_hi; r++)
			for(int c = c_lo; c <= c_hi; c++) {
				FRect cell = cellRect(c, r);
				if(!fow.isExplored(c, r)) {
					canvas.addFilledRect(cell, FColor(0.0f, 0.0f, 0.0f, 1.0f));
					continue;
				}
				// Seen only: drawn at half colour (0x709820 with 0.5, 0.5, 0.5)
				if(!fow.isFullyExplored(c, r))
					canvas.addFilledRect(cell, FColor(0.0f, 0.0f, 0.0f, 0.5f));
				canvas.addSegment(cell.min(), float2(cell.ex(), cell.y()), grid_col);
				canvas.addSegment(cell.min(), float2(cell.x(), cell.ey()), grid_col);
				canvas.addSegment(float2(cell.ex(), cell.y()), cell.max(), grid_col);
				canvas.addSegment(float2(cell.x(), cell.ey()), cell.max(), grid_col);
			}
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

	// The squad: a green outlined triangle pointing down (r3_bw_wm, 23 x 14 px, rgb 0,204,0)
	float prev_w = canvas.segmentWidth();
	{
		Maybe<float2> squad_pos;
		if(m_travel_active) {
			squad_pos = worldMapPxPos(
				map_rect, page,
				lerp(m_travel_from_px, m_travel_to_px, clamp(m_travel_progress, 0.0f, 1.0f)));
		} else {
			for(int i = 0; i < s_world_map_nodes_per_page; i++)
				if(mapNamesMatch(m_world->mapName(), s_world_map_pages[page][i].map_file)) {
					squad_pos = worldMapNodePos(map_rect, page, i);
					break;
				}
			// At an encounter spot or a fired special's marker
			if(!squad_pos)
				if(auto px = SinglePlayerMode::worldMapSquadPx(m_world->mapName()))
					squad_pos = worldMapPxPos(map_rect, page, *px);
		}
		PVImageView flash_tex;
		if(m_wm_flash)
			flash_tex = res::getGuiTexture(retailEncounterFlashCount(m_wm_flash_time) % 2 ?
											   "misc/worldm/encounter" :
											   "misc/worldm/encounterALT");
		if(squad_pos && flash_tex) {
			// 0x6bc20b: the flash image replaces the squad icon at the squad's position
			auto tex_size = flash_tex->size();
			float2 sz(tex_size.x, tex_size.y);
			canvas.setMaterial({flash_tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(*squad_pos - sz * 0.5f, *squad_pos + sz * 0.5f));
			canvas.setMaterial({});
		} else if(squad_pos && m_wm_flash) {
			// No converted art: an orange bolt in the squad icon's place
			float2 p = *squad_pos;
			FColor bolt(1.0f, 0.55f, 0.0f, 1.0f);
			canvas.setSegmentWidth(3.0f);
			canvas.addSegment(p + float2(3.0f, -10.0f), p + float2(-4.0f, 1.0f), bolt);
			canvas.addSegment(p + float2(-4.0f, 1.0f), p + float2(4.0f, -1.0f), bolt);
			canvas.addSegment(p + float2(4.0f, -1.0f), p + float2(-3.0f, 10.0f), bolt);
			canvas.setSegmentWidth(prev_w);
		} else if(squad_pos) {
			float2 p = *squad_pos;
			FColor tri_col(0.0f, 0.8f, 0.0f, 1.0f);
			float2 a = p + float2(-11.0f, -7.0f), b = p + float2(11.0f, -7.0f), c = p + float2(0.0f, 7.0f);
			canvas.setSegmentWidth(3.0f);
			canvas.addSegment(a, b, tri_col);
			canvas.addSegment(b, c, tri_col);
			canvas.addSegment(c, a, tri_col);
			canvas.setSegmentWidth(prev_w);
		}
	}

	// Location records (0x6bc083): State 0 (Covered) is not drawn; others get a circle of the
	// record's radius in its Color with, below it, the name (Visited) or "Unknown" (UnCovered,
	// r7_z3x1 / r4_m05_wm), in the same colour; no hover highlight, numbers or tags
	Str cur_map = m_world->mapName();
	Color loc_green(5, 220, 3);
	string unknown_label = locale::get("mission_unknown", "Unknown");
	for(int i = 0; i < s_world_map_nodes_per_page; i++) {
		const auto &node = s_world_map_pages[page][i];
		bool uncovered = isWorldNodeUncovered(state, page, i, cur_map);
		if(!uncovered && !isWorldNodeUnlocked(state, page, i, cur_map))
			continue;
		float2 npos = worldMapNodePos(map_rect, page, i);
		Color col = worldMapLocationColor(state, node.map_file);

		canvas.setMaterial({});
		canvas.setSegmentWidth(2.0f);
		canvas.addEllipse(npos, float2(22.0f, 22.0f), FColor(col), 32);
		canvas.setSegmentWidth(prev_w);
		res::drawText(font, canvas, FRect(npos + float2(-90.0f, 26.0f), npos + float2(90.0f, 42.0f)),
				  {col, ColorId::black, HAlign::center, VAlign::center},
				  uncovered ? Str(unknown_label) : Str(node.name));
	}
	// Fired specials / traders (FINDINGS R7.1, r7_z3x1 / r7_t1e): a green circle of the
	// special's radius with its name in green below; not in the location list on the right
	for(const auto &[key, marker] : state.special_markers) {
		const auto *loc = game::retail::findLocationByMap(key);
		if(!loc)
			continue;
		float2 p = worldMapPxPos(map_rect, page, float2(marker));
		float r = worldMapSpecialRadius(*loc);
		canvas.setMaterial({});
		canvas.setSegmentWidth(2.0f);
		canvas.addEllipse(p, float2(r, r), FColor(loc_green), 32);
		canvas.setSegmentWidth(prev_w);
		string name = loc->name[0] ? string(loc->name) : locale::get(loc->name_key, loc->name_key);
		res::drawText(font, canvas, FRect(p + float2(-90.0f, r + 4.0f), p + float2(90.0f, r + 20.0f)),
				  {loc_green, ColorId::black, HAlign::center, VAlign::center}, name);
	}

	// Retail date / clock cluster of back/WorldMap.zar (top right, 800x600 frame pixels
	// (640,8)-(800,116)) at native size: hour dial gui/misc/hourdial/<HH> in the dial glass
	// (696,52)-(744,76) and the counter strip windows (648-670 day, 673-706 month, 707-750
	// year, 752-794 time HHMM; y 16-38). Retail spinners (0x6b58d0..0x6b59f2): day of month,
	// month image gui/misc/months/%02d with index clamp(month, 0, 11) (the archive has 01..12,
	// so December shows NOV: quirk kept), year, clock hh*100+mm. Date from retailDate.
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
		RetailDate date = retailDate(state.campaign_days - 1);
		res::drawText(font, canvas, frame_px(648.0f, 16.0f, 670.0f, 38.0f),
				  {digit_col, ColorId::black, HAlign::center, VAlign::center},
				  stdFormat("%02d", date.day));
		if(auto month = res::getGuiTexture(
			   stdFormat("misc/months/%02d", retailMonthImageIndex(date.month)))) {
			canvas.setMaterial({month, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(frame_px(673.0f, 16.0f, 706.0f, 38.0f));
			canvas.setMaterial({});
		}
		res::drawText(font, canvas, frame_px(707.0f, 16.0f, 750.0f, 38.0f),
				  {digit_col, ColorId::black, HAlign::center, VAlign::center},
				  stdFormat("%d", date.year));
		res::drawText(font, canvas, frame_px(752.0f, 16.0f, 794.0f, 38.0f),
				  {digit_col, ColorId::black, HAlign::center, VAlign::center},
				  stdFormat("%02d%02d", hour, clamp(state.campaign_minutes, 0, 59)));
	}

	// Right-hand CRT: retail's location list (0x6b52be), one row per name of campaign +0xcd in
	// order (the locations as they became Visited, every act), labelled with the record's name
	// and drawn grey once completed (0x8bdd18), else in the record colour (r3_bw_wm)
	{
		FRect info_crt = worldMapFramePx(panel, 652.0f, 123.0f, 787.0f, 370.0f);
		canvas.setScissorRect(IRect(info_crt));
		for(const auto &row : worldMapListRows(state, info_crt, font))
			res::drawText(font, canvas, row.rect.min(),
					  {worldMapLocationColor(state, row.map_file.c_str()), ColorId::black},
					  row.label);
		canvas.setScissorRect(none);
	}
	// FreeFT's status line and "[1-9/Click] Travel | [TAB] Region | [ESC] Close" footer are
	// gone: retail shows neither
}

// Retail drums composite the digit's stored RGB over the background attenuated
// by its alpha. Use two passes with the canvas's standard blend modes.
static void drawRetailDrum(Canvas2D &canvas, float2 origin, Str digits, float scale = 1.0f) {
	const auto &font = res::getFont("bos_spin_large");
	const auto texture = font.texture();
	if(texture && texture->size2D() == int2(182, 22)) {
		for(auto mode : {SimpleBlendingMode::normal, SimpleBlendingMode::additive}) {
			canvas.setMaterial({texture, mode == SimpleBlendingMode::normal ? ColorId::black :
																		ColorId::white, mode});
			for(int i = 0; i < digits.size(); i++) {
				char digit = digits[i];
				int cell = digit == '-' ? 13 : digit - '0';
				if(cell < 0 || (cell > 9 && digit != '-'))
					continue;
				float2 pos = origin + float2(i * 15, 0) * scale;
				canvas.addFilledRect(FRect(pos, pos + float2(13, 22) * scale),
									 FRect(cell / 14.0f, 0, (cell + 1) / 14.0f, 1));
			}
		}
		canvas.setMaterial({});
		return;
	}
	canvas.pushViewMatrix();
	canvas.mulViewMatrix(translation(float3(origin.x, origin.y, 0.0f)) * scaling(scale));
	for(int i = 0; i < digits.size(); ++i)
		res::drawText(font, canvas, float2(float(i * 15), 0.0f),
					  {Color(254, 254, 252), ColorId::transparent}, digits.substr(i, 1));
	canvas.popViewMatrix();
}

void Controller::drawSkilldexModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	// Skill values and sneak state: the active SoldierRPG, or in MP the sheet this client sent
	// for the selected soldier and its replicated sneak flag
	int skill_values[SoldierRPG::skill_count] = {};
	bool sneaking = false;
	if(sp) {
		const auto *rpg = asPtr(sp->activeSoldierRPG());
		if(!rpg)
			return;
		for(int i = 0; i < SoldierRPG::skill_count; i++)
			skill_values[i] = rpg->skills[i];
		sneaking = rpg->sneaking;
	} else {
		const auto *dmc = dynamic_cast<const DeathMatchClient *>(m_game_mode);
		const Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
		const CustomSoldierDef *def = dmc && actor ? dmc->ownSoldierDef(actor->ref()) : nullptr;
		if(!def)
			return;
		for(int i = 0; i < CustomSoldierDef::kNumSkills && i < SoldierRPG::skill_count; i++)
			skill_values[i] = def->skills[i];
		sneaking = actor->mpSneaking();
	}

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

	const auto &tfont = res::getFont("bos_large");
	const bool retail_sp_font = sp && res::retailFonts();
	const float title_offset = retail_sp_font ? -w / 200.0f : 0.0f;
	res::drawText(tfont, canvas,
			   FRect(panel.x() + w * 0.16f, panel.y() + h * (28.0f / 472.0f),
					 panel.x() + w * 0.84f, panel.y() + h * (64.0f / 472.0f)) + float2(title_offset, 0),
			   {Color(230, 200, 75), ColorId::transparent, HAlign::center, VAlign::center}, "SKILLDEX");

	struct SkilldexRow {
		const char *label;
		int skill_idx;
	};
	static const SkilldexRow s_rows[8] = {
		{"Sneak", 8},	  {"Lockpick", 9}, {"Steal", 10},	{"Traps", 11},
		{"First Aid", 6}, {"Doctor", 7},   {"Science", 12}, {"Repair", 13},
	};
	for(int i = 0; i < 8; i++) {
		FRect hit_box = skilldexRowRect(panel, i);
		FRect name_box(hit_box.x(), hit_box.y(), panel.x() + w * (105.0f / 200.0f), hit_box.ey());
		FRect val_box(panel.x() + w * (112.0f / 200.0f), hit_box.y(),
					  panel.x() + w * (158.0f / 200.0f), hit_box.ey());
		bool hovered = pointInRect(mpos, hit_box);
		bool active = (i == 0 && sneaking) ||
					  (m_cursor_mode == CursorMode::skill_target &&
					   m_active_skill_id == s_rows[i].skill_idx);
		if(auto plate = res::getGuiTexture(hovered || active ? "btn/Skill_Dn" : "btn/Skill_Up")) {
			canvas.setMaterial({plate, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(name_box);
			canvas.setMaterial({});
		} else if(hovered || active) {
			canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(name_box, active ? FColor(0.22f, 0.42f, 0.16f, 0.55f) :
													FColor(0.18f, 0.32f, 0.14f, 0.45f));
			canvas.setMaterial({});
		}
		Color label_col = (hovered || active) ? Color(255, 232, 110) : Color(230, 200, 75);
		res::drawText(res::getFont("bos_lite"), canvas, name_box, {label_col, ColorId::transparent, HAlign::center, VAlign::center},
				  s_rows[i].label);
		int pct = (s_rows[i].skill_idx >= 0 && s_rows[i].skill_idx < SoldierRPG::skill_count) ?
					  skill_values[s_rows[i].skill_idx] :
					  0;
		string digits = stdFormat("%03d", pct);
		if(retail_sp_font)
			drawRetailDrum(canvas, val_box.min() + float2(2, 5) * (w / 200.0f), digits, w / 200.0f);
		else
			res::drawText(res::getFont("bos_spin_large"), canvas, val_box,
						  {ColorId::white, ColorId::transparent, HAlign::center, VAlign::center}, digits);
	}
	// Retail help_text useskill = "Use %s Skill (%d)" (skill name, Skilldex hotkey 1..8)
	for(int i = 0; i < 8; i++) {
		FRect hit_box = skilldexRowRect(panel, i);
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

	FRect close_btn = skilldexCloseBtnRect(panel);
	retail_ui::drawSmallButton(canvas, close_btn, "CLOSE", pointInRect(mpos, close_btn),
							   false, "btn/med/4", "btn/med/up", "btn/med/dn", true);
}

namespace {
	// The client's preview: the server sheet with the pending steps applied
	struct MpSheetPreview {
		const DeathMatchClient::PcSheet *sheet = nullptr;
		CustomSoldierDef def;
		int skill_points = 0, perk_points = 0;
	};

	template <class Steps>
	MpSheetPreview mpSheetPreview(const DeathMatchClient *dmc, EntityRef ref, const Steps &steps) {
		MpSheetPreview out;
		out.sheet = dmc ? dmc->pcSheet(ref) : nullptr;
		if(!out.sheet)
			return out;
		out.def = out.sheet->def;
		out.skill_points = out.sheet->skill_points;
		out.perk_points = out.sheet->perk_points;
		for(const auto &step : steps)
			DeathMatchServer::applyMpLevelUp(out.def, out.skill_points, out.perk_points,
											 out.sheet->level, step.kind, step.skill, step.perk);
		return out;
	}

	// The retail sheet's view of an MP soldier (mp12): the game sheet's SPECIAL, 18 skills (ui24:
	// Barter / Gambling / Outdoorsman are in MP sheets; r5_mpA2_view: Malice CH 1 -> Barter 4 %,
	// LK 4 -> Gambling 20 %), traits, perks and tags
	SoldierRPG mpSheetRPG(const CustomSoldierDef &def, int level, int xp, int skill_points,
						  int perk_points) {
		SoldierRPG rpg;
		int *stats[7] = {&rpg.str, &rpg.per, &rpg.end, &rpg.cha, &rpg.intel, &rpg.agi, &rpg.lck};
		for(int i = 0; i < 7; i++)
			*stats[i] = def.special[i];
		for(int i = 0; i < SoldierRPG::skill_count; i++)
			rpg.skills[i] = i < CustomSoldierDef::kNumSkills ? def.skills[i] : 0;
		for(int i = CustomSoldierDef::kNumSkills; i < SoldierRPG::skill_count; i++)
			rpg.skills[i] = retailSkillBaseline(rpg, i);
		// Shown by name (the MP sheets keep perk / trait ids: "awareness" -> "Awareness")
		for(const auto &id : def.perks) {
			const auto *perk = PerkDatabase::instance().findPerk(id);
			rpg.perks.push_back(perk ? perk->name : id);
		}
		for(const auto &id : def.traits) {
			const auto *trait = PerkDatabase::instance().findTrait(id);
			rpg.traits.push_back(trait ? trait->name : id);
		}
		rpg.race = def.race;
		rpg.actor_proto = def.actor_proto;
		rpg.tag_skills = def.tag_skills;
		rpg.level = max(1, level);
		rpg.xp = xp;
		rpg.skill_points = skill_points;
		rpg.pending_perk_points = perk_points;
		rpg.max_ap = rpg.ap = float(retailDerivedStats(rpg).max_ap);
		rpg.portrait_icon = def.name; // set by the caller when known
		return rpg;
	}

	// Perks the soldier could take now (eligible first, as the SP picker)
	vector<string> mpEligiblePerks(const MpSheetPreview &pv) {
		vector<string> out;
		if(!pv.sheet)
			return out;
		for(const auto &name : SinglePlayerMode::availablePerks()) {
			CustomSoldierDef def = pv.def;
			int skp = pv.skill_points, pp = max(1, pv.perk_points);
			if(DeathMatchServer::applyMpLevelUp(def, skp, pp, pv.sheet->level, 1, -1, name))
				out.push_back(name);
		}
		return out;
	}
}

void Controller::drawMpCharSheet(Canvas2D &canvas) const {
	// mp12: the retail char screen (CharReview, as SP) for MP soldiers too
	drawCharSheetModal(canvas);
}

bool Controller::handleMpCharSheetClick(float2 mpos) {
	// The retail sheet's widgets (drawCharSheetModal): DONE / CANCEL, the skill [+] (MP skills,
	// skillPointCost), the PERKS / STATUS / KILLS tabs and the perk picker rows
	auto *dmc = dynamic_cast<DeathMatchClient *>(m_game_mode);
	float2 vp_size = float2(m_gfx_device.window_ref->size());
	FRect panel = charSheetPanelRect(vp_size);
	if(m_mp_recruit_view >= 0) { // RECRUITS VIEW: DONE only
		if(pointInRect(mpos, charSheetDoneBtnRect(panel)))
			m_mp_recruit_view = -1;
		for(int t = 0; t < 3; t++)
			if(pointInRect(mpos, charSheetTabRect(panel, t)))
				m_charsheet_tab = t;
		return true;
	}
	if(pointInRect(mpos, charSheetDoneBtnRect(panel))) {
		// 0x467900: in a net game DONE sends the changes
		if(dmc && !m_mp_levelup.empty()) {
			vector<DeathMatchClient::LevelUpAction> actions;
			for(const auto &step : m_mp_levelup)
				actions.push_back({step.kind, step.skill, step.perk});
			dmc->sendLevelUp(m_actor_ref, actions);
		}
		m_mp_levelup.clear();
		closeHubModal();
		return true;
	}
	if(pointInRect(mpos, charSheetCancelBtnRect(panel))) {
		m_mp_levelup.clear();
		closeHubModal();
		return true;
	}
	for(int t = 0; t < 3; t++)
		if(pointInRect(mpos, charSheetTabRect(panel, t))) {
			m_charsheet_tab = t;
			return true;
		}
	auto pv = mpSheetPreview(dmc, m_actor_ref, m_mp_levelup);
	if(!pv.sheet)
		return false;
	auto tryStep = [&](MpLevelUpStep step) {
		CustomSoldierDef def = pv.def;
		int skp = pv.skill_points, pp = pv.perk_points;
		if(!DeathMatchServer::applyMpLevelUp(def, skp, pp, pv.sheet->level, step.kind, step.skill,
											 step.perk))
			return false;
		m_mp_levelup.push_back(std::move(step));
		return true;
	};
	for(int i = 0; i < CustomSoldierDef::kNumSkills; i++)
		if(pointInRect(mpos, charSheetSkillPlusRect(charSheetSkillRowRect(panel, i))))
			return tryStep({0, i, {}});
	if(pv.perk_points > 0 && m_charsheet_tab == 0) {
		auto perks = mpEligiblePerks(pv);
		constexpr int perks_per_page = 4;
		int first = clamp(m_perk_scroll, 0, max(0, (int)perks.size() - perks_per_page));
		for(int i = 0; i < perks_per_page && first + i < (int)perks.size(); i++)
			if(pointInRect(mpos, charSheetPerkRowRect(panel, i)))
				return tryStep({1, -1, perks[first + i]});
	}
	return false;
}

void Controller::drawCharSheetModal(Canvas2D &canvas) const {
	auto *sp = singlePlayerMode();
	// MP (mp12): the same retail sheet for the client's soldier (the char key opens panel 3 with
	// no MP gate, 0x471aa0(3) -> 0x458b40): the server's game sheet with the pending level-up
	// steps; RECRUITS VIEW shows a pool recruit read-only (r5_mpA2_view)
	const auto *dmc = sp ? nullptr : dynamic_cast<const DeathMatchClient *>(m_game_mode);
	if(!sp && !dmc)
		return;
	Maybe<SoldierRPG> mp_rpg;
	vector<string> mp_perks;
	string mp_name, mp_bio;
	int mp_preview_points = 0, mp_hp_bonus = 0;
	if(dmc) {
		const auto &pool = mpPremadePool();
		auto order = mpRecruitOrder();
		if(m_mp_recruit_view >= 0 && m_mp_recruit_view < (int)order.size()) {
			const auto &def = pool[order[m_mp_recruit_view]];
			mp_rpg = mpSheetRPG(def, retail::levelForXP(def.xp), def.xp, 0, 0);
			mp_rpg->portrait_icon = mpRecruitFile(def);
			mp_name = mpRecruitName(def);
			mp_preview_points = mpSoldierCost(def);
			mp_hp_bonus = def.hp_bonus;
			mp_bio = locale::get(("desc_" + mpRecruitFile(def)).c_str(), "");
		} else {
			auto pv = mpSheetPreview(dmc, m_actor_ref, m_mp_levelup);
			if(!pv.sheet)
				return;
			mp_rpg = mpSheetRPG(pv.def, pv.sheet->level, pv.sheet->xp, pv.skill_points,
								pv.perk_points);
			{ // the unit's running chems (blk1): retail shows the effective values, as SP
				int *stats[7] = {&mp_rpg->str, &mp_rpg->per, &mp_rpg->end, &mp_rpg->cha,
								 &mp_rpg->intel, &mp_rpg->agi, &mp_rpg->lck};
				for(int i = 0; i < 7; i++)
					*stats[i] += pv.sheet->special_delta[i];
				for(int i = 0; i < min(SoldierRPG::skill_count, 18); i++)
					mp_rpg->skills[i] += pv.sheet->skill_delta[i];
				mp_rpg->timed_effects = deserializeTimedEffects(pv.sheet->effects);
			}
			mp_name = pv.def.name;
			mp_perks = mpEligiblePerks(pv);
			if(const auto *premade = findPremade(pv.def))
				mp_bio = locale::get(("desc_" + mpRecruitFile(*premade)).c_str(), "");
		}
	}
	const auto *rpg = sp ? asPtr(sp->activeSoldierRPG()) : &*mp_rpg;
	// Recruit preview (VIEW on a pool recruit, r4_recruit3)
	Maybe<SoldierRPG> preview_rpg =
		!sp || m_recruit_view.empty() ? Maybe<SoldierRPG>() : sp->recruitPreviewRPG(m_recruit_view);
	const bool preview = !!preview_rpg || (dmc && m_mp_recruit_view >= 0);
	if(preview_rpg)
		rpg = &*preview_rpg;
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
		// back/char_filler is not drawn over it. The MP lobby's VIEW (retail WCharacter
		// 0x458b40 with mode bit 7, from 'char_view' 0x4d4e70; bit 6: MP Edit Char.) is an
		// 800x600 window: Char_filler (800x128) at (0, 472) and CharRightFill (200x470) at
		// (600, 0) over CharReview's right column.
		if(dmc && m_mp_recruit_view >= 0) {
			if(auto filler = res::getGuiTexture("back/char_filler")) {
				canvas.setMaterial({filler, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(FRect(panel.x(), panel.ey(), panel.ex(),
										   panel.ey() + h * (128.0f / 472.0f)));
			}
			if(auto fill = res::getGuiTexture("back/CharRightFill")) {
				canvas.setMaterial({fill, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(FRect(panel.x() + w * (600.0f / 800.0f), panel.y(), panel.ex(),
										   panel.y() + h * (470.0f / 472.0f)));
			}
		}
	} else {
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(panel, FColor(0.06f, 0.08f, 0.06f, 0.95f));
	}
	canvas.setMaterial({});

	// Draw the entire sheet in its native coordinate space so the 10 px bitmap skill rows
	// scale with their hit rectangles on smaller viewports.
	float scale = w / 800.0f;
	canvas.pushViewMatrix();
	canvas.mulViewMatrix(translation(float3(panel.x(), panel.y(), 0.0f)) * scaling(scale));
	mpos = (mpos - float2(panel.x(), panel.y())) / scale;
	panel = FRect(0.0f, 0.0f, 800.0f, 472.0f);
	w = panel.width();
	h = panel.height();

	Color phosphor(60, 248, 0);
	Color gold(255, 210, 60);
	const bool retail_sp_font = sp && res::retailFonts();
	Color ink = retail_sp_font ? Color(20, 20, 0) : Color(32, 24, 14);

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
	auto &stencil_big = res::getFont("transformers_30");
	Color plate_yellow(230, 200, 75);

	// Top header plates as retail prints them (16_mission1_charsheet): NAME | AGE nn SEX | RACE
	string name = dmc ? mp_name : preview ? m_recruit_view : m_pc ? m_pc->character().name() : string("Rex");
	string race_str = rpg->race.empty() ? string("Human") : capitalizeWords(rpg->race);
	// Each soldier's own rank (retail: from the soldier's CH / esh Rank, missions and reputation)
	string rank_str = sp ? game::retail::rankName(sp->soldierRankIndex(*rpg)) : string();
	if(rank_str.empty())
		rank_str = formatRank(state.rank);
	auto upper = [](string s) {
		for(char &c : s)
			c = (char)std::toupper((unsigned char)c);
		return s;
	};
	// Retail attribs age / sex (index 14 / 16) of the recruit entities; every other retail
	// actor (the pregens included: Mick shows AGE 19) keeps the default age 19.
	struct RecruitAgeSex {
		const char *ent;
		int age, female;
	};
	static const RecruitAgeSex s_recruit_age_sex[] = {
		{"dc01.ent", 19, 0}, {"dc02.ent", 19, 0}, {"dc03.ent", 19, 0}, {"dc04.ent", 19, 1},
		{"go01.ent", 19, 1}, {"go02.ent", 19, 1}, {"go03.ent", 19, 0}, {"go04.ent", 19, 0},
		{"go05.ent", 19, 0}, {"go06.ent", 19, 0}, {"hf01.ent", 18, 1}, {"hf02.ent", 19, 1},
		{"hf03.ent", 20, 1}, {"hf04.ent", 21, 1}, {"hf05.ent", 22, 1}, {"hf06.ent", 23, 1},
		{"hf07.ent", 25, 1}, {"hf08.ent", 19, 1}, {"hf09.ent", 18, 1}, {"hf10.ent", 21, 1},
		{"hf11.ent", 24, 1}, {"hf12.ent", 25, 1}, {"hf13.ent", 26, 1}, {"hf14.ent", 19, 1},
		{"hf15.ent", 18, 1}, {"hf16.ent", 24, 1}, {"hm01.ent", 18, 0}, {"hm02.ent", 19, 0},
		{"hm03.ent", 20, 0}, {"hm04.ent", 19, 0}, {"hm05.ent", 22, 0}, {"hm06.ent", 23, 0},
		{"hm07.ent", 25, 0}, {"hm08.ent", 19, 0}, {"hm09.ent", 18, 0}, {"hm10.ent", 21, 0},
		{"hm11.ent", 24, 0}, {"hm12.ent", 25, 0}, {"hm13.ent", 26, 0}, {"hm14.ent", 19, 0},
		{"hm15.ent", 18, 0}, {"hm16.ent", 24, 0}, {"ra01.ent", 19, 0}, {"ra02.ent", 23, 0},
		{"ra03.ent", 21, 1}, {"ra04.ent", 25, 0}, {"ra05.ent", 24, 1}, {"rv01.ent", 18, 1},
		{"rv02.ent", 20, 0}, {"rv03.ent", 25, 1}, {"rv04.ent", 26, 1}, {"sm01.ent", 19, 0},
		{"sm02.ent", 19, 0}, {"sm03.ent", 19, 1}, {"sm04.ent", 19, 0}, {"sm05.ent", 19, 1},
		{"tr01.ent", 19, 0}, {"tr02.ent", 23, 1}, {"tr03.ent", 21, 0}, {"tr04.ent", 25, 1},
		{"tr05.ent", 24, 0},
	};
	int age = 19;
	bool female = rpg->actor_proto.find("female") != string::npos;
	if(const auto *rec = game::retail::findRecruit(name))
		for(const auto &ras : s_recruit_age_sex)
			if(string(ras.ent) == rec->ent) {
				age = ras.age;
				female = ras.female != 0;
				break;
			}
	retail_ui::drawGui(canvas, "btn/CName_Up", FRect(0, 0, 135, 33));
	retail_ui::drawGui(canvas, "btn/CAge_Up", FRect(135, 0, 215, 33));
	retail_ui::drawGui(canvas, "btn/CSex_Up", FRect(215, 0, 296, 33));
	retail_ui::drawGui(canvas, "btn/CRace_Up", FRect(296, 0, 509, 33));
	auto plate = [](float x0, float x1) { return FRect(x0, 4, x1, 28); };
	for(const auto &prefab : retailPrefabs()) {
		if(rpg->portrait_icon == prefab.key && !rpg->creator_built) {
			age = prefab.age;
			female = prefab.female;
			break;
		}
	}
	res::drawText(stencil_big, canvas, plate(2.0f, 133.0f),
				  {plate_yellow, ColorId::transparent, HAlign::center, VAlign::center}, upper(name));
	res::drawText(stencil_big, canvas, plate(141.0f, 186.0f),
				  {plate_yellow, ColorId::transparent, HAlign::left, VAlign::center}, "AGE");
	res::drawText(stencil_big, canvas, plate(189.0f, 214.0f),
				  {plate_yellow, ColorId::transparent, HAlign::left, VAlign::center}, stdFormat("%d", age));
	res::drawText(stencil_big, canvas, plate(216.0f, 296.0f),
				  {plate_yellow, ColorId::transparent, HAlign::center, VAlign::center},
				  female ? "FEMALE" : "MALE");
	res::drawText(stencil_big, canvas, plate(300.0f, 505.0f),
				  {plate_yellow, ColorId::transparent, HAlign::center, VAlign::center}, upper(race_str));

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
		float sy = panel.y() + h * ((41.0f + i * 32.0f) / 472.0f);
		float sh = h * (22.0f / 472.0f);
		FRect drum(panel.x() + w * (38.0f / 800.0f), sy, panel.x() + w * (70.0f / 800.0f), sy + sh);
		FRect lbl(panel.x() + w * (78.0f / 800.0f), sy, panel.x() + w * (148.0f / 800.0f), sy + sh);
		FRect hit(drum.x(), sy, lbl.ex(), sy + sh);
		bool hov = pointInRect(mpos, hit);
		if(hov)
			hover_desc = s_special_descs[i];
		static const char *s_special_abbr[7] = {"ST", "PE", "EN", "CH", "IN", "AG", "LK"};
		res::drawText(stencil_big, canvas,
						 FRect(panel.x() + w * (7.0f / 800.0f), sy - 6.0f,
							   panel.x() + w * (37.0f / 800.0f), sy + sh - 3.0f),
						 {plate_yellow, retail_sp_font ? ColorId::transparent : ColorId::black,
						  HAlign::center, VAlign::center},
						 s_special_abbr[i]);
		string digits = stdFormat("%02d", specials[i].second);
		if(retail_sp_font)
			drawRetailDrum(canvas, drum.min() + float2(3, -1), digits);
		else
			res::getFont("bos_spin_large")
				.draw(canvas, drum, {Color(240, 240, 225), ColorId::black, HAlign::center, VAlign::center}, digits);
		res::drawText(font, canvas, lbl,
				  {hov ? Color(255, 245, 130) : phosphor, ColorId::transparent, HAlign::left,
				   VAlign::center},
				  specialRatingWord(specials[i].second));
	}

	// Level / XP box below SPECIAL
	float sx = w / 800.0f, sy = h / 472.0f;
	auto pos = [&](float x, float y) { return float2(panel.x() + x * sx, panel.y() + y * sy); };
	int next_lv_xp = game::retail::xpForLevel(min(rpg->level + 1, game::retail::max_level));
	res::drawText(font, canvas, pos(22, 275), {phosphor, ColorId::transparent},
				  stdFormat("Level: %d", rpg->level));
	res::drawText(font, canvas, pos(22, 286), {phosphor, ColorId::transparent},
				  stdFormat("Experience: %d", rpg->xp));
	res::drawText(font, canvas, pos(22, 297), {phosphor, ColorId::transparent},
				  stdFormat("Next Level: %d", next_lv_xp));

	// Center column: HP/Status (top) + Complete Derived Stats (middle)
	const Actor *pc_actor =
		dmc ? (preview ? nullptr : m_world->refEntity<Actor>(m_actor_ref)) :
		m_pc && !preview ? m_world->refEntity<Actor>(m_pc->entityRef()) : nullptr;
	int cur_hp = pc_actor ? pc_actor->hitPoints() : 0;
	int max_hp = !pc_actor ? 100 : sp ? sp->soldierMaxHPForEntity(pc_actor->ref()) : pc_actor->maxHitPoints();
	if(dmc && preview) {
		max_hp = cur_hp = game::retailDerivedStats(*rpg).max_hp + mp_hp_bonus;
	} else if(preview) {
		if(const auto *rr = BunkerRoster::findRecruit(m_recruit_view); rr && rr->hit_points > 0)
			max_hp = rr->hit_points;
		else
			max_hp = game::retailDerivedStats(*rpg).max_hp;
		cur_hp = max_hp;
	}
	bool has_armour = pc_actor && !pc_actor->inventory().armour().isDummy();
	auto rd = game::retailDerivedStats(*rpg);
	// No prone bonus: retail applies prone as a -4 hit-chance term on the attacker (combat4)
	int ac = rd.armor_class + (has_armour ? pc_actor->inventory().armour().proto().armor_class : 0);
	int dmg_res = has_armour ?
					  int(std::lround(
						  pc_actor->inventory().armour().proto().damageResistance(DamageType::bullet) *
						  100.0f)) :
					  0;
	int melee_dmg = rd.melee_damage;
	int heal_rate = rd.heal_rate;
	int poison_res = rd.poison_resist;
	int rad_res = rd.rad_resist;
	float max_cw = sp ? sp->maxCarryWeight(*rpg) : float(rd.carry_weight);
	res::drawText(font, canvas, pos(170, 47), {phosphor, ColorId::transparent},
				  stdFormat("Hit Points %d/%d", cur_hp, max_hp));

	struct DerivedRow {
		const char *label;
		string value;
		const char *desc;
	};
	const DerivedRow derived_rows[] = {
		{"Armor Class", toString(ac), "Reduces the chance for enemies to hit this soldier."},
		{"Melee Dmg.", toString(melee_dmg), "Bonus damage dealt with unarmed and melee weapons."},
		{"Bonus Dmg.", stdFormat("%d%%", rd.bonus_damage), "Percentage bonus applied to damage."},
		{"Damage Res.", stdFormat("%d%%", dmg_res), "Percentage of damage absorbed by armor."},
		{"Poison Res.", stdFormat("%d%%", poison_res), "Reduces incoming poison accumulation."},
		{"Rad. Res.", stdFormat("%d%%", rad_res), "Reduces radiation exposure."},
		{"Action Pts.", toString(int(rpg->max_ap)), "Points available for movement, attacks, and skills."},
		{"Carry Wt.", stdFormat("%.0f", max_cw), "Maximum equipment weight before becoming encumbered."},
		{"Heal Rate", toString(heal_rate), "HP recovered while resting or traveling overland."},
		{"Crit. Chance", toString(rd.crit_chance), "Base chance to score a critical hit."},
		{"Skill rate", toString(rd.skill_rate), "Skill points earned per level."},
		{"Perk rate", toString(rd.perk_rate), "Levels between perks."},
	};
	for(int i = 0; i < (int)std::size(derived_rows); i++) {
		float y = 174.0f + i * 11.0f;
		const auto &row = derived_rows[i];
		bool hov = pointInRect(mpos, FRect(pos(170, y), pos(289, y + 11)));
		if(hov)
			hover_desc = row.desc;
		Color value_color = i == 0 || i == 3 ? Color(110, 160, 255) : phosphor;
		res::drawText(font, canvas, pos(170, y), {hov ? gold : phosphor, ColorId::transparent},
					  row.label);
		res::drawText(font, canvas, pos(257, y), {hov ? gold : value_color, ColorId::transparent},
					  row.value);
	}

	// The currently selected metal tab strip overlays the CharReview background.
	static const char *s_tab_art[] = {"btn/statustab1", "btn/statustab2", "btn/statustab3"};
	retail_ui::drawGui(canvas, s_tab_art[clamp(m_charsheet_tab, 0, 2)], FRect(2, 318, 294, 354));
	// Clickable metal tabs above bottom-left bay: PERKS | STATUS | KILLS
	static const char *s_tab_labels[3] = {"PERKS", "STATUS", "KILLS"};
	for(int t = 0; t < 3; t++) {
		FRect tr = charSheetTabRect(panel, t);
		bool hov = pointInRect(mpos, tr);
		res::drawText(stencil_big, canvas, tr + float2(t == 2 ? 1.0f : -1.0f, 1.0f),
					  {hov ? gold : plate_yellow, ColorId::transparent, HAlign::center, VAlign::center},
					  s_tab_labels[t]);
	}

	// Bottom-left black bay: Perks / Status / Kills tab content
	FRect perks_box = charSheetPerksBoxRect(panel);
	if(m_charsheet_tab == 0) {
		bool picking_perk = rpg->pending_perk_points > 0;
		if(picking_perk) {
			auto sorted_perks = sp ? sortedPerksForPicker(sp, rpg) : mp_perks;
			constexpr int perks_per_page = 4;
			int total_perks = (int)sorted_perks.size();
			int pscroll = clamp(m_perk_scroll, 0, max(0, total_perks - perks_per_page));
			int pcount = min(perks_per_page, max(0, total_perks - pscroll));
			res::drawText(font, canvas, float2(perks_box.x() + 6.0f, perks_box.y() + 2.0f),
					  {gold, ColorId::black}, "PICK A PERK (Click)");
			for(int i = 0; i < pcount; i++) {
				const string &pname = sorted_perks[pscroll + i];
				FRect prow = charSheetPerkRowRect(panel, i);
				bool hov = pointInRect(mpos, prow);
				res::drawText(font, canvas, float2(prow.x() + 4.0f, prow.y()),
						  {hov ? gold : phosphor, ColorId::black}, pname);
			}
		} else {
			float py = perks_box.y() + 4.0f;
			for(const auto &perk : rpg->perks) {
				if(py > perks_box.ey() - 18.0f)
					break;
				res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
						  "* " + perk);
				py += 18.0f;
			}
		}
	} else if(m_charsheet_tab == 1) {
		// STATUS tab: Poison, Radiation, Crippled limbs, Karma, and acquired Traits
		float py = perks_box.y() + 4.0f;
		Color warn_col(255, 110, 75);
		bool has_tox = (int(rpg->poison) > 0 || int(rpg->radiation) > 0);
		res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py),
				  {has_tox ? warn_col : phosphor, ColorId::black},
				  stdFormat("Poison: %d  |  Radiation: %d", int(rpg->poison), int(rpg->radiation)));
		py += 17.0f;
		bool has_crip = rpg->crippled_arm || rpg->crippled_leg;
		string limb_str = (rpg->crippled_arm && rpg->crippled_leg) ? "Crippled: Arm, Leg" :
						  rpg->crippled_arm						   ? "Crippled: Arm" :
						  rpg->crippled_leg						   ? "Crippled: Leg" :
																	 "Limbs: Healthy";
		res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py),
				  {has_crip ? warn_col : phosphor, ColorId::black}, limb_str);
		py += 17.0f;
		int soldier_rep = sp ? sp->soldierReputation(*rpg) : 0; // per soldier (retail sheet 0x466888)
		const char *rep_title = game::retail::reputationTitle(soldier_rep);
		res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py), {gold, ColorId::black},
				  stdFormat("Karma: %d (%s)", soldier_rep, rep_title));
		py += 18.0f;
		if(pc_actor) {
			float weight = sp ? sp->carryWeight(pc_actor) : pc_actor->inventory().weight();
			res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
						  stdFormat("Carry Wt: %.0f/%.0f", weight, max_cw));
			py += 17.0f;
		}
		if(rpg->traits.empty()) {
			res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
					  "Traits: None");
		} else {
			string traits_line = "Traits: ";
			for(size_t i = 0; i < rpg->traits.size(); i++) {
				if(i > 0)
					traits_line += ", ";
				traits_line += rpg->traits[i];
			}
			res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
					  wrapText(font, traits_line, perks_box.width() - 12.0f));
		}
	} else {
		// KILLS tab: Enemies eliminated, Operations completed, Rank & XP progress
		int initial = sp ? sp->initialEnemies() : 0;
		int sector_kills = sp ? max(0, initial - sp->livingEnemies()) : 0;
		if(dmc)
			for(const auto &st : dmc->stats())
				if(st.client_id == dmc->currentClientId())
					sector_kills = st.kills; // the player's frags
		float py = perks_box.y() + 4.0f;
		string kills_str = initial > 0 ?
							   stdFormat("Hostiles Eliminated: %d / %d", sector_kills,
										 initial) :
							   stdFormat("Hostiles Eliminated: %d", sector_kills);
		res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py), {gold, ColorId::black}, kills_str);
		py += 19.0f;
		res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
				  stdFormat("Operations Complete: %d", (int)state.completed_missions.size()));
		py += 19.0f;
		res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
				  stdFormat("Rank: %s", rank_str.c_str()));
		py += 19.0f;
		res::drawText(font, canvas, float2(perks_box.x() + 6.0f, py), {phosphor, ColorId::black},
				  stdFormat("XP: %d  (Level %d)", rpg->xp, rpg->level));
	}

	// Skill Points drum above upper-right CRT.
	FRect sp_drum(pos(484, 38), pos(522, 56));
	string point_digits = stdFormat("%02d", rpg->skill_points);
	if(retail_sp_font && point_digits.size() == 2)
		drawRetailDrum(canvas, pos(493, 40), point_digits);
	else
		res::getFont("bos_spin_large")
			.draw(canvas, sp_drum, {Color(240, 240, 225), ColorId::black, HAlign::center, VAlign::center},
				  point_digits);
	const auto skill_title_shadow = retail_sp_font ? ColorId::transparent : ColorId::black;
	float2 title_shift = retail_sp_font ? float2(3, 2) : float2(0);
	res::drawText(stencil_big, canvas, FRect(pos(322, 38), pos(400, 58)) + title_shift,
				  {plate_yellow, skill_title_shadow, HAlign::left, VAlign::center}, "SKILLS");
	float2 points_shift = retail_sp_font ? float2(2, 2) : float2(0);
	res::drawText(stencil_big, canvas, FRect(pos(528, 38), pos(580, 58)) + points_shift,
				  {plate_yellow, skill_title_shadow, HAlign::left, VAlign::center}, "PTS.");

	// The empty skill-point drum leaves the slider parked on the first row.
	if(sp && !preview && rpg->skill_points == 0 && m_charsheet_alloc_history.empty()) {
		retail_ui::drawGui(canvas, "btn/sk_slider", FRect(pos(554, 58), pos(597, 87)));
		retail_ui::drawGui(canvas, "btn/splus_up", FRect(pos(578, 62), pos(592, 72)));
		retail_ui::drawGui(canvas, "btn/sminus_up", FRect(pos(578, 73), pos(592, 83)));
	}

	// Upper-right CRT: skills in retail order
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
	int tagged_level = retail_sp_font ? 160 : 196;
	const Color tagged_color(tagged_level, tagged_level, tagged_level);
	for(int i = 0; i < count; i++) {
		FRect row = charSheetSkillRowRect(panel, i);
		bool hovered = pointInRect(mpos, row);
		// MP sheets raise all 18 skills, at skillPointCost (0x60fbc3)
		bool can_spend = dmc ? !preview && i < CustomSoldierDef::kNumSkills &&
								   rpg->skill_points >= retail::skillPointCost(rpg->skills[i])
							 : rpg->skill_points > 0;
		bool can_undo = !dmc && m_charsheet_has_snapshot && name == m_charsheet_saved_soldier &&
						rpg->skills[i] > m_charsheet_saved_skills[i];
		bool tagged = std::find(rpg->tag_skills.begin(), rpg->tag_skills.end(), i) !=
					  rpg->tag_skills.end();
		Color col = hovered ? gold : tagged ? tagged_color : phosphor;
		string full_name = string(rpg->skillName(i));
		string val = stdFormat("%d%%", rpg->skills[i]);
		FRect plus_r = charSheetSkillPlusRect(row);
		FRect minus_r = charSheetSkillMinusRect(row);
		if(hovered) {
			hover_desc = stdFormat("%s (%d%%)\n%s", full_name.c_str(), rpg->skills[i],
								   (i < 18) ? s_skill_descs[i] : "");
			if(can_spend)
				hover_desc += "\nClick [+] to invest Skill Points.";
			if(can_undo)
				hover_desc += " Click [-] to undo.";
		}
		res::drawText(font, canvas, float2(row.x() + 1.0f, row.y()), {col, ColorId::transparent}, full_name);
		FRect val_rect(row.x(), row.y(), panel.x() + 563.0f * sx, row.ey());
		res::drawText(font, canvas, val_rect, {col, ColorId::transparent, HAlign::right, VAlign::top}, val);

		if(can_undo && !retail_ui::drawGui(canvas,
				pointInRect(mpos, minus_r) ? "btn/sminus_dn" : "btn/sminus_up", minus_r))
			res::drawText(font, canvas, minus_r, {gold, ColorId::black, HAlign::center}, "-");
		if(can_spend && !retail_ui::drawGui(canvas,
				pointInRect(mpos, plus_r) ? "btn/splus_dn" : "btn/splus_up", plus_r))
			res::drawText(font, canvas, plus_r, {phosphor, ColorId::black, HAlign::center}, "+");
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
	} else if(dmc) {
		note_txt = retail_markup::strip(mp_bio); // the recruit's characters.txt bio (r5_mpA2_view)
	} else {
		note_txt = retail_markup::strip(locale::get(("desc_" + rpg->portrait_icon).c_str(), ""));
		if(note_txt.empty())
			note_txt = stdFormat("%s - Brotherhood of Steel %s.", name.c_str(), rank_str.c_str());
	}
	const bool show_bio_heading = hover_desc.empty() && m_modal_status.empty() && rpg->skill_points == 0;
	if(show_bio_heading) {
		res::drawText(res::getFont("bos_tallthin"), canvas, retail_sp_font ? pos(317, 270) : pos(315, 269),
					  {retail_sp_font ? Color(ColorId::black) : ink, ColorId::transparent},
					  name);
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(pos(315, 297), pos(590, retail_sp_font ? 299 : 298)),
								 retail_sp_font ? FColor(0, 0, 0, 0.71f) : FColor(0.20f, 0.16f, 0.10f));
		canvas.setMaterial({});
	}
	string wrapped_note = wrapText(font, note_txt, (show_bio_heading ? 227.0f : note.width()) * sx);
	float2 note_pos = show_bio_heading ? pos(315, 309) : float2(note.x(), note.y());
	for(const auto &line : splitLines(wrapped_note)) {
		res::drawText(font, canvas, note_pos, {ink, ColorId::transparent}, line);
		note_pos.y += 11.0f;
		if(note_pos.y > note.ey() - 10.0f)
			break;
	}

	// Clickable retail CANCEL and DONE buttons at bottom-right
	auto drawCharSheetBtn = [&](const FRect &rect, const string &label, const char *art) {
		retail_ui::drawSmallButton(canvas, rect, label, pointInRect(mpos, rect), false, art,
								  "btn/small/up", "btn/small/dn", true);
	};
	if(!preview)
		drawCharSheetBtn(charSheetCancelBtnRect(panel), "CANCEL", "btn/small/4");
	drawCharSheetBtn(charSheetDoneBtnRect(panel), "DONE", "btn/small/2");
	if(sp && !preview && rpg->creator_built)
		drawCharSheetBtn(charSheetSaveBtnRect(panel), toUpper(locale::get("genericGui_save", "SAVE")),
						 "btn/small/0");

	// Recruit preview: the recruit's portrait with its points under it ("245 Pts.",
	// r4_recruit3) in place of the squad column
	if(preview) {
		FRect sbox = charSheetSquadSlotRect(panel, 0);
		FRect img_area(sbox.x() + 3.0f, sbox.y() + 3.0f, sbox.ex() - 3.0f, sbox.ey() - 18.0f);
		if(auto tex = res::getGuiTexture("char/" + rpg->portrait_icon)) {
			float2 isz = float2(tex->size2D());
			float scale = min(img_area.width() / max(1.0f, isz.x), img_area.height() / max(1.0f, isz.y));
			float2 draw_sz = isz * scale, draw_pos = img_area.center() - draw_sz * 0.5f;
			canvas.setMaterial({tex, IColor(FColor(0.40f, 1.0f, 0.25f, 1.0f)), SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(draw_pos, draw_pos + draw_sz));
			canvas.setMaterial({});
		}
		res::drawText(font, canvas, sbox, {phosphor, ColorId::black, HAlign::center, VAlign::bottom},
				  stdFormat("%d %s", sp ? sp->recruitPreviewPoints(m_recruit_view) : mp_preview_points,
							locale::get("name_points", "Pts.")));
		canvas.popViewMatrix();
		return;
	}

	// Far-right squad column (6 slots) with actual character portrait textures
	const GameClient *own = dmc ? dmc->client(dmc->currentClientId()) : nullptr;
	int squad_count = sp ? sp->pcCount() : own ? (int)own->pcs.size() : 0;
	for(int i = 0; i < squad_count && i < 6; i++) {
		const auto *pc = sp ? sp->pcAt(i) : &own->pcs[i];
		if(!pc)
			continue;
		FRect sbox = charSheetSquadSlotRect(panel, i);
		bool active = sp ? (i == sp->activePCIndex()) : pc->entityRef() == m_actor_ref;
		bool hov = pointInRect(mpos, sbox);

		FRect img_area = sbox;
		PVImageView icon = pc->character().icon();
		if(!icon)
			icon = Character::emptyIcon();
		if(icon) {
			Color tint = active || hov ? Color(108, 249, 63) : Color(110, 157, 95);
			// The CRT scanline pattern continues across the gaps between squad rows.
			hud::drawInterlacedPortrait(canvas, icon, img_area, FRect(0, 0, 1, 1),
										FColor(tint), int(img_area.y()) % 2 == 0, 0.4f);
			if(active || hov)
				canvas.addRect(sbox, FColor(phosphor));
			canvas.setMaterial({});
		}
	}
	canvas.popViewMatrix();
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
	res::drawText(font, canvas, float2(panel.x() + 24.0f, panel.y() + 16.0f),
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
		res::drawText(font, canvas, float2(name_box.x() + 10.0f, name_box.y() + 6.0f),
				  {(IColor)(m_cc_editing_name ? FColor(0.55f, 1.0f, 0.60f, 1.0f) :
												FColor(0.95f, 0.98f, 0.90f, 1.0f)),
				   ColorId::black},
				  name_txt);
	}

	string pool_str = stdFormat("SPECIAL Pool Remaining: %d / 40  (Range 1-10 per stat)", remaining);
	res::drawText(font, canvas, float2(panel.x() + 24.0f, panel.y() + 42.0f),
			  {(IColor)(remaining > 0 ? FColor(0.45f, 1.0f, 0.55f, 1.0f) :
										FColor(0.85f, 0.90f, 0.75f, 1.0f)),
			   ColorId::black},
			  pool_str);

	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + 24.0f, panel.y() + 68.0f),
					  float2(panel.ex() - 24.0f, panel.y() + 68.0f),
					  FColor(0.65f, 0.58f, 0.28f, 0.80f));

	// Left column: S.P.E.C.I.A.L.
	res::drawText(font, canvas, float2(panel.x() + 24.0f, panel.y() + 86.0f),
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
		res::drawText(font, canvas, float2(row_bg.x() + 10.0f, y + 5.0f),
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
		res::drawText(font, canvas, float2(minus_btn.x() + 8.0f, minus_btn.y() + 5.0f),
				  {(IColor)(can_dec ? FColor(1.0f, 0.80f, 0.55f, 1.0f) :
									  FColor(0.45f, 0.48f, 0.45f, 0.8f)),
				   ColorId::black},
				  "[-]");

		string val_str = stdFormat("%2d", m_cc_special[i]);
		res::drawText(font, canvas, float2(panel.x() + 266.0f, y + 5.0f),
				  {(IColor)FColor(0.45f, 1.0f, 0.55f, 1.0f), ColorId::black}, val_str);

		canvas.setMaterial({});
		canvas.addFilledRect(plus_btn, p_hov && can_inc ? FColor(0.14f, 0.26f, 0.14f, 0.95f) :
														  FColor(0.08f, 0.11f, 0.09f, 0.90f));
		canvas.addRect(plus_btn, p_hov && can_inc ? FColor(0.45f, 1.0f, 0.55f, 0.98f) :
													FColor(0.42f, 0.50f, 0.44f, 0.85f));
		res::drawText(font, canvas, float2(plus_btn.x() + 7.0f, plus_btn.y() + 5.0f),
				  {(IColor)(can_inc ? FColor(0.55f, 1.0f, 0.60f, 1.0f) :
									  FColor(0.45f, 0.48f, 0.45f, 0.8f)),
				   ColorId::black},
				  "[+]");
	}

	// Right column: 3 Tag Skills + Apply button
	res::drawText(font, canvas, float2(panel.x() + 368.0f, panel.y() + 86.0f),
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
		res::drawText(font, canvas, float2(row.x() + 10.0f, row.y() + 7.0f),
				  {(IColor)FColor(0.94f, 0.97f, 0.90f, 1.0f), ColorId::black}, tag_lbl);

		string cycle_hint = "[Cycle]";
		float2 csz = float2(font.evalExtents(cycle_hint).size());
		res::drawText(font, canvas, float2(row.ex() - csz.x - 10.0f, row.y() + 7.0f),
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
	res::drawText(font, canvas, float2(panel.x() + 368.0f, panel.y() + 240.0f),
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
		res::drawText(small_font, canvas, float2(trect.x() + 7.0f, trect.y() + 7.0f),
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
			res::drawText(small_font, canvas,
						  float2(res::retailCentre(r.x(), r.width(), float(res::textAdvance(small_font, lbl))), r.y() + 3.0f),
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
		res::drawText(small_font, canvas,
					  float2(res::retailCentre(trait_mid_x, 0.0f, float(res::textAdvance(small_font, tpg))), panel.y() + 407.0f),
						{(IColor)FColor(0.75f, 0.88f, 0.76f, 0.95f), ColorId::black}, tpg);
	}

	// Derived preview note
	int preview_ap = 5 + m_cc_special[5] / 2;
	string derived = stdFormat("Derived Preview: Max AP %d  |  Skill Pts/Lv %d", preview_ap,
							   5 + m_cc_special[4] * 2);
	res::drawText(font, canvas, float2(panel.x() + 368.0f, panel.ey() - 118.0f),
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
	res::drawText(font, canvas,
			  float2(res::retailCentre(apply_btn.x(), apply_btn.width(), float(res::textAdvance(font, apply_txt))),
					 res::retailCentre(apply_btn.y(), apply_btn.height(), asz.y)),
			  {(IColor)FColor(1.0f, 0.96f, 0.65f, 1.0f), ColorId::black}, apply_txt);

	if(!m_modal_status.empty()) {
		res::drawText(font, canvas, float2(panel.x() + 24.0f, panel.ey() - 34.0f),
				  {(IColor)FColor(0.95f, 0.90f, 0.45f, 1.0f), ColorId::black}, m_modal_status);
	}
	string footer =
		m_cc_editing_name ?
			"[Type] Leader Name | [Backspace] Delete | [ENTER/ESC] Done Editing" :
			"[N/Click] Name | [1-7/Shift] Stats | [TAB] Tags | [A-H] Traits | [ENTER] Apply";
	float2 footer_sz = float2(font.evalExtents(footer).size());
	res::drawText(font, canvas, float2(panel.ex() - footer_sz.x - 24.0f, panel.ey() - 34.0f),
			  {(IColor)FColor(0.60f, 0.85f, 0.60f, 0.95f), ColorId::black}, footer);
}

void Controller::drawEncounterPromptModal(Canvas2D &canvas) const {
	// Retail (shot retail_lab v_r3_enc1): the world map stays up, with back/Error.zar (402x199)
	// over it holding "Do you wish to encounter:\n<forces>?" centred in orange in the CRT and
	// YES / NO btn/small lamp plates below it.
	drawWorldMapModal(canvas);
	canvas.setScissorRect(none);
	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = worldMapPanelRect(vp_size);
	FRect box = encounterPromptBoxRect(panel);
	if(auto back = res::getGuiTexture("back/Error")) {
		canvas.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(box);
	} else {
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(box, FColor(Color(64, 64, 64)));
	}
	canvas.setMaterial({});

	float s = box.width() / 402.0f;
	// r4_encounter_raiders: the two lines start at box y 63 and 74 (11 px apart), centred on
	// x 200, in (252,156,72)
	FRect crt(box.x() + 20.0f * s, box.y() + 30.0f * s, box.ex() - 20.0f * s, box.y() + 118.0f * s);
	string body = stdFormat("%s\n%s?", locale::get("encounter_confirm", "Do you wish to encounter:"),
							m_encounter_label.c_str());
	// Each line centred, as retail prints it
	vector<string> lines(1);
	for(char c : wrapText(font, body, crt.width() - 8.0f)) {
		if(c == '\n')
			lines.emplace_back();
		else
			lines.back().push_back(c);
	}
	float line_h = font.lineHeight() + 1.0f;
	float y0 = std::floor(crt.center().y - line_h * lines.size() * 0.5f);
	for(int l = 0; l < (int)lines.size(); l++)
		res::drawText(font, canvas, FRect(crt.x(), y0 + l * line_h, crt.ex(), y0 + (l + 1) * line_h),
				  {Color(252, 156, 72), ColorId::black, HAlign::center, VAlign::top}, lines[l]);

	for(int b = 0; b < 2; b++) {
		FRect btn = encounterPromptButtonRect(box, b);
		bool hovered = pointInRect(mpos, btn);
		if(auto bar = res::getGuiTexture("btn/small/0")) {
			canvas.setMaterial({bar, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(btn);
		}
		float led_w = btn.width() * (27.0f / 125.0f);
		if(auto led = res::getGuiTexture(hovered ? "btn/small/dn" : "btn/small/up")) {
			canvas.setMaterial({led, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(
				FRect(btn.x(), btn.y(), btn.x() + led_w, btn.y() + btn.height() * 22.0f / 24.0f));
		}
		canvas.setMaterial({});
		auto &btn_font = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
		// r4_encounter_raiders: the label starts 32 px into the plate, #E6C84B
		res::drawText(btn_font, canvas, FRect(btn.x() + 32.0f * s, btn.y(), btn.ex() - 2.0f, btn.ey()),
				  {Color(230, 200, 75), ColorId::black, HAlign::left, VAlign::center},
				  b == 0 ? locale::get("genericGui_yes", "YES") : locale::get("genericGui_no", "NO"));
	}
}

vector<Pair<Item, int>> Controller::vehicleTrunkStacks() const {
	vector<Pair<Item, int>> out;
	for(const string &id : SinglePlayerMode::campaignState().vehicle_trunk) {
		bool found = false;
		for(auto &st : out)
			if(st.first.id() == id) {
				st.second++;
				found = true;
				break;
			}
		if(found)
			continue;
		ProtoIndex proto;
		for(auto type : {ProtoId::other, ProtoId::weapon, ProtoId::armour, ProtoId::ammo})
			if(!proto.isValid())
				proto = findProto(id, type);
		if(proto.isValid())
			out.emplace_back(Item(proto), 1);
	}
	return out;
}

void Controller::drawLootTransferModal(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp && !m_loot_steal)
		return;
	const Actor *pc_actor = m_pc ? m_world->refEntity<Actor>(m_pc->entityRef()) : nullptr;
	bool vehicle = !m_loot_steal && m_loot_vehicle && sp->vehicleState().active;
	const Container *container =
		vehicle || m_loot_steal ? nullptr : m_world->refEntity<Container>(m_loot_target_ref);
	const Actor *corpse = container || vehicle ? nullptr : m_world->refEntity<Actor>(m_loot_target_ref);
	// Steal window (WSteal 0x4d9a60, the same rloot panel): a living unit's backpack
	if(corpse && (m_loot_steal ? corpse->isDead() || corpse->isDying() : !corpse->isDead()))
		corpse = nullptr;
	if(!pc_actor || (!container && !corpse && !vehicle))
		return;

	auto &font = res::getFont("liberation_16");
	auto &stencil = res::getFont("transformers_20");
	float2 vp_size = float2(canvas.viewport().size());
	float2 mpos = float2(m_last_mouse_pos);
	LootLayout lay = lootLayout(vp_size);

	for(auto [tex_name, rect] : {std::pair{"back/lequip", lay.lequip()}, std::pair{"back/rloot", lay.rloot()}})
		if(auto tex = res::getGuiTexture(tex_name)) {
			canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(rect);
		}
	canvas.setMaterial({});

	struct Cell {
		Item item;
		int count;
	};
	vector<Cell> left_items, right_items;
	const ActorInventory &pc_inv = pc_actor->inventory();
	for(int i = 0; i < pc_inv.size(); i++)
		left_items.push_back({pc_inv[i].item, pc_inv[i].count});
	if(vehicle) {
		for(auto &st : vehicleTrunkStacks())
			right_items.push_back({st.first, st.second});
	} else if(container) {
		const Inventory &cinv = container->inventory();
		for(int i = 0; i < cinv.size(); i++)
			if(!cinv[i].item.isDummy() && cinv[i].count > 0)
				right_items.push_back({cinv[i].item, cinv[i].count});
	} else if(corpse && m_loot_steal) {
		const ActorInventory &cinv = corpse->inventory();
		for(int i = 0; i < cinv.size(); i++)
			if(!cinv[i].item.isDummy() && cinv[i].count > 0)
				right_items.push_back({cinv[i].item, cinv[i].count});
	} else if(corpse) {
		const ActorInventory &cinv = corpse->inventory();
		for(int h = 0; h < ActorInventory::num_hands; h++)
			if(!cinv.handEmpty(h))
				right_items.push_back({cinv.handItem(h), cinv.handCount(h)});
		if(!cinv.armour().isDummy())
			right_items.push_back({cinv.armour(), 1});
		for(int i = 0; i < cinv.size(); i++)
			if(!cinv[i].item.isDummy() && cinv[i].count > 0)
				right_items.push_back({cinv[i].item, cinv[i].count});
	}

	// Pixel-scrolled lists clipped to their box (retail WInventoryListBox 0x6ce200)
	auto drawCells = [&](bool right, const vector<Cell> &items, int scroll) {
		scroll = retail_list::clampScroll(scroll, LootLayout::contentPx((int)items.size()),
										  LootLayout::page_px);
		FRect area = lay.list(right);
		canvas.setScissorRect(IRect((int)area.x(), (int)area.y(), (int)area.ex(), (int)area.ey()));
		for(int i = 0; i < (int)items.size(); i++) {
			FRect cell = lay.cellAt(right, i, scroll);
			if(cell.ey() <= area.y() || cell.y() >= area.ey())
				continue;
			drawRetailItemCell(canvas, items[i].item, items[i].count, cell);
		}
		canvas.setScissorRect(none);
	};
	drawCells(false, left_items, s_loot_left_scroll);
	drawCells(true, right_items, s_loot_right_scroll);

	// Scroll arrows under both item columns
	for(bool right : {false, true})
		for(bool down : {false, true})
			if(auto tex = res::getGuiTexture(down ? "btn/scrolld_up" : "btn/scrollu_up")) {
				canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(lay.scroll(right, down));
			}
	canvas.setMaterial({});

	// "All" over both columns, Total Wt under the soldier's (small green CRT type)
	drawCrtLine(canvas, lay.origin + float2(30.0f, 15.0f), "All");
	drawCrtLine(canvas, lay.origin + float2(636.0f, 15.0f), "All");
	float cur_w = sp ? sp->carryWeight(pc_actor) : pc_actor->inventory().weight();
	float max_w = 150.0f;
	if(const auto *rpg = sp ? sp->soldierRPGForEntity(pc_actor->ref()) : nullptr)
		max_w = sp->maxCarryWeight(*rpg);
	else if(const auto *dmc = dynamic_cast<const DeathMatchClient *>(m_game_mode))
		if(const auto *def = dmc->ownSoldierDef(pc_actor->ref()))
			max_w = float(25 + 25 * def->special[0]);
	drawCrtLine(canvas, lay.origin + float2(24.0f, 424.0f),
				stdFormat("%s %.0f/%.0f", locale::get("equipMenu_weight", "Total Wt:"), cur_w, max_w));

	// Left CRT: the soldier's character panel; right CRT: the container's green picture
	hud::drawRetailCharacterCrt(canvas, lay.origin, pc_actor);
	FRect rcrt = lay.rightCrt();
	if(vehicle) {
		int idx = Sprite::find(vehicleSpriteNameForType(sp->vehicleState().type));
		if(Sprite::isValidIndex(idx)) {
			const Sprite &spr = Sprite::get(idx);
			int seq = spr.isPartial() ? -1 : spr.findSequence("Stand");
			drawGreenSpriteFigure(canvas, rcrt.inset(float2(20.0f, 18.0f)), spr, max(seq, 0), nullptr);
		}
	} else {
		drawGreenEntityFigure(canvas, rcrt.inset(float2(20.0f, 18.0f)),
							  container ? (const Entity *)container : (const Entity *)corpse);
	}

	// Armour slot of lequip (display only, as on the inventory screen)
	FRect arm = lay.armour();
	res::drawText(stencil, canvas, FRect(arm.x(), lay.origin.y + 297.0f, arm.ex(), lay.origin.y + 321.0f),
				 {Color(225, 190, 75), ColorId::black, HAlign::center, VAlign::center},
				 locale::get("equipMenu_armor", "ARMOR"));
	if(!pc_inv.armour().isDummy()) {
		FRect uv;
		if(auto tex = pc_inv.armour().guiImage(false, uv)) {
			float2 sz(tex->size2D().x * uv.width(), tex->size2D().y * uv.height());
			float scale = min(1.0f, min(arm.width() / max(1.0f, sz.x), arm.height() / max(1.0f, sz.y)));
			sz *= scale;
			float2 pos = (float2)(int2)(arm.center() - sz * 0.5f);
			canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(pos, pos + sz), uv);
			canvas.setMaterial({});
		}
	}

	// TAKE ALL (rloot) and DONE (lequip) on the retail btn/med lamp plates; the steal window
	// moves one stack at a time
	if(!m_loot_steal)
		drawRetailMedButton(canvas, lay.takeAll(), locale::get("equipMenu_takeAll", "TAKE ALL"),
							pointInRect(mpos, lay.takeAll()));
	drawRetailMedButton(canvas, lay.done(), locale::get("genericGui_done", "DONE"),
						pointInRect(mpos, lay.done()));

	// The item being dragged follows the cursor
	if(m_loot_drag.active && distance(mpos, m_loot_drag.start) >= 4.0f) {
		const auto &src = m_loot_drag.right ? right_items : left_items;
		if(m_loot_drag.slot >= 0 && m_loot_drag.slot < (int)src.size()) {
			FRect uv;
			if(auto tex = src[m_loot_drag.slot].item.guiImage(false, uv)) {
				float2 sz(tex->size2D().x * uv.width(), tex->size2D().y * uv.height());
				float2 pos = (float2)(int2)(mpos - sz * 0.5f);
				canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
				canvas.addFilledRect(FRect(pos, pos + sz), uv);
				canvas.setMaterial({});
			}
		}
	}
	drawMoveItemsBox(canvas);
}
}
