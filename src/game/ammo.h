// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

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
	int cost() const { return proto().cost; }
	const AmmoProto &proto() const { return static_cast<const AmmoProto &>(*m_proto); }
};

}
