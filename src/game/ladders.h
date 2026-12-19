// This file is part of FreeFT. See license.txt for details.
//
// Retail ladders (BOS.exe). Map tile instances carry the editor flag "Climbable" (instance
// flags 0x10, editor commands 0x41b880 / 0x41b900). Every retail map's climbable instances are
// the stacked 1-high segments of tiles/Generic tiles/Ladders/*Ladder* and
// tiles/Ruined City/.../FireEscape/City_Object_Metal_Ladder*; the only ladder tile without the
// flag is the folded-up fire escape (City_Object_Metal_LadderFoldedUp): 2180 / 2180 instances
// over the campaign maps. FreeFT's converted tile maps keep no instance flags, so a column is
// recognised by that tile name rule.
//
// Picking (WGameWorld 0x49bfac): a mouse ray hitting a climbable tile is turned by 0x49e840
// into the far end of its ladder: for a unit below the ladder the top of the highest segment
// (max y), for a unit above it the bottom of the lowest segment (min y), stepped off the
// ladder along its thin axis; a "Couldn't find ladder tile" error otherwise. The move order
// then paths there, so every unit's path search crosses ladders (AI included). The cursor
// over a climbable tile is cursor_climbUp / cursor_climbDown (cursor table +0x34 / +0x38).
// Sprites play StandClimb (on the ladder), StandClimbup / StandClimbdown (anim table
// 0x897338..0x897340).

#pragma once

#include "game/base.h"
#include <map>

class NaviMap;

namespace game {

class TileMap;

class LadderMap {
  public:
	struct Column {
		IBox box;
		int thin_axis; // 0: x, 2: z
	};
	// Stand positions (agent min corner) at the foot and at the top of a column
	struct Link {
		int column;
		int3 bottom, top;
	};

	static bool isLadderTileName(Str resource_name);

	void build(const TileMap &);
	int columnCount() const { return (int)m_columns.size(); }
	const Column &column(int idx) const { return m_columns[idx]; }
	// Column of a tile map object, -1 if not a ladder segment
	int columnOfTile(int tile_index) const;

	// Links for the navi map of one agent size (cached)
	const vector<Link> &links(const NaviMap &) const;
	const Link *link(const NaviMap &, int column) const;

	// Path that crosses up to 3 ladders when start and end are not connected on the navi map.
	// Climb segments are vertical (same xz, different y).
	bool findPath(const NaviMap &, vector<int3> &out, const int3 &start, const int3 &end,
				  int filter_collider) const;

	// Retail 0x49e840: the target of a click on a ladder for a unit at unit_pos
	bool clickTarget(const NaviMap &, int column, const float3 &unit_pos, int3 &out,
					 bool &going_up) const;

  private:
	vector<Column> m_columns;
	vector<pair<int, int>> m_tile_columns; // (tile index, column), sorted
	mutable std::map<int, vector<Link>> m_links; // per agent size (stable references)
};

// Path helpers for climbing (a segment is a climb when its ends share x, z and differ in y)
bool isClimbSegment(const int3 &a, const int3 &b);

}
