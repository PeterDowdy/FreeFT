// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/crit_table.h"

#include <algorithm>
#include <cmath>

namespace game {

namespace {

	// Verbatim bytes of BOS.exe .data VA 0x8A6C54 .. 0x8A6D8F (file offset 0x4A6C54).
	// 0x8A6C54: general table, 0x8A6CA8: HtH table (vtable+0xCC false: melee),
	// 0x8A6CFC: HtH table (vtable+0xCC true: unarmed). Each is 9 locations x 9 effects + 3 pad
	// bytes. The bytes after the last table (other data, then the string "Invalid Body
	// Location...") are kept from the retail-parity port (retail bug C1: its HtH column walk
	// read past the table); the fixed row walk stays inside the tables.
	const unsigned char s_bos_crit_bytes[] = {
	30, 20, 25, 13, 0, 0, 9, 0, 0, 25, 25, 30, 13, 0, 0, 5, 0, 0,
	25, 25, 13, 15, 0, 0, 18, 0, 1, 20, 30, 5, 28, 0, 0, 15, 0, 1,
	30, 20, 5, 28, 12, 0, 0, 5, 0, 30, 20, 5, 28, 0, 12, 0, 5, 0,
	20, 35, 15, 15, 0, 0, 5, 0, 1, 20, 15, 40, 22, 0, 0, 0, 0, 0,
	20, 15, 40, 22, 0, 0, 0, 0, 0, 0, 0, 0, 15, 0, 30, 10, 20, 20,
	5, 5, 0, 25, 0, 20, 40, 5, 5, 0, 0, 0, 20, 0, 15, 40, 0, 0,
	20, 0, 0, 20, 0, 10, 45, 0, 0, 20, 0, 0, 20, 0, 5, 30, 35, 0,
	0, 5, 0, 20, 0, 5, 30, 0, 35, 0, 5, 0, 20, 0, 40, 30, 0, 0,
	5, 0, 0, 20, 0, 35, 35, 0, 0, 5, 0, 0, 20, 0, 35, 35, 0, 0,
	5, 0, 0, 0, 0, 0, 20, 0, 30, 10, 15, 15, 5, 0, 0, 20, 0, 30,
	30, 5, 5, 0, 0, 0, 20, 0, 10, 30, 0, 0, 30, 0, 0, 20, 0, 10,
	50, 0, 0, 10, 0, 0, 20, 0, 0, 40, 30, 0, 0, 0, 0, 20, 0, 0,
	40, 0, 30, 0, 0, 0, 20, 0, 30, 35, 0, 0, 5, 0, 0, 20, 0, 30,
	35, 0, 0, 5, 0, 0, 20, 0, 30, 35, 0, 0, 5, 0, 0, 0, 0, 0,
	35, 0, 0, 35, 0, 31, 0, 5, 30, 0, 0, 25, 25, 11, 5, 5, 20, 15,
	15, 20, 10, 11, 5, 5, 1, 1, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0,
	1, 1, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 73, 110, 118, 97, 108, 105,
	100, 32, 66, 111, 100, 121, 32, 76, 111, 99,
	};
	constexpr int general_table_offset = 0x00;
	constexpr int melee_table_offset = 0x54;
	constexpr int unarmed_table_offset = 0xA8;
	constexpr int effect_count = 9;

	int byteAt(int offset) {
		if(offset < 0 || offset >= (int)sizeof(s_bos_crit_bytes))
			return 0;
		return s_bos_crit_bytes[offset];
	}

	int tableOffset(CritTable table) {
		return table == CritTable::general ? general_table_offset :
			   table == CritTable::melee   ? melee_table_offset :
											 unarmed_table_offset;
	}

	void setEffect(CritResult &out, int k) {
		switch(k) {
		case 0:
			out.bypass_armour = true;
			break;
		case 1:
			out.double_damage = true;
			break;
		case 2:
			out.knock_over = true;
			break;
		case 3:
			out.injury = true;
			break;
		case 4:
			out.drop_right = true;
			break;
		case 5:
			out.drop_left = true;
			break;
		case 6:
			out.knockout = true;
			break;
		case 7:
			out.weapon_damage = true;
			break;
		case 8:
			out.mega_damage = true;
			break;
		}
	}

	// One pass of 0x61C550 / 0x61C6C0 (recursive in the "multiple" case).
	// Retail bug C1: the HtH walk 0x61C6C0 stepped 9 bytes per effect (row location + k,
	// column 0); fixed: every table walks across its location row, as 0x61C550 does.
	void walkTable(CritTable table, int loc, int roll, const CritRandom &rnd, CritResult &out,
				   int depth) {
		int base = tableOffset(table);
		for(int guard = 0; guard < 4; guard++) {
			int total = 0, k = 0;
			for(; k < effect_count; k++) {
				int offset = base + 9 * loc + k;
				total += byteAt(offset);
				if(roll < total)
					break;
			}
			if(k < effect_count) {
				setEffect(out, k);
				return;
			}
			// Multiple: one roll in [50, total - 5] (recursive), then one in [1, 49].
			out.multiple = true;
			if(depth < 4)
				walkTable(table, loc, retailRandInt(50.0f, float(total - 5), rnd), rnd, out,
						  depth + 1);
			roll = retailRandInt(1.0f, 49.0f, rnd);
		}
	}
}

int retailLocationCritBonus(RetailLoc loc) {
	static const int bonus[retail_location_count] = {0, 3, 10, 30, 7, 7, 8, 5, 5};
	return bonus[std::clamp((int)loc, 0, retail_location_count - 1)];
}

RetailLoc retailLocationFromAimZone(int aim_zone, float side01) {
	bool right = side01 < 0.5f;
	switch(aim_zone) {
	case 1:
		return RetailLoc::head;
	case 2:
		return RetailLoc::eyes;
	case 3:
		return right ? RetailLoc::right_arm : RetailLoc::left_arm;
	case 4:
		return right ? RetailLoc::right_leg : RetailLoc::left_leg;
	case 5:
		return RetailLoc::groin;
	case aim_zone_aimed_torso:
		return RetailLoc::torso;
	default:
		return RetailLoc::none;
	}
}

int retailRandInt(float lo, float hi, const CritRandom &rnd) {
	if(hi < lo)
		std::swap(lo, hi);
	return int(lo + (hi - lo) * rnd());
}

void CritResult::merge(const CritResult &rhs) {
	bypass_armour |= rhs.bypass_armour;
	double_damage |= rhs.double_damage;
	knock_over |= rhs.knock_over;
	injury |= rhs.injury;
	drop_right |= rhs.drop_right;
	drop_left |= rhs.drop_left;
	knockout |= rhs.knockout;
	weapon_damage |= rhs.weapon_damage;
	mega_damage |= rhs.mega_damage;
	multiple |= rhs.multiple;
	if(location == RetailLoc::none)
		location = rhs.location;
}

void CritResult::finalize() {
	armor_bypass = bypass_armour ? 1.0f : 0.0f;
	knockdown = knock_over;
	drop_weapon = drop_right || drop_left;
	instant_kill = mega_damage;
	blind = concussed = winded = cripple_arm = cripple_leg = right_side = false;
	if(injury) {
		switch(location) {
		case RetailLoc::torso:
		case RetailLoc::groin:
			winded = true; // POPUP_injuryTorso / POPUP_injuryGroin = "Winded"
			break;
		case RetailLoc::head:
			concussed = true; // POPUP_injuryHead = "Concussed"
			break;
		case RetailLoc::eyes:
			blind = true; // POPUP_injuryEyes = "Blinded"
			break;
		case RetailLoc::right_arm:
		case RetailLoc::left_arm:
			cripple_arm = true;
			right_side = location == RetailLoc::right_arm;
			break;
		case RetailLoc::right_leg:
		case RetailLoc::left_leg:
			cripple_leg = true;
			right_side = location == RetailLoc::right_leg;
			break;
		default:
			break; // untargeted: no injury identifier exists for location 0
		}
	}
	desc = mega_damage		? "Critical hit! Mega damage!" :
		   double_damage	? "Critical hit! Double damage!" :
		   bypass_armour	? "Critical hit! Bypassed armour!" :
		   knockout			? "Critical hit! Knocked out!" :
		   knock_over		? "Critical hit! Knocked over!" :
		   drop_weapon		? "Critical hit! Dropped weapon!" :
		   weapon_damage	? "Critical hit! Weapon damaged!" :
		   injury			? "Critical hit! Injured!" :
							  "Critical hit!";
}

int retailCritWeight(CritTable table, int location, int effect) {
	return byteAt(tableOffset(table) + 9 * location + effect);
}

CritResult rollRetailCrit(CritTable table, RetailLoc loc, int roll, const CritRandom &rnd) {
	CritResult out;
	out.location = loc;
	walkTable(table, std::clamp((int)loc, 0, retail_location_count - 1), roll, rnd, out, 0);
	out.finalize();
	return out;
}

int retailCritEffectRoll(int margin, bool better_criticals, bool heavy_handed,
						 const CritRandom &rnd) {
	float lo = 1.0f, hi = float(margin + 1);
	float a = lo + (hi - lo) * rnd();
	float b = 100.0f * rnd();
	int roll = int(a + b);
	if(better_criticals)
		roll = int(double(roll) * 1.2); // BOS.exe double 0x80C160
	if(heavy_handed)
		roll = retailRandInt(1.0f, float(roll), rnd);
	return std::clamp(roll, 1, 100);
}

float retailCritDamageMultiplier(const CritResult &cr, bool target_passes_luck,
								 const CritRandom &rnd) {
	int mult = cr.double_damage ? 2 : 1;
	if(!cr.mega_damage)
		return float(mult);
	if(target_passes_luck)
		return 4.0f;
	// rand() / 32768 (15-bit), ^4 * 100 + 4, times the double-damage factor, truncated.
	double r = double(int(rnd() * 32768.0f)) * 3.0518e-05;
	return float(int((std::pow(r, 4.0) * 100.0 + 4.0) * mult));
}

int retailGeneralCritChance(const RetailCritChanceParams &p) {
	int c = p.crit_stat;
	if(p.jinxed)
		c += 20;
	c += retailLocationCritBonus(p.location) + p.mode_crit;
	// "very close range against a prone target" (Manual p.32): +5 within 3 units (retail
	// world units; read here as retail tiles - UNDOCUMENTED unit).
	if(p.target_prone && p.distance_tiles < 3.0f)
		c += 5;
	if(p.from_behind)
		c += 2;
	if(p.sneaking)
		c += 5;
	int skill = p.target_organic ? p.doctor : p.science;
	c += std::max(0, (skill - 30) / 15);
	if(p.hit_chance > 100)
		c += (p.hit_chance - 100) / 10;
	return c;
}

int retailHtHCritChance(const RetailCritChanceParams &p) {
	int c = p.target_prone ? 15 : 5;
	if(p.target_down)
		c += 20;
	if(p.from_behind)
		c += 10;
	int skill = p.target_organic ? p.doctor : p.science;
	c += std::max(0, (skill - 30) / 15);
	c += p.crit_stat;
	if(p.jinxed)
		c += 20;
	c = int(double(p.strength) * 1.5 + double(c)); // BOS.exe double 0x809580
	c -= p.target_ac;
	if(p.sneaking)
		c += 30;
	c += retailLocationCritBonus(p.location) + p.mode_crit;
	int defense = std::max(std::max(p.target_unarmed, p.target_melee), 30);
	c = int(float(p.weapon_skill - defense) * 0.33333334f + float(c)); // float 0x809564
	if(p.slayer && p.unarmed)
		c += 50;
	if(p.unarmed)
		c = int(float(c) * 1.2f); // float 0x80C110
	return c;
}

FumbleResult rollFumbleTable(int roll, bool uses_ammo) {
	FumbleResult out;
	// Outcome order = CriticalMiss bit order in BOS.exe 0x622FD6.
	static const int with_ammo[8] = {0, 1, 2, 3, 4, 5, 6, 7};
	static const int without_ammo[5] = {0, 3, 4, 5, 7};
	int r = std::clamp(roll, 0, 99);
	int k = uses_ammo ? with_ammo[r * 8 / 100] : without_ammo[r * 5 / 100];
	switch(k) {
	case 0:
		out.fumble = true;
		out.desc = "Critical miss!";
		break;
	case 1:
		out.lose_ammo = true;
		out.desc = "Critical miss! Lost ammo.";
		break;
	case 2:
		out.drop_ammo = true;
		out.desc = "Critical miss! Dropped all ammo.";
		break;
	case 3:
		out.lose_ap = out.lose_turn = true;
		out.desc = "Critical miss! Stumbled badly.";
		break;
	case 4:
		out.drop_weapon = true;
		out.desc = "Critical miss! Dropped weapon!";
		break;
	case 5:
		out.self_hit = true;
		out.desc = "Critical miss! Hit self!";
		break;
	case 6:
		out.weapon_jam = true;
		out.desc = "Critical miss! Damaged weapon!";
		break;
	case 7:
		out.critical_self = true;
		out.desc = "Critical miss! Critically hit self!";
		break;
	}
	return out;
}

}
