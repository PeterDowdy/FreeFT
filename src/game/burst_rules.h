// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/entity.h"

// Retail Fallout Tactics 1.27 multi-round fire resolution (bursts, shotgun cones, shots at a
// spot), decoded from BOS.exe. Pure functions, unit tested in tests.cpp.
//
// Attack dispatch 0x611730 (by the mode's "Spread (Arc)" string):
//   "Burst" -> 0x614ac0 (distribution below), "Cone" -> 0x615100 (shotguns), "Spray" ->
//   0x614560, "Radial" -> 0x6157b0, else single 0x613a40. The target is cleared first unless it
//   is a living unit (vfunc 0x480), and 0x613a40 sends a shot without a living target to
//   0x614ac0 too. 0x613a40 is one roll against 0x615e80: a miss notifies the target (vfunc
//   0x4ac) and hits nobody else, so a missed single shot has no stray target.
//
// Entity list 0x526a30 (SphereSearch): R = weapon range (vfunc 0x6e0, tiles) + 3, centre =
//   attacker + R * normalize(aim point - attacker) ("Radial": centre = attacker; "Radius": aim
//   point, R = blast radius). Entities whose position is within R of the centre, entity flag
//   +0x38 & 1 clear, sorted by distance from the attacker (nearest first, std::sort).
//
// Burst 0x614ac0, N = rounds (attack+0x3b = Ammo Usage, clamped 1..500 by 0x611730):
//   only living units (vfunc 0x480) of the list count; the attacker never does.
//   chance(e) = 0x617b90 (bystander, below) if the primary target is a living unit and e is
//   not it, else 0x615e80 (the full hit chance, incl. its fire-cone gate). An entity whose
//   result flags are set (no line of fire, out of range, outside the cone, ...) is skipped.
//   total = max(100, max(0, 100 - skill) + sum of chance(e))
//   then in list order while rounds remain: c = min(chance, 70) (retail bug C8: retail also
//   capped the primary target; fixed: the aimed target keeps its full chance); if c > 0: k = clamp(trunc(c * N / total + 0.5), 1, remaining), remaining -= k,
//   hits = number of k rolls with trunc(rand(0, 100)) < c. hits > 0: one damage bundle of
//   `hits` rounds (0x613230 -> 0x612170: every round rolls its own damage, DT and DR apply per
//   round; one critical roll for the bundle). Rounds left over hit nobody.
//
// Cone 0x615100 (shotguns): every living unit of the list except the attacker, skipping a
//   friendly (relation 0x5e6790 > 0) unit that is not standing (vfunc 0x3a4) unless it is the
//   primary target; chance = 0x615e80; skipped on flags 0x01 / 0x10 / 0x20; N rolls each;
//   damage of the bundle x clamp(2.5 - 2 * distance / range, 0.2, 2.5) (0x615605, 0x612265).
namespace game {

enum class RetailSpread { none, burst, cone, spray, radial };

// One round of a retail multi-round attack (Actor::planRetailRounds): `target` null = a miss.
struct RetailRound {
	EntityRef target;
	float damage_mod = 1.0f;   // shotgun cone multiplier x the bundle's critical
	float armor_bypass = 0.0f; // the bundle's critical
};
RetailSpread parseRetailSpread(const char *);

// Fire cone (0x6161da / 0x617f11): angle between attacker->entity and attacker->aim point in
// half turns (acos / pi). Retail bug C9: a cosine below -1 gave 0; fixed: 1 (pi).
float retailFireConeAngle(float cos_angle);
// Gate (0x617f24..0x61811a): Radial has none; others are out above 0.17 (30.6 degrees), and
// anything but Cone / Spray is out above 0.12 (21.6 degrees). (A third 0.83 test for
// non-Burst modes can never trigger.)
bool retailInFireCone(RetailSpread, float angle);

// Burst sphere of 0x526a30, in retail tiles.
float retailBurstSphereRadius(float weapon_range_tiles);

// Bystander hit chance 0x617b90 (a living unit in a burst that is not the primary target).
struct BystanderHitParams {
	int skill = 0;				 // attacker weapon skill for the mode
	int difficulty_modifier = 0; // retailDifficultyHitModifier (added, as in 0x615e80)
	float distance = 0.0f;		 // attacker -> bystander, retail tiles (0x61bbc0)
	float aim_distance = 0.0f;	 // attacker -> aim point, retail tiles
	float angle = 0.0f;			 // retailFireConeAngle of the bystander
	int target_ac = 0;			 // bystander AC (stats +0x6d), or min(80, vfunc 0x1b8)
	int mode_accuracy = 0;		 // weapon mode +0x1d (0 in every retail mode)
	bool ranged = true;			 // weapon not melee / unarmed (melee-defence term)
	int defence_skill = 0;		 // bystander Melee / Unarmed skill for its hand weapon
	bool prone = false;			 // bystander prone (vfunc 0x3ac)
	bool large = false;			 // bystander bbox volume > 81
	int cover_rays_blocked = 0;	 // of 4 rays (only when distance >= 3)
	int line_objects = 0;		 // objects on the line of fire
	float height_above = 0.0f;	 // attacker y - aim point y, FreeFT units (4 per tile)
	bool targeting_computer = false; // attacker trait (stats +0x13b)
	bool vehicle_moving = false;	 // attacker rides a moving vehicle (+0x193, vfunc 0x374)
	bool right_arm_crippled = false;
	bool left_arm_crippled = false;
	bool blind = false;
	bool winded_or_concussed = false;
	// Light factor L of 0x615e80 (retailLightFactor: light at the bystander + 0.2 per Night
	// Vision rank, clamped to [0, 1]; 1 for a Night Scope / Glowing One)
	float light = 1.0f;
};

// The cone term ([ebp-0x34], 0x618275): trunc(100 * (d > 2 ? (1 - a^2) * f : 1 - a)), with
// f = (d - aim) / aim when the bystander is farther than the aim point, else 1.
int retailBystanderConeTerm(float angle, float distance, float aim_distance);
// 0x618188..0x61825b: a friendly (relation > 0) bystander that is not standing within 3 tiles
// of the aim distance, or any bystander farther than twice the aim distance, is skipped
// (flag 0x10).
bool retailBystanderExcluded(float distance, float aim_distance, bool friendly, bool standing);
// Sum of 0x617b90 clamped to [0, 40]. Retail bugs fixed to the signs of 0x615e80: the
// difficulty term is added (C4); a prone bystander within 2 tiles is +20 (C5, retail -20);
// the attacker's status terms are subtracted (C6): 80 for both arms crippled else 20 for
// either arm (C2: retail read the left arm twice), 50 blind, 30 winded / concussed; darkness
// trunc((1 - L) * 15) is subtracted with L the light factor of 0x615e80 (C7: retail discarded
// the light from 0x4f2e40, used min(1, 0.2 NV) and added the term). Kept: there is no range /
// Perception term (the cone term replaces it) and no stance bonus; Targeting Computer is +15
// for anyone.
int retailBystanderHitChance(const BystanderHitParams &);

// 0x614c3c..0x6150b5. chances[i] < 0: skipped entity (flags set, not a living unit, attacker).
// Returns the rounds hitting each entity; `random` returns [0, 1).
// `primary`: index of the aimed living target in `chances` (-1: none); its chance is not
// capped at 70 (retail bug C8 fixed).
template <class Rand>
vector<int> retailBurstHits(const vector<int> &chances, int rounds, int skill, Rand &&random,
							int primary = -1);
int retailBurstTotal(const vector<int> &chances, int skill);
// Rounds given to one entity: clamp(trunc(min(c, 70) * N / total + 0.5), 1, remaining);
// `capped` false (the primary target): c itself.
int retailBurstShare(int chance, int rounds, int total, int remaining, bool capped = true);

// Friendly-fire skip of Cone 0x615100 / Radial 0x6157b0 / the Spray chance 0x619610: a
// friendly (relation > 0) unit that is not standing (vfunc 0x3a4) is skipped while its squared
// surface vector (0x61bbc0) is below 6 (0x80a734), i.e. within sqrt(6) tiles. Cone / Radial
// never skip the primary target (the caller checks that).
bool retailCloseFriendSkipped(bool friendly, bool standing, float surface_tiles);
// Spray 0x614560 (no retail mode uses it): like Burst, but every living unit of the list
// (target included) uses its full 0x615e80 chance capped at 70 (0x619610); total = max(100,
// max(0, 100 - skill) + sum); a total below 1 fires nothing (attack rounds set to 0).
// Radial 0x6157b0 (robotElectrical): like Cone with the sphere centred on the attacker and no
// fire-cone gate; damage x clamp(2.5 - 2 d / range, 0.2, 2.5), d = centre distance.
// Every unit that is given rounds but takes no hit (Burst, Spray, Cone, Radial) is notified
// (vfunc 0x4ac: the AI hears combat from the attacker).
inline int retailSprayChance(int full_chance) { return full_chance < 70 ? full_chance : 70; }

// Shotgun cone damage multiplier (0x615605: 2.5 - 2 r, clamped by 0x612265 to [0.2, 2.5]).
float retailConeDamageMultiplier(float distance_tiles, float range_tiles);

template <class Rand>
vector<int> retailBurstHits(const vector<int> &chances, int rounds, int skill, Rand &&random,
							int primary) {
	vector<int> hits(chances.size(), 0);
	int total = retailBurstTotal(chances, skill);
	int remaining = rounds;
	for(size_t i = 0; i < chances.size() && remaining > 0; i++) {
		if(chances[i] <= 0)
			continue;
		bool capped = int(i) != primary;
		int c = capped && chances[i] > 70 ? 70 : chances[i];
		int k = retailBurstShare(chances[i], rounds, total, remaining, capped);
		remaining -= k;
		for(int r = 0; r < k; r++)
			if(c - int(random() * 100.0f) > 0)
				hits[i]++;
	}
	return hits;
}
}
