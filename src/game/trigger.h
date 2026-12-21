// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/entity.h"

namespace game {

DEFINE_ENUM(TriggerClassId, generic, spawn_zone, exit_zone, speech_zone, trap_zone, radiation_zone,
			switch_zone, force_barrier, vehicle_zone, objective_zone);

class Trigger : public Entity {
  public:
	static constexpr int type_id = (int)EntityId::trigger;

	Trigger(TriggerClassId class_id, const FBox &box);
	Trigger(CXmlNode);
	Trigger(MemoryStream &);

	void save(MemoryStream &) const override;
	XmlNode save(XmlNode parent) const override;

	Entity *clone() const override;

	FlagsType flags() const override { return Flags::trigger; }
	EntityId typeId() const override { return EntityId::trigger; }
	const FBox boundingBox() const override;

	const IRect screenRect() const override;
	const IRect currentScreenRect() const override { return screenRect(); }

	void setBox(const FBox &box);

	TriggerClassId classId() const { return m_class_id; }

	void setFactionId(int faction_id) { m_faction_id = faction_id; }
	int factionId() const { return m_faction_id; }

	void setSpawnDelay(float spawn_delay) { m_spawn_delay = spawn_delay; }
	float spawnDelay() const { return m_spawn_delay; }

	void setSpawnLimit(int spawn_limit) { m_spawn_limit = spawn_limit; }
	int spawnLimit() const { return m_spawn_limit; }

	void setTargetMap(string target_map) { m_target_map = std::move(target_map); }
	const string &targetMap() const { return m_target_map; }

	void setTag(string tag) { m_tag = std::move(tag); }
	const string &tag() const { return m_tag; }

	bool isActive() const { return m_active; }
	void setActive(bool active) { m_active = active; }

	int damage() const { return m_damage; }
	void setDamage(int dmg) { m_damage = dmg; }

	// trap_zone of a converted retail trap: Other_items proto with the retail trap data
	const string &trapProto() const { return m_trap_proto; }
	void setTrapProto(string proto) { m_trap_proto = std::move(proto); }
	// Retail trap "Difficulty" (default 25) and "Skill Roll" (the setter's margin), used by the
	// retail disarm roll: D = Difficulty + Skill Roll
	int trapDifficulty() const { return m_trap_difficulty; }
	int trapSkillRoll() const { return m_trap_skill_roll; }
	// vehicle_zone of a converted retail vehicle: its own hit points ("Current Attributes"),
	// max HP ("Vehicle Attributes") and "Requires Repair Object" flag; -1 / false when absent
	int vehicleHP() const { return m_vehicle_hp; }
	int vehicleMaxHP() const { return m_vehicle_max_hp; }
	void setVehicleHP(int hp, int max_hp = -1) {
		m_vehicle_hp = hp;
		if(max_hp > 0)
			m_vehicle_max_hp = max_hp;
	}
	bool requiresRepair() const { return m_requires_repair; }
	void setRequiresRepair(bool on) { m_requires_repair = on; }

  private:
	TriggerClassId m_class_id;
	int m_faction_id, m_spawn_limit;
	float m_spawn_delay;
	float3 m_box_size;
	string m_target_map, m_tag, m_trap_proto;
	bool m_active = true;
	int m_damage = 0;
	int m_trap_difficulty = 25, m_trap_skill_roll = 0;
	int m_vehicle_hp = -1, m_vehicle_max_hp = -1;
	bool m_requires_repair = false;
};

}
