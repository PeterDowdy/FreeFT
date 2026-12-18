// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/weapon.h"

#include "game/ammo.h"
#include "game/combat_rules.h"

namespace game {

static const EnumMap<WeaponSoundType, const char *> s_suffixes = {
	{"", "single", "burst", "reload", "outofammo"}};

static AttackModeFlags parseFlags(const char *string) {
	if(Str(string) == "")
		return {};
	TextParser parser(string);
	EnumFlags<AttackMode> flags, out;
	while(!parser.empty()) {
		parser >> flags;
		out |= flags;
	}
	return out;
}

template <class T, class V>
static bool tryParseOptional(const T &parser, const char *col, V &out) {
	if constexpr(requires(const T &p) { p.has(col); }) {
		if(parser.has(col)) {
			const char *raw = parser.get(col);
			if(raw && raw[0]) {
				out = parser.template get<V>(col);
				return true;
			}
		}
	}
	return false;
}

template <class T>
static bool tryParseOptionalString(const T &parser, const char *col, string &out) {
	if constexpr(requires(const T &p) { p.has(col); }) {
		if(parser.has(col)) {
			const char *raw = parser.get(col);
			if(raw && raw[0]) {
				out = raw;
				return true;
			}
		}
	}
	return false;
}

WeaponProto::WeaponProto(const TupleParser &parser) : ProtoImpl(parser) {
	ammo_class_id = parser("ammo_class_id");
	impact = parser("impact_id");
	projectile = parser("projectile_id");
	class_id = fromString<WeaponClass>(parser("class_id"));
	damage_mod = parser.get<float>("damage_mod");
	attack_modes = parseFlags(parser("attack_modes"));
	max_ammo = parser.get<int>("max_ammo");
	burst_ammo = parser.get<int>("burst_ammo");

	ranged_range = melee_range = 0.0f;
	accuracy = parser.get<float>("accuracy");

	string wid = toLower(id);
	string wname = toLower(name);

	tryParseOptional(parser, "min_dmg", min_dmg);
	tryParseOptional(parser, "max_dmg", max_dmg);

	// Retail AP costs (catalogue §3.2). Preferred source: the retail per-mode
	// `Action Cost (type)` name (e.g. "Ranged Single Cheap"), resolved through the BOS.exe
	// ActionTypes table in combat_rules.cpp. Accepted columns: `ap_type` (all modes) and
	// `ap_type_<mode>` / `action_cost_<mode>` (single, burst, thrust, slash, swing, throwing,
	// punch, kick). Explicit numeric `ap_single`/`ap_burst` columns override the class default.
	{
		string generic;
		if(!tryParseOptionalString(parser, "ap_type", generic))
			tryParseOptionalString(parser, "action_cost", generic);
		for(auto mode : all<AttackMode>) {
			string col_a = string("ap_type_") + toString(mode);
			string col_b = string("action_cost_") + toString(mode);
			string value;
			if(!tryParseOptionalString(parser, col_a.c_str(), value))
				tryParseOptionalString(parser, col_b.c_str(), value);
			if(value.empty())
				value = generic;
			ap_types[mode] = value;
		}
	}

	// Class defaults = the retail Action Cost (type) used by most retail weapons of that class
	// (entities.jsonl): pistols/SMGs/rifles/heavy single "Ranged Single" 4, every burst
	// "Ranged Burst" 5, rockets "Ranged Single Expensive" 6, knives "Melee Cheap" 3,
	// clubs/spears "Melee" 4, punch "H2H (Punch)" 3. Per-weapon exceptions (cheap pistols 3,
	// sledges 5, ...) come from the ap_type columns.
	if(!tryParseOptional(parser, "ap_single", ap_single)) {
		switch(class_id) {
		case WeaponClass::unarmed:
		case WeaponClass::knife:
			ap_single = 3;
			break;
		case WeaponClass::club:
		case WeaponClass::spear:
		case WeaponClass::pistol:
		case WeaponClass::smg:
		case WeaponClass::rifle:
		case WeaponClass::heavy:
		case WeaponClass::minigun:
			ap_single = 4;
			break;
		case WeaponClass::rocket:
			ap_single = 6;
			break;
		}
	}

	if(!tryParseOptional(parser, "ap_burst", ap_burst))
		ap_burst = 5; // "Ranged Burst"

	// Retail `reload` is a flat 2 AP for every weapon.
	if(!tryParseOptional(parser, "ap_reload", ap_reload))
		ap_reload = 2;

	if(!tryParseOptional(parser, "min_str", min_str)) {
		switch(class_id) {
		case WeaponClass::minigun:
		case WeaponClass::rocket:
			min_str = 7;
			break;
		case WeaponClass::heavy:
			min_str = 6;
			break;
		case WeaponClass::rifle:
			min_str = 5;
			break;
		case WeaponClass::smg:
		case WeaponClass::spear:
			min_str = 4;
			break;
		case WeaponClass::pistol:
		case WeaponClass::club:
			min_str = 3;
			break;
		case WeaponClass::knife:
			min_str = 2;
			break;
		case WeaponClass::unarmed:
			min_str = 1;
			break;
		}
	}

	if(!tryParseOptional(parser, "pellets", pellets)) {
		if(wid.find("shotgun") != string::npos || wname.find("shotgun") != string::npos)
			pellets = 5;
		else
			pellets = 1;
	}
	pellets = max(1, pellets);

	if(!tryParseOptionalString(parser, "weapon_perk", weapon_perk)) {
		if(wid.find("sniper") != string::npos || wname.find("sniper") != string::npos)
			weapon_perk = "long_range";
		else if(wid.find("gauss") != string::npos || wname.find("gauss") != string::npos ||
				wid.find("pulse") != string::npos || wname.find("pulse") != string::npos)
			weapon_perk = "penetrate";
		else if(wid.find("sledge") != string::npos || wname.find("sledge") != string::npos ||
				wid.find("power_fist") != string::npos)
			weapon_perk = "knockback";
	}

	// Retail per-mode `Range Class` (Short / Long / Scoped / OnlyLong). Optional `range_class`
	// column; without it the FreeFT long_range weapon perk (sniper rifles) maps to Scoped.
	{
		string rc;
		tryParseOptionalString(parser, "range_class", rc);
		rc = toLower(rc);
		if(rc == "long")
			range_class = 1;
		else if(rc == "scoped")
			range_class = 2;
		else if(rc == "onlylong" || rc == "only long" || rc == "only_long")
			range_class = 3;
		else if(rc.empty() && weapon_perk == "long_range")
			range_class = 2;
		else
			range_class = 0;
	}

	if(!tryParseOptional(parser, "cost", cost)) {
		int base_cost = 0;
		switch(class_id) {
		case WeaponClass::unarmed:
			base_cost = 0;
			break;
		case WeaponClass::knife:
			base_cost = 50;
			break;
		case WeaponClass::club:
			base_cost = 80;
			break;
		case WeaponClass::spear:
			base_cost = 100;
			break;
		case WeaponClass::pistol:
			base_cost = 350;
			break;
		case WeaponClass::smg:
			base_cost = 800;
			break;
		case WeaponClass::rifle:
			base_cost = 1200;
			break;
		case WeaponClass::heavy:
			base_cost = 2500;
			break;
		case WeaponClass::minigun:
			base_cost = 3800;
			break;
		case WeaponClass::rocket:
			base_cost = 4000;
			break;
		}
		cost = int(base_cost * max(0.5f, damage_mod));
	}

	const char *sound_prefix = parser("sound_prefix");
	for(auto wstype : all<WeaponSoundType>) {
		char name[256];
		snprintf(name, sizeof(name), "%s%s", sound_prefix, s_suffixes[wstype]);
		sound_ids[wstype] = SoundId(name);
	}
	if(!sound_ids[WeaponSoundType::normal].isValid())
		sound_ids[WeaponSoundType::normal] = sound_ids[WeaponSoundType::fire_single];
}

void WeaponProto::link() {
	projectile.link();
	impact.link();

	auto projectile_modes = AttackMode::single | AttackMode::burst | AttackMode::throwing;

	if(attack_modes & projectile_modes) {
		ASSERT(projectile.isValid());
		ranged_range = projectile->max_range;
	}

	if(attack_modes & ~projectile_modes) {
		ASSERT(impact.isValid());
		melee_range = impact->range;
	}

	if(min_dmg <= 0.0f && max_dmg <= 0.0f) {
		float base_dmg = 0.0f;
		if(projectile.isValid() && projectile->impact.isValid())
			base_dmg = projectile->impact->damage * damage_mod;
		else if(impact.isValid())
			base_dmg = impact->damage * damage_mod;

		if(base_dmg > 0.0f) {
			min_dmg = max(1.0f, floorf(base_dmg * 0.75f));
			max_dmg = max(min_dmg, ceilf(base_dmg * 1.25f));
		}
	} else if(max_dmg < min_dmg) {
		max_dmg = min_dmg;
	}
}

float Weapon::range(AttackMode mode) const {
	return isRanged(mode) ? proto().ranged_range : proto().melee_range;
}

bool Weapon::canKick() const {
	return isOneOf(classId(), WeaponClass::unarmed, WeaponClass::knife, WeaponClass::pistol,
				   WeaponClass::club);
}

bool Weapon::hasMeleeAttack() const {
	for(auto mode : all<AttackMode>)
		if(isMelee(mode) && (proto().attack_modes & mode))
			return true;
	return false;
}

bool Weapon::hasRangedAttack() const {
	for(auto mode : all<AttackMode>)
		if(isRanged(mode) && (proto().attack_modes & mode))
			return true;
	return false;
}

bool Weapon::canUseAmmo(const Item &item) const {
	return needAmmo() && item.type() == ItemType::ammo &&
		   Ammo(item).classId() == proto().ammo_class_id;
}

float Weapon::estimateDamage(bool include_burst) const {
	//TODO: this function should take some parameters to be mor accurate?

	if(proto().projectile) {
		const ProjectileProto &projectile = *proto().projectile;
		return projectile.impact->damage * proto().damage_mod *
			   max(1, include_burst ? proto().burst_ammo : 1);
	}
	if(proto().impact) {
		return proto().impact->damage * proto().damage_mod;
	}

	return 0.0f;
}

float Weapon::estimateProjectileTime(float distance) const {
	float time = 0.0f;

	if(proto().projectile) {
		const ProjectileProto &projectile = *proto().projectile;
		time += distance / projectile.speed;
	}

	return time;
}

const string Weapon::paramDesc() const {
	TextFormatter out;
	out.stdFormat("Damage: %.0f", estimateDamage(false));
	if(proto().burst_ammo > 1)
		out(" (x%)", proto().burst_ammo);
	out("\n");
	if(needAmmo())
		out("Max ammo: %\n", maxAmmo());
	if(hasRangedAttack())
		out.stdFormat("Accuracy: %.0f", proto().accuracy);
	return string(out.text());
}

int WeaponProto::apCost(AttackMode mode) const {
	if(const RetailActionType *type = findRetailActionType(ap_types[mode].c_str()))
		return type->cost;
	switch(mode) {
	case AttackMode::burst:
		return ap_burst;
	case AttackMode::kick:
		return retailActionCost("H2H (Kick)", 4);
	case AttackMode::throwing:
		return class_id == WeaponClass::spear || class_id == WeaponClass::knife ?
				   retailActionCost("Throw", 3) :
				   ap_single;
	default:
		return ap_single;
	}
}

}
