// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/inventory.h"

#include "game/actor.h"
#include "game/game_mode.h"
#include "game/pc_controller.h"
#include "game/single_player_mode.h"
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
	const float2 s_item_size(74, 58);
	const float2 s_item_desc_size(280, 300);
	const float2 s_button_size(15, 15);
	const float2 s_swap_button_size(74, 22);
	const float s_paperdoll_height = 78.0f;
	const float s_bottom_size = 30.0f;
	const float s_desc_visible_time = 1.0f;

	const int2 s_grid_size(2, 6);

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
			"buffout", "mentats", "psycho", "jet", "voodoo", "antidote", "healing_powder",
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

bool HudItemEntry::operator<(const HudItemEntry &rhs) const {
	return item.type() == rhs.item.type() ? item.name() < rhs.item.name() :
											item.type() < rhs.item.type();
}

bool HudItemEntry::operator==(const HudItemEntry &rhs) const {
	return item == rhs.item && count == rhs.count && is_equipped == rhs.is_equipped;
}

HudItemDesc::HudItemDesc(const FRect &rect) : HudLayer(rect) {
	m_anim_speed = 10.0f;
	setBackTexture("back/lequip");
}

const FRect HudItemDesc::rect() const { return targetRect(); }

float HudItemDesc::alpha() const { return m_visible_time * HudLayer::alpha(); }

void HudItemDesc::setItem(const Item &item) {
	m_item = item;
	setTitle(m_item.proto().name);
}

void HudItemDesc::onDraw(Canvas2D &out) const {
	HudLayer::onDraw(out);
	FRect rect = this->rect();

	if(!m_item.isDummy()) {
		float ypos = topOffset() + rect.y();

		FRect uv_rect;
		auto texture = m_item.guiImage(false, uv_rect);
		auto tex_size = texture->size2D();
		float2 size(tex_size.x * uv_rect.width(), tex_size.y * uv_rect.height());

		float2 pos = (float2)(int2)(float2(rect.center().x - size.x * 0.5f, ypos));
		IColor color(mulAlpha(ColorId::white, alpha()));
		out.setMaterial({texture, color, SimpleBlendingMode::normal});
		out.addFilledRect(FRect(pos, pos + size), uv_rect);

		ypos += size.y + 10.0f;
		FRect desc_rect(rect.x() + 8.0f, ypos, rect.ex() - 8.0f, rect.ey() - 8.0f);

		string params_desc;
		if(m_item.type() == ItemType::weapon)
			params_desc = Weapon(m_item).paramDesc();
		else if(m_item.type() == ItemType::ammo)
			params_desc = Ammo(m_item).paramDesc();
		else if(m_item.type() == ItemType::armour)
			params_desc = Armour(m_item).paramDesc();
		else if(m_item.type() == ItemType::other) {
			string low = m_item.id();
			for(char &c : low)
				c = (char)tolower((unsigned char)c);
			string name_low = m_item.name();
			for(char &c : name_low)
				c = (char)tolower((unsigned char)c);
			string combined = low + " " + name_low;

			TextFormatter fmt;
			if(combined.find("super_stim") != string::npos ||
			   combined.find("super stim") != string::npos) {
				fmt("Type: Medical\nEffect: Major HP heal\nNote: Delayed fatigue\n");
			} else if(combined.find("stimpak") != string::npos ||
					  combined.find("trauma") != string::npos) {
				fmt("Type: Medical\nEffect: Restores HP\n");
			} else if(combined.find("radaway") != string::npos ||
					  combined.find("rad-away") != string::npos ||
					  combined.find("rad_away") != string::npos) {
				fmt("Type: Chem\nEffect: Purges radiation\n");
			} else if(combined.find("radx") != string::npos ||
					  combined.find("rad-x") != string::npos ||
					  combined.find("rad_x") != string::npos) {
				fmt("Type: Chem\nEffect: Boosts Rad Resist\n");
			} else if(combined.find("buffout") != string::npos) {
				fmt("Type: Chem\nEffect: +2 STR, +2 END (60s)\n");
			} else if(combined.find("mentats") != string::npos) {
				fmt("Type: Chem\nEffect: +2 PER/INT/CHA (60s)\n");
			} else if(combined.find("psycho") != string::npos) {
				fmt.stdFormat("Type: Chem\nEffect: +25%% DR, -2 INT (60s)\n");
			} else if(combined.find("stealth") != string::npos) {
				fmt("Type: Utility\nEffect: +50 Sneak cloak (45s)\n");
			} else if(combined.find("mine") != string::npos) {
				fmt("Type: Explosive\nEffect: Proximity landmine\n");
			} else if(combined.find("book") != string::npos ||
					  combined.find("handbook") != string::npos ||
					  combined.find("guns_and_bullets") != string::npos ||
					  combined.find("electronics") != string::npos) {
				fmt("Type: Skill Book\nEffect: +5 permanent skill\n");
			} else if(combined.find("first_aid") != string::npos ||
					  combined.find("doctor") != string::npos ||
					  combined.find("medkit") != string::npos) {
				fmt("Type: Medical Kit\nEffect: Field healing\n");
			} else if(combined.find("lockpick") != string::npos ||
					  combined.find("tool") != string::npos ||
					  combined.find("repair") != string::npos) {
				fmt("Type: Tool\nEffect: Lockpick / Repair\n");
			} else {
				fmt("Type: Utility / Misc\n");
			}
			if(!m_item.proto().description.empty())
				fmt("%\n", m_item.proto().description);
			fmt.stdFormat("Weight: %.1f lbs\n", m_item.weight());
			params_desc = string(fmt.text());
		}

		const Font &desc_font = res::getFont("liberation_16");
		float line_h = max(16.0f, float(desc_font.lineHeight()) + 1.0f);
		float ty = desc_rect.y();
		for(const string &line : wrapTextLines(desc_font, params_desc, desc_rect.width())) {
			if(ty + line_h > desc_rect.ey())
				break;
			if(!line.empty())
				desc_font.draw(out, float2(desc_rect.x(), ty), {titleColor(), titleShadowColor()},
							   line);
			ty += line_h;
		}
	}
}

HudItemButton::HudItemButton(const FRect &rect) : HudButton(rect), m_drop_count(-1) {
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
	HudButton::onDraw(out);
	FRect rect = this->rect();

	if(!m_entry.item.isDummy()) {
		FRect uv_rect;
		auto texture = m_entry.item.guiImage(true, uv_rect);
		auto tex_size = texture->size2D();
		float2 size(tex_size.x * uv_rect.width(), tex_size.y * uv_rect.height());

		float2 pos = (float2)(int2)(rect.center() - size / 2);
		out.setMaterial({texture, ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(FRect(pos, pos + size), uv_rect);

		if(m_entry.count > 1)
			m_font->draw(out, rect, {textColor(), textShadowColor(), HAlign::right},
						 format("%", m_entry.count));
		if(isDropping())
			m_font->draw(out, rect,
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
	: HudLayer(target_rect), m_out_of_item_time(s_desc_visible_time), m_row_offset(0) {
	setTitle("");
	setBackTexture("back/lequip");

	// Dock 2x6 item grid cleanly inside the left recessed bay of back/lequip.zar (401x472)
	for(int y = 0; y < s_grid_size.y; y++)
		for(int x = 0; x < s_grid_size.x; x++) {
			float2 pos(20.0f + x * (s_item_size.x + 6.0f), 44.0f + y * (s_item_size.y + 4.0f));
			PHudItemButton item(new HudItemButton(FRect(pos, pos + s_item_size)));

			attach(item);
			m_buttons.emplace_back(std::move(item));
		}

	m_button_swap = make_shared<HudClickButton>(
		FRect(float2(214.0f, 162.0f), float2(214.0f, 162.0f) + s_swap_button_size));
	m_button_swap->setLabel("SWAP");
	m_button_swap->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	attach(m_button_swap);

	m_button_done =
		make_shared<HudClickButton>(FRect(float2(286.0f, 424.0f), float2(368.0f, 450.0f)));
	m_button_done->setLabel(locale::get("genericGui_done", "DONE"));
	m_button_done->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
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

	m_item_desc =
		make_shared<HudItemDesc>(FRect(s_item_desc_size) + float2(layer_spacing, layer_spacing));
	m_item_desc->setVisible(false, false);
}

HudInventory::~HudInventory() {}

bool HudInventory::canShow() const { return m_pc_controller && m_pc_controller->actor(); }

void HudInventory::setVisible(bool is_visible, bool animate) {
	if(!is_visible)
		cancelDrag();
	HudLayer::setVisible(is_visible, animate);
}

void HudInventory::cancelDrag() {
	m_drag_pending = false;
	m_dragging = false;
	m_drag_source_btn = nullptr;
	m_drag_item = Item();
}

FRect HudInventory::filterBarRect() const {
	FRect r = rect();
	return FRect(r.x() + 18.0f, r.y() + 10.0f, r.x() + 178.0f, r.y() + 34.0f);
}

FRect HudInventory::primarySlotRect() const {
	FRect r = rect();
	return FRect(r.x() + 214.0f, r.y() + 42.0f, r.x() + 368.0f, r.y() + 92.0f);
}

FRect HudInventory::secondarySlotRect() const {
	FRect r = rect();
	return FRect(r.x() + 214.0f, r.y() + 102.0f, r.x() + 368.0f, r.y() + 152.0f);
}

FRect HudInventory::armourSlotRect() const {
	FRect r = rect();
	return FRect(r.x() + 222.0f, r.y() + 348.0f, r.x() + 356.0f, r.y() + 406.0f);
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

bool HudInventory::performWeaponSwap() {
	if(!canShow())
		return false;
	const Actor *actor = m_pc_controller->actor();
	if(!actor || actor->isDead() || actor->isDying()) {
		playSound(HudSound::error);
		return false;
	}
	SinglePlayerMode *sp = dynamic_cast<SinglePlayerMode *>(
		const_cast<GameMode *>(m_pc_controller->world().gameMode()));
	float swap_ap_cost = 0.0f;
	if(sp) {
		if(sp->isEnemyTurn()) {
			playSound(HudSound::error);
			return false;
		}
		const SoldierRPG *rpg = sp->soldierRPGForEntity(actor->ref());
		if(rpg && (rpg->unconscious || rpg->kia)) {
			playSound(HudSound::error);
			return false;
		}
		CombatMode cm = sp->combatMode();
		if(cm == CombatMode::turn_based || cm == CombatMode::itb) {
			swap_ap_cost = 2.0f;
			if(rpg) {
				for(const auto &perk : rpg->perks) {
					if(perk == "Quick Pockets") {
						swap_ap_cost = 1.0f;
						break;
					}
				}
			}
			if(rpg && rpg->ap < swap_ap_cost) {
				playSound(HudSound::error);
				return false;
			}
		}
	}
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	if(inv.swapWeapons()) {
		if(sp && swap_ap_cost > 0.0f)
			sp->spendAP(swap_ap_cost, false);
		playSound(HudSound::item_equip);
		updateData();
		return true;
	}
	playSound(HudSound::error);
	return false;
}

bool HudInventory::equipToSecondarySlot(const Item &weapon_item) {
	if(!canShow() || weapon_item.isDummy() || weapon_item.type() != ItemType::weapon)
		return false;
	const Actor *actor = m_pc_controller->actor();
	if(!actor || actor->isDead() || actor->isDying())
		return false;

	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	if(!inv.secondaryWeapon().isDummy() && inv.secondaryWeapon() == weapon_item)
		return true;
	if(!inv.weapon().isDummy() && inv.weapon() == weapon_item)
		return performWeaponSwap();

	int id = inv.find(weapon_item);
	if(id == -1)
		return false;

	Weapon old_pri = inv.weapon();
	if(!inv.secondaryWeapon().isDummy()) {
		// Move old primary into secondary temporarily, unequip old secondary, equip new, swap back
		inv.swapWeapons();
		inv.unequip(ItemType::weapon);
		int new_id = inv.find(weapon_item);
		if(new_id == -1 || !inv.equip(new_id, 1))
			return false;
		inv.swapWeapons();
		return true;
	}

	// Secondary slot is currently empty
	if(old_pri.isDummy()) {
		m_pc_controller->equipItem(weapon_item);
		return true;
	}

	if(!inv.equip(id, 1))
		return false;
	// Now weapon_item is in primary and old_pri is in backpack; swap to place weapon_item in secondary
	inv.swapWeapons();
	if(inv.weapon() != old_pri) {
		int old_pri_id = inv.find(old_pri);
		if(old_pri_id != -1)
			inv.equip(old_pri_id, 1);
	}
	if(inv.weapon().needAmmo() && inv.weapon().maxAmmo() > 0 && inv.ammo().count == 0) {
		int aid = inv.findAmmo(inv.weapon());
		if(aid != -1)
			inv.equip(aid, inv.weapon().maxAmmo());
	}
	return true;
}

bool HudInventory::onInput(const InputEvent &event) {
	if(event.isMouseOverEvent() && !isMouseOver(event))
		m_out_of_item_time = s_desc_visible_time;
	if(event.isMouseEvent()) {
		m_last_mouse_pos = event.mousePos();
		float2 mpos = float2(event.mousePos());
		if(m_drag_pending) {
			m_drag_cur_pos = mpos;
			if(!m_dragging && length(mpos - m_drag_start_pos) > 6.0f)
				m_dragging = true;
		} else if(canShow() && isVisible()) {
			// Hovering over equipped slots shows their item description too
			const Actor *actor = m_pc_controller->actor();
			if(actor) {
				const ActorInventory &inv = actor->inventory();
				if(primarySlotRect().contains(mpos) && !inv.weapon().isDummy()) {
					m_item_desc->setItem(inv.weapon());
					m_out_of_item_time = 0.0f;
				} else if(secondarySlotRect().contains(mpos) && !inv.secondaryWeapon().isDummy()) {
					m_item_desc->setItem(inv.secondaryWeapon());
					m_out_of_item_time = 0.0f;
				} else if(armourSlotRect().contains(mpos) && !inv.armour().isDummy()) {
					m_item_desc->setItem(inv.armour());
					m_out_of_item_time = 0.0f;
				}
			}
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
		cancelDrag();

		if(was_dragging && !dragged.isDummy()) {
			if(primarySlotRect().contains(mpos)) {
				if((dragged.type() == ItemType::weapon || dragged.type() == ItemType::ammo) &&
				   m_pc_controller->canEquipItem(dragged)) {
					if(dragged.type() != ItemType::ammo)
						playSound(HudSound::item_equip);
					m_pc_controller->equipItem(dragged);
				} else {
					playSound(HudSound::error);
				}
			} else if(secondarySlotRect().contains(mpos)) {
				if(dragged.type() == ItemType::weapon && equipToSecondarySlot(dragged))
					playSound(HudSound::item_equip);
				else
					playSound(HudSound::error);
			} else if(armourSlotRect().contains(mpos)) {
				if(dragged.type() == ItemType::armour && m_pc_controller->canEquipItem(dragged)) {
					playSound(HudSound::item_equip);
					m_pc_controller->equipItem(dragged);
				} else {
					playSound(HudSound::error);
				}
			}
			updateData();
			return true;
		}

		// Short click (not dragged): dispatch normal equip / unequip / use_item
		if(src_btn && !dragged.isDummy()) {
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

		// Clickable category filter bar at top-left of back/lequip.zar
		if(filterBarRect().contains(mpos)) {
			m_filter = (InvFilter)(((int)m_filter + 1) % (int)InvFilter::count);
			m_row_offset = 0;
			playSound(HudSound::button);
			updateData();
			needsLayout();
			return true;
		}

		if(armourSlotRect().contains(mpos)) {
			const Actor *actor = m_pc_controller->actor();
			if(actor && !actor->inventory().armour().isDummy()) {
				m_pc_controller->unequipItem(actor->inventory().armour());
				playSound(HudSound::item_equip);
				updateData();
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

	if(event.mouseButtonDown(InputButton::right)) {
		float2 mpos = float2(event.mousePos());
		if(armourSlotRect().contains(mpos)) {
			const Actor *actor = m_pc_controller->actor();
			if(actor && !actor->inventory().armour().isDummy()) {
				m_pc_controller->unequipItem(actor->inventory().armour());
				playSound(HudSound::item_equip);
				updateData();
			}
			return true;
		}
		if(primarySlotRect().contains(mpos) || secondarySlotRect().contains(mpos)) {
			performWeaponSwap();
			return true;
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
		if(m_button_swap.get() == event.source) {
			performWeaponSwap();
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
		if(event.type == HudEvent::item_focused) {
			m_item_desc->setItem(item);
			m_out_of_item_time = 0.0f;
		}
		if(event.type == HudEvent::item_unequip) {
			playSound(HudSound::item_equip);
			m_pc_controller->unequipItem(item);
		}
		if(event.type == HudEvent::item_equip) {
			if(item.type() == ItemType::other) {
				playSound(HudSound::button);
				handleEvent(item_button, HudEvent::use_item);
				return true;
			} else if(m_pc_controller->canEquipItem(item)) {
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

void HudInventory::updateData() {
	vector<HudItemEntry> new_entries;

	if(!canShow())
		return;

	const Actor *actor = m_pc_controller->actor();
	const ActorInventory inventory = actor ? actor->inventory() : ActorInventory();

	game::ActorInventory temp = inventory;
	temp.unequip(ItemType::armour);
	temp.unequip(ItemType::ammo);
	temp.unequip(ItemType::weapon);

	new_entries.reserve(temp.size() + 1);
	bool has_secondary = false;
	const Weapon &sec = temp.secondaryWeapon();
	for(int n = 0; n < temp.size(); n++) {
		if(!matchesFilter(temp[n].item))
			continue;
		bool is_equipped = inventory.armour() == temp[n].item ||
						   inventory.weapon() == temp[n].item ||
						   (!sec.isDummy() && sec == temp[n].item) ||
						   (inventory.ammo().item == temp[n].item && inventory.ammo().count);
		if(!sec.isDummy() && sec == temp[n].item)
			has_secondary = true;
		new_entries.emplace_back(HudItemEntry{temp[n].item, temp[n].count, is_equipped});
	}
	if(!sec.isDummy() && !has_secondary && matchesFilter(sec))
		new_entries.emplace_back(HudItemEntry{sec, 1, true});

	std::sort(new_entries.begin(), new_entries.end());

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

	if(m_button_swap) {
		m_button_swap->setPos(float2(214.0f, 162.0f));
		m_button_swap->setVisible(canShow(), false);
	}
	if(m_button_done) {
		m_button_done->setPos(float2(286.0f, 424.0f));
		m_button_done->setVisible(canShow(), false);
	}

	m_button_up->setPos(float2(142.0f, 434.0f));
	m_button_down->setPos(float2(160.0f, 434.0f));

	m_button_up->setGreyed(m_row_offset == 0);
	m_button_down->setGreyed(m_row_offset >= m_max_row_offset);
	m_button_up->setVisible(!m_entries.empty());
	m_button_down->setVisible(!m_entries.empty());
}

void HudInventory::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);

	updateData();

	FRect cur_rect = rect();
	FRect desc_rect(float2(m_item_desc->targetRect().width(), cur_rect.height()));
	desc_rect += float2(cur_rect.ex() + layer_spacing, cur_rect.y());
	m_item_desc->setRect(desc_rect);

	m_out_of_item_time += time_diff;
	m_item_desc->setVisible(isVisible() && !isHiding() && !m_dragging &&
							m_out_of_item_time < s_desc_visible_time);
	m_item_desc->update(time_diff);
	m_item_desc->layout();
}

void HudInventory::onDraw(Canvas2D &out) const {
	HudLayer::onDraw(out);

	if(canShow() && m_font) {
		const Actor *actor = m_pc_controller->actor();
		if(actor) {
			const ActorInventory &inv = actor->inventory();
			float a = alpha();

			const Font &small_font = res::getFont("liberation_16");
			auto drawSlot = [&](const FRect &slot_rect, const char *tag, const char *empty_text,
								const Item &slot_item, FColor accent, bool drop_highlight) {
				out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
				out.addFilledRect(slot_rect, drop_highlight ?
												 FColor(0.08f, 0.20f, 0.08f, 0.88f * a) :
												 FColor(0.03f, 0.06f, 0.04f, 0.82f * a));
				out.addRect(slot_rect, drop_highlight ? FColor(0.32f, 1.0f, 0.38f, 0.98f * a) :
														mulAlpha(accent, 0.85f * a));
				if(drop_highlight)
					out.addRect(slot_rect.inset(float2(1.0f, 1.0f)),
								FColor(0.24f, 0.88f, 0.30f, 0.80f * a));

				if(!slot_item.isDummy()) {
					FRect uv_rect;
					if(auto texture = slot_item.guiImage(false, uv_rect)) {
						float2 sz(texture->size2D().x * uv_rect.width(),
								  texture->size2D().y * uv_rect.height());
						float max_w = max(12.0f, slot_rect.width() - 12.0f);
						float max_h = max(12.0f, slot_rect.height() - 10.0f);
						if(sz.x > max_w || sz.y > max_h) {
							float scale = min(max_w / max(1.0f, sz.x), max_h / max(1.0f, sz.y));
							sz *= scale;
						}
						float2 pos = (float2)(int2)(slot_rect.center() - sz * 0.5f);
						out.setMaterial({texture, (IColor)mulAlpha(ColorId::white, a),
										 SimpleBlendingMode::normal});
						out.addFilledRect(FRect(pos, pos + sz), uv_rect);
						out.setMaterial({});
					}
				} else {
					small_font.draw(out, slot_rect,
									{Color(145, 160, 145, (u8)(200 * a)),
									 (IColor)mulAlpha(ColorId::black, a), HAlign::center,
									 VAlign::center},
									empty_text);
				}

				// Compact corner tag (1, 2) without truncated item text
				if(tag && tag[0] != '\0') {
					small_font.draw(out, float2(slot_rect.x() + 4.0f, slot_rect.y() + 2.0f),
									{(IColor)mulAlpha(accent, 0.92f * a),
									 (IColor)mulAlpha(ColorId::black, a)},
									tag);
				}
			};

			bool drag_weapon = m_dragging && m_drag_item.type() == ItemType::weapon;
			bool drag_ammo = m_dragging && m_drag_item.type() == ItemType::ammo;
			bool drag_armor = m_dragging && m_drag_item.type() == ItemType::armour;

			drawSlot(primarySlotRect(), "1", "Unarmed", inv.weapon(),
					 FColor(0.45f, 1.0f, 0.55f, 1.0f), drag_weapon || drag_ammo);
			drawSlot(secondarySlotRect(), "2", "Empty", inv.secondaryWeapon(),
					 FColor(0.95f, 0.84f, 0.36f, 1.0f), drag_weapon);
			FRect arm_rect = armourSlotRect();
			// Retail (15_mission1_inventory): gold stencil ARMOR centred on the plate above the slot
			res::getFont("transformers_20")
				.draw(out,
					  FRect(arm_rect.x(), arm_rect.y() - 22.0f, arm_rect.ex(), arm_rect.y() - 1.0f),
					  {(IColor)mulAlpha(FColor(0.88f, 0.75f, 0.30f, 1.0f), a),
					   (IColor)mulAlpha(ColorId::black, a), HAlign::center, VAlign::center},
					  "ARMOR");
			drawSlot(arm_rect, "", "None", inv.armour(),
					 FColor(0.42f, 0.86f, 1.0f, 1.0f), drag_armor);

			FRect r = rect();
			auto *sp = SinglePlayerMode::activeInstance();
			const SoldierRPG *rpg = sp ? sp->soldierRPGForEntity(actor->ref()) : nullptr;

			// Compact green CRT stats readout in right bay below SWAP (y=190..328)
			{
				FRect crt(r.x() + 212.0f, r.y() + 190.0f, r.x() + 370.0f, r.y() + 328.0f);
				out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
				out.addFilledRect(crt, FColor(0.02f, 0.06f, 0.02f, 0.90f * a));
				out.addRect(crt, FColor(0.24f, 0.62f, 0.24f, 0.90f * a));

				int max_hp = sp ? sp->soldierMaxHPForEntity(actor->ref()) :
								  (int)actor->proto().actor->hit_points;
				int s_str = rpg ? rpg->str : 6;
				int s_per = rpg ? rpg->per : 6;
				int s_end = rpg ? rpg->end : 6;
				int s_chr = rpg ? rpg->cha : 5;
				int s_int = rpg ? rpg->intel : 6;
				int s_agi = rpg ? rpg->agi : 7;
				int s_lck = rpg ? rpg->lck : 5;

				int ac = s_agi;
				if(!inv.armour().isDummy())
					ac += inv.armour().proto().armor_class;
				bool is_prone = (actor->stance() == Stance::prone);
				if(is_prone)
					ac += 4;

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
				int dt_norm = armDt(DamageType::bullet);
				int dt_fire = armDt(DamageType::fire);
				int dt_expl = armDt(DamageType::explosive);
				int dt_enrg = max(armDt(DamageType::laser), armDt(DamageType::plasma));
				int dt_elec = armDt(DamageType::electric);
				int dt_gas = (!inv.armour().isDummy() &&
							  (inv.armour().proto().class_id == ArmourClass::environmental ||
							   inv.armour().proto().class_id == ArmourClass::power)) ?
								 2 :
								 0;
				int dr_norm = armDr(DamageType::bullet);
				int dr_fire = armDr(DamageType::fire);
				int dr_expl = armDr(DamageType::explosive);
				int dr_enrg = max(armDr(DamageType::laser), armDr(DamageType::plasma));
				int dr_elec = armDr(DamageType::electric);
				int dr_gas = clamp(s_end * 5 +
									   (!inv.armour().isDummy() &&
												(inv.armour().proto().class_id ==
													 ArmourClass::environmental ||
												 inv.armour().proto().class_id ==
													 ArmourClass::power) ?
											30 :
											0),
								   0, 95);

				const Weapon &w = inv.weapon();
				string dmg_str;
				if(w.proto().max_dmg > 0.0f)
					dmg_str = stdFormat("Dmg:%.0f-%.0f", w.proto().min_dmg, w.proto().max_dmg);
				else
					dmg_str = stdFormat("Dmg:%d", max(1, (int)std::lround(w.estimateDamage(false))));
				int rng = (int)std::lround(w.hasRangedAttack() ? w.proto().ranged_range :
																 w.proto().melee_range);
				string ammo_str = w.proto().max_ammo > 0 ?
									  stdFormat("Am:%d/%d", inv.ammo().count, w.proto().max_ammo) :
									  string("Am:--");

				// Horizontal CRT divider separating core stats from 6 damage resistances
				float div_y = crt.y() + 72.0f;
				out.addFilledRect(FRect(crt.x() + 5.0f, div_y, crt.ex() - 5.0f, div_y + 1.0f),
								  FColor(0.20f, 0.56f, 0.22f, 0.85f * a));
				out.setMaterial({});

				Color crt_col(130, 245, 135, (u8)(255 * a));
				Color crt_dim(96, 215, 108, (u8)(255 * a));
				Color crt_shadow(0, 0, 0, (u8)(255 * a));
				float lx = crt.x() + 5.0f;
				float rx = crt.ex() - 5.0f;
				float y0 = crt.y() + 4.0f;

				// Row 0: HP & AC
				small_font.draw(out, float2(lx, y0), {crt_col, crt_shadow},
								stdFormat("HP:%d/%d", actor->hitPoints(), max_hp));
				small_font.draw(out, FRect(lx, y0, rx, y0 + 16.0f),
								{crt_col, crt_shadow, HAlign::right, VAlign::top},
								is_prone ? stdFormat("AC:%d+", ac) : stdFormat("AC:%d", ac));

				// Row 1 & 2: Compact SPECIAL summary + Range (no overlap even with 2-digit stats)
				small_font.draw(out, float2(lx, y0 + 16.0f), {crt_dim, crt_shadow},
								stdFormat("S:%d P:%d E:%d C:%d", s_str, s_per, s_end, s_chr));
				small_font.draw(out, float2(lx, y0 + 32.0f), {crt_dim, crt_shadow},
								stdFormat("I:%d A:%d L:%d", s_int, s_agi, s_lck));
				small_font.draw(out, FRect(lx, y0 + 32.0f, rx, y0 + 48.0f),
								{crt_col, crt_shadow, HAlign::right, VAlign::top},
								stdFormat("R:%d", rng));

				// Row 3: Weapon Damage & Ammo
				small_font.draw(out, float2(lx, y0 + 48.0f), {crt_col, crt_shadow}, dmg_str);
				small_font.draw(out, FRect(lx, y0 + 48.0f, rx, y0 + 64.0f),
								{crt_col, crt_shadow, HAlign::right, VAlign::top}, ammo_str);

				// Rows 4-6: Compact 2-column DT/DR% readout (fits 2-digit Power Armor DT/DR cleanly)
				float col0_x = crt.x() + 4.0f;
				float col1_x = crt.x() + 80.0f;
				float ry = div_y + 5.0f;
				small_font.draw(out, float2(col0_x, ry), {crt_col, crt_shadow},
								stdFormat("Nm:%d/%d%%", dt_norm, dr_norm));
				small_font.draw(out, float2(col1_x, ry), {crt_col, crt_shadow},
								stdFormat("Ex:%d/%d%%", dt_expl, dr_expl));
				ry += 18.0f;
				small_font.draw(out, float2(col0_x, ry), {crt_col, crt_shadow},
								stdFormat("Fr:%d/%d%%", dt_fire, dr_fire));
				small_font.draw(out, float2(col1_x, ry), {crt_col, crt_shadow},
								stdFormat("En:%d/%d%%", dt_enrg, dr_enrg));
				ry += 18.0f;
				small_font.draw(out, float2(col0_x, ry), {crt_col, crt_shadow},
								stdFormat("Gs:%d/%d%%", dt_gas, dr_gas));
				small_font.draw(out, float2(col1_x, ry), {crt_col, crt_shadow},
								stdFormat("El:%d/%d%%", dt_elec, dr_elec));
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
												   FColor(0.65f, 0.96f, 0.68f, 1.0f);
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
			small_font.draw(out, float2(fbar.x() + 8.0f, fbar.y() + 4.0f),
							{Color(65, 235, 75, (int)(255 * a)), (IColor)mulAlpha(ColorId::black, a)},
							fname);
			// Crisp stepped downward triangle dropdown glyph
			{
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

			string w_str = stdFormat("Total Wt: %.0f/%.0f", cur_w, max_w);
			small_font.draw(out, float2(r.x() + 20.0f, r.y() + 432.0f),
							{(IColor)mulAlpha(w_col, a), (IColor)mulAlpha(ColorId::black, a)},
							w_str);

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

	m_item_desc->draw(out);
}

}
