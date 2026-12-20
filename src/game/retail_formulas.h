// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include <string>

// Retail Fallout Tactics 1.27 formulas read from BOS.exe (status/bin4.md), as pure functions so
// they can be unit tested. Addresses are BOS.exe virtual addresses.

namespace game {

// Stunt Man (perk 68): Actor::ApplyImpact 0x54bb78..0x54bc7b scales an "explode" impact by 0.75.
constexpr float retail_stunt_man_mult = 0.75f;

// Knockover special damage (0x61a0b3): chance % = 100 x mode "KnockOver Multiplier" (default 1)
// x target "Knock Down Chance" (ESH actor+0xfae, default 0.1), against rand(0..100).
constexpr float retail_default_knock_down_chance = 0.1f;
float retailKnockoverChance(float mode_mult, float target_chance);

// Stun special damage (0x61a1b8 -> 0x551960): no roll; the stun end moves to
// max(stun end, now) + damage x 1000 ms, so stuns stack. Returns the remaining stun seconds
// after the hit, given the remaining seconds before it.
float retailStunAfterHit(float remaining_seconds, float damage);

// Area attack (0x613836..0x6139ad): falloff = clamp(1.2 - d / R, 0.75, 1.2) with d the 3-D
// distance from the blast point to the entity (min 0.2) and R the weapon's blast radius.
float retailBlastFalloff(float distance, float radius);
// Per-entity hit roll of an area attack: margin = hit chance - rand(0..100); below -50 no
// damage, -50..0 x (margin + 75) / 100, above 0 full damage.
float retailBlastHitMult(int margin);

// Sneak detection (0x5a2120): deterministic, no roll. Distances in retail tiles.
struct SneakDetectParams {
	int sneak = 0;				 // sneaker's Sneak skill; <= 0 always fails
	bool ghost = false;			 // Ghost perk (x1.2 when light < 0.6)
	int posture = 0;			 // 0 stand (x1), 1 crouch (x0.8), 2 prone (x0.6)
	bool running = false;		 // "Run" fails at once without Silent Running
	bool silent_running = false; //
	bool walking = false;		 // "Walk" x1.5
	float light = 1.0f;			 // light level L at the sneaker (0..1); factor (L + 0.5) x 2/3
	int observer_per = 5;		 // observer's Perception
	bool death_sense = false;	 // observer's Death Sense (x1.25 PE)
	int observer_sneak = 0;		 // observer's Sneak skill
	float facing_angle = 0.0f;	 // degrees between the observer's facing and the sneaker
	bool burrowed = false;		 // burrowed observers notice only within 10 tiles
	bool multiplayer = false;	 // x2 in MP (world+0x7c9)
};
constexpr float retail_sneak_observer_range = 60.0f; // tiles (0x4e3fd0)
constexpr float retail_sneak_burrowed_range = 10.0f; // tiles (0x5a2a86)
// Detection range R in tiles; < 0 when the sneak fails outright (detected at any range).
float retailSneakDetectRange(const SneakDetectParams &);
// True when the observer spots the sneaker at distance d (tiles, to the bbox edge).
bool retailSneakDetected(const SneakDetectParams &, float distance);

// Taunts (Controller vfunc 0x238 = 0x52ac10). Retail raises only Advance (0x51abce), Flee
// (0x51b787) and, after an attack (0x54e101), Attack (attacker, damage > 0) / Missed (target).
// Retail bug A20: the table also has Damage (0.5) and the hit locations Torso / Head / Groin
// (1.0; Eyes / Arm / Leg 0), and taunts.txt has their lines, but nothing raised them; fixed:
// after an attack that did damage the target raises its hit location (aimed or critical hit
// with a location), else Damage (combat_text::reportDamage).
enum class RetailTaunt { advance, attack, missed, flee, damage, torso, head, eyes, arm, groin, leg };
float retailTauntBaseChance(RetailTaunt);
// chance = clamp(p x 0.5 x (now - last taunt - 2 s), 0, 1), x 0.25 if the same unit taunted last
// (per controller); p >= 1 always taunts.
float retailTauntChance(float base, double seconds_since_last, bool same_unit);

// Radiation special damage (0x619f9d -> vfunc 0x5e0 = 0x57b4c0): rad points = impact damage
// minus its resisted share, trunc(amount * (100 - resist) / 100), resist clamped to [0, 100].
// Retail bug C15: retail used amount x trunc(resist / 100), so resistance below 100 % did
// nothing; fixed.
int retailRadImpactPoints(int damage, int rad_resist);
// Rad Child (0x57b630): rads added (after resist) heal trunc(0.2 x amount) HP, capped at max HP.
int retailRadChildHeal(int rads_added);
// Rabid (trait 22, 0x54daec): a kill gives min(2 + victim level / 3, 10) AP, unrounded.
float retailRabidKillAP(int victim_level);

// Random-encounter force member level (0x6ade4d..0x6adeb9): max(1, L + clamp(P - L, -3, 6)), L
// the force line level, P the main character's level. Retail bug W1: retail took abs() before
// the clamp(-3, 6) (max(1, L + min(|L - P|, 6))), so the -3 floor was dead and a member was
// never below L; fixed: the signed difference, as the clamp's -3 floor intends.
int retailForceMemberLevel(int line_level, int main_level);
// Force member count (0x6add62..0x6add88): trunc(min + (max - min + 1) x rand15 / 32768), min..max
// evenly. Retail bug W2: retail used (max - min), so max was reached only when min == max;
// fixed. rand15 in 0..32767.
int retailForceMemberCount(int min_units, int max_units, int rand15);

// Type-2 ("long") skill AP in TB / CTB (0x548776, 0x5705f4..0x57067d, 0x55ec61).
// Retail bug S1: retail pre-paid the cost when the action started but did not clear the pending
// cost, so the skill took it again when it fired (AP - 2 x cost); fixed: the cost is charged
// once, AP - cost. With fewer AP the action still runs and takes all AP (FINDINGS R3.7:
// "USE ON 10AP" with 9 AP).
float retailLongSkillAPAfter(float ap, float cost);

// Floating text lifetime (0x4a04a3..0x4a050e): clamp(400 ms x length, 1000, 6000) ms.
float retailFloatingTextSeconds(int text_length);

// Campaign calendar (0x6ad6a0 / 0x6ada90): time 0 = 1 Jan 2197 06:29, 365-day years (no leap
// years). `day_index` counts days from the start (0 = 1 Jan 2197).
struct RetailDate {
	int day;   // 1..31
	int month; // 1..12
	int year;  // 2197..
};
RetailDate retailDate(int day_index);
// World-map month image index (months/%02d): clamp(month, 1, 12). Retail bug W4: retail used
// clamp(month, 0, 11) with months/00..11 while the archive has months/01..12, so December
// showed NOV; fixed: the 1-based month picks its own picture.
int retailMonthImageIndex(int month);
const char *retailMonthAbbrev(int month); // "JAN".."DEC" (1-based month)
constexpr int retail_start_hour = 6, retail_start_minute = 29;
// "Jan 1 2197" (locale misc.txt month_abbrev_N, 1-based; save list 0x6b50bf adds ". 06:51")
std::string retailDateText(int day_index);

// Steal (BOS.exe 0x559920, called per item move from the steal window by the unit command
// handler 0x5747e0 after the "steal" ActionTypes AP is paid). Difficulty esi:
//   trunc(victim PE x 0.1 x victim Steal)          (stats +0xd, +0xed of the victim)
//   + trunc(2 x n x max(W / n, 0.1))               W weight of the whole item stack (loaded ammo
//                                                  included), n its count; skipped with Pickpocket
//   + 25 if the angle between thief->victim and the victim's facing is >= 90 degrees (the
//     victim faces the thief); skipped with Pickpocket (perk 31, actor+0xe16)
//   - 25 if the thief is sneaking (vfunc 0x3b8)
//   - 100 if the victim is out (vfunc 0x29c: its AI's +0x1db flag; vfunc 0x450: knocked out),
//     else - 20 if it is on the ground (vfunc 0x380: Fall/Fallen/Getup animations)
// Roll (vfunc 0x85c = 0x5709a0): min(thief Steal - difficulty, 95) - rand15 % 100; below 0 the
// thief is caught (only when the victim is on another player, 0x559e18).
struct RetailStealParams {
	int victim_per = 5, victim_steal = 0;
	bool pickpocket = false;
	float stack_weight = 0.0f; // weight of the whole stack
	int stack_count = 1;
	float facing_angle = 0.0f; // degrees
	bool thief_sneaking = false;
	bool victim_out = false;		  // unconscious / asleep: -100
	bool victim_knocked_down = false; // on the ground: -20
};
int retailStealDifficulty(const RetailStealParams &);
// rand100 = rand15 % 100 (0..99)
bool retailStealSucceeds(int thief_steal, int difficulty, int rand100);
// Bluff Master (perk 99, actor+0xf26) after being caught: a "charisma" stat roll (vfunc 0x3cc
// = 0x570ab0): success when CH >= trunc(max(CH + 1, 10) x rand15 / 32768). Success keeps the
// victim's team calm (no caughtThief event, no alignment change); the steal still fails.
bool retailBluffMasterRoll(int charisma, int rand15);
// Caught (0x55a29e -> 0x502200 with 5): the victim team's alignment towards the thief's team,
// a, becomes clamp((a > 3 ? a / 2 : a) - 5, -10, 10). Only for a human thief and an AI victim.
int retailStealCaughtAlignment(int alignment);
// Steal skill XP: 15 (clamp(10, 15, 150), 0x55a60b). Retail bug S11: 0x55a4f4 jumps to the XP
// when removing the item from the source *fails* (jne on the result code), so a successful
// steal gave nothing and a failed removal gave 15 XP. Fixed: 15 XP for a completed move, not
// from a unit of the thief's own player (that is never a theft and could be repeated freely).
constexpr int retail_steal_xp = 15;

// Repair on a unit (0x579a0b): the target's Tight Nuts trait (actor+0xd87 = stats+0x13a, trait
// 23, read at 0x579adc) halves the repairer's skill: (int)(skill * 0.5)
inline int retailRepairSkill(int repair_skill, bool target_tight_nuts) {
	return target_tight_nuts ? int(double(repair_skill) * 0.5) : repair_skill;
}

// In-game alignment change 0x502200(player a, player b, amount): when the two players' teams
// differ, b's team alignment towards a's team, x (read and written through 0x505880 /
// 0x5059e0, which swap the index for a human player (state 2) against an AI player (state 1),
// so it is always the AI team's entry towards the human team), becomes
// clamp((x > 3 ? x / 2 : x) - amount, -10, 10) in the current matrix only (it drifts back,
// 0x502320). Callers, all for a human player's unit against an AI player's unit that is not a
// Brain Jar (vfunc 0x12c) and has actor+0xf9c clear (only the ctor / save load write it):
//   0x55a29e steal caught: 5;   0x54bb73 any damage taken (Actor 0x54b720): 1;
//   0x54d1a5 death (0x54cc40): 4 if the victim was the killer's attack target (+0x1108), else 2;
//   0x54eba0 attack (0x54dc40): 5, only while that alignment is > 0 (0x5e6ac0).
int retailAlignmentChange(int alignment, int amount);
constexpr int retail_alignment_steal = 5, retail_alignment_damage = 1,
			  retail_alignment_kill_target = 4, retail_alignment_kill_other = 2,
			  retail_alignment_attack = 5;

// Retail CanUseItem (actor vfunc 0x570 = 0x558f60), checked in this order:
//  1. 0x626e20 (actor+0x156 vs item+0x156): the unit's body may hold the item: "itemNotAllowed".
//  2. Requirements (item vfunc 0x170 = 0x5c1750: every SPECIAL >= the item's Requirements): for a
//     weapon the unit's ST counts 3 x Weapon Handling (perk 67, actor+0xea6) and +2 with
//     Bracing (perk 74, actor+0xec2) while standing (vfunc 0x3a4) and the weapon's current mode
//     skill is bigGuns (retail bug C16: retail also counted energyWeapons; fixed as perk.txt
//     says, "large guns"): "badRequirements".
//  3. A broken item (+0x18a): "brokenItem". Otherwise, for an item the unit holds (vfunc 0x558):
//     slot 0 (Hand1) needs the left arm (vfunc 0x438), slot 1 (Hand2) the right arm (0x434):
//     "leftArmBroken" / "rightArmBroken"; the natural punch (+0xf9e) the left arm; the natural
//     kick (+0xfa6) both legs (0x42c / 0x430): "legBroken". The injury getters report nothing
//     for a Rabid unit.
enum class RetailUseReason {
	ok,
	item_not_allowed,
	bad_requirements,
	broken_item,
	left_arm_broken,
	right_arm_broken,
	leg_broken
};
struct RetailUseParams {
	bool allowed = true;
	bool weapon = false;
	int strength = -1; // < 0: unknown, the requirement is not checked
	int min_strength = 0;
	int weapon_handling = 0;
	bool bracing = false, standing = false, big_guns_skill = false;
	bool broken = false;
	enum { not_held = -1, hand1 = 0, hand2 = 1, punch = 2, kick = 3 };
	int slot = not_held;
	bool left_arm_crippled = false, right_arm_crippled = false, leg_crippled = false;
};
RetailUseReason retailCanUseItem(const RetailUseParams &);
// Retail hand bay picture colour (WIIHand, vtable 0x80387c; update 0x4924b0, draw 0x492ea5 /
// 0x493533): an item the unit cannot use (CanUseItem != ok) is drawn (1.5 r, 0, 0), a broken
// one (item vfunc 0x1b0 = +0x18a) has every channel x 0.3. Not clamped here.
struct RetailBayTint {
	float r = 1.0f, g = 1.0f, b = 1.0f;
};
RetailBayTint retailHandBayTint(bool usable, bool broken);

// locale/game/reason.txt key ("log_badRequirements") and its English text
const char *retailUseReasonKey(RetailUseReason);
const char *retailUseReasonText(RetailUseReason);


// Taunt prefix of a retail Race Type (GameData::getRacialTaunt 0x61f550, race table 0x8a6db0:
// race, skeleton, armour race, build, taunt). Used when the unit's BaseAI "Taunts" is "Racial"
// (the BaseAI default, 0x51222f); "None" means no taunts. An empty race is the default race
// index 0, "BOS". Returns "None" for races without taunts and for unknown races.
const char *retailRacialTaunt(const char *race_type);
// Taunt prefix for a BaseAI "Taunts" value (empty: the default "Racial") and Race Type
const char *retailUnitTaunt(const char *baseai_taunts, const char *race_type);

}
