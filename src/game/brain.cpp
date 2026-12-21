// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/brain.h"
#include "game/combat_text.h"
#include "game/actor.h"
#include "game/ai_tactics.h"
#include "game/all_orders.h"
#include "game/death_match.h"
#include "game/single_player_mode.h"
#include "game/trigger.h"
#include "game/turret.h"
#include "game/weapon.h"
#include "game/impact.h"
#include "game/projectile.h"
#include "game/orders/change_stance.h"
#include "game/door.h"
#include "navi_map.h"
#include <fwk/math/rotation.h>
#include <set>
#ifdef _WIN32
#include <string.h>
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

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
	if(const Actor *a = actor()) {
		a->retailAIController(m_aggression, m_move_priority, m_communicate);
		a->retailAIMoveType(m_mobility, m_move_type);
		int tactic = 0;
		a->retailBaseAI(tactic, m_use_cover, m_use_sneak, m_sleeping);
		m_tactic = AITactic(tactic);
		m_home_pos = a->pos();
		m_home_angle = a->dirAngle();
		a->retailAIMoveFields(m_group_move, m_rand_move, m_move_tag);
		a->retailAIWorkingZone(m_working_zone, m_never_leave_zone);
	}
	m_weights.init(m_nature);
}

// 0x52d6b0 -> 0x52e270: the controller's latest tookDamage / seeTarget / hearCombat record whose
// source is alive; no such record keeps the floor (retail quirk)
bool ActorBrain::attackFloor() const {
	double time = 0.0;
	bool has_event = lastThreatTime(time);
	return aiAttackFloorActive(has_event, has_event ? now() - time : 0.0, m_aggression,
							   m_move_priority);
}

void ActorBrain::recordControllerEvent(AIEvent event, EntityRef source) {
	if(event == AIEvent::see_trap) // 0x52a740: seeTrap is ignored
		return;
	constexpr int max_records = 64;
	if((int)m_controller_events.size() >= max_records)
		m_controller_events.erase(m_controller_events.begin());
	m_controller_events.push_back({event, source, now()});
}

bool ActorBrain::controllerHasEvent(AIEvent event, EntityRef source) const {
	for(auto &rec : m_controller_events)
		if(rec.type == event && rec.source == source)
			return true;
	return false;
}

bool ActorBrain::lastThreatTime(double &time) const {
	for(int n = (int)m_controller_events.size() - 1; n >= 0; n--) {
		auto &rec = m_controller_events[n];
		if(!isOneOf(rec.type, AIEvent::took_damage, AIEvent::see_target, AIEvent::hear_combat))
			continue;
		const Actor *src = m_world->refEntity<Actor>(rec.source);
		if(!src || src->isDying())
			continue;
		time = rec.time;
		return true;
	}
	return false;
}

// Controller vfunc 0x24c (0x52d050): the nearest threat; a visible one is preferred (an unseen
// one counts 1000 tiles farther)
EntityRef ActorBrain::nearestThreat(const Actor &actor) const {
	EntityRef best;
	float best_dist = inf;
	for(auto &rec : m_controller_events) {
		if(!isOneOf(rec.type, AIEvent::took_damage, AIEvent::see_target, AIEvent::hear_combat))
			continue;
		const Actor *src = m_world->refEntity<Actor>(rec.source);
		if(!src || src->isDying() || !isEnemy(src->factionId()))
			continue;
		float dist = distance(actor.pos(), src->pos()) / world_units_per_retail_tile;
		if(!const_cast<Actor &>(actor).canSee(rec.source))
			dist += 1000.0f;
		if(dist < best_dist) {
			best_dist = dist;
			best = rec.source;
		}
	}
	return best;
}

// Controller vfunc 0x250 (0x52d400): the nearest seeCorpse source in the event list
EntityRef ActorBrain::nearestSeenCorpse(const Actor &actor) const {
	EntityRef best;
	float best_dist = inf;
	for(auto &rec : m_controller_events) {
		if(rec.type != AIEvent::see_corpse)
			continue;
		const Actor *corpse = m_world->refEntity<Actor>(rec.source);
		if(!corpse)
			continue;
		float dist = distance(actor.pos(), corpse->pos());
		if(dist < best_dist) {
			best_dist = dist;
			best = rec.source;
		}
	}
	return best;
}

void ActorBrain::decayWeights() {
	double now = m_world->currentTime();
	if(m_weights_time >= 0.0 && now > m_weights_time)
		m_weights.decay(float(now - m_weights_time), m_move_priority, attackFloor());
	m_weights_time = now;
}

void ActorBrain::receiveEvent(AIEvent event, EntityRef source, bool own) {
	if(m_cornered) // 0x51e1dd: a cornered unit (0x5192e0) ignores events
		return;
	decayWeights();
	m_weights.onEvent(event);
	const Actor *src = m_world->refEntity<Actor>(source);
	if(!src || src->isDying() || !isEnemy(src->factionId()))
		return;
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
	// 0x52a740: the controller records the event in its list (shared by the player's units)
	recordControllerEvent(event, source);
	// Every retail unit belongs to a player whose AI controller has Communicate 10 unless the
	// map says otherwise (ctor 0x527970). Units without a retail player (FreeFT maps) count
	// their faction as their player, so they get the default controller.
	auto same_player = [actor](const Actor &other) {
		return actor->retailPlayer() >= 0 ? other.retailPlayer() == actor->retailPlayer() :
											other.retailPlayer() < 0 &&
												other.factionId() == actor->factionId();
	};
	for(int n = 0; n < m_world->entityCount(); n++) {
		Actor *buddy = m_world->refEntity<Actor>(n);
		if(!buddy || buddy == actor || !same_player(*buddy))
			continue;
		if(auto *ai = dynamic_cast<ActorBrain *>(buddy->AI()))
			ai->recordControllerEvent(event, source);
	}
	// Retail Controller "Communicate" C (0x531e20): 0 keeps the event with this unit, 10 passes
	// it to every unit of the player, else to those within C * C + 2 tiles of this unit or of
	// the event's source. There is no hearing radius.
	if(m_communicate <= 0)
		return;
	float radius = aiCommunicateRadiusTiles(m_communicate) * world_units_per_retail_tile;
	const Entity *src = m_world->refEntity<Entity>(source);
	for(int n = 0; n < m_world->entityCount(); n++) {
		Actor *buddy = m_world->refEntity<Actor>(n);
		if(!buddy || buddy == actor || buddy->isDying() || !same_player(*buddy))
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

// Demeanour start functions (table 0x51e900); the tick (0x51e520) calls them with 1.0
float ActorBrain::startDemeanour(AIDemeanour d, Actor &actor, Actor *target, bool can_see,
								 bool budgeted) {
	bool has_target = target && !target->isDying();
	switch(d) {
	case AIDemeanour::attack:
		// 0x519bf0: drops the running action and the reposition flags; without a target a hurt
		// unit dodges (0x518710, done in think: m_dodge_pending) and Attack still starts (0.5)
		m_reposition = false;
		m_dodged = false;
		m_hold_fire_until = -1.0;
		m_cornered = m_covered = false; // 0x519c51
		if(has_target)
			return 1.0f;
		return actor.hitPoints() < actor.proto().actor->hit_points ? 0.5f : 0.0f;
	case AIDemeanour::move_flee:
		return startFlee(actor, budgeted) ? 1.0f : 0.0f;
	case AIDemeanour::move_wander:
		return startWander(actor, budgeted);
	case AIDemeanour::misc_trigger_alarm:
		return startAlarm(actor) ? 1.0f : 0.0f;
	case AIDemeanour::misc_investigate:
		return startInvestigate(actor) ? 1.0f : 0.0f;
	case AIDemeanour::misc_eat_corpse:
		return m_corpse ? 1.0f : 0.0f;
	case AIDemeanour::misc_assist_heal:
		// 0x51c820: RepairBot only ("AI: Non reapir bot attempting to call assist heal"); it
		// repairs its player's first unit. No retail map has a RepairBot unit; not modelled.
	case AIDemeanour::move_cover:
		// MoveCover (0x51bc60) is never on top: base 0.3, no nature or event weight. Its spot
		// picker (0x515990) is used by the Attack moves (aiPickCoverSpot).
	case AIDemeanour::misc_lay_trap:
	case AIDemeanour::misc_disarm_trap:
		// retail stubs (0x51d390 / 0x51d410) return 0
	default:
		return 0.0f;
	}
}

void ActorBrain::selectDemeanour(Actor &actor, Actor *target, bool can_see, bool budgeted) {
	decayWeights();
	AIDemeanour top = m_weights.top();
	if(top == m_demeanour)
		return;
	AIDemeanour prev = m_demeanour;
	if(!(startDemeanour(top, actor, target, can_see, budgeted) > 0.0f)) {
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

bool ActorBrain::sendMove(const Actor &actor, const float3 &dest, bool run, bool budgeted) {
	// 0x525b00: count the remembered moves equal to this one (+0x22d), then remember it (the
	// last 4 while the running demeanour's weight is > 0.5, else the last one). FreeFT keeps
	// sending the move (retail skips a repeated one; that is parity work, not a retail bug).
	{
		bool high = m_demeanour != AIDemeanour::count && m_weights.weight(m_demeanour) > 0.5f;
		int keep = high ? 4 : 1;
		while((int)m_move_history.size() > keep)
			m_move_history.erase(m_move_history.begin());
		m_move_repeats = 0;
		for(auto &rec : m_move_history)
			if(rec.from == actor.pos() && rec.to == dest && rec.run == run)
				m_move_repeats++;
		m_move_history.push_back({actor.pos(), dest, run});
		if((int)m_move_history.size() > keep)
			m_move_history.erase(m_move_history.begin());
	}
	const NaviMap *navi_map = m_world->naviMap(m_entity_ref);
	// (a unit hanging on a ladder is off the navi map: its path climbs off first, fin24)
	if(navi_map && !m_world->isHangingOnLadder(m_entity_ref) &&
	   !navi_map->isReachable((int3)dest, (int3)actor.pos()))
		return false;
	if(distance(dest, actor.pos()) < 1.0f)
		return false;
	// fin24: an enemy-turn move pays each step as it is taken (0x55ba20 for every actor,
	// SinglePlayerMode::payMoveStep) and stops when the AP run out; nothing is paid up front
	if(budgeted) {
		auto *sp = SinglePlayerMode::activeInstance();
		if(!sp || !(sp->enemyTurnAP(m_entity_ref) > 0.0f))
			return false;
	}
	m_world->sendOrder(new MoveOrder((int3)dest, run), m_entity_ref);
	return true;
}

// 0x518710: run 20 tiles (else 10) along a random one of the facing's four axes
bool ActorBrain::dodge(Actor &actor) {
	float2 dir = actor.dir();
	float3 axes[4] = {float3(dir.x, 0, dir.y), float3(-dir.x, 0, -dir.y), float3(-dir.y, 0, dir.x),
					  float3(dir.y, 0, -dir.x)};
	float3 axis = axes[rand() % 4];
	m_dodged = true;
	for(float tiles : {ai_dodge_tiles, ai_dodge_short_tiles})
		if(sendMove(actor, actor.pos() + axis * (tiles * world_units_per_retail_tile), true,
					false))
			return true;
	return false;
}

// MoveFlee start (0x51b1e0)
bool ActorBrain::startFlee(Actor &actor, bool budgeted) {
	// "Flee" move state units and cornered ones (+0x239, 0x51b2c9) always may flee; others once
	// damage >= Aggression / 10
	if(!m_cornered && m_move_type != "Flee" &&
	   !aiFleeAllowedByAggression(m_aggression, float(actor.hitPoints()),
								  max(1.0f, float(actor.proto().actor->hit_points))))
		return false;
	// Flee point (controller vfunc 0x264 = 0x52d790)
	const Actor *threat = m_world->refEntity<Actor>(nearestThreat(actor));
	if(!threat)
		return false;
	float3 away = (actor.pos() - threat->pos()) / world_units_per_retail_tile;
	away.y = 0.0f;
	if(away.x * away.x + away.z * away.z > ai_flee_threat_range_sq)
		return false;
	float len = length(away);
	away = len > 0.001f ? away / len : float3(1, 0, 0);
	if(actor.currentOrder() != OrderTypeId::idle)
		m_world->sendOrder(new IdleOrder, m_entity_ref);
	float step = ai_flee_distance_tiles * world_units_per_retail_tile;
	// not walkable: the variants with one axis mirrored
	// 0x51b6de: controller vfunc 0x274 with "ignore the zone"
	for(float3 dir : {away, float3(-away.x, 0, away.z), float3(away.x, 0, -away.z)})
		if(canMoveTo(actor.pos() + dir * step, true) &&
		   sendMove(actor, actor.pos() + dir * step, true, budgeted))
			break;
	return true;
}

// MoveFlee execute (0x51b7c0)
bool ActorBrain::executeFlee(Actor &actor, Actor *target, bool can_see, bool budgeted) {
	if(actor.currentOrder() != OrderTypeId::idle)
		return true;
	double time = 0.0;
	if(!lastThreatTime(time))
		return false;
	float dist_sq = inf;
	if(target) {
		float3 d = (target->pos() - actor.pos()) / world_units_per_retail_tile;
		dist_sq = d.x * d.x + d.y * d.y + d.z * d.z;
	}
	if(now() - time > ai_flee_calm_seconds && dist_sq > ai_flee_safe_dist_sq)
		return false;
	if(target && can_see)
		startFlee(actor, budgeted);
	return true;
}

static bool sameTag(const string &a, const string &b) {
	return !a.empty() && toLower(a) == toLower(b);
}

void ActorBrain::setMoveState(const string &type, const string &tag, const string &zone) {
	m_move_type = type;
	if(!zone.empty())
		m_working_zone = zone; // controller vfunc 0x1cc (0x528210)
	// only "Player Move State - WayPoint" sets the Move Target Tag (controller 0x214); the other
	// move states keep the controller's own tag (Follow follows it)
	if(type == "Waypoints")
		m_move_tag = tag;
	m_route_built = false;
	m_move_state_synced = true;
	if(const Actor *a = actor())
		resetWander(*a);
	m_wander_wait_until = -1.0;
	if(m_demeanour == AIDemeanour::move_wander)
		m_demeanour = AIDemeanour::count; // MoveWander starts again with the new state
	// The Flee setup (0x530020) raises overrideFlee on the player's units (Communicate forced
	// to 10: every unit, as this is called for each of them). Retail bug A5: the event is
	// created as "ovverideFlee" (0x5301b8), so the lookup failed and nothing happened; fixed:
	// the aitable overrideFlee row (MoveFlee 20) bumps MoveFlee
	if(type == "Flee") {
		decayWeights();
		m_weights.onEvent(AIEvent::override_flee);
	}
}

void ActorBrain::resetWander(const Actor &actor) {
	m_home_pos = actor.pos();
	m_wp_index = -1;
}

// Retail bug A21: the ESH writer leaves out a field at its default, so a WayPoint whose Waypoint
// Index was never set is index 0 like the route's real first record (Z02 "WP Morte": two
// index-0 records, while record 4's Next Waypoint List names a missing 5); retail dropped the
// missing index and the extra record was never walked to. Fixed: the index-0 records after the
// first (in map order) take the indices that Next Waypoint Lists name but no record has, in
// ascending order. Returns the index of each record.
vector<int> routeIndices(const vector<const MapWaypoint *> &wps) {
	vector<int> indices;
	std::set<int> present, missing;
	for(auto *wp : wps) {
		indices.push_back(wp->index);
		present.insert(wp->index);
	}
	for(auto *wp : wps)
		for(int idx : wp->next)
			if(idx >= 0 && !present.count(idx))
				missing.insert(idx);
	bool first_zero = true;
	for(int n = 0; n < (int)indices.size() && !missing.empty(); n++)
		if(indices[n] == 0) {
			if(!first_zero) {
				indices[n] = *missing.begin();
				missing.erase(missing.begin());
			}
			first_zero = false;
		}
	return indices;
}

// Waypoints setup (0x52ebf0): the WayPoints tagged with Move Target Tag, sorted by Waypoint
// Index; "Next Waypoint List" entries name Waypoint Indices
void ActorBrain::buildRoute() {
	if(m_route_built && m_route_tag == m_move_tag)
		return;
	m_route_built = true;
	m_route_tag = m_move_tag;
	m_route.clear();
	if(m_move_type == "PerimeterZone") {
		// PerimeterZone setup 0x52f720: 8 records around the Working Zone box (corners and edge
		// middles at its top, +0x1c3 .. +0x1d7), each linked to the next (0x5307a0); FreeFT uses
		// the box floor. "Anywhere" is the whole map.
		FBox zone;
		if(!workingZoneBox(zone)) {
			int2 dims = m_world->tileMap().dimensions();
			zone = FBox(float3(0, 0, 0), float3(float(dims.x), 0.0f, float(dims.y)));
		}
		float x0 = zone.min().x, x1 = zone.max().x, z0 = zone.min().z, z1 = zone.max().z;
		float xm = (x0 + x1) * 0.5f, zm = (z0 + z1) * 0.5f, y = zone.min().y;
		float3 pts[8] = {{x0, y, z1}, {xm, y, z1}, {x1, y, z1}, {x1, y, zm},
						 {x1, y, z0}, {xm, y, z0}, {x0, y, z0}, {x0, y, zm}};
		for(int n = 0; n < 8; n++) {
			RouteNode node;
			node.pos = pts[n];
			node.next = {(n + 1) % 8};
			m_route.push_back(std::move(node));
		}
		return;
	}
	auto *sp = SinglePlayerMode::activeInstance();
	if(!sp || m_move_tag.empty())
		return;
	vector<const MapWaypoint *> wps;
	for(auto &wp : sp->triggerVM().waypoints())
		if(sameTag(wp.tag, m_move_tag))
			wps.push_back(&wp);
	vector<int> indices = routeIndices(wps);
	vector<int> order(wps.size());
	for(int n = 0; n < (int)order.size(); n++)
		order[n] = n;
	std::stable_sort(order.begin(), order.end(),
					 [&](int a, int b) { return indices[a] < indices[b]; });
	for(int o : order) {
		const MapWaypoint *wp = wps[o];
		RouteNode node;
		node.pos = wp->pos;
		for(int idx : wp->next)
			for(int r = 0; r < (int)order.size(); r++)
				if(indices[order[r]] == idx) {
					node.next.push_back(r);
					break;
				}
		node.pause = wp->pause;
		node.action = wp->action;
		node.repeat = wp->repeat;
		node.use_dir = wp->use_dir;
		node.angle = wp->angle;
		m_route.push_back(std::move(node));
	}
}

// Vector (retail tiles) from the point of the unit nearest to `dest` to `dest`
static float3 wanderVector(const Actor &actor, const float3 &dest) {
	FBox box = actor.boundingBox();
	float3 near(clamp(dest.x, box.x(), box.ex()), clamp(dest.y, box.y(), box.ey()),
				clamp(dest.z, box.z(), box.ez()));
	return (dest - near) / world_units_per_retail_tile;
}

float ActorBrain::controllerDest(const Actor &actor, float3 &dest) {
	dest = actor.pos();
	// The units of the player in the Controller's order; the first one leads a Group Move. The
	// retail list (0x4df690 walks the player's unit list) is filled as the .mis entities load;
	// the converter writes the actors in .mis order and the world keeps it (entity index order)
	vector<const Actor *> units;
	if(m_group_move || m_move_type == "Follow")
		for(int n = 0; n < m_world->entityCount(); n++) {
			const Actor *a = m_world->refEntity<Actor>(n);
			if(a && !a->isDead() && a->retailPlayer() == actor.retailPlayer())
				units.push_back(a);
		}
	int slot = 0;
	for(int n = 0; n < (int)units.size(); n++)
		if(units[n] == &actor)
			slot = n;
	// Formation spot (0x5326e0): 1.5 tiles behind the leader's destination, side by slot
	auto formation = [&](const float3 &lead_dest, float2 lead_dir) {
		float3 back(lead_dir.x, 0.0f, lead_dir.y), right(-lead_dir.y, 0.0f, lead_dir.x);
		return lead_dest - back * (ai_formation_back_tiles * world_units_per_retail_tile) +
			   right * (aiFormationSide(slot) * world_units_per_retail_tile);
	};

	if(m_group_move && !units.empty() && units[0] != &actor) {
		const Actor *leader = units[0];
		auto *lead_ai = dynamic_cast<const ActorBrain *>(leader->AI());
		dest = formation(lead_ai ? lead_ai->wanderDest() : leader->pos(), leader->dir());
		float dist = distance(actor.boundingBox(), leader->boundingBox()) / world_units_per_retail_tile;
		float3 to_leader = leader->pos() - actor.pos();
		float2 tl(to_leader.x, to_leader.z), ld = leader->dir();
		// behind the leader (< 90 degrees off its facing) and more than sqrt(10) tiles away
		return dist * dist > 10.0f && tl.x * ld.x + tl.y * ld.y > 0.0f ? 10.0f : 1.0f;
	}
	if(m_move_type == "Stationary") {
		float3 v = (m_home_pos - actor.pos()) / world_units_per_retail_tile;
		if(v.x * v.x + v.y * v.y + v.z * v.z <= ai_stationary_home_sq)
			return 0.0f;
		dest = m_home_pos;
		return 1.0f;
	}
	bool far_behind = false;
	float radius = 2.0f;
	if(m_move_type == "Follow") {
		// 0x52ff10: exactly one entity carries the Move Target Tag; 0x5324b0: one record, the
		// formation spot behind it
		const Actor *target = nullptr;
		int count = 0;
		for(int n = 0; n < m_world->entityCount(); n++)
			if(const Actor *a = m_world->refEntity<Actor>(n); a && sameTag(a->tag(), m_move_tag)) {
				target = a;
				count++;
			}
		if(count != 1 || target->isDead() || target == &actor)
			return 0.0f;
		dest = formation(target->pos(), target->dir());
		float dist = distance(actor.boundingBox(), target->boundingBox()) / world_units_per_retail_tile;
		far_behind = dist * dist > 25.0f;
		// 0x5322d0: a third of the Working Zone's width + depth, clamped to 2..6 ("Anywhere",
		// the whole map: 6)
		FBox zone;
		radius = workingZoneBox(zone) ?
					 aiWaypointArrivalRadius((zone.width() + zone.depth()) / world_units_per_retail_tile) :
					 6.0f;
	} else if(m_move_type == "Waypoints" || m_move_type == "RandomWaypoints" ||
			  m_move_type == "PerimeterZone") {
		buildRoute();
		if(m_route.empty()) {
			resetWander(actor);
			return 0.0f;
		}
		dest = m_home_pos;
		radius = routeArrivalRadius();
	} else {
		// Flee / Deactivate: their setups build no records (Flee raises overrideFlee and its
		// units flee in MoveFlee; Deactivate switches them off), so they stay.
		// Retail bug A6: 0x52bc40 walks the records only for Waypoints / RandomWaypoints (and
		// Follow); every other type reads an uninitialised stack vector, so PerimeterZone units
		// never walked the 8 records 0x52f720 builds. Fixed: PerimeterZone walks them (above).
		return 0.0f;
	}

	float3 v = wanderVector(actor, dest);
	if(length(v) < radius && m_move_type != "Follow") {
		// 0x532b40: next record; 0x532ec0: its position (an invalid index resets the unit)
		int n = (int)m_route.size();
		if(m_move_type == "RandomWaypoints") {
			int pick = rand() % n;
			m_wp_index = pick == m_wp_index ? (pick + 1) % n : pick;
		} else if(m_wp_index >= 0 && m_wp_index < n) {
			const auto &next = m_route[m_wp_index].next;
			m_wp_index = aiNextWaypoint(next.data(), (int)next.size(), frand());
		} else {
			// 0x5330d0: nearest record
			float best = inf;
			for(int r = 0; r < n; r++)
				if(float d = distance(actor.pos(), m_route[r].pos); d < best) {
					best = d;
					m_wp_index = r;
				}
		}
		if(m_wp_index < 0 || m_wp_index >= n)
			resetWander(actor);
		else
			m_home_pos = m_route[m_wp_index].pos;
		dest = m_home_pos;
		v = wanderVector(actor, dest);
	}
	if(length(v) < radius) {
		dest = actor.pos();
		return 0.0f;
	}
	float fv[3] = {v.x, v.y, v.z};
	// Working Zone test 0x4ffdd0: the unit's box overlaps the zone ("Anywhere": always)
	FBox zone;
	bool in_zone = !workingZoneBox(zone) || overlaps(actor.boundingBox(), zone);
	AIWanderStep step = aiControllerStep(fv, m_mobility, in_zone);
	if(step.fraction < 1.0f) {
		float3 near = dest - v * world_units_per_retail_tile;
		dest = near + v * (step.fraction * world_units_per_retail_tile);
		return far_behind ? 10.0f : step.weight;
	}
	return step.weight;
}

float ActorBrain::routeArrivalRadius() const {
	int n = (int)m_route.size();
	if(n >= 2 && m_wp_index >= 0 && m_wp_index < n) {
		// 0x5322d0 / 0x533020: leg from the previous record
		const RouteNode &prev = m_route[(m_wp_index - 1 + n) % n];
		float leg = prev.next.empty() ?
						5.0f :
						distance(prev.pos, m_route[m_wp_index].pos) / world_units_per_retail_tile;
		return aiWaypointArrivalRadius(leg);
	}
	return 2.0f;
}

bool ActorBrain::workingZoneBox(FBox &box) const {
	if(m_working_zone.empty() || m_working_zone == "Anywhere")
		return false;
	// Retail zone names match whole (findZoneTrigger)
	for(int n = 0; n < m_world->entityCount(); n++)
		if(const Trigger *tr = m_world->refEntity<Trigger>(n);
		   tr && strcasecmp(tr->tag().c_str(), m_working_zone.c_str()) == 0) {
			box = tr->boundingBox();
			return true;
		}
	return false;
}

bool ActorBrain::canMoveTo(const float3 &dest, bool ignore_zone) const {
	if(!aiControllerCanMove(m_move_type == "Stationary", m_move_priority))
		return false;
	FBox zone;
	bool has_zone = m_never_leave_zone && !ignore_zone && workingZoneBox(zone);
	float zmin[3] = {zone.min().x, zone.min().y, zone.min().z};
	float zmax[3] = {zone.max().x, zone.max().y, zone.max().z};
	float p[3] = {dest.x, dest.y, dest.z};
	return aiZoneAllowsMove(m_never_leave_zone, ignore_zone, has_zone, zmin, zmax, p);
}

bool ActorBrain::wanderMove(const Actor &actor, const float3 &dest, bool run, bool budgeted) {
	Path path;
	if(m_world->findPath(path, (int3)actor.pos(), (int3)dest, m_entity_ref))
		return sendMove(actor, dest, run, budgeted);
	// No path for this unit's size (waypoints on blocked tiles, big units): the nearest
	// reachable spot within 2 tiles
	int3 spot;
	int r = int(2.0f * world_units_per_retail_tile);
	IBox box((int3)dest - int3(r, 0, r), (int3)dest + int3(r + 1, 4, r + 1));
	if(m_world->findClosestPos(spot, (int3)actor.pos(), box, m_entity_ref))
		return sendMove(actor, float3(spot), run, budgeted);
	return false;
}

// 0x5243c0: first: face the waypoint's direction (controller vfunc 0x268 = 0x52dd30: Use
// Direction waypoints; Stationary units their record's direction); then the waypoint Action
// (again while waiting only with "Repeat Action")
void ActorBrain::waypointAction(Actor &actor, bool first) {
	if(actor.currentOrder() != OrderTypeId::idle)
		return;
	const RouteNode *wp = nullptr;
	if(m_move_type == "Waypoints" || m_move_type == "RandomWaypoints")
		if(m_wp_index >= 0 && m_wp_index < (int)m_route.size())
			wp = &m_route[m_wp_index];
	// Retail bug A22: the facing and Action ran whenever the unit stopped, also after a partial
	// Mobility step on the way; fixed: only at the record (within its arrival radius)
	if(wp && !(length(wanderVector(actor, wp->pos)) < routeArrivalRadius()))
		wp = nullptr;
	float3 center = actor.boundingBox().center();
	auto facing = [&](float angle) {
		float2 d = angleToVector(angle);
		return center + float3(d.x, 0.0f, d.y) * 4.0f;
	};
	Maybe<float3> face;
	if(first && wp && wp->use_dir)
		face = facing(wp->angle);
	else if(first && m_move_type == "Stationary")
		face = facing(m_home_angle);
	string action = wp && (first || wp->repeat) ? toLower(wp->action) : string();
	if(action == "look around") {
		// a random direction around the unit (no animation)
		face = center + float3(frand() * 2.0f - 1.0f, 0.0f, frand() * 2.0f - 1.0f) * 4.0f;
	} else if(action == "magic low" || action == "magic high") {
		bool low = action == "magic low" && actor.stance() == Stance::stand;
		m_world->sendOrder(new LookAtOrder(face ? *face : facing(actor.dirAngle()),
										   low ? Action::magic_low : Action::magic),
						   m_entity_ref);
		return;
	} else if(action == "open door" || action == "close door") {
		// 0x5251c0: a door of a 3-tile sphere query around the unit's position. Open Door uses
		// one that is closed and not locked (door +0x1a6 / +0x1a8), Close Door one that is open
		// (locked or not). Retail bug A22: the first door found decided, whatever its state, so
		// a door in the wrong state blocked the action; fixed: the nearest door it can be used on
		bool close = action == "close door";
		float radius = ai_waypoint_door_radius_tiles * world_units_per_retail_tile;
		FBox query(actor.pos() - float3(radius), actor.pos() + float3(radius));
		vector<ObjectRef> ents;
		m_world->findAll(ents, query, {Flags::door});
		const Door *best = nullptr;
		FBox at(actor.pos(), actor.pos());
		for(auto &ref : ents)
			if(const Door *door = m_world->refEntity<Door>(ref);
			   door && distance(door->boundingBox(), at) <= radius &&
			   aiWaypointDoorUsable(close, door->isOpened(), door->isLocked()) &&
			   (!best || distance(door->boundingBox(), at) < distance(best->boundingBox(), at)))
				best = door;
		if(best) {
			m_world->sendOrder(new InteractOrder(best->ref()), m_entity_ref);
			return;
		}
	} else if(action == "punch") {
		// standing units only (actor vfunc 0x3a4): StandAttackUnarmedOne without a target
		if(actor.stance() == Stance::stand) {
			m_world->sendOrder(new LookAtOrder(face ? *face : facing(actor.dirAngle()),
											   Action::attack),
							   m_entity_ref);
			return;
		}
	}
	if(face)
		m_world->sendOrder(new LookAtOrder(*face), m_entity_ref);
}

// MoveWander start (0x51c1a0)
float ActorBrain::startWander(Actor &actor, bool budgeted) {
	// 0x525560: BaseAI "Use Sneak" puts the unit into sneak mode (action "sneak")
	if(m_use_sneak && !budgeted && actor.stance() == Stance::stand &&
	   actor.currentOrder() == OrderTypeId::idle)
		m_world->sendOrder(new ChangeStanceOrder(Stance::crouch), m_entity_ref);
	m_target = EntityRef(); // the wandering unit forgets its target
	m_cornered = false;		// 0x51c1c0
	if(actor.currentOrder() != OrderTypeId::idle)
		return 1.0f;
	if(m_wander_wait_until >= 0.0 && now() < m_wander_wait_until) {
		waypointAction(actor, false);
		return 1.0f;
	}
	m_wander_wait_until = -1.0;
	if(actor.retailPlayer() < 0) {
		// Maps without retail AI data (FreeFT maps): FreeFT's random wander
		if(!budgeted)
			tryRandomMove();
		return 1.0f;
	}
	float3 dest;
	float weight = controllerDest(actor, dest);
	if(weight == 0.0f || distance(dest, actor.pos()) < 1.0f)
		return 0.1f;
	// 0x51c486: run when the weight is above 7, in turn-based mode or with Move Type
	// Priority > 8; controller vfunc 0x274 (0x52b920): Stationary units with Move Type
	// Priority > 8 never move
	if(!canMoveTo(dest, false))
		return 0.0f;
	bool run = aiWanderRuns(weight, m_move_priority, budgeted);
	if(!wanderMove(actor, dest, run, budgeted))
		return 0.0f;
	return weight;
}

// MoveWander execute (0x51c610)
bool ActorBrain::executeWander(Actor &actor) {
	if(actor.currentOrder() != OrderTypeId::idle)
		return true;
	if(m_wander_wait_until < 0.0) {
		// controller vfunc 0x23c (0x52b5b0), then the waypoint's facing and Action
		bool stationary = m_move_type == "Stationary";
		float pause = 0.0f;
		if(!stationary && m_wp_index >= 0 && m_wp_index < (int)m_route.size())
			pause = m_route[m_wp_index].pause;
		m_wander_wait_until =
			now() + aiWanderWaitSeconds(stationary, m_mobility, m_rand_move, frand(), pause);
		waypointAction(actor, true);
	} else {
		startWander(actor, false);
	}
	return true;
}

// MiscInvestigate start (0x51d650): walk to the nearest corpse the controller has seen
bool ActorBrain::startInvestigate(Actor &actor) {
	m_investigate = nearestSeenCorpse(actor);
	m_investigate_arrived = false;
	const Actor *corpse = m_world->refEntity<Actor>(m_investigate);
	if(!corpse)
		return false;
	if(actor.stance() == Stance::prone)
		m_world->sendOrder(new ChangeStanceOrder(Stance::stand), m_entity_ref);
	// 0x51d839: controller vfunc 0x274 on the corpse's position
	return (canMoveTo(corpse->pos(), false) && sendMove(actor, corpse->pos(), false, false)) ||
		   areAdjacent(actor, *corpse);
}

// MiscInvestigate execute (0x51d910)
bool ActorBrain::executeInvestigate(Actor &actor, Actor *target, bool can_see) {
	// 0x5203c0 updated the target: a threat above 0.2 ends the investigation
	if(target && m_threat > ai_investigate_threat_stop) {
		m_world->sendOrder(new IdleOrder, m_entity_ref);
		return false;
	}
	if(actor.stance() != Stance::stand && actor.currentOrder() == OrderTypeId::idle) {
		m_world->sendOrder(new ChangeStanceOrder(Stance::stand), m_entity_ref);
		return true;
	}
	if(actor.currentOrder() != OrderTypeId::idle)
		return true;
	const Actor *corpse = m_world->refEntity<Actor>(m_investigate);
	if(!corpse)
		return false;
	float dist = distance(actor.boundingBox(), corpse->boundingBox()) / world_units_per_retail_tile;
	if(dist > m_weights.weight(AIDemeanour::misc_investigate) * ai_investigate_range_per_weight)
		return false;
	if(!m_investigate_arrived) {
		// arrival: the "Magiclow" animation (vfunc 0x368)
		m_world->sendOrder(new LookAtOrder(corpse->boundingBox().center(), Action::magic_low),
						   m_entity_ref);
		m_investigate_arrived = true;
		return true;
	}
	// then 10-tile walks from where the unit stands towards the corpse's last attacker
	float3 v = corpse->attackerDir();
	float len = length(v);
	if(len < 0.001f)
		return false;
	float3 dest = actor.pos() + v / len * (ai_investigate_step_tiles * world_units_per_retail_tile);
	if(!canMoveTo(dest, false) || !wanderMove(actor, dest, false, false))
		return false;
	return true;
}

// MiscTriggerAlarm start (0x51d490): the nearest alarm within 50 tiles (0x523d90) is used
bool ActorBrain::startAlarm(Actor &actor) {
	m_alarm = EntityRef();
	m_alarm_used = false;
	if(!SinglePlayerMode::activeInstance())
		return false;
	float best_dist = 50.0f * world_units_per_retail_tile;
	for(int n = 0; n < m_world->entityCount(); n++) {
		const Trigger *trigger = m_world->refEntity<Trigger>(n);
		if(!trigger || trigger->classId() != TriggerClassId::switch_zone ||
		   trigger->targetMap() != "Alarm")
			continue;
		float d = distance(actor.boundingBox(), trigger->boundingBox());
		if(d <= best_dist) {
			best_dist = d;
			m_alarm = trigger->ref();
		}
	}
	const Trigger *alarm = m_world->refEntity<Trigger>(m_alarm);
	if(!alarm)
		return false;
	if(actor.currentOrder() != OrderTypeId::idle)
		m_world->sendOrder(new IdleOrder, m_entity_ref);
	sendMove(actor, alarm->boundingBox().center(), true, false);
	return true;
}

// MiscTriggerAlarm execute (0x51d590): runs while the use action does
bool ActorBrain::executeAlarm(Actor &actor) {
	if(actor.currentOrder() != OrderTypeId::idle)
		return true;
	const Trigger *alarm = m_world->refEntity<Trigger>(m_alarm);
	auto *sp = SinglePlayerMode::activeInstance();
	if(alarm && sp && !m_alarm_used &&
	   distance(actor.boundingBox(), alarm->boundingBox()) <= 2.0f * world_units_per_retail_tile) {
		sp->triggerVM().useScriptObject(alarm->tag());
		m_alarm_used = true;
	}
	return false;
}

bool ActorBrain::executeDemeanour(Actor &actor, Actor *target, bool can_see, bool budgeted) {
	bool keep = true;
	switch(m_demeanour) {
	case AIDemeanour::move_flee:
		keep = executeFlee(actor, target, can_see, budgeted);
		break;
	case AIDemeanour::misc_trigger_alarm:
		keep = executeAlarm(actor);
		break;
	case AIDemeanour::misc_investigate:
		keep = executeInvestigate(actor, target, can_see);
		break;
	case AIDemeanour::move_wander:
		keep = executeWander(actor);
		break;
	default:
		return false;
	}
	if(!keep)
		finishDemeanour();
	return true;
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
	return same(inv.handItem(0)) || same(inv.handItem(1)) || same(inv.armour());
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
	if(m_sleeping) { // 0x51fb1e: a 3-tile sphere around a sleeping unit
		radius = ai_sleeping_sight_tiles * world_units_per_retail_tile;
		center = actor.pos();
	}
	bool looter = m_nature == AINature::looter;
	vector<ObjectRef> ents;
	m_world->findAll(ents, FBox(center - float3(radius, 30.0f, radius), center + float3(radius, 30.0f, radius)),
					 {Flags::actor, m_entity_ref});
	EntityRef best;
	float best_dist = inf;
	for(auto &ref : ents) {
		const Actor *corpse = m_world->refEntity<Actor>(ref);
		if(!corpse || !corpse->isDead())
			continue;
		if(looter && (corpse->inventory().empty() ||
					  !corpseHasLootItem(*corpse, actor.retailLootProto())))
			continue;
		// 0x52b520: a corpse already in the controller's list is not raised again
		if(!looter && controllerHasEvent(AIEvent::see_corpse, corpse->ref()))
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
		// 0x51ce54: controller vfunc 0x274 on the corpse's position
		if(!areAdjacent(actor, *corpse) && !canMoveTo(corpse->pos(), false)) {
			done();
			return false;
		}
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
		for(int hand = 0; hand < ActorInventory::num_hands; hand++)
			while(!cinv.handEmpty(hand) && cinv.unequipHand(hand) != -1)
				;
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

// 0x5e6790: relation of `self` towards `other` (-10..10): same retail player 10, else the
// one-way team alignment (0x505880); FreeFT-only factions: enemies -10, the same faction 10
int ActorBrain::relationTo(const Actor &self, const Actor &other) const {
	if(self.retailPlayer() >= 0 && self.retailPlayer() == other.retailPlayer())
		return 10;
	const auto &rel = m_world->factions();
	if(rel.isValid())
		if(auto t1 = rel.teamOf(self.factionId()), t2 = rel.teamOf(other.factionId()); t1 && t2)
			return rel.alignmentTowards(*t1, *t2);
	if(self.factionId() == other.factionId())
		return 10;
	return isEnemy(other.factionId()) ? -10 : 0;
}

// Weapon vfunc 0x6ac (+0xb91): the blast radius in tiles; FreeFT: the area impact's range
static float aiBlastRadiusTiles(const Weapon &weapon) {
	const auto &proto = weapon.proto();
	const ImpactProto *impact = proto.impact;
	if(proto.projectile.isValid() && proto.projectile->impact.isValid())
		impact = proto.projectile->impact;
	if(!impact || !isOneOf(impact->type, ImpactType::area, ImpactType::area_safe))
		return 0.0f;
	return impact->range / world_units_per_retail_tile;
}

// BaseAI 0x520ac0: every 2 s the unit checks its weapons against the target and picks the
// fire mode (eval = 0x521f90: flag 0x8000000 = cannot attack: not usable by the unit, or empty
// with no compatible ammo; byte 0 = hit chance)
bool ActorBrain::evaluateWeapons(Actor &actor, const Actor &target, bool budgeted) {
	if(now() - m_weapon_eval_time < ai_weapon_eval_seconds)
		return false;
	m_weapon_eval_time = now();
	auto *sp = SinglePlayerMode::activeInstance();
	const ActorInventory &inv = actor.inventory();
	auto spareAmmo = [&](const Weapon &w) {
		int entry = w.needAmmo() ? inv.findAmmo(w) : -1;
		return entry == -1 ? 0 : inv[entry].count;
	};
	auto usable = [&](int hand) {
		const Item &item = inv.handItem(hand);
		if(item.isDummy())
			return true; // natural weapon (punch)
		// a non-weapon in hand is left alone
		if(item.type() != ItemType::weapon)
			return true;
		// CanUseItem (vfunc 0x570): ST requirement, broken, the arm of that hand
		if(actor.retailCanUse(item, hand) != RetailUseReason::ok)
			return false;
		Weapon w(item);
		return !w.needAmmo() || inv.handAmmo(hand).count > 0 || spareAmmo(w) > 0;
	};
	auto rangeTiles = [&](const Weapon &w) {
		float r = 0.0f;
		for(auto mode : all<AttackMode>)
			if(w.attackModes() & mode)
				r = max(r, w.proto().maxRange(mode));
		return r / world_units_per_retail_tile;
	};
	auto send = [&](Order *order) {
		if(!budgeted || (sp && sp->consumeEnemyTurnAP(m_entity_ref, 2.0f)))
			m_world->sendOrder(order, m_entity_ref);
		else
			delete order;
		return true;
	};
	int active = inv.activeHand(), other = 1 - active;
	// A. a weapon in hand that cannot attack goes back to the backpack (vfunc 0x50c)
	if(!usable(active))
		return send(new UnequipItemOrder(ItemType::weapon, active));
	// B. hand swap (vfunc 0x53c). The other hand's attack item is 0x5581a0's: an empty Hand1
	// is the natural punch, an empty Hand2 the natural kick (e.g. the deathclaw gore); only a
	// unit without that natural weapon skips the step (retail bug A17 fixed: and a unit with a
	// weapon in the active hand, see aiOtherHandHasAttackItem)
	if(aiOtherHandHasAttackItem(!inv.handEmpty(other), other, inv.handIsKick(1),
								!inv.handEmpty(active) &&
									inv.handItem(active).type() == ItemType::weapon) &&
	   aiSwapsHands(true, usable(other), rangeTiles(inv.handWeapon(active)),
					rangeTiles(inv.handWeapon(other)), frand()))
		return send(EquipItemOrder::selectHand(other));
	// C. 0x5224c0: the backpack weapons, then the weapons lying around the unit (a cube of
	// +-r tiles, aiGroundWeaponRadiusTiles); the best hit chance wins. A ground weapon that wins
	// is picked up at once (actor vfunc 0x48c); a backpack one is equipped when it beats the
	// active weapon's hit chance.
	// Retail bug A12: 0x521f90 ranks by the byte hit chance (later items win the many ties);
	// fixed: the full hit chance (later ones still win exact ties).
	// Retail bug A11: the winner was equipped only if it reached farther than the active weapon,
	// so a better short-range weapon was never drawn; fixed: it is equipped when its hit chance
	// beats the active weapon's (an empty active hand, the natural attack, counts 0, which keeps
	// retail's "draw a weapon" for it).
	Weapon weapon = inv.weapon();
	int best = -1;
	float best_chance = 0.0f;
	EntityRef best_ground;
	auto consider = [&](const Item &item) {
		if(item.type() != ItemType::weapon ||
		   actor.retailCanUse(item, RetailUseParams::not_held) != RetailUseReason::ok)
			return false; // 0x521f90 -> CanUseItem (vfunc 0x570)
		Weapon w(item);
		if(w.needAmmo() && spareAmmo(w) == 0)
			return false; // 0x521f90 flag 0x8000000
		float chance = actor.estimateHitChance(w, &target) * 100.0f;
		if(chance < best_chance)
			return false;
		best_chance = chance;
		return true;
	};
	for(int n = 0; n < inv.size(); n++)
		if(consider(inv[n].item))
			best = n;
	{
		FBox box = actor.boundingBox();
		float3 size = box.size(), center = box.center();
		center.y = actor.pos().y;
		float r = aiGroundWeaponRadiusTiles(size.x, size.z) * world_units_per_retail_tile;
		vector<ObjectRef> items;
		m_world->findAll(items, FBox(center - float3(r), center + float3(r)), Flags::item);
		for(auto &ref : items)
			if(const ItemEntity *ground = m_world->refEntity<ItemEntity>(ref))
				if(consider(ground->item())) {
					best = -1;
					best_ground = ground->ref();
				}
	}
	if(best_ground)
		return send(new InteractOrder(best_ground, InteractionMode::pickup));
	if(best != -1) {
		bool natural = inv.handEmpty(active) || inv.handItem(active).type() != ItemType::weapon;
		float active_chance = natural ? 0.0f : actor.estimateHitChance(weapon, &target) * 100.0f;
		if(aiEquipsBackpackWeapon(best_chance, active_chance))
			return send(new EquipItemOrder(inv[best].item));
	}

	// D. Cyborg General (vfunc 0x13c): cycles the fire mode whenever its ammo total moved
	int total = inv.ammo().count + spareAmmo(weapon);
	if(actor.proto().id == "cyborg_general") {
		if(m_general_ammo == -1) {
			m_general_ammo = total;
			m_burst = false; // mode 0
		}
		float ra = frand(), rb = frand();
		if(std::abs(m_general_ammo - total) >= aiGeneralModeThreshold(ra, rb)) {
			m_burst = !m_burst && (weapon.attackModes() & AttackMode::burst);
			m_general_ammo = total;
			m_reposition = true; // +0x21a
		}
		return false;
	}
	// E. vfunc 0x6ec: the max-output mode (FreeFT: burst); fewer than 10 spare rounds (vfunc 0x6d4
	// stack): the fewest-rounds mode (0x6f0)
	m_burst = bool(weapon.attackModes() & AttackMode::burst);
	if(!m_burst)
		return false;
	if(spareAmmo(weapon) < 10) {
		m_burst = false;
		return false;
	}
	// 0x521865: a weapon with a blast radius (vfunc 0x6ac) is checked as "Radius"; otherwise
	// only Burst / Spray / Radial / Cone modes are checked, any other keeps the mode
	float blast = aiBlastRadiusTiles(weapon);
	const WeaponMode *wmode = weapon.proto().findMode(AttackMode::burst);
	if(blast <= 0.0f && wmode && wmode->spread == SpreadType::straight)
		return false;
	// Friendly-fire sum over the living units of the 0x526a30 area (sphere of range + 3 tiles
	// ahead of the unit; Radial: around it; Radius: the blast around the target), relation != 0:
	// relation * -0.1 * chance (aiFireChanceKind: 0x615e80 / 0x617b90 / 0x619610; units with
	// result flags set add nothing). Below 0: the fewest-rounds mode.
	float acc = 0.0f;
	for(Actor *e : actor.retailAiFireArea(weapon, AttackMode::burst, target, blast)) {
		int rel = relationTo(actor, *e);
		if(rel == 0)
			continue;
		int chance = actor.retailAiFireChance(weapon, AttackMode::burst, *e, target, blast > 0.0f);
		if(chance >= 0)
			acc += aiBurstFireTerm(rel, chance);
	}
	if(acc < 0.0f)
		m_burst = false; // vfunc 0x6f0
	return false;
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
		if(!own_faction && !entity->canSee(source))
			m_dodge_pending = true;
		if(!own_faction && ((src_actor && !src_actor->isDead()) || entity->canSee(source))) {
			m_target = source;
			m_last_time_visible = m_world->currentTime();
			m_took_damage_time = m_world->currentTime();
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

// 0x5206f0: alignment of the unit's team towards the candidate's (0x5e6790 -> 0x505880: the
// one-way matrix value, row = the unit's team; the same retail player is 10), the controller's
// threat-list value of the candidate, distance and the Kill Unit tag (+0x1b9). A candidate the
// unit's team does not dislike scores 0, even if the candidate's team is hostile to it (retail),
// unless it is a Kill Unit / Kill Player target (A7 / A8 fixed).
float ActorBrain::targetScore(const Actor &actor, const Actor &cand) const {
	bool kill_tag = isKillTarget(cand.ref());
	if(!kill_tag && !isEnemy(cand.factionId()))
		return 0.0f;
	int align = -10; // FreeFT-only enemy factions (no retail team)
	const auto &rel = m_world->factions();
	if(rel.isValid())
		if(auto t1 = rel.teamOf(factionId()), t2 = rel.teamOf(cand.factionId()); t1 && t2)
			align = rel.alignmentTowards(*t1, *t2);
	if(actor.retailPlayer() >= 0 && actor.retailPlayer() == cand.retailPlayer())
		align = 10;
	int events = 0;
	for(auto &rec : m_controller_events)
		if(rec.source == cand.ref() &&
		   isOneOf(rec.type, AIEvent::took_damage, AIEvent::see_target, AIEvent::hear_combat))
			events++;
	float dist = distance(actor.boundingBox(), cand.boundingBox()) / world_units_per_retail_tile;
	auto *sp = SinglePlayerMode::activeInstance();
	bool visible = const_cast<Actor &>(actor).canSee(cand.ref()) &&
				   !(sp && sp->sneakHidden(&actor, cand.ref()));
	return aiTargetScore(dist, align, aiThreatRecordValue(events), kill_tag, visible);
}

// 0x5203c0 -> 0x520620: the best scoring living candidate is the target, its score the unit's
// threat value (+0x205)
void ActorBrain::evaluateTarget(const Actor &actor) {
	for(int n = (int)m_known_enemies.size() - 1; n >= 0; n--)
		if(const Actor *a = m_world->refEntity<Actor>(m_known_enemies[n]); !a || a->isDying())
			m_known_enemies.erase(m_known_enemies.begin() + n);
	// +0x21b (set by a dodge, cleared when Attack starts; A9 fixed: no longer set from the
	// start): with 50 % and the Attack floor down the unit skips its current target and the
	// controller's nearest threat; the known enemies still set the threat value, but the target
	// is dropped
	bool full = !m_dodged || !aiTargetUpdateDropsTarget(true, frand(), attackFloor());
	vector<EntityRef> cands;
	if(full)
		cands = {m_target, nearestThreat(actor)};
	cands.insert(cands.end(), m_known_enemies.begin(), m_known_enemies.end());
	// A7 / A8 fixed: Kill Unit / Kill Player targets the unit sees are candidates even when they
	// are not hostile (FreeFT's perception lists only enemies)
	for(EntityRef ref : m_priority_targets)
		if(const_cast<Actor &>(actor).canSee(ref))
			cands.push_back(ref);
	for(EntityRef ref : m_kill_player_targets)
		if(const_cast<Actor &>(actor).canSee(ref))
			cands.push_back(ref);
	EntityRef best;
	float best_score = 0.0f;
	for(EntityRef ref : cands) {
		const Actor *cand = m_world->refEntity<Actor>(ref);
		if(!cand || cand->isDying() || cand == &actor)
			continue;
		float score = targetScore(actor, *cand);
		if(score > best_score) {
			best_score = score;
			best = ref;
		}
	}
	if(!full)
		best = EntityRef();
	// 0x5204d4..0x5205f0: after a full update with a threat value != 0, a target riding a vehicle
	// (entity +0x193) is replaced by the vehicle
	if(full && best_score != 0.0f)
		if(auto *sp = SinglePlayerMode::activeInstance())
			if(EntityRef vehicle = sp->vehicleTargetOf(best))
				best = vehicle;
	if(best != m_target)
		m_failed_orders = 0;
	m_target = best;
	m_threat = best_score;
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

	// Dormant actors take no turns (catalogue §5f.2). Deactivated ones (retail move state
	// "Deactivate") have no wake radius: only a trigger setting a new Player Move State wakes
	// them (BOS.exe 0x531850, TriggerVM). Burrowed actors wake when an enemy comes within the
	// measured radius (Actor::burrowedWakeNearby, FINDINGS R4.1) or are hit.
	if(actor && actor->isDormant()) {
		if(actor->dormancy() == Actor::Dormancy::deactivated)
			return;
		m_delay -= m_world->timeDelta();
		if(m_delay > 0.0f)
			return;
		m_delay = 0.5f;
		if(actor->burrowedWakeNearby() || m_target)
			actor->wakeUp();
		return;
	}

	SinglePlayerMode *sp = SinglePlayerMode::activeInstance();
	// Move state set by a trigger before the game was saved (the world is rebuilt from the map)
	if(actor && sp && !m_move_state_synced) {
		m_move_state_synced = true;
		if(const AIMoveState *ms = sp->triggerVM().aiMoveStateOf(*actor)) {
			m_move_type = ms->type;
			if(ms->type == "Waypoints")
				m_move_tag = ms->tag;
			if(!ms->zone.empty())
				m_working_zone = ms->zone;
			m_route_built = false;
		}
	}
	bool enemy_turn_budgeted = false;
	if(sp && factionId() != 0) {
		if(sp->isTurnBasedPlayerTurn()) {
			if(actor && m_reaction_armed)
				reactionFire(*actor); // 0x512b24 -> 0x518ec0
			return;
		}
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

	m_delay = 0.35f;
	if(enemy_turn_budgeted) {
		// fin24: BaseAI 0x5128f0 on the unit's TB / ITB turn: AP below 1, or AP unchanged
		// since the last think while idle (busy: up to 10 thinks), end the turn (0x513490);
		// a busy unit thinks again 0.33 s later, an idle one the next frame
		bool busy = entity->currentOrder() != OrderTypeId::idle || entity->hasPendingOrders();
		float ap = sp->enemyTurnAP(m_entity_ref);
		if(!sp->enemyTurnThink(m_entity_ref, busy)) {
			// 0x513490 arms reaction fire on every turn end when the unit kept AP (A1 fixed)
			m_reaction_ap = ap;
			m_reaction_armed =
				aiReactionFireArms(aiReactionFireReady(m_demeanour == AIDemeanour::count ? 0.0f :
																	   m_weights.weight(m_demeanour)),
								   m_reaction_ap);
			return;
		}
		m_delay = busy ? ai_tb_busy_think_seconds : 0.0f;
	}

	if(m_failed_orders >= 2)
		m_target = EntityRef();

	if(isOneOf(entity->currentOrder(), OrderTypeId::idle, OrderTypeId::track, OrderTypeId::move)) {
		if(sp && m_target) {
			const Actor *target_actor = m_world->refEntity<Actor>(m_target);
			if(target_actor && target_actor->factionId() != factionId()) {
				if(sp->sneakHidden(entity, m_target))
					m_target = EntityRef();
			}
		}

		{
			vector<EntityRef> enemies;
			// 0x51fb1e: a sleeping unit perceives only a 3-tile sphere around it
			float sight = m_sleeping ? ai_sleeping_sight_tiles * world_units_per_retail_tile : 100.0f;
			findActors(-1, float3(sight, 30, sight), enemies);

			bool had_target = bool(m_target);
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
				if(sp && sp->sneakHidden(entity, enemies[n]))
					continue;
				// perception: seen enemies join the unit's enemy list (+0x253)
				if(!isOneOf(enemies[n], m_known_enemies))
					m_known_enemies.push_back(enemies[n]);
			}
			if(actor)
				evaluateTarget(*actor);
			else if(!m_target && !m_known_enemies.empty())
				m_target = m_known_enemies.front();

			if(m_target && !had_target) {
				m_failed_orders = 0;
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
				if(sp->sneakHidden(entity, m_target))
					can_see = false;
			}
		}
		if(!can_see && m_target) {
			vector<EntityRef> alt_candidates;
			findActors(-1, float3(100, 30, 100), alt_candidates);
			if(sp) {
				vector<EntityRef> detectable;
				for(const EntityRef &cand : alt_candidates) {
					if(sp->sneakHidden(entity, cand))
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
		else if(m_world->currentTime() - m_last_time_visible > 5.0f) {
			for(int n = (int)m_known_enemies.size() - 1; n >= 0; n--)
				if(m_known_enemies[n] == m_target)
					m_known_enemies.erase(m_known_enemies.begin() + n);
			m_target = EntityRef();
		}

		if(actor) {
			const ActorInventory &inventory = actor->inventory();
			const Weapon &weapon = inventory.weapon();
			// 0x520ac0: weapon / fire-mode evaluation every 2 s
			if(Actor *target = m_world->refEntity<Actor>(m_target))
				if(evaluateWeapons(*actor, *target, enemy_turn_budgeted))
					return;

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
			// Retail raises seeCorpse from the perception pass (0x520065) for every nature
			// (Looters: corpses with the tagged item; others only while the top weight is
			// <= 0.5, 0x51ff2b)
			if(m_demeanour != AIDemeanour::misc_eat_corpse &&
			   (m_nature == AINature::looter || !(m_weights.topWeight() > 0.5f)))
				if(EntityRef corpse = findSeenCorpse(*actor)) {
					if(m_nature == AINature::looter)
						m_corpse = corpse;
					raiseEvent(AIEvent::see_corpse, corpse);
				}
			if(target && target->isDying())
				target = nullptr;
			// Retail BaseAI tick (0x51e520): the demeanour with the highest weight runs
			selectDemeanour(*actor, target, can_see, enemy_turn_budgeted);
			// Sleeping (BaseAI +0x1db, 0x512ec8): nothing happens until the top weight is above
			// 0.5; then the unit wakes up
			if(m_sleeping) {
				if(!(m_weights.topWeight() > 0.5f))
					return;
				m_sleeping = false;
			}
			// Turn-based (0x513024 -> 0x513490): top weight <= 0.5 and Move State priority < 7:
			// the unit ends its turn without acting
			if(enemy_turn_budgeted && aiPassesTurn(m_weights.topWeight(), m_move_priority)) {
				// 0x513490: the turn end arms reaction fire when the unit kept AP (A1 fixed).
				// BaseAI +0x201 (vfunc 0x2c0 = 0x514b00: > 0.5) is the running demeanour's
				// weight, stored when 0x51e520 picks it (aiReactionFireReady)
				m_reaction_ap = sp->enemyTurnAP(m_entity_ref);
				m_reaction_armed =
					aiReactionFireArms(aiReactionFireReady(m_demeanour == AIDemeanour::count ? 0.0f :
																	   m_weights.weight(m_demeanour)),
									   m_reaction_ap);
				sp->consumeEnemyTurnAP(m_entity_ref, sp->enemyTurnAP(m_entity_ref));
				return;
			}
			if(m_demeanour == AIDemeanour::misc_eat_corpse && executeEatCorpse(*actor))
				return;
			if(executeDemeanour(*actor, target, can_see, enemy_turn_budgeted))
				return;
			if(m_demeanour != AIDemeanour::attack) {
				// No demeanour could start: retail does nothing. FreeFT maps without retail AI
				// data keep FreeFT's random wander.
				if(actor->retailPlayer() < 0 && actor->currentOrder() == OrderTypeId::idle &&
				   !enemy_turn_budgeted)
					tryRandomMove();
				return;
			}
			// Hit by an unseen attacker (Attack start 0x519bf0 -> 0x518710): dodge
			if(m_dodge_pending && !can_see && !enemy_turn_budgeted &&
			   actor->currentOrder() == OrderTypeId::idle) {
				m_dodge_pending = false;
				if(dodge(*actor))
					return;
			}
			if(can_see)
				m_dodge_pending = false;
			executeAttack(*actor, target, can_see, enemy_turn_budgeted);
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

// BaseAI reaction fire 0x518ec0 (aiReactionFireStep)
void ActorBrain::reactionFire(Actor &actor) {
	if(actor.isDead() || actor.currentOrder() != OrderTypeId::idle)
		return;
	const ActorInventory &inv = actor.inventory();
	const Item &held = inv.handItem(inv.activeHand());
	bool is_weapon = !held.isDummy() && held.type() == ItemType::weapon;
	bool has_ammo = false;
	if(is_weapon) {
		Weapon w(held);
		const WeaponMode *wmode = w.proto().modes.empty() ? nullptr : &w.proto().modes.front();
		has_ammo = !w.needAmmo() || retailWeaponHasAmmo(true, wmode ? wmode->ammo_usage : 1,
														  inv.handAmmo(inv.activeHand()).count);
	}
	bool can_use = actor.retailCanAttackWith(false) == RetailUseReason::ok;
	Actor *target = m_world->refEntity<Actor>(m_target);
	bool target_ok = target && !target->isDead() && !target->isDying() &&
					 isEnemy(target->factionId()) && actor.canSee(target->ref(), false);
	int flags = target ? actor.retailAttackFlags(none, *target) : 0;
	switch(aiReactionFireStep(m_reaction_ap, is_weapon, has_ammo, can_use, target_ok, flags)) {
	case AiReactionFire::disarm:
		m_reaction_armed = false;
		break;
	case AiReactionFire::hold:
		break;
	case AiReactionFire::fire: {
		auto *sp = SinglePlayerMode::activeInstance();
		float cost = float(sp ? sp->weaponAPCost(&actor, AttackMode::single, 0) : 4);
		// the attack itself (0x54a980) is paid from the AP kept from the unit's turn
		if(m_reaction_ap < cost)
			break;
		m_world->sendOrder(new AttackOrder(Maybe<AttackMode>(), m_target), m_entity_ref);
		m_reaction_ap = max(0.0f, m_reaction_ap - cost);
		break;
	}
	}
}

// 0x51e7b0("MoveFlee"): bump(1.0) of MoveFlee. Retail bug A4: the seven callers (attack move
// 0x51520d, 0x5192e0 four times, Attack execute 0x519db0 / 0x519e3b) pass "Flee", which names
// no demeanour, so nothing happened and Attack just ended; fixed: they bump MoveFlee.
void ActorBrain::bumpFlee() {
	decayWeights();
	m_weights.bump(AIDemeanour::move_flee, 1.0f);
	m_weights.sort();
}

// BaseAI 0x5192e0: the attack failed with these check flags. Returns false when Attack should
// end (after a MoveFlee bump). T = ms since the unit's last tookDamage (controller 0x52df60,
// -1: none).
bool ActorBrain::corneredCheck(Actor &actor, int flags, bool budgeted) {
	if(flags == 0) {
		m_cornered = m_covered = false;
		return true;
	}
	double since = m_took_damage_time >= 0.0 ? now() - m_took_damage_time : -1.0;
	if(!m_cornered) {
		float max_hp = max(1.0f, float(actor.proto().actor->hit_points));
		float damage = 1.0f - float(actor.hitPoints()) / max_hp; // vfunc 0x300
		if(!aiCorneredStarts(m_move_repeats, m_reposition, damage, since, flags))
			return true;
		m_cornered = true;
		// 0x526550: a standing unit that can crouch (not a RobotScurry) crouches first
		if(actor.canChangeStance() && actor.stance() == Stance::stand &&
		   actor.currentOrder() == OrderTypeId::idle) {
			m_world->sendOrder(new ChangeStanceOrder(Stance::crouch), m_entity_ref);
			return true;
		}
	}
	m_cornered = true;
	evaluateTarget(actor); // 0x5203c0
	Actor *target = m_world->refEntity<Actor>(m_target);
	if(target && target->isDying())
		target = nullptr;
	switch(aiCorneredStep(target != nullptr, since)) {
	case AICornered::flee:
		bumpFlee(); // 0x51949a
		return false;
	case AICornered::calm:
		m_cornered = false; // 0x5194e0
		return true;
	case AICornered::go_on:
		break;
	}
	bool hostile = target && isEnemy(target->factionId()); // 0x5e31e0
	// 0x519549: line of fire (0x5173c0) to a hostile target: go prone (vfunc 0x390) unless prone
	if(hostile && actor.canSee(target->ref(), false) && actor.stance() != Stance::prone &&
	   actor.canChangeStance() && actor.currentOrder() == OrderTypeId::idle) {
		m_world->sendOrder(new ChangeStanceOrder(Stance::prone), m_entity_ref);
		return true;
	}
	// 0x51970b: not hostile and hurt more than 0.5 s ago: wait
	if(!hostile && since > 0.5)
		return true;
	if(m_covered) {
		bumpFlee(); // 0x519780
		return false;
	}
	// 0x519898: tall cover (mode 7) in a box of +-15 tiles around the unit, then walk there
	// (0x525b00 with 0.5 / 1.5)
	bool moved = false;
	if(target) {
		float s = 1.0f / world_units_per_retail_tile;
		float3 pos = actor.pos();
		float r = 15.0f * world_units_per_retail_tile;
		FBox box(float3(pos.x - r, pos.y, pos.z - r),
				 float3(pos.x + r, pos.y + 2.0f * world_units_per_retail_tile, pos.z + r));
		vector<ObjectRef> refs;
		m_world->findAll(refs, box, Flags::wall_tile | Flags::object_tile | Flags::colliding);
		vector<AICoverBox> boxes;
		for(auto &ref : refs) {
			FBox b = m_world->refBBox(ref);
			boxes.push_back({{b.min().x * s, b.min().y * s, b.min().z * s},
							 {b.max().x * s, b.max().y * s, b.max().z * s}});
			if(boxes.size() >= 256)
				break;
		}
		float3 upos = pos * s, tpos = target->pos() * s;
		float unit[3] = {upos.x, upos.y, upos.z}, tgt[3] = {tpos.x, tpos.y, tpos.z}, out[3];
		float size = actor.boundingBox().width() * s;
		if(aiPickCoverSpot(unit, size, tgt, AIAttackMove::cornered_cover, boxes.data(),
						   (int)boxes.size(), out)) {
			float3 spot = float3(out[0], out[1], out[2]) * world_units_per_retail_tile;
			moved = sendMove(actor, spot, true, budgeted) && m_move_repeats == 0;
		}
	}
	if(!moved) {
		bumpFlee(); // 0x5198f4 / 0x519960
		return false;
	}
	m_covered = true;
	return true;
}

// Attack execute (0x519d50)
void ActorBrain::executeAttack(Actor &actor, Actor *target, bool can_see, bool budgeted) {
	auto *sp = SinglePlayerMode::activeInstance();
	// 0x518c10: a "Flee" move state unit hurt past Aggression / 10 stops attacking (the
	// "Flee" bump it then makes names no demeanour: retail quirk, nothing happens)
	if(m_move_type == "Flee" &&
	   aiFleeAllowedByAggression(m_aggression, float(actor.hitPoints()),
								 max(1.0f, float(actor.proto().actor->hit_points)))) {
		bumpFlee(); // 0x519db0 (A4 fixed)
		finishDemeanour();
		return;
	}
	// 0x519de7: a cornered unit (+0x239) only runs 0x5192e0 (flags 1); 0 -> MoveFlee bump
	// (0x519e3b) and Attack ends
	if(m_cornered) {
		if(!corneredCheck(actor, 1, budgeted)) {
			bumpFlee();
			finishDemeanour();
		}
		return;
	}
	if(!target) {
		// No target: Attack keeps running (0.5) while the controller's floor holds
		m_target = EntityRef();
		if(!attackFloor())
			finishDemeanour();
		return;
	}
	m_move_delay = 5.0f;
	const Weapon &weapon = actor.inventory().weapon();
	// 0x51ad7e: hurt past half its HP, the unit uses its best healing item with 30 % (actor
	// vfunc 0x304 = 0x56e0e0: the items whose consumable effect is hitPoints)
	if(actor.currentOrder() == OrderTypeId::idle &&
	   aiAttackHeals(float(actor.hitPoints()), max(1.0f, float(actor.proto().actor->hit_points)),
					 frand())) {
		float cost = float(ap_cost::useConsumable());
		if((!budgeted || (sp && sp->enemyTurnAP(m_entity_ref) >= cost)) &&
		   actor.useStimpakFromInventory()) {
			if(budgeted)
				sp->consumeEnemyTurnAP(m_entity_ref, cost);
			return;
		}
	}
	// Hold-fire wait (+0x1f5)
	if(m_hold_fire_until >= 0.0 && now() < m_hold_fire_until)
		return;
	m_hold_fire_until = -1.0;

	if(weapon.hasRangedAttack()) {
		// fire mode left by the weapon evaluation (0x520ac0)
		auto mode = m_burst && (weapon.attackModes() & AttackMode::burst) ? AttackMode::burst :
																			  Maybe<AttackMode>();
		float dist = distance(actor.boundingBox(), target->boundingBox());
		float range = weapon.range(mode ? *mode : AttackMode::single);
		float chance = actor.estimateHitChance(weapon, target);
		// 0x51aeb4: a unit that dodged, has no line of fire and under 10 % to hit waits 1.5 s
		// (not with Tactic Advance)
		if(aiAttackHoldsFire(m_dodged, can_see, int(chance * 100.0f), m_tactic)) {
			m_reposition = false;
			m_hold_fire_until = now() + ai_hold_fire_seconds;
			return;
		}
		// 0x51a8b2: the attack check 0x6115f0 (0x610d20 flags; line of fire is `can_see`)
		int check_flags = actor.retailAttackFlags(mode, *target);
		auto move = aiAttackMoveFlags(m_tactic, range / world_units_per_retail_tile,
									  dist / world_units_per_retail_tile, check_flags, can_see,
									  int(chance * 100.0f), m_reposition, frand());
		if(move != AIAttackMove::fire && attackMove(actor, *target, move, range, budgeted)) {
			m_reposition = false;
			return;
		}
		// 0x51b0d5: the attack (vfunc 0x4a0) reports the attack check's flags. A unit that
		// dodged (+0x21b) and whose attack failed runs 0x5192e0 with them (Attack ends when it
		// returns 0); a clean attack clears the cornered state (0x5192e0 with 0)
		if(check_flags != 0 && m_dodged) {
			if(!corneredCheck(actor, check_flags, budgeted))
				finishDemeanour();
			return;
		}
		if(check_flags == 0)
			corneredCheck(actor, 0, budgeted);
		// Retail bug A13: retail sent the attack whatever the check said and it was refused;
		// fixed: only an attack the check clears (an AP shortfall alone waits) is sent
		if(can_see && chance > 0.3f && (check_flags & ~attack_bad_ap) == 0) {
			// Retail per-mode AP costs (catalogue row 15)
			float atk_cost = float(sp ? sp->weaponAPCost(&actor, mode ? *mode : AttackMode::single, 0) : 4);
			float single_cost = float(sp ? sp->weaponAPCost(&actor, AttackMode::single, 0) : 4);
			if(budgeted) {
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
			// 0x51ae2b: after every shot the unit wants to reposition with 80 %
			m_reposition = frand() < 0.8f;
		} else {
			sendBudgetedTrack(actor, *target, 10.0f, budgeted);
		}
		return;
	}
	// Short-range weapons (range < 5 tiles): mode 1, walk to the target and hit it
	FBox target_box = target->boundingBox();
	if(distance(actor.boundingBox(), target_box) <= 3.0f) {
		// Mode[0] of the active hand's attack item (0x5581a0: an empty Hand2 kicks, an empty
		// Hand1 punches); FreeFT's random 25 % kick with any hand is not retail
		Maybe<AttackMode> mode;
		auto cost_mode = actor.validateAttackMode(none);
		float melee_cost =
			float(sp ? sp->weaponAPCost(&actor, cost_mode ? *cost_mode : AttackMode::punch, 0) : 3);
		if(!budgeted || sp->consumeEnemyTurnAP(m_entity_ref, melee_cost))
			m_world->sendOrder(new AttackOrder(mode, m_target), m_entity_ref);
	} else {
		sendBudgetedTrack(actor, *target, 3.0f, budgeted);
	}
}

// Attack movement (0x515130 with the direction of 0x516310 and the cover search 0x515990)
bool ActorBrain::attackMove(Actor &actor, const Actor &target, AIAttackMove mode, float range,
							bool budgeted) {
	using M = AIAttackMove;
	// 0x5151d7: a target that is not alive (vfunc 0x480): MoveFlee bump (A4 fixed), no move
	if(target.isDead()) {
		bumpFlee();
		return false;
	}
	float dist_units = distance(actor.boundingBox(), target.boundingBox());
	float dist = dist_units / world_units_per_retail_tile;
	float range_tiles = range / world_units_per_retail_tile;
	// Out of range: approaching moves (and short-range weapons) walk to the target
	if(dist_units > range && (mode == M::approach || mode == M::advance_cover || range_tiles < 5.0f)) {
		sendBudgetedTrack(actor, target, 10.0f, budgeted);
		return true;
	}
	float step = aiAttackStepTiles(mode, dist);
	if(!(step > 0.0f))
		return false;
	float3 to_target = target.pos() - actor.pos();
	to_target.y = 0.0f;
	float len = length(to_target);
	if(len < 0.001f)
		return false;
	to_target /= len;
	float3 dir = to_target;
	if(mode == M::retreat || mode == M::back_off)
		dir = -to_target;
	else if(mode == M::flank || mode == M::flank_cover) {
		// 0x516310: the approach direction turned by 30 degrees to either side
		float ang = (rand() % 2 ? 1.0f : -1.0f) * 0.5235988f;
		float c = std::cos(ang), sn = std::sin(ang);
		dir = float3(to_target.x * c - to_target.z * sn, 0.0f, to_target.x * sn + to_target.z * c);
	}
	float3 dest = actor.pos() + dir * (step * world_units_per_retail_tile);
	// BaseAI "Use Cover" (+0x1d9): moves of units more than 10 tiles away end behind cover
	if(m_use_cover && dist > 10.0f) {
		float half = max(step - 2.0f, 1.0f) * world_units_per_retail_tile;
		FBox box(dest - float3(half, 0.0f, half), dest + float3(half, 30.0f, half));
		box = FBox(float3(box.min().x, actor.pos().y - 1.0f, box.min().z),
				   float3(box.max().x, actor.pos().y + 30.0f, box.max().z));
		vector<ObjectRef> refs;
		m_world->findAll(refs, box, Flags::wall_tile | Flags::object_tile | Flags::colliding);
		vector<AICoverBox> boxes;
		float s = 1.0f / world_units_per_retail_tile;
		for(auto &ref : refs) {
			FBox b = m_world->refBBox(ref);
			boxes.push_back({{b.min().x * s, b.min().y * s, b.min().z * s},
							 {b.max().x * s, b.max().y * s, b.max().z * s}});
			if(boxes.size() >= 256)
				break;
		}
		float3 upos = actor.pos() * s, tpos = target.pos() * s;
		float unit[3] = {upos.x, upos.y, upos.z}, tgt[3] = {tpos.x, tpos.y, tpos.z}, out[3];
		float size = actor.boundingBox().width() * s;
		if(aiPickCoverSpot(unit, size, tgt, mode, boxes.data(), (int)boxes.size(), out))
			dest = float3(out[0], out[1], out[2]) * world_units_per_retail_tile;
		else if(!isOneOf(mode, M::fire, M::approach, M::retreat))
			return false;
	}
	// 0x515830 / 0x51c004: controller vfunc 0x274 on the destination
	if(!canMoveTo(dest, false))
		return false;
	return sendMove(actor, dest, true, budgeted);
}

// Approach move (TrackOrder). fin24: during an enemy turn the steps are paid as they are taken
// (payMoveStep, 0x55ba20) and the walk stops where the AP run out; nothing is paid up front.
void ActorBrain::sendBudgetedTrack(const Actor &actor, const Actor &target, float min_dist,
								   bool budgeted) {
	if(budgeted) {
		auto *sp = SinglePlayerMode::activeInstance();
		if(!sp || !(sp->enemyTurnAP(m_entity_ref) > 0.0f))
			return;
	}
	m_world->sendOrder(new TrackOrder(m_target, min_dist, true), m_entity_ref);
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
