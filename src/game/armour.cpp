// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/armour.h"

namespace game {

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

static bool isNormalDamage(DamageType dt) {
	return dt == DamageType::bludgeoning || dt == DamageType::slashing ||
		   dt == DamageType::piercing || dt == DamageType::bullet;
}

int ArmourProto::damageTypeSlot(DamageType type) {
	if(isNormalDamage(type))
		return 0;
	switch(type) {
	case DamageType::laser:
		return 1;
	case DamageType::fire:
		return 2;
	case DamageType::plasma:
		return 3;
	case DamageType::explosive:
		return 4;
	case DamageType::electric:
		return 5;
	case DamageType::gas:
		return 7;
	default:
		return 6;
	}
}

int ArmourProto::effect(Str attrib_name) const {
	for(auto &[name, value] : effects)
		if(name == attrib_name)
			return value;
	return 0;
}

ArmourProto::ArmourProto(const TupleParser &parser) : ProtoImpl(parser) {
	damage_resistance = parser.get<float>("damage_resistance");
	melee_mod = parser.get<float>("melee_mod");
	class_id = fromString<ArmourClass>(parser("class_id"));
	sound_prefix = parser("sound_prefix");

	string aid = toLower(id);
	if(!tryParseOptional(parser, "armor_class", armor_class)) {
		if(class_id == ArmourClass::power || aid.find("power") != string::npos)
			armor_class = 25;
		else if(class_id == ArmourClass::environmental || aid.find("combat") != string::npos ||
				aid.find("environmental") != string::npos)
			armor_class = 20;
		else if(class_id == ArmourClass::leather || aid.find("leather") != string::npos)
			armor_class = 15;
		else if(class_id == ArmourClass::metal || aid.find("metal") != string::npos ||
				aid.find("mutant") != string::npos || aid.find("ghoul") != string::npos)
			armor_class = 10;
		else
			armor_class = clamp(int(damage_resistance * 40.0f), 0, 25);
	}

	static constexpr const char *s_dt_cols[num_slots] = {
		"dt_normal", "dt_laser", "dt_fire", "dt_plasma", "dt_explosive", "dt_electric", "dt_emp",
		"dt_gas"};
	static constexpr const char *s_dr_cols[num_slots] = {
		"dr_normal", "dr_laser", "dr_fire", "dr_plasma", "dr_explosive", "dr_electric", "dr_emp",
		"dr_gas"};
	static constexpr DamageType s_slot_types[num_slots] = {
		DamageType::bullet,    DamageType::laser,    DamageType::fire, DamageType::plasma,
		DamageType::explosive, DamageType::electric, DamageType::electric, DamageType::gas};

	for(int i = 0; i < num_slots; i++) {
		has_custom_dt[i] = tryParseOptional(parser, s_dt_cols[i], dt[i]);
		has_custom_dr[i] = tryParseOptional(parser, s_dr_cols[i], dr[i]);
	}

	tryParseOptional(parser, "min_str", min_str);
	if(parser.has("effects")) {
		// Format: "name:value name:value ..."
		TextParser eparser(parser("effects"));
		while(!eparser.empty()) {
			string token;
			eparser >> token;
			auto colon = token.find(':');
			if(colon != string::npos)
				effects.emplace_back(token.substr(0, colon), atoi(token.c_str() + colon + 1));
		}
	}

	// Populate fallback class DT/DR values for any slot without explicit table columns
	for(int i = 0; i < num_slots; i++) {
		if(!has_custom_dt[i])
			dt[i] = damageThreshold(s_slot_types[i]);
		if(!has_custom_dr[i])
			dr[i] = damageResistance(s_slot_types[i]);
	}

	if(!tryParseOptional(parser, "cost", cost)) {
		if(aid.empty() || aid == "_dummy_armour")
			cost = 0;
		else if(class_id == ArmourClass::power || aid.find("power") != string::npos)
			cost = 12500;
		else if(class_id == ArmourClass::environmental || aid.find("combat") != string::npos ||
				aid.find("environmental") != string::npos)
			cost = 4500;
		else if(class_id == ArmourClass::metal || aid.find("metal") != string::npos)
			cost = 1900;
		else if(class_id == ArmourClass::leather || aid.find("leather") != string::npos)
			cost = 700;
		else
			cost = max(0, int(damage_resistance * 3000.0f));
	}
}

float ArmourProto::damageThreshold(DamageType type) const {
	int slot = damageTypeSlot(type);
	if(has_custom_dt[slot])
		return max(0.0f, dt[slot]);

	if(class_id == ArmourClass::none && damage_resistance <= 0.0f)
		return 0.0f;

	string aid = toLower(id);
	ArmourClass eff_class = class_id;
	if(eff_class == ArmourClass::none) {
		if(aid.find("power") != string::npos)
			eff_class = ArmourClass::power;
		else if(aid.find("environmental") != string::npos)
			eff_class = ArmourClass::environmental;
		else if(aid.find("metal") != string::npos || aid.find("mutant") != string::npos ||
				aid.find("ghoul") != string::npos)
			eff_class = ArmourClass::metal;
		else if(aid.find("leather") != string::npos)
			eff_class = ArmourClass::leather;
	}

	switch(eff_class) {
	case ArmourClass::power:
		if(isNormalDamage(type))
			return 12.0f;
		if(type == DamageType::laser)
			return 10.0f;
		if(type == DamageType::plasma)
			return 8.0f;
		if(type == DamageType::fire || type == DamageType::explosive)
			return 10.0f;
		if(type == DamageType::electric)
			return 6.0f;
		return 8.0f;
	case ArmourClass::environmental:
		if(type == DamageType::fire || type == DamageType::electric)
			return 8.0f;
		if(isNormalDamage(type) || type == DamageType::plasma || type == DamageType::explosive)
			return 5.0f;
		if(type == DamageType::laser)
			return 4.0f;
		return 4.0f;
	case ArmourClass::metal:
		if(type == DamageType::laser)
			return 6.0f;
		if(isNormalDamage(type) || type == DamageType::explosive)
			return 4.0f;
		if(type == DamageType::plasma)
			return 3.0f;
		if(type == DamageType::fire)
			return 2.0f;
		return 0.0f;
	case ArmourClass::leather:
		if(isNormalDamage(type))
			return 2.0f;
		return 0.0f;
	case ArmourClass::none:
		return max(0.0f, damage_resistance * 10.0f);
	}
	return 0.0f;
}

float ArmourProto::damageResistance(DamageType type) const {
	int slot = damageTypeSlot(type);
	if(has_custom_dr[slot])
		return clamp(dr[slot], 0.0f, 0.90f);

	if(class_id == ArmourClass::none && damage_resistance <= 0.0f)
		return 0.0f;

	float base = clamp(damage_resistance, 0.0f, 0.85f);
	string aid = toLower(id);
	ArmourClass eff_class = class_id;
	if(eff_class == ArmourClass::none) {
		if(aid.find("power") != string::npos)
			eff_class = ArmourClass::power;
		else if(aid.find("environmental") != string::npos)
			eff_class = ArmourClass::environmental;
		else if(aid.find("metal") != string::npos || aid.find("mutant") != string::npos ||
				aid.find("ghoul") != string::npos)
			eff_class = ArmourClass::metal;
		else if(aid.find("leather") != string::npos)
			eff_class = ArmourClass::leather;
	}

	switch(eff_class) {
	case ArmourClass::power:
		if(type == DamageType::laser)
			return max(base, 0.60f);
		if(type == DamageType::fire)
			return max(base, 0.55f);
		if(isNormalDamage(type) || type == DamageType::explosive)
			return max(base, 0.50f);
		if(type == DamageType::plasma)
			return max(base, 0.45f);
		if(type == DamageType::electric)
			return max(base, 0.40f);
		return max(base, 0.45f);
	case ArmourClass::environmental:
		if(type == DamageType::fire || type == DamageType::electric)
			return max(base, 0.65f);
		if(type == DamageType::plasma || type == DamageType::explosive)
			return max(base, 0.40f);
		if(isNormalDamage(type) || type == DamageType::laser)
			return max(base, 0.35f);
		return max(base, 0.35f);
	case ArmourClass::metal:
		if(type == DamageType::laser)
			return max(base, 0.55f);
		if(isNormalDamage(type))
			return max(base, 0.30f);
		if(type == DamageType::plasma || type == DamageType::explosive)
			return max(base, 0.25f);
		if(type == DamageType::fire)
			return 0.15f;
		if(type == DamageType::electric)
			return 0.10f;
		return base;
	case ArmourClass::leather:
		if(isNormalDamage(type))
			return max(base, 0.20f);
		if(type == DamageType::fire || type == DamageType::explosive)
			return max(base, 0.15f);
		return max(base, 0.10f);
	case ArmourClass::none:
		return base;
	}
	return base;
}

const string Armour::paramDesc() const {
	TextFormatter out;
	float resistance = proto().damage_resistance;
	float melee_mod = proto().melee_mod;

	if(proto().has_custom_dt[0] || proto().has_custom_dr[0]) {
		if(proto().armor_class > 0)
			out.stdFormat("Armor Class: %d\n", proto().armor_class);
		static const char *names[] = {"Normal", "Energy", "Fire", "Explode", "Electrical", "Gas"};
		static const int slots[] = {0, 1, 2, 4, 5, 7};
		for(int i = 0; i < 6; i++) {
			int s = slots[i];
			if(proto().dt[s] > 0.0f || proto().dr[s] > 0.0f)
				out.stdFormat("%s: %.0f/%.0f%%\n", names[i], proto().dt[s], proto().dr[s] * 100.0f);
		}
		if(int str = proto().effect("strength"))
			out.stdFormat("Strength: %+d\n", str);
	} else {
		out.stdFormat("Resistance: %c%.0f%%\n", resistance >= 0.0f ? '+' : '-',
					  fabs(resistance * 100.0f));
		if(proto().armor_class > 0)
			out.stdFormat("Armor Class: +%d\n", proto().armor_class);
	}
	if(melee_mod != 1.0f)
		out.stdFormat("Strength mod: %.0f%%\n", melee_mod * 100.0f);
	return string(out.text());
}

}
