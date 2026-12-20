// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/mp_equip.h"

#include "game/armour.h"
#include "game/item.h"
#include "game/mp_options.h"
#include "game/weapon.h"
#include "io/retail_widgets.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/sys/input.h>

namespace hud {

using namespace io::retail_ui;

namespace {
	// Regions of back/equip.zar (800x600 pixels)
	const FRect s_portrait(62.0f, 35.0f, 140.0f, 138.0f);
	const FRect s_slots[3] = {{29.0f, 171.0f, 173.0f, 237.0f},
							  {29.0f, 274.0f, 173.0f, 340.0f},
							  {29.0f, 377.0f, 173.0f, 442.0f}};
	const FRect s_inv_title(228.0f, 14.0f, 386.0f, 32.0f);
	const FRect s_inv_pane(231.0f, 41.0f, 385.0f, 432.0f);
	const FRect s_store_title(628.0f, 14.0f, 786.0f, 32.0f);
	const FRect s_store_pane(631.0f, 41.0f, 785.0f, 432.0f);
	const FRect s_crt(432.0f, 42.0f, 588.0f, 266.0f);
	const FRect s_plate(462.0f, 484.0f, 790.0f, 590.0f);
	const float2 s_cell(77.0f, 48.0f);
	const int s_cols = 2, s_rows = 8;

	const Color s_yellow(196, 160, 40), s_green(60, 248, 0), s_white(255, 255, 255);

	Maybe<game::Item> itemOf(const string &path) {
		auto proto = game::mpItemProto(path);
		if(!proto.isValid())
			return none;
		return game::Item(proto);
	}
	Maybe<game::ItemType> typeOf(const string &path) {
		if(auto item = itemOf(path))
			return item->type();
		return none;
	}

	void drawItemSprite(Canvas2D &canvas, const string &path, const FRect &box, bool small) {
		auto item = itemOf(path);
		if(!item || item->isDummy())
			return;
		FRect uv;
		auto tex = item->guiImage(small, uv);
		if(!tex)
			return;
		float2 size(tex->size2D().x * uv.width(), tex->size2D().y * uv.height());
		float scale = min(1.0f, min(box.width() / max(size.x, 1.0f), box.height() / max(size.y, 1.0f)));
		size *= scale;
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(box.center() - size * 0.5f, box.center() + size * 0.5f), uv);
		canvas.setMaterial({});
	}

	// Inventory pane groups identical items into one cell ("x N", as the retail inventory)
	struct Stack {
		string path;
		vector<int> indices;
	};
	vector<Stack> stacks(const vector<string> &items) {
		vector<Stack> out;
		for(int n = 0; n < (int)items.size(); n++) {
			auto it = std::find_if(out.begin(), out.end(), [&](const Stack &s) { return s.path == items[n]; });
			if(it == out.end())
				out.push_back({items[n], {n}});
			else
				it->indices.push_back(n);
		}
		return out;
	}
}

MpEquipScreen::MpEquipScreen(int2 window_size, vector<game::CustomSoldierDef> *squad,
							 int active_slot, int point_budget)
	: m_window_size(window_size), m_squad(squad), m_point_budget(point_budget) {
	m_active = clamp(active_slot, 0, max(0, (int)m_squad->size() - 1));
	m_cats = game::mpStoreCategories();
	if(m_squad->empty())
		m_open = false;
}

FRect MpEquipScreen::map(const FRect &r) const {
	float2 vp(m_window_size);
	float scale = min(1.0f, min(vp.x / 800.0f, vp.y / 600.0f));
	float2 origin = (vp - float2(800.0f, 600.0f) * scale) * 0.5f;
	return FRect(origin + r.min() * scale, origin + r.max() * scale);
}

vector<string> MpEquipScreen::storeItems() const {
	vector<string> out;
	if(m_cats.empty())
		return out;
	const string &cat = m_cats[clamp(m_cat, 0, (int)m_cats.size() - 1)];
	for(const auto &item : game::mpStoreItems())
		if(game::mpItemCategory(item) == cat)
			out.push_back(item);
	return out;
}

std::array<int, 3> MpEquipScreen::slotItems(const game::CustomSoldierDef &def) {
	auto hands = game::mpSoldierHands(def);
	std::array<int, 3> out = {hands[0], hands[1], -1};
	for(int n = 0; n < (int)def.items.size() && out[2] == -1; n++)
		if(typeOf(def.items[n]) == game::ItemType::armour)
			out[2] = n;
	return out;
}

bool MpEquipScreen::placeInSlot(game::CustomSoldierDef &def, int idx, int slot) {
	auto &items = def.items;
	if(idx < 0 || idx >= (int)items.size() || slot < 0 || slot > 2)
		return false;
	auto type = typeOf(items[idx]);
	if(!type || (slot == 2) != (*type == game::ItemType::armour))
		return false;
	if(slot == 2) {
		// ARMOR: the first armour of the list
		auto hands = game::mpSoldierHands(def);
		string item = items[idx];
		int count = idx < (int)def.item_counts.size() ? def.item_counts[idx] : 0;
		int value = idx < (int)def.item_values.size() ? def.item_values[idx] : 0;
		game::mpEraseSoldierItem(def, idx);
		if(!def.explicit_hands) { // keep the shown hands when the order changes
			def.explicit_hands = true;
			for(int h = 0; h < 2; h++)
				def.hands[h] = hands[h] == -1 ? -1 : hands[h] > idx ? hands[h] - 1 : hands[h];
		}
		game::mpInsertSoldierItem(def, 0, item, count, value);
		for(int &h : def.hands)
			h = h == -1 ? -1 : h + 1;
		return true;
	}
	if(!def.explicit_hands) {
		auto hands = game::mpSoldierHands(def);
		def.explicit_hands = true;
		def.hands[0] = hands[0];
		def.hands[1] = hands[1];
	}
	// The item leaves the other hand if it was there; what the slot held goes to the backpack
	if(def.hands[1 - slot] == idx)
		def.hands[1 - slot] = -1;
	def.hands[slot] = idx;
	return true;
}

void MpEquipScreen::buy(const string &item, int slot) {
	auto &s = soldier();
	if(item.empty() || (int)s.items.size() >= game::CustomSoldierDef::kMaxItems)
		return;
	s.items.push_back(item);
	if(slot != -1)
		placeInSlot(s, (int)s.items.size() - 1, slot);
	m_changed = true;
	m_selected = item;
	m_status = format("+ % (% Pts)", game::mpItemName(item), game::mpItemValue(item));
}

void MpEquipScreen::sell(int index) {
	auto &s = soldier();
	if(index < 0 || index >= (int)s.items.size())
		return;
	m_status = format("- %", game::mpItemName(s.items[index]));
	game::mpEraseSoldierItem(s, index);
	m_changed = true;
}

MpEquipScreen::Hit MpEquipScreen::hitTest(float2 pos) const {
	for(int n = 0; n < 3; n++)
		if(inRect(pos, map(s_slots[n])))
			return {Pane::slot, n};
	auto cellAt = [&](const FRect &pane, int scroll, int count) {
		FRect p = map(pane);
		if(!inRect(pos, p))
			return -2; // outside
		float2 cell = s_cell * (p.width() / s_inv_pane.width());
		int col = int((pos.x - p.x()) / cell.x), row = int((pos.y - p.y()) / cell.y);
		if(col >= s_cols || row >= s_rows)
			return -1;
		int idx = (scroll + row) * s_cols + col;
		return idx < count ? idx : -1;
	};
	auto inv = stacks(soldier().items);
	if(int idx = cellAt(s_inv_pane, m_inv_scroll, (int)inv.size()); idx != -2)
		return {Pane::inventory, idx};
	if(int idx = cellAt(s_store_pane, m_store_scroll, (int)storeItems().size()); idx != -2)
		return {Pane::store, idx};
	return {};
}

bool MpEquipScreen::handleInput(const InputEvent &event) {
	if(!m_open)
		return false;
	if(event.isMouseEvent())
		m_mouse_pos = float2(event.mousePos());
	auto &s = soldier();
	auto inv = stacks(s.items);
	auto store = storeItems();
	auto cyclesoldier = [&](int dir) {
		int count = (int)m_squad->size();
		m_active = (m_active + dir + count) % max(1, count);
		m_inv_scroll = 0;
	};
	auto cycleCat = [&](int dir) {
		if(m_cats.empty())
			return;
		m_cat = (m_cat + dir + (int)m_cats.size()) % (int)m_cats.size();
		m_store_scroll = 0;
	};

	if(event.keyDown(InputKey::esc) || event.keyDown(InputKey::enter) ||
	   event.keyDown(InputKey::kp_enter)) {
		m_open = false;
		return true;
	}
	if(event.keyDown(InputKey::pageup) || event.keyDown(InputKey::pagedown)) {
		cyclesoldier(event.keyDown(InputKey::pageup) ? -1 : 1);
		return true;
	}
	if(event.keyDown(InputKey::left) || event.keyDown(InputKey::right)) {
		cycleCat(event.keyDown(InputKey::left) ? -1 : 1);
		return true;
	}
	if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
		int dir = event.mouseWheel() > 0 ? -1 : 1;
		if(inRect(m_mouse_pos, map(s_inv_pane)))
			m_inv_scroll = clamp(m_inv_scroll + dir, 0, max(0, ((int)inv.size() + 1) / s_cols - s_rows));
		else if(inRect(m_mouse_pos, map(s_store_pane)))
			m_store_scroll = clamp(m_store_scroll + dir, 0, max(0, ((int)store.size() + 1) / s_cols - s_rows));
		return true;
	}

	if(event.mouseButtonDown(InputButton::right)) {
		if(inRect(m_mouse_pos, map(s_store_title)))
			cycleCat(-1);
		else if(inRect(m_mouse_pos, map(s_portrait)))
			cyclesoldier(-1);
		return true;
	}
	if(event.mouseButtonDown(InputButton::left)) {
		// BACK button and soldier arrows on the bottom plate
		FRect plate = map(s_plate);
		FRect back(plate.ex() - 140.0f, plate.ey() - 34.0f, plate.ex() - 10.0f, plate.ey() - 10.0f);
		FRect prev(plate.x() + 10.0f, plate.ey() - 34.0f, plate.x() + 90.0f, plate.ey() - 10.0f);
		FRect next(plate.x() + 96.0f, plate.ey() - 34.0f, plate.x() + 176.0f, plate.ey() - 10.0f);
		if(inRect(m_mouse_pos, back)) {
			m_open = false;
			return true;
		}
		if(inRect(m_mouse_pos, prev) || inRect(m_mouse_pos, next)) {
			cyclesoldier(inRect(m_mouse_pos, prev) ? -1 : 1);
			return true;
		}
		if(inRect(m_mouse_pos, map(s_store_title))) {
			cycleCat(1);
			return true;
		}
		if(inRect(m_mouse_pos, map(s_portrait))) {
			cyclesoldier(1);
			return true;
		}
		Hit hit = hitTest(m_mouse_pos);
		m_press = hit;
		m_press_pos = m_mouse_pos;
		m_dragging = false;
		m_drag_item.clear();
		if(hit.pane == Pane::inventory && hit.index >= 0)
			m_drag_item = inv[hit.index].path;
		else if(hit.pane == Pane::store && hit.index >= 0)
			m_drag_item = store[hit.index];
		else if(hit.pane == Pane::slot) {
			auto slots = slotItems(s);
			if(slots[hit.index] != -1)
				m_drag_item = s.items[slots[hit.index]];
		}
		if(!m_drag_item.empty())
			m_selected = m_drag_item;

		bool dbl = hit.pane == m_last_click.pane && hit.index == m_last_click.index &&
				   hit.index >= 0 && getTime() - m_last_click_time < 0.4;
		m_last_click = hit;
		m_last_click_time = getTime();
		if(dbl) {
			// Double click: store -> buy, inventory -> sell one
			if(hit.pane == Pane::store)
				buy(store[hit.index]);
			else if(hit.pane == Pane::inventory)
				sell(inv[hit.index].indices.back());
			m_drag_item.clear();
			m_last_click = {};
		}
		return true;
	}
	if(event.isMouseEvent() && !m_drag_item.empty() && !m_dragging &&
	   distance(m_mouse_pos, m_press_pos) > 4.0f)
		m_dragging = true;
	if(event.mouseButtonUp(InputButton::left)) {
		if(m_dragging && !m_drag_item.empty()) {
			Hit to = hitTest(m_mouse_pos);
			Pane from = m_press.pane;
			int from_index = -1; // kit index of the dragged item
			if(from == Pane::inventory && m_press.index >= 0)
				from_index = inv[m_press.index].indices.back();
			else if(from == Pane::slot)
				from_index = slotItems(s)[m_press.index];
			if(from == Pane::store && (to.pane == Pane::inventory || to.pane == Pane::slot))
				buy(m_drag_item, to.pane == Pane::slot ? to.index : -1);
			else if((from == Pane::inventory || from == Pane::slot) && to.pane == Pane::store)
				sell(from_index);
			else if((from == Pane::inventory || from == Pane::slot) && to.pane == Pane::slot) {
				if(placeInSlot(s, from_index, to.index))
					m_changed = true;
				else
					m_status = "That item does not go there.";
			} else if(from == Pane::slot && to.pane == Pane::inventory && from_index != -1) {
				// Unequip: a hand item goes to the backpack (the hand is empty); armour moves
				// to the end of the kit
				if(m_press.index < 2) {
					auto hands = game::mpSoldierHands(s);
					s.explicit_hands = true;
					s.hands[0] = hands[0];
					s.hands[1] = hands[1];
					s.hands[m_press.index] = -1;
				} else {
					string item = s.items[from_index];
					int count = from_index < (int)s.item_counts.size() ? s.item_counts[from_index] : 0;
					int value = from_index < (int)s.item_values.size() ? s.item_values[from_index] : 0;
					auto hands = game::mpSoldierHands(s);
					game::mpEraseSoldierItem(s, from_index);
					if(!s.explicit_hands) {
						s.explicit_hands = true;
						for(int h = 0; h < 2; h++)
							s.hands[h] = hands[h] == -1 ? -1 :
										 hands[h] > from_index ? hands[h] - 1 : hands[h];
					}
					game::mpInsertSoldierItem(s, (int)s.items.size(), item, count, value);
				}
				m_changed = true;
			}
		}
		m_dragging = false;
		m_drag_item.clear();
		m_press = {};
		return true;
	}
	return event.isMouseEvent() || event.isKeyEvent();
}

void MpEquipScreen::draw(Canvas2D &canvas) const {
	if(!m_open)
		return;
	const auto &s = soldier();
	float2 vp(m_window_size);
	// Blended: the default material draws alpha colours opaque
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(), vp), FColor(0.0f, 0.0f, 0.0f, 0.85f));
	canvas.setMaterial({});
	FRect back = map(FRect(0.0f, 0.0f, 800.0f, 600.0f));
	if(!drawGui(canvas, "back/equip", back)) {
		canvas.addFilledRect(back, FColor(0.22f, 0.19f, 0.12f, 0.97f));
		for(auto *r : {&s_inv_pane, &s_store_pane, &s_crt, &s_portrait})
			canvas.addFilledRect(map(*r), FColor(0.05f, 0.05f, 0.05f, 1.0f));
	}
	auto &font = res::getFont("liberation_16");
	auto &small_font = res::getFont("liberation_16");
	float lh = float(font.lineHeight());
	auto center = [&](const Font &f, const FRect &r, Color c, const string &t) {
		res::drawText(f, canvas, r, {c, ColorId::black, HAlign::center, VAlign::center}, t);
	};

	// Squad member column
	FRect portrait = map(s_portrait);
	center(font, FRect(portrait.x(), portrait.y() + 4.0f, portrait.ex(), portrait.y() + 4.0f + lh), s_green,
		   s.name);
	center(small_font, FRect(portrait.x(), portrait.y() + 6.0f + lh, portrait.ex(), portrait.y() + 6.0f + lh * 2.0f),
		   s_green, s.race);
	center(small_font, FRect(portrait.x(), portrait.ey() - lh - 4.0f, portrait.ex(), portrait.ey() - 4.0f), s_green,
		   format("%/%", m_active + 1, (int)m_squad->size()));
	auto slots = slotItems(s);
	const char *slot_keys[3] = {"equipMenu_hand1", "equipMenu_hand2", "equipMenu_armor"};
	const char *slot_def[3] = {"HAND 1", "HAND 2", "ARMOR"};
	for(int n = 0; n < 3; n++) {
		FRect box = map(s_slots[n]);
		center(font, FRect(box.x(), box.y() - lh - 6.0f, box.ex(), box.y() - 4.0f), s_yellow,
			   text(slot_keys[n], slot_def[n]));
		if(slots[n] != -1)
			drawItemSprite(canvas, s.items[slots[n]], box.inset(float2(6.0f)), false);
	}

	// Panes
	auto drawGrid = [&](const FRect &pane_r, int scroll, int count, auto &&cell_item, auto &&cell_count) {
		FRect pane = map(pane_r);
		float2 cell = s_cell * (pane.width() / s_inv_pane.width());
		for(int row = 0; row < s_rows; row++)
			for(int col = 0; col < s_cols; col++) {
				int idx = (scroll + row) * s_cols + col;
				if(idx >= count)
					continue;
				FRect c(pane.min() + float2(col, row) * cell, pane.min() + float2(col + 1, row + 1) * cell);
				string item = cell_item(idx);
				if(item == m_selected) {
					canvas.setMaterial({});
					canvas.addFilledRect(c.inset(float2(1.0f)), FColor(0.1f, 0.35f, 0.0f, 0.45f));
				}
				drawItemSprite(canvas, item, c.inset(float2(4.0f)), true);
				if(int n = cell_count(idx); n > 1)
					res::drawText(small_font, canvas, FRect(c.x(), c.ey() - 14.0f, c.ex() - 3.0f, c.ey()),
									{s_white, ColorId::black, HAlign::right, VAlign::center}, format("x %", n));
			}
		bool more_up = scroll > 0, more_down = (scroll + s_rows) * s_cols < count;
		if(more_up)
			center(small_font, FRect(pane.ex() - 14.0f, pane.y(), pane.ex(), pane.y() + 14.0f), s_green, "^");
		if(more_down)
			center(small_font, FRect(pane.ex() - 14.0f, pane.ey() - 14.0f, pane.ex(), pane.ey()), s_green, "v");
	};
	auto inv = stacks(s.items);
	center(font, map(s_inv_title), s_green, text("equipMenu_inventory", "INVENTORY"));
	drawGrid(s_inv_pane, m_inv_scroll, (int)inv.size(), [&](int i) { return inv[i].path; },
			 [&](int i) { return (int)inv[i].indices.size(); });
	auto store = storeItems();
	center(font, map(s_store_title), s_green, m_cats.empty() ? string("-") : "< " + m_cats[m_cat] + " >");
	drawGrid(s_store_pane, m_store_scroll, (int)store.size(), [&](int i) { return store[i]; },
			 [](int) { return 1; });

	// CRT: the selected item (retail inventory CRT style: name, then stats)
	FRect crt = map(s_crt);
	if(!m_selected.empty()) {
		FRect pic(crt.x() + 6.0f, crt.y() + 6.0f, crt.ex() - 6.0f, crt.y() + 86.0f);
		drawItemSprite(canvas, m_selected, pic, false);
		float y = pic.ey() + 4.0f;
		auto line = [&](const string &t) {
			if(y + lh <= crt.ey())
				res::drawText(font, canvas, float2(crt.x() + 6.0f, y), {s_green, ColorId::black}, t);
			y += lh;
		};
		line(game::mpItemName(m_selected));
		line(format("Cost: % Pts", game::mpItemValue(m_selected)));
		if(auto item = itemOf(m_selected)) {
			line(format("Wt: %", (int)std::lround(item->weight())));
			if(item->type() == game::ItemType::weapon) {
				game::Weapon weapon(*item);
				const auto &wp = weapon.proto();
				line(format("% %-%", text("equipMenu_Dmg", "Dmg:"), (int)wp.min_dmg, (int)wp.max_dmg));
				line(format("% %", text("equipMenu_Rng", "Rng:"), wp.retailDisplayRange()));
			} else if(item->type() == game::ItemType::armour) {
				game::Armour armour(*item);
				line(format("% %", text("equipMenu_AC", "Armor Class:"), armour.proto().armor_class));
			}
		}
	}

	// Bottom plate: member cost against the per-character budget, status, < > and BACK
	FRect plate = map(s_plate);
	int cost = game::mpSoldierCost(s);
	res::drawText(font, canvas, float2(plate.x() + 10.0f, plate.y() + 6.0f),
			  {cost > m_point_budget ? Color(255, 90, 70) : s_yellow, ColorId::black},
			  format("%: % / % Pts", s.name, cost, m_point_budget));
	if(!m_status.empty())
		res::drawText(font, canvas, float2(plate.x() + 10.0f, plate.y() + 8.0f + lh), {s_green, ColorId::black}, m_status);
	FRect back_btn(plate.ex() - 140.0f, plate.ey() - 34.0f, plate.ex() - 10.0f, plate.ey() - 10.0f);
	FRect prev(plate.x() + 10.0f, plate.ey() - 34.0f, plate.x() + 90.0f, plate.ey() - 10.0f);
	FRect next(plate.x() + 96.0f, plate.ey() - 34.0f, plate.x() + 176.0f, plate.ey() - 10.0f);
	bool multi = m_squad->size() > 1;
	drawSmallButton(canvas, prev, "<", multi && inRect(m_mouse_pos, prev), !multi);
	drawSmallButton(canvas, next, ">", multi && inRect(m_mouse_pos, next), !multi);
	drawSmallButton(canvas, back_btn, text("genericGui_back", "BACK"), inRect(m_mouse_pos, back_btn));

	// Dragged item follows the mouse
	if(m_dragging && !m_drag_item.empty()) {
		FRect r(m_mouse_pos - s_cell * 0.5f, m_mouse_pos + s_cell * 0.5f);
		drawItemSprite(canvas, m_drag_item, r, true);
	}
}

}
