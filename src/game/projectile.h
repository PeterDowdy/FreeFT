// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/entity.h"
#include "game/impact.h"
#include "sys/data_sheet.h"

namespace game {

struct ProjectileProto : public ProtoImpl<ProjectileProto, EntityProto, ProtoId::projectile> {
	ProjectileProto(const TupleParser &parser);
	void link();

	ProtoRef<ImpactProto> impact;
	float speed, max_range;
	bool blend_angles;
};

class Projectile : public EntityImpl<Projectile, ProjectileProto, EntityId::projectile> {
  public:
	Projectile(const ProjectileProto &Proto, float initial_ang, const float3 &dir,
			   EntityRef spawner, float damage_mod, float ammo_dr_mod = 0.0f, int aim_zone = 0,
			   bool is_crit = false);
	Projectile(MemoryStream &);

	void addToRender(SceneRenderer &out, Color color) const override;

	void save(MemoryStream &) const override;
	XmlNode save(XmlNode parent) const override;

	Flags::Type flags() const override { return Flags::projectile | Flags::dynamic_entity; }
	const float3 &dir() const { return m_dir; }

	// Retail roll resolution (burst_rules.h): the outcome was decided when the round was fired.
	// Forced hit: the round passes everything and hits `target`; forced miss: the round passes
	// units (it can still hit walls and objects, without damaging them). no_crit: the critical
	// was rolled once for the round's bundle and is already in the damage mod.
	void setForcedHit(EntityRef target, bool no_crit, float armor_bypass = 0.0f);
	void setForcedMiss();

  protected:
	void think() override;
	void nextFrame() override;
	void onAnimFinished() override;
	void makeImpact(float3 new_pos, ObjectRef hit = ObjectRef());
	void makeImpact(float3 new_pos, EntityRef hit);

  private:
	EntityRef m_spawner;
	float3 m_dir;
	float m_speed, m_distance, m_target_angle;
	float m_damage_mod;
	float m_ammo_dr_mod = 0.0f;
	float m_armor_bypass = 0.0f;
	int m_aim_zone = 0;
	int m_frame_count;
	bool m_impact_created;
	bool m_is_crit = false;
	EntityRef m_forced_target;
	u8 m_resolve = 0; // 0: physical, 1: forced hit, 2: forced miss
	bool m_no_crit = false;
};

}
