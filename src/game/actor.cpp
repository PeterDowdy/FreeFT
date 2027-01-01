// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/actor.h"
#include "game/ladders.h"
#include "game/brain.h"
#include "game/character_rules.h"
#include "game/combat_rules.h"
#include "game/combat_text.h"
#include "game/all_orders.h"
#include "game/crit_table.h"
#include "game/death_match.h"
#include "game/door.h"
#include "game/single_player_mode.h"
#include "game/game_mode.h"
#include "game/item.h"
#include "game/projectile.h"
#include "game/retail_visibility.h"
#include "game/sprite.h"
#include "game/tile.h"
#include "game/weapon.h"
#include "game/world.h"
#include "gfx/scene_renderer.h"
#include "net/socket.h"
#include "sys/data_sheet.h"
#include <algorithm>
#include <cmath>
#include <fwk/math/rotation.h>
#include <map>

//#define DEBUG_SHOOTING

namespace game {

template <class T> static int queryAimZone(const T *sp, const Actor *actor) {
	// an attack with its own aim location (the SentryAI's +0x1b5)
	if(int zone = actor->orderAimZone(); zone >= 0)
		return zone;
	if constexpr(requires(const T *p, const Actor *a) { p->aimZone(a); }) {
		return int(sp->aimZone(actor));
	} else if constexpr(requires(const T *p) { p->aimZone(); }) {
		return int(sp->aimZone());
	} else {
		return 0;
	}
}

Actor::Actor(MemoryStream &sr) : EntityImpl(sr), m_actor(*m_proto.actor) {
	initNaturalWeapons();

	u8 flags;
	sr.unpack(flags, m_stance, m_action);
	m_hit_points = decodeInt(sr);
	m_max_hit_points = max(1, max(m_hit_points, int(m_actor.hit_points)));
	m_sound_variation = decodeInt(sr);
	m_client_id = decodeInt(sr);
	m_faction_id = decodeInt(sr);
	m_dormancy = flags & 2 ? Dormancy::deactivated :
				 flags & 4 ? Dormancy::burrowed :
							 Dormancy::none;

	if(flags & 1)
		sr >> m_target_angle;
	else
		m_target_angle = dirAngle();
	if(flags & 8)
		m_colors.load(sr);
	m_mp_sneaking = flags & 16;
	if(flags & 32)
		sr >> m_command_delay;
	m_inventory.load(sr);
}

Actor::Actor(CXmlNode node)
	: EntityImpl(node), m_actor(*m_proto.actor), m_stance(Stance::stand),
	  m_inventory(node.child("inventory")), m_target_angle(dirAngle()), m_client_id(-1) {
	initNaturalWeapons();
	m_sound_variation = node.attrib<int>("sound_variation") % m_actor.sounds.size();
	m_faction_id = node.attrib<int>("faction_id");
	m_tag = string(node.tryAttrib("tag", ""));
	m_retail_unarmed = string(node.tryAttrib("retail_unarmed", ""));
	m_retail_skills = string(node.tryAttrib("retail_skills", ""));
	m_xp_reward = node.attrib<int>("xp_reward", 0);
	m_retail_npc = node.attrib<int>("retail_npc", 0);
	m_click_speech = string(node.tryAttrib("click_speech", ""));
	m_display_name = string(node.tryAttrib("display_name", ""));
	m_ai_nature = string(node.tryAttrib("ai_nature", ""));
	m_ai_loot_proto = string(node.tryAttrib("ai_loot_proto", ""));
	m_retail_ai = string(node.tryAttrib("retail_ai", ""));
	m_retail_baseai = string(node.tryAttrib("retail_baseai", ""));
	m_retail_taunt = string(node.tryAttrib("retail_taunt", ""));
	m_radiation = node.attrib<int>("radiation", 0);
	m_trade_stats = string(node.tryAttrib("retail_trade_stats", ""));
	if(auto colors = node.tryAttrib("colors"))
		m_colors = SpriteColors::fromString(colors);
	m_hit_points = m_actor.hit_points;
	m_max_hit_points = max(1, int(m_actor.hit_points));
	// Retail "Start Posture" (converted maps)
	if(auto stance = node.tryAttrib("stance"))
		if(auto value = maybeFromString<Stance>(stance))
			m_stance = *value;
	int mobility;
	string move_state;
	retailAIMoveType(mobility, move_state);
	if(node.attrib<bool>("deactivated", false) || move_state == "Deactivate")
		m_dormancy = Dormancy::deactivated;
	else if(node.attrib<bool>("burrowed", false))
		m_dormancy = Dormancy::burrowed;
	if(!animateBurrowed())
		animate(Action::idle);

	// Retail "Make Dead" actors and Overlay corpses are placed already dead.
	if(node.attrib<bool>("dead", false)) {
		m_hit_points = 0;
		auto *order = new DieOrder(DeathId::normal);
		order->m_is_dead = true;
		m_order.reset(order);
		// No frame events: the entity is not in the world yet (no sounds can be played).
		if(int anim_id = m_proto.deathAnimId(DeathId::normal); anim_id != -1) {
			playSequence(anim_id, false);
			m_action = Action::death;
			finishSequence();
		}
	}
}

Actor::Actor(const Proto &proto, Stance stance)
	: EntityImpl(proto), m_actor(*m_proto.actor), m_stance(stance), m_target_angle(dirAngle()),
	  m_client_id(-1) {
	initNaturalWeapons();
	m_sound_variation = rand() % m_actor.sounds.size();
	m_faction_id = 0;
	m_hit_points = m_actor.hit_points;
	m_max_hit_points = max(1, int(m_actor.hit_points));
	animate(Action::idle);
}

static ProtoIndex findActorArmour(const Proto &actor, const Armour &armour) {
	return armour.isDummy() ? actor.index() :
							  findProto(actor.id + ":" + armour.id(), ProtoId::actor_armour);
}

static const Proto &getActorArmour(const Proto &actor, ActorInventory &inventory) {
	ProtoIndex out = actor.index();

	if(inventory.isEquipped(ItemType::armour)) {
		ProtoIndex armour_proto = findActorArmour(actor, inventory.armour());
		if(armour_proto)
			out = armour_proto;
		else
			inventory.unequip(ItemType::armour);
	}

	const ActorArmourProto &proto = static_cast<const ActorArmourProto &>(getProto(out));
	if(inventory.isEquipped(ItemType::weapon) &&
	   !proto.canEquipWeapon(inventory.weapon().classId()))
		inventory.unequip(ItemType::weapon);

	return proto;
}

Actor::Actor(const Proto &proto, ActorInventory &inv)
	: EntityImpl(getActorArmour(proto, inv)), m_actor(*m_proto.actor), m_stance(Stance::stand),
	  m_inventory(inv), m_target_angle(dirAngle()), m_client_id(-1) {
	initNaturalWeapons();
	m_sound_variation = rand() % m_actor.sounds.size();
	m_faction_id = 0;
	m_hit_points = m_actor.hit_points;
	m_max_hit_points = max(1, int(m_actor.hit_points));
	animate(Action::idle);
}

Actor::Actor(const Actor &rhs, const Proto &new_proto) : Actor(new_proto, rhs.m_stance) {
	copyUnitState(rhs);
}

// The unit's own state, kept when its sprite changes (armour swap)
void Actor::copyUnitState(const Actor &rhs) {
	setPos(rhs.pos());
	setDirAngle(rhs.dirAngle());
	m_target_angle = rhs.m_target_angle;
	m_stance = rhs.m_stance;
	m_inventory = rhs.m_inventory;
	m_faction_id = rhs.m_faction_id;
	m_sound_variation = rhs.m_sound_variation;
	m_hit_points = rhs.m_hit_points;
	m_max_hit_points = rhs.m_max_hit_points;
	m_tag = rhs.m_tag;
	m_retail_unarmed = rhs.m_retail_unarmed;
	m_retail_skills = rhs.m_retail_skills;
	m_xp_reward = rhs.m_xp_reward;
	m_mp_sneaking = rhs.m_mp_sneaking;
	m_retail_npc = rhs.m_retail_npc;
	m_click_speech = rhs.m_click_speech;
	m_display_name = rhs.m_display_name;
	m_ai_nature = rhs.m_ai_nature;
	m_ai_loot_proto = rhs.m_ai_loot_proto;
	m_retail_ai = rhs.m_retail_ai;
	m_retail_baseai = rhs.m_retail_baseai;
	m_retail_taunt = rhs.m_retail_taunt;
	m_radiation = rhs.m_radiation;
	m_rad_accum = rhs.m_rad_accum;
	m_glow_accum = rhs.m_glow_accum;
	m_trade_stats = rhs.m_trade_stats;
	m_dormancy = rhs.m_dormancy;
	m_retail_player = rhs.m_retail_player;
	m_retail_team = rhs.m_retail_team;
	m_leg_cripple_timer = rhs.m_leg_cripple_timer;
	m_bonus_ac = rhs.m_bonus_ac;
	m_injuries = rhs.m_injuries;
	m_stun_timer = rhs.m_stun_timer;
	m_colors = rhs.m_colors;
	// Keep the owning client so the squad member is still found (findPC) after the armour swap
	m_client_id = rhs.m_client_id;
	m_last_attacker = rhs.m_last_attacker;
	m_attacker_dir = rhs.m_attacker_dir;
	m_kill_counted = rhs.m_kill_counted;
	m_last_attack_target = rhs.m_last_attack_target;
	m_attack_hand_restore = rhs.m_attack_hand_restore;
	m_punch_override = rhs.m_punch_override;
	m_kick_override = rhs.m_kick_override;
	m_retail_run = rhs.m_retail_run;
	m_command_delay = rhs.m_command_delay;
	initNaturalWeapons();
}

// fin27: retail changes a unit's armour in place: the armour's slot hook (Armour vtable 0x81bd44
// +0x178 = 0x5bf690, slot 2) builds the armoured sprite name (0x628980) and sets it on the unit,
// and the slot change re-sets the unit's current animation by name (0x5546b0 / 0x554b90 call
// 0x368 = 0x541430 with +0xf8e unless it is Attack). Nothing touches the path, so a walk or a
// climb goes on. FreeFT changes the sprite by replacing the actor (updateArmour); the
// replacement takes over here, when World swaps it in: the unit's state as it is now, its
// running and queued orders (the move with its path, climb, Alt reserve), its AI and its
// reaction delay, and it plays the same animation with the new sprite.
// fin27 / fin28: the walk / run / idle / climb animation of `action` for the unit's stance and
// active weapon (-1 for other actions)
int Actor::retailAnimIdFor(Action::Type action) const {
	int anim_id = -1;
	if(isOneOf(action, Action::climb, Action::climb_up, Action::climb_down)) {
		anim_id = m_proto.climbAnimId(action);
		if(anim_id == -1)
			anim_id = m_proto.climbAnimId(Action::climb);
	} else if(isOneOf(action, Action::walk, Action::run, Action::idle)) {
		anim_id = m_proto.animId(action, m_stance, equippedWeaponClass());
		if(anim_id == -1)
			anim_id = m_proto.animId(action, m_stance, WeaponClass::unarmed);
	}
	return anim_id;
}

// fin28: taking an item out of a hand slot (0x554b90; also when a put-in 0x5546b0 replaces one)
// re-sets the current animation by its name (vfunc 0x368 = 0x541430, not while it is "Attack"):
// the active weapon's variant, from its first frame (0x5df6d0). FreeFT re-picks the walk / run /
// idle / climb animation and restarts it.
void Actor::retailReplayAnimation() {
	if(m_action == Action::attack)
		return;
	int anim_id = retailAnimIdFor(m_action);
	if(anim_id != -1)
		restartSequence(anim_id);
}

void Actor::takeOverFrom(Entity &old_entity) {
	if(old_entity.typeId() != EntityId::actor)
		return;
	Actor &old = static_cast<Actor &>(old_entity);
	copyUnitState(old);
	m_move_vec = old.m_move_vec;
	m_internal_order = false;

	// The animation of the old sprite, picked again for the new one (no frame events: the actor
	// is not in the world yet). fin28: from its first frame, as retail: the armour hook 0x5bf690
	// sets the new sprite (vfunc 0x10) and the sequence again by name (vfunc 0xc = 0x5e2ab0 ->
	// 0x5df6d0, which reloads the frame list from the start, +0x135, with a fresh frame timer)
	Action::Type action = old.m_action;
	int anim_id = retailAnimIdFor(action);
	if(anim_id == -1) {
		action = Action::idle;
		anim_id = m_proto.animId(action, m_stance, equippedWeaponClass());
		if(anim_id == -1)
			anim_id = m_proto.animId(action, m_stance, WeaponClass::unarmed);
	}
	if(anim_id != -1) {
		playSequence(anim_id, false);
		m_action = action;
	}

	m_order = std::move(old.m_order);
	m_following_orders = std::move(old.m_following_orders);
	m_ai = std::move(old.m_ai);
	m_aiming_points = std::move(old.m_aiming_points);
	m_aiming_lines = std::move(old.m_aiming_lines);
	m_retail_player = old.m_retail_player;
	m_retail_team = old.m_retail_team;
}

XmlNode Actor::save(XmlNode parent) const {
	auto node = EntityImpl::save(parent);
	node.addAttrib("faction_id", m_faction_id);
	node.addAttrib("sound_variation", m_sound_variation);
	if(!m_tag.empty())
		node.addAttrib("tag", node.own(m_tag));
	if(!m_retail_unarmed.empty())
		node.addAttrib("retail_unarmed", node.own(m_retail_unarmed));
	if(!m_retail_skills.empty())
		node.addAttrib("retail_skills", node.own(m_retail_skills));
	if(m_xp_reward > 0)
		node.addAttrib("xp_reward", m_xp_reward);
	if(m_retail_npc)
		node.addAttrib("retail_npc", m_retail_npc);
	if(!m_click_speech.empty())
		node.addAttrib("click_speech", node.own(m_click_speech));
	if(!m_display_name.empty())
		node.addAttrib("display_name", node.own(m_display_name));
	if(!m_ai_nature.empty())
		node.addAttrib("ai_nature", node.own(m_ai_nature));
	if(!m_ai_loot_proto.empty())
		node.addAttrib("ai_loot_proto", node.own(m_ai_loot_proto));
	if(!m_retail_ai.empty())
		node.addAttrib("retail_ai", node.own(m_retail_ai));
	if(!m_retail_baseai.empty())
		node.addAttrib("retail_baseai", node.own(m_retail_baseai));
	if(!m_retail_taunt.empty())
		node.addAttrib("retail_taunt", node.own(m_retail_taunt));
	if(m_radiation > 0)
		node.addAttrib("radiation", m_radiation);
	if(!m_trade_stats.empty())
		node.addAttrib("retail_trade_stats", node.own(m_trade_stats));
	if(!m_colors.isIdentity())
		node.addAttrib("colors", node.own(m_colors.toString()));
	if(m_dormancy == Dormancy::deactivated)
		node.addAttrib("deactivated", 1);
	else if(m_dormancy == Dormancy::burrowed)
		node.addAttrib("burrowed", 1);
	if(!m_inventory.empty())
		m_inventory.save(node.addChild("inventory"));
	return node;
}

void Actor::save(MemoryStream &sr) const {
	EntityImpl::save(sr);
	u8 flags = (m_target_angle != dirAngle() ? 1 : 0);
	if(m_dormancy == Dormancy::deactivated)
		flags |= 2;
	else if(m_dormancy == Dormancy::burrowed)
		flags |= 4;

	if(!m_colors.isIdentity())
		flags |= 8;
	if(m_mp_sneaking)
		flags |= 16;
	if(m_command_delay > 0.0f)
		flags |= 32;

	sr.pack(flags, m_stance, m_action);
	encodeInt(sr, m_hit_points);
	encodeInt(sr, m_sound_variation);
	encodeInt(sr, m_client_id);
	encodeInt(sr, m_faction_id);

	if(flags & 1)
		sr << m_target_angle;
	if(flags & 8)
		m_colors.save(sr);
	if(flags & 32)
		sr << m_command_delay;
	m_inventory.save(sr);
}

FlagsType Actor::flags() const {
	if(m_dormancy == Dormancy::deactivated)
		return Flags::dynamic_entity | Flags::inactive;
	return Flags::actor | Flags::dynamic_entity | (isDead() ? (FlagsType)0 : Flags::colliding);
}

const FBox Actor::boundingBox() const {
	int3 bbox_size = sprite().bboxSize();
	if(m_stance == Stance::crouch)
		bbox_size.y = 6;
	if(m_stance == Stance::prone || isOneOf(m_action, Action::fallen_back, Action::fallen_forward))
		bbox_size.y = 2;
	if(isDead())
		bbox_size.y = 0;

	return FBox(pos(), pos() + float3(bbox_size));
}

SurfaceId Actor::surfaceUnder() const {
	//TODO: make it more robust
	FBox bbox = boundingBox();
	auto bmin = bbox.min(), bmax = bbox.max();
	bmax.y = bmin.y;
	bmin.y -= 1.0f;
	const Tile *tile = nullptr;
	for(int i = 0; i < 2 && !tile; i++) {
		tile = refTile(findAny({bmin, bmax}, Flags::tile | Flags::colliding));
		bmin.y -= 1.0f;
		bmax.y -= 1.0f;
	}

	return tile ? tile->surfaceId() : SurfaceId::unknown;
}

float Actor::dodgeChance(DamageType, float) const {
	// Retail has no second "dodge" roll after a hit lands (catalogue row 128): avoidance is
	// resolved in the percentage to-hit roll (target AC), in single player and multiplayer.
	return 0.0f;
}

float Actor::fallChance(DamageType, float, const float3 &) const {
	// Retail Actor::ApplyImpact 0x54b720: a hit knocks the unit down only when the impact
	// flags (+0x10e1) have 0x4 or 0x40 (0x54bda0; 0x4 = the knockover special 0x61a0b3,
	// Impact::applySpecialDamage; critical knockdowns are actor_combat's); otherwise it
	// recoils (interruptChance). FreeFT's force-based knockdown (punches ~15 %, kicks ~43 %)
	// has no retail source.
	return 0.0f;
}

// Retail Recoil (BOS.exe 0x54bea5..0x54bf61, after the knock-over check): a hit makes the unit
// recoil (interrupting its action) when the damage exceeds max HP / 10 (integer division, actor
// +0xca6) or the unit has no current action (vfunc 0x370 = 0x541ad0); never while fallen
// (vfunc 0x380) or for gun turrets (vfunc 0x128). No random roll.
float Actor::interruptChance(DamageType, float damage, const float3 &) const {
	if(damage <= 0.0f)
		return 0.0f;
	return retailRecoils(int(damage), m_actor.hit_points, currentOrder() == OrderTypeId::idle) ?
			   1.0f :
			   0.0f;
}

DeathId Actor::deathType(DamageType damage_type, float damage, const float3 &force_vec) const {
	float damage_rate = damage / float(m_actor.hit_points);
	// Violence Level None/Minimal: "No extravagant deaths" (gui_text optionsGameHelp_violenceLevel_2)
	if(combat_text::violenceLevel() <= 1)
		return DeathId::normal;

	if(damage_type == DamageType::plasma || damage_type == DamageType::laser)
		return DeathId::melt;
	if(damage_type == DamageType::electric)
		return DeathId::electrify;
	if(damage_type == DamageType::fire)
		return DeathId::fire;
	if(damage_type == DamageType::explosive && damage_rate > 0.3f)
		return DeathId::explode;
	if(damage_type == DamageType::slashing && damage_rate > 0.2f)
		return DeathId::cut_in_half;
	if(damage_type == DamageType::bullet && damage_rate > 0.2f)
		return DeathId::big_hole;

	//TODO: record recent damage and include this damage in computation
	//TODO: riddled & big_hole

	return DeathId::normal;
}

int Actor::DeliberateHitScope::s_depth = 0;

void Actor::onImpact(DamageType damage_type, float damage, const float3 &force, EntityRef source) {
	onImpact(damage_type, damage, force, source, 0.0f, 0.0f);
}

void Actor::onRetailRam(int damage, const float3 &force, EntityRef driver) {
	DeliberateHitScope deliberate;
	// FreeFT bludgeoning = retail Normal (normalThresh / normalResist); FMJ armour mult 1.0
	onImpact(DamageType::bludgeoning, float(damage), force, driver, 0.0f, 0.0f);
}

void Actor::onImpact(DamageType damage_type, float damage, const float3 &force, EntityRef source,
					 float dr_mod, float armor_bypass) {
	if(m_dormancy == Dormancy::deactivated)
		return;
	// Burrowed actors come out when hit. Deactivated ones (retail move state "Deactivate",
	// actor+0x1a5) are woken only by a new Player Move State (BOS.exe 0x531850 is the only
	// caller of the wake vfunc 0x7b0): damage does not wake them.
	if(damage > 0.0f && m_dormancy == Dormancy::burrowed)
		wakeUp();
	if(damage > 0.0f && source && source != ref() && !isDead()) {
		m_last_attacker = source;
		if(const Entity *src = refEntity(source)) {
			m_attacker_dir = src->pos() - pos();
			m_attacker_dir.y = 0.0f;
		}
	}
	if(!isClient() && source && source != ref() && clientId() >= 0) {
		if(const auto *dm = world() ? dynamic_cast<const DeathMatchServer *>(world()->gameMode()) :
									  nullptr;
		   dm && dm->isTeamMode() && !dm->friendlyFire()) {
			if(const Actor *source_actor = refEntity<Actor>(source);
			   source_actor && source_actor->clientId() >= 0 &&
			   dm->clientTeam(source_actor->clientId()) == dm->clientTeam(clientId()))
				return;
		}
	}

	// Pyromaniac fire x 1.15 belongs to the weapon damage roll (0x5d9b9a), before armour.
	const SoldierRPG *src_sheet = nullptr;
	if(const auto *spm = SinglePlayerMode::activeInstance(); spm && source && source != ref())
		src_sheet = spm->soldierRPGForEntity(source);
	if(damage > 0.0f && src_sheet && damage_type == DamageType::fire &&
	   retailPerkRank(*src_sheet, "Pyromaniac") > 0)
		damage = float(int(damage * 1.15f));

	const ArmourProto &armour_proto = m_inventory.armour().proto();
	// armor_bypass < 0 makes armour more effective (retail ammo armour multiplier > 1, e.g. JHP)
	float bypass_scale = clamp(1.0f - armor_bypass, 0.0f, 2.0f);
	float dt = armour_proto.damageThreshold(damage_type);
	float dr = armour_proto.damageResistance(damage_type);
	SinglePlayerMode *sp = SinglePlayerMode::activeInstance();
	SoldierRPG *rpg = sp ? sp->soldierRPGForEntity(ref()) : nullptr;
	const SoldierRPG *sheet = rpg ? rpg : combatSheet(); // MP: server-side soldier sheet
	if(sheet) {
		// Retail derived DT/DR per damage type (race, Toughness, Tough Hide, Hide of Scars,
		// Tight Nuts, EMP Shielding) add to the armour's (catalogue §1, §3.5 row 116).
		RetailDamageType rt = RetailDamageType::normal;
		switch(damage_type) {
		case DamageType::laser:
		case DamageType::plasma:
			rt = RetailDamageType::energy;
			break;
		case DamageType::fire:
			rt = RetailDamageType::fire;
			break;
		case DamageType::electric:
			rt = RetailDamageType::electrical;
			break;
		case DamageType::explosive:
			rt = RetailDamageType::explode;
			break;
		case DamageType::gas:
			rt = RetailDamageType::gas;
			break;
		default:
			break;
		}
		RetailDerivedStats derived = retailDerivedStats(*sheet);
		dt += float(derived.thresh[(int)rt]);
		float extra_dr = float(derived.resist[(int)rt]);
		// Die Hard: "When your hit points get below 20% you get an additional 10% to resistances"
		if(retailPerkRank(*sheet, "Die Hard") > 0 && m_hit_points * 5 < max(1, m_max_hit_points))
			extra_dr += 10.0f;
		dr += extra_dr / 100.0f;
	}
	// Retail Vehicle vfunc 0x4a8 (0x588d90): an attack on a unit inside the vehicle is an attack
	// on the vehicle. It takes the vehicle's HP only (the hull's own armour applies there);
	// driver and passengers take nothing (FINDINGS R5.1: 0 damage in ~30 s of fire).
	// 0x588d90: an attack aimed at location 2 (head: the driver's seat) with a driver in the
	// vehicle is handed to the driver instead: he takes the damage worked out against the
	// vehicle, the hull takes nothing.
	static bool s_driver_redirect = false;
	if(sp && rpg && rpg->in_vehicle && source && source != ref() && !s_driver_redirect &&
	   combat_text::pendingAimZone(source, ref()) == 1) {
		if(Actor *driver = sp->vehicleDriver()) {
			float hull = float(sp->vehicleHullArmourDamage(damage));
			s_driver_redirect = true;
			driver->onImpact(damage_type, hull, force, source, 0.0f, 1.0f);
			s_driver_redirect = false;
			if(driver != this)
				ThinkingEntity::onImpact(damage_type, 0.0f, force, source);
			return;
		}
	}
	if(sp && rpg && rpg->in_vehicle && source != ref() && !s_driver_redirect) {
		float hull_damage = damage;
		if(source)
			if(const Actor *source_actor = refEntity<Actor>(source))
				hull_damage = float(int(hull_damage * sp->difficultyFactor(*source_actor, *this)));
		if(hull_damage <= 0.0f || sp->applyVehicleHullDamage(ref(), hull_damage)) {
			ThinkingEntity::onImpact(damage_type, 0.0f, force, source);
			return;
		}
	}
	// Retail armour per round (0x612ed3..0x612efb): trunc(d - Thresh * a), then
	// trunc(r - r * Resist% * a * 0.01), a = the ammo armour multiplier (0 = bypass critical).
	// FINDINGS R5.3: Ball (a 1.2f) vs bosLeather (Thresh 2, Resist 25) gives 3-9 for 8-17.
	if(dr_mod == 0.0f && dr * bypass_scale <= 0.90f)
		damage = float(retailArmourRound(int(max(damage, 0.0f)), dt, int(std::lround(dr * 100.0f)),
										 bypass_scale));
	else
		damage = float(int(retailArmourDamage(damage, dt, dr, bypass_scale, dr_mod)));
	// After armour, on the attack's total (0x612f14..0x6131c7, each step truncated):
	// electrical x 0.5 on a living target (vfunc 0x100, not RobotHumanoid / turret / vehicle),
	// x 1.5 otherwise; Living Anatomy +5 on a living target; then the difficulty factor
	// (0x61b990: an AI-team attack on the squad x m, a squad attack on an AI team x 1/m; squad
	// on squad and AI on AI unchanged, FINDINGS R2.26).
	if(damage > 0.0f) {
		bool living = isOrganic();
		if(damage_type == DamageType::electric)
			damage = float(int(damage * (living ? 0.5f : 1.5f)));
		if(living && src_sheet && retailPerkRank(*src_sheet, "Living Anatomy") > 0)
			damage += 5.0f;
	}
	if(sp && source && source != ref())
		if(const Actor *source_actor = refEntity<Actor>(source))
			damage = float(int(damage * sp->difficultyFactor(*source_actor, *this)));
	// Retail bos.cfg game.friendlyFire = 0.25: "the damage percentage friendly fire causes"
	// (catalogue row 99). Applies to stray hits on another member of the same faction; a
	// deliberate (force-fire) attack on a squadmate does full damage (retail_lab FINDINGS R2.25:
	// Mick's MP5 on Farsight 8-17 per hit, MP5 10-20 x Ball 0.9).
	if(sp && source && source != ref()) {
		if(const Actor *source_actor = refEntity<Actor>(source);
		   source_actor && source_actor->factionId() == factionId() &&
		   !source_actor->isAttacking(ref()) && DeliberateHitScope::s_depth == 0)
			damage *= retail_friendly_fire_scale;
	}
	if(rpg && source && source != ref()) {
		rpg->last_attacker = source;
		rpg->last_hit_time = world() ? world()->currentTime() : 0.0;
		// SentryAI attackers list (0x54c5b3 -> vfunc 0x2e4 = 0x53ef80), hostile sources only
		// (0x5e6a90): dead entries and those beyond min(weapon range, 40) are dropped first
		// (retail turrets are actors: FreeFT Turret sources count too)
		const ThinkingEntity *src = refEntity<ThinkingEntity>(source);
		if(src && world() && world()->factionsHostile(factionId(), src->factionId())) {
			// 0x53ef80 starts with 0x2c4: the current sentry target is dropped, the next think
			// is due now. Retail bug A18: 0x2c4 also dropped the commanded target (FreeFT: the
			// CTB persistent attack), even when the shooter was that target, and an Off sentry
			// then stopped attacking; fixed: a player's attack command stands until a new
			// command or the target's death (the search still looks at it first)
			rpg->sentry_target = EntityRef();
			rpg->sentry_next_think = 0.0;
			Weapon w = m_inventory.weapon();
			float keep = 0.0f;
			for(auto amode : all<AttackMode>)
				if(w.attackModes() & amode)
					keep = max(keep, w.range(amode));
			keep = retailSentryAttackerKeepRange(keep / world_units_per_retail_tile);
			FBox box = boundingBox();
			float radius = retailBBoxRadiusTiles(box.width(), box.depth());
			auto &list = rpg->sentry_attackers;
			bool listed = false;
			for(int n = 0; n < (int)list.size();) {
				const ThinkingEntity *u = refEntity<ThinkingEntity>(list[n]);
				bool drop = !u || u->isDead() || u->isDying();
				if(!drop) {
					FBox ubox = u->boundingBox();
					float gap = retailSurfaceDistanceTiles(
						distance(box.center(), ubox.center()),
						radius + retailBBoxRadiusTiles(ubox.width(), ubox.depth()));
					drop = gap > keep;
				}
				if(drop) {
					list.erase(list.begin() + n);
					continue;
				}
				listed |= list[n] == source;
				n++;
			}
			if(!listed)
				list.push_back(source);
		}
	}
	// mp29: the MP server's SentryAI attackers list (0x54c5b3 -> 0x53ef80, the same unit code)
	if(!sp && !isClient() && source && source != ref() && world())
		if(GameMode *mode = world()->gameMode())
			mode->onUnitHit(ref(), source);
	if(damage > 0.0f && sp) {
		damage *= sp->rpgDefenseMultiplier(ref(), damage_type);
	}

	if(isDying()) {
		m_hit_points -= int(damage);
		return;
	}

	GetHitOrder *current = m_order && m_order->typeId() == OrderTypeId::get_hit ?
							   static_cast<GetHitOrder *>(m_order.get()) :
							   nullptr;

	bool is_fallen = current && (current->mode == GetHitOrder::Mode::fall ||
								 current->mode == GetHitOrder::Mode::fallen);

	//TODO: randomization provided by world class
	//TODO: synchronization problems in multiplayer, seed should be passed with damage
	float dodge_chance = dodgeChance(damage_type, damage);
	bool will_dodge = dodge_chance > 0.0f && !is_fallen && !(rpg && rpg->unconscious) &&
					  random() <= dodge_chance;
	float fall_chance = fallChance(damage_type, damage, force);
	bool will_fall = !will_dodge && fall_chance > 0.0f && random() <= fall_chance;
	bool will_interrupt = damage > 0.0f && random() <= interruptChance(damage_type, damage, force);

	if(!will_dodge) {
		// Retail Actor damage 0x54b720 -> 0x502200 (0x54bb73): a squad unit's hit on a living AI
		// unit lowers that unit's team alignment towards the squad by 1 (current matrix only).
		// Retail bug A14: retail did it for every damage event, even 0 after armour, so one
		// harmless hit made a neutral team (base 0: no drift back) hostile for good; fixed:
		// only a hit that does damage counts
		if(!isClient() && source && source != ref() && !isDead() && int(damage) > 0)
			if(auto *spm = SinglePlayerMode::activeInstance())
				spm->retailAlignmentEvent(source, ref(), retail_alignment_damage);
		m_hit_points -= int(damage);
		if(!isClient())
			combat_text::reportDamage(refEntity<Actor>(source), this, int(damage), 0);
		// Retail Actor::TakeDamage 0x54c910: hit spurt + blood drops (blood_fx.h)
		if(!isClient() && world())
			world()->bloodEvent(BloodFx::Event::hit, *this, damage, force);
	}

	if(m_hit_points <= 0) {
		// Manual p.32: "When characters are reduced to 0 hit points or less, they are dead."
		// Retail has no bleed-out state (catalogue row 177).
		if(rpg) {
			rpg->unconscious = false;
			rpg->bleedout_accum = 0.0;
		}
		DeathId death_id = deathType(damage_type, damage, force);
		setOrder(new DieOrder(death_id), true);
		if(!isClient())
			combat_text::reportDeath(this, death_id);
		onKill(ref(), source);
	} else {
		if(will_fall) {
			float fall_time = (damage / float(m_actor.hit_points)) * length(force) * random();

			if(is_fallen && current)
				current->fall_time += fall_time;
			else
				setOrder(new GetHitOrder(force, fall_time), true);
		} else if(!current) {
			auto current_type_id = m_order ? m_order->typeId() : Maybe<OrderTypeId>();

			if(current_type_id != OrderTypeId::change_stance &&
			   (current_type_id == OrderTypeId::idle || will_interrupt))
				setOrder(new GetHitOrder(will_dodge), true);
			else if(!will_dodge)
				replicateSound(m_actor.sounds[m_sound_variation].hit, pos());
		}
	}

	//TODO: maybe this should be called first?
	ThinkingEntity::onImpact(damage_type, damage, force, source);
}

void Actor::updateArmour() {
	ProtoIndex proto_idx = findActorArmour(m_actor, m_inventory.armour());

	if(proto_idx) {
		const Proto &new_proto = getProto(proto_idx);
		replaceMyself(PEntity(new Actor(*this, new_proto)));
	}
}

WeaponClass Actor::equippedWeaponClass() const { return m_inventory.weapon().classId(); }

bool Actor::canSee(EntityRef target_ref, bool simple_test) {
	const Entity *target = refEntity(target_ref);
	if(!target || isDead() || ((flags() | target->flags()) & Flags::inactive))
		return false;

	const FBox &box = boundingBox();
	const FBox &target_box = target->boundingBox();
	float3 eye_pos = retailSightPoint(box);
	if(!retailSightInRange(eye_pos, retailSightPoint(target_box)))
		return false;

	if(sneakHiddenFrom(*target))
		return false;

	if(simple_test)
		return true;

	return world()->isVisible(eye_pos, target_ref, ref(),
							  target->typeId() == EntityId::actor ? 4 : 3);
}

bool Actor::sneakHiddenFrom(const Entity &target) const {
	if(const auto *sp = SinglePlayerMode::activeInstance()) {
		if(target.typeId() == EntityId::actor &&
		   static_cast<const Actor &>(target).factionId() != m_faction_id) {
			if(sp->sneakHidden(this, target.ref()))
				return true;
		}
	} else if(target.typeId() == EntityId::actor) {
		// MP: a sneaking enemy stays unseen until the server's detection check (BOS.exe
		// Sneak::Update 0x5a1fe0, every 5 s) reveals it and ends the sneak
		const Actor &ta = static_cast<const Actor &>(target);
		if(ta.mpSneaking() && world() && mpEnemies(*world(), *this, ta))
			return true;
	}
	return false;
}

int Actor::currentPerception() const {
	int per = 0;
	string race;
	if(const auto *sp = SinglePlayerMode::activeInstance()) {
		if(const SoldierRPG *rpg = sp->soldierRPGForEntity(ref())) {
			per = rpg->per;
			race = rpg->race;
		} else if(retailNpcPerception(per)) {
			return per;
		} else {
			return 0;
		}
	} else if(const SoldierRPG *sheet = combatSheet()) { // MP server: the live sheet
		per = sheet->per;
		race = sheet->race;
	} else {
		const World *w = world();
		const auto *dmc = w ? dynamic_cast<const DeathMatchClient *>(w->gameMode()) : nullptr;
		const auto *pc = dmc ? dmc->pcSheet(ref()) : nullptr;
		if(!pc)
			return 0;
		per = pc->def.special[1] + pc->special_delta[1];
		race = pc->def.race;
	}
	per += m_inventory.armour().proto().effect("perception");
	return clamp(per, 1, retail::raceRules(race).stat_max[1] + 2);
}

bool Actor::senses(EntityRef target_ref) {
	const auto *target = dynamic_cast<const ThinkingEntity *>(refEntity(target_ref));
	if(!target || isDead() || target->isDead() || target == this ||
	   ((flags() | target->flags()) & Flags::inactive) || sneakHiddenFrom(*target))
		return false;
	auto feet = [](const FBox &b) { return float3(b.center().x, b.y(), b.center().z); };
	float3 from = feet(boundingBox()), to = feet(target->boundingBox());
	// Cheap reject before the sheet lookup: Perception is at most 20 here
	if(!retailSenses(from, to, 20))
		return false;
	return retailSenses(from, to, currentPerception());
}

//TODO: move to actorinventory (part at least)
bool Actor::canEquipItem(const Item &item) const {
	if(item.type() == ItemType::weapon)
		return m_proto.canEquipWeapon(Weapon(item).classId());
	else if(item.type() == ItemType::armour)
		return (bool)findActorArmour(m_actor, Armour(item));
	else if(item.type() == ItemType::ammo)
		return m_inventory.weapon().proto().ammo_class_id == Ammo(item).classId();

	// Any other item can be held in a hand (kits, stimpaks, books, ...)
	return item.type() == ItemType::other && !item.isDummy();
}

bool Actor::canChangeStance() const { return m_proto.canChangeStance(); }

bool Actor::setOrder(POrder &&order, bool force) {
	if(order->typeId() == OrderTypeId::look_at) {
		if((m_order && m_order->typeId() != OrderTypeId::idle) || !m_following_orders.empty())
			return false;
	}

	// fin26: a player's command (retail actor dispatcher 0x5747e0; FreeFT AI orders and the orders
	// a unit gives itself are not retail commands)
	if(!force && !m_ai && !m_internal_order) {
		OrderTypeId type = order->typeId();
		// Every command first empties the unit's queue (vfunc 0x660 = 0x545a10(1)); the order
		// running now (retail: the path) goes on until the new one starts
		emptyCommandQueue();
		// fin27: a move, pick-up, use or skill / item use (commands 0, 3, 4, 0x16, 0x17) clears the
		// SentryAI's targets (0x576c8a -> 0x2c4 = 0x53edb0: current target +0x1b9 and the
		// commanded one +0x1bd, which FreeFT's CTB persistent attack models); an attack sets a new
		// commanded target (0x2e0); Stop, stances and inventory commands keep them
		if(commandClearsSentryTargets(type)) {
			if(auto *sp = SinglePlayerMode::activeInstance())
				sp->clearSentryTargets(ref());
			else if(auto *dm = world() ? dynamic_cast<DeathMatchServer *>(world()->gameMode()) :
										 nullptr)
				dm->clearCommandedTarget(ref()); // fin28: MP the same
		}
		bool delayed = retailCommandDelayed(type);
		if(isClimbing()) {
			// fin25: an attack (0x546760) or a stance change (0x5464d0) is refused while the unit
			// climbs (0x378); fin26: so is a use (command 4, 0x548c40). The climb goes on; the
			// reaction delay is still rolled (0x57669f follows the refused command too)
			bool refused = climbRefusesOrder(type);
			if(type == OrderTypeId::interact) {
				const auto &io = static_cast<const InteractOrder &>(*order);
				const Entity *target = refEntity(io.m_target);
				bool pickup = io.m_mode ? *io.m_mode == InteractionMode::pickup :
										  target && target->typeId() == EntityId::item;
				refused = climbRefusesInteract(pickup);
			}
			if(refused) {
				if(type == OrderTypeId::attack)
					refundAttackCommand(static_cast<const AttackOrder &>(*order));
				if(delayed && m_command_delay <= 0.0f)
					rollCommandDelay();
				return false;
			}
		}
		// fin26: drop / equip / unequip (commands 5 / 6 / 7) run at once and leave the path alone:
		// a climbing or walking unit goes on (FreeFT stopped the walk / waited for the climb).
		// fin27: also armour, and also a unit standing still: retail plays no animation for them
		// (0x557350 / 0x555b50 / 0x555ac0 only re-set the current animation, 0x5546b0 / 0x554b90)
		if(climbRunsAtOnce(type) && !isDying() && !isDead() && runInventoryCommandNow(*order))
			return true;
		// fin26: the reaction delay (0x57669f): a pending one is not rolled again
		if(delayed && m_command_delay <= 0.0f)
			rollCommandDelay();
		if(delayed && m_command_delay > 0.0f) {
			// queued: the current order goes on until the delay ends (Actor::think)
			replicate();
			return ThinkingEntity::setOrder(std::move(order), false);
		}
	}

	if(m_order && order->typeId() == m_order->typeId()) {
		if(order->typeId() == OrderTypeId::change_stance) {
			ChangeStanceOrder *current_order = static_cast<ChangeStanceOrder *>(m_order.get());
			ChangeStanceOrder *new_order = static_cast<ChangeStanceOrder *>(order.get());

			current_order->m_target_stance = new_order->m_target_stance;
			order.reset();
		}
	}

	if(order && m_order && m_order->typeId() != OrderTypeId::change_stance)
		m_order->cancel();

	return ThinkingEntity::setOrder(std::move(order), force);
}

bool Actor::setInternalOrder(POrder &&order) {
	if(order)
		order->m_unit_order = true;
	bool prev = m_internal_order;
	m_internal_order = true;
	bool ret = setOrder(std::move(order));
	m_internal_order = prev;
	return ret;
}

// fin26: retail 0x545a10 frees every queued command. A queued attack command whose AP the click
// paid (TB / ITB / CTB, fin21) gets them back: retail only charges an attack when it runs
// (0x54a980).
void Actor::emptyCommandQueue() {
	// Retail runs the inventory commands (5 / 6 / 7, container transfers) at once, so they are
	// never in its queue: FreeFT's waiting inventory orders stay
	vector<POrder> kept;
	for(auto &queued : m_following_orders) {
		if(!queued)
			continue;
		if(climbRunsAtOnce(queued->typeId()) || queued->typeId() == OrderTypeId::transfer_item)
			kept.emplace_back(std::move(queued));
		else if(queued->typeId() == OrderTypeId::attack)
			refundAttackCommand(static_cast<const AttackOrder &>(*queued));
	}
	m_following_orders = std::move(kept);
}

// fin26: an attack command dropped before it ran gets back the AP its click paid (SP TB / ITB /
// CTB: fin21's charge; MP CTB: payCtbAP)
void Actor::refundAttackCommand(const AttackOrder &attack) {
	if(isClient() || !attack.m_player_command || attack.m_command_ap)
		return;
	if(auto *sp = SinglePlayerMode::activeInstance())
		sp->refundCommandAttackAP(ref(), commandAttackAPCost(attack));
	else if(auto *dm = world() ? dynamic_cast<DeathMatchServer *>(world()->gameMode()) : nullptr)
		dm->refundCtbAttackAP(ref(), attack);
}

// fin26: r = draw(0, (15 - maxAP) * 0.04 + 0.1) from the world RNG; r > 0.07 delays the command
// (combat_rules.h retailCommandDelay). maxAP: the unit's stat +0xcae (the soldier sheet's max AP;
// a unit without one: 10, as the MP CTB default)
void Actor::rollCommandDelay() {
	if(!world() || isClient())
		return;
	int max_ap = 10;
	if(const SoldierRPG *sheet = combatSheet())
		max_ap = sheet->max_ap > 0.0f ? int(sheet->max_ap) : retailDerivedStats(*sheet).max_ap;
	m_command_delay = retailCommandDelay(max_ap, retailRand15());
}

bool Actor::holdsFollowingOrders() const {
	// fin27: the SentryAI's re-attack (the CTB persistent attack) runs the attack directly
	// (0x53df00 -> vfunc 0x4a0 = 0x54a980), outside the queue: a pending delay does not hold it
	return m_command_delay > 0.0f && !m_following_orders.empty() &&
		   !m_following_orders.front()->m_unit_order &&
		   retailCommandDelayed(m_following_orders.front()->typeId());
}

// fin26: retail runs drop / equip / unequip at once (commands 5 / 6 / 7: 0x557350, 0x555b50,
// 0x555ac0; none touches the path), also while the unit climbs or walks. FreeFT applies the item
// move here, without the order's animation, and the move goes on. fin27: armour too (the
// replacement actor of updateArmour takes over the move, takeOverFrom), and a unit standing still
// gets no animation either: retail's slot changes only re-set the current animation by name
// (0x5546b0 / 0x554b90 -> 0x368 = 0x541430, not during Attack).
bool Actor::runInventoryCommandNow(const Order &order) {
	if(order.typeId() == OrderTypeId::drop_item) {
		const auto &drop = static_cast<const DropItemOrder &>(order);
		int item_id = m_inventory.find(drop.m_item);
		if(item_id != -1 && drop.m_count > 0) {
			int count = min(drop.m_count, m_inventory[item_id].count);
			m_inventory.remove(item_id, count);
			addNewEntity<ItemEntity>(pos(), drop.m_item, count);
		}
		replicate();
		return true;
	}
	if(order.typeId() == OrderTypeId::equip_item) {
		const auto &equip = static_cast<const EquipItemOrder &>(order);
		if(!equip.m_item.isDummy() && equip.m_item.type() == ItemType::armour) {
			// fin27: the armour slot (0x5546b0, slot 2) runs CanUseItem first; the sprite changes
			// in place in retail (FreeFT: updateArmour, the replacement keeps the move going)
			int item_id = m_inventory.find(equip.m_item);
			if(item_id != -1 && m_inventory.armour() != equip.m_item &&
			   retailCanUse(equip.m_item, RetailUseParams::not_held) == RetailUseReason::ok) {
				m_inventory.equip(item_id, 1);
				updateArmour();
			}
			replicate();
			return true;
		}
		int hand = equip.m_hand >= 0 && equip.m_hand < ActorInventory::num_hands ?
					   equip.m_hand :
					   m_inventory.activeHand();
		if(equip.m_item.isDummy()) {
			if(equip.m_hand >= 0 && equip.m_hand < ActorInventory::num_hands)
				m_inventory.setActiveHand(equip.m_hand);
		} else if(int item_id = m_inventory.find(equip.m_item); item_id != -1) {
			if(equip.m_item.type() == ItemType::ammo) {
				Weapon weapon = m_inventory.handWeapon(hand);
				auto loaded = m_inventory.handAmmo(hand);
				if(!(loaded.item == equip.m_item && loaded.count >= weapon.maxAmmo())) {
					int count = min(weapon.maxAmmo(), m_inventory[item_id].count);
					if(count && m_inventory.equipHand(item_id, hand, count))
						replicateSound(weapon.soundId(WeaponSoundType::reload), pos());
				}
			} else if(!(equip.m_item.type() == ItemType::weapon &&
						m_inventory.handItem(hand) == equip.m_item &&
						Weapon(equip.m_item).maxAmmo() > 0)) {
				bool replaces = !m_inventory.handItem(hand).isDummy();
				if(m_inventory.equipHand(item_id, hand, max(1, equip.m_count)) && replaces)
					retailReplayAnimation();
			}
		}
		replicate();
		return true;
	}
	if(order.typeId() == OrderTypeId::unequip_item) {
		const auto &unequip = static_cast<const UnequipItemOrder &>(order);
		if(unequip.m_item_type == ItemType::armour) {
			// fin27: 0x555ac0 -> 0x50c: the slot is emptied (0x554b90) at once
			if(m_inventory.unequip(ItemType::armour) != -1)
				updateArmour();
			replicate();
			return true;
		}
		if(unequip.m_item_type == ItemType::weapon || unequip.m_item_type == ItemType::other) {
			int hand = unequip.m_hand >= 0 && unequip.m_hand < ActorInventory::num_hands ?
						   unequip.m_hand :
						   m_inventory.activeHand();
			bool held = !m_inventory.handItem(hand).isDummy();
			m_inventory.unequipHand(hand);
			if(held)
				retailReplayAnimation();
		} else {
			m_inventory.unequip(unequip.m_item_type);
		}
		replicate();
		return true;
	}
	return false;
}

bool Actor::useStimpakFromInventory() { return useStimpakOn(*this); }

bool Actor::useStimpakOn(Actor &patient) {
	if(isDying() || isDead() || patient.isDying() || patient.isDead())
		return false;
	int max_hp = patient.m_max_hit_points > 0 ? patient.m_max_hit_points :
												int(patient.m_actor.hit_points);
	if(max_hp <= 0 || patient.m_hit_points >= max_hp)
		return false;

	// Backpack entries, then both hands (vfunc 0x54c); the first highest value wins
	int best_entry = -1, best_hand = -1;
	float best_value = 0.0f;
	// Retail bug I3: 0x5c5210 scored only the instant hitPoints roll, so the super stimpak (its
	// heal is the first timed stage's +75 HP) scored 0 and was never used; fixed: an item
	// without an instant hitPoints roll is scored (and heals) by its first stage's hitPoints
	auto heal_range = [](const OtherItemProto &proto) -> Pair<int> {
		if(proto.instant_attrib == "hitPoints")
			return {proto.instant_min, proto.instant_max};
		for(auto &stage : proto.stages)
			if(stage.enabled) {
				for(auto &[name, delta] : stage.status)
					if(name == "hitPoints" && delta > 0)
						return {delta, delta};
				break;
			}
		return {0, 0};
	};
	auto value = [&](const Item &item) {
		if(item.isDummy() || item.type() != ItemType::other)
			return 0.0f;
		auto [lo, hi] = heal_range(static_cast<const OtherItemProto &>(item.proto()));
		return aiHealItemValue(hi > 0, lo, hi, patient.m_hit_points, max_hp);
	};
	for(int n = 0; n < m_inventory.size(); n++)
		if(float v = value(m_inventory[n].item); v > best_value) {
			best_value = v;
			best_entry = n;
		}
	for(int hand = 0; hand < ActorInventory::num_hands; hand++)
		if(float v = value(m_inventory.handItem(hand)); v > best_value) {
			best_value = v;
			best_entry = -1;
			best_hand = hand;
		}
	if(best_entry == -1 && best_hand == -1)
		return false;
	const Item &item = best_hand != -1 ? m_inventory.handItem(best_hand) : m_inventory[best_entry].item;
	auto [heal_min, heal_max] = heal_range(static_cast<const OtherItemProto &>(item.proto()));
	int heal = heal_min + min(heal_max - heal_min, int(random() * float(heal_max - heal_min + 1)));
	if(best_hand != -1)
		m_inventory.consumeHand(best_hand, 1);
	else
		m_inventory.remove(best_entry, 1);
	patient.m_hit_points += clamp(heal, 0, max_hp - patient.m_hit_points);
	return true;
}

void Actor::think() {
	if(m_dormancy == Dormancy::deactivated)
		return;
	float dt = timeDelta();
	if(m_leg_cripple_timer > 0.0f)
		m_leg_cripple_timer = max(0.0f, m_leg_cripple_timer - dt);
	if(m_stun_timer > 0.0f)
		m_stun_timer = max(0.0f, m_stun_timer - dt);
	// fin26: the reaction delay ends (0x56c63a: time past +0x104b): the queue's first command
	// starts now (0x545a80), replacing the order that was still running
	if(m_command_delay > 0.0f) {
		m_command_delay -= dt;
		if(m_command_delay <= 0.0f) {
			m_command_delay = 0.0f;
			if(!m_following_orders.empty() && m_order &&
			   m_order->typeId() != OrderTypeId::change_stance)
				m_order->cancel();
		}
	}
	ThinkingEntity::think();
	m_move_vec = float3(0, 0, 0);
}

void Actor::onOrderStart() {
	if(m_attack_hand_restore >= 0) {
		m_inventory.setActiveHand(m_attack_hand_restore);
		m_attack_hand_restore = -1;
	}
}

// sets direction
void Actor::lookAt(const float3 &pos, bool at_once) { //TODO: rounding
	float3 center = boundingBox().center();
	float2 dir(pos.x - center.x, pos.z - center.z);
	float len = length(dir);
	if(len < big_epsilon)
		return;

	dir = dir / len;
	m_target_angle = vectorToAngle(dir);
	if(at_once)
		setDirAngle(m_target_angle);
}

void Actor::nextFrame() {
	if(m_dormancy == Dormancy::deactivated)
		return;
	setDirAngle(blendAngles(dirAngle(), m_target_angle, pi / 4.0f));
	ThinkingEntity::nextFrame();
}

bool Actor::isDying() const { return m_order && m_order->typeId() == OrderTypeId::die; }

// Burrowed actors (scurrybots) idle in their "StandBurrowed" sequence.
bool Actor::animateBurrowed() {
	if(m_dormancy != Dormancy::burrowed)
		return false;
	int seq_id = m_sprite.findSequence("StandBurrowed");
	if(seq_id == -1)
		return false;
	playSequence(seq_id);
	m_action = Action::idle;
	return true;
}

void Actor::wakeUp() {
	if(m_dormancy == Dormancy::none)
		return;
	bool was_burrowed = m_dormancy == Dormancy::burrowed;
	m_dormancy = Dormancy::none;
	if(isDying() || currentOrder() != OrderTypeId::idle)
		return;
	if(was_burrowed) {
		if(int seq_id = m_sprite.findSequence("StandBurrowOut"); seq_id != -1) {
			playSequence(seq_id);
			m_action = Action::idle;
			return;
		}
	}
	animate(Action::idle);
}

void Actor::makeCorpse() {
	m_hit_points = min(m_hit_points, 0);
	m_inventory.removeUnlootable();
	auto *order = new DieOrder(DeathId::normal);
	order->m_is_dead = true;
	m_order.reset(order);
	if(int anim_id = m_proto.deathAnimId(DeathId::normal); anim_id != -1) {
		playSequence(anim_id, false);
		m_action = Action::death;
		finishSequence();
	}
}

bool Actor::isDead() const {
	return m_order && m_order->typeId() == OrderTypeId::die &&
		   static_cast<DieOrder *>(m_order.get())->m_is_dead;
}

bool Actor::animate(Action::Type action) {
	DASSERT(!Action::isSpecial(action));

	int anim_id = m_proto.animId(action, m_stance, equippedWeaponClass());
	if(anim_id == -1 && Action::isNormal(action))
		anim_id = m_proto.animId(action, m_stance, WeaponClass::unarmed);

	if(anim_id == -1)
		return false;

	m_action = action;
	playSequence(anim_id);

	return true;
}

bool Actor::animateDeath(DeathId death_type) {
	int anim_id = m_proto.deathAnimId(death_type);
	if(anim_id == -1)
		return false;
	playSequence(anim_id);
	m_action = Action::death;
	return true;
}

const Path Actor::currentPath() const {
	if(m_order && m_order->typeId() == OrderTypeId::move)
		return Path(static_cast<MoveOrder *>(m_order.get())->m_path);

	return Path();
}

const float3 Actor::estimateMove(float time_advance) const { return m_move_vec * time_advance; }

Actor::FollowPathResult Actor::followPath(const Path &path, PathPos &path_pos, bool run,
										  float ap_reserve) {
	bool leg_crippled = m_leg_cripple_timer > 0.0f;
	bool encumbered = false;
	auto *sp = SinglePlayerMode::activeInstance();
	if(sp) {
		if(const SoldierRPG *rpg = sp->soldierRPGForEntity(ref())) {
			if(rpg->crippled_leg)
				leg_crippled = true;
		}
		if(sp->isEncumbered(this))
			encumbered = true;
	}
	// Rabid: the cripple / winded getters report nothing (0x551a20..0x551b88)
	bool rabid = isRabid();
	leg_crippled = leg_crippled && !rabid;
	bool can_run = run && m_stance == Stance::stand && !leg_crippled && !encumbered &&
				   (rabid || !isWinded());
	float speed = m_actor.speeds[can_run ? 3 : (int)m_stance];
	// Retail climb speed: the climb animation's movement (ladders.h)
	if(int climb_dir = path.climbDir(path_pos))
		speed = m_actor.speeds[(int)Stance::stand] *
				climbSpeedFactor(m_proto.sprite_name, climb_dir > 0);
	if(leg_crippled)
		speed *= 0.55f;
	if(encumbered)
		speed *= 0.65f;
	float dist = speed * timeDelta();
	float max_step = 1.0f;
	bool has_finished = false;

	while(dist > 0.0f && !has_finished) {
		float step = min(dist, max_step);
		dist -= step;
		float walked = min(step, path.length(path_pos));
		// fin24: a step on the vertical part of a ladder is a climb (0x55ba20 rate 1.0)
		bool climbing = path.isClimb(path_pos);
		PathPos prev_path_pos = path_pos;
		if(path.follow(path_pos, step))
			has_finished = true;

		float3 new_pos = path.pos(path_pos);
		FBox bbox = (FBox)encloseIntegral(boundingBox() + new_pos - pos());
		// On a ladder and stepping on / off it the unit passes the wall and roof edge
		bool on_ladder = path.nearClimb(path_pos);

		ObjectRef tile_ref = on_ladder ? ObjectRef() : findAny(bbox, Flags::tile | Flags::colliding);
		if(tile_ref) {
			const FBox tile_bbox = refBBox(tile_ref);
			float diff = bbox.y() - tile_bbox.ey();
			if(diff > 1.0f) {
				fixPosition();
				return FollowPathResult::collided;
			}
			if(diff > 0.0f) {
				new_pos.y += diff;
				bbox = bbox + float3(0, diff, 0);
			}
		}

		bbox.inset(0.05f);

		vector<ObjectRef> dyn_hits;
		world()->findAll(dyn_hits, bbox, {Flags::dynamic_entity | Flags::colliding, ref()});
		bool blocked = false;
		for(ObjectRef hit : dyn_hits) {
			if(Door *door = refEntity<Door>(hit)) {
				if(door->isOpened() || door->isOpening())
					continue;
				if(!door->isLocked()) {
					door->interact(this);
					continue;
				}
			}
			blocked = true;
			break;
		}
		if(blocked) {
			fixPosition();
			//TODO: response to collision
			return FollowPathResult::collided;
		}

		// fin23: in TB / ITB each step is paid as it is taken (0x55ba20); a step the AP do not
		// pay for stops the move where it is, and the AP of the steps not taken are kept.
		// fin24: on a ladder too: 0x55ba20 has no exemption for a climb (its step costs the
		// climbing rate); the stop 0x55cf90 leaves the unit hanging there and its idle
		// animation is Climb (0x542ac0). The next move starts from the ladder
		// (LadderMap::hangingPath).
		// mp29: the MP server's turn-based games pay the same way (GameMode::payUnitMoveStep)
		bool step_paid = true;
		if(!isClient()) {
			if(sp)
				step_paid = sp->payMoveStep(ref(), walked, ap_reserve, climbing);
			else if(GameMode *mode = world() ? world()->gameMode() : nullptr)
				step_paid = mode->payUnitMoveStep(ref(), walked, ap_reserve, climbing);
		}
		if(!step_paid) {
			path_pos = prev_path_pos;
			if(on_ladder)
				setPos(float3(int3(pos() + float3(0.5f, 0.5f, 0.5f))));
			else
				fixPosition();
			return FollowPathResult::out_of_ap;
		}

		m_move_vec = (new_pos - pos()) * speed / step;
		if(std::abs(new_pos.x - pos().x) + std::abs(new_pos.z - pos().z) > 0.001f)
			lookAt(new_pos + bboxSize() * 0.5f);
		setPos(new_pos);
	}

	if(has_finished)
		fixPosition();

	return has_finished ? FollowPathResult::finished : FollowPathResult::moved;
}

void Actor::fixPosition() {
	int3 new_pos(pos() + float3(0.5f, -0.5f, 0.5f));
	setPos((float3)new_pos);

	for(int i = 0; i < 2 && findAny(boundingBox(), Flags::tile | Flags::colliding); i++)
		setPos(pos() + float3(0.0f, 1.0f, 0.0f));
}

void Actor::fireProjectile(const FBox &target_box, const Weapon &weapon, float randomness,
						   float extra_damage_mod, bool allow_aimed, bool forced_miss,
						   EntityRef forced_target, bool no_crit, float armor_bypass) {
	if(isClient())
		return;

	auto seg = computeBestShootingRay(target_box, weapon);
	DASSERT(!seg.empty());
	Ray3F best_ray = *seg.asRay();

	if(forced_target) {
		// The retail roll decided this round hits forced_target: aim at it
		best_ray = Ray3F(best_ray.origin(), normalize(target_box.center() - best_ray.origin()));
	} else if(forced_miss) {
		// The retail roll decided this is a miss: aim beside the target so the projectile is
		// still visible but passes it (it can still hit whoever stands in its way).
		float3 dir = best_ray.dir();
		float3 side = cross(dir, float3(0.0f, 1.0f, 0.0f));
		if(length(side) < 0.01f)
			side = float3(1.0f, 0.0f, 0.0f);
		side = normalize(side);
		float3 tsize = target_box.size();
		float radius = max(tsize.x, tsize.z) * 0.75f + 0.75f + random() * 2.0f;
		float sign = random() < 0.5f ? -1.0f : 1.0f;
		float3 aim = target_box.center() + side * (radius * sign) +
					 float3(0.0f, (random() - 0.5f) * tsize.y, 0.0f);
		best_ray = Ray3F(best_ray.origin(), normalize(aim - best_ray.origin()));
	} else if(randomness > 0.0f) {
		float3 dir = normalize(perturbVector(best_ray.dir(), random(), random(), randomness));
		best_ray = Ray3F(best_ray.origin(), dir);
	}

#ifdef DEBUG_SHOOTING
	{
		m_aiming_lines.clear();
		m_aiming_lines.push_back(best_ray.origin());
		Intersection isect = trace(best_ray, {Flags::all | Flags::colliding, ref()});
		m_aiming_lines.push_back(best_ray.origin() + best_ray.dir() * isect.distance());
	}
#endif

	//TODO: spawned projectiles should be centered
	if(const ProjectileProto *proj_proto = weapon.projectileProto()) {
		float dmg_mod = weapon.proto().damage_mod * extra_damage_mod;
		float ammo_dr_mod = 0.0f;
		int aim_zone = 0;
		bool is_crit = false;

		const auto &ammo_entry = m_inventory.ammo();
		if(!ammo_entry.item.isDummy()) {
			Ammo ammo(ammo_entry.item);
			dmg_mod *= ammo.dmgMult() / max(0.01f, ammo.dmgDiv());
			ammo_dr_mod = ammo.drMod();
		}

		bool is_burst = !allow_aimed ||
						(m_order && m_order->typeId() == OrderTypeId::attack &&
						 static_cast<const AttackOrder *>(m_order.get())->m_mode ==
							 AttackMode::burst);
		// Retail per-mode damage multiplier and "Can Call Shot" flag
		AttackMode fire_mode = AttackMode::single;
		if(m_order && m_order->typeId() == OrderTypeId::attack &&
		   static_cast<const AttackOrder *>(m_order.get())->m_mode)
			fire_mode = *static_cast<const AttackOrder *>(m_order.get())->m_mode;
		else if(is_burst)
			fire_mode = AttackMode::burst;
		dmg_mod *= weapon.proto().modeDamageMult(fire_mode);
		bool can_aim = !is_burst && weapon.proto().canCallShot(fire_mode);
		if(const auto *sp = SinglePlayerMode::activeInstance()) {
			dmg_mod *= sp->rpgDamageMultiplier(ref(), weapon, random(), is_crit, !is_burst);
			if(can_aim && sp->soldierRPGForEntity(ref()) != nullptr)
				aim_zone = queryAimZone(sp, this);
		} else if(const SoldierRPG *sheet = combatSheet()) {
			dmg_mod *= sheetDamageMultiplier(*sheet, weapon);
		}
		auto *projectile = new Projectile(*proj_proto, actualDirAngle(), best_ray.dir(), ref(),
										  dmg_mod, ammo_dr_mod, aim_zone, is_crit);
		if(forced_target)
			projectile->setForcedHit(forced_target, no_crit, armor_bypass);
		else if(forced_miss)
			projectile->setForcedMiss();
		PEntity entity(projectile);
		entity->setPos(best_ray.origin());
		addEntity(std::move(entity));
	}
}

void Actor::makeImpact(EntityRef target, const Weapon &weapon) {
	DASSERT(weapon.proto().impact.isValid());

	if(target) {
		Actor *hit_actor = refEntity<Actor>(target);
		SinglePlayerMode *sp = SinglePlayerMode::activeInstance();
		// Retail percentage roll: Melee/Unarmed skill - target AC - aimed penalty (Manual p.30)
		if((sp || combatSheet()) && hit_actor && !hit_actor->isDead()) {
			float chance = retailHitChance(weapon, hit_actor, false);
			if(rollRetailCriticalFailure(hit_actor) || random() >= chance) {
				onAttackMiss(false);
				return;
			}
		}

		const Armour &armour = m_inventory.armour();
		float damage_mod = weapon.proto().damage_mod * armour.proto().melee_mod;
		int aim_zone = 0;
		bool crit = false;
		float armor_bypass = 0.0f;
		// Retail per-mode damage multiplier and "Can Call Shot" flag
		bool can_aim = true;
		if(m_order && m_order->typeId() == OrderTypeId::attack &&
		   static_cast<const AttackOrder *>(m_order.get())->m_mode) {
			AttackMode melee_mode = *static_cast<const AttackOrder *>(m_order.get())->m_mode;
			damage_mod *= weapon.proto().modeDamageMult(melee_mode);
			can_aim = weapon.proto().canCallShot(melee_mode);
		}
		if(sp) {
			damage_mod *= sp->rpgDamageMultiplier(ref(), weapon, random(), crit);
			if(can_aim && sp->soldierRPGForEntity(ref()) != nullptr)
				aim_zone = queryAimZone(sp, this);
			// perk.txt Silent Death: "While Sneaking, if you hit a critter in the back, you will
			// cause double damage using a hand-to-hand attack."
			if(const SoldierRPG *rpg = sp->soldierRPGForEntity(ref());
			   rpg && rpg->sneaking && hit_actor && retailPerkRank(*rpg, "Silent Death") > 0) {
				float3 to_target = hit_actor->pos() - pos();
				float2 dir2(to_target.x, to_target.z);
				if(length(dir2) > 0.01f && dot(hit_actor->actualDir(), dir2 / length(dir2)) > 0.0f)
					damage_mod *= 2.0f;
			}
		} else if(const SoldierRPG *sheet = combatSheet()) {
			damage_mod *= sheetDamageMultiplier(*sheet, weapon);
		}
		bool ff_blocked = false;
		if(hit_actor && hit_actor != this && clientId() >= 0 && hit_actor->clientId() >= 0) {
			if(const auto *dm = world() ? dynamic_cast<const DeathMatchServer *>(world()->gameMode()) :
										  nullptr;
			   dm && dm->isTeamMode() && !dm->friendlyFire() &&
			   dm->clientTeam(clientId()) == dm->clientTeam(hit_actor->clientId())) {
				ff_blocked = true;
			}
		}

		if(hit_actor && !hit_actor->isDead() && !ff_blocked) {
			// Retail critical hits: general + HtH tables (crit_table.h)
			CritResult cr = rollRetailCritical(*hit_actor, weapon, aim_zone, true);
			if(cr.any()) {
				damage_mod *= cr.dmg_mult;
				armor_bypass = max(armor_bypass, cr.armor_bypass);
				applyRetailCritical(*hit_actor, cr, hit_actor->pos() - pos());
				combat_text::noteCritical(ref(), target, cr, aim_zone);
			}
		}
		combat_text::noteHitLocation(ref(), target, aim_zone);
		addNewEntity<Impact>(pos(), *weapon.proto().impact, ref(), target, damage_mod, 0.0f,
							 armor_bypass);
	}
}

void Actor::addToRender(SceneRenderer &out, Color color) const {
	Entity::addToRender(out, color);

#ifdef DEBUG_SHOOTING
	//	for(int n = 0; n < (int)m_aiming_points.size(); n++)
	//		out.addBox(FBox(m_aiming_points[n] - float3(1,1,1) * 0.1f, m_aiming_points[n] + float3(1,1,1) * 0.1f), ColorId::red, true);
	//	for(int n = 0; n < (int)m_aiming_lines.size(); n+=2)
	//		out.addLine((int3)m_aiming_lines[n], (int3)m_aiming_lines[n + 1], ColorId::red);

	const AttackOrder *attack = m_order && m_order->typeId() == OrderTypeId::attack ?
									static_cast<AttackOrder *>(m_order.get()) :
									nullptr;
	if(attack) {
		const Actor *target = const_cast<Actor *>(this)->refEntity<Actor>(attack->m_target);
		if(target) {
			FBox bounding_box =
				target->boundingBox() + attack->m_target_pos - target->boundingBox().center();
			out.addBox(bounding_box, Color(255, 0, 0, 100), false);
		}
	}
#endif
}

const FBox Actor::shootingBox(const Weapon &weapon) const {
	FBox bbox = boundingBox();
	float3 center = bbox.center();
	float3 size = bbox.size();

	if(weapon.classId() == WeaponClass::minigun) {
		size.y *= 0.4f;
	} else {
		center.y += size.y * 0.3f;
		size.y *= 0.4f;
	}

	return FBox(center - size * 0.5f, center + size * 0.5f);
}

float Actor::accuracy(const Weapon &weapon) const {
	float accuracy = weapon.proto().accuracy;
	if(m_stance == Stance::crouch)
		accuracy *= 1.25f;
	else if(m_stance == Stance::prone)
		accuracy *= 1.5f;

	const auto *sp = SinglePlayerMode::activeInstance();
	const SoldierRPG *rpg = sp ? sp->soldierRPGForEntity(ref()) : nullptr;

	//TODO: increased accuracy, when player is not rotating for some time
	if(sp) {
		if(rpg != nullptr) {
			bool is_burst = m_order && m_order->typeId() == OrderTypeId::attack &&
							static_cast<const AttackOrder *>(m_order.get())->m_mode ==
								AttackMode::burst;
			int zone = is_burst ? 0 : queryAimZone(sp, this);
			if(zone == 1)
				accuracy *= 0.80f; // head
			else if(zone == 2)
				accuracy *= 0.65f; // eyes
			else if(zone == 3 || zone == 4)
				accuracy *= 0.85f; // arms / legs
			else if(zone == 5)
				accuracy *= 0.80f; // groin
		}
	}

	if(m_order && m_order->typeId() == OrderTypeId::attack) {
		const auto *attack = static_cast<const AttackOrder *>(m_order.get());
		if(const Entity *target = refEntity(attack->m_target);
		   target && target->typeId() == EntityId::actor) {
			const auto *target_actor = static_cast<const Actor *>(target);
			int effective_ac = target_actor->armorClass();
			if(weapon.needAmmo() && !m_inventory.ammo().item.isDummy())
				effective_ac = max(0, effective_ac + Ammo(m_inventory.ammo().item).acMod());
			float ac_penalty = clamp(effective_ac * 0.005f, 0.0f, 0.25f);
			accuracy *= (1.0f - ac_penalty);
		}
	}

	return accuracy;
}

int Actor::armorClass() const {
	int base_agi_ac = 5;
	const SoldierRPG *sheet = nullptr;
	if(const auto *sp = SinglePlayerMode::activeInstance())
		sheet = sp->soldierRPGForEntity(ref());
	else
		sheet = combatSheet();
	int xp, unarmed, str, agi;
	if(sheet) // Retail derived AC: AG (0 for Kamikaze) + Dodger 5/rank + Vat Skin + Tough Hide.
		base_agi_ac = retailDerivedStats(*sheet).armor_class;
	else if(!m_retail_unarmed.empty() &&
			sscanf(m_retail_unarmed.c_str(), "%d %d %d %d", &xp, &unarmed, &str, &agi) == 4)
		base_agi_ac = max(0, agi + retailRadiationPenalty(retailRadiationLevel(m_radiation)).special[5]);
	// converted NPC: AG from its retail Attributes (0x6088d0), radiation AG penalty (0x57bb50)
	return max(0, m_inventory.armour().proto().armor_class + m_bonus_ac + base_agi_ac);
}

float Actor::estimateHitChance(const Weapon &weapon, const Entity *target) {
	if(!target)
		return 0.0f;
	if((!SinglePlayerMode::activeInstance() && !combatSheet()) ||
	   target->typeId() != EntityId::actor) {
		// Multiplayer keeps FreeFT's physical model.
		float chance = ThinkingEntity::estimateHitChance(weapon, target->boundingBox());
		if(target->typeId() == EntityId::actor) {
			const auto *target_actor = static_cast<const Actor *>(target);
			int effective_ac = target_actor->armorClass();
			if(weapon.needAmmo() && !m_inventory.ammo().item.isDummy())
				effective_ac = max(0, effective_ac + Ammo(m_inventory.ammo().item).acMod());
			float ac_penalty = clamp(effective_ac * 0.005f, 0.0f, 0.25f);
			chance = clamp(chance - ac_penalty, 0.0f, 1.0f);
		}
		return chance;
	}

	bool is_burst = m_order && m_order->typeId() == OrderTypeId::attack &&
					static_cast<const AttackOrder *>(m_order.get())->m_mode == AttackMode::burst;
	float chance = retailHitChance(weapon, target, is_burst);
	// Cover: a fully blocked line of fire cannot hit (projectiles are still traced).
	if(weapon.hasRangedAttack() && chance > 0.0f) {
		auto seg = computeBestShootingRay(target->boundingBox(), weapon);
		if(!seg.empty()) {
			Intersection isect = trace(seg, {Flags::all | Flags::colliding, ref()});
			if(!isect.empty() &&
			   isect.distance() + big_epsilon < isectDist(seg, target->boundingBox()))
				return 0.0f;
		}
	}
	return chance;
}

int Actor::movePace() const {
	if(!m_order || m_order->typeId() != OrderTypeId::move)
		return 0;
	return static_cast<const MoveOrder *>(m_order.get())->m_please_run ? 2 : 1;
}

const AttackMode *Actor::currentAttackMode() const {
	if(m_order && m_order->typeId() == OrderTypeId::attack) {
		const auto &mode = static_cast<const AttackOrder *>(m_order.get())->m_mode;
		if(mode)
			return &*mode;
	}
	return nullptr;
}

bool Actor::isAttacking(EntityRef target) const {
	if(!target)
		return false;
	if(m_order && m_order->typeId() == OrderTypeId::attack &&
	   static_cast<const AttackOrder *>(m_order.get())->m_target == target)
		return true;
	return m_last_attack_target == target;
}

// Geometry inputs of the retail hit terms (combat_rules.h retailHitGeometryModifier), measured
// with FreeFT's world: the attacker's eye is its feet + 0.9 x bbox height (0x6167af), the aim
// point is the target's centre.
void Actor::fillRetailHitGeometry(HitChanceParams &p, const Entity *target,
								  float max_range_tiles) const {
	const Actor &self = *this;
	const FBox tbox = target->boundingBox(), sbox = self.boundingBox();
	const Actor *tactor =
		target->typeId() == EntityId::actor ? static_cast<const Actor *>(target) : nullptr;
	bool target_unit = tactor && !tactor->isDead() && !tactor->isDying();
	float3 eye(sbox.center().x, sbox.min().y + 0.9f * sbox.height(), sbox.center().z);
	float3 aim = tbox.center();
	p.max_range_tiles = max_range_tiles;
	p.height_above = self.pos().y - aim.y;

	auto blocked = [&](const float3 &to) {
		if(distance(eye, to) < 1.0f)
			return false;
		Segment3F seg(eye, to);
		Intersection isect =
			trace(seg, {(Flags::all & ~Flags::walkable_tile) | Flags::colliding, self.ref()});
		if(isect.empty())
			return false;
		if(isect.isEntity() && refEntity(ObjectRef(isect)) == target)
			return false;
		return isect.distance() + 1.0f < seg.length();
	};

	// Objects on the line of fire to the target's eye (a living unit) or the aim point
	{
		float3 to = target_unit ? float3(tbox.center().x, tbox.min().y + 0.9f * tbox.height(),
										 tbox.center().z) :
								  aim + float3(0.0f, 1.0f, 0.0f);
		Segment3F seg(eye, to);
		FBox seg_box(vmin(eye, to), vmax(eye, to));
		vector<ObjectRef> objs;
		findAll(objs, seg_box, {Flags::all | Flags::colliding, self.ref()});
		int count = 0;
		for(auto oref : objs) {
			if(oref.isEntity() && refEntity(oref) == target)
				continue;
			if(const Tile *tile = refTile(oref);
			   tile && isOneOf(tile->type(), TileId::floor, TileId::roof, TileId::stairs))
				continue;
			if(seg.isectParam(refBBox(oref)))
				count++;
		}
		p.line_objects = count;
	}

	// Cover gate (0x616dfe): attacker -> target distance >= 3 tiles. Retail bug C10: the y / z
	// deltas were read from slots holding ints, as float bit patterns (about 0), so only the x
	// separation counted; fixed: the full distance, as the code evidently computes.
	float3 cover_delta = target->pos() - self.pos();
	if(target_unit && retailCoverGate(cover_delta.x, cover_delta.y, cover_delta.z)) {
		// 4 rays to the target's sides at 1/3 and 2/3 of its height
		float3 dir = target->pos() - self.pos();
		float3 side = normalize(float3(-dir.z, 0.0f, dir.x));
		float half = 0.5f * max(tbox.width(), tbox.depth()) + 1.0f;
		int count = 0;
		for(float h : {1.0f / 3.0f, 2.0f / 3.0f})
			for(float s : {-1.0f, 1.0f}) {
				float3 pt(tbox.center().x, tbox.min().y + h * tbox.height(), tbox.center().z);
				count += blocked(pt + side * (s * half)) ? 1 : 0;
			}
		p.cover_rays_blocked = count;
	}

	if(tactor) {
		p.target_prone = tactor->stance() == Stance::prone;
		float3 size = tbox.size();
		p.target_large = int(size.x) * int(size.y) * int(size.z) > 81;
		// Melee defence: the target's Unarmed / Melee Weapons skill for its hand weapon
		const Weapon &tw = tactor->inventory().weapon();
		bool unarmed = tw.isDummy() || tw.classId() == WeaponClass::unarmed;
		bool melee = !unarmed && tw.hasMeleeAttack() && !tw.hasRangedAttack();
		if(unarmed || melee) {
			int skill_id = unarmed ? int(SkillId::unarmed) : int(SkillId::melee);
			int skill = -1;
			if(const auto *sp = SinglePlayerMode::activeInstance())
				if(const SoldierRPG *rpg = sp->soldierRPGForEntity(tactor->ref()))
					skill = rpg->skills[skill_id];
			if(skill < 0) {
				int npc = 0, npc_str = 0;
				if(unarmed && tactor->retailNpcUnarmed(npc, npc_str))
					skill = npc;
				else if(tactor->retailNpcSkill(skill_id, npc))
					skill = npc;
			}
			p.target_defence_skill = max(0, skill);
		}
	}
}

float Actor::retailRadiiTiles(const Entity *target) const {
	// 0x61bbc0: both bounding radii against a living unit, only the attacker's otherwise
	FBox box = boundingBox();
	float radii = retailBBoxRadiusTiles(box.width(), box.depth());
	const Actor *tactor = target && target->typeId() == EntityId::actor ?
							  static_cast<const Actor *>(target) :
							  nullptr;
	if(tactor && !tactor->isDead() && !tactor->isDying()) {
		FBox tbox = tactor->boundingBox();
		radii += retailBBoxRadiusTiles(tbox.width(), tbox.depth());
	}
	return radii;
}

float Actor::retailHitChance(const Weapon &weapon, const Entity *target, bool is_burst,
							 int aim_zone) const {
	if(!target)
		return 0.0f;
	const SinglePlayerMode *sp = SinglePlayerMode::activeInstance();
	// Attack mode: burst if requested, else the current attack order's, else the weapon's
	// first ranged (or melee) mode.
	Maybe<AttackMode> mode;
	if(is_burst)
		mode = AttackMode::burst;
	else if(m_order && m_order->typeId() == OrderTypeId::attack &&
			static_cast<const AttackOrder *>(m_order.get())->m_mode)
		mode = *static_cast<const AttackOrder *>(m_order.get())->m_mode;
	else if(!weapon.isDummy() && weapon.hasRangedAttack())
		mode = (weapon.attackModes() & AttackMode::single) ? AttackMode::single :
			   (weapon.attackModes() & AttackMode::throwing) ? AttackMode::throwing :
																AttackMode::burst;
	bool is_ranged = mode && isRanged(*mode) && !weapon.isDummy();
	const WeaponMode *wmode = (mode && !weapon.isDummy()) ? weapon.proto().findMode(*mode) : nullptr;

	HitChanceParams p;
	// Multiplayer: the soldier sheet the server stores (catalogue §6.5)
	const SoldierRPG *mp_sheet = sp ? nullptr : combatSheet();
	p.skill = retailAttackSkill(weapon, wmode);
	int per = sp ? sp->hitChancePerception(ref()) : -1;
	if(per < 0 && mp_sheet)
		per = mp_sheet->per + (retailPerkRank(*mp_sheet, "Sharpshooter") > 0 ? 2 : 0);
	p.perception = per >= 0 ? per : 5;
	p.is_ranged = is_ranged;
	// Retail per-mode Range Class (items: WeaponMode::range_class)
	p.range_class = RetailRangeClass::short_range;
	if(wmode) {
		if(wmode->range_class == RangeClass::long_range)
			p.range_class = RetailRangeClass::long_range;
		else if(wmode->range_class == RangeClass::scoped)
			p.range_class = RetailRangeClass::scoped;
		else if(wmode->range_class == RangeClass::only_long)
			p.range_class = RetailRangeClass::only_long;
	}
	p.distance = distance(boundingBox().center().xz(), target->boundingBox().center().xz());
	p.radii_tiles = retailRadiiTiles(target);
	if(target->typeId() == EntityId::actor) {
		const auto *target_actor = static_cast<const Actor *>(target);
		int ac = target_actor->armorClass();
		if(weapon.needAmmo() && !m_inventory.ammo().item.isDummy())
			ac = max(0, ac + Ammo(m_inventory.ammo().item).acMod());
		p.target_ac = ac;
	}
	if(aim_zone < 0)
		aim_zone = (is_burst || !sp || !sp->soldierRPGForEntity(ref())) ? 0 : queryAimZone(sp, this);
	if(mode && !weapon.isDummy() && !weapon.proto().canCallShot(*mode))
		aim_zone = 0; // retail per-mode `Can Call Shot`
	p.aim_zone = aim_zone;
	if(sp) {
		p.light = sp->hitLightFactor(ref(), target, weapon);
		p.other_modifier += sp->hitChanceBonus(ref(), target, weapon);
		// Retail difficulty hit term (BOS.exe 0x6179e8), player squad <-> AI teams only
		if(target->typeId() == EntityId::actor)
			p.difficulty_modifier = retailDifficultyHitModifier(
				sp->difficultyFactor(*this, *static_cast<const Actor *>(target)));
		// Converted NPCs have no sheet: their retail trait bools drive Targeting Computer
		// (+15 vs a hostile unit, -15 otherwise; BOS.exe 0x616bf5..0x616c49)
		if(!sp->soldierRPGForEntity(ref()) && retailNpcTrait(retail_trait_targeting_computer)) {
			bool hostile = target->typeId() == EntityId::actor &&
						   world()->factionsHostile(factionId(),
													static_cast<const Actor *>(target)->factionId());
			p.other_modifier += hostile ? 15 : -15;
		}
	} else if(world()) {
		// MP: the light at the target by the game's clock (retail_light.h)
		p.light = SinglePlayerMode::mpHitLightFactor(*world(), mp_sheet, target, weapon);
	}
	if(!sp && mp_sheet && (retailPerkRank(*mp_sheet, "Targeting Computer") > 0 ||
						 std::count(mp_sheet->traits.begin(), mp_sheet->traits.end(),
									"Targeting Computer")))
		p.other_modifier += 15;
	// Retail status terms (Immobile / Concussed / Winded / Injured, both sides)
	p.other_modifier += statusHitModifier(false);
	if(target->typeId() == EntityId::actor)
		p.other_modifier += static_cast<const Actor *>(target)->statusHitModifier(true);
	p.stance_bonus = retailShooterStanceBonus(m_stance == Stance::crouch ? 1 :
											  m_stance == Stance::prone ? 2 : 0);
	if(target->typeId() == EntityId::actor) {
		Stance ts = static_cast<const Actor *>(target)->stance();
		p.target_stance_penalty =
			retailTargetStancePenalty(ts == Stance::crouch ? 1 : ts == Stance::prone ? 2 : 0);
	}
	fillRetailHitGeometry(p, target, wmode ? wmode->max_range : 0.0f);
	// Retail sums additive terms only (BOS.exe 0x615e80): the FreeFT perk / chem / radiation /
	// smoke / cripple multipliers are gone; perks and chems act through skills and stats.
	float chance = float(game::retailHitChance(p));
	return clamp(chance, 0.0f, float(max_hit_chance)) / 100.0f;
}

void Actor::onAttackMiss(bool is_pellet) {
	if(isClient() || isDead() || isDying())
		return;

	if(!m_order || m_order->typeId() != OrderTypeId::attack)
		return;
	const auto *attack = static_cast<const AttackOrder *>(m_order.get());
	const Actor *target_actor = refEntity<Actor>(attack->m_target);
	if(!target_actor || target_actor->isDead() || target_actor->isDying())
		return;
	// A missed unit hears the fight (0x613b6b: target vfunc 0x4ac raises hearCombat)
	if(auto *ai = dynamic_cast<ActorBrain *>(const_cast<Actor *>(target_actor)->AI()))
		ai->onShotAt(ref());

	// Retail has no fumble outcome on a miss: the critical failure is rolled per attack before
	// the hit roll (rollRetailCriticalFailure) and only turns the attack into a miss. Its outcome
	// setter 0x61c850 is empty, so no CriticalMiss bit (impact +0x32) is ever set (FINDINGS
	// R5.2: 0 critical misses in 412 shots at LK 1). FreeFT's 3 % fumble table roll is removed.
	if(!is_pellet)
		combat_text::reportMiss(this, target_actor);
}

Maybe<AttackMode> Actor::validateAttackMode(Maybe<AttackMode> in_mode) const {
	Maybe<AttackMode> mode = in_mode;
	Weapon weapon = m_inventory.weapon();

	auto modes = weapon.attackModes();
	if(mode)
		modes &= *mode;
	mode = getFirst(modes);
	// Default: the first retail mode (Mode[0]) rather than the lowest AttackMode
	if(!in_mode)
		for(auto &wmode : weapon.proto().modes)
			if(modes & wmode.mode) {
				mode = wmode.mode;
				break;
			}

	// No kick with a weapon or an empty Hand1: retail's attack item is the hand item (0x5581a0),
	// the kick is only the item of an empty Hand2 (whose modes are the kick proto's)
	return mode;
}

void Actor::setNaturalWeapons(const WeaponProto *punch, const WeaponProto *kick) {
	m_kick_override = kick;
	m_punch_override = punch;
	initNaturalWeapons();
}

void Actor::initNaturalWeapons() {
	m_inventory.setDummyWeapon(Weapon(*punchWeapon()));
	const WeaponProto *kick = kickWeapon();
	m_inventory.setKickWeapon(kick ? Maybe<Weapon>(Weapon(*kick)) : Maybe<Weapon>());
}

const WeaponProto *Actor::punchWeapon() const {
	return m_punch_override ? m_punch_override : &*m_actor.punch_weapon;
}

const WeaponProto *Actor::kickWeapon() const {
	if(m_kick_override)
		return m_kick_override;
	return m_actor.kick_weapon.isValid() ? &*m_actor.kick_weapon : nullptr;
}

int Actor::orderAimZone() const {
	if(m_order && m_order->typeId() == OrderTypeId::attack)
		return static_cast<const AttackOrder *>(m_order.get())->m_aim_zone;
	return -1;
}

Weapon Actor::attackWeapon() const {
	if(m_order && m_order->typeId() == OrderTypeId::attack &&
	   static_cast<const AttackOrder *>(m_order.get())->m_is_kick_weapon && kickWeapon())
		return Weapon(*kickWeapon());
	return m_inventory.weapon();
}

}
