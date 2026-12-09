#include "game/armour.h"

namespace game {

template <class T> static bool tryParseArmorClass(const T &parser, int &out) {
	if constexpr(requires(const T &p) { p.has("armor_class"); }) {
		if(parser.has("armor_class")) {
			out = parser.template get<int>("armor_class");
			return true;
		}
	}
	return false;
}

ArmourProto::ArmourProto(const TupleParser &parser) : ProtoImpl(parser) {
	damage_resistance = parser.get<float>("damage_resistance");
	melee_mod = parser.get<float>("melee_mod");
	class_id = fromString<ArmourClass>(parser("class_id"));
	sound_prefix = parser("sound_prefix");

	if(!tryParseArmorClass(parser, armor_class)) {
		string aid = toLower(id);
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
}

static bool isNormalDamage(DamageType dt) {
	return dt == DamageType::bludgeoning || dt == DamageType::slashing ||
		   dt == DamageType::piercing || dt == DamageType::bullet;
}

float ArmourProto::damageThreshold(DamageType dt) const {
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
		if(isNormalDamage(dt))
			return 12.0f;
		if(dt == DamageType::laser)
			return 10.0f;
		if(dt == DamageType::plasma)
			return 8.0f;
		if(dt == DamageType::fire || dt == DamageType::explosive)
			return 10.0f;
		if(dt == DamageType::electric)
			return 6.0f;
		return 8.0f;
	case ArmourClass::environmental:
		if(dt == DamageType::fire || dt == DamageType::electric)
			return 8.0f;
		if(isNormalDamage(dt) || dt == DamageType::plasma || dt == DamageType::explosive)
			return 5.0f;
		if(dt == DamageType::laser)
			return 4.0f;
		return 4.0f;
	case ArmourClass::metal:
		if(dt == DamageType::laser)
			return 6.0f;
		if(isNormalDamage(dt) || dt == DamageType::explosive)
			return 4.0f;
		if(dt == DamageType::plasma)
			return 3.0f;
		if(dt == DamageType::fire)
			return 2.0f;
		return 0.0f;
	case ArmourClass::leather:
		if(isNormalDamage(dt))
			return 2.0f;
		return 0.0f;
	case ArmourClass::none:
		return max(0.0f, damage_resistance * 10.0f);
	}
	return 0.0f;
}

float ArmourProto::damageResistance(DamageType dt) const {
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
		if(dt == DamageType::laser)
			return max(base, 0.60f);
		if(dt == DamageType::fire)
			return max(base, 0.55f);
		if(isNormalDamage(dt) || dt == DamageType::explosive)
			return max(base, 0.50f);
		if(dt == DamageType::plasma)
			return max(base, 0.45f);
		if(dt == DamageType::electric)
			return max(base, 0.40f);
		return max(base, 0.45f);
	case ArmourClass::environmental:
		if(dt == DamageType::fire || dt == DamageType::electric)
			return max(base, 0.65f);
		if(dt == DamageType::plasma || dt == DamageType::explosive)
			return max(base, 0.40f);
		if(isNormalDamage(dt) || dt == DamageType::laser)
			return max(base, 0.35f);
		return max(base, 0.35f);
	case ArmourClass::metal:
		if(dt == DamageType::laser)
			return max(base, 0.55f);
		if(isNormalDamage(dt))
			return max(base, 0.30f);
		if(dt == DamageType::plasma || dt == DamageType::explosive)
			return max(base, 0.25f);
		if(dt == DamageType::fire)
			return 0.15f;
		if(dt == DamageType::electric)
			return 0.10f;
		return base;
	case ArmourClass::leather:
		if(isNormalDamage(dt))
			return max(base, 0.20f);
		if(dt == DamageType::fire || dt == DamageType::explosive)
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

	out.stdFormat("Resistance: %c%.0f%%\n", resistance >= 0.0f ? '+' : '-',
				  fabs(resistance * 100.0f));
	if(proto().armor_class > 0)
		out.stdFormat("Armor Class: +%d\n", proto().armor_class);
	if(melee_mod != 1.0f)
		out.stdFormat("Strength mod: %.0f%%\n", melee_mod * 100.0f);
	return string(out.text());
}

}
