// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/item.h"

namespace game {

struct AmmoProto : public ProtoImpl<AmmoProto, ItemProto, ProtoId::ammo> {
	ItemType itemType() const { return ItemType::ammo; }
	AmmoProto(const TupleParser &);

	string class_id;
	float damage_mod;
	int ac_mod = 0;
	float dr_mod = 0.0f;
	float dmg_mult = 1.0f;
	float dmg_div = 1.0f;
	// Retail ammo variant armour multiplier (BOS.exe table @0x8a8e60): scales target DT & DR
	float armour_mult = 1.0f;
	Maybe<DamageType> damage_type; // retail "Base Damage Type"; overrides the weapon's
	SpecialDamage special_damage = SpecialDamage::none;
	int cost = 0;
};

struct Ammo : public Item {
  public:
	Ammo(const Item &item) : Item((DASSERT(item.type() == ItemType::ammo), item)) {}
	Ammo(const AmmoProto &proto) : Item(proto) {}
	Ammo() { *this = dummyAmmo(); }

	const string paramDesc() const;

	const string classId() const { return proto().class_id; }
	float damageMod() const { return proto().damage_mod; }
	int acMod() const { return proto().ac_mod; }
	float drMod() const { return proto().dr_mod; }
	float dmgMult() const { return proto().dmg_mult; }
	float dmgDiv() const { return proto().dmg_div; }
	float armourMult() const { return proto().armour_mult; }
	int cost() const { return proto().cost; }
	const AmmoProto &proto() const { return static_cast<const AmmoProto &>(*m_proto); }
};

// Retail ammo variant name for the Ammo line ("Ball", "Armour Piercing"...), null if none
const char *retailAmmoVariant(const string &ammo_id);
}
