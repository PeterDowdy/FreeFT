// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/entity.h"

namespace game {

class IdleOrder;
class LookAtOrder;
class MoveOrder;
class TrackOrder;
class AttackOrder;
class ChangeStanceOrder;
class InteractOrder;
class DropItemOrder;
class EquipItemOrder;
class UnequipItemOrder;
class TransferItemOrder;
class GetHitOrder;
class DieOrder;

class Brain;
using PBrain = Dynamic<Brain>;

DEFINE_ENUM(EntityEvent, init_order, think, anim_finished, next_frame, sound, step, pickup, fire,
			hit, impact);

struct EntityEventParams {
	int3 fire_offset;
	bool step_is_left;
};

// TODO: check for exception safety everywhere, where Entity* is used
class ThinkingEntity : public Entity {
  public:
	ThinkingEntity(const Sprite &sprite);
	ThinkingEntity(const Sprite &sprite, CXmlNode);
	ThinkingEntity(const Sprite &sprite, MemoryStream &);
	ThinkingEntity(const ThinkingEntity &);
	~ThinkingEntity();

	XmlNode save(XmlNode parent) const override;
	void save(MemoryStream &) const override;

	template <class TAI, class... Args> void attachAI(World *world, const Args &...args);
	void detachAI();
	// Called before a new current order gets its init_order event
	virtual void onOrderStart() {}
	Brain *AI() const;

	bool setOrder(Order *order, bool force = false);
	virtual bool setOrder(POrder &&, bool force = false);

	//TODO: move shooting functions to separate class?
	virtual const FBox shootingBox(const Weapon &weapon) const;
	virtual float accuracy(const Weapon &weapon) const;
	float inaccuracy(const Weapon &weapon) const;

	Segment3F computeBestShootingRay(const FBox &bbox, const Weapon &weapon);
	float estimateHitChance(const Weapon &weapon, const FBox &bbox);

	Maybe<OrderTypeId> currentOrder() const;
	bool hasPendingOrders() const { return !m_following_orders.empty(); }
	// fin25: type of the first order waiting to start, if any
	Maybe<OrderTypeId> pendingOrderType() const;

	virtual bool canSee(EntityRef ref, bool simple_test = false) = 0;

	virtual bool isDying() const = 0;
	virtual bool isDead() const = 0;
	virtual int factionId() const { return -1; }
	virtual void setFactionId(int) {}

	// Retail Player index and Team of converted maps (catalogue §5f.2 / §5g.2); -1 if none.
	// Kept for friendly (faction 0) actors too, so that "Set Team Alignment Matrix" and
	// "Change Team" can re-sign them later (World::setTeamAlignment / World::setRetailTeam).
	int retailPlayer() const { return m_retail_player; }
	int retailTeam() const { return m_retail_team; }
	void setRetailPlayer(int player) { m_retail_player = player; }
	void setRetailTeam(int team) { m_retail_team = team; }

  protected:
	void think() override;
	void nextFrame() override;

	void onFireEvent(const int3 &projectile_offset) override;
	void onHitEvent() override;
	void onSoundEvent() override;
	void onStepEvent(bool left_foot) override;
	void onPickupEvent() override;

	void onAnimFinished() override;
	void onImpact(DamageType, float damage, const float3 &force, EntityRef source) override;

	void handleOrder(EntityEvent, const EntityEventParams &params = EntityEventParams{});
	bool failOrder() const;
	// fin26: true while the first waiting order may not start yet (Actor: the retail command
	// reaction delay, +0x104b); the unit idles when its current order ends meanwhile
	virtual bool holdsFollowingOrders() const { return false; }

	POrder m_order;
	vector<POrder> m_following_orders;
	PBrain m_ai;

	int m_retail_player = -1, m_retail_team = -1;

	vector<float3> m_aiming_points;
	vector<float3> m_aiming_lines;

  private:
	typedef bool (ThinkingEntity::*HandleFunc)(Order *, EntityEvent, const EntityEventParams &);

	template <class TOrder>
	bool handleOrderWrapper(Order *order, EntityEvent event, const EntityEventParams &params);

	virtual bool handleOrder(IdleOrder &, EntityEvent, const EntityEventParams &) = 0;
	virtual bool handleOrder(LookAtOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(MoveOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(TrackOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(AttackOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(ChangeStanceOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(InteractOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(DropItemOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(EquipItemOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(UnequipItemOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(TransferItemOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(GetHitOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
	virtual bool handleOrder(DieOrder &, EntityEvent, const EntityEventParams &) {
		return failOrder();
	}
};

}
