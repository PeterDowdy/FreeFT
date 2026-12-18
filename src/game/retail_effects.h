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
};

// Retail overdose: Overdose Points per chem are in the system while the dose is active.
// Threshold and damage are not in the retail data (stand-ins, catalogue ❓):
inline constexpr int overdose_threshold = 100;
inline constexpr double overdose_damage_interval = 60.0; // 1 HP per game minute

// Uses a retail consumable: instant roll, stage 1, overdose check, addiction roll.
// addiction_mult scales ChanceOfAddiction (traits / perks). Returns HP healed by the instant
// roll + first stage (for messages).
int useRetailConsumable(SoldierRPG &, const OtherItemProto &, RetailEffectHost &,
						float addiction_mult = 1.0f);
void advanceTimedEffects(SoldierRPG &, double game_seconds, RetailEffectHost &);
int overdosePoints(const SoldierRPG &);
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
