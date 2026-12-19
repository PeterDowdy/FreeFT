// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/retail_barter.h"

namespace game {

float retailBarterFactor(int d, bool quarter_master) {
	float max_m = quarter_master ? 2.5f : 2.0f; // 0x80c174
	float t = clamp(float(std::abs(d)) * (1.0f / 300.0f), 0.0f, 1.0f);
	float m = 1.0f + (max_m - 1.0f) * t;
	return d > 0 ? m : 1.0f / m;
}

static int clampRep(int rep) { return clamp(rep, -1000, 1000); }

int retailBuyPrice(const RetailBarterSide &player, const RetailBarterSide &npc, int rep, int value,
				   int count, bool is_money) {
	if(is_money)
		return count * value;
	int d = npc.barter - (player.barter + clampRep(rep) / 20);
	float f = retailBarterFactor(d, player.quarter_master || npc.quarter_master);
	float v = float(value);
	if(player.master_trader)
		v *= 0.75f;
	if(npc.quarter_master)
		v *= 0.75f;
	return int(float(count) * f * v);
}

int retailSellPrice(const RetailBarterSide &player, const RetailBarterSide &npc, int rep,
					int value, int count, int trader_owned, bool many_cap, bool is_money) {
	if(is_money)
		return count * value;
	int p1 = int(0.9f * float(retailBuyPrice(player, npc, rep, value, count, false)));

	// The trader's own view: past N items of a kind each extra one is worth less
	int n = many_cap ? 1000 : 3;
	if(npc.quarter_master)
		n *= 5;
	auto f = [n](float x) { return x * float(n) / (x + float(n)); };
	float q = float(count);
	if(count + trader_owned > n)
		q = float(max(0, n - trader_owned)) + f(float(count + trader_owned - n)) -
			f(float(max(0, trader_owned - n)));
	bool qm = player.quarter_master || npc.quarter_master;
	float k = qm ? 0.25f : 0.5f;
	int d = (player.barter + clampRep(rep) / 20) - npc.barter;
	int p2 = int(q * float(value) * k * retailBarterFactor(d, qm) + 0.5f);
	return min(p1, p2);
}

RetailGambleResult retailGamble(const RetailBarterSide &player, const RetailBarterSide &npc,
								int gamble_hate, int player_stake, int trader_stake, int roll) {
	RetailGambleResult out;
	out.new_gamble_hate = gamble_hate;
	int total = player_stake + trader_stake;
	int pct = total > 0 ? int(100.0 * double(player_stake) / double(total)) : 0;
	out.chance = int(double(pct) * double(player.gambling + 100) / double(npc.gambling + 100) +
					 double(player.luck - npc.luck));
	int margin = 4 * player.charisma - gamble_hate + 45 - pct;
	if(margin < 0 || pct > 90) {
		out.refused = true;
		out.refusal_line = (margin < -30 || pct > 90) ? 0 : clamp(gamble_hate / 10 + 1, 1, 6);
		return out;
	}
	out.won = roll < out.chance;
	if(out.won)
		out.new_gamble_hate += (100 - pct) / 15;
	else if(pct > 0 && player_stake > 100)
		out.new_gamble_hate -= 2;
	return out;
}

}
