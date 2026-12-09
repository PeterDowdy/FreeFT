// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/door.h"
#include "game/actor.h"
#include "game/sprite.h"
#include <cstdio>

namespace game {

static const EnumMap<DoorState, const char *> s_seq_names = {{
	"Closed",
	"OpenedIn",
	"OpeningIn",
	"ClosingIn",
	"OpenedOut",
	"OpeningOut",
	"ClosingOut",
}};

DoorProto::DoorProto(const TupleParser &parser) : ProtoImpl(parser) {
	ASSERT(!is_dummy);
	name = parser("name");

	class_id = fromString<DoorClassId>(parser("class_id"));
	const char *sound_prefix = parser("sound_prefix");

	for(auto dstype : all<DoorSoundType>) {
		char name[256];
		snprintf(name, sizeof(name), "%s%s", sound_prefix, toString(dstype));
		sound_ids[dstype] = SoundId(name);
	}

	for(auto ds : all<DoorState>)
		seq_ids[ds] = sprite->findSequence(s_seq_names[ds]);

	if(seq_ids[DoorState::closed] == -1)
		FATAL("Missing sequence: %s", s_seq_names[DoorState::closed]);

	bool can_open_in = seq_ids[DoorState::opened_in] != -1 &&
					   seq_ids[DoorState::opening_in] != -1 && seq_ids[DoorState::closing_in] != -1;
	bool can_open_out = seq_ids[DoorState::opened_out] != -1 &&
						seq_ids[DoorState::opening_out] != -1 &&
						seq_ids[DoorState::closing_out] != -1;

	bool error = false;

	if((class_id == DoorClassId::sliding || class_id == DoorClassId::rotating ||
		class_id == DoorClassId::rotating_in) &&
	   !can_open_in)
		error = true;
	if((class_id == DoorClassId::rotating || class_id == DoorClassId::rotating_out) &&
	   !can_open_out)
		error = true;
	if(class_id == DoorClassId::sliding && can_open_out)
		error = true;

	if(error)
		FATAL("Invalid sequence combination");
}

struct Transition {
	DoorState current, target, result;
};
static Transition s_transitions[] = {
	{DoorState::closed, DoorState::opened_in, DoorState::opening_in},
	{DoorState::closed, DoorState::opened_out, DoorState::opening_out},
	{DoorState::opened_in, DoorState::closed, DoorState::closing_in},
	{DoorState::opened_out, DoorState::closed, DoorState::closing_out},
};

Door::Door(MemoryStream &sr) : EntityImpl(sr) {
	sr.unpack(m_close_time, m_update_anim, m_state, m_hit_points, m_max_hit_points, m_locked,
			  m_lock_difficulty);
	sr >> m_tag >> m_key_tag;
	m_bbox = computeBBox(m_state);
	initializeOpenDir();
}

Door::Door(CXmlNode node) : EntityImpl(node) {
	initialize();
	m_tag = string(node.tryAttrib("tag", ""));
	m_locked = (node.tryAttrib<int>("locked", 0) != 0);
	m_key_tag = string(node.tryAttrib("key_tag", ""));
	m_lock_difficulty = node.tryAttrib<int>("lock_diff", 0);
	int hp = node.tryAttrib<int>("hp", -1);
	if(hp >= 0) {
		m_hit_points = hp;
		if(hp > 0)
			m_max_hit_points = hp;
	}
	int opened = node.tryAttrib<int>("opened", 0);
	if(opened != 0) {
		DoorState target_state =
			(opened == 2 || classId() == DoorClassId::rotating_out) ?
				DoorState::opened_out :
				DoorState::opened_in;
		if(m_proto.seq_ids[target_state] != -1) {
			m_state = target_state;
			playSequence(m_proto.seq_ids[m_state], false);
			m_bbox = computeBBox(m_state);
			m_close_time = -1.0;
		}
	}
}

Door::Door(const DoorProto &proto) : EntityImpl(proto) { initialize(); }

XmlNode Door::save(XmlNode parent) const {
	auto node = EntityImpl::save(parent);
	if(!m_tag.empty())
		node.addAttrib("tag", node.own(m_tag));
	if(m_locked)
		node.addAttrib("locked", 1);
	if(!m_key_tag.empty())
		node.addAttrib("key_tag", node.own(m_key_tag));
	if(m_lock_difficulty != 0)
		node.addAttrib("lock_diff", m_lock_difficulty);
	if(m_max_hit_points != 100 || m_hit_points != 100)
		node.addAttrib("hp", m_hit_points);
	if(m_state == DoorState::opened_in || m_state == DoorState::opening_in)
		node.addAttrib("opened", 1);
	else if(m_state == DoorState::opened_out || m_state == DoorState::opening_out)
		node.addAttrib("opened", 2);
	return node;
}

void Door::save(MemoryStream &sr) const {
	EntityImpl::save(sr);
	sr.pack(m_close_time, m_update_anim, m_state, m_hit_points, m_max_hit_points, m_locked,
			m_lock_difficulty);
	sr << m_tag << m_key_tag;
}

void Door::initialize() {
	m_close_time = -1.0;
	m_update_anim = false;
	m_hit_points = 100;
	m_max_hit_points = 100;

	m_state = DoorState::closed;
	playSequence(m_proto.seq_ids[m_state], false);
	m_bbox = computeBBox(m_state);
	initializeOpenDir();
}

void Door::initializeOpenDir() {
	if(classId() == DoorClassId::sliding) {
		m_open_in_dir = float2(0.0f, 0.0f);
		return;
	}

	float3 center = computeBBox(DoorState::closed).center();

	if(classId() == DoorClassId::rotating_in)
		m_open_in_dir = (computeBBox(DoorState::opening_in).center() - center).xz();
	else
		m_open_in_dir = -(computeBBox(DoorState::opening_out).center() - center).xz();
	float len = length(m_open_in_dir);
	m_open_in_dir = len > big_epsilon ? m_open_in_dir / len : float2(0.0f, 0.0f);
}

void Door::setDirAngle(float angle) {
	Entity::setDirAngle(angle);
	m_bbox = computeBBox(m_state);
	initializeOpenDir();
}

void Door::setKey(const Item &key) {
	DASSERT(key.type() == ItemType::other);
	m_key = key;
}

void Door::interact(const Entity *interactor) {
	DoorState target;

	if(isOpened())
		target = DoorState::closed;
	else {
		if(m_locked && m_hit_points > 0) {
			bool has_key = false;
			const Actor *actor = dynamic_cast<const Actor *>(interactor);
			if(actor) {
				if(!m_key.isDummy() && actor->inventory().find(m_key) != -1) {
					has_key = true;
				} else if(!m_key_tag.empty()) {
					const auto &inv = actor->inventory();
					string key_lo = toLower(m_key_tag);
					for(int idx = 0; idx < inv.size(); idx++) {
						const auto &entry = inv[idx];
						if(entry.count <= 0)
							continue;
						string iname = toLower(entry.item.name());
						string iid = toLower(entry.item.id());
						if(iname == key_lo || iid == key_lo ||
						   iname.find(key_lo) != string::npos || iid.find(key_lo) != string::npos) {
							has_key = true;
							break;
						}
					}
				}
			}
			if(!has_key) {
				printf("Door is locked!\n");
				return;
			}
			m_locked = false;
		} else if(!m_key.isDummy() && m_hit_points > 0) {
			const Actor *actor = dynamic_cast<const Actor *>(interactor);
			if(!actor || actor->inventory().find(m_key) == -1) {
				printf("Key required!\n");
				return;
			}
		}

		target =
			classId() == DoorClassId::rotating_out ? DoorState::opened_out : DoorState::opened_in;
		if(classId() == DoorClassId::rotating && interactor) {
			float3 interactor_pos = interactor->boundingBox().center();
			float3 dir = boundingBox().center() - interactor_pos;
			if(dot(dir.xz(), m_open_in_dir) < 0.0f)
				target = DoorState::opened_out;
		}
	}

	changeState(target);
	//TODO: open direction should depend on interactor's position
}

void Door::changeState(DoorState target) {
	DoorState result = m_state;

	for(int n = 0; n < arraySize(s_transitions); n++)
		if(s_transitions[n].current == m_state && s_transitions[n].target == target) {
			result = s_transitions[n].result;
			break;
		}
	if(result == m_state)
		return;

	FBox bbox = computeBBox(result);
	FBox check_bbox = bbox.inset(float3(1.1f, 0.1f, 1.1f));

	bool is_colliding =
		(bool)findAny(check_bbox + pos(), {Flags::entity | Flags::colliding, ref()});

	if(is_colliding && classId() == DoorClassId::rotating && m_state == DoorState::closed &&
	   target == DoorState::opened_in) {
		target = DoorState::opened_out;
		result = DoorState::opening_out;
		bbox = computeBBox(result);
		check_bbox = bbox.inset(float3(1.1f, 0.1f, 1.1f));
		is_colliding =
			(bool)findAny(check_bbox + pos(), {Flags::entity | Flags::colliding, ref()});
	}
	if(!is_colliding) {
		m_bbox = bbox;
		m_state = result;
		m_update_anim = true;
	}
}

void Door::onSoundEvent() {
	bool is_opening = m_state == DoorState::opening_in || m_state == DoorState::opening_out;
	replicateSound(m_proto.sound_ids[is_opening ? DoorSoundType::open : DoorSoundType::close],
				   pos());
}

FBox Door::computeBBox(DoorState state) const {
	float3 size = (float3)m_sprite.bboxSize();
	float maxs = max(size.x, size.z);

	FBox box;
	if(classId() == DoorClassId::sliding || state == DoorState::closed)
		box = FBox(float3(0, 0, 0), state == DoorState::opened_in ? float3(0, 0, 0) : size);
	else if(state == DoorState::closing_in || state == DoorState::opening_in)
		box = FBox(-maxs + 1, 0, 0, 1, size.y, maxs);
	else if(state == DoorState::closing_out || state == DoorState::opening_out)
		box = FBox(0, 0, 0, maxs, size.y, maxs);
	else if(state == DoorState::opened_out)
		box = FBox(0, 0, 0, size.z, size.y, size.x);
	else if(state == DoorState::opened_in)
		box = FBox(-size.z + 1, 0, 0, 1, size.y, size.x);

	//TODO: this is still wrong
	FBox out = rotateY(box, size * 0.5f, dirAngle());
	out = {(float3)(int3)out.min(), (float3)(int3)out.max()};
	DASSERT(classId() == DoorClassId::sliding || !out.empty());
	return out;
}

const FBox Door::boundingBox() const { return m_bbox + pos(); }

void Door::think() {
	const float2 dir = actualDir();

	if(m_update_anim) {
		replicate();
		if(m_proto.seq_ids[m_state] != -1)
			playSequence(m_proto.seq_ids[m_state]);
		m_update_anim = false;
	}
	if(m_hit_points > 0 && classId() == DoorClassId::sliding && m_state == DoorState::opened_in &&
	   m_close_time > 0.0 && currentTime() > m_close_time) {
		FBox bbox = computeBBox(DoorState::closed);
		if((bool)findAny(bbox + pos(), {Flags::entity | Flags::colliding, ref()})) {
			m_close_time = currentTime() + 1.5;
		} else {
			m_bbox = bbox;
			m_state = DoorState::closing_in;
			m_update_anim = true;
			m_close_time = -1.0;
		}
	}
}

void Door::onAnimFinished() {
	for(int n = 0; n < arraySize(s_transitions); n++)
		if(m_state == s_transitions[n].result) {
			m_state = s_transitions[n].target;
			m_bbox = computeBBox(m_state);
			m_update_anim = true;
			if(m_state == DoorState::opened_in && classId() == DoorClassId::sliding)
				m_close_time = currentTime() + 3.0;
			break;
		}
}

void Door::onImpact(DamageType damage_type, float damage, const float3 &force, EntityRef source) {
	bool damages_door = isOneOf(damage_type, DamageType::bullet, DamageType::laser,
								DamageType::plasma, DamageType::electric, DamageType::fire,
								DamageType::explosive, DamageType::bludgeoning);
	if(damages_door && damage > 0.0f && m_hit_points > 0) {
		float eff_damage = damage_type == DamageType::explosive ? damage * 2.0f : damage;
		m_hit_points -= max(1, int(eff_damage));
		if(m_hit_points <= 0) {
			m_hit_points = 0;
			m_locked = false;
			if(!isOpened()) {
				m_key = Item();
				interact(refEntity(source));
			}
			return;
		}
	}

	if(!isOpened() && damage_type == DamageType::bludgeoning && classId() != DoorClassId::sliding) {
		float door_force = dot(force.xz(), m_open_in_dir);
		if(fabs(door_force) >= 8.0f) {
			bool opening_in = door_force > 0.0f;

			if(classId() == DoorClassId::rotating_in && !opening_in)
				return;
			if(classId() == DoorClassId::rotating_out && opening_in)
				return;

			changeState(opening_in ? DoorState::opened_in : DoorState::opened_out);
		}
	}
}

}
