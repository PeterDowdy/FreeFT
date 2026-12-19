// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/breakable.h"

#include "game/actor.h"
#include "game/impact.h"
#include "game/sprite.h"
#include "game/weapon.h"
#include "game/world.h"
#include <cstdio>
#include <cstdlib>

namespace game {

int Breakable::retailDamageCategory(DamageType type) {
	switch(type) {
	case DamageType::laser:
	case DamageType::plasma:
		return dmg_energy;
	case DamageType::fire:
		return dmg_fire;
	case DamageType::gas:
		return dmg_gas;
	case DamageType::explosive:
		return dmg_explode;
	case DamageType::electric:
		return dmg_electrical;
	default:
		return dmg_normal;
	}
}

static DamageType damageTypeFromRetail(Str name) {
	// Retail "Damage Base Type" of the death explosion (explode / fire / energy / ...)
	string lo = toLower(name);
	if(lo == "fire")
		return DamageType::fire;
	if(lo == "energy" || lo == "laser")
		return DamageType::laser;
	if(lo == "plasma")
		return DamageType::plasma;
	if(lo == "electrical" || lo == "electric")
		return DamageType::electric;
	if(lo == "gas")
		return DamageType::gas;
	if(lo == "normal")
		return DamageType::bullet;
	return DamageType::explosive;
}

static SpecialDamage specialFromRetail(Str name) {
	string lo = toLower(name);
	if(lo == "knockover")
		return SpecialDamage::knockover;
	if(lo == "stun")
		return SpecialDamage::stun;
	if(lo == "poison")
		return SpecialDamage::poison;
	if(lo == "radiation")
		return SpecialDamage::radiation;
	return SpecialDamage::none;
}

const Sprite &Breakable::findSprite(const string &name) {
	int idx = name.empty() ? -1 : Sprite::find(name);
	if(idx == -1) {
		if(!name.empty())
			printf("Breakable: sprite not found: %s\n", name.c_str());
		return Sprite::getDummy();
	}
	// Not loaded yet unless an entity / proto used it before: partial load, then full
	const Sprite &sprite = Sprite::get(Sprite::getPartial(name).index());
	if(sprite.size() <= 0) {
		printf("Breakable: sprite without sequences: %s\n", name.c_str());
		return Sprite::getDummy();
	}
	return sprite;
}

Breakable::Params Breakable::loadParams(CXmlNode node) {
	Params p;
	p.sprite_name = node.tryAttrib("sprite", "");
	p.tag = node.tryAttrib("tag", "");
	p.sound_type = node.tryAttrib("sound", "");
	p.max_hit_points = max(1, node.tryAttrib<int>("max_hp", 1));
	p.hit_points = node.tryAttrib<int>("hp", p.max_hit_points);
	auto parseInts = [](const char *text, int *out) {
		if(!text)
			return;
		for(int n = 0; n < dmg_count; n++) {
			char *end = nullptr;
			long v = strtol(text, &end, 10);
			if(end == text)
				break;
			out[n] = int(v);
			text = end;
		}
	};
	parseInts(node.tryAttrib("dt", "").c_str(), p.dt);
	parseInts(node.tryAttrib("dr", "").c_str(), p.dr);
	p.min_damage = node.tryAttrib<int>("min_damage", 0);
	p.max_damage = node.tryAttrib<int>("max_damage", 0);
	p.damage_radius = node.tryAttrib<float>("damage_radius", 0.0f);
	p.damage_type = damageTypeFromRetail(node.tryAttrib("damage_type", "explode"));
	p.special = specialFromRetail(node.tryAttrib("damage_special", ""));
	p.is_metal = node.tryAttrib<int>("metal", 0) != 0;
	p.ethereal_on_death = node.tryAttrib<int>("ethereal", 0) != 0;
	p.state_breakable = node.tryAttrib<int>("state", 0) != 0;
	p.script_state = node.tryAttrib<int>("script_state", 1);
	return p;
}

Breakable::Params Breakable::loadParams(MemoryStream &sr) {
	Params p;
	sr >> p.sprite_name >> p.tag >> p.sound_type;
	return p;
}

Breakable::Breakable(const Params &params)
	: Entity(findSprite(params.sprite_name)), m_params(params) {
	playState();
}

Breakable::Breakable(CXmlNode node) : Breakable(loadParams(node), node) {}

Breakable::Breakable(Params params, CXmlNode node)
	: Entity(findSprite(params.sprite_name), node), m_params(std::move(params)) {
	playState();
}

Breakable::Breakable(MemoryStream &sr) : Breakable(loadParams(sr), sr) {}

Breakable::Breakable(Params params, MemoryStream &sr)
	: Entity(findSprite(params.sprite_name), sr), m_params(std::move(params)) {
	auto &p = m_params;
	sr.unpack(p.hit_points, p.max_hit_points, p.min_damage, p.max_damage, p.damage_radius,
			  p.damage_type, p.special, p.is_metal, p.ethereal_on_death, p.state_breakable,
			  p.script_state);
	for(int n = 0; n < dmg_count; n++)
		sr.unpack(p.dt[n], p.dr[n]);
}

void Breakable::save(MemoryStream &sr) const {
	const auto &p = m_params;
	sr << p.sprite_name << p.tag << p.sound_type;
	Entity::save(sr);
	sr.pack(p.hit_points, p.max_hit_points, p.min_damage, p.max_damage, p.damage_radius,
			p.damage_type, p.special, p.is_metal, p.ethereal_on_death, p.state_breakable,
			p.script_state);
	for(int n = 0; n < dmg_count; n++)
		sr.pack(p.dt[n], p.dr[n]);
}

XmlNode Breakable::save(XmlNode parent) const {
	auto node = Entity::save(parent);
	const auto &p = m_params;
	node.addAttrib("sprite", node.own(p.sprite_name));
	if(!p.tag.empty())
		node.addAttrib("tag", node.own(p.tag));
	if(!p.sound_type.empty())
		node.addAttrib("sound", node.own(p.sound_type));
	node.addAttrib("max_hp", p.max_hit_points);
	if(p.hit_points != p.max_hit_points)
		node.addAttrib("hp", p.hit_points);
	bool any_dt = false, any_dr = false;
	for(int n = 0; n < dmg_count; n++) {
		any_dt |= p.dt[n] != 0;
		any_dr |= p.dr[n] != 0;
	}
	auto joinInts = [](const int *v) {
		string out;
		for(int n = 0; n < dmg_count; n++)
			out += (n ? " " : "") + toString(v[n]);
		return out;
	};
	if(any_dt)
		node.addAttrib("dt", node.own(joinInts(p.dt)));
	if(any_dr)
		node.addAttrib("dr", node.own(joinInts(p.dr)));
	if(p.max_damage > 0) {
		node.addAttrib("min_damage", p.min_damage);
		node.addAttrib("max_damage", p.max_damage);
		node.addAttrib("damage_radius", p.damage_radius);
		const char *type_name = "explode";
		switch(p.damage_type) {
		case DamageType::fire:
			type_name = "fire";
			break;
		case DamageType::laser:
			type_name = "energy";
			break;
		case DamageType::plasma:
			type_name = "plasma";
			break;
		case DamageType::electric:
			type_name = "electrical";
			break;
		case DamageType::gas:
			type_name = "gas";
			break;
		case DamageType::bullet:
			type_name = "normal";
			break;
		default:
			break;
		}
		node.addAttrib("damage_type", type_name);
		if(p.special != SpecialDamage::none)
			node.addAttrib("damage_special", toString(p.special));
	}
	if(p.is_metal)
		node.addAttrib("metal", 1);
	if(p.ethereal_on_death)
		node.addAttrib("ethereal", 1);
	if(p.state_breakable)
		node.addAttrib("state", 1);
	if(p.script_state != 1)
		node.addAttrib("script_state", p.script_state);
	return node;
}

FlagsType Breakable::flags() const {
	if(isDead() && m_params.ethereal_on_death)
		return Flags::breakable | Flags::static_entity | Flags::occluding;
	return Flags::breakable | Flags::static_entity | Flags::occluding | Flags::colliding;
}

int Breakable::damageAfterArmour(DamageType type, float damage) const {
	// Retail damage resolution (BOS.exe 0x591d33..0x591d9c): the category's Threshold is
	// subtracted, then Resist % of the rest; never below 0.
	int cat = retailDamageCategory(type);
	return applyArmour(damage, m_params.dt[cat], m_params.dr[cat]);
}

int Breakable::applyArmour(float damage, int threshold, int resist_pct) {
	float left = damage - float(threshold);
	left -= left * float(resist_pct) * 0.01f;
	return max(0, int(left + 0.5f));
}

void Breakable::onImpact(DamageType type, float damage, const float3 &force, EntityRef source) {
	if(isDead() || damage <= 0.0f || isClient())
		return;
	int dmg = damageAfterArmour(type, damage);
	if(dmg <= 0)
		return;
	m_params.hit_points = max(0, m_params.hit_points - dmg);
	if(isDead())
		die(source);
	replicate();
}

void Breakable::kill(EntityRef source) {
	if(isDead() || isClient())
		return;
	m_params.hit_points = 0;
	die(source);
	replicate();
}

void Breakable::die(EntityRef source) {
	m_killer = source;
	m_explosion_pending = m_params.max_damage > 0 && m_params.damage_radius > 0.0f;
	playState();
	if(!m_params.sound_type.empty()) {
		string snd = m_params.sound_type + "Death";
		SoundId sid(snd.c_str());
		if(sid.isValid())
			replicateSound(sid, pos());
	}
}

void Breakable::interact(const Entity *) {
	if(m_params.state_breakable && !isDead())
		setScriptState(m_params.script_state ? 0 : 1);
}

void Breakable::restoreState(int hit_points, int script_state) {
	m_params.hit_points = clamp(hit_points, 0, m_params.max_hit_points);
	m_params.script_state = script_state;
	m_explosion_pending = false;
	playState();
	if(isDead())
		finishSequence();
	replicate();
}

void Breakable::setScriptState(int state) {
	if(m_params.script_state == state)
		return;
	m_params.script_state = state;
	playState();
	replicate();
}

void Breakable::playState() {
	if(m_sprite.size() <= 0)
		return;
	if(!isDead()) {
		int seq = -1;
		if(m_params.state_breakable && m_params.script_state == 0)
			seq = m_sprite.findSequence("off");
		if(seq == -1)
			seq = m_sprite.findSequence("default");
		playSequence(seq == -1 ? 0 : seq, false);
		return;
	}
	bool explodes = m_params.max_damage > 0 && m_params.damage_radius > 0.0f;
	int seq = -1;
	if(explodes)
		seq = m_sprite.findSequence("DeathExplode");
	for(const char *name : {"Death", "DeathBroken", "broken", "DeathExplode"})
		if(seq == -1)
			seq = m_sprite.findSequence(name);
	if(seq != -1) {
		playSequence(seq, false);
		if(m_sprite.isSequenceLooped(seq))
			finishSequence();
	}
}

void Breakable::onAnimFinished() {}

void Breakable::think() {
	if(m_explosion_pending) {
		m_explosion_pending = false;
		explode();
	}
}

void Breakable::explode() {
	if(!world())
		return;
	// Death explosion, BOS.exe 0x590b90 (0x591264..0x591a3c, decoded by combat10): when Damage
	// Radius > 0, the entities in the box position +- radius (0x6e73e0, a box, not a sphere)
	// that are living units (vfunc 0x480) and have a clear trace from the breakable (second
	// 0x6e73e0) each get an impact (0x591a70): rand(Min..Max Damage) of the Damage Base Type,
	// the target's Threshold / Resist of that type applied; no distance falloff, no hit roll.
	// Objects and other breakables are not damaged (chains go through "Explode" activation).
	float3 center = boundingBox().center();
	float radius = m_params.damage_radius * retail_tile_units;
	FBox box(center - float3(radius, radius, radius), center + float3(radius, radius, radius));
	vector<ObjectRef> found;
	findAll(found, box, Flags::actor);
	vector<EntityRef> victims;
	for(auto &obj : found) {
		Actor *actor = refEntity<Actor>(obj);
		if(!actor || actor->isDead() || actor->isDying())
			continue;
		Segment3F seg(center, actor->boundingBox().center());
		Intersection isect = trace(seg, {Flags::tile | Flags::colliding, ref()});
		if(!isect.empty() && isect.distance() + 1.0f < seg.length())
			continue;
		victims.push_back(actor->ref());
	}

	for(auto ref : victims) {
		Entity *ent = refEntity(ref);
		if(!ent)
			continue;
		float rolled = float(m_params.min_damage) +
					   float(m_params.max_damage - m_params.min_damage) * random();
		float3 dir = ent->boundingBox().center() - center;
		float len = length(dir);
		float3 force = len > 0.001f ? dir * (20.0f / len) : float3(0.0f, 10.0f, 0.0f);
		ent->onImpact(m_params.damage_type, rolled, force, m_killer);
		if(m_params.special != SpecialDamage::none && ent->typeId() == EntityId::actor)
			Impact::applySpecialDamage(static_cast<Actor *>(ent), m_params.special, rolled, force);
	}
	SoundId boom(m_params.is_metal ? "MetalExplosion" : "DebrisExplosion");
	if(boom.isValid())
		replicateSound(boom, center);
}

}
