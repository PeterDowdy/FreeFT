// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

// Retail Fallout Tactics 1.27 barter and gamble rules (BOS.exe WBarterTable / Actor price
// functions). Prices are what the barter tables show; money (pull tabs, BOS scrip) keeps its
// face value.

#include "game/base.h"

namespace game {

struct RetailBarterSide {
	int barter = 0, gambling = 0, luck = 5, charisma = 5;
	bool quarter_master = false; // "Is QuarterMaster"
	bool master_trader = false;	 // perk (player side only)
};

// Price factor from the Barter difference d (BOS.exe 0x553b40): m = 1 + (maxM - 1) *
// min(|d| / 300, 1), maxM = 2.5 when a quartermaster is involved, else 2; d > 0 -> m, else 1/m.
float retailBarterFactor(int d, bool quarter_master);

// The player takes `count` items of `value` (ValueBase) from the trader (0x553b40).
// rep: the player squad's reputation (-1000..1000).
int retailBuyPrice(const RetailBarterSide &player, const RetailBarterSide &npc, int rep, int value,
				   int count, bool is_money);

// The player gives `count` items to the trader (0x5544f0); trader_owned: how many of the item
// the trader already has, many_cap: item kinds the trader takes in bulk (cap 1000, else 3).
int retailSellPrice(const RetailBarterSide &player, const RetailBarterSide &npc, int rep,
					int value, int count, int trader_owned, bool many_cap, bool is_money);

// GAMBLE (BOS.exe 0x455e70): player_stake / trader_stake are the two table values,
// gamble_hate the trader's GambleHate, roll a d100 (0..99).
struct RetailGambleResult {
	bool refused = false;
	int refusal_line = 0; // gamble_NPCNo<n>
	int chance = 0;
	bool won = false;
	int new_gamble_hate = 0;
};
RetailGambleResult retailGamble(const RetailBarterSide &player, const RetailBarterSide &npc,
								int gamble_hate, int player_stake, int trader_stake, int roll);

}
