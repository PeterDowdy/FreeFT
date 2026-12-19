// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
//
// Retail MP equip screen (BOS.exe WMultiEquip: gui/back/equip, tables/multiplayer items.txt,
// WMultiEquipInv / WMultiEquipLoot panes, equipMenu_hand1 / hand2 / armor, genericGui_back).
// 800x600: squad member column (portrait well + HAND 1 / HAND 2 / ARMOR slots), the
// member's INVENTORY pane, a CRT with the selected item, and the MP store pane.
// Double-click or drag moves items between the panes (buy / sell); dropping on a slot puts
// the item in HAND 1 / HAND 2 (any item but armour) or ARMOR (see mpSoldierInventory).

#pragma once

#include "game/chr_format.h"
#include "hud/base.h"

#include <array>

namespace hud {

class MpEquipScreen {
  public:
	MpEquipScreen(int2 window_size, vector<game::CustomSoldierDef> *squad, int active_slot,
				  int point_budget);

	// Modal: consumes every input event while open
	bool handleInput(const InputEvent &);
	void draw(Canvas2D &) const;

	bool isOpen() const { return m_open; }
	int activeSlot() const { return m_active; }
	bool changed() const { return m_changed; }

	// Items of a kit in slot order: [0] HAND 1, [1] HAND 2, [2] ARMOR (index into items or -1)
	static std::array<int, 3> slotItems(const game::CustomSoldierDef &);
	// Puts items[idx] in the given slot: a hand takes any item but armour (retail Hand1 /
	// Hand2 hold any stack: weapon, kit, stimpaks ...), ARMOR only armour; false if it does
	// not fit
	static bool placeInSlot(game::CustomSoldierDef &, int idx, int slot);

  private:
	enum class Pane { none, inventory, store, slot };
	struct Hit {
		Pane pane = Pane::none;
		int index = -1; // row (inventory item index / store item index) or slot 0..2
	};
	Hit hitTest(float2 pos) const;
	vector<string> storeItems() const;
	game::CustomSoldierDef &soldier() const { return (*m_squad)[m_active]; }
	void buy(const string &item, int slot = -1);
	void sell(int index);
	FRect map(const FRect &) const;

	int2 m_window_size;
	vector<game::CustomSoldierDef> *m_squad;
	int m_active = 0;
	int m_point_budget = 0;
	vector<string> m_cats;
	int m_cat = 0;
	int m_inv_scroll = 0, m_store_scroll = 0;
	// Selected item shown in the CRT
	string m_selected;
	// Drag & double click
	Hit m_press;
	string m_drag_item;
	float2 m_press_pos;
	bool m_dragging = false;
	Hit m_last_click;
	double m_last_click_time = -1.0;
	float2 m_mouse_pos;
	string m_status;
	bool m_open = true;
	bool m_changed = false;
};

}
