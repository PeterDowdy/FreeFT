// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail barter and gamble (BOS.exe WBarterTable 0x454330, catalogue §4c Barter). Prices come
// from game/retail_barter (Actor price functions 0x553b40 / 0x5544f0); the tables swap on
// OFFER when the soldier's side is worth at least the trader's (0x4554e7, no refusal, no change
// given); a quartermaster makes his own change in BOS scrip (0x457540); GAMBLE replaces OFFER
// for gambling traders (0x455e70).

#include "io/controller.h"
#include "audio/device.h"

#include "game/actor.h"
#include "game/bunker_roster.h"
#include "game/character_rules.h"
#include "game/inventory.h"
#include "game/single_player_mode.h"
#include "sys/locale.h"
#include "io/retail_widgets.h"
#include "res_manager.h"
#include "sys/gfx_device.h"
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

namespace io {

namespace {
	bool isMoneyItem(const Item &item) {
		return item.id() == "brotherhood_scrip" || item.id() == "ringpulls";
	}
	bool isScrip(const Item &item) { return item.id() == "brotherhood_scrip"; }

	string stockKey(const Item &item) {
		return format("%:%", (int)item.index().type(), item.id());
	}

	// "barter gambling lk" written by the converter for retail traders
	void parseTradeStats(const string &stats, RetailBarterSide &side) {
		int barter = 0, gambling = 0, lk = 5;
		if(sscanf(stats.c_str(), "%d %d %d", &barter, &gambling, &lk) == 3) {
			side.barter = barter;
			side.gambling = gambling;
			side.luck = lk;
		}
	}
}

bool Controller::barterTraderIsQM() const {
	const Actor *npc = m_world->refEntity<Actor>(m_barter_trader);
	return !npc || (npc->retailNpc() & Actor::npc_quarter_master);
}

string Controller::barterTraderName() const {
	const Actor *npc = m_world->refEntity<Actor>(m_barter_trader);
	if(!npc)
		return locale::get("name_CORE_QMOctavius", "Quarter Master");
	if(!npc->retailDisplayName().empty())
		if(const char *name = locale::get(("name_" + npc->retailDisplayName()).c_str(), nullptr);
		   name && name[0])
			return name;
	return npc->tag();
}

vector<Controller::BarterStockItem> Controller::barterTraderStock() const {
	vector<BarterStockItem> out;
	const Actor *npc = m_world->refEntity<Actor>(m_barter_trader);
	if(npc && !(npc->retailNpc() & Actor::npc_quarter_master)) {
		const auto &inv = npc->inventory();
		for(int i = 0; i < inv.size(); i++)
			out.push_back({inv[i].item, inv[i].count, i});
		return out;
	}

	// Quartermaster: the campaign stock (quarterMaster tags) with what was bought / sold since
	const auto *sp = singlePlayerMode();
	const auto &state = SinglePlayerMode::campaignState();
	auto base = BunkerRoster::buildQuartermasterStock(
		state.quartermaster_tags, sp ? sp->unlockedQuartermasterItems() : vector<string>{});
	std::map<string, int> deltas = state.qm_stock_delta;
	for(const auto &def : base) {
		ProtoIndex pidx = findProto(def.proto_id, def.proto_type);
		if(!pidx.isValid())
			continue;
		Item item(pidx);
		int count = def.count;
		if(auto it = deltas.find(stockKey(item)); it != deltas.end()) {
			count += it->second;
			deltas.erase(it);
		}
		if(count > 0)
			out.push_back({item, count, -1});
	}
	for(const auto &[key, count] : deltas) {
		size_t colon = key.find(':');
		if(colon == string::npos || count <= 0)
			continue;
		int type = atoi(key.c_str());
		ProtoIndex pidx = findProto(key.substr(colon + 1), ProtoId(type));
		if(pidx.isValid())
			out.push_back({Item(pidx), count, -1});
	}
	return out;
}

vector<Pair<Item, int>> Controller::barterPlayerItems() const {
	vector<Pair<Item, int>> out;
	const Actor *actor = m_pc ? m_world->refEntity<Actor>(m_pc->entityRef()) : nullptr;
	if(!actor || actor->isDead())
		return out;
	const auto &inv = actor->inventory();
	for(int i = 0; i < inv.size(); i++)
		out.emplace_back(inv[i].item, inv[i].count);
	if(!inv.weapon().isDummy())
		out.emplace_back(Item(inv.weapon()), 1);
	return out;
}

// Takes a staged soldier entry out of his inventory: backpack index, or the hand weapon at
// index inventory size (barterPlayerItems)
static Maybe<Item> takeBarterPlayerItem(ActorInventory &inv, int index, int count) {
	if(index == inv.size() && !inv.weapon().isDummy()) {
		Item weapon(inv.weapon());
		int bi = inv.unequip(ItemType::weapon);
		if(bi >= 0)
			inv.remove(bi, 1);
		return weapon;
	}
	if(index < 0 || index >= inv.size())
		return none;
	Item item = inv[index].item;
	inv.remove(index, count);
	return item;
}

RetailBarterSide Controller::barterPlayerSide() const {
	RetailBarterSide side;
	const auto *sp = singlePlayerMode();
	const SoldierRPG *rpg = nullptr;
	if(sp && m_pc)
		rpg = sp->soldierRPGForEntity(m_pc->entityRef());
	if(!rpg && sp)
		rpg = sp->activeSoldierRPG();
	if(rpg) {
		side.barter = rpg->skills[(int)SkillId::barter];
		side.gambling = rpg->skills[(int)SkillId::gambling];
		side.luck = rpg->lck;
		side.charisma = rpg->cha;
		side.master_trader = retailPerkRank(*rpg, "Master Trader") > 0;
	}
	return side;
}

RetailBarterSide Controller::barterTraderSide() const {
	RetailBarterSide side;
	side.quarter_master = barterTraderIsQM();
	if(const Actor *npc = m_world->refEntity<Actor>(m_barter_trader))
		parseTradeStats(npc->retailTradeStats(), side);
	else
		side.barter = 147; // no trader on the map: bunker Alpha's Octavius (retail .mis)
	return side;
}

void Controller::openBarter(EntityRef trader, bool gamble) {
	m_barter_trader = trader;
	m_barter_gamble = gamble;
	openHubModal(HubModal::merchant);
}

// Prices of everything on the tables (the trader's view depends on what he already owns), then
// the quartermaster's scrip change.
void Controller::refreshBarterTable() {
	auto *sp = singlePlayerMode();
	Actor *actor = getActor();
	if(!sp || !actor)
		return;
	auto player = barterPlayerSide(), npc = barterTraderSide();
	// Retail price 0x553b40 uses the bartering soldier's own reputation (vfunc 0x350)
	const SoldierRPG *rpg = m_pc ? sp->soldierRPGForEntity(m_pc->entityRef()) : nullptr;
	if(!rpg)
		rpg = sp->activeSoldierRPG();
	int rep = rpg ? sp->soldierReputation(*rpg) : SinglePlayerMode::campaignState().karma;
	auto stock = barterTraderStock();
	auto owned = [&](const Item &item) {
		int n = 0;
		for(const auto &s : stock)
			if(s.item == item)
				n += s.count;
		return n;
	};
	auto itemOf = [](const hud::BarterOfferEntry &e) -> Maybe<Item> {
		ProtoIndex pidx = findProto(e.proto_id, e.proto_type);
		return pidx.isValid() ? Maybe<Item>(Item(pidx)) : none;
	};
	auto price = [&](hud::BarterOfferEntry &e, bool trader_side) {
		auto item = itemOf(e);
		if(!item)
			return;
		int value = max(0, item->proto().value);
		bool money = isMoneyItem(*item);
		e.is_money = money;
		e.unit_value =
			trader_side ?
				retailBuyPrice(player, npc, rep, value, e.count, money) :
				retailSellPrice(player, npc, rep, value, e.count, owned(*item),
								item->type() == ItemType::ammo, money);
	};
	for(auto &e : m_barter.player_offer)
		price(e, false);
	for(auto &e : m_barter.trader_offer)
		price(e, true);

	if(m_barter_gamble || !npc.quarter_master)
		return;

	// Quartermaster change (BOS.exe 0x457540): the scrip on the tables balances the goods
	auto &po = m_barter.player_offer;
	auto &to = m_barter.trader_offer;
	auto isScripEntry = [](const hud::BarterOfferEntry &e) { return e.proto_id == "brotherhood_scrip"; };
	po.erase(std::remove_if(po.begin(), po.end(), isScripEntry), po.end());
	to.erase(std::remove_if(to.begin(), to.end(), [](auto &e) { return e.auto_scrip; }), to.end());
	int goods_p = m_barter.playerOfferValue(), goods_t = m_barter.traderOfferValue();
	ProtoIndex scrip_idx = findProto("brotherhood_scrip", ProtoId::other);
	if(!scrip_idx.isValid())
		return;
	Item scrip(scrip_idx);
	int unit = max(1, scrip.proto().value);
	if(goods_p > goods_t) {
		hud::BarterOfferEntry e;
		e.label = scrip.name();
		e.proto_id = scrip.id();
		e.proto_type = ProtoId::other;
		e.count = (goods_p - goods_t) / unit;
		e.unit_value = e.count * unit;
		e.is_money = e.auto_scrip = true;
		if(e.count > 0)
			to.push_back(e);
	} else if(goods_t > goods_p) {
		int need = (goods_t - goods_p + unit - 1) / unit;
		const auto &inv = actor->inventory();
		for(int i = 0; i < inv.size() && need > 0; i++)
			if(isScrip(inv[i].item)) {
				hud::BarterOfferEntry e;
				e.label = scrip.name();
				e.proto_id = scrip.id();
				e.proto_type = ProtoId::other;
				e.count = min(need, inv[i].count);
				e.unit_value = e.count * unit;
				e.is_money = true;
				e.source_index = i;
				need -= e.count;
				po.push_back(e);
			}
	}
}

void Controller::executeBarterOffer() {
	auto *sp = singlePlayerMode();
	Actor *actor = getActor();
	if(!sp || !actor || actor->isDead())
		return;
	if(!m_barter.hasOffers())
		return;
	// OFFER only works when the soldier's table is worth at least the trader's (0x4554e7)
	if(m_barter.playerOfferValue() < m_barter.traderOfferValue())
		return;

	auto &state = SinglePlayerMode::campaignState();
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	Actor *npc = m_world->refEntity<Actor>(m_barter_trader);
	bool qm = barterTraderIsQM();
	auto stock = barterTraderStock();

	auto itemOf = [](const hud::BarterOfferEntry &e) -> Maybe<Item> {
		ProtoIndex pidx = findProto(e.proto_id, e.proto_type);
		return pidx.isValid() ? Maybe<Item>(Item(pidx)) : none;
	};

	// Soldier's table -> trader
	auto player_offer = m_barter.player_offer;
	std::sort(player_offer.begin(), player_offer.end(),
			  [](auto &a, auto &b) { return a.source_index > b.source_index; });
	for(const auto &e : player_offer) {
		auto item = itemOf(e);
		if(!item || !takeBarterPlayerItem(inv, e.source_index, e.count))
			continue;
		if(qm)
			state.qm_stock_delta[stockKey(*item)] += e.count;
		else if(npc)
			const_cast<ActorInventory &>(npc->inventory()).add(*item, e.count);
	}
	// Trader's table -> soldier
	auto trader_offer = m_barter.trader_offer;
	std::sort(trader_offer.begin(), trader_offer.end(),
			  [](auto &a, auto &b) { return a.source_index > b.source_index; });
	for(const auto &e : trader_offer) {
		auto item = itemOf(e);
		if(!item)
			continue;
		if(!e.auto_scrip) {
			if(qm)
				state.qm_stock_delta[stockKey(*item)] -= e.count;
			else if(npc && e.source_index >= 0 && e.source_index < (int)stock.size())
				const_cast<ActorInventory &>(npc->inventory()).remove(stock[e.source_index].source,
																	  e.count);
		}
		inv.add(*item, e.count);
	}
	m_barter.clearOffers();
	m_modal_status.clear();
}

void Controller::executeGamble() {
	auto *sp = singlePlayerMode();
	Actor *actor = getActor();
	Actor *npc = m_world->refEntity<Actor>(m_barter_trader);
	if(!sp || !actor || actor->isDead() || !npc)
		return;
	auto &state = SinglePlayerMode::campaignState();
	int &hate = state.gamble_hate[npc->tag()];
	int p = m_barter.playerOfferValue(), t = m_barter.traderOfferValue();
	auto result = retailGamble(barterPlayerSide(), barterTraderSide(), hate, p, t, rand() % 100);
	if(result.refused) {
		// "<trader>:\n" + gamble_NPCNo<n> (0x4566cb)
		string line = locale::get(format("gamble_NPCNo%", result.refusal_line).c_str(),
								  "You've got to be kidding.");
		openWarningBox(barterTraderName() + ":\n" + line, nullptr, true);
		return;
	}
	hate = result.new_gamble_hate;

	auto itemOf = [](const hud::BarterOfferEntry &e) -> Maybe<Item> {
		ProtoIndex pidx = findProto(e.proto_id, e.proto_type);
		return pidx.isValid() ? Maybe<Item>(Item(pidx)) : none;
	};
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	auto &npc_inv = const_cast<ActorInventory &>(npc->inventory());
	if(result.won) {
		// The trader's stake goes to the soldier; his own stake stays his
		auto stock = barterTraderStock();
		auto offer = m_barter.trader_offer;
		std::sort(offer.begin(), offer.end(),
				  [](auto &a, auto &b) { return a.source_index > b.source_index; });
		for(const auto &e : offer)
			if(auto item = itemOf(e)) {
				if(e.source_index >= 0 && e.source_index < (int)stock.size())
					npc_inv.remove(stock[e.source_index].source, e.count);
				inv.add(*item, e.count);
			}
	} else {
		auto offer = m_barter.player_offer;
		std::sort(offer.begin(), offer.end(),
				  [](auto &a, auto &b) { return a.source_index > b.source_index; });
		for(const auto &e : offer)
			if(auto item = itemOf(e); item && takeBarterPlayerItem(inv, e.source_index, e.count))
				npc_inv.add(*item, e.count);
	}
	m_barter.clearOffers();
}

// Retail WMoveStackInput layout (multi-take 322x254; ctor 0x4a4840): title (76,9)-(246,36),
// spinner at (221,46), digit 0 roundsm at (179,190), 1..9 in rows of three from (180,159)
// stepping 39 right / 31 up (0x4a4f33), CLEAR roundlg (218,190), ALL roundlg (25,130),
// DONE / CANCEL small buttons at (25,190) / (25,215).
static FRect moveItemsPanel(float2 vp) {
	float2 tl = (float2)(int2)((vp - float2(322.0f, 254.0f)) * 0.5f);
	return FRect(tl, tl + float2(322.0f, 254.0f));
}

static FRect moveItemsButtonRect(const FRect &panel, int id) {
	float2 o = panel.min();
	auto at = [&](float x, float y, float w, float h) { return FRect(o + float2(x, y), o + float2(x + w, y + h)); };
	if(id == 0)
		return at(179, 190, 39, 30);
	if(id >= 1 && id <= 9) {
		int row = (id - 1) / 3, col = (id - 1) % 3;
		return at(180 + 39 * col, 159 - 31 * row, 39, 30);
	}
	switch(id) {
	case 10:
		return at(218, 190, 78, 30);
	case 11:
		return at(25, 130, 78, 30);
	case 12:
		return at(25, 190, 125, 24);
	case 13:
		return at(25, 215, 125, 24);
	}
	return FRect();
}

int Controller::moveItemsButtonAt(float2 pos) const {
	FRect panel = moveItemsPanel(float2(m_gfx_device.window_ref->size()));
	for(int id = 0; id <= 13; id++)
		if(moveItemsButtonRect(panel, id).contains(pos))
			return id;
	return -1;
}

void Controller::openMoveItems(bool trader, bool from_table, int index, int count,
							   const Item &item) {
	m_move_items = {};
	m_move_items.active = true;
	m_move_items.trader = trader;
	m_move_items.from_table = from_table;
	m_move_items.index = index;
	m_move_items.max = m_move_items.value = count;
	m_move_items.fresh = true;
	m_move_items.item = item;
	m_move_items.stack = count;
}

int Controller::moveItemsInput(const InputEvent &event) {
	auto &mi = m_move_items;
	if(!mi.active)
		return 0;
	if(event.keyDown(InputKey::esc)) {
		mi.active = false;
		return 0;
	}
	int digit = -1;
	for(int d = 0; d <= 9; d++)
		if(event.keyDown('0' + d))
			digit = d;
	int btn = event.mouseButtonDown(InputButton::left) ? moveItemsButtonAt(float2(event.mousePos())) :
			  event.keyDown(InputKey::enter)		   ? 12 :
														 digit;
	if(btn >= 0 && btn <= 9) { // 0x4a5730: (value * 10 + digit) % 100000
		if(mi.fresh)
			mi.value = 0;
		mi.fresh = false;
		mi.value = (mi.value * 10 + btn) % 100000;
		audio::playSound("BUTN_Number", 1.0f);
	} else if(btn == 10) {
		mi.value = 0;
		mi.fresh = false;
	} else if(btn == 11) {
		mi.value = mi.max;
		mi.fresh = true;
	} else if(btn == 12) {
		mi.active = false;
		return max(0, min(mi.value, mi.max));
	} else if(btn == 13) {
		mi.active = false;
	}
	return 0;
}

void Controller::drawMoveItemsBox(Canvas2D &canvas) const {
	if(!m_move_items.active)
		return;
	float2 vp(m_gfx_device.window_ref->size());
	float2 mpos = float2(m_last_mouse_pos);
	FRect panel = moveItemsPanel(vp);
	if(auto back = res::getGuiTexture("back/Multi-take")) {
		canvas.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(panel);
	} else {
		canvas.setMaterial({});
		canvas.addFilledRect(panel, FColor(0.25f, 0.22f, 0.15f, 1.0f));
	}
	canvas.setMaterial({});
	auto &stencil = res::getFont("transformers_20");
	auto &font = res::getFont("liberation_16");
	auto &digits = res::getFont("bos_spin_large");
	Color gold(225, 190, 75);
	res::getFont("transformers_30").draw(canvas, FRect(panel.min() + float2(76, 7), panel.min() + float2(246, 38)),
				 {gold, ColorId::black, HAlign::center, VAlign::center},
				 locale::get("misc_moveItems", "MOVE ITEMS"));
	// spinner (gui/font/spin_large, 5 digits) in the counter slot
	digits.draw(canvas, FRect(panel.min() + float2(182, 44), panel.min() + float2(294, 68)),
				{Color(235, 225, 200), ColorId::black, HAlign::right, VAlign::center},
				stdFormat("%05d", clamp(m_move_items.value, 0, 99999)));
	// Left CRT: the moved item's slot (0x48fd20 at (19,44)-(158,117)), picture centred and
	// "x N" for a stack (0x490554: count > 1)
	if(!m_move_items.item.isDummy()) {
		FRect crt(panel.min() + float2(19, 44), panel.min() + float2(158, 117));
		FRect uv;
		if(auto tex = m_move_items.item.guiImage(false, uv)) {
			float2 sz(tex->size2D().x * uv.width(), tex->size2D().y * uv.height());
			float scale = min(1.0f, min(crt.width() / max(1.0f, sz.x), crt.height() / max(1.0f, sz.y)));
			sz *= scale;
			float2 pos = (float2)(int2)(crt.center() - sz * 0.5f);
			canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(pos, pos + sz), uv);
			canvas.setMaterial({});
		}
		if(m_move_items.stack > 1) { // retail r3_barter2: small white "x N" at the lower right
			string text = stdFormat("x %d", m_move_items.stack);
			const float k = res::textScale(0.66f);
			float2 tp(crt.ex() - 6.0f - float(font.evalExtents(text).width()) * k, crt.ey() - 14.0f);
			canvas.pushViewMatrix();
			canvas.mulViewMatrix(translation(float3(tp.x, tp.y, 0.0f)) * scaling(float3(k, k, 1.0f)));
			font.draw(canvas, float2(0.0f, 0.0f), {Color(235, 235, 235), ColorId::black}, text);
			canvas.popViewMatrix();
		}
	}
	int hover = moveItemsButtonAt(mpos);
	for(int id = 0; id <= 11; id++) {
		FRect r = moveItemsButtonRect(panel, id);
		bool large = id >= 10;
		string up = large ? "btn/roundlg_up" : "btn/roundsm_up";
		string dn = large ? "btn/roundlg_dn" : "btn/roundsm_dn";
		if(auto tex = res::getGuiTexture((hover == id ? dn : up).c_str())) {
			canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			canvas.addFilledRect(r);
		}
		canvas.setMaterial({});
		string label = id < 10	  ? stdFormat("%d", id) :
					   id == 10 ? string(locale::get("calc_clear", "CLEAR")) :
								  string(locale::get("genericGui_all", "ALL"));
		font.draw(canvas, r, {gold, ColorId::black, HAlign::center, VAlign::center}, label);
	}
	retail_ui::drawSmallButton(canvas, moveItemsButtonRect(panel, 12), locale::get("genericGui_done", "DONE"),
					hover == 12);
	retail_ui::drawSmallButton(canvas, moveItemsButtonRect(panel, 13),
					locale::get("genericGui_cancel", "CANCEL"), hover == 13);
}

}
