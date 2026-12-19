// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"
#include "game/proto.h"

namespace hud {

struct BarterOfferEntry {
	string label;
	string proto_id;
	game::ProtoId proto_type = game::ProtoId::other;
	int count = 1;
	int unit_value = 0;
	int source_index = -1; // inventory index (player) or stock index (trader)
	bool is_money = false;	 // pull tabs / BOS scrip (face value)
	bool auto_scrip = false; // quartermaster's change: scrip made for the trade (BOS.exe 0x457540)

	int totalValue() const { return unit_value; }
};

struct BarterState {
	vector<BarterOfferEntry> player_offer;
	vector<BarterOfferEntry> trader_offer;

	int playerOfferValue() const;
	int traderOfferValue() const;
	// Positive = trader owes player scrip; Negative = player owes trader scrip.
	int netBalance() const;

	void addPlayerOffer(const BarterOfferEntry &entry);
	void addTraderOffer(const BarterOfferEntry &entry);
	void removePlayerOffer(int index);
	void removeTraderOffer(int index);
	void clearOffers();

	bool hasOffers() const { return !player_offer.empty() || !trader_offer.empty(); }
	bool canConfirm(int player_scrip) const;
};

} // namespace hud
