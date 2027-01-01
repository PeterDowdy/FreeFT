// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

// Retail critical hits, injuries and status effects of actors (catalogue §3.6-3.9).

#include "game/actor.h"
#include "game/retail_formulas.h"
#include "game/all_orders.h"
#include "game/character_rules.h"
#include "game/combat_rules.h"
#include "game/combat_text.h"
#include "game/crit_table.h"
#include "game/retail_effects.h"
#include <cstdio>
#include "game/death_match.h"
#include "game/item.h"
#include "game/single_player_mode.h"
#include "game/weapon.h"
#include "game/world.h"
#include "sys/locale.h"

namespace game {

namespace {
	bool hasEntry(const vector<string> &list, const char *name) {
		for(auto &s : list)
			if(s == name)
				return true;
		return false;
	}


	// UNDOCUMENTED: the retail stat roll (vtable+0x3CC) formula is unknown; LK x 10%.
	bool luckRoll(int luck, float rand01) { return rand01 < float(luck) * 0.1f; }
}

// vtable+0x100 = 0x57de80 -> 0x630220(race): false for RobotHumanoid, GunTurret01/02, Tank,
// Hummer and the other vehicles; true otherwise (living). Used by the crit chance (Doctor vs
// Science), electrical damage and Living Anatomy.
bool Actor::isOrganic() const {
	string race = combat_text::combatRace(this);
	for(const char *mech : {"Robot", "GunTurret", "Tank", "Hummer", "Scouter", "APC", "Car",
							"DuneBuggy"})
		if(race.rfind(mech, 0) == 0)
			return false;
	return true;
}

bool Actor::tooCloseFor(const Weapon &weapon, AttackMode mode, const float3 &target_pos) const {
	if(weapon.isDummy())
		return false;
	const WeaponMode *wmode = weapon.proto().findMode(mode);
	if(!wmode || wmode->range_class != RangeClass::only_long)
		return false;
	FBox box = boundingBox();
	return retailTooClose(distance(box.center().xz(), target_pos.xz()), RetailRangeClass::only_long,
						  retailBBoxRadiusTiles(box.width(), box.depth()));
}

bool Actor::retailNpcUnarmed(int &unarmed, int &str) const {
	int xp = 0, agi = 0;
	if(m_retail_unarmed.empty() ||
	   sscanf(m_retail_unarmed.c_str(), "%d %d %d %d", &xp, &unarmed, &str, &agi) != 4)
		return false;
	// Radiation ST / AG penalties (0x57bb50); Unarmed = 30 + 2 (ST + AG) + ...
	auto pen = retailRadiationPenalty(retailRadiationLevel(m_radiation));
	int new_str = max(1, str + pen.special[0]), new_agi = max(1, agi + pen.special[5]);
	unarmed += 2 * (new_str - str) + 2 * (new_agi - agi); // ui24: 0x60f320 does not clamp
	str = new_str;
	return true;
}

const SoldierRPG *Actor::combatSheet() const {
	if(const auto *sp = SinglePlayerMode::activeInstance())
		return sp->soldierRPGForEntity(ref());
	const World *w = world();
	const auto *dm = w ? dynamic_cast<const DeathMatchServer *>(w->gameMode()) : nullptr;
	if(!dm)
		return nullptr;
	if(const SoldierRPG *live = dm->mpLiveSheet(ref())) // running chems (blk1)
		return live;
	const CustomSoldierDef *def = dm->soldierDef(ref());
	if(!def)
		return nullptr;
	struct Cached {
		CustomSoldierDef def;
		SoldierRPG rpg;
	};
	static std::map<const CustomSoldierDef *, Cached> cache;
	auto it = cache.find(def);
	if(it == cache.end() || !sameSoldierSheet(it->second.def, *def)) {
		Cached c;
		c.def = *def;
		int *stats[7] = {&c.rpg.str, &c.rpg.per, &c.rpg.end, &c.rpg.cha,
						 &c.rpg.intel, &c.rpg.agi, &c.rpg.lck};
		for(int i = 0; i < 7; i++)
			*stats[i] = def->special[i];
		for(int i = 0; i < SoldierRPG::skill_count; i++)
			c.rpg.skills[i] = i < CustomSoldierDef::kNumSkills ? def->skills[i] : 0;
		c.rpg.perks = def->perks;
		c.rpg.traits = def->traits;
		c.rpg.race = def->race;
		c.rpg.tag_skills = def->tag_skills;
		it = cache.insert_or_assign(def, std::move(c)).first;
	}
	return &it->second.rpg;
}

bool Actor::retailNpcSkill(int skill, int &value) const {
	auto pen = retailRadiationPenalty(retailRadiationLevel(m_radiation));
	return parseRetailSkills(m_retail_skills, skill, value, pen.special);
}

bool Actor::parseRetailSkills(const string &retail_skills, int skill, int &value,
							  const int *special_delta) {
	if(retail_skills.empty() || skill < 0 || skill >= (int)SkillId::count)
		return false;
	// "S P E C I A L tagmask bought0..17" (converter: retail Attributes)
	int v[26];
	const char *p = retail_skills.c_str();
	for(int i = 0; i < 26; i++) {
		char *end = nullptr;
		v[i] = int(strtol(p, &end, 10));
		if(end == p)
			return false;
		p = end;
	}
	if(special_delta) // radiation level penalties (0x57bb50); SPECIAL stays >= 1
		for(int i = 0; i < 7; i++)
			v[i] = max(1, v[i] + special_delta[i]);
	bool tagged = (u32(v[7]) >> skill) & 1;
	// ui24: formula + tag + bought, no clamp (0x60f320)
	value = retail::skillBase(skill, v) + (tagged ? retail::tag_bonus : 0) + v[8 + skill];
	return true;
}

bool Actor::retailNpcTrait(int trait) const { return parseRetailTrait(m_retail_skills, trait); }

bool Actor::isRabid() const {
	if(const auto *sp = SinglePlayerMode::activeInstance())
		if(const SoldierRPG *rpg = sp->soldierRPGForEntity(ref()))
			return std::count(rpg->traits.begin(), rpg->traits.end(), "Rabid") > 0;
	if(const SoldierRPG *sheet = combatSheet())
		return std::count(sheet->traits.begin(), sheet->traits.end(), "Rabid") > 0;
	return retailNpcTrait(retail_trait_rabid);
}

bool Actor::parseRetailTrait(const string &retail_skills, int trait) {
	if(retail_skills.empty() || trait < 0 || trait >= 64)
		return false;
	// fields 26 / 27: trait masks (converter; absent in maps converted before them)
	const char *p = retail_skills.c_str();
	unsigned long v[28];
	for(int i = 0; i < 28; i++) {
		char *end = nullptr;
		v[i] = strtoul(p, &end, 10);
		if(end == p)
			return false;
		p = end;
	}
	return (v[26 + trait / 32] >> (trait % 32)) & 1;
}

bool Actor::retailNpcLuck(int &luck) const {
	if(m_retail_skills.empty())
		return false;
	int v[7];
	if(sscanf(m_retail_skills.c_str(), "%d %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4],
			  &v[5], &v[6]) != 7)
		return false;
	// Radiation LK penalty (0x8a9110 column 7; retail bug S6: never applied in retail)
	luck = max(1, v[6] + retailRadiationPenalty(retailRadiationLevel(m_radiation)).special[6]);
	return true;
}

bool Actor::retailNpcPerception(int &per) const {
	int v[2];
	if(m_retail_skills.empty() || sscanf(m_retail_skills.c_str(), "%d %d", &v[0], &v[1]) != 2)
		return false;
	per = max(1, v[1] + retailRadiationPenalty(retailRadiationLevel(m_radiation)).special[1]);
	return true;
}

void Actor::retailAIMoveType(int &mobility, string &type) const {
	mobility = 10;
	type = "Stationary";
	int v[4];
	char buf[64] = {};
	int n = m_retail_ai.empty() ? 0 :
		sscanf(m_retail_ai.c_str(), "%d %d %d %d %63s", &v[0], &v[1], &v[2], &v[3], buf);
	if(n >= 4)
		mobility = v[3];
	if(n >= 5)
		type = buf;
}

void Actor::retailAIMoveFields(bool &group_move, bool &rand_move, string &move_tag) const {
	parseRetailAIMove(m_retail_ai, group_move, rand_move, move_tag);
}

void Actor::parseRetailAIMove(const string &retail_ai, bool &group_move, bool &rand_move,
							  string &move_tag) {
	group_move = rand_move = false;
	move_tag.clear();
	int v[6], tail = -1;
	char buf[64] = {};
	if(retail_ai.empty() || sscanf(retail_ai.c_str(), "%d %d %d %d %63s %d %d %n", &v[0], &v[1],
								   &v[2], &v[3], buf, &v[4], &v[5], &tail) < 7)
		return;
	group_move = v[4] != 0;
	rand_move = v[5] != 0;
	if(tail >= 0 && tail <= (int)retail_ai.size())
		move_tag = retail_ai.substr(tail);
	if(auto bar = move_tag.find('|'); bar != string::npos)
		move_tag.resize(bar);
	while(!move_tag.empty() && move_tag.back() == ' ')
		move_tag.pop_back();
}

void Actor::retailAIWorkingZone(string &zone, bool &never_leave) const {
	parseRetailAIWorkingZone(m_retail_ai, zone, never_leave);
}

void Actor::parseRetailAIWorkingZone(const string &retail_ai, string &zone, bool &never_leave) {
	zone = "Anywhere";
	never_leave = false;
	auto bar = retail_ai.find('|');
	if(bar == string::npos)
		return;
	auto bar2 = retail_ai.find('|', bar + 1);
	if(bar2 == string::npos)
		return;
	string name = retail_ai.substr(bar + 1, bar2 - bar - 1);
	if(!name.empty())
		zone = name;
	never_leave = retail_ai.substr(bar2 + 1) == "1";
}

bool Actor::retailBaseAI(int &tactic, bool &use_cover, bool &use_sneak, bool &sleeping) const {
	tactic = 0;
	use_cover = true;
	use_sneak = sleeping = false;
	int v[4];
	if(m_retail_baseai.empty() ||
	   sscanf(m_retail_baseai.c_str(), "%d %d %d %d", &v[0], &v[1], &v[2], &v[3]) != 4)
		return false;
	tactic = clamp(v[0], 0, 3);
	use_cover = v[1] != 0;
	use_sneak = v[2] != 0;
	sleeping = v[3] != 0;
	return true;
}

bool Actor::retailAIController(int &aggression, int &move_priority, int &communicate) const {
	aggression = ai_default_aggression;
	move_priority = ai_default_move_priority;
	communicate = ai_default_communicate;
	int v[3];
	if(m_retail_ai.empty() || sscanf(m_retail_ai.c_str(), "%d %d %d", &v[0], &v[1], &v[2]) != 3)
		return false;
	aggression = v[0];
	move_priority = v[1];
	communicate = v[2];
	return true;
}

int Actor::npcRadResist() const {
	// Race bools follow the traits in the retail trait order (0x8a42d0): 27 Human, 28 Ghoul,
	// 29 Mutant, 30 RobotHumanoid, 31 Deathclaw, 32 Dog
	RetailRace race = retail::raceFromString(m_actor.id);
	static const RetailRace races[6] = {RetailRace::human,	   RetailRace::ghoul, RetailRace::mutant,
										RetailRace::robot,	   RetailRace::deathclaw,
										RetailRace::dog};
	for(int r = 0; r < 6; r++)
		if(retailNpcTrait(27 + r)) {
			race = races[r];
			break;
		}
	const auto &rules = retail::raceRules(race);
	if(rules.fixed_resists)
		return rules.rad_resist;
	int v[3];
	int en = 5;
	if(!m_retail_skills.empty() && sscanf(m_retail_skills.c_str(), "%d %d %d", &v[0], &v[1], &v[2]) == 3)
		en = v[2];
	bool fast_metab = retailNpcTrait(retail_trait_fast_metabolism);
	return (fast_metab ? 0 : 2 * en) + rules.rad_resist +
		   (retailNpcTrait(retail_trait_glowing_one) ? 35 : 0);
}

bool Actor::npcGlows() const {
	return retailNpcTrait(retail_trait_glowing_one) || m_radiation >= 400;
}

int Actor::weaponSkillIndex(const Weapon &weapon, const string &mode_skill) {
	if(mode_skill == "smallGuns")
		return (int)SkillId::small_guns;
	if(mode_skill == "bigGuns")
		return (int)SkillId::big_guns;
	if(mode_skill == "energyWeapons")
		return (int)SkillId::energy_weapons;
	if(mode_skill == "unarmed")
		return (int)SkillId::unarmed;
	if(mode_skill == "meleeWeapons" || mode_skill == "melee")
		return (int)SkillId::melee;
	if(mode_skill == "throwing")
		return (int)SkillId::throwing;
	switch(weapon.isDummy() ? WeaponClass::unarmed : weapon.classId()) {
	case WeaponClass::unarmed:
		return (int)SkillId::unarmed;
	case WeaponClass::club:
	case WeaponClass::knife:
	case WeaponClass::spear:
		return (int)SkillId::melee;
	case WeaponClass::heavy:
	case WeaponClass::minigun:
	case WeaponClass::rocket:
		return (int)SkillId::big_guns;
	default:
		return (int)SkillId::small_guns;
	}
}

int Actor::sheetWeaponSkill(const SoldierRPG &rpg, const Weapon &weapon, const string &mode_skill) {
	return rpg.skills[weaponSkillIndex(weapon, mode_skill)];
}

float Actor::sheetDamageMultiplier(const SoldierRPG &rpg, const Weapon &weapon) {
	RetailDerivedStats derived = retailDerivedStats(rpg);
	float mult = 1.0f + float(derived.bonus_damage) / 100.0f;
	bool melee = weapon.isDummy() || weapon.classId() == WeaponClass::unarmed ||
				 weapon.classId() == WeaponClass::club || weapon.classId() == WeaponClass::knife ||
				 weapon.classId() == WeaponClass::spear;
	if(melee) {
		float base = max(1.0f, weapon.isDummy() ? 1.0f : weapon.estimateDamage(false));
		mult *= (base + float(derived.melee_damage)) / base;
	}
	return max(0.0f, mult);
}

int Actor::injuries() const {
	int bits = m_injuries;
	if(const auto *sp = SinglePlayerMode::activeInstance())
		if(const SoldierRPG *rpg = sp->soldierRPGForEntity(ref())) {
			bits |= rpg->injuries;
			// crippled_arm / crippled_leg are the persistent (healable) PC flags
			if(!rpg->crippled_arm)
				bits &= ~injury_arms;
			else if(!(bits & injury_arms))
				bits |= injury_right_arm;
			if(!rpg->crippled_leg)
				bits &= ~injury_legs;
			else if(!(bits & injury_legs))
				bits |= injury_right_leg;
		}
	return bits;
}

void Actor::addInjuries(int bits) {
	if(auto *sp = SinglePlayerMode::activeInstance())
		if(SoldierRPG *rpg = sp->soldierRPGForEntity(ref())) {
			if(!rpg->crippled_arm)
				rpg->injuries &= ~injury_arms;
			if(!rpg->crippled_leg)
				rpg->injuries &= ~injury_legs;
			rpg->injuries |= bits;
			if(bits & injury_arms)
				rpg->crippled_arm = true;
			if(bits & injury_legs)
				rpg->crippled_leg = true;
			return;
		}
	m_injuries |= bits;
}

void Actor::healInjuries(int bits) {
	m_injuries &= ~bits;
	if(auto *sp = SinglePlayerMode::activeInstance())
		if(SoldierRPG *rpg = sp->soldierRPGForEntity(ref())) {
			int left = injuries() & ~bits;
			rpg->injuries = left;
			rpg->crippled_arm = (left & injury_arms) != 0;
			rpg->crippled_leg = (left & injury_legs) != 0;
		}
}

int Actor::naturalHealInjuries(int bits, double t, bool cancerous_growth, int heal_rate,
							   int intelligence, float u) {
	if(t <= 0.5)
		return bits;
	bits &= ~(injury_winded_any | injury_concussed);
	bool heal = cancerous_growth || double(heal_rate) * t > 1000.0 ||
				double(intelligence) * 0.01 > double(u);
	if(!heal)
		return bits;
	// Retail bug S5: retail looped while t > 0 with t -= 1, so a step with t just above 1
	// healed two slots; fixed: one slot per whole heal step, trunc(t + 0.5) like the bandage
	// counter of the same heal (0x57c770), always 1 without Cancerous Growth.
	int count = cancerous_growth ? int(t + 0.5) : 1;
	// Slot order 3, 4, 5, 7, 8 (1, 2 and 6 are already clear)
	static const int order[] = {injury_blinded, injury_right_arm, injury_left_arm, injury_left_leg,
								injury_right_leg};
	for(int bit : order)
		if((bits & bit) && count > 0) {
			bits &= ~bit;
			count--;
		}
	return bits;
}

int Actor::injurySlotBit(int slot) {
	static const int bits[9] = {0,
								injury_winded,
								injury_concussed,
								injury_blinded,
								injury_right_arm,
								injury_left_arm,
								injury_winded2,
								injury_left_leg,
								injury_right_leg};
	return slot >= 1 && slot <= 8 ? bits[slot] : 0;
}

int Actor::firstInjurySlot(int bits) {
	for(int slot = 1; slot <= 8; slot++)
		if(bits & injurySlotBit(slot))
			return slot;
	return 0;
}

void Actor::naturalHealInjuries(int intelligence, int heal_rate, bool cancerous_growth, double t) {
	int bits = injuries();
	if(!bits)
		return;
	// 0x57c91f: (seed >> 16) & 0x7fff scaled by 1/32768
	float u = float(std::rand() & 0x7fff) * (1.0f / 32768.0f);
	int left = naturalHealInjuries(bits, t, cancerous_growth, heal_rate, intelligence, u);
	if(left != bits)
		healInjuries(bits & ~left);
}

void Actor::clearInjuries() {
	m_injuries = 0;
	if(auto *sp = SinglePlayerMode::activeInstance())
		if(SoldierRPG *rpg = sp->soldierRPGForEntity(ref())) {
			rpg->injuries = 0;
			rpg->crippled_arm = rpg->crippled_leg = false;
		}
}

void Actor::applyStun(float seconds) {
	// Retail 0x551960: stun end = max(stun end, now) + seconds; stuns stack
	bool was_stunned = isStunned();
	m_stun_timer = retailStunAfterHit(m_stun_timer, seconds);
	if(!was_stunned)
		combat_text::popup(ref(), locale::get("POPUP_stunned", "Stunned"));
}

int Actor::statusHitModifier(bool as_target) const {
	// BOS.exe 0x615e80 (0x61794a..0x6179e2), status vfuncs of the unit (vtable 0x80c1d0):
	// 0x42c/0x430 crippled right/left leg, 0x434/0x438 right/left arm, 0x43c blind,
	// 0x440 winded, 0x444 immobile, 0x448 concussed.
	// Attacker: -20 for a crippled arm, -50 blind, -30 winded or concussed. Retail bug C2:
	// 0x615e80 tested the left arm (0x438) twice, so a crippled right arm gave no penalty;
	// fixed: either arm (0x434 or 0x438), as the bystander hit 0x617b90 tests both arms.
	// Target: +40 immobile, else +20 for a crippled leg; +10 winded or concussed.
	// Stunned is not a term. A Rabid unit's getters report no injury (combat10).
	int bits = effectiveInjuries();
	int mod = 0;
	if(as_target) {
		if(isImmobile())
			mod += 40;
		else if(bits & injury_legs)
			mod += 20;
		if(bits & (injury_winded_any | injury_concussed))
			mod += 10;
		return mod;
	}
	return -retailAttackerStatusHitPenalty(bits & injury_right_arm, bits & injury_left_arm,
										   bits & injury_blinded,
										   bits & (injury_winded_any | injury_concussed));
}

bool Actor::rollRetailCriticalFailure(const Actor *target) {
	int luck = 5;
	bool jinxed = false, reaper = false, robot_no_beta = false;
	if(const SoldierRPG *rpg = combatSheet()) {
		luck = rpg->lck;
		auto traits = retailCritFailTraits(*rpg);
		robot_no_beta = !traits.can_crit_fail;
		jinxed = hasEntry(rpg->traits, "Jinxed");
		reaper = hasEntry(rpg->traits, "Fear the Reaper");
	} else {
		retailNpcLuck(luck);
		jinxed = retailNpcTrait(retail_trait_jinxed);
		reaper = retailNpcTrait(18);					// fearTheReaper (+0x135)
		robot_no_beta = retailNpcTrait(30) && !retailNpcTrait(25); // RobotHumanoid, betaSoftware
	}
	if(target && !jinxed) {
		if(const SoldierRPG *trpg = target->combatSheet())
			jinxed = hasEntry(trpg->traits, "Jinxed");
		else
			jinxed = target->retailNpcTrait(retail_trait_jinxed);
	}
	int chance = retailCriticalFailureChance(luck, jinxed, reaper, robot_no_beta);
	// 0x611a98: chance - trunc(draw(0, 100)) > 0
	return chance - int(random() * 100.0f) > 0;
}

CritResult Actor::rollRetailCritical(const Actor &target, const Weapon &weapon, int aim_zone,
									 bool hth) {
	CritResult none;
	if(target.isDead() || target.isDying())
		return none;
	auto rnd = [this]() { return random(); };

	const auto *sp = SinglePlayerMode::activeInstance();
	const SoldierRPG *rpg = combatSheet();
	const SoldierRPG *trpg = target.combatSheet();

	const AttackMode *mode = currentAttackMode();
	const WeaponMode *wmode = nullptr;
	if(!weapon.isDummy() || weapon.proto().modes.size()) {
		if(mode)
			wmode = weapon.proto().findMode(*mode);
		if(!wmode && !weapon.proto().modes.empty())
			wmode = &weapon.proto().modes.front();
	}

	RetailCritChanceParams p;
	if(rpg) {
		RetailDerivedStats derived = retailDerivedStats(*rpg);
		p.crit_stat = derived.crit_chance;
		p.doctor = rpg->skills[(int)SkillId::doctor];
		p.science = rpg->skills[(int)SkillId::science];
		p.strength = rpg->str;
		p.sneaking = rpg->sneaking;
		p.jinxed = hasEntry(rpg->traits, "Jinxed");
		p.slayer = hasEntry(rpg->perks, "Slayer");
		p.weapon_skill = sheetWeaponSkill(*rpg, weapon, wmode ? wmode->skill : string());
	} else {
		// Actors without retail Attributes: Critical Chance = LK 5, ST 5, weapon skill 50.
		p.crit_stat = 5;
		p.weapon_skill = 50;
		// Converted maps carry the retail ST, LK and skills of each NPC
		int unarmed = 0, str = 0, value = 0;
		if(retailNpcUnarmed(unarmed, str)) {
			p.strength = str;
			if(weapon.isDummy() || weapon.classId() == WeaponClass::unarmed)
				p.weapon_skill = unarmed;
		}
		if(retailNpcSkill(weaponSkillIndex(weapon, wmode ? wmode->skill : string()), value))
			p.weapon_skill = value;
		if(retailNpcSkill((int)SkillId::doctor, value))
			p.doctor = value;
		if(retailNpcSkill((int)SkillId::science, value))
			p.science = value;
		if(retailNpcLuck(value))
			p.crit_stat = value; // retail Critical Chance = LK (0x6088d0)
		p.jinxed |= retailNpcTrait(retail_trait_jinxed);
	}
	if(trpg) {
		p.jinxed |= hasEntry(trpg->traits, "Jinxed");
	} else if(target.retailNpcTrait(retail_trait_jinxed)) {
		p.jinxed = true;
	}
	if(trpg) {
		p.target_unarmed = trpg->skills[(int)SkillId::unarmed];
		p.target_melee = trpg->skills[(int)SkillId::melee];
	} else {
		int value = 0;
		if(target.retailNpcSkill((int)SkillId::unarmed, value))
			p.target_unarmed = value;
		if(target.retailNpcSkill((int)SkillId::melee, value))
			p.target_melee = value;
	}
	p.location = retailLocationFromAimZone(aim_zone, random());
	p.mode_crit = wmode ? wmode->crit_chance : 0;
	p.target_prone = target.stance() == Stance::prone;
	p.target_down = target.m_order && target.m_order->typeId() == OrderTypeId::get_hit;
	float3 to_target = target.pos() - pos();
	float2 dir2(to_target.x, to_target.z);
	p.distance_tiles = length(dir2) / world_units_per_retail_tile;
	if(length(dir2) > 0.01f)
		p.from_behind = dot(target.actualDir(), dir2 / length(dir2)) > 0.0f;
	p.target_organic = target.isOrganic();
	p.target_ac = target.armorClass();
	p.unarmed = weapon.classId() == WeaponClass::unarmed ||
				(mode && (*mode == AttackMode::punch || *mode == AttackMode::kick));

	bool better_crits = rpg && hasEntry(rpg->perks, "Better Criticals");
	bool heavy_handed = rpg && hasEntry(rpg->traits, "Heavy Handed");

	CritResult out;
	out.location = p.location;
	bool any_crit = false;

	// General table (0x61A420)
	int margin = retailGeneralCritChance(p) - retailRandInt(0.0f, 100.0f, rnd);
	if(margin <= 0 && rpg) {
		RangeClass rc = wmode ? wmode->range_class : RangeClass::short_range;
		if(hth && p.slayer) // Slayer: Hand2Hand range class
			margin = retailRandInt(1.0f, 100.0f, rnd);
		else if(!hth && hasEntry(rpg->perks, "Sniper") &&
				(rc == RangeClass::long_range || rc == RangeClass::scoped) &&
				luckRoll(rpg->lck, random()))
			margin = retailRandInt(1.0f, 100.0f, rnd);
	}
	if(margin > 0) {
		int roll = retailCritEffectRoll(margin, better_crits, heavy_handed, rnd);
		out.merge(rollRetailCrit(CritTable::general, p.location, roll, rnd));
		any_crit = true;
	}
	// HtH table (0x61AB00)
	if(hth) {
		int hth_margin = retailHtHCritChance(p) - retailRandInt(0.0f, 100.0f, rnd);
		if(hth_margin > 0) {
			int roll = retailCritEffectRoll(hth_margin, better_crits, heavy_handed, rnd);
			out.merge(rollRetailCrit(p.unarmed ? CritTable::unarmed : CritTable::melee,
									 p.location, roll, rnd));
			any_crit = true;
		}
	}
	if(!any_crit)
		return none;

	// Bonehead: knock-out chance -50% (first rank), -25% more after (gui/pip/bonehead.txt)
	if(out.knockout && sp && sp->resistsKnockout(target.ref(), random()))
		out.knockout = false;
	out.finalize();
	int target_luck = trpg ? trpg->lck : 5;
	out.dmg_mult = retailCritDamageMultiplier(out, luckRoll(target_luck, random()), rnd);
	return out;
}

bool Actor::dropEquippedWeapon(bool destroy) {
	const Weapon &weapon = m_inventory.weapon();
	if(weapon.isDummy() || weapon == m_inventory.dummyWeapon() || !weapon.proto().lootable)
		return false;
	Item item = weapon; // a dropped gun keeps its loaded ammo
	m_inventory.consumeHand(m_inventory.activeHand(), 1);
	if(!destroy)
		addNewEntity<ItemEntity>(pos(), item, 1);
	return true;
}

bool Actor::breakEquippedWeapon() {
	int hand = m_inventory.activeHand();
	Item item = m_inventory.handItem(hand);
	if(item.isDummy() || item.type() != ItemType::weapon || !item.proto().lootable)
		return false;
	item.setBroken(true);
	m_inventory.replaceHandItem(hand, item);
	return true;
}

void Actor::applyRetailCritical(Actor &target, const CritResult &cr, const float3 &dir) {
	if(!cr.any() || target.isDead())
		return;
	int bits = 0;
	if(cr.winded)
		bits |= injury_winded;
	if(cr.concussed)
		bits |= injury_concussed;
	if(cr.blind)
		bits |= injury_blinded;
	if(cr.cripple_arm)
		bits |= cr.right_side ? injury_right_arm : injury_left_arm;
	if(cr.cripple_leg)
		bits |= cr.right_side ? injury_right_leg : injury_left_leg;
	if(bits)
		target.addInjuries(bits);

	// CriticalHitDropWeapon "smacking his weapon out of his hands"; CriticalHitWeaponDamage
	// "destroying his means of attack" (FreeFT has no item condition: the weapon is destroyed).
	if(cr.weapon_damage)
		target.dropEquippedWeapon(true);
	else if(cr.drop_weapon)
		target.dropEquippedWeapon(false);

	if((cr.knockdown || cr.knockout) && !target.isDying()) {
		float3 knock_dir(dir.x, 0.0f, dir.z);
		float len = length(knock_dir);
		// FreeFT fall animation parameters (retail knock-back distance / durations ❓)
		float force_mag = cr.knockout ? 9.0f : 7.0f;
		float3 knock_force = len > 0.01f ? (knock_dir / len) * force_mag :
										   float3(force_mag, 0.0f, 0.0f);
		float stun_time = cr.knockout ? 4.5f : 2.5f;
		target.setOrder(POrder(new GetHitOrder(knock_force, stun_time)), true);
	}
}

}

namespace game {

bool Actor::burrowedWakeNearby() const {
	if(m_dormancy != Dormancy::burrowed || !world())
		return false;
	constexpr float radius = 11.180340f * world_units_per_retail_tile; // sqrt(125) tiles
	float2 center = boundingBox().center().xz();
	vector<ObjectRef> objs;
	findAll(objs, FBox(float3(center.x - radius, -1000.0f, center.y - radius),
					   float3(center.x + radius, 1000.0f, center.y + radius)),
			{Flags::actor, ref()});
	for(auto oref : objs) {
		const Actor *other = const_cast<Actor *>(this)->refEntity<Actor>(oref);
		if(!other || other->isDead() || other->isDying() ||
		   !world()->factionsHostile(factionId(), other->factionId()))
			continue;
		if(distance(other->boundingBox().center().xz(), center) <= radius)
			return true;
	}
	return false;
}

}

namespace game {

RetailUseReason Actor::retailCanUse(const Item &item, int slot, Maybe<AttackMode> mode) const {
	RetailUseParams p;
	p.slot = slot;
	p.broken = item.isBroken();
	int bits = effectiveInjuries(); // Rabid: the getters report nothing
	p.left_arm_crippled = bits & injury_left_arm;
	p.right_arm_crippled = bits & injury_right_arm;
	p.leg_crippled = bits & injury_legs;
	if(item.type() == ItemType::weapon && !item.isDummy()) {
		Weapon weapon(item);
		p.weapon = true;
		p.allowed = canEquipItem(item);
		// Natural weapons (punch / kick protos) carry the unarmed progression instead
		if(slot != RetailUseParams::punch && slot != RetailUseParams::kick &&
		   weapon.classId() != WeaponClass::unarmed) {
			p.min_strength = weapon.proto().min_str;
			const WeaponMode *wmode = mode ? weapon.proto().findMode(*mode) : nullptr;
			if(!wmode && !weapon.proto().modes.empty())
				wmode = &weapon.proto().modes.front();
			// Retail bug C16: retail also gave Bracing to energyWeapons modes; fixed: Big Guns
			// only ("+2 ST for the purpose of firing large guns", perk.txt)
			p.big_guns_skill = wmode && wmode->skill == "bigGuns";
			p.standing = m_stance == Stance::stand;
			if(const SoldierRPG *rpg = combatSheet()) {
				p.strength = rpg->str;
				p.weapon_handling = retailPerkRank(*rpg, "Weapon Handling");
				p.bracing = retailPerkRank(*rpg, "Bracing") > 0;
			} else {
				int unarmed = 0, str = 0;
				if(retailNpcUnarmed(unarmed, str))
					p.strength = str;
			}
		}
	} else if(item.type() == ItemType::armour && !item.isDummy()) {
		// Armour Requirements (item vfunc 0x170 = 0x5c1750): the plain SPECIAL, no perk bonus
		// (e.g. diablo_plate ST 75)
		p.allowed = canEquipItem(item);
		p.min_strength = Armour(item).proto().min_str;
		if(const SoldierRPG *rpg = combatSheet()) {
			p.strength = rpg->str;
		} else {
			int unarmed = 0, str = 0;
			if(retailNpcUnarmed(unarmed, str))
				p.strength = str;
		}
	}
	return retailCanUseItem(p);
}

RetailUseReason Actor::retailCanAttackWith(bool kick, Maybe<AttackMode> mode) const {
	if(kick) {
		const WeaponProto *proto = kickWeapon();
		return proto ? retailCanUse(Item(*proto), RetailUseParams::kick, mode) :
					   RetailUseReason::ok;
	}
	int hand = m_inventory.activeHand();
	const Item &item = m_inventory.handItem(hand);
	// 0x5581a0: an empty Hand2 attacks with the natural kick (+0xfa6), an empty Hand1 punches
	if(item.isDummy())
		return m_inventory.handIsKick(hand) ?
				   retailCanUse(m_inventory.handWeapon(hand), RetailUseParams::kick, mode) :
				   retailCanUse(m_inventory.dummyWeapon(), RetailUseParams::punch, mode);
	return retailCanUse(item, hand, mode);
}

int Actor::retailAttackFlags(Maybe<AttackMode> mode, const Entity &target, int hand,
							 const RetailAttackCheck &check) const {
	int active = m_inventory.activeHand();
	if(hand < 0 || hand >= ActorInventory::num_hands)
		hand = active;
	const Item &item = m_inventory.handItem(hand);
	RetailAttackState st;
	if(const Actor *atarget = dynamic_cast<const Actor *>(&target))
		st.target_alive = !atarget->isDead() && !atarget->isDying() && !(atarget->flags() & Flags::inactive);
	st.target_is_self = &target == this;
	// attacker+0x193: the vehicle the unit rides counts as the unit itself. FreeFT's squad
	// vehicle has no entity; its passengers stand in for it (vehicleTargetOf)
	if(auto *sp = SinglePlayerMode::activeInstance(); sp && !st.target_is_self) {
		EntityRef own = sp->vehicleTargetOf(ref());
		st.target_is_own_vehicle =
			own && (target.ref() == own || sp->vehicleTargetOf(target.ref()) == own);
	}
	// 0x378: climbing; 0x37c: a "ready" sequence (none, Fidget, Armed, Breathe, Walk, Run,
	// Burrowed)
	st.climbing = isOneOf(m_action, Action::climb, Action::climb_up, Action::climb_down);
	st.ready = isOneOf(m_action, Action::idle, Action::breathe, Action::fidget, Action::walk,
					   Action::run);
	st.skip_ready = check.skip_ready;
	// 0x434(0) / 0x438(0): both arms (Rabid hides them); 0x450 (+0xfbb): knocked out
	st.arms_crippled = (effectiveInjuries() & injury_arms) == injury_arms;
	st.knocked_out = isOneOf(m_action, Action::fall_back, Action::fallen_back,
							 Action::fall_forward, Action::fallen_forward);
	// 0x6e73e0 / 0x519a10: the first thing on the line from the attacker to the target
	if(check.line_of_fire && world() && !st.target_is_self) {
		FBox abox = boundingBox(), tbox = target.boundingBox();
		float3 from = asXZY(abox.center().xz(), abox.y() + abox.height() * 0.72f);
		float3 to = asXZY(tbox.center().xz(), tbox.y() + tbox.height() * 0.55f);
		auto isect = world()->trace(Segment3F(from, to),
									{Flags::actor | Flags::wall_tile | Flags::door, ref()});
		st.line_blocked = !isect.empty() &&
						  !(isect.isEntity() && ObjectRef(isect).index() == target.ref().index());
	}
	// 0x5581a0: a non-weapon item in the hand is the "weapon" of the check
	bool non_weapon = !item.isDummy() && item.type() != ItemType::weapon;
	Weapon weapon = non_weapon ? m_inventory.dummyWeapon() : m_inventory.handWeapon(hand);
	Maybe<AttackMode> amode = mode;
	if(!amode && !non_weapon) {
		// Mode[0] of the weapon (the default of validateAttackMode)
		for(auto &wmode : weapon.proto().modes)
			if(weapon.attackModes() & wmode.mode) {
				amode = wmode.mode;
				break;
			}
		if(!amode)
			amode = getFirst(weapon.attackModes());
	}
	st.is_weapon = !non_weapon;
	st.mode_enabled = !non_weapon && amode && (weapon.attackModes() & *amode);
	if(st.is_weapon) {
		int slot = !item.isDummy()					 ? hand :
				   m_inventory.handIsKick(hand) ? RetailUseParams::kick :
												   RetailUseParams::punch;
		const Item &use_item = item.isDummy() ? static_cast<const Item &>(weapon) : item;
		st.can_use = retailCanUse(use_item, slot, amode) == RetailUseReason::ok;
	}
	if(st.mode_enabled) {
		AttackMode m = *amode;
		// Weapon vfunc 0x68c; FreeFT keeps the measured empty cattle prod swing (melee modes)
		st.has_ammo = true;
		if(isRanged(m) && weapon.needAmmo() && !item.isDummy()) {
			const WeaponMode *wmode = weapon.proto().findMode(m);
			st.has_ammo = retailWeaponHasAmmo(true, wmode ? wmode->ammo_usage : 1,
											  m_inventory.handAmmo(hand).count);
		}
		FBox target_box = target.boundingBox();
		st.out_of_range = distance(boundingBox(), target_box) > weapon.range(m) + big_epsilon;
		st.too_close = tooCloseFor(weapon, m, target_box.center());
		// 0x5a0 (AP, +0x289) against the mode's cost (weapon vfunc 0x698)
		if(check.ap) {
			float cost = float(weapon.proto().apCost(m));
			if(auto *sp = SinglePlayerMode::activeInstance(); sp && hand == active)
				cost = float(sp->weaponAPCost(this, m, 0));
			st.ap_short = *check.ap < cost;
		}
	}
	return retailAttackCheckFlags(st);
}

bool Actor::retailSentryGateOpen(const Entity &target, int threshold) {
	auto mode = validateAttackMode(none);
	if(!mode)
		return false;
	RetailAttackCheck check;
	check.line_of_fire = false;
	if(retailAttackFlags(*mode, target, -1, check) & attack_bad_range)
		return false;
	return int(estimateHitChance(m_inventory.weapon(), &target) * 100.0f) >= threshold;
}

bool Actor::retailSentryReady(const Entity &target, int hand) const {
	const Item &item = m_inventory.handItem(hand);
	RetailUseReason use =
		!item.isDummy()					? retailCanUse(item, hand) :
		m_inventory.handIsKick(hand) ? retailCanUse(m_inventory.handWeapon(hand), RetailUseParams::kick) :
									   retailCanUse(m_inventory.dummyWeapon(), RetailUseParams::punch);
	RetailAttackCheck check;
	check.line_of_fire = false; // 0x53fed0 reads only flags 0x40 / 0x08
	int flags = retailAttackFlags(none, target, hand, check);
	bool reload = false;
	if(!item.isDummy() && item.type() == ItemType::weapon) {
		Weapon weapon(item);
		if(!m_proto.canUseWeapon(weapon.classId(), m_stance))
			flags |= attack_bad_sequence;
		if(flags & attack_bad_ammo) {
			int entry = m_inventory.findAmmo(weapon);
			reload = entry != -1 && m_inventory[entry].count > 0;
		}
	}
	return retailSentryWeaponReady(use == RetailUseReason::ok, flags, reload);
}

}
