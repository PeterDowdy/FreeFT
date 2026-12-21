// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/inventory.h"
#include <cstdio>

namespace game {

Inventory::Inventory(CXmlNode node) {
	if(!node)
		return;

	auto child = node.child("item");

	while(child) {
		Entry new_entry;
		new_entry.item = Item(ProtoIndex(child));
		new_entry.item.loadState(child);
		if(auto count_attrib = child.tryAttrib("count"))
			new_entry.count = fromString<int>(count_attrib);
		else
			new_entry.count = 1;
		m_entries.push_back(new_entry);
		child = child.sibling("item");
	}
}

void Inventory::save(XmlNode node) const {
	for(int n = 0; n < (int)m_entries.size(); n++) {
		auto item_node = node.addChild("item");
		m_entries[n].item.index().save(item_node);
		m_entries[n].item.saveState(item_node);
		if(m_entries[n].count != 1)
			item_node.addAttrib("count", m_entries[n].count);
	}
}

int Inventory::find(const Item &item) const {
	for(int n = 0; n < size(); n++)
		if(m_entries[n].item == item)
			return n;
	return -1;
}

int Inventory::add(const Item &item, int count) {
	DASSERT(count >= 0);
	DASSERT(!item.isDummy());

	if(!count)
		return -1;

	int entry_id = find(item);
	if(entry_id != -1) {
		m_entries[entry_id].count += count;
		return entry_id;
	}

	if(size() == max_entries)
		return -1;

	m_entries.emplace_back(Entry{item, count});
	return size() - 1;
}

void Inventory::remove(int entry_id, int count) {
	DASSERT(entry_id >= 0 && entry_id < size());

	Entry &entry = m_entries[entry_id];
	DASSERT(count >= 0 && count <= entry.count);

	entry.count -= count;
	if(entry.count <= 0) {
		std::swap(m_entries[entry_id], m_entries.back());
		m_entries.pop_back();
	}
}

float Inventory::weight() const {
	double sum = 0.0;
	for(int n = 0; n < size(); n++)
		sum += m_entries[n].weight();
	return float(sum);
}

void Inventory::save(MemoryStream &sr) const {
	encodeInt(sr, size());
	for(int n = 0; n < size(); n++) {
		encodeInt(sr, m_entries[n].count);
		m_entries[n].item.save(sr);
	}
}

void Inventory::load(MemoryStream &sr) {
	int count = decodeInt(sr);
	ASSERT(count >= 0 && count <= max_entries);

	m_entries.clear();
	for(int n = 0; n < count; n++) {
		int icount = decodeInt(sr);
		ASSERT(icount > 0);

		Item item(sr);
		m_entries.emplace_back(Entry{item, icount});
	}
}

namespace {
	// Guns hold one item per hand; grenades, spears, kits, stimpaks, books... stack
	bool singleInHand(const Item &item) {
		return item.type() == ItemType::weapon && Weapon(item).maxAmmo() > 0;
	}
}

ActorInventory::ActorInventory()
	: m_dummy_weapon(Item::dummyWeapon()), m_armour(Item::dummyArmour()) {
	for(auto &hand : m_hands)
		hand = {Item::dummy(), 0};
}

ActorInventory::ActorInventory(CXmlNode node)
	: Inventory(node), m_dummy_weapon(Item::dummyWeapon()), m_armour(Item::dummyArmour()) {
	for(auto &hand : m_hands)
		hand = {Item::dummy(), 0};
	if(!node)
		return;

	// Map format: <weapon> = Hand1, <secondary_weapon> = Hand2, <ammo> / <secondary_ammo>
	// loaded in them; <hand1> / <hand2> hold any item (count attribute); <armour>.
	const char *hand_names[2][2] = {{"weapon", "hand1"}, {"secondary_weapon", "hand2"}};
	for(int h = 0; h < num_hands; h++) {
		if(auto wnode = node.child(hand_names[h][0])) {
			Item item(findProto(wnode.attrib("proto_id"), ProtoId::weapon));
			item.loadState(wnode);
			m_hands[h] = {item, 1};
		} else if(auto hnode = node.child(hand_names[h][1])) {
			Item item{ProtoIndex(hnode)};
			item.loadState(hnode);
			m_hands[h] = {item, max(1, hnode.tryAttrib<int>("count", 1))};
		}
	}
	if(auto armour_node = node.child("armour"))
		m_armour = Item(findProto(armour_node.attrib("proto_id"), ProtoId::armour));

	const char *ammo_names[2] = {"ammo", "secondary_ammo"};
	for(int h = 0; h < num_hands; h++) {
		auto ammo_node = node.child(ammo_names[h]);
		if(!ammo_node)
			continue;
		Item ammo(findProto(ammo_node.attrib("proto_id"), ProtoId::ammo));
		int count = ammo_node.attrib<int>("count");
		Item &hand = m_hands[h].item;
		if(ammo.isDummy() || count <= 0)
			continue;
		if(hand.type() == ItemType::weapon && Weapon(hand).canUseAmmo(ammo)) {
			int max_ammo = Weapon(hand).maxAmmo();
			int loaded = max_ammo > 0 ? min(count, max_ammo) : count;
			hand.setLoaded(ammo, loaded);
			if(count > loaded)
				add(ammo, count - loaded);
		} else {
			add(ammo, count);
		}
	}
	if(auto active = node.tryAttrib("active_hand"))
		m_active_hand = clamp(fromString<int>(active), 0, num_hands - 1);
}

void ActorInventory::save(XmlNode node) const {
	Inventory::save(node);
	for(int h = 0; h < num_hands; h++) {
		const auto &hand = m_hands[h];
		if(hand.item.isDummy())
			continue;
		if(hand.item.type() == ItemType::weapon && hand.count == 1) {
			auto wnode = node.addChild(h == 0 ? "weapon" : "secondary_weapon");
			hand.item.index().save(wnode);
			hand.item.saveState(wnode);
		} else {
			auto hnode = node.addChild(h == 0 ? "hand1" : "hand2");
			hand.item.index().save(hnode);
			hand.item.saveState(hnode);
			if(hand.count != 1)
				hnode.addAttrib("count", hand.count);
		}
	}
	if(!m_armour.isDummy())
		m_armour.index().save(node.addChild("armour"));
	if(m_active_hand != 0)
		node.addAttrib("active_hand", m_active_hand);
}

void ActorInventory::setActiveHand(int hand) { m_active_hand = clamp(hand, 0, num_hands - 1); }

Weapon ActorInventory::handWeapon(int hand) const {
	const Item &item = m_hands[hand].item;
	if(!item.isDummy() && item.type() == ItemType::weapon)
		return Weapon(item);
	if(handIsKick(hand))
		return *m_kick_weapon;
	return m_dummy_weapon;
}

bool ActorInventory::handIsKick(int hand) const {
	return hand == 1 && m_kick_weapon && m_hands[1].item.isDummy();
}

Weapon ActorInventory::secondaryWeapon() const {
	const Item &item = m_hands[1 - m_active_hand].item;
	if(!item.isDummy() && item.type() == ItemType::weapon)
		return Weapon(item);
	return Item::dummyWeapon();
}

Inventory::Entry ActorInventory::handAmmo(int hand) const {
	const Item &item = m_hands[hand].item;
	if(item.isDummy() || item.type() != ItemType::weapon)
		return {Item::dummyAmmo(), 0};
	return {item.loadedAmmo(), item.loadedCount()};
}

bool ActorInventory::equipHand(int id, int hand, int count) {
	DASSERT(isValidId(id) && hand >= 0 && hand < num_hands);
	if(count <= 0)
		return false;

	Item item = m_entries[id].item;
	ItemType type = item.type();
	if(type == ItemType::armour)
		return false;

	if(type == ItemType::ammo) {
		// Ammo dropped on a hand loads its weapon
		Item &weapon_item = m_hands[hand].item;
		if(weapon_item.isDummy() || weapon_item.type() != ItemType::weapon)
			return false;
		Weapon weapon(weapon_item);
		if(!weapon.canUseAmmo(item) || m_hands[hand].count != 1)
			return false;
		int loaded = 0;
		if(weapon_item.loadedAmmo() == item)
			loaded = weapon_item.loadedCount();
		else if(weapon_item.loadedCount() > 0)
			add(weapon_item.loadedAmmo(), weapon_item.loadedCount());
		int space = max(0, weapon.maxAmmo() - loaded);
		int moved = min(min(count, space), m_entries[id].count);
		weapon_item.setLoaded(item, loaded + moved);
		if(moved > 0)
			remove(id, moved);
		return true;
	}

	count = min(count, m_entries[id].count);
	if(singleInHand(item))
		count = 1;

	auto &slot = m_hands[hand];
	if(!slot.item.isDummy() && slot.item == item && !singleInHand(item)) {
		remove(id, count);
		slot.count += count;
		return true;
	}
	remove(id, count);
	if(!slot.item.isDummy())
		add(slot.item, slot.count);
	slot = {item, count};
	return true;
}

bool ActorInventory::equip(int id, int count) {
	DASSERT(isValidId(id) && count > 0);

	Item item = m_entries[id].item;
	ItemType type = item.type();
	if(!count)
		return false;
	if(type == ItemType::armour) {
		unequip(ItemType::armour);
		// unequip may have moved the entry
		int nid = find(item);
		if(nid == -1)
			return false;
		remove(nid, 1);
		m_armour = item;
		return true;
	}
	return equipHand(id, m_active_hand, count);
}

bool ActorInventory::isEquipped(ItemType item_type) {
	if(item_type == ItemType::weapon)
		return !weapon().isDummy() && !(weapon() == m_dummy_weapon);
	else if(item_type == ItemType::armour)
		return !m_armour.isDummy();
	else if(item_type == ItemType::ammo)
		return !ammo().item.isDummy();

	return false;
}

int ActorInventory::unequipHand(int hand) {
	auto &slot = m_hands[hand];
	if(slot.item.isDummy())
		return -1;
	int ret = add(slot.item, slot.count);
	slot = {Item::dummy(), 0};
	return ret;
}

int ActorInventory::unequip(ItemType item_type) {
	int ret = -1;

	if(item_type == ItemType::weapon) {
		ret = unequipHand(m_active_hand);
	} else if(item_type == ItemType::armour) {
		if(!m_armour.isDummy()) {
			ret = add(m_armour, 1);
			m_armour = Item::dummyArmour();
		}
	} else if(item_type == ItemType::ammo) {
		Item &weapon_item = m_hands[m_active_hand].item;
		if(!weapon_item.isDummy() && weapon_item.type() == ItemType::weapon &&
		   weapon_item.loadedCount() > 0) {
			ret = add(weapon_item.loadedAmmo(), weapon_item.loadedCount());
			weapon_item.clearLoaded();
		}
	}

	return ret;
}

int ActorInventory::findAmmo(const Weapon &weapon) const {
	for(int n = 0; n < size(); n++)
		if(weapon.canUseAmmo((*this)[n].item))
			return n;
	return -1;
}

bool ActorInventory::useAmmo(int count) {
	DASSERT(count >= 0);
	Item &item = m_hands[m_active_hand].item;
	if(item.isDummy() || item.type() != ItemType::weapon)
		return count == 0;
	int loaded = item.loadedCount();
	if(loaded < count)
		return false;
	item.setLoaded(item.loadedAmmo(), loaded - count);
	return true;
}

void ActorInventory::consumeHand(int hand, int count) {
	auto &slot = m_hands[hand];
	if(slot.item.isDummy())
		return;
	Item item = slot.item;
	slot.count -= count;
	if(slot.count > 0)
		return;
	slot = {Item::dummy(), 0};
	// An identical stack first, else the same kind of item (a used kit -> a fresh one)
	int id = find(item);
	for(int n = 0; n < size() && id == -1; n++)
		if(m_entries[n].item.sameProto(item))
			id = n;
	if(id != -1)
		equipHand(id, hand, singleInHand(item) ? 1 : (*this)[id].count);
}

void ActorInventory::replaceHandItem(int hand, const Item &item) {
	auto &slot = m_hands[hand];
	if(slot.item.isDummy())
		return;
	if(slot.count > 1)
		add(slot.item, slot.count - 1);
	slot = {item, 1};
}

int ActorInventory::findSkillToolHand(Str skill) const {
	for(int n = 0; n < num_hands; n++) {
		int hand = (m_active_hand + n) % num_hands;
		const Item &item = m_hands[hand].item;
		if(item.isDummy() || item.type() != ItemType::other)
			continue;
		auto &proto = static_cast<const OtherItemProto &>(item.proto());
		if(proto.skill_use == skill && item.usesLeft() > 0)
			return hand;
	}
	return -1;
}

float ActorInventory::weight() const {
	float weight = Inventory::weight();
	for(auto &hand : m_hands)
		if(!hand.item.isDummy())
			weight += hand.weight();
	weight += m_armour.weight();
	return weight;
}

bool ActorInventory::empty() const {
	for(auto &hand : m_hands)
		if(!hand.item.isDummy())
			return false;
	return Inventory::empty() && m_armour.isDummy();
}

void ActorInventory::removeUnlootable() {
	for(auto &hand : m_hands)
		if(!hand.item.isDummy() && !hand.item.proto().lootable) {
			if(hand.item.loadedCount() > 0)
				add(hand.item.loadedAmmo(), hand.item.loadedCount());
			hand = {Item::dummy(), 0};
		}
	for(int n = size() - 1; n >= 0; n--)
		if(!m_entries[n].item.proto().lootable)
			remove(n, m_entries[n].count);
}

bool ActorInventory::swapWeapons() {
	// Retail swapHands (BOS.exe 0x477cd0): the active hand index toggles, the items stay put
	m_active_hand = 1 - m_active_hand;
	return true;
}

void ActorInventory::save(MemoryStream &sr) const {
	Inventory::save(sr);
	u8 flags = (!m_hands[0].item.isDummy() ? 1 : 0) | (!m_armour.isDummy() ? 2 : 0) |
			   (!m_hands[1].item.isDummy() ? 4 : 0) | (m_active_hand ? 8 : 0);
	sr << flags;
	for(int h = 0; h < num_hands; h++)
		if(!m_hands[h].item.isDummy()) {
			m_hands[h].item.save(sr);
			encodeInt(sr, m_hands[h].count);
		}
	if(!m_armour.isDummy())
		m_armour.save(sr);
}

void ActorInventory::load(MemoryStream &sr) {
	Inventory::load(sr);
	u8 flags;
	sr >> flags;

	for(int h = 0; h < num_hands; h++) {
		m_hands[h] = {Item::dummy(), 0};
		if(flags & (h == 0 ? 1 : 4)) {
			Item item(sr);
			int count = decodeInt(sr);
			m_hands[h] = {item, max(1, count)};
		}
	}
	m_armour = flags & 2 ? Armour(Item(sr)) : Item::dummyArmour();
	m_active_hand = flags & 8 ? 1 : 0;
}

void ActorInventory::setDummyWeapon(Weapon dummy) { m_dummy_weapon = dummy; }

void ActorInventory::setKickWeapon(Maybe<Weapon> kick) { m_kick_weapon = kick; }

}
