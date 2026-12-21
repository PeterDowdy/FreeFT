// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/pc_controller.h"
#include "game/actor.h"
#include "game/all_orders.h"
#include "game/brain.h"
#include "game/character.h"
#include "game/game_mode.h"
#include "game/inventory.h"
#include "game/world.h"

namespace game {

PCController::PCController(World &world, const PlayableCharacter &pc) : m_world(world), m_pc(pc) {
	const Actor *actor = this->actor();
	m_target_stance = actor ? (int)actor->stance() : -1;
}

PCController::~PCController() {}

const Actor *PCController::actor() const {
	const Actor *out = m_world.refEntity<Actor>(m_pc.entityRef());
	return out;
}

void PCController::sendOrder(Order *owned_ptr) { sendOrder(POrder(owned_ptr)); }

void PCController::sendOrder(game::POrder &&order) {
	m_world.sendOrder(std::move(order), m_pc.entityRef());
}

bool PCController::hasActor() const { return actor() != nullptr; }

bool PCController::canChangeStance() const { return hasActor(); }

void PCController::setStance(Stance stance) {
	DASSERT(canChangeStance());
	sendOrder(new ChangeStanceOrder(stance));
	m_target_stance = (int)stance;
}

bool PCController::canEquipItem(const Item &item) const {
	const Actor *actor = this->actor();
	return actor && actor->canEquipItem(item);
}

void PCController::equipItem(const Item &item) {
	DASSERT(canEquipItem(item));
	sendOrder(new EquipItemOrder(item));
}

void PCController::unequipItem(const Item &item) { sendOrder(new UnequipItemOrder(item.type())); }

// Single player: the inventory screen pauses the world (orders would wait until it closes),
// so hand changes made there apply at once, as on the retail inventory screen
Actor *PCController::directActor() {
	if(m_world.mode() != World::Mode::single_player)
		return nullptr;
	Actor *actor = m_world.refEntity<Actor>(m_pc.entityRef());
	return actor && !actor->isDead() && !actor->isDying() ? actor : nullptr;
}

void PCController::equipToHand(const Item &item, int hand, int count) {
	if(Actor *actor = directActor(); actor && hand >= 0 && hand < ActorInventory::num_hands) {
		auto &inv = const_cast<ActorInventory &>(actor->inventory());
		int id = inv.find(item);
		if(id == -1)
			return;
		if(item.type() == ItemType::ammo) {
			Weapon weapon = inv.handWeapon(hand);
			count = min(weapon.maxAmmo(), inv[id].count);
			if(count <= 0)
				return;
		}
		inv.equipHand(id, hand, max(1, count));
		actor->replicate();
		return;
	}
	sendOrder(new EquipItemOrder(item, hand, count));
}

void PCController::unequipHand(int hand) {
	if(Actor *actor = directActor(); actor && hand >= 0 && hand < ActorInventory::num_hands) {
		const_cast<ActorInventory &>(actor->inventory()).unequipHand(hand);
		actor->replicate();
		return;
	}
	sendOrder(new UnequipItemOrder(ItemType::weapon, hand));
}

void PCController::selectHand(int hand) {
	if(Actor *actor = directActor(); actor && hand >= 0 && hand < ActorInventory::num_hands) {
		const_cast<ActorInventory &>(actor->inventory()).setActiveHand(hand);
		actor->replicate();
		return;
	}
	sendOrder(EquipItemOrder::selectHand(hand));
}

void PCController::dropItem(const Item &item, int count) {
	sendOrder(new DropItemOrder(item, count));
}

bool PCController::canReload(int *out_ap_cost, bool *out_mag_full) const {
	if(out_ap_cost)
		*out_ap_cost = 0;
	if(out_mag_full)
		*out_mag_full = false;

	const Actor *actor = this->actor();
	if(!actor)
		return false;

	const ActorInventory &inventory = actor->inventory();
	const Weapon &weapon = inventory.weapon();
	if(!weapon.needAmmo())
		return false;
	if(inventory.ammo().count >= weapon.maxAmmo()) {
		if(out_mag_full)
			*out_mag_full = true;
		return false;
	}

	int item_id =
		inventory.ammo().item.isDummy() ? -1 : inventory.find(inventory.ammo().item);
	if(item_id == -1) {
		for(int n = 0; n < inventory.size(); n++) {
			if(weapon.canUseAmmo(inventory[n].item)) {
				item_id = n;
				break;
			}
		}
	}
	if(item_id == -1) {
		if(out_mag_full)
			*out_mag_full = false;
		return false;
	}

	if(out_ap_cost)
		*out_ap_cost = weapon.proto().ap_reload > 0 ? weapon.proto().ap_reload : 2;
	return true;
}

void PCController::reload() {
	const Actor *actor = this->actor();
	if(!actor)
		return;

	const ActorInventory &inventory = actor->inventory();
	const Weapon &weapon = inventory.weapon();
	if(weapon.needAmmo() && inventory.ammo().count < weapon.maxAmmo()) {
		int item_id = inventory.find(inventory.ammo().item);
		if(item_id == -1)
			for(int n = 0; n < inventory.size(); n++)
				if(weapon.canUseAmmo(inventory[n].item)) {
					item_id = n;
					break;
				}
		if(item_id != -1)
			sendOrder(new EquipItemOrder(inventory[item_id].item));
	}
}

int PCController::classId() const { return m_pc.classId(); }

void PCController::setClassId(int class_id) {
	m_pc.setClassId(class_id);

	GameModeClient *game_mode_client = dynamic_cast<GameModeClient *>(m_world.gameMode());
	if(game_mode_client) {
		game_mode_client->setPCClassId(m_pc.character(), m_pc.classId());
	}
}

}
