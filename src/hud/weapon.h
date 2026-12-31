// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/base.h"
#include "game/entity.h"
#include "game/weapon.h"
#include "hud/button.h"

namespace hud {

class HudWeapon : public HudButton {
  public:
	HudWeapon(const FRect &target_rect);

	void setWeapon(Weapon weapon) {
		m_weapon = weapon;
		m_item = Item::dummy();
	}
	// A non-weapon item in the hand (kit, stimpak, book...): retail "USE ON" with its AP cost
	void setHandItem(const Item &item, int use_ap) {
		m_item = item;
		m_use_ap = use_ap;
	}
	// Empty hand: the natural weapon's mode name and AP (retail 0x5581a0: Hand1 punch, Hand2
	// kick; R6.1 "STRONG KICK 4AP"); an empty label draws the generic PUNCH
	void setUnarmed(const string &label, int ap, bool can_call_shot = false) {
		m_unarmed_label = label;
		m_unarmed_ap = ap;
		m_unarmed_can_call_shot = can_call_shot;
	}
	// Hand stack size ("x3" in the retail bay)
	void setStackCount(int count) { m_stack_count = count; }
	// Retail draws the active hand's labels in (230, 200, 75), the other one at half
	void setActiveHand(bool active) { m_active_hand = active; }
	// Mouse clicks go to the layer below (the inventory screen's hand slots)
	void setPassMouseInput(bool pass) { m_pass_mouse_input = pass; }
	void setAmmoCount(int count) { m_ammo_count = count; }
	void setAttackMode(AttackMode mode) { m_attack_mode = mode; }
	// Retail WIIHand: the picture is red when the unit cannot use the item (CanUseItem), dark
	// when the item is broken (retailHandBayTint)
	void setUsable(bool usable, bool broken) {
		m_usable = usable;
		m_broken = broken;
	}

	void onDraw(Canvas2D &) const override;
	bool onInput(const InputEvent &) override;

  private:
	FColor pictureColor() const;

	Weapon m_weapon;
	Item m_item;
	Maybe<AttackMode> m_attack_mode;
	int m_ammo_count = 0;
	int m_use_ap = -1;
	string m_unarmed_label;
	int m_unarmed_ap = -1;
	bool m_unarmed_can_call_shot = false;
	int m_stack_count = 1;
	bool m_active_hand = true;
	bool m_pass_mouse_input = false;
	bool m_usable = true, m_broken = false;
};

}
