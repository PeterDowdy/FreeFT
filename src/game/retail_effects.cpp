// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/retail_effects.h"

#include "game/armour.h"
#include "game/character_rules.h"
#include "game/combat_rules.h"
#include "game/item.h"
#include "game/single_player_mode.h"

namespace game {

namespace {

	vector<string> splitString(const string &text, char sep) {
		vector<string> out;
		size_t start = 0;
		while(true) {
			auto pos = text.find(sep, start);
			out.emplace_back(text.substr(start, pos == string::npos ? string::npos : pos - start));
			if(pos == string::npos)
				break;
			start = pos + 1;
		}
		return out;
	}

	vector<Pair<string, int>> parseNamed(const string &text) {
		vector<Pair<string, int>> out;
		for(auto &tok : splitString(text, ' ')) {
			auto colon = tok.find(':');
			if(colon != string::npos && colon > 0)
				out.emplace_back(tok.substr(0, colon), atoi(tok.c_str() + colon + 1));
		}
		return out;
	}

	// Retail attribs names (catalogue §2.0) -> SoldierRPG SPECIAL fields
	int *specialField(SoldierRPG &rpg, Str name) {
		if(name == "strength")
			return &rpg.str;
		if(name == "perception")
			return &rpg.per;
		if(name == "endurance")
			return &rpg.end;
		if(name == "charisma")
			return &rpg.cha;
		if(name == "intelligence")
			return &rpg.intel;
		if(name == "agility")
			return &rpg.agi;
		if(name == "luck")
			return &rpg.lck;
		return nullptr;
	}

	// Retail skill names in SkillId order
	const char *s_skill_names[] = {"smallGuns", "bigGuns",	 "energyWeapons", "unarmed",
								   "meleeWeapons", "throwing", "firstAid",	   "doctor",
								   "sneak",		 "lockpick", "steal",		   "traps",
								   "science",	 "repair",	 "pilot",		   "barter",
								   "gambling",	 "outdoorsman"};
	static_assert(arraySize(s_skill_names) == (int)SkillId::count);

	int skillIndex(Str name) {
		for(int n = 0; n < arraySize(s_skill_names); n++)
			if(name == s_skill_names[n])
				return n;
		return -1;
	}

	// Applies attrib deltas; returns what was actually applied (stats & skills are clamped)
	vector<Pair<string, int>> applyAttribs(SoldierRPG &rpg, const vector<Pair<string, int>> &in,
										   int sign, RetailEffectHost &host) {
		vector<Pair<string, int>> out;
		int old_special[7];
		retailSpecial(rpg, old_special);
		bool stats_changed = false;
		for(auto &[name, value] : in) {
			int delta = value * sign;
			if(int *field = specialField(rpg, name)) {
				int before = *field;
				*field += delta;
				SinglePlayerMode::clampRacialStats(rpg);
				out.emplace_back(name, *field - before);
				stats_changed = true;
			} else if(int skill = skillIndex(name); skill != -1) {
				int before = rpg.skills[skill];
				// ui24: no clamp: retail adds the Modifiers to the attributes (0x6088d0) and the
				// skill formula (0x60f320) clamps nothing; only a bought point is capped at 300
				rpg.skills[skill] = before + delta;
				out.emplace_back(name, rpg.skills[skill] - before);
			} else {
				out.emplace_back(name, delta);
				stats_changed |= name == "maxHitPoints" || name == "maxActionPoints";
			}
		}
		// Retail skills are a formula of the current SPECIAL
		retailRebaseSkills(rpg, old_special);
		if(stats_changed)
			host.statsChanged();
		return out;
	}

	void applyEffect(SoldierRPG &rpg, TimedEffect &effect, const vector<Pair<string, int>> &attribs,
					 RetailEffectHost &host) {
		if(effect.applied)
			return;
		effect.mods = applyAttribs(rpg, attribs, 1, host);
		effect.applied = true;
	}

	void revertEffect(SoldierRPG &rpg, TimedEffect &effect, RetailEffectHost &host) {
		if(!effect.applied)
			return;
		applyAttribs(rpg, effect.mods, -1, host);
		effect.mods.clear();
		effect.applied = false;
	}

	void applyStatus(SoldierRPG &rpg, Str name, int value, RetailEffectHost &host) {
		if(name == "hitPoints")
			host.adjustHP(value);
		else if(name == "radPoints")
			rpg.radiation = max(0, rpg.radiation + value);
		else if(name == "poisonPoints")
			rpg.poison = max(0, rpg.poison + value);
	}

	const OtherItemProto *findConsumable(const string &id) {
		ProtoIndex index = findProto(id, ProtoId::other);
		if(!index.isValid())
			return nullptr;
		return &static_cast<const OtherItemProto &>(getProto(index));
	}

	int nextStage(const OtherItemProto &proto, int after) {
		for(int n = after + 1; n < (int)proto.stages.size(); n++)
			if(proto.stages[n].enabled)
				return n;
		return -1;
	}

	// Starts stage `stage` of a dose: status deltas now, attribs for the stage's duration
	void startStage(SoldierRPG &rpg, TimedEffect &effect, const OtherItemProto &proto, int stage,
					RetailEffectHost &host) {
		auto &st = proto.stages[stage];
		effect.stage = stage;
		effect.remaining += st.duration;
		for(auto &[name, value] : st.status)
			applyStatus(rpg, name, value, host);
		applyEffect(rpg, effect, st.attribs, host);
	}

}

double parseRetailDuration(Str text) {
	if(text.empty())
		return 0.0;
	string str(text);
	double value = atof(str.c_str());
	switch(str.back()) {
	case 's':
		return value;
	case 'h':
		return value * 3600.0;
	case 'd':
		return value * 86400.0;
	default: // 'm' (retail default Duration Type: Minutes)
		return value * 60.0;
	}
}

vector<RetailStage> parseRetailStages(Str text) {
	vector<RetailStage> out;
	for(auto &part : splitString(string(text), ';')) {
		RetailStage stage;
		if(!part.empty()) {
			auto fields = splitString(part, '|');
			stage.enabled = true;
			stage.duration = parseRetailDuration(fields[0]);
			if(fields.size() > 1)
				stage.attribs = parseNamed(fields[1]);
			if(fields.size() > 2)
				stage.status = parseNamed(fields[2]);
		}
		out.emplace_back(std::move(stage));
	}
	return out;
}

Maybe<RetailAddiction> parseRetailAddiction(Str text) {
	auto fields = splitString(string(text), '|');
	if(fields.size() < 2)
		return none;
	RetailAddiction out;
	out.chance = atoi(fields[0].c_str());
	out.duration = parseRetailDuration(fields[1]);
	if(fields.size() > 2)
		out.attribs = parseNamed(fields[2]);
	return out;
}

string serializeTimedEffects(const vector<TimedEffect> &effects) {
	string out;
	for(auto &effect : effects) {
		if(!out.empty())
			out += ';';
		char buf[128];
		snprintf(buf, sizeof(buf), ",%d,%.1f,%d,%d,", effect.stage, effect.remaining,
				 effect.overdose, effect.applied ? 1 : 0);
		out += effect.item + buf;
		for(size_t n = 0; n < effect.mods.size(); n++) {
			if(n)
				out += '/';
			out += effect.mods[n].first + "=" + std::to_string(effect.mods[n].second);
		}
	}
	return out;
}

vector<TimedEffect> deserializeTimedEffects(Str text) {
	vector<TimedEffect> out;
	if(text.empty())
		return out;
	for(auto &part : splitString(string(text), ';')) {
		auto fields = splitString(part, ',');
		if(fields.size() < 6 || fields[0].empty())
			continue;
		TimedEffect effect;
		effect.item = fields[0];
		effect.stage = atoi(fields[1].c_str());
		effect.remaining = atof(fields[2].c_str());
		effect.overdose = atoi(fields[3].c_str());
		effect.applied = fields[4] == "1";
		if(!fields[5].empty())
			for(auto &mod : splitString(fields[5], '/')) {
				auto eq = mod.find('=');
				if(eq != string::npos)
					effect.mods.emplace_back(mod.substr(0, eq), atoi(mod.c_str() + eq + 1));
			}
		out.emplace_back(std::move(effect));
	}
	return out;
}

int overdosePoints(const SoldierRPG &rpg) {
	for(auto &effect : rpg.timed_effects)
		if(effect.stage == TimedEffect::overdose_stage)
			return effect.overdose;
	return 0;
}

bool isOverdosed(const SoldierRPG &rpg) {
	return overdosePoints(rpg) > overdoseThreshold(rpg.end);
}

bool addOverdose(SoldierRPG &rpg, int points, RetailEffectHost &host) {
	if(points == 0)
		return false;
	auto &effects = rpg.timed_effects;
	TimedEffect *od = nullptr;
	for(auto &effect : effects)
		if(effect.stage == TimedEffect::overdose_stage)
			od = &effect;
	if(!od) {
		TimedEffect effect;
		effect.item = "_overdose";
		effect.stage = TimedEffect::overdose_stage;
		effects.emplace_back(std::move(effect));
		od = &effects.back();
	}
	// Retail bug S4: retail had no floor (0x57c1d0), so Doctor's -15 (0x57ac90) left the counter
	// negative and it absorbed later doses; fixed: a reduction stops at 0 (the counter only
	// ticks while > 0, 0x57c39b, and is removed at 0)
	od->overdose = points < 0 ? max(min(od->overdose, 0), od->overdose + points) :
								od->overdose + points;
	bool overdosed = false;
	if(points > 0 && isOverdosed(rpg)) {
		overdosed = true;
		if(od->overdose > overdoseDeathThreshold(rpg.end)) {
			host.message("has died from chemical overdose."); // retail log_overdoseDeath
			host.kill();
		} else {
			host.message("falls to the ground twitching!"); // retail log_overdose
			host.knockDown();
		}
	}
	// Next tick: max(scheduled, now) + 5000 ms of mission time
	if(od->overdose > 0)
		od->remaining = max(od->remaining, 0.0) + overdose_tick;
	else if(od->overdose < 0)
		od->remaining = 0.0;
	else
		for(size_t n = 0; n < effects.size(); n++)
			if(effects[n].stage == TimedEffect::overdose_stage) {
				effects.erase(effects.begin() + n);
				break;
			}
	return overdosed;
}

int retailBookGain(int bought_points, bool comprehension) {
	int gain = clamp((100 - bought_points) / 3, 0, 15);
	return comprehension ? int(double(gain) * 1.5) : gain;
}

int retailBoughtSkillPoints(const SoldierRPG &rpg, int skill) {
	if(skill < 0 || skill >= (int)SkillId::count)
		return 0;
	return rpg.skills[skill] - retailSkillBaseline(rpg, skill) -
		   timedEffectMod(rpg, s_skill_names[skill]);
}

RetailCritFailTraits retailCritFailTraits(const SoldierRPG &rpg) {
	RetailCritFailTraits out;
	auto has = [&](const char *t) {
		return std::find(rpg.traits.begin(), rpg.traits.end(), t) != rpg.traits.end();
	};
	out.can_crit_fail =
		retail::raceFromString(rpg.race) != RetailRace::robot || has("Beta Software");
	out.doubled = has("Jinxed") || has("Fear the Reaper");
	return out;
}

RetailRoll retailMedicRoll(const SoldierRPG &medic, int skill, int d100_a, int d100_b) {
	auto traits = retailCritFailTraits(medic);
	return retailSkillRoll(skill, retailDerivedStats(medic).crit_chance, d100_a, d100_b,
						   traits.doubled, traits.can_crit_fail);
}

RetailRoll retailSkillRoll(int chance, int crit_mod, int d100_a, int d100_b, bool jinxed,
						   bool can_crit_fail) {
	RetailRoll out;
	if(chance > 95 && d100_a > 95)
		chance = 95;
	out.margin = chance - d100_a;
	if(out.margin >= 0) {
		out.success = true;
		out.critical = d100_b <= out.margin / 10 + crit_mod;
	} else {
		int threshold = 1 - out.margin / 10 - crit_mod / 5;
		if(jinxed)
			threshold = clamp(threshold * 2, 5, 25);
		out.critical = can_crit_fail && d100_b <= threshold;
	}
	return out;
}

RetailTrapSetResult retailSetTrap(int traps_skill, int difficulty, bool demolition_expert,
								  bool crazy_bomber, int d100_a, int d100_b, bool jinxed,
								  bool can_crit_fail) {
	auto roll = retailSkillRoll(traps_skill - difficulty, 0, d100_a, d100_b, jinxed, can_crit_fail);
	RetailTrapSetResult out;
	out.skill_roll = demolition_expert ? 100 : roll.margin;
	out.set_off = !roll.success && roll.critical && !crazy_bomber;
	return out;
}

RetailDisarmOutcome retailDisarmTrap(const RetailDisarmParams &p, int d100_a, int d100_b,
									 int *out_difficulty) {
	int warn = 25 * (2 + (p.demolition_expert ? 1 : 0));
	int diff = p.difficulty + (p.own_side ? 0 : p.skill_roll);
	if(out_difficulty)
		*out_difficulty = diff;
	int chance = p.traps_skill - diff;
	if(!p.crazy_bomber && 100 - chance - warn > 0 && !p.owner)
		return RetailDisarmOutcome::boggled;
	auto roll = retailSkillRoll(chance, 0, d100_a, d100_b, p.jinxed, p.can_crit_fail);
	bool crit_fail = (!roll.success && roll.critical) || roll.margin < -warn;
	if(!p.crazy_bomber && crit_fail)
		return RetailDisarmOutcome::set_off;
	if(!roll.success && !p.same_team)
		return RetailDisarmOutcome::failed;
	return RetailDisarmOutcome::disarmed;
}

bool isAddicted(const SoldierRPG &rpg, Str item_id) {
	for(auto &effect : rpg.timed_effects)
		if(effect.stage == TimedEffect::addiction_stage && effect.item == item_id)
			return true;
	return false;
}

bool isWithdrawing(const SoldierRPG &rpg) {
	for(auto &effect : rpg.timed_effects)
		if(effect.stage == TimedEffect::addiction_stage && effect.applied)
			return true;
	return false;
}

int useRetailConsumable(SoldierRPG &rpg, const OtherItemProto &proto, RetailEffectHost &host,
						float addiction_mult) {
	int healed = 0;
	// 0x5c39a6: Overdose Points are added before anything else; an overdosed user loses the
	// dose (retail_lab FINDINGS R2.20: "its drug effect is NOT applied").
	if(proto.overdose > 0) {
		addOverdose(rpg, proto.overdose, host);
		if(isOverdosed(rpg))
			return 0;
	}
	if(!proto.instant_attrib.empty()) {
		int roll = proto.instant_min +
				   int(host.random() * float(proto.instant_max - proto.instant_min + 1));
		roll = min(roll, proto.instant_max);
		applyStatus(rpg, proto.instant_attrib, roll, host);
		if(proto.instant_attrib == "hitPoints")
			healed += roll;
	}

	if(int first = nextStage(proto, -1); first != -1) {
		TimedEffect effect;
		effect.item = proto.id;
		for(auto &[name, value] : proto.stages[first].status)
			if(name == "hitPoints")
				healed += value;
		startStage(rpg, effect, proto, first, host);
		rpg.timed_effects.emplace_back(std::move(effect));
	}

	if(proto.addiction && proto.addiction->chance > 0 &&
	   host.random() * 100.0f < float(proto.addiction->chance) * addiction_mult) {
		bool found = false;
		for(auto &effect : rpg.timed_effects)
			if(effect.stage == TimedEffect::addiction_stage && effect.item == proto.id) {
				effect.remaining = proto.addiction->duration;
				found = true;
			}
		if(!found) {
			TimedEffect effect;
			effect.item = proto.id;
			effect.stage = TimedEffect::addiction_stage;
			effect.remaining = proto.addiction->duration;
			rpg.timed_effects.emplace_back(std::move(effect));
			host.message("is addicted to " + proto.name + "!");
		}
	}
	return healed;
}

void reapplyTimedEffects(SoldierRPG &rpg, RetailEffectHost &host) {
	for(auto &effect : rpg.timed_effects)
		if(effect.applied)
			effect.mods = applyAttribs(rpg, effect.mods, 1, host);
}

void advanceTimedEffects(SoldierRPG &rpg, double dt, RetailEffectHost &host) {
	if(rpg.timed_effects.empty() || dt <= 0.0)
		return;
	auto &effects = rpg.timed_effects;

	// Consumable stages
	for(size_t n = 0; n < effects.size();) {
		auto &effect = effects[n];
		if(!effect.isDose()) {
			n++;
			continue;
		}
		effect.remaining -= dt;
		bool finished = false;
		while(effect.remaining <= 0.0) {
			revertEffect(rpg, effect, host);
			const OtherItemProto *proto = findConsumable(effect.item);
			int next = proto ? nextStage(*proto, effect.stage) : -1;
			if(next == -1) {
				finished = true;
				break;
			}
			startStage(rpg, effect, *proto, next, host);
		}
		if(finished)
			effects.erase(effects.begin() + n);
		else
			n++;
	}

	// Addiction: withdrawal (Addiction Effect) while the chem is not active
	for(size_t n = 0; n < effects.size();) {
		auto &effect = effects[n];
		if(effect.stage != TimedEffect::addiction_stage) {
			n++;
			continue;
		}
		bool chem_active = false;
		for(auto &other : effects)
			chem_active |= other.isDose() && other.item == effect.item;
		if(chem_active) {
			revertEffect(rpg, effect, host);
			n++;
			continue;
		}
		const OtherItemProto *proto = findConsumable(effect.item);
		if(!effect.applied && proto && proto->addiction) {
			applyEffect(rpg, effect, proto->addiction->attribs, host);
			host.message("suffers withdrawal from " + proto->name + ".");
		}
		effect.remaining -= dt;
		if(effect.remaining <= 0.0 || !proto) {
			revertEffect(rpg, effect, host);
			if(proto)
				host.message("is no longer addicted to " + proto->name + ".");
			effects.erase(effects.begin() + n);
		} else
			n++;
	}

	// Overdose tick every 5 s of mission time: -1 point; 1 damage while overdosed and HP > 1
	auto findCounter = [&]() -> TimedEffect * {
		for(auto &effect : effects)
			if(effect.stage == TimedEffect::overdose_stage)
				return &effect;
		return nullptr;
	};
	if(TimedEffect *od = findCounter(); od && od->overdose > 0) {
		double left = od->remaining - dt;
		int damage = 0;
		while(left <= 0.0 && (od = findCounter()) && od->overdose > 0) {
			od->remaining = 0.0;
			addOverdose(rpg, -1, host); // removes the counter when it reaches 0
			left += overdose_tick;
			if(isOverdosed(rpg) && host.hitPoints() - damage > 1)
				damage++;
		}
		if((od = findCounter()))
			od->remaining = left;
		if(damage > 0) {
			host.adjustHP(-damage);
			host.message("has taken damage from chemical overdose."); // retail overdoseDamage
		}
	}
}

void syncEquipmentEffects(SoldierRPG &rpg, const ArmourProto *armour, RetailEffectHost &host) {
	string want = armour && !armour->is_dummy ? armour->id : string();
	auto &effects = rpg.timed_effects;
	for(size_t n = 0; n < effects.size(); n++)
		if(effects[n].stage == TimedEffect::equipment_stage) {
			if(effects[n].item == want)
				return;
			revertEffect(rpg, effects[n], host);
			effects.erase(effects.begin() + n);
			break;
		}
	if(want.empty() || armour->effects.empty())
		return;

	vector<Pair<string, int>> attribs;
	for(auto &[name, value] : armour->effects)
		// STR is applied by effectiveStrength(); the radResistance perk slot below
		if(name != "strength" && name != "radResistancePerk" && name != "radiationResist")
			attribs.emplace_back(name, value);
	// Retail bug S8: the armour Effect Perks.radResistance (attribs 85) only raised a perk-rank
	// slot (stats+0x171) that no code reads, so the Tesla Armour (20) and Reaver Armour Mk II (30),
	// which set only that field, gave no radiation resistance. In the data the field holds the
	// armour's rad resistance %: Power 30/30, Adv. Power 40/40, Environmental 50/50 and Mk II 75/65
	// (radiationResist / radResistancePerk). Fixed: the armour's rad resistance is the larger.
	int rad = armour->effect("radiationResist"), rad_perk = armour->effect("radResistancePerk");
	if(rad_perk > 0)
		rad = max(rad, rad_perk);
	if(rad)
		attribs.emplace_back("radiationResist", rad);
	TimedEffect effect;
	effect.item = want;
	effect.stage = TimedEffect::equipment_stage;
	applyEffect(rpg, effect, attribs, host);
	effects.emplace_back(std::move(effect));
}

int radiationEffectLevel(const SoldierRPG &rpg) {
	for(auto &effect : rpg.timed_effects)
		if(effect.stage == TimedEffect::radiation_stage)
			return atoi(effect.item.c_str() + 10);
	return 0;
}

int syncRadiationEffects(SoldierRPG &rpg, RetailEffectHost &host) {
	int level = retailRadiationLevel(rpg.radiation);
	int old_level = radiationEffectLevel(rpg);
	if(level == old_level)
		return -1;
	auto &effects = rpg.timed_effects;
	for(size_t n = 0; n < effects.size(); n++)
		if(effects[n].stage == TimedEffect::radiation_stage) {
			revertEffect(rpg, effects[n], host);
			effects.erase(effects.begin() + n);
			break;
		}
	if(level > 0) {
		static const char *names[7] = {"strength", "perception",   "endurance", "charisma",
									   "intelligence", "agility", "luck"};
		auto pen = retailRadiationPenalty(level);
		vector<Pair<string, int>> attribs;
		for(int i = 0; i < 7; i++) // Luck: retail bug S6 fixed
			if(pen.special[i])
				attribs.emplace_back(names[i], pen.special[i]);
		if(pen.heal_rate)
			attribs.emplace_back("healRate", pen.heal_rate);
		TimedEffect effect;
		effect.item = "radDamage_" + std::to_string(level);
		effect.stage = TimedEffect::radiation_stage;
		applyEffect(rpg, effect, attribs, host);
		effects.emplace_back(std::move(effect));
	}
	return level;
}

int timedEffectMod(const SoldierRPG &rpg, Str attrib) {
	int sum = 0;
	for(auto &effect : rpg.timed_effects)
		if(effect.applied)
			for(auto &[name, value] : effect.mods)
				if(name == attrib)
					sum += value;
	return sum;
}

void applyTimedEffects(const SoldierRPG &rpg, RetailDerivedStats &d) {
	if(rpg.timed_effects.empty())
		return;
	auto mod = [&](const char *name) { return timedEffectMod(rpg, name); };
	d.max_hp += mod("maxHitPoints");
	d.carry_weight += mod("maxCarryWeight");
	d.max_ap += mod("maxActionPoints");
	d.rad_resist += mod("radiationResist");
	d.poison_resist += mod("poisonResist");
	d.armor_class += mod("armorClass") + mod("bonusAC");
	d.crit_chance += mod("criticalChance");
	d.heal_rate += mod("healRate");
	d.melee_damage += mod("meleeDamage");
	d.bonus_damage += mod("bonusDamage");
	static const char *types[retail_damage_type_count] = {"normal",	 "energy",	"fire",
														  "gas",	 "explode", "electrical"};
	for(int t = 0; t < retail_damage_type_count; t++) {
		d.thresh[t] += mod((string(types[t]) + "Thresh").c_str());
		d.resist[t] += mod((string(types[t]) + "Resist").c_str());
	}
}

Maybe<UnarmedReq> parseUnarmedReq(Str text) {
	auto fields = splitString(string(text), '|');
	if(fields.size() != 4)
		return none;
	return UnarmedReq{atoi(fields[0].c_str()), atoi(fields[1].c_str()), atoi(fields[2].c_str()),
					  atoi(fields[3].c_str())};
}

}
