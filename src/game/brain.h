// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/combat_rules.h"
#include "game/orders.h"
#include "game/world.h"

namespace game {

class Actor;
struct MapWaypoint;
// Retail bug A21 fix: the Waypoint Index of each record of a route (map order), with index-0
// records after the first given the indices that Next Waypoint Lists name but no record has
vector<int> routeIndices(const vector<const MapWaypoint *> &);

//TODO: better name
class Brain {
  public:
	Brain(World *world, EntityRef ref);
	virtual ~Brain() = default;

	virtual void think() = 0;
	virtual void onImpact(DamageType, float damage, const float3 &force, EntityRef source) {}
	virtual void onFailed(OrderTypeId) {}
	virtual Brain *clone() const = 0;
	virtual const string status() const { return string(); }

	ThinkingEntity *entity() const;
	Actor *actor() const;
	int factionId() const;

  protected:
	World *m_world;
	EntityRef m_entity_ref;
};

using PBrain = Dynamic<Brain>;

template <class TAI, class... Args>
void ThinkingEntity::attachAI(World *world, const Args &...args) {
	m_ai = new TAI(world, ref(), args...);
}

class ActorBrain : public Brain {
  protected:
	ActorBrain(World *world, EntityRef entity);
	friend class ThinkingEntity;

  public:
	void think() override;

	Brain *clone() const override { return new ActorBrain(*this); }
	void onImpact(DamageType, float damage, const float3 &force, EntityRef source) override;
	void onFailed(OrderTypeId) override;
	void findActors(int faction_id, const float3 &range, vector<EntityRef> &out);

	const string status() const override;

	const float3 findClosePos(float range) const;
	void sendBudgetedTrack(const Actor &actor, const Actor &target, float min_dist, bool budgeted);
	void tryRandomMove();

	enum class Mode {
		idle,
		attacking_melee,
		attacking_ranged,
	};

	EntityRef target() const { return m_target; }
	AINature nature() const { return m_nature; }
	void setNature(AINature n) { m_nature = n; }
	void setEnemyFactions(const vector<int> &);
	bool isEnemy(int faction_id) const;

	// Retail trigger AI priorities (catalogue §5g "Player Priority - *"):
	// Kill Unit (Controller +0x1b9): + 10 to the target score of these units (0x5206f0). Retail
	// bug A8: only hostile units scored at all, so Kill Unit on a non-hostile unit did nothing;
	// fixed: a tagged unit scores (and is a target candidate once seen) whatever its alignment.
	// Kill Player: the same for every unit of the named player (retail bug A7: retail only set
	// the Aggression, 0x528330).
	// Aggression (retail 0..10, Controller +0x217): MoveFlee only once damage >= aggression/10
	// (retail gate) and the Attack floor timer (0x52d6b0). Starts at the unit's .mis Controller
	// value (default 10).
	void setPriorityTargets(vector<EntityRef> targets) { m_priority_targets = std::move(targets); }
	void setKillPlayerTargets(vector<EntityRef> targets) {
		m_kill_player_targets = std::move(targets);
	}
	bool isKillTarget(EntityRef ref) const {
		return isOneOf(ref, m_priority_targets) || isOneOf(ref, m_kill_player_targets);
	}
	void setAggression(int level) { m_aggression = level; }
	int aggression() const { return m_aggression; }
	// "Player Priority - Move State" (Controller +0x1bd, .mis "Move Type Priority")
	void setMovePriority(int level) { m_move_priority = level; }
	int movePriority() const { return m_move_priority; }
	// "Player Priority - Communication" (Controller +0x21b, .mis "Communicate")
	void setCommunicate(int level) { m_communicate = level; }
	// "Player Move State - *": the player's Controller Type (and Move Target Tag) changed; the
	// unit is reset as by 0x531850 (stored destination = its position, waypoint index -1)
	// zone: the Working Zone set by Stationary / Perimeter / Flee (empty: unchanged)
	void setMoveState(const string &type, const string &tag, const string &zone = "");
	const string &workingZone() const { return m_working_zone; }
	const string &moveType() const { return m_move_type; }
	// Destination stored on the unit (actor vfunc 0x634, +0x107a): Stationary home spot or the
	// current waypoint; Group Move followers line up behind their leader's one
	const float3 &wanderDest() const { return m_home_pos; }
	int waypointIndex() const { return m_wp_index; }
	// The positions of the Controller's waypoint records (Waypoints / RandomWaypoints)
	vector<float3> routePositions() {
		buildRoute();
		vector<float3> out;
		for(auto &node : m_route)
			out.push_back(node.pos);
		return out;
	}
	// BaseAI threat value (+0x205): score of the current target (0x5203c0)
	float threatValue() const { return m_threat; }

	// Retail AI event (BaseAI vfunc 0x27c, 0x51e1d0) delivered to this unit: decays and bumps the
	// demeanour weights; the source joins the unit's enemies (0x51e368: 80 %)
	void receiveEvent(AIEvent event, EntityRef source, bool own = false);
	// Raises an event on this unit and passes it to the units of its player as the retail
	// Controller does (0x52a740 -> 0x531e20, by Communicate)
	void raiseEvent(AIEvent event, EntityRef source);
	// Unit was shot at and missed (BOS.exe 0x613b6b: actor vfunc 0x4ac -> hearCombat)
	void onShotAt(EntityRef shooter) { raiseEvent(AIEvent::hear_combat, shooter); }
	const AIDemeanourWeights &demeanourWeights() const { return m_weights; }
	AIDemeanour demeanour() const { return m_demeanour; }
	// BaseAI +0x1db (vfunc 0x29c): the unit is asleep / unaware until it wakes
	bool isSleeping() const { return m_sleeping; }

  protected:
	Mode m_mode;
	EntityRef m_target;
	float m_last_time_visible;
	float m_last_damage_time = -100.0f;
	float m_delay;
	float m_move_delay;
	int m_failed_orders, m_faction_id;
	vector<int> m_enemy_factions;
	// Retail aitable.txt behaviour: nature and the demeanour picked on the last event.
	AINature m_nature = AINature::def;
	AIDemeanour m_demeanour = AIDemeanour::count; // the running (top) demeanour
	float m_demeanour_time = 0.0f;
	AIDemeanourWeights m_weights;
	double m_weights_time = -1.0;		  // last decay
	// Copy of the retail Controller's event list (0x52a740 records every event raised by a unit
	// of the player, except seeTrap). Each unit of the player keeps the same records. Used by the
	// Attack floor (0x52e270 / 0x52d6b0), MoveFlee (nearest threat 0x52d050, time since the last
	// threat 0x52df60) and MiscInvestigate (nearest seeCorpse source 0x52d400).
	struct ControllerEvent {
		AIEvent type;
		EntityRef source;
		double time;
	};
	vector<ControllerEvent> m_controller_events;
	void recordControllerEvent(AIEvent, EntityRef source);
	bool controllerHasEvent(AIEvent, EntityRef source) const;
	// Latest tookDamage / seeTarget / hearCombat record of a living hostile source (0x531c30
	// threat list); false if none
	bool lastThreatTime(double &time) const;
	EntityRef nearestThreat(const Actor &actor) const;
	EntityRef nearestSeenCorpse(const Actor &actor) const;

	// Retail BaseAI fields (.mis BaseAI attached to the unit) and Controller move fields
	AITactic m_tactic = AITactic::hold;
	bool m_use_cover = true, m_use_sneak = false, m_sleeping = false;
	int m_mobility = 10;
	string m_move_type = "Stationary";
	float3 m_home_pos = float3(0, 0, 0); // Stationary home (actor vfunc 0x634)
	double m_wander_wait_until = -1.0;	  // BaseAI +0x1f9 (-1: not waiting)
	bool m_reposition = false;			  // BaseAI +0x21a: move before the next shot
	bool m_dodge_pending = false;		  // hit by an unseen attacker (0x519bf0 -> 0x518710)
	EntityRef m_investigate;			  // BaseAI +0x1e9
	bool m_investigate_arrived = false;	  // BaseAI +0x228
	EntityRef m_alarm;					  // the alarm used by MiscTriggerAlarm
	bool m_alarm_used = false;
	// Controller move fields: Move Target Tag (+0x1b5), Group Move (+0x1c1), Rand Move (+0x1c2)
	string m_move_tag;
	bool m_group_move = false, m_rand_move = false;
	// Working Zone (+0x1c3 box, +0x1e7 name; "Anywhere" = the whole map) and Never Leave Zone
	// (+0x263)
	string m_working_zone = "Anywhere";
	bool m_never_leave_zone = false;
	// The Working Zone's box (0x500230: the map zone of that name); false for "Anywhere" or an
	// unknown name (whole map)
	bool workingZoneBox(FBox &box) const;
	// Controller vfunc 0x274 (0x52b920): Stationary + Move Type Priority > 8 never moves; Never
	// Leave Zone keeps destinations inside the Working Zone (unless ignore_zone: MoveFlee)
	bool canMoveTo(const float3 &dest, bool ignore_zone) const;
	bool m_move_state_synced = false; // trigger-set move state looked up (after a load)
	float m_home_angle = 0.0f;		   // Stationary record direction (controller vfunc 0x268)
	int m_wp_index = -1;			   // actor vfunc 0x618 / 0x630 (+0x1076)
	// The Controller's waypoint records (+0x22f, 0x2c bytes each): the WayPoints tagged with
	// Move Target Tag, by Waypoint Index (setup 0x52ebf0); Follow: one record (0x5324b0)
	struct RouteNode {
		float3 pos;
		vector<int> next; // record indices
		float pause = 0.0f;
		string action;
		bool repeat = false, use_dir = false;
		float angle = 0.0f;
	};
	vector<RouteNode> m_route;
	string m_route_tag;
	bool m_route_built = false;
	void buildRoute();
	// 0x531850: stored destination = own position, waypoint index -1
	void resetWander(const Actor &actor);
	// Controller vfunc 0x248 (0x52bc40): wander destination and weight (0: stay)
	float controllerDest(const Actor &actor, float3 &dest);
	// 0x5322d0 / 0x533020: arrival radius (retail tiles) at the current route record
	float routeArrivalRadius() const;
	// 0x5243c0: the waypoint's facing (first) and Action
	void waypointAction(Actor &actor, bool first);
	bool wanderMove(const Actor &actor, const float3 &dest, bool run, bool budgeted);
	// Retail target choice (0x5203c0): candidates are the current target, the controller's
	// nearest threat and the unit's known enemies (+0x253)
	vector<EntityRef> m_known_enemies;
	float m_threat = 0.0f; // BaseAI +0x205
	void evaluateTarget(const Actor &actor);
	float targetScore(const Actor &actor, const Actor &cand) const;
	// BaseAI 0x520ac0: weapon / fire-mode evaluation every 2 s (+0x235); true if it sent an
	// order. m_burst: the fire mode it left selected (vfunc 0x6ec max-output / 0x6f0 fewest
	// rounds); m_general_ammo: +0x23b (-1: unset)
	bool evaluateWeapons(Actor &actor, const Actor &target, bool budgeted);
	int relationTo(const Actor &self, const Actor &other) const;
	double m_weapon_eval_time = -100.0;
	bool m_burst = true;
	int m_general_ammo = -1;
	// BaseAI +0x21b: set by a dodge (0x518a03), cleared when Attack starts (0x519c45); read by
	// the hold-fire gate (0x51aeb4) and the target update (0x5203c0). Retail bug A9: the
	// constructor sets it to 1, so units that never dodged dropped their target half the time;
	// fixed: it starts clear (a unit that has not dodged has nothing to re-think)
	bool m_dodged = false;
	double m_hold_fire_until = -1.0; // BaseAI +0x1f5 (Attack hold-fire wait)
	// BaseAI 0x5192e0 (a unit that cannot attack its target): +0x239 cornered (events are
	// ignored while set, 0x51e1dd; MoveFlee skips its gate, 0x51b2c9), +0x23a went to cover.
	// Cleared by Attack start (0x519c51) and MoveWander start (0x51c1c0).
	bool m_cornered = false, m_covered = false;
	// Move helper 0x525b00: the last 1 (running demeanour weight <= 0.5) or 4 moves (unit
	// position, destination, run); +0x22d = how many of them equal the new move
	struct MoveRecord {
		float3 from, to;
		bool run;
	};
	vector<MoveRecord> m_move_history;
	int m_move_repeats = 0;
	double m_took_damage_time = -1.0; // the unit's latest tookDamage (controller 0x52df60)
	// 0x51e7b0 with "MoveFlee": bump(1.0) (retail bug A4: retail passed "Flee", no such name)
	void bumpFlee();
	// 0x5192e0 with the attack check's flags; false: Attack ends (MoveFlee was bumped)
	bool corneredCheck(Actor &actor, int flags, bool budgeted);

	// Demeanour start (> 0: runs) and execute (false: finished, weight reset) bodies
	float startDemeanour(AIDemeanour d, Actor &actor, Actor *target, bool can_see, bool budgeted);
	bool startFlee(Actor &actor, bool budgeted);
	bool executeFlee(Actor &actor, Actor *target, bool can_see, bool budgeted);
	float startWander(Actor &actor, bool budgeted);
	bool executeWander(Actor &actor);
	bool startInvestigate(Actor &actor);
	bool executeInvestigate(Actor &actor, Actor *target, bool can_see);
	bool startAlarm(Actor &actor);
	bool executeAlarm(Actor &actor);
	void executeAttack(Actor &actor, Actor *target, bool can_see, bool budgeted);
	// BaseAI reaction fire (0x513490 arms, 0x518ec0 fires while it is not the unit's turn):
	// armed flag (actor +0xfe8) and the AP it kept from its turn
	bool m_reaction_armed = false;
	float m_reaction_ap = 0.0f;
	void reactionFire(Actor &actor);
	// Attack movement 0x515130: true when a move was started
	bool attackMove(Actor &actor, const Actor &target, AIAttackMove mode, float range_tiles,
					bool budgeted);
	bool dodge(Actor &actor);
	bool sendMove(const Actor &actor, const float3 &dest, bool run, bool budgeted);
	double now() const { return m_world->currentTime(); }
	int m_move_priority = ai_default_move_priority, m_communicate = ai_default_communicate;
	bool attackFloor() const;
	void decayWeights();
	// BaseAI tick (0x51e520): picks the top demeanour; a new one must start (> 0) or is reset
	void selectDemeanour(Actor &actor, Actor *target, bool can_see, bool budgeted);
	// The running demeanour's execute function returned 0: reset its weight (0x51e76a)
	void finishDemeanour();
	float3 m_last_target_pos = float3(0, 0, 0);
	bool m_has_last_target_pos = false;
	bool executeDemeanour(Actor &actor, Actor *target, bool can_see, bool budgeted);
	// Retail seeCorpse (BOS.exe 0x520065..0x520305, in the AI perception 0x51fa40): a dead
	// unit inside the sight sphere (0x62f500: radius PE * 2.5 + 2 tiles, centred 0.4 radius
	// ahead of the unit; a sleeping unit: 3 tiles around it). For a Looter it must carry the
	// Looter's "Item Tag" item; other natures see every corpse whose seeCorpse is not yet in
	// the controller's event list (0x52b520). Returns the nearest one.
	EntityRef findSeenCorpse(const Actor &actor) const;
	// MiscEatCorpse (0x51cc20 / 0x51cf30): walk to the corpse, play Magiclow, then take all of
	// its items (actor vfunc 0x550 = 0x574290)
	bool executeEatCorpse(Actor &actor);
	EntityRef m_corpse;
	bool m_corpse_started = false;
	mutable string m_last_message;
	vector<EntityRef> m_priority_targets, m_kill_player_targets;
	int m_aggression = ai_default_aggression;
};

}
