// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/world_map.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <sstream>

#include <fwk/gfx/image.h>
#include <fwk/io/file_system.h>

namespace game {

namespace {

string toLowerAscii(const string &s) {
	string out = s;
	for(char &c : out)
		c = (char)std::tolower((unsigned char)c);
	return out;
}

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

} // namespace

float retailWorldMapVehicleSpeed(const string &vehicle) {
	string lo = toLower(vehicle);
	if(lo.empty() || lo.find("none") != string::npos || lo.find("foot") != string::npos)
		return 1.0f;
	if(lo.find("apc") != string::npos || lo.find("tank") != string::npos ||
	   lo.find("nuke") != string::npos)
		return 2.0f;
	return 3.0f;
}

float retailWorldMapSpeedFactor(float vehicle_speed, bool pathfinder, float terrain) {
	// 0x6ba8ad..0x6ba8d1: [wm+0x23] * T * 1.75 (0x82daec), * 1.25 (0x809574) with Pathfinder
	return vehicle_speed * terrain * 1.75f * (pathfinder ? 1.25f : 1.0f);
}

float retailWorldMapFramesPerPixel(float vehicle_speed, bool pathfinder) {
	// step = dt * 30 (0x80afc0) * S px per frame, dt = 1 / fps
	float px_per_frame = 30.0f * retailWorldMapSpeedFactor(vehicle_speed, pathfinder) /
						 retail_wm_nominal_fps;
	return 1.0f / px_per_frame;
}

float retailEncounterChancePerFrame(float speed_factor, int max_weight) {
	float b = float(std::clamp(max_weight, 5, 50));
	return (b / 10.0f) * 0.004f * speed_factor;
}

float retailExtraForceChance(int weight_sum) {
	return float(std::clamp(weight_sum, 5, 50)) * 0.004f;
}

bool retailEncounterAsks(int rand15, int best_outdoorsman, bool all_good) {
	int m = all_good ? 50 : 100; // 0x6bc980
	return (rand15 % m) < best_outdoorsman;
}

int retailSpecialRoll(const vector<Pair<int>> &weights, int rand15, float speed_factor,
					  bool explorer) {
	int sum = 0;
	for(auto &[idx, w] : weights)
		sum += w;
	int cap = std::min(sum, 100) & 0xffff;
	int r = cap ? rand15 % cap : 0;
	// F = 0.004 (0x82dae8) * S * 100 (0x7ff410); Explorer ([wm+0x22]): 1.5 (0x7ff268)
	float f = explorer ? 1.5f : 0.004f * speed_factor * 100.0f;
	float acc = 0.0f;
	for(auto &[idx, w] : weights) {
		acc += float(w) / 10.0f * f;
		if(acc > float(r))
			return idx;
	}
	return -1;
}

int retailLandscapePick(const vector<Pair<int>> &weights, int count, int rand15) {
	if(count <= 0)
		return -1;
	int sum = 0;
	for(auto &[idx, w] : weights)
		sum += w;
	int r = (sum & 0xffff) ? rand15 % (sum & 0xffff) : 0;
	if(r == 0)
		return 0;
	int acc = 0;
	for(auto &[idx, w] : weights)
		if((acc += w) >= r)
			return idx;
	return 0;
}

const RetailWorldData &RetailWorldData::instance() {
	static RetailWorldData data = [] {
		RetailWorldData out;
		if(auto text = loadFileString("data/campaign/world_cells.txt"))
			out.loadCells(*text);
		if(auto img = Image::load("data/campaign/world_terrain.png")) {
			int2 size = img->size();
			vector<u8> values(size.x * size.y);
			auto pix = img->pixels<IColor>();
			for(int y = 0; y < size.y; y++)
				for(int x = 0; x < size.x; x++)
					values[y * size.x + x] = pix(x, y).r;
			out.setTerrain(size, std::move(values));
		}
		return out;
	}();
	return data;
}

bool RetailWorldData::loadCells(const string &text) {
	std::istringstream in(text);
	string line;
	m_cols = m_rows = 0;
	m_cells.clear();
	while(std::getline(in, line)) {
		if(line.empty() || line[0] == '#')
			continue;
		std::istringstream ls(line);
		if(line.rfind("grid", 0) == 0) {
			string tag;
			ls >> tag >> m_cols >> m_rows >> m_cell_px;
			if(m_cols <= 0 || m_rows <= 0 || m_cell_px <= 0 || m_cols * m_rows > 1 << 16) {
				m_cols = m_rows = 0;
				return false;
			}
			m_cells.assign(m_cols * m_rows, {});
			continue;
		}
		int x = -1, y = -1;
		ls >> x >> y;
		if(x < 0 || y < 0 || x >= m_cols || y >= m_rows)
			continue;
		auto &cell = m_cells[x * m_rows + y];
		vector<Pair<int>> *dst = nullptr;
		string tok;
		while(ls >> tok) {
			if(tok == "F")
				dst = &cell.forces;
			else if(tok == "S")
				dst = &cell.specials;
			else if(tok == "L")
				dst = &cell.landscapes;
			else if(dst) {
				auto colon = tok.find(':');
				if(colon != string::npos)
					dst->emplace_back(atoi(tok.c_str()), atoi(tok.c_str() + colon + 1));
			}
		}
	}
	return m_cols > 0;
}

const RetailWorldCell *RetailWorldData::cell(float2 p) const {
	if(m_cols <= 0)
		return nullptr;
	int cx = int(p.x / float(m_cell_px)), cy = int(p.y / float(m_cell_px)); // _ftol
	if(p.x < 0.0f || p.y < 0.0f || cx >= m_cols || cy >= m_rows)
		return nullptr;
	return &m_cells[cx * m_rows + cy];
}

float RetailWorldData::terrain(float2 p) const {
	int x = int(p.x * 0.5f), y = int(p.y * 0.5f);
	if(m_terrain.empty() || p.x < 0.0f || p.y < 0.0f || x >= m_terrain_size.x ||
	   y >= m_terrain_size.y)
		return 1.0f;
	return float(m_terrain[y * m_terrain_size.x + x]) * (1.0f / 255.0f); // 0x7fd78c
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

} // namespace game
