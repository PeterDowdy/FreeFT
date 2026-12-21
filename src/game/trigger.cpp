// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/trigger.h"

namespace game {

Trigger::Trigger(TriggerClassId class_id, const FBox &box)
	: Entity(Sprite::getDummy()), m_class_id(class_id), m_faction_id(0), m_spawn_delay(0.0f),
	  m_spawn_limit(0), m_active(true), m_damage(0) {
	setBox(box);
}

Trigger::Trigger(CXmlNode node) : Entity(Sprite::getDummy(), node) {
	m_class_id = fromString<TriggerClassId>(node.attrib("class"));
	m_box_size = node.attrib<float3>("box_size");
	m_faction_id = node.attrib<int>("faction_id", 0);
	m_spawn_delay = node.attrib<float>("spawn_delay", 0.0f);
	m_spawn_limit = node.attrib<int>("spawn_limit", 0);
	m_target_map = string(node.tryAttrib("target_map", ""));
	m_tag = string(node.tryAttrib("tag", ""));
	m_active = node.attrib<int>("active", 1) != 0;
	m_damage = node.attrib<int>("damage", 0);
	m_trap_proto = string(node.tryAttrib("trap_proto", ""));
	m_trap_difficulty = node.attrib<int>("trap_difficulty", 25);
	m_trap_skill_roll = node.attrib<int>("trap_skill_roll", 0);
	m_vehicle_hp = node.attrib<int>("vehicle_hp", -1);
	m_vehicle_max_hp = node.attrib<int>("vehicle_max_hp", -1);
	m_requires_repair = node.attrib<int>("requires_repair", 0) != 0;
}

Trigger::Trigger(MemoryStream &sr) : Entity(Sprite::getDummy(), sr) {
	sr >> m_box_size >> m_class_id >> m_faction_id >> m_spawn_delay >> m_spawn_limit >>
		m_target_map >> m_tag >> m_active >> m_damage;
}

void Trigger::save(MemoryStream &sr) const {
	Entity::save(sr);
	sr << m_box_size << m_class_id << m_faction_id << m_spawn_delay << m_spawn_limit <<
		m_target_map << m_tag << m_active << m_damage;
}

XmlNode Trigger::save(XmlNode parent) const {
	auto out = Entity::save(parent);
	out.addAttrib("box_size", m_box_size);
	out.addAttrib("class", toString(m_class_id));
	if(m_faction_id != 0)
		out.addAttrib("faction_id", m_faction_id);
	if(m_spawn_delay != 0.0f)
		out.addAttrib("spawn_delay", m_spawn_delay);
	if(m_spawn_limit != 0.0f)
		out.addAttrib("spawn_limit", m_spawn_limit);
	if(!m_target_map.empty())
		out.addAttrib("target_map", out.own(m_target_map));
	if(!m_tag.empty())
		out.addAttrib("tag", out.own(m_tag));
	if(!m_active)
		out.addAttrib("active", 0);
	if(m_damage != 0)
		out.addAttrib("damage", m_damage);
	if(!m_trap_proto.empty())
		out.addAttrib("trap_proto", out.own(m_trap_proto));
	if(m_trap_difficulty != 25)
		out.addAttrib("trap_difficulty", m_trap_difficulty);
	if(m_trap_skill_roll != 0)
		out.addAttrib("trap_skill_roll", m_trap_skill_roll);
	if(m_vehicle_hp >= 0)
		out.addAttrib("vehicle_hp", m_vehicle_hp);
	if(m_vehicle_max_hp > 0)
		out.addAttrib("vehicle_max_hp", m_vehicle_max_hp);
	if(m_requires_repair)
		out.addAttrib("requires_repair", 1);
	return out;
}

Entity *Trigger::clone() const { return new Trigger(*this); }

void Trigger::setBox(const FBox &box) {
	setPos(box.min());
	m_box_size = box.size();
}

const FBox Trigger::boundingBox() const { return FBox(pos(), pos() + m_box_size); }

const IRect Trigger::screenRect() const { return IRect(worldToScreen(boundingBox())); }

}
