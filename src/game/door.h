// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/entity.h"
#include "game/item.h"
#include "sys/data_sheet.h"

namespace game {

DEFINE_ENUM(DoorClassId, rotating, sliding, rotating_in, rotating_out)

DEFINE_ENUM(DoorSoundType, open, close)

DEFINE_ENUM(DoorState, closed, opened_in, opening_in, closing_in, opened_out, opening_out,
			closing_out);

struct DoorProto : public ProtoImpl<DoorProto, EntityProto, ProtoId::door> {
	DoorProto(const TupleParser &);

	string sprite_name;
	string name;
	DoorClassId class_id;
	EnumMap<DoorSoundType, SoundId> sound_ids;
	EnumMap<DoorState, int> seq_ids;
};

class Door : public EntityImpl<Door, DoorProto, EntityId::door> {
  public:
	Door(MemoryStream &);
	Door(CXmlNode);
	Door(const DoorProto &proto);

	FlagsType flags() const override {
		if(isOpened())
			return Flags::door | Flags::dynamic_entity;
		if(isOpening())
			return Flags::door | Flags::dynamic_entity | Flags::occluding;
		return Flags::door | Flags::dynamic_entity | Flags::occluding | Flags::colliding;
	}

	void interact(const Entity *) override;
	void onSoundEvent() override;

	bool isOpened() const {
		return m_state == DoorState::opened_in || m_state == DoorState::opened_out;
	}
	bool isOpening() const {
		return m_state == DoorState::opening_in || m_state == DoorState::opening_out;
	}
	DoorClassId classId() const { return m_proto.class_id; }
	int hitPoints() const { return m_hit_points; }
	int maxHitPoints() const { return m_max_hit_points; }
	const string &tag() const { return m_tag; }
	bool isLocked() const { return m_locked; }
	void setLocked(bool locked) { m_locked = locked; }
	const string &keyTag() const { return m_key_tag; }
	int lockDifficulty() const { return m_lock_difficulty; }
	void setLockDifficulty(int diff) { m_lock_difficulty = diff; }
	void setKey(const Item &);
	void setDirAngle(float angle) override;

	XmlNode save(XmlNode) const override;
	void save(MemoryStream &) const override;
	const FBox boundingBox() const override;

	void onImpact(DamageType damage_type, float damage, const float3 &force,
				  EntityRef source) override;

  private:
	void initialize();
	void initializeOpenDir();

	void think() override;
	void onAnimFinished() override;
	FBox computeBBox(DoorState) const;
	void changeState(DoorState);

	FBox m_bbox;
	Item m_key;
	DoorState m_state;
	double m_close_time;
	float2 m_open_in_dir;
	bool m_update_anim;
	int m_hit_points = 100;
	int m_max_hit_points = 100;
	string m_tag;
	bool m_locked = false;
	string m_key_tag;
	int m_lock_difficulty = 0;
};

};
