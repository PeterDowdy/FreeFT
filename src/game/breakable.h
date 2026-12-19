// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/entity.h"

namespace game {

// Retail Breakable / StateBreakable scenery (catalogue §5a): fuel tanks, oil drums, gas tanks,
// barricades, stills, generators, embryo tanks, power nodes, jamming towers... Converted from
// the retail map entity: sprite, Current Attributes hitPoints, Attributes DT / DR, the death
// explosion (Damage Radius, Min / Max Damage, Damage Base / Special Type), Is Metal, Ethereal
// On Death and Sound Type. The entity carries its retail data itself (there is no proto table).
class Breakable : public Entity {
  public:
	// Retail damage categories of the Attributes DT (26..31) / DR (32..37) blocks
	enum { dmg_normal, dmg_energy, dmg_fire, dmg_gas, dmg_explode, dmg_electrical, dmg_count };

	struct Params {
		string sprite_name, tag, sound_type;
		int hit_points = 1, max_hit_points = 1;
		int dt[dmg_count] = {}, dr[dmg_count] = {};
		int min_damage = 0, max_damage = 0;
		float damage_radius = 0.0f; // retail tiles
		DamageType damage_type = DamageType::explosive;
		SpecialDamage special = SpecialDamage::none;
		bool is_metal = false, ethereal_on_death = false, state_breakable = false;
		// StateBreakable script state: 1 = on ("default" sequence), 0 = off ("off" sequence);
		// read by the "Object Script State" trigger condition (mission22 reactor / turbines)
		int script_state = 1;
	};

	Breakable(const Params &);
	Breakable(CXmlNode);
	Breakable(MemoryStream &);

	Entity *clone() const override { return new Breakable(*this); }
	EntityId typeId() const override { return EntityId::breakable; }
	FlagsType flags() const override;

	void onImpact(DamageType, float damage, const float3 &force, EntityRef source) override;
	// StateBreakable: using it switches it on / off
	void interact(const Entity *) override;
	// Trigger "Kill Entity": destroyed regardless of its armour (death explosion included)
	void kill(EntityRef source);
	void setScriptState(int state);
	// Saved state (no death explosion / sound): hit points and script state
	void restoreState(int hit_points, int script_state);
	int scriptState() const { return m_params.script_state; }
	bool isStateBreakable() const { return m_params.state_breakable; }

	XmlNode save(XmlNode) const override;
	void save(MemoryStream &) const override;

	bool isDead() const { return m_params.hit_points <= 0; }
	int hitPoints() const { return m_params.hit_points; }
	int maxHitPoints() const { return m_params.max_hit_points; }
	const string &tag() const { return m_params.tag; }
	const Params &params() const { return m_params; }

	// Retail category of a FreeFT damage type
	static int retailDamageCategory(DamageType);
	// Damage left after the Attributes Threshold / Resist of the category: (d - DT) * (1 - DR/100)
	int damageAfterArmour(DamageType, float damage) const;
	static int applyArmour(float damage, int threshold, int resist_pct);

  private:
	Breakable(Params, MemoryStream &);
	Breakable(Params, CXmlNode);
	static Params loadParams(CXmlNode);
	static Params loadParams(MemoryStream &);
	static const Sprite &findSprite(const string &name);

	void think() override;
	void onAnimFinished() override;
	void playState();
	void explode();
	void die(EntityRef source);

	Params m_params;
	EntityRef m_killer;
	bool m_explosion_pending = false;
};

}
