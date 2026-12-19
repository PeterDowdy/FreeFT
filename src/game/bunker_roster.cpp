// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/bunker_roster.h"

#include "game/item.h"
#include "game/character_rules.h"
#include "game/retail_campaign.h"
#include "game/trigger_vm.h"

#include <algorithm>
#include <cctype>

namespace game {

namespace {

string toLowerAscii(const string &s) {
	string out = s;
	for(char &c : out)
		c = (char)std::tolower((unsigned char)c);
	return out;
}

string prettyLabelFromProto(const string &proto_id) {
	string out;
	bool cap = true;
	for(char c : proto_id) {
		if(c == '_' || c == '-') {
			out.push_back(' ');
			cap = true;
		} else {
			out.push_back(cap ? (char)std::toupper((unsigned char)c) : c);
			cap = false;
		}
	}
	return out;
}

ProtoId inferProtoType(const string &proto_id) {
	string low = toLowerAscii(proto_id);
	if(low.find("armour") != string::npos || low.find("armor") != string::npos)
		return ProtoId::armour;
	if(low.find("9mm") != string::npos || low.find("556") != string::npos ||
	   low.find("762") != string::npos || low.find("45_cal") != string::npos ||
	   low.find("44_mag") != string::npos || low.find("shells") != string::npos ||
	   low.find("fusion_cell") != string::npos || low.find("2mm_ec") != string::npos ||
	   low.find("rocket_ap") != string::npos || low.find("flamer_fuel") != string::npos)
		return ProtoId::ammo;
	if(low.find("stimpak") != string::npos || low.find("rad_") != string::npos ||
	   low.find("kit") != string::npos || low.find("bag") != string::npos ||
	   low.find("lockpick") != string::npos || low.find("grenade") != string::npos ||
	   low.find("mine") != string::npos || low.find("buffout") != string::npos ||
	   low.find("mentats") != string::npos || low.find("psycho") != string::npos ||
	   low.find("jet") != string::npos || low.find("stealth_boy") != string::npos ||
	   low.find("battery") != string::npos || low.find("book") != string::npos ||
	   low.find("handbook") != string::npos || low.find("bullets") != string::npos ||
	   low.find("electronics") != string::npos || low.find("molotov") != string::npos)
		return ProtoId::other;
	return ProtoId::weapon;
}

} // namespace

const vector<RetailRecruit> &BunkerRoster::allRecruits() {
	static const vector<RetailRecruit> s_recruits = [] {
		vector<RetailRecruit> out;
		out.reserve(retail::g_recruit_count);
		for(int i = 0; i < retail::g_recruit_count; i++) {
			const auto &src = retail::g_recruits[i];
			RetailRecruit r;
			r.name = src.name;
			r.race = src.race;
			r.actor_proto = src.actor_proto;
			r.bio = src.desc;
			r.pool_tag = src.pool_tag;
			r.min_rank_idx = std::max(1, retail::rankIndex(src.rank));
			r.rank_idx = std::max(0, retail::rankIndex(src.rank));
			for(int s = 0; s < 7; s++)
				r.special[s] = src.special[s];
			for(int t = 0, n = 0; t < 4 && src.tags[t] >= 0 && n < 3; t++)
				r.tag_skills[n++] = src.tags[t];
			for(int k = 0; k < 18; k++)
				r.skill_bonus[k] = src.skill_bonus[k];
			r.hit_points = src.hit_points;
			r.xp = src.xp;
			r.armour = src.armour;
			r.colors = src.colors ? src.colors : "";
			if(src.ent && *src.ent) {
				string stem = src.ent;
				if(auto dot = stem.rfind('.'); dot != string::npos)
					stem.resize(dot);
				r.portrait = "CORE_rec_" + stem;
			}
			out.push_back(std::move(r));
		}
		return out;
	}();
	return s_recruits;
}

bool BunkerRoster::isRecruitAvailable(const RetailRecruit &r, const std::set<string> &pool_tags) {
	for(const auto &tag : pool_tags)
		if(toLowerAscii(tag) == toLowerAscii(r.pool_tag))
			return true;
	return false;
}

vector<const RetailRecruit *> BunkerRoster::availableRecruits(const std::set<string> &pool_tags,
															  int player_rank_idx,
															  const std::set<string> &hired_names) {
	vector<const RetailRecruit *> out;
	for(const auto &r : allRecruits()) {
		if(!isRecruitAvailable(r, pool_tags) || r.min_rank_idx > player_rank_idx)
			continue;
		if(hired_names.count(r.name) > 0)
			continue;
		out.push_back(&r);
	}
	return out;
}

const RetailRecruit *BunkerRoster::findRecruit(const string &name) {
	string target = toLowerAscii(name);
	for(const auto &r : allRecruits()) {
		if(toLowerAscii(r.name) == target)
			return &r;
	}
	return nullptr;
}

vector<DynamicStockItem> BunkerRoster::buildQuartermasterStock(const std::set<string> &qm_tags,
															   const vector<string> &unlocked_items) {
	vector<DynamicStockItem> stock;
	auto addItem = [&](ProtoIndex pidx, int count) {
		if(!pidx.isValid() || count <= 0)
			return;
		string id = getProto(pidx).id;
		for(auto &existing : stock) {
			if(existing.proto_id == id && existing.proto_type == pidx.type()) {
				existing.count += count;
				return;
			}
		}
		DynamicStockItem item;
		string name = pidx.type() == ProtoId::actor || pidx.type() == ProtoId::actor_armour ?
						  string() :
						  Item(pidx).name();
		item.label = name.empty() ? prettyLabelFromProto(id) : name;
		item.proto_id = id;
		item.proto_type = pidx.type();
		item.count = count;
		stock.push_back(std::move(item));
	};

	for(const auto &[retail_item, count] : retail::quartermasterStock(qm_tags))
		addItem(TriggerVM::retailItemProto(retail_item), count);

	// Quest / salvage items unlocked in play
	for(const auto &proto_id : unlocked_items) {
		if(proto_id.empty())
			continue;
		ProtoIndex pidx = findProto(proto_id, inferProtoType(proto_id));
		if(!pidx.isValid())
			pidx = TriggerVM::retailItemProto(proto_id);
		addItem(pidx, pidx.isValid() && pidx.type() == ProtoId::ammo ? 40 : 1);
	}
	return stock;
}

} // namespace game
