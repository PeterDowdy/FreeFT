// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include <functional>

// Retail Fallout Tactics 1.27 critical hits (catalogue §3.6, rows 132-153), decoded from BOS.exe:
//  - effect tables: 3 x (9 locations x 9 effects) byte weights at VA 0x8A6C54 / 0x8A6CA8 /
//    0x8A6CFC (each 81 bytes padded to 84),
//  - table roll functions at 0x61C550 (general table) and 0x61C6C0 (HtH tables),
//  - crit chance at 0x61C170 (general) and inside 0x61AB00 (HtH),
//  - effect roll in 0x61A420 / 0x61AB00, damage multiplier at 0x61D2A0,
//  - effect names from the combat message builder at 0x622FD6 (locale/game/combat.txt).
// Everything here is pure so it can be unit tested; game code supplies the random numbers.
namespace game {

// Retail body locations (combat.txt "Locations"; body table BOS.exe VA 0x8A8DA0).
enum class RetailLoc { none, torso, head, eyes, right_arm, left_arm, groin, left_leg, right_leg };
constexpr int retail_location_count = 9;

// Body table 3rd column (BOS.exe 0x8A8DA8, read by 0x62F8B0): crit chance bonus of a location.
// None 0, Torso 3, Head 10, Eyes 30, Arms 7, Groin 8, Legs 5.
int retailLocationCritBonus(RetailLoc);

// FreeFT aim zone (0 torso/untargeted, 1 head, 2 eyes, 3 arms, 4 legs, 5 groin) -> retail
// location. FreeFT has no left/right limbs: `side01` < 0.5 picks the right one (UNDOCUMENTED).
// Zone 0 is FreeFT's untargeted shot (the aim window's torso socket switches aiming off), so it
// maps to retail location None.
// Zone 6 (aim_zone_aimed_torso) is an aimed shot at the Torso: retail location 1, which the
// SentryAI fires by default (+0x1b5 = 1 at 0x53de60): no to-hit penalty, but the targeted AP
// surcharge (weapon AP 0x5da3d0 adds "targeted" whenever item vfunc 0x684 holds) and the Torso
// crit bonus / effect row (0x62F8B0), unlike the unaimed shot (location 0).
constexpr int aim_zone_aimed_torso = 6;
RetailLoc retailLocationFromAimZone(int aim_zone, float side01);

// Which effect table: the general one is rolled for every attack (0x61A420); HtH attacks also
// roll an HtH table (0x61AB00): `unarmed` for attacks whose item answers vtable+0xCC (inferred:
// unarmed), `melee` for the others (melee weapons).
enum class CritTable { general, melee, unarmed };

// Uniform random number in [0, 1).
using CritRandom = std::function<float()>;

// Retail rand(lo, hi) as used by the combat code (float range, truncated to int).
int retailRandInt(float lo, float hi, const CritRandom &);

struct CritResult {
	// ---- retail effect flags (bit order of the attack's 0x30 flag word) ----
	bool bypass_armour = false; // k0: DT and DR are zeroed (0x612DFD)
	bool double_damage = false; // k1: damage x2 (0x61D2A0)
	bool knock_over = false;	// k2: CriticalHitKnockOver
	bool injury = false;		// k3: location injury (POPUP_injury<Location>)
	bool drop_right = false;	// k4: drop weapon (right hand)
	bool drop_left = false;		// k5: drop weapon (left hand)
	bool knockout = false;		// k6: CriticalHitKnockout
	bool weapon_damage = false; // k7: CriticalHitWeaponDamage
	bool mega_damage = false;	// k8: damage x(4 + 100 r^4) (0x61D2A0)
	bool multiple = false;		// roll >= row total: two more rolls were combined
	RetailLoc location = RetailLoc::none;

	// ---- derived (filled by finalize(); used by combat text and FreeFT damage code) ----
	float dmg_mult = 1.0f;
	float armor_bypass = 0.0f;
	bool knockdown = false;
	bool blind = false;		  // injury at Eyes
	bool concussed = false;	  // injury at Head
	bool winded = false;	  // injury at Torso / Groin
	bool cripple_arm = false; // injury at an arm
	bool cripple_leg = false; // injury at a leg
	bool right_side = false;  // which arm / leg
	bool drop_weapon = false;
	bool instant_kill = false; // mega damage (message "tearing him to pieces")
	const char *desc = "";

	bool any() const {
		return bypass_armour || double_damage || knock_over || injury || drop_right || drop_left ||
			   knockout || weapon_damage || mega_damage;
	}
	void finalize();
	void merge(const CritResult &);
};

// Raw table weight (for tests): table, location row, effect column.
int retailCritWeight(CritTable, int location, int effect);

// Rolls the effect table. `roll` is 1..100 (see retailCritEffectRoll). Replicates the retail
// walk exactly, including the "multiple" case (roll >= row total: rolls again in
// [50, total-5] and [1, 49] and combines both results). Retail bug C1: the HtH tables' walk
// (0x61C6C0) advanced 9 bytes per effect, i.e. read row location + k, column 0; fixed: the
// HtH tables are walked across the location's row like the general table (0x61C550).
CritResult rollRetailCrit(CritTable, RetailLoc, int roll, const CritRandom &);

// Effect roll: rand(1, margin + 1) + rand(0, 100); Better Criticals x1.2; Heavy Handed
// rand(1, roll); clamped to 1..100. `margin` = crit chance - rand(0, 100) (> 0 on a crit).
int retailCritEffectRoll(int margin, bool better_criticals, bool heavy_handed, const CritRandom &);

// Damage multiplier of the effects (0x61D2A0): 1, x2 for DoubleDamage; MegaDamage multiplies by
// (4 + 100 r^4) unless the target passes a Luck roll (then 4).
float retailCritDamageMultiplier(const CritResult &, bool target_passes_luck, const CritRandom &);

// ---- crit chance ----
struct RetailCritChanceParams {
	int crit_stat = 0;	  // attacker derived Critical Chance
	bool jinxed = false;  // attacker or target has Jinxed: +20
	RetailLoc location = RetailLoc::none;
	int mode_crit = 0;	  // weapon mode `Critical Chance`
	bool target_prone = false;
	float distance_tiles = 99.0f;
	bool from_behind = false;	 // target faces away from the attacker
	bool sneaking = false;		 // attacker is sneaking
	int doctor = 0, science = 0; // attacker skills
	bool target_organic = true;	 // Doctor term vs organic targets, Science vs robots (inferred)
	int hit_chance = 0;			 // to-hit chance before clamping; > 100 adds (x - 100) / 10
	// HtH-only terms (0x61AB00)
	int strength = 5;
	int target_ac = 0;
	int weapon_skill = 0;
	int target_unarmed = 0, target_melee = 0;
	bool target_down = false; // knocked down (vtable+0x380, inferred)
	bool unarmed = false;
	bool slayer = false;
};
// General table chance (0x61C170).
int retailGeneralCritChance(const RetailCritChanceParams &);
// HtH table chance (0x61AB00), before the rand(0, 100) margin roll.
int retailHtHCritChance(const RetailCritChanceParams &);

// ---- critical misses ----
// Retail critical-miss outcomes (combat.txt CriticalMiss*, message builder 0x622FD6 bit order).
struct FumbleResult {
	bool fumble = false;		// "must have been something in his eye" (no effect)
	bool lose_ammo = false;		// CriticalMissLoseAmmo
	bool drop_ammo = false;		// CriticalMissDropAmmo: all loaded ammo
	bool lose_ap = false;		// CriticalMissLoseAP: "stumbling badly"
	bool drop_weapon = false;	// CriticalMissDropWeapon (to the ground)
	bool self_hit = false;		// CriticalMissHitSelf
	bool weapon_jam = false;	// CriticalMissWeaponDamage
	bool critical_self = false; // CriticalMissCriticalSelf
	bool lose_turn = false;		// legacy alias of lose_ap
	const char *desc = "";
};
// The retail critical-miss table was not found in BOS.exe: the outcome is picked uniformly among
// the 8 retail outcomes (UNDOCUMENTED weights); weapons without ammo re-roll among the 5 that
// don't need ammo. `roll` 0..99.
FumbleResult rollFumbleTable(int roll, bool uses_ammo);

}
