// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/inventory.h"
#include "game/orders.h"

namespace game {

class DropItemOrder : public OrderImpl<DropItemOrder, OrderTypeId::drop_item> {
  public:
	DropItemOrder(Item item, int count);
	DropItemOrder(MemoryStream &);

	void save(MemoryStream &) const;

	Item m_item;
	int m_count;
};

// Moves a backpack item into a hand (hand -1: the active one; ammo loads the hand's weapon,
// armour goes to the ARMOR slot). A dummy item with hand >= 0 makes that hand the active one
// (retail useHand / swapHands).
class EquipItemOrder : public OrderImpl<EquipItemOrder, OrderTypeId::equip_item> {
  public:
	EquipItemOrder(Item item, int hand = -1, int count = 1);
	EquipItemOrder(MemoryStream &);

	static EquipItemOrder *selectHand(int hand) { return new EquipItemOrder(Item(), hand, 0); }

	void save(MemoryStream &) const;

	Item m_item;
	int m_hand, m_count;
};

// Weapon: a hand's item goes back to the backpack (hand -1: the active one)
class UnequipItemOrder : public OrderImpl<UnequipItemOrder, OrderTypeId::unequip_item> {
  public:
	UnequipItemOrder(ItemType, int hand = -1);
	UnequipItemOrder(MemoryStream &);

	void save(MemoryStream &) const;

	ItemType m_item_type;
	int m_hand;
};

enum TransferMode : char {
	transfer_to,
	transfer_from,
};

class TransferItemOrder : public OrderImpl<TransferItemOrder, OrderTypeId::transfer_item> {
  public:
	TransferItemOrder(EntityRef target, TransferMode mode, Item item, int count);
	TransferItemOrder(MemoryStream &);

	void save(MemoryStream &) const;

	EntityRef m_target;
	TransferMode m_mode;
	Item m_item;
	int m_count;
};

}
