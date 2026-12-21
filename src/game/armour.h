// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/item.h"

namespace game {

struct ArmourProto : public ProtoImpl<ArmourProto, ItemProto, ProtoId::armour> {
	ItemType itemType() const { return ItemType::armour; }
	ArmourProto(const TupleParser &);

	float damageThreshold(DamageType dt) const;
	float damageResistance(DamageType dt) const;

	// Per-damage-type DT/DR slots:
	// 0:normal, 1:laser, 2:fire, 3:plasma, 4:explosive, 5:electric, 6:emp, 7:gas
	// (retail energy = laser; retail plasma weapons deal fire damage)
	static constexpr int num_slots = 8;
	static int damageTypeSlot(DamageType type);

	// Retail armour "Effect" attribs (e.g. {"strength", 3}, {"sneak", -75}, {"radiationResist", 30})
	int effect(Str attrib_name) const;

	ArmourClass class_id;
	float damage_resistance;
	float melee_mod;
	int armor_class = 0;
	float dt[num_slots] = {};
	float dr[num_slots] = {};
	bool has_custom_dt[num_slots] = {};
	bool has_custom_dr[num_slots] = {};
	int cost = 0;
	int min_str = 0;
	vector<Pair<string, int>> effects;
	string sound_prefix;
};

struct Armour : public Item {
  public:
	Armour(const Item &item) : Item((DASSERT(item.type() == ItemType::armour), item)) {}
	Armour(const ArmourProto &proto) : Item(proto) {}
	Armour() { *this = dummy(); }

	const string paramDesc() const;

	ArmourClass classId() const { return proto().class_id; }

	const ArmourProto &proto() const { return static_cast<const ArmourProto &>(*m_proto); }
};

}
