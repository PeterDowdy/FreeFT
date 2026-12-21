// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.
//
// Retail blood (BOS.exe CombatFX, game/entity/unusable/combat-fx.cpp, ctor 0x593520, vtable
// 0x80ec10), gated by the Violence Level option (game+0x7b1: 0 None, 1 Minimal, 2 Normal,
// 3 Maximum Blood):
//  - hit spurt (vfunc 0x758 = 0x5953b0), from Actor::TakeDamage 0x54c910 when violence >= 1 and
//    damage >= 3: bloodgushing.spr if damage > 30, bloodspraying.spr if > 14, else
//    bloodspurting.spr; a mechanical target gives robotsparks.spr. Plays once.
//  - blood drops (vfunc 0x75c = 0x595af0), same call: n = clamp(int(ln(damage * 0.5)), 1, 10),
//    doubled at Maximum Blood (0x54cb76); each a BloodTrails.spr frame lying on the floor.
//    Not for mechanical targets (vfunc 0x128).
//  - wounded drip (0x55bf81): a moving unit with HP < max / 10 (or HP <= 1) leaves one drop on
//    11 % of its path steps (rand() % 100 <= 10), violence >= 1.
//  - death pool (vfunc 0x760 = 0x596820, from 0x542b97) under a unit that dies with the plain
//    "Death" animation, violence >= 1: BloodPools.spr, random sequence, grows to frame 3 (race
//    size "small") / 6 ("normal") / the last frame.
//  - none of them for races Dummy / UniqueOther.
// Blood is tinted through the Base ColorVector (0x598630): amount 1, desaturate 1, rgb
// (0.745, 0, 0); BDCLarge / BDCSmall / Wasp / Komodo / Radscorpion (0.941, 1.059, 0.314); Robot
// (except GunTurret01) (0.176, 0.176, 0.176).
//
// The effects are local visuals (not entities). In MP the server sends each hit / death /
// wounded-drip event to the clients (MessageId::blood_fx, World::bloodEvent), and every client
// spawns the sprites itself with its own Violence Level.

#pragma once

#include "game/base.h"
#include "game/sprite_colors.h"

namespace game {

class Actor;

class BloodFx {
  public:
	enum class Kind : u8 { spurt, drop, pool };
	// Events the server replicates to MP clients (World::bloodEvent); each client spawns the
	// sprites itself with its own Violence Level
	enum class Event : u8 { hit, death, wounded_step };

	struct Item {
		Kind kind;
		float3 pos;
		int sprite_id = -1;
		int seq = 0;
		vector<int> frames; // image frames of the sequence (event frames skipped)
		int frame = 0, last_frame = 0, dir = 0;
		float frame_time = 0.0f;
		double expire = -1.0; // < 0: stays
		SpriteColors colors;
	};

	void clear() { m_items.clear(); }
	void tick(double now, float dt);
	void addToRender(SceneRenderer &, float max_y) const;
	int size() const { return (int)m_items.size(); }
	int spawnedTotal() const { return m_spawned_total; }
	// Blood events applied here (World::bloodEvent on the server / SP, blood_fx messages on
	// MP clients), whether or not a sprite could be spawned
	void countEvent() { m_event_count++; }
	int eventCount() const { return m_event_count; }
	const vector<Item> &items() const { return m_items; }

	// Hooks (no-ops at Violence Level None)
	void onActorHit(const Actor &, float damage, const float3 &force, double now);
	void onActorDeath(const Actor &, double now);
	// rolled: woundedDrips() already returned true (the server rolled it)
	void onWoundedStep(const Actor &, double now, bool rolled = false);
	// 0x55bf81: HP < max / 10 (or <= 1) and rand() % 100 <= 10
	static bool woundedDrips(const Actor &);

	// Retail formulas (exposed for tests)
	static int dropCount(float damage, int violence);
	static const char *hitSprite(float damage, bool mechanical);
	static SegmentColor bloodColor(const Actor &);
	// Sorting box (relative to the item position) for a sprite rect (relative to its screen
	// position)
	static FBox renderBox(Kind, const IRect &rect);

  private:
	bool spawn(Kind, const string &sprite, const float3 &pos, const SpriteColors &, double now,
			   int fixed_frame = -1, int last_frame = -1, float dir_angle = 0.0f);

	vector<Item> m_items;
	int m_spawned_total = 0, m_event_count = 0;
};

}
