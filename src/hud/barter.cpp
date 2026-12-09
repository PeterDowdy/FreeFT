// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/barter.h"

namespace hud {

int BarterState::playerOfferValue() const {
	int total = 0;
	for(const auto &entry : player_offer)
		total += entry.totalValue();
	return total;
}

int BarterState::traderOfferValue() const {
	int total = 0;
	for(const auto &entry : trader_offer)
		total += entry.totalValue();
	return total;
}

int BarterState::netBalance() const { return playerOfferValue() - traderOfferValue(); }

void BarterState::addPlayerOffer(const BarterOfferEntry &entry) {
	if(entry.source_index >= 0) {
		for(const auto &existing : player_offer) {
			if(existing.source_index == entry.source_index)
				return;
		}
	}
	player_offer.push_back(entry);
}

void BarterState::addTraderOffer(const BarterOfferEntry &entry) { trader_offer.push_back(entry); }

void BarterState::removePlayerOffer(int index) {
	if(index >= 0 && index < (int)player_offer.size())
		player_offer.erase(player_offer.begin() + index);
}

void BarterState::removeTraderOffer(int index) {
	if(index >= 0 && index < (int)trader_offer.size())
		trader_offer.erase(trader_offer.begin() + index);
}

void BarterState::clearOffers() {
	player_offer.clear();
	trader_offer.clear();
}

bool BarterState::canConfirm(int player_scrip) const {
	if(!hasOffers())
		return false;
	int net = netBalance();
	return net >= 0 || player_scrip >= -net;
}

} // namespace hud
