// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include <utility>
#include <vector>

// Retail Fallout Tactics 1.27 combat rules that are pure data / pure functions
// (catalogue §3). Kept free of game-state dependencies so they can be unit tested.

namespace game {

// ---------------------------------------------------------------------------
// Action-point table (catalogue §3.2)
// Verbatim copy of the retail ActionTypes table in BOS.exe, VA 0x8A8A30..0x8A8CB0:
// 16-byte records {int flag, int category, char *name, int cost}.
// flag: 1 = attack, 0 = general, 2 = long skill.
// category: 0 = general, 1 = H2H, 2 = Melee, 3 = Throw, 4 = Ranged single,
//           5 = Ranged burst, 6 = equip.
// Each retail weapon mode's `Action Cost (type)` string indexes this table by name.
// ---------------------------------------------------------------------------
struct RetailActionType {
	int flag;
	int category;
	const char *name;
	int cost;
};

int retailActionTypeCount();
const RetailActionType &retailActionType(int index);

// Case-insensitive lookup by retail type name (e.g. "Ranged Single Cheap", "firstAid").
// Returns nullptr when the name is unknown.
const RetailActionType *findRetailActionType(const char *name);

// Cost of the named retail action, or `fallback` if the name is empty/unknown.
int retailActionCost(const char *name, int fallback);

// Named costs of the general (non-weapon) actions, all read from the table above.
namespace ap_cost {
	int reload();
	int stance();
	int getup();
	int equip();
	int useItem();
	// MEASURED (retail_lab/FINDINGS.md §18): using a stimpak from the hand slot costs 2 AP
	// (putting it in the hand is a further 2, equip). The ActionTypes `useItem` = 1 was not
	// observed in play; FreeFT charges this for consumable use (stimpaks, chems, books).
	int useConsumable();
	int pickup();
	int drop();
	int moveItem();
	int activate();
	int targeted(); // aimed-shot surcharge
	int firstAid();
	int doctor();
	int repair();
	int sneak();
	int lockpick();
	int steal();
	int traps();
	int science();
	int setTrap();
}

// ---------------------------------------------------------------------------
// Hit chance (catalogue §3.3)
// ---------------------------------------------------------------------------

// FreeFT aim zones: 0 Torso, 1 Head, 2 Eyes, 3 Arms, 4 Legs, 5 Groin, 6 aimed Torso (0 is
// the unaimed shot; crit_table.h aim_zone_aimed_torso).
// Retail body table BOS.exe VA 0x8A8DAC: {name, to-hit penalty, 2nd column}:
// Torso 0/3, Head 20/10, Eyes 30/30, Right Arm 15/7, Left Arm 15/7, Groin 15/8,
// Left Leg 10/5, Right Leg 10/5. FreeFT merges left/right limbs (same values).
// MEASURED in retail (retail_lab/FINDINGS.md §6): torso 39 -> head 19, eyes 9, arms 24,
// groin 24, legs 29, i.e. the first column, subtracted directly.
int retailAimPenalty(int aim_zone);

// Retail per-mode `Range Class` enum (BOS.exe 0x8A8CE0).
enum class RetailRangeClass { short_range, long_range, scoped, only_long };

// Conversion between FreeFT world units and retail tiles. The map converter scales retail
// positions by 4 (tile_map_legacy.cpp), so one retail tile = 4 FreeFT units. Retail world
// units (save `frame` positions) are ~1 tile each, and the measured hit-chance distances
// (retail_lab/FINDINGS.md §4) are in those units.
constexpr float world_units_per_retail_tile = 4.0f;

// Retail distance 0x61bbc0 (combat10): the surface distance between two entities in retail
// tiles, max(0.001, centre distance - r1 - r2) with r = (bbox x + bbox z) * 0.25 * 0.25 per
// entity (bbox in retail sprite units = FreeFT units; the scale 0x8bd194 is set to 1/4 by the
// static initialiser 0x61c120). Against a non-living entity only the attacker's radius is
// subtracted (distance to the point). 0x615e80 uses d = 1.5 x this (constant 0x809580) for
// the close bonus, range penalty, melee defence and prone terms; the range end (0x617ac2),
// minimum range (0x611470) and the bystander function 0x617b90 use it unscaled.
// The measured fits (FINDINGS §4: close bonus 34.67 - 7.67 c, range penalty 6 c - K PE - 4 on
// the centre distance c) are exactly this with Mick (3x3) and Farsight (2x2): r1 + r2 = 0.625.
constexpr float retail_lab_radii_tiles = 0.625f;
inline float retailBBoxRadiusTiles(float bbox_x, float bbox_z) {
	return (bbox_x + bbox_z) * 0.0625f;
}
float retailSurfaceDistanceTiles(float centre_distance /*FreeFT units*/, float radii_tiles);
// 0x615e80's distance: 1.5 x retailSurfaceDistanceTiles.
inline float retailHitDistance(float centre_distance, float radii_tiles) {
	return 1.5f * retailSurfaceDistanceTiles(centre_distance, radii_tiles);
}

struct HitChanceParams {
	int skill = 0;		   // weapon skill % for the mode (Small/Big/Energy/Unarmed/Melee/Throwing)
	int perception = 5;	   // attacker PE (Sharpshooter adds +2 before calling)
	float distance = 0.0f; // FreeFT world units, attacker to target
	bool is_ranged = true; // melee/unarmed attacks have no range term
	RetailRangeClass range_class = RetailRangeClass::short_range;
	int target_ac = 0;			// target armour class incl. AG/armour/perk/stance bonuses
	int aim_zone = 0;			// see retailAimPenalty
	int weapon_accuracy_bonus = 0; // per-mode `Accuracy Bonus` (unused by every retail mode)
	int stance_bonus = 0;		// attacker stance bonus (see retailShooterStanceBonus)
	int target_stance_penalty = 0; // see retailTargetStancePenalty
	int other_modifier = 0;		// additive situational modifiers (status etc.)
	int difficulty_modifier = 0; // retailDifficultyHitModifier (player squad <-> AI only)
	float light = 1.0f;			// light factor L on the free range (see retailLightFactor)

	// Geometry terms of BOS.exe 0x615e80 (see retailHitGeometryModifier). d below is the
	// retail hit distance 1.5 x tiles (0x61bbc0 x 1.5, the same d as the close bonus).
	int cover_rays_blocked = 0;	 // of 4 rays from the attacker's eye to the target unit
	int line_objects = 0;		 // objects on the line of fire (attacker and target excluded)
	int target_defence_skill = 0; // target's Unarmed / Melee Weapons skill for its weapon
	bool target_prone = false;
	bool target_large = false;	 // target bbox volume > 81
	float height_above = 0.0f;	 // attacker feet y - aim point y, FreeFT units
	float max_range_tiles = 0.0f; // weapon mode range (tiles), for the range-end scaling
	// Bounding radii of attacker + target in retail tiles (retailBBoxRadiusTiles), subtracted
	// from the centre distance by 0x61bbc0. Default: the retail_lab rig (Mick 3x3 + Farsight
	// 2x2 = 0.625), which every measured hit chance used.
	float radii_tiles = retail_lab_radii_tiles;
};

// Additive geometry terms of the retail hit function 0x615e80, in points:
// - cover (0x616dfe..0x6176d3): -trunc(30 * N / 4) for N of 4 blocked rays; only against a
//   living unit and when the attacker -> target distance is >= 3 tiles (the caller checks it;
//   retail bug C10: retail read the y / z deltas as int bit patterns, so only |dx| counted;
//   fixed);
// - objects on the line of fire (0x616b9a..0x616bde): -min(20, 5 * objects);
// - melee defence (0x617730..0x617877): a ranged attack with d < 3 loses
//   trunc((1 - d / 3) * skill * 0.33), skill = the target's Unarmed (unarmed weapon) or Melee
//   Weapons (melee weapon) skill, else 0;
// - prone target close by (0x61787c): +20 when d < 2 (retail tests Prone twice, 10 then 20);
// - large target (0x6178c2): +15 when the bbox volume is > 81;
// - height (0x616d9b): +clamp(trunc((attacker y - aim y) * 4), 0, 30), retail y in tiles.
int retailHitGeometryModifier(const HitChanceParams &params);
// Cover gate of 0x616dfe (retail bug C10 fixed): the cover rays count when the attacker ->
// target vector (FreeFT units) is at least 3 tiles long.
bool retailCoverGate(float dx, float dy, float dz);
// Attacker status terms of 0x615e80 (0x61798c..0x6179e2), in points to subtract: 20 for a
// crippled arm, + 50 blind, + 30 winded or concussed. Retail bug C2: retail tested the left arm
// (vfunc 0x438) twice, so only a crippled left arm counted; fixed: either arm.
int retailAttackerStatusHitPenalty(bool right_arm_crippled, bool left_arm_crippled, bool blind,
								   bool winded_or_concussed);
// Range end (0x617ac2..0x617b23): with a weapon range R > 15 tiles and r = tiles / R in
// (0.8, 1.001), the clamped chance becomes trunc((1 - r) * chance * 5).
int retailRangeEndScaling(int chance, float distance /*FreeFT units*/, float max_range_tiles,
						  float radii_tiles = retail_lab_radii_tiles);

// Retail cap: "No attack can have more than a 95% chance of success" (Manual p.30).
constexpr int max_hit_chance = 95;

// Retail range terms of 0x615e80, in percentage points. Distance is the centre distance in
// FreeFT world units; d = retailHitDistance(distance, radii) (1.5 x the 0x61bbc0 surface
// distance, see above).
// Close bonus (0x617a01): trunc(30 * (1 - d / 6)) for d < 6, Short-range modes only (Long /
// Scoped / OnlyLong set the no-bonus flag, 0x61671a; FINDINGS R2.4b).
float retailCloseBonus(float distance, float radii_tiles = retail_lab_radii_tiles);
float retailCloseBonus(float distance, RetailRangeClass range_class,
					   float radii_tiles = retail_lab_radii_tiles);
// Range penalty (0x61673e..0x61676a): max(0, trunc(4 * d - L * K * PE)), i.e. 6 per surface
// tile beyond the free range L * K * PE / 6, K = 8 Short, 16 Long, 20 Scoped / Only Long
// (0x6165cc: 2 / 4 / 5 times 2 PE times 4); L = light factor. With r1 + r2 = 0.625 this is the
// measured 6 c - K PE - 4 (FINDINGS §4, R2.4b, R3.5) to within the truncation.
float retailRangePenalty(float distance, int perception, RetailRangeClass range_class,
						 float light = 1.0f, float radii_tiles = retail_lab_radii_tiles);
// penalty - close bonus (> 0 lowers the chance, < 0 raises it).
float retailRangeModifier(float distance, int perception, RetailRangeClass range_class,
						  float light = 1.0f, float radii_tiles = retail_lab_radii_tiles);

// Light factor of the hit roll (BOS.exe 0x6164de..0x616546): the light level at the target
// (0x4f2e40, retail_light.h retailLightAt) plus 0.2 per Night Vision rank of the attacker
// ("reduce the overall darkness level by 20%", perk.txt), clamped to [0, 1]. It scales the
// penalty-free range only, so point-blank shots are unchanged at night.
float retailLightFactor(float light, int night_vision_ranks);

// Minimum range (BOS.exe 0x5dbc30 / 0x611470): an attack with an "OnlyLong" mode closer than
// 15 retail tiles fails with CombatTooClose ("Target is too close.", combat.txt
// CombatFailTooClose). No retail weapon mode uses OnlyLong.
float retailMinimumRange(RetailRangeClass range_class);
bool retailTooClose(float distance /*FreeFT units*/, RetailRangeClass range_class,
					float radii_tiles = retail_lab_radii_tiles);

// Attacker stance bonus, measured (FINDINGS §5): crouch +5, prone +15.
int retailShooterStanceBonus(int stance /*0 stand, 1 crouch, 2 prone*/);
// Target stance penalty, measured (FINDINGS §5): crouch 2, prone 4 (subtracted).
int retailTargetStancePenalty(int stance /*0 stand, 1 crouch, 2 prone*/);

// ---------------------------------------------------------------------------
// Turn flow, measured (retail_lab/FINDINGS.md)
// ---------------------------------------------------------------------------
// §12 CTB AP regeneration: a full pool refills in ~7 s (±0.5) whatever its size
// (9 AP: 1 AP / 0.80 s; 6 AP: 1 AP / 1.12 s), i.e. rate = maxAP / 7 per second.
constexpr float retail_ctb_full_refill_seconds = 7.0f;
// §14 End of combat: back to real time <= 1.0 s after the last visible enemy died (burst
// animation included); AP are not refilled on the way out.
constexpr double retail_end_combat_delay = 1.0;
// §13 Fast Turn Based ("Will accelerate computer AI turns."): computer turn 7.7 s -> 1.45 s.
constexpr double retail_fast_tb_pace = 1.45 / 7.7;

// ---------------------------------------------------------------------------
// Turn-based movement / stance AP (retail_lab/FINDINGS.md §10/11, measured)
// ---------------------------------------------------------------------------
// AP per retail tile moved: standing walk or run 20/30, crouched 20/17, prone crawl 20/13
// (FINDINGS §10, R2.10). AP stay fractional (retail stores AP as a float and the LED bar shows
// floor(AP)).
float retailMoveAPPerTile(int stance /*0 stand, 1 crouch, 2 prone, 3 climbing*/);
// fin24: 0x55ba20's TB / ITB step cost is dist / ((stat +0xda6 * 0.2 + 1) * f) with f picked in
// this order: climbing (vfunc 0x378 = 0x541cf0: animation Climbup / Climbdown / Climb) 1.0, run
// 1.5, Crouch (0x3a8) 0.85, Prone (0x3ac) 0.65, else 1.5 (0x824cd8..0x824ce8). A climb step costs
// 1.5 times a standing one whatever the stance: 1 AP per tile (FreeFT stance 3).
constexpr int retail_move_climb = 3;
// Length of the grid path between two points (FINDINGS R2.10: moves are measured along
// straight + 45-degree diagonal segments, not the Euclidean distance): with dx, dz the axis
// distances, max - min + sqrt(2) * min. Same units as the input (FreeFT world units).
float retailGridPathLength(float dx, float dz);
// AP to change stance: 2 per step (stand<->crouch<->prone), so prone->stand costs 4.
int retailStanceChangeAP(int from_stance, int to_stance);

// Returns the to-hit chance in percent (rounded to nearest), clamped to [0, 95]; the
// displayed % floors at 0 (FINDINGS R2.4b).
int retailHitChance(const HitChanceParams &params);

// ---------------------------------------------------------------------------
// Difficulty (BOS.exe 0x61B990, checked against retail_lab FINDINGS R2.26)
// ---------------------------------------------------------------------------
// m = Easy 0.7 / Normal 1.0 / Hard 1.3 / Insane 2.0 (float constants; a 5th entry 5.0 is not
// selectable). The factor f for an attack is m when an AI-team unit attacks a player-team unit,
// 1/m when a player-team unit attacks an AI-team unit, else 1 (squad on squad, AI on AI).
// f multiplies the damage (0x6131b7) and adds trunc((f - 1) * 40) to the hit chance
// (0x6179e8). Measured: hit % squad -> squad unchanged; damage taken by the squad Easy x0.6,
// Hard x1.1-1.2, Insane x1.8 (per hit, = m within the sample); damage dealt to hostiles per
// firing interval Easy x1.7, Hard x0.6, Insane x0.33, which is 1/m x the change in hit chance
// (e.g. Insane 0.5 x 54/74 = 0.36).
float retailDifficultyMult(int difficulty /*0 easy .. 3 insane*/);
// f for an attack: attacker_is_player / target_is_player = player team; *_is_ai = AI team.
float retailDifficultyFactor(int difficulty, bool attacker_is_player, bool attacker_is_ai,
							 bool target_is_player, bool target_is_ai);
// trunc((f - 1) * 40), computed in double like the x87 code: Easy +17 / -12, Hard -9 / +11,
// Insane -20 / +40 (player attacking / AI attacking).
int retailDifficultyHitModifier(float factor);

// ---------------------------------------------------------------------------
// Damage after armour (Actor::onImpact): (damage - DT*a) * (1 - DR*a), a = ammo armour
// multiplier (items wave: BOS.exe ammo table 2nd float; JHP 1.2, AP 0.5, Ball 1.2 for 9mm).
// Checked against FINDINGS R2.25: 9mm JHP/Ball dmg 1.6/0.9 = 1.78 (measured 1.7), AP/Ball
// 0.75/0.9 = 0.83 (measured 0.84); vs DT2/DR25 the kept share orders AP > JHP > Ball as measured.
// ---------------------------------------------------------------------------
// dr_mod: extra additive DR (fractions); the total DR is clamped to [0, 0.9].
float retailArmourDamage(float damage, float dt, float dr, float armour_mult, float dr_mod = 0.0f);

// Retail per-round damage pipeline (BOS.exe 0x612e79..0x612f0e), all steps truncated (__ftol)
// on the x87 stack:
//   r0 = trunc(draw(min, max))      draw 0x7084b0 = min + (max - min) * rand15 / 32767.5
//   r1 = trunc(r0 * m)              m = ammo damage multiplier x critical multiplier (float)
//   r2 = trunc(r1 - Thresh * a)     a = ammo armour multiplier (float, e.g. Ball 1.2f)
//   r2 < 0: nothing; else r3 = trunc(r2 - r2 * Resist * a * 0.01), Resist in percent
// FINDINGS R5.3: MP5 10-20 with Ball 0.9f gives 8-17 flat (10 * 0.9f = 8.99999976 -> 8) and
// against bosLeather (Thresh 2, Resist 25) 3-9 with the pile at 9 (r0 18 and 19 both give 9).
int retailDamageRoll(int min_dmg, int max_dmg, float u);			  // r0, u in [0, 1)
int retailDamageScale(int r0, float mult);							  // r1
int retailArmourRound(int damage, float dt, int resist_pct, float a); // r3 (0 when r2 < 0)

// Retail critical failure of an attack (BOS.exe 0x6118b6..0x611b09): chance
// c = clamp(trunc(6 - LK / 2), 1, 4) %; Jinxed (attacker or target) or Fear the Reaper
// (attacker) -> clamp(2c, 5, 25); a RobotHumanoid without Beta Software never fails; vehicle
// rams never fail. A failure zeroes the attack's hits; its outcome setter (0x61c850) is an
// empty function, so no fumble effect is applied and no CriticalMiss bits are ever set
// (retail quirk; FINDINGS R5.2: no critical-miss line in 412 shots at LK 1).
int retailCriticalFailureChance(int luck, bool jinxed, bool fear_the_reaper, bool robot_no_beta);

// Vehicle ram (VehicleController 0x580830 -> attack mode "vehicle" 0x611730 -> 0x613bb0):
// one round by the driver, always critical with KnockOver (crit bit 4), Full Metal Jacket ammo
// (x1.0 damage, x0.85 armour). Damage range from the vehicle (vfunc 0x664 0x589460 / 0x668
// 0x589510): p = 0.5 + 0.005 * driver Pilot (1.0 without a driver), k = 2 when running
// (Vehicle +0x571): draw(trunc(5 * k * p), trunc(10 * k * p)). Retail bug C14: retail's second
// bound was trunc(p) * 10 * k, 0 below Pilot 100 (the roll ran from the first bound down to 0);
// fixed: p scales both bounds. Rams happen when the speed is at
// least half the vehicle's Max Speed; the final damage is x damageMulti (1.0 on every retail .ent).
void retailVehicleRamRange(int pilot, bool running, bool has_driver, int &out_from, int &out_to);

// The rest of a ram (VehicleController 0x580830 -> 0x611730 -> 0x613bb0 -> 0x612170):
// - who is rammed: every unit the moving vehicle's box touches; a unit of size class "large"
//   only at speed >= Max Speed / 2, another vehicle (vfunc 0xe8) only at >= Max Speed. Nothing
//   hurts the ramming vehicle itself (the only other effect is the VehHit sound, vfunc 0x70(7)).
// - 0x613bb0: one round, flags |= KnockOver (4), damage multiplier 1.0 (clamped 0.2..2.5).
//   The critical multiplier 0x61d2a0 is 1, x2 only with flag bit 1, which a ram never sets.
// - ammo Full Metal Jacket (vehicle vfunc 0x6c4): damage x1.0.
// - Armour, retail bug C13 (sp16 re-decode): 0x612170 builds the target's DT / DR keys as the
//   attack's damage-type name (vfunc 0x6bc) + "Thresh" / "Resist" and reads them with 0x60dd70.
//   A vehicle's 0x6bc is the Entity default 0x50f860, which returns the empty string, so the
//   keys were "Thresh" / "Resist", which 0x60dd70 does not know: DT 0 / DR 0 for every target,
//   armour and Toughness included (FINDINGS R6.5, n 95, bosLeather: Pilot 150 did 6-9 = the
//   raw roll). Fixed: a ram is Normal damage (the FMJ ammo) and goes through the target's
//   armour like any other hit (Actor::onRetailRam).
// - final damage x the vehicle's damageMulti (+0x5a9, 1.0 on every retail .ent).
// Returns the per-round damage before difficulty: the raw roll of retailVehicleRamRange.
int retailRamDamage(int pilot, bool running, float u);

// Vehicle arriving in a bunker (FINDINGS R5.1, measured in B01-B05): placed at the bunker's
// SinglePlayerSpawn + a fixed per-vehicle offset in retail (x, z) units: APC (-1.75, -0.25),
// Buggy (-2.0, +0.5). Other vehicles were not measured; they use the APC offset.
// Returned in FreeFT units (x, z): the converter maps retail (x, z) to FreeFT
// (-z * 4, -x * 4) (tile_map_legacy.cpp).
void retailBunkerArrivalOffset(bool is_buggy, float &out_x, float &out_z);

// Spawn formation slots of BOS.exe 0x4f6720 (jump table 0x4f6d54): a hexagon of radius 1.5
// (0x809580) at 60-degree steps (0x809588): 0 (1.5, 0), 1 (0.75, -1.299), 2 (-0.75, -1.299),
// 3 (-1.5, 0), 4 (-0.75, 1.299), 5 (0.75, 1.299) retail (x, z); other slots (0, 0). The slot
// is the entity's index in the arrival list (sorted by vfunc 0x644: squad members in order, the
// vehicle last with 100), so a 3-man squad's vehicle uses slot 3 and a member on foot slot 2.
// Returned in FreeFT units (x, z) like retailBunkerArrivalOffset.
void retailSpawnSlotOffset(int slot, float &out_x, float &out_z);

// Free-spot search of BOS.exe 0x506820 (used by the placement 0x4f6720 when the spot is taken):
// the retail grid is 1/4 unit (ROUND(pos * 4), constant 0x8095d0) = 1 FreeFT unit. Ring r
// (r = 1, 2, ...) visits, in this order, with step 2 cells: x = -r..r at z = -r; z = -r..r at
// x = -r; x = -r..r at z = +r; z = -r..r at x = +r. The first cell where 0x505c20 accepts the
// entity wins; 8 rings, or 128 for vehicles. Cells are retail (x, z) quarter units.
void retailPlacementRing(int ring, std::vector<std::pair<int, int>> &out_cells);


// ---------------------------------------------------------------------------
// Sentry (catalogue §3.14, row 100/250). Modes: base.h SentryMode (passive = retail Off).
// ---------------------------------------------------------------------------
// Accuracy threshold levels selectable by right-clicking a sentry button (Manual p.18).
constexpr int sentry_threshold_count = 4;
int sentryThresholdPercent(int level); // 0..3 -> 95, 66, 33, 1

// ---------------------------------------------------------------------------
// Friendly fire (catalogue row 99): bos.cfg game.friendlyFire = 0.25,
// "Set the damage percentage friendly fire causes" (gui_text.txt:347).
// ---------------------------------------------------------------------------
constexpr float retail_friendly_fire_scale = 0.25f;

// ---------------------------------------------------------------------------
// Healing (catalogue §3.10)
// ---------------------------------------------------------------------------
// stimPack.ent: Minimum 5, Maximum 20 HP. `roll` in [0, 1).
int retailStimpakHeal(float roll);
// Healing value of a consumable for the AI's choice (0x56e0e0 keeps the item with the highest
// Consumable vfunc 0x32c = 0x5c5210): 0 unless the instant attribute is hitPoints; mean =
// (min + max) / 2; mean <= missing HP: the HP fraction after use; else 1 - min(overflow / max HP,
// 0.1). Retail bug I3: Actor::useStimpakOn passes a timed-stage heal (super stimpak) as
// the roll; retail scored those items 0
float aiHealItemValue(bool instant_hit_points, int instant_min, int instant_max, int hp, int max_hp);

}

namespace game {

// ---------------------------------------------------------------------------
// Enemy AI (catalogue §3.15): tables/aitable.txt, verbatim.
// ---------------------------------------------------------------------------
enum class AINature { def, dummy, critter, coward, aggressor, squeeler, patrol, repair_bot, turret,
					  looter, count };
enum class AIEvent { took_damage, see_target, see_corpse, see_trap, hear_combat, caught_thief,
					 override_passify, override_flee, override_attack, count };
enum class AIDemeanour { attack, move_flee, move_cover, move_wander, misc_assist_heal,
						 misc_eat_corpse, misc_lay_trap, misc_disarm_trap, misc_trigger_alarm,
						 misc_investigate, count };
constexpr int ai_nature_count = (int)AINature::count;
constexpr int ai_event_count = (int)AIEvent::count;
constexpr int ai_demeanour_count = (int)AIDemeanour::count;

// Nature by retail name ("Default", "Coward", "Aggressor", ...); Default if unknown.
AINature aiNatureFromName(const char *name);
const char *aiNatureName(AINature);

// aitable.txt columns (integers as listed): starting_demeanours, demeanours_versus_natures and
// demeanours_versus_events.
int aiStartingWeight(AIDemeanour d);
int aiNatureWeight(AINature nature, AIDemeanour d);
int aiEventWeight(AIEvent event, AIDemeanour d);

// Retail demeanour weights (BOS.exe BaseAI, base_ai_dem.cpp). Each demeanour holds
// (init 0x51e8a0 / ctor 0x51f2b0):
//   base = starting * 0.1 (RepairBot's MiscAssistHeal: 1.0), pref = nature * 0.1, cur = base.
// Event (BaseAI vfunc 0x27c = 0x51e1d0): first decay(elapsed), then for every demeanour with an
//   event weight w > 0: bump(w * magnitude * 0.1); every retail event has magnitude 1.0.
// bump(x) (0x51f340): cur += (1 - cur) * x * pref.
// decay(s) (0x51e830 -> 0x51f360 with k = 1): s' = s * 0.04 / 7 (game+0x2c5 = 7.0);
//   f = clamp((P - 5) * 0.2 + 1, 0.2, 1.4), P = controller Move State priority (+0x1bd, "Move
//   Type Priority", default 0); MoveWander always uses f = 1;
//   cur = max(base, min(cur - f * s', 1.0)).
// reset (0x51f360 with k = 0): cur = base.
// After either: Attack with cur > 0.5 is held at >= 0.65 while the controller saw a threat within
//   (Aggression - P + 10) * 1.5 s (controller vfunc 0x258 = 0x52d6b0).
// Tick (0x51e520): the demeanours are kept in a list sorted by cur (descending, stable insertion
//   sort 0x51f700); the first one is executed. When it changes, its start function decides:
//   > 0: bump(0.3); else reset. When its execute function returns 0 it is reset as well.
struct AIDemeanourWeights {
	float base[ai_demeanour_count] = {};
	float pref[ai_demeanour_count] = {};
	float cur[ai_demeanour_count] = {};
	int order[ai_demeanour_count] = {}; // sorted list (persistent, ties keep their order)

	void init(AINature nature);
	void bump(AIDemeanour d, float x);
	void onEvent(AIEvent event, float magnitude = 1.0f);
	void decay(float seconds, int move_priority, bool attack_floor);
	void reset(AIDemeanour d, bool attack_floor);
	void sort();
	AIDemeanour top() const { return AIDemeanour(order[0]); }
	float topWeight() const { return cur[order[0]]; }
	float weight(AIDemeanour d) const { return cur[(int)d]; }
};
// Decay scale of 0x51f360: clamp((P - 5) * 0.2 + 1, 0.2, 1.4)
float aiDecayFactor(int move_priority);
// 0x52d6b0: how long after the last threat Attack keeps its 0.65 floor, in seconds
inline float aiAttackFloorSeconds(int aggression, int move_priority) {
	return float(aggression - move_priority + 10) * 1.5f;
}
// Retail Controller "Communicate" (0x531e20): 0 = the event stays with the unit that got it,
// 10 = every unit of the player, else units within C * C + 2 retail tiles of that unit or of
// the event's source.
inline float aiCommunicateRadiusTiles(int communicate) {
	return float(communicate * communicate) + 2.0f;
}
// Turn-based (0x513024): a unit whose top weight is <= 0.5 (BaseAI vfunc 0x2c0 = 0x514b00) and
// whose controller's Move State priority is below 7 ends its turn (0x513490) without acting.
inline bool aiPassesTurn(float top_weight, int move_priority) {
	return !(top_weight > 0.5f) && move_priority < 7;
}
// fin24: BaseAI think 0x5128f0 on the unit's own TB / ITB turn (vfunc 0x7fc), before anything
// else: AP (vfunc 0x5a0) below 1.0 ends the turn (0x513490). AP equal to those of the last think
// (+0x209) end it too, unless the unit was busy (+0x20d: an action or move running), which may
// wait up to 10 thinks (+0x229 < 11) with no AP change; a change resets the count. A busy unit
// thinks again 0.33 s later (0x80a6dc), an idle one the next frame. FreeFT: `busy` = the unit
// has an order running or queued at this think.
struct AITurnProgress {
	float last_ap = -1.0f; // +0x209
	int still = 0;		   // +0x229
};
inline bool aiTurnContinues(AITurnProgress &p, float ap, bool busy) {
	if(ap < 1.0f)
		return false;
	if(p.last_ap == ap) {
		if(!busy || ++p.still >= 11)
			return false;
	} else {
		p.still = 0;
	}
	p.last_ap = ap;
	return true;
}
constexpr float ai_tb_busy_think_seconds = 0.33f;
// Retail Recoil rule (0x54bec0): damage > max_hp / 10 (integer) or the unit is idle
inline bool retailRecoils(int damage, int max_hp, bool idle) {
	return damage > 0 && (damage > max_hp / 10 || idle);
}
// Retail Controller defaults (ctor 0x527970; the .mis writer omits default values):
// Aggression 10, Move Type Priority 0, Communicate 10.
constexpr int ai_default_aggression = 10, ai_default_move_priority = 0, ai_default_communicate = 10;
// Random encounters (0x4f7690): force i of the encounter becomes AI player i + 2, with the
// default controller (0x527970: Aggression 10, Communicate 10, Mobility 10, Stationary)
constexpr int retailEncounterPlayer(int force_index) { return force_index + 2; }
// The team of an encounter force's player (0x4f7690, string compares at 0x4f7d47 / 0x4f7dd3 /
// 0x4f7e60): Force Alignment "good" -> team 1 (the squad's), "bad" -> team 2 (every bad force
// shares it), "critter" -> the next critter team: 3, 4, ... up to 8 (`next_critter_team`,
// starting at 3, counts on); anything else team 0. Case-insensitive.
int retailEncounterTeam(const char *align, int &next_critter_team);

// ---------------------------------------------------------------------------
// Retail demeanour execute bodies (BOS.exe base_ai_dem.cpp, ai10)
// ---------------------------------------------------------------------------
// BaseAI "Tactic" (serializer 0x513730 -> +0x1d1, parsed to +0x1cd by 0x512340)
enum class AITactic { hold, advance, retreat, flank };
// Attack movement modes (FUN_00515130 / 0x516310 / 0x515990): 0 = fire from here, 1 = approach,
// 2 = back off (out of line of fire), 3 = flank, 4 = back off (too close), 5 = approach to
// cover, 6 = flank to cover, 7 = a cornered unit's cover (0x5192e0: tall cover, >= feet + 20)
enum class AIAttackMove { fire, approach, retreat, flank, back_off, advance_cover, flank_cover,
						  cornered_cover };
// Attack execute (0x519d50) mode choice. range/dist in retail tiles (dist between the units'
// edges); in_range: the attack check (0x6115f0) reports no range problem; can_hit: line of fire
// (0x5173c0); chance: hit chance %; reposition: BaseAI +0x21a (set with 80 % after every shot,
// cleared by moves); roll in [0, 1).
//   back-off = reposition && range > 5 && (Hold: dist < 5, Retreat: dist < 10)
//   mode = fire if in range, chance > 29, line of fire and no back-off; else
//          range >= 5 ? (back-off ? back_off : Retreat without line ? retreat : a flag other
//          than AP set ? approach : fire) : approach (retail bug A13 fixed, aiAttackMoveFlags)
//   out of range and no line: advance_cover. Then by Tactic:
//   Advance: out of range or (reposition and roll < 0.8): advance_cover; Advance / Hold: no line
//   -> approach, else mode; Flank: no line -> approach, reposition and roll < 0.8 -> flank_cover,
//   else flank (Flank units always try to move first); Retreat: mode.
// The move (0x515130) is tried first; the unit fires when it did not start moving.
AIAttackMove aiAttackMove(AITactic tactic, float weapon_range, float dist, bool in_range,
						  bool can_hit, int chance, bool reposition, float roll);
// 0x515130: step length of an attack move in tiles (< 0: no move). Back-off modes 10 tiles,
// else min(10, dist - 5).
inline float aiAttackStepTiles(AIAttackMove m, float dist) {
	if(m == AIAttackMove::retreat || m == AIAttackMove::back_off)
		return 10.0f;
	return dist - 5.0f >= 10.0f ? 10.0f : dist - 5.0f;
}
// Cover spot picker 0x515990 (BaseAI "Use Cover", attack moves with dist > 10 tiles): among the
// blocking objects in the search box, one qualifies when its top is >= the unit's feet + 0.3
// (mode 7: + 20), its centre is >= 11 tiles from the target (16 for retreat), its distance to
// the target differs from the unit's by >= 3 tiles, and (approach modes) it is not farther from
// the unit than the target / (back-off modes) it is farther from the target than the unit.
// Retail bug A3: the back-off test compared the cover's distance to the unit (cover at least as
// far from the unit as the target is); fixed: its distance to the target. The nearest qualifying object wins; the
// spot is its side facing away from the target, pushed out by a quarter of the unit's size.
// All values in retail tiles, y up. Returns false when nothing qualifies.
struct AICoverBox {
	float min[3], max[3];
};
bool aiPickCoverSpot(const float unit_pos[3], float unit_size, const float target_pos[3],
					 AIAttackMove mode, const AICoverBox *boxes, int count, float out[3]);
// BaseAI 0x5192e0, a unit whose attack failed with check flags != 0 (A4: its four "Flee" bumps
// now bump MoveFlee). It becomes cornered (+0x239) when it repeated the same move at least 3
// times (+0x22d, 0x525b00), is not repositioning (+0x21a), is hurt (vfunc 0x300 != 0), took
// damage within the last 30 s and the target is out of range (0x10) or too close (0x400).
bool aiCorneredStarts(int move_repeats, bool reposition, float damage_fraction,
					  double since_damage, int flags);
// After the target update: no target and hurt less than 2 s ago (or never): flee; hurt more
// than 30 s ago: no longer cornered; else go on (prone, wait, cover or flee).
enum class AICornered { flee, calm, go_on };
AICornered aiCorneredStep(bool has_target, double since_damage);
// MoveFlee (controller vfunc 0x264 = 0x52d790): flee 30 tiles straight away from the nearest
// threat, if one is within sqrt(70000) tiles; otherwise there is nothing to flee from.
constexpr float ai_flee_distance_tiles = 30.0f, ai_flee_threat_range_sq = 70000.0f;
// MoveFlee execute (0x51b7c0): fleeing ends when the last threat is > 30 s old and the target
// is more than sqrt(5000) tiles away.
constexpr float ai_flee_calm_seconds = 30.0f, ai_flee_safe_dist_sq = 5000.0f;
// Unit hit by an unseen attacker (0x518710): run 20 tiles along a random axis (front / back /
// right / left), or 10 tiles if that fails.
constexpr float ai_dodge_tiles = 20.0f, ai_dodge_short_tiles = 10.0f;
// MiscInvestigate execute (0x51d910): give up when the investigated corpse is more than
// weight * 50 tiles away or a target with threat > 0.2 appears.
constexpr float ai_investigate_range_per_weight = 50.0f;
// MoveWander wait between moves (controller vfunc 0x23c = 0x52b5b0): Stationary units wait a
// random 10..30 s (x 0.1 with "Rand Move"), other move types 20 - 2 * Mobility s (or the
// waypoint's Pause Time).
float aiWanderWaitSeconds(bool stationary, int mobility, bool rand_move, float roll);
// Stationary (0x52bc40): a unit within sqrt(2) tiles of its home spot stays; otherwise it walks
// back.
constexpr float ai_stationary_home_sq = 2.0f;
// Sleeping units (BaseAI +0x1db, 0x512ec8 / 0x51fb1e): perception is a 3-tile sphere around the
// unit and the unit acts only once its top demeanour weight is above 0.5 (then it wakes up).
constexpr float ai_sleeping_sight_tiles = 3.0f;
// Controller event log (0x52e270 / 0x52d6b0): the Attack floor holds while the controller's
// latest tookDamage / seeTarget / hearCombat event from a living source is no older than
// (Aggression - P + 10) * 1.5 s. Retail bug A10: with no such event 0x52d6b0 returns 1 and the
// floor was held for good; fixed: no event, no floor (nothing to keep attacking for).
inline bool aiAttackFloorActive(bool has_event, double since_event, int aggression,
								int move_priority) {
	return has_event && since_event <= double(aiAttackFloorSeconds(aggression, move_priority));
}

// ---------------------------------------------------------------------------
// Retail Controller move types (BOS.exe controller_types.cpp, ai11)
// ---------------------------------------------------------------------------
// Controller vfunc 0x248 (0x52bc40) for Waypoints / RandomWaypoints / Follow: v = the destination
// minus the point of the unit nearest to it (retail tiles, y up). |v.y| > 1: go to the
// destination, weight Mobility * 0.1. Otherwise a leg of >= 5 tiles of a unit with Mobility < 9
// is cut short: the unit goes Mobility / 9 of the way (when its box overlaps its Working Zone,
// 0x4ffdd0; "Anywhere" = the whole map) and the weight is Mobility * 0.1. Else the whole way
// with weight 1.
struct AIWanderStep {
	float weight;
	float fraction; // part of v to walk, measured from the unit's position; 1: the destination
};
AIWanderStep aiControllerStep(const float v[3], int mobility, bool in_working_zone);
// 0x5322d0: arrival radius around the current waypoint: a third of the leg from the previous
// waypoint (5 tiles if it has no successors), clamped to 2..6 tiles. Routes of fewer than 2
// nodes: 2 tiles; Follow: a third of the Working Zone's width + depth (whole map: 6).
inline float aiWaypointArrivalRadius(float leg_tiles) {
	float r = leg_tiles * (1.0f / 3.0f);
	if(r >= 6.0f)
		r = 6.0f;
	return r < 2.0f ? 2.0f : r;
}
// MoveWander start (0x51c486..0x51c500): the unit runs when the controller weight is above 7
// (Follow / Group Move units that fell behind: 10), when the Controller's Move Type Priority is
// above 8 or in turn-based mode; else it walks.
inline bool aiWanderRuns(float weight, int move_priority, bool turn_based) {
	return weight > 7.0f || move_priority > 8 || turn_based;
}
// Controller vfunc 0x23c (0x52b5b0): MoveWander wait. Stationary: random 10..30 s (x 0.1 with
// "Rand Move"); other types: the current waypoint's Pause Time, or 20 - 2 * Mobility s if it
// has none.
float aiWanderWaitSeconds(bool stationary, int mobility, bool rand_move, float roll, float pause);
// Controller vfunc 0x274 (0x52b920): a Stationary unit whose Move Type Priority is above 8 never
// moves.
inline bool aiControllerCanMove(bool stationary, int move_priority) {
	return !(move_priority > 8 && stationary);
}
// The rest of 0x52b920: with Never Leave Zone (+0x263) set and a Working Zone other than
// "Anywhere", a destination outside the zone box (min <= p < max on every axis; zones loaded
// from the map are inclusive, zone +0x29 = 1) is refused. MoveFlee (0x51b6c9) and 0x526496
// pass "ignore the zone".
bool aiZoneAllowsMove(bool never_leave, bool ignore_zone, bool has_zone, const float zone_min[3],
					  const float zone_max[3], const float dest[3]);
// 0x532b40: next waypoint of Waypoints routes: a random entry of the current node's Next
// Waypoint List (-1 if empty: the route ends); roll in [0, 1).
int aiNextWaypoint(const int *next_list, int count, float roll);
// Group Move / Follow formation slot (0x5326e0): 1.5 tiles behind the leader's destination;
// follower n > 0 stands n tiles to the right (n even) or n + 1 tiles to the left (n odd).
constexpr float ai_formation_back_tiles = 1.5f;
// Waypoint Open / Close Door: 0x5251c0 queries a sphere of 3 tiles around the unit (0x80a6ec)
constexpr float ai_waypoint_door_radius_tiles = 3.0f;
// Retail bug A22 fix: a door the waypoint Action can use: Open Door a closed, unlocked one,
// Close Door an open one (retail took the first door found, whatever its state)
inline bool aiWaypointDoorUsable(bool close_action, bool opened, bool locked) {
	return close_action ? opened : !opened && !locked;
}
inline float aiFormationSide(int slot) {
	if(slot <= 0)
		return 0.0f;
	return slot % 2 == 0 ? float(slot) : -float(slot + 1);
}

// Target evaluation (0x5203c0 -> 0x520620 -> 0x5206f0): every candidate (the current target,
// the controller's nearest threat and the unit's known enemies) gets
//   score = threat_record * 0.1 / 3 + (1 - dist / 30) * 0.5 + (0.5 - alignment * 0.05)
//           (+ 10 if it carries the controller's "Kill Unit" tag)
// for hostile alignments (< 0; else 0), x 0.25 if the unit cannot see it. The best score > 0 is
// the target and the unit's threat value (BaseAI +0x205). threat_record: the controller's
// threat list value of the target (1 for the first event, + 0.1 for each further one up to
// 1.5, 0x531b10), 1 when the list has none (0x52d660: 0.1).
// Target update 0x5203c0: with +0x21b set, rand >= 0.5 and the Attack floor down (controller vfunc
// 0x258 = 0x52d6b0) the unit skips its current target and nearest threat and drops its target
// BaseAI 0x520ac0 (every 2 s of game time): weapon and fire-mode evaluation
constexpr double ai_weapon_eval_seconds = 2.0;
// Hand swap (actor vfunc 0x53c): the active weapon cannot attack and the other one can; or the
// active one reaches less than 5 tiles and the other can attack: swap if it reaches farther
// than 5 tiles, else with 30 %
// ai17: 0x520ac0 step B evaluates the other hand's attack item (actor vfunc 0x54c(0x548()) =
// 0x5581a0): an empty Hand1 is the natural punch (+0xf9e), an empty Hand2 the natural kick
// (+0xfa6, e.g. the deathclaw gore); the step is skipped only when that handle is empty (no
// natural weapon: FreeFT's units without a kick proto).
// Retail bug A17: so a unit holding a melee weapon swapped to the empty other hand's kick with
// 30 % per evaluation, and back; fixed: an empty other hand's natural attack is a candidate
// only when the active hand holds no weapon (natural against natural, e.g. the deathclaw's
// claw and gore); a unit holding a weapon keeps it.
inline bool aiOtherHandHasAttackItem(bool other_holds_item, int other_hand, bool has_kick,
									 bool active_holds_weapon = false) {
	return other_holds_item || (!active_holds_weapon && (other_hand == 0 || has_kick));
}
bool aiSwapsHands(bool active_usable, bool other_usable, float active_range_tiles,
				  float other_range_tiles, float rand01);
// 0x520ac0 step C: the backpack weapon with the best hit chance (0..100) is equipped when it
// beats the active weapon's chance (retail bug A11: retail equipped it only if it reached
// farther; fixed)
inline bool aiEquipsBackpackWeapon(float best_chance, float active_chance) {
	return best_chance > active_chance;
}
// Cyborg General (actor vfunc 0x13c): the fire mode cycles once the ammo total moved by at least
// (rand < 0.1 ? 0 : 1) - trunc(r * r * -3)
int aiGeneralModeThreshold(float rand_a, float rand_b);
// Burst friendly-fire sum term of one entity in the burst area: relation (-10..10, 0 skipped)
// times -0.1 times its hit chance (0..95); a negative sum switches to the fewest-rounds mode
float aiBurstFireTerm(int relation, int hit_chance);
// Hit chance 0x520ac0 adds for one living unit of the burst area (0x521b4b..0x521e10), by the
// mode's "Spread (Arc)": "Spray" -> 0x619610 for everyone (close friends skipped, capped at 70);
// "Radius" (weapon vfunc 0x6ac > 0), or "Burst" and the unit is the target -> 0x615e80 (full);
// anything else (Burst bystanders, Cone and Radial, the target included) -> 0x617b90 (bystander)
enum class AiFireChance { full, bystander, spray };
AiFireChance aiFireChanceKind(bool spray, bool burst, bool radius, bool is_target);
// 0x5224c0 ground scan: a cube of +-r tiles around the unit's position, r = (box x size + box z
// size) / 16 + 2 (sizes in FreeFT units = retail cells, 4 per tile)
inline float aiGroundWeaponRadiusTiles(float size_x, float size_z) {
	return (size_x + size_z) * 0.25f * 0.25f + 1.0f + 1.0f;
}
bool aiTargetUpdateDropsTarget(bool flag_21b, float rand01, bool attack_floor);
float aiTargetScore(float dist_tiles, int alignment, float threat_record, bool kill_unit_tag,
					bool visible);
inline float aiThreatRecordValue(int events) {
	if(events <= 0)
		return 1.0f;
	float v = 1.0f;
	for(int n = 1; n < events && v < 1.5f; n++)
		v += 0.1f;
	return v < 1.5f ? v : 1.5f;
}
// Threat value above which Investigate / EatCorpse stop (0x51d983 / 0x51cfa3)
constexpr float ai_investigate_threat_stop = 0.2f;
// Investigate after the arrival animation (0x51dd23..0x51de82): the unit walks 10 tiles from
// where it stands towards the corpse's last attacker (the direction stored when it was hit,
// actor +0x1092).
constexpr float ai_investigate_step_tiles = 10.0f;
// Attack execute (0x51ad7e): a unit hurt past half its HP uses its best healing item with 30 %
// (actor vfunc 0x300 > 0.5, rand < 0.3, vfunc 0x304)
inline bool aiAttackHeals(float hp, float max_hp, float roll) {
	float damage = 1.0f - hp / (max_hp > 0.0f ? max_hp : 1.0f);
	return damage > 0.5f && roll < 0.3f;
}
// Attack hold-fire gate (0x51aeb4): a unit that was moving, has no line of fire (validator flag
// 0x01) and under 10 % to hit holds its fire for 1.5 s unless its Tactic is Advance.
inline bool aiAttackHoldsFire(bool was_moving, bool line_of_fire, int chance, AITactic tactic) {
	return was_moving && !line_of_fire && chance < 10 && tactic != AITactic::advance;
}
constexpr float ai_hold_fire_seconds = 1.5f;

// Retail radiation level (0x57ba60): 0 < 100, 1 < 200, 2 < 400, 3 < 600, 4 < 1000, 5 >= 1000
int retailRadiationLevel(int rads);
// Stat modifiers of a radiation level (0x57bb50, table 0x8a9110): SPECIAL deltas and healRate.
// Retail bug S6: retail never applied the table's 7th column, Luck (-5 / -15 / -20 at levels
// 3..5); fixed: special[6] is that column.
struct RetailRadiationPenalty {
	int special[7];
	int heal_rate;
};
RetailRadiationPenalty retailRadiationPenalty(int level);

// Retail "Player Priority - Aggression" (0..10, default 10): MoveFlee is blocked while the damage
// fraction 1 - hp/max_hp is below aggression * 0.1 (0x51b3ea, 0x518cc3).
inline bool aiFleeAllowedByAggression(int aggression, float hp, float max_hp) {
	float damage = 1.0f - hp / (max_hp > 0.0f ? max_hp : 1.0f);
	return !(float(aggression) * 0.1f > damage);
}

// --- ai15: attack check 0x610d20, SentryAI hand swap 0x53fc80, AI reaction fire 0x518ec0 ------

// Flags of the attack check 0x610d20 (attacker, target, aim point, weapon = the active item of
// actor vfunc 0x4c8; empty Hand1 = punch +0xf9e, empty Hand2 = kick +0xfa6, 0x5581a0). They are
// bytes 3-4 of its 5-byte result (byte 0: the hit chance of 0x615e80 / 0x617b90 / 0x619610,
// which add flag 0x10 for a target outside the fire cone). CombatResultMessage (0x624cf0) shows
// the combat.txt key of the lowest set flag. Retail bug U2: the exe keys for 0x04 / 0x100 /
// 0x200 / 0x400 ("CombatBadWeapon", "CombatBadStats", "CombatTooInjured", "CombatTooClose")
// are not in combat.txt; fixed: the CombatFail* keys combat.txt has for them
// (CombatFailBadWeapon = "Not a weapon, or valid weapon mode.", CombatFailBadStats, ...).
enum RetailAttackFlag : int {
	attack_blocked = 0x001,		 // something on the line of fire (0x6e73e0 / 0x519a10)
	attack_target_dead = 0x002,	 // CombatFailIsDead
	attack_bad_weapon = 0x004,	 // retailAttackBadWeapon
	attack_bad_ammo = 0x008,	 // weapon vfunc 0x68c (retailWeaponHasAmmo) false
	attack_bad_range = 0x010,	 // weapon max range (0x6e0) < distance (0x61bbc0)
	attack_bad_target = 0x020,	 // CombatFailBadTarget
	attack_bad_sequence = 0x040, // animation state (actor vfuncs 0x378 / 0x37c)
	attack_bad_ap = 0x080,		 // AP (0x5a0) < the mode's AP cost (0x698)
	attack_bad_stats = 0x100,	 // CombatFailBadStats (not set by 0x610d20)
	attack_too_injured = 0x200,	 // arms (0x434 / 0x438) or 0x450
	attack_too_close = 0x400,	 // minimum range (0x6e4) > distance
};
// Flag 0x04 (0x6111d7..0x61123d): the item is not a weapon (vfunc 0xbc), its current mode is
// not enabled (mode +4 = "Enable this mode", vfunc 0x674), or CanUseItem (actor vfunc 0x570)
// rejects it.
inline bool retailAttackBadWeapon(bool is_weapon, bool mode_enabled, bool can_use) {
	return !is_weapon || !mode_enabled || !can_use;
}
// Weapon vfunc 0x68c = 0x5da320 (flag 0x08 when false): the current mode is enabled and uses no
// ammo (Ammo Usage < 1) or the magazine holds at least one round (not a whole burst).
inline bool retailWeaponHasAmmo(bool mode_enabled, int ammo_usage, int loaded) {
	return mode_enabled && (ammo_usage < 1 || loaded > 0);
}
// 0x624cf0: the exe key of the lowest set flag; nullptr for none
const char *retailAttackFlagKey(int flags);

// ai16: every flag of 0x610d20 from the unit / target state, in one place (as retail does):
//   0x01 the line trace (0x6e73e0 / 0x519a10) hit something before the target;
//   0x02 the target is not alive (0x480) or has an empty box (+0x61..+0x6d);
//   0x04 retailAttackBadWeapon (not a weapon, mode not enabled, CanUseItem fails);
//   0x08 weapon vfunc 0x68c false (retailWeaponHasAmmo);
//   0x10 weapon max range (0x6e0) < the distance (0x61bbc0);
//   0x20 the target is the attacker, its weapon, or the unit at attacker+0x193;
//   0x40 the attacker climbs (0x378 = 0x541cf0: Climbup / Climbdown / Climb), or param_7 is 0
//        and it is not in a ready sequence (0x37c = 0x541d80: none, Fidget, Armed, Breathe,
//        Walk, Run, Burrowed); 0x6115f0 (AI, sentry, hit chance) passes param_7 = 1;
//   0x80 AP (actor vfunc 0x5a0, +0x289) < the mode's AP cost (weapon vfunc 0x698);
//   0x200 both arms crippled (0x434(0) / 0x438(0): Rabid hides them) or knocked out (0x450 =
//        +0xfbb, set with the Fallforward knock-out and its timer +0xfbc);
//   0x400 the distance < the minimum range (0x6e4).
// Flags 0x08 / 0x10 / 0x80 / 0x400 need an enabled mode (the caller leaves them false).
struct RetailAttackState {
	bool line_blocked = false;
	bool target_alive = true;
	bool is_weapon = true, mode_enabled = true, can_use = true;
	bool has_ammo = true, out_of_range = false, too_close = false;
	bool target_is_self = false;
	// ai17: the target is the vehicle the attacker rides (attacker+0x193, set for each
	// passenger by 0x4f5a10; FreeFT: SinglePlayerMode::vehicleTargetOf)
	bool target_is_own_vehicle = false;
	bool climbing = false, ready = true, skip_ready = true;
	bool ap_short = false;
	bool arms_crippled = false, knocked_out = false;
};
int retailAttackCheckFlags(const RetailAttackState &);

// SentryAI (vtable 0x80b870, think = vfunc 0x68 = 0x53df00; the per-character sentry) weapon
// check 0x53fed0: CanUseItem (0x570) on the active item fails -> not ready. Else the attack
// check 0x6115f0 against the sentry target: flag 0x40 -> not ready; flag 0x08 -> a compatible
// ammo stack is looked for (weapon vfuncs 0x64c / 0x648, 0x6d4): none -> not ready, else the
// reload (actor vfunc 0x4d4) is ordered and the weapon counts as ready; any other flag (range,
// line of fire, ...) does not matter here.
bool retailSentryWeaponReady(bool can_use, int attack_flags, bool reload_found);
// 0x53fc80, run by the sentry think before every shot: when the active weapon is not ready, a
// unit whose turn it is (actor vfunc 0x7fc = 0x570be0; always true in real time) with Hand1
// active (+0x1029 == 0, vfunc 0x544) and a weapon in it (item vfunc 0xbc) swaps hands (vfunc
// 0x53c = 0x557ef0: no AP, no animation) and checks again; if the Hand2 weapon is not ready
// either it swaps back and the sentry does nothing this think (0). With Hand2 active or no
// weapon in Hand1 there is no swap and the think goes on (the attack is then refused).
enum class RetailHandSwap { keep, swap, swap_back };
RetailHandSwap retailSentryHandSwap(bool active_ready, bool own_turn, int active_hand,
									bool active_is_weapon, bool other_ready);

// --- ai16: SentryAI target search 0x53f480, think 0x53df00, aimed shot (item vfunc 0x684) ---

// SentryAI mode (+0x1ad, vfuncs 0x2c8 / 0x2cc): 0 Off, 1 Defensive, 2 Aggressive
// (53edd0 / 53ee40 test 0 / 1 with the unit's reaction-fire flag +0xfe8 (vfunc 0x80c) clear).
// A candidate of the search. `dist_sq`: squared centre distance (the general search);
// `gap`: centre distance minus 0.25 * (sum of both boxes' x + z extents), at least 0.001
// (the attackers list).
struct RetailSentryUnit {
	int id = -1;
	bool alive = true;		   // vfunc 0x480
	bool visible = true;	   // 0x5e31e0: the unit sees it (0x553790)
	bool hidden_turret = false; // PopupTurret (vfunc 0x140) not popped up (0x7d8 = +0x1e1 clear)
	// retail bug A15 fix: the think's range / threshold gate (retailSentryShot) would pass it
	bool ready = true;
	float dist_sq = 0.0f, gap = 0.0f;
};
struct RetailSentrySearch {
	int target = -1;	// id of the new target (+0x1b9); -1: none
	bool found = false; // 0x53f480's result (false: the think stops)
	bool alert = false; // Defensive saw an enemy (no attacker): GUI notice (0x2b9 vfunc 8)
};
// 0x53f480 (run by the think every 0.5 s): (1) the commanded target (+0x1bd, set by a real-
// time attack order 0x546760 -> vfunc 0x2e0; cleared by 0x2c4 when a hostile hits the unit)
// if alive and seen; (2) Off: nothing; (3) Defensive: the nearest (gap) living, seen unit of
// the attackers list (+0x1c5); (4) the nearest (centre) seen, not hidden enemy of the general
// search (0x4e3fd0: living units of teams hostile to the unit's, alignment < 0, within 100
// retail units); Defensive then only raises the alert and keeps no target.
// Retail bug A15: retail took the nearest unit even when it was out of range or under the
// accuracy threshold, so the think shot nothing while another enemy was in reach; fixed: (3)
// and (4) take the nearest unit that passes the think's gate (`ready`), the nearest one only
// when none does.
RetailSentrySearch retailSentrySearch(int mode, bool armed, int commanded, bool commanded_ok,
									  const std::vector<RetailSentryUnit> &attackers,
									  const std::vector<RetailSentryUnit> &enemies);
// Radius of the general search (0x53f8a0: 100.0 around the unit) in retail units
constexpr float retail_sentry_search_radius = 100.0f;
// Attackers list (vfunc 0x2e4 = 0x53ef80, called by the damage code 0x54c5b3 for a hostile
// (0x5e6a90) source): each entry that is dead or whose gap exceeds min(range^2, 1600)^0.5
// (the active weapon's max range, 0x6e0; 40 retail units at most) is dropped, then the
// attacker is appended unless already listed.
float retailSentryAttackerKeepRange(float weapon_range);
// SentryAI think 0x53df00 after the target is found (0x6115f0 flags, chance = byte 0):
// out of range (0x10): nothing unless it is the commanded target; in range with no living
// commanded target: nothing below the threshold (+0x1b1, 33 at 0x53de60). A weapon reaching
// under 3 retail units (0x6e0) drops the range flag; the commanded target counts as chance
// 100 and, with a weapon under 5 units, is walked up to (every 1 s) while the gap exceeds the
// range. Then: no flag at all and chance >= threshold -> fire (vfunc 0x4a0), else the unit
// only turns to face the target (its turn: always in real time). `range` / `gap` in retail
// units.
// Retail bug A19: 0x53f480 kept the commanded target only while the unit saw it, so a commanded
// target out of sight was never walked up to (an Off sentry then did nothing); fixed: the search
// keeps a living commanded target seen or not, and the think walks up to it (pursue) while the
// unit does not see it (`commanded_seen`).
enum class RetailSentryShot { none, pursue, fire, face };
RetailSentryShot retailSentryShot(int flags, int chance, int threshold, bool is_commanded,
								  bool commanded_alive, float range, float gap,
								  bool commanded_seen = true);
constexpr int retail_sentry_default_threshold = 33;
// ai17: SentryAI timers (seconds of game time). The think 0x53df00 runs when +0x171 is due:
// it sets the next one 0.15 s ahead (0x8031c8), and 0.075 s (0x80c0a8) once a target passed
// the range / threshold gate; the search 0x53f480 runs only when +0x1a9 is due (then 0.5 s
// ahead, 0x7fd93c), otherwise the last target (+0x1b9) is kept while it is alive (0x480); the
// walk-up to a commanded melee target (0x53e58d: actor vfunc 0x464 = 0x55d660 to the target's
// position, running with the unit's run flag +0x102e = vfunc 0x818) repeats every 1 s (+0x1a5).
// Being hit by a hostile (vfunc 0x2e4 = 0x53ef80) and a new commanded target (0x2e0 =
// 0x53ef20) clear the targets (0x2c4 = 0x53edb0: +0x1b9 and the commanded +0x1bd) and make the
// next think due at once.
constexpr double retail_sentry_think_seconds = 0.15;
constexpr double retail_sentry_engaged_think_seconds = 0.075;
constexpr double retail_sentry_search_seconds = 0.5;
constexpr double retail_sentry_pursue_seconds = 1.0;
// ai17: a turret is a candidate of the general search unless it is a popup turret (actor
// vfunc 0x140 = 0x56ca50) that is not up: +0x1e1 (vfunc 0x7d8 = 0x57e370) is set when the
// pop-up starts and cleared when the pop-down starts (0x57d5a0 / 0x57d792 -> 0x57d820), so a
// turret rising counts as up and one going down as hidden.
inline bool retailSentryTurretHidden(bool popup_turret, bool up_or_rising) {
	return popup_turret && !up_or_rising;
}
// Item vfunc 0x684 (Weapon 0x5da170) "aimed shot": the owner lacks Fast Shot (attribs +0x12a =
// actor+0xd77, trait 7), the weapon's aimed toggle (+0xd31, set by vfunc 0x67c = 0x5da110 only
// when the current mode Can Call Shot) is on and the current mode (0x674) Can Call Shot
// (mode +0x2d). Base items: false.
inline bool retailWeaponAimedShot(bool fast_shot, bool aimed_on, bool mode_can_call_shot) {
	return !fast_shot && aimed_on && mode_can_call_shot;
}
// SentryAI +0x1b5: the aim location of sentry shots (0x8a8da0 table: 1 Torso .. 8 Right Leg),
// 1 at 0x53de60, the commanded one by 0x2e0. 0x53fc80 sets it to Torso when the weapon aims and
// it is 0; the think fires with it when 0x684 holds, else with 0 (not aimed).
inline int retailSentryAimLocation(bool aimed, int location) {
	return aimed ? (location == 0 ? 1 : location) : 0;
}

// BaseAI reaction fire (turn-based). The turn end 0x513490 arms the unit (actor +0xfe8, vfunc
// 0x808(1)) when BaseAI vfunc 0x2c0 (0x514b00: +0x201 > 0.5) holds and the unit has AP left.
// Retail bug A1: 0x513490 and 0x518ec0 call vfunc 0x5a4 (0x56ff70: AP / max AP) where the BaseAI
// think's own "AP left" test (0x512d6f) calls its neighbour 0x5a0 (0x56ff60: AP +0x289), both
// against 1.0 (0x7fc564). The TB turn start (0x570260) sets AP to max AP, so retail armed only
// with AP above the maximum: practically never. Fixed: the AP itself, > 1.0 arms, < 1.0 disarms.
// BaseAI +0x201 = the weight (priority) of the demeanour 0x51e520 last picked (the sorted
// list's top entry, +0x1b9 [3]); also read by 0x51e520 (TB and > 0.6: vfunc 0x598(-1)) and
// 0x51fa40 (>= 6.5). vfunc 0x2c0 = 0x514b00: weight > 0.5.
inline bool aiReactionFireReady(float demeanour_weight) { return demeanour_weight > 0.5f; }
inline bool aiReactionFireArms(bool attack_ready, float ap) { return attack_ready && ap > 1.0f; }
// 0x518ec0, the BaseAI think (0x512b24 -> 0x512c18) while it is not the unit's turn: an armed
// unit with AP below 1.0 is disarmed (A1 fixed, as above). Otherwise the active item must be a weapon
// (vfunc 0xbc) with ammo (0x68c) that CanUseItem (0x570) accepts, the target update (0x5203c0)
// must find a living (0x480), hostile (0x5e31e0) target and the attack check (0x6115f0) must
// report no flag at all; then 0x522b30 picks the mode and the unit attacks (vfunc 0x4a0 =
// 0x54a980).
// Attack execute 0x519d50 with the flags of its attack check (0x6115f0): fire needs no flag
// but the AP one (retail bug A13: retail's AP flag 0x80 hid the others, and a weapon reaching
// 5+ tiles kept "fire" with a flag set; fixed: any other flag moves the unit up instead); too
// close (0x400) backs off like the reposition back-off; the Tactic part reads flag 0x10.
// aiAttackMove(in_range) is this with only flag 0x10.
AIAttackMove aiAttackMoveFlags(AITactic tactic, float weapon_range, float dist, int flags,
							   bool can_hit, int chance, bool reposition, float roll);
// fin28: 0x54dc40, Twitch Gamer (perk 98, +0xf22): the world-RNG draw (rand15) * 3.0518e-5
// (0x808bb0) below 0.02 (0x7fd940), outside MP, keeps overwatch armed and makes the attack free
inline bool retailTwitchGamerKeeps(float rand15) { return rand15 * 3.0518e-5f < 0.02f; }
enum class AiReactionFire { disarm, hold, fire };
AiReactionFire aiReactionFireStep(float ap, bool is_weapon, bool has_ammo, bool can_use,
								  bool target_ok, int attack_flags);


// fin20: a player's attack command out of reach (BOS.exe 0x546760): only a weapon whose mode
// "Maximum Range" (mode +0x15, retail tiles; registered with default 1.0 at 0x5d875f, which
// every melee / unarmed mode keeps) lies in (0.5, 3.0) first moves to the target
bool retailCommandApproaches(float mode_range_tiles);

// fin21: the run bit of a click command (BOS.exe 0x49c730 -> 0x499d60 attack / 0x631610 move).
// The click flags' Shift bit (1; the keys.cfg modifier mask: 1/2/4 shift, 8/0x10/0x20 ctrl,
// 0x40/0x80/0x100 alt) becomes bit 0x800, which the RUN MODE option "Always Run" (2) inverts
// (0x49ca7e). With the bit still clear, "Smart Run" (1) runs a standing unit (actor vfunc
// 0x3a4) that is not concealed (0x3b8, sneaking), or is concealed with Silent Running (perk
// block 0x57c + 0x181). So Shift runs under Always Walk / Smart Run and walks under Always Run.
bool retailCommandRun(int run_mode, bool shift, bool standing, bool sneaking, bool silent_running);

// fin22: the share of a TB / ITB move walked with `ap` (0x55ba20): every step stops the move
// when AP minus the step would drop below the reserve +0x102f (if > 0), else pays it and stops
// at 0 AP. The reserve is set by an Alt-click move (0x49c730 flag 0x40 -> 0x631610 +0x17 bit 2
// -> 0x546100: the active weapon mode's AP, item vfunc 0x698). 1 = the whole move.
float retailMoveWalkFraction(float ap, float move_cost, float reserve);

// fin23: retail adds AP with 0x56fcf0 (actor vfunc 0x598): the sum is capped at the maximum,
// and anything below 0.05 becomes 0.
float retailAddAP(float ap, float delta, float max_ap);

// fin23: one step of a TB / ITB move (0x55ba20, run every frame of the walk): the step costs
// dist / ((AP stat * 0.2 + 1) * stance factor) AP (FreeFT: movementAPCost of the distance).
// If the reserve +0x102f is above 0 and AP - cost < reserve, the move stops before the step
// (0x55cf90(1) also clears the reserve). Else the step is paid (retailAddAP); at AP <= 0 the
// move stops, and the frame's motion is not applied. CTB / real time: no charge, no stop.
struct RetailMoveStep {
	bool walk = true; // false: the move stops here, without this step's motion
	float ap = 0.0f;  // the AP after the step
};
RetailMoveStep retailMoveStep(float ap, float max_ap, float step_cost, float reserve);
// mp29: the AP of a step of `tiles` (0x55ba20, SP and MP alike): the stance's AP per tile
// (0 stand, 1 crouch, 2 prone), the climbing factor on a ladder before any stance, Tunnel Rat
// walks prone at the standing rate, Bonus Move: 20 % further per AP per rank
float retailMoveStepCost(float tiles, int stance, bool climb, bool tunnel_rat, int bonus_move);
// mp29: the overwatch command (dispatcher 0x576819) arms only with AP / max AP (vfunc 0x5a4)
// at 1.0 (log_overwatchRequiresAP otherwise)
bool retailOverwatchArms(float ap, float max_ap);
// mp30: one unit's share of a turn group's key (0x50b160: the mean over the group's units of
// current PE (stats block +0xd) x AP / max AP (vfunc 0x5a4))
float retailTurnGroupUnitKey(int perception, float ap, float max_ap);
// mp30: the order the turn groups play in (0x510a90 at TB start, 0x510310 at each round's end):
// highest key first, equal keys in their previous order (MSVC std::sort below 17 groups is an
// insertion sort, which keeps them; above, its introsort part does not, FreeFT keeps them too)
std::vector<int> retailTurnGroupOrder(const float *keys, int count);
// mp30: the leftover AP a unit keeps as AC when its turn ends (0x814 = 0x57d910: +0x95d =
// ftol(AP), truncated; cleared by 0x810 when its group's next turn starts)
int retailLeftoverApAC(float ap);

// fin25: the TB / ITB move cursor's AP number (WGameWorld 0x4a2840 -> 0x4a2b70 -> actor vfunc
// 0x458 = 0x55aff0). 0x55aff0 builds a path to the cursor point and prices its whole length
// with ONE factor picked from the unit's state now: climbing (0x378, Climbup / Climbdown /
// Climb) 1.0, Crouch 0.85, Prone 0.65, else 1.5 (no run factor; doubled while prone when
// +0xebe is set): cost = length / ((stat +0xda6 * 0.2 + 1) * f) + 0.01. No Alt reserve is
// counted. It returns -1 when cost > AP (no number; the cursor's +0x1d9 "reachable" flag is
// cleared) or there is no path, else int(AP) - int(AP - cost): the whole AP the move uses up
// (the number is drawn when > 0). Retail bug U4 (one factor for the whole path) is fixed:
// `move_cost` is the path's AP as the move pays it, its ladder climbs (Path::climbLength) at
// the climb rate and the rest at the stance rate (Controller cursor code). fin26: `has_path`
// false (no path to the point) gives -1 whatever the cost, where FreeFT showed the straight line's.
int retailMoveCursorAP(float ap, float move_cost, bool has_path = true);

// fin26: the reaction delay before a new command runs (actor dispatcher 0x5747e0, label
// 0x57669f, after commands 0 move, 2 attack, 3 pick up, 4 use, 8 / 9 / 10 stances (8 / 9 only
// when the stance is allowed), 0x16, 0x17). When no delay is pending (+0x104b <= 0):
//   r = draw(0, (15 - maxAP) * 0.04 + 0.1)   (0x80a724, 0x7ff0c8; maxAP = int stat +0xcae)
// with the world's RNG (0x505b00 -> 0x7084b0: x = x * 0x343fd + 0x269ec3, rand15 = x >> 16 &
// 0x7fff, draw = min + (max - min) * rand15 * 3.0518e-5 (0x808bb0)). r > 0.07 (world+0x2c1, the
// constant world frame) sets +0x104b = world time + r; otherwise the queue's first command runs
// at once (0x545a80). A pending delay is not rolled again: the new command waits for it. The
// actor's frame update (0x56c63a) runs the queue's first command when the time is past +0x104b;
// a finished command never starts the next one while a delay is pending (0x542feb). Stop
// (command 1) and the inventory commands (5 drop, 6 equip, 7 unequip) run at once and leave a
// pending delay as it is. Returns the delay in seconds, 0 = at once.
constexpr float retail_world_frame_seconds = 0.07f; // world+0x2c1 (set to 0x3d8f5c29 at 0x504701)
float retailCommandDelayMax(int max_ap);
float retailCommandDelay(int max_ap, int rand15);
// One step of the retail LCG (0x7084b0): returns rand15 (0 .. 32767)
int retailRand15(unsigned &state);

}
