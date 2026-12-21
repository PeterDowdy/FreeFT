// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.
//
// Retail ladders (BOS.exe). Map tile instances carry the editor flag "Climbable" (instance
// flags 0x10, editor commands 0x41b880 / 0x41b900). Every retail map's climbable instances are
// the stacked 1-high segments of tiles/Generic tiles/Ladders/*Ladder* and
// tiles/Ruined City/.../FireEscape/City_Object_Metal_Ladder*; the only ladder tile without the
// flag is the folded-up fire escape (City_Object_Metal_LadderFoldedUp): 2180 / 2180 instances
// over the campaign maps. The converter keeps the flag: every climbable instance is listed in
// the map's <climbable_tiles> node (Level::climbable_tiles); maps converted before that have
// no list and fall back to the tile name rule (isLadderTileName).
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
		// No tile top within reach of the foot (retail bug E1: the ladder hangs in the air)
		bool foot_in_air = false;
	};
	// Stand positions (agent min corner) at the foot and at the top of a column
	struct Link {
		int column;
		int3 bottom, top;
	};

	static bool isLadderTileName(Str resource_name);

	// climbable: min corners of the retail "Climbable" instances (null: tile name rule)
	void build(const TileMap &, const vector<int3> *climbable = nullptr);
	int columnCount() const { return (int)m_columns.size(); }
	const Column &column(int idx) const { return m_columns[idx]; }
	// Column of a tile map object, -1 if not a ladder segment
	int columnOfTile(int tile_index) const;
	// True for a box (an object tile, at least 4 x 4) whose top is the floor at one end of a
	// ladder column next to it: retail climbers step off onto it (truck / pump house roofs)
	bool isLanding(const IBox &box) const;

	// Links for the navi map of one agent size (cached)
	const vector<Link> &links(const NaviMap &) const;
	const Link *link(const NaviMap &, int column) const;
	// Why a column has no link on this navi map (for freeft_sp_test --ladders)
	string describeUnlinked(const NaviMap &, int column) const;

	// Path that crosses up to 3 ladders when start and end are not connected on the navi map.
	// Climb segments are vertical (same xz, different y).
	bool findPath(const NaviMap &, vector<int3> &out, const int3 &start, const int3 &end,
				  int filter_collider) const;

	// fin24: the link whose climb line (the foot's x, z, above the foot, up to the top's height)
	// `pos` is on: a unit that stopped on the ladder (out of AP or Stop, 0x55cf90) hangs there.
	// fin25: `climbing` (the unit's animation is a climb one, Actor::isClimbing, as retail's
	// 0x541cf0): any height above the foot; else more than 2 above it (fixPosition's lift)
	const Link *hangingLink(const NaviMap &, const int3 &pos, bool climbing = false) const;
	static bool isHangingPos(const Link &, const int3 &pos, bool climbing);
	// fin24: path of a hanging unit: up or down the ladder (whichever gives the shorter way),
	// then on to `end` (navi path or another ladder)
	bool hangingPath(const NaviMap &, vector<int3> &out, const int3 &start, const int3 &end,
					 int filter_collider, bool climbing = false) const;

	// Retail 0x49e840: the target of a click on a ladder for a unit at unit_pos
	bool clickTarget(const NaviMap &, int column, const float3 &unit_pos, int3 &out,
					 bool &going_up) const;

  private:
	vector<Column> m_columns;
	vector<pair<int, int>> m_tile_columns; // (tile index, column), sorted
	mutable std::map<int, vector<Link>> m_links; // per agent size (stable references)
};

// An object box (at least 4 x 4) whose top is the floor at the foot or the top of a ladder
// column it touches: mission06's Nuka truck (fire escape ground -> truck -> roof), mission12's
// pump house roof. Retail sends a climber to the far end of the ladder (0x49e840) and places
// units on object tops (beds, rugs, crates in the .mis data), so these tops are walkable.
bool isLadderLanding(const IBox &column, const IBox &box);

// Path helpers for climbing (a segment is a climb when its ends share x, z and differ in y)
bool isClimbSegment(const int3 &a, const int3 &b);

// Retail climb speed. BOS.exe moves a unit by the current animation's per-entry movement value
// (.spr sequence data after the frame list, read at 0x55c1fb as [actor+0x127][frame]), so the
// climb speed is the StandClimbup / StandClimbdown movement per image frame. Ratio to the
// sprite's StandWalk movement per image frame (most humans: 1.2 / 15 frames vs 0.14 = 0.571;
// Mutant down 0.381; RaiderMaleHuge 0.057, a retail data quirk kept as is); 0.571 for sprites
// not in the table. FreeFT's climb speed is the stand walk speed times this ratio.
float climbSpeedFactor(Str sprite_name, bool up);

// fin25: commands to a climbing unit (anim Climbup / Climbdown / Climb, 0x541cf0). Every command
// first empties the unit's queue (0x5747e0 calls 0x660 = 0x545a10). Stop (command 1) frees the
// path at once (0x290(1) = 0x55cf90) and the unit hangs there (idle anim Climb, 0x542ac0); a
// move (command 0, 0x546100 -> 0x545a80 -> 0x55d660) drops the old path (0x290(0)) and paths
// from the unit's position; so does a use / pick-up approach (command 3, 0x546560 -> 0x546100).
// True when the order `next` (none: a plain cancel) ends a climb at once (FreeFT: IdleOrder is
// Stop; move, track and interact start with a move).
bool climbCancelledBy(Maybe<OrderTypeId> next);
// fin25: an attack (command 2, 0x546760) and a stance change (commands 8 / 9 / 10 and 0x546100's
// stance prefix via 0x5464d0) are refused while the unit climbs (0x378); the climb goes on.
bool climbRefusesOrder(OrderTypeId);
// fin26: retail command 4 (0x548c40) is "use / activate" (0x549120: open a door or a
// container, loot a body ("friendLoot"), use an item on the target; "activate" AP via 0x570400):
// FreeFT's InteractOrder in mode normal / use_item (no mode: a target that is not an item). It is
// refused while the unit climbs (0x378, result 0x20), like an attack. Command 3 (0x546560 ->
// vfunc 0x48c = 0x55df60, "pickup") is the pick-up: it approaches (0x546100) and is not refused.
bool climbRefusesInteract(bool pickup);
// fin26: the inventory commands 5 (drop, 0x557350), 6 (equip, 0x555b50 via 0x514 / 0x4d4) and 7
// (unequip, 0x555ac0) are run at once by the dispatcher (no queue, no reaction delay) and never
// test 0x378 nor touch the path: a climbing unit drops / equips / unequips at once and the climb
// goes on. FreeFT: DropItemOrder / EquipItemOrder / UnequipItemOrder.
bool climbRunsAtOnce(OrderTypeId);
// fin26: orders that are retail queued commands with the reaction delay (move 0, attack 2, pick up
// 3, use 4, stances 8 / 9 / 10; combat_rules.h retailCommandDelay)
bool retailCommandDelayed(OrderTypeId);
// fin27: commands after which the dispatcher clears the SentryAI's current and commanded targets
// (flag [esp+0x13] set by commands 0 move, 3 pick up, 4 use, 0x16 use item on, 0x17 use skill on;
// 0x576c8a -> brain 0x108 (SentryAI) -> 0x2c4 = 0x53edb0). FreeFT: move, track, interact.
bool commandClearsSentryTargets(OrderTypeId);

}
