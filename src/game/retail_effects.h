// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"

// Retail Fallout Tactics item effects that run over game time (catalogue §2 Consumables, §3.11):
// - consumable stages (Primary / Secondary / Final): attribute deltas active for the stage's
//   duration + status deltas (hitPoints, radPoints, poisonPoints) applied when it starts,
// - addiction (ChanceOfAddiction, Addiction Duration, Addiction Effect) with withdrawal,
// - overdose points,
// - persistent equipment effects (armour Effect attribs: skill penalties, resistances).
// Durations are game seconds. In missions the game clock runs 3x mission time (MEASURED,
// retail_lab FINDINGS R2.21: buffout's 6 h ends 7 200 000 ms of mission time after use, so
// 1 game hour = 1 200 000 ms = 20 real minutes); the world map advances it by travel / rest
// hours.
inline constexpr double retail_game_seconds_per_mission_second = 3.0;

namespace game {

struct SoldierRPG;
struct RetailDerivedStats;
struct OtherItemProto;
struct ArmourProto;

// "6h", "10m", "2d", "30s" -> game seconds (retail Duration Type Minutes / Hours / Days)
double parseRetailDuration(Str);

struct RetailStage {
	double duration = 0.0;
	vector<Pair<string, int>> attribs; // retail attrib name -> delta, active during the stage
	vector<Pair<string, int>> status;  // hitPoints / radPoints / poisonPoints, applied at start
	bool enabled = false;
};

struct RetailAddiction {
	int chance = 0; // percent
	double duration = 0.0;
	vector<Pair<string, int>> attribs;
};

// Other_items `stages` column: stages separated with ';', each "duration|attribs|status"
vector<RetailStage> parseRetailStages(Str);
// Other_items `addiction` column: "chance|duration|attribs"
Maybe<RetailAddiction> parseRetailAddiction(Str);

// Retail Trap entity data (Other_items trap_* columns)
// beacon: retail Trap Type "Beacon" (mis24 Fire Support Beacon): armed for a fixed 30 s
// (BOS.exe 0x5d2f75), never set off by a critical failure, and on expiry it is only removed
// (0x5d1263: no explosion; no mission script reacts to it).
DEFINE_ENUM(RetailTrapKind, pressure, timer, trigger, item, beacon);

struct RetailTrapData {
	RetailTrapKind kind = RetailTrapKind::pressure;
	int min_dmg = 0, max_dmg = 0;
	DamageType damage_type = DamageType::explosive;
	SpecialDamage special = SpecialDamage::none;
	float radius = 0.0f; // retail tiles
	float dmg_mult = 1.0f, armour_mult = 1.0f;
	int difficulty = 0;
	int timer_ms = 0; // 0: not given
};

// One running effect on a soldier
struct TimedEffect {
	static constexpr int addiction_stage = -1;
	static constexpr int equipment_stage = -2;
	static constexpr int radiation_stage = -4; // item "radDamage_<level>" (combat10)
	static constexpr int overdose_stage = -3; // the overdose counter: overdose = points,
											  // remaining = game seconds to the next tick

	string item;  // proto id of the consumable / armour
	int stage = 0;
	double remaining = 0.0;
	int overdose = 0; // overdose points this dose keeps in the system
	bool applied = false;
	vector<Pair<string, int>> mods; // deltas currently applied (stats & skills after clamping)

	bool isDose() const { return stage >= 0; }
};

string serializeTimedEffects(const vector<TimedEffect> &);
vector<TimedEffect> deserializeTimedEffects(Str);

// Side effects the effect engine needs from the game mode
class RetailEffectHost {
  public:
	virtual ~RetailEffectHost() = default;
	virtual void adjustHP(int delta) = 0; // positive: heal (clamped by the host)
	virtual void message(const string &) {}
	virtual float random() = 0;
	virtual void statsChanged() {} // max HP / AP may have changed
	virtual int hitPoints() const { return 1000; }
	virtual void knockDown() {} // retail log_overdose: "falls to the ground twitching!"
	virtual void kill() {}		// retail overdoseDeath
};

// Retail overdose (BOS.exe 0x57c1d0 addOverdose, 0x57c400 overdose tick, 0x57d440 isOverdosed):
// every dose adds the chem's Overdose Points to one counter per character. The counter loses
// 1 point per tick, every 5000 ms of mission time (= 15 game seconds). While it is above
// 15 * EN + 50 the character is overdosed (EN = current EN incl. chems, clamped to racial max
// + 2 by the derived-stat pass 0x608a60) and each tick does 1 point of damage (only while
// HP > 1). A dose that leaves the counter overdosed knocks the character out ("falls to the
// ground twitching!"), or kills if the counter is above 20 * (EN + 5). The consumable code
// (0x5c39a6) adds the points first and, if the user is then overdosed, uses the item up
// without applying its effect.
// MEASURED (retail_lab FINDINGS R2.20) and consistent with the above: mentats EN 1/4/7/16
// overdose at 70/140/175/245 points (thresholds 65/110/155/230, EN 16 -> 12), psycho EN 7/10 at
// 160/240 (155/200), buffout at 250 with EN 7 + 3 per dose (EN 19 -> 12: 230); the overdosing
// dose's effect is not applied; knocked out ~19 s. (The round-2 fit 55 * sqrt(EN) matches the
// same brackets; the BOS.exe rule is kept.)
inline constexpr double overdose_tick = 5.0 * retail_game_seconds_per_mission_second;
inline constexpr float retail_overdose_knockout_seconds = 19.0f; // mission seconds, measured
inline int overdoseThreshold(int endurance) { return 15 * endurance + 50; }
inline int overdoseDeathThreshold(int endurance) { return 20 * (endurance + 5); }
// True while the counter is above overdoseThreshold (0x57d440)
bool isOverdosed(const SoldierRPG &);
// Adds (or removes, < 0) overdose points; returns true if this dose overdosed the character
bool addOverdose(SoldierRPG &, int points, RetailEffectHost &);

// Retail book reading (BOS.exe 0x5c08a2): gain = min(15, max(0, (100 - b) / 3)), x 1.5 (trunc)
// with Comprehension, added to b. b is the skill's *bought points* (retail attribs 44..61:
// displayed - SPECIAL formula - tag bonus), read from the base attribs (0x608da0 / 0x60f580).
// MEASURED (retail_lab FINDINGS R2.19): b 0..53 -> +15, 58 -> 14, 63 -> 12, 83 -> 5, 97 -> 1,
// 98+ -> 0, the same at IN 1 / 5 / 10; the book is used up even when the gain is 0.
int retailBookGain(int bought_points, bool comprehension);
// The skill's bought points: current value - retailSkillBaseline - active timed-effect deltas.
int retailBoughtSkillPoints(const SoldierRPG &, int skill);

// Retail skill roll (BOS.exe 0x60fd60 / 0x60fdf0). d100_a, d100_b: 1..100.
// margin = chance - d100_a (chance capped at 95 when the roll is above 95).
// Success: critical if d100_b <= margin / 10 + crit_mod.
// Failure: critical if d100_b <= 1 - margin / 10 - crit_mod / 5, doubled and clamped to
// [5, 25] for `doubled`, never for `!can_crit_fail` (see retailCritFailTraits).
struct RetailRoll {
	int margin = 0;
	bool success = false, critical = false;
};
RetailRoll retailSkillRoll(int chance, int crit_mod, int d100_a, int d100_b, bool doubled = false,
						   bool can_crit_fail = true);
// Trait flags of the crit-fail branch (BOS.exe 0x60fe82..0x60fffd; trait bools at stats+0x123+i
// in the attribs "Traits" order, 0x8a42d0): a RobotHumanoid (+0x141) without Beta Software
// (+0x13c) never fails critically; Jinxed (+0x12c) or Fear the Reaper (+0x135) doubles the
// threshold (clamped to [5, 25]).
struct RetailCritFailTraits {
	bool doubled = false, can_crit_fail = true;
};
RetailCritFailTraits retailCritFailTraits(const SoldierRPG &);
// Medic skill roll (First Aid / Doctor / Repair on a unit: 0x57a071 / 0x57aaa3 -> 0x60fd60 ->
// 0x60fdf0) with the medic's Critical Chance (derived slot 6, stats+0x71) as crit_mod and the
// medic's crit-fail traits. Retail bug S2: 0x60fdf0 builds the result byte from an
// uninitialised stack byte ([esp+0x18]) and only ORs the success / critical bits in, so the
// critical bit read by the heal code (0x57a166, 0x57a2b9, 0x57ab2b, 0x57abae, 0x57aeae) was in
// practice always set; fixed: `critical` is the roll's real critical result.
RetailRoll retailMedicRoll(const SoldierRPG &medic, int skill, int d100_a, int d100_b);

// Retail trap setting (BOS.exe 0x5cf330): roll Traps - Difficulty; the trap keeps the margin as
// its "Skill Roll" (100 with Demolition Expert), which raises its disarm difficulty for others.
// A critical failure sets the trap off (not with Crazy Bomber; beacons excepted).
struct RetailTrapSetResult {
	int skill_roll = 0;
	bool set_off = false;
};
RetailTrapSetResult retailSetTrap(int traps_skill, int difficulty, bool demolition_expert,
								  bool crazy_bomber, int d100_a, int d100_b, bool jinxed = false,
								  bool can_crit_fail = true);

// Retail disarming (BOS.exe 0x5d0750): effective difficulty D = Difficulty + Skill Roll (the
// setter's margin; not added for the setter's side), chance = Traps - D. Below
// 100 - 25 * (2 + Demolition Expert) the user is "boggled by the complexity" and does not try
// (not for the trap's owner or with Crazy Bomber). A critical failure, or missing by more than
// 25 * (2 + Demolition Expert), sets the trap off (Crazy Bomber: never). A plain failure on a
// trap of the user's own team still disarms it.
DEFINE_ENUM(RetailDisarmOutcome, boggled, disarmed, failed, set_off);
struct RetailDisarmParams {
	int traps_skill = 0;
	int difficulty = 0;
	int skill_roll = 0;
	bool own_side = false; // set by the user's side: Skill Roll not added
	bool owner = false;	   // set by the user: never boggled
	bool same_team = false;
	bool demolition_expert = false;
	bool crazy_bomber = false;
	bool jinxed = false; // doubled crit-fail threshold (retailCritFailTraits)
	bool can_crit_fail = true;
};
RetailDisarmOutcome retailDisarmTrap(const RetailDisarmParams &, int d100_a, int d100_b,
									 int *out_difficulty = nullptr);
// Retail skill XP clamp (BOS.exe 0x824cf0 / 0x824cf4: 15 .. 150), used for disarm XP = D
// Glowing One aura dose (BOS.exe 0x57cb90 -> 0x57b4c0 with 2.0): trunc(amount - amount *
// radResist / 100), resist clamped to [0, 100]. Retail bug C15: retail used
// trunc(radResist / 100), so only 100 % resistance or more changed it; fixed.
inline int retailGlowingAuraRads(int rad_resist) {
	float amount = 2.0f;
	int resist = rad_resist < 0 ? 0 : rad_resist > 100 ? 100 : rad_resist;
	return int(amount * float(100 - resist) / 100.0f);
}
inline int retailSkillXP(int value) { return value < 15 ? 15 : value > 150 ? 150 : value; }
// Disarm XP (0x5d0c22..0x5d0c6e): clamp(D, 15, 150) only when the disarm succeeded and D
// exceeds the trap's own Difficulty (Skill Roll > 0 and not the setter's side).
// Retail bug S10: retail also required the trap item's "xpflag" (item+0x189, ESH bool, default
// false) to be set, which no trap, entity or map ever sets, so disarming never gave XP. The
// flag's evident meaning is "XP already given" (the item Repair site 0x5c2730 gives XP while it
// is clear, then sets it); fixed: XP unless `xp_given`.
inline int retailDisarmXP(bool disarmed, int d, int difficulty, bool xp_given) {
	return disarmed && d > difficulty && !xp_given ? retailSkillXP(d) : 0;
}
// Retail trap detection (BOS.exe 0x5ce341..0x5ce3e9, run for every unit near a hidden trap):
// range = PE + min(0, Traps - Difficulty - Skill Roll) / 5 (C truncation), not below 0, in
// retail tiles; the trap is found (log_trapFound, "<user> discovered an active <thing>.") when
// range^2 >= the squared distance and a further check (0x553790, probably line of sight, not
// modelled) passes. No random roll. PE is the int at +0xd of the unit's stats block: the
// current Perception. The derived-stat pass (0x608a60) lays SPECIAL out at +0x9..+0x21 (ST +0x9,
// PE +0xd, EN +0x11 ... LK +0x21) after clamping to [1, racial max + 2]; skills start at +0xc5,
// so Traps is +0xf1, the other value read at 0x5ce341. 0x5599f7 reads the same +0xd as
// PE x 0.1 x Steal.
inline int retailTrapDetectRange(int perception, int traps_skill, int difficulty, int skill_roll) {
	int margin = traps_skill - difficulty - skill_roll;
	if(margin > 0)
		margin = 0;
	int range = perception + margin / 5;
	return range < 0 ? 0 : range;
}


// Uses a retail consumable: overdose points first (an overdosed user wastes the dose), then the
// instant roll, stage 1 and the addiction roll.
// addiction_mult scales ChanceOfAddiction (traits / perks). Returns HP healed by the instant
// roll + first stage (for messages).
int useRetailConsumable(SoldierRPG &, const OtherItemProto &, RetailEffectHost &,
						float addiction_mult = 1.0f);
void advanceTimedEffects(SoldierRPG &, double game_seconds, RetailEffectHost &);
// Applies the recorded deltas of the applied effects in rpg.timed_effects again, on a sheet
// rebuilt from its base values (the MP live sheet after level-up spending or a book)
void reapplyTimedEffects(SoldierRPG &, RetailEffectHost &);
int overdosePoints(const SoldierRPG &); // the character's overdose counter
bool isAddicted(const SoldierRPG &, Str item_id);
bool isWithdrawing(const SoldierRPG &);

// Equipped armour Effect attribs as a persistent effect (skills, PE..., resistances; STR is
// applied by the combat code through ArmourProto::effect).
void syncEquipmentEffects(SoldierRPG &, const ArmourProto *armour, RetailEffectHost &);
// Radiation sickness (BOS.exe 0x57ba60): when the level of the rads (retailRadiationLevel) changes,
// the old level's modifiers are removed (vfunc 0x84c = 0x57bc10) and the new level's applied
// (vfunc 0x848 = 0x57bb50, table 0x8a9110: SPECIAL deltas and healRate, retailRadiationPenalty,
// the same table as NPCs). Returns the new level when it changed (message log_radDamage<N>),
// else -1. Replaces FreeFT's invented AP penalty tiers 200/400/600/800.
int syncRadiationEffects(SoldierRPG &, RetailEffectHost &);
int radiationEffectLevel(const SoldierRPG &);

// Sum of the active effects' deltas of a derived attrib (maxHitPoints, radiationResist,
// normalResist, criticalChance, ...)
int timedEffectMod(const SoldierRPG &, Str attrib);
// Adds the active effects' derived deltas to retail derived stats
void applyTimedEffects(const SoldierRPG &, RetailDerivedStats &);

// Retail unarmed progression (races.txt punch_table / kick_table, Weapons `unarmed_req`
// "level|unarmed|str|agi"): best natural weapon proto whose requirements are met.
struct UnarmedReq {
	int level = 0, unarmed = 0, str = 0, agi = 0;
};
Maybe<UnarmedReq> parseUnarmedReq(Str);

}
