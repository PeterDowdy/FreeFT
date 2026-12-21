// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#include "game/mp_options.h"

#include "game/retail_entities.h"
#include "res_manager.h"
#include <map>
#include <cctype>
#include <filesystem>
#include <fwk/io/memory_stream.h>
#include <fwk/io/xml.h>
#include <mutex>

namespace game {

const char *mpModeForGameType(int type) {
	switch(type) {
	case 2:
		return "assault";
	case 3:
		return "ctf";
	case 4:
		return "scavenger";
	default:
		return "skirmish";
	}
}

int mpGameTypeForMode(Str mode) {
	if(mode == "assault")
		return 2;
	if(mode == "ctf")
		return 3;
	if(mode == "scavenger")
		return 4;
	return 1;
}

const char *mpPointsLimitLabel(int type) {
	// gui_text optionsNet_pointsLimit* labels
	switch(type) {
	case 2:
		return "Points";
	case 3:
		return "Caps";
	case 4:
		return "Items";
	default:
		return "Frags";
	}
}

namespace {
	string lowerAscii(Str s) {
		string out(s);
		for(char &c : out)
			c = (char)std::tolower((unsigned char)c);
		for(char &c : out)
			if(c == '\\')
				c = '/';
		return out;
	}

	string mapKey(Str map_name) {
		string s = lowerAscii(map_name);
		for(const char *prefix : {"data/maps/", "maps/"})
			if(s.starts_with(prefix))
				s = s.substr(strlen(prefix));
		for(const char *suffix : {".xml", ".mod", ".mis"})
			if(s.ends_with(suffix)) {
				s.resize(s.size() - strlen(suffix));
				break;
			}
		return s;
	}

	vector<MpMapInfo> loadMpMaps() {
		vector<MpMapInfo> out;
		vector<string> candidates = {"data/mp_maps.xml"};
		if(ResManager::hasInstance())
			candidates.insert(candidates.begin(),
							  string(ResManager::instance().dataPath()) + "mp_maps.xml");
		for(const auto &path : candidates) {
			std::error_code ec;
			if(!std::filesystem::exists(path, ec))
				continue;
			auto doc = XmlDocument::load(path);
			if(!doc)
				continue;
			CXmlNode root = doc->child("mp_maps");
			for(auto node = root ? root.child("map") : CXmlNode(); node; node = node.sibling("map")) {
				MpMapInfo info;
				info.file = node.tryAttrib("file", "");
				info.type = node.tryAttrib<int>("type", 1);
				info.max_players = node.tryAttrib<int>("max_players", 16);
				string teams = node.tryAttrib("teams", "");
				size_t pos = 0;
				while(pos <= teams.size()) {
					size_t bar = teams.find('|', pos);
					if(bar == string::npos)
						bar = teams.size();
					if(bar > pos)
						info.teams.emplace_back(teams.substr(pos, bar - pos));
					pos = bar + 1;
				}
				info.name_key = node.tryAttrib("name_key", "");
				info.desc_key = node.tryAttrib("desc_key", "");
				info.author = node.tryAttrib("author", "");
				if(!info.file.empty())
					out.emplace_back(std::move(info));
			}
			break;
		}
		return out;
	}
}

namespace {
	struct MpPool {
		vector<CustomSoldierDef> soldiers;
		vector<string> store;
		std::map<string, int> store_values; // lower-case path -> .ent ValueBase
	};

	MpPool loadMpPool() {
		MpPool out;
		vector<string> candidates = {"data/mp_pool.xml"};
		if(ResManager::hasInstance())
			candidates.insert(candidates.begin(),
							  string(ResManager::instance().dataPath()) + "mp_pool.xml");
		for(const auto &path : candidates) {
			std::error_code ec;
			if(!std::filesystem::exists(path, ec))
				continue;
			auto doc = XmlDocument::load(path);
			if(!doc)
				continue;
			CXmlNode root = doc->child("mp_pool");
			for(auto node = root ? root.child("character") : CXmlNode(); node;
				node = node.sibling("character")) {
				CustomSoldierDef def;
				if(loadChrNode(node, def))
					out.soldiers.emplace_back(std::move(def));
			}
			if(CXmlNode store = root ? root.child("store") : CXmlNode())
				for(auto item = store.child("item"); item; item = item.sibling("item"))
				{
					out.store.emplace_back(item.tryAttrib("path", ""));
					if(int value = item.tryAttrib<int>("value", 0); value > 0)
						out.store_values[lowerAscii(out.store.back())] = value;
				}
			break;
		}
		return out;
	}

	const MpPool &mpPool() {
		static std::once_flag s_once;
		static MpPool s_pool;
		std::call_once(s_once, [] { s_pool = loadMpPool(); });
		return s_pool;
	}
}

const vector<CustomSoldierDef> &mpPremadePool() { return mpPool().soldiers; }
const vector<string> &mpStoreItems() { return mpPool().store; }

const CustomSoldierDef *findPremade(const CustomSoldierDef &def) {
	for(const auto &premade : mpPremadePool())
		if(sameSoldierSheet(premade, def))
			return &premade;
	return nullptr;
}

const CustomSoldierDef *premadeSpecialOrigin(const CustomSoldierDef &def) {
	int special[7];
	mpCreatorSpecial(def, special);
	for(const auto &premade : mpPremadePool())
		if(premade.race == def.race && std::equal(special, special + 7, premade.special))
			return &premade;
	return nullptr;
}

string mpValidPortrait(const CustomSoldierDef &def) {
	if(!def.portrait.empty()) {
		if(isRetailPortraitChoice(def, def.portrait))
			return def.portrait;
		for(const auto &premade : mpPremadePool())
			if(premade.portrait == def.portrait)
				return def.portrait;
	}
	return mpDefaultPortrait(def.race, def.actor_proto == "female");
}

string mpItemCategory(Str item_path) {
	string path = lowerAscii(item_path);
	for(const char *prefix : {"entities/items/", "entities/weapons/"})
		if(path.starts_with(prefix)) {
			size_t start = strlen(prefix), slash = path.find('/', start);
			if(slash == string::npos)
				return "";
			// Keep the original capitalisation of the folder name
			return string(item_path.substr(start, slash - start));
		}
	return "";
}

vector<string> mpStoreCategories() {
	vector<string> out;
	for(const auto &item : mpStoreItems()) {
		string cat = mpItemCategory(item);
		if(!cat.empty() && !isOneOf(cat, out))
			out.emplace_back(std::move(cat));
	}
	return out;
}

static string itemFileName(Str item_path) {
	string path = lowerAscii(item_path);
	if(auto slash = path.rfind('/'); slash != string::npos)
		path = path.substr(slash + 1);
	if(path.ends_with(".ent"))
		path.resize(path.size() - 4);
	return path;
}

ProtoIndex mpItemProto(Str item_path, int *count) {
	if(count)
		*count = 1;
	auto mapped = retail::mapItem(itemFileName(item_path), "");
	if(!mapped || !mapped->proto_id || !mapped->proto_type)
		return {};
	Maybe<ProtoId> type;
	Str ptype = mapped->proto_type;
	if(ptype == "weapon")
		type = ProtoId::weapon;
	else if(ptype == "armour")
		type = ProtoId::armour;
	else if(ptype == "ammo")
		type = ProtoId::ammo;
	else
		type = ProtoId::other;
	if(count && *type == ProtoId::ammo)
		*count = max(1, mapped->box_count);
	return findProto(mapped->proto_id, type);
}

string mpItemName(Str item_path) {
	ProtoIndex idx = mpItemProto(item_path);
	if(idx.isValid()) {
		const auto &proto = static_cast<const ItemProto &>(getProto(idx));
		if(!proto.name.empty())
			return proto.name;
		return proto.id;
	}
	return itemFileName(item_path);
}

// Retail ValueBase of one unit of a store item: its .ent value (data/mp_pool.xml), else the
// FreeFT proto's value
static int mpItemValueBase(Str item_path) {
	const auto &values = mpPool().store_values;
	if(auto it = values.find(lowerAscii(item_path)); it != values.end())
		return it->second;
	ProtoIndex idx = mpItemProto(item_path);
	if(!idx.isValid())
		return 0;
	return max(0, static_cast<const ItemProto &>(getProto(idx)).value);
}

int mpItemValue(Str item_path) {
	// Store price (BOS.exe 0x630a90): trunc(ValueBase / 10) per unit x count
	int count = 1;
	mpItemProto(item_path, &count);
	return mpItemValueBase(item_path) / 10 * max(1, count);
}

// Items of `def` beyond its premade kit (multiset difference)
static vector<string> extraItems(const CustomSoldierDef &def) {
	std::map<string, int> kit;
	if(const auto *premade = findPremade(def))
		for(const auto &item : premade->items)
			kit[lowerAscii(item)]++;
	vector<string> out;
	for(const auto &item : def.items) {
		auto it = kit.find(lowerAscii(item));
		if(it != kit.end() && it->second > 0)
			it->second--;
		else
			out.emplace_back(item);
	}
	return out;
}

bool mpStoreChanged(const CustomSoldierDef &def) {
	const auto *premade = findPremade(def);
	return premade && (!extraItems(def).empty() || def.items.size() != premade->items.size());
}

int mpItemCount(const CustomSoldierDef &def, int n) {
	if(n < 0 || n >= (int)def.items.size())
		return 0;
	if(n < (int)def.item_counts.size() && def.item_counts[n] > 0)
		return def.item_counts[n];
	int count = 1;
	mpItemProto(def.items[n], &count);
	return max(1, count);
}

int mpItemUnitValue(const CustomSoldierDef &def, int n) {
	if(n < 0 || n >= (int)def.items.size())
		return 0;
	if(n < (int)def.item_values.size() && def.item_values[n] > 0)
		return def.item_values[n];
	return mpItemValueBase(def.items[n]);
}

void mpApplyKitStacks(CustomSoldierDef &def) {
	// Items matched (in order) to the premade's kit get its counts / values; the rest (store
	// purchases) the defaults
	vector<int> counts(def.items.size(), 0), values(def.items.size(), 0);
	if(const auto *premade = findPremade(def)) {
		vector<bool> used(premade->items.size(), false);
		for(int n = 0; n < (int)def.items.size(); n++)
			for(int k = 0; k < (int)premade->items.size(); k++)
				if(!used[k] && lowerAscii(premade->items[k]) == lowerAscii(def.items[n])) {
					used[k] = true;
					if(k < (int)premade->item_counts.size())
						counts[n] = premade->item_counts[k];
					if(k < (int)premade->item_values.size())
						values[n] = premade->item_values[k];
					break;
				}
	}
	def.item_counts = std::move(counts);
	def.item_values = std::move(values);
}

int mpSoldierCost(const CustomSoldierDef &def) {
	// Unit cost (DONE check 0x4d8230): trunc(actor value / 10) (0x630a90), actor value (Actor
	// vfunc 0x198 = 0x57d9d0) = character value (0x607e20) + ValueBase (item+0x1b6) of the Hand1,
	// Hand2 and Armour items + ValueBase x Count of each Inventory stack (0x5b5a20). Slot items
	// are single items in retail kits, so every item is unit value x count here. r5_mpA_s1:
	// HR2999 15468, Malice 4065.
	int value = mpCharacterValue(def);
	for(int n = 0; n < (int)def.items.size(); n++)
		value += mpItemUnitValue(def, n) * mpItemCount(def, n);
	int total = value / 10;
	// FreeFT gear ids of old .chr files without retail items; a pool soldier with an empty
	// retail kit (Deathclaw mp_dc04, dog mp_dg01) costs its character value only
	if(def.items.empty() && !findPremade(def))
		total = evaluatePointBuyCost(def);
	return total;
}

string mpInvalidItem(const CustomSoldierDef &def) {
	const auto &store = mpStoreItems();
	for(const auto &item : extraItems(def)) {
		bool found = false;
		for(const auto &entry : store)
			if(lowerAscii(entry) == lowerAscii(item)) {
				found = true;
				break;
			}
		if(!found)
			return item;
	}
	return "";
}

std::array<int, 2> mpSoldierHands(const CustomSoldierDef &def) {
	std::array<int, 2> out = {-1, -1};
	int n_items = (int)def.items.size();
	if(def.explicit_hands) {
		for(int h = 0; h < 2; h++) {
			int i = def.hands[h];
			ProtoIndex idx = i >= 0 && i < n_items ? mpItemProto(def.items[i]) : ProtoIndex();
			if(idx.isValid() && idx.type() != ProtoId::armour && (h == 0 || i != out[0]))
				out[h] = i;
		}
		return out;
	}
	for(int n = 0, h = 0; n < n_items && h < 2; n++)
		if(ProtoIndex idx = mpItemProto(def.items[n]); idx.isValid() && idx.type() == ProtoId::weapon)
			out[h++] = n;
	return out;
}

void mpInsertSoldierItem(CustomSoldierDef &def, int idx, const string &item, int count,
						 int value) {
	idx = clamp(idx, 0, (int)def.items.size());
	int size = (int)def.items.size();
	for(auto [v, x] : {std::pair{&def.item_counts, count}, std::pair{&def.item_values, value}}) {
		if(x <= 0 && idx >= (int)v->size())
			continue; // default entry past the end: nothing to keep aligned
		if((int)v->size() < size)
			v->resize(size, 0);
		v->insert(v->begin() + idx, max(0, x));
	}
	def.items.insert(def.items.begin() + idx, item);
}

void mpEraseSoldierItem(CustomSoldierDef &def, int idx) {
	if(idx < 0 || idx >= (int)def.items.size())
		return;
	def.items.erase(def.items.begin() + idx);
	for(auto *v : {&def.item_counts, &def.item_values})
		if(idx < (int)v->size())
			v->erase(v->begin() + idx);
	if(!def.explicit_hands)
		return;
	for(int &h : def.hands)
		h = h == idx ? -1 : h > idx ? h - 1 : h;
}

ActorInventory mpSpawnInventory(const CustomSoldierDef *sheet, const string &actor_proto,
								const ActorInventory &class_kit) {
	return sheet ? mpSoldierInventory(*sheet, actor_proto) : class_kit;
}

ActorInventory mpSoldierInventory(const CustomSoldierDef &def, const string &actor_proto) {
	ActorInventory out;
	if(def.explicit_hands) {
		// HAND 1 / HAND 2 as set on the equip screen; weapons get ammo of the kit loaded
		auto hands = mpSoldierHands(def);
		for(int n = 0; n < (int)def.items.size(); n++) {
			ProtoIndex idx = mpItemProto(def.items[n]);
			if(idx.isValid())
				out.add(Item(idx), mpItemCount(def, n));
		}
		for(int h = 0; h < 2; h++) {
			if(hands[h] == -1)
				continue;
			int count = mpItemCount(def, hands[h]);
			ProtoIndex idx = mpItemProto(def.items[hands[h]]);
			int id = idx.isValid() ? out.find(Item(idx)) : -1;
			if(id == -1)
				continue;
			out.equipHand(id, h, idx.type() == ProtoId::weapon ? 1 : count);
			if(idx.type() == ProtoId::weapon) {
				Weapon weapon(out.handItem(h));
				int ammo = out.findAmmo(weapon);
				if(ammo != -1)
					out.equipHand(ammo, h, out[ammo].count);
			}
		}
		for(int n = 0; n < out.size(); n++)
			if(out[n].item.type() == ItemType::armour &&
			   retail::hasActorArmour(actor_proto, out[n].item.id())) {
				out.equip(n);
				break;
			}
		return out;
	}
	for(int n = 0; n < (int)def.items.size(); n++) {
		ProtoIndex idx = mpItemProto(def.items[n]);
		if(idx.isValid())
			out.add(Item(idx), mpItemCount(def, n));
	}
	// Primary weapon: the first weapon of the list with ammo for it if possible
	for(int pass = 0; pass < 2 && !out.isEquipped(ItemType::weapon); pass++)
		for(int n = 0; n < out.size(); n++) {
			if(out[n].item.type() != ItemType::weapon)
				continue;
			Weapon weapon(out[n].item);
			if(pass == 0 && weapon.needAmmo() &&
			   out.findAmmo(weapon) == -1)
				continue;
			out.equip(n);
			break;
		}
	if(out.isEquipped(ItemType::weapon)) {
		int ammo = out.findAmmo(out.weapon());
		if(ammo != -1)
			out.equip(ammo, out[ammo].count);
	}
	for(int n = 0; n < out.size(); n++)
		if(out[n].item.type() == ItemType::armour &&
		   retail::hasActorArmour(actor_proto, out[n].item.id())) {
			out.equip(n);
			break;
		}
	return out;
}

string mpTeamName(Str map_name, int team) {
	if(const auto *info = findMpMap(map_name); info && team >= 0 && team < (int)info->teams.size()) {
		const string &key = info->teams[team];
		// locale/game/generic_mission.txt
		if(key == "team_defenders")
			return "Defenders";
		if(key == "team_attackers")
			return "Attackers";
		return key;
	}
	if(team == 0)
		return "Red";
	if(team == 1)
		return "Blue";
	return format("Team %", team + 1);
}

int mpMapTeamCount(Str map_name) {
	const auto *info = findMpMap(map_name);
	return info ? min((int)info->teams.size(), mp_max_teams) : 0;
}

const vector<MpMapInfo> &mpMapInfos() {
	static std::once_flag s_once;
	static vector<MpMapInfo> s_maps;
	std::call_once(s_once, [] { s_maps = loadMpMaps(); });
	return s_maps;
}

const MpMapInfo *findMpMap(Str map_name) {
	string key = mapKey(map_name);
	for(const auto &info : mpMapInfos())
		if(mapKey(info.file) == key)
			return &info;
	return nullptr;
}

void MpServerOptions::load(CXmlNode node) {
	line_of_sight = clamp(node.tryAttrib<int>("line_of_sight", line_of_sight), 0, 2);
	time_of_day = clamp(node.tryAttrib<int>("time_of_day", time_of_day), 0, 5);
	ap_regen = clamp(node.tryAttrib<int>("ap_regen", ap_regen), 25, 200);
	num_games = clamp(node.tryAttrib<int>("num_games", num_games), 1, 100);
	allow_xp = node.tryAttrib<bool>("allow_xp", allow_xp);
	custom_chars = node.tryAttrib<bool>("custom_chars", custom_chars);
	squad_select_time = clamp(node.tryAttrib<int>("squad_select_time", squad_select_time), 0, 3600);
	team_observer = node.tryAttrib<bool>("team_observer", team_observer);
	respawning = node.tryAttrib<bool>("respawning", respawning);
	respawn_delay = clamp(node.tryAttrib<int>("respawn_delay", respawn_delay), 0, 600);
	turn_time_limit = clamp(node.tryAttrib<int>("turn_time_limit", turn_time_limit), 0, 600);
	num_teams = clamp(node.tryAttrib<int>("num_teams", num_teams), 2, mp_max_teams);
	allow_team_changes = node.tryAttrib<bool>("allow_team_changes", allow_team_changes);
	bandwidth = clamp(node.tryAttrib<int>("bandwidth", bandwidth), 1, 4);
	// "friendly_fire" was a bool before; accept true/false as 25% / 0%
	if(auto ff = node.tryAttrib("friendly_fire")) {
		Str s(ff);
		if(s == "true")
			friendly_fire = 25;
		else if(s == "false")
			friendly_fire = 0;
		else
			friendly_fire = clamp(node.tryAttrib<int>("friendly_fire", friendly_fire), 0, 100);
	}
}

void MpServerOptions::save(XmlNode node) const {
	node.addAttrib("line_of_sight", line_of_sight);
	node.addAttrib("time_of_day", time_of_day);
	node.addAttrib("ap_regen", ap_regen);
	node.addAttrib("num_games", num_games);
	node.addAttrib("allow_xp", allow_xp);
	node.addAttrib("custom_chars", custom_chars);
	node.addAttrib("squad_select_time", squad_select_time);
	node.addAttrib("team_observer", team_observer);
	node.addAttrib("respawning", respawning);
	node.addAttrib("respawn_delay", respawn_delay);
	node.addAttrib("turn_time_limit", turn_time_limit);
	node.addAttrib("friendly_fire", friendly_fire);
	node.addAttrib("num_teams", num_teams);
	node.addAttrib("allow_team_changes", allow_team_changes);
	node.addAttrib("bandwidth", bandwidth);
}

void MpServerOptions::save(MemoryStream &sr) const {
	sr.pack(line_of_sight, time_of_day, ap_regen, num_games, allow_xp, custom_chars,
			squad_select_time, team_observer, respawning, respawn_delay, turn_time_limit,
			friendly_fire, num_teams, allow_team_changes, bandwidth);
}

void MpServerOptions::load(MemoryStream &sr) {
	sr.unpack(line_of_sight, time_of_day, ap_regen, num_games, allow_xp, custom_chars,
			  squad_select_time, team_observer, respawning, respawn_delay, turn_time_limit,
			  friendly_fire, num_teams, allow_team_changes, bandwidth);
	line_of_sight = clamp(line_of_sight, 0, 2);
	time_of_day = clamp(time_of_day, 0, 5);
	num_teams = clamp(num_teams, 2, mp_max_teams);
	bandwidth = clamp(bandwidth, 1, 4);
}

void MpGameSetup::save(MemoryStream &sr) const {
	sr << map_name << game_mode << server_name << password;
	sr.pack(max_players, squad_size, time_limit, score_limit, turn_based, point_budget);
	options.save(sr);
}

void MpGameSetup::load(MemoryStream &sr) {
	sr >> map_name >> game_mode >> server_name >> password;
	sr.unpack(max_players, squad_size, time_limit, score_limit, turn_based, point_budget);
	options.load(sr);
	sanitize();
}

void MpGameSetup::sanitize() {
	if(map_name.size() > 128)
		map_name.resize(128);
	if(server_name.size() > 20)
		server_name.resize(20);
	if(server_name.size() < 4)
		server_name.append(4 - server_name.size(), '_');
	if(password.size() > 32)
		password.resize(32);
	max_players = clamp(max_players, 2, 32);
	squad_size = clamp(squad_size, 1, 6);
	time_limit = clamp(time_limit, 0.0f, 7200.0f);
	score_limit = clamp(score_limit, 0, 1000);
	point_budget = clamp(point_budget, 500, 100000);
	turn_based = clamp(turn_based, 0, 2);
	options.ap_regen = clamp(options.ap_regen, 25, 200);
	options.num_games = clamp(options.num_games, 1, 100);
	options.friendly_fire = clamp(options.friendly_fire, 0, 100);
	options.respawn_delay = clamp(options.respawn_delay, 0, 600);
	options.turn_time_limit = clamp(options.turn_time_limit, 0, 600);
	options.squad_select_time = clamp(options.squad_select_time, 0, 3600);
}

int MpServerOptions::lightingHour(int random_seed) const {
	// BOS.exe 0x48edf0 (jump table 0x48ee60) -> world+0x7a9, applied at 0x4f4ed2: Pre-Dawn 6,
	// Day 12, Evening 17, Night 24 (= 0, midnight), Random. Default keeps the map's clock;
	// FreeFT MP maps have none, so it stays at noon. Retail bug P3: Random was rand15 % 23
	// (0..22, never 23:00); fixed: % 24, any hour 0..23.
	static const int s_hours[] = {12, 6, 12, 17, 0};
	if(time_of_day == 5)
		return (random_seed & 0x7fff) % 24;
	return s_hours[clamp(time_of_day, 0, 4)];
}

}
