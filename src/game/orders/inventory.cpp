// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/orders/inventory.h"
#include "game/actor.h"
#include "game/container.h"

namespace game {

//TODO: split to separate files

DropItemOrder::DropItemOrder(Item item, int count) : m_item(item), m_count(count) {}

DropItemOrder::DropItemOrder(MemoryStream &sr) : OrderImpl(sr), m_item(sr) { sr >> m_count; }

void DropItemOrder::save(MemoryStream &sr) const {
	OrderImpl::save(sr);
	m_item.save(sr);
	sr << m_count;
}

bool Actor::handleOrder(DropItemOrder &order, EntityEvent event, const EntityEventParams &params) {
	int item_id = m_inventory.find(order.m_item);
	if(item_id == -1 || order.m_count <= 0)
		return false;

	if(event == EntityEvent::init_order) {
		animate(Action::pickup);
	}
	if(event == EntityEvent::pickup) {
		int count = min(order.m_count, m_inventory[item_id].count);
		m_inventory.remove(item_id, count);
		addNewEntity<ItemEntity>(pos(), order.m_item, count);
	}
	if(event == EntityEvent::anim_finished)
		order.finish();

	return true;
}

EquipItemOrder::EquipItemOrder(Item item, int hand, int count)
	: m_item(item), m_hand(hand), m_count(count) {}

EquipItemOrder::EquipItemOrder(MemoryStream &sr) : OrderImpl(sr), m_item(sr) {
	m_hand = decodeInt(sr);
	m_count = decodeInt(sr);
}

void EquipItemOrder::save(MemoryStream &sr) const {
	OrderImpl::save(sr);
	m_item.save(sr);
	encodeInt(sr, m_hand);
	encodeInt(sr, m_count);
}

bool Actor::handleOrder(EquipItemOrder &order, EntityEvent event, const EntityEventParams &params) {
	if(order.m_item.isDummy()) {
		// Hand selection (retail swapHands / useHand: no animation, no AP)
		if(event == EntityEvent::init_order && order.m_hand >= 0 &&
		   order.m_hand < ActorInventory::num_hands)
			m_inventory.setActiveHand(order.m_hand);
		return false;
	}

	ItemType item_type = order.m_item.type();
	int hand = order.m_hand >= 0 && order.m_hand < ActorInventory::num_hands ?
				   order.m_hand :
				   m_inventory.activeHand();

	if(item_type == ItemType::ammo) {
		if(event == EntityEvent::init_order) {
			int item_id = m_inventory.find(order.m_item);
			if(item_id == -1)
				return false;
			Weapon weapon = m_inventory.handWeapon(hand);
			auto loaded = m_inventory.handAmmo(hand);
			if(loaded.item == order.m_item && loaded.count >= weapon.maxAmmo())
				return false;
			int count = min(weapon.maxAmmo(), m_inventory[item_id].count);
			if(count && !m_inventory.equipHand(item_id, hand, count))
				return false;
			replicateSound(weapon.soundId(WeaponSoundType::reload), pos());
			animate(Action::magic);
		}
		if(event == EntityEvent::anim_finished)
			return false;
		return true;
	}

	int item_id = m_inventory.find(order.m_item);
	if(item_id == -1)
		return false;

	if(item_type == ItemType::armour && m_inventory.armour() == order.m_item)
		return false;
	if(item_type == ItemType::weapon && m_inventory.handItem(hand) == order.m_item &&
	   Weapon(order.m_item).maxAmmo() > 0)
		return false;

	if(item_type != ItemType::armour) {
		// Weapons and other items go into a hand at once
		if(event == EntityEvent::init_order)
			m_inventory.equipHand(item_id, hand, max(1, order.m_count));
		//TODO: maybe we should make sure that animation will be properly updated for a new weapon
		return false;
	}

	if(event == EntityEvent::init_order) {
		// Retail put-in-slot (Actor vfunc 0x4f8 = 0x5546b0): only the armour slot (2) runs
		// CanUseItem (0x570) first and refuses the item (body type, ST requirement, broken);
		// hand slots take any item, which then shows red in its bay and cannot be used
		if(retailCanUse(order.m_item, RetailUseParams::not_held) != RetailUseReason::ok)
			return false;
		//TODO: magic_hi animation when object to be picked up is high enough
		animate(Action::magic_low);
	}
	if(event == EntityEvent::anim_finished) {
		m_inventory.equip(item_id, 1);
		updateArmour();
		return false;
	}

	return true;
}

UnequipItemOrder::UnequipItemOrder(ItemType item_type, int hand)
	: m_item_type(item_type), m_hand(hand) {}

UnequipItemOrder::UnequipItemOrder(MemoryStream &sr) : OrderImpl(sr) {
	sr >> m_item_type;
	m_hand = decodeInt(sr);
}

void UnequipItemOrder::save(MemoryStream &sr) const {
	OrderImpl::save(sr);
	sr << m_item_type;
	encodeInt(sr, m_hand);
}

bool Actor::handleOrder(UnequipItemOrder &order, EntityEvent event,
						const EntityEventParams &params) {
	if(event == EntityEvent::init_order) {
		if(order.m_item_type == ItemType::weapon || order.m_item_type == ItemType::other) {
			int hand = order.m_hand >= 0 && order.m_hand < ActorInventory::num_hands ?
						   order.m_hand :
						   m_inventory.activeHand();
			m_inventory.unequipHand(hand);
			return false;
		}
		// TODO: play only half of the sound and then blend out?
		//	if(order.m_item_type == ItemType::ammo)
		//		replicateSound(m_inventory.weapon().soundId(WeaponSoundType::reload), pos());

		animate(order.m_item_type == ItemType::armour ? Action::magic_low : Action::magic);
	}
	if(event == EntityEvent::anim_finished) {
		if(m_inventory.unequip(order.m_item_type) != -1)
			if(order.m_item_type == ItemType::armour)
				updateArmour();
		return false;
	}

	return true;
}

TransferItemOrder::TransferItemOrder(EntityRef target, TransferMode mode, Item item, int count)
	: m_target(target), m_mode(mode), m_item(item), m_count(count) {}

TransferItemOrder::TransferItemOrder(MemoryStream &sr) : OrderImpl(sr), m_item(sr) {
	m_target.load(sr);
	sr >> m_mode >> m_count;
}

void TransferItemOrder::save(MemoryStream &sr) const {
	OrderImpl::save(sr);
	m_item.save(sr);
	m_target.save(sr);
	sr << m_mode << m_count;
}

bool Actor::handleOrder(TransferItemOrder &order, EntityEvent event,
						const EntityEventParams &params) {
	if(order.m_count <= 0)
		return false;

	if(event == EntityEvent::init_order) {
		Container *container = refEntity<Container>(order.m_target);

		if(container && areAdjacent(*this, *container)) {
			Inventory *src = &m_inventory, *dst = &container->inventory();
			if(order.m_mode == transfer_from)
				swap(src, dst);

			int src_id = src->find(order.m_item);

			if(src_id != -1) {
				int count = min((*src)[src_id].count, order.m_count);
				src->remove(src_id, count);
				dst->add(order.m_item, count);
			}
			container->replicate();
		}
		order.finish();
	}

	return true;
}

}
