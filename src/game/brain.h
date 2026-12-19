// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/combat_rules.h"
#include "game/orders.h"
#include "game/world.h"

namespace game {

class Actor;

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
	const Weapon findBestWeapon() const;

	Brain *clone() const override { return new ActorBrain(*this); }
	void onImpact(DamageType, float damage, const float3 &force, EntityRef source) override;
	void onFailed(OrderTypeId) override;
	void findActors(int faction_id, const float3 &range, vector<EntityRef> &out);
	void informBuddies(EntityRef enemy);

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
	// Kill Unit / Kill Player: these units are attacked first (whatever their team);
	// Aggression (retail 0..10, Controller +0x217): MoveFlee only once damage >= aggression/10
	// (retail gate) and the Attack floor timer (0x52d6b0). Starts at the unit's .mis Controller
	// value (default 10).
	void setPriorityTargets(vector<EntityRef> targets) { m_priority_targets = std::move(targets); }
	void setAggression(int level) { m_aggression = level; }
	int aggression() const { return m_aggression; }
	// "Player Priority - Move State" (Controller +0x1bd, .mis "Move Type Priority")
	void setMovePriority(int level) { m_move_priority = level; }
	int movePriority() const { return m_move_priority; }
	// "Player Priority - Communication" (Controller +0x21b, .mis "Communicate")
	void setCommunicate(int level) { m_communicate = level; }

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
	double m_last_threat_time = -1.0e9; // controller threat record (Attack floor)
	int m_move_priority = ai_default_move_priority, m_communicate = ai_default_communicate;
	bool attackFloor() const;
	void decayWeights();
	// BaseAI tick (0x51e520): picks the top demeanour; a new one must start (> 0) or is reset
	void selectDemeanour(Actor &actor, Actor *target, bool can_see);
	bool canStartDemeanour(AIDemeanour d, Actor &actor, Actor *target, bool can_see);
	// The running demeanour's execute function returned 0: reset its weight (0x51e76a)
	void finishDemeanour();
	float3 m_last_target_pos = float3(0, 0, 0);
	bool m_has_last_target_pos = false;
	bool executeDemeanour(Actor &actor, Actor *target, bool can_see, bool budgeted);
	// Retail seeCorpse (BOS.exe 0x520065..0x520305, in the AI perception 0x51fa40): a dead
	// unit inside the sight sphere (0x62f500: radius PE * 2.5 + 2 tiles, centred 0.4 radius
	// ahead of the unit). Returns the nearest one that carries the Looter's "Item Tag" item.
	EntityRef findSeenCorpse(const Actor &actor) const;
	// MiscEatCorpse (0x51cc20 / 0x51cf30): walk to the corpse, play Magiclow, then take all of
	// its items (actor vfunc 0x550 = 0x574290)
	bool executeEatCorpse(Actor &actor);
	EntityRef m_corpse;
	bool m_corpse_started = false;
	mutable string m_last_message;
	vector<EntityRef> m_priority_targets;
	int m_aggression = ai_default_aggression;
	EntityRef findPriorityTarget();
};

}
