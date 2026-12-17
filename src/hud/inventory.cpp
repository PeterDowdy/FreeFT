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
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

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

	string truncateSlotName(const string &name, size_t max_len = 12) {
		if(name.size() <= max_len)
			return name;
		return name.substr(0, max_len - 2) + "..";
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
	return FRect(r.x() + 222.0f, r.y() + 336.0f, r.x() + 356.0f, r.y() + 394.0f);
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

bool HudInventory::onInput(const InputEvent &event) {
	if(event.isMouseOverEvent() && !isMouseOver(event))
		m_out_of_item_time = s_desc_visible_time;
	if(event.isMouseEvent())
		m_last_mouse_pos = event.mousePos();
	if(canShow() && (event.mouseButtonDown(InputButton::left) ||
					 event.mouseButtonDown(InputButton::right))) {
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
		if(event.mouseButtonDown(InputButton::right) &&
		   (primarySlotRect().contains(mpos) || secondarySlotRect().contains(mpos))) {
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
			if(m_pc_controller->canEquipItem(item)) {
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
		bool is_equipped = inventory.armour() == temp[n].item ||
						   inventory.weapon() == temp[n].item ||
						   (!sec.isDummy() && sec == temp[n].item) ||
						   (inventory.ammo().item == temp[n].item && inventory.ammo().count);
		if(!sec.isDummy() && sec == temp[n].item)
			has_secondary = true;
		new_entries.emplace_back(HudItemEntry{temp[n].item, temp[n].count, is_equipped});
	}
	if(!sec.isDummy() && !has_secondary)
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

	m_button_up->setPos(float2(142.0f, 434.0f));
	m_button_down->setPos(float2(160.0f, 434.0f));

	m_button_up->setGreyed(m_row_offset == 0);
	m_button_down->setGreyed(m_row_offset >= m_max_row_offset);
	m_button_up->setVisible(!m_entries.empty());
	m_button_down->setVisible(!m_entries.empty());
}

void HudInventory::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);
	float2 mouse_pos = float2(m_last_mouse_pos) - rect().min();

	updateData();

	FRect cur_rect = rect();
	FRect desc_rect(float2(m_item_desc->targetRect().width(), cur_rect.height()));
	desc_rect += float2(cur_rect.ex() + layer_spacing, cur_rect.y());
	m_item_desc->setRect(desc_rect);

	m_out_of_item_time += time_diff;
	m_item_desc->setVisible(isVisible() && !isHiding() && m_out_of_item_time < s_desc_visible_time);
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
			auto drawSlot = [&](const FRect &slot_rect, const char *header, const string &val,
								FColor accent) {
				out.setMaterial({});
				out.addFilledRect(slot_rect, FColor(0.03f, 0.06f, 0.04f, 0.82f * a));
				out.addRect(slot_rect, mulAlpha(accent, 0.85f * a));
				small_font.draw(out, float2(slot_rect.x() + 4.0f, slot_rect.y() + 4.0f),
								{(IColor)mulAlpha(accent, a), (IColor)mulAlpha(ColorId::black, a)},
								header);
				small_font.draw(out, float2(slot_rect.x() + 4.0f, slot_rect.y() + 22.0f),
								{(IColor)mulAlpha(ColorId::white, a),
								 (IColor)mulAlpha(ColorId::black, a)},
								truncateSlotName(val, 12));
			};

			const Weapon &pri = inv.weapon();
			string pri_name = pri.isDummy() ? string("Unarmed") :
											  (!pri.name().empty() ? pri.name() : pri.id());
			const Weapon &sec = inv.secondaryWeapon();
			string sec_name = sec.isDummy() ? string("None") :
											  (!sec.name().empty() ? sec.name() : sec.id());
			const Armour &arm = inv.armour();
			string arm_name = arm.isDummy() ? string("None") :
											  (!arm.name().empty() ? arm.name() : arm.id());

			drawSlot(primarySlotRect(), "1: Primary", pri_name, FColor(0.45f, 1.0f, 0.55f, 1.0f));
			drawSlot(secondarySlotRect(), "2: Second", sec_name,
					 FColor(0.95f, 0.84f, 0.36f, 1.0f));
			drawSlot(armourSlotRect(), "Armour", arm_name, FColor(0.42f, 0.86f, 1.0f, 1.0f));

			float cur_w = inv.weight();
			float max_w = 175.0f;
			if(auto *sp = SinglePlayerMode::activeInstance()) {
				cur_w = sp->carryWeight(actor);
				if(const SoldierRPG *rpg = sp->soldierRPGForEntity(actor->ref()))
					max_w = sp->maxCarryWeight(*rpg);
			}
			FColor w_col = cur_w > max_w		   ? FColor(1.0f, 0.32f, 0.28f, 1.0f) :
						   cur_w > max_w * 0.80f ? FColor(1.0f, 0.80f, 0.25f, 1.0f) :
												   FColor(0.65f, 0.96f, 0.68f, 1.0f);
			FRect r = rect();
			// Retail "All" filter label inside top-left bar of back/lequip.zar
			small_font.draw(out, float2(r.x() + 26.0f, r.y() + 14.0f),
							{Color(65, 235, 75, (int)(255 * a)), (IColor)mulAlpha(ColorId::black, a)},
							"All");

			string w_str = stdFormat("Total Wt: %.0f/%.0f", cur_w, max_w);
			small_font.draw(out, float2(r.x() + 20.0f, r.y() + 432.0f),
							{(IColor)mulAlpha(w_col, a), (IColor)mulAlpha(ColorId::black, a)},
							w_str);
		}
	}

	m_item_desc->draw(out);
}

}
