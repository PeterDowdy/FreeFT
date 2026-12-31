// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/inventory.h"

#include "game/actor.h"
#include "game/ammo.h"
#include "game/character_rules.h"
#include "game/game_mode.h"
#include "game/pc_controller.h"
#include "game/single_player_mode.h"
#include "game/sprite.h"
#include "game/world.h"
#include "gfx/drawing.h"
#include "res_manager.h"
#include "sys/locale.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/vulkan/vulkan_image.h>

namespace hud {


namespace {
	const float2 s_item_size(70, 36);
	const float2 s_pack_art_origin(24, 52);
	const float2 s_pack_art_pitch(67, 37);
	const float2 s_button_size(15, 15);
	const float s_paperdoll_height = 78.0f;
	const float s_bottom_size = 30.0f;

	const int2 s_grid_size(2, 10);

	const char *s_filter_names[(int)HudInventory::InvFilter::count] = {
		"All", "Weapons", "Ammo", "Armor", "Drugs", "Misc",
	};

	bool isDrugItem(const Item &item) {
		if(item.type() != ItemType::other)
			return false;
		string combined = item.id() + " " + item.name();
		for(char &c : combined)
			c = (char)std::tolower((unsigned char)c);
		static const char *s_drug_tokens[] = {
			"stimpak", "trauma", "radaway", "rad-away", "rad_away", "radx", "rad-x", "rad_x",
			"buffout", "mentats", "psycho", "voodoo", "antidote", "healing_powder",
			"healing powder", "mutie", "afterburner", "chem", "drug", "med", "first_aid",
			"first aid", "doctor", "alcohol", "beer", "booze", "nuka", "rotgut", "gammapill",
		};
		for(const char *tok : s_drug_tokens) {
			if(combined.find(tok) != string::npos)
				return true;
		}
		return false;
	}

	vector<string> wrapTextLines(const Font &font, const string &text, float max_width) {
		vector<string> lines;
		if(max_width <= 8.0f || text.empty())
			return lines;
		size_t pos = 0;
		while(pos <= text.size()) {
			size_t nl = text.find('\n', pos);
			string para = (nl == string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
			if(!para.empty() && para.back() == '\r')
				para.pop_back();
			if(para.empty()) {
				lines.emplace_back();
			} else {
				string cur;
				size_t wpos = 0;
				while(wpos < para.size()) {
					while(wpos < para.size() && para[wpos] == ' ')
						wpos++;
					if(wpos >= para.size())
						break;
					size_t wend = para.find(' ', wpos);
					if(wend == string::npos)
						wend = para.size();
					string word = para.substr(wpos, wend - wpos);
					wpos = wend;
					string cand = cur.empty() ? word : (cur + " " + word);
					if(float(font.evalExtents(cand).width()) <= max_width) {
						cur = std::move(cand);
					} else {
						if(!cur.empty()) {
							lines.emplace_back(std::move(cur));
							cur.clear();
						}
						if(float(font.evalExtents(word).width()) <= max_width) {
							cur = std::move(word);
						} else {
							string part;
							for(char c : word) {
								if(!part.empty() &&
								   float(font.evalExtents(part + c).width()) > max_width) {
									lines.emplace_back(std::move(part));
									part.clear();
								}
								part.push_back(c);
							}
							cur = std::move(part);
						}
					}
				}
				if(!cur.empty())
					lines.emplace_back(std::move(cur));
			}
			if(nl == string::npos)
				break;
			pos = nl + 1;
		}
		return lines;
	}
}

bool HudItemEntry::operator==(const HudItemEntry &rhs) const {
	return item == rhs.item && count == rhs.count && is_equipped == rhs.is_equipped;
}

HudItemButton::HudItemButton(const FRect &rect, float2 art_offset)
	: HudButton(rect), m_art_offset(art_offset), m_drop_count(-1) {
	setClickSound(HudSound::none);
}

void HudItemButton::setEntry(const HudItemEntry &entry) {
	if(m_entry == entry)
		return;
	m_entry = entry;
	m_drop_count = -1.0;
	setEnabled(entry.is_equipped, false);
}

void HudItemButton::onDraw(Canvas2D &out) const {
	// Retail item list (r3_inv, 15_mission1_inventory): bare item pictures on the dark bay, no
	// cell frames or equipped highlight, a stack shows a small white "x N" at its lower right
	FRect rect = this->rect();

	if(!m_entry.item.isDummy()) {
		FRect uv_rect;
		float2 art_origin = rect.min() + m_art_offset;
		if(auto texture = m_entry.item.guiImage(true, uv_rect)) {
			const auto &proto = m_entry.item.proto();
			const auto &sprite = Sprite::get(proto.sprite->index());
			IRect frame = sprite.authoredFrameRect(proto.seq_ids[2], 0, 0);
			float2 size(frame.size());
			float fit = min(1.0f, min(rect.width() / max(size.x, 1.0f),
									rect.height() / max(size.y, 1.0f)));
			size *= fit;
			// Retail centres each cropped guismall frame on the row's vertical
			// anchor before adding its authored offset. Counts stay on the row.
			float2 anchor = art_origin + float2(0, 11 - frame.height() / 2);
			float2 pos = fit == 1.0f ? anchor + float2(frame.min()) : rect.center() - size * 0.5f;
			pos = float2(int2(pos));
			out.setMaterial({texture, IColor(FColor(1.0f, 1.0f, 1.0f, alpha())),
							 SimpleBlendingMode::normal});
			out.addFilledRect(FRect(pos, pos + size), uv_rect);
			out.setMaterial({});
		}

		if(m_entry.count > 1) {
			const auto &font = res::getFont("liberation_16");
			string text = format("x %", m_entry.count);
			const float k = res::textScale(0.62f);
			float2 tp(art_origin.x + s_pack_art_pitch.x - float(res::textAdvance(font, text)) * k,
					  art_origin.y + 19.0f);
			out.pushViewMatrix();
			out.mulViewMatrix(translation(float3(tp.x, tp.y, 0.0f)) * scaling(float3(k, k, 1.0f)));
			res::drawText(font, out, float2(0, 0), {IColor(mulAlpha(ColorId::white, alpha())), ColorId::transparent}, text);
			out.popViewMatrix();
		}
		if(isDropping())
			res::drawText(*m_font, out, rect,
						 {textColor(true), textShadowColor(), HAlign::left, VAlign::bottom},
						 format("-%", dropCount()));
	}
}

Color HudItemButton::backgroundColor() const {
	FColor base(0.05f, 0.08f, 0.05f, 0.28f * alpha());
	if(m_enabled_time > 0.01f)
		base = lerp(base, FColor(0.18f, 0.42f, 0.18f, 0.55f * alpha()), m_enabled_time);
	if(m_highlighted_time > 0.01f)
		base = lerp(base, FColor(0.32f, 0.48f, 0.22f, 0.48f * alpha()), m_highlighted_time * 0.6f);
	return (Color)base;
}

bool HudItemButton::onInput(const InputEvent &event) {
	bool is_mouse_over = isMouseOver(event);
	if(event.isMouseOverEvent()) {
		setHighlighted(is_mouse_over);
		if(is_mouse_over && isVisible())
			handleEvent(this, HudEvent::item_focused);
	}
	if(event.mouseButtonDown(InputButton::left) && is_mouse_over)
		handleEvent(this, isEnabled() ? HudEvent::item_unequip : HudEvent::item_equip);

	if(event.mouseButtonDown(InputButton::right) && is_mouse_over) {
		if(isEnabled()) {
			handleEvent(this, HudEvent::item_unequip);
		} else {
			m_drop_count = 1.0;
			m_drop_start_pos = (float2)event.mousePos();
		}
	}

	if(event.mouseButtonPressed(InputButton::right) && isDropping())
		m_drop_diff = (event.mousePos().y - m_drop_start_pos.y) / 20.0f;
	if(event.mouseButtonUp(InputButton::right) && isDropping()) {
		if(dropCount() > 0)
			handleEvent(this, HudEvent::item_drop, dropCount());
		m_drop_count = -1.0f;
	}

	return false;
}

void HudItemButton::onUpdate(double time_diff) {
	HudButton::onUpdate(time_diff);
	if(isDropping()) {
		m_drop_count +=
			(m_drop_diff < 0.0f ? -1.0f : 1.0f) * (m_drop_diff * m_drop_diff) * time_diff;
		m_drop_count = clamp(m_drop_count, 0.0, (double)m_entry.count);
	}
}

HudInventory::HudInventory(const FRect &target_rect)
	: HudLayer(target_rect), m_row_offset(0) {
	setTitle("");

	// Dock 2x10 item grid cleanly inside the left recessed bay of back/lequip.zar (401x472)
	for(int y = 0; y < s_grid_size.y; y++)
		for(int x = 0; x < s_grid_size.x; x++) {
			float2 pos(22.0f + x * s_item_size.x, 46.0f + y * s_item_size.y);
			float2 art_origin = s_pack_art_origin + float2(x, y) * s_pack_art_pitch;
			PHudItemButton item(new HudItemButton(FRect(pos, pos + s_item_size), art_origin - pos));

			attach(item);
			m_buttons.emplace_back(std::move(item));
		}

	// Retail r3_inv / 15_mission1_inventory: DONE is a btn/small plate with the red lamp
	m_button_done =
		make_shared<HudClickButton>(FRect(float2(220.0f, 432.0f), float2(345.0f, 456.0f)));
	m_button_done->setLabel(locale::get("genericGui_done", "DONE"));
	m_button_done->setRetailLabelColor(Color(230, 200, 75));
	m_button_done->setRetailTextures("btn/small/2", "btn/small/up", "btn/small/dn", true);
	attach(m_button_done);

	m_button_up = make_shared<HudClickButton>(FRect(float2(142.0f, 434.0f), float2(157.0f, 449.0f)), -1);
	m_button_up->setIcon(HudIcon::up_arrow);
	m_button_up->setAccelerator(InputKey::pageup);
	m_button_up->setButtonStyle(HudButtonStyle::small);

	m_button_down = make_shared<HudClickButton>(FRect(float2(160.0f, 434.0f), float2(175.0f, 449.0f)), 1);
	m_button_down->setIcon(HudIcon::down_arrow);
	m_button_down->setAccelerator(InputKey::pagedown);
	m_button_down->setButtonStyle(HudButtonStyle::small);

	attach(m_button_up);
	attach(m_button_down);

}

HudInventory::~HudInventory() {}

bool HudInventory::canShow() const { return m_pc_controller && m_pc_controller->actor(); }

void HudInventory::setVisible(bool is_visible, bool animate) {
	if(!is_visible) {
		cancelDrag();
		m_desc_item = Item();
	}
	HudLayer::setVisible(is_visible, animate);
}

void HudInventory::cancelDrag() {
	m_drag_pending = false;
	m_dragging = false;
	m_drag_source_btn = nullptr;
	m_drag_from_armour = false;
	m_drag_from_hand = -1;
	m_drag_item = Item();
}

FRect HudInventory::filterBarRect() const {
	FRect r = rect();
	return FRect(r.x() + 18.0f, r.y() + 10.0f, r.x() + 178.0f, r.y() + 34.0f);
}

// Retail lequip has no hand slots: the hands are the game bar's weapon bays
FRect HudInventory::primarySlotRect() const { return m_hand1_bay; }

FRect HudInventory::secondarySlotRect() const { return m_hand2_bay; }

// Right CRT of back/lequip (stats, or the clicked item's description)
FRect HudInventory::crtRect() const {
	FRect r = rect();
	return FRect(r.x() + 212.0f, r.y() + 28.0f, r.x() + 370.0f, r.y() + 262.0f);
}

FRect HudInventory::armourSlotRect() const {
	FRect r = rect();
	return FRect(r.x() + 226.0f, r.y() + 338.0f, r.x() + 360.0f, r.y() + 394.0f);
}

bool HudInventory::matchesFilter(const Item &item) const {
	switch(m_filter) {
	case InvFilter::all:
		return true;
	case InvFilter::weapons:
		return item.type() == ItemType::weapon;
	case InvFilter::ammo:
		return item.type() == ItemType::ammo;
	case InvFilter::armor:
		return item.type() == ItemType::armour;
	case InvFilter::drugs:
		return isDrugItem(item);
	case InvFilter::misc:
		return item.type() == ItemType::other && !isDrugItem(item);
	default:
		return true;
	}
}

// Retail swapHands (BOS.exe 0x477cd0, U / hand_swap): the active hand toggles; no AP (lab:
// U changed nothing on the AP LEDs)
bool HudInventory::performWeaponSwap() {
	if(!canShow())
		return false;
	const Actor *actor = m_pc_controller->actor();
	if(!actor || actor->isDead() || actor->isDying()) {
		playSound(HudSound::error);
		return false;
	}
	if(auto *sp = SinglePlayerMode::activeInstance(); sp && sp->isEnemyTurn()) {
		playSound(HudSound::error);
		return false;
	}
	m_pc_controller->selectHand(1 - actor->inventory().activeHand());
	playSound(HudSound::item_equip);
	return true;
}

// Retail lab (FINDINGS §11, R6.1): moving an item between the backpack and a hand costs 2 AP in
// either direction (weapon or stimpak; Hand1 or Hand2 -> backpack 9.0 -> 7.0), in TB and CTB;
// hand <-> hand and U are free. Quick Pockets halves inventory actions (perk.txt).
static bool chargeHandMoveAP(const Actor *actor) {
	auto *sp = SinglePlayerMode::activeInstance();
	if(!sp || !actor)
		return true;
	if(sp->isEnemyTurn())
		return false;
	const SoldierRPG *rpg = sp->soldierRPGForEntity(actor->ref());
	if(rpg && (rpg->unconscious || rpg->kia))
		return false;
	if(sp->combatMode() == CombatMode::real_time)
		return true;
	float cost = SinglePlayerMode::handMoveAPCost(rpg);
	if(rpg && rpg->ap < cost)
		return false;
	return sp->spendAP(cost, false);
}

// Drop of a dragged item (backpack or the other hand) on a hand bay
bool HudInventory::moveToHand(const Item &item, int count, int hand, int from_hand) {
	const Actor *actor = m_pc_controller->actor();
	if(!canShow() || item.isDummy() || !actor || actor->isDead() || actor->isDying())
		return false;
	const auto &inv = actor->inventory();
	if(from_hand == hand)
		return true;
	if(item.type() == ItemType::armour)
		return false;
	if(item.type() == ItemType::ammo) {
		// Ammo dropped on a hand weapon loads it
		Weapon weapon = inv.handWeapon(hand);
		if(inv.handEmpty(hand) || !weapon.canUseAmmo(item))
			return false;
	} else if(item.type() == ItemType::weapon && !m_pc_controller->canEquipItem(item)) {
		return false;
	}
	if(from_hand < 0 && !chargeHandMoveAP(actor))
		return false;
	if(from_hand >= 0) {
		// Hand to hand: the stack goes through the backpack (orders run in sequence); what
		// the target hand held moves to the source hand
		Item other = inv.handItem(hand);
		int other_count = inv.handCount(hand);
		m_pc_controller->unequipHand(from_hand);
		m_pc_controller->equipToHand(item, hand, count);
		if(!other.isDummy())
			m_pc_controller->equipToHand(other, from_hand, other_count);
		return true;
	}
	m_pc_controller->equipToHand(item, hand, count);
	return true;
}

bool HudInventory::onInput(const InputEvent &event) {
	if(event.isMouseEvent()) {
		m_last_mouse_pos = event.mousePos();
		float2 mpos = float2(event.mousePos());
		if(m_drag_pending) {
			m_drag_cur_pos = mpos;
			if(!m_dragging && length(mpos - m_drag_start_pos) > 6.0f)
				m_dragging = true;
		}
	}

	if(!canShow()) {
		cancelDrag();
		return false;
	}

	// Finish drag-and-drop or short click on mouse button up
	if(m_drag_pending && event.mouseButtonUp(InputButton::left)) {
		float2 mpos = float2(event.mousePos());
		bool was_dragging = m_dragging;
		HudItemButton *src_btn = m_drag_source_btn;
		Item dragged = m_drag_item;
		bool from_armour = m_drag_from_armour;
		int from_hand = m_drag_from_hand;
		cancelDrag();

		// A hand bay item: dropped on the other bay it changes hands, dropped elsewhere it goes
		// back to the backpack; a click makes the hand active (retail hand_swap tooltip)
		if(from_hand >= 0) {
			const Actor *actor = m_pc_controller->actor();
			if(!actor)
				return true;
			FRect bays[2] = {primarySlotRect(), secondarySlotRect()};
			int to_hand = bays[0].contains(mpos) ? 0 : bays[1].contains(mpos) ? 1 : -1;
			if(!was_dragging) {
				if(from_hand != actor->inventory().activeHand())
					performWeaponSwap();
				else
					m_desc_item = dragged;
			} else if(to_hand == from_hand) {
			} else if(to_hand >= 0) {
				if(moveToHand(dragged, actor->inventory().handCount(from_hand), to_hand,
							  from_hand))
					playSound(HudSound::item_equip);
				else
					playSound(HudSound::error);
			} else if(chargeHandMoveAP(actor)) {
				// Hand -> backpack: 2 AP like backpack -> hand (R6.1)
				m_pc_controller->unequipHand(from_hand);
				playSound(HudSound::item_equip);
			} else {
				playSound(HudSound::error);
			}
			updateData();
			return true;
		}

		// The worn armour dragged out of the ARMOR slot goes back to the backpack (Manual p. 20:
		// items are equipped and taken off by dragging); a click shows its description
		if(from_armour) {
			const Actor *actor = m_pc_controller->actor();
			if(was_dragging && !armourSlotRect().contains(mpos)) {
				if(actor && !actor->inventory().armour().isDummy()) {
					m_pc_controller->unequipItem(actor->inventory().armour());
					playSound(HudSound::item_equip);
				}
				updateData();
			} else if(!was_dragging && !dragged.isDummy()) {
				m_desc_item = dragged;
			}
			return true;
		}

		if(was_dragging && !dragged.isDummy()) {
			int to_hand = primarySlotRect().contains(mpos)	 ? 0 :
						  secondarySlotRect().contains(mpos) ? 1 :
															   -1;
			if(to_hand >= 0) {
				// Retail: items are put in a hand by dropping them on its bay; a stack goes in
				// whole (a gun alone)
				int count = src_btn ? src_btn->entry().count : 1;
				if(moveToHand(dragged, count, to_hand, -1)) {
					if(dragged.type() != ItemType::ammo)
						playSound(HudSound::item_equip);
				} else {
					playSound(HudSound::error);
				}
			} else if(armourSlotRect().contains(mpos)) {
				if(dragged.type() == ItemType::armour && m_pc_controller->canEquipItem(dragged) &&
				   canWearArmour(dragged)) {
					playSound(HudSound::item_equip);
					m_pc_controller->equipItem(dragged);
				} else {
					playSound(HudSound::error);
				}
			}
			updateData();
			return true;
		}

		// Retail (Manual p. 20): one click shows the item's description in the CRT, a
		// double-click uses it on the current character
		if(src_btn && !dragged.isDummy()) {
			bool dbl = m_last_click_time >= 0.0 && getTime() - m_last_click_time < 0.4 &&
					   m_last_click_item == dragged;
			if(!dbl) {
				m_desc_item = dragged;
				m_last_click_item = dragged;
				m_last_click_time = getTime();
				return true;
			}
			m_last_click_time = -1.0;
			m_desc_item = Item();
			if(src_btn->isEnabled()) {
				handleEvent(src_btn, HudEvent::item_unequip);
			} else if(dragged.type() == ItemType::other) {
				playSound(HudSound::button);
				handleEvent(src_btn, HudEvent::use_item);
			} else {
				handleEvent(src_btn, HudEvent::item_equip);
			}
			return true;
		}
	}

	if(event.mouseButtonDown(InputButton::left)) {
		float2 mpos = float2(event.mousePos());

		// "To view your statistics again, left-click on the item description."
		if(!m_desc_item.isDummy() && crtRect().contains(mpos)) {
			m_desc_item = Item();
			return true;
		}

		// Clickable category filter bar at top-left of back/lequip.zar
		if(filterBarRect().contains(mpos)) {
			m_filter = (InvFilter)(((int)m_filter + 1) % (int)InvFilter::count);
			m_row_offset = 0;
			playSound(HudSound::button);
			updateData();
			needsLayout();
			return true;
		}

		for(int hand = 0; hand < ActorInventory::num_hands; hand++) {
			FRect bay = hand == 0 ? primarySlotRect() : secondarySlotRect();
			const Actor *actor = m_pc_controller->actor();
			if(bay.empty() || !bay.contains(mpos) || !actor)
				continue;
			const auto &inv = actor->inventory();
			if(inv.handEmpty(hand)) {
				if(hand != inv.activeHand())
					performWeaponSwap();
				return true;
			}
			m_drag_pending = true;
			m_dragging = false;
			m_drag_source_btn = nullptr;
			m_drag_from_hand = hand;
			m_drag_item = inv.handItem(hand);
			m_drag_start_pos = mpos;
			m_drag_cur_pos = mpos;
			return true;
		}

		if(armourSlotRect().contains(mpos)) {
			const Actor *actor = m_pc_controller->actor();
			if(actor && !actor->inventory().armour().isDummy()) {
				m_drag_pending = true;
				m_dragging = false;
				m_drag_source_btn = nullptr;
				m_drag_from_armour = true;
				m_drag_item = actor->inventory().armour();
				m_drag_start_pos = mpos;
				m_drag_cur_pos = mpos;
			}
			return true;
		}

		// Start drag-or-click on a backpack grid button
		float2 local_mpos = mpos - rect().min();
		for(auto &btn : m_buttons) {
			if(btn->isVisible() && btn->rect().contains(local_mpos) &&
			   !btn->entry().item.isDummy()) {
				m_drag_pending = true;
				m_dragging = false;
				m_drag_source_btn = btn.get();
				m_drag_item = btn->entry().item;
				m_drag_start_pos = mpos;
				m_drag_cur_pos = mpos;
				return true;
			}
		}
	}


	return false;
}

bool HudInventory::onEvent(const HudEvent &event) {
	ASSERT(m_pc_controller);

	if(!canShow())
		return false;

	if(event.type == HudEvent::button_clicked) {
		if(m_button_done.get() == event.source) {
			handleEvent(HudEvent::layer_changed, layer_none);
			return true;
		}
		if(m_button_up.get() == event.source && m_row_offset > 0)
			m_row_offset--;
		if(m_button_down.get() == event.source && m_row_offset < m_max_row_offset)
			m_row_offset++;

		needsLayout();
		return true;
	}

	HudItemButton *item_button = dynamic_cast<HudItemButton *>(event.source);
	const Item &item = item_button ? item_button->entry().item : Item();

	if(item_button && !item.isDummy()) {
		if(event.type == HudEvent::item_unequip) {
			playSound(HudSound::item_equip);
			m_pc_controller->unequipItem(item);
		}
		if(event.type == HudEvent::item_equip) {
			if(s_item_skill_target) {
				playSound(HudSound::button);
				handleEvent(item_button, HudEvent::use_item);
				return true;
			}
			if(item.type() == ItemType::other) {
				playSound(HudSound::button);
				handleEvent(item_button, HudEvent::use_item);
				return true;
			} else if(m_pc_controller->canEquipItem(item) &&
					  (item.type() != ItemType::armour || canWearArmour(item))) {
				// A weapon goes into the active hand (2 AP, like a drop on its bay)
				if(item.type() == ItemType::weapon &&
				   !chargeHandMoveAP(m_pc_controller->actor())) {
					playSound(HudSound::error);
					return true;
				}
				//TODO: play sounds only for items which doesn't generate any
				if(item.type() != ItemType::ammo)
					playSound(HudSound::item_equip);
				m_pc_controller->equipItem(item);
			} else {
				playSound(HudSound::error);
			}
		}
		if(event.type == HudEvent::item_drop) {
			m_pc_controller->dropItem(item, event.value);
		}

		//TODO: using containers
	}

	return false;
}

// Retail put-in-slot 0x5546b0: the armour slot runs CanUseItem (vfunc 0x570) and refuses the
// item with its reason (log_badRequirements "Cannot use that item." for diablo_plate's ST 75)
bool HudInventory::canWearArmour(const Item &item) const {
	const Actor *actor = m_pc_controller ? m_pc_controller->actor() : nullptr;
	if(!actor)
		return false;
	auto why = actor->retailCanUse(item, RetailUseParams::not_held);
	if(why == RetailUseReason::ok)
		return true;
	s_notice = locale::get(retailUseReasonKey(why), retailUseReasonText(why));
	return false;
}

void HudInventory::updateData() {
	vector<HudItemEntry> new_entries;

	if(!canShow())
		return;

	const Actor *actor = m_pc_controller->actor();
	const ActorInventory inventory = actor ? actor->inventory() : ActorInventory();

	// Retail (r3_inv, r3_loot, r3_barter1): the list is the backpack. The hand items live in the
	// game bar's bays (a stimpak or a spear stack in a hand is not listed), the worn armour in
	// the ARMOR slot, the loaded ammo in its weapon.
	new_entries.reserve(inventory.size());
	for(int n = 0; n < inventory.size(); n++) {
		if(!matchesFilter(inventory[n].item))
			continue;
		new_entries.emplace_back(HudItemEntry{inventory[n].item, inventory[n].count, false});
	}

	if(new_entries != m_entries) {
		m_entries = new_entries;
		needsLayout();
	}
}

void HudInventory::onLayout() {
	int max_count = min(m_buttons.size(), m_entries.size());
	m_max_row_offset = ((int)m_entries.size() - max_count + s_grid_size.x - 1) / s_grid_size.x;

	if(m_row_offset > m_max_row_offset)
		m_row_offset = m_max_row_offset;
	int item_offset = m_row_offset * s_grid_size.x;

	float bottom = 0.0f;
	max_count = min(max_count, (int)m_entries.size() - item_offset);
	for(int n = 0; n < max_count; n++) {
		m_buttons[n]->setEntry(m_entries[n + item_offset]);
		bottom = max(bottom, m_buttons[n]->rect().ey() + spacing);
	}

	for(int n = 0; n < (int)m_buttons.size(); n++) {
		auto &button = m_buttons[n];
		button->setVisible(n < max_count, false);
		if(!button->isHighlighted() && !button->isEnabled())
			button->setHighlighted(false, false);
	}

	if(m_button_done) {
		m_button_done->setPos(float2(220.0f, 432.0f));
		m_button_done->setVisible(canShow(), false);
	}

	m_button_up->setPos(float2(142.0f, 434.0f));
	m_button_down->setPos(float2(160.0f, 434.0f));

	m_button_up->setGreyed(m_row_offset == 0);
	m_button_down->setGreyed(m_row_offset >= m_max_row_offset);
	m_button_up->setVisible(m_max_row_offset > 0, false);
	m_button_down->setVisible(m_max_row_offset > 0, false);
}

void HudInventory::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);

	updateData();

}

// Retail lequip CRT (15_mission1_inventory, r3_inv, r3_loot): name, green figure with ST..LK,
// Hit Points, weapon damage / range, Armor Class with the six threshold / resistance pairs.
// `origin` is the top-left of back/lequip; shared by the inventory, loot and barter screens.
void drawRetailCharacterCrt(Canvas2D &out, float2 origin, const Actor *actor, float a) {
	if(!actor)
		return;
	const ActorInventory &inv = actor->inventory();
	const Font &small_font = res::getFont("liberation_16");
	FRect r(origin, origin + float2(401.0f, 472.0f));
	auto *sp = SinglePlayerMode::activeInstance();
	const SoldierRPG *rpg = sp ? sp->soldierRPGForEntity(actor->ref()) : nullptr;
	int max_hp = sp ? sp->soldierMaxHPForEntity(actor->ref()) :
					  (int)actor->proto().actor->hit_points;
	int special[7] = {6, 6, 6, 5, 6, 7, 5};
	if(rpg) {
		int vals[7] = {rpg->str, rpg->per, rpg->end, rpg->cha, rpg->intel, rpg->agi, rpg->lck};
		std::copy(vals, vals + 7, special);
	}
	const auto derived = rpg ? retailDerivedStats(*rpg) : game::RetailDerivedStats{};
	int ac = rpg ? derived.armor_class : special[5];
	if(!inv.armour().isDummy())
		ac += inv.armour().proto().armor_class;

	auto armDt = [&](DamageType dt) -> int {
		if(inv.armour().isDummy())
			return 0;
		return (int)std::lround(inv.armour().proto().damageThreshold(dt));
	};
	auto armDr = [&](DamageType dt) -> int {
		if(inv.armour().isDummy())
			return 0;
		return (int)std::lround(inv.armour().proto().damageResistance(dt) * 100.0f);
	};
	struct Resist {
		const char *label;
		int dt, dr;
	};
	Resist resists[6] = {
		{"Normal", armDt(DamageType::bullet), armDr(DamageType::bullet)},
		{"Fire", armDt(DamageType::fire), armDr(DamageType::fire)},
		{"Gas", armDt(DamageType::gas), armDr(DamageType::gas)},
		{"Explode", armDt(DamageType::explosive), armDr(DamageType::explosive)},
		{"Energy", max(armDt(DamageType::laser), armDt(DamageType::plasma)),
		 max(armDr(DamageType::laser), armDr(DamageType::plasma))},
		{"Electric", armDt(DamageType::electric), armDr(DamageType::electric)},
	};
	using game::RetailDamageType;
	constexpr RetailDamageType resist_types[] = {
		RetailDamageType::normal, RetailDamageType::fire, RetailDamageType::gas,
		RetailDamageType::explode, RetailDamageType::energy, RetailDamageType::electrical,
	};
	for(size_t i = 0; i < std::size(resists); i++) {
		int type = int(resist_types[i]);
		resists[i].dt += derived.thresh[type];
		resists[i].dr += derived.resist[type];
	}

	const Weapon &w = inv.weapon();
	string wname = w.isDummy() ? string("Unarmed") :
								 (w.name().empty() ? w.id() : w.name());
	// Use the default hand attack for the CRT. A spear thrust uses melee damage
	// and reach, even though the weapon can also be thrown much farther.
	int rng = w.proto().retailDisplayRange();
	int bonus = 0;
	if(auto mode = actor->validateAttackMode(none); mode && isMelee(*mode) && !w.isDummy()) {
		rng = max(1, int(std::lround(w.proto().retailModeRangeTiles(*mode))));
		if(rpg)
			bonus = derived.melee_damage;
	}
	string dmg_str;
	if(w.proto().max_dmg > 0.0f)
		dmg_str = stdFormat("Dmg: %.0f-%.0f", w.proto().min_dmg + bonus, w.proto().max_dmg + bonus);
	else
		dmg_str = stdFormat("Dmg: %d", max(1, (int)std::lround(w.estimateDamage(false))));

	// Retail CRT type is ~10 px: liberation_16 drawn at 2/3 scale
	const float k = res::textScale(0.66f);
	Color crt_col(60, 248, 0, (u8)(255 * a));
	Color crt_shadow = ColorId::transparent;
	auto text = [&](float x, float y, const string &str, bool right = false) {
		float tw = right ? float(res::textAdvance(small_font, str)) * k : 0.0f;
		out.pushViewMatrix();
		out.mulViewMatrix(translation(float3(r.x() + x - tw, r.y() + y, 0.0f)) *
						  scaling(float3(k, k, 1.0f)));
		res::drawText(small_font, out, float2(0.0f, 0.0f), {crt_col, crt_shadow}, str);
		out.popViewMatrix();
	};
	auto rule = [&](float y) {
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(FRect(r.x() + 217.0f, r.y() + y, r.x() + 362.0f, r.y() + y + 1.0f),
						  Color(60, 248, 0, (u8)(255 * a)));
		out.setMaterial({});
	};

	string name = actor->proto().id;
	if(sp)
		if(const PlayableCharacter *pc = sp->pc(sp->findPC(actor->ref())))
			name = pc->character().name();
	text(217.0f, 34.0f, name);
	rule(46.0f);

	// Green figure: the soldier's own standing sprite tinted like the CRT
	FRect fig(r.x() + 216.0f, r.y() + 50.0f, r.x() + 296.0f, r.y() + 134.0f);
	const Sprite &spr = actor->sprite();
	int seq = actor->proto().animId(Action::idle, Stance::stand, w.classId());
	if(seq < 0)
		seq = actor->proto().simpleAnimId(Action::idle, Stance::stand);
	if(!spr.isPartial() && seq >= 0 && seq < spr.size() && spr.frameCount(seq) > 0) {
		// Use the front-facing angle in the equipment display, independently of world facing.
		int dir = spr.dirCount(seq) * 6 / 8;
		// The preview breathes independently of tactical time, which can be
		// paused under an open inventory. Hold the idle pose between cycles.
		int breathe = actor->proto().animId(Action::breathe, Stance::stand, w.classId());
		int preview_seq = seq, frame = 0, preview_dir = dir;
		if(breathe >= 0 && breathe < spr.size() && spr.frameCount(breathe) > 0) {
			const int frames = spr.frameCount(breathe);
			constexpr int frames_per_second = 15;
			int tick = int(std::fmod(getTime() * frames_per_second, frames + frames_per_second));
			if(tick < frames && spr.frame(breathe, tick).id >= 0) {
				preview_seq = breathe;
				frame = tick;
				preview_dir = spr.dirCount(breathe) * 6 / 8;
			}
		}
		FRect uv;
		if(auto tex = spr.getFrame(preview_seq, frame, preview_dir, uv, actor->spriteColors())) {
			IRect rest = spr.getRect(seq, 0, dir);
			IRect pose = spr.getRect(preview_seq, frame, preview_dir);
			float2 rest_size(rest.size());
			float scale = min(1.0f, min(fig.width() / max(1.0f, rest_size.x),
									   fig.height() / max(1.0f, rest_size.y)));
			float2 sz = float2(pose.size()) * scale;
			float2 pos = fig.center() + float2(3.0f, 3.0f) - rest_size * (scale * 0.5f);
			pos = float2(int2(pos + float2(pose.min() - rest.min()) * scale));
			// Modulate the sprite itself so transparent pixels leave the CRT untouched.
			out.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			for(int row = 0; row < int(sz.y); row++) {
				float v = uv.y() + uv.height() * row / sz.y;
				FRect strip(uv.x(), v, uv.ex(), v + uv.height() / sz.y);
				float y = pos.y + row;
				FColor tint(0.22f, row % 2 ? 1.0f : 0.45f, 0.05f, a);
				FColor colors[] = {tint, tint, tint, tint};
				out.addFilledRect(FRect(pos.x, y, pos.x + sz.x, y + 1), strip, colors);
			}
			out.setMaterial({});
		}
	}
	static const char *s_stat_labels[7] = {"ST", "PE", "EN", "CH", "IN", "AG", "LK"};
	for(int i = 0; i < 7; i++) {
		text(316.0f, 58.0f + i * 10.0f, s_stat_labels[i]);
		text(352.0f, 58.0f + i * 10.0f, stdFormat("%d", special[i]), true);
	}
	text(220.0f, 140.0f, "Hit Points:");
	text(360.0f, 140.0f, stdFormat("%d/%d", actor->hitPoints(), max_hp), true);
	rule(153.0f);
	text(219.0f, 158.0f, wname);
	text(219.0f, 168.0f, dmg_str);
	text(299.0f, 168.0f, stdFormat("Rng: %d", rng));
	// Retail "Ammo: 30/30 [Ball]": the rounds loaded in the active hand's weapon (r3_inv)
	if(!w.isDummy() && w.needAmmo() && w.maxAmmo() > 0) {
		auto loaded = inv.ammo();
		string line = stdFormat("Ammo: %d/%d", loaded.count, w.maxAmmo());
		if(loaded.count > 0 && !loaded.item.isDummy())
			if(const char *variant = retailAmmoVariant(loaded.item.proto().id))
				line += stdFormat(" [%s]", variant);
		text(219.0f, 178.0f, line);
	}
	rule(192.0f);
	text(236.0f, 197.0f, stdFormat("Armor Class: %d", ac));
	for(int i = 0; i < 6; i++) {
		text(247.0f, 207.0f + i * 10.0f, resists[i].label);
		text(297.0f, 207.0f + i * 10.0f,
			 stdFormat("%d/%d%%", resists[i].dt, resists[i].dr));
	}
}

void HudInventory::onDraw(Canvas2D &out) const {
	// The retail equipment panel contains its own shading and border.
	if(auto panel = res::getGuiTexture("back/lequip")) {
		out.setMaterial({panel, ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(rect());
		out.setMaterial({});
	} else {
		HudLayer::onDraw(out);
	}

	if(canShow() && m_font) {
		const Actor *actor = m_pc_controller->actor();
		if(actor) {
			const ActorInventory &inv = actor->inventory();
			float a = alpha();

			const Font &small_font = res::getFont("liberation_16");
			auto drawSlot = [&](const FRect &slot_rect, const char *tag, const char *empty_text,
								const Item &slot_item, FColor accent, bool drop_highlight) {
				// Retail: the armour picture sits bare in the lequip recess (no frame); the
				// green frame only marks the drop target while an armour is dragged
				out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
				if(drop_highlight) {
					out.addFilledRect(slot_rect, FColor(0.08f, 0.20f, 0.08f, 0.88f * a));
					out.addRect(slot_rect, FColor(0.32f, 1.0f, 0.38f, 0.98f * a));
					out.addRect(slot_rect.inset(float2(1.0f, 1.0f)),
								FColor(0.24f, 0.88f, 0.30f, 0.80f * a));
				}

				if(!slot_item.isDummy()) {
					FRect uv_rect;
					if(auto texture = slot_item.guiImage(false, uv_rect)) {
						float2 sz(texture->size2D().x * uv_rect.width(),
								  texture->size2D().y * uv_rect.height());
						float max_w = max(12.0f, slot_rect.width() - 12.0f);
						float max_h = max(12.0f, slot_rect.height());
						if(sz.x > max_w || sz.y > max_h) {
							float scale = min(max_w / max(1.0f, sz.x), max_h / max(1.0f, sz.y));
							sz *= scale;
						}
						// The lequip recess is offset one pixel from the drop target.
						float2 center = slot_rect.center() + float2(-1, 1);
						float2 pos = float2(int2(center - sz * 0.5f));
						out.setMaterial({texture, (IColor)mulAlpha(ColorId::white, a),
										 SimpleBlendingMode::normal});
						out.addFilledRect(FRect(pos, pos + sz), uv_rect);
						out.setMaterial({});
					}
				} else {
					res::drawText(small_font, out, slot_rect,
									{Color(145, 160, 145, (u8)(200 * a)),
									 (IColor)mulAlpha(ColorId::black, a), HAlign::center,
									 VAlign::center},
									empty_text);
				}

				// Compact corner tag (1, 2) without truncated item text
				if(tag && tag[0] != '\0') {
					res::drawText(small_font, out, float2(slot_rect.x() + 4.0f, slot_rect.y() + 2.0f),
									{(IColor)mulAlpha(accent, 0.92f * a),
									 (IColor)mulAlpha(ColorId::black, a)},
									tag);
				}
			};

			bool drag_ammo = m_dragging && m_drag_item.type() == ItemType::ammo;
			bool drag_armor = m_dragging && m_drag_item.type() == ItemType::armour;
			bool drag_hand_item = m_dragging && !m_drag_item.isDummy() && !drag_armor;

			// Drop targets on the game bar's hand bays while dragging an item
			if(drag_hand_item) {
				out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
				for(int hand = 0; hand < ActorInventory::num_hands; hand++) {
					FRect bay = hand == 0 ? primarySlotRect() : secondarySlotRect();
					if(!bay.empty() && hand != m_drag_from_hand &&
					   (!drag_ammo || !inv.handEmpty(hand)))
						out.addRect(bay.inset(float2(1.0f, 1.0f)),
									FColor(0.32f, 1.0f, 0.38f, 0.90f * a));
				}
				out.setMaterial({});
			}
			FRect arm_rect = armourSlotRect();
			// Retail (15_mission1_inventory, r3_inv): gold stencil ARMOR centred on the lequip
			// plate (centre y 317), the armour picture below it (centre y 366)
			res::getFont("transformers_20")
				.draw(out,
					  FRect(arm_rect.x(), rect().y() + 305.0f, arm_rect.ex(), rect().y() + 329.0f),
					  {(IColor)mulAlpha(FColor(Color(230, 200, 75)), a),
					   (IColor)mulAlpha(ColorId::black, a), HAlign::center, VAlign::center},
					  "ARMOR");
			bool armour_lifted = m_drag_from_armour && m_dragging;
			drawSlot(arm_rect, "", "", armour_lifted ? Item() : (const Item &)inv.armour(),
					 FColor(0.42f, 0.86f, 1.0f, 1.0f), drag_armor && !armour_lifted);

			FRect r = rect();
			auto *sp = SinglePlayerMode::activeInstance();
			const SoldierRPG *rpg = sp ? sp->soldierRPGForEntity(actor->ref()) : nullptr;

			// Retail right CRT (15_mission1_inventory): name, green figure with ST..LK, Hit Points,
			// weapon damage / range, Armor Class with the six threshold / resistance pairs.
			if(m_desc_item.isDummy()) {
				drawRetailCharacterCrt(out, r.min(), actor, a);
			} else {
				// Item description in the CRT (Manual p. 20): name, then the description text
				const float k = res::textScale(0.66f);
				FRect crt = crtRect();
				Color crt_col(110, 235, 110, (u8)(255 * a));
				Color crt_shadow(0, 0, 0, (u8)(160 * a));
				string name = m_desc_item.name().empty() ? m_desc_item.id() : m_desc_item.name();
				string body = m_desc_item.proto().description;
				float wrap_w = (crt.width() - 8.0f) / k;
				float line_h = float(small_font.lineHeight()) * k;
				float y = crt.y() + 4.0f;
				auto lines = wrapTextLines(small_font, name, wrap_w);
				lines.emplace_back();
				for(auto &l : wrapTextLines(small_font, body, wrap_w))
					lines.emplace_back(std::move(l));
				for(const string &line : lines) {
					if(y + line_h > crt.ey())
						break;
					out.pushViewMatrix();
					out.mulViewMatrix(translation(float3(crt.x() + 4.0f, y, 0.0f)) *
									  scaling(float3(k, k, 1.0f)));
					res::drawText(small_font, out, float2(0.0f, 0.0f), {crt_col, crt_shadow}, line);
					out.popViewMatrix();
					y += line_h;
				}
			}

			float cur_w = inv.weight();
			float max_w = 175.0f;
			if(sp) {
				cur_w = sp->carryWeight(actor);
				if(rpg)
					max_w = sp->maxCarryWeight(*rpg);
			}
			FColor w_col = cur_w > max_w		   ? FColor(1.0f, 0.32f, 0.28f, 1.0f) :
						   cur_w > max_w * 0.80f ? FColor(1.0f, 0.80f, 0.25f, 1.0f) :
												   FColor(Color(60, 248, 0));
			// Clickable category filter bar at top-left of back/lequip.zar
			FRect fbar = filterBarRect();
			bool fhover = fbar.contains(float2(m_last_mouse_pos));
			if(fhover) {
				out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
				out.addFilledRect(fbar, FColor(0.10f, 0.26f, 0.10f, 0.45f * a));
				out.addRect(fbar, FColor(0.30f, 0.85f, 0.34f, 0.80f * a));
				out.setMaterial({});
			}
			const char *fname = s_filter_names[clamp((int)m_filter, 0, (int)InvFilter::count - 1)];
			res::drawText(small_font, out, float2(fbar.x() + 13.0f, fbar.y() + 9.0f),
							{Color(60, 248, 0, (int)(255 * a)), (IColor)mulAlpha(ColorId::black, a)},
							fname);
			if(fhover) {
				float tri_cx = floor(fbar.ex() - 12.0f);
				float tri_y = floor(fbar.center().y - 2.0f);
				FColor tri_shadow(0.0f, 0.0f, 0.0f, 0.85f * a);
				FColor tri_col(0.25f, 0.92f, 0.29f, 0.92f * a);
				out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
				for(int row = 0; row < 5; row++) {
					float half_w = float(4 - row);
					float x0 = tri_cx - half_w;
					float x1 = tri_cx + half_w + 1.0f;
					float y0 = tri_y + float(row);
					out.addFilledRect(FRect(x0 + 1.0f, y0 + 1.0f, x1 + 1.0f, y0 + 2.0f),
									  tri_shadow);
					out.addFilledRect(FRect(x0, y0, x1, y0 + 1.0f), tri_col);
				}
				out.setMaterial({});
			}

			// Retail: small green CRT type at the bottom of the bay
			string w_str = stdFormat("Total Wt: %.0f/%.0f", cur_w, max_w);
			{
				const float k = res::textScale(0.66f);
				out.pushViewMatrix();
				out.mulViewMatrix(translation(float3(r.x() + 25.0f, r.y() + 424.0f, 0.0f)) *
								  scaling(float3(k, k, 1.0f)));
				res::drawText(small_font, out, float2(0, 0),
								{(IColor)mulAlpha(w_col, a), ColorId::transparent},
								w_str);
				out.popViewMatrix();
			}

			// Dragged item ghost under cursor
			if(m_dragging && !m_drag_item.isDummy()) {
				FRect uv_rect;
				if(auto texture = m_drag_item.guiImage(true, uv_rect)) {
					float2 sz(texture->size2D().x * uv_rect.width(),
							  texture->size2D().y * uv_rect.height());
					float2 pos = (float2)(int2)(m_drag_cur_pos - sz * 0.5f);
					out.setMaterial({texture, (IColor)mulAlpha(ColorId::white, 0.85f * a),
									 SimpleBlendingMode::normal});
					out.addFilledRect(FRect(pos, pos + sz), uv_rect);
					out.setMaterial({});
				}
			}
		}
	}

}

}
