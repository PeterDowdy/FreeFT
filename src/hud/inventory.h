// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/inventory.h"
#include "game/item.h"
#include "hud/button.h"
#include "hud/layer.h"

namespace hud {

struct HudItemEntry {
	HudItemEntry() : count(0), is_equipped(false) {}
	HudItemEntry(Item item, int count, bool is_equipped)
		: item(item), count(count), is_equipped(is_equipped) {}

	Item item;
	int count;
	bool is_equipped;

	bool operator<(const HudItemEntry &) const;
	bool operator==(const HudItemEntry &) const;
};

class HudItemButton : public HudButton {
  public:
	HudItemButton(const FRect &rect);

	void setEntry(const HudItemEntry &);
	const HudItemEntry &entry() const { return m_entry; }

	Color backgroundColor() const override;

	bool isDropping() const { return m_drop_count >= 0.0; }
	int dropCount() const { return (int)m_drop_count; }

  protected:
	bool onInput(const InputEvent &) override;
	void onUpdate(double time_diff) override;
	void onDraw(Canvas2D &) const override;

	HudItemEntry m_entry;
	double m_drop_count;
	float m_drop_diff;
	float2 m_drop_start_pos;
};

class HudInventory : public HudLayer {
  public:
	// Skilldex Repair is waiting for a target: a clicked item is offered as the skill's target
	// (HudEvent::use_item) instead of being equipped
	static inline bool s_item_skill_target = false;
	// Retail reason text of a refused action (e.g. armour CanUseItem), shown by the controller
	static inline string s_notice;
	static constexpr int item_spacing = 17;

	enum class InvFilter { all, weapons, ammo, armor, drugs, misc, count };

	HudInventory(const FRect &target_rect);
	~HudInventory();

	void updateData();
	bool canWearArmour(const Item &) const;

	bool canShow() const override;
	void setVisible(bool is_visible, bool animate = true) override;
	bool isDraggingItem() const { return m_dragging; }
	// Retail equips weapons by dropping them on the game bar's hand bays (screen rects)
	void setHandBays(const FRect &hand1, const FRect &hand2) {
		m_hand1_bay = hand1;
		m_hand2_bay = hand2;
	}

  protected:
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onUpdate(double time_diff) override;
	void onLayout() override;
	void onDraw(Canvas2D &) const override;

  private:
	FRect filterBarRect() const;
	FRect primarySlotRect() const;
	FRect secondarySlotRect() const;
	FRect armourSlotRect() const;
	FRect crtRect() const;
	bool matchesFilter(const Item &item) const;
	bool performWeaponSwap();
	bool moveToHand(const Item &item, int count, int hand, int from_hand);
	void cancelDrag();

	int m_row_offset, m_max_row_offset;
	int2 m_last_mouse_pos;
	InvFilter m_filter = InvFilter::all;

	bool m_drag_pending = false;
	bool m_dragging = false;
	HudItemButton *m_drag_source_btn = nullptr;
	bool m_drag_from_armour = false;
	int m_drag_from_hand = -1;
	Item m_drag_item;
	float2 m_drag_start_pos;
	float2 m_drag_cur_pos;

	vector<HudItemEntry> m_entries;
	vector<PHudItemButton> m_buttons;
	PHudButton m_button_up, m_button_down;
	PHudButton m_button_done;
	FRect m_hand1_bay, m_hand2_bay;
	// Retail: a clicked item's description replaces the stats in the right CRT
	Item m_desc_item, m_last_click_item;
	double m_last_click_time = -1.0;
};

// Retail lequip CRT character panel (name, SPECIAL, HP, weapon, AC table); origin = lequip top-left
void drawRetailCharacterCrt(Canvas2D &out, float2 origin, const game::Actor *actor, float alpha = 1.0f);

}
