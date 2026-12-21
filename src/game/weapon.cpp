// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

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

int retailApCost(ApCostType type) {
	// BOS.exe action-cost table @0x8a8a34
	static const EnumMap<ApCostType, int> costs = {{
		6, // h2h_jab
		4, // kick
		3, // punch
		4, // side_kick
		8, // h2h_exp_jab
		4, // h2h_exp_punch
		6, // h2h_exp_side_kick
		3, // melee_cheap
		4, // melee
		5, // melee_exp
		5, // ranged_burst
		6, // ranged_spray
		3, // ranged_single_cheap
		4, // ranged_single
		6, // ranged_single_exp
		4, // set_trap
		3, // throw_cheap
		6, // throw_exp
	}};
	return costs[type];
}

vector<WeaponMode> parseWeaponModes(Str text) {
	vector<WeaponMode> out;
	string str(text);
	size_t pos = 0;
	while(pos < str.size()) {
		size_t end = str.find(';', pos);
		if(end == string::npos)
			end = str.size();
		string entry = str.substr(pos, end - pos);
		pos = end + 1;
		if(entry.empty())
			continue;

		vector<string> fields;
		size_t fpos = 0;
		while(true) {
			size_t fend = entry.find('|', fpos);
			fields.emplace_back(entry.substr(fpos, fend == string::npos ? string::npos : fend - fpos));
			if(fend == string::npos)
				break;
			fpos = fend + 1;
		}
		fields.resize(13);

		auto toFloat = [](const string &s, float def) { return s.empty() ? def : (float)atof(s.c_str()); };
		auto toInt = [](const string &s, int def) { return s.empty() ? def : atoi(s.c_str()); };

		WeaponMode mode;
		mode.mode = fromString<AttackMode>(fields[0].c_str());
		mode.name = fields[1];
		if(!fields[2].empty())
			mode.range_class = fromString<RangeClass>(fields[2].c_str());
		mode.max_range = toFloat(fields[3], 0.0f);
		mode.ammo_usage = toInt(fields[4], 1);
		if(!fields[5].empty())
			mode.ap_type = fromString<ApCostType>(fields[5].c_str());
		mode.can_call_shot = toInt(fields[6], 0) != 0;
		mode.damage_mult = toFloat(fields[7], 1.0f);
		mode.crit_chance = toInt(fields[8], 0);
		if(!fields[9].empty())
			mode.spread = fromString<SpreadType>(fields[9].c_str());
		mode.skill = fields[10];
		mode.knockover_mult = toFloat(fields[11], 1.0f);
		mode.destroy_on_use = toInt(fields[12], 0) != 0;
		out.emplace_back(std::move(mode));
	}
	return out;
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

	bool has_min_dmg = tryParseOptional(parser, "min_dmg", min_dmg);
	bool has_max_dmg = tryParseOptional(parser, "max_dmg", max_dmg);
	zero_damage = has_min_dmg && has_max_dmg && min_dmg == 0.0f && max_dmg == 0.0f;

	{
		string modes_text;
		if(tryParseOptionalString(parser, "modes", modes_text))
			modes = parseWeaponModes(modes_text);
		string text;
		if(tryParseOptionalString(parser, "damage_type", text))
			damage_type = fromString<DamageType>(text.c_str());
		if(tryParseOptionalString(parser, "special_damage", text))
			special_damage = fromString<SpecialDamage>(text.c_str());
		if(tryParseOptionalString(parser, "unarmed_req", text))
			unarmed_req = parseUnarmedReq(text);
	}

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

		// Retail: range comes from the weapon mode, not from the projectile type
		float retail_range = 0.0f;
		for(auto &mode : modes)
			if(isRanged(mode.mode) && (attack_modes & mode.mode))
				retail_range = max(retail_range, mode.max_range * retail_tile_units);
		if(retail_range > 0.0f)
			ranged_range = retail_range;
	}

	if(attack_modes & ~projectile_modes) {
		ASSERT(impact.isValid());
		melee_range = impact->range;
	}

	if(min_dmg <= 0.0f && max_dmg <= 0.0f && !zero_damage) {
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

const WeaponMode *WeaponProto::findMode(AttackMode mode) const {
	for(auto &wmode : modes)
		if(wmode.mode == mode)
			return &wmode;
	return nullptr;
}

int WeaponProto::apCost(AttackMode mode) const {
	if(auto *wmode = findMode(mode))
		return retailApCost(wmode->ap_type);
	// Fallbacks: retail-majority class defaults (catalogue §3.2).
	if(mode == AttackMode::burst)
		return ap_burst > 0 ? ap_burst : 5;
	if(mode == AttackMode::kick)
		return retailActionCost("H2H (Kick)", 4);
	if(mode == AttackMode::throwing && (class_id == WeaponClass::spear || class_id == WeaponClass::knife))
		return retailActionCost("Throw", 3);
	return ap_single > 0 ? ap_single : (isRanged(mode) ? 4 : 3);
}

float WeaponProto::maxRange(AttackMode mode) const {
	if(isRanged(mode)) {
		if(auto *wmode = findMode(mode); wmode && wmode->max_range > 0.0f)
			return wmode->max_range * retail_tile_units;
		return ranged_range;
	}
	return melee_range;
}

float WeaponProto::retailModeRangeTiles(AttackMode mode) const {
	if(auto *wmode = findMode(mode); wmode && wmode->max_range > 0.0f)
		return wmode->max_range;
	return isRanged(mode) ? maxRange(mode) / retail_tile_units : 1.0f;
}

int WeaponProto::retailDisplayRange() const {
	float tiles = 0.0f;
	for(auto &mode : modes)
		if(attack_modes & mode.mode)
			tiles = max(tiles, mode.max_range);
	if(tiles <= 0.0f)
		tiles = (ranged_range > 0.0f ? ranged_range : melee_range) / retail_tile_units;
	return max(1, (int)std::lround(tiles));
}

bool WeaponProto::canCallShot(AttackMode mode) const {
	if(auto *wmode = findMode(mode))
		return wmode->can_call_shot;
	return mode != AttackMode::burst;
}

float WeaponProto::modeDamageMult(AttackMode mode) const {
	auto *wmode = findMode(mode);
	return wmode ? wmode->damage_mult : 1.0f;
}

int WeaponProto::ammoUsage(AttackMode mode) const {
	if(auto *wmode = findMode(mode))
		return wmode->ammo_usage;
	return mode == AttackMode::burst ? max(1, burst_ammo) : 1;
}

Maybe<AttackMode> WeaponProto::alternateMeleeMode() const {
	int count = 0;
	for(auto &wmode : modes)
		if(isMelee(wmode.mode) && (attack_modes & wmode.mode) && ++count == 2)
			return wmode.mode;
	return none;
}

float Weapon::range(AttackMode mode) const { return proto().maxRange(mode); }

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


}
