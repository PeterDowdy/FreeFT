// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/world_map.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <sstream>

namespace game {

namespace {

string toLowerAscii(const string &s) {
	string out = s;
	for(char &c : out)
		c = (char)std::tolower((unsigned char)c);
	return out;
}

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

float distPointToSegment(float2 p, float2 a, float2 b) {
	float2 ab = b - a;
	float len_sq = ab.x * ab.x + ab.y * ab.y;
	if(len_sq <= 1e-6f) {
		float2 d = p - a;
		return std::sqrt(d.x * d.x + d.y * d.y);
	}
	float t = clamp01(((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / len_sq);
	float2 proj(a.x + ab.x * t, a.y + ab.y * t);
	float2 d = p - proj;
	return std::sqrt(d.x * d.x + d.y * d.y);
}

struct Polyline {
	vector<float2> pts;
	float half_width;
};

float minDistToPolyline(float2 p, const Polyline &line) {
	float best = 1e9f;
	for(size_t i = 1; i < line.pts.size(); i++) {
		float d = distPointToSegment(p, line.pts[i - 1], line.pts[i]);
		if(d < best)
			best = d;
	}
	return best;
}

} // namespace

const char *terrainName(WorldTerrain terrain) {
	switch(terrain) {
	case WorldTerrain::road:
		return "Highway";
	case WorldTerrain::wasteland:
		return "Wasteland";
	case WorldTerrain::desert:
		return "Arid Plains";
	case WorldTerrain::mountain:
		return "Rocky Mountains";
	case WorldTerrain::city:
		return "Urban Ruins";
	case WorldTerrain::river:
		return "River Basin";
	}
	return "Wasteland";
}

WorldTerrain sampleTerrain(float2 norm_pos) {
	float2 p(clamp01(norm_pos.x), clamp01(norm_pos.y));

	// Major pre-war urban ruin zones: Chicago, Peoria, St. Louis, Kansas City, Denver/Cheyenne
	static const struct {
		float2 center;
		float radius;
	} kCities[] = {
		{float2(0.89f, 0.24f), 0.045f}, // Chicago ruins
		{float2(0.80f, 0.40f), 0.025f}, // Peoria
		{float2(0.73f, 0.59f), 0.038f}, // St. Louis
		{float2(0.55f, 0.54f), 0.036f}, // Kansas City
		{float2(0.16f, 0.47f), 0.030f}, // Colorado Springs / Cheyenne corridor
	};
	for(const auto &c : kCities) {
		float2 d = p - c.center;
		if(d.x * d.x + d.y * d.y <= c.radius * c.radius)
			return WorldTerrain::city;
	}

	// Major Midwestern rivers: Mississippi River (IL/MO border) & Missouri River (MO/KS)
	static const Polyline kRivers[] = {
		{{{0.77f, 0.08f}, {0.75f, 0.25f}, {0.72f, 0.44f}, {0.74f, 0.62f}, {0.77f, 0.85f}}, 0.015f},
		{{{0.52f, 0.30f}, {0.55f, 0.52f}, {0.64f, 0.57f}, {0.73f, 0.58f}}, 0.013f},
	};
	for(const auto &r : kRivers) {
		if(minDistToPolyline(p, r) <= r.half_width)
			return WorldTerrain::river;
	}

	// Pre-war interstate corridors: I-80/I-55/I-70 connecting Chicago -> Peoria -> St. Louis -> KC -> Denver
	static const Polyline kRoads[] = {
		{{{0.89f, 0.24f}, {0.83f, 0.33f}, {0.80f, 0.40f}, {0.73f, 0.59f}}, 0.014f},
		{{{0.73f, 0.59f}, {0.64f, 0.58f}, {0.55f, 0.54f}, {0.42f, 0.53f}, {0.29f, 0.52f}, {0.16f, 0.49f}},
		 0.014f},
		{{{0.89f, 0.24f}, {0.82f, 0.21f}, {0.78f, 0.27f}}, 0.012f},
	};
	for(const auto &rd : kRoads) {
		if(minDistToPolyline(p, rd) <= rd.half_width)
			return WorldTerrain::road;
	}

	// Colorado Front Range & Rocky Mountains on the western edge
	float ridge = 0.21f + 0.03f * std::sin(p.y * 9.0f);
	if(p.x < ridge)
		return WorldTerrain::mountain;

	// High Plains / Dust Bowl arid desert across western Kansas & eastern Colorado
	if(p.x < 0.46f)
		return WorldTerrain::desert;

	// Eastern prairies & irradiated farmland (Illinois / Missouri)
	return WorldTerrain::wasteland;
}

float terrainSpeedMult(WorldTerrain terrain) {
	switch(terrain) {
	case WorldTerrain::road:
		return 1.35f;
	case WorldTerrain::wasteland:
		return 1.00f;
	case WorldTerrain::desert:
		return 0.85f;
	case WorldTerrain::city:
		return 0.72f;
	case WorldTerrain::river:
		return 0.65f;
	case WorldTerrain::mountain:
		return 0.55f;
	}
	return 1.0f;
}

float terrainEncounterRate(WorldTerrain terrain) {
	switch(terrain) {
	case WorldTerrain::road:
		return 0.70f;
	case WorldTerrain::wasteland:
		return 1.00f;
	case WorldTerrain::desert:
		return 1.15f;
	case WorldTerrain::river:
		return 1.20f;
	case WorldTerrain::mountain:
		return 1.35f;
	case WorldTerrain::city:
		return 1.55f;
	}
	return 1.0f;
}

bool rollOutdoorsmanAvoid(int outdoorsman_skill, int luck) {
	int skill_clamped = std::max(0, std::min(300, outdoorsman_skill));
	int luck_clamped = std::max(1, std::min(10, luck));
	// Retail-inspired formula: Outdoorsman drives primary evade chance, Luck gives a slight edge, capped at 95%
	int avoid_chance = std::min(95, (skill_clamped / 2) + luck_clamped * 2);
	int roll = std::rand() % 100;
	return roll < avoid_chance;
}

WorldFogOfWar::WorldFogOfWar() { reset(); }

void WorldFogOfWar::reset() {
	for(int r = 0; r < kRows; r++)
		for(int c = 0; c < kCols; c++)
			cells[r][c] = 0.0f;
}

void WorldFogOfWar::revealAround(float2 norm_pos, float radius, bool has_scout) {
	float eff_radius = std::max(0.02f, radius * (has_scout ? 1.45f : 1.0f));
	float inner_radius = eff_radius * 0.55f;
	float2 center(clamp01(norm_pos.x), clamp01(norm_pos.y));

	for(int r = 0; r < kRows; r++) {
		float cy = (r + 0.5f) / (float)kRows;
		for(int c = 0; c < kCols; c++) {
			float cx = (c + 0.5f) / (float)kCols;
			float dx = cx - center.x;
			float dy = cy - center.y;
			float dist = std::sqrt(dx * dx + dy * dy);
			if(dist >= eff_radius)
				continue;
			float vis = 1.0f;
			if(dist > inner_radius) {
				float t = (dist - inner_radius) / std::max(1e-4f, eff_radius - inner_radius);
				vis = 1.0f - t * t * (3.0f - 2.0f * t); // smoothstep falloff
			}
			if(vis > cells[r][c])
				cells[r][c] = vis;
		}
	}
}

float WorldFogOfWar::sampleVisibility(float2 norm_pos) const {
	float gx = clamp01(norm_pos.x) * (float)(kCols - 1);
	float gy = clamp01(norm_pos.y) * (float)(kRows - 1);
	int c0 = std::max(0, std::min(kCols - 1, (int)std::floor(gx)));
	int r0 = std::max(0, std::min(kRows - 1, (int)std::floor(gy)));
	int c1 = std::min(kCols - 1, c0 + 1);
	int r1 = std::min(kRows - 1, r0 + 1);
	float tx = gx - (float)c0;
	float ty = gy - (float)r0;

	float v00 = cells[r0][c0];
	float v10 = cells[r0][c1];
	float v01 = cells[r1][c0];
	float v11 = cells[r1][c1];
	float top = v00 + (v10 - v00) * tx;
	float bot = v01 + (v11 - v01) * tx;
	return clamp01(top + (bot - top) * ty);
}

float WorldFogOfWar::exploredFraction() const {
	float sum = 0.0f;
	for(int r = 0; r < kRows; r++)
		for(int c = 0; c < kCols; c++)
			sum += cells[r][c];
	return sum / (float)(kRows * kCols);
}

string WorldFogOfWar::serialize() const {
	// Compact hex encoding: 2 hex digits per cell (0..255)
	static const char kHex[] = "0123456789ABCDEF";
	string out;
	out.reserve((size_t)kRows * kCols * 2);
	for(int r = 0; r < kRows; r++) {
		for(int c = 0; c < kCols; c++) {
			int q = std::max(0, std::min(255, (int)std::lround(cells[r][c] * 255.0f)));
			out.push_back(kHex[(q >> 4) & 0xF]);
			out.push_back(kHex[q & 0xF]);
		}
	}
	return out;
}

bool WorldFogOfWar::deserialize(const string &data) {
	if(data.size() != (size_t)kRows * kCols * 2)
		return false;
	auto hexVal = [](char ch) -> int {
		if(ch >= '0' && ch <= '9')
			return ch - '0';
		if(ch >= 'A' && ch <= 'F')
			return 10 + (ch - 'A');
		if(ch >= 'a' && ch <= 'f')
			return 10 + (ch - 'a');
		return -1;
	};
	size_t idx = 0;
	for(int r = 0; r < kRows; r++) {
		for(int c = 0; c < kCols; c++) {
			int hi = hexVal(data[idx++]);
			int lo = hexVal(data[idx++]);
			if(hi < 0 || lo < 0)
				return false;
			cells[r][c] = (float)((hi << 4) | lo) / 255.0f;
		}
	}
	return true;
}

const vector<WorldLocation> &midwestWorldLocations() {
	static const vector<WorldLocation> s_locations = {
		// ---- 5 Midwestern Brotherhood Bunkers (Illinois -> Missouri -> Kansas -> Colorado) ----
		{"bunker_alpha", "Bunker Alpha", "bunker01.xml", float2(0.88f, 0.25f), 1, true, ""},
		{"bunker_beta", "Bunker Beta", "bunker02.xml", float2(0.79f, 0.37f), 2, true, "mission03.xml"},
		{"bunker_gamma", "Bunker Gamma", "bunker03.xml", float2(0.71f, 0.56f), 3, true, "mission07.xml"},
		{"bunker_delta", "Bunker Delta", "bunker04.xml", float2(0.51f, 0.51f), 4, true, "mission11.xml"},
		{"bunker_epsilon", "Bunker Epsilon", "bunker05.xml", float2(0.24f, 0.45f), 5, true, "mission17.xml"},

		// ---- Act 1: Northern Illinois (Raiders) ----
		{"brahmin_wood", "Brahmin Wood", "mission01.xml", float2(0.91f, 0.29f), 1, false, ""},
		{"freeport", "Freeport", "mission02.xml", float2(0.83f, 0.20f), 1, false, "mission01.xml"},
		{"rock_falls", "Rock Falls", "mission03.xml", float2(0.80f, 0.27f), 1, false, "mission02.xml"},

		// ---- Act 2: Central & Western Illinois (Beastlords & Super Mutants) ----
		{"macomb", "Macomb", "mission04.xml", float2(0.76f, 0.42f), 2, false, "mission03.xml"},
		{"peoria", "Peoria", "mission05.xml", float2(0.81f, 0.40f), 2, false, "mission04.xml"},
		{"quincy", "Quincy", "mission06.xml", float2(0.73f, 0.48f), 2, false, "mission05.xml"},
		{"mardin", "Mardin", "mission07.xml", float2(0.75f, 0.53f), 2, false, "mission06.xml"},

		// ---- Act 3: Missouri (Super Mutant Army) ----
		{"st_louis", "St. Louis", "mission08.xml", float2(0.73f, 0.60f), 3, false, "mission07.xml"},
		{"jefferson", "Jefferson", "mission09.xml", float2(0.65f, 0.62f), 3, false, "mission08.xml"},
		{"kansas_city", "Kansas City", "mission10.xml", float2(0.55f, 0.55f), 3, false, "mission09.xml"},
		{"osceola", "Osceola", "mission11.xml", float2(0.59f, 0.68f), 3, false, "mission10.xml"},

		// ---- Act 4: Kansas (Reaver Movement & Early Robots) ----
		{"junction_city", "Junction City", "mission12.xml", float2(0.46f, 0.53f), 4, false, "mission11.xml"},
		{"great_bend", "Great Bend", "mission15.xml", float2(0.39f, 0.60f), 4, false, "mission12.xml"},
		{"coldwater", "Coldwater", "mission16.xml", float2(0.37f, 0.72f), 4, false, "mission15.xml"},
		{"newton", "Newton", "mission17.xml", float2(0.43f, 0.64f), 4, false, "mission16.xml"},

		// ---- Act 5: Western Kansas & Colorado (Calculator's Robot Legions & Vault 0) ----
		{"canyon_city", "Canyon City", "mission19.xml", float2(0.18f, 0.57f), 5, false, "mission17.xml"},
		{"buena_vista", "Buena Vista", "mission21.xml", float2(0.13f, 0.53f), 5, false, "mission19.xml"},
		{"scott_city", "Scott City", "mission22.xml", float2(0.29f, 0.58f), 5, false, "mission21.xml"},
		{"cheyenne_mountain", "Cheyenne Mountain", "mission23.xml", float2(0.16f, 0.49f), 5, false, "mission22.xml"},
		{"vault0_entrance", "Vault 0 Entrance", "mission24.xml", float2(0.14f, 0.47f), 5, false, "mission23.xml"},
		{"vault0_sublevels", "Vault 0 Sub-Levels", "mission25.xml", float2(0.12f, 0.45f), 5, false, "mission24.xml"},
		{"vault0_core", "Vault 0 Core", "mission26.xml", float2(0.10f, 0.44f), 5, false, "mission25.xml"},
	};
	return s_locations;
}

const WorldLocation *findWorldLocationById(const string &id) {
	string target = toLowerAscii(id);
	for(const auto &loc : midwestWorldLocations()) {
		if(toLowerAscii(loc.id) == target)
			return &loc;
	}
	return nullptr;
}

const WorldLocation *findWorldLocationByMap(const string &map_file) {
	string target = toLowerAscii(map_file);
	for(const auto &loc : midwestWorldLocations()) {
		if(toLowerAscii(loc.map_file) == target)
			return &loc;
	}
	return nullptr;
}

const vector<SpecialEncounterDef> &specialEncounters() {
	static const vector<SpecialEncounterDef> s_encounters = {
		{"brahmin_poker", "Brahmin Poker",
		 "A smoky tent in the wastes hosts a high-stakes poker table dealt by a remarkably sharp "
		 "two-headed Brahmin. Your squad leader reads the tell and sweeps the pot.",
		 "MissionZ01.xml", 6, 450, 250, "stimpak"},
		{"mirage_merchant", "Mirage Merchant",
		 "Out of the heat shimmer walks a lone peddler pushing a gleaming chrome cart. Before "
		 "vanishing into the dust, he trades rare pre-war medical stock.",
		 "MissionZ02.xml", 5, 250, 300, "super_stimpak"},
		{"pitch_black", "Pitch Black",
		 "Crashed escape pods scar a sun-bleached canyon. Your squad salvages military ordnance "
		 "from the derelict hull before the nocturnal predators wake.",
		 "MissionZ03.xml", 6, 350, 350, "frag_grenade"},
		{"guardian_of_forever", "Guardian of Forever",
		 "An ancient stone ring hums with chronal static. Stepping near the threshold grants a "
		 "flash of tactical clarity and uncovers a pristine pre-war medkit.",
		 "MissionZ04.xml", 7, 400, 500, "rad_away"},
		{"b1000", "B-1000",
		 "A liquid-metal infiltrator rises from a crater, locks onto your squad, and immediately "
		 "short-circuits on irradiated coolant—leaving rare EMP munitions behind.",
		 "MissionZ05.xml", 7, 450, 450, "pulse_grenade"},
		{"four_horsemen", "Four Horsemen of the Post-Apocalypse",
		 "Four gaunt riders around a barrel fire debate the end of the world. Impressed by your "
		 "Brotherhood banner, they share combat chems and wasteland wisdom.",
		 "MissionZ06.xml", 7, 500, 600, "buffout"},
		{"canadian_invasion", "Canadian Invasion",
		 "A lost platoon of polite northern militia in vintage wool coats apologizes profusely "
		 "for crossing the border and gifts your squad surplus rations.",
		 "MissionZ07.xml", 5, 300, 250, "first_aid_kit"},
		{"nuka_cola_phil", "Phil's Nuka-Cola Oasis",
		 "An eccentric prospector guards a functioning pre-war vending truck buried in the sand, "
		 "handing out ice-cold Nuka-Cola and caps to Brotherhood travelers.",
		 "MissionZ08.xml", 5, 320, 220, "nuka_cola"},
		{"deathclaw_matriarch", "Komodo Shrine",
		 "Deep in a rocky hollow, an albino lizard cult has left offerings of ammunition and "
		 "chems beside a colossal skull.",
		 "MissionZ09.xml", 6, 380, 400, "psycho"},
		{"hermit_scribe", "The Hermit Scribe",
		 "An exiled Brotherhood scribe living in a rusted silo shares a pre-war technical manual "
		 "in exchange for news from the Chicago bunkers.",
		 "MissionZ10.xml", 6, 200, 450, "big_book_of_science"},
		{"gas_station_interceptor", "Road Warrior's Cache",
		 "Beside a ruined service station sits the rusted frame of a black V8 pursuit special. "
		 "Inside the trunk lies a stash of shotgun shells and tools.",
		 "MissionZ11.xml", 6, 420, 350, "repair_kit"},
		{"farmers_market", "Wasteland Farmers' Market",
		 "A surprisingly civilized roadside bazaar offers fresh mutfruit, herbal remedies, and "
		 "quiet refuge from the surrounding raiders.",
		 "missionZ12.xml", 5, 280, 200, "healing_powder"},
		{"pip_boy_shrine", "Shrine of the Vault Dweller",
		 "Weathered tribals tend a bronze statue of a smiling Vault-Tec mascot. Honoring the "
		 "shrine earns a blessing of scouting maps and supplies.",
		 "MissionZ14.xml", 6, 300, 400, "scout_handbook"},
		{"talking_brahmin", "The Philosopher Brahmin",
		 "A serene brahmin recites pre-war poetry to a circle of stunned wastelanders. Listening "
		 "patiently rewards your squad with Mentats and insight.",
		 "MissionZ15.xml", 7, 250, 500, "mentats"},
		{"l33tists", "The L33tists",
		 "A bickering squad of heavily armed mercenaries argues over 'camping' tactics until "
		 "they flee, dropping tactical flashbangs and scrip.",
		 "missionZ16.xml", 6, 480, 380, "flash_grenade"},
		{"crashed_shuttle", "Crashed Orbital Pod",
		 "A scorched aerospace capsule lies half-buried in the prairie. Its intact survival locker "
		 "contains a stealth field generator and fusion cells.",
		 "missionZ17.xml", 8, 600, 550, "stealth_boy"},
		{"titanic_iceberg", "Prairie Iceberg",
		 "Inexplicably, a fractured pre-war cryo-tanker rests in the dust beside a crate of "
		 "preserved medical trauma kits.",
		 "MissionZ18.xml", 7, 400, 420, "trauma_kit"},
		{"ghost_town_ambush", "Phantom Saloon",
		 "A deserted frontier main street echoes with phantom gunfire—yet the saloon safe stands "
		 "wide open, brimming with Brotherhood scrip and combat manuals.",
		 "MissionZ19.xml", 6, 550, 400, "guns_and_bullets"},
		{"irradiated_monolith", "The Glowing Monolith",
		 "A humming obsidian slab stands untouched by erosion. Your Geiger counter sings, but "
		 "studying its etched schematics boosts your technical know-how.",
		 "missionZ20.xml", 8, 500, 650, "deans_electronics"},
		{"brotherhood_drop_pod", "Lost Airship Wreckage",
		 "Shattered ribbing from the original Midwest expedition's crashed zeppelins holds an "
		 "unopened quartermaster locker sealed since the founding of Bunker Alpha.",
		 "MissionZ21.xml", 7, 650, 600, "plasma_grenade"},
	};
	return s_encounters;
}

vector<string> discoverSpecialEncounterMaps(const string &maps_dir) {
	namespace fs = std::filesystem;
	vector<string> found;
	std::error_code ec;
	fs::path dir(maps_dir);
	if(!fs::exists(dir, ec) || !fs::is_directory(dir, ec))
		return found;

	for(const auto &entry : fs::directory_iterator(dir, ec)) {
		if(!entry.is_regular_file(ec))
			continue;
		fs::path p = entry.path();
		if(toLowerAscii(p.extension().string()) != ".xml")
			continue;
		string fname = p.filename().string();
		string low = toLowerAscii(fname);
		if(low.starts_with("missionz") || low.find("special") != string::npos)
			found.push_back(fname);
	}
	std::sort(found.begin(), found.end());
	return found;
}

const SpecialEncounterDef *rollSpecialEncounter(int leader_luck, const vector<string> &seen_ids,
												const string &maps_dir) {
	if(leader_luck < 5)
		return nullptr;

	// Build set of discovered playable special maps (if directory exists)
	vector<string> discovered = discoverSpecialEncounterMaps(maps_dir);
	auto hasDiscoveredMap = [&](const string &map_file) {
		if(discovered.empty())
			return true; // fallback to narrative encounter if maps dir isn't present
		string target = toLowerAscii(map_file);
		for(const auto &d : discovered) {
			if(toLowerAscii(d) == target)
				return true;
		}
		return false;
	};

	const auto &all = specialEncounters();
	vector<const SpecialEncounterDef *> candidates;
	vector<const SpecialEncounterDef *> fallback_candidates;
	for(const auto &enc : all) {
		if(leader_luck < enc.min_luck)
			continue;
		bool already_seen = false;
		for(const auto &s : seen_ids) {
			if(s == enc.id || s == enc.title) {
				already_seen = true;
				break;
			}
		}
		if(already_seen)
			continue;
		if(hasDiscoveredMap(enc.map_file))
			candidates.push_back(&enc);
		else
			fallback_candidates.push_back(&enc);
	}

	const auto &pool = !candidates.empty() ? candidates : fallback_candidates;
	if(pool.empty())
		return nullptr;
	size_t pick = (size_t)std::rand() % pool.size();
	return pool[pick];
}

} // namespace game
