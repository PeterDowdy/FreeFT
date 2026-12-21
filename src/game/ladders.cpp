// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#include "game/ladders.h"

#include "game/tile.h"
#include "game/tile_map.h"
#include "navi_map.h"
#include <algorithm>

namespace game {

bool isClimbSegment(const int3 &a, const int3 &b) { return a.xz() == b.xz() && a.y != b.y; }

namespace {
	// Generated from the retail spr-*.bos sprites (per image frame, StandClimb{up,down} / StandWalk)
	struct ClimbSpeed {
		const char *sprite;
		float up, down;
	};
	const ClimbSpeed s_climb_speeds[] = {
		{"characters/BOSElder", 0.6667f, 0.5714f},
		{"characters/BOSScribe", 0.5714f, 0.5714f},
		{"characters/BeastLord", 0.8000f, 0.8000f},
		{"characters/CitizenAlpha", 0.5238f, 0.5714f},
		{"characters/CitizenMediumFemale", 0.5714f, 0.5714f},
		{"characters/CitizenMediumMale", 0.5714f, 0.5714f},
		{"characters/CitizenThinFemale", 0.5714f, 0.5714f},
		{"characters/CitizenThinMale", 0.5714f, 0.5714f},
		{"characters/Environmental", 0.5714f, 0.6122f},
		{"characters/Ghoul", 0.5714f, 0.6122f},
		{"characters/GhoulArmour", 0.5714f, 0.6122f},
		{"characters/LeatherFemale", 0.5714f, 0.5714f},
		{"characters/LeatherMale", 0.5714f, 0.5714f},
		{"characters/MetalFemale", 0.5714f, 0.5714f},
		{"characters/MetalMale", 0.5714f, 0.5714f},
		{"characters/Mutant", 0.5714f, 0.3810f},
		{"characters/MutantArmour", 0.5714f, 0.5714f},
		{"characters/Pipboy", 0.8571f, 0.9286f},
		{"characters/Power", 0.5714f, 0.5714f},
		{"characters/RaiderFemale", 0.6122f, 0.5714f},
		{"characters/RaiderMale", 0.5357f, 0.5357f},
		// Retail bug E2: RaiderMaleHuge's climb sequences move 0.0571 of its walk speed, a tenth
		// of every other human sprite's 0.5714 (a decimal slip in the .spr data); fixed: 0.5714
		{"characters/RaiderMaleHuge", 0.5714f, 0.5714f},
		{"characters/RaiderMaleLarge", 0.5714f, 0.5714f},
		{"characters/ReaverFemale", 0.5714f, 0.5714f},
		{"characters/ReaverMale", 0.5714f, 0.5714f},
		{"characters/TribalFemale", 0.6122f, 0.6122f},
		{"characters/TribalMale", 0.6122f, 0.6122f},
		{"characters/TribalMaleLarge", 0.5714f, 0.5714f},
		{"characters/VaultFemale", 0.5714f, 0.5714f},
		{"characters/VaultMale", 0.5714f, 0.5714f},
		{"critters/DeathClaw", 0.5714f, 0.5714f},
		{"critters/DeathClawBaby", 0.9375f, 0.9375f},
		{"robots/Humanoid", 0.5714f, 0.5714f},
	};
}

float climbSpeedFactor(Str sprite_name, bool up) {
	string name = toLower(string(sprite_name));
	for(auto &entry : s_climb_speeds)
		if(toLower(string(entry.sprite)) == name)
			return up ? entry.up : entry.down;
	return 0.5714f;
}

bool LadderMap::isLadderTileName(Str name) {
	// Retail "Climbable" instances: Generic_Object_Metal_Ladder Small * and
	// City_Object_Metal_Ladder_O1_*; never the folded-up fire escape or the pump ladder
	string lower = toLower(string(name));
	return lower.find("_metal_ladder") != string::npos &&
		   lower.find("ladderfolded") == string::npos;
}

void LadderMap::build(const TileMap &tile_map, const vector<int3> *climbable) {
	m_columns.clear();
	m_tile_columns.clear();
	m_links.clear();

	struct Seg {
		IBox box;
		int tile;
	};
	vector<int3> flagged;
	if(climbable) {
		flagged = *climbable;
		std::sort(flagged.begin(), flagged.end());
	}
	auto isClimbable = [&](const auto &obj) {
		if(!climbable)
			return isLadderTileName(obj.ptr->resourceName());
		int3 pos(obj.bbox.min());
		return std::binary_search(flagged.begin(), flagged.end(), pos);
	};
	vector<Seg> segs;
	for(int n = 0; n < tile_map.size(); n++) {
		const auto &obj = tile_map[n];
		if(!obj.ptr || !isClimbable(obj))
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
	// Retail bug E1: a column whose foot has no tile top under or next to it (within the foot
	// drop) hangs in the air; links() lets it reach down to the floor under it
	for(auto &col : m_columns) {
		const IBox &c = col.box;
		col.foot_in_air = true;
		for(int n = 0; n < tile_map.size() && col.foot_in_air; n++) {
			const auto &obj = tile_map[n];
			if(!obj.ptr || isClimbable(obj))
				continue;
			IBox b = encloseIntegral(obj.bbox);
			if(b.x() > c.ex() + 3 || b.ex() < c.x() - 3 || b.z() > c.ez() + 3 || b.ez() < c.z() - 3)
				continue;
			if(b.ey() <= c.y() + 1 && b.ey() >= c.y() - 4)
				col.foot_in_air = false;
		}
	}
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

bool isLadderLanding(const IBox &c, const IBox &box) {
	if(box.width() < 4 || box.depth() < 4)
		return false;
	// footprints touch or overlap (the column may stand on the object's top)
	if(c.x() > box.ex() || c.ex() < box.x() || c.z() > box.ez() || c.ez() < box.z())
		return false;
	return std::abs(box.ey() - c.y()) <= 1 || std::abs(box.ey() - c.ey()) <= 1;
}

bool LadderMap::isLanding(const IBox &box) const {
	for(auto &col : m_columns)
		if(isLadderLanding(col.box, box))
			return true;
	return false;
}

// A ladder's lowest segment may end this far above the floor under it
static constexpr int max_foot_drop = 4;
// Retail bug E1 fix: how far a ladder whose foot hangs in the air reaches down to a floor
static constexpr int max_foot_reach = 64;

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
		// Retail 0x49e840 sends a unit going down to the bottom of the lowest segment; where the
		// ladder ends a little above the floor (mission16 4, mission19 3 units) the unit lands
		// on that floor. Ladders ending higher up (fire escapes 9 units above the street,
		// mission19's 45 units up a wall) or leading to no floor at the top stay unusable.
		// Retail bug E1: two mission19 ladders, (648,60,327) and (656,64,294), end 45 units
		// above the ground with no floor under them, so retail could not use them; fixed: a
		// ladder with no floor at its foot reaches down to the floor under it (the climb starts
		// there).
		if(!findStand(navi, box, box.y(), box.y() + 1, 2, bottom, bq) &&
		   !findStand(navi, box, box.y(), box.y() + 1, max_foot_drop, bottom, bq) &&
		   !(m_columns[c].foot_in_air &&
			 findStand(navi, box, box.y(), box.y() + 1, max_foot_reach, bottom, bq) &&
			 bottom.y < box.y()))
			continue;
		if(!findStand(navi, box, box.ey(), box.ey() + 2, 3, top, tq))
			continue;
		if(top.y <= bottom.y + 3)
			continue;
		out.push_back({c, bottom, top});
	}
	return m_links[navi.agentSize()] = std::move(out);
}

string LadderMap::describeUnlinked(const NaviMap &navi, int column) const {
	const IBox &box = m_columns[column].box;
	int3 bottom, top;
	int bq = -1, tq = -1;
	bool has_bottom = findStand(navi, box, box.y(), box.y() + 1, max_foot_drop, bottom, bq);
	bool has_top = findStand(navi, box, box.ey(), box.ey() + 2, 3, top, tq);
	string out = format("column % % % - % % %: foot %, top %", box.x(), box.y(), box.z(), box.ex(),
						box.ey(), box.ez(), has_bottom ? format("% % %", bottom.x, bottom.y, bottom.z) : "none",
						has_top ? format("% % %", top.x, top.y, top.z) : "none");
	if(has_bottom && has_top && top.y <= bottom.y + 3)
		out += " (top not above the foot)";
	// Walkable heights next to the column (any height, up to 6 cells away)
	std::map<int, int> heights; // height -> min distance
	for(int z = box.z() - 8; z <= box.ez() + 6; z++)
		for(int x = box.x() - 8; x <= box.ex() + 6; x++)
			for(int py : {box.y() + 1, box.ey() + 2}) {
				int q = navi.findQuad(int3(x, py, z));
				if(q == -1 || navi[q].is_disabled)
					continue;
				int dx = max(0, max(box.x() - x - navi.agentSize(), x - box.ex()));
				int dz = max(0, max(box.z() - z - navi.agentSize(), z - box.ez()));
				int h = navi[q].max_height;
				auto it = heights.find(h);
				if(it == heights.end() || it->second > dx + dz)
					heights[h] = dx + dz;
			}
	out += "; walkable near:";
	for(auto [h, d] : heights)
		out += format(" y%@d%", h, d);
	return out;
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

// Joins (snapped navi ends) may differ in more than one component: split them so every
// segment is a straight, diagonal or vertical move
static vector<int3> cleanJoins(const vector<int3> &result) {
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
	return clean;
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
	vector<int3> clean = cleanJoins(result);
	if(clean.size() < 2)
		return false;
	out = std::move(clean);
	return true;
}

static constexpr int l_min_hang_climbing = 0, l_min_hang_standing = 2;

const LadderMap::Link *LadderMap::hangingLink(const NaviMap &navi, const int3 &pos,
											  bool climbing) const {
	if(m_columns.empty())
		return nullptr;
	// fin25: retail's test is the unit's animation (0x541cf0: Climbup / Climbdown / Climb), not
	// its height: a climber stopped 1 or 2 above the foot hangs too. A unit not in a climb
	// animation (a sprite without one) hangs only more than 2 above the foot
	// (Actor::fixPosition lifts a unit at the foot by up to 2 out of the floor tiles: it stands
	// there).
	for(auto &l : links(navi))
		if(isHangingPos(l, pos, climbing))
			return &l;
	return nullptr;
}

bool LadderMap::isHangingPos(const Link &l, const int3 &pos, bool climbing) {
	int min_y = climbing ? l_min_hang_climbing : l_min_hang_standing;
	return pos.x == l.bottom.x && pos.z == l.bottom.z && pos.y > l.bottom.y + min_y &&
		   (pos.y < l.top.y || (pos.y == l.top.y && pos != l.top));
}

bool LadderMap::hangingPath(const NaviMap &navi, vector<int3> &out, const int3 &start,
							const int3 &end, int filter_collider, bool climbing) const {
	const Link *l = hangingLink(navi, start, climbing);
	if(!l)
		return false;
	auto length = [](const vector<int3> &nodes) {
		float len = 0.0f;
		for(int n = 1; n < (int)nodes.size(); n++)
			len += distance(float3(nodes[n - 1]), float3(nodes[n]));
		return len;
	};
	float best = inf;
	for(bool up : {true, false}) {
		vector<int3> nodes = {start};
		int3 exit = up ? l->top : l->bottom;
		if(up) {
			int3 at_top(l->bottom.x, l->top.y, l->bottom.z);
			if(at_top != start)
				nodes.push_back(at_top);
			appendWalk(nodes, at_top, l->top);
		} else {
			nodes.push_back(l->bottom);
		}
		if(exit != end) {
			vector<int3> rest;
			if(!navi.findPath(rest, exit, end, filter_collider) &&
			   !findPath(navi, rest, exit, end, filter_collider))
				continue;
			// the rest starts at a snapped navi position: join it with a straight walk
			if(!rest.empty() && rest.front() != exit && rest.front().y == exit.y)
				appendWalk(nodes, exit, rest.front());
			appendPath(nodes, rest);
		}
		if(nodes.size() < 2)
			continue;
		nodes = cleanJoins(nodes);
		float len = length(nodes);
		if(nodes.size() >= 2 && len < best) {
			best = len;
			out = std::move(nodes);
		}
	}
	return best < inf;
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

bool climbCancelledBy(Maybe<OrderTypeId> next) {
	return !next || isOneOf(*next, OrderTypeId::idle, OrderTypeId::move, OrderTypeId::track,
							OrderTypeId::interact);
}

bool climbRefusesOrder(OrderTypeId type) {
	return isOneOf(type, OrderTypeId::attack, OrderTypeId::change_stance);
}

bool climbRefusesInteract(bool pickup) { return !pickup; }

bool climbRunsAtOnce(OrderTypeId type) {
	return isOneOf(type, OrderTypeId::drop_item, OrderTypeId::equip_item, OrderTypeId::unequip_item);
}

bool commandClearsSentryTargets(OrderTypeId type) {
	return isOneOf(type, OrderTypeId::move, OrderTypeId::track, OrderTypeId::interact);
}

bool retailCommandDelayed(OrderTypeId type) {
	return isOneOf(type, OrderTypeId::move, OrderTypeId::track, OrderTypeId::attack,
				   OrderTypeId::interact, OrderTypeId::change_stance);
}

}
