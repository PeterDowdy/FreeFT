// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/squad_builder.h"
#include "sys/locale.h"

#include "game/mp_options.h"
#include "game/sprite_colors.h"

#include "gfx/drawing.h"
#include "hud/button.h"
#include "hud/edit_box.h"

#include <algorithm>
#include <cctype>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

namespace {

	const char *const s_races[] = {"human", "ghoul", "mutant", "deathclaw", "dog", "robot"};
	const char *const s_race_protos[] = {"male", "ghoul", "super_mutant", "deathclaw", "dog",
										 "robot"};

	const char *const s_weapons[] = {"pistol_9mm",	   "smg_mp5",	  "rifle_m16",
									 "shotgun_combat", "sniper_rifle", "minigun_avenger",
									 "rocket_launcher", "plasma_rifle"};

	const char *const s_armours[] = {"none", "leather", "metal", "combat", "tesla", "power"};

	const char *const s_ammos[] = {"ammo_9mm", "ammo_556", "ammo_12ga", "ammo_762",
								   "ammo_micro_fusion", "ammo_rocket"};

	const char *const s_perks[] = {"bonus_rate_of_fire", "sharpshooter", "toughness",
								   "action_boy", "better_criticals", "lifegiver"};

	const Color s_ok_color = (Color)lerp((FColor)ColorId::green, (FColor)ColorId::white, 0.35f);
	const Color s_err_color = (Color)lerp((FColor)ColorId::red, (FColor)ColorId::white, 0.45f);

	int findIndex(const char *const *arr, int count, const string &val) {
		for(int i = 0; i < count; i++) {
			if(val == arr[i])
				return i;
		}
		return 0;
	}

	string sanitizeFileStem(const string &name) {
		string out;
		for(char c : name) {
			unsigned char uc = (unsigned char)c;
			if(std::isalnum(uc) || c == '_' || c == '-')
				out.push_back((char)std::tolower(uc));
			else if(c == ' ')
				out.push_back('_');
		}
		if(out.empty())
			out = "recruit";
		return out;
	}

}

SquadBuilderDialog::SquadBuilderDialog(const FRect &rect, int2 window_size,
									   MpLobbyState *lobby_state, int local_client_id)
	: HudLayer(rect, HudLayer::slide_top), m_window_size(window_size),
	  m_lobby(lobby_state ? lobby_state : &m_owned_lobby), m_local_client_id(local_client_id) {
	setTitle("MP Staging Lobby & Squad Builder (1-6)");
	setBackTexture("back/RecruitMulti");
	m_visible_time = 0.0f;
	m_point_budget = m_lobby->pointBudget();

	auto &player = m_lobby->ensurePlayer(m_local_client_id, "LocalPlayer");
	if(!player.squad.empty())
		m_squad = player.squad;
	if(m_squad.empty()) {
		game::CustomSoldierDef def;
		def.name = "Soldier_1";
		m_squad.push_back(std::move(def));
	}
	if((int)m_squad.size() > kMaxSquadSize)
		m_squad.resize(kMaxSquadSize);

	const float sp = (float)layer_spacing;
	const float bh = 18.0f;
	const float top = topOffset() + sp * 2.0f;
	const float w = rect.width();
	const float h = rect.height();

	auto makeBtn = [&](const FRect &r, const string &label) -> PHudButton {
		PHudButton btn = make_shared<HudClickButton>(r);
		btn->setButtonStyle(HudButtonStyle::small);
		btn->setLabel(label);
		attach(btn);
		return btn;
	};

	// Row 0: Slot controls & Add/Remove
	float y = top;
	m_btn_prev_slot = makeBtn(FRect(float2(sp, y), float2(sp + 56, y + bh)), "< Prev");
	m_btn_next_slot = makeBtn(FRect(float2(sp + 62, y), float2(sp + 118, y + bh)), "Next >");
	// Retail MP "Create Char." opens the CharCreate screen (retail_lab v_hu_init) and then the
	// review sheet (WCharacter flags 0x60); "Edit Char." opens the review sheet only (0x4a9fd0),
	// where Level +, skills and perks change. Run by the menu loop (consumeCharCreateRequest);
	// SPECIAL, race, traits, tags and colours are set on CharCreate, not on this panel.
	m_btn_add_soldier = makeBtn(FRect(float2(sp + 128, y), float2(sp + 230, y + bh)),
								locale::get("multiplayer_createChar", "Create Char."));
	m_btn_remove_soldier =
		makeBtn(FRect(float2(sp + 236, y), float2(sp + 332, y + bh)), "- Remove");

	m_name_box = make_shared<HudEditBox>(
		FRect(float2(sp + 344, y), float2(w - sp, y + bh)), 20, HudEditBox::mode_normal);
	m_name_box->setButtonStyle(HudButtonStyle::small);
	m_name_box->setLabel("Name: ");
	attach(m_name_box);

	// Row 1..7 (Left column): SPECIAL stats
	float left_x = sp;
	float row_y = top + bh + sp * 3.0f;
	for(int i = 0; i < game::CustomSoldierDef::kNumSpecial; i++) {
		float sy = row_y + i * (bh + sp + 2.0f);
		(void)sy; // SPECIAL is set on CharCreate (Create Char.)
	}

	// Right column: Race, Save/Load .chr
	float rx = left_x + 225.0f;
	float rw = max(240.0f, w - rx - sp);
	float ry = row_y;
	m_btn_race = makeBtn(FRect(float2(rx, ry), float2(rx + rw, ry + bh)),
						 locale::get("multiplayer_editChar", "Edit Char."));
	ry += bh + sp + 2.0f;
	// The FreeFT gear cycle (builder ids pistol_9mm / leather / ammo_9mm, which only pick a stock
	// class kit) is not retail: retail squads get items from the MP store (equip.zar, EQUIP
	// below). The buttons are kept unattached so the soldier data stays unchanged.
	auto makeDetached = [&](const string &label) -> PHudButton {
		PHudButton btn = make_shared<HudClickButton>(FRect(float2(rx, ry), float2(rx + rw, ry + bh)));
		btn->setLabel(label);
		return btn;
	};
	m_btn_weapon = makeDetached("");
	m_btn_armour = makeDetached("");
	m_btn_ammo = makeDetached("");
	m_btn_ammo_dec = makeDetached("-");
	m_btn_ammo_inc = makeDetached("+");
	// Retail MP characters start without perks (the MP CharCreate has traits and tags only):
	// the FreeFT perk cycle is kept unattached as well.
	m_btn_perk = makeDetached("");
	// HAIR / SKIN / OTHER are picked on CharCreate (Create Char.)
	ry += bh + sp + 6.0f;

	float third_w = (rw - sp * 2.0f) / 3.0f;
	m_btn_save_chr = makeBtn(FRect(float2(rx, ry), float2(rx + third_w, ry + bh)), "Save .chr");
	m_btn_load_chr = makeBtn(
		FRect(float2(rx + third_w + sp, ry), float2(rx + third_w * 2 + sp, ry + bh)), "Load .chr");
	// Retail premade pool (tables/mplayer.txt); the only choice when net.customChars is off
	m_btn_premade = makeBtn(
		FRect(float2(rx + third_w * 2 + sp * 2, ry), float2(rx + rw, ry + bh)), "Premade >");
	m_btn_premade->setGreyed(game::mpPremadePool().empty());

	// MP store: category / item pickers, Buy adds the item to the soldier's kit
	ry += bh + sp + 6.0f;
	float half_w = (rw - sp) * 0.5f;
	m_btn_store_cat = makeBtn(FRect(float2(rx, ry), float2(rx + half_w * 0.7f, ry + bh)), "");
	m_btn_store_item =
		makeBtn(FRect(float2(rx + half_w * 0.7f + sp, ry), float2(rx + rw, ry + bh)), "");
	ry += bh + sp + 2.0f;
	float third = (rw - sp * 2.0f) / 3.0f;
	m_btn_buy = makeBtn(FRect(float2(rx, ry), float2(rx + third, ry + bh)), "Buy");
	m_btn_sell = makeBtn(FRect(float2(rx + third + sp, ry), float2(rx + third * 2 + sp, ry + bh)), "Sell");
	m_btn_equip = makeBtn(FRect(float2(rx + third * 2 + sp * 2, ry), float2(rx + rw, ry + bh)),
						  locale::get("recruitGUI_equip", "EQUIP"));
	m_store_cats = game::mpStoreCategories();
	m_btn_store_cat->setGreyed(m_store_cats.empty());

	// Bottom row: Pre-game Lobby Team, Ready, Close
	float by = h - sp - bh;
	m_btn_team = makeBtn(FRect(float2(sp, by), float2(sp + 145, by + bh)), "");
	m_btn_ready = makeBtn(FRect(float2(sp + 155, by), float2(sp + 310, by + bh)), "");
	m_btn_close = makeBtn(FRect(float2(w - sp - 90, by), float2(w - sp, by + bh)), "Close");

	syncFromActiveSoldier();
	syncToLobby();
}

SquadBuilderDialog::~SquadBuilderDialog() = default;

vector<string> SquadBuilderDialog::storeItemsInCategory() const {
	vector<string> out;
	if(m_store_cats.empty())
		return out;
	const string &cat = m_store_cats[clamp(m_store_cat, 0, (int)m_store_cats.size() - 1)];
	for(const auto &item : game::mpStoreItems())
		if(game::mpItemCategory(item) == cat)
			out.push_back(item);
	return out;
}

string SquadBuilderDialog::selectedStoreItem() const {
	auto items = storeItemsInCategory();
	return items.empty() ? string() : items[clamp(m_store_item, 0, (int)items.size() - 1)];
}

float SquadBuilderDialog::backAlpha() const { return alpha() * 0.85f; }

int SquadBuilderDialog::totalSquadCost() const {
	int total = 0;
	for(const auto &s : m_squad)
		total += game::mpSoldierCost(s);
	return total;
}

void SquadBuilderDialog::setCustomChars(bool on) {
	for(auto *btn : {&m_btn_store_cat, &m_btn_store_item, &m_btn_buy, &m_btn_sell, &m_btn_equip})
		if(*btn)
			(*btn)->setVisible(on, false);
}

void SquadBuilderDialog::setPointBudget(int budget) {
	m_point_budget = clamp(budget, 500, 100000);
	m_lobby->setPointBudget(m_point_budget);
	syncToLobby();
	refreshButtonLabels();
}

bool SquadBuilderDialog::isLocalReady() const {
	const auto *p = m_lobby->findPlayer(m_local_client_id);
	return p ? p->ready : false;
}

int SquadBuilderDialog::localTeam() const {
	const auto *p = m_lobby->findPlayer(m_local_client_id);
	return p ? p->team : 0;
}

void SquadBuilderDialog::syncFromActiveSoldier() {
	m_active_slot = clamp(m_active_slot, 0, max(0, (int)m_squad.size() - 1));
	const auto &s = m_squad[m_active_slot];
	m_name_box->setText(s.name);
	refreshButtonLabels();
}

void SquadBuilderDialog::onSquadEdited(int active_slot) {
	m_active_slot = active_slot;
	syncFromActiveSoldier();
	syncToLobby();
}

void SquadBuilderDialog::syncToLobby() {
	m_lobby->setPlayerSquad(m_local_client_id, m_squad);
}

void SquadBuilderDialog::refreshButtonLabels() {
	const auto &s = m_squad[m_active_slot];
	// A retail kit (premade or store items) replaces the builder's weapon / armour / ammo
	bool kit = !s.items.empty();
	m_btn_weapon->setLabel(kit ? string("Weapon: (retail kit)") : format("Weapon: %", s.weapon_id));
	m_btn_armour->setLabel(kit ? string("Armour: (retail kit)") : format("Armour: %", s.armour_id));
	m_btn_ammo->setLabel(kit ? string("Ammo: (retail kit)") :
							   format("Ammo: % x%", s.ammo_id, s.ammo_count));
	for(auto *btn : {&m_btn_weapon, &m_btn_armour, &m_btn_ammo, &m_btn_ammo_dec, &m_btn_ammo_inc})
		(*btn)->setGreyed(kit);
	if(!m_store_cats.empty()) {
		m_btn_store_cat->setLabel(format("Store: %", m_store_cats[m_store_cat]));
		string item = selectedStoreItem();
		m_btn_store_item->setLabel(
			item.empty() ? string("-") :
						   format("% (%)", game::mpItemName(item), game::mpItemValue(item)));
	} else {
		m_btn_store_cat->setLabel("Store: -");
		m_btn_store_item->setLabel("-");
	}
	m_btn_buy->setGreyed(m_store_cats.empty() ||
						 (int)s.items.size() >= game::CustomSoldierDef::kMaxItems);
	m_btn_sell->setGreyed(s.items.empty());
	string perk_label = s.perks.empty() ? string("none") : s.perks.front();
	m_btn_perk->setLabel(format("Perk: % (%)", perk_label, (int)s.perks.size()));

	m_btn_team->setLabel(format("Team: %", m_lobby->teamName(localTeam())));
	m_btn_ready->setLabel(isLocalReady() ? "Ready: [YES]" : "Ready: [NO]");

	m_btn_prev_slot->setGreyed(m_squad.size() <= 1);
	m_btn_next_slot->setGreyed(m_squad.size() <= 1);
	m_btn_add_soldier->setGreyed((int)m_squad.size() >= kMaxSquadSize);
	m_btn_remove_soldier->setGreyed((int)m_squad.size() <= 1);
}

void SquadBuilderDialog::setStatus(const string &msg, Color color) {
	m_status_message = msg;
	m_status_color = color;
	m_status_time = getTime();
}

string SquadBuilderDialog::activeChrPath() const {
	const auto &s = m_squad[m_active_slot];
	return format("data/characters/%.chr", sanitizeFileStem(s.name));
}

bool SquadBuilderDialog::onInput(const InputEvent &event) {
	if(event.keyDown(InputKey::esc)) {
		setVisible(false);
		return true;
	}
	return false;
}

void SquadBuilderDialog::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);
	if(!m_squad.empty()) {
		string cur_name = m_name_box->text();
		if(!cur_name.empty() && m_squad[m_active_slot].name != cur_name) {
			m_squad[m_active_slot].name = cur_name;
			syncToLobby();
		}
	}
}

bool SquadBuilderDialog::onEvent(const HudEvent &event) {
	if(event.type != HudEvent::button_clicked)
		return false;

	auto &s = m_squad[m_active_slot];

	if(event.source == m_btn_close.get()) {
		setVisible(false);
		return true;
	}
	if(event.source == m_btn_prev_slot.get()) {
		m_active_slot = (m_active_slot + (int)m_squad.size() - 1) % (int)m_squad.size();
		syncFromActiveSoldier();
		return true;
	}
	if(event.source == m_btn_next_slot.get()) {
		m_active_slot = (m_active_slot + 1) % (int)m_squad.size();
		syncFromActiveSoldier();
		return true;
	}
	if(event.source == m_btn_add_soldier.get()) {
		if((int)m_squad.size() < kMaxSquadSize)
			m_char_request = -1; // Create Char.: a new soldier on CharCreate
		return true;
	}
	if(event.source == m_btn_remove_soldier.get()) {
		if(m_squad.size() > 1) {
			m_squad.erase(m_squad.begin() + m_active_slot);
			m_active_slot = clamp(m_active_slot, 0, (int)m_squad.size() - 1);
			syncFromActiveSoldier();
			syncToLobby();
		}
		return true;
	}
	if(event.source == m_btn_race.get()) {
		m_char_request = m_active_slot; // Edit Char.
		return true;
	}
	for(int i = 0; i < 3; i++)
		if(event.source == m_btn_color[i].get()) {
			int count = i == 0 ? game::retailHairColors().size() :
						i == 1 ? game::retailSkinColors().size() :
								 game::retailOtherColors().size();
			s.color_picks[i] = (s.color_picks[i] + 1) % count;
			syncToLobby();
			return true;
		}
	if(event.source == m_btn_weapon.get()) {
		int idx =
			(findIndex(s_weapons, arraySize(s_weapons), s.weapon_id) + 1) % arraySize(s_weapons);
		s.weapon_id = s_weapons[idx];
		syncToLobby();
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_armour.get()) {
		int idx =
			(findIndex(s_armours, arraySize(s_armours), s.armour_id) + 1) % arraySize(s_armours);
		s.armour_id = s_armours[idx];
		syncToLobby();
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_ammo.get()) {
		int idx = (findIndex(s_ammos, arraySize(s_ammos), s.ammo_id) + 1) % arraySize(s_ammos);
		s.ammo_id = s_ammos[idx];
		syncToLobby();
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_ammo_dec.get()) {
		s.ammo_count = max(0, s.ammo_count - 10);
		syncToLobby();
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_ammo_inc.get()) {
		s.ammo_count = min(300, s.ammo_count + 10);
		syncToLobby();
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_perk.get()) {
		if(s.perks.empty()) {
			s.perks.push_back(s_perks[0]);
		} else {
			int idx = findIndex(s_perks, arraySize(s_perks), s.perks.front());
			if(idx + 1 >= arraySize(s_perks))
				s.perks.clear();
			else
				s.perks.front() = s_perks[idx + 1];
		}
		syncToLobby();
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_save_chr.get()) {
		string path = activeChrPath();
		if(game::saveChrFile(path, s))
			setStatus(format("Saved %", path), s_ok_color);
		else
			setStatus(format("Failed to save %", path), s_err_color);
		return true;
	}
	if(event.source == m_btn_premade.get()) {
		const auto &pool = game::mpPremadePool();
		if(!pool.empty()) {
			m_premade_index = (m_premade_index + 1) % (int)pool.size();
			s = pool[m_premade_index];
			syncFromActiveSoldier();
			syncToLobby();
			setStatus(format("Premade %/%: % (% pts)", m_premade_index + 1, (int)pool.size(),
							 s.name, game::mpSoldierCost(s)),
					  s_ok_color);
		}
		return true;
	}
	if(event.source == m_btn_load_chr.get()) {
		string path = activeChrPath();
		game::CustomSoldierDef loaded;
		if(game::loadChrFile(path, loaded)) {
			s = std::move(loaded);
			syncFromActiveSoldier();
			syncToLobby();
			setStatus(format("Loaded %", path), s_ok_color);
		} else {
			vector<string> files = game::listChrFiles();
			if(!files.empty() && game::loadChrFile(files.front(), loaded)) {
				s = std::move(loaded);
				syncFromActiveSoldier();
				syncToLobby();
				setStatus(format("Loaded %", files.front()), s_ok_color);
			} else {
				setStatus("No .chr file found under data/characters/", s_err_color);
			}
		}
		return true;
	}
	if(event.source == m_btn_store_cat.get() && !m_store_cats.empty()) {
		m_store_cat = (m_store_cat + 1) % (int)m_store_cats.size();
		m_store_item = 0;
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_store_item.get()) {
		int count = (int)storeItemsInCategory().size();
		if(count > 0)
			m_store_item = (m_store_item + 1) % count;
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_buy.get()) {
		string item = selectedStoreItem();
		if(!item.empty() && (int)s.items.size() < game::CustomSoldierDef::kMaxItems) {
			s.items.push_back(item);
			syncToLobby();
			setStatus(format("Bought % (% pts)", game::mpItemName(item), game::mpItemValue(item)),
					  s_ok_color);
		}
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_sell.get()) {
		if(!s.items.empty()) {
			// Sell the selected store item if the soldier has it, else the last item
			string sel = selectedStoreItem();
			auto it = std::find(s.items.begin(), s.items.end(), sel);
			if(it == s.items.end())
				it = s.items.end() - 1;
			setStatus(format("Sold %", game::mpItemName(*it)), s_ok_color);
			game::mpEraseSoldierItem(s, int(it - s.items.begin()));
			syncToLobby();
		}
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_equip.get()) {
		m_equip_requested = true;
		return true;
	}
	if(event.source == m_btn_team.get()) {
		m_lobby->toggleTeam(m_local_client_id);
		refreshButtonLabels();
		return true;
	}
	if(event.source == m_btn_ready.get()) {
		if(!m_lobby->toggleReady(m_local_client_id))
			setStatus(format("You must choose a squad with less than % points.", m_point_budget),
					  s_err_color);
		else
			setStatus(isLocalReady() ? "Marked Ready for match!" : "Marked Not Ready.", s_ok_color);
		refreshButtonLabels();
		return true;
	}

	for(int i = 0; i < game::CustomSoldierDef::kNumSpecial; i++) {
		if(event.source == m_special_dec[i].get()) {
			s.special[i] = max(game::mpRaceRules(s.race).min[i], s.special[i] - 1);
			syncToLobby();
			refreshButtonLabels();
			return true;
		}
		if(event.source == m_special_inc[i].get()) {
			// One point per step from the race's pool, up to the racial maximum
			const auto &rules = game::mpRaceRules(s.race);
			int used = 0;
			for(int v : s.special)
				used += v;
			if(used < rules.pool)
				s.special[i] = min(rules.max[i], s.special[i] + 1);
			syncToLobby();
			refreshButtonLabels();
			return true;
		}
	}

	return false;
}

void SquadBuilderDialog::onDraw(Canvas2D &out) const {
	FRect back_quad((float2)m_window_size);
	out.addFilledRect(back_quad, mulAlpha(ColorId::black, m_visible_time * 0.75f));
	HudLayer::onDraw(out);

	if(!m_font || m_squad.empty())
		return;

	const FRect r = rect();
	const float sp = (float)layer_spacing;
	const float bh = 18.0f;
	const float top = r.y() + topOffset() + sp * 2.0f;
	const float row_y = top + bh + sp * 3.0f;

	const auto &s = m_squad[m_active_slot];
	int unit_cost = game::mpSoldierCost(s);
	int total_cost = totalSquadCost();
	int max_unit_cost = 0;
	for(const auto &unit : m_squad)
		max_unit_cost = max(max_unit_cost, game::mpSoldierCost(unit));
	bool over_budget = max_unit_cost > m_point_budget; // per character (1.27)

	FontStyle label_style{(IColor)mulAlpha(ColorId::white, alpha()),
						  (IColor)mulAlpha(ColorId::black, alpha()), HAlign::left, VAlign::center};
	FontStyle val_style{(IColor)mulAlpha(s_ok_color, alpha()),
						(IColor)mulAlpha(ColorId::black, alpha()), HAlign::center, VAlign::center};

	for(int i = 0; i < game::CustomSoldierDef::kNumSpecial; i++) {
		float sy = row_y + i * (bh + sp + 2.0f);
		FRect name_rect(float2(r.x() + sp, sy), float2(r.x() + sp + 112, sy + bh));
		res::drawText(*m_font, out, name_rect, label_style,
					 format("% (%)", game::specialStatName(i), game::specialStatShortName(i)));
		FRect val_rect(float2(r.x() + sp + 140, sy), float2(r.x() + sp + 176, sy + bh));
		res::drawText(*m_font, out, val_rect, val_style, format("%", s.special[i]));
	}
	{
		// Points left in the race's SPECIAL pool (retail: start + 5 free)
		int used = 0;
		for(int v : s.special)
			used += v;
		float sy = row_y + game::CustomSoldierDef::kNumSpecial * (bh + sp + 2.0f);
		res::drawText(*m_font, out, FRect(float2(r.x() + sp, sy), float2(r.x() + sp + 210, sy + bh)),
					 label_style,
					 format("Points left: %", max(0, game::mpRaceRules(s.race).pool - used)));
	}

	// Colour swatches next to HAIR / SKIN / OTHER (retail picker: gui/misc/multiplayer_color
	// tinted by the colour; the swatch shows the soldier's current colour of that segment)
	{
		auto cols = game::soldierColors(s);
		const game::SpriteSegment segs[3] = {game::SpriteSegment::hair, game::SpriteSegment::skin,
											 game::SpriteSegment::team};
		for(int i = 0; i < 3; i++) {
			if(!m_btn_color[i])
				continue;
			FRect br = m_btn_color[i]->rect() + r.min();
			FRect sw(float2(br.ex() + 4.0f, br.y()), float2(br.ex() + 4.0f + bh, br.ey()));
			out.addFilledRect(sw, mulAlpha(ColorId::black, alpha()));
			const auto &seg = cols[segs[i]];
			if(!seg.isIdentity())
				out.addFilledRect(sw.inset(2.0f), mulAlpha(seg.swatch(), alpha()));
			else
				res::drawText(*m_font, out, sw, val_style, "-");
		}
	}

	// Summary line above bottom buttons
	float summary_y = r.ey() - sp * 2.0f - bh * 2.6f;

	if(!s.items.empty()) {
		string kit;
		for(const auto &item : s.items)
			kit += (kit.empty() ? "" : ", ") + game::mpItemName(item);
		if(kit.size() > 110)
			kit = kit.substr(0, 107) + "...";
		FontStyle kit_style{(IColor)mulAlpha(ColorId::white, alpha()),
							(IColor)mulAlpha(ColorId::black, alpha()), HAlign::left, VAlign::top};
		res::drawText(*m_font, out,
					 FRect(float2(r.x() + sp, summary_y - 18), float2(r.ex() - sp, summary_y)),
					 kit_style, format("Kit: %", kit));
	}
	Color budget_col = over_budget ? s_err_color : s_ok_color;
	FontStyle summary_style{(IColor)mulAlpha(budget_col, alpha()),
							(IColor)mulAlpha(ColorId::black, alpha()), HAlign::left, VAlign::top};
	string summary =
		format("Slot %/%  |  Unit: % / % pts  |  Squad Total: % pts%  |  Team: %",
			   m_active_slot + 1, (int)m_squad.size(), unit_cost, m_point_budget, total_cost,
			   over_budget ? " (OVER BUDGET!)" : "", m_lobby->teamName(localTeam()));
	res::drawText(*m_font, out, FRect(float2(r.x() + sp, summary_y), float2(r.ex() - sp, summary_y + 20)),
				 summary_style, summary);

	if(!m_status_message.empty() && getTime() - m_status_time < 5.0) {
		double a = min(1.0, 5.0 - (getTime() - m_status_time)) * alpha();
		FontStyle msg_style{(IColor)mulAlpha(m_status_color, a),
							(IColor)mulAlpha(ColorId::black, a), HAlign::left, VAlign::top};
		res::drawText(*m_font, out,
					 FRect(float2(r.x() + sp, summary_y + 18), float2(r.ex() - sp, summary_y + 38)),
					 msg_style, m_status_message);
	}
}

bool SquadBuilderDialog::consumeCharCreateRequest(int &out_slot, game::CustomSoldierDef &out_def) {
	if(m_char_request == -2)
		return false;
	out_slot = m_char_request;
	m_char_request = -2;
	if(out_slot >= 0 && out_slot < (int)m_squad.size()) {
		out_def = m_squad[out_slot];
	} else {
		out_slot = -1;
		out_def = game::CustomSoldierDef();
		out_def.name.clear();
		out_def.color_picks[0] = out_def.color_picks[1] = out_def.color_picks[2] = -1;
	}
	return true;
}

void SquadBuilderDialog::applyCreatedChar(int slot, const game::CustomSoldierDef &def) {
	if(slot >= 0 && slot < (int)m_squad.size()) {
		m_squad[slot] = def;
		m_active_slot = slot;
	} else if((int)m_squad.size() < kMaxSquadSize) {
		// The first Create Char. replaces the lobby's default placeholder soldier
		if(m_squad.size() == 1 && !m_placeholder_replaced &&
		   (m_squad[0].name == "Soldier_1" || m_squad[0].name == "Recruit"))
			m_squad[0] = def;
		else
			m_squad.push_back(def);
		m_active_slot = (int)m_squad.size() - 1;
	}
	m_placeholder_replaced = true;
	syncFromActiveSoldier();
	syncToLobby();
	refreshButtonLabels();
}

}
