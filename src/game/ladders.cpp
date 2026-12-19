// This file is part of FreeFT. See license.txt for details.

#include "game/ladders.h"

#include "game/tile.h"
#include "game/tile_map.h"
#include "navi_map.h"
#include <algorithm>

namespace game {

bool isClimbSegment(const int3 &a, const int3 &b) { return a.xz() == b.xz() && a.y != b.y; }

bool LadderMap::isLadderTileName(Str name) {
	// Retail "Climbable" instances: Generic_Object_Metal_Ladder Small * and
	// City_Object_Metal_Ladder_O1_*; never the folded-up fire escape or the pump ladder
	string lower = toLower(string(name));
	return lower.find("_metal_ladder") != string::npos &&
		   lower.find("ladderfolded") == string::npos;
}

void LadderMap::build(const TileMap &tile_map) {
	m_columns.clear();
	m_tile_columns.clear();
	m_links.clear();

	struct Seg {
		IBox box;
		int tile;
	};
	vector<Seg> segs;
	for(int n = 0; n < tile_map.size(); n++) {
		const auto &obj = tile_map[n];
		if(!obj.ptr || !isLadderTileName(obj.ptr->resourceName()))
			continue;
		segs.push_back({encloseIntegral(obj.bbox), n});
	}
	std::sort(segs.begin(), segs.end(), [](const Seg &a, const Seg &b) {
		auto ka = std::make_tuple(a.box.x(), a.box.z(), a.box.ex(), a.box.ez(), a.box.y());
		auto kb = std::make_tuple(b.box.x(), b.box.z(), b.box.ex(), b.box.ez(), b.box.y());
		return ka < kb;
	});

	for(int n = 0; n < (int)segs.size(); n++) {
		const IBox &box = segs[n].box;
		bool extend = false;
		if(!m_columns.empty()) {
			IBox &last = m_columns.back().box;
			extend = last.x() == box.x() && last.z() == box.z() && last.ex() == box.ex() &&
					 last.ez() == box.ez() && box.y() <= last.ey() + 1;
			if(extend)
				last = IBox(last.min(), vmax(last.max(), box.max()));
		}
		if(!extend) {
			int thin_axis = box.width() <= box.depth() ? 0 : 2;
			m_columns.push_back({box, thin_axis});
		}
		m_tile_columns.emplace_back(segs[n].tile, (int)m_columns.size() - 1);
	}
	// Single segments are decoration (no retail ladder is shorter than 3)
	vector<int> remap(m_columns.size(), -1);
	vector<Column> kept;
	for(int n = 0; n < (int)m_columns.size(); n++)
		if(m_columns[n].box.height() >= 3) {
			remap[n] = (int)kept.size();
			kept.push_back(m_columns[n]);
		}
	m_columns = std::move(kept);
	vector<pair<int, int>> tiles;
	for(auto [tile, col] : m_tile_columns)
		if(remap[col] != -1)
			tiles.emplace_back(tile, remap[col]);
	std::sort(tiles.begin(), tiles.end());
	m_tile_columns = std::move(tiles);
}

int LadderMap::columnOfTile(int tile_index) const {
	auto it = std::lower_bound(m_tile_columns.begin(), m_tile_columns.end(),
							   pair<int, int>(tile_index, -1));
	return it != m_tile_columns.end() && it->first == tile_index ? it->second : -1;
}

// Best stand position for an agent next to the column at the given floor height
static bool findStand(const NaviMap &navi, const IBox &col, int floor_y, int probe_y,
					  int max_dy, int3 &out, int &out_quad) {
	int agent = navi.agentSize();
	int best = 1 << 30;
	for(int z = col.z() - agent - 3; z <= col.ez() + 3; z++)
		for(int x = col.x() - agent - 3; x <= col.ex() + 3; x++) {
			IRect arect(int2(x, z), int2(x + agent, z + agent));
			// The agent must not stand inside the ladder itself
			if(arect.x() < col.ex() && arect.ex() > col.x() && arect.y() < col.ez() &&
			   arect.ey() > col.z())
				continue;
			int q = navi.findQuad(int3(x, probe_y, z));
			if(q == -1 || navi[q].is_disabled)
				continue;
			int h = navi[q].max_height;
			if(std::abs(h - floor_y) > max_dy)
				continue;
			// distance between the agent rect and the column rect
			int dx = max(0, max(col.x() - arect.ex(), arect.x() - col.ex()));
			int dz = max(0, max(col.z() - arect.ey(), arect.y() - col.ez()));
			int dist = dx + dz;
			if(dist > 3)
				continue;
			int score = dist * 64 + std::abs(h - floor_y);
			if(score < best) {
				best = score;
				out = int3(x, h, z);
				out_quad = q;
			}
		}
	return best != (1 << 30);
}

const vector<LadderMap::Link> &LadderMap::links(const NaviMap &navi) const {
	if(auto it = m_links.find(navi.agentSize()); it != m_links.end())
		return it->second;

	vector<Link> out;
	for(int c = 0; c < (int)m_columns.size(); c++) {
		const IBox &box = m_columns[c].box;
		int3 bottom, top;
		int bq = -1, tq = -1;
		if(!findStand(navi, box, box.y(), box.y() + 1, 2, bottom, bq))
			continue;
		if(!findStand(navi, box, box.ey(), box.ey() + 2, 3, top, tq))
			continue;
		if(top.y <= bottom.y + 3)
			continue;
		out.push_back({c, bottom, top});
	}
	return m_links[navi.agentSize()] = std::move(out);
}

const LadderMap::Link *LadderMap::link(const NaviMap &navi, int column) const {
	for(auto &l : links(navi))
		if(l.column == column)
			return &l;
	return nullptr;
}

// Adds horizontal nodes from 'from' to 'to' at from.y; each step differs in a single component
static void appendWalk(vector<int3> &out, int3 from, const int3 &to) {
	int2 d = to.xz() - from.xz();
	int diag = min(std::abs(d.x), std::abs(d.y));
	if(diag) {
		from.x += d.x > 0 ? diag : -diag;
		from.z += d.y > 0 ? diag : -diag;
		out.push_back(from);
	}
	if(from.x != to.x || from.z != to.z) {
		from.x = to.x;
		from.z = to.z;
		out.push_back(from);
	}
}

// Climbs at the foot's xz between the foot and the top stand position
static void appendClimb(vector<int3> &out, const int3 &from, const int3 &to, bool up,
						const int3 &bottom) {
	if(up) {
		// at the foot: up the ladder, then step onto the top
		if(out.empty() || out.back() != from)
			out.push_back(from);
		appendWalk(out, from, bottom);
		out.push_back(int3(bottom.x, to.y, bottom.z));
		appendWalk(out, out.back(), to);
	} else {
		if(out.empty() || out.back() != from)
			out.push_back(from);
		int3 above_foot(bottom.x, from.y, bottom.z);
		appendWalk(out, from, above_foot);
		out.push_back(int3(bottom.x, to.y, bottom.z));
		appendWalk(out, out.back(), to);
	}
}

static void appendPath(vector<int3> &out, const vector<int3> &part) {
	for(auto &p : part)
		if(out.empty() || out.back() != p)
			out.push_back(p);
}

bool LadderMap::findPath(const NaviMap &navi, vector<int3> &out, const int3 &start,
						 const int3 &end, int filter_collider) const {
	const auto &all = links(navi);
	if(all.empty())
		return false;
	int sq = navi.findQuad(start, filter_collider, true);
	int eq = navi.findQuad(end, filter_collider, true);
	if(sq == -1 || eq == -1)
		return false;

	struct Hop {
		int3 enter, exit; // stand positions
		bool up;
		const Link *link;
	};
	vector<Hop> hops;
	for(auto &l : all) {
		hops.push_back({l.bottom, l.top, true, &l});
		hops.push_back({l.top, l.bottom, false, &l});
	}
	auto quad = [&](const int3 &p) { return navi.findQuad(p, filter_collider, true); };
	auto reach = [&](int a, int b) { return a != -1 && b != -1 && (a == b || navi.isReachable(a, b)); };

	// Up to two ladders: start -> hop1 -> [hop2 ->] end, shortest by straight-line estimate
	float best = inf;
	vector<const Hop *> best_chain;
	for(auto &h1 : hops) {
		if(!reach(sq, quad(h1.enter)))
			continue;
		float d1 = distance(float3(start), float3(h1.enter)) +
				   distance(float3(h1.enter), float3(h1.exit));
		if(reach(quad(h1.exit), eq)) {
			float d = d1 + distance(float3(h1.exit), float3(end));
			if(d < best) {
				best = d;
				best_chain = {&h1};
			}
			continue;
		}
		for(auto &h2 : hops) {
			if(h2.link == h1.link || !reach(quad(h1.exit), quad(h2.enter)) ||
			   !reach(quad(h2.exit), eq))
				continue;
			float d = d1 + distance(float3(h1.exit), float3(h2.enter)) +
					  distance(float3(h2.enter), float3(h2.exit)) +
					  distance(float3(h2.exit), float3(end));
			if(d < best) {
				best = d;
				best_chain = {&h1, &h2};
			}
		}
	}
	if(best_chain.empty())
		return false;

	vector<int3> result;
	int3 cur = start;
	for(const Hop *hop : best_chain) {
		vector<int3> part;
		// Already next to the ladder (e.g. just climbed it): step straight onto it
		bool at_ladder = std::abs(cur.y - hop->enter.y) <= 1 &&
						 distance(float2(cur.xz()), float2(hop->enter.xz())) <= 4.0f;
		if(cur != hop->enter && !at_ladder) {
			if(!navi.findPath(part, cur, hop->enter, filter_collider))
				return false;
			appendPath(result, part);
		}
		int3 from = result.empty() ? cur : result.back();
		appendClimb(result, from, hop->exit, hop->up, hop->link->bottom);
		cur = hop->exit;
	}
	if(cur != end) {
		vector<int3> part;
		if(!navi.findPath(part, cur, end, filter_collider))
			return false;
		appendPath(result, part);
	}
	// Joins (snapped navi ends) may differ in more than one component: split them so every
	// segment is a straight, diagonal or vertical move
	vector<int3> clean;
	for(const int3 &p : result) {
		if(!clean.empty()) {
			const int3 prev = clean.back();
			if(p == prev)
				continue;
			if(p.xz() != prev.xz()) {
				MoveVector mv(prev.xz(), p.xz());
				int comps = (mv.dx ? 1 : 0) + (mv.dy ? 1 : 0) + (mv.ddiag ? 1 : 0);
				if(comps != 1) {
					appendWalk(clean, prev, int3(p.x, prev.y, p.z));
					if(clean.back() == p)
						continue;
					clean.back().y = p.y;
					continue;
				}
			}
		}
		clean.push_back(p);
	}
	if(clean.size() < 2)
		return false;
	out = std::move(clean);
	return true;
}

bool LadderMap::clickTarget(const NaviMap &navi, int column, const float3 &unit_pos, int3 &out,
							bool &going_up) const {
	const Link *l = link(navi, column);
	if(!l)
		return false;
	const IBox &box = m_columns[column].box;
	// 0x49e840: a unit below the middle of the ladder climbs up, one above climbs down
	going_up = unit_pos.y < float(box.y() + box.ey()) * 0.5f;
	out = going_up ? l->top : l->bottom;
	return true;
}

}
