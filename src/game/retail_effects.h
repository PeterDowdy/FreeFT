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
// Durations are game seconds; missions advance game time 1:1 with simulation time and the
// world map advances it by travel / rest hours.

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
DEFINE_ENUM(RetailTrapKind, pressure, timer, trigger, item);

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
// 1 point every 5 s of game time. While it is above 15 * EN + 50 the character is overdosed and
// each tick does 1 point of normal damage (only while HP > 1). A dose that leaves the counter
// overdosed knocks the character down ("falls to the ground twitching!"), or kills if the
// counter is above 20 * (EN + 5).
inline constexpr double overdose_tick = 5.0;
inline int overdoseThreshold(int endurance) { return 15 * endurance + 50; }
inline int overdoseDeathThreshold(int endurance) { return 20 * (endurance + 5); }
// Adds (or removes, < 0) overdose points; returns true if this dose overdosed the character
bool addOverdose(SoldierRPG &, int points, RetailEffectHost &);

// Retail book reading (BOS.exe 0x5c08a2): skill += min(15, max(0, (100 - skill) / 3)),
// x 1.5 with Comprehension; 0: "noBenefit" (the book is kept).
int retailBookGain(int skill, bool comprehension);

// Retail skill roll (BOS.exe 0x60fd60 / 0x60fdf0). d100_a, d100_b: 1..100.
// margin = chance - d100_a (chance capped at 95 when the roll is above 95).
// Success: critical if d100_b <= margin / 10 + crit_mod.
// Failure: critical if d100_b <= 1 - margin / 10 - crit_mod / 5, doubled and clamped to
// [5, 25] for Jinxed (trait flag inferred from the attribs layout).
struct RetailRoll {
	int margin = 0;
	bool success = false, critical = false;
};
RetailRoll retailSkillRoll(int chance, int crit_mod, int d100_a, int d100_b, bool jinxed = false);

// Retail trap setting (BOS.exe 0x5cf330): roll Traps - Difficulty; the trap keeps the margin as
// its "Skill Roll" (100 with Demolition Expert), which raises its disarm difficulty for others.
// A critical failure sets the trap off (not with Crazy Bomber; beacons excepted).
struct RetailTrapSetResult {
	int skill_roll = 0;
	bool set_off = false;
};
RetailTrapSetResult retailSetTrap(int traps_skill, int difficulty, bool demolition_expert,
								  bool crazy_bomber, int d100_a, int d100_b, bool jinxed = false);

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
	bool jinxed = false;
};
RetailDisarmOutcome retailDisarmTrap(const RetailDisarmParams &, int d100_a, int d100_b,
									 int *out_difficulty = nullptr);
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

// Retail skill XP clamp (BOS.exe 0x824cf0 / 0x824cf4: 15 .. 150), used for disarm XP = D
inline int retailSkillXP(int value) { return value < 15 ? 15 : value > 150 ? 150 : value; }

// Uses a retail consumable: instant roll, stage 1, overdose check, addiction roll.
// addiction_mult scales ChanceOfAddiction (traits / perks). Returns HP healed by the instant
// roll + first stage (for messages).
int useRetailConsumable(SoldierRPG &, const OtherItemProto &, RetailEffectHost &,
						float addiction_mult = 1.0f);
void advanceTimedEffects(SoldierRPG &, double game_seconds, RetailEffectHost &);
int overdosePoints(const SoldierRPG &); // the character's overdose counter
bool isAddicted(const SoldierRPG &, Str item_id);
bool isWithdrawing(const SoldierRPG &);

// Equipped armour Effect attribs as a persistent effect (skills, PE..., resistances; STR is
// applied by the combat code through ArmourProto::effect).
void syncEquipmentEffects(SoldierRPG &, const ArmourProto *armour, RetailEffectHost &);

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
