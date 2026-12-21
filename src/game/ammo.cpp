// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/ammo.h"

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

AmmoProto::AmmoProto(const TupleParser &parser) : ProtoImpl(parser) {
	damage_mod = parser.get<float>("damage_mod");
	class_id = parser("class_id");

	string aid = toLower(id);
	string aname = toLower(name);
	bool is_ap = aid.find("_ap") != string::npos || aid.find("ap_") != string::npos ||
				 aname.find("armor piercing") != string::npos;
	bool is_jhp = aid.find("_jhp") != string::npos || aid.find("jhp") != string::npos ||
				  aname.find("hollow") != string::npos;
	bool is_emp = aid.find("emp") != string::npos || aname.find("emp") != string::npos;

	if(!tryParseOptional(parser, "ac_mod", ac_mod)) {
		ac_mod = 0;
	}

	if(!tryParseOptional(parser, "dr_mod", dr_mod)) {
		if(is_ap)
			dr_mod = -0.35f;
		else if(is_jhp)
			dr_mod = +0.25f;
		else if(is_emp)
			dr_mod = -0.25f;
		else
			dr_mod = 0.0f;
	}

	if(!tryParseOptional(parser, "dmg_mult", dmg_mult)) {
		if(is_jhp)
			dmg_mult = 1.35f;
		else if(is_emp)
			dmg_mult = 1.50f;
		else
			dmg_mult = damage_mod > 0.0f ? damage_mod : 1.0f;
	}

	tryParseOptional(parser, "armour_mult", armour_mult);
	if(parser.has("damage_type"))
		damage_type = fromString<DamageType>(parser("damage_type"));
	if(parser.has("special_damage"))
		special_damage = fromString<SpecialDamage>(parser("special_damage"));

	if(!tryParseOptional(parser, "dmg_div", dmg_div)) {
		dmg_div = 1.0f;
	}
	dmg_div = max(0.01f, dmg_div);

	if(!tryParseOptional(parser, "cost", cost)) {
		if(aid.empty() || aid == "_dummy_ammo")
			cost = 0;
		else if(is_emp)
			cost = 25;
		else if(aid.find("rocket") != string::npos || aid.find("cell") != string::npos)
			cost = 15;
		else if(is_ap || is_jhp)
			cost = 8;
		else
			cost = 5;
	}
}

const string Ammo::paramDesc() const {
	TextFormatter out;
	float damage_mod = proto().damage_mod - 1.0f;
	if(damage_mod != 0.0f)
		out.stdFormat("Damage mod: %c%.0f%%\n", damage_mod >= 0.0f ? '+' : '-',
					  fabs(damage_mod * 100.0f));
	if(proto().dr_mod != 0.0f)
		out.stdFormat("DR mod: %c%.0f%%\n", proto().dr_mod >= 0.0f ? '+' : '-',
					  fabs(proto().dr_mod * 100.0f));
	if(proto().armour_mult != 1.0f)
		out.stdFormat("Armour mod: x%.2f\n", proto().armour_mult);
	if(proto().ac_mod != 0)
		out.stdFormat("AC mod: %+d\n", proto().ac_mod);
	return string(out.text());
}

// Retail "Ammo: 30/30 [Ball]" (r3_inv): the loaded ammo's "Ammo Variant" (items/Ammo/*.ent)
// shown by its locale/game/ammo.txt name_<variant> text. Ammo with no variant shows nothing.
// Retail bug I6: ammo50CalDU's variant is misspelt "Depleted Uranuim" in the .ent, so retail
// missed the locale key name_Depleted Uranium; fixed: the DU ammo shows that key's text.
const char *retailAmmoVariant(const string &ammo_id) {
	static const std::pair<const char *, const char *> table[] = {
		{"9mm_ball", "Ball"},
		{"9mm_ap", "Armour Piercing"},
		{"9mm_jhp", "Jacketed Hollow Point"},
		{"44_mag", "Ball"},
		{"44_mag_ap", "Armour Piercing"},
		{"44_mag_jhp", "Jacketed Hollow Point"},
		{"12ga_flechette", "Jacketed Hollow Point"},
		{"12ga_rubber", "Non-Lethal"},
		{"12ga_slug", "Composite"},
		{"50_du", "Depleted Uranium"},
		{"40mm_grenade", "Explosive"},
		{"rocket_ap", "Armour Piercing"},
		{"rocket_he", "Explosive"},
		{"rocket_sabot", "Composite"},
		{"75mm_shell", "Large Explosive"},
		{"hcl_acid", "Composite"},
	};
	for(auto &[id, name] : table)
		if(ammo_id == id)
			return name;
	return nullptr;
}

}
