// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/base.h"
#include "game/character.h"

namespace game {

// Playable character controller
class PCController {
  public:
	PCController(World &, const PlayableCharacter &);
	~PCController();

	const PlayableCharacter &pc() const { return m_pc; }
	const Actor *actor() const;
	bool hasActor() const;

	bool canChangeStance() const;
	void setStance(Stance);
	int targetStance() const { return m_target_stance; }

	bool canEquipItem(const Item &) const;
	void equipItem(const Item &);
	void unequipItem(const Item &);
	// Retail hands: put a backpack stack into a hand, take a hand's item back to the backpack,
	// make a hand the active one
	void equipToHand(const Item &, int hand, int count);
	void unequipHand(int hand);
	void selectHand(int hand);
	void dropItem(const Item &, int count);
	Actor *directActor();

	int classId() const;
	void setClassId(int id);

	bool canReload(int *out_ap_cost = nullptr, bool *out_mag_full = nullptr) const;
	void reload();

	void sendOrder(Order *owned_ptr);
	void sendOrder(game::POrder &&);
	const World &world() const { return m_world; }

  private:
	int m_target_stance;

	World &m_world;
	PlayableCharacter m_pc;
};

}
