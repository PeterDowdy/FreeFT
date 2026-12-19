// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail barter and gamble (BOS.exe WBarterTable 0x454330, catalogue §4c Barter). Prices come
// from game/retail_barter (Actor price functions 0x553b40 / 0x5544f0); the tables swap on
// OFFER when the soldier's side is worth at least the trader's (0x4554e7, no refusal, no change
// given); a quartermaster makes his own change in BOS scrip (0x457540); GAMBLE replaces OFFER
// for gambling traders (0x455e70).

#include "io/controller.h"

#include "game/actor.h"
#include "game/bunker_roster.h"
#include "game/character_rules.h"
#include "game/inventory.h"
#include "game/single_player_mode.h"
#include "sys/locale.h"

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
	int rep = SinglePlayerMode::campaignState().karma;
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
		if(!item || e.source_index < 0 || e.source_index >= inv.size())
			continue;
		inv.remove(e.source_index, e.count);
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
			if(auto item = itemOf(e); item && e.source_index >= 0 && e.source_index < inv.size()) {
				inv.remove(e.source_index, e.count);
				npc_inv.add(*item, e.count);
			}
	}
	m_barter.clearOffers();
}

}
