// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "base.h"
#include "game/ammo.h"
#include "game/armour.h"
#include "game/item.h"
#include "game/weapon.h"

namespace game {

class Inventory {
  public:
	Inventory() = default;
	Inventory(CXmlNode);

	//TODO: remove this limit
	static constexpr int max_entries = 1024;

	void save(XmlNode) const;

	struct Entry {
		float weight() const { return item.weight() * float(count); }

		Item item;
		int count;
	};

	int add(const Item &item, int count);
	int find(const Item &item) const;
	void remove(int entry_id, int count);
	float weight() const;

	bool isValidId(int id) const { return id >= 0 && id < size(); }
	bool empty() const { return m_entries.empty(); }

	int size() const { return (int)m_entries.size(); }
	const Entry &operator[](int idx) const { return m_entries[idx]; }

	void save(MemoryStream &) const;
	void load(MemoryStream &);

  protected:
	vector<Entry> m_entries;
};

// Retail actor slots (BOS Actor "Hand1" / "Hand2" / "Armour"): two hands, each holding an item
// stack of any kind (weapon, grenades, kit, stimpaks, book, ...), and one of them active (the one
// that attacks; U / swapHands toggles it). Hand items are not part of the backpack list.
class ActorInventory : public Inventory {
  public:
	static constexpr int num_hands = 2;

	ActorInventory();
	ActorInventory(CXmlNode);

	void save(XmlNode) const;

	// Weapon / other item -> active hand, armour -> ARMOR slot, ammo -> loaded into the active
	// hand's weapon
	bool equip(int id, int count = 1);
	// Moves `count` items of a backpack entry into a hand; what the hand held goes back to the
	// backpack (the same item is added to the hand's stack)
	bool equipHand(int id, int hand, int count = 1);
	bool isEquipped(ItemType);
	// Weapon: active hand to the backpack (its ammo stays loaded); ammo: unloads the active
	// hand's weapon; returns the backpack entry
	int unequip(ItemType);
	int unequipHand(int hand);
	bool empty() const;
	float weight() const;

	int findAmmo(const Weapon &weapon) const;

	const Weapon &dummyWeapon() const { return m_dummy_weapon; }
	void setDummyWeapon(Weapon);
	// Retail 0x5581a0: an empty Hand1 attacks with the natural punch (actor+0xf9e), an empty
	// Hand2 with the natural kick (+0xfa6). none: no kick proto (Hand2 punches too).
	void setKickWeapon(Maybe<Weapon>);
	// The hand's attack is the natural kick (Hand2 empty and a kick proto is set)
	bool handIsKick(int hand) const;

	int activeHand() const { return m_active_hand; }
	void setActiveHand(int hand);
	const Item &handItem(int hand) const { return m_hands[hand].item; }
	int handCount(int hand) const { return m_hands[hand].count; }
	bool handEmpty(int hand) const { return m_hands[hand].item.isDummy(); }
	// Weapon in the hand (no weapon: the natural punch; empty Hand2: the natural kick)
	Weapon handWeapon(int hand) const;
	// Takes items from a hand stack (thrown weapon, used kit); an emptied hand is refilled from
	// an identical backpack stack (retail: "auto-refills the hand from the inventory stack")
	void consumeHand(int hand, int count = 1);
	// Replaces the item in a hand stack (e.g. a kit with fewer uses left); the rest of the stack
	// goes back to the backpack
	void replaceHandItem(int hand, const Item &item);
	// Hand holding an item of this proto with a SkillConsumable skill (firstAid, doctor, repair),
	// the active hand first; -1 if none
	int findSkillToolHand(Str skill) const;

	// Active hand
	Weapon weapon() const { return handWeapon(m_active_hand); }
	Weapon secondaryWeapon() const;
	const Armour &armour() const { return m_armour; }
	Entry ammo() const { return handAmmo(m_active_hand); }
	Entry secondaryAmmo() const { return handAmmo(1 - m_active_hand); }
	Entry handAmmo(int hand) const;
	// Toggles the active hand (retail swapHands); false if the other hand is empty
	bool swapWeapons();
	bool useAmmo(int count);
	// Removes retail non-lootable (innate) items, e.g. when their owner dies.
	void removeUnlootable();

	void save(MemoryStream &) const;
	void load(MemoryStream &);

  protected:
	Entry m_hands[num_hands];
	int m_active_hand = 0;
	Weapon m_dummy_weapon;
	Maybe<Weapon> m_kick_weapon;
	Armour m_armour;
};

}
