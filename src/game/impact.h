// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/entity.h"
#include "sys/data_sheet.h"

namespace game {

class Actor;

DEFINE_ENUM(ImpactType, ranged, melee, area,
			area_safe // Safe for spawner
);

struct ImpactProto : public ProtoImpl<ImpactProto, EntityProto, ProtoId::impact> {
	ImpactProto(const TupleParser &parser);

	SoundId sound_idx;
	DamageType damage_type;
	float damage, force, range;
	ImpactType type;
	bool is_invisible;
};

class Impact : public EntityImpl<Impact, ImpactProto, EntityId::impact> {
  public:
	Impact(const ImpactProto &, EntityRef source, EntityRef target, float damage_mod,
		   float dr_mod = 0.0f, float armor_bypass = 0.0f);
	Impact(MemoryStream &);

	void save(MemoryStream &) const override;
	XmlNode save(XmlNode parent) const override;
	void addToRender(SceneRenderer &out, Color color) const override;

	FlagsType flags() const override { return Flags::impact | Flags::dynamic_entity; }

	// Retail special damage (knockover / stun / poison / radiation); also used by placed traps
	// knockover_mult: the attack mode's retail "KnockOver Multiplier" (1 for traps / breakables)
	static void applySpecialDamage(Actor *, SpecialDamage, float damage, const float3 &force,
								   float knockover_mult = 1.0f);

  protected:
	void onAnimFinished() override;
	void think() override;
	void applyDamage();

	EntityRef m_target, m_source;
	float m_damage_mod;
	float m_dr_mod = 0.0f;
	float m_armor_bypass = 0.0f;
	bool m_played_sound;
	bool m_applied_damage;
};

}
