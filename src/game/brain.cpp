// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/brain.h"
#include "game/combat_text.h"
#include "game/actor.h"
#include "game/ai_tactics.h"
#include "game/all_orders.h"
#include "game/death_match.h"
#include "game/single_player_mode.h"
#include "game/turret.h"
#include "game/weapon.h"
#include "navi_map.h"

namespace game {

Brain::Brain(World *world, EntityRef entity_ref) : m_world(world), m_entity_ref(entity_ref) {
	DASSERT(world);
}

int Brain::factionId() const {
	const ThinkingEntity *ent = m_world->refEntity<ThinkingEntity>(m_entity_ref);
	return ent ? ent->factionId() : -1;
}

ThinkingEntity *Brain::entity() const { return m_world->refEntity<ThinkingEntity>(m_entity_ref); }

Actor *Brain::actor() const { return m_world->refEntity<Actor>(m_entity_ref); }

ActorBrain::ActorBrain(World *world, EntityRef ref)
	: Brain(world, ref), m_delay(0.0f), m_move_delay(frand() * 3.0f), m_failed_orders(0) {
	if(const Actor *a = actor())
		m_nature = aiNatureFromName(!a->retailAINature().empty() ? a->retailAINature().c_str() :
									a->proto().actor->ai_nature.c_str());
	else
		m_nature = AINature::turret; // turrets: aitable "Turret" nature (attack 10)
	if(const Actor *a = actor())
		a->retailAIController(m_aggression, m_move_priority, m_communicate);
	m_weights.init(m_nature);
}

bool ActorBrain::attackFloor() const {
	return m_world->currentTime() - m_last_threat_time <=
		   aiAttackFloorSeconds(m_aggression, m_move_priority);
}

void ActorBrain::decayWeights() {
	double now = m_world->currentTime();
	if(m_weights_time >= 0.0 && now > m_weights_time)
		m_weights.decay(float(now - m_weights_time), m_move_priority, attackFloor());
	m_weights_time = now;
}

void ActorBrain::receiveEvent(AIEvent event, EntityRef source, bool own) {
	decayWeights();
	m_weights.onEvent(event);
	const Actor *src = m_world->refEntity<Actor>(source);
	if(!src || src->isDying() || !isEnemy(src->factionId()))
		return;
	// 0x52a9e0 -> 0x531c30: the controller records the threat (Attack floor timer)
	m_last_threat_time = m_world->currentTime();
	// 0x51e31a: the source joins the unit's enemies with rand() < 0.8
	if(!m_target && (own || frand() < 0.8f)) {
		m_target = source;
		m_failed_orders = 0;
		m_last_time_visible = m_world->currentTime();
		m_last_target_pos = src->boundingBox().center();
		m_has_last_target_pos = true;
	}
}

void ActorBrain::raiseEvent(AIEvent event, EntityRef source) {
	receiveEvent(event, source, true);
	Actor *actor = this->actor();
	if(!actor)
		return;
	if(actor->retailPlayer() < 0) {
		// Maps without retail players (FreeFT maps, random encounters): fellow faction members
		// that hear the fight join in (FreeFT, no retail source)
		if(event == AIEvent::took_damage)
			informBuddies(source);
		return;
	}
	// Retail Controller "Communicate" C (0x531e20): 0 keeps the event with this unit, 10 passes
	// it to every unit of the player, else to those within C * C + 2 tiles of this unit or of
	// the event's source
	if(m_communicate <= 0)
		return;
	float radius = aiCommunicateRadiusTiles(m_communicate) * world_units_per_retail_tile;
	const Entity *src = m_world->refEntity<Entity>(source);
	for(int n = 0; n < m_world->entityCount(); n++) {
		Actor *buddy = m_world->refEntity<Actor>(n);
		if(!buddy || buddy == actor || buddy->isDying() ||
		   buddy->retailPlayer() != actor->retailPlayer())
			continue;
		auto *ai = dynamic_cast<ActorBrain *>(buddy->AI());
		if(!ai)
			continue;
		if(m_communicate < 10 && distance(buddy->pos(), actor->pos()) >= radius &&
		   (!src || distance(buddy->pos(), src->pos()) >= radius))
			continue;
		ai->receiveEvent(event, source);
	}
}

bool ActorBrain::canStartDemeanour(AIDemeanour d, Actor &actor, Actor *target, bool can_see) {
	bool has_target = target && !target->isDying();
	switch(d) {
	case AIDemeanour::attack:
		return has_target;
	case AIDemeanour::move_flee:
		// 0x51b1e0: no fleeing while the damage fraction (1 - HP/maxHP, vfunc 0x300) is below
		// Aggression/10 (unless the move state is "Flee")
		return has_target &&
			   aiFleeAllowedByAggression(m_aggression, float(actor.hitPoints()),
										 max(1.0f, float(actor.proto().actor->hit_points)));
	case AIDemeanour::move_wander:
		return true;
	case AIDemeanour::misc_trigger_alarm:
		return has_target;
	case AIDemeanour::misc_investigate:
		return m_has_last_target_pos && !can_see;
	case AIDemeanour::misc_eat_corpse:
		return bool(m_corpse);
	case AIDemeanour::misc_assist_heal:
		// 0x51c820: RepairBot only ("AI: Non reapir bot attempting to call assist heal"); it
		// repairs its player's first unit. No retail map has a RepairBot unit; not modelled.
	case AIDemeanour::move_cover:
		// MoveCover (0x51bc60) is never on top: base 0.3, no nature or event weight
	case AIDemeanour::misc_lay_trap:
	case AIDemeanour::misc_disarm_trap:
		// retail stubs (0x51d390 / 0x51d410) return 0
	default:
		return false;
	}
}

void ActorBrain::selectDemeanour(Actor &actor, Actor *target, bool can_see) {
	decayWeights();
	AIDemeanour top = m_weights.top();
	if(top == m_demeanour)
		return;
	AIDemeanour prev = m_demeanour;
	if(!canStartDemeanour(top, actor, target, can_see)) {
		m_weights.reset(top, attackFloor());
		m_demeanour = AIDemeanour::count;
		return;
	}
	m_weights.bump(top, 0.3f);
	m_weights.sort();
	m_demeanour = top;
	m_demeanour_time = float(m_world->currentTime());
	// taunts.txt Advance / Flee categories (catalogue §4g)
	if(m_demeanour == AIDemeanour::move_flee)
		combat_text::reportFlee(&actor);
	else if(m_demeanour == AIDemeanour::misc_investigate ||
			(m_demeanour == AIDemeanour::attack && prev != AIDemeanour::attack))
		combat_text::reportAdvance(&actor);
}

void ActorBrain::finishDemeanour() {
	if(m_demeanour != AIDemeanour::count)
		m_weights.reset(m_demeanour, attackFloor());
	m_demeanour = AIDemeanour::count;
}

bool ActorBrain::executeDemeanour(Actor &actor, Actor *target, bool can_see, bool budgeted) {
	auto *sp = SinglePlayerMode::activeInstance();
	auto spend = [&](float cost) { return !budgeted || sp->consumeEnemyTurnAP(m_entity_ref, cost); };
	float age = float(m_world->currentTime()) - m_demeanour_time;
	switch(m_demeanour) {
	case AIDemeanour::move_flee: {
		if(age > 6.0f || !target) {
			finishDemeanour();
			return false;
		}
		// MoveFlee: run directly away from the threat.
		float3 away = actor.pos() - target->pos();
		away.y = 0.0f;
		float len = length(away);
		away = len > 0.01f ? away / len : float3(1, 0, 0);
		if(actor.currentOrder() == OrderTypeId::idle && spend(2.0f))
			m_world->sendOrder(new MoveOrder((int3)(actor.pos() + away * 30.0f), true),
							   m_entity_ref);
		return true;
	}
	case AIDemeanour::misc_trigger_alarm: {
		// MiscTriggerAlarm: FreeFT has no AI-usable alarm entities; interpretation: raise the
		// alarm by alerting every squad-mate in a wide radius.
		if(target) {
			constexpr float alarm_radius = 150.0f;
			FBox box = actor.boundingBox().enlarge(float3(alarm_radius, 30.0f, alarm_radius));
			vector<ObjectRef> ents;
			m_world->findAll(ents, box, {Flags::actor, m_entity_ref});
			for(auto &ref : ents) {
				Actor *buddy = m_world->refEntity<Actor>(ref);
				if(!buddy || buddy->isDying() || buddy->factionId() != factionId())
					continue;
				if(auto *ai = dynamic_cast<ActorBrain *>(buddy->AI()); ai && !ai->m_target)
					ai->receiveEvent(AIEvent::hear_combat, m_target, true);
			}
		}
		finishDemeanour();
		return false;
	}
	case AIDemeanour::misc_investigate: {
		if(age > 8.0f || can_see || !m_has_last_target_pos) {
			finishDemeanour();
			return false;
		}
		// MiscInvestigate: walk to where the fight was heard / the target was last seen.
		if(actor.currentOrder() == OrderTypeId::idle && spend(2.0f))
			m_world->sendOrder(new MoveOrder((int3)m_last_target_pos, false), m_entity_ref);
		return true;
	}
	default:
		return false;
	}
}

// Retail Looter gate (0x5201a3: actor vfunc 0x564 = 0x50f050 -> 0x557710 / 0x5578a0): the corpse
// must hold, in a hand / armour slot or its inventory, an item whose Tag equals the controller's
// "Item Tag"; an empty Item Tag matches nothing. FreeFT items have no per-instance tags, so the
// tagged item's proto stands in for it.
static bool corpseHasLootItem(const Actor &corpse, const string &loot_proto) {
	auto colon = loot_proto.find(':');
	if(colon == string::npos)
		return false;
	auto type = maybeFromString<ProtoId>(loot_proto.substr(0, colon));
	if(!type)
		return false;
	ProtoIndex pid = findProto(loot_proto.substr(colon + 1), *type);
	if(!pid.isValid())
		return false;
	const auto &inv = corpse.inventory();
	for(int i = 0; i < inv.size(); i++)
		if(inv[i].count > 0 && inv[i].item.proto().index() == pid)
			return true;
	auto same = [&](const Item &item) { return !item.isDummy() && item.proto().index() == pid; };
	return same(inv.weapon()) || same(inv.secondaryWeapon()) || same(inv.armour());
}

EntityRef ActorBrain::findSeenCorpse(const Actor &actor) const {
	int per = 5;
	if(const auto *sp = SinglePlayerMode::activeInstance(); sp && sp->soldierRPGForEntity(actor.ref()))
		per = sp->soldierRPGForEntity(actor.ref())->per;
	else
		actor.retailNpcPerception(per);
	float radius = (float(per) * 2.5f + 2.0f) * world_units_per_retail_tile;
	float2 dir = actor.dir();
	float3 center = actor.pos() + float3(dir.x, 0.0f, dir.y) * (0.4f * radius);
	vector<ObjectRef> ents;
	m_world->findAll(ents, FBox(center - float3(radius, 30.0f, radius), center + float3(radius, 30.0f, radius)),
					 {Flags::actor, m_entity_ref});
	EntityRef best;
	float best_dist = inf;
	for(auto &ref : ents) {
		const Actor *corpse = m_world->refEntity<Actor>(ref);
		if(!corpse || !corpse->isDead() || corpse->inventory().empty())
			continue;
		if(!corpseHasLootItem(*corpse, actor.retailLootProto()))
			continue;
		if(distance(corpse->pos(), center) > radius)
			continue;
		float d = distance(corpse->pos(), actor.pos());
		if(d < best_dist) {
			best_dist = d;
			best = corpse->ref();
		}
	}
	return best;
}

bool ActorBrain::executeEatCorpse(Actor &actor) {
	Actor *corpse = m_world->refEntity<Actor>(m_corpse);
	auto done = [&] {
		m_corpse = EntityRef();
		m_corpse_started = false;
		finishDemeanour();
	};
	if(!corpse || !corpse->isDead() || corpse->inventory().empty()) {
		done();
		return false;
	}
	if(!m_corpse_started) {
		if(actor.currentOrder() != OrderTypeId::idle)
			return true;
		// InteractOrder walks up and plays Magiclow (magic_low on a corpse)
		m_world->sendOrder(new InteractOrder(m_corpse), m_entity_ref);
		m_corpse_started = true;
		return true;
	}
	if(actor.currentOrder() != OrderTypeId::idle)
		return true;
	if(areAdjacent(actor, *corpse)) {
		// 0x574290: every item of the corpse with a count > 0 goes into the looter's inventory
		auto &inv = const_cast<ActorInventory &>(actor.inventory());
		auto &cinv = const_cast<ActorInventory &>(corpse->inventory());
		for(int pass = 0; pass < 2; pass++) {
			cinv.unequip(ItemType::weapon);
			cinv.unequip(ItemType::ammo);
			if(pass == 0 && !cinv.secondaryWeapon().isDummy())
				cinv.swapWeapons();
		}
		cinv.unequip(ItemType::armour);
		for(int i = cinv.size() - 1; i >= 0; i--) {
			auto entry = cinv[i];
			if(entry.item.isDummy() || entry.count <= 0)
				continue;
			if(inv.add(entry.item, entry.count) == -1)
				break;
			cinv.remove(i, entry.count);
		}
	}
	done();
	return true;
}

const Weapon ActorBrain::findBestWeapon() const {
	Actor *actor = this->actor();
	if(!actor)
		return Item::dummyWeapon();
	;

	ActorInventory inventory = actor->inventory();

	float target_dist = distance(actor->boundingBox(), m_world->refBBox(m_target));

	inventory.unequip(ItemType::weapon);
	inventory.unequip(ItemType::ammo);

	Weapon best_weapon = inventory.dummyWeapon();
	float best_damage = best_weapon.estimateDamage();

	for(int n = 0; n < inventory.size(); n++) {
		if(inventory[n].item.type() != ItemType::weapon)
			continue;

		Weapon weapon = inventory[n].item;
		if(weapon.needAmmo() && inventory.findAmmo(weapon) == -1)
			continue;

		float damage = weapon.estimateDamage();

		if(target_dist < 8.0f && !weapon.hasMeleeAttack())
			continue;

		if(actor->canEquipItem(inventory[n].item) && damage > best_damage) {
			best_weapon = weapon;
			best_damage = damage;
		}
	}

	return best_weapon;
}

void ActorBrain::onImpact(DamageType, float damage, const float3 &force, EntityRef source) {
	ThinkingEntity *entity = this->entity();
	if(!entity)
		return;

	if(source) {
		m_last_damage_time = float(m_world->currentTime());
		const Actor *src_actor = m_world->refEntity<Actor>(source);
		// Anyone attacked by another faction defends itself (also neutrals); friendly fire from
		// the own faction is ignored.
		bool own_faction = src_actor && src_actor->factionId() == factionId();
		if(!own_faction && ((src_actor && !src_actor->isDead()) || entity->canSee(source))) {
			m_target = source;
			m_last_time_visible = m_world->currentTime();
			raiseEvent(AIEvent::took_damage, source);
		}
	}
}

void ActorBrain::onFailed(OrderTypeId) { m_failed_orders++; }

void ActorBrain::findActors(int faction_id, const float3 &range, vector<EntityRef> &out) {
	ThinkingEntity *entity = this->entity();
	if(!entity)
		return;

	FBox close_prox = entity->boundingBox().enlarge(range);

	vector<ObjectRef> close_ents;
	m_world->findAll(close_ents, close_prox, {Flags::actor, m_entity_ref});
	for(int n = 0; n < (int)close_ents.size(); n++) {
		ThinkingEntity *nearby = m_world->refEntity<ThinkingEntity>(close_ents[n]);

		if(nearby && !nearby->isDying())
			if(faction_id == -1 ? isEnemy(nearby->factionId()) : faction_id == nearby->factionId())
				if(entity->canSee(nearby->ref()))
					out.push_back(nearby->ref());
	}
}

EntityRef ActorBrain::findPriorityTarget() {
	ThinkingEntity *entity = this->entity();
	if(!entity || m_priority_targets.empty())
		return {};
	EntityRef best;
	float best_dist = inf;
	vector<EntityRef> alive;
	for(auto ref : m_priority_targets) {
		auto *target = m_world->refEntity<ThinkingEntity>(ref);
		if(!target || target->isDead())
			continue;
		alive.push_back(ref);
		float dist = distance(entity->boundingBox(), target->boundingBox());
		if(dist < best_dist && entity->canSee(ref)) {
			best_dist = dist;
			best = ref;
		}
	}
	m_priority_targets = std::move(alive);
	return best;
}

void ActorBrain::informBuddies(EntityRef enemy) {
	Actor *actor = this->actor();
	if(!actor)
		return;

	constexpr float hearing_radius = 60.0f;
	FBox hear_box = actor->boundingBox().enlarge(float3(hearing_radius, 20.0f, hearing_radius));
	vector<ObjectRef> close_ents;
	m_world->findAll(close_ents, hear_box, {Flags::actor, m_entity_ref});

	int my_faction = factionId();
	for(int n = 0; n < (int)close_ents.size(); n++) {
		Actor *buddy = m_world->refEntity<Actor>(close_ents[n]);
		if(!buddy || buddy == actor || buddy->isDying() || buddy->factionId() != my_faction)
			continue;
		if(distance(actor->boundingBox(), buddy->boundingBox()) > hearing_radius &&
		   !actor->canSee(buddy->ref()))
			continue;
		ActorBrain *ai = dynamic_cast<ActorBrain *>(buddy->AI());
		if(ai && !ai->m_target)
			ai->receiveEvent(AIEvent::hear_combat, enemy, true);
	}
}

void ActorBrain::think() {
	ThinkingEntity *entity = this->entity();
	Actor *actor = this->actor();
	if(!entity)
		return;

	if(const auto *dm = dynamic_cast<const DeathMatch *>(m_world->gameMode())) {
		if(dm->isMatchOver())
			return;
	}

	// Dormant (retail deactivated / burrowed) actors do nothing until they see an enemy; damage
	// wakes them too (Actor::onImpact). Checked outside the turn order: dormant actors take no
	// turns (catalogue §5f.2).
	if(actor && actor->isDormant()) {
		m_delay -= m_world->timeDelta();
		if(m_delay > 0.0f)
			return;
		m_delay = 0.5f;
		vector<EntityRef> enemies;
		findActors(-1, float3(100, 30, 100), enemies);
		if(!enemies.empty() || m_target)
			actor->wakeUp();
		return;
	}

	SinglePlayerMode *sp = SinglePlayerMode::activeInstance();
	bool enemy_turn_budgeted = false;
	if(sp && factionId() != 0) {
		if(sp->isTurnBasedPlayerTurn())
			return;
		if(sp->isEnemyTurn()) {
			if(!sp->isActiveEnemyTurnEntity(m_entity_ref))
				return;
			enemy_turn_budgeted = true;
			if(sp->enemyTurnAP(m_entity_ref) < 1.0f)
				return;
		}
	}

	//TODO: basic visibility
	m_delay -= m_world->timeDelta();
	if(m_delay > 0.0f)
		return;

	m_delay = enemy_turn_budgeted ? 0.20f : 0.35f;

	if(m_failed_orders >= 2)
		m_target = EntityRef();

	if(isOneOf(entity->currentOrder(), OrderTypeId::idle, OrderTypeId::track, OrderTypeId::move)) {
		if(sp && m_target) {
			const Actor *target_actor = m_world->refEntity<Actor>(m_target);
			if(target_actor && target_actor->factionId() != factionId()) {
				float sneak_factor = sp->rpgSneakDetectionFactor(m_target);
				if(sneak_factor < 1.0f &&
				   distance(entity->boundingBox(), target_actor->boundingBox()) >
					   36.0f * sneak_factor) {
					m_target = EntityRef();
				}
			}
		}

		if(EntityRef priority = findPriorityTarget(); priority && priority != m_target) {
			m_target = priority;
			m_failed_orders = 0;
		}
		if(!m_target) {
			vector<EntityRef> enemies;
			findActors(-1, float3(100, 30, 100), enemies);

			EntityRef best;
			float best_dist = inf;

			for(int n = 0; n < (int)enemies.size(); n++) {
				if(sp && factionId() != 0) {
					// In SP, don't passively execute non-PC faction-0 hostages/VIPs off-screen
					// before the player squad is nearby.
					bool is_pc = sp->isValidIndex(sp->findPC(enemies[n]));
					if(!is_pc) {
						bool pc_nearby = false;
						FBox my_box = entity->boundingBox();
						for(int p = 0; p < sp->pcCount(); p++) {
							const PlayableCharacter *pc = sp->pcAt(p);
							if(!pc)
								continue;
							const Actor *pc_act = m_world->refEntity<Actor>(pc->entityRef());
							if(pc_act && !pc_act->isDead() &&
							   distance(my_box, pc_act->boundingBox()) < 90.0f) {
								pc_nearby = true;
								break;
							}
						}
						if(!pc_nearby)
							continue;
					}
				}
				float dist = distance(entity->boundingBox(), m_world->refBBox(enemies[n]));
				if(sp) {
					float sneak_factor = sp->rpgSneakDetectionFactor(enemies[n]);
					if(sneak_factor < 1.0f && dist > 36.0f * sneak_factor)
						continue;
				}
				if(dist < best_dist) {
					best_dist = dist;
					best = enemies[n];
				}
			}

			m_failed_orders = 0;
			m_target = best;
			if(m_target) {
				raiseEvent(AIEvent::see_target, m_target);
				// reason.txt log_sneakRevealed "<user> has been detected." (§3.12 row 223)
				if(sp)
					if(const SoldierRPG *trpg = sp->soldierRPGForEntity(m_target);
					   trpg && trpg->sneaking)
						if(const Actor *ta = m_world->refEntity<Actor>(m_target))
							sp->pushToast(combat_text::actorName(ta) + " has been detected.");
			}
		}

		bool can_see = entity->canSee(m_target);
		if(can_see && sp && m_target) {
			const Actor *target_actor = m_world->refEntity<Actor>(m_target);
			if(target_actor && target_actor->factionId() != factionId()) {
				float sneak_factor = sp->rpgSneakDetectionFactor(m_target);
				if(sneak_factor < 1.0f &&
				   distance(entity->boundingBox(), target_actor->boundingBox()) >
					   36.0f * sneak_factor) {
					can_see = false;
				}
			}
		}
		if(!can_see && m_target) {
			vector<EntityRef> alt_candidates;
			findActors(-1, float3(100, 30, 100), alt_candidates);
			if(sp) {
				vector<EntityRef> detectable;
				for(const EntityRef &cand : alt_candidates) {
					float dist = distance(entity->boundingBox(), m_world->refBBox(cand));
					float sneak_factor = sp->rpgSneakDetectionFactor(cand);
					if(sneak_factor < 1.0f && dist > 36.0f * sneak_factor)
						continue;
					detectable.push_back(cand);
				}
				alt_candidates = std::move(detectable);
			}
			EntityRef alt_target;
			if(selectBlockedAlternateTarget(*m_world, *entity, m_target, alt_candidates, alt_target)) {
				m_target = alt_target;
				m_failed_orders = 0;
				can_see = true;
			}
		}
		if(can_see) {
			m_last_time_visible = m_world->currentTime();
			m_last_target_pos = m_world->refBBox(m_target).center();
			m_has_last_target_pos = true;
		}
		else if(m_world->currentTime() - m_last_time_visible > 5.0f)
			m_target = EntityRef();

		if(actor) {
			const ActorInventory &inventory = actor->inventory();
			const Weapon &weapon = inventory.weapon();
			const Weapon &best_weapon = findBestWeapon();

			if(weapon != best_weapon) {
				if(!enemy_turn_budgeted || sp->consumeEnemyTurnAP(m_entity_ref, 2.0f)) {
					if(best_weapon.isDummy())
						m_world->sendOrder(new UnequipItemOrder(ItemType::weapon), m_entity_ref);
					else
						m_world->sendOrder(new EquipItemOrder(best_weapon), m_entity_ref);
				}
				return;
			}

			if(weapon.needAmmo() && inventory.ammo().count == 0) {
				for(int n = 0; n < inventory.size(); n++)
					if(inventory[n].item.type() == ItemType::ammo &&
					   weapon.canUseAmmo(inventory[n].item)) {
						if(!enemy_turn_budgeted || sp->consumeEnemyTurnAP(m_entity_ref, 2.0f))
							m_world->sendOrder(new EquipItemOrder(inventory[n].item), m_entity_ref);
						return;
					}
			}

			Actor *target = m_world->refEntity<Actor>(m_target);
			if(m_nature == AINature::dummy)
				return; // aitable "Dummy": no behaviour
			// Retail raises seeCorpse from the perception pass (0x520065); only the Looter
			// nature has weight for it (aitable: seeCorpse 8, MiscEatCorpse)
			if(m_nature == AINature::looter && m_demeanour != AIDemeanour::misc_eat_corpse)
				if(EntityRef corpse = findSeenCorpse(*actor)) {
					m_corpse = corpse;
					raiseEvent(AIEvent::see_corpse, corpse);
				}
			if(target && target->isDying())
				target = nullptr;
			// Retail BaseAI tick (0x51e520): the demeanour with the highest weight runs
			selectDemeanour(*actor, target, can_see);
			// Turn-based (0x513024 -> 0x513490): top weight <= 0.5 and Move State priority < 7:
			// the unit ends its turn without acting
			if(enemy_turn_budgeted && aiPassesTurn(m_weights.topWeight(), m_move_priority)) {
				sp->consumeEnemyTurnAP(m_entity_ref, sp->enemyTurnAP(m_entity_ref));
				return;
			}
			if(m_demeanour == AIDemeanour::misc_eat_corpse && executeEatCorpse(*actor))
				return;
			if(executeDemeanour(*actor, target, can_see, enemy_turn_budgeted))
				return;
			if(m_demeanour != AIDemeanour::attack) {
				// MoveWander (or nothing that could start): no attack
				if(actor->currentOrder() == OrderTypeId::idle && !enemy_turn_budgeted)
					tryRandomMove();
				return;
			}
			if(target) {
				m_move_delay = 5.0f;

				if(weapon.hasRangedAttack() && can_see) {
					auto mode = (weapon.attackModes() & AttackMode::burst) ? AttackMode::burst :
																			 Maybe<AttackMode>();

					if(actor->estimateHitChance(weapon, target) > 0.3) {
						// Retail per-mode AP costs (catalogue row 15)
						float atk_cost = float(sp ? sp->weaponAPCost(actor, mode ? *mode : AttackMode::single, 0) : 4);
						float single_cost = float(sp ? sp->weaponAPCost(actor, AttackMode::single, 0) : 4);
						if(enemy_turn_budgeted) {
							if(!sp->consumeEnemyTurnAP(m_entity_ref, atk_cost)) {
								if(mode && *mode == AttackMode::burst &&
								   (weapon.attackModes() & AttackMode::single) &&
								   sp->consumeEnemyTurnAP(m_entity_ref, single_cost)) {
									mode = Maybe<AttackMode>();
								} else {
									return;
								}
							}
						}
						m_world->sendOrder(new AttackOrder(mode, m_target), m_entity_ref);
					} else {
						sendBudgetedTrack(*actor, *target, 10.0f, enemy_turn_budgeted);
					}
				} else {
					FBox target_box = target->boundingBox();
					if(distance(actor->boundingBox(), target_box) <= 3.0f) {
						auto mode = rand() % 4 == 0 ? AttackMode::kick : Maybe<AttackMode>();
						float melee_cost = float(sp ? sp->weaponAPCost(actor, mode ? *mode : AttackMode::punch, 0) : 3);
						if(!enemy_turn_budgeted || sp->consumeEnemyTurnAP(m_entity_ref, melee_cost))
							m_world->sendOrder(new AttackOrder(mode, m_target), m_entity_ref);
					} else {
						sendBudgetedTrack(*actor, *target, 3.0f, enemy_turn_budgeted);
					}
				}
			} else { //TODO: change target if cannot do anything about it
				m_target = EntityRef();
				finishDemeanour(); // Attack has nothing to attack (execute returns 0)
			}

			if(!m_target && actor->currentOrder() == OrderTypeId::idle && !enemy_turn_budgeted)
				tryRandomMove();
		} else {
			Actor *target = m_world->refEntity<Actor>(m_target);
			if(target && !target->isDying() && can_see) {
				AttackMode mode = AttackMode::burst;
				float chance = entity->estimateHitChance(
					Weapon(findProto("_turret_gun", ProtoId::weapon)), target->boundingBox());
				float ac_penalty = clamp(target->armorClass() * 0.005f, 0.0f, 0.25f);
				chance = clamp(chance - ac_penalty, 0.0f, 1.0f);
				if(chance > 0.3f) {
					if(!enemy_turn_budgeted || sp->consumeEnemyTurnAP(m_entity_ref, 4.0f))
						m_world->sendOrder(new AttackOrder(mode, m_target), m_entity_ref);
				}
			} else { //TODO: change target if cannot do anything about it
				m_target = EntityRef();
			}
		}
	}
}

// Approach move during an enemy turn. Retail charges movement by distance (FINDINGS §10:
// 2/3 AP per tile standing, 20/17 crouched or prone), not a flat cost: the move is paid for the
// tiles it needs to come within `min_dist` of the target. When the remaining AP do not cover
// that, the unit walks as far as its AP allow towards the target and spends them all.
void ActorBrain::sendBudgetedTrack(const Actor &actor, const Actor &target, float min_dist,
								   bool budgeted) {
	if(!budgeted) {
		m_world->sendOrder(new TrackOrder(m_target, min_dist, true), m_entity_ref);
		return;
	}
	auto *sp = SinglePlayerMode::activeInstance();
	if(!sp)
		return;
	int st = actor.stance() == Stance::crouch ? 1 : actor.stance() == Stance::prone ? 2 : 0;
	float ap_per_unit = retailMoveAPPerTile(st) / world_units_per_retail_tile;
	float to_go = max(0.0f, distance(actor.boundingBox(), target.boundingBox()) - min_dist);
	float cost = to_go * ap_per_unit;
	float avail = sp->enemyTurnAP(m_entity_ref);
	if(cost <= avail) {
		if(cost > 0.0f && sp->consumeEnemyTurnAP(m_entity_ref, cost))
			m_world->sendOrder(new TrackOrder(m_target, min_dist, true), m_entity_ref);
		return;
	}
	float reach = avail / ap_per_unit;
	if(reach < world_units_per_retail_tile)
		return; // less than one tile of AP left
	float3 dir = target.pos() - actor.pos();
	dir.y = 0.0f;
	float len = length(dir);
	if(len <= 0.0f)
		return;
	float3 dest = actor.pos() + dir * (min(reach, len) / len);
	if(sp->consumeEnemyTurnAP(m_entity_ref, avail))
		m_world->sendOrder(new MoveOrder((int3)dest, true), m_entity_ref);
}

const float3 ActorBrain::findClosePos(float range) const {
	Actor *actor = this->actor();
	DASSERT(actor);
	float3 pos(actor->pos());

	const NaviMap *navi_map = m_world->naviMap(m_entity_ref);
	if(!navi_map)
		return pos;

	for(int iters = 0; iters < 20; iters++) {
		float3 new_pos = pos + float3((frand() - 0.5f) * range, 5.0f, (frand() - 0.5f) * range);
		if(navi_map->isReachable((int3)new_pos, (int3)pos))
			return new_pos;
	}

	return pos;
}

void ActorBrain::tryRandomMove() {
	Actor *actor = this->actor();
	DASSERT(actor);
	m_move_delay -= m_delay;

	if(m_move_delay < 0.0f) {
		vector<ObjectRef> isects;
		m_world->findAll(isects, actor->boundingBox(), {Flags::trigger});
		bool on_spawn_zone = false;
		for(auto &isect : isects) {
			const Trigger *trigger = m_world->refEntity<Trigger>(isect);
			if(trigger && trigger->classId() == TriggerClassId::spawn_zone)
				on_spawn_zone = true;
		}

		float range =
			rand() % 2 && !on_spawn_zone ? 5.0f + frand() * 25.0f : 25.0f + frand() * 150.0f;

		float3 close_pos = findClosePos(range);
		m_world->sendOrder(new MoveOrder((int3)close_pos, false), m_entity_ref);
		m_move_delay = on_spawn_zone ? 0.0f : frand() * 5.0f;
	}
}

const string ActorBrain::status() const {
	const ThinkingEntity *entity = this->entity();
	if(!entity)
		return string();
	auto current_order = entity->currentOrder();
	string order = current_order ? toString(*current_order) : "invalid";

	const Actor *target = m_world->refEntity<Actor>(m_target);
	string target_text = target ? string("| Target:") + target->proto().actor->id : "";

	string out;
	//		out += stdFormat("(%.2f %.2f %.2f)\n", entity->pos().x, entity->pos().y, entity->pos().z);
	//		out += stdFormat("HP: %d | (move_time: %.2f)\n",	entity->hitPoints(), m_move_delay);
	out += format("Order:% %\n", order, target_text);
	//		out += m_last_message;

	return out;
}

void ActorBrain::setEnemyFactions(const vector<int> &enemies) { m_enemy_factions = enemies; }

bool ActorBrain::isEnemy(int faction_id) const {
	// Pairwise relations (retail team alignment matrix on converted maps, catalogue §5f.2):
	// neutral teams are attacked only by teams they are hostile to.
	return m_enemy_factions.empty() ? m_world->factionsHostile(factionId(), faction_id) :
									  isOneOf(faction_id, m_enemy_factions);
}

}
