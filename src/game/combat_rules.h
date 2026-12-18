// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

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

// FreeFT aim zones: 0 Torso, 1 Head, 2 Eyes, 3 Arms, 4 Legs, 5 Groin.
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
};

// Retail cap: "No attack can have more than a 95% chance of success" (Manual p.30).
constexpr int max_hit_chance = 95;

// Retail measured range terms (retail_lab/FINDINGS.md §4/8), in percentage points.
// Distance is in FreeFT world units (Euclidean, converted to retail tiles internally).
// Close bonus: max(0, 34.67 - 7.67*d). Independent of PE / range class.
float retailCloseBonus(float distance);
// Range penalty: max(0, 6*d - 8*PE - 4) for Short (measured); other classes see the .cpp.
float retailRangePenalty(float distance, int perception, RetailRangeClass range_class);
// penalty - close bonus (> 0 lowers the chance, < 0 raises it).
float retailRangeModifier(float distance, int perception, RetailRangeClass range_class);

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
// AP per retail tile moved: standing walk or run 2/3, crouched 20/17. Prone crawl is NOT
// measured yet (TODO(retail_lab)); the crouched rate is used. AP stay fractional (retail
// stores AP as a float and the LED bar shows floor(AP)).
float retailMoveAPPerTile(int stance /*0 stand, 1 crouch, 2 prone*/);
// AP to change stance: 2 per step (stand<->crouch<->prone), so prone->stand costs 4.
int retailStanceChangeAP(int from_stance, int to_stance);

// Returns the to-hit chance in percent (rounded to nearest), clamped to [0, 95].
int retailHitChance(const HitChanceParams &params);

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

// Weight of demeanour `d` for `nature` reacting to `event`. How retail combines the three
// tables is UNDOCUMENTED; interpretation: starting + nature preference + event reaction.
int aiDemeanourWeight(AINature nature, AIEvent event, AIDemeanour d);

// Weighted random choice among the allowed demeanours (roll in [0, 1)); returns
// AIDemeanour::count if every allowed weight is zero.
AIDemeanour aiChooseDemeanour(AINature nature, AIEvent event, float roll,
							  const bool allowed[ai_demeanour_count]);

}
