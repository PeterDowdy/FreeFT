// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/single_player_mode.h"
#include "game/retail_light.h"
#include "game/chr_format.h"
#include "game/impact.h"
#include "audio/device.h"
#include "game/actor.h"
#include "game/all_orders.h"
#include "game/brain.h"
#include "game/character_rules.h"
#include "game/faction.h"
#include "game/combat_text.h"
#include "game/combat_rules.h"
#include "game/retail_placement.h"
#include "game/retail_formulas.h"
#include "game/bunker_roster.h"
#include "game/container.h"
#include "game/door.h"
#include "game/perks.h"
#include "game/retail_campaign.h"
#include "game/save_info.h"
#include "game/trigger.h"
#include "game/turret.h"
#include "game/vehicle.h"
#include "game/world.h"
#include "game/world_map.h"
#include "sys/locale.h"
#include "res_manager.h"
#include <fwk/math/rotation.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

namespace game {

SinglePlayerMode *SinglePlayerMode::s_active_instance = nullptr;

const char *SoldierRPG::skillName(int idx) {
	static const char *s_names[skill_count] = {
		"Small Guns", "Big Guns", "Energy Weapons", "Unarmed",   "Melee Weapons", "Throwing",
		"First Aid",  "Doctor",   "Sneak",          "Lockpick",  "Steal",         "Traps",
		"Science",    "Repair",   "Pilot",          "Barter",    "Gambling",      "Outdoorsman",
	};
	if(idx < 0 || idx >= skill_count)
		return "Unknown";
	return s_names[idx];
}

static SoldierRPG makeDefaultSoldierRPG(const string &name) {
	SoldierRPG rpg;
	if(name == "Rex") {
		rpg.portrait_icon = "CORE_rex";
		rpg.str = 6;
		rpg.per = 5;
		rpg.end = 7;
		rpg.cha = 4;
		rpg.intel = 5;
		rpg.agi = 8;
		rpg.lck = 5;
		rpg.tag_skills = {(int)SkillId::small_guns, (int)SkillId::sneak, (int)SkillId::outdoorsman};
	} else if(name == "Stitch") {
		rpg.portrait_icon = "CORE_rec_hm09";
		rpg.str = 5;
		rpg.per = 6;
		rpg.end = 6;
		rpg.cha = 6;
		rpg.intel = 8;
		rpg.agi = 7;
		rpg.lck = 6;
		rpg.tag_skills = {(int)SkillId::first_aid, (int)SkillId::doctor, (int)SkillId::science};
	} else if(name == "Farsight") {
		rpg.actor_proto = "female";
		rpg.portrait_icon = "CORE_rec_hf03";
		rpg.str = 5;
		rpg.per = 9;
		rpg.end = 5;
		rpg.cha = 4;
		rpg.intel = 7;
		rpg.agi = 9;
		rpg.lck = 7;
		rpg.tag_skills = {(int)SkillId::small_guns, (int)SkillId::sneak, (int)SkillId::outdoorsman};
	} else if(name == "Jax") {
		rpg.portrait_icon = "CORE_prefab4";
		rpg.str = 9;
		rpg.per = 6;
		rpg.end = 8;
		rpg.cha = 4;
		rpg.intel = 5;
		rpg.agi = 6;
		rpg.lck = 5;
		rpg.tag_skills = {(int)SkillId::big_guns, (int)SkillId::melee, (int)SkillId::throwing};
	} else if(name == "Ice") {
		rpg.actor_proto = "female";
		rpg.portrait_icon = "mp_hf02";
		rpg.str = 6;
		rpg.per = 8;
		rpg.end = 6;
		rpg.cha = 5;
		rpg.intel = 8;
		rpg.agi = 7;
		rpg.lck = 6;
		rpg.tag_skills = {(int)SkillId::energy_weapons, (int)SkillId::lockpick, (int)SkillId::science};
	} else if(name == "Fargo") {
		rpg.str = 8;
		rpg.per = 6;
		rpg.end = 8;
		rpg.cha = 5;
		rpg.intel = 6;
		rpg.agi = 7;
		rpg.lck = 5;
		rpg.tag_skills = {(int)SkillId::repair, (int)SkillId::pilot, (int)SkillId::melee};
	} else if(name == "Rebecca") {
		rpg.str = 5;
		rpg.per = 8;
		rpg.end = 6;
		rpg.cha = 7;
		rpg.intel = 7;
		rpg.agi = 9;
		rpg.lck = 6;
		rpg.tag_skills = {(int)SkillId::sneak, (int)SkillId::lockpick, (int)SkillId::traps};
	}
	SinglePlayerMode::clampRacialStats(rpg);
	// Retail prefabs carry no bought skill points: skills are the SPECIAL formula + tags
	retailInitSkills(rpg);
	rpg.level_hp = 0;
	rpg.max_ap = float(retailDerivedStats(rpg).max_ap);
	rpg.ap = rpg.max_ap;
	return rpg;
}

static bool isTurnBasedMode(CombatMode mode) {
	return mode == CombatMode::turn_based || mode == CombatMode::itb;
}

static string combatModeToString(CombatMode mode) {
	switch(mode) {
	case CombatMode::real_time:
		return "real_time";
	case CombatMode::ctb:
		return "ctb";
	case CombatMode::turn_based:
		return "turn_based";
	case CombatMode::itb:
		return "itb";
	}
	return "real_time";
}

static CombatMode combatModeFromString(const string &str) {
	if(str == "ctb")
		return CombatMode::ctb;
	if(str == "turn_based")
		return CombatMode::turn_based;
	if(str == "itb")
		return CombatMode::itb;
	// FreeFT's no-AP "real_time" combat mode does not exist in retail (CTB is retail's
	// real-time mode); old saves load as CTB.
	return CombatMode::ctb;
}

static string difficultyToString(Difficulty diff) {
	switch(diff) {
	case Difficulty::easy:
		return "easy";
	case Difficulty::normal:
		return "normal";
	case Difficulty::hard:
		return "hard";
	case Difficulty::insane:
		return "insane";
	}
	return "normal";
}

static Difficulty difficultyFromString(const string &str) {
	if(str == "easy" || str == "0")
		return Difficulty::easy;
	if(str == "hard" || str == "2")
		return Difficulty::hard;
	if(str == "insane" || str == "3")
		return Difficulty::insane;
	return Difficulty::normal;
}

// Retail difficulty factor m (BOS.exe 0x61B990; combat_rules.h retailDifficultyMult):
// Easy 0.7, Normal 1.0, Hard 1.3, Insane 2.0 (catalogue row 130, retail_lab FINDINGS R2.26).
static int difficultyIndex(Difficulty diff) {
	switch(diff) {
	case Difficulty::easy:
		return 0;
	case Difficulty::normal:
		return 1;
	case Difficulty::hard:
		return 2;
	case Difficulty::insane:
		return 3;
	}
	return 1;
}

static void configureVehicleStats(VehicleState &v, const string &vtype) {
	const VehicleSpec &spec = VehicleSpec::forType(vtype);
	v.type = spec.id.empty() ? (vtype.empty() ? string("Hummer") : vtype) : spec.id;
	v.max_hp = spec.max_hp;
	v.speed_mult = clamp(spec.max_speed / 40.0f, 0.5f, 2.0f);
	v.has_cannon = spec.has_turret;
	v.seat_capacity = spec.seat_capacity;
	v.max_cannon_ammo = spec.max_cannon_ammo;
	v.hp = v.max_hp;
	v.cannon_ammo = v.max_cannon_ammo;
}

static bool isTagSkill(const SoldierRPG &rpg, int skill_index) {
	return std::find(rpg.tag_skills.begin(), rpg.tag_skills.end(), skill_index) !=
		   rpg.tag_skills.end();
}

static bool isOneHandedWeapon(const Weapon &weapon) {
	if(weapon.isDummy())
		return true;
	WeaponClass wc = weapon.classId();
	return wc == WeaponClass::pistol || wc == WeaponClass::knife || wc == WeaponClass::club ||
		   wc == WeaponClass::unarmed;
}

static int brotherhoodRankIndexForName(const string &rank_name) {
	int idx = retail::rankIndex(rank_name);
	return idx < 0 ? 1 : idx;
}

static int skillIndexByName(const string &name) {
	string target = toLower(name);
	if(target == "unarmed")
		return (int)SkillId::unarmed;
	if(target == "melee" || target == "melee weapons")
		return (int)SkillId::melee;
	for(int i = 0; i < SoldierRPG::skill_count; i++) {
		if(toLower(SoldierRPG::skillName(i)) == target)
			return i;
	}
	return -1;
}

static float itemWeightById(const string &item_id) {
	ProtoIndex proto = findProto(item_id, ProtoId::other);
	if(!proto.isValid())
		proto = findProto(item_id, ProtoId::weapon);
	if(!proto.isValid())
		proto = findProto(item_id, ProtoId::armour);
	if(!proto.isValid())
		proto = findProto(item_id, ProtoId::ammo);
	if(proto.isValid())
		return max(0.0f, Item(proto).weight());
	return 1.0f;
}

static string itemTypePrefix(ItemType type) {
	switch(type) {
	case ItemType::weapon:
		return "weapon";
	case ItemType::armour:
		return "armour";
	case ItemType::ammo:
		return "ammo";
	case ItemType::other:
		return "other";
	}
	return "other";
}

// Saved item: "<type>:<proto id>" plus "#<instance data>" when the item carries any (tagged,
// kit uses left, loaded ammo; Item::stateString)
static string savedItemKey(const Item &item) {
	string key = itemTypePrefix(item.type()) + ":" + item.id();
	if(string state = item.stateString(); !state.empty())
		key += "#" + state;
	return key;
}

static bool parseSavedItemKey(const string &key, ProtoId &out_proto, string &out_id) {
	size_t colon = key.find(':');
	if(colon == string::npos || colon + 1 >= key.size())
		return false;
	string prefix = key.substr(0, colon);
	out_id = key.substr(colon + 1);
	if(auto hash = out_id.find('#'); hash != string::npos)
		out_id.resize(hash);
	if(prefix == "weapon")
		out_proto = ProtoId::weapon;
	else if(prefix == "armour")
		out_proto = ProtoId::armour;
	else if(prefix == "ammo")
		out_proto = ProtoId::ammo;
	else if(prefix == "other")
		out_proto = ProtoId::other;
	else
		return false;
	return true;
}

static Maybe<Item> parseSavedItem(const string &key) {
	ProtoId proto_id = ProtoId::other;
	string item_id;
	if(!parseSavedItemKey(key, proto_id, item_id))
		return none;
	ProtoIndex pidx = findProto(item_id, proto_id);
	if(!pidx.isValid())
		return none;
	Item item(pidx);
	if(auto hash = key.find('#'); hash != string::npos)
		if(!item.parseStateString(key.substr(hash + 1)))
			return none;
	return item;
}

// Save version 3 (save_info.h): retail hands (<hand1> / <hand2> / <active_hand>) and per-item
// instance data in the item keys. Older saves still load: their weapon / ammo go into Hand1.

static void adjustActorHP(Actor *actor, int delta_hp) {
	if(!actor || actor->isDead() || delta_hp == 0)
		return;
	actor->adjustHitPoints(delta_hp);
}

static int perkRank(const SoldierRPG &rpg, const char *name) {
	int count = 0;
	for(const auto &p : rpg.perks)
		if(p == name)
			count++;
	return count;
}

static bool hasPerkName(const SoldierRPG &rpg, const char *name) {
	return perkRank(rpg, name) > 0;
}


static float effectiveMaxAP(const SoldierRPG &rpg) {
	// Retail radiation has no AP penalty of its own (combat10: FreeFT's 200/400/600/800 tiers
	// removed); its SPECIAL / healRate modifiers are a timed effect (syncRadiationEffects).
	float rad_penalty = 0.0f;
	float chem_bonus = 0.0f;
	if(rpg.jet_timer > 0.0)
		chem_bonus += 2.0f;
	if(rpg.afterburner_timer > 0.0)
		chem_bonus += 1.0f;
	return max(2.0f, rpg.max_ap + chem_bonus - rad_penalty);
}

static bool isRobotActor(const Actor *actor, const SoldierRPG *rpg = nullptr) {
	if(rpg) {
		if(toLower(rpg->race) == "robot")
			return true;
		if(toLower(rpg->actor_proto).find("robot") != string::npos)
			return true;
	}
	if(actor && toLower(actor->proto().id).find("robot") != string::npos)
		return true;
	return false;
}

static bool isRobotSoldier(const SoldierRPG &rpg, const Actor *actor = nullptr) {
	return isRobotActor(actor, &rpg);
}

static bool startsWithIgnoreCase(const string &str, const char *prefix) {
	if(!prefix)
		return false;
	for(size_t i = 0; prefix[i] != '\0'; i++) {
		if(i >= str.size())
			return false;
		if(std::tolower(static_cast<unsigned char>(str[i])) !=
		   std::tolower(static_cast<unsigned char>(prefix[i])))
			return false;
	}
	return true;
}

namespace {
	int rollD100(World &world) { return clamp(1 + int(world.random() * 100.0f), 1, 100); }
}

namespace {
	bool trapTargetOpen(const Entity *ent) {
		if(!ent)
			return false;
		if(ent->typeId() == EntityId::door) {
			auto *door = static_cast<const Door *>(ent);
			return door->isOpened() || door->isOpening();
		}
		if(ent->typeId() == EntityId::container)
			return static_cast<const Container *>(ent)->isOpened();
		return false;
	}
}

static bool hasTrait(const SoldierRPG &rpg, const char *name) {
	for(const auto &t : rpg.traits)
		if(t == name)
			return true;
	return false;
}

static void applyTraitSpecialModifiers(SoldierRPG &rpg) {
	int sd[7] = {}, kd[retail::num_skills] = {};
	for(const auto &trait_name : rpg.traits)
		retail::traitModifiers(trait_name, sd, kd);
	rpg.str += sd[0];
	rpg.per += sd[1];
	rpg.end += sd[2];
	rpg.cha += sd[3];
	rpg.intel += sd[4];
	rpg.agi += sd[5];
	rpg.lck += sd[6];
}

static void recalcMaxAP(SoldierRPG &rpg) {
	// Retail: 5 + AG/2, Bruiser -2, Action Boy +1/rank (exe 0x6088d0)
	rpg.max_ap = float(max(1, retailDerivedStats(rpg).max_ap));
	rpg.ap = min(rpg.ap, effectiveMaxAP(rpg));
}

static bool isMeleeWeapon(const Weapon &weapon) {
	if(weapon.isDummy())
		return true;
	WeaponClass wc = weapon.classId();
	return wc == WeaponClass::unarmed || wc == WeaponClass::club || wc == WeaponClass::knife ||
		   wc == WeaponClass::spear;
}

static int soldierMaxHP(const Actor *actor, const SoldierRPG *rpg) {
	if(!rpg)
		return actor ? int(actor->proto().actor->hit_points) : 100;
	// Retail: raceBase + ST + 2*EN + HP gained at each level-up (3 + EN/2 ...)
	return max(1, retailDerivedStats(*rpg).max_hp);
}

static int effectiveStrength(const SoldierRPG &rpg, const Actor *actor) {
	int str = rpg.str;
	// Retail armour Effect attribs: Power Armour STR +3, Advanced Power Armour +4 ...
	if(actor)
		str += actor->inventory().armour().proto().effect("strength");
	if(actor && !actor->isDead() && hasPerkName(rpg, "Adrenaline Rush")) {
		int max_hp = soldierMaxHP(actor, &rpg);
		if(actor->hitPoints() * 2 < max_hp)
			str += 1;
	}
	return str;
}

CampaignState &SinglePlayerMode::campaignState() {
	static CampaignState s_state;
	return s_state;
}

static bool isRandomEncounterMap(const string &map_str) {
	string lo = toLower(map_str);
	return lo.starts_with("missiony") || lo.starts_with("missionz");
}

bool SinglePlayerMode::isTutorialMap(Str map_name) {
	return isOneOf(map_name, "tut1.xml", "tut2a.xml", "tut2b.xml", "tut2c.xml");
}

string SinglePlayerMode::nextCampaignMap(Str current_map) {
	// Retail tutorials end with "End Mission" and no destination: back to the main menu
	// (catalogue 5b.16), they are not chained into the campaign.
	if(isTutorialMap(current_map))
		return "";

	// Random (Y) and special (Z) encounters return to the world map (no destination map).
	if(isRandomEncounterMap(string(current_map)))
		return "";
	// Retail: End Mission -> "World Map"; core missions return to the bunker of their act
	// (mission_to_cd.txt), mission24 -> mission25 -> mission26 via Goto Mission.
	return retail::exitDestination(current_map);
}

static string xmlEscape(const string &text) {
	string out;
	out.reserve(text.size());
	for(char c : text) {
		if(c == '&')
			out += "&amp;";
		else if(c == '<')
			out += "&lt;";
		else if(c == '>')
			out += "&gt;";
		else
			out.push_back(c);
	}
	return out;
}

static string xmlUnescape(const string &text) {
	string out;
	out.reserve(text.size());
	for(size_t i = 0; i < text.size(); i++) {
		if(text[i] == '&') {
			if(text.compare(i, 5, "&amp;") == 0) {
				out.push_back('&');
				i += 4;
				continue;
			}
			if(text.compare(i, 4, "&lt;") == 0) {
				out.push_back('<');
				i += 3;
				continue;
			}
			if(text.compare(i, 4, "&gt;") == 0) {
				out.push_back('>');
				i += 3;
				continue;
			}
		}
		out.push_back(text[i]);
	}
	return out;
}

static bool extractXmlTag(const string &line, const string &tag, string &out_val) {
	string open = "<" + tag + ">";
	string close = "</" + tag + ">";
	size_t a = line.find(open);
	if(a == string::npos)
		return false;
	a += open.size();
	size_t b = line.find(close, a);
	if(b == string::npos)
		return false;
	out_val = xmlUnescape(line.substr(a, b - a));
	return true;
}

static bool parseIntStrict(const string &val, int &out) {
	if(val.empty())
		return false;
	char *end = nullptr;
	long v = std::strtol(val.c_str(), &end, 10);
	if(end && *end == '\0') {
		out = (int)v;
		return true;
	}
	return false;
}

static bool parseFloatStrict(const string &val, float &out) {
	if(val.empty())
		return false;
	char *end = nullptr;
	float v = std::strtof(val.c_str(), &end);
	if(end && *end == '\0') {
		out = v;
		return true;
	}
	return false;
}

// Saves are named by their description (retail user/save/<description>.sav); the quick save
// stays in data/campaign_save.xml
static std::filesystem::path saveSlotPath(const string &slot_name) {
	return saveFilePath(slot_name);
}

bool SinglePlayerMode::saveCampaign(const string &current_map) {
	return saveCampaignSlot("quicksave", current_map);
}

bool SinglePlayerMode::loadCampaign(string &out_map) {
	return loadCampaignSlot("quicksave", out_map);
}

vector<string> SinglePlayerMode::listSaveSlots() {
	vector<string> slots;
	for(auto &entry : listSaveFiles())
		slots.push_back(entry.slot);
	return slots;
}

// Portrait of a squad member (gui/char/<icon>); same fallbacks as the squad spawn
static string squadPortraitIcon(const string &name, const SoldierRPG &rpg) {
	// Recognize the placeholder portraits written by older campaign saves.
	if(name == "Farsight" && (rpg.portrait_icon.empty() || rpg.portrait_icon == "mp_hf01"))
		return "CORE_rec_hf03";
	if(name == "Stitch" && (rpg.portrait_icon.empty() || rpg.portrait_icon == "mp_hm04"))
		return "CORE_rec_hm09";
	if(!rpg.portrait_icon.empty())
		return rpg.portrait_icon;
	if(name == "Mick")
		return "CORE_prefab1";
	if(name == "Rex")
		return "CORE_rex";
	if(name == "Jax")
		return "CORE_prefab4";
	if(name == "Ice")
		return "mp_hf02";
	return rpg.actor_proto == "female" ? "mp_hf01" : "CORE_prefab1";
}

// Retail <saveh>: description, leader, location, date, squad faces and the game-view pictures
SaveHeader SinglePlayerMode::makeSaveHeader(const string &slot_name, const string &current_map,
											bool on_world_map) {
	const auto &state = campaignState();
	const SinglePlayerMode *sp = s_active_instance;
	SaveHeader header;
	header.version = current_save_version;
	header.description = slot_name == "quicksave" ?
							 string(locale::get("mission_quickSaveFile", "QuickSave")) :
							 slot_name;
	header.location = saveLocationName(current_map, on_world_map);
	header.on_world_map = on_world_map;
	header.date = retailSaveDate(state.campaign_days, state.campaign_hours, state.campaign_minutes);
	if(sp && sp->pcCount() > 0) {
		for(int i = 0; i < sp->pcCount() && (int)header.faces.size() < max_save_faces; i++)
			if(auto *pc = sp->pcAt(i)) {
				if(header.leader.empty())
					header.leader = pc->character().name();
				header.faces.push_back(pc->character().iconName());
				// Retail stores each member's current HP after the face pictures (0x4bfea0)
				const Actor *actor = sp->m_world.refEntity<Actor>(pc->entityRef());
				header.face_hp.push_back(actor ? float(actor->hitPoints()) : 0.0f);
			}
	}
	if(header.leader.empty() && !state.squad_roster.empty())
		header.leader = state.squad_roster[0];
	if(header.faces.empty())
		for(auto &name : state.squad_roster) {
			if((int)header.faces.size() >= max_save_faces)
				break;
			auto it = state.soldiers.find(name);
			const SoldierRPG &rpg = it != state.soldiers.end() ? it->second : SoldierRPG();
			header.faces.push_back(squadPortraitIcon(name, rpg));
			// Retail bug W5: world-map saves stored uninitialised HP; fixed: the member's
			// stored HP (-1 = not stored yet: full health), 0 when killed
			header.face_hp.push_back(rpg.kia ? 0.0f :
										   rpg.saved_hp < 0 ? 1.0f : float(rpg.saved_hp));
		}
	// The 25x33 face pictures stored in the save (retail 0x4c0090: the portrait filtered down)
	if(ResManager::hasInstance())
		for(auto &face : header.faces) {
			Image picture;
			auto path = ResManager::instance().fullPath("gui/char/" + face + ".zar", ResType::texture);
			std::error_code ec;
			if(std::filesystem::is_regular_file(path, ec))
				if(auto img = Image::load(path))
					picture = makeSaveFace(*img);
			header.face_pictures.emplace_back(std::move(picture));
		}
	return header;
}

// The SP world delta lines (mid-mission <world_delta> and the per-map <map_state> blocks)
static void writeWorldDelta(std::ostream &file, const WorldDeltaState &d, const char *tag) {
	file << "  <" << tag << ">\n";
	file << "    <map_name>" << xmlEscape(d.map_name) << "</map_name>\n";
	for(const auto &kv : d.pc_positions) {
		file << "    <pc_pos>" << xmlEscape(kv.first) << "|" << kv.second.x << " "
			 << kv.second.y << " " << kv.second.z << "</pc_pos>\n";
	}
	for(const auto &p : d.dead_actor_positions)
		file << "    <dead_actor>" << p.x << " " << p.y << " " << p.z << "</dead_actor>\n";
	for(const auto &p : d.open_door_positions)
		file << "    <open_door>" << p.x << " " << p.y << " " << p.z << "</open_door>\n";
	for(int cid : d.unlocked_containers)
		file << "    <unlocked_container>" << cid << "</unlocked_container>\n";
	for(int eid : d.xpflag_entities)
		file << "    <xpflag>" << eid << "</xpflag>\n";
	for(const auto &cd : d.container_deltas) {
		file << "    <container_delta>\n";
		file << "      <entity_idx>" << cd.entity_idx << "</entity_idx>\n";
		for(const auto &kv : cd.items)
			file << "      <citem>" << xmlEscape(kv.first) << "|" << kv.second << "</citem>\n";
		file << "    </container_delta>\n";
	}
	for(const auto &p : d.inactive_trigger_positions)
		file << "    <inactive_trigger>" << p.x << " " << p.y << " " << p.z
			 << "</inactive_trigger>\n";
	if(!d.trigger_vm_state.empty())
		file << "    <trigger_vm_state>" << xmlEscape(d.trigger_vm_state)
			 << "</trigger_vm_state>\n";
	if(d.vehicle_active || d.vehicle_parked) {
		if(d.vehicle_active)
			file << "    <vehicle_active>1</vehicle_active>\n";
		if(d.vehicle_parked)
			file << "    <vehicle_parked>1</vehicle_parked>\n";
		file << "    <vehicle_type>" << xmlEscape(d.vehicle_type)
			 << "</vehicle_type>\n";
		file << "    <vehicle_pos>" << d.vehicle_pos.x << " "
			 << d.vehicle_pos.y << " " << d.vehicle_pos.z
			 << "</vehicle_pos>\n";
		file << "    <vehicle_angle>" << d.vehicle_angle << "</vehicle_angle>\n";
		file << "    <vehicle_hp>" << d.vehicle_hp << "</vehicle_hp>\n";
		file << "    <vehicle_cannon_ammo>" << d.vehicle_cannon_ammo
			 << "</vehicle_cannon_ammo>\n";
	}
	if(d.ground_items_saved) {
		file << "    <ground_items_saved>1</ground_items_saved>\n";
		for(const auto &g : d.ground_items)
			file << "    <ground_item>" << g.pos.x << " " << g.pos.y << " " << g.pos.z << "|"
				 << g.count << "|" << xmlEscape(g.key) << "</ground_item>\n";
	}
	if(d.encounter_teams)
		file << "    <encounter_teams>1</encounter_teams>\n";
	for(const auto &m : d.placed_mines) {
		file << "    <placed_mine>" << m.pos.x << " " << m.pos.y << " " << m.pos.z << " "
			 << m.owner_faction << " " << m.radius << " " << m.damage << " "
			 << (m.armed ? 1 : 0) << " " << m.arm_timer << " "
			 << (m.proto_id.empty() ? string("-") : m.proto_id) << " " << (m.timed ? 1 : 0)
			 << " " << m.skill_roll << "</placed_mine>\n";
	}
	for(const auto &a : d.actor_states) {
		// A unit spawned after the map load: <spawned_actor>faction|ai|max hp|xp reward|tag|
		// retail unarmed|<the actor_state fields></spawned_actor>
		const char *tag = a.spawned ? "spawned_actor" : "actor_state";
		file << "    <" << tag << ">";
		if(a.spawned) {
			// faction[;team;player;taunt] (fin22: encounter forces keep their retail team)
			file << a.faction;
			if(a.team >= 0 || a.player >= 0 || !a.taunt.empty())
				file << ";" << a.team << ";" << a.player << ";" << xmlEscape(a.taunt);
			file << "|" << (a.ai ? 1 : 0) << "|" << a.max_hp << "|" << a.xp_reward
				 << "|" << xmlEscape(a.tag) << "|" << xmlEscape(a.retail_unarmed) << "|";
		}
		file << a.idx << "|" << xmlEscape(a.proto) << "|" << a.pos.x << " "
			 << a.pos.y << " " << a.pos.z << "|" << a.angle << "|" << a.hp << "|" << (a.dead ? 1 : 0)
			 << "|" << a.active_hand << "|" << xmlEscape(a.armour);
		for(int h = 0; h < 2; h++)
			file << "|" << xmlEscape(a.hands[h]) << ";" << a.hand_counts[h];
		for(const auto &it : a.items)
			file << "|" << xmlEscape(it.first) << ";" << it.second;
		file << "</" << tag << ">\n";
	}
	file << "  </" << tag << ">\n";
}

bool SinglePlayerMode::saveCampaignSlot(const string &slot_name, const string &current_map) {
	const auto &state_check = campaignState();
	if(state_check.tough_guy && !current_map.starts_with("bunker")) {
		if(s_active_instance)
			s_active_instance->pushToast("Tough Guy mode: saving only allowed in Bunkers!");
		return false;
	}

	if(s_active_instance) {
		s_active_instance->syncSquadToCampaignState();
		if(string(s_active_instance->m_world.mapName()) == current_map) {
			s_active_instance->saveWorldDelta();
			s_active_instance->captureSentryState();
		}
	}

	namespace fs = std::filesystem;
	std::error_code ec;
	fs::path save_path = saveSlotPath(slot_name);
	if(save_path.has_parent_path())
		fs::create_directories(save_path.parent_path(), ec);

	std::ofstream file(save_path, std::ios::out | std::ios::trunc);
	if(!file)
		return false;

	const auto &state = campaignState();
	file << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
	file << "<campaign>\n";
	{
		auto ctx = takeNextSaveContext();
		auto header = makeSaveHeader(slot_name, current_map, ctx.on_world_map);
		header.preview = std::move(ctx.preview);
		header.thumbnail = std::move(ctx.thumbnail);
		file << formatSaveHeader(header);
	}
	file << "  <current_map>" << xmlEscape(current_map) << "</current_map>\n";
	file << "  <scrip>" << state.scrip << "</scrip>\n";
	file << "  <karma>" << state.karma << "</karma>\n";
	file << "  <rank>" << xmlEscape(state.rank) << "</rank>\n";
	file << "  <combat_mode>" << combatModeToString(state.combat_mode) << "</combat_mode>\n";
	file << "  <difficulty>" << difficultyToString(state.difficulty) << "</difficulty>\n";
	file << "  <tough_guy>" << (state.tough_guy ? 1 : 0) << "</tough_guy>\n";
	file << "  <vehicle>" << xmlEscape(state.vehicle) << "</vehicle>\n";
	file << "  <vehicle_hp>" << state.vehicle_hp << "</vehicle_hp>\n";
	file << "  <vehicle_angle>" << state.vehicle_angle << "</vehicle_angle>\n";
	file << "  <unlock_all_missions>" << (state.unlock_all_missions ? 1 : 0) << "</unlock_all_missions>\n";
	if(state.quartermaster_tier != 0)
		file << "  <quartermaster_tier>" << state.quartermaster_tier << "</quartermaster_tier>\n";
	if(state.recruit_pool_tier != 0)
		file << "  <recruit_pool_tier>" << state.recruit_pool_tier << "</recruit_pool_tier>\n";
	for(const auto &um : state.unlocked_missions)
		file << "  <unlocked_mission>" << xmlEscape(um) << "</unlocked_mission>\n";
	for(const auto &tag : state.recruit_pool_tags)
		file << "  <recruit_pool_tag>" << xmlEscape(tag) << "</recruit_pool_tag>\n";
	for(const auto &tag : state.quartermaster_tags)
		file << "  <quartermaster_tag>" << xmlEscape(tag) << "</quartermaster_tag>\n";
	for(const auto &kv : state.qm_stock_delta)
		file << "  <qm_stock_delta>" << xmlEscape(kv.first) << "|" << kv.second
			 << "</qm_stock_delta>\n";
	for(const auto &kv : state.gamble_hate)
		file << "  <gamble_hate>" << xmlEscape(kv.first) << "|" << kv.second << "</gamble_hate>\n";
	for(const auto &kv : state.random_force_enabled)
		file << "  <random_force_enabled>" << xmlEscape(kv.first) << "|" << kv.second
			 << "</random_force_enabled>\n";
	if(!state.pending_encounter_force.empty())
		file << "  <pending_encounter_force>" << xmlEscape(state.pending_encounter_force)
			 << "</pending_encounter_force>\n";
	for(const auto &kv : state.bunker_vehicles)
		for(const auto &bv : kv.second)
			file << "  <bunker_vehicle>" << xmlEscape(kv.first) << "|" << xmlEscape(bv.type) << "|"
				 << bv.pos.x << " " << bv.pos.y << " " << bv.pos.z << "|" << bv.angle << "|" << bv.hp
				 << "</bunker_vehicle>\n";
	file << "  <squad_roster>\n";
	for(const auto &member : state.squad_roster)
		file << "    <member>" << xmlEscape(member) << "</member>\n";
	file << "  </squad_roster>\n";
	file << "  <completed_missions>\n";
	for(const auto &mission : state.completed_missions)
		file << "    <mission>" << xmlEscape(mission) << "</mission>\n";
	file << "  </completed_missions>\n";
	for(const auto &movie : state.seen_movies)
		file << "  <seen_movie>" << xmlEscape(movie) << "</seen_movie>\n";
	file << "  <campaign_days>" << state.campaign_days << "</campaign_days>\n";
	file << "  <campaign_hours>" << state.campaign_hours << "</campaign_hours>\n";
	file << "  <campaign_minutes>" << state.campaign_minutes << "</campaign_minutes>\n";
	if(state.campaign_ms > 0)
		file << "  <campaign_ms>" << state.campaign_ms << "</campaign_ms>\n";
	file << "  <world_map_return_x>" << state.world_map_return_x << "</world_map_return_x>\n";
	file << "  <world_map_return_y>" << state.world_map_return_y << "</world_map_return_y>\n";
	if(!state.seen_special_encounters.empty()) {
		file << "  <seen_special_encounters>\n";
		for(const auto &se : state.seen_special_encounters)
			file << "    <special_encounter>" << xmlEscape(se) << "</special_encounter>\n";
		file << "  </seen_special_encounters>\n";
	}
	for(const auto &[map, pos] : state.special_markers)
		file << "  <special_marker>" << xmlEscape(map) << " " << pos.x << " " << pos.y
			 << "</special_marker>\n";
	if(!state.vehicle_trunk.empty()) {
		file << "  <vehicle_trunk>\n";
		for(const auto &item_id : state.vehicle_trunk)
			file << "    <trunk_item>" << xmlEscape(item_id) << "</trunk_item>\n";
		file << "  </vehicle_trunk>\n";
	}
	if(!state.hired_recruits.empty()) {
		file << "  <hired_recruits>\n";
		for(const auto &rec : state.hired_recruits)
			file << "    <hired_recruit>" << xmlEscape(rec) << "</hired_recruit>\n";
		file << "  </hired_recruits>\n";
	}
	if(!state.global_vars.empty()) {
		file << "  <global_vars>\n";
		for(const auto &kv : state.global_vars)
			file << "    <global_var>" << xmlEscape(kv.first) << "|" << kv.second
				 << "</global_var>\n";
		file << "  </global_vars>\n";
	}
	file << "  <soldiers>\n";
	for(const auto &kv : state.soldiers) {
		const string &sname = kv.first;
		const SoldierRPG &s = kv.second;
		file << "    <soldier>\n";
		file << "      <name>" << xmlEscape(sname) << "</name>\n";
		file << "      <special>" << s.str << " " << s.per << " " << s.end << " " << s.cha << " "
			 << s.intel << " " << s.agi << " " << s.lck << "</special>\n";
		file << "      <level>" << s.level << "</level>\n";
		file << "      <xp>" << s.xp << "</xp>\n";
		file << "      <skill_points>" << s.skill_points << "</skill_points>\n";
		file << "      <pending_perk_points>" << s.pending_perk_points << "</pending_perk_points>\n";
		if(s.level_hp >= 0)
			file << "      <level_hp>" << s.level_hp << "</level_hp>\n";
		file << "      <levels_since_perk>" << s.levels_since_perk << "</levels_since_perk>\n";
		if(s.missions_completed != 0)
			file << "      <missionscom>" << s.missions_completed << "</missionscom>\n";
		if(s.esh_rank >= 0)
			file << "      <esh_rank>" << s.esh_rank << "</esh_rank>\n";
		file << "      <skills>";
		for(int i = 0; i < SoldierRPG::skill_count; i++) {
			if(i > 0)
				file << " ";
			file << s.skills[i];
		}
		file << "</skills>\n";
		if(!s.tag_skills.empty()) {
			file << "      <tag_skills>";
			for(size_t i = 0; i < s.tag_skills.size(); i++) {
				if(i > 0)
					file << " ";
				file << s.tag_skills[i];
			}
			file << "</tag_skills>\n";
		}
		if(s.creator_built)
			file << "      <creator_built>1</creator_built>\n";
		file << "      <radiation>" << s.radiation << "</radiation>\n";
		if(s.poison > 0)
			file << "      <poison>" << s.poison << "</poison>\n";
		file << "      <race>" << xmlEscape(s.race.empty() ? string("human") : s.race) << "</race>\n";
		if(s.addiction_timer > 0.0)
			file << "      <addiction_timer>" << float(s.addiction_timer) << "</addiction_timer>\n";
		file << "      <crippled_leg>" << (s.crippled_leg ? 1 : 0) << "</crippled_leg>\n";
		file << "      <crippled_arm>" << (s.crippled_arm ? 1 : 0) << "</crippled_arm>\n";
		file << "      <injuries>" << s.injuries << "</injuries>\n";
		file << "      <night_person_day>" << (s.night_person_day ? 1 : 0) << "</night_person_day>\n";
		if(s.night_person_day)
			file << "      <night_person_shift>" << s.night_person_shift[0] << " "
				 << s.night_person_shift[1] << "</night_person_shift>\n";
		file << "      <mutate_used>" << (s.mutate_used ? 1 : 0) << "</mutate_used>\n";
		file << "      <unconscious>" << (s.unconscious ? 1 : 0) << "</unconscious>\n";
		if(s.bleedout_accum > 0.0)
			file << "      <bleedout_accum>" << float(s.bleedout_accum) << "</bleedout_accum>\n";
		if(s.kia)
			file << "      <kia>1</kia>\n";
		// mp29: the overwatch armed flag (actor +0xfe8) is in retail's actor stream (0x572a20,
		// vfunc 0x824, written by the entity registry save 0x5eb1c0), so it survives a save
		// (save version 7; older saves load disarmed)
		if(s.overwatch)
			file << "      <overwatch>1</overwatch>\n";
		file << "      <ap>" << s.ap << "</ap>\n";
		file << "      <max_ap>" << s.max_ap << "</max_ap>\n";
		file << "      <perks>\n";
		for(const auto &perk : s.perks)
			file << "        <perk>" << xmlEscape(perk) << "</perk>\n";
		file << "      </perks>\n";
		file << "      <traits>\n";
		for(const auto &trait : s.traits)
			file << "        <trait>" << xmlEscape(trait) << "</trait>\n";
		file << "      </traits>\n";
		file << "      <saved_hp>" << s.saved_hp << "</saved_hp>\n";
		file << "      <actor_proto>" << xmlEscape(s.actor_proto.empty() ? string("male") : s.actor_proto)
			 << "</actor_proto>\n";
		if(!s.portrait_icon.empty())
			file << "      <portrait_icon>" << xmlEscape(s.portrait_icon) << "</portrait_icon>\n";
		if(!s.colors.isIdentity())
			file << "      <colors>" << xmlEscape(s.colors.toString()) << "</colors>\n";
		file << "      <equipped_armour>" << xmlEscape(s.equipped_armour) << "</equipped_armour>\n";
		for(int h = 0; h < 2; h++)
			if(!s.saved_hands[h].empty() && s.saved_hand_counts[h] > 0)
				file << "      <hand" << h + 1 << ">" << xmlEscape(s.saved_hands[h]) << "|"
					 << s.saved_hand_counts[h] << "</hand" << h + 1 << ">\n";
		if(s.active_hand != 0)
			file << "      <active_hand>" << s.active_hand << "</active_hand>\n";
		if(!s.timed_effects.empty())
			file << "      <timed_effects>" << xmlEscape(serializeTimedEffects(s.timed_effects))
				 << "</timed_effects>\n";
		{
			// SentryAI 0x5402e0: mode, accuracy, location, repathTime, currentTarget, userTarget
			// (save version 5; targets as entity indices of the saved map, -1 = none)
			const auto &ss = s.sentry_saved;
			file << "      <sentry>" << s.sentry_mode << " " << s.sentry_threshold << " "
				 << s.sentry_aim_zone << " " << (ss.valid ? float(ss.repath) : 0.0f) << " "
				 << (ss.valid ? ss.target : -1) << " " << (ss.valid ? ss.user_target : -1) << " "
				 << ss.user_mode << " " << (ss.user_kick ? 1 : 0) << " " << ss.user_ap
				 << "</sentry>\n";
		}
		file << "      <saved_items>\n";
		for(const auto &item : s.saved_items)
			file << "        <saved_item>" << xmlEscape(item.first) << "|" << item.second
				 << "</saved_item>\n";
		file << "      </saved_items>\n";
		file << "    </soldier>\n";
	}
	file << "  </soldiers>\n";
	{
		string fow_str = state.world_fow.serialize();
		if(!fow_str.empty())
			file << "  <world_fow>" << xmlEscape(fow_str) << "</world_fow>\n";
	}
	if(!state.world_delta.map_name.empty() && state.world_delta.map_name == current_map)
		writeWorldDelta(file, state.world_delta, "world_delta");
	for(const auto &[key, map_state] : state.map_states)
		if(key != mapStateKey(current_map) || state.world_delta.map_name != current_map)
			writeWorldDelta(file, map_state, "map_state");
	for(const auto &um : state.uncovered_missions)
		file << "  <uncovered_mission>" << xmlEscape(um) << "</uncovered_mission>\n";
	for(const auto &vl : state.visited_locations)
		file << "  <visited_location>" << xmlEscape(vl) << "</visited_location>\n";
	for(const auto &pm : state.pending_open_missions)
		file << "  <pending_open_mission>" << xmlEscape(pm) << "</pending_open_mission>\n";
	file << "</campaign>\n";
	return file.good();
}

// <actor_state> line of the SP world delta (writeWorldDelta)
static Maybe<WorldDeltaState::ActorState> parseActorStateLine(const string &val) {
	vector<string> f;
	for(size_t pos = 0;;) {
		size_t sep = val.find('|', pos);
		f.push_back(val.substr(pos, sep == string::npos ? string::npos : sep - pos));
		if(sep == string::npos)
			break;
		pos = sep + 1;
	}
	if(f.size() < 10)
		return none;
	WorldDeltaState::ActorState a;
	int dead = 0;
	std::istringstream pos_ss(f[2]);
	if(!parseIntStrict(f[0], a.idx) || a.idx < 0 || !(pos_ss >> a.pos.x >> a.pos.y >> a.pos.z) ||
	   !parseFloatStrict(f[3], a.angle) || !parseIntStrict(f[4], a.hp) ||
	   !parseIntStrict(f[5], dead) || !parseIntStrict(f[6], a.active_hand))
		return none;
	a.proto = f[1];
	a.dead = dead != 0;
	a.armour = f[7];
	auto splitCount = [](const string &field, string &key, int &count) {
		size_t sep = field.rfind(';');
		if(sep == string::npos)
			return false;
		key = field.substr(0, sep);
		return parseIntStrict(field.substr(sep + 1), count);
	};
	for(int h = 0; h < 2; h++)
		if(!splitCount(f[8 + h], a.hands[h], a.hand_counts[h]))
			return none;
	for(size_t i = 10; i < f.size(); i++) {
		string key;
		int count = 0;
		if(splitCount(f[i], key, count) && !key.empty() && count > 0)
			a.items.emplace_back(std::move(key), count);
	}
	return a;
}

// <spawned_actor> line: faction|ai|max hp|xp reward|tag|retail unarmed|<actor_state fields>
static Maybe<WorldDeltaState::ActorState> parseSpawnedActorLine(const string &val) {
	size_t pos = 0;
	string head[6];
	for(int i = 0; i < 6; i++) {
		size_t sep = val.find('|', pos);
		if(sep == string::npos)
			return none;
		head[i] = val.substr(pos, sep - pos);
		pos = sep + 1;
	}
	auto st = parseActorStateLine(val.substr(pos));
	int ai = 0;
	// faction[;team;player;taunt]
	string faction_field = head[0];
	if(size_t semi = faction_field.find(';'); semi != string::npos && st) {
		string rest = faction_field.substr(semi + 1);
		faction_field.resize(semi);
		size_t s1 = rest.find(';'), s2 = s1 == string::npos ? s1 : rest.find(';', s1 + 1);
		if(s2 == string::npos || !parseIntStrict(rest.substr(0, s1), st->team) ||
		   !parseIntStrict(rest.substr(s1 + 1, s2 - s1 - 1), st->player))
			return none;
		st->taunt = rest.substr(s2 + 1);
	}
	if(!st || !parseIntStrict(faction_field, st->faction) || !parseIntStrict(head[1], ai) ||
	   !parseIntStrict(head[2], st->max_hp) || !parseIntStrict(head[3], st->xp_reward))
		return none;
	st->spawned = true;
	st->ai = ai != 0;
	st->tag = head[4];
	st->retail_unarmed = head[5];
	return st;
}

bool SinglePlayerMode::loadCampaignSlot(const string &slot_name, string &out_map) {
	// Saves from a newer FreeFT are refused; version 1 (no header) still loads
	if(auto header = loadSaveHeader(saveSlotPath(slot_name), false);
	   header && header->version > current_save_version)
		return false;
	std::ifstream file(saveSlotPath(slot_name));
	if(!file)
		return false;

	CampaignState loaded;
	bool has_visited_list = false;
	loaded.campaign_minutes = 0; // saves before 2026-12 wrote no minutes when they were 0
	loaded.squad_roster.clear();
	loaded.completed_missions.clear();
	loaded.seen_movies.clear();
	loaded.soldiers.clear();
	string parsed_map;

	bool in_soldier = false;
	bool in_world_delta = false;
	bool in_container_delta = false;
	string cur_soldier_name;
	SoldierRPG cur_soldier;
	ContainerDelta cur_container_delta;
	WorldDeltaState cur_map_state;
	WorldDeltaState *wd = &loaded.world_delta;

	string line;
	while(std::getline(file, line)) {
		if(line.find("<world_delta>") != string::npos) {
			in_world_delta = true;
			in_container_delta = false;
			loaded.world_delta = WorldDeltaState();
			wd = &loaded.world_delta;
			continue;
		}
		if(line.find("<map_state>") != string::npos) {
			in_world_delta = true;
			in_container_delta = false;
			cur_map_state = WorldDeltaState();
			wd = &cur_map_state;
			continue;
		}
		if(line.find("</world_delta>") != string::npos ||
		   line.find("</map_state>") != string::npos) {
			if(wd == &cur_map_state && !cur_map_state.map_name.empty())
				loaded.map_states[mapStateKey(cur_map_state.map_name)] = std::move(cur_map_state);
			in_world_delta = false;
			in_container_delta = false;
			wd = &loaded.world_delta;
			continue;
		}
		if(in_world_delta && line.find("<container_delta>") != string::npos) {
			in_container_delta = true;
			cur_container_delta = ContainerDelta();
			continue;
		}
		if(in_world_delta && line.find("</container_delta>") != string::npos) {
			if(in_container_delta && cur_container_delta.entity_idx >= 0)
				wd->container_deltas.push_back(std::move(cur_container_delta));
			in_container_delta = false;
			continue;
		}
		if(line.find("<soldier>") != string::npos) {
			in_soldier = true;
			cur_soldier_name.clear();
			cur_soldier = SoldierRPG();
			cur_soldier.levels_since_perk = -1;
			continue;
		}
		if(line.find("</soldier>") != string::npos) {
			if(in_soldier && !cur_soldier_name.empty()) {
				clampRacialStats(cur_soldier);
				if(cur_soldier.levels_since_perk < 0)
					cur_soldier.levels_since_perk =
						cur_soldier.level % max(1, retailDerivedStats(cur_soldier).perk_rate);
				loaded.soldiers[cur_soldier_name] = std::move(cur_soldier);
			}
			in_soldier = false;
			continue;
		}

		string val;
		if(in_world_delta) {
			if(in_container_delta) {
				if(extractXmlTag(line, "entity_idx", val)) {
					parseIntStrict(val, cur_container_delta.entity_idx);
				} else if(extractXmlTag(line, "citem", val)) {
					size_t sep = val.rfind('|');
					if(sep != string::npos && sep > 0 && sep + 1 < val.size()) {
						string item_key = val.substr(0, sep);
						int count = 0;
						if(parseIntStrict(val.substr(sep + 1), count) && count > 0)
							cur_container_delta.items.emplace_back(std::move(item_key), count);
					}
				}
				continue;
			}
			if(extractXmlTag(line, "map_name", val)) {
				wd->map_name = std::move(val);
			} else if(extractXmlTag(line, "pc_pos", val)) {
				size_t sep = val.rfind('|');
				if(sep != string::npos && sep > 0 && sep + 1 < val.size()) {
					string pc_name = val.substr(0, sep);
					std::istringstream iss(val.substr(sep + 1));
					float x = 0.0f, y = 0.0f, z = 0.0f;
					if(iss >> x >> y >> z)
						wd->pc_positions[std::move(pc_name)] = float3(x, y, z);
				}
			} else if(extractXmlTag(line, "dead_actor", val)) {
				std::istringstream iss(val);
				int x = 0, y = 0, z = 0;
				if(iss >> x >> y >> z)
					wd->dead_actor_positions.emplace_back(x, y, z);
			} else if(extractXmlTag(line, "open_door", val)) {
				std::istringstream iss(val);
				int x = 0, y = 0, z = 0;
				if(iss >> x >> y >> z)
					wd->open_door_positions.emplace_back(x, y, z);
			} else if(extractXmlTag(line, "unlocked_container", val)) {
				int cid = -1;
				if(parseIntStrict(val, cid) && cid >= 0)
					wd->unlocked_containers.push_back(cid);
			} else if(extractXmlTag(line, "xpflag", val)) {
				int eid = -1;
				if(parseIntStrict(val, eid) && eid >= 0)
					wd->xpflag_entities.push_back(eid);
			} else if(extractXmlTag(line, "inactive_trigger", val)) {
				std::istringstream iss(val);
				int x = 0, y = 0, z = 0;
				if(iss >> x >> y >> z)
					wd->inactive_trigger_positions.emplace_back(x, y, z);
			} else if(extractXmlTag(line, "trigger_vm_state", val)) {
				wd->trigger_vm_state = std::move(val);
			} else if(extractXmlTag(line, "vehicle_active", val)) {
				wd->vehicle_active = (val == "1" || val == "true");
			} else if(extractXmlTag(line, "vehicle_parked", val)) {
				wd->vehicle_parked = (val == "1" || val == "true");
			} else if(extractXmlTag(line, "vehicle_type", val)) {
				wd->vehicle_type = std::move(val);
			} else if(extractXmlTag(line, "vehicle_pos", val)) {
				std::istringstream iss(val);
				float x = 0.0f, y = 0.0f, z = 0.0f;
				if(iss >> x >> y >> z)
					wd->vehicle_pos = float3(x, y, z);
			} else if(extractXmlTag(line, "vehicle_angle", val)) {
				parseFloatStrict(val, wd->vehicle_angle);
			} else if(extractXmlTag(line, "vehicle_hp", val)) {
				parseIntStrict(val, wd->vehicle_hp);
			} else if(extractXmlTag(line, "vehicle_cannon_ammo", val)) {
				parseIntStrict(val, wd->vehicle_cannon_ammo);
			} else if(extractXmlTag(line, "ground_items_saved", val)) {
				wd->ground_items_saved = val == "1";
			} else if(extractXmlTag(line, "encounter_teams", val)) {
				wd->encounter_teams = val == "1";
			} else if(extractXmlTag(line, "ground_item", val)) {
				size_t s1 = val.find('|');
				size_t s2 = s1 == string::npos ? s1 : val.find('|', s1 + 1);
				if(s2 != string::npos && s2 + 1 < val.size()) {
					WorldDeltaState::GroundItem g;
					std::istringstream iss(val.substr(0, s1));
					if(iss >> g.pos.x >> g.pos.y >> g.pos.z &&
					   parseIntStrict(val.substr(s1 + 1, s2 - s1 - 1), g.count) && g.count > 0) {
						g.key = val.substr(s2 + 1);
						wd->ground_items.push_back(std::move(g));
					}
				}
			} else if(extractXmlTag(line, "placed_mine", val)) {
				std::istringstream iss(val);
				PlacedMine mine;
				int armed_i = 0;
				if(iss >> mine.pos.x >> mine.pos.y >> mine.pos.z >> mine.owner_faction >>
				   mine.radius >> mine.damage >> armed_i >> mine.arm_timer) {
					mine.armed = (armed_i != 0);
					string pid;
					int timed_i = 0;
					if(iss >> pid >> timed_i && pid != "-") {
						mine.proto_id = pid;
						mine.timed = timed_i != 0;
					}
					int skill_roll = 0;
					if(iss >> skill_roll)
						mine.skill_roll = skill_roll;
					wd->placed_mines.push_back(mine);
				}
			} else if(extractXmlTag(line, "spawned_actor", val)) {
				if(auto st = parseSpawnedActorLine(val))
					wd->actor_states.push_back(std::move(*st));
			} else if(extractXmlTag(line, "actor_state", val)) {
				if(auto st = parseActorStateLine(val))
					wd->actor_states.push_back(std::move(*st));
			}
			continue;
		}
		if(in_soldier) {
			if(extractXmlTag(line, "name", val)) {
				cur_soldier_name = std::move(val);
			} else if(extractXmlTag(line, "special", val)) {
				std::istringstream iss(val);
				iss >> cur_soldier.str >> cur_soldier.per >> cur_soldier.end >> cur_soldier.cha >>
					cur_soldier.intel >> cur_soldier.agi >> cur_soldier.lck;
			} else if(extractXmlTag(line, "level", val)) {
				parseIntStrict(val, cur_soldier.level);
			} else if(extractXmlTag(line, "xp", val)) {
				parseIntStrict(val, cur_soldier.xp);
			} else if(extractXmlTag(line, "skill_points", val)) {
				parseIntStrict(val, cur_soldier.skill_points);
			} else if(extractXmlTag(line, "pending_perk_points", val)) {
				parseIntStrict(val, cur_soldier.pending_perk_points);
			} else if(extractXmlTag(line, "level_hp", val)) {
				parseIntStrict(val, cur_soldier.level_hp);
			} else if(extractXmlTag(line, "levels_since_perk", val)) {
				parseIntStrict(val, cur_soldier.levels_since_perk);
			} else if(extractXmlTag(line, "missionscom", val)) {
				parseIntStrict(val, cur_soldier.missions_completed);
			} else if(extractXmlTag(line, "esh_rank", val)) {
				parseIntStrict(val, cur_soldier.esh_rank);
			} else if(extractXmlTag(line, "skills", val)) {
				std::istringstream iss(val);
				for(int i = 0; i < SoldierRPG::skill_count; i++) {
					int sk = cur_soldier.skills[i];
					if(iss >> sk)
						cur_soldier.skills[i] = sk;
				}
			} else if(extractXmlTag(line, "creator_built", val)) {
				cur_soldier.creator_built = val == "1";
			} else if(extractXmlTag(line, "tag_skills", val)) {
				std::istringstream iss(val);
				cur_soldier.tag_skills.clear();
				int idx = -1;
				while(iss >> idx) {
					if(idx >= 0 && idx < SoldierRPG::skill_count &&
					   std::find(cur_soldier.tag_skills.begin(), cur_soldier.tag_skills.end(),
								 idx) == cur_soldier.tag_skills.end())
						cur_soldier.tag_skills.push_back(idx);
				}
			} else if(extractXmlTag(line, "radiation", val)) {
				parseIntStrict(val, cur_soldier.radiation);
			} else if(extractXmlTag(line, "poison", val)) {
				parseIntStrict(val, cur_soldier.poison);
			} else if(extractXmlTag(line, "race", val)) {
				if(!val.empty())
					cur_soldier.race = std::move(val);
			} else if(extractXmlTag(line, "timed_effects", val)) {
				cur_soldier.timed_effects = deserializeTimedEffects(val);
			} else if(extractXmlTag(line, "addiction_timer", val)) {
				float at = 0.0f;
				if(parseFloatStrict(val, at))
					cur_soldier.addiction_timer = double(max(0.0f, at));
			} else if(extractXmlTag(line, "crippled_leg", val)) {
				cur_soldier.crippled_leg = (val == "1" || val == "true");
			} else if(extractXmlTag(line, "crippled_arm", val)) {
				cur_soldier.crippled_arm = (val == "1" || val == "true");
			} else if(extractXmlTag(line, "injuries", val)) {
				cur_soldier.injuries = atoi(val.c_str());
			} else if(extractXmlTag(line, "night_person_day", val)) {
				cur_soldier.night_person_day = atoi(val.c_str()) != 0;
			} else if(extractXmlTag(line, "night_person_shift", val)) {
				sscanf(val.c_str(), "%d %d", &cur_soldier.night_person_shift[0],
					   &cur_soldier.night_person_shift[1]);
			} else if(extractXmlTag(line, "mutate_used", val)) {
				cur_soldier.mutate_used = atoi(val.c_str()) != 0;
			} else if(extractXmlTag(line, "unconscious", val)) {
				cur_soldier.unconscious = (val == "1" || val == "true");
			} else if(extractXmlTag(line, "bleedout_accum", val)) {
				float ba = 0.0f;
				if(parseFloatStrict(val, ba))
					cur_soldier.bleedout_accum = double(max(0.0f, ba));
			} else if(extractXmlTag(line, "kia", val)) {
				cur_soldier.kia = (val == "1" || val == "true");
			} else if(extractXmlTag(line, "overwatch", val)) {
				cur_soldier.overwatch = (val == "1" || val == "true");
			} else if(extractXmlTag(line, "ap", val)) {
				parseFloatStrict(val, cur_soldier.ap);
			} else if(extractXmlTag(line, "max_ap", val)) {
				parseFloatStrict(val, cur_soldier.max_ap);
			} else if(extractXmlTag(line, "perk", val)) {
				if(!val.empty())
					cur_soldier.perks.push_back(std::move(val));
			} else if(extractXmlTag(line, "trait", val)) {
				if(!val.empty())
					cur_soldier.traits.push_back(std::move(val));
			} else if(extractXmlTag(line, "saved_hp", val)) {
				parseIntStrict(val, cur_soldier.saved_hp);
			} else if(extractXmlTag(line, "actor_proto", val)) {
				if(!val.empty())
					cur_soldier.actor_proto = std::move(val);
			} else if(extractXmlTag(line, "portrait_icon", val)) {
				if(!val.empty())
					cur_soldier.portrait_icon = std::move(val);
			} else if(extractXmlTag(line, "colors", val)) {
				cur_soldier.colors = SpriteColors::fromString(val);
			} else if(extractXmlTag(line, "equipped_weapon", val)) {
				cur_soldier.equipped_weapon = std::move(val);
			} else if(extractXmlTag(line, "equipped_armour", val)) {
				cur_soldier.equipped_armour = std::move(val);
			} else if(extractXmlTag(line, "equipped_ammo", val)) {
				cur_soldier.equipped_ammo = std::move(val);
			} else if(extractXmlTag(line, "equipped_ammo_count", val)) {
				parseIntStrict(val, cur_soldier.equipped_ammo_count);
			} else if(extractXmlTag(line, "hand1", val) || extractXmlTag(line, "hand2", val)) {
				int h = line.find("<hand2>") != string::npos ? 1 : 0;
				size_t sep = val.rfind('|');
				int count = 0;
				if(sep != string::npos && sep > 0 &&
				   parseIntStrict(val.substr(sep + 1), count) && count > 0) {
					cur_soldier.saved_hands[h] = val.substr(0, sep);
					cur_soldier.saved_hand_counts[h] = count;
				}
			} else if(extractXmlTag(line, "active_hand", val)) {
				parseIntStrict(val, cur_soldier.active_hand);
				cur_soldier.active_hand = clamp(cur_soldier.active_hand, 0, 1);
			} else if(extractXmlTag(line, "sentry", val)) {
				// SentryAI 0x5402e0 (save version 5); older saves keep the defaults
				std::istringstream ss(val);
				int mode = -1, threshold = 2, zone = 6, target = -1, user = -1, user_mode = -1,
					kick = 0;
				float repath = 0.0f, user_ap = 0.0f;
				if(ss >> mode >> threshold >> zone >> repath >> target >> user >> user_mode >>
				   kick >> user_ap) {
					cur_soldier.sentry_mode = clamp(mode, -1, 2);
					cur_soldier.sentry_threshold = clamp(threshold, 0, sentry_threshold_count - 1);
					cur_soldier.sentry_aim_zone = clamp(zone, 0, 6);
					auto &sv = cur_soldier.sentry_saved;
					sv.valid = true;
					sv.repath = max(0.0f, repath);
					sv.target = target;
					sv.user_target = user;
					sv.user_mode = user_mode;
					sv.user_kick = kick != 0;
					sv.user_ap = max(0.0f, user_ap);
				}
			} else if(extractXmlTag(line, "saved_item", val)) {
				size_t sep = val.rfind('|');
				if(sep != string::npos && sep > 0 && sep + 1 < val.size()) {
					string item_key = val.substr(0, sep);
					int count = 0;
					if(parseIntStrict(val.substr(sep + 1), count) && count > 0)
						cur_soldier.saved_items.emplace_back(std::move(item_key), count);
				}
			}
			continue;
		}

		if(extractXmlTag(line, "current_map", val)) {
			parsed_map = std::move(val);
		} else if(extractXmlTag(line, "scrip", val)) {
			parseIntStrict(val, loaded.scrip);
		} else if(extractXmlTag(line, "karma", val)) {
			parseIntStrict(val, loaded.karma);
		} else if(extractXmlTag(line, "rank", val)) {
			if(!val.empty())
				loaded.rank = std::move(val);
		} else if(extractXmlTag(line, "combat_mode", val)) {
			loaded.combat_mode = combatModeFromString(val);
		} else if(extractXmlTag(line, "difficulty", val)) {
			loaded.difficulty = difficultyFromString(val);
		} else if(extractXmlTag(line, "tough_guy", val)) {
			loaded.tough_guy = (val == "1" || val == "true");
		} else if(extractXmlTag(line, "vehicle", val)) {
			loaded.vehicle = std::move(val);
		} else if(extractXmlTag(line, "vehicle_hp", val)) {
			parseIntStrict(val, loaded.vehicle_hp);
		} else if(extractXmlTag(line, "vehicle_angle", val)) {
			parseFloatStrict(val, loaded.vehicle_angle);
		} else if(extractXmlTag(line, "unlock_all_missions", val)) {
			loaded.unlock_all_missions = (val == "1" || val == "true");
		} else if(extractXmlTag(line, "quartermaster_tier", val)) {
			parseIntStrict(val, loaded.quartermaster_tier);
		} else if(extractXmlTag(line, "recruit_pool_tier", val)) {
			parseIntStrict(val, loaded.recruit_pool_tier);
		} else if(extractXmlTag(line, "unlocked_mission", val)) {
			if(!val.empty())
				loaded.unlocked_missions.insert(std::move(val));
		} else if(extractXmlTag(line, "recruit_pool_tag", val)) {
			if(!val.empty())
				loaded.recruit_pool_tags.insert(std::move(val));
		} else if(extractXmlTag(line, "quartermaster_tag", val)) {
			if(!val.empty())
				loaded.quartermaster_tags.insert(std::move(val));
		} else if(extractXmlTag(line, "qm_stock_delta", val) ||
				  extractXmlTag(line, "gamble_hate", val)) {
			bool is_qm = line.find("<qm_stock_delta>") != string::npos;
			size_t bar = val.rfind('|');
			int n = 0;
			if(bar != string::npos && parseIntStrict(val.substr(bar + 1), n))
				(is_qm ? loaded.qm_stock_delta : loaded.gamble_hate)[val.substr(0, bar)] = n;
		} else if(extractXmlTag(line, "random_force_enabled", val)) {
			size_t bar = val.rfind('|');
			if(bar != string::npos) {
				int en = 0;
				if(parseIntStrict(val.substr(bar + 1), en))
					loaded.random_force_enabled[val.substr(0, bar)] = en;
			}
		} else if(extractXmlTag(line, "pending_encounter_force", val)) {
			loaded.pending_encounter_force = std::move(val);
		} else if(extractXmlTag(line, "bunker_vehicle", val)) {
			// map|type|x y z|angle|hp (older saves' owned_vehicle / pool_vehicle_hp are dropped)
			vector<string> parts;
			for(size_t a = 0;;) {
				size_t b = val.find('|', a);
				parts.push_back(val.substr(a, b == string::npos ? string::npos : b - a));
				if(b == string::npos)
					break;
				a = b + 1;
			}
			float x = 0, y = 0, z = 0;
			if(parts.size() == 5 && sscanf(parts[2].c_str(), "%f %f %f", &x, &y, &z) == 3) {
				BunkerVehicle bv;
				bv.type = parts[1];
				bv.pos = float3(x, y, z);
				parseFloatStrict(parts[3], bv.angle);
				parseIntStrict(parts[4], bv.hp);
				loaded.bunker_vehicles[parts[0]].push_back(std::move(bv));
			}
		} else if(extractXmlTag(line, "member", val)) {
			if(!val.empty())
				loaded.squad_roster.push_back(std::move(val));
		} else if(extractXmlTag(line, "mission", val)) {
			if(!val.empty())
				loaded.completed_missions.insert(std::move(val));
		} else if(extractXmlTag(line, "seen_movie", val)) {
			if(!val.empty())
				loaded.seen_movies.insert(std::move(val));
		} else if(extractXmlTag(line, "campaign_days", val)) {
			parseIntStrict(val, loaded.campaign_days);
		} else if(extractXmlTag(line, "campaign_hours", val)) {
			parseIntStrict(val, loaded.campaign_hours);
		} else if(extractXmlTag(line, "campaign_minutes", val)) {
			parseIntStrict(val, loaded.campaign_minutes);
		} else if(extractXmlTag(line, "campaign_ms", val)) {
			parseIntStrict(val, loaded.campaign_ms);
			loaded.campaign_ms = clamp(loaded.campaign_ms, 0, 59999);
		} else if(extractXmlTag(line, "world_map_return_x", val)) {
			parseFloatStrict(val, loaded.world_map_return_x);
		} else if(extractXmlTag(line, "world_map_return_y", val)) {
			parseFloatStrict(val, loaded.world_map_return_y);
		} else if(extractXmlTag(line, "special_marker", val)) {
			char name[128] = {};
			int x = 0, y = 0;
			if(sscanf(val.c_str(), "%127s %d %d", name, &x, &y) == 3)
				loaded.special_markers[toLower(string(name))] = int2(x, y);
		} else if(extractXmlTag(line, "uncovered_mission", val)) {
			if(!val.empty())
				loaded.uncovered_missions.insert(std::move(val));
		} else if(extractXmlTag(line, "pending_open_mission", val)) {
			if(!val.empty())
				loaded.pending_open_missions.push_back(std::move(val));
		} else if(extractXmlTag(line, "visited_location", val)) {
			if(!val.empty())
				noteLocationVisited(loaded, val);
			has_visited_list = true;
		} else if(extractXmlTag(line, "special_encounter", val)) {
			if(!val.empty())
				loaded.seen_special_encounters.push_back(std::move(val));
		} else if(extractXmlTag(line, "trunk_item", val)) {
			if(!val.empty())
				loaded.vehicle_trunk.push_back(std::move(val));
		} else if(extractXmlTag(line, "hired_recruit", val)) {
			if(!val.empty())
				loaded.hired_recruits.insert(std::move(val));
		} else if(extractXmlTag(line, "global_var", val)) {
			size_t sep = val.rfind('|');
			if(sep != string::npos && sep > 0 && sep + 1 < val.size()) {
				string vname = val.substr(0, sep);
				int vval = 0;
				if(parseIntStrict(val.substr(sep + 1), vval))
					loaded.global_vars[std::move(vname)] = vval;
			}
		} else if(extractXmlTag(line, "trigger_vm_state", val)) {
			loaded.world_delta.trigger_vm_state = std::move(val);
		} else if(extractXmlTag(line, "world_fow", val)) {
			loaded.world_fow.deserialize(val);
		}
	}

	if(parsed_map.empty())
		return false;
	// Saves without the list: the known locations in bos.cam record order
	if(!has_visited_list)
		for(int i = 0; i < retail::g_location_count; i++) {
			string m = toLower(string(retail::g_locations[i].map_file));
			bool known = retail::g_locations[i].start_visited || loaded.unlocked_missions.count(m) ||
						 loaded.completed_missions.count(m);
			for(const auto &key : loaded.unlocked_missions)
				known |= retail::mapForKey(key) == m;
			if(known)
				noteLocationVisited(loaded, m);
		}
	if(loaded.squad_roster.empty())
		loaded.squad_roster.push_back("Rex");
	if(loaded.vehicle.empty())
		loaded.vehicle = "None (On Foot)";
	if(loaded.rank.empty())
		loaded.rank = "Initiate";

	campaignState() = std::move(loaded);
	out_map = std::move(parsed_map);
	auto header = loadSaveHeader(saveSlotPath(slot_name), false);
	setSaveJustLoaded(header && header->on_world_map ? SaveRestore::world_map : SaveRestore::map);
	return true;
}

ActorInventory SinglePlayerMode::defaultSquadInventory() {
	ActorInventory inventory;
	if(auto p = findProto("mp5", ProtoId::weapon); p.isValid())
		inventory.add(p, 1);
	if(auto p = findProto("hunting_rifle", ProtoId::weapon); p.isValid())
		inventory.add(p, 1);
	if(auto p = findProto("beretta", ProtoId::weapon); p.isValid())
		inventory.add(p, 1);

	if(auto p = findProto("leather_armour", ProtoId::armour); p.isValid())
		inventory.add(p, 1);

	if(auto p = findProto("9mm_ball", ProtoId::ammo); p.isValid())
		inventory.add(p, 90);
	if(auto p = findProto("9mm_ap", ProtoId::ammo); p.isValid())
		inventory.add(p, 30);
	if(auto p = findProto("762mm", ProtoId::ammo); p.isValid())
		inventory.add(p, 40);

	if(auto p = findProto("stimpak", ProtoId::other); p.isValid())
		inventory.add(p, 3);
	if(auto p = findProto("rad_away", ProtoId::other); p.isValid())
		inventory.add(p, 1);
	if(auto p = findProto("frag_grenade", ProtoId::other); p.isValid())
		inventory.add(p, 2);
	else if(auto pw = findProto("frag_grenade", ProtoId::weapon); pw.isValid())
		inventory.add(pw, 2);

	int armour_id = inventory.find(findProto("leather_armour", ProtoId::armour));
	if(armour_id != -1)
		inventory.equip(armour_id);
	int weapon_id = inventory.find(findProto("mp5", ProtoId::weapon));
	if(weapon_id == -1)
		weapon_id = inventory.find(findProto("beretta", ProtoId::weapon));
	if(weapon_id != -1)
		inventory.equip(weapon_id);
	int ammo_id = inventory.find(findProto("9mm_ball", ProtoId::ammo));
	if(ammo_id != -1)
		inventory.equip(ammo_id, 30);
	return inventory;
}

ActorInventory SinglePlayerMode::tutorial1Inventory() {
	ActorInventory inventory;
	if(auto p = findProto("mp5", ProtoId::weapon); p.isValid())
		inventory.add(p, 1);
	if(auto p = findProto("combat_knife", ProtoId::weapon); p.isValid())
		inventory.add(p, 1);
	if(auto p = findProto("leather_armour", ProtoId::armour); p.isValid())
		inventory.add(p, 1);
	if(auto p = findProto("9mm_ball", ProtoId::ammo); p.isValid())
		inventory.add(p, 100); // 30 rounds loaded in SMG + 70 rounds in backpack

	int armour_id = inventory.find(findProto("leather_armour", ProtoId::armour));
	if(armour_id != -1)
		inventory.equip(armour_id);
	int weapon_id = inventory.find(findProto("mp5", ProtoId::weapon));
	if(weapon_id != -1)
		inventory.equip(weapon_id);
	int ammo_id = inventory.find(findProto("9mm_ball", ProtoId::ammo));
	if(ammo_id != -1)
		inventory.equip(ammo_id, 30);
	return inventory;
}

static ActorInventory defaultMemberInventory(const string &name) {
	if(name == "Farsight") {
		ActorInventory inventory;
		if(auto p = findProto("hunting_rifle", ProtoId::weapon); p.isValid())
			inventory.add(p, 1);
		if(auto p = findProto("combat_knife", ProtoId::weapon); p.isValid())
			inventory.add(p, 1);
		if(auto p = findProto("leather_armour", ProtoId::armour); p.isValid())
			inventory.add(p, 1);
		if(auto p = findProto("762mm", ProtoId::ammo); p.isValid())
			inventory.add(p, 40);
		if(auto p = findProto("stimpak", ProtoId::other); p.isValid())
			inventory.add(p, 2);

		int armour_id = inventory.find(findProto("leather_armour", ProtoId::armour));
		if(armour_id != -1)
			inventory.equip(armour_id);
		int weapon_id = inventory.find(findProto("hunting_rifle", ProtoId::weapon));
		if(weapon_id != -1)
			inventory.equip(weapon_id);
		int ammo_id = inventory.find(findProto("762mm", ProtoId::ammo));
		if(ammo_id != -1) {
			int mag = inventory.weapon().maxAmmo() > 0 ? inventory.weapon().maxAmmo() : 10;
			inventory.equip(ammo_id, min(40, mag));
		}
		return inventory;
	}
	if(name == "Stitch") {
		ActorInventory inventory;
		if(auto p = findProto("mp5", ProtoId::weapon); p.isValid())
			inventory.add(p, 1);
		if(auto p = findProto("beretta", ProtoId::weapon); p.isValid())
			inventory.add(p, 1);
		if(auto p = findProto("leather_armour", ProtoId::armour); p.isValid())
			inventory.add(p, 1);
		if(auto p = findProto("9mm_ball", ProtoId::ammo); p.isValid())
			inventory.add(p, 90);
		if(auto p = findProto("first_aid_kit", ProtoId::other); p.isValid())
			inventory.add(p, 2);
		if(auto p = findProto("stimpak", ProtoId::other); p.isValid())
			inventory.add(p, 3);

		int armour_id = inventory.find(findProto("leather_armour", ProtoId::armour));
		if(armour_id != -1)
			inventory.equip(armour_id);
		int weapon_id = inventory.find(findProto("mp5", ProtoId::weapon));
		if(weapon_id == -1)
			weapon_id = inventory.find(findProto("beretta", ProtoId::weapon));
		if(weapon_id != -1)
			inventory.equip(weapon_id);
		int ammo_id = inventory.find(findProto("9mm_ball", ProtoId::ammo));
		if(ammo_id != -1) {
			int mag = inventory.weapon().maxAmmo() > 0 ? inventory.weapon().maxAmmo() : 30;
			inventory.equip(ammo_id, min(90, mag));
		}
		return inventory;
	}
	return ActorInventory();
}

namespace {
	enum class StarterSlot { backpack, primary, secondary, armour };

	void addStarterItem(ActorInventory &inventory, const char *retail_name, int count,
						StarterSlot slot = StarterSlot::backpack) {
		ProtoIndex proto = TriggerVM::retailItemProto(retail_name);
		if(!proto.isValid())
			return;
		int item = inventory.add(proto, count);
		if(item < 0)
			return;
		switch(slot) {
		case StarterSlot::backpack:
			break;
		case StarterSlot::primary:
			inventory.equipHand(item, 0, 1);
			break;
		case StarterSlot::secondary:
			inventory.equipHand(item, 1, 1);
			break;
		case StarterSlot::armour:
			inventory.equip(item);
			break;
		}
	}

	ActorInventory retailCampaignLeaderInventory(const SoldierRPG &rpg) {
		using enum StarterSlot;
		ActorInventory inventory;
		addStarterItem(inventory, "mp5Sub", 1, primary);
		addStarterItem(inventory, "stimPack", 1, secondary);
		addStarterItem(inventory, "bosLeather", 1, armour);
		addStarterItem(inventory, "ammo9mmBall", 48);
		addStarterItem(inventory, "nukaNormal", 1);
		addStarterItem(inventory, "happyPie", 1);

		// BOS.exe 0x4cc2d0 checks tag bytes in skill order. Gear for the same hand replaces
		// what was there, which goes back into the inventory. The spear grant equips one of three.
		struct TagGrant {
			SkillId skill;
			const char *item;
			int count;
			StarterSlot slot = backpack;
		};
		using enum SkillId;
		static constexpr TagGrant grants[] = {
			{small_guns, "ammo9mmBall", 24}, {small_guns, "booze", 1},
			{big_guns, "happyPie", 1}, {big_guns, "booze", 2},
			{energy_weapons, "donutFood", 3}, {energy_weapons, "booze", 1},
			{unarmed, "brassKnuckles", 1, primary}, {unarmed, "rotGut", 3},
			{unarmed, "buffoutChem", 1}, {melee, "knife", 1, primary},
			{melee, "brokenBottle", 1}, {throwing, "spear", 3, primary},
			{throwing, "rock", 10}, {throwing, "fragGrenade", 1},
			{first_aid, "firstAidKit", 1, secondary}, {first_aid, "poisonChem", 2},
			{first_aid, "poisonAntidote", 1}, {doctor, "doctorsBag", 1, secondary},
			{doctor, "fruitFood", 3}, {doctor, "scalpel", 1},
			{sneak, "axeHandle", 1, secondary}, {lockpick, "stinkyFood", 1},
			{lockpick, "pullTabs", 25}, {steal, "pullTabs", 100}, {steal, "scripBOS", 30},
			// spikeTrap.ent is absent from retail's shipped entity set (only spikeTrap.del).
			{traps, "grenadeTrap", 1}, {traps, "antiPersonnelMine", 3},
			{science, "mentatsChem", 1}, {science, "clipBoard02", 1, secondary},
			{science, "nukaClassic", 4}, {repair, "crowbar", 1}, {repair, "toolKit", 1, secondary},
			{repair, "booze", 1}, {pilot, "beer", 6}, {pilot, "booze", 1, secondary},
			{pilot, "xxxxxBeer", 2}, {pilot, "catsPawMag", 1}, {barter, "catsPawMag", 1},
			{barter, "pullTabs", 50}, {barter, "booze", 1},
			{gambling, "scripBOS", 500, secondary}, {outdoorsman, "radxChem", 1},
			{outdoorsman, "healingPowder", 1, secondary},
		};
		for(const auto &grant : grants)
			if(std::find(rpg.tag_skills.begin(), rpg.tag_skills.end(), int(grant.skill)) !=
			   rpg.tag_skills.end())
				addStarterItem(inventory, grant.item, grant.count, grant.slot);

		// Retail inserts new stacks at the front of the pack (mission 1 retail save).
		ActorInventory ordered;
		if(!inventory.armour().isDummy())
			ordered.equip(ordered.add(inventory.armour(), 1));
		for(int hand = 0; hand < ActorInventory::num_hands; hand++)
			if(!inventory.handEmpty(hand))
				ordered.equipHand(ordered.add(inventory.handItem(hand), inventory.handCount(hand)),
								  hand, inventory.handCount(hand));
		for(int i = inventory.size(); i-- > 0;)
			ordered.add(inventory[i].item, inventory[i].count);
		return ordered;
	}

	ActorInventory retailCampaignPartnerInventory(bool farsight) {
		using enum StarterSlot;
		ActorInventory inventory;
		addStarterItem(inventory, "bosLeather", 1, armour);
		addStarterItem(inventory, "knife", 1, secondary);
		addStarterItem(inventory, farsight ? "huntingRifle" : "ithacaShotgun", 1, primary);
		const char *ammo = farsight ? "ammo762mm" : "ammo12Guage";
		int loaded_count = farsight ? 10 : 5;
		addStarterItem(inventory, ammo, loaded_count);
		ProtoIndex ammo_proto = TriggerVM::retailItemProto(ammo);
		if(ammo_proto.isValid())
			if(int idx = inventory.find(ammo_proto); idx != -1)
				inventory.equipHand(idx, 0, loaded_count);

		// Farsight and Stitch are mission 1's prebuilt recruits. The stock save carries the
		// equipped rifle/shotgun above, and these separate reserve stacks in the backpack.
		if(farsight) {
			addStarterItem(inventory, "berettaPistol", 1);
			addStarterItem(inventory, ammo, 40);
			addStarterItem(inventory, "stimPack", 10);
			addStarterItem(inventory, "ammo9mmBall", 24);
		} else {
			addStarterItem(inventory, ammo, 15);
			addStarterItem(inventory, "firstAidKit", 1);
			addStarterItem(inventory, "doctorsBag", 1);
			addStarterItem(inventory, "ammo9mmBall", 24);
			addStarterItem(inventory, "stimPack", 10);
			addStarterItem(inventory, "berettaPistol", 1);
		}
		return inventory;
	}
} // namespace

static bool hasGearSnapshot(const SoldierRPG &rpg) {
	return !rpg.saved_items.empty() || !rpg.equipped_weapon.empty() ||
		   !rpg.equipped_armour.empty() || !rpg.equipped_ammo.empty() ||
		   !rpg.saved_hands[0].empty() || !rpg.saved_hands[1].empty();
}

ActorInventory SinglePlayerMode::buildInventoryFromSnapshot(const SoldierRPG &rpg) {
	if(!hasGearSnapshot(rpg))
		return defaultSquadInventory();

	ActorInventory inventory;
	for(const auto &entry : rpg.saved_items)
		if(auto item = parseSavedItem(entry.first); item && entry.second > 0)
			inventory.add(*item, entry.second);

	if(!rpg.equipped_armour.empty()) {
		ProtoIndex pidx = findProto(rpg.equipped_armour, ProtoId::armour);
		if(pidx.isValid()) {
			int id = inventory.add(Item(pidx), 1);
			if(id != -1)
				inventory.equip(id);
		}
	}
	for(int h = 0; h < ActorInventory::num_hands; h++) {
		auto item = rpg.saved_hands[h].empty() ? Maybe<Item>() : parseSavedItem(rpg.saved_hands[h]);
		if(!item || rpg.saved_hand_counts[h] <= 0)
			continue;
		int id = inventory.add(*item, rpg.saved_hand_counts[h]);
		if(id != -1)
			inventory.equipHand(id, h, rpg.saved_hand_counts[h]);
	}
	inventory.setActiveHand(rpg.active_hand);

	// Save version 1: the weapon slot -> Hand1 with its ammo loaded
	if(!rpg.equipped_weapon.empty()) {
		ProtoIndex pidx = findProto(rpg.equipped_weapon, ProtoId::weapon);
		if(pidx.isValid()) {
			int id = inventory.add(Item(pidx), 1);
			if(id != -1)
				inventory.equipHand(id, 0, 1);
		}
	}
	if(!rpg.equipped_ammo.empty() && rpg.equipped_ammo_count > 0) {
		ProtoIndex pidx = findProto(rpg.equipped_ammo, ProtoId::ammo);
		if(pidx.isValid()) {
			int id = inventory.add(Item(pidx), rpg.equipped_ammo_count);
			if(id != -1)
				inventory.equipHand(id, 0, rpg.equipped_ammo_count);
		}
	}
	return inventory;
}

SinglePlayerMode::SinglePlayerMode(World &world, Character character) : GameMode(world, 0) {
	s_active_instance = this;
	m_map_actor_slots.assign(m_world.entityCount(), false);
	for(int n = 0; n < m_world.entityCount(); n++)
		m_map_actor_slots[n] = m_world.refEntity<Actor>(n) != nullptr;

	string map_name = m_world.mapName();
	bool starting_campaign = std::exchange(campaignState().starting_campaign, false);
	bool is_bunker = map_name.starts_with("bunker");
	bool is_tut = map_name.starts_with("tut");

	// Peaceful livestock (Brahmin) should never be hostile or block mission completion
	for(int n = 0; n < m_world.entityCount(); n++) {
		if(Actor *actor = m_world.refEntity<Actor>(n)) {
			if(actor->factionId() > 0 && toLower(actor->proto().id) == "brahmin")
				actor->setFactionId(0);
		}
	}

	if(map_name != "tut1.xml" && !is_bunker)
		attachAIs();

	ASSERT(!world.isServer() && !world.isClient());

	// Collect all player spawn zones (faction 0), up to 6
	vector<EntityRef> zones;
	for(int n = 0; n < m_world.entityCount() && (int)zones.size() < 6; n++) {
		if(auto *trigger = m_world.refEntity<Trigger>(n)) {
			if(trigger->classId() == TriggerClassId::spawn_zone && trigger->factionId() == 0)
				zones.push_back(trigger->ref());
		}
	}

	if(zones.empty()) {
		// Fall back to any spawn zone on the map, or synthesize one on a walkable NaviMap quad
		EntityRef spawn_zone;
		for(int n = 0; n < m_world.entityCount() && !spawn_zone; n++) {
			if(auto *trigger = m_world.refEntity<Trigger>(n))
				if(trigger->classId() == TriggerClassId::spawn_zone)
					spawn_zone = trigger->ref();
		}
		if(!spawn_zone) {
			FBox fallback_box(float3(16.0f, 0.0f, 16.0f), float3(48.0f, 16.0f, 48.0f));
			if(const NaviMap *navi = m_world.naviMap(2)) {
				int2 center = m_world.tileMap().dimensions() / 2;
				int best_q = -1;
				float best_score = -1.0f;
				for(int q = 0; q < navi->quadCount(); q++) {
					const auto &quad = (*navi)[q];
					if(quad.is_disabled || quad.rect.width() < 6 || quad.rect.height() < 6)
						continue;
					float area = float(quad.rect.width() * quad.rect.height());
					float dist = distance(float2(quad.rect.center()), float2(center));
					float score = area / (1.0f + dist * 0.05f);
					if(score > best_score) {
						best_score = score;
						best_q = q;
					}
				}
				if(best_q != -1) {
					const auto &quad = (*navi)[best_q];
					float3 bmin(float(quad.rect.x()), float(quad.min_height),
								float(quad.rect.y()));
					float3 bmax(float(quad.rect.ex()), float(quad.max_height) + 16.0f,
								float(quad.rect.ey()));
					fallback_box = FBox(bmin, bmax);
				}
			}
			printf("Info: No spawn zone found on map '%s', using fallback spawn area.\n",
				   m_world.mapName());
			auto trigger = PEntity(new Trigger(TriggerClassId::spawn_zone, fallback_box));
			static_cast<Trigger *>(trigger.get())->setFactionId(0);
			spawn_zone = m_world.addEntity(std::move(trigger));
		}
		zones.push_back(spawn_zone);
	}
	m_pc_spawn_zones = zones;
	// Retail 0x4f71f0 -> 0x4f7350: the squad arrives at one SpawnPoint, a random one of those
	// used least (none used yet on a map load)
	{
		vector<EntityRef> spawn_points;
		for(auto ref : zones)
			if(const Trigger *tr = m_world.refEntity<Trigger>(ref); tr && tr->tag() == "SinglePlayerSpawn")
				spawn_points.push_back(ref);
		m_arrival_spawn = spawn_points.empty() ? zones[0] : spawn_points[std::rand() % spawn_points.size()];
	}

	static const char *s_squad_names[6] = {"Rex", "Stitch", "Farsight", "Jax", "Ice", "Fargo"};

	vector<string> spawn_names;
	if(is_tut) {
		// The tutorial squad: the pre-placed player characters (or the one SpawnPoint)
		int tut_count = 0;
		for(auto ref : zones)
			if(const Trigger *tr = m_world.refEntity<Trigger>(ref); tr && tr->tag() != "SinglePlayerSpawn")
				tut_count++;
		if(tut_count == 0)
			tut_count = (int)zones.size();
		for(int i = 0; i < tut_count && i < 6; i++)
			spawn_names.push_back(s_squad_names[i]);
	} else {
		auto &state = campaignState();
		auto &roster = state.squad_roster;
		if(roster.empty())
			roster.push_back("Rex");
		if(!is_bunker && roster.size() == 1 && state.hired_recruits.count("Farsight") == 0 &&
		   state.hired_recruits.count("Stitch") == 0) {
			auto addPartner = [&](const char *partner) {
				if(std::find(roster.begin(), roster.end(), partner) == roster.end()) {
					roster.push_back(partner);
					state.hired_recruits.insert(partner);
					soldierRPG(partner);
				}
			};
			if(roster[0] != "Farsight")
				addPartner("Farsight");
			if(roster[0] != "Stitch")
				addPartner("Stitch");
			if(roster.size() < 3)
				addPartner("Rex");
			if(roster.size() < 3)
				addPartner("Jax");
		}
		// Deduplicate roster preserving order
		{
			vector<string> dedup;
			for(const auto &rname : roster) {
				if(std::find(dedup.begin(), dedup.end(), rname) == dedup.end())
					dedup.push_back(rname);
			}
			roster = std::move(dedup);
		}
		if(is_bunker && roster.size() > 1) {
			vector<string> surviving;
			surviving.push_back(roster[0]);
			for(size_t i = 1; i < roster.size(); i++) {
				if(!soldierRPG(roster[i]).kia)
					surviving.push_back(roster[i]);
			}
			roster = std::move(surviving);
		}
		int count = min((int)roster.size(), 6);
		for(int i = 0; i < count; i++) {
			SoldierRPG &rpg = soldierRPG(roster[i]);
			if(i > 0 && rpg.kia)
				continue;
			if(i == 0 && rpg.kia && is_bunker) {
				rpg.kia = false;
				rpg.saved_hp = 1;
			}
			spawn_names.push_back(roster[i]);
		}
		if(spawn_names.empty())
			spawn_names.push_back(roster[0]);
	}

	GameClient client;
	client.nick_name = spawn_names.empty() ? string("Rex") : spawn_names[0];
	for(const auto &name : spawn_names) {
		SoldierRPG &rpg = soldierRPG(name);
		string proto_id = rpg.actor_proto.empty() ? string("male") : rpg.actor_proto;
		if(!findProto(proto_id, ProtoId::actor).isValid())
			proto_id = "male";
		string icon_id = squadPortraitIcon(name, rpg);
		Character member(name, icon_id, proto_id);
		member.setColors(rpg.colors);
		client.pcs.emplace_back(PlayableCharacter(member, CharacterClass::defaultId()));
	}
	m_clients[0] = client;

	m_active_pc = 0;
	m_pc = pc(PCIndex(0, 0));
	DASSERT(m_pc);

	bool is_mid_mission_restore =
		(!campaignState().world_delta.map_name.empty() &&
		 campaignState().world_delta.map_name == map_name);
	// Retail re-entry (0x6ba704 loads the location's MissionFile, user/$$current$$/<map>.sav
	// once the map was left): the map as the squad left it. A mid-mission save of this map
	// supersedes it.
	if(auto &cs = campaignState(); mapKeepsState(map_name)) {
		auto it = cs.map_states.find(mapStateKey(map_name));
		if(it != cs.map_states.end()) {
			if(!is_mid_mission_restore) {
				cs.world_delta = std::move(it->second);
				cs.world_delta.map_name = map_name;
				cs.world_delta.pc_positions.clear();
				m_map_state_restored = true;
			}
			cs.map_states.erase(it);
		}
		// Arriving on a location sets it Visited and appends it to the list (0x6ba72d / 0x6ba73b)
		if(!is_mid_mission_restore)
			noteLocationVisited(cs, map_name);
		// Entering an UnCovered location makes it Visited (0x6ba72d)
		if(const auto *loc = retail::findLocationByMap(map_name)) {
			string loc_map = toLower(string(loc->map_file));
			for(auto um = cs.uncovered_missions.begin(); um != cs.uncovered_missions.end();)
				if(retail::findLocationByMap(*um) == loc) {
					cs.unlocked_missions.insert(loc_map);
					um = cs.uncovered_missions.erase(um);
				} else
					++um;
		}
	}

	// Retail map start hour (BOS.exe 0x4f2c10 -> 0x4f2c80, world+0x62f / +0x630): loading the
	// map moves the clock forward to that hour, minutes kept (bunker04 / 05: 23:xx on every
	// visit, FINDINGS R4.3). Not when a save restores the mission; the tutorials keep theirs.
	if(const auto &lighting = m_world.retailLighting();
	   !is_mid_mission_restore && !is_tut && lighting.has_start_hour && lighting.start_hour >= 0) {
		auto &cs = campaignState();
		i64 clock = retailClockMs(cs.campaign_days, cs.campaign_hours, cs.campaign_minutes);
		cs.campaign_hours += int((retailClockAtHour(clock, lighting.start_hour) - clock) / 3600000);
		for(; cs.campaign_hours >= 24; cs.campaign_hours -= 24)
			cs.campaign_days++;
	}

	for(int i = 0; i < (int)spawn_names.size(); i++) {
		SoldierRPG &rpg = soldierRPG(spawn_names[i]);
		rpg.ap = rpg.max_ap;
		rpg.in_vehicle = false;
		if(is_bunker || !is_mid_mission_restore) {
			if(rpg.unconscious) {
				rpg.unconscious = false;
				rpg.bleedout_accum = 0.0;
				rpg.saved_hp = 1;
			}
		}
		bool has_snapshot = hasGearSnapshot(rpg);
		ActorInventory inv;
		if(rpg.saved_hp > 0 || rpg.unconscious || has_snapshot) {
			inv = buildInventoryFromSnapshot(rpg);
		} else if(map_name == "tut1.xml") {
			inv = tutorial1Inventory();
		} else if(starting_campaign && i == 0) {
			inv = retailCampaignLeaderInventory(rpg);
		} else if(starting_campaign && (spawn_names[i] == "Farsight" || spawn_names[i] == "Stitch")) {
			inv = retailCampaignPartnerInventory(spawn_names[i] == "Farsight");
		} else if(spawn_names[i] == "Farsight" || spawn_names[i] == "Stitch") {
			inv = defaultMemberInventory(spawn_names[i]);
		} else {
			inv = defaultSquadInventory();
		}
		bool spawned = respawnPC(PCIndex(0, i), m_pc_spawn_zones[i % (int)m_pc_spawn_zones.size()], inv);
		if(!spawned) {
			for(size_t z = 0; z < m_pc_spawn_zones.size() && !spawned; z++)
				spawned = respawnPC(PCIndex(0, i), m_pc_spawn_zones[z], inv);
		}
		if(!spawned)
			printf("Warning: Failed to spawn squad member '%s' on '%s'\n", spawn_names[i].c_str(),
				   map_name.c_str());

		if(PlayableCharacter *p = pcAt(i)) {
			if(Actor *actor = m_world.refEntity<Actor>(p->entityRef())) {
				int max_hp = soldierMaxHP(actor, &rpg);
				actor->setMaxHitPoints(max_hp);
				int target_hp = max_hp;
				if(rpg.unconscious)
					target_hp = clamp(rpg.saved_hp, -14, 0);
				else if(rpg.saved_hp > 0)
					target_hp = clamp(rpg.saved_hp, 1, max_hp);
				actor->setHitPoints(target_hp);
				if(rpg.unconscious && actor->canChangeStance())
					actor->setOrder(POrder(new ChangeStanceOrder(Stance::prone)), true);
			}
		}
	}

	m_trigger_vm.loadForMap(m_world.mapName());

	// A saved state (mid-mission save or re-entry) already holds which triggers are off
	bool state_restored = !campaignState().world_delta.map_name.empty() &&
						  campaignState().world_delta.map_name == map_name;
	int restored_dead_enemies = applyWorldDelta();
	restoreSentryState(state_restored);

	// Retail random encounters: the force chosen on the world map is injected into the empty
	// missionY landscape (campaign.txt "forces" / "landscapes").
	if(startsWithIgnoreCase(map_name, "missiony")) {
		auto &camp = campaignState();
		if(!camp.pending_encounter_force.empty()) {
			// One or more forces ("Raiders and Wolves and Cockroaches"), ';'-separated
			std::istringstream forces(camp.pending_encounter_force);
			int force_index = 0, next_critter_team = 3;
			// fin22: 0x4f7690 ends with the all-hostile team matrix (0x4f8567); each force's
			// player gets the team of its Force Alignment, so two hostile forces fight each other
			m_world.applyRetailEncounterAlignment();
			m_encounter_teams = true;
			for(string name; std::getline(forces, name, ';');) {
				if(name.empty())
					continue;
				int team = -1;
				if(const retail::Force *force = retail::findForce(name))
					team = retailEncounterTeam(force->align, next_critter_team);
				spawnRandomForce(name, std::rand(), force_index++, team);
			}
			camp.pending_encounter_force.clear();
		}
	}

	m_initial_enemies = 0;
	m_initial_vips = 0;
	bool is_mission = startsWithIgnoreCase(map_name, "mission");
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Actor *actor = m_world.refEntity<Actor>(n);
		if(!actor || actor->isDead() || actor->isDying() || (actor->flags() & Flags::inactive))
			continue;
		if(actor->factionId() > 0)
			m_initial_enemies++;
		else if(is_mission && actor->factionId() == 0 && !actor->tag().empty() &&
				!isValidIndex(findPC(actor->ref())))
			m_initial_vips++;
	}
	m_living_enemies = m_initial_enemies;
	m_initial_enemies += restored_dead_enemies;
	m_living_vips = m_initial_vips;
	m_initial_objectives = remainingObjectives();

	// Retail exit grids start switched off on maps whose script switches them on (Toggle Exit
	// Grids, Exit Grids On); FreeFT adds no exit grid of its own.
	if(m_trigger_vm.scriptTogglesExitGridsOn() && !state_restored) {
		for(int n = 0; n < m_world.entityCount(); n++)
			if(Trigger *tr = m_world.refEntity<Trigger>(n);
			   tr && tr->classId() == TriggerClassId::exit_zone)
				tr->setActive(false);
	}

	if(is_bunker)
		placeBunkerVehicles();
	// Retail arrival placement (0x4f5a10 -> 0x4f6720) on every map the squad enters; a save of
	// this map already put the squad (and its vehicle) where they were. FreeFT's spawn-zone
	// placement and its parked mission vehicle near the spawn are gone: the squad arrives in
	// its vehicle on mission maps too.
	if(!is_tut && !is_mid_mission_restore)
		placeArrivingSquad(true);
	else if(is_tut && !is_mid_mission_restore)
		placeTutorialSquad();

	if(!m_vehicle_initialized && !campaignState().vehicle.empty() &&
	   campaignState().vehicle != "None (On Foot)") {
		configureVehicleStats(m_vehicle, campaignState().vehicle);
		if(campaignState().vehicle_hp > 0)
			m_vehicle.hp = clamp(campaignState().vehicle_hp, 1, m_vehicle.max_hp);
	}
	syncVehicleInstanceFromState();
	syncVehicleTrunkFromCampaign();

	// Consume parsed <TriggerManager> metadata from speech_zone triggers
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(!trigger || trigger->classId() != TriggerClassId::speech_zone)
			continue;
		const string &tag = trigger->tag();
		// MISSION_TIMER: / SCRIPT_RULE:REINFORCE tags from older converted maps are ignored:
		// retail timers run in the trigger VM, and reinforcements come only from map triggers.
		if(tag.starts_with("OBJECTIVE_TEXT:")) {
			string text = tag.substr(15);
			if(!text.empty())
				m_script_objectives.push_back(std::move(text));
		} else if(tag.starts_with("SCRIPT_RULE:WORLD_TEXT:")) {
			string key = tag.substr(23);
			if(!key.empty())
				m_world_text_rules.push_back(std::move(key));
		} else if(tag == "SCRIPT_RULE:KEY_DOORS") {
			m_has_key_doors_rule = true;
		}
	}
}

SinglePlayerMode::~SinglePlayerMode() {
	if(s_active_instance == this)
		s_active_instance = nullptr;
}

// Retail recruit .ent stats: SPECIAL, race, tagged skills, skill points bought beyond the
// formula and starting XP.
void SinglePlayerMode::applyRetailRecruitStats(SoldierRPG &rpg, const RetailRecruit &rr) {
	rpg.str = rr.special[0];
	rpg.per = rr.special[1];
	rpg.end = rr.special[2];
	rpg.cha = rr.special[3];
	rpg.intel = rr.special[4];
	rpg.agi = rr.special[5];
	rpg.lck = rr.special[6];
	rpg.colors = SpriteColors::fromString(rr.colors); // retail .ent Hair / Skin / Team / Base
	rpg.esh_rank = rr.rank_idx;
	if(!rr.race.empty())
		rpg.race = rr.race;
	if(!rr.actor_proto.empty())
		rpg.actor_proto = rr.actor_proto;
	if(rpg.portrait_icon.empty() && !rr.portrait.empty())
		rpg.portrait_icon = rr.portrait; // retail recruit portrait (gui/char/CORE_rec_*)
	rpg.tag_skills.clear();
	for(int t = 0; t < 3; t++) {
		int sk_idx = rr.tag_skills[t];
		if(sk_idx >= 0 && sk_idx < SoldierRPG::skill_count && !isTagSkill(rpg, sk_idx))
			rpg.tag_skills.push_back(sk_idx);
	}
	clampRacialStats(rpg);
	retailInitSkills(rpg);
	for(int k = 0; k < SoldierRPG::skill_count && k < retail::num_skills; k++)
		rpg.skills[k] += rr.skill_bonus[k]; // formula + bought (0x60f320, no clamp)
	if(rr.xp > rpg.xp) {
		rpg.xp = rr.xp;
		rpg.level = max(rpg.level, retail::levelForXP(rr.xp));
	}
}

SoldierRPG &SinglePlayerMode::soldierRPG(const string &name) {
	auto &soldiers = campaignState().soldiers;
	auto it = soldiers.find(name);
	if(it == soldiers.end()) {
		SoldierRPG rpg = makeDefaultSoldierRPG(name);
		// Retail squad members (Farsight and Stitch start in mission01) use their .ent stats
		const auto &roster = campaignState().squad_roster;
		bool is_leader = !roster.empty() && roster[0] == name;
		if(const RetailRecruit *rr = BunkerRoster::findRecruit(name); rr && !is_leader)
			applyRetailRecruitStats(rpg, *rr);
		it = soldiers.emplace(name, std::move(rpg)).first;
	}
	return it->second;
}

void SinglePlayerMode::clampRacialStats(SoldierRPG &rpg) {
	// Final stats (base + traits + modifiers) within [1, racial max + 2] (exe 0x6088d0: the
	// stored base is taken as it is, only the sum is clamped). mp29: the base was clamped to
	// races.txt statbase min..max here as well, which took a point off every stat whose stored
	// base is above it (premades such as an ST 11 human) each time a chem stage was applied or
	// reverted, so the stat (and max HP with it) stayed 1 low after the chem ended. The
	// creator's base limits are finalizeNewSoldier's.
	const auto &race = retail::raceRules(rpg.race);
	int *out[7] = {&rpg.str, &rpg.per, &rpg.end, &rpg.cha, &rpg.intel, &rpg.agi, &rpg.lck};
	for(int i = 0; i < 7; i++)
		*out[i] = clamp(*out[i], 1, race.stat_max[i] + 2);
}

void SinglePlayerMode::finalizeNewSoldier(SoldierRPG &rpg) {
	// Base SPECIAL must lie within the racial range before trait modifiers are applied
	const auto &race = retail::raceRules(rpg.race);
	int *stats[7] = {&rpg.str, &rpg.per, &rpg.end, &rpg.cha, &rpg.intel, &rpg.agi, &rpg.lck};
	for(int i = 0; i < 7; i++)
		*stats[i] = clamp(*stats[i], race.stat_min[i], race.stat_max[i]);
	applyTraitSpecialModifiers(rpg);
	clampRacialStats(rpg);
	retailInitSkills(rpg);
	rpg.level_hp = 0;
	rpg.levels_since_perk = 1;
	recalcMaxAP(rpg);
	rpg.ap = rpg.max_ap;
}

SoldierRPG *SinglePlayerMode::activeSoldierRPG() {
	if(!m_pc)
		return nullptr;
	return &soldierRPG(m_pc->character().name());
}

const SoldierRPG *SinglePlayerMode::activeSoldierRPG() const {
	if(!m_pc)
		return nullptr;
	const auto &soldiers = campaignState().soldiers;
	auto it = soldiers.find(m_pc->character().name());
	return it != soldiers.end() ? &it->second : nullptr;
}

SoldierRPG *SinglePlayerMode::soldierRPGForEntity(EntityRef ref) {
	if(!ref)
		return nullptr;
	PCIndex idx = findPC(ref);
	if(!isValidIndex(idx))
		return nullptr;
	PlayableCharacter *p = pc(idx);
	if(!p)
		return nullptr;
	return &soldierRPG(p->character().name());
}

const SoldierRPG *SinglePlayerMode::soldierRPGForEntity(EntityRef ref) const {
	if(!ref)
		return nullptr;
	PCIndex idx = findPC(ref);
	if(!isValidIndex(idx))
		return nullptr;
	const PlayableCharacter *p = pc(idx);
	if(!p)
		return nullptr;
	const auto &soldiers = campaignState().soldiers;
	auto it = soldiers.find(p->character().name());
	return it != soldiers.end() ? &it->second : nullptr;
}

void SinglePlayerMode::addRadiation(Actor *actor, SoldierRPG &rpg, int amount) {
	if(amount <= 0)
		return;
	rpg.radiation = min(1000, rpg.radiation + amount);
	if(actor && !actor->isDead() && hasPerkName(rpg, "Rad Child"))
		if(int heal = min(retailRadChildHeal(amount),
						  max(0, soldierMaxHP(actor, &rpg) - actor->hitPoints()));
		   heal > 0)
			adjustActorHP(actor, heal);
}

int SinglePlayerMode::soldierMaxHPForEntity(EntityRef ref) const {
	const Actor *actor = m_world.refEntity<Actor>(ref);
	return soldierMaxHP(actor, soldierRPGForEntity(ref));
}

static int weaponSkillForProto(const SoldierRPG &rpg, const Weapon &weapon) {
	if(weapon.isDummy())
		return rpg.skills[(int)SkillId::unarmed];
	const auto &wp = weapon.proto();
	if(wp.class_id == WeaponClass::unarmed)
		return rpg.skills[(int)SkillId::unarmed];
	if(wp.class_id == WeaponClass::club || wp.class_id == WeaponClass::knife ||
	   wp.class_id == WeaponClass::spear)
		return rpg.skills[(int)SkillId::melee];
	if(wp.class_id == WeaponClass::heavy || wp.class_id == WeaponClass::minigun ||
	   wp.class_id == WeaponClass::rocket)
		return rpg.skills[(int)SkillId::big_guns];
	string ammo = toLower(wp.ammo_class_id);
	string id = toLower(weapon.id());
	if(ammo.find("cell") != string::npos || id.find("laser") != string::npos ||
	   id.find("plasma") != string::npos || id.find("pulse") != string::npos ||
	   id.find("gauss") != string::npos)
		return max(rpg.skills[(int)SkillId::energy_weapons], rpg.skills[(int)SkillId::small_guns]);
	return rpg.skills[(int)SkillId::small_guns];
}

int SinglePlayerMode::weaponSkill(EntityRef ref, const Weapon &weapon,
								  const string &mode_skill) const {
	const SoldierRPG *rpg = soldierRPGForEntity(ref);
	if(!rpg)
		return -1;
	// Retail per-mode `Weapon Skill` (catalogue row 68)
	if(mode_skill == "smallGuns")
		return rpg->skills[(int)SkillId::small_guns];
	if(mode_skill == "bigGuns")
		return rpg->skills[(int)SkillId::big_guns];
	if(mode_skill == "energyWeapons")
		return rpg->skills[(int)SkillId::energy_weapons];
	if(mode_skill == "unarmed")
		return rpg->skills[(int)SkillId::unarmed];
	if(mode_skill == "meleeWeapons" || mode_skill == "melee")
		return rpg->skills[(int)SkillId::melee];
	if(mode_skill == "throwing")
		return rpg->skills[(int)SkillId::throwing];
	return weaponSkillForProto(*rpg, weapon);
}

int SinglePlayerMode::hitChanceBonus(EntityRef ref, const Entity *target,
								  const Weapon &weapon) const {
	const SoldierRPG *rpg = soldierRPGForEntity(ref);
	if(!rpg)
		return 0;
	int mod = 0;
	// Targeting Computer trait (stats+0x13b): +15 against a hostile unit (0x5e6790 relation
	// < 0), -15 otherwise (BOS.exe 0x616bf5..0x616c49)
	if(hasTrait(*rpg, "Targeting Computer")) {
		const Actor *self = m_world.refEntity<Actor>(ref);
		bool hostile = false;
		if(self && target && target->typeId() == EntityId::actor)
			hostile = m_world.factionsHostile(self->factionId(),
											  static_cast<const Actor *>(target)->factionId());
		mod += hostile ? 15 : -15;
	}
	// Firing from a vehicle (0x616c4c..0x616d97): -10, -20 while it moves unless Road Warrior
	// with a Small Guns mode; Gunner +10 ("+10% chance to hit when firing from a moving vehicle")
	if(rpg->in_vehicle) {
		int pen = 10;
		if(m_vehicle_inst.speed != 0.0f) {
			bool small_guns = false;
			if(!weapon.isDummy())
				for(const auto &m : weapon.proto().modes)
					small_guns |= m.skill == "smallGuns";
			if(!(hasPerkName(*rpg, "Road Warrior") && small_guns))
				pen = 20;
		}
		if(hasPerkName(*rpg, "Gunner"))
			pen -= 10;
		mod -= pen;
	}
	return mod;
}

bool SinglePlayerMode::resistsKnockout(EntityRef ref, float rand01) const {
	const SoldierRPG *rpg = soldierRPGForEntity(ref);
	if(!rpg)
		return false;
	int ranks = perkRank(*rpg, "Bonehead");
	if(ranks <= 0)
		return false;
	float reduction = min(1.0f, 0.5f + 0.25f * float(ranks - 1));
	return rand01 < reduction;
}

int SinglePlayerMode::hitChancePerception(EntityRef ref) const {
	const SoldierRPG *rpg = soldierRPGForEntity(ref);
	if(!rpg)
		return -1;
	// Sharpshooter: "+2 PE for range modifiers" (gui/pip/sharpshooter.txt)
	return rpg->per + (hasPerkName(*rpg, "Sharpshooter") ? 2 : 0);
}

int SinglePlayerMode::squadPerkRank(const string &perk_name) const {
	int best = 0;
	const auto &soldiers = campaignState().soldiers;
	for(int i = 0; i < pcCount(); i++) {
		const PlayableCharacter *p = pcAt(i);
		if(!p)
			continue;
		const Actor *mate = m_world.refEntity<Actor>(p->entityRef());
		if(mate && mate->isDead())
			continue;
		auto it = soldiers.find(p->character().name());
		if(it != soldiers.end())
			best = max(best, perkRank(it->second, perk_name.c_str()));
	}
	if(const SoldierRPG *rpg = activeSoldierRPG())
		best = max(best, perkRank(*rpg, perk_name.c_str()));
	return best;
}

bool SinglePlayerMode::squadHasPerk(const char *perk_name) const {
	return perk_name && squadPerkRank(perk_name) > 0;
}

void SinglePlayerMode::syncVehicleInstanceFromState() {
	string target_type = m_vehicle.type.empty() ? string("Hummer") : m_vehicle.type;
	string canon = VehicleSpec::canonicalType(target_type);
	if(m_vehicle_inst.type != canon)
		m_vehicle_inst.initFromType(canon);
	m_vehicle_inst.pos = m_vehicle.pos;
	m_vehicle_inst.angle = normalizeAngle(m_vehicle.dir_angle);
	if(!m_vehicle_inst.spec().has_turret)
		m_vehicle_inst.turret_angle = m_vehicle_inst.angle;
	m_vehicle_inst.max_hp = m_vehicle.max_hp > 0 ? m_vehicle.max_hp : m_vehicle_inst.spec().max_hp;
	m_vehicle_inst.hp = clamp(m_vehicle.hp, 0, m_vehicle_inst.max_hp);
	m_vehicle_inst.max_cannon_ammo = m_vehicle.max_cannon_ammo;
	m_vehicle_inst.cannon_ammo = clamp(m_vehicle.cannon_ammo, 0, m_vehicle_inst.max_cannon_ammo);
	m_vehicle_inst.destroyed = (m_vehicle_inst.hp <= 0);
	m_vehicle_inst.seats.assign(m_vehicle_inst.spec().seat_capacity, EntityRef());
	if(m_vehicle.active && !m_vehicle_inst.destroyed) {
		for(int pc_idx : m_vehicle.passenger_pcs) {
			if(PlayableCharacter *p = pcAt(pc_idx)) {
				int seat = -1;
				m_vehicle_inst.board(p->entityRef(), seat);
			}
		}
	} else {
		m_vehicle_inst.speed = 0.0f;
	}
}

void SinglePlayerMode::syncVehicleTrunkFromCampaign() {
	const auto &state = campaignState();
	string vtype = !state.vehicle.empty() && state.vehicle != "None (On Foot)" ?
					   state.vehicle :
					   (m_vehicle.type.empty() ? string("Hummer") : m_vehicle.type);
	string canon = VehicleSpec::canonicalType(vtype);
	if(m_vehicle_inst.type != canon)
		m_vehicle_inst.initFromType(canon);
	m_vehicle_inst.trunk.clear();
	for(const string &tid : state.vehicle_trunk) {
		float w = itemWeightById(tid);
		m_vehicle_inst.addTrunkItem(tid, 1, w);
	}
}

float SinglePlayerMode::rpgDamageMultiplier(EntityRef ref, const Weapon &weapon, float rand01,
											bool &out_crit, bool allow_aimed) const {
	out_crit = false;
	(void)rand01;
	(void)allow_aimed;
	const SoldierRPG *rpg = soldierRPGForEntity(ref);
	if(!rpg) {
		// Difficulty scaling is applied on impact (difficultyFactor), where the target is known.
		return 1.0f;
	}
	// Retail weapon damage roll (BOS.exe 0x5d9930): a Unarmed / Melee Weapons / Throwing mode
	// adds the flat Melee Damage (stats+0xb1), any other mode is x (1 + 0.15 x Bonus Ranged
	// Damage); fire damage x 1.15 with Pyromaniac (applied on impact, where the damage type is
	// known). On impact (0x612f84..0x61302c): electrical x 0.5 / 1.5, Living Anatomy +5 on a
	// living target (both in Actor::onImpact), x (1 + Bonus Damage %). Retail bug C12: 0x61300d
	// also multiplied unarmed damage by (1 + 0.15 x Bonus HtH Attacks); fixed as the perk text
	// says ("your Hand-to-Hand attacks cost 1 AP less"): no damage, -1 AP (weaponAPCost).
	// Weapon skill does not scale damage in retail (catalogue row 122).
	const RetailDerivedStats derived = retailDerivedStats(*rpg);
	float mult = 1.0f + float(derived.bonus_damage) / 100.0f;
	bool hth_skill = isMeleeWeapon(weapon);
	if(!hth_skill && !weapon.isDummy())
		for(const auto &m : weapon.proto().modes)
			hth_skill |= m.skill == "throwing";
	// Flat bonuses are folded into the multiplier relative to the weapon's mean base damage.
	float base_dmg = max(1.0f, weapon.isDummy() ? 1.0f : weapon.estimateDamage(false));
	if(hth_skill)
		mult *= (base_dmg + float(derived.melee_damage)) / base_dmg;
	else if(int ranged_ranks = perkRank(*rpg, "Bonus Ranged Damage"); ranged_ranks > 0)
		mult *= 1.0f + 0.15f * float(ranged_ranks);
	// Critical hits are rolled when the attack hits (Actor::rollRetailCritical, retail tables in
	// crit_table.h). Silent Death is applied in Actor::makeImpact. Difficulty: on impact.
	return mult;
}

float SinglePlayerMode::difficultyFactor(const Actor &attacker, const Actor &target) const {
	// BOS.exe 0x61B990 compares the two units' team types: player team (FreeFT faction 0, the
	// squad) vs AI team (any AI-controlled faction, hostile or neutral).
	auto isPlayer = [](const Actor &a) { return a.factionId() == 0; };
	auto isAi = [](const Actor &a) { return isAiFaction(a.factionId()); };
	return retailDifficultyFactor(difficultyIndex(campaignState().difficulty), isPlayer(attacker),
								  isAi(attacker), isPlayer(target), isAi(target));
}

float SinglePlayerMode::rpgDefenseMultiplier(EntityRef ref, DamageType dmg_type) const {
	const SoldierRPG *rpg = soldierRPGForEntity(ref);
	if(!rpg)
		return 1.0f;
	// Endurance, Toughness, Tough Hide, Hide of Scars, EMP Shielding and Die Hard are retail
	// DT/DR (character_rules.h, applied in Actor::onImpact); chems, radiation and withdrawal act
	// through retail_effects stat changes. The only retail damage-taken multiplier:
	// Hit The Deck halves area damage (BOS.exe 0x61398d, x 0.5 in the area-attack loop).
	// Stunt Man (perk 68): Actor::ApplyImpact (0x54bb78..0x54bc7b) scales the whole impact
	// damage by 0.75 when the damage type is "explode" (truncated with the HP loss).
	float mult = 1.0f;
	if(dmg_type == DamageType::explosive && hasPerkName(*rpg, "Hit the Deck!"))
		mult *= 0.5f;
	if(dmg_type == DamageType::explosive && hasPerkName(*rpg, "Stunt Man"))
		mult *= retail_stunt_man_mult;
	return mult;
}

static bool isNightScope(const Weapon &weapon) {
	if(weapon.isDummy())
		return false;
	string perk;
	for(char c : weapon.proto().weapon_perk)
		if(c != ' ' && c != '_')
			perk.push_back(char(std::tolower((unsigned char)c)));
	return perk == "nightscope";
}

float SinglePlayerMode::hitLightFactor(EntityRef attacker, const Entity *target,
									  const Weapon &weapon) const {
	const SoldierRPG *rpg = soldierRPGForEntity(attacker);
	// BOS.exe 0x61641a..0x6164dc: the light at the target is taken as 1 when the weapon's
	// `Weapon Perk` is "Night Scope", the attacker has Glowing One (stats+0x133) or the target
	// glows (vfunc 0x360) ("Darkness is no obstacle to you or your enemies", trait.txt).
	// 0x360 = 0x56cec0: a glow flag (actor+0xd80, taken as Glowing One) or radiation >= 400.
	bool full_light = isNightScope(weapon) || (rpg && hasTrait(*rpg, "Glowing One"));
	if(!full_light && !rpg)
		if(const Actor *a = m_world.refEntity<Actor>(attacker))
			full_light = a->retailNpcTrait(Actor::retail_trait_glowing_one);
	if(!full_light && target && target->typeId() == EntityId::actor) {
		if(const SoldierRPG *trpg = soldierRPGForEntity(target->ref()))
			full_light = hasTrait(*trpg, "Glowing One") || trpg->radiation >= 400;
		else
			full_light = static_cast<const Actor *>(target)->npcGlows();
	}
	return retailLightFactor(full_light ? 1.0f : lightAt(target),
							 rpg ? perkRank(*rpg, "Night Vision") : 0);
}

float SinglePlayerMode::mpHitLightFactor(const World &world, const SoldierRPG *sheet,
										 const Entity *target, const Weapon &weapon) {
	bool full_light = isNightScope(weapon) || (sheet && hasTrait(*sheet, "Glowing One"));
	if(!full_light && target && target->typeId() == EntityId::actor)
		if(const SoldierRPG *trpg = static_cast<const Actor *>(target)->combatSheet())
			full_light = hasTrait(*trpg, "Glowing One") || trpg->radiation >= 400;
	float light = full_light || !target ? 1.0f : retailLightAt(world, *target);
	return retailLightFactor(light, sheet ? perkRank(*sheet, "Night Vision") : 0);
}

i64 SinglePlayerMode::retailClock() const {
	const auto &cs = campaignState();
	return retailClockMs(cs.campaign_days, cs.campaign_hours, cs.campaign_minutes) +
		   clamp(cs.campaign_ms, 0, 59999);
}

float SinglePlayerMode::lightAt(const Entity *entity) const {
	// BOS.exe 0x5e0ce0 -> 0x4f2e40 at the entity's origin (feet, bbox centre)
	return entity ? retailLightAt(m_world, *entity, retailClock()) : 1.0f;
}

bool SinglePlayerMode::firesFromMovingVehicle(EntityRef ref) const {
	const SoldierRPG *rpg = soldierRPGForEntity(ref);
	return rpg && rpg->in_vehicle && m_vehicle_inst.speed != 0.0f;
}

EntityRef SinglePlayerMode::vehicleTargetOf(EntityRef ref) const {
	const SoldierRPG *rpg = soldierRPGForEntity(ref);
	if(!rpg || !rpg->in_vehicle || !m_vehicle.active)
		return EntityRef();
	for(int pc_idx : m_vehicle.passenger_pcs)
		if(const PlayableCharacter *p = pcAt(pc_idx))
			return p->entityRef();
	return EntityRef();
}

void SinglePlayerMode::retailAlignmentEvent(EntityRef squad_ref, EntityRef unit_ref, int amount,
											bool only_if_friendly) {
	const auto &rel = m_world.factions();
	if(!rel.isValid() || !isValidIndex(findPC(squad_ref)) || isValidIndex(findPC(unit_ref)))
		return;
	const Actor *unit = m_world.refEntity<Actor>(unit_ref);
	// An AI player's unit (+0x163 valid, player state 1); not a Brain Jar (vfunc 0x12c)
	if(!unit || unit->factionId() == neutral_faction_id ||
	   unit->sprite().resourceName().find("BrainJar") != string::npos)
		return;
	Maybe<int> team = unit->retailTeam() >= 0 ? Maybe<int>(unit->retailTeam()) :
					  unit->factionId() != 0	? rel.teamOf(unit->factionId()) :
												  Maybe<int>();
	if(!team || *team >= rel.teamCount() || *team == rel.squadTeam())
		return;
	int alignment = rel.alignmentTowards(*team, rel.squadTeam());
	if(only_if_friendly && alignment <= 0)
		return;
	int value = retailAlignmentChange(alignment, amount);
	if(value != alignment)
		m_world.setTeamAlignment(*team, rel.squadTeam(), value, true);
}

bool SinglePlayerMode::isNight() const {
	// Retail lighting is per mission; FreeFT uses the campaign clock (20:00-06:00, UNDOCUMENTED,
	// same window as Night Vision).
	int hr = campaignState().campaign_hours;
	return hr >= 20 || hr < 6;
}

double SinglePlayerMode::worldTime() const { return m_world.currentTime(); }

bool SinglePlayerMode::sneakHidden(const Entity *observer, EntityRef target) const {
	// Retail sneak detection (BOS.exe 0x5a2120): deterministic, no roll. The sneaker is spotted
	// when R > d, d the distance to the bounding box edge (retail tiles), R the detection range
	// (retailSneakDetectRange). Observers beyond 60 tiles or without LOS never spot (canSee does
	// the LOS test).
	const SoldierRPG *rpg = soldierRPGForEntity(target);
	if(!observer || !rpg || !rpg->sneaking)
		return false;
	const Actor *sneaker = m_world.refEntity<Actor>(target);
	if(!sneaker)
		return false;
	// Light at the sneaker (0x5a2120 -> 0x5e0ce0)
	return !sneakSpotted(*observer, *sneaker, *rpg, soldierRPGForEntity(observer->ref()),
						 lightAt(sneaker), false);
}

bool SinglePlayerMode::sneakSpotted(const Entity &observer, const Actor &sneaker,
									const SoldierRPG &srpg, const SoldierRPG *orpg, float light,
									bool multiplayer) {
	SneakDetectParams p;
	p.sneak = srpg.skills[(int)SkillId::sneak];
	p.light = light;
	p.ghost = hasPerkName(srpg, "Ghost");
	p.silent_running = hasPerkName(srpg, "Silent Running");
	p.posture = sneaker.stance() == Stance::crouch ? 1 : sneaker.stance() == Stance::prone ? 2 : 0;
	int pace = sneaker.movePace();
	p.walking = pace == 1;
	p.running = pace == 2;
	p.multiplayer = multiplayer;
	if(orpg) {
		p.observer_per = orpg->per;
		p.observer_sneak = orpg->skills[(int)SkillId::sneak];
		p.death_sense = hasPerkName(*orpg, "Death Sense");
	} else if(observer.typeId() == EntityId::actor) {
		const Actor *oa = static_cast<const Actor *>(&observer);
		int per = 5, sneak = 0;
		if(oa->retailNpcPerception(per))
			p.observer_per = per;
		if(oa->retailNpcSkill((int)SkillId::sneak, sneak))
			p.observer_sneak = sneak;
		p.burrowed = oa->dormancy() == Actor::Dormancy::burrowed;
	}
	float3 to_target = sneaker.boundingBox().center() - observer.boundingBox().center();
	float2 to_xz(to_target.x, to_target.z);
	if(length(to_xz) > 0.001f) {
		float2 fwd = observer.dir();
		float c = clamp(dot(fwd, to_xz / length(to_xz)) / max(length(fwd), 0.001f), -1.0f, 1.0f);
		p.facing_angle = std::acos(c) * 180.0f / 3.14159265f;
	}
	float d = distance(observer.boundingBox(), sneaker.boundingBox()) / retail_tile_units;
	return retailSneakDetected(p, d);
}

const vector<string> &SinglePlayerMode::availablePerks() {
	static vector<string> s_perks;
	if(s_perks.empty()) {
		const auto &all = PerkDatabase::instance().allPerks();
		s_perks.reserve(all.size());
		for(const auto &p : all)
			if(!p.disabled) // retail rank -1: never offered
				s_perks.push_back(p.name);
	}
	return s_perks;
}

const vector<string> &SinglePlayerMode::availableTraits() {
	static vector<string> s_traits;
	if(s_traits.empty()) {
		const auto &all = PerkDatabase::instance().allTraits();
		s_traits.reserve(all.size());
		for(const auto &t : all)
			s_traits.push_back(t.name);
	}
	return s_traits;
}

bool SinglePlayerMode::canChoosePerk(const string &perk_name) const {
	const SoldierRPG *rpg = activeSoldierRPG();
	if(!rpg)
		return false;
	const auto &db = PerkDatabase::instance();
	const PerkDef *def = db.findPerk(perk_name);
	if(!def)
		return false;

	int special[7];
	retailSpecial(*rpg, special);
	// "below racial max" requirements compare the unmodified stat with the racial maximum
	int base_special[7];
	retailBaseSpecial(*rpg, base_special);
	const auto &race = retail::raceRules(rpg->race);
	int racial_max[7];
	for(int i = 0; i < 7; i++) {
		racial_max[i] = race.stat_max[i];
		if(def->special_req[i] == PerkDef::below_racial_max)
			special[i] = base_special[i];
	}
	int current_ranks = perkRank(*rpg, perk_name.c_str());
	return db.meetsRequirements(*def, rpg->level, special, racial_max, rpg->skills, rpg->race,
								current_ranks);
}

bool SinglePlayerMode::choosePerk(const string &perk_name, int tag_skill) {
	SoldierRPG *rpg = activeSoldierRPG();
	if(!rpg || rpg->pending_perk_points <= 0)
		return false;
	if(!canChoosePerk(perk_name)) {
		pushToast("Prerequisites not met for perk: " + perk_name);
		return false;
	}

	rpg->pending_perk_points--;
	int old_special[7];
	retailSpecial(*rpg, old_special);
	int old_max_hp = retailDerivedStats(*rpg).max_hp;
	rpg->perks.push_back(perk_name);

	// Flat skill bonuses from the retail perk table
	{
		int kd[retail::num_skills] = {};
		retailPerkSkillBonus(perk_name, kd);
		for(int k = 0; k < retail::num_skills; k++)
			if(kd[k])
				rpg->skills[k] += kd[k]; // ui24: 0x60f320 does not clamp
	}

	auto refreshActorHP = [&]() {
		if(!m_pc)
			return;
		if(Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef()); actor && !actor->isDead()) {
			int new_max = soldierMaxHP(actor, rpg);
			actor->setMaxHitPoints(new_max);
			adjustActorHP(actor, new_max - old_max_hp);
		}
	};
	auto gainStat = [&](int &stat, int amount = 1) {
		stat += amount;
		clampRacialStats(*rpg);
		retailRebaseSkills(*rpg, old_special);
		recalcMaxAP(*rpg);
		refreshActorHP();
	};

	if(perk_name == "Action Boy") {
		recalcMaxAP(*rpg);
		rpg->ap = min(rpg->max_ap, rpg->ap + 1.0f);
	} else if(perk_name == "Gain Strength") {
		gainStat(rpg->str);
	} else if(perk_name == "Gain Perception") {
		gainStat(rpg->per);
	} else if(perk_name == "Gain Endurance") {
		gainStat(rpg->end);
	} else if(perk_name == "Gain Charisma") {
		gainStat(rpg->cha);
	} else if(perk_name == "Gain Intelligence") {
		gainStat(rpg->intel);
	} else if(perk_name == "Gain Agility") {
		gainStat(rpg->agi);
	} else if(perk_name == "Gain Luck") {
		gainStat(rpg->lck);
	} else if(perk_name == "Death Sense") {
		// Retail table: perception +2
		gainStat(rpg->per, 2);
	} else if(perk_name == "Here and Now") {
		if(rpg->level < retail::max_level) {
			int next_xp = retail::xpForLevel(rpg->level + 1);
			if(rpg->xp < next_xp)
				rpg->xp = next_xp;
			rpg->level++;
			auto lu = retailApplyLevelUp(*rpg);
			if(m_pc) {
				if(Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef());
				   actor && !actor->isDead()) {
					actor->setMaxHitPoints(soldierMaxHP(actor, rpg));
					adjustActorHP(actor, lu.hp_gain);
				}
			}
			string new_rank = brotherhoodRank();
			if(new_rank != campaignState().rank)
				campaignState().rank = new_rank;
		}
		pushToast("Here and Now: advanced to Level " + std::to_string(rpg->level) + "!");
		return true;
	} else if(perk_name == "Tag!") {
		int lowest_idx = -1;
		for(int idx = (int)SkillId::small_guns; idx <= (int)SkillId::throwing; idx++) {
			if(!isTagSkill(*rpg, idx) && (lowest_idx < 0 || rpg->skills[idx] < rpg->skills[lowest_idx]))
				lowest_idx = idx;
		}
		if(lowest_idx < 0)
			lowest_idx = (int)SkillId::small_guns;
		if(tag_skill >= 0 && tag_skill < SoldierRPG::skill_count && !isTagSkill(*rpg, tag_skill))
			lowest_idx = tag_skill;
		rpg->skills[lowest_idx] += retail::tag_bonus; // ui24: a tag is +20 in 0x60f320, no clamp
		if(!isTagSkill(*rpg, lowest_idx))
			rpg->tag_skills.push_back(lowest_idx);
		pushToast(string("Tag! boosted ") + SoldierRPG::skillName(lowest_idx) + " (+20)!");
		return true;
	}

	int new_rank = perkRank(*rpg, perk_name.c_str());
	if(new_rank > 1)
		pushToast("Selected perk: " + perk_name + " (Rank " + std::to_string(new_rank) + ")!");
	else
		pushToast("Selected perk: " + perk_name + "!");
	return true;
}

bool SinglePlayerMode::mutateTrait(const string &lose, const string &pick) {
	// perk.txt Mutate!: "One trait mutates into another" (gui_text char_loseTrait /
	// char_pickTrait). One swap per Mutate! perk.
	SoldierRPG *rpg = activeSoldierRPG();
	if(!rpg || !hasPerkName(*rpg, "Mutate!") || rpg->mutate_used || lose == pick)
		return false;
	if(!retailHasTrait(*rpg, lose.c_str()) || retailHasTrait(*rpg, pick.c_str()))
		return false;
	const TraitDef *td = PerkDatabase::instance().findTrait(pick);
	if(!td || !PerkDatabase::instance().isRaceAllowed(td->races, rpg->race))
		return false;
	if(!toggleTrait(lose))
		return false;
	if(!toggleTrait(pick)) {
		toggleTrait(lose);
		return false;
	}
	rpg->mutate_used = true;
	return true;
}

bool SinglePlayerMode::toggleTrait(const string &trait_name) {
	SoldierRPG *rpg = activeSoldierRPG();
	if(!rpg)
		return false;
	const TraitDef *td = PerkDatabase::instance().findTrait(trait_name);
	if(!td)
		return false;

	// Apply/remove the retail trait SPECIAL & skill modifiers (exe 0x608607..0x6088b2)
	auto applyTraitMods = [&](bool add) {
		int sign = add ? 1 : -1;
		int old_special[7];
		retailSpecial(*rpg, old_special);
		int sd[7] = {}, kd[retail::num_skills] = {};
		retail::traitModifiers(trait_name, sd, kd);
		if(add)
			rpg->traits.push_back(trait_name);
		else
			rpg->traits.erase(std::find(rpg->traits.begin(), rpg->traits.end(), trait_name));
		int *stats[7] = {&rpg->str, &rpg->per, &rpg->end, &rpg->cha, &rpg->intel, &rpg->agi, &rpg->lck};
		for(int i = 0; i < 7; i++)
			*stats[i] += sign * sd[i];
		for(int k = 0; k < retail::num_skills; k++)
			rpg->skills[k] += sign * kd[k]; // ui24: 0x60f320 does not clamp
		clampRacialStats(*rpg);
		retailRebaseSkills(*rpg, old_special);
		recalcMaxAP(*rpg);
		if(trait_name == "Night Person")
			updateNightPerson(*rpg);
	};

	auto it = std::find(rpg->traits.begin(), rpg->traits.end(), trait_name);
	if(it != rpg->traits.end()) {
		applyTraitMods(false);
		if(trait_name == "Ham Fisted") {
			rpg->skills[(int)SkillId::unarmed] = max(0, rpg->skills[(int)SkillId::unarmed] - 20);
			rpg->tag_skills.erase(std::remove(rpg->tag_skills.begin(), rpg->tag_skills.end(),
											  (int)SkillId::unarmed),
								  rpg->tag_skills.end());
		}
		pushToast("Removed trait: " + trait_name);
		return true;
	}

	if(!PerkDatabase::instance().isRaceAllowed(td->races, rpg->race)) {
		pushToast("Trait " + trait_name + " is not available for " + rpg->race + "!");
		return false;
	}

	size_t max_traits = 2; // retail: at most 2 traits (Mutate! swaps one, see mutateTrait)
	if(rpg->traits.size() >= max_traits) {
		pushToast("Maximum " + std::to_string(max_traits) + " traits allowed!");
		return false;
	}

	applyTraitMods(true);
	if(trait_name == "Fast Shot") {
		rpg->aim_zone = 0;
		m_aim_zone = 0;
	} else if(trait_name == "Ham Fisted") {
		rpg->skills[(int)SkillId::unarmed] += retail::tag_bonus; // ui24: no clamp (0x60f320)
		if(!isTagSkill(*rpg, (int)SkillId::unarmed))
			rpg->tag_skills.push_back((int)SkillId::unarmed);
	}
	pushToast("Added trait: " + trait_name);
	return true;
}

bool SinglePlayerMode::hasAwareness() const {
	const auto &soldiers = campaignState().soldiers;
	for(int i = 0; i < pcCount(); i++) {
		const PlayableCharacter *p = pcAt(i);
		if(!p)
			continue;
		const Actor *actor = m_world.refEntity<Actor>(p->entityRef());
		if(!actor || actor->isDead())
			continue;
		auto it = soldiers.find(p->character().name());
		if(it != soldiers.end() &&
		   hasPerkName(it->second, "Awareness"))
			return true;
	}
	return false;
}

int SinglePlayerMode::activeBarterSkill() const {
	int best = -1;
	const auto &soldiers = campaignState().soldiers;
	for(int i = 0; i < pcCount(); i++) {
		const PlayableCharacter *p = pcAt(i);
		if(!p)
			continue;
		auto it = soldiers.find(p->character().name());
		if(it != soldiers.end()) {
			int eff = it->second.skills[(int)SkillId::barter] + max(0, it->second.cha - 5) * 2;
			best = max(best, eff);
		}
	}
	if(best < 0) {
		if(const SoldierRPG *rpg = activeSoldierRPG())
			best = rpg->skills[(int)SkillId::barter] + max(0, rpg->cha - 5) * 2;
		else
			best = 25;
	}
	return best;
}

int SinglePlayerMode::recruitCost(int /*base_cost*/) const {
	// Brotherhood recruitment in retail Fallout Tactics is free (rank-gated, not Scrip-gated).
	return 0;
}

int SinglePlayerMode::barterBuyPrice(int base_price) const {
	int barter = activeBarterSkill();
	float mult = clamp(1.0f - float(barter) * 0.0025f, 0.50f, 1.0f);
	bool has_master_trader = false;
	const auto &soldiers = campaignState().soldiers;
	for(int i = 0; i < pcCount(); i++) {
		if(const PlayableCharacter *p = pcAt(i)) {
			auto it = soldiers.find(p->character().name());
			if(it != soldiers.end() && hasPerkName(it->second, "Master Trader")) {
				has_master_trader = true;
				break;
			}
		}
	}
	if(!has_master_trader) {
		if(const SoldierRPG *rpg = activeSoldierRPG(); rpg && hasPerkName(*rpg, "Master Trader"))
			has_master_trader = true;
	}
	if(has_master_trader)
		mult = max(0.35f, mult * 0.85f);
	if(squadHasPerk("Salesman"))
		mult *= 0.90f;
	if(squadHasPerk("Negotiator"))
		mult *= 0.92f;
	if(squadHasPerk("Bluff Master"))
		mult *= 0.94f;
	mult = max(0.35f, mult);
	return max(1, int(std::round(float(base_price) * mult)));
}

int SinglePlayerMode::barterSellPrice(int base_price) const {
	int barter = activeBarterSkill();
	float mult = clamp(1.0f + float(barter) * 0.004f, 1.0f, 1.80f);
	bool has_master_trader = false;
	const auto &soldiers = campaignState().soldiers;
	for(int i = 0; i < pcCount(); i++) {
		if(const PlayableCharacter *p = pcAt(i)) {
			auto it = soldiers.find(p->character().name());
			if(it != soldiers.end() && hasPerkName(it->second, "Master Trader")) {
				has_master_trader = true;
				break;
			}
		}
	}
	if(!has_master_trader) {
		if(const SoldierRPG *rpg = activeSoldierRPG(); rpg && hasPerkName(*rpg, "Master Trader"))
			has_master_trader = true;
	}
	if(has_master_trader)
		mult = min(2.0f, mult * 1.15f);
	if(squadHasPerk("Salesman"))
		mult *= 1.10f;
	if(squadHasPerk("Negotiator"))
		mult *= 1.08f;
	if(squadHasPerk("Bluff Master"))
		mult *= 1.06f;
	mult = min(2.0f, mult);
	return max(1, int(std::round(float(base_price) * mult)));
}

// Retail tool items carried in the inventory or the hands (Lockpicks +20, Expanded / Electronic
// MkII +40) and the equipped armour's skill effects (e.g. Power armour -10). Repair: the kit in
// the hand that is used (Super Tool Kit +30).
static int itemSkillBonus(const Actor *actor, const char *skill) {
	if(!actor)
		return 0;
	const auto &inv = actor->inventory();
	auto bonusOf = [&](const Item &item) {
		return item.type() == ItemType::other ?
				   static_cast<const OtherItemProto &>(item.proto()).skillBonus(skill) :
				   0;
	};
	if(string(skill) == "repair") {
		int hand = inv.findSkillToolHand("repair");
		return hand == -1 ? 0 : bonusOf(inv.handItem(hand));
	}
	int best = 0;
	for(int idx = 0; idx < inv.size(); idx++)
		if(inv[idx].count > 0)
			best = max(best, bonusOf(inv[idx].item));
	for(int hand = 0; hand < ActorInventory::num_hands; hand++)
		if(!inv.handEmpty(hand))
			best = max(best, bonusOf(inv.handItem(hand)));
	// (armour skill effects are applied to the skills by syncEquipmentEffects)
	return best;
}

static int itemBaseValue(const Item &item) {
	if(item.isDummy())
		return 0;
	// Retail ValueBase from tables.fods when available
	if(item.proto().value > 0)
		return item.proto().value;
	string id = toLower(item.id());
	string nm = toLower(item.name());
	auto has = [&](const char *tok) {
		return id.find(tok) != string::npos || nm.find(tok) != string::npos;
	};

	switch(item.type()) {
	case ItemType::armour:
		if(has("advanced_power") || (has("advanced") && has("power")))
			return 5500;
		if(has("power") || has("midwestern") || has("enviro"))
			return 4500;
		if(has("tesla"))
			return 3200;
		if(has("combat") || has("brotherhood") || has("bos"))
			return 1800;
		if(has("metal"))
			return 900;
		if(has("leather"))
			return 350;
		return 500;
	case ItemType::weapon:
		if(has("gauss"))
			return 3500;
		if(has("plasma") || has("pulse"))
			return 2800;
		if(has("vindicator") || has("bozar") || has("minigun") || has("browning") ||
		   has("rocket") || has("bazooka"))
			return 2600;
		if(has("laser") || has("sniper") || has("pancor") || has("jackhammer") || has("saw") ||
		   has("flamer"))
			return 1500;
		if(has("m16") || has("ak47") || has("fn_fal") || has("p90") || has("desert_eagle") ||
		   has("calico") || has("m14"))
			return 1100;
		if(has("hunting_rifle") || has("shotgun") || has("mp5") || has("uzi") || has("smg") ||
		   has("revolver") || has("magnum") || has("m1"))
			return 550;
		if(has("beretta") || has("9mm") || has("pistol") || has("zip") || has("pipe"))
			return 200;
		if(has("knife") || has("club") || has("spear") || has("crowbar") || has("shiv") ||
		   has("brass"))
			return 120;
		return 400;
	case ItemType::ammo:
		if(has("microfusion") || has("mf") || has("ec") || has("cell") || has("2mm") ||
		   has("rocket") || has("50cal") || has("shell"))
			return 35;
		if(has("762") || has("556") || has("303") || has("45") || has("12g") || has("shotgun"))
			return 15;
		if(has("9mm") || has("10mm") || has("22"))
			return 8;
		return 12;
	case ItemType::other:
		if(has("super_stim"))
			return 250;
		if(has("pulse_grenade") || has("plasma_grenade"))
			return 300;
		if(has("stealth_boy") || has("doctor") || has("geiger") || has("lockpick"))
			return 220;
		if(has("frag_grenade") || has("grenade") || has("mine") || has("dynamite") || has("c4"))
			return 150;
		if(has("buffout") || has("mentats") || has("psycho") || has("jet") || has("antidote"))
			return 140;
		if(has("rad_away") || has("radaway") || has("rad_x") || has("radx"))
			return 120;
		if(has("stimpak") || has("stim"))
			return 100;
		return 60;
	}
	return 50;
}

int SinglePlayerMode::itemBuyPrice(const Item &item) const {
	int base = itemBaseValue(item);
	if(base <= 0)
		return 0;
	int barter_price = barterBuyPrice(base);
	float karma_norm = clamp(float(campaignState().karma) / 1000.0f, -1.0f, 1.0f); // retail ±1000 reputation
	float karma_mult = 1.0f - karma_norm * 0.15f;
	return max(1, int(std::round(float(barter_price) * karma_mult)));
}

int SinglePlayerMode::itemSellPrice(const Item &item) const {
	int base = itemBaseValue(item);
	if(base <= 0)
		return 0;
	int sell_base = max(1, base / 2);
	int barter_price = barterSellPrice(sell_base);
	float karma_norm = clamp(float(campaignState().karma) / 1000.0f, -1.0f, 1.0f); // retail ±1000 reputation
	float karma_mult = 1.0f + karma_norm * 0.15f;
	int price = max(1, int(std::round(float(barter_price) * karma_mult)));
	int buy_price = itemBuyPrice(item);
	if(buy_price > 1 && price >= buy_price)
		price = buy_price - 1;
	return max(1, price);
}

// Retail rank is not stored: BOS.exe 0x56cae0 recomputes it from Charisma, missionscom,
// reputation and Brown Noser whenever it is shown (FINDINGS R3.2: setting XP / level had no
// effect). Reputation is per actor in retail; FreeFT keeps one campaign value (karma), which
// is the player character's. The leader (squad_roster[0]) is the player character.
int SinglePlayerMode::soldierRankIndex(const SoldierRPG &rpg) const {
	int brown_noser = perkRank(rpg, "Brown Noser");
	if(rpg.esh_rank >= 0)
		return retail::recruitRankIndex(rpg.esh_rank, rpg.missions_completed, brown_noser);
	return retail::playerRankIndex(rpg.cha, rpg.missions_completed, soldierReputation(rpg),
								   brown_noser);
}

Maybe<SoldierRPG> SinglePlayerMode::recruitPreviewRPG(const string &name) const {
	const auto &soldiers = campaignState().soldiers;
	if(auto it = soldiers.find(name); it != soldiers.end())
		return it->second;
	const RetailRecruit *rr = BunkerRoster::findRecruit(name);
	if(!rr)
		return none;
	SoldierRPG rpg = makeDefaultSoldierRPG(name);
	applyRetailRecruitStats(rpg, *rr);
	rpg.max_ap = float(retailDerivedStats(rpg).max_ap);
	rpg.ap = rpg.max_ap;
	return rpg;
}

int SinglePlayerMode::recruitPreviewPoints(const string &name) const {
	auto rpg = recruitPreviewRPG(name);
	if(!rpg)
		return 0;
	int items = 0;
	if(const RetailRecruit *rr = BunkerRoster::findRecruit(name); rr && !rr->armour.empty())
		if(ProtoIndex idx = TriggerVM::retailItemProto(rr->armour); idx.isValid())
			items += max(0, static_cast<const ItemProto &>(getProto(idx)).value);
	return retailActorPoints(rpg->race.empty() ? string("human") : rpg->race, rpg->xp, items);
}

int SinglePlayerMode::soldierReputation(const SoldierRPG &rpg) const {
	if(rpg.esh_rank >= 0) // recruits: no reputation change ever reaches them
		return 0;
	return clamp(campaignState().karma, -1000, 1000);
}

string SinglePlayerMode::brotherhoodRank() const {
	return retail::rankName(brotherhoodRankIndex());
}

int SinglePlayerMode::brotherhoodRankIndex() const {
	const auto &state = campaignState();
	string leader_name = !state.squad_roster.empty() ? state.squad_roster[0] : string("Rex");
	auto it = state.soldiers.find(leader_name);
	if(it != state.soldiers.end())
		return soldierRankIndex(it->second);
	return brotherhoodRankIndexForName(state.rank);
}

vector<string> SinglePlayerMode::unlockedQuartermasterItems() const {
	vector<string> items;
	static const string kPrefix = "qm_unlock_";
	for(const auto &kv : campaignState().global_vars) {
		if(kv.second != 0 && kv.first.size() > kPrefix.size() &&
		   kv.first.compare(0, kPrefix.size(), kPrefix) == 0) {
			items.push_back(kv.first.substr(kPrefix.size()));
		}
	}
	return items;
}

string SinglePlayerMode::consumePendingGuiOpen() {
	int code = scriptVar("pending_gui_open", 0);
	if(code == 0)
		return "";
	setScriptVar("pending_gui_open", 0);
	setScriptVar("pending_gui_open_worldmap", 0);
	setScriptVar("pending_gui_open_barter", 0);
	setScriptVar("pending_gui_open_recruit", 0);
	setScriptVar("pending_gui_open_briefing", 0);
	switch(code) {
	case 1:
		return "worldmap";
	case 2:
		return "barter";
	case 3:
		return "recruit";
	case 4:
		return "briefing";
	default:
		return "";
	}
}

bool SinglePlayerMode::vehicleWorldPos(float3 &out) const {
	if(m_vehicle.active) {
		out = m_vehicle.pos;
		return true;
	}
	if(const Trigger *vz = m_parked_vehicle_zone ? m_world.refEntity<Trigger>(m_parked_vehicle_zone) : nullptr;
	   vz && vz->isActive()) {
		out = vz->boundingBox().center();
		return true;
	}
	if(m_vehicle_initialized && m_vehicle.hp > 0) {
		out = m_vehicle.pos;
		return true;
	}
	return false;
}

bool SinglePlayerMode::vehicleZonePos(EntityRef zone, float3 &out) const {
	if(!zone)
		return vehicleWorldPos(out);
	const Trigger *vz = m_world.refEntity<Trigger>(zone);
	if(!vz || !vz->isActive() || vz->classId() != TriggerClassId::vehicle_zone)
		return false;
	out = vz->boundingBox().center();
	return true;
}

bool SinglePlayerMode::vehicleAt(const float3 &pos, float radius, EntityRef &zone,
								 float3 &center) const {
	float3 vpos;
	if(m_vehicle.active && vehicleWorldPos(vpos) && distance(pos.xz(), vpos.xz()) < radius) {
		zone = {};
		center = vpos;
		return true;
	}
	float best = radius;
	bool found = false;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Trigger *tr = m_world.refEntity<Trigger>(n);
		if(!tr || !tr->isActive() || tr->classId() != TriggerClassId::vehicle_zone)
			continue;
		float3 c = tr->boundingBox().center();
		if(float d = distance(pos.xz(), c.xz()); d < best) {
			best = d;
			zone = tr->ref() == m_parked_vehicle_zone ? EntityRef() : tr->ref();
			center = c;
			found = true;
		}
	}
	return found;
}

bool SinglePlayerMode::vehicleNeedsRepair() const {
	float3 pos;
	if(!vehicleWorldPos(pos) || m_vehicle.type.empty() || m_vehicle.max_hp <= 0)
		return false;
	return m_vehicle.hp > 0 && m_vehicle.hp < m_vehicle.max_hp;
}

// Retail Vehicle::Repair (BOS.exe 0x58b4c0, Vehicle vtable +0x3d0), used with the Repair skill
// on a targeted vehicle:
// - HP at max (and no part missing) -> log_repairDoesntNeed;
// - no repair item in hand -> log_repairRequiresItem;
// - Repair skill roll (0x60fd60, no difficulty); the item then loses a use (SkillConsumable
//   vfunc 0x6c8, destroyed at 0 uses), success or not;
// - failure -> log_repairFail;
// - success: Vehicle vfunc 0x5c4 (0x58e7b0) adds clamp(draw(2a, 3.5a), 2a, 3.5a) + 1 HP,
//   a = skill*35/100, with the heal draw 0x708580; "fully repaired" when that reaches max HP
//   (no XP), else "repaired for N" and clamp(N, 15, 150) XP.
// Vehicles whose "Requires Repair Object" flag is set (the mission 19 tank) need a specific
// item; FreeFT's map vehicles carry no such flag.
string SinglePlayerMode::repairVehicle(Actor *user, EntityRef zone) {
	SoldierRPG *rpg = user ? soldierRPGForEntity(user->ref()) : nullptr;
	if(!rpg || user->isDead())
		return "";
	// A parked vehicle other than the squad's keeps its HP in its vehicle_zone
	string pool_type;
	Trigger *pool_zone = zone ? m_world.refEntity<Trigger>(zone) : nullptr;
	if(pool_zone && !pool_zone->tag().empty())
		if(string t = canonicalVehicleType(pool_zone->tag()); t != "None (On Foot)")
			pool_type = t;
	int pool_hp = 0, pool_max = 0, seats = 0;
	bool requires_repair = pool_type.empty() ? m_vehicle_requires_repair : false;
	if(!pool_type.empty()) {
		vehicleStatsForType(pool_type, pool_max, seats);
		// The parked vehicle's own hit points (.mis "Current Attributes", e.g. the mission19
		// tank 60/500, or what it had when it was left)
		if(pool_zone->vehicleMaxHP() > 0)
			pool_max = pool_zone->vehicleMaxHP();
		pool_hp = pool_zone->vehicleHP() >= 0 ? min(pool_zone->vehicleHP(), pool_max) : pool_max;
		requires_repair = pool_zone->requiresRepair();
	}
	string name = combat_text::actorName(user);
	string thing = !pool_type.empty()	? pool_type :
				   m_vehicle.type.empty() ? string("Vehicle") :
											m_vehicle.type;
	auto line = [&](const char *key, const char *fallback, int amount = 0) {
		string text = locale::get(key, fallback);
		auto sub = [&](const string &tag, const string &val) {
			for(size_t pos; (pos = text.find(tag)) != string::npos;)
				text.replace(pos, tag.size(), val);
		};
		sub("<user>", name);
		sub("<thing>", thing);
		sub("<amount>", std::to_string(amount));
		return text;
	};
	if(!chargeSkillAP(*rpg, int(SkillId::repair)))
		return "";
	if((pool_type.empty() ? !vehicleNeedsRepair() : pool_hp >= pool_max) && !requires_repair)
		return line("log_repairDoesntNeed", "<thing> does not need repairing.");
	// Skill with the hand kit's effect (Super Tool Kit +30)
	int skill = rpg->skills[int(SkillId::repair)] + itemSkillBonus(user, "repair");
	if(!useToolCharge(user, *rpg, "repair"))
		return line("log_repairRequiresItem", "<user> requires a repair item.");
	bool success = retail::skillRollSucceeds(skill, std::rand() % 100 + 1);
	if(!success)
		return line("log_repairFail", "<user> failed to repair that.");
	int lo, hi;
	retail::vehicleRepairRange(skill, lo, hi);
	auto rand01 = [] { return float((std::rand() & 0x7fff) + 1) * (1.0f / 32768.0f); };
	int amount = retail::healRoll(lo, hi, 1, rand01(), rand01()) + 1;
	// 0x58b926: a successful repair clears "Requires Repair Object"
	if(!pool_type.empty()) {
		pool_zone->setRequiresRepair(false);
		pool_hp = min(pool_max, pool_hp + amount);
		pool_zone->setVehicleHP(pool_hp, pool_max);
		if(pool_hp >= pool_max)
			return line("log_repairFull", "<thing> was fully repaired.");
		awardXP(retailSkillXP(amount), "Repair", user->ref());
		return line("log_repair", "<thing> was repaired for <amount> points of damage.", amount);
	}
	m_vehicle_requires_repair = false;
	m_vehicle.hp = min(m_vehicle.max_hp, m_vehicle.hp + amount);
	if(canonicalVehicleType(campaignState().vehicle) == canonicalVehicleType(m_vehicle.type))
		campaignState().vehicle_hp = m_vehicle.hp;
	syncVehicleInstanceFromState();
	if(m_vehicle.hp >= m_vehicle.max_hp)
		return line("log_repairFull", "<thing> was fully repaired.");
	awardXP(retailSkillXP(amount), "Repair", user->ref());
	return line("log_repair", "<thing> was repaired for <amount> points of damage.", amount);
}

// Retail item Repair (BOS.exe 0x5c2730, the +0x3d0 skill-use slot of every item class):
// - not Broken (vfunc 0x1b0 = byte +0x18a) -> log_repairDoesntNeed;
// - Repair skill roll (0x60fd60 with the raw skill, no difficulty, no tool kit needed or used);
// - failure -> log_repairFail;
// - success: vfunc 0x1b4 clears Broken, log_repair; clamp(15, 15, 150) = 15 XP only while the
//   item's "xpflag" (byte +0x189) is clear, and the flag is then set: an item gives repair XP
//   once. Retail bug U3: <amount> (formatter 0x62e0e0: result+8 = -1, so result+0x18 = the
//   XP) was the XP given, so a second repair said "repaired for 0 points of damage"; fixed:
//   <amount> is the repair amount itself (15, the value the XP clamp is fed) on every repair.
//   Retail bug S12 (the xpflag read the other way round here than at the Lockpick / Science /
//   disarm sites): this site's reading, "XP given", is the intended one; those sites now read
//   it the same way (S9, S10).
// `store` puts the repaired item back where it came from (hand, pack or the ground).
string SinglePlayerMode::repairItemWith(Actor *user, const Item &item,
										const std::function<bool(const Item &)> &store) {
	SoldierRPG *rpg = user ? soldierRPGForEntity(user->ref()) : nullptr;
	if(!rpg || user->isDead() || item.isDummy())
		return "";
	int xp = 0;
	const int amount = 15; // the item repair amount (0x5c2730 feeds 15 to the XP clamp)
	auto line = [&](const char *key, const char *fallback) {
		string text = locale::get(key, fallback);
		auto sub = [&](const string &tag, const string &val) {
			for(size_t pos; (pos = text.find(tag)) != string::npos;)
				text.replace(pos, tag.size(), val);
		};
		sub("<user>", combat_text::actorName(user));
		sub("<thing>", item.name());
		sub("<amount>", toString(amount));
		return text;
	};
	if(!chargeSkillAP(*rpg, int(SkillId::repair)))
		return "";
	if(!item.isBroken())
		return line("log_repairDoesntNeed", "<thing> does not need repairing.");
	if(!retail::skillRollSucceeds(rpg->skills[int(SkillId::repair)], std::rand() % 100 + 1))
		return line("log_repairFail", "<user> failed to repair that.");
	Item fixed = item;
	fixed.setBroken(false);
	if(!item.xpFlag()) {
		xp = retailSkillXP(amount);
		fixed.setXpFlag(true);
	}
	if(!store(fixed))
		return "";
	if(xp > 0)
		awardXP(xp, "Repair", user->ref());
	return line("log_repair", "<thing> was repaired for <amount> points of damage.");
}

string SinglePlayerMode::repairItem(Actor *user, const Item &item) {
	if(!user)
		return "";
	return repairItemWith(user, item, [&](const Item &fixed) {
		auto &inv = const_cast<ActorInventory &>(user->inventory());
		for(int hand = 0; hand < ActorInventory::num_hands; hand++)
			if(!inv.handEmpty(hand) && inv.handItem(hand) == item) {
				inv.replaceHandItem(hand, fixed);
				return true;
			}
		int id = inv.find(item);
		if(id == -1)
			return false;
		inv.remove(id, 1);
		inv.add(fixed, 1);
		return true;
	});
}

// The Repair skill aimed at an item on the ground (the item's own 0x5c2730, as for one carried).
// A stack of several is split: the repaired one stays on the ground next to the rest.
string SinglePlayerMode::repairGroundItem(Actor *user, EntityRef item_ref) {
	auto *entity = m_world.refEntity<ItemEntity>(item_ref);
	if(!user || !entity)
		return "";
	Item item = entity->item();
	return repairItemWith(user, item, [&](const Item &fixed) {
		auto *ground = m_world.refEntity<ItemEntity>(item_ref);
		if(!ground)
			return false;
		if(ground->count() <= 1) {
			ground->item() = fixed;
			return true;
		}
		ground->setCount(ground->count() - 1);
		m_world.addNewEntity<ItemEntity>(ground->pos(), fixed, 1);
		return true;
	});
}

string SinglePlayerMode::canonicalVehicleType(const string &name) {
	string lo = toLower(name);
	if(lo.empty() || lo.find("none") != string::npos || lo.find("foot") != string::npos)
		return "None (On Foot)";
	return VehicleSpec::canonicalType(name);
}

void SinglePlayerMode::vehicleStatsForType(const string &name, int &out_max_hp, int &out_seats) {
	const VehicleSpec &spec = VehicleSpec::forType(canonicalVehicleType(name));
	out_max_hp = spec.max_hp;
	out_seats = spec.seat_capacity;
}

bool SinglePlayerMode::storeInVehicleTrunk(int inv_idx) {
	if(!m_pc)
		return false;
	Actor *pc_actor = m_world.refEntity<Actor>(m_pc->entityRef());
	if(!pc_actor || pc_actor->isDead())
		return false;
	ActorInventory &pc_inv = const_cast<ActorInventory &>(pc_actor->inventory());
	if(!pc_inv.isValidId(inv_idx))
		return false;
	const auto &entry = pc_inv[inv_idx];
	if(entry.item.isDummy() || entry.count <= 0)
		return false;
	string item_id = entry.item.id();
	if(item_id.empty())
		return false;
	auto &state = campaignState();
	auto &trunk = state.vehicle_trunk;
	syncVehicleTrunkFromCampaign();
	float item_weight = max(0.0f, entry.item.weight());
	if(!m_vehicle_inst.addTrunkItem(item_id, 1, item_weight)) {
		pushToast("Vehicle trunk is full (" +
				  std::to_string(int(std::round(m_vehicle_inst.trunkWeight()))) + "/" +
				  std::to_string(int(std::round(m_vehicle_inst.trunkCapacity()))) + " lbs)!");
		return false;
	}
	string label = entry.item.name().empty() ? item_id : entry.item.name();
	pc_inv.remove(inv_idx, 1);
	trunk.push_back(item_id);
	pushToast("Stored " + label + " in vehicle trunk.");
	return true;
}

bool SinglePlayerMode::takeFromVehicleTrunk(int trunk_idx) {
	if(!m_pc)
		return false;
	Actor *pc_actor = m_world.refEntity<Actor>(m_pc->entityRef());
	if(!pc_actor || pc_actor->isDead())
		return false;
	auto &trunk = campaignState().vehicle_trunk;
	if(trunk_idx < 0 || trunk_idx >= (int)trunk.size())
		return false;
	const string item_id = trunk[trunk_idx];
	ProtoIndex proto = findProto(item_id, ProtoId::other);
	if(!proto.isValid())
		proto = findProto(item_id, ProtoId::weapon);
	if(!proto.isValid())
		proto = findProto(item_id, ProtoId::armour);
	if(!proto.isValid())
		proto = findProto(item_id, ProtoId::ammo);
	if(!proto.isValid()) {
		pushToast("Unknown item in vehicle trunk: " + item_id);
		return false;
	}
	Item item(proto);
	ActorInventory &pc_inv = const_cast<ActorInventory &>(pc_actor->inventory());
	if(pc_inv.add(item, 1) == -1) {
		pushToast("Inventory full! Cannot take item from trunk.");
		return false;
	}
	string label = item.name().empty() ? item_id : item.name();
	syncVehicleTrunkFromCampaign();
	for(int i = 0; i < (int)m_vehicle_inst.trunk.size(); i++) {
		if(m_vehicle_inst.trunk[i].proto_id == item_id) {
			string removed_id;
			m_vehicle_inst.removeTrunkItem(i, 1, removed_id);
			break;
		}
	}
	trunk.erase(trunk.begin() + trunk_idx);
	pushToast("Took " + label + " from vehicle trunk.");
	return true;
}

void addCampaignClockMs(CampaignState &state, i64 calendar_ms) {
	if(calendar_ms <= 0)
		return;
	i64 ms = i64(state.campaign_ms) + calendar_ms;
	state.campaign_ms = int(ms % 60000);
	i64 minutes = i64(state.campaign_minutes) + ms / 60000;
	state.campaign_minutes = int(minutes % 60);
	i64 hours = i64(state.campaign_hours) + minutes / 60;
	state.campaign_hours = int(hours % 24);
	state.campaign_days += int(hours / 24);
}

void SinglePlayerMode::advanceMissionClockRaw(i64 raw) {
	addCampaignClockMs(campaignState(), raw * retail_clock_calendar_scale);
}

void SinglePlayerMode::advanceMissionClockTurnPass(int groups) {
	// BOS.exe 0x5074ee / 0x507820: one add per turn pass, whatever groups were skipped
	advanceMissionClockRaw(retailTurnPassClockRaw(groups));
}

void SinglePlayerMode::advanceCampaignMinutes(int minutes) {
	if(minutes <= 0)
		return;
	auto &state = campaignState();
	state.campaign_minutes += minutes;
	int hours = state.campaign_minutes / 60;
	state.campaign_minutes %= 60;
	if(hours > 0) {
		state.campaign_hours += hours;
		while(state.campaign_hours >= 24) {
			state.campaign_hours -= 24;
			state.campaign_days++;
		}
	}
	advanceSquadGameTime(minutes * 60.0);
}

void SinglePlayerMode::worldMapEntered() {
	// BOS.exe 0x6b56ac: the clock widget's constructor adds one 20-minute step (FINDINGS R3.3:
	// 06:51 save -> 07:11 on load)
	advanceCampaignMinutes(retail_wm_minutes_per_frame);
}

void SinglePlayerMode::beginWorldMapTravel(const string &from_map, const string &to_map,
										   float leg_px) {
	m_wm_leg_px = max(0.0f, leg_px);
	m_wm_travelled_px = 0.0f;
	m_wm_frame_accum = 0.0f;
	m_wm_from_map = from_map;
	m_wm_to_map = to_map;
	const retail::Location *from = retail::findLocationByMap(from_map);
	const retail::Location *to = retail::findLocationByMap(to_map);
	m_wm_from_radius = from ? float(from->radius) : 0.0f;
	m_wm_to_radius = to ? float(to->radius) : 0.0f;
	auto from_px = worldMapLocationPx(from_map), to_px = worldMapLocationPx(to_map);
	m_wm_has_pos = from_px && to_px;
	if(m_wm_has_pos) {
		m_wm_pos = *from_px;
		m_wm_target = *to_px;
		m_wm_leg_px = distance(m_wm_pos, m_wm_target);
	}
}

void SinglePlayerMode::beginWorldMapTravelPx(float2 from_px, float2 to_px, const string &from_map,
											 const string &to_map) {
	beginWorldMapTravel(from_map, to_map, distance(from_px, to_px));
	m_wm_has_pos = true;
	m_wm_pos = from_px;
	m_wm_target = to_px;
	m_wm_leg_px = distance(from_px, to_px);
}

Maybe<float2> SinglePlayerMode::worldMapLocationPx(const string &map) {
	const retail::Location *loc = retail::findLocationByMap(map);
	if(loc && loc->loc_x >= 0)
		return float2(loc->loc_x, loc->loc_y);
	const auto &markers = campaignState().special_markers;
	auto it = markers.find(toLower(loc ? string(loc->map_file) : map));
	if(it != markers.end())
		return float2(it->second);
	return none;
}

Maybe<float2> SinglePlayerMode::worldMapSquadPx(const string &cur_map) {
	if(auto pos = worldMapLocationPx(cur_map))
		return pos;
	const auto &state = campaignState();
	if(state.world_map_return_x >= 0.0f && state.world_map_return_y >= 0.0f)
		return float2(state.world_map_return_x, state.world_map_return_y);
	return none;
}

string SinglePlayerMode::resolveMapFile(const string &map) {
	if(map.empty())
		return {};
	std::error_code ec;
	if(std::filesystem::is_regular_file("data/maps/" + map, ec))
		return map;
	string lo = toLower(map);
	for(const auto &entry : std::filesystem::directory_iterator("data/maps", ec)) {
		string name = entry.path().filename().string();
		if(toLower(name) == lo && entry.is_regular_file(ec))
			return name;
	}
	return {};
}

// Fired specials' markers (FINDINGS R7.1): radius of the special (Z 20, T 25)
template <class Func> static void forEachSpecialMarker(const CampaignState &state, Func func) {
	for(const auto &[map, pos] : state.special_markers)
		if(const auto *loc = retail::findLocationByMap(map))
			func(*loc, float2(pos));
}

// Markers that block encounter rolls (0x6bad00): every record of the campaign's mission list
// (+0x1c9), whatever its State: the 27 core / bunker locations (Covered ones too; the loop has
// no State test, and save.cam's first block lists all 27) and the fired specials
static bool nearWorldMapMarker(const CampaignState &state, float2 pos, const string &from,
							   const string &to) {
	for(int i = 0; i < retail::g_location_count; i++) {
		const auto &loc = retail::g_locations[i];
		if(loc.loc_x < 0 || loc.kind != retail::LocationKind::core)
			continue;
		if(int(distance(pos, float2(loc.loc_x, loc.loc_y))) < loc.radius + 5)
			return true;
	}
	// A fired special's marker is in the same marker list (0x6bcc72 -> +0x1c9)
	bool near = false;
	forEachSpecialMarker(state, [&](const retail::Location &loc, float2 mpos) {
		near |= int(distance(pos, mpos)) < loc.radius + 5;
	});
	return near;
}

SinglePlayerMode::WorldMapTravel SinglePlayerMode::worldMapTravelAdvance(double real_seconds) {
	WorldMapTravel out;
	auto &state = campaignState();
	bool pathfinder = false, explorer = false;
	int best_outdoorsman = 0;
	for(const auto &name : state.squad_roster) {
		auto it = state.soldiers.find(name);
		if(it == state.soldiers.end() || it->second.kia)
			continue;
		pathfinder |= perkRank(it->second, "Pathfinder") > 0; // [wm+0x21]
		explorer |= perkRank(it->second, "Explorer") > 0;	  // [wm+0x22]
		// [wm+0x1c]: the highest Outdoorsman in the squad (0x6a35c6)
		best_outdoorsman = max(best_outdoorsman, it->second.skills[(int)SkillId::outdoorsman]);
	}
	float v = retailWorldMapVehicleSpeed(state.vehicle);
	const auto &wdata = RetailWorldData::instance();

	// FreeFT replays retail frames at a nominal rate: each frame moves dt * 30 * S px with
	// dt = 1 / fps (0x6ba7f1: dt is capped at 0.1 s), adds 20 minutes (0x6b5a00) and rolls
	// the encounters (0x6bad60)
	const float frame_dt = 1.0f / retail_wm_nominal_fps;
	m_wm_frame_accum += float(max(0.0, real_seconds)) * retail_wm_nominal_fps;
	while(m_wm_frame_accum >= 1.0f && !out.arrived && !out.stopped) {
		m_wm_frame_accum -= 1.0f;
		float s = retailWorldMapSpeedFactor(v, pathfinder, m_wm_terrain);
		float step = frame_dt * 30.0f * s;
		float2 dir = m_wm_has_pos ? m_wm_target - m_wm_pos : float2(1.0f, 0.0f);
		float dist = m_wm_has_pos ? length(dir) : m_wm_leg_px - m_wm_travelled_px;
		advanceCampaignMinutes(retail_wm_minutes_per_frame);
		if(dist <= step) {
			// 0x6baa7a: arrived when both axes are within one step
			if(m_wm_has_pos)
				m_wm_pos = m_wm_target;
			m_wm_travelled_px = m_wm_leg_px;
			out.arrived = true;
			break;
		}
		float2 next_pos = m_wm_has_pos ? m_wm_pos + dir * (step / dist) : m_wm_pos;
		if(m_wm_has_pos && wdata.hasCells() && !wdata.cell(next_pos)) {
			out.stopped = true; // off the campaign grid (0x6ba931)
			break;
		}

		WorldMapEncounter enc = worldMapEncounterRoll(next_pos, s, explorer, best_outdoorsman);

		// 0x6ba987: T comes from the terrain map at the new position; below 0.05 the move is
		// refused, T resets to 1 and the squad stops (0x6ba9e7)
		float t = m_wm_has_pos ? wdata.terrain(next_pos) : 1.0f;
		if(t < retail_wm_impassable_terrain) {
			m_wm_terrain = 1.0f;
			out.stopped = true;
		} else {
			m_wm_terrain = t;
			m_wm_pos = next_pos;
			m_wm_travelled_px += step;
		}
		if(enc.fired) {
			out.enc = std::move(enc);
			m_wm_frame_accum = 0.0f;
			break;
		}
	}
	out.progress = m_wm_leg_px > 0.0f ? clamp(m_wm_travelled_px / m_wm_leg_px, 0.0f, 1.0f) : 1.0f;
	return out;
}

SinglePlayerMode::WorldMapEncounter
SinglePlayerMode::worldMapEncounterRoll(float2 pos, float speed, bool explorer,
										int best_outdoorsman) {
	WorldMapEncounter out;
	auto &state = campaignState();
	auto rand15 = [] { return std::rand() & 0x7fff; };
	auto rand01 = [&] { return float(rand15()) * (1.0f / 32768.0f); };
	string from_map = m_wm_from_map, to_map = m_wm_to_map;

	// 0x6bad00: no rolls within a location's radius + 5 px
	if(m_wm_has_pos) {
		if(nearWorldMapMarker(state, pos, from_map, to_map))
			return out;
	} else if(m_wm_travelled_px <= m_wm_from_radius + 5.0f ||
			  m_wm_leg_px - m_wm_travelled_px <= m_wm_to_radius + 5.0f)
		return out;

	const RetailWorldCell *cell = m_wm_has_pos ? RetailWorldData::instance().cell(pos) : nullptr;

	// Special encounters first (0x6bae15): the cell's special weights, specials already used
	// (onceOnly, removed from the list by 0x6a6380) skipped
	vector<const retail::Location *> specials;
	for(int i = 0; i < retail::g_location_count; i++)
		if(retail::g_locations[i].kind != retail::LocationKind::core)
			specials.push_back(&retail::g_locations[i]);
	auto specialSeen = [&](const retail::Location &loc) {
		for(const auto &s : state.seen_special_encounters)
			if(toLower(s) == toLower(string(loc.map_file)) || s == loc.name)
				return true;
		return false;
	};
	if(cell && !cell->specials.empty()) {
		vector<Pair<int>> weights;
		for(auto &[idx, w] : cell->specials)
			if(idx < (int)specials.size() && !specialSeen(*specials[idx]))
				weights.emplace_back(idx, w);
		int pick = retailSpecialRoll(weights, rand15(), speed, explorer);
		if(pick >= 0) {
			const retail::Location &loc = *specials[pick];
			// 0x6bac80: a onceOnly special does not fire within (marker radius + its radius +
			// 10) of a marker; then nothing else is rolled this frame
			for(int i = 0; i < retail::g_location_count; i++) {
				const auto &m = retail::g_locations[i];
				if(m.loc_x >= 0 &&
				   int(distance(pos, float2(m.loc_x, m.loc_y))) < m.radius + loc.radius + 10)
					return out;
			}
			bool blocked = false;
			forEachSpecialMarker(state, [&](const retail::Location &m, float2 mpos) {
				blocked |= int(distance(pos, mpos)) < m.radius + loc.radius + 10;
			});
			if(blocked)
				return out;
			// Converted maps keep the retail case (MissionZ03.xml)
			string map = resolveMapFile(loc.map_file);
			if(map.empty())
				return out;
			// 0x6bcc72 / 0x6a6380 (FINDINGS R7.1): the special leaves the special list for
			// good and gets a marker at the squad's position, truncated to int; the squad
			// stays there on the world map
			state.seen_special_encounters.push_back(loc.map_file);
			state.special_markers[toLower(string(loc.map_file))] = int2(int(pos.x), int(pos.y));
			state.world_map_return_x = pos.x;
			state.world_map_return_y = pos.y;
			out.fired = true;
			out.special = true;
			out.map = map;
			out.label = loc.name[0] ? string(loc.name) : map;
			out.ask = false; // specials are entered without the Outdoorsman prompt (0x6bcbe9)
			return out;
		}
	}

	// Random forces (0x6bb0b1): weights of the enabled forces of the cell (W = 50 everywhere
	// when the converted cells are missing)
	vector<Pair<int>> fweights;
	if(cell) {
		fweights = cell->forces;
	} else if(!RetailWorldData::instance().hasCells()) {
		for(int i = 0; i < retail::g_force_count; i++)
			fweights.emplace_back(i, 50);
	}
	auto enabled = [&](int idx) {
		return idx >= 0 && idx < retail::g_force_count &&
			   retail::forceEnabled(retail::g_forces[idx], state.random_force_enabled);
	};
	int sum_w = 0, max_w = 0;
	for(auto &[idx, w] : fweights)
		if(enabled(idx)) {
			sum_w += w;
			max_w = max(max_w, w);
		}
	vector<const retail::Force *> forces;
	for(int k = 0; k < 5; k++) {
		float chance =
			forces.empty() ? retailEncounterChancePerFrame(speed, max_w) : retailExtraForceChance(sum_w);
		if(rand01() < chance) {
			int idx = retailForcePick(fweights, rand15(), enabled);
			if(idx >= 0)
				forces.push_back(&retail::g_forces[idx]);
		}
		if(forces.empty())
			return out;
	}

	// Landscape map from the cell's landscape weights (0x6bab20)
	string map;
	if(cell) {
		int li = retailLandscapePick(cell->landscapes, retail::g_landscape_count, rand15());
		if(li >= 0 && li < retail::g_landscape_count)
			map = retail::g_landscapes[li];
	} else {
		map = retail::pickLandscape(std::rand());
	}
	map = resolveMapFile(map);
	if(map.empty())
		return out;
	bool all_good = true;
	string names, label;
	for(const auto *f : forces) {
		all_good &= string(f->align) == "good";
		names += (names.empty() ? "" : ";") + string(f->name);
		string display = locale::get(f->name, f->name);
		if(label.find(display) == string::npos)
			label += (label.empty() ? "" : string(locale::get("encounter_forceSeperator", " and "))) +
					 display;
	}
	state.pending_encounter_force = names;
	// The squad stays where it met the encounter (world map after leaving it)
	if(m_wm_has_pos) {
		state.world_map_return_x = pos.x;
		state.world_map_return_y = pos.y;
	}
	out.fired = true;
	out.map = map;
	out.label = label;
	out.ask = retailEncounterAsks(rand15(), best_outdoorsman, all_good);
	return out;
}

int SinglePlayerMode::stealDifficulty(const Actor &thief, const SoldierRPG &trpg,
									 bool thief_sneaking, const Actor &victim,
									 const SoldierRPG *vrpg, bool victim_out, const Item &item,
									 int stack_count) {
	RetailStealParams p;
	if(vrpg) {
		p.victim_per = vrpg->per;
		p.victim_steal = vrpg->skills[(int)SkillId::steal];
	} else {
		int per = 5, steal = 0;
		if(victim.retailNpcPerception(per))
			p.victim_per = per;
		if(victim.retailNpcSkill((int)SkillId::steal, steal))
			p.victim_steal = steal;
	}
	p.pickpocket = hasPerkName(trpg, "Pickpocket");
	p.stack_count = stack_count;
	p.stack_weight = item.weight() * float(stack_count);
	// thief -> victim against the victim's facing (+0x8e); >= 90 degrees: it faces the thief
	float3 to_victim = victim.boundingBox().center() - thief.boundingBox().center();
	float2 to_xz(to_victim.x, to_victim.z);
	if(length(to_xz) > 0.001f) {
		float2 fwd = victim.dir();
		float c = clamp(dot(fwd, to_xz / length(to_xz)) / max(length(fwd), 0.001f), -1.0f, 1.0f);
		p.facing_angle = std::acos(c) * 180.0f / 3.14159265f;
	}
	p.thief_sneaking = thief_sneaking;
	p.victim_out = victim_out;
	// vfunc 0x380: the Fall / Fallen / Getup animations (FreeFT: the get-hit fall order)
	p.victim_knocked_down = victim.currentOrder() == OrderTypeId::get_hit;
	return retailStealDifficulty(p);
}

bool SinglePlayerMode::stealVictimOut(const Actor &victim, const SoldierRPG *vrpg) {
	// 0x559cf3 / 0x559d47: the victim's BaseAI is asleep / unaware (vfunc 0x29c -> BaseAI
	// +0x1db, set in the map data and cleared when the unit wakes) or it is knocked out (0x450)
	if(vrpg && vrpg->unconscious)
		return true;
	if(const auto *brain = dynamic_cast<const ActorBrain *>(victim.AI()))
		return brain->isSleeping();
	return false;
}

string SinglePlayerMode::stealItem(Actor *thief, Actor *victim, int inv_idx, int count,
								   bool plant, bool &caught) {
	caught = false;
	SoldierRPG *rpg = thief ? soldierRPGForEntity(thief->ref()) : nullptr;
	// 0x55998c: the thief must be alive (0x55999f) and not climbing. Retail bug I2: retail
	// refused the climber in 0x559920 after the dispatcher (0x570400) had paid the steal AP, so
	// the AP were lost; fixed: refuse before charging (like the other skills' checks)
	if(!rpg || !victim || thief->isDead() || rpg->unconscious || victim->isDead() ||
	   victim->isDying() || thief->isClimbing())
		return "";
	auto &src = const_cast<ActorInventory &>((plant ? thief : victim)->inventory());
	auto &dst = const_cast<ActorInventory &>((plant ? victim : thief)->inventory());
	// A stack no longer there: retail pays the AP and rolls anyway; the failed remove gave the
	// thief 15 XP (0x55a4f4 -> 0x55a60b, retail bug S11; fixed: no XP)
	bool stale = !src.isValidId(inv_idx) || src[inv_idx].item.isDummy() || src[inv_idx].count <= 0;
	if(stale && inv_idx < 0)
		return "";
	// 0x5753c5: the "steal" ActionTypes AP, paid before every move
	if(!chargeSkillAP(*rpg, int(SkillId::steal)))
		return "";
	Item item = stale ? Item() : src[inv_idx].item;
	count = stale ? 0 : clamp(count, 1, src[inv_idx].count);
	SoldierRPG *vrpg = soldierRPGForEntity(victim->ref());
	int difficulty = stealDifficulty(*thief, *rpg, rpg->sneaking, *victim, vrpg,
									 stealVictimOut(*victim, vrpg), item,
									 stale ? 0 : src[inv_idx].count);
	string thief_name = combat_text::actorName(thief);
	auto line = [&](const char *key, const char *fallback) {
		string text = locale::get(key, fallback);
		for(size_t pos; (pos = text.find("<user>")) != string::npos;)
			text.replace(pos, 6, thief_name);
		return text;
	};
	// 0x559e18: a unit of the thief's own player (a squad member) is never caught
	bool same_player = isValidIndex(findPC(victim->ref()));
	int roll = (std::rand() & 0x7fff) % 100;
	if(!same_player && !retailStealSucceeds(rpg->skills[(int)SkillId::steal], difficulty, roll)) {
		caught = true;
		// 0x559e90: a sneaking thief is revealed
		if(rpg->sneaking) {
			rpg->sneaking = false;
			pushToast(line("log_sneakRevealed", "<user> has been detected."));
		}
		// 0x559f1f: Bluff Master talks the thief out of it with a charisma roll
		bool bluffed = hasPerkName(*rpg, "Bluff Master") &&
					   retailBluffMasterRoll(rpg->cha, std::rand() & 0x7fff);
		if(!bluffed) {
			// 0x559fe6: the caughtThief AI event at the victim
			if(auto *brain = dynamic_cast<ActorBrain *>(victim->AI()))
				brain->raiseEvent(AIEvent::caught_thief, thief->ref());
			// 0x55a29e -> 0x502200(thief, victim, 5): the victim team's alignment towards the
			// squad's team drops (human thief, AI victim)
			const auto &rel = m_world.factions();
			if(rel.isValid()) {
				Maybe<int> team = victim->retailTeam() >= 0 ? Maybe<int>(victim->retailTeam()) :
															  rel.teamOf(victim->factionId());
				if(team && *team != rel.squadTeam())
					m_world.setTeamAlignment(
						*team, rel.squadTeam(),
						retailStealCaughtAlignment(rel.alignmentTowards(*team, rel.squadTeam())),
						true);
			} else if(victim->factionId() < 0 && victim->factionId() != neutral_faction_id) {
				victim->setFactionId(1); // legacy maps: the victim turns hostile
				victim->attachAI<ActorBrain>(&m_world);
			}
		}
		return line("log_stealCaught", "<user> was caught stealing.");
	}
	if(stale) // retail bug S11: retail gave 15 XP here; fixed: no XP
		return "";
	// 0x55a442..0x55a5eb: take the stack from the source, give it to the target; if the target
	// cannot take it, it goes back to the source
	src.remove(inv_idx, count);
	if(dst.add(item, count) == -1) {
		src.add(item, count);
		return "Inventory full.";
	}
	if(!same_player) // retail bug S11: retail gave no XP for a successful steal; fixed
		awardXP(retail_steal_xp, nullptr, thief->ref());
	thief->replicate();
	victim->replicate();
	return "";
}

bool SinglePlayerMode::isTrapDetected(EntityRef ref) const {
	return ref && m_detected_traps.count(ref.index()) > 0;
}

// Retail Fallout Tactics ends with one of the four end movies (End_a..End_d), chosen by the
// mission26 triggers; there is no ending menu, no "Sacrifice General Barnaky" choice and no
// epilogue slides. FreeFT's invented ending prose (epilogue.cpp) was removed. These stubs stay
// only because the (unreachable) ending-choice modal in the UI still references them.

void SinglePlayerMode::pushToast(string msg) {
	if(msg.empty())
		return;
	if(m_toasts.size() >= 16)
		m_toasts.pop_front();
	m_toasts.push_back(std::move(msg));
}

string SinglePlayerMode::consumeToast() {
	if(m_toasts.empty())
		return "";
	string out = std::move(m_toasts.front());
	m_toasts.pop_front();
	return out;
}

void SinglePlayerMode::addScriptObjective(const string &obj) {
	if(obj.empty())
		return;
	if(std::find(m_script_objectives.begin(), m_script_objectives.end(), obj) ==
	   m_script_objectives.end())
		m_script_objectives.push_back(obj);
}

void SinglePlayerMode::completeScriptObjective(const string &obj) {
	if(obj.empty())
		return;
	auto it = std::find(m_script_objectives.begin(), m_script_objectives.end(), obj);
	if(it != m_script_objectives.end())
		m_script_objectives.erase(it);
}

void SinglePlayerMode::finalizeMissionDebrief(const string &map_str, bool is_victory) {
	m_debrief_title = is_victory ? string("Campaign Victory") : ("Mission Complete: " + map_str);
	// The debrief text is the mission's own MISSION_xx_DEBRIEF lines, added by its "Display
	// Debrief window and text" trigger. FreeFT's synthetic summary (Operation Area / Hostiles
	// Neutralized / VIPs Survived / "Reward: +500 Scrip, +250 XP", a reward no longer granted)
	// was removed.
	m_debrief_pending = true;
}

const vector<string> &SinglePlayerMode::debriefLines() const { return m_trigger_vm.debriefLines(); }

void SinglePlayerMode::dismissDebrief() { m_debrief_pending = false; }

void SinglePlayerMode::openDebrief(const string &title) {
	if(!title.empty())
		m_debrief_title = title;
	else if(m_debrief_title.empty())
		m_debrief_title = "Mission Debrief: " + string(m_world.mapName());
	m_debrief_pending = true;
}

bool SinglePlayerMode::isInCombat() const {
	if(m_enemy_turn)
		return true;
	if(combatMode() != CombatMode::real_time && m_living_enemies > 0)
		return true;

	vector<float3> pc_positions;
	for(int i = 0; i < pcCount(); i++) {
		const PlayableCharacter *p = pcAt(i);
		if(!p)
			continue;
		const Actor *a = m_world.refEntity<Actor>(p->entityRef());
		if(a && !a->isDead())
			pc_positions.push_back(a->pos());
	}
	if(pc_positions.empty())
		return false;

	constexpr float kCombatRange = 24.0f;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Actor *actor = m_world.refEntity<Actor>(n);
		if(!actor || actor->factionId() <= 0 || actor->isDead())
			continue;
		for(const float3 &pc_pos : pc_positions) {
			if(distance(actor->pos(), pc_pos) <= kCombatRange)
				return true;
		}
	}
	return false;
}

void SinglePlayerMode::triggerMissionComplete(const string &next_map) {
	if(m_mission_complete)
		return;
	m_mission_complete = true;
	string cur_map = m_world.mapName();
	if(!isRandomEncounterMap(cur_map) && cur_map.starts_with("mission") &&
			  campaignState().completed_missions.find(cur_map) ==
				  campaignState().completed_missions.end()) {
		campaignState().completed_missions.insert(cur_map);
	}
	bool is_victory = (next_map == "VICTORY" || cur_map.starts_with("mission26"));
	if(isTutorialMap(cur_map))
		requestReturnToMenu();
	if(is_victory) {
		m_victory_triggered = true;
		m_pending_speech_tag = "CAMPAIGN_VICTORY";
	} else {
		m_pending_speech_tag = "MISSION_COMPLETE";
		if(!next_map.empty() && m_pending_next_map.empty())
			m_pending_next_map = next_map;
	}
	finalizeMissionDebrief(cur_map, is_victory);
}

void SinglePlayerMode::triggerWinScreen() {
	if(m_win_screen)
		return;
	string cur_map = m_world.mapName();
	if(!isRandomEncounterMap(cur_map) && cur_map.starts_with("mission"))
		campaignState().completed_missions.insert(cur_map);
	m_mission_complete = true;
	m_victory_triggered = true;
	m_win_screen = true;
}

void SinglePlayerMode::markMissionComplete(const string &mission_key) {
	string map = retail::mapForKey(mission_key);
	if(map.empty())
		map = m_world.mapName();
	auto &completed = campaignState().completed_missions;
	if(completed.insert(map).second)
		printf("Campaign: %s complete (%s)\n", map.c_str(), mission_key.c_str());
	// Retail bug M1: retail credited the squad every time the action ran, and both the
	// mission's own trigger and the bunker's CVAR trigger run it, so each mission counted
	// twice; fixed: a mission is credited once (remembered in the saved campaign variables)
	string credited = "freeft_mission_credited_" + map;
	if(hasGlobalVar(credited))
		return;
	setGlobalVar(credited, 1);
	creditMissionComplete();
}

void SinglePlayerMode::creditMissionComplete() {
	// Retail ActionMissionComplete (0x68a4ac) calls Actor::IncMissionsCom (0x56ce20) on every
	// squad member: the player's own character always gains 1; others (alive) only when
	// rand/32768 > 0.75 (FINDINGS R3.2). Called once per mission (retail bug M1, see
	// markMissionComplete).
	auto &state = campaignState();
	for(const auto &name : state.squad_roster) {
		auto it = state.soldiers.find(name);
		if(it == state.soldiers.end())
			continue;
		SoldierRPG &rpg = it->second;
		if(rpg.esh_rank < 0)
			rpg.missions_completed++;
		else if(!rpg.kia && float(std::rand() & 0x7fff) * (1.0f / 32768.0f) > 0.75f)
			rpg.missions_completed++;
	}
	state.rank = brotherhoodRank();
}

void SinglePlayerMode::requestWorldMap() {
	if(m_pending_speech_tag.empty())
		m_pending_speech_tag = "OPEN_WORLD_MAP";
}

static ActorInventory retailForceInventory(const retail::ForceMember &fm, ProtoIndex sprite_armour) {
	ActorInventory inv;
	auto addWeapon = [&](const char *name) {
		ProtoIndex pid = TriggerVM::retailItemProto(name);
		if(!pid.isValid() || pid.type() != ProtoId::weapon)
			return;
		Weapon weapon{Item(pid)};
		int wid = inv.add(weapon, 1);
		if(wid == -1 || !inv.weapon().isDummy())
			return;
		inv.equip(wid);
		if(!weapon.needAmmo())
			return;
		for(int a = 0, count = countProtos(ProtoId::ammo); a < count; a++) {
			Item ammo(ProtoIndex(a, ProtoId::ammo));
			if(ammo.isDummy() || !weapon.canUseAmmo(ammo))
				continue;
			int mag = weapon.maxAmmo() > 0 ? weapon.maxAmmo() : 20;
			int aid = inv.add(ammo, mag * 3);
			if(aid != -1)
				inv.equip(aid, mag);
			break;
		}
	};
	addWeapon(fm.hand1);
	addWeapon(fm.hand2);
	ProtoIndex armour = fm.armour[0] ? TriggerVM::retailItemProto(fm.armour) : ProtoIndex();
	if(!armour.isValid() || armour.type() != ProtoId::armour)
		armour = sprite_armour;
	if(armour.isValid() && armour.type() == ProtoId::armour) {
		int aid = inv.add(Item(armour), 1);
		if(aid != -1)
			inv.equip(aid);
	}
	return inv;
}

int SinglePlayerMode::spawnRandomForce(const string &force_name, int seed, int force_index,
										int team) {
	const retail::Force *force = retail::findForce(force_name);
	if(!force)
		return 0;

	// Landscape spawn points not used by the squad, farthest first from the squad's spawn.
	float3 squad_pos(0.0f);
	if(!m_pc_spawn_zones.empty())
		if(const Trigger *tr = m_world.refEntity<Trigger>(m_arrival_spawn ? m_arrival_spawn : m_pc_spawn_zones[0]))
			squad_pos = tr->boundingBox().center();
	vector<Pair<float, float3>> anchors;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Trigger *tr = m_world.refEntity<Trigger>(n);
		if(!tr || tr->classId() != TriggerClassId::spawn_zone)
			continue;
		if(std::find(m_pc_spawn_zones.begin(), m_pc_spawn_zones.end(), tr->ref()) !=
		   m_pc_spawn_zones.end())
			continue;
		float3 c = tr->boundingBox().center();
		anchors.emplace_back(distance(c, squad_pos), c);
	}
	if(anchors.empty()) {
		int2 dims = m_world.tileMap().dimensions();
		anchors.emplace_back(0.0f, float3(dims.x * 0.5f, 0.0f, dims.y * 0.5f));
	}
	std::sort(anchors.begin(), anchors.end(),
			  [](const auto &a, const auto &b) { return a.first > b.first; });
	// Retail places the force at a random spawn point; keep it out of the squad's lap by
	// choosing among the farther half.
	int far_count = max(1, (int)anchors.size() / 2);
	float3 anchor = anchors[(unsigned)seed % (unsigned)far_count].second;

	if(team < 0) {
		int next_critter_team = 3;
		team = retailEncounterTeam(force->align, next_critter_team);
	}
	int player = retailEncounterPlayer(force_index);
	if(!m_encounter_teams) {
		m_world.applyRetailEncounterAlignment();
		m_encounter_teams = true;
	}
	m_world.setRetailPlayerTeam(player, team);
	int spawned = 0;
	// P = the main character's level (campaign+0x18, written from squad member 0; default 10)
	int main_level = 10;
	if(!campaignState().squad_roster.empty()) {
		auto it = campaignState().soldiers.find(campaignState().squad_roster.front());
		if(it != campaignState().soldiers.end())
			main_level = it->second.level;
	}
	for(auto &unit : retail::rollForceUnits(*force, seed, main_level)) {
		const retail::ForceMember &fm = *unit.member;
		if(fm.kind == retail::ForceKind::item) {
			// Loose items (TribalUnlucky / CitizenUnlucky) are left out: FreeFT has no
			// free-standing item entity placement here.
			continue;
		}
		auto match = retail::actorProtoForSprite(fm.sprite);
		if(!match.actor.isValid())
			continue;
		ActorInventory inv = retailForceInventory(fm, match.armour);
		PEntity ent(new Actor(getProto(match.actor), inv));
		float3 pos;
		if(!TriggerVM::spawnPositionNear(m_world, anchor, ent->bboxSize(), pos))
			continue;
		ent->setPos(pos);
		EntityRef ref = m_world.addEntity(std::move(ent));
		Actor *actor = m_world.refEntity<Actor>(ref);
		if(!actor)
			continue;
		actor->fixPosition();
		actor->setTag(fm.entity);
		if(fm.kind == retail::ForceKind::corpse) {
			// Actors/Dead entries are the victims lying around the encounter
			actor->setFactionId(0);
			actor->onImpact(DamageType::bullet, 1000.0f, float3(0.0f), EntityRef());
			continue;
		}
		// Retail 0x4f7690: force i of the encounter is AI player i + 2 (a new player with a
		// default AI controller when the map has fewer, 0x527670: Communicate 10, so an event
		// reaches every member of the force and no other force). The player's team (fin22):
		// good forces join the squad's team, the others are hostile to it and to each other
		// (the faction id follows from the team, World::resignTeamEntity; hostile units get
		// their AI brain there)
		actor->setFactionId(0);
		actor->setRetailPlayer(player);
		m_world.setRetailTeam(ref, team);
		if(fm.taunt && *fm.taunt)
			actor->setRetailTaunt(fm.taunt);
		actor->setXpReward(fm.xp_reward);
		// Retail spawn (0x4f7fbc -> 0x5ea6d0, Actor init 0x577830): the member gets the XP of its
		// level, levels up from 1 (3 + EN / 2 HP per level, 0x607be9) and starts at full HP
		actor->setRetailXp(retail::xpForLevel(unit.level));
		if(fm.hit_points > 0) {
			int hp = fm.hit_points + max(0, unit.level - 1) * retail::hpPerLevel(fm.endurance, false, 0);
			actor->setMaxHitPoints(hp);
			actor->setHitPoints(hp);
		}
		if(isAiFaction(actor->factionId()) && !actor->AI())
			actor->attachAI<ActorBrain>(&m_world);
		spawned++;
	}
	printf("Random encounter: force %s spawned %d units on %s\n", force->name, spawned,
		   m_world.mapName());
	return spawned;
}

void SinglePlayerMode::setPendingCameraTarget(const float3 &pos) {
	m_pending_camera_target = pos;
	m_has_pending_camera_target = true;
}

float3 SinglePlayerMode::consumePendingCameraTarget() {
	m_has_pending_camera_target = false;
	return m_pending_camera_target;
}

// End Mission: Fail Screen / Death Screen. `reason` is "fail" or "death"; the front end shows
// the end screen (gui/back/failscreenmale|female.jpg, deathscreen.jpg / deathscreen2.jpg) with
// "Your team has Failed!" and CLOSE, then the main menu (BOS.exe 0x63783d, WEndScreen 0x639bc0).
void SinglePlayerMode::triggerMissionFailed(const string &reason) {
	if(m_mission_failed || m_mission_complete)
		return;
	m_mission_failed = true;
	m_mission_fail_reason = reason.empty() ? string("death") : reason;
}

void SinglePlayerMode::dismissMissionFail() {
	m_mission_failed = false;
	m_mission_fail_reason.clear();
}

// Retail kill experience (BOS.exe Squad::OnKill 0x4e0480, distribute 0x4e0640): a unit killed by
// a squad member is worth Actor::GetXPValue (0x57d940), int(max(XP Reward, 1) * 2^((level - 1) / 4))
// with the victim's level; single player has no friend / neutral check. With Tough Guy the amount
// is doubled ("Tough Guy is now double XP", patch 1.27; the code doubles it), and every living
// squad member gets the full amount.
int SinglePlayerMode::retailKillXP(int xp_reward, int victim_xp) {
	int level = 1;
	while(level < retail::max_level && victim_xp >= retail::xpForLevel(level + 1))
		level++;
	return int(double(max(xp_reward, 1)) * std::pow(2.0, double(level - 1) / 4.0));
}

int SinglePlayerMode::retailKillXP(const Actor &victim) {
	int xp = 0, unarmed = 0, st = 0, ag = 0;
	sscanf(victim.retailUnarmed().c_str(), "%d %d %d %d", &xp, &unarmed, &st, &ag);
	return retailKillXP(victim.xpReward(), xp);
}

void SinglePlayerMode::awardKillXP(int amount) {
	if(campaignState().tough_guy)
		amount *= 2;
	if(amount <= 0)
		return;
	// Retail kill payout line (e.g. "Gained 1 experience points." - plural kept, as retail)
	pushToast("Gained " + std::to_string(amount) + " experience points.");
	awardXP(amount, nullptr);
}

void SinglePlayerMode::awardXP(int amount, const char *reason, EntityRef only) {
	if(amount <= 0)
		return;

	auto &state = campaignState();
	vector<Pair<string, Actor *>> recipients;
	auto client_it = m_clients.find(0);
	if(client_it != m_clients.end()) {
		for(const auto &pc_entry : client_it->second.pcs) {
			Actor *actor = m_world.refEntity<Actor>(pc_entry.entityRef());
			if(actor && !actor->isDead() && (!only || actor->ref() == only))
				recipients.emplace_back(pc_entry.character().name(), actor);
		}
	}
	if(recipients.empty() && !only) {
		for(const auto &name : state.squad_roster)
			recipients.emplace_back(name, nullptr);
	}

	// Retail AddExperience (0x576fb0) has no modifiers: Stats::AddExp's Swift Learner bonus is
	// never enabled by its callers (0x577881 ...), so the perk gives nothing.
	int base_amount = amount;
	int highest_level = 1;
	bool leveled_any = false;
	for(const auto &rec : recipients) {
		SoldierRPG &rpg = soldierRPG(rec.first);
		int soldier_xp = base_amount;
		rpg.xp = int(min(1000000000LL, (long long)rpg.xp + soldier_xp));

		while(rpg.level < retail::max_level && rpg.xp >= retail::xpForLevel(rpg.level + 1)) {
			rpg.level++;
			auto lu = retailApplyLevelUp(rpg);
			int sp_gain = lu.sp_gain;
			int hp_gain = lu.hp_gain;
			leveled_any = true;

			if(rec.second && !rec.second->isDead()) {
				rec.second->setMaxHitPoints(soldierMaxHP(rec.second, &rpg));
				adjustActorHP(rec.second, hp_gain);
			}
			bool gained_perk_point = lu.perk;

			string toast = rec.first + " reached Level " + std::to_string(rpg.level) + "! (+" +
						   std::to_string(sp_gain) + " SP, +" + std::to_string(hp_gain) + " HP)";
			if(gained_perk_point)
				toast += " [+1 Perk Point!]";
			pushToast(std::move(toast));
		}

		if(rpg.level > highest_level)
			highest_level = rpg.level;
	}

	// Rank no longer follows XP (retail: Charisma, missionscom and reputation; see
	// soldierRankIndex), so there is no promotion on a level-up.

	if(!leveled_any && reason && reason[0] != '\0')
		pushToast("+" + std::to_string(base_amount) + " XP (" + string(reason) + ")");
}

int SinglePlayerMode::skillPointCost(int current_skill) {
	return retail::skillPointCost(current_skill);
}

bool SinglePlayerMode::spendSkillPoint(const string &name, int skill_index) {
	if(skill_index < 0 || skill_index >= SoldierRPG::skill_count)
		return false;
	SoldierRPG &rpg = soldierRPG(name);
	int cur = rpg.skills[skill_index];
	// Retail: +1% per point bought, +2% if tagged (exe 0x60fbc3); fin23: refused when the skill
	// would pass 300 (0x60a490 attribute 0xe), so a tagged skill stops at 299 or 300
	int gain = retail::skillGainPerPoint(isTagSkill(rpg, skill_index));
	if(cur + gain > retail::skill_cap)
		return false;
	int cost = skillPointCost(cur);
	if(rpg.skill_points < cost)
		return false;
	rpg.skill_points -= cost;
	rpg.skills[skill_index] = cur + gain;
	return true;
}

int SinglePlayerMode::weaponAPCost(const Actor *actor, AttackMode mode, int aim_zone,
								   bool kick_special, const Weapon *for_weapon) const {
	// Retail ActionTypes table (BOS.exe 0x8A8A30, catalogue §3.2): the weapon mode's
	// `Action Cost (type)` + "targeted" surcharge for aimed shots.
	int cost = mode == AttackMode::kick ? retailActionCost("H2H (Kick)", 4) : retailActionCost("H2H (Punch)", 3);
	bool is_ranged_attack = false;
	bool is_thrown = mode == AttackMode::throwing;
	if(actor) {
		const Weapon &weapon = for_weapon ? *for_weapon : actor->inventory().weapon();
		is_ranged_attack =
			!weapon.isDummy() && !isMeleeWeapon(weapon) && !is_thrown && !isMelee(mode);
		if(mode == AttackMode::kick && for_weapon && !for_weapon->isDummy()) {
			// the natural kick weapon of an empty Hand2 (retail 0x5581a0)
			cost = for_weapon->proto().apCost(mode);
		} else if(mode == AttackMode::kick) {
			// the actor's kick weapon (retail kick_table progression / innate attack)
			if(const WeaponProto *kick = actor->kickWeapon()) {
				auto special = kick_special ? kick->alternateMeleeMode() : Maybe<AttackMode>();
				cost = kick->apCost(special ? *special : mode);
			}
		} else if(!weapon.isDummy() || weapon.proto().findMode(mode)) {
			// natural weapons too: the punch / kick protos' modes carry their retail AP type
			// (e.g. an empty Hand2 kicks at "H2H (Kick)", 0x5581a0)
			cost = weapon.proto().apCost(mode);
		}
	} else if(mode == AttackMode::burst) {
		cost = retailActionCost("Ranged Burst", 5);
	}
	if(aim_zone != 0)
		cost += ap_cost::targeted();
	// Targeting Computer: "All attacks cost +1 action points"
	if(const SoldierRPG *tc_rpg = actor ? soldierRPGForEntity(actor->ref()) : activeSoldierRPG())
		if(hasPerkName(*tc_rpg, "Targeting Computer") || hasTrait(*tc_rpg, "Targeting Computer"))
			cost += 1;

	const SoldierRPG *rpg = actor ? soldierRPGForEntity(actor->ref()) : activeSoldierRPG();
	if(rpg) {
		if(is_ranged_attack || is_thrown) {
			// Fast Shot: "one less action point for guns and thrown weapons"
			if(hasTrait(*rpg, "Fast Shot") && aim_zone == 0)
				cost -= 1;
		}
		if(is_ranged_attack) {
			if(hasPerkName(*rpg, "Bonus Rate of Fire"))
				cost -= 1;
			if(mode == AttackMode::burst && hasPerkName(*rpg, "Steady Arm"))
				cost -= 1;
		} else if(!is_thrown) {
			// Retail bug C12 fixed: Bonus HtH Attacks, "your Hand-to-Hand attacks cost 1 AP
			// less" (perk.txt); retail gave unarmed damage instead
			if(hasPerkName(*rpg, "Bonus HtH Attacks"))
				cost -= 1;
		}
	}
	return max(2, cost);
}

float SinglePlayerMode::movementAPCost(float world_dist) const {
	return movementAPCost(m_pc ? m_pc->entityRef() : EntityRef(), world_dist);
}

float SinglePlayerMode::movementAPCost(EntityRef member_ref, float world_dist, bool climb) const {
	// Retail measured (FINDINGS §10): AP per tile by stance, fractional, no minimum.
	// Each squad member pays with his own stance (group moves included).
	int stance = 0;
	if(const Actor *actor = m_world.refEntity<Actor>(member_ref))
		stance = actor->stance() == Stance::crouch ? 1 : actor->stance() == Stance::prone ? 2 : 0;
	const SoldierRPG *rpg = soldierRPGForEntity(member_ref);
	// fin24: on a ladder 0x55ba20 takes the climbing factor before any stance. Tunnel Rat:
	// "move at walking speed whilst prone" (perk.txt), the walking AP rate while prone. Bonus
	// Move: "move 20% further per action point" per rank (perk.txt)
	return retailMoveStepCost(max(0.0f, world_dist) / world_units_per_retail_tile, stance, climb,
							  rpg && hasPerkName(*rpg, "Tunnel Rat"),
							  rpg ? perkRank(*rpg, "Bonus Move") : 0);
}

float SinglePlayerMode::movementAPCost(const float3 &from, const float3 &to) const {
	return movementAPCost(retailGridPathLength(to.x - from.x, to.z - from.z));
}

bool SinglePlayerMode::chargeInteractionAP(EntityRef actor_ref, bool pickup) {
	if(campaignState().combat_mode == CombatMode::real_time)
		return true;
	SoldierRPG *rpg = soldierRPGForEntity(actor_ref);
	if(!rpg)
		return true; // AI units: no AP bookkeeping for object use
	float cost = float(pickup ? ap_cost::pickup() : ap_cost::activate());
	if(cost <= 1.0f && hasPerkName(*rpg, "Flexible"))
		return true; // same exemption as spendAP
	if(rpg->ap < cost) {
		pushToast("Not enough AP!");
		return false;
	}
	rpg->ap = max(0.0f, rpg->ap - cost);
	return true;
}

void SinglePlayerMode::refundCommandAttackAP(EntityRef actor_ref, float cost) {
	if(campaignState().combat_mode == CombatMode::real_time || cost <= 0.0f)
		return;
	if(SoldierRPG *rpg = soldierRPGForEntity(actor_ref))
		rpg->ap = min(rpg->ap + cost, float(effectiveMaxAP(*rpg)));
}

bool SinglePlayerMode::payMoveStep(EntityRef actor_ref, float step_dist, float reserve,
								   bool climb) {
	CombatMode mode = campaignState().combat_mode;
	if((mode != CombatMode::turn_based && mode != CombatMode::itb) || step_dist <= 0.0f)
		return true;
	float cost = movementAPCost(actor_ref, step_dist, climb);
	SoldierRPG *rpg = soldierRPGForEntity(actor_ref);
	if(!rpg) {
		// fin24: 0x55ba20 charges every actor the same way; an AI unit pays from its enemy-turn
		// AP while it is its turn (other units are frozen then; free as before otherwise)
		if(!isActiveEnemyTurnEntity(actor_ref))
			return true;
		auto it = m_enemy_turn_ap.find(actor_ref.index());
		if(it == m_enemy_turn_ap.end())
			return true;
		auto step = retailMoveStep(it->second.ap, it->second.max_ap, cost, reserve);
		it->second.ap = step.ap;
		return step.walk;
	}
	auto step = retailMoveStep(rpg->ap, float(effectiveMaxAP(*rpg)), cost, reserve);
	rpg->ap = step.ap;
	return step.walk;
}

bool SinglePlayerMode::canStartMove(EntityRef actor_ref, float walk_dist, float reserve) const {
	CombatMode mode = campaignState().combat_mode;
	if(mode != CombatMode::turn_based && mode != CombatMode::itb)
		return true;
	const SoldierRPG *rpg = soldierRPGForEntity(actor_ref);
	if(!rpg)
		return true;
	return retailMoveWalkFraction(rpg->ap, movementAPCost(actor_ref, walk_dist), reserve) > 0.0f;
}

bool SinglePlayerMode::chargeCommandAttackAP(EntityRef actor_ref, float cost) {
	if(campaignState().combat_mode == CombatMode::real_time)
		return true;
	SoldierRPG *rpg = soldierRPGForEntity(actor_ref);
	if(!rpg)
		return true;
	if(rpg->ap < cost)
		return false;
	rpg->ap = max(0.0f, rpg->ap - cost);
	return true;
}

void SinglePlayerMode::setAutoAttack(EntityRef attacker, EntityRef target,
									 Maybe<AttackMode> mode, bool kick_special, float ap_cost) {
	if(!attacker || !target || combatMode() != CombatMode::ctb)
		return;
	AutoAttack aa;
	aa.target = target;
	aa.mode = mode;
	aa.kick_special = kick_special;
	aa.ap_cost = ap_cost;
	m_auto_attacks[attacker] = aa;
	// SentryAI 0x53ef20 (vfunc 0x2e0, from the real-time attack command 0x546760): the targets
	// are cleared (0x2c4), the commanded one set, a non-zero aim location of the command becomes
	// the sentry's (+0x1b5) and the next think is due at once
	if(SoldierRPG *rpg = soldierRPGForEntity(attacker)) {
		rpg->sentry_target = EntityRef();
		rpg->sentry_next_think = 0.0;
		const Actor *actor = m_world.refEntity<Actor>(attacker);
		const Weapon w = actor ? actor->inventory().weapon() : Weapon(Item::dummyWeapon());
		int zone = actor ? aimZone(actor) : 0;
		if(zone != 0 && (!mode || w.isDummy() || w.proto().canCallShot(*mode)))
			rpg->sentry_aim_zone = zone;
	}
}

void SinglePlayerMode::clearSentryTargets(EntityRef unit) {
	m_auto_attacks.erase(unit);
	if(SoldierRPG *rpg = soldierRPGForEntity(unit))
		rpg->sentry_target = EntityRef();
}

void SinglePlayerMode::updateAutoAttacks(double time_diff) {
	if(combatMode() != CombatMode::ctb) {
		// fin28: outside CTB the attack command does not touch the commanded target (0x546760
		// calls 0x2e0 only with world+0x427 == 0) and the SentryAI does not think on the unit's
		// turn (0x53df00 -> 0x7fc): the target stays, unused, until a clearing command, its
		// death or CTB again; off the unit's turn an armed overwatch think shoots it first
		for(auto it = m_auto_attacks.begin(); it != m_auto_attacks.end();) {
			const Actor *actor = m_world.refEntity<Actor>(it->first);
			const ThinkingEntity *target = m_world.refEntity<ThinkingEntity>(it->second.target);
			if(!actor || actor->isDead() || !target || target->isDead()) {
				it = m_auto_attacks.erase(it);
				continue;
			}
			it->second.issued = false;
			it->second.wait = 0.0;
			++it;
		}
		return;
	}
	for(auto it = m_auto_attacks.begin(); it != m_auto_attacks.end();) {
		auto &aa = it->second;
		Actor *actor = m_world.refEntity<Actor>(it->first);
		const ThinkingEntity *target = m_world.refEntity<ThinkingEntity>(aa.target);
		SoldierRPG *rpg = soldierRPGForEntity(it->first);
		bool target_dead = !target || target->isDead() ||
						   (target->typeId() == EntityId::actor &&
							static_cast<const Actor *>(target)->isDying());
		if(!actor || actor->isDead() || actor->isDying() || target_dead || !rpg ||
		   rpg->unconscious) {
			it = m_auto_attacks.erase(it);
			continue;
		}
		auto ord = actor->currentOrder();
		if(aa.issued) {
			// (or the commanded attack's approach move, 0x546100)
			if(ord && (*ord == OrderTypeId::attack || actor->isAttackApproach())) {
				aa.issued = false;
			} else if((aa.wait += time_diff) > 1.0) {
				it = m_auto_attacks.erase(it); // the order was refused
				continue;
			}
			++it;
			continue;
		}
		// (the sentry walking up to this commanded melee target, 0x53e58d)
		if(ord && (*ord == OrderTypeId::attack || *ord == OrderTypeId::get_hit ||
				   actor->isSentryWalkUp() || actor->isAttackApproach())) {
			++it;
			continue;
		}
		// (fin26: or one waiting out its reaction delay). fin27: the commanded target stays: only
		// a move / pick-up / use command or a new attack replaces it (Actor::setOrder ->
		// clearSentryTargets); the re-attack waits while the unit does something else (a stance
		// change, an order after Stop, ...)
		if((ord && *ord != OrderTypeId::idle) || actor->hasPendingOrders()) {
			++it;
			continue;
		}
		const auto &inv = actor->inventory();
		if(inv.weapon().needAmmo() && !inv.weapon().hasMeleeAttack() && inv.ammo().count == 0) {
			it = m_auto_attacks.erase(it);
			continue;
		}
		// a melee target out of reach: the sentry walks up (0x53e58d), then attacks. Retail bug
		// A19 fixed: so does a target the unit does not see (retail never went for it)
		if(sentryWalksUpTo(*actor, *target, aa.mode) || !actor->canSee(aa.target, false)) {
			++it;
			continue;
		}
		if(rpg->ap >= aa.ap_cost) {
			rpg->ap = max(0.0f, rpg->ap - aa.ap_cost);
			auto *order = new AttackOrder(aa.mode, aa.target);
			order->m_kick_special = aa.kick_special;
			// fin26: the persistent attack is the unit's own re-attack, not a new command (no
			// queue emptying, no reaction delay)
			actor->setInternalOrder(POrder(order));
			aa.issued = true;
			aa.wait = 0.0;
		}
		++it;
	}
}

float SinglePlayerMode::stanceChangeAPCost(Stance from, Stance to) {
	auto idx = [](Stance st) { return st == Stance::crouch ? 1 : st == Stance::prone ? 2 : 0; };
	return float(retailStanceChangeAP(idx(from), idx(to)));
}

int SinglePlayerMode::skillAPCost(int skill_id) const {
	int cost = ap_cost::science();
	bool long_skill = false;
	switch(skill_id) {
	case int(SkillId::sneak):
		cost = ap_cost::sneak();
		break;
	case 6:
		cost = ap_cost::firstAid();
		long_skill = true;
		break;
	case 7:
		cost = ap_cost::doctor();
		long_skill = true;
		break;
	case 9:
		cost = ap_cost::lockpick();
		break;
	case 10:
		cost = ap_cost::steal();
		break;
	case 11:
		cost = ap_cost::traps();
		break;
	case 12:
		cost = ap_cost::science();
		break;
	case 13:
		cost = ap_cost::repair();
		long_skill = true;
		break;
	}
	// Stat!: "Reduce the AP cost for First Aid and Doctor skill use by 2 APs for each rank"
	if(skill_id == int(SkillId::first_aid) || skill_id == int(SkillId::doctor))
		if(const SoldierRPG *rpg = activeSoldierRPG())
			cost = max(1, cost - 2 * perkRank(*rpg, "Stat!"));
	// Retail "long skills" (type 2) show and charge the full cost; with fewer AP they still
	// run and take all AP (chargeSkillAP, FINDINGS R3.7).
	(void)long_skill;
	return cost;
}

bool SinglePlayerMode::consumeSkillKitUse(Actor *medic, SoldierRPG &rpg, int skill_id) {
	if(!medic)
		return false;
	if(skill_id == int(SkillId::first_aid))
		return useToolCharge(medic, rpg, "firstAid"); // firstAidKit / fieldMedicKit: 5 uses
	if(skill_id == int(SkillId::doctor))
		return useToolCharge(medic, rpg, "doctor"); // doctorsBag / paramedicsBag: 4 uses
	return true;
}

float SinglePlayerMode::handMoveAPCost(const SoldierRPG *rpg) {
	float cost = float(ap_cost::equip()); // ActionTypes "equip" = 2, measured 2
	return rpg && hasPerkName(*rpg, "Quick Pockets") ? cost * 0.5f : cost;
}

bool SinglePlayerMode::spendAP(float cost, bool is_weapon_attack) {
	if(campaignState().combat_mode == CombatMode::real_time)
		return true;
	SoldierRPG *rpg = activeSoldierRPG();
	if(!rpg)
		return false;
	if(!is_weapon_attack && cost <= 1.0f && hasPerkName(*rpg, "Flexible"))
		return true;
	if(rpg->ap < cost) {
		pushToast("Not enough AP!");
		return false;
	}
	rpg->ap = max(0.0f, rpg->ap - cost);
	return true;
}

void SinglePlayerMode::initEnemyTurnAP(EntityRef ref) {
	if(!ref)
		return;
	EnemyTurnAP budget;
	if(const Actor *actor = m_world.refEntity<Actor>(ref)) {
		if(const SoldierRPG *erpg = soldierRPGForEntity(ref)) {
			budget.max_ap = effectiveMaxAP(*erpg);
		} else {
			float speed_bonus = clamp(actor->proto().actor->speeds[3] * 0.15f, 0.0f, 4.0f);
			budget.max_ap = clamp(std::round(6.0f + speed_bonus), 6.0f, 12.0f);
		}
	} else {
		budget.max_ap = 8.0f;
	}
	budget.ap = budget.max_ap;
	m_enemy_turn_ap[ref.index()] = budget;
}

float SinglePlayerMode::enemyTurnAP(EntityRef ref) const {
	if(!ref)
		return 0.0f;
	auto it = m_enemy_turn_ap.find(ref.index());
	if(it == m_enemy_turn_ap.end())
		return 0.0f;
	return it->second.ap;
}

float SinglePlayerMode::enemyTurnMaxAP(EntityRef ref) const {
	auto it = ref ? m_enemy_turn_ap.find(ref.index()) : m_enemy_turn_ap.end();
	return it == m_enemy_turn_ap.end() ? 0.0f : it->second.max_ap;
}

bool SinglePlayerMode::consumeEnemyTurnAP(EntityRef ref, float cost) {
	if(!ref || cost <= 0.0f)
		return true;
	auto it = m_enemy_turn_ap.find(ref.index());
	if(it == m_enemy_turn_ap.end())
		return false;
	if(it->second.ap < cost)
		return false;
	it->second.ap = max(0.0f, it->second.ap - cost);
	return true;
}

bool SinglePlayerMode::enemyTurnThink(EntityRef ref, bool busy) {
	auto it = ref ? m_enemy_turn_ap.find(ref.index()) : m_enemy_turn_ap.end();
	if(it == m_enemy_turn_ap.end())
		return false;
	if(aiTurnContinues(it->second.progress, it->second.ap, busy))
		return true;
	it->second.ap = 0.0f;
	return false;
}

void SinglePlayerMode::buildITBUnifiedQueue() {
	m_itb_unified_queue.clear();
	m_itb_unified_idx = 0;
	m_itb_pc_queue.clear();
	m_itb_pc_idx = 0;

	struct UnifiedEntry {
		int sequence = 10;
		bool is_pc = false;
		float tie_break = 0.0f;
		EntityRef ref;
	};
	vector<UnifiedEntry> entries;
	vector<float3> pc_positions;

	for(int i = 0; i < pcCount(); i++) {
		const PlayableCharacter *p = pcAt(i);
		if(!p)
			continue;
		const Actor *actor = m_world.refEntity<Actor>(p->entityRef());
		const SoldierRPG &rpg = soldierRPG(p->character().name());
		if(actor && !actor->isDead() && !rpg.unconscious) {
			pc_positions.push_back(actor->pos());
			entries.push_back({rpg.sequence(), true, float(i), actor->ref()});
		}
	}

	for(int n = 0; n < m_world.entityCount(); n++) {
		if(const Actor *actor = m_world.refEntity<Actor>(n)) {
			// Hostile and neutral team actors take turns (neutrals fight their own enemies)
			if(!isAiFaction(actor->factionId()) || actor->isDead() || actor->isDormant())
				continue;
			float min_dist = 1e9f;
			for(const float3 &pc_pos : pc_positions)
				min_dist = min(min_dist, distance(actor->pos(), pc_pos));
			if(min_dist <= 140.0f) {
				int seq = 10;
				if(const SoldierRPG *erpg = soldierRPGForEntity(actor->ref())) {
					seq = erpg->sequence();
				} else {
					int speed_score = int(actor->proto().actor->speeds[3] * 0.5f);
					int weapon_score = actor->inventory().weapon().hasRangedAttack() ? 4 : 2;
					seq = max(2, speed_score + weapon_score);
				}
				entries.push_back({seq, false, min_dist, actor->ref()});
			}
		} else if(const Turret *turret = m_world.refEntity<Turret>(n)) {
			if(turret->factionId() == 0 || turret->isDead())
				continue;
			float min_dist = 1e9f;
			for(const float3 &pc_pos : pc_positions)
				min_dist = min(min_dist, distance(turret->pos(), pc_pos));
			if(min_dist <= 140.0f)
				entries.push_back({10, false, min_dist, turret->ref()});
		}
	}

	std::sort(entries.begin(), entries.end(), [](const UnifiedEntry &a, const UnifiedEntry &b) {
		if(a.sequence != b.sequence)
			return a.sequence > b.sequence;
		if(a.is_pc != b.is_pc)
			return a.is_pc;
		return a.tie_break < b.tie_break;
	});

	for(const auto &e : entries) {
		m_itb_unified_queue.push_back(e.ref);
		if(e.is_pc) {
			PCIndex pc_idx = findPC(e.ref);
			if(isValidIndex(pc_idx))
				m_itb_pc_queue.push_back(pc_idx.pc_id);
		}
	}
}

void SinglePlayerMode::advanceITBUnifiedTurn() {
	for(int attempt = 0; attempt < 2; attempt++) {
		if(m_itb_unified_idx >= (int)m_itb_unified_queue.size())
			buildITBUnifiedQueue();

		while(m_itb_unified_idx < (int)m_itb_unified_queue.size()) {
			EntityRef ref = m_itb_unified_queue[m_itb_unified_idx];
			PCIndex pc_idx = findPC(ref);
			if(isValidIndex(pc_idx)) {
				PlayableCharacter *p = pcAt(pc_idx.pc_id);
				if(p) {
					Actor *actor = m_world.refEntity<Actor>(p->entityRef());
					SoldierRPG &rpg = soldierRPG(p->character().name());
					if(actor && !actor->isDead() && !rpg.unconscious) {
						m_enemy_turn = false;
						m_enemy_turn_timer = 0.0;
						m_enemy_unit_timer = 0.0;
						m_enemy_unit_elapsed = 0.0;
						m_enemy_turn_queue.clear();
						m_enemy_turn_idx = 0;
						selectPC(pc_idx.pc_id);
						actor->setBonusAC(0);
						rpg.ap = effectiveMaxAP(rpg);
						rpg.overwatch = false; // fin28: 0x509bd0, the unit's turn starts
						pushToast("ITB Turn: " + p->character().name() + " (Seq " +
								  std::to_string(rpg.sequence()) + ") - AP Refilled!");
						return;
					}
				}
			} else if(const ThinkingEntity *ent = m_world.refEntity<ThinkingEntity>(ref)) {
				if(!ent->isDead()) {
					m_enemy_turn = true;
					m_enemy_turn_queue.clear();
					m_enemy_turn_queue.push_back(ref);
					m_enemy_turn_idx = 0;
					beginEnemyGroup(0);
					m_enemy_turn_timer = m_enemy_unit_timer;
					pushToast("ITB Enemy Turn (" + std::to_string(m_itb_unified_idx + 1) + "/" +
							  std::to_string(m_itb_unified_queue.size()) + ")...");
					return;
				}
			}
			m_itb_unified_idx++;
		}
	}

	m_enemy_turn = false;
	m_enemy_turn_timer = 0.0;
	m_enemy_turn_queue.clear();
	m_enemy_turn_idx = 0;
	pushToast("Player Turn - AP Refilled!");
}

void SinglePlayerMode::endTurn() {
	auto refillSquadAP = [&]() {
		auto client_it = m_clients.find(0);
		if(client_it != m_clients.end()) {
			for(const auto &pc_entry : client_it->second.pcs) {
				SoldierRPG &rpg = soldierRPG(pc_entry.character().name());
				rpg.ap = effectiveMaxAP(rpg);
				rpg.overwatch = false; // fin28: 0x509bd0, the squad's turn starts
				if(Actor *actor = m_world.refEntity<Actor>(pc_entry.entityRef())) {
					if(!actor->isDead())
						actor->setBonusAC(0);
				}
			}
		}
	};

	auto beginEnemyTurn = [&]() {
		vector<float3> pc_positions;
		auto client_it = m_clients.find(0);
		if(client_it != m_clients.end()) {
			for(const auto &pc_entry : client_it->second.pcs) {
				const Actor *pc_actor = m_world.refEntity<Actor>(pc_entry.entityRef());
				if(pc_actor && !pc_actor->isDead())
					pc_positions.push_back(pc_actor->pos());
			}
		}

		struct EnemyCandidate {
			int sequence = 10;
			float dist = 0.0f;
			EntityRef ref;
		};
		vector<EnemyCandidate> candidates;
		for(int n = 0; n < m_world.entityCount(); n++) {
			if(const Actor *actor = m_world.refEntity<Actor>(n)) {
				if(!isAiFaction(actor->factionId()) || actor->isDead() || actor->isDormant())
					continue;
				float min_dist = 1e9f;
				for(const float3 &pc_pos : pc_positions)
					min_dist = min(min_dist, distance(actor->pos(), pc_pos));
				if(min_dist <= 140.0f) {
					int seq = 10;
					if(const SoldierRPG *erpg = soldierRPGForEntity(actor->ref())) {
						seq = erpg->sequence();
					} else {
						int speed_score = int(actor->proto().actor->speeds[3] * 0.5f);
						int weapon_score = actor->inventory().weapon().hasRangedAttack() ? 4 : 2;
						seq = max(2, speed_score + weapon_score);
					}
					candidates.push_back({seq, min_dist, actor->ref()});
				}
			} else if(const Turret *turret = m_world.refEntity<Turret>(n)) {
				if(turret->factionId() == 0 || turret->isDead())
					continue;
				float min_dist = 1e9f;
				for(const float3 &pc_pos : pc_positions)
					min_dist = min(min_dist, distance(turret->pos(), pc_pos));
				if(min_dist <= 140.0f)
					candidates.push_back({10, min_dist, turret->ref()});
			}
		}

		// Group by faction (enemy squad) so a whole squad acts at once in Squad TB.
		auto factionOf = [&](EntityRef r) {
			const ThinkingEntity *e = m_world.refEntity<ThinkingEntity>(r);
			return e ? e->factionId() : 0;
		};
		std::sort(candidates.begin(), candidates.end(),
				  [&](const EnemyCandidate &a, const EnemyCandidate &b) {
					  int fa = factionOf(a.ref), fb = factionOf(b.ref);
					  if(fa != fb)
						  return fa < fb;
					  if(a.sequence != b.sequence)
						  return a.sequence > b.sequence;
					  return a.dist < b.dist;
				  });

		m_enemy_turn_queue.clear();
		m_enemy_turn_ap.clear();
		for(const auto &cand : candidates)
			m_enemy_turn_queue.push_back(cand.ref);

		advanceMissionClockTurnPass(squadTurnGroups());
		if(m_enemy_turn_queue.empty()) {
			refillSquadAP();
			pushToast("No nearby enemies - AP Refilled!");
			return;
		}

		m_enemy_turn_idx = 0;
		m_enemy_turn = true;
		beginEnemyGroup(0);
		m_enemy_turn_timer = double(m_enemy_turn_queue.size()) * 1.25;
		pushToast("Enemy Turn (1/" + std::to_string(m_enemy_turn_queue.size()) + ")...");
	};

	CombatMode mode = campaignState().combat_mode;
	if(mode == CombatMode::itb) {
		if(m_enemy_turn)
			return;

		// Grant leftover AP as bonus AC to the active PC finishing their turn
		if(m_pc) {
			if(Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef())) {
				if(!actor->isDead()) {
					SoldierRPG &rpg = soldierRPG(m_pc->character().name());
					actor->setBonusAC(max(0, int(rpg.ap)));
				}
			}
		}

		if(m_itb_unified_queue.empty()) {
			buildITBUnifiedQueue();
			if(m_pc) {
				auto it = std::find(m_itb_unified_queue.begin(), m_itb_unified_queue.end(),
									m_pc->entityRef());
				m_itb_unified_idx = (it != m_itb_unified_queue.end()) ?
										int(it - m_itb_unified_queue.begin()) :
										0;
			}
		}

		m_itb_unified_idx++;
		advanceITBUnifiedTurn();
		advanceMissionClockTurnPass((int)m_itb_unified_queue.size());
		return;
	}

	if(mode == CombatMode::turn_based) {
		if(m_enemy_turn)
			return;

		// Grant leftover AP as bonus AC to all living PCs before enemy turn
		auto client_it = m_clients.find(0);
		if(client_it != m_clients.end()) {
			for(const auto &pc_entry : client_it->second.pcs) {
				Actor *pc_actor = m_world.refEntity<Actor>(pc_entry.entityRef());
				if(pc_actor && !pc_actor->isDead()) {
					SoldierRPG &rpg = soldierRPG(pc_entry.character().name());
					pc_actor->setBonusAC(max(0, int(rpg.ap)));
				}
			}
		}

		beginEnemyTurn();
		return;
	}

	refillSquadAP();
}

bool SinglePlayerMode::isActiveEnemyTurnEntity(EntityRef ref) const {
	if(!m_enemy_turn || m_enemy_turn_idx < 0 || m_enemy_turn_idx >= (int)m_enemy_turn_queue.size())
		return false;
	int end = enemyGroupEnd(m_enemy_turn_idx);
	for(int i = m_enemy_turn_idx; i < end; i++)
		if(m_enemy_turn_queue[i] == ref)
			return true;
	return false;
}

int SinglePlayerMode::squadTurnGroups() const {
	int groups = 1;
	for(int i = 0; i < (int)m_enemy_turn_queue.size(); groups++)
		i = max(i + 1, enemyGroupEnd(i));
	return groups;
}

int SinglePlayerMode::enemyGroupEnd(int start) const {
	int count = (int)m_enemy_turn_queue.size();
	if(start < 0 || start >= count)
		return start;
	// Squad TB (Manual p.30): "all characters for a particular squad act at the same time".
	// FreeFT has no explicit enemy squads; a squad is a faction. Individual TB: one at a time.
	if(combatMode() != CombatMode::turn_based)
		return start + 1;
	const ThinkingEntity *first = m_world.refEntity<ThinkingEntity>(m_enemy_turn_queue[start]);
	int faction = first ? first->factionId() : -1;
	int end = start + 1;
	while(end < count) {
		const ThinkingEntity *ent = m_world.refEntity<ThinkingEntity>(m_enemy_turn_queue[end]);
		if(!ent || ent->factionId() != faction)
			break;
		end++;
	}
	return end;
}

void SinglePlayerMode::beginEnemyGroup(int start) {
	int end = enemyGroupEnd(start);
	for(int i = start; i < end; i++)
		initEnemyTurnAP(m_enemy_turn_queue[i]);
	// Fast Turn Based: "Will accelerate computer AI turns." MEASURED (FINDINGS §13): the
	// computer turn takes 1.45 s instead of 7.7 s. The per-unit wait scales by that ratio;
	// a unit still mid-attack keeps the attack cap so its shot is not cut off.
	double pace = m_fast_tb ? retail_fast_tb_pace : 1.0;
	m_enemy_unit_timer = 1.25 * pace;
	m_enemy_unit_elapsed = 0.0;
	m_enemy_group_move_time = -1.0;
}

CombatMode SinglePlayerMode::preferredCombatMode() const {
	if(!m_in_combat || m_tb_preference == 0)
		return CombatMode::ctb;
	return m_tb_preference == 1 ? CombatMode::itb : CombatMode::turn_based;
}

void SinglePlayerMode::setTurnBasedOptions(int turn_based_mode, bool fast_turn_based) {
	m_fast_tb = fast_turn_based;
	turn_based_mode = clamp(turn_based_mode, 0, 2);
	if(turn_based_mode == m_tb_preference)
		return;
	m_tb_preference = turn_based_mode;
	if(m_in_combat && combatMode() != preferredCombatMode() && !m_enemy_turn)
		setCombatMode(preferredCombatMode());
}

bool SinglePlayerMode::detectHostilities() const {
	// Combat starts when you attack or are attacked (Manual p.30): a living hostile that has
	// acquired a player-side target.
	for(int n = 0; n < m_world.entityCount(); n++) {
		const ThinkingEntity *ent = m_world.refEntity<ThinkingEntity>(n);
		if(!ent || ent->isDead() || ent->factionId() <= 0)
			continue;
		// MEASURED (retail4 R4.7): hostiles engaged when END CMBT was pressed keep fighting in
		// real time without restarting combat (pruned once they drop their PC target)
		if(std::find(m_end_combat_ignored.begin(), m_end_combat_ignored.end(), ent->ref()) !=
		   m_end_combat_ignored.end())
			continue;
		if(const auto *brain = dynamic_cast<const ActorBrain *>(ent->AI())) {
			EntityRef tref = brain->target();
			const ThinkingEntity *tgt = tref ? m_world.refEntity<ThinkingEntity>(tref) : nullptr;
			if(tgt && !tgt->isDead() && tgt->factionId() == 0)
				return true;
		}
	}
	// A PC attacking a hostile engages it (its brain targets the attacker on impact), so PC
	// attacks are covered by the check above; shooting at empty ground starts no combat.
	return false;
}

void SinglePlayerMode::noteEngagedHostiles() {
	for(int n = 0; n < m_world.entityCount(); n++) {
		const ThinkingEntity *ent = m_world.refEntity<ThinkingEntity>(n);
		if(!ent || ent->isDead() || ent->factionId() <= 0)
			continue;
		const auto *brain = dynamic_cast<const ActorBrain *>(ent->AI());
		const ThinkingEntity *tgt =
			brain && brain->target() ? m_world.refEntity<ThinkingEntity>(brain->target()) : nullptr;
		if(!tgt || tgt->isDead() || tgt->factionId() != 0)
			continue;
		if(std::find(m_combat_engaged.begin(), m_combat_engaged.end(), ent->ref()) ==
		   m_combat_engaged.end())
			m_combat_engaged.push_back(ent->ref());
	}
}

bool SinglePlayerMode::engagedHostileAlive() const {
	for(const EntityRef &ref : m_combat_engaged) {
		const Actor *actor = m_world.refEntity<Actor>(ref);
		if(actor && !actor->isDead() && !actor->isDying() && actor->factionId() > 0)
			return true;
	}
	return false;
}

void SinglePlayerMode::flushTBKillXP() {
	int pool = m_tb_kill_xp_pool;
	m_tb_kill_xp_pool = 0;
	if(pool > 0)
		awardKillXP(pool);
}

void SinglePlayerMode::updateCombatState(double time_diff) {
	// END CMBT's ignored hostiles count again once they have dropped their PC target
	m_end_combat_ignored.erase(
		std::remove_if(m_end_combat_ignored.begin(), m_end_combat_ignored.end(),
					   [&](EntityRef ref) {
						   const ThinkingEntity *ent = m_world.refEntity<ThinkingEntity>(ref);
						   const auto *brain = ent ? dynamic_cast<const ActorBrain *>(ent->AI()) : nullptr;
						   const ThinkingEntity *tgt = brain && brain->target() ?
														   m_world.refEntity<ThinkingEntity>(brain->target()) :
														   nullptr;
						   return !ent || ent->isDead() || !tgt || tgt->isDead() || tgt->factionId() != 0;
					   }),
		m_end_combat_ignored.end());
	bool hostile = detectHostilities();
	if(hostile) {
		m_combat_quiet_time = 0.0;
		if(!m_in_combat) {
			m_in_combat = true;
			if(m_tb_preference != 0 && !isTurnBasedMode(combatMode())) {
				pushToast("Combat!");
				setCombatMode(preferredCombatMode());
			}
		}
		noteEngagedHostiles();
		return;
	}
	if(!m_in_combat) {
		// Not in combat: always CTB (covers saves made in a TB mode).
		if(isTurnBasedMode(combatMode()) && !m_enemy_turn)
			setCombatMode(CombatMode::ctb);
		return;
	}
	// MEASURED (FINDINGS R3.6): an engaged hostile that leaves sight (its brain drops the
	// target) does not end combat; it lasts until the engaged hostiles are dead or END CMBT.
	if(engagedHostileAlive()) {
		m_combat_quiet_time = 0.0;
		return;
	}
	m_combat_quiet_time += time_diff;
	// MEASURED (FINDINGS §14): back to real time within ~1 s of the last enemy dying.
	if(m_combat_quiet_time >= retail_end_combat_delay && !m_enemy_turn) {
		m_in_combat = false;
		m_combat_engaged.clear();
		if(isTurnBasedMode(combatMode())) {
			setCombatMode(CombatMode::ctb);
			pushToast("Combat over");
		}
	}
}

bool SinglePlayerMode::requestEndCombat() {
	if(m_enemy_turn)
		return false;
	// MEASURED (FINDINGS R3.6): END CMBT ends combat at once, even with a hostile in plain view,
	// which then stays passive in real time. It never refuses: the locale has no "wish to
	// continue" string and the WEndCombat widget only draws end_turn / other_turn (bin4).
	// MEASURED (retail4 R4.7): hostiles attacking at that moment keep attacking in real time.
	vector<EntityRef> in_view;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const ThinkingEntity *ent = m_world.refEntity<ThinkingEntity>(n);
		if(!ent || ent->isDead() || ent->factionId() <= 0)
			continue;
		const auto *brain = dynamic_cast<const ActorBrain *>(ent->AI());
		const ThinkingEntity *tgt =
			brain && brain->target() ? m_world.refEntity<ThinkingEntity>(brain->target()) : nullptr;
		if(!tgt || tgt->isDead() || tgt->factionId() != 0)
			continue;
		in_view.push_back(ent->ref());
	}
	for(const EntityRef &ref : in_view)
		if(std::find(m_end_combat_ignored.begin(), m_end_combat_ignored.end(), ref) ==
		   m_end_combat_ignored.end())
			m_end_combat_ignored.push_back(ref);
	m_in_combat = false;
	m_combat_quiet_time = 0.0;
	m_combat_engaged.clear();
	if(isTurnBasedMode(combatMode()))
		setCombatMode(CombatMode::ctb);
	pushToast("Combat ended");
	return true;
}

void SinglePlayerMode::setCombatMode(CombatMode mode) {
	if(mode == CombatMode::real_time)
		mode = CombatMode::ctb; // retail has no AP-free combat mode
	campaignState().combat_mode = mode;
	if(!isTurnBasedMode(mode)) {
		flushTBKillXP();
		m_enemy_turn = false;
		m_enemy_turn_timer = 0.0;
		m_enemy_turn_queue.clear();
		m_enemy_turn_idx = 0;
		m_enemy_unit_timer = 0.0;
		m_enemy_unit_elapsed = 0.0;
		m_enemy_turn_ap.clear();
		m_itb_pc_queue.clear();
		m_itb_pc_idx = 0;
		m_itb_unified_queue.clear();
		m_itb_unified_idx = 0;
	}
	if(mode != CombatMode::real_time) {
		auto client_it = m_clients.find(0);
		if(client_it != m_clients.end()) {
			for(const auto &pc_entry : client_it->second.pcs) {
				SoldierRPG &rpg = soldierRPG(pc_entry.character().name());
				float eff_max = effectiveMaxAP(rpg);
				// Retail keeps the AP left when combat ends (FINDINGS §14): no refill into CTB.
				if(rpg.ap <= 0.0f && isTurnBasedMode(mode))
					rpg.ap = eff_max;
				else
					rpg.ap = min(rpg.ap, eff_max);
			}
		}
	}
	if(mode == CombatMode::itb) {
		buildITBUnifiedQueue();
		if(!m_itb_unified_queue.empty())
			advanceITBUnifiedTurn();
	}
	if(mode == CombatMode::real_time)
		pushToast("Combat Mode: Real-Time");
	else if(mode == CombatMode::ctb)
		pushToast("Combat Mode: Continuous Turn-Based (CTB)");
	else if(mode == CombatMode::itb)
		pushToast("Combat Mode: Individual Turn-Based (ITB)");
	else
		pushToast("Combat Mode: Squad Turn-Based (STB)");
}

CombatMode SinglePlayerMode::cycleCombatMode() {
	int next = (m_tb_preference + 1) % 3;
	m_tb_preference = next;
	pushToast(next == 0 ? "Turn Based: Off (CTB)" :
			  next == 1 ? "Turn Based: Individual" :
						  "Turn Based: Squad");
	if(!m_enemy_turn && combatMode() != preferredCombatMode())
		setCombatMode(preferredCombatMode());
	return combatMode();
}

CombatMode SinglePlayerMode::combatMode() const { return campaignState().combat_mode; }

bool SinglePlayerMode::toggleSneak() {
	if(!m_pc)
		return false;
	Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef());
	SoldierRPG *rpg = activeSoldierRPG();
	if(!actor || actor->isDead() || !rpg)
		return false;

	if(!rpg->sneaking) {
		// reason.txt log_cannotSneak "You cannot sneak." (BOS.exe 0x5447d5: skill value <= 0)
		if(rpg->skills[(int)SkillId::sneak] <= 0) {
			pushToast("You cannot sneak.");
			return false;
		}
		// reason.txt log_failedSneak "You cannot sneak while enemies can detect you." (§3.12 row 220)
		for(int n = 0; n < m_world.entityCount(); n++) {
			Actor *other = m_world.refEntity<Actor>(n);
			if(other && !other->isDead() && other != actor &&
			   m_world.factionsHostile(other->factionId(), actor->factionId()) &&
			   other->canSee(actor->ref())) {
				pushToast("You cannot sneak while enemies can detect you.");
				return false;
			}
		}
	}
	// Retail `sneak` action: 2 AP (BOS.exe ActionTypes).
	if(!spendAP(float(ap_cost::sneak())))
		return rpg->sneaking;
	rpg->sneaking = !rpg->sneaking;
	if(actor->canChangeStance())
		actor->setOrder(POrder(new ChangeStanceOrder(rpg->sneaking ? Stance::crouch : Stance::stand)),
						true);
	pushToast(m_pc->character().name() + (rpg->sneaking ? " entered Sneak mode" : " exited Sneak mode"));
	return rpg->sneaking;
}

bool SinglePlayerMode::toggleOverwatch() {
	if(!m_pc)
		return false;
	Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef());
	SoldierRPG *rpg = activeSoldierRPG();
	if(!actor || actor->isDead() || !rpg)
		return false;

	// fin28: the overwatch command (dispatcher 0x576819) only arms: AP / max AP (vfunc 0x5a4)
	// below 1.0 -> log_overwatchRequiresAP; else log_overwatchEnabled, vfunc 0x808(1) (+0xfe8)
	// and the unit's turn ends (0x5072c0, TB / ITB only). Nothing disarms it but the unit's next
	// turn start (0x509bd0 -> 0x808(0)) and its next attack (0x54dc40)
	if(rpg->overwatch)
		return true;
	// Manual p.18: Overwatch is a TB button that "can only be selected at the beginning of a
	// character's turn"
	if(!isTurnBasedMode(combatMode())) {
		pushToast("Overwatch is only available in turn-based combat");
		return false;
	}
	if(m_enemy_turn)
		return false;
	if(!retailOverwatchArms(rpg->ap, float(effectiveMaxAP(*rpg)))) {
		pushToast(m_pc->character().name() + " requires full action points for Overwatch");
		return false;
	}
	rpg->overwatch = true;
	pushToast(m_pc->character().name() + " Overwatch ON");
	endUnitTurnForOverwatch();
	return true;
}

// fin28: 0x5072c0 after arming: the unit's turn ends (0x50a1a0 clears its +0xb2 0x40 bit); when
// no unit of the side has its turn left the next side's turn starts. ITB: the next unit's turn.
// Squad TB: FreeFT's squad units have no turn of their own (End Turn ends the squad's), so the
// squad's turn passes once every living, conscious member is armed.
void SinglePlayerMode::endUnitTurnForOverwatch() {
	CombatMode mode = combatMode();
	if(mode == CombatMode::itb) {
		endTurn();
		return;
	}
	if(mode != CombatMode::turn_based)
		return;
	auto client_it = m_clients.find(0);
	if(client_it == m_clients.end())
		return;
	for(const auto &pc_entry : client_it->second.pcs) {
		const Actor *a = m_world.refEntity<Actor>(pc_entry.entityRef());
		const SoldierRPG &r = soldierRPG(pc_entry.character().name());
		if(a && !a->isDead() && !a->isDying() && !r.unconscious && !r.overwatch)
			return;
	}
	endTurn();
}

bool SinglePlayerMode::sentryOwnTurn(int pc_index) const {
	CombatMode mode = combatMode();
	if(!isTurnBasedMode(mode))
		return true; // 0x570be0: always outside TB / ITB
	if(m_enemy_turn)
		return false;
	const PlayableCharacter *p = pcAt(pc_index);
	if(!p)
		return false;
	// arming overwatch ended the unit's turn (0x5072c0 -> 0x50a1a0)
	if(const SoldierRPG *r = soldierRPGForEntity(p->entityRef()); r && r->overwatch)
		return false;
	return mode != CombatMode::itb || pc_index == m_active_pc;
}

// fin28: 0x509bd0, the start of a side's turn: every unit of the side is disarmed (0x808(0))
void SinglePlayerMode::disarmOverwatch(EntityRef unit) {
	if(SoldierRPG *rpg = soldierRPGForEntity(unit))
		rpg->overwatch = false;
}

// fin28: the attack's AP part of 0x54dc40 (actor vfunc 0x4c4, run by the attack animation's
// fire event 0x5e2cc8): off the unit's turn (0x7fc) with overwatch armed (0x80c) the attack
// costs nothing. Then, with Twitch Gamer (perk 98, +0xf22) and a world-RNG roll below 0.02
// outside MP (0x7c9), the log shows log_twitchGamer and the attack costs nothing either;
// otherwise overwatch is disarmed (0x808(0)). FreeFT charges an attack when it is ordered, so
// the Twitch Gamer roll gives that charge back.
void SinglePlayerMode::onRetailAttack(EntityRef unit, float charged_ap) {
	PCIndex pc_idx = findPC(unit);
	SoldierRPG *rpg = isValidIndex(pc_idx) ? soldierRPGForEntity(unit) : nullptr;
	if(!rpg)
		return;
	if(rpg->overwatch && !sentryOwnTurn(pc_idx.pc_id))
		charged_ap = 0.0f; // the overwatch shot was free
	if(combatMode() == CombatMode::real_time)
		charged_ap = 0.0f;
	bool twitch = perkRank(*rpg, "Twitch Gamer") > 0 &&
				  retailTwitchGamerKeeps(float(m_world.retailRand15()));
	if(!twitch) {
		rpg->overwatch = false;
		return;
	}
	if(charged_ap > 0.0f)
		rpg->ap = min(effectiveMaxAP(*rpg), rpg->ap + charged_ap);
	string user = combat_text::actorName(m_world.refEntity<Actor>(unit));
	string text = locale::get("log_twitchGamer", "<user> displays some twitch gamer skills.");
	for(size_t pos; (pos = text.find("<user>")) != string::npos;)
		text.replace(pos, 6, user);
	combat_text::post(text, combat_text::MsgClass::status);
}

bool SinglePlayerMode::throwGrenade(const float3 &target_pos) {
	if(!m_pc)
		return false;
	Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef());
	const SoldierRPG *rpg = activeSoldierRPG();
	if(!actor || actor->isDead() || (rpg && rpg->unconscious))
		return false;

	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	int grenade_entry_id = -1;
	string grenade_type, grenade_proto;
	static const char *s_known_grenades[] = {
		"frag_grenade", "plasma_grenade", "pulse_grenade",
		"flash_grenade", "molotov",
	};
	for(int idx = 0; idx < inv.size(); idx++) {
		const auto &entry = inv[idx];
		if(entry.count <= 0)
			continue;
		string id_lo = toLower(entry.item.id());
		bool matched = false;
		for(const char *kg : s_known_grenades) {
			if(id_lo == kg) {
				matched = true;
				break;
			}
		}
		if(!matched &&
		   (id_lo.find("grenade") != string::npos || id_lo.find("molotov") != string::npos))
			matched = true;
		if(matched) {
			grenade_entry_id = idx;
			grenade_type = id_lo;
			grenade_proto = entry.item.id();
			break;
		}
	}
	if(grenade_entry_id == -1) {
		pushToast("No grenades in inventory!");
		return false;
	}

	{
		// Retail grenade modes (entities.jsonl): flash grenade = "Throw" (3 AP), every other
		// grenade = "Throw Expensive" (6 AP). Fast Shot: -1 AP for thrown weapons.
		int throw_ap = grenade_type.find("flash") != string::npos ?
						   retailActionCost("Throw", 3) :
						   retailActionCost("Throw Expensive", 6);
		if(rpg && hasTrait(*rpg, "Fast Shot"))
			throw_ap = max(1, throw_ap - 1);
		if(!spendAP(float(throw_ap)))
			return false;
	}

	inv.remove(grenade_entry_id, 1);

	int throwing_skill = rpg ? rpg->skills[(int)SkillId::throwing] : 35;
	float max_range = 24.0f + float(throwing_skill) * 0.15f;
	if(rpg && hasPerkName(*rpg, "Heave Ho!"))
		max_range *= 1.0f + 0.25f * float(perkRank(*rpg, "Heave Ho!"));
	float3 start_pos = actor->pos();
	float3 delta = target_pos - start_pos;
	float dist = length(delta);
	float3 clamped_target =
		(dist > max_range && dist > 0.001f) ? (start_pos + (delta / dist) * max_range) : target_pos;

	// Scatter on missed Throwing skill roll (skills[4])
	bool scattered = false;
	float roll = m_world.random() * 100.0f;
	if(roll >= float(clamp(throwing_skill, 5, 95))) {
		scattered = true;
		float angle = m_world.random() * 6.2831853f;
		float scatter_dist = 1.5f + m_world.random() * 4.5f;
		clamped_target.x += std::cos(angle) * scatter_dist;
		clamped_target.z += std::sin(angle) * scatter_dist;
	}

	PendingGrenade grenade;
	grenade.start_pos = start_pos;
	grenade.target_pos = clamped_target;
	grenade.cur_pos = grenade.start_pos;
	grenade.elapsed = 0.0f;
	grenade.duration = 0.65f;
	// No skill or perk damage scaling: Demolition Expert / Crazy Bomber only change trap rolls
	// in retail (BOS.exe 0x5ce82d, 0x5cf3b0); Pyromaniac fire x1.15 is applied on impact.
	grenade.damage_mult = 1.0f;
	grenade.source_ref = actor->ref();
	grenade.grenade_type = grenade_type;
	grenade.proto_id = grenade_proto;
	m_grenades.push_back(grenade);

	string label = "Frag grenade";
	if(grenade_type.find("plasma") != string::npos)
		label = "Plasma grenade";
	else if(grenade_type.find("pulse") != string::npos)
		label = "Pulse grenade";
	else if(grenade_type.find("flash") != string::npos)
		label = "Flash grenade";
	else if(grenade_type.find("molotov") != string::npos)
		label = "Molotov";
	pushToast(label + (scattered ? " thrown (scattered)!" : " thrown!"));
	return true;
}

int SinglePlayerMode::aimZone(const Actor *actor) const {
	const SoldierRPG *rpg = actor ? soldierRPGForEntity(actor->ref()) : activeSoldierRPG();
	if(rpg) {
		if(hasTrait(*rpg, "Fast Shot"))
			return 0;
		return clamp(rpg->aim_zone, 0, 5);
	}
	return clamp(m_aim_zone, 0, 5);
}

void SinglePlayerMode::setAimZone(int zone, const Actor *actor) {
	int clamped = clamp(zone, 0, 5);
	SoldierRPG *rpg = actor ? soldierRPGForEntity(actor->ref()) : activeSoldierRPG();
	if(rpg) {
		if(hasTrait(*rpg, "Fast Shot"))
			clamped = 0;
		rpg->aim_zone = clamped;
	}
	if(!actor || (m_pc && actor->ref() == m_pc->entityRef()))
		m_aim_zone = clamped;
}

Actor *SinglePlayerMode::vehicleDriver() {
	if(!m_vehicle.active)
		return nullptr;
	auto riding = [&](int idx) -> Actor * {
		PlayableCharacter *p = idx >= 0 && idx < pcCount() ? pcAt(idx) : nullptr;
		Actor *a = p ? m_world.refEntity<Actor>(p->entityRef()) : nullptr;
		return a && !a->isDead() && isOneOf(idx, m_vehicle.passenger_pcs) ? a : nullptr;
	};
	if(Actor *a = riding(m_active_pc))
		return a;
	for(int idx : m_vehicle.passenger_pcs)
		if(Actor *a = riding(idx))
			return a;
	return nullptr;
}

int SinglePlayerMode::vehicleHullArmourDamage(float raw_damage) const {
	const auto &spec = VehicleSpec::forType(VehicleSpec::canonicalType(m_vehicle.type));
	int after_dt = max(0, int(std::round(raw_damage)) - spec.armor_dt);
	int dmg = int(std::round(float(after_dt) * (1.0f - spec.armor_dr)));
	return after_dt > 0 && dmg == 0 ? 1 : dmg;
}

bool SinglePlayerMode::applyVehicleHullDamage(EntityRef pc_ref, float raw_damage) {
	if(!m_vehicle.active || raw_damage <= 0.0f)
		return false;
	const SoldierRPG *rpg = soldierRPGForEntity(pc_ref);
	if(!rpg || !rpg->in_vehicle)
		return false;

	float eff_damage = raw_damage;

	syncVehicleInstanceFromState();
	m_vehicle_inst.takeHullDamage(max(1, int(std::round(eff_damage))), false);
	m_vehicle.hp = m_vehicle_inst.hp;

	if(m_vehicle.hp <= 0 || m_vehicle_inst.destroyed) {
		float3 blast_pos = m_vehicle.pos;
		string destroyed_type = m_vehicle.type;

		audio::playSound("bigexplode", 1.0f);
		pushToast(destroyed_type + " destroyed! Crew ejected!");

		m_vehicle.active = false;
		m_vehicle.ram_cooldown = 0.0;
		m_vehicle.passenger_pcs.clear();
		m_vehicle_inst.hp = 0;
		m_vehicle_inst.destroyed = true;
		m_vehicle_inst.speed = 0.0f;
		m_vehicle_inst.seats.assign(m_vehicle_inst.spec().seat_capacity, EntityRef());
		if(m_parked_vehicle_zone) {
			if(Trigger *vz = m_world.refEntity<Trigger>(m_parked_vehicle_zone))
				vz->setActive(false);
		}

		auto &camp = campaignState();
		camp.vehicle = "";
		camp.vehicle_hp = -1;

		static const float3 s_eject_offsets[6] = {
			float3(0.0f, 0.0f, 0.0f),  float3(4.0f, 0.0f, 0.0f),
			float3(-4.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 4.0f),
			float3(0.0f, 0.0f, -4.0f), float3(4.0f, 0.0f, 4.0f),
		};
		int slot = 0;
		for(int i = 0; i < pcCount(); i++) {
			PlayableCharacter *p = pcAt(i);
			if(!p)
				continue;
			SoldierRPG &member_rpg = soldierRPG(p->character().name());
			if(!member_rpg.in_vehicle)
				continue;
			member_rpg.in_vehicle = false;
			if(Actor *pax = m_world.refEntity<Actor>(p->entityRef())) {
				if(!pax->isDead()) {
					float3 dest = blast_pos + s_eject_offsets[min(slot, 5)];
					FBox dest_box(dest, dest + pax->bboxSize());
					if(m_world.isInside(dest_box))
						pax->setPos(dest);
					else
						pax->setPos(blast_pos);
					pax->fixPosition();
					pax->setOrder(POrder(new IdleOrder()), true);
					slot++;
				}
			}
		}

		// Retail (0x588d90 -> 0x58d2a0): the wreck stays and the crew is ejected beside it
		// unhurt (FINDINGS R5.1, m09: Farsight / Mick / Stitch kept their HP). FreeFT's 35-point
		// blast over 18 units is not retail and was removed.
	}
	return true;
}

bool SinglePlayerMode::fireVehicleCannon(const float3 &target_pos) {
	if(!m_pc)
		return false;
	Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef());
	SoldierRPG *rpg = activeSoldierRPG();
	if(!actor || actor->isDead() || !rpg || !rpg->in_vehicle || !m_vehicle.active)
		return false;
	if(!m_vehicle.has_cannon) {
		pushToast(m_vehicle.type + " has no mounted cannon!");
		return false;
	}
	if(m_vehicle.cannon_ammo <= 0) {
		// reason.txt log_noAmmoLeft (retail tank shells are 75mm Tank Shell items)
		pushToast(locale::get("log_noAmmoLeft", "No ammunition left."));
		return false;
	}
	float range = distance(m_vehicle.pos, target_pos);
	if(range > 65.0f) {
		pushToast("Target out of cannon range (max 65m)!");
		return false;
	}
	{
		float3 start = m_vehicle.pos + float3(0.0f, 5.0f, 0.0f);
		float3 end = target_pos + float3(0.0f, 3.0f, 0.0f);
		float seg_len = distance(start, end);
		if(seg_len > 2.0f) {
			Intersection hit = m_world.trace(
				Segment3F(start, end), {Flags::wall_tile | Flags::door | Flags::occluding, actor->ref()});
			if(hit && hit.distance() + 2.0f < seg_len) {
				pushToast("Cannon line of sight blocked!");
				return false;
			}
		}
	}

	if(!spendAP(4.0f))
		return false;
	m_vehicle.cannon_ammo = max(0, m_vehicle.cannon_ammo - 1);
	m_vehicle_inst.aimTurretAt(target_pos, 1.0f);
	m_vehicle_inst.cannon_ammo = m_vehicle.cannon_ammo;

	float cannon_dmg = 110.0f;
	if(m_vehicle.type == "Tank")
		cannon_dmg = 140.0f;
	else if(m_vehicle.type == "NukeAPC")
		cannon_dmg = 130.0f;
	// (Gunner is a +10 hit term in retail, not a damage multiplier.)

	constexpr float blast_radius = 24.0f;
	for(int n = 0; n < m_world.entityCount(); n++) {
		Actor *other = m_world.refEntity<Actor>(n);
		if(!other || other->factionId() <= 0 || other->isDead())
			continue;
		float d = min(distance(other->pos(), target_pos),
					  distance(other->boundingBox().center(), target_pos));
		if(d <= blast_radius) {
			float3 dir = other->pos() - target_pos;
			float len = length(dir);
			float3 force = len > 0.001f ? (dir / len) * 28.0f : float3(0.0f, 12.0f, 0.0f);
			other->onImpact(DamageType::explosive, cannon_dmg, force, actor->ref());
		}
	}

	audio::playSound("bigexplode", 1.0f);
	pushToast(m_vehicle.type + " cannon fired! (" + std::to_string(m_vehicle.cannon_ammo) +
			  " shells left)");
	return true;
}

void SinglePlayerMode::customizeLeader(const string &name, int s, int p, int e, int c, int i, int a,
									   int l, int tag0, int tag1, int tag2) {
	auto &state = campaignState();
	if(state.squad_roster.empty())
		state.squad_roster.push_back("Rex");

	string old_name = state.squad_roster[0];
	string leader_name = name.empty() ? old_name : name;
	if((int)leader_name.size() > Character::max_name_size)
		leader_name.resize(Character::max_name_size);

	if(leader_name != old_name) {
		SoldierRPG prev = soldierRPG(old_name);
		state.squad_roster[0] = leader_name;
		state.soldiers[leader_name] = std::move(prev);

		auto client_it = m_clients.find(0);
		if(client_it != m_clients.end() && !client_it->second.pcs.empty()) {
			auto &pc0 = client_it->second.pcs[0];
			EntityRef ref = pc0.entityRef();
			int cls = pc0.classId();
			pc0 = PlayableCharacter(Character(leader_name, "CORE_prefab2", "male"), cls);
			pc0.setEntityRef(ref);
			client_it->second.nick_name = leader_name;
			m_pc = pc(PCIndex(0, m_active_pc));
		}
	}

	SoldierRPG &rpg = soldierRPG(leader_name);
	rpg.str = s;
	rpg.per = p;
	rpg.end = e;
	rpg.cha = c;
	rpg.intel = i;
	rpg.agi = a;
	rpg.lck = l;
	applyTraitSpecialModifiers(rpg);
	clampRacialStats(rpg);
	recalcMaxAP(rpg);
	rpg.ap = effectiveMaxAP(rpg);
	rpg.level_hp = retailLevelHP(rpg);

	if(PlayableCharacter *p0 = pcAt(0)) {
		if(Actor *leader_actor = m_world.refEntity<Actor>(p0->entityRef());
		   leader_actor && !leader_actor->isDead()) {
			int new_max_hp = soldierMaxHP(leader_actor, &rpg);
			leader_actor->setMaxHitPoints(new_max_hp);
			leader_actor->setHitPoints(new_max_hp);
		}
	}

	rpg.tag_skills.clear();
	int tags[3] = {tag0, tag1, tag2};
	for(int t = 0; t < 3; t++) {
		int idx = tags[t];
		if(idx < 0 || idx >= SoldierRPG::skill_count)
			continue;
		bool duplicate = false;
		for(int prev = 0; prev < t; prev++) {
			if(tags[prev] == idx) {
				duplicate = true;
				break;
			}
		}
		if(!duplicate)
			rpg.tag_skills.push_back(idx);
	}
	// Skills derive from SPECIAL + tags + traits (retail creation has no bought points)
	retailInitSkills(rpg);

	pushToast("Character profile updated!");
}

bool SinglePlayerMode::disarmNearbyTrap() {
	if(!m_pc)
		return false;
	Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef());
	SoldierRPG *rpg = activeSoldierRPG();
	if(!actor || actor->isDead() || !rpg)
		return false;

	Trigger *best_trap = nullptr;
	float best_dist = 24.0f;
	FBox actor_box = actor->boundingBox();
	for(int n = 0; n < m_world.entityCount(); n++) {
		Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(!trigger || trigger->classId() != TriggerClassId::trap_zone || !trigger->isActive() ||
		   trigger->tag() == "PlayerMine" || !isTrapDetected(trigger->ref()))
			continue;
		float d = distance(actor_box, trigger->boundingBox());
		if(d <= best_dist) {
			best_dist = d;
			best_trap = trigger;
		}
	}
	// Traps set with items (mines, timer charges, item traps) are closer: disarm those
	if(disarmPlacedMine(actor, *rpg, best_trap ? best_dist : 24.0f))
		return true;
	if(!best_trap)
		return false;

	// Retail disarm roll (BOS.exe 0x5d0750, retail_effects.h) with the map trap's retail
	// Difficulty and Skill Roll (converter; set by the map's side, never the squad's)
	RetailDisarmParams params;
	params.traps_skill = rpg->skills[(int)SkillId::traps];
	params.difficulty = best_trap->trapDifficulty();
	params.skill_roll = best_trap->trapSkillRoll();
	params.demolition_expert = hasPerkName(*rpg, "Demolition Expert");
	params.crazy_bomber = hasPerkName(*rpg, "Crazy Bomber");
	auto cf_traits = retailCritFailTraits(*rpg);
	params.jinxed = cf_traits.doubled;
	params.can_crit_fail = cf_traits.can_crit_fail;
	int diff = 0;
	auto outcome = retailDisarmTrap(params, rollD100(m_world), rollD100(m_world), &diff);
	string trap_name = best_trap->tag().empty() ? string("trap") : best_trap->tag();

	if(outcome == RetailDisarmOutcome::boggled) {
		pushToast("Boggled by the complexity of the " + trap_name + "."); // log_trapFailWarning
		return true;
	}
	if(outcome == RetailDisarmOutcome::failed) {
		pushToast("Failed to disarm the " + trap_name + "."); // log_trapFailDisarm
		return true;
	}
	if(outcome == RetailDisarmOutcome::disarmed) {
		best_trap->setActive(false);
		m_detected_traps.erase(best_trap->ref().index());
		// Retail bug S10: retail needed an xpflag no trap has, so it awarded nothing; fixed
		int xp = retailDisarmXP(true, diff, params.difficulty, /*xp_given*/ false);
		if(xp > 0)
			awardXP(xp, "Trap disarmed", actor->ref()); // Reason XP: the user only (0x62d940)
		// (FreeFT's invented "recover a Frag Grenade at Traps >= 55" is removed)
		pushToast("Disarmed the " + trap_name + "."); // log_trapDisarm
		return true;
	}

	// Critical failure: "fumbles carelessly and sets off the <thing>"
	int dmg = best_trap->damage() > 0 ? best_trap->damage() : 35;
	if(!detonateRetailMapTrap(*best_trap))
		actor->onImpact(DamageType::explosive, float(dmg), float3(0.0f, 8.0f, 0.0f),
						best_trap->ref());
	best_trap->setActive(false);
	m_detected_traps.erase(best_trap->ref().index());
	pushToast("Fumbled carelessly and set off the " + trap_name + "!");
	return true;
}

bool SinglePlayerMode::disarmPlacedMine(Actor *actor, SoldierRPG &rpg, float max_dist) {
	int best = -1;
	float best_dist = max_dist;
	for(int i = 0; i < (int)m_placed_mines.size(); i++) {
		auto &mine = m_placed_mines[i];
		// Only traps the squad knows about: its own (enemies do not set traps in FreeFT)
		if(mine.owner_faction != actor->factionId())
			continue;
		float d = distance(actor->boundingBox(), FBox(mine.pos, mine.pos));
		if(d <= best_dist) {
			best_dist = d;
			best = i;
		}
	}
	if(best == -1)
		return false;
	auto &mine = m_placed_mines[best];
	const OtherItemProto *proto = nullptr;
	if(ProtoIndex pidx = findProto(mine.proto_id.empty() ? string("mine_frag") : mine.proto_id,
								   ProtoId::other);
	   pidx.isValid())
		proto = &static_cast<const OtherItemProto &>(getProto(pidx));
	string trap_name = proto ? proto->name : string("Frag Mine");

	RetailDisarmParams params;
	params.traps_skill = rpg.skills[(int)SkillId::traps];
	params.difficulty = proto && proto->trap ? proto->trap->difficulty : 25;
	params.skill_roll = mine.skill_roll;
	params.own_side = params.same_team = true;
	params.owner = !mine.owner.isValid() || mine.owner == actor->ref();
	params.demolition_expert = hasPerkName(rpg, "Demolition Expert");
	params.crazy_bomber = hasPerkName(rpg, "Crazy Bomber");
	auto cf_traits = retailCritFailTraits(rpg);
	params.jinxed = cf_traits.doubled;
	params.can_crit_fail = cf_traits.can_crit_fail;
	auto outcome = retailDisarmTrap(params, rollD100(m_world), rollD100(m_world));
	if(outcome == RetailDisarmOutcome::boggled) {
		pushToast("Boggled by the complexity of the " + trap_name + ".");
		return true;
	}
	if(outcome == RetailDisarmOutcome::set_off) {
		mine.timed = true;
		mine.armed = true;
		mine.arm_timer = 0.0f;
		pushToast("Fumbled carelessly and set off the " + trap_name + "!");
		return true;
	}
	// Disarmed (a plain failure on the own side's trap still disarms it): the item comes back
	if(proto) {
		auto &inv = const_cast<ActorInventory &>(actor->inventory());
		if(inv.add(Item(findProto(proto->id, ProtoId::other)), 1) == -1)
			m_world.addNewEntity<ItemEntity>(actor->pos(), Item(findProto(proto->id, ProtoId::other)), 1);
	}
	m_placed_mines.erase(m_placed_mines.begin() + best);
	pushToast("Disarmed the " + trap_name + "."); // log_trapDisarm
	return true;
}

bool SinglePlayerMode::toggleNearbySwitch(bool science_skill) {
	if(!m_pc)
		return false;
	Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef());
	SoldierRPG *rpg = activeSoldierRPG();
	if(!actor || actor->isDead())
		return false;

	FBox actor_box = actor->boundingBox();

	// Switches (retail switch.cpp). A Switch, and the Alarm / other usable consoles that the
	// converter also turns into switch zones, is a plain Use: the map's triggers read its state.
	// A ScienceSwitch / PowerNode (0x5b9e30) rolls Science - "Science Difficulty" (0x60fd60):
	// log_failedScience on failure; on success it toggles (0x5bbed0), log_usedScience, and
	// gives clamp(max(difficulty, 25), 15, 150) XP (0x5ba520).
	// FreeFT's invented hack roll (Science >= 45 or clamp(Science + PE + LK, 10, 90)), flat 25 XP
	// and the direct force-barrier / door toggling are gone: barriers and doors change only
	// through the map's triggers.
	Trigger *best_switch = nullptr;
	float best_dist = 24.0f;
	for(int n = 0; n < m_world.entityCount(); n++) {
		Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(!trigger || trigger->classId() != TriggerClassId::switch_zone)
			continue;
		float d = distance(actor_box, trigger->boundingBox());
		if(d <= best_dist) {
			best_dist = d;
			best_switch = trigger;
		}
	}
	if(best_switch) {
		const string &kind = best_switch->targetMap();
		if(kind == "ScienceSwitch" || kind == "PowerNode") {
			// 0x5ba0d9: a broken console (vfunc 0x480 false) only prints log_brokenScience,
			// for a plain Use and the Science skill alike
			if(m_trigger_vm.isSwitchBroken(best_switch->tag())) {
				pushToast(locale::get("log_brokenScience", "Console is destroyed."));
				return true;
			}
			// 0x5ba18c: a plain Use (switch+0x1b0 clear) only prints log_needsScience; the
			// Science skill use 0x5baac0 sets +0x1b0 and calls Use, which then rolls.
			if(!science_skill) {
				pushToast(locale::get("log_needsScience",
									  "A console full of dials and buttons."));
				return true;
			}
			int science = rpg ? rpg->skills[(int)SkillId::science] : 0;
			int difficulty = best_switch->trapDifficulty();
			auto roll = retailSkillRoll(science - difficulty, 0, std::rand() % 100 + 1,
										std::rand() % 100 + 1);
			if(!roll.success) {
				pushToast(locale::get("log_failedScience",
									  "Failed to execute any commands through the console."));
				return true;
			}
			m_trigger_vm.useScriptObject(best_switch->tag());
			// 0x5ba520 xpflag. Retail bug S9: XP only when the flag was already set, so the first
			// use gave none; fixed: XP for the first success only (the flag means "XP given")
			if(!takeObjectXPFlag(best_switch->ref()))
				awardXP(retailSkillXP(max(difficulty, 25)), "Science", actor->ref());
			pushToast(locale::get("log_usedScience", "Console activated."));
			return true;
		}
		m_trigger_vm.useScriptObject(best_switch->tag());
		pushToast("Used " + best_switch->tag());
		return true;
	}

	// Lockpick (skills[8]): unlock closed Door or Container within reach
	Door *best_closed_door = nullptr;
	float best_door_dist = 24.0f;
	Container *best_closed_container = nullptr;
	float best_container_dist = 24.0f;
	for(int n = 0; n < m_world.entityCount(); n++) {
		if(Door *door = m_world.refEntity<Door>(n)) {
			if(!door->isOpened()) {
				float d = distance(actor_box, door->boundingBox());
				if(d <= best_door_dist) {
					best_door_dist = d;
					best_closed_door = door;
				}
			}
		} else if(Container *cont = m_world.refEntity<Container>(n)) {
			if(cont->isLocked() || (!cont->isOpened() && !cont->isAlwaysOpened())) {
				float d = distance(actor_box, cont->boundingBox());
				if(d <= best_container_dist) {
					best_container_dist = d;
					best_closed_container = cont;
				}
			}
		}
	}

	if(best_closed_door && (!best_closed_container || best_door_dist <= best_container_dist)) {
		if(!best_closed_door->isLocked()) {
			best_closed_door->interact(actor);
			pushToast("Opened door.");
			return true;
		}
		string msg = useLockpick(actor, best_closed_door);
		if(!msg.empty())
			pushToast(msg);
		return true;
	}

	if(best_closed_container) {
		if(!best_closed_container->isLocked()) {
			best_closed_container->open();
			pushToast("Opened container.");
			return true;
		}
		string msg = useLockpick(actor, best_closed_container);
		if(!msg.empty())
			pushToast(msg);
		return true;
	}

	return false;
}

bool SinglePlayerMode::disarmOrInteract() {
	if(disarmNearbyTrap())
		return true;
	if(toggleNearbySwitch())
		return true;
	if(boardNearbyVehicle())
		return true;
	if(lootNearbyContainer()) {
		if(m_toasts.size() >= 2 && m_toasts[m_toasts.size() - 2] == "No vehicle nearby")
			m_toasts.erase(m_toasts.end() - 2);
		return true;
	}
	if(lootNearbyCorpse()) {
		// Remove any stale "No vehicle nearby" toast pushed by boardNearbyVehicle()
		if(m_toasts.size() >= 2 && m_toasts[m_toasts.size() - 2] == "No vehicle nearby")
			m_toasts.erase(m_toasts.end() - 2);
		return true;
	}
	return false;
}

bool SinglePlayerMode::lootNearbyContainer() {
	if(!m_pc)
		return false;
	Actor *pc_actor = m_world.refEntity<Actor>(m_pc->entityRef());
	if(!pc_actor || pc_actor->isDead())
		return false;

	Container *best_container = nullptr;
	float best_dist = 12.0f;
	for(int n = 0; n < m_world.entityCount(); n++) {
		Container *c = m_world.refEntity<Container>(n);
		if(!c || c->inventory().empty())
			continue;
		float d = min(distance(pc_actor->pos(), c->pos()),
					  distance(pc_actor->pos(), c->boundingBox().center()));
		if(d <= best_dist) {
			best_dist = d;
			best_container = c;
		}
	}
	if(!best_container)
		return false;
	if(best_container->isLocked()) {
		pushToast("Container is locked! Use Lockpick [E].");
		return false;
	}

	ActorInventory &pc_inv = const_cast<ActorInventory &>(pc_actor->inventory());
	Inventory &cinv = best_container->inventory();
	int looted = 0;
	bool full = false;
	for(int i = cinv.size() - 1; i >= 0; i--) {
		const auto &entry = cinv[i];
		if(entry.item.isDummy() || entry.count <= 0)
			continue;
		int add_count = entry.count;
		if(pc_inv.add(entry.item, add_count) == -1) {
			full = true;
			break;
		}
		cinv.remove(i, entry.count);
		looted++;
	}
	if(!best_container->isOpened())
		best_container->open();

	if(looted > 0) {
		pushToast(full ? ("Looted " + std::to_string(looted) + " item(s) (inventory full)!") :
						 ("Looted " + std::to_string(looted) + " item(s) from container!"));
		return true;
	}
	if(full)
		pushToast("Inventory full!");
	return false;
}

bool SinglePlayerMode::lootNearbyCorpse() {
	if(!m_pc)
		return false;
	Actor *pc_actor = m_world.refEntity<Actor>(m_pc->entityRef());
	if(!pc_actor || pc_actor->isDead())
		return false;

	Actor *best_corpse = nullptr;
	float best_dist = 12.0f;
	for(int n = 0; n < m_world.entityCount(); n++) {
		Actor *a = m_world.refEntity<Actor>(n);
		if(!a || !a->isDead() || a->factionId() <= 0 || a->inventory().empty())
			continue;
		float d = distance(pc_actor->pos(), a->pos());
		if(d <= best_dist) {
			best_dist = d;
			best_corpse = a;
		}
	}
	if(!best_corpse)
		return false;

	ActorInventory &pc_inv = const_cast<ActorInventory &>(pc_actor->inventory());
	ActorInventory &cinv = const_cast<ActorInventory &>(best_corpse->inventory());
	for(int h = 0; h < ActorInventory::num_hands; h++)
		cinv.unequipHand(h); // a weapon keeps its loaded ammo
	cinv.unequip(ItemType::armour);
	int looted = 0;
	bool full = false;
	for(int i = cinv.size() - 1; i >= 0; i--) {
		const auto &entry = cinv[i];
		if(entry.item.isDummy() || entry.count <= 0)
			continue;
		int add_count = entry.count;
		if(pc_inv.add(entry.item, add_count) == -1) {
			full = true;
			break;
		}
		cinv.remove(i, entry.count);
		looted++;
	}

	if(!full)
		best_corpse->clearInventory();
	if(looted > 0) {
		pushToast(full ? ("Looted " + std::to_string(looted) + " item(s) (inventory full)!") :
						 ("Looted " + std::to_string(looted) + " item(s) from corpse!"));
		return true;
	}
	if(full)
		pushToast("Inventory full!");
	return false;
}

static float3 computeFormationOffset(SquadFormation formation, int slot, float heading) {
	if(slot <= 0)
		return float3(0.0f, 0.0f, 0.0f);
	float2 dir = angleToVector(heading);
	float3 fwd(dir.x, 0.0f, dir.y);
	float3 right(-dir.y, 0.0f, dir.x);
	constexpr float spacing = 4.0f;

	switch(formation) {
	case SquadFormation::line: {
		int rank = (slot + 1) / 2;
		float side = (slot % 2 == 1) ? 1.0f : -1.0f;
		return right * (side * float(rank) * spacing);
	}
	case SquadFormation::wedge: {
		int row = (slot + 1) / 2;
		float side = (slot % 2 == 1) ? 1.0f : -1.0f;
		return right * (side * float(row) * spacing) - fwd * (float(row) * spacing);
	}
	case SquadFormation::column:
		return -fwd * (float(slot) * spacing);
	case SquadFormation::box: {
		int col = slot % 2;
		int row = slot / 2;
		return right * (float(col) * spacing) - fwd * (float(row) * spacing);
	}
	}
	return float3(0.0f, 0.0f, 0.0f);
}

void SinglePlayerMode::cycleSquadFormation() {
	switch(m_squad_formation) {
	case SquadFormation::line:
		m_squad_formation = SquadFormation::wedge;
		break;
	case SquadFormation::wedge:
		m_squad_formation = SquadFormation::column;
		break;
	case SquadFormation::column:
		m_squad_formation = SquadFormation::box;
		break;
	case SquadFormation::box:
		m_squad_formation = SquadFormation::line;
		break;
	}
	pushToast(string("Squad Formation: ") + formationName(m_squad_formation));
}

const char *SinglePlayerMode::formationName(SquadFormation f) {
	switch(f) {
	case SquadFormation::line:
		return "Line";
	case SquadFormation::wedge:
		return "Wedge";
	case SquadFormation::column:
		return "Column";
	case SquadFormation::box:
		return "Box";
	}
	return "Wedge";
}

void SinglePlayerMode::cycleSquadStance() {
	switch(m_squad_stance) {
	case SquadStance::aggressive:
		m_squad_stance = SquadStance::defensive;
		break;
	case SquadStance::defensive:
		m_squad_stance = SquadStance::guard;
		break;
	case SquadStance::guard:
		m_squad_stance = SquadStance::follow;
		break;
	case SquadStance::follow:
		m_squad_stance = SquadStance::aggressive;
		break;
	}
	pushToast(string("Squad Stance: ") + stanceName(m_squad_stance));
}

void SinglePlayerMode::setSquadStance(SquadStance st) {
	m_squad_stance = st;
	// The squad-wide stance button sets every character's sentry mode.
	for(int i = 0; i < pcCount(); i++)
		if(const PlayableCharacter *p = pcAt(i))
			soldierRPG(p->character().name()).sentry_mode = -1;
}

static SentryMode sentryFromSquadStance(SquadStance st) {
	switch(st) {
	case SquadStance::aggressive:
		return SentryMode::aggresive;
	case SquadStance::defensive:
	case SquadStance::guard:
		return SentryMode::defensive;
	default:
		return SentryMode::passive;
	}
}

SentryMode SinglePlayerMode::sentryMode(int pc_index) const {
	const PlayableCharacter *p = pcAt(pc_index);
	if(!p)
		return SentryMode::passive;
	auto it = campaignState().soldiers.find(p->character().name());
	if(it == campaignState().soldiers.end() || it->second.sentry_mode < 0)
		return sentryFromSquadStance(m_squad_stance);
	return SentryMode(clamp(it->second.sentry_mode, 0, 2));
}

void SinglePlayerMode::setSentryMode(int pc_index, SentryMode mode) {
	if(const PlayableCharacter *p = pcAt(pc_index)) {
		soldierRPG(p->character().name()).sentry_mode = (int)mode;
		static const char *names[3] = {"Off", "Defensive", "Aggressive"};
		pushToast(p->character().name() + " sentry: " + names[(int)mode]);
	}
}

int SinglePlayerMode::sentryThreshold(int pc_index) const {
	const PlayableCharacter *p = pcAt(pc_index);
	if(!p)
		return sentryThresholdPercent(2);
	auto it = campaignState().soldiers.find(p->character().name());
	return sentryThresholdPercent(it == campaignState().soldiers.end() ? 2 :
																		  it->second.sentry_threshold);
}

void SinglePlayerMode::setSentryThreshold(int pc_index, int level) {
	if(const PlayableCharacter *p = pcAt(pc_index))
		soldierRPG(p->character().name()).sentry_threshold = clamp(level, 0, sentry_threshold_count - 1);
}

bool SinglePlayerMode::sentryAlert(int pc_index) const {
	const PlayableCharacter *p = pcAt(pc_index);
	if(!p)
		return false;
	auto it = campaignState().soldiers.find(p->character().name());
	return it != campaignState().soldiers.end() && it->second.sentry_alert;
}

const char *SinglePlayerMode::stanceName(SquadStance s) {
	switch(s) {
	case SquadStance::aggressive:
		return "Aggressive";
	case SquadStance::defensive:
		return "Defensive";
	case SquadStance::guard:
		return "Guard";
	case SquadStance::follow:
		return "Follow";
	}
	return "Follow";
}

void SinglePlayerMode::moveSquadInFormation(const float3 &dest, bool run) {
	Actor *leader = m_pc ? m_world.refEntity<Actor>(m_pc->entityRef()) : nullptr;
	float heading = leader ? leader->dirAngle() : 0.0f;
	if(leader) {
		float2 delta(dest.x - leader->pos().x, dest.z - leader->pos().z);
		if(length(delta) > 0.5f)
			heading = vectorToAngle(normalize(delta));
	}

	int slot = 1;
	for(int i = 0; i < pcCount(); i++) {
		PlayableCharacter *p = pcAt(i);
		if(!p)
			continue;
		Actor *actor = m_world.refEntity<Actor>(p->entityRef());
		if(!actor || actor->isDead())
			continue;
		const SoldierRPG &rpg = soldierRPG(p->character().name());
		if((rpg.in_vehicle && i != m_active_pc) || rpg.unconscious)
			continue;

		float3 target = dest;
		if(i != m_active_pc) {
			float3 candidate = dest + computeFormationOffset(m_squad_formation, slot++, heading);
			FBox test_box(candidate, candidate + actor->bboxSize());
			if(m_world.isInside(test_box))
				target = candidate;
		}
		int3 dest_i((int)std::lround(target.x), (int)std::lround(target.y),
					(int)std::lround(target.z));
		actor->setOrder(POrder(new MoveOrder(dest_i, run)), true);
	}
}

float SinglePlayerMode::carryWeight(const Actor *actor) const {
	if(!actor)
		return 0.0f;
	return actor->inventory().weight();
}

float SinglePlayerMode::maxCarryWeight(const SoldierRPG &rpg) const {
	// Retail: 25 + 25*ST, Small Frame -50, Strong Back +50/rank, Pack Rat +50
	return float(max(0, retailDerivedStats(rpg).carry_weight));
}

bool SinglePlayerMode::isEncumbered(const Actor *actor) const {
	if(!actor)
		return false;
	const SoldierRPG *rpg = soldierRPGForEntity(actor->ref());
	if(!rpg)
		return false;
	float max_w = maxCarryWeight(*rpg);
	if(effectiveStrength(*rpg, actor) > rpg->str)
		max_w += 25.0f;
	return carryWeight(actor) > max_w;
}

void SinglePlayerMode::recordBunkerVehicles() {
	// Every vehicle left parked on this bunker map (not the one the squad drives out)
	auto &camp = campaignState();
	string key = toLower(string(m_world.mapName()));
	vector<BunkerVehicle> list;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Trigger *tr = m_world.refEntity<Trigger>(n);
		if(!tr || tr->classId() != TriggerClassId::vehicle_zone || !tr->isActive() ||
		   canonicalVehicleType(tr->tag()) == "None (On Foot)")
			continue;
		bool own = tr->ref() == m_parked_vehicle_zone && m_vehicle_initialized;
		if(own && m_vehicle.active)
			continue;
		BunkerVehicle bv;
		bv.type = tr->tag();
		FBox box = tr->boundingBox();
		bv.pos = float3(box.center().x, box.min().y, box.center().z);
		bv.hp = tr->vehicleHP();
		if(own) {
			bv.pos = m_vehicle.pos;
			bv.angle = m_vehicle.dir_angle;
			bv.hp = m_vehicle.hp;
		}
		if(bv.hp == 0)
			continue;
		list.push_back(std::move(bv));
	}
	if(list.empty())
		camp.bunker_vehicles.erase(key);
	else
		camp.bunker_vehicles[key] = std::move(list);
}

void SinglePlayerMode::placeBunkerVehicles() {
	// Retail has no shared motor pool (FINDINGS R5.1): a bunker shows only the vehicles left
	// in it, and the vehicle the squad arrives in.
	auto &camp = campaignState();
	string key = toLower(string(m_world.mapName()));
	auto vehicleBox = [](const float3 &pos) {
		return FBox(float3(pos.x - 6.0f, pos.y, pos.z - 6.0f),
					float3(pos.x + 6.0f, pos.y + 12.0f, pos.z + 6.0f));
	};

	if(auto it = camp.bunker_vehicles.find(key); it != camp.bunker_vehicles.end()) {
		for(const auto &bv : it->second) {
			bool restored = false; // already re-created from a mid-map save (world delta)
			for(int n = 0; n < m_world.entityCount() && !restored; n++) {
				const Trigger *tr = m_world.refEntity<Trigger>(n);
				if(tr && tr->classId() == TriggerClassId::vehicle_zone && tr->isActive()) {
					float3 c = tr->boundingBox().center();
					restored = distance(float2(c.x, c.z), float2(bv.pos.x, bv.pos.z)) < 4.0f;
				}
			}
			if(restored)
				continue;
			PEntity veh_ent(new Trigger(TriggerClassId::vehicle_zone, vehicleBox(bv.pos)));
			if(Trigger *vtr = dynamic_cast<Trigger *>(veh_ent.get())) {
				vtr->setTag(bv.type);
				int max_hp = 0, seats = 0;
				vehicleStatsForType(bv.type, max_hp, seats);
				if(bv.hp > 0)
					vtr->setVehicleHP(min(bv.hp, max_hp), max_hp);
			}
			m_world.addEntity(std::move(veh_ent));
		}
	}
}

void SinglePlayerMode::placeTutorialSquad() {
	// Retail starts a tutorial through the mission start 0x637050 like any map, but the
	// player's arrival list is empty: 0x4f4fb0 picks the SpawnPoint (tut2a-c) or, with none
	// (tut1), only centres the view on the first player-1 unit, and 0x4f5a10 places nobody.
	// The squad is the units the map holds for player 1, each at its map position.
	vector<const Trigger *> own;
	for(auto ref : m_pc_spawn_zones)
		if(const Trigger *tr = m_world.refEntity<Trigger>(ref);
		   tr && tr->tag().starts_with("player_char:"))
			own.push_back(tr);
	if(own.empty())
		return;
	for(int i = 0; i < pcCount(); i++) {
		PlayableCharacter *p = pcAt(i);
		Actor *a = p ? m_world.refEntity<Actor>(p->entityRef()) : nullptr;
		if(!a || i >= (int)own.size())
			continue;
		FBox ob = own[i]->boundingBox();
		a->setPos(float3(ob.center().x, ob.min().y, ob.center().z));
		a->fixPosition();
	}
}

void SinglePlayerMode::placeArrivingSquad(bool with_vehicle) {
	// Arrival (BOS.exe 0x4f4fb0 -> 0x4f5a10 -> 0x4f6720), the one path for every map: the
	// arriving entities (squad members, and the vehicle with its riders) are sorted by vfunc
	// 0x644 (0x4f5980: slot + 1 for a unit, 100 for a vehicle, so the vehicle is last) and each
	// takes the spawn formation slot of its list index (retailSpawnSlotOffset). Riders keep
	// their place inside; everybody else goes through the ring search 0x506660 -> 0x506820 ->
	// 0x505c20 from the slot (the slot itself is never tested; retail bug E4 fixed: for the
	// vehicle it is), members on foot before the
	// vehicle. 0x505c20 tests the entity's registered box: the sprite bbox around the cell
	// (retailCentredBox), against tiles and the other entities' boxes. Afterwards the entity
	// faces away from the spawn point (0x717860 on pos - spawn). veh17 measured it in bunkers
	// (all 11 retail6 B01 cases); the same code places an on-foot squad and a vehicle on any map.
	// Units the map already holds as player characters (mission01's Farsight and Stitch,
	// "player_char:<stem>" zones) are not in the arrival list: they stand where the map puts them.
	auto &camp = campaignState();
	if(m_pc_spawn_zones.empty())
		return;
	const Trigger *spawn = m_world.refEntity<Trigger>(m_arrival_spawn ? m_arrival_spawn : m_pc_spawn_zones[0]);
	if(!spawn)
		return;
	FBox sbox = spawn->boundingBox();
	float3 spawn_pos(sbox.center().x, sbox.min().y, sbox.center().z);
	auto slotPos = [&](int slot) {
		float sx = 0.0f, sz = 0.0f;
		retailSpawnSlotOffset(slot, sx, sz);
		return float3(spawn_pos.x + sx, spawn_pos.y, spawn_pos.z + sz);
	};
	auto faceAway = [&](const float3 &pos, float fallback) {
		float2 d(pos.x - spawn_pos.x, pos.z - spawn_pos.z);
		return length(d) > 1e-4f ? vectorToAngle(d / length(d)) : fallback;
	};

	// Pre-placed player characters of the map
	vector<int> arriving;
	for(int i = 0; i < pcCount(); i++) {
		PlayableCharacter *p = pcAt(i);
		Actor *a = p ? m_world.refEntity<Actor>(p->entityRef()) : nullptr;
		if(!a || a->isDead())
			continue;
		const Trigger *own = nullptr;
		if(const auto *rec = retail::findRecruit(p->character().name())) {
			string stem = toLower(string(rec->ent));
			if(stem.ends_with(".ent"))
				stem.resize(stem.size() - 4);
			for(auto ref : m_pc_spawn_zones)
				if(const Trigger *tr = m_world.refEntity<Trigger>(ref);
				   tr && tr->tag() == "player_char:" + stem)
					own = tr;
		}
		if(own) {
			FBox ob = own->boundingBox();
			a->setPos(float3(ob.center().x, ob.min().y, ob.center().z));
			a->fixPosition();
		} else {
			arriving.push_back(i);
		}
	}

	const string &type = camp.vehicle;
	bool vehicle = with_vehicle && !m_vehicle.active && !m_parked_vehicle_zone && !type.empty() &&
				   canonicalVehicleType(type) != "None (On Foot)" && !arriving.empty();
	VehicleState probe;
	if(vehicle)
		configureVehicleStats(probe, type);
	vector<int> rider_idx, walker_slot;
	for(int k = 0; k < (int)arriving.size(); k++) {
		if(vehicle && (int)rider_idx.size() < probe.seat_capacity)
			rider_idx.push_back(arriving[k]);
		else
			walker_slot.push_back(k);
	}

	// Obstacles: the other entities' retail boxes (arriving squad members don't count until
	// placed; parked vehicles by their sprite box), tiles straight from the grid
	vector<FBox> obstacles;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Entity *e = m_world.refEntity(n);
		if(!e)
			continue;
		if(const Trigger *tr = dynamic_cast<const Trigger *>(e)) {
			if(tr->classId() == TriggerClassId::vehicle_zone && tr->isActive()) {
				FBox tb = tr->boundingBox();
				obstacles.push_back(
					retailCentredBox(float3(tb.center().x, tb.min().y, tb.center().z),
									 float3(retailVehicleSpriteBox(canonicalVehicleType(tr->tag())))));
			}
			continue;
		}
		if(!(e->flags() & Flags::colliding))
			continue;
		bool is_arriving = false;
		for(int i : arriving)
			is_arriving |= pcAt(i)->entityRef() == e->ref();
		if(is_arriving)
			continue;
		float3 size = e->bboxSize();
		if(size.x > 0.0f && size.y > 0.0f && size.z > 0.0f)
			obstacles.push_back(retailCentredBox(e->pos(), size));
	}
	auto occupied = [&](const FBox &box) {
		if(!m_world.isInside(box))
			return true;
		for(const auto &ob : obstacles)
			if(areOverlapping(box, ob))
				return true;
		vector<ObjectRef> found;
		m_world.findAll(found, box, Flags::tile);
		return !found.empty();
	};

	// Members on foot: slot = their index in the arrival list; then the vehicle (index =
	// the list's size)
	for(int k : walker_slot) {
		Actor *a = m_world.refEntity<Actor>(pcAt(arriving[k])->entityRef());
		float3 size(a->sprite().bboxSize()), start = slotPos(k), pos = start;
		if(!retailRingSearch(start, size, 128, occupied, pos))
			pos = start; // 0x4f6ad7: no free cell, the slot itself
		a->setPos(pos);
		a->setDirAngle(faceAway(pos, a->dirAngle()));
		obstacles.push_back(retailCentredBox(pos, size));
	}
	if(!vehicle)
		return;
	// retail bug E4 fixed: the vehicle's slot itself is tested first (retail: from ring 1)
	float3 start = slotPos((int)arriving.size()), pos = start;
	if(!retailRingSearch(start, float3(retailVehicleSpriteBox(canonicalVehicleType(type))), 128,
						 occupied, pos, true))
		pos = start;

	m_vehicle.active = true;
	configureVehicleStats(m_vehicle, type);
	m_vehicle_initialized = true;
	m_vehicle.pos = pos;
	m_vehicle.dir_angle = faceAway(pos, camp.vehicle_angle);
	if(camp.vehicle_hp > 0)
		m_vehicle.hp = clamp(camp.vehicle_hp, 1, m_vehicle.max_hp);
	m_vehicle.ram_cooldown = 0.0;
	m_vehicle.passenger_pcs.clear();
	for(int i : rider_idx) {
		PlayableCharacter *p = pcAt(i);
		Actor *pax = m_world.refEntity<Actor>(p->entityRef());
		soldierRPG(p->character().name()).in_vehicle = true;
		m_vehicle.passenger_pcs.push_back(i);
		pax->setPos(m_vehicle.pos);
		pax->setDirAngle(m_vehicle.dir_angle);
		pax->fixPosition();
	}
	if(m_vehicle.passenger_pcs.empty())
		m_vehicle.active = false;
}

bool SinglePlayerMode::boardNearbyVehicle() {
	if(!m_pc)
		return false;
	Actor *actor = m_world.refEntity<Actor>(m_pc->entityRef());
	SoldierRPG *rpg = activeSoldierRPG();
	if(!actor || actor->isDead() || !rpg)
		return false;

	if(m_vehicle.active || rpg->in_vehicle) {
		static const float3 s_exit_offsets[6] = {
			float3(0.0f, 0.0f, 0.0f),   float3(4.0f, 0.0f, 0.0f),
			float3(-4.0f, 0.0f, 0.0f),  float3(0.0f, 0.0f, 4.0f),
			float3(0.0f, 0.0f, -4.0f),  float3(4.0f, 0.0f, 4.0f),
		};
		int slot = 0;
		for(int i = 0; i < pcCount(); i++) {
			PlayableCharacter *p = pcAt(i);
			if(!p)
				continue;
			SoldierRPG &member_rpg = soldierRPG(p->character().name());
			if(!member_rpg.in_vehicle)
				continue;
			member_rpg.in_vehicle = false;
			m_vehicle_inst.disembark(p->entityRef());
			Actor *pax = m_world.refEntity<Actor>(p->entityRef());
			if(pax && !pax->isDead()) {
				if(i != m_active_pc) {
					float3 offset = s_exit_offsets[min(slot + 1, 5)];
					float3 dest = m_vehicle.active ? (m_vehicle.pos + offset) : (actor->pos() + offset);
					FBox dest_box(dest, dest + pax->bboxSize());
					if(m_world.isInside(dest_box))
						pax->setPos(dest);
					else
						pax->setPos(actor->pos());
					pax->fixPosition();
					pax->setOrder(POrder(new IdleOrder()), true);
					slot++;
				}
			}
		}
		float3 park_pos = m_vehicle.active ? m_vehicle.pos : actor->pos();
		FBox parked_box(float3(park_pos.x - 6.0f, park_pos.y, park_pos.z - 6.0f),
						float3(park_pos.x + 6.0f, park_pos.y + 12.0f, park_pos.z + 6.0f));
		if(Trigger *vz = m_parked_vehicle_zone ? m_world.refEntity<Trigger>(m_parked_vehicle_zone) : nullptr) {
			vz->setBox(parked_box);
			vz->setTag(m_vehicle.type);
			vz->setActive(true);
		} else {
			PEntity veh_ent(new Trigger(TriggerClassId::vehicle_zone, parked_box));
			if(Trigger *vtr = dynamic_cast<Trigger *>(veh_ent.get()))
				vtr->setTag(m_vehicle.type);
			m_parked_vehicle_zone = m_world.addEntity(std::move(veh_ent));
		}

		m_vehicle.pos = park_pos;
		m_vehicle.active = false;
		m_vehicle.ram_cooldown = 0.0;
		m_vehicle.passenger_pcs.clear();
		syncVehicleInstanceFromState();
		pushToast("Disembarked vehicle");
		return true;
	}

	Trigger *best_vehicle = nullptr;
	float best_dist = 28.0f;
	FBox actor_box = actor->boundingBox();
	for(int n = 0; n < m_world.entityCount(); n++) {
		Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(!trigger || trigger->classId() != TriggerClassId::vehicle_zone || !trigger->isActive())
			continue;
		float d = distance(actor_box, trigger->boundingBox());
		if(d <= best_dist) {
			best_dist = d;
			best_vehicle = trigger;
		}
	}

	if(!best_vehicle) {
		pushToast("No vehicle nearby");
		return false;
	}

	string vtype = !best_vehicle->tag().empty() ? best_vehicle->tag() : string("Hummer");
	VehicleState prev_vehicle = m_vehicle;
	bool had_prev = m_vehicle_initialized;
	if(had_prev && best_vehicle->ref() == m_parked_vehicle_zone && prev_vehicle.hp <= 0) {
		pushToast(prev_vehicle.type + " is destroyed!");
		return false;
	}
	// The vehicle left behind keeps its hit points in its own zone
	if(had_prev && best_vehicle->ref() != m_parked_vehicle_zone && !prev_vehicle.type.empty())
		if(Trigger *old_zone = m_parked_vehicle_zone ? m_world.refEntity<Trigger>(m_parked_vehicle_zone)
												   : nullptr)
			old_zone->setVehicleHP(prev_vehicle.hp, prev_vehicle.max_hp);
	m_vehicle.active = true;
	configureVehicleStats(m_vehicle, vtype);
	m_vehicle_requires_repair = best_vehicle->requiresRepair();
	if(best_vehicle->vehicleMaxHP() > 0)
		m_vehicle.max_hp = best_vehicle->vehicleMaxHP();
	if(best_vehicle->vehicleHP() >= 0 && best_vehicle->ref() != m_parked_vehicle_zone) {
		// A parked or map vehicle: its own hit points (.mis "Current Attributes")
		m_vehicle.hp = clamp(best_vehicle->vehicleHP(), 1, m_vehicle.max_hp);
	} else if(had_prev && prev_vehicle.type == m_vehicle.type && prev_vehicle.hp > 0) {
		m_vehicle.hp = clamp(prev_vehicle.hp, 1, m_vehicle.max_hp);
		m_vehicle.cannon_ammo = clamp(prev_vehicle.cannon_ammo, 0, m_vehicle.max_cannon_ammo);
	} else if(!had_prev && !campaignState().vehicle.empty() &&
			  campaignState().vehicle != "None (On Foot)") {
		VehicleState camp_ref;
		configureVehicleStats(camp_ref, campaignState().vehicle);
		if(camp_ref.type == m_vehicle.type) {
			if(campaignState().vehicle_hp > 0)
				m_vehicle.hp = clamp(campaignState().vehicle_hp, 1, m_vehicle.max_hp);
		}
	}
	m_vehicle_initialized = true;
	m_parked_vehicle_zone = best_vehicle->ref();
	m_vehicle.pos = actor->pos();
	m_vehicle.dir_angle = actor->dirAngle();
	m_vehicle.ram_cooldown = 0.0;
	m_vehicle.passenger_pcs.clear();

	// Driver (active PC) first, then other living squad PCs up to seat_capacity
	m_vehicle.passenger_pcs.push_back(m_active_pc);
	rpg->in_vehicle = true;
	int left_behind = 0;
	for(int i = 0; i < pcCount(); i++) {
		if(i == m_active_pc)
			continue;
		PlayableCharacter *p = pcAt(i);
		if(!p)
			continue;
		Actor *pax = m_world.refEntity<Actor>(p->entityRef());
		if(!pax || pax->isDead())
			continue;
		if((int)m_vehicle.passenger_pcs.size() >= m_vehicle.seat_capacity) {
			left_behind++;
			continue;
		}
		soldierRPG(p->character().name()).in_vehicle = true;
		m_vehicle.passenger_pcs.push_back(i);
		pax->setOrder(POrder(new IdleOrder()), true);
		pax->setPos(m_vehicle.pos);
		pax->setDirAngle(m_vehicle.dir_angle);
	}

	campaignState().vehicle = m_vehicle.type;
	syncVehicleInstanceFromState();
	syncVehicleTrunkFromCampaign();
	string board_msg = "Boarded " + vtype + " (" + std::to_string(m_vehicle.passenger_pcs.size()) +
					   "/" + std::to_string(m_vehicle.seat_capacity) + " seats)!";
	if(left_behind > 0)
		board_msg += " (" + std::to_string(left_behind) + " left on foot)";
	pushToast(std::move(board_msg));
	return true;
}

bool SinglePlayerMode::useRadAway(Actor *actor) {
	if(!actor || actor->isDead())
		return false;

	string soldier_name;
	PCIndex pc_idx = findPC(actor->ref());
	if(PlayableCharacter *p = pc(pc_idx))
		soldier_name = p->character().name();
	else if(m_pc)
		soldier_name = m_pc->character().name();
	if(soldier_name.empty())
		return false;

	SoldierRPG &rpg = soldierRPG(soldier_name);
	if(rpg.unconscious)
		return false;
	if(isRobotSoldier(rpg, actor)) {
		pushToast("Robots are immune to radiation!");
		return false;
	}
	auto &inv = const_cast<ActorInventory &>(actor->inventory());

	// Retail RadAway (radPoints -35/-50/-75 over 6 h) and Rad-X (radiationResist +50 for 24 h)
	auto retailEntry = [&](const char *id) {
		ProtoIndex pidx = findProto(id, ProtoId::other);
		if(!pidx.isValid() ||
		   !static_cast<const OtherItemProto &>(getProto(pidx)).isRetailConsumable())
			return -1;
		return inv.find(Item(pidx));
	};
	if(int entry = retailEntry("rad_away"); entry != -1 && rpg.radiation > 0)
		return consumeRetailItem(actor, rpg, soldier_name, entry);
	if(int entry = retailEntry("rad_x"); entry != -1 && timedEffectMod(rpg, "radiationResist") <= 0)
		return consumeRetailItem(actor, rpg, soldier_name, entry);

	if(rpg.radiation > 0) {
		ProtoIndex pidx = findProto("rad_away", ProtoId::other);
		if(pidx.isValid()) {
			int entry_id = inv.find(Item(pidx));
			if(entry_id != -1) {
				inv.remove(entry_id, 1);
				rpg.radiation = max(0, rpg.radiation - 50);
				pushToast("Used RadAway (-50 RAD)");
				return true;
			}
		}
	}

	ProtoIndex radx_pidx = findProto("rad_x", ProtoId::other);
	if(radx_pidx.isValid() && rpg.rad_resist_timer <= 0.0) {
		int entry_id = inv.find(Item(radx_pidx));
		if(entry_id != -1) {
			inv.remove(entry_id, 1);
			rpg.rad_resist_timer = 60.0;
			pushToast("Used Rad-X (+Rad Resistance for 60s)");
			return true;
		}
	}

	return false;
}

// Consumable use costs 2 AP, measured in retail (FINDINGS §18; the ActionTypes `useItem` = 1
// was not observed). Charged when the wrapped call actually consumed an inventory item.
namespace {
struct UseItemAPGuard {
	SinglePlayerMode &sp;
	const ActorInventory &inv;
	int before;
	static int totalCount(const ActorInventory &inv) {
		int total = 0;
		for(int i = 0; i < inv.size(); i++)
			total += inv[i].count;
		return total;
	}
	UseItemAPGuard(SinglePlayerMode &sp, const ActorInventory &inv)
		: sp(sp), inv(inv), before(totalCount(inv)) {}
	~UseItemAPGuard() {
		if(totalCount(inv) < before)
			sp.spendAP(float(ap_cost::useConsumable()));
	}
};
bool hasAPForItemUse(const SinglePlayerMode &sp, const SoldierRPG *rpg) {
	if(!rpg || sp.combatMode() == CombatMode::real_time)
		return true;
	return rpg->ap >= float(ap_cost::useConsumable());
}
}

bool SinglePlayerMode::useChem(Actor *actor, const string &chem_id) {
	if(!actor || actor->isDead())
		return false;

	string soldier_name;
	PCIndex pc_idx = findPC(actor->ref());
	if(PlayableCharacter *p = pc(pc_idx))
		soldier_name = p->character().name();
	else if(m_pc)
		soldier_name = m_pc->character().name();
	if(soldier_name.empty())
		return false;

	SoldierRPG &rpg = soldierRPG(soldier_name);
	if(rpg.unconscious)
		return false;
	if(isRobotSoldier(rpg, actor)) {
		pushToast("Robots are immune to biological chems!");
		return false;
	}
	// Rabid: "chemicals, including stim packs, have no effect on you"
	if(hasPerkName(rpg, "Rabid")) {
		pushToast(soldier_name + " is Rabid: chems have no effect");
		return false;
	}
	if(!hasAPForItemUse(*this, activeSoldierRPG())) {
		pushToast("Not enough AP!");
		return false;
	}
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	UseItemAPGuard ap_guard(*this, inv);

	// Retail data-driven chems: timed stages, addiction, overdose (retail_effects.h)
	{
		vector<string> ids;
		if(chem_id == "alcohol")
			ids = {"beer", "booze", "rot_gut", "xxxxx_beer", "gamma_gulp", "ol_flakey", "roentgen_rum"};
		else if(!chem_id.empty())
			ids = {chem_id};
		for(auto &id : ids) {
			ProtoIndex pidx = findProto(id, ProtoId::other);
			if(!pidx.isValid() ||
			   !static_cast<const OtherItemProto &>(getProto(pidx)).isRetailConsumable())
				continue;
			int entry_id = inv.find(Item(pidx));
			if(entry_id != -1)
				return consumeRetailItem(actor, rpg, soldier_name, entry_id);
		}
	}

	double dur_mult = 1.0;
	if(hasTrait(rpg, "Chem Reliant"))
		dur_mult *= 1.5;
	if(hasTrait(rpg, "Chem Resistant"))
		dur_mult *= 0.75;

	auto rollAddiction = [&](float base_chance = 0.15f) {
		float chance = base_chance;
		if(hasTrait(rpg, "Chem Reliant"))
			chance *= 2.0f;
		if(hasTrait(rpg, "Chem Resistant"))
			chance *= 0.35f;
		if(hasPerkName(rpg, "Flower Child"))
			chance *= 0.50f;
		if(m_world.random() < chance) {
			double add_dur = hasPerkName(rpg, "Flower Child") ? 60.0 : 120.0;
			rpg.addiction_timer = max(rpg.addiction_timer, add_dur);
			pushToast(soldier_name + " developed chem addiction!");
		}
	};

	auto findChemEntry = [&](const char *id) -> int {
		ProtoIndex pidx = findProto(id, ProtoId::other);
		if(pidx.isValid()) {
			int entry_id = inv.find(Item(pidx));
			if(entry_id != -1)
				return entry_id;
		}
		string target = toLower(string(id));
		for(int i = 0; i < inv.size(); i++) {
			if(inv[i].count > 0 && toLower(inv[i].item.id()) == target)
				return i;
		}
		return -1;
	};

	auto tryBuffout = [&]() -> bool {
		ProtoIndex pidx = findProto("buffout", ProtoId::other);
		if(!pidx.isValid())
			return false;
		int entry_id = inv.find(Item(pidx));
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		if(rpg.buffout_timer <= 0.0) {
			int prev_str = rpg.str;
			int prev_end = rpg.end;
			rpg.str += 2;
			rpg.end += 2;
			clampRacialStats(rpg);
			rpg.buffout_str_bonus = rpg.str - prev_str;
			rpg.buffout_end_bonus = rpg.end - prev_end;
		}
		rpg.buffout_timer = 60.0 * dur_mult;
		int max_hp = soldierMaxHP(actor, &rpg);
		actor->setMaxHitPoints(max_hp);
		// healingPowder.ent: Minimum 8, Maximum 18 HP.
		int heal = min(8 + int(m_world.random() * 11.0f), max(0, max_hp - actor->hitPoints()));
		if(heal > 0)
			adjustActorHP(actor, heal);
		pushToast("Used Buffout (+2 STR, +2 END, +15 HP)");
		rollAddiction();
		return true;
	};

	auto tryMentats = [&]() -> bool {
		ProtoIndex pidx = findProto("mentats", ProtoId::other);
		if(!pidx.isValid())
			return false;
		int entry_id = inv.find(Item(pidx));
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		if(rpg.mentats_timer <= 0.0) {
			int prev_per = rpg.per;
			int prev_int = rpg.intel;
			int prev_cha = rpg.cha;
			rpg.per += 2;
			rpg.intel += 2;
			rpg.cha += 2;
			clampRacialStats(rpg);
			rpg.mentats_per_bonus = rpg.per - prev_per;
			rpg.mentats_int_bonus = rpg.intel - prev_int;
			rpg.mentats_cha_bonus = rpg.cha - prev_cha;
		}
		rpg.mentats_timer = 60.0 * dur_mult;
		pushToast("Used Mentats (+2 PER, +2 INT, +2 CHA)");
		rollAddiction();
		return true;
	};

	auto tryPsycho = [&]() -> bool {
		ProtoIndex pidx = findProto("psycho", ProtoId::other);
		if(!pidx.isValid())
			return false;
		int entry_id = inv.find(Item(pidx));
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		if(rpg.psycho_timer <= 0.0) {
			int prev_int = rpg.intel;
			rpg.intel -= 2;
			clampRacialStats(rpg);
			rpg.psycho_int_penalty = prev_int - rpg.intel;
		}
		rpg.psycho_timer = 60.0 * dur_mult;
		pushToast("Used Psycho (+25% DR, -2 INT for 60s)");
		rollAddiction();
		return true;
	};

	auto tryAntidote = [&]() -> bool {
		int entry_id = findChemEntry("antidote");
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		rpg.poison = 0;
		rpg.poison_accum = 0.0;
		pushToast("Used Antidote (poison cured!)");
		return true;
	};

	auto tryVoodoo = [&]() -> bool {
		int entry_id = findChemEntry("voodoo");
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		rpg.voodoo_timer = 60.0 * dur_mult;
		pushToast("Used Voodoo (+15% Crit, +10% Accuracy for 60s)");
		rollAddiction(0.15f);
		return true;
	};

	auto tryAlcohol = [&](const string &specific_id = "") -> bool {
		static const char *s_booze_ids[4] = {"alcohol", "beer", "booze", "rot_gut"};
		int entry_id = -1;
		string used_id;
		if(!specific_id.empty() && specific_id != "alcohol") {
			entry_id = findChemEntry(specific_id.c_str());
			used_id = specific_id;
		} else {
			for(const char *bid : s_booze_ids) {
				entry_id = findChemEntry(bid);
				if(entry_id != -1) {
					used_id = bid;
					break;
				}
			}
		}
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		if(rpg.alcohol_timer <= 0.0) {
			int old_str = rpg.str;
			int old_per = rpg.per;
			int old_int = rpg.intel;
			rpg.str += 1;
			rpg.per -= 1;
			rpg.intel -= 1;
			clampRacialStats(rpg);
			rpg.alcohol_str_bonus = max(0, rpg.str - old_str);
			rpg.alcohol_per_penalty = max(0, old_per - rpg.per);
			rpg.alcohol_int_penalty = max(0, old_int - rpg.intel);
		}
		rpg.alcohol_timer = 45.0 * dur_mult;
		pushToast("Drank " + used_id + " (+1 STR, -1 PER/INT for 45s)");
		return true;
	};

	auto tryHealingPowder = [&]() -> bool {
		int entry_id = findChemEntry("healing_powder");
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		int max_hp = soldierMaxHP(actor, &rpg);
		int heal = min(15, max(0, max_hp - actor->hitPoints()));
		if(heal > 0)
			adjustActorHP(actor, heal);
		rpg.healing_powder_timer = 30.0 * dur_mult;
		pushToast("Used Healing Powder (+" + std::to_string(heal) + " HP, -10% Accuracy for 30s)");
		return true;
	};

	auto tryMutie = [&]() -> bool {
		string r = toLower(rpg.race);
		if(r.find("mutant") == string::npos && r.find("ghoul") == string::npos) {
			if(chem_id == "mutie")
				pushToast("Mutie only works on Super Mutants and Ghouls!");
			return false;
		}
		int entry_id = findChemEntry("mutie");
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		rpg.mutie_timer = 60.0 * dur_mult;
		pushToast("Used Mutie (+20% Melee & Defense for 60s)");
		rollAddiction(0.15f);
		return true;
	};

	auto tryAfterburnerGum = [&]() -> bool {
		int entry_id = findChemEntry("afterburner_gum");
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		rpg.afterburner_timer = 45.0 * dur_mult;
		rpg.ap = min(effectiveMaxAP(rpg), rpg.ap + 1.0f);
		pushToast("Chewed Afterburner Gum (+1 AP/turn for 45s)");
		return true;
	};

	if(chem_id == "antidote")
		return tryAntidote();
	if(chem_id == "voodoo")
		return tryVoodoo();
	if(chem_id == "alcohol" || chem_id == "beer" || chem_id == "booze" || chem_id == "rot_gut")
		return tryAlcohol(chem_id);
	if(chem_id == "healing_powder")
		return tryHealingPowder();
	if(chem_id == "mutie")
		return tryMutie();
	if(chem_id == "afterburner_gum")
		return tryAfterburnerGum();
	if(chem_id == "doctors_bag") {
		ProtoIndex pidx = findProto("doctors_bag", ProtoId::other);
		if(!pidx.isValid())
			return false;
		int entry_id = inv.find(Item(pidx));
		if(entry_id == -1)
			return false;
		inv.remove(entry_id, 1);
		rpg.crippled_leg = false;
		rpg.injuries = 0;
		rpg.crippled_arm = false;
		rpg.poison = 0;
		rpg.poison_accum = 0.0;
		rpg.unconscious = false;
		rpg.bleedout_accum = 0.0;
		int max_hp = soldierMaxHP(actor, &rpg);
		int heal = min(35, max(0, max_hp - actor->hitPoints()));
		if(heal > 0)
			adjustActorHP(actor, heal);
		pushToast("Used Doctor's Bag (cured limbs/poison, +" + std::to_string(heal) + " HP)");
		return true;
	}
	if(chem_id == "rad_away" || chem_id == "rad_x")
		return useRadAway(actor);
	if(chem_id == "buffout")
		return tryBuffout();
	if(chem_id == "mentats")
		return tryMentats();
	if(chem_id == "psycho")
		return tryPsycho();

	return tryVoodoo() || tryPsycho() || tryBuffout() || tryMentats() ||
		   tryAfterburnerGum() || tryMutie() || tryAlcohol() || tryHealingPowder();
}

bool SinglePlayerMode::useUtilityItem(Actor *actor) {
	if(!actor || actor->isDead())
		return false;

	string soldier_name;
	PCIndex pc_idx = findPC(actor->ref());
	if(PlayableCharacter *p = pc(pc_idx))
		soldier_name = p->character().name();
	else if(m_pc)
		soldier_name = m_pc->character().name();
	if(soldier_name.empty())
		return false;

	SoldierRPG &rpg = soldierRPG(soldier_name);
	if(rpg.unconscious)
		return false;
	auto &inv = const_cast<ActorInventory &>(actor->inventory());

	// Retail books (Skill Effected; pilot / traps books included)
	for(int idx = 0; idx < inv.size(); idx++) {
		const Item &item = inv[idx].item;
		if(item.type() == ItemType::other && inv[idx].count > 0 &&
		   !static_cast<const OtherItemProto &>(item.proto()).book_skill.empty()) {
			bool handled = false;
			return useRetailItem(actor, Item(item), handled);
		}
	}

	// Skill books (+5 permanent skill)
	struct SkillBook {
		const char *proto_id;
		const char *display_name;
		int skill_idx;
	};
	static constexpr SkillBook s_skill_books[5] = {
		{"guns_and_bullets", "Guns and Bullets", (int)SkillId::small_guns},
		{"first_aid_book", "First Aid Book", (int)SkillId::first_aid},
		{"scout_handbook", "Scout Handbook", (int)SkillId::outdoorsman},
		{"big_book_of_science", "Big Book of Science", (int)SkillId::science},
		{"deans_electronics", "Dean's Electronics", (int)SkillId::repair},
	};
	for(const auto &book : s_skill_books) {
		ProtoIndex proto = findProto(book.proto_id, ProtoId::other);
		if(proto.isValid()) {
			int entry_id = inv.find(Item(proto));
			if(entry_id != -1) {
				inv.remove(entry_id, 1);
				int gain = retailBookGain(retailBoughtSkillPoints(rpg, book.skill_idx),
										  hasPerkName(rpg, "Comprehension"));
				rpg.skills[book.skill_idx] += gain; // ui24: 0x5c06c0 has no 300 cap
				pushToast(string("Read ") + book.display_name + ": +" + std::to_string(gain) + " " +
						  SoldierRPG::skillName(book.skill_idx) + "!");
				return true;
			}
		}
	}

	int max_hp = soldierMaxHP(actor, &rpg);
	int missing = max(0, max_hp - actor->hitPoints());
	bool is_robot = isRobotSoldier(rpg, actor);

	// Antidote (cures poison for biological soldiers)
	if(!is_robot && rpg.poison > 0) {
		ProtoIndex proto = findProto("antidote", ProtoId::other);
		if(proto.isValid()) {
			int entry_id = inv.find(Item(proto));
			if(entry_id != -1) {
				inv.remove(entry_id, 1);
				rpg.poison = 0;
				rpg.poison_accum = 0.0;
				pushToast("Used Antidote (poison cured!)");
				return true;
			}
		}
	}

	// Trauma Kit (+60 HP scaled by Doctor skill, cures crippled limbs & poison)
	if(!is_robot && (missing > 0 || rpg.crippled_leg || rpg.crippled_arm || rpg.injuries || rpg.poison > 0)) {
		ProtoIndex proto = findProto("trauma_kit", ProtoId::other);
		if(proto.isValid()) {
			int entry_id = inv.find(Item(proto));
			if(entry_id != -1) {
				inv.remove(entry_id, 1);
				rpg.crippled_leg = false;
				rpg.injuries = 0;
				rpg.crippled_arm = false;
				rpg.poison = 0;
				rpg.poison_accum = 0.0;
				int heal = min(150, missing); // traumaPack.ent: Minimum/Maximum 150
				if(heal > 0)
					adjustActorHP(actor, heal);
				pushToast("Used Trauma Kit (cured limbs/poison, +" + std::to_string(heal) + " HP)!");
				return true;
			}
		}
	}

	// Healing Powder (+15 HP, -10% Accuracy for 30s)
	if(!is_robot && missing > 0) {
		if(useChem(actor, "healing_powder"))
			return true;
	}

	// Pressure mines (retail Trap data: plants an armed proximity mine at the PC's feet)
	for(int idx = 0; idx < inv.size(); idx++) {
		const Item &item = inv[idx].item;
		if(item.type() != ItemType::other || inv[idx].count <= 0)
			continue;
		const auto &proto = static_cast<const OtherItemProto &>(item.proto());
		if(proto.trap && proto.trap->kind == RetailTrapKind::pressure)
			return placeRetailTrap(actor, rpg, idx);
	}

	// Retail chems delegation (biological soldiers only)
	if(!is_robot) {
		static const char *s_utility_chems[] = {
			"voodoo", "psycho", "buffout", "mentats", "mutie", "afterburner_gum", "alcohol",
		};
		for(const char *cid : s_utility_chems) {
			if(useChem(actor, cid))
				return true;
		}
	}

	// Retail consumables without a dedicated handler above (foods, Ultra Stimpak, Poison, ...):
	// instant Minimum..Maximum roll and timed effect stages (retail_effects.h).
	if(!is_robot) {
		static const char *s_dedicated[] = {"stimpak",	  "super_stimpak", "rad_away", "rad_x",
											"antidote",	  "trauma_kit",	   "healing_powder",
											"voodoo",
											"psycho",	  "buffout",	   "mentats",
											"mutie",	  "afterburner_gum", "alcohol",
											"beer",		  "booze",		   "rot_gut"};
		int max_hp = soldierMaxHP(actor, &rpg);
		for(int idx = 0; idx < inv.size(); idx++) {
			const Item &item = inv[idx].item;
			if(item.type() != ItemType::other || inv[idx].count <= 0)
				continue;
			const auto &proto = static_cast<const OtherItemProto &>(item.proto());
			bool dedicated = false;
			for(const char *id : s_dedicated)
				dedicated |= proto.id == id;
			if(!proto.isRetailConsumable() || dedicated)
				continue;
			int hp = proto.statusEffect("hitPoints") +
					 (proto.instant_attrib == "hitPoints" ? proto.instant_max : 0);
			bool only_heals = proto.statusEffect("radPoints") == 0 &&
							  proto.statusEffect("poisonPoints") == 0 && hp > 0 &&
							  (proto.instant_attrib.empty() || proto.instant_attrib == "hitPoints");
			if(only_heals && actor->hitPoints() >= max_hp)
				continue;
			return consumeRetailItem(actor, rpg, soldier_name, idx);
		}
	}

	return false;
}

bool SinglePlayerMode::sentryWalksUpTo(const Actor &actor, const Entity &target,
										Maybe<AttackMode> mode) const {
	auto m = actor.validateAttackMode(mode);
	if(!m)
		return false;
	FBox abox = actor.boundingBox(), tbox = target.boundingBox();
	float gap = retailSurfaceDistanceTiles(distance(abox.center(), tbox.center()),
										   retailBBoxRadiusTiles(abox.width(), abox.depth()) +
											   retailBBoxRadiusTiles(tbox.width(), tbox.depth()));
	float range = actor.inventory().weapon().range(*m) / world_units_per_retail_tile;
	return range < 5.0f && range < gap;
}

void SinglePlayerMode::captureSentryState() {
	double now = m_world.currentTime();
	for(int i = 0; i < pcCount(); i++) {
		const PlayableCharacter *p = pcAt(i);
		if(!p)
			continue;
		SoldierRPG &rpg = soldierRPG(p->character().name());
		// +0x1ad is per unit in retail (the squad button sets every unit's): a squad-wide
		// stance other than FreeFT's default is written as the unit's own mode
		if(rpg.sentry_mode < 0 && m_squad_stance != SquadStance::follow)
			rpg.sentry_mode = (int)sentryMode(i);
		auto &sv = rpg.sentry_saved;
		sv = SoldierRPG::SentrySaved();
		sv.valid = true;
		sv.repath = max(0.0, rpg.sentry_next_pursue - now);
		auto alive = [&](EntityRef ref) {
			const ThinkingEntity *u = ref ? m_world.refEntity<ThinkingEntity>(ref) : nullptr;
			return u && !u->isDead() && !u->isDying();
		};
		if(alive(rpg.sentry_target))
			sv.target = rpg.sentry_target.index();
		if(auto it = m_auto_attacks.find(p->entityRef());
		   it != m_auto_attacks.end() && alive(it->second.target)) {
			sv.user_target = it->second.target.index();
			sv.user_mode = it->second.mode ? (int)*it->second.mode : -1;
			sv.user_kick = it->second.kick_special;
			sv.user_ap = it->second.ap_cost;
		}
	}
}

void SinglePlayerMode::restoreSentryState(bool state_restored) {
	double now = m_world.currentTime();
	for(int i = 0; i < pcCount(); i++) {
		const PlayableCharacter *p = pcAt(i);
		if(!p)
			continue;
		SoldierRPG &rpg = soldierRPG(p->character().name());
		auto sv = rpg.sentry_saved;
		rpg.sentry_saved = SoldierRPG::SentrySaved();
		const Actor *actor = m_world.refEntity<Actor>(p->entityRef());
		if(!sv.valid || !state_restored || !actor)
			continue;
		auto living = [&](int idx) -> const ThinkingEntity * {
			// A script-spawned unit re-created by applyWorldDelta has a new index
			if(auto it = m_delta_index_remap.find(idx); it != m_delta_index_remap.end())
				idx = it->second;
			else if(state_restored && idx >= 0 &&
					(idx >= (int)m_map_actor_slots.size() || !m_map_actor_slots[idx]) &&
					m_world.refEntity<Actor>(idx) &&
					!isValidIndex(findPC(m_world.refEntity<Actor>(idx)->ref())))
				return nullptr; // not a map unit and not re-created: some other entity now
			if(idx < 0 || idx >= m_world.entityCount())
				return nullptr;
			const ThinkingEntity *u = m_world.refEntity<ThinkingEntity>(idx);
			return u && u != actor && !u->isDead() && !u->isDying() ? u : nullptr;
		};
		rpg.sentry_next_pursue = now + sv.repath;
		if(const ThinkingEntity *t = living(sv.target))
			rpg.sentry_target = t->ref();
		// (fin28: in every combat mode; outside CTB it waits, see updateAutoAttacks)
		if(const ThinkingEntity *t = living(sv.user_target)) {
			AutoAttack aa;
			aa.target = t->ref();
			if(sv.user_mode >= 0 && sv.user_mode < count<AttackMode>)
				aa.mode = AttackMode(sv.user_mode);
			aa.kick_special = sv.user_kick;
			aa.ap_cost = sv.user_ap;
			aa.issued = false; // orders are not saved: the attack is sent again
			m_auto_attacks[actor->ref()] = aa;
		}
	}
}

void SinglePlayerMode::syncSquadToCampaignState() {
	auto client_it = m_clients.find(0);
	if(client_it == m_clients.end())
		return;
	flushTBKillXP(); // leaving the map returns the game to real time

	for(const auto &pc_entry : client_it->second.pcs) {
		const Actor *actor = m_world.refEntity<Actor>(pc_entry.entityRef());
		SoldierRPG &rpg = soldierRPG(pc_entry.character().name());
		if(!actor || actor->isDead()) {
			rpg.kia = true;
			rpg.unconscious = false;
			rpg.bleedout_accum = 0.0;
			continue;
		}

		rpg.kia = false;
		rpg.saved_hp = rpg.unconscious ? actor->hitPoints() : max(1, actor->hitPoints());

		const ActorInventory &inv = actor->inventory();
		rpg.equipped_armour = inv.armour().isDummy() ? string() : inv.armour().id();
		rpg.equipped_weapon.clear();
		rpg.equipped_ammo.clear();
		rpg.equipped_ammo_count = 0;
		for(int h = 0; h < ActorInventory::num_hands; h++) {
			rpg.saved_hands[h] = inv.handEmpty(h) ? string() : savedItemKey(inv.handItem(h));
			rpg.saved_hand_counts[h] = inv.handEmpty(h) ? 0 : inv.handCount(h);
		}
		rpg.active_hand = inv.activeHand();

		rpg.saved_items.clear();
		for(int i = 0; i < inv.size(); i++) {
			const auto &entry = inv[i];
			if(entry.item.isDummy() || entry.count <= 0)
				continue;
			rpg.saved_items.emplace_back(savedItemKey(entry.item), entry.count);
		}
	}

	if(m_vehicle_initialized) {
		campaignState().vehicle_hp = m_vehicle.hp;
		campaignState().vehicle_angle = m_vehicle.dir_angle;
		// A vehicle left parked in the bunker stays there (recordBunkerVehicles); the squad
		// only takes a vehicle out by driving it out
		if(string(m_world.mapName()).starts_with("bunker") && !m_vehicle.active)
			campaignState().vehicle = "None (On Foot)";
	}
	if(string(m_world.mapName()).starts_with("bunker"))
		recordBunkerVehicles();
}

void noteLocationVisited(CampaignState &cs, Str map_or_key) {
	const retail::Location *loc = retail::findLocationByMap(map_or_key);
	if(!loc)
		loc = retail::findLocationByKey(map_or_key);
	if(!loc || loc->kind != retail::LocationKind::core)
		return;
	string map = toLower(string(loc->map_file));
	if(std::find(cs.visited_locations.begin(), cs.visited_locations.end(), map) ==
	   cs.visited_locations.end())
		cs.visited_locations.push_back(std::move(map));
}

vector<string> applyPendingOpenMissions(CampaignState &cs) {
	vector<string> opened;
	for(const auto &key : cs.pending_open_missions) {
		const retail::Location *loc = retail::findLocationByKey(key);
		string map = retail::mapForKey(key);
		if(!loc && map.empty())
			continue; // 0x6a61e0 finds no record: nothing happens
		// 0x6a7dd0: State 2 (Visited) and 0x6a87d0 (the location list)
		cs.uncovered_missions.erase(!map.empty() ? map : key);
		if(cs.unlocked_missions.insert(!map.empty() ? map : key).second)
			opened.push_back(key);
		noteLocationVisited(cs, key);
	}
	cs.pending_open_missions.clear();
	return opened;
}

bool mapKeepsState(Str map_name) {
	string map(map_name);
	if(map.empty() || SinglePlayerMode::isTutorialMap(map) || startsWithIgnoreCase(map, "missiony"))
		return false;
	return retail::findLocationByMap(map) != nullptr;
}

string mapStateKey(Str map_name) { return toLower(string(map_name)); }

void SinglePlayerMode::rememberLeftMap() {
	auto &cs = campaignState();
	string map = m_world.mapName();
	if(mapKeepsState(map)) {
		saveWorldDelta();
		WorldDeltaState left = std::move(cs.world_delta);
		// The squad and its vehicle leave with it (bunker vehicles: CampaignState::bunker_vehicles)
		left.pc_positions.clear();
		left.vehicle_active = left.vehicle_parked = false;
		left.vehicle_type.clear();
		cs.map_states[mapStateKey(map)] = std::move(left);
	}
	cs.world_delta = WorldDeltaState();
}

// Saved inventory of a map unit (WorldDeltaState::ActorState)
static void saveActorInventory(const ActorInventory &inv, WorldDeltaState::ActorState &st) {
	st.armour = inv.armour().isDummy() ? string() : savedItemKey(inv.armour());
	for(int h = 0; h < ActorInventory::num_hands; h++) {
		st.hands[h] = inv.handEmpty(h) ? string() : savedItemKey(inv.handItem(h));
		st.hand_counts[h] = inv.handEmpty(h) ? 0 : inv.handCount(h);
	}
	st.active_hand = inv.activeHand();
	st.items.clear();
	for(int i = 0; i < inv.size(); i++)
		if(!inv[i].item.isDummy() && inv[i].count > 0)
			st.items.emplace_back(savedItemKey(inv[i].item), inv[i].count);
}

static ActorInventory buildActorInventory(const WorldDeltaState::ActorState &st) {
	ActorInventory inv;
	for(const auto &[key, count] : st.items)
		if(auto item = parseSavedItem(key); item && count > 0)
			inv.add(*item, count);
	if(auto armour = st.armour.empty() ? Maybe<Item>() : parseSavedItem(st.armour)) {
		int id = inv.add(*armour, 1);
		if(id != -1)
			inv.equip(id);
	}
	for(int h = 0; h < ActorInventory::num_hands; h++) {
		auto item = st.hands[h].empty() ? Maybe<Item>() : parseSavedItem(st.hands[h]);
		if(!item || st.hand_counts[h] <= 0)
			continue;
		int id = inv.add(*item, st.hand_counts[h]);
		if(id != -1)
			inv.equipHand(id, h, st.hand_counts[h]);
	}
	inv.setActiveHand(st.active_hand);
	return inv;
}

void SinglePlayerMode::saveWorldDelta() {
	WorldDeltaState &delta = campaignState().world_delta;
	delta.map_name = m_world.mapName();
	delta.pc_positions.clear();
	delta.dead_actor_positions = m_removed_actor_positions;
	delta.open_door_positions.clear();
	delta.unlocked_containers.clear();
	delta.container_deltas.clear();
	delta.inactive_trigger_positions.clear();
	delta.xpflag_entities.assign(m_xpflag_entities.begin(), m_xpflag_entities.end());
	delta.ground_items.clear();
	delta.ground_items_saved = true;
	delta.actor_states.clear();

	auto client_it = m_clients.find(0);
	if(client_it != m_clients.end()) {
		for(const auto &pc_entry : client_it->second.pcs) {
			const Actor *actor = m_world.refEntity<Actor>(pc_entry.entityRef());
			if(actor && !actor->isDead())
				delta.pc_positions[pc_entry.character().name()] = actor->pos();
		}
	}

	auto roundPos = [](const float3 &p) -> int3 {
		return int3((int)std::lround(p.x), (int)std::lround(p.y), (int)std::lround(p.z));
	};

	for(int n = 0; n < m_world.entityCount(); n++) {
		if(const Actor *actor = m_world.refEntity<Actor>(n)) {
			if(isValidIndex(findPC(actor->ref())))
				continue;
			// Units of the map, alive or dead, with what they carry (corpses keep their loot)
			WorldDeltaState::ActorState st;
			st.idx = n;
			st.proto = actor->proto().id;
			if(n >= (int)m_map_actor_slots.size() || !m_map_actor_slots[n]) {
				st.spawned = true;
				st.faction = actor->factionId();
				st.ai = actor->AI() != nullptr;
				st.max_hp = actor->maxHitPoints();
				st.xp_reward = actor->xpReward();
				st.tag = actor->tag();
				st.retail_unarmed = actor->retailUnarmed();
				st.team = actor->retailTeam();
				st.player = actor->retailPlayer();
				st.taunt = actor->retailTaunt();
			}
			st.pos = actor->pos();
			st.angle = actor->dirAngle();
			st.hp = actor->hitPoints();
			st.dead = actor->isDead() || actor->isDying();
			saveActorInventory(actor->inventory(), st);
			delta.actor_states.push_back(std::move(st));
		} else if(const Door *door = m_world.refEntity<Door>(n)) {
			if(door->isOpened() || door->isOpening())
				delta.open_door_positions.push_back(roundPos(door->pos()));
		} else if(const Container *cont = m_world.refEntity<Container>(n)) {
			if(!cont->isLocked())
				delta.unlocked_containers.push_back(n);
			ContainerDelta cd;
			cd.entity_idx = n;
			const Inventory &cinv = cont->inventory();
			for(int k = 0; k < cinv.size(); k++) {
				const auto &entry = cinv[k];
				if(!entry.item.isDummy() && entry.count > 0 && !entry.item.id().empty())
					cd.items.emplace_back(savedItemKey(entry.item), entry.count);
			}
			delta.container_deltas.push_back(std::move(cd));
		} else if(const Trigger *trigger = m_world.refEntity<Trigger>(n)) {
			if(!trigger->isActive())
				delta.inactive_trigger_positions.push_back(roundPos(trigger->pos()));
		} else if(const ItemEntity *ground = m_world.refEntity<ItemEntity>(n)) {
			if(!ground->item().isDummy() && ground->count() > 0 && !ground->item().id().empty())
				delta.ground_items.push_back(
					{savedItemKey(ground->item()), ground->count(), ground->pos()});
		}
	}
	delta.trigger_vm_state = m_trigger_vm.serializeState();
	bool has_parked = !m_vehicle.active && m_vehicle_initialized && m_vehicle.hp > 0 &&
					  m_parked_vehicle_zone &&
					  m_world.refEntity<Trigger>(m_parked_vehicle_zone) &&
					  m_world.refEntity<Trigger>(m_parked_vehicle_zone)->isActive();
	delta.vehicle_active = m_vehicle.active;
	delta.vehicle_parked = has_parked;
	delta.vehicle_type = m_vehicle.type;
	delta.vehicle_pos = m_vehicle.pos;
	delta.vehicle_angle = m_vehicle.dir_angle;
	delta.vehicle_hp = m_vehicle.hp;
	delta.vehicle_cannon_ammo = m_vehicle.cannon_ammo;
	delta.placed_mines = m_placed_mines;
	delta.encounter_teams = m_encounter_teams;
}

int SinglePlayerMode::applyWorldDelta() {
	int restored_dead_enemies = 0;
	m_delta_index_remap.clear();
	auto &delta = campaignState().world_delta;
	string map_name = m_world.mapName();
	if(delta.map_name.empty() || delta.map_name != map_name)
		return 0;
	// fin22: the random encounter's team matrix (0x4f7690) before its units come back
	if(delta.encounter_teams && !m_encounter_teams) {
		m_world.applyRetailEncounterAlignment();
		m_encounter_teams = true;
	}

	for(int i = 0; i < pcCount(); i++) {
		if(PlayableCharacter *p = pcAt(i)) {
			auto it = delta.pc_positions.find(p->character().name());
			if(it != delta.pc_positions.end()) {
				if(Actor *actor = m_world.refEntity<Actor>(p->entityRef())) {
					actor->setPos(it->second);
					actor->fixPosition();
				}
			}
		}
	}

	// Units of the map by entity index and proto (saves with <actor_state>); older saves only
	// have the positions of the dead, whose units are removed
	for(const auto &st : delta.actor_states) {
		Actor *actor = nullptr;
		bool in_place = false;
		if(st.spawned) // still there (a delta applied to the live world): restored in place
			if(Actor *a = m_world.refEntity<Actor>(st.idx);
			   a && a->proto().id == st.proto && !isValidIndex(findPC(a->ref())) &&
			   (st.idx >= (int)m_map_actor_slots.size() || !m_map_actor_slots[st.idx])) {
				actor = a;
				in_place = true;
			}
		if(in_place) {
			m_delta_index_remap[st.idx] = st.idx;
			if(actor->isDead())
				continue;
		} else if(st.spawned) {
			// Spawned after the map load: re-created with its proto and state
			ProtoIndex pidx = findProto(st.proto, ProtoId::actor);
			if(!pidx.isValid())
				pidx = findProto(st.proto, ProtoId::actor_armour);
			if(!pidx.isValid())
				continue;
			const auto &proto = static_cast<const ActorArmourProto &>(getProto(pidx));
			ActorInventory inv = buildActorInventory(st);
			// Worn armour picks the armour proto from the base actor again
			const Proto &base = inv.isEquipped(ItemType::armour) && proto.actor.isValid() ?
									static_cast<const Proto &>(*proto.actor.operator->()) :
									static_cast<const Proto &>(proto);
			PEntity ent(new Actor(base, inv));
			ent->setPos(st.pos);
			actor = m_world.refEntity<Actor>(m_world.addEntity(std::move(ent)));
			if(!actor)
				continue;
			// Saved references (sentry targets) name the unit by its old index
			m_delta_index_remap[st.idx] = actor->ref().index();
			actor->setFactionId(st.faction);
			if(st.player >= 0)
				actor->setRetailPlayer(st.player);
			if(!st.taunt.empty())
				actor->setRetailTaunt(st.taunt);
			if(st.team >= 0) {
				actor->setRetailTeam(st.team);
				if(st.player >= 0)
					m_world.setRetailPlayerTeam(st.player, st.team);
			}
			actor->setTag(st.tag);
			actor->setXpReward(st.xp_reward);
			actor->setRetailUnarmed(st.retail_unarmed);
			if(st.max_hp > 0)
				actor->setMaxHitPoints(st.max_hp);
			if(st.ai && !st.dead)
				actor->attachAI<ActorBrain>(&m_world);
		} else {
			actor = m_world.refEntity<Actor>(st.idx);
			if(!actor || actor->proto().id != st.proto || isValidIndex(findPC(actor->ref())) ||
			   actor->isDead() || st.idx >= (int)m_map_actor_slots.size() ||
			   !m_map_actor_slots[st.idx])
				continue;
		}
		actor->setPos(st.pos);
		actor->setDirAngle(st.angle);
		WorldDeltaState::ActorState cur;
		saveActorInventory(actor->inventory(), cur);
		if(cur.items != st.items || cur.armour != st.armour || cur.hands[0] != st.hands[0] ||
		   cur.hands[1] != st.hands[1] || cur.hand_counts[0] != st.hand_counts[0] ||
		   cur.hand_counts[1] != st.hand_counts[1] || cur.active_hand != st.active_hand)
			const_cast<ActorInventory &>(actor->inventory()) = buildActorInventory(st);
		actor->setHitPoints(st.hp);
		// Where it stood when saved (no fixPosition: that nudges it a little on each restore)
		if(st.dead) {
			actor->makeCorpse();
			if(actor->factionId() > 0)
				restored_dead_enemies++;
		}
	}

	vector<EntityRef> to_remove;
	for(int n = 0; n < m_world.entityCount() && delta.actor_states.empty(); n++) {
		Actor *actor = m_world.refEntity<Actor>(n);
		if(!actor || actor->factionId() <= 0 || actor->isDead())
			continue;
		for(const int3 &dp : delta.dead_actor_positions) {
			float3 target_pos(float(dp.x), float(dp.y), float(dp.z));
			if(distance(actor->pos(), target_pos) <= 4.0f) {
				to_remove.push_back(actor->ref());
				m_removed_actor_positions.push_back(dp);
				break;
			}
		}
	}
	for(const EntityRef &ref : to_remove) {
		m_world.removeEntity(ref);
		restored_dead_enemies++;
	}

	Actor *leader_actor = m_pc ? m_world.refEntity<Actor>(m_pc->entityRef()) : nullptr;
	for(int n = 0; n < m_world.entityCount(); n++) {
		Door *door = m_world.refEntity<Door>(n);
		if(!door || door->isOpened())
			continue;
		for(const int3 &dp : delta.open_door_positions) {
			float3 target_pos(float(dp.x), float(dp.y), float(dp.z));
			if(distance(door->pos(), target_pos) <= 4.0f) {
				door->setLocked(false);
				door->interact(leader_actor);
				break;
			}
		}
	}

	m_xpflag_entities.insert(delta.xpflag_entities.begin(), delta.xpflag_entities.end());
	for(int cid : delta.unlocked_containers) {
		if(Container *cont = m_world.refEntity<Container>(cid)) {
			if(cont->isLocked())
				cont->setLocked(false);
		}
	}

	for(const ContainerDelta &cd : delta.container_deltas) {
		Container *cont = m_world.refEntity<Container>(cd.entity_idx);
		if(!cont)
			continue;
		Inventory &cinv = cont->inventory();
		while(!cinv.empty())
			cinv.remove(0, cinv[0].count);
		for(const auto &kv : cd.items)
			if(auto item = parseSavedItem(kv.first); item && kv.second > 0)
				cinv.add(*item, kv.second);
	}

	// Ground items: the map's are replaced by the saved ones (after the container deltas, which
	// refer to entity indices of the map)
	if(delta.ground_items_saved) {
		vector<EntityRef> old_items;
		for(int n = 0; n < m_world.entityCount(); n++)
			if(const ItemEntity *ground = m_world.refEntity<ItemEntity>(n))
				old_items.push_back(ground->ref());
		for(const EntityRef &ref : old_items)
			m_world.removeEntity(ref);
		for(const auto &g : delta.ground_items)
			if(auto item = parseSavedItem(g.key); item && g.count > 0)
				m_world.addNewEntity<ItemEntity>(g.pos, *item, g.count);
	}

	for(int n = 0; n < m_world.entityCount(); n++) {
		Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(!trigger || !trigger->isActive())
			continue;
		for(const int3 &tp : delta.inactive_trigger_positions) {
			float3 target_pos(float(tp.x), float(tp.y), float(tp.z));
			if(distance(trigger->pos(), target_pos) <= 4.0f) {
				trigger->setActive(false);
				break;
			}
		}
	}

	if(!delta.trigger_vm_state.empty()) {
		m_trigger_vm.deserializeState(delta.trigger_vm_state);
		// Team alignment / Change Team made before the save (the world is rebuilt from the map)
		m_trigger_vm.reapplyTeamChanges(m_world, this);
		// Restore scripted activation after rebuilding the map's authored slots.
		for(int n = 0; n < m_world.entityCount(); ++n) {
			auto *actor = m_world.refEntity<Actor>(n);
			if(!actor || actor->isDead())
				continue;
			if(const auto *move = m_trigger_vm.aiMoveStateOf(*actor)) {
				if(move->type == "Deactivate")
					actor->deactivate();
				else if(actor->dormancy() == Actor::Dormancy::deactivated)
					actor->wakeUp();
			}
		}
	}

	if(delta.vehicle_active) {
		m_vehicle.active = true;
		configureVehicleStats(m_vehicle, delta.vehicle_type);
		m_vehicle_initialized = true;
		m_vehicle.pos = delta.vehicle_pos;
		m_vehicle.dir_angle = delta.vehicle_angle;
		if(delta.vehicle_hp > 0)
			m_vehicle.hp = clamp(delta.vehicle_hp, 1, m_vehicle.max_hp);
		if(delta.vehicle_cannon_ammo >= 0)
			m_vehicle.cannon_ammo = clamp(delta.vehicle_cannon_ammo, 0, m_vehicle.max_cannon_ammo);
		m_vehicle.ram_cooldown = 0.0;
		m_vehicle.passenger_pcs.clear();
		for(int i = 0; i < pcCount(); i++) {
			if((int)m_vehicle.passenger_pcs.size() >= m_vehicle.seat_capacity)
				break;
			PlayableCharacter *p = pcAt(i);
			if(!p)
				continue;
			Actor *pax = m_world.refEntity<Actor>(p->entityRef());
			if(!pax || pax->isDead())
				continue;
			soldierRPG(p->character().name()).in_vehicle = true;
			m_vehicle.passenger_pcs.push_back(i);
			pax->setPos(m_vehicle.pos);
			pax->setDirAngle(m_vehicle.dir_angle);
			pax->fixPosition();
		}
		campaignState().vehicle = m_vehicle.type;
		syncVehicleInstanceFromState();
		syncVehicleTrunkFromCampaign();
	} else if(delta.vehicle_parked && delta.vehicle_hp > 0) {
		m_vehicle.active = false;
		configureVehicleStats(m_vehicle, delta.vehicle_type);
		m_vehicle_initialized = true;
		m_vehicle.pos = delta.vehicle_pos;
		m_vehicle.dir_angle = delta.vehicle_angle;
		m_vehicle.hp = clamp(delta.vehicle_hp, 1, m_vehicle.max_hp);
		if(delta.vehicle_cannon_ammo >= 0)
			m_vehicle.cannon_ammo = clamp(delta.vehicle_cannon_ammo, 0, m_vehicle.max_cannon_ammo);
		m_vehicle.ram_cooldown = 0.0;
		m_vehicle.passenger_pcs.clear();
		float3 park_pos = m_vehicle.pos;
		FBox parked_box(float3(park_pos.x - 6.0f, park_pos.y, park_pos.z - 6.0f),
						float3(park_pos.x + 6.0f, park_pos.y + 12.0f, park_pos.z + 6.0f));
		PEntity veh_ent(new Trigger(TriggerClassId::vehicle_zone, parked_box));
		if(Trigger *vtr = dynamic_cast<Trigger *>(veh_ent.get()))
			vtr->setTag(m_vehicle.type);
		m_parked_vehicle_zone = m_world.addEntity(std::move(veh_ent));
		syncVehicleInstanceFromState();
		syncVehicleTrunkFromCampaign();
	}

	if(!delta.placed_mines.empty())
		m_placed_mines = delta.placed_mines;

	delta.map_name.clear();
	delta.pc_positions.clear();
	delta.dead_actor_positions.clear();
	delta.open_door_positions.clear();
	delta.unlocked_containers.clear();
	delta.xpflag_entities.clear();
	delta.container_deltas.clear();
	delta.inactive_trigger_positions.clear();
	delta.trigger_vm_state.clear();
	delta.vehicle_active = false;
	delta.vehicle_parked = false;
	delta.vehicle_type.clear();
	delta.vehicle_pos = float3(0.0f, 0.0f, 0.0f);
	delta.vehicle_angle = 0.0f;
	delta.vehicle_hp = 0;
	delta.vehicle_cannon_ammo = -1;
	delta.placed_mines.clear();
	delta.ground_items.clear();
	delta.ground_items_saved = false;
	delta.actor_states.clear();
	delta.encounter_teams = false;
	return restored_dead_enemies;
}

void SinglePlayerMode::loadWorldDelta() { applyWorldDelta(); }

int SinglePlayerMode::remainingObjectives() const {
	int count = 0;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(trigger && trigger->classId() == TriggerClassId::objective_zone && trigger->isActive())
			count++;
	}
	return count;
}

void SinglePlayerMode::setScriptVar(const string &name, int val) {
	m_script_vars[name] = val;
	auto &gvars = campaignState().global_vars;
	if(gvars.find(name) != gvars.end())
		gvars[name] = val;
}

void SinglePlayerMode::setGlobalVar(const string &name, int val) {
	m_script_vars[name] = val;
	campaignState().global_vars[name] = val;
}

bool SinglePlayerMode::hasGlobalVar(const string &name) const {
	const auto &gvars = campaignState().global_vars;
	return gvars.find(name) != gvars.end();
}

int SinglePlayerMode::scriptVar(const string &name, int default_val) const {
	auto it = m_script_vars.find(name);
	if(it != m_script_vars.end())
		return it->second;
	const auto &gvars = campaignState().global_vars;
	auto git = gvars.find(name);
	return git != gvars.end() ? git->second : default_val;
}

void SinglePlayerMode::setMissionTimer(double seconds) {
	m_mission_timer = seconds > 0.0 ? seconds : -1.0;
}

bool SinglePlayerMode::recruitMember(const string &name, int /*cost*/, const string &actor_proto) {
	auto &state = campaignState();
	bool already_hired = state.hired_recruits.count(name) > 0;
	const RetailRecruit *rr = BunkerRoster::findRecruit(name);
	if(rr && !already_hired && brotherhoodRankIndex() < rr->min_rank_idx &&
	   !state.unlock_all_missions) {
		pushToast("Requires higher Brotherhood rank to recruit " + name + ".");
		return false;
	}
	if(pcCount() >= 6 || m_pc_spawn_zones.empty())
		return false;
	if(std::find(state.squad_roster.begin(), state.squad_roster.end(), name) !=
	   state.squad_roster.end())
		return false;

	auto client_it = m_clients.find(0);
	if(client_it == m_clients.end())
		return false;

	// Brotherhood recruitment is free (rank-gated, 0 Scrip cost).
	state.hired_recruits.insert(name);
	state.squad_roster.push_back(name);

	string proto_id = actor_proto.empty() ?
						  (rr && !rr->actor_proto.empty() ? rr->actor_proto : string("male")) :
						  actor_proto;
	if(!findProto(proto_id, ProtoId::actor).isValid())
		proto_id = "male";
	string icon_id = "CORE_prefab2";
	auto icons = Character::findIcons(proto_id);
	if(!icons.empty())
		icon_id = icons[0];

	int new_idx = (int)client_it->second.pcs.size();
	Character member(name, icon_id, proto_id);
	member.setColors(soldierRPG(name).colors); // the recruit's retail .ent colours
	client_it->second.pcs.emplace_back(PlayableCharacter(member, CharacterClass::defaultId()));

	SoldierRPG &rpg = soldierRPG(name);
	rpg.actor_proto = proto_id;
	if(rr && !already_hired) {
		applyRetailRecruitStats(rpg, *rr);
	} else if(rpg.race.empty() || rpg.race == "human") {
		string plo = toLower(proto_id);
		if(plo.find("ghoul") != string::npos)
			rpg.race = "ghoul";
		else if(plo.find("mutant") != string::npos)
			rpg.race = "mutant";
		else if(plo.find("deathclaw") != string::npos)
			rpg.race = "deathclaw";
		else if(plo.find("robot") != string::npos)
			rpg.race = "robot";
	}
	clampRacialStats(rpg);
	recalcMaxAP(rpg);
	rpg.kia = false;
	rpg.unconscious = false;
	rpg.bleedout_accum = 0.0;
	rpg.ap = rpg.max_ap;
	ActorInventory inv =
		rpg.saved_hp > 0 ? buildInventoryFromSnapshot(rpg) : defaultSquadInventory();
	if(rr && !already_hired && rpg.saved_hp <= 0 && !rr->armour.empty()) {
		// Retail recruits arrive wearing their .ent armour (bosLeather, ghoulArmor, ...)
		ProtoIndex arm_idx = TriggerVM::retailItemProto(rr->armour);
		if(arm_idx.isValid() && arm_idx.type() == ProtoId::armour) {
			Armour arm{Item(arm_idx)};
			int aid = inv.add(arm, 1);
			if(aid != -1) {
				inv.unequip(ItemType::armour);
				inv.equip(aid);
			}
		}
	}

	EntityRef zone = m_pc_spawn_zones[new_idx % (int)m_pc_spawn_zones.size()];
	respawnPC(PCIndex(0, new_idx), zone, inv);
	if(PlayableCharacter *p = pcAt(new_idx)) {
		if(Actor *actor = m_world.refEntity<Actor>(p->entityRef())) {
			int max_hp = soldierMaxHP(actor, &rpg);
			actor->setMaxHitPoints(max_hp);
			int target_hp = rpg.saved_hp > 0 ? clamp(rpg.saved_hp, 1, max_hp) : max_hp;
			actor->setHitPoints(target_hp);
		}
	}
	m_pc = pc(PCIndex(0, m_active_pc));
	return true;
}

bool SinglePlayerMode::dismissMember(const string &name) {
	auto &state = campaignState();
	auto it = std::find(state.squad_roster.begin(), state.squad_roster.end(), name);
	if(it == state.squad_roster.end() || it == state.squad_roster.begin())
		return false;

	syncSquadToCampaignState();
	state.hired_recruits.insert(name);
	state.squad_roster.erase(it);

	auto client_it = m_clients.find(0);
	if(client_it != m_clients.end()) {
		auto &pcs = client_it->second.pcs;
		for(int i = 1; i < (int)pcs.size(); i++) {
			if(pcs[i].character().name() == name) {
				if(pcs[i].entityRef())
					m_world.removeEntity(pcs[i].entityRef());
				pcs.erase(pcs.begin() + i);
				break;
			}
		}
	}

	int count = pcCount();
	m_active_pc = count > 0 ? clamp(m_active_pc, 0, count - 1) : 0;
	m_pc = count > 0 ? pc(PCIndex(0, m_active_pc)) : nullptr;
	return true;
}

bool SinglePlayerMode::useStimpak(Actor *actor, int *out_healed, string *out_item_name) {
	if(!actor || actor->isDead())
		return false;

	SoldierRPG *medic_rpg = nullptr;
	string medic_name;
	PCIndex pc_idx = findPC(actor->ref());
	if(PlayableCharacter *p = pc(pc_idx)) {
		medic_name = p->character().name();
		medic_rpg = &soldierRPG(medic_name);
	} else if(m_pc) {
		medic_name = m_pc->character().name();
		medic_rpg = activeSoldierRPG();
	}
	if(medic_rpg && medic_rpg->unconscious)
		return false;

	Actor *target_actor = actor;
	SoldierRPG *target_rpg = medic_rpg;
	string target_name = medic_name;
	bool reviving_teammate = false;

	int medic_max_hp = soldierMaxHP(actor, medic_rpg);
	bool medic_stable = (actor->hitPoints() * 100 > medic_max_hp * 60);
	if(medic_stable) {
		Actor *best_downed = nullptr;
		SoldierRPG *best_downed_rpg = nullptr;
		string best_downed_name;
		float best_dist = 18.0f;
		for(int i = 0; i < pcCount(); i++) {
			PlayableCharacter *p = pcAt(i);
			if(!p)
				continue;
			Actor *other = m_world.refEntity<Actor>(p->entityRef());
			if(!other || other == actor || other->isDead())
				continue;
			SoldierRPG &other_rpg = soldierRPG(p->character().name());
			if(!other_rpg.unconscious)
				continue;
			float d = distance(actor->pos(), other->pos());
			if(d <= best_dist) {
				best_dist = d;
				best_downed = other;
				best_downed_rpg = &other_rpg;
				best_downed_name = p->character().name();
			}
		}
		if(best_downed && best_downed_rpg) {
			target_actor = best_downed;
			target_rpg = best_downed_rpg;
			target_name = best_downed_name;
			reviving_teammate = true;
		}
	}

	int max_hp = soldierMaxHP(target_actor, target_rpg);
	int missing = max(0, max_hp - target_actor->hitPoints());
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	if(!hasAPForItemUse(*this, activeSoldierRPG())) {
		pushToast("Not enough AP!");
		return false;
	}
	UseItemAPGuard ap_guard(*this, inv);

	auto checkRevive = [&]() {
		if(target_rpg && target_rpg->unconscious && target_actor->hitPoints() > 0) {
			target_rpg->unconscious = false;
			target_rpg->bleedout_accum = 0.0;
			if(target_actor->canChangeStance())
				target_actor->setOrder(POrder(new ChangeStanceOrder(Stance::stand)), true);
			if(reviving_teammate && !medic_name.empty() && !target_name.empty())
				pushToast(medic_name + " revived " + target_name + "!");
			else
				pushToast("Soldier revived!");
		}
	};

	// Robots are immune to biological chems; heal with Fusion Battery or Repair skill
	if(target_rpg && isRobotSoldier(*target_rpg, target_actor)) {
		if(missing <= 0)
			return false;
		ProtoIndex fb_pidx = findProto("fusion_battery", ProtoId::other);
		if(!fb_pidx.isValid())
			fb_pidx = findProto("fusion_battery", ProtoId::ammo);
		if(fb_pidx.isValid()) {
			int entry_id = inv.find(Item(fb_pidx));
			if(entry_id != -1) {
				inv.remove(entry_id, 1);
				int repair_sk = medic_rpg ? medic_rpg->skills[(int)SkillId::repair] : 30;
				int heal_amount = min(missing, 50 + repair_sk / 2);
				adjustActorHP(target_actor, heal_amount);
				checkRevive();
				if(out_healed)
					*out_healed = heal_amount;
				if(out_item_name)
					*out_item_name = "Fusion Battery";
				pushToast("Used Fusion Battery to repair robot (+" + std::to_string(heal_amount) +
						  " HP)!");
				return true;
			}
		}
		if(medic_rpg && medic_rpg->first_aid_cooldown <= 0.0) {
			medic_rpg->first_aid_cooldown = 15.0;
			int heal_amount = min(missing, 15 + medic_rpg->skills[(int)SkillId::repair] / 4);
			adjustActorHP(target_actor, heal_amount);
			checkRevive();
			// Retail heal XP (0x57a1d4): clamp(hp healed, 15, 150) to the healer
			awardXP(retailSkillXP(heal_amount), "Robot field repair",
					pc(pc_idx) ? actor->ref() : (m_pc ? m_pc->entityRef() : EntityRef()));
			if(out_healed)
				*out_healed = heal_amount;
			if(out_item_name)
				*out_item_name = "Repair";
			pushToast("Repaired robot (+" + std::to_string(heal_amount) + " HP, +20 XP)!");
			return true;
		}
		pushToast("Robots are immune to Stimpaks — use Fusion Battery or Repair skill!");
		return false;
	}

	if(target_rpg && target_rpg->poison > 0) {
		ProtoIndex anti_pidx = findProto("antidote", ProtoId::other);
		if(anti_pidx.isValid()) {
			int entry_id = inv.find(Item(anti_pidx));
			if(entry_id != -1) {
				inv.remove(entry_id, 1);
				target_rpg->poison = 0;
				target_rpg->poison_accum = 0.0;
				if(out_healed)
					*out_healed = 0;
				if(out_item_name)
					*out_item_name = "Antidote";
				pushToast("Used Antidote (poison cured!)");
				return true;
			}
		}
	}

	if(target_rpg && (target_rpg->crippled_leg || target_rpg->crippled_arm || target_rpg->injuries || target_rpg->poison > 0)) {
		// Doctor's Bag is the retail Doctor skill item (4 uses, Skills panel); the heal hotkey
		// only uses chems.
		ProtoIndex trauma_pidx = findProto("trauma_kit", ProtoId::other);
		if(trauma_pidx.isValid()) {
			int entry_id = inv.find(Item(trauma_pidx));
			if(entry_id != -1) {
				inv.remove(entry_id, 1);
				target_rpg->crippled_leg = false;
				target_rpg->injuries = 0;
				target_rpg->crippled_arm = false;
				target_rpg->poison = 0;
				target_rpg->poison_accum = 0.0;
				int heal_amount = min(missing, 150); // traumaPack.ent: 150 HP
				if(heal_amount > 0)
					adjustActorHP(target_actor, heal_amount);
				checkRevive();
				if(out_healed)
					*out_healed = heal_amount;
				if(out_item_name)
					*out_item_name = "Trauma Kit";
				pushToast("Used Trauma Kit (cured limbs/poison, +" + std::to_string(heal_amount) +
						  " HP)");
				return true;
			}
		}

		// Retail: Doctor requires a Doctor's Bag (log_healRequiresDoctor); no free fallback.
		if(missing <= 0)
			return false;
	}

	if(missing <= 0)
		return false;
	// Rabid: "chemicals, including stim packs, have no effect on you"
	if(target_rpg && hasPerkName(*target_rpg, "Rabid")) {
		pushToast(target_name + " is Rabid: stimpaks have no effect");
		return false;
	}

	// Retail healing chems (entities.jsonl, catalogue rows 196-200): instant HP in
	// [Minimum, Maximum]. Super Stimpak: +75 then -3 and -6 in later effect phases;
	// Ultra Stimpak: +125 then -10. The heal is not scaled by skills or perks.
	// First Aid Kits / Doctor's Bags are skill items, not chems (see useSkillOnTarget).
	struct MedItem {
		const char *proto_id;
		const char *display_name;
		int min_hp, max_hp;
		int later_dmg;
	};
	static constexpr MedItem s_med_items[] = {
		{"trauma_kit", "BOS Trauma Pack", 150, 150, 0},
		{"ultra_stimpak", "Ultra Stimpak", 125, 125, 10},
		{"super_stimpak", "Super Stimpak", 75, 75, 9},
		{"stimpak", "Stimpak", 5, 20, 0},
	};

	for(const auto &med : s_med_items) {
		ProtoIndex pidx = findProto(med.proto_id, ProtoId::other);
		if(!pidx.isValid())
			continue;
		int entry_id = inv.find(Item(pidx));
		if(entry_id == -1)
			continue;

		inv.remove(entry_id, 1);
		// Retail timed stages (Super Stimpak +75 then -3 / -6 HP, Ultra Stimpak -10 HP after
		// 1 h, Trauma Pack STR/END/DR stages): run them on the game-time effect system
		if(const auto &oproto = static_cast<const OtherItemProto &>(getProto(pidx));
		   target_rpg && !oproto.stages.empty()) {
			int before = target_actor->hitPoints();
			applyRetailConsumable(target_actor, *target_rpg, target_name, oproto);
			checkRevive();
			if(out_healed)
				*out_healed = max(0, target_actor->hitPoints() - before);
			if(out_item_name)
				*out_item_name = med.display_name;
			return true;
		}
		int rolled = string(med.proto_id) == "stimpak" ?
						 retailStimpakHeal(m_world.random()) :
						 med.min_hp + int(m_world.random() * float(med.max_hp - med.min_hp + 1));
		rolled = clamp(rolled, med.min_hp, med.max_hp);
		int heal_amount = min(missing, rolled);
		adjustActorHP(target_actor, heal_amount);
		checkRevive();

		if(target_rpg && med.later_dmg > 0) {
			target_rpg->super_stim_timer = 15.0;
			target_rpg->super_stim_pending_dmg += med.later_dmg;
		}

		if(out_healed)
			*out_healed = heal_amount;
		if(out_item_name)
			*out_item_name = med.display_name;
		return true;
	}

	// Retail: First Aid is a skill that needs a First Aid Kit (Skills panel / skill target);
	// there is no free fallback heal when out of chems (catalogue rows 189/191).
	return false;
}

string SinglePlayerMode::consumeNextMap() {
	string out = std::move(m_pending_next_map);
	m_pending_next_map.clear();
	return out;
}

string SinglePlayerMode::consumeSpeechTag() {
	string out = std::move(m_pending_speech_tag);
	m_pending_speech_tag.clear();
	return out;
}

int SinglePlayerMode::pcCount() const {
	const GameClient *c = client(0);
	return c ? (int)c->pcs.size() : 0;
}

void SinglePlayerMode::selectPC(int index) {
	int count = pcCount();
	if(count <= 0)
		return;
	m_active_pc = clamp(index, 0, count - 1);
	m_pc = pc(PCIndex(0, m_active_pc));
	m_aim_zone = aimZone();
}

PlayableCharacter *SinglePlayerMode::pcAt(int index) { return pc(PCIndex(0, index)); }

const PlayableCharacter *SinglePlayerMode::pcAt(int index) const { return pc(PCIndex(0, index)); }

void SinglePlayerMode::updateNightPerson(SoldierRPG &rpg) {
	// Retail Night Person: +1 PE & IN at night, -1 by day (doNightPerson). The trait's stored
	// SPECIAL holds the night bonus; by day PE & IN are 2 lower.
	// Retail bug S14: 0x6088d0 added the +-1 after the [1, racial max + 2] clamp, so it could
	// take PE / IN past the cap or below 1. The trait text lists it with the other trait
	// modifiers, which all go before the clamp; fixed: the day value stays within the clamp
	// (night_person_shift keeps the change made, so night restores exactly the night value).
	bool want_day = retailHasTrait(rpg, "Night Person") && !isNight();
	if(want_day == rpg.night_person_day)
		return;
	int old_special[7];
	retailSpecial(rpg, old_special);
	const auto &race = retail::raceRules(rpg.race);
	int *stats[2] = {&rpg.per, &rpg.intel};
	for(int i = 0; i < 2; i++) {
		int stat = i == 0 ? 1 : 4;
		if(want_day) {
			int day = retail::nightPersonDayValue(*stats[i], race.stat_max[stat]);
			rpg.night_person_shift[i] = day - *stats[i];
			*stats[i] = day;
		} else {
			*stats[i] -= rpg.night_person_shift[i];
			rpg.night_person_shift[i] = -2;
		}
	}
	rpg.night_person_day = want_day;
	retailRebaseSkills(rpg, old_special);
}

void SinglePlayerMode::doseNpcsAround(const Actor &source, float radius) {
	for(int n = 0; n < m_world.entityCount(); n++) {
		Actor *a = m_world.refEntity<Actor>(n);
		if(!a || a == &source || a->isDead() || soldierRPGForEntity(a->ref()))
			continue;
		if(distance(source.pos(), a->pos()) > radius || a->npcGlows())
			continue;
		a->addNpcRadiation(retailGlowingAuraRads(a->npcRadResist()));
	}
}

// Radiation of the units outside the squad (retail tracks it on every actor, stats radiation):
// a Glowing One NPC's aura (0x57cb90, every 10 s from the actor think, first at once, 2 rads to
// every non-glowing unit within 10 tiles) and the map's radiation zones (the squad's model:
// every 0.5 s, one rad with chance 1 - radiationResist / 100). Robots are immune to zones.
void SinglePlayerMode::updateNpcRadiation(double time_diff) {
	vector<const Trigger *> zones;
	for(int n = 0; n < m_world.entityCount(); n++)
		if(const Trigger *t = m_world.refEntity<Trigger>(n))
			if(t->classId() == TriggerClassId::radiation_zone && t->isActive())
				zones.push_back(t);
	for(int n = 0; n < m_world.entityCount(); n++) {
		Actor *actor = m_world.refEntity<Actor>(n);
		if(!actor || actor->isDead() || soldierRPGForEntity(actor->ref()))
			continue;
		if(actor->retailNpcTrait(Actor::retail_trait_glowing_one)) {
			actor->m_glow_accum -= time_diff;
			while(actor->m_glow_accum <= 0.0) {
				actor->m_glow_accum += 10.0;
				float radius = 10.0f * world_units_per_retail_tile;
				for(int i = 0; i < pcCount(); i++) {
					const PlayableCharacter *pc = pcAt(i);
					Actor *pa = pc ? m_world.refEntity<Actor>(pc->entityRef()) : nullptr;
					SoldierRPG *prpg = pc ? soldierRPGForEntity(pc->entityRef()) : nullptr;
					if(!pa || !prpg || pa->isDead() || distance(actor->pos(), pa->pos()) > radius)
						continue;
					if(hasTrait(*prpg, "Glowing One") || prpg->radiation >= 400)
						continue;
					int gain = retailGlowingAuraRads(retailDerivedStats(*prpg).rad_resist);
					prpg->radiation = clamp(prpg->radiation + gain, 0, 1000);
				}
				doseNpcsAround(*actor, radius);
			}
		}
		bool in_zone = false;
		for(auto *z : zones)
			if(overlaps(actor->boundingBox(), z->boundingBox()))
				in_zone = true;
		if(!in_zone) {
			actor->m_rad_accum = 0.0;
			continue;
		}
		actor->m_rad_accum += time_diff;
		int ticks = int(actor->m_rad_accum / 0.5);
		actor->m_rad_accum -= double(ticks) * 0.5;
		float rad_scale = clamp(1.0f - float(actor->npcRadResist()) / 100.0f, 0.0f, 1.0f);
		int gain = 0;
		for(int t = 0; t < ticks; t++)
			if(m_world.random() < rad_scale)
				gain++;
		actor->addNpcRadiation(gain);
	}
}

void SinglePlayerMode::tick(double time_diff) {
	updateNpcRadiation(time_diff);
	for(int i = 0; i < pcCount(); i++)
		if(const PlayableCharacter *p = pcAt(i))
			if(SoldierRPG *rpg = soldierRPGForEntity(p->entityRef()))
				updateNightPerson(*rpg);
	auto freezeHostiles = [&](EntityRef except_ref = EntityRef()) {
		for(int n = 0; n < m_world.entityCount(); n++) {
			if(Actor *actor = m_world.refEntity<Actor>(n)) {
				// Same set that gets enemy turns (buildITBUnifiedQueue / beginEnemyTurn): hostile
				// and neutral AI teams. Neutral teams used to be skipped here and ran in real time.
				if(!isAiFaction(actor->factionId()) || actor->isDead() || actor->isDying())
					continue;
				if(except_ref && actor->ref() == except_ref)
					continue;
				if(m_enemy_turn && isActiveEnemyTurnEntity(actor->ref()))
					continue;
				auto ord = actor->currentOrder();
				if(ord && *ord != OrderTypeId::idle && *ord != OrderTypeId::die &&
				   *ord != OrderTypeId::get_hit)
					actor->setOrder(POrder(new IdleOrder()), true);
			} else if(Turret *turret = m_world.refEntity<Turret>(n)) {
				if(turret->factionId() == 0 || turret->isDead() || turret->isDying())
					continue;
				if(except_ref && turret->ref() == except_ref)
					continue;
				if(m_enemy_turn && isActiveEnemyTurnEntity(turret->ref()))
					continue;
				auto ord = turret->currentOrder();
				if(ord && *ord != OrderTypeId::idle && *ord != OrderTypeId::die)
					turret->setOrder(POrder(new IdleOrder()), true);
			}
		}
	};

	if(isTurnBasedMode(combatMode())) {
		if(!m_enemy_turn) {
			freezeHostiles();
		} else {
			freezeHostiles();
		}
	}

	GameMode::tick(time_diff);
	updateCombatState(time_diff);
	updateAutoAttacks(time_diff);

	// Mission clock (BOS.exe 0x4fc10b): real time adds the world time; turn-based modes add
	// only on turn passes (advanceMissionClockTurnPass)
	if(!isTurnBasedMode(combatMode()) && time_diff > 0.0) {
		m_mission_clock_frac += time_diff * 1000.0;
		i64 whole = i64(m_mission_clock_frac);
		m_mission_clock_frac -= double(whole);
		advanceMissionClockRaw(whole);
	}
	m_world.updateRetailLight(retailClock(), time_diff);

	if(isTurnBasedMode(combatMode())) {
		if(!m_enemy_turn) {
			freezeHostiles();
		} else {
			// Active enemy group: one entity in ITB, a whole faction/squad in Squad TB.
			int group_start = m_enemy_turn_idx;
			int group_end = enemyGroupEnd(group_start);
			freezeHostiles();

			m_enemy_unit_timer -= time_diff;
			m_enemy_unit_elapsed += time_diff;
			m_enemy_turn_timer = max(0.0, m_enemy_turn_timer - time_diff);

			bool all_done = true, any_attacking = false, any_moving = false;
			for(int gi = group_start; gi < group_end; gi++) {
				EntityRef gref = m_enemy_turn_queue[gi];
				const ThinkingEntity *ent = m_world.refEntity<ThinkingEntity>(gref);
				if(!ent || ent->isDead())
					continue;
				bool attacking = ent->currentOrder() == OrderTypeId::attack;
				bool idle = ent->currentOrder() == OrderTypeId::idle;
				any_attacking |= attacking;
				any_moving |= isOneOf(ent->currentOrder(), OrderTypeId::move, OrderTypeId::track);
				bool out_of_ap = enemyTurnAP(gref) < 1.0f && idle && m_enemy_unit_elapsed >= 0.35;
				if(!out_of_ap)
					all_done = false;
			}
			// fin24: AI moves pay step by step (payMoveStep), so a walk lasts as long as its AP
			// do: FreeFT's per-unit pacing timer does not cut a unit that is still moving, nor
			// one that stopped moving less than 0.5 s ago (its brain may still attack from
			// there). The turn ends when every unit is done (BaseAI 0x5128f0, enemyTurnThink);
			// enemy_turn_cap_seconds is FreeFT's guard against a turn that never ends.
			if(any_moving)
				m_enemy_group_move_time = m_enemy_unit_elapsed;
			double since_move = m_enemy_unit_elapsed - max(0.0, m_enemy_group_move_time);
			double max_elapsed = m_fast_tb ? 1.2 : 2.2;
			bool timed_out = (m_enemy_unit_timer <= 0.0 && !any_moving &&
							  (m_enemy_group_move_time < 0.0 || since_move >= 0.5) &&
							  (!any_attacking || since_move >= max_elapsed)) ||
							 m_enemy_unit_elapsed >= enemy_turn_cap_seconds;
			if(group_start >= (int)m_enemy_turn_queue.size() || timed_out || all_done) {
				if(combatMode() == CombatMode::itb) {
					m_itb_unified_idx++;
					advanceITBUnifiedTurn();
					advanceMissionClockTurnPass((int)m_itb_unified_queue.size());
					if(!m_enemy_turn)
						freezeHostiles();
				} else {
					advanceMissionClockTurnPass(squadTurnGroups());
					m_enemy_turn_idx = max(group_end, m_enemy_turn_idx + 1);
					while(m_enemy_turn_idx < (int)m_enemy_turn_queue.size()) {
						const ThinkingEntity *next_ent =
							m_world.refEntity<ThinkingEntity>(m_enemy_turn_queue[m_enemy_turn_idx]);
						if(next_ent && !next_ent->isDead())
							break;
						m_enemy_turn_idx++;
					}

					if(m_enemy_turn_idx >= (int)m_enemy_turn_queue.size()) {
						m_enemy_turn = false;
						m_enemy_turn_timer = 0.0;
						m_enemy_unit_timer = 0.0;
						m_enemy_unit_elapsed = 0.0;
						m_enemy_turn_queue.clear();
						m_enemy_turn_idx = 0;
						m_enemy_turn_ap.clear();
						auto client_it = m_clients.find(0);
						if(client_it != m_clients.end()) {
							for(const auto &pc_entry : client_it->second.pcs) {
								SoldierRPG &rpg = soldierRPG(pc_entry.character().name());
								rpg.ap = effectiveMaxAP(rpg);
								rpg.overwatch = false; // fin28: 0x509bd0, the squad's turn starts
								if(Actor *a = m_world.refEntity<Actor>(pc_entry.entityRef())) {
									if(!a->isDead())
										a->setBonusAC(0);
								}
							}
						}
						freezeHostiles();
						pushToast("Player Turn - AP Refilled!");
					} else {
						beginEnemyGroup(m_enemy_turn_idx);
						m_enemy_turn_timer =
							double((int)m_enemy_turn_queue.size() - m_enemy_turn_idx) * 1.25;
						pushToast("Enemy Turn (" + std::to_string(m_enemy_turn_idx + 1) + "/" +
								  std::to_string(m_enemy_turn_queue.size()) + ")...");
					}
				}
			}
		}
	}

	// Advance arcing grenade projectiles with parabolic wall/door collision tracing
	for(size_t i = 0; i < m_grenades.size();) {
		auto &g = m_grenades[i];
		float3 prev_pos = g.cur_pos;
		g.elapsed += float(time_diff);
		float t = clamp(g.duration > 0.0f ? g.elapsed / g.duration : 1.0f, 0.0f, 1.0f);
		float3 next_pos = g.start_pos + (g.target_pos - g.start_pos) * t +
						  float3(0.0f, 14.0f * 4.0f * t * (1.0f - t), 0.0f);

		bool collided = false;
		float seg_len = distance(prev_pos, next_pos);
		if(seg_len > 0.05f) {
			Intersection hit = m_world.trace(
				Segment3F(prev_pos, next_pos),
				{Flags::wall_tile | Flags::door | Flags::occluding, g.source_ref});
			if(hit && hit.distance() < seg_len) {
				float3 hit_dir = (next_pos - prev_pos) / seg_len;
				float3 impact_pos = prev_pos + hit_dir * max(0.0f, hit.distance() - 0.5f);
				g.cur_pos = impact_pos;
				g.target_pos = impact_pos;
				collided = true;
			}
		}
		if(!collided)
			g.cur_pos = next_pos;

		if(collided || g.elapsed >= g.duration) {
			constexpr float blast_radius = 22.0f;
			string gtype = toLower(g.grenade_type);
			float base_damage = 80.0f;
			DamageType dmg_type = DamageType::explosive;
			bool is_pulse = false;
			bool is_flash = false;
			string det_toast = "Frag grenade detonated!";

			if(gtype.find("plasma") != string::npos) {
				base_damage = 110.0f;
				dmg_type = DamageType::plasma;
				det_toast = "Plasma grenade detonated!";
			} else if(gtype.find("pulse") != string::npos) {
				base_damage = 120.0f;
				dmg_type = DamageType::electric;
				is_pulse = true;
				det_toast = "Pulse grenade detonated!";
			} else if(gtype.find("flash") != string::npos) {
				base_damage = 15.0f;
				dmg_type = DamageType::explosive;
				is_flash = true;
				det_toast = "Flash grenade detonated! Targets blinded!";
			} else if(gtype.find("molotov") != string::npos) {
				base_damage = 65.0f;
				dmg_type = DamageType::fire;
				det_toast = "Molotov exploded in flames!";
			}

			float grenade_damage = base_damage * g.damage_mult;
			EntityRef source_ref = g.source_ref ? g.source_ref : (m_pc ? m_pc->entityRef() : EntityRef());
			float3 blast_eye = g.target_pos + float3(0.0f, 4.0f, 0.0f);
			auto hasBlastLOS = [&](const float3 &target_pos, EntityRef ignore_ref) -> bool {
				float3 target_eye = target_pos + float3(0.0f, 4.0f, 0.0f);
				float seg_len = distance(blast_eye, target_eye);
				if(seg_len <= 1.0f)
					return true;
				Intersection hit = m_world.trace(
					Segment3F(blast_eye, target_eye),
					{Flags::wall_tile | Flags::door | Flags::occluding, ignore_ref});
				return !hit || hit.distance() + 1.5f >= seg_len;
			};
			// Per-entity hit roll of the retail area attack (0x6138ff..0x613969): margin = the
			// thrower's hit chance (0x615e80) against the entity - rand(0..100); < -50 no
			// damage, -50..0 x (margin + 75) / 100 (retailBlastHitMult)
			const Actor *thrower = m_world.refEntity<Actor>(g.source_ref);
			Maybe<Weapon> thrown;
			if(thrower && !g.proto_id.empty())
				if(auto idx = findProto(g.proto_id, ProtoId::weapon); idx.isValid())
					thrown = Weapon(idx);
			auto entityRoll = [&](const Entity *target) {
				if(!thrower || !thrown || target == thrower)
					return 1.0f;
				int chance = int(thrower->retailHitChance(*thrown, target, false, 0) * 100.0f + 0.5f);
				return retailBlastHitMult(chance - int(m_world.random() * 100.0f));
			};
			for(int n = 0; n < m_world.entityCount(); n++) {
				if(Actor *other = m_world.refEntity<Actor>(n)) {
					if(other->isDead())
						continue;
					float d = min(distance(other->pos(), g.target_pos),
								  distance(other->boundingBox().center(), g.target_pos));
					if(d <= blast_radius && hasBlastLOS(other->pos(), other->ref())) {
						float3 dir = other->pos() - g.target_pos;
						float len = length(dir);
						float3 force = len > 0.001f ? (dir / len) * 20.0f : float3(0.0f, 10.0f, 0.0f);
						// Retail area falloff (0x613836): clamp(1.2 - d / R, 0.75, 1.2)
						float falloff = retailBlastFalloff(distance(other->pos(), g.target_pos),
														   blast_radius);
						float dmg = grenade_damage * falloff * entityRoll(other);
						if(dmg <= 0.0f)
							continue;
						if(is_pulse) {
							const SoldierRPG *target_rpg = soldierRPGForEntity(other->ref());
							if(isRobotActor(other, target_rpg)) {
								dmg *= 2.0f;
								if(target_rpg && hasTrait(*target_rpg, "EMP Shielding"))
									dmg *= 0.70f;
							}
						}
						other->onImpact(dmg_type, dmg, force, source_ref);
						if(is_flash)
							other->applyStun(dmg); // retail special damage `stun`: 1 s per point
					}
				} else if(Turret *turret = m_world.refEntity<Turret>(n)) {
					if(turret->isDead())
						continue;
					float d = min(distance(turret->pos(), g.target_pos),
								  distance(turret->boundingBox().center(), g.target_pos));
					if(d <= blast_radius && hasBlastLOS(turret->pos(), turret->ref())) {
						float falloff = retailBlastFalloff(distance(turret->pos(), g.target_pos),
														   blast_radius);
						float dmg = (is_pulse ? grenade_damage * 2.0f : grenade_damage) * falloff *
									entityRoll(turret);
						if(dmg <= 0.0f)
							continue;
						turret->onImpact(dmg_type, dmg, float3(0.0f, 10.0f, 0.0f), source_ref);
					}
				}
			}
			audio::playSound("grenadeexplode", 1.0f);
			pushToast(det_toast);
			m_grenades.erase(m_grenades.begin() + i);
		} else {
			i++;
		}
	}

	if(m_barrier_toast_cooldown > 0.0)
		m_barrier_toast_cooldown = max(0.0, m_barrier_toast_cooldown - time_diff);
	if(m_exit_cohesion_toast_cooldown > 0.0)
		m_exit_cohesion_toast_cooldown = max(0.0, m_exit_cohesion_toast_cooldown - time_diff);

	m_mission_elapsed += time_diff;

	if(m_vehicle.active) {
		Actor *driver = nullptr;
		int driver_idx = -1;
		if(m_active_pc >= 0 && m_active_pc < pcCount()) {
			if(PlayableCharacter *p = pcAt(m_active_pc)) {
				Actor *cand = m_world.refEntity<Actor>(p->entityRef());
				if(cand && !cand->isDead() &&
				   std::find(m_vehicle.passenger_pcs.begin(), m_vehicle.passenger_pcs.end(),
							 m_active_pc) != m_vehicle.passenger_pcs.end()) {
					driver = cand;
					driver_idx = m_active_pc;
				}
			}
		}

		vector<int> alive_passengers;
		for(int idx : m_vehicle.passenger_pcs) {
			if(idx < 0 || idx >= pcCount())
				continue;
			PlayableCharacter *p = pcAt(idx);
			if(!p)
				continue;
			Actor *pax = m_world.refEntity<Actor>(p->entityRef());
			if(!pax || pax->isDead()) {
				soldierRPG(p->character().name()).in_vehicle = false;
				continue;
			}
			alive_passengers.push_back(idx);
			if(!driver) {
				driver = pax;
				driver_idx = idx;
			}
		}
		m_vehicle.passenger_pcs = std::move(alive_passengers);

		if(!driver) {
			m_vehicle.active = false;
			m_vehicle.ram_cooldown = 0.0;
			m_vehicle.passenger_pcs.clear();
			syncVehicleInstanceFromState();
		} else {
			int pilot = 25;
			const SoldierRPG *driver_rpg = nullptr;
			if(PlayableCharacter *driver_pc = pcAt(driver_idx)) {
				driver_rpg = &soldierRPG(driver_pc->character().name());
				pilot = driver_rpg->skills[(int)SkillId::pilot];
			}
			bool has_lead_foot = driver_rpg && hasPerkName(*driver_rpg, "Lead Foot");
			float speed_mult = m_vehicle.speed_mult * (1.0f + float(pilot) * 0.004f);
			if(has_lead_foot)
				speed_mult *= 1.20f;

			float3 prev_pos = m_vehicle.pos;
			// A broken vehicle (Requires Repair Object, or HP < 20% of max; 0x588d00) is not
			// drivable (vfunc +0x38c): it stays where it is
			if(retail::vehicleBroken(m_vehicle.hp, m_vehicle.max_hp, m_vehicle_requires_repair) &&
			   driver->pos() != prev_pos) {
				driver->setPos(prev_pos);
				driver->fixPosition();
			}
			float3 move_delta = driver->pos() - prev_pos;
			float move_dist = length(move_delta);
			if(move_dist > 0.001f && move_dist < 25.0f && speed_mult != 1.0f) {
				float3 boosted_pos = prev_pos + move_delta * speed_mult;
				FBox dest_box(boosted_pos, boosted_pos + driver->bboxSize());
				if(m_world.isInside(dest_box) &&
				   !m_world.findAny(dest_box, {Flags::static_entity | Flags::colliding, driver->ref()})) {
					driver->setPos(boosted_pos);
					driver->fixPosition();
				}
			}
			m_vehicle.pos = driver->pos();

			// Drive & steer via VehicleInstance (Pilot-scaled turning & turret tracking)
			if(m_vehicle_inst.type != VehicleSpec::canonicalType(m_vehicle.type))
				syncVehicleInstanceFromState();
			m_vehicle_inst.hp = m_vehicle.hp;
			m_vehicle_inst.cannon_ammo = m_vehicle.cannon_ammo;
			int eff_pilot = pilot + (has_lead_foot ? 40 : 0);
			float3 steer_target = driver->pos();
			if(move_dist <= 0.01f) {
				float2 fwd = angleToVector(driver->dirAngle());
				steer_target = m_vehicle_inst.pos + float3(fwd.x * 2.0f, 0.0f, fwd.y * 2.0f);
			}
			m_vehicle_inst.steerAndDrive(float(time_diff), steer_target, eff_pilot);
			m_vehicle_inst.pos = m_vehicle.pos;
			m_vehicle.dir_angle = m_vehicle_inst.angle;
			if(m_vehicle_inst.spec().has_turret) {
				Actor *nearest_hostile = nullptr;
				float best_hostile_dist = 65.0f;
				for(int n = 0; n < m_world.entityCount(); n++) {
					Actor *other = m_world.refEntity<Actor>(n);
					if(!other || other->factionId() <= 0 || other->isDead())
						continue;
					float d = distance(m_vehicle.pos, other->pos());
					if(d < best_hostile_dist) {
						best_hostile_dist = d;
						nearest_hostile = other;
					}
				}
				if(nearest_hostile)
					m_vehicle_inst.aimTurretAt(nearest_hostile->pos(), float(time_diff));
			}

			// Ram (retail VehicleController 0x580830, combat_rules.h retailRamDamage): every
			// unit the moving vehicle runs into, friend or foe, takes an attack by the driver:
			// one round, KnockOver, damage from the driver's Pilot, Full Metal Jacket. Retail bug
			// C13: the vehicle's damage type was empty, so DT / DR read as 0 (sp16; FINDINGS
			// R6.5: Pilot 150 did 6-9 to Stitch in leather, the raw roll); fixed: Normal damage
			// through the target's armour (Actor::onRetailRam). Squadmates
			// take the full roll too (no friendly-fire scale: R6.5's target was a squadmate).
			// A "large" unit is rammed only at >= Max Speed / 2; others at any speed. The
			// vehicle itself takes nothing. FINDINGS R5.1: "critically hit ... smashing him to
			// the ground". FreeFT keeps a 1 s cooldown per vehicle.
			if(m_vehicle.ram_cooldown > 0.0)
				m_vehicle.ram_cooldown = max(0.0, m_vehicle.ram_cooldown - time_diff);
			float ram_speed = distance(driver->pos(), prev_pos) / max(float(time_diff), 1e-4f);
			if(m_vehicle.ram_cooldown <= 0.0 && ram_speed > 0.5f) {
				bool running = driver->movePace() == 2; // Vehicle +0x571 (double click)
				bool rammed = false;
				for(int n = 0; n < m_world.entityCount(); n++) {
					Actor *other = m_world.refEntity<Actor>(n);
					if(!other || other == driver || other->isDead() || other->isDying())
						continue;
					if(const SoldierRPG *orpg = soldierRPGForEntity(other->ref());
					   orpg && orpg->in_vehicle)
						continue;
					if(distance(m_vehicle.pos, other->pos()) > 10.0f)
						continue;
					float3 osz = other->bboxSize();
					bool large = osz.x * osz.y * osz.z > 81.0f; // last10's "large" (volume > 81)
					if(large && ram_speed < 0.5f * m_vehicle_inst.spec().max_speed)
						continue;
					int dmg = retailRamDamage(pilot, running, m_world.random());
					CritResult cr;
					cr.knock_over = true;
					cr.finalize();
					float3 push_dir = other->pos() - m_vehicle.pos;
					combat_text::noteCritical(driver->ref(), other->ref(), cr, 0);
					driver->applyRetailCritical(*other, cr, push_dir);
					other->onRetailRam(dmg, float3(), driver->ref());
					rammed = true;
				}
				if(rammed)
					m_vehicle.ram_cooldown = 1.0;
			}

			for(int idx : m_vehicle.passenger_pcs) {
				if(idx == driver_idx)
					continue;
				if(PlayableCharacter *p = pcAt(idx)) {
					if(Actor *pax = m_world.refEntity<Actor>(p->entityRef())) {
						if(pax->currentOrder() == OrderTypeId::move)
							pax->setOrder(POrder(new IdleOrder()), true);
						pax->setPos(m_vehicle.pos);
						pax->setDirAngle(m_vehicle.dir_angle);
					}
				}
			}
		}
	}

	if(!m_world_text_announced && !m_world_text_rules.empty() && m_trigger_vm.triggerCount() == 0 &&
	   m_mission_elapsed >= 3.0) {
		m_world_text_announced = true;
		pushToast(m_world_text_rules[0]);
	}

	tickNaturalHealing(time_diff);
	// 0x4fc266 -> 0x502320: in-game alignment changes wear off towards the base matrix
	m_world.driftTeamAlignment(time_diff);

	if(m_mission_timer > 0.0) {
		// Display countdown only: retail timers never fail a mission by themselves; the map's
		// triggers decide what happens when one runs out.
		m_mission_timer -= time_diff;
		if(m_mission_timer <= 0.0)
			m_mission_timer = -1.0;
	}

	m_trigger_vm.tick(time_diff, m_world, *this);

	// Tutorial 1: unlock door1 once room1dummy3 is defeated (converted tut1.xml omits the key item)
	if(Str(m_world.mapName()) == "tut1.xml") {
		bool dummy3_dead = false;
		Door *door1 = nullptr;
		for(int n = 0; n < m_world.entityCount(); n++) {
			if(const Actor *a = m_world.refEntity<Actor>(n)) {
				if(a->tag() == "room1dummy3" && a->isDead())
					dummy3_dead = true;
			} else if(Door *d = m_world.refEntity<Door>(n)) {
				if(d->tag() == "door1")
					door1 = d;
			}
		}
		if(dummy3_dead && door1 && door1->isLocked())
			door1->setLocked(false);
	}

	// Update proximity landmines
	for(size_t i = 0; i < m_placed_mines.size();) {
		PlacedMine &mine = m_placed_mines[i];
		if(!mine.armed) {
			mine.arm_timer -= float(time_diff);
			if(mine.arm_timer <= 0.0f) {
				mine.arm_timer = 0.0f;
				mine.armed = true;
			}
			if(!(mine.timed && mine.armed)) {
				i++;
				continue;
			}
		}

		// Retail trap data of the placed item (timer mines explode when the timer runs out)
		const RetailTrapData *trap_data = nullptr;
		string trap_name = "Frag Mine";
		if(!mine.proto_id.empty())
			if(ProtoIndex pidx = findProto(mine.proto_id, ProtoId::other); pidx.isValid()) {
				auto &tproto = static_cast<const OtherItemProto &>(getProto(pidx));
				if(tproto.trap) {
					trap_data = &*tproto.trap;
					trap_name = tproto.name;
				}
			}

		bool triggered = mine.timed;
		bool is_item_trap = trap_data && trap_data->kind == RetailTrapKind::item;
		bool is_remote = trap_data && trap_data->kind == RetailTrapKind::trigger;
		if(!triggered && is_item_trap) {
			// Retail Item Trap: goes off when someone of another side opens the trapped object
			const Entity *tent = m_world.refEntity<Entity>(mine.target);
			if(!tent) {
				mine.target = findTrapTarget(mine.pos, 4.0f);
				tent = m_world.refEntity<Entity>(mine.target);
				mine.target_open = trapTargetOpen(tent);
				if(!tent) { // object gone: the trap stays inert
					i++;
					continue;
				}
			}
			bool open = trapTargetOpen(tent);
			if(open && !mine.target_open) {
				const Actor *opener = nullptr;
				float best = 24.0f;
				for(int n = 0; n < m_world.entityCount(); n++) {
					const Actor *a = m_world.refEntity<Actor>(n);
					if(!a || a->isDead())
						continue;
					float d = distance(a->boundingBox(), tent->boundingBox());
					if(d < best) {
						best = d;
						opener = a;
					}
				}
				triggered = opener && opener->factionId() != mine.owner_faction;
			}
			mine.target_open = open;
		}
		for(int n = 0; n < m_world.entityCount() && !triggered && !is_item_trap && !is_remote;
			n++) {
			// Trap::Think (0x5cdf80) has no side check: a placed mine goes off under any unit,
			// the trapper's own squad included
			Actor *actor = m_world.refEntity<Actor>(n);
			if(!actor || actor->isDead())
				continue;
			float d = min(distance(actor->pos(), mine.pos),
						  distance(actor->boundingBox().center(), mine.pos));
			if(d <= 2.5f) {
				const SoldierRPG *arpg = soldierRPGForEntity(actor->ref());
				if(arpg && hasPerkName(*arpg, "Light Step") && m_world.random() < 0.50f)
					continue;
				triggered = true;
				break;
			}
		}

		if(triggered && trap_data && trap_data->kind == RetailTrapKind::beacon) {
			// Retail Beacon (0x5d1263): on expiry the trap entity is only removed, no explosion
			m_placed_mines.erase(m_placed_mines.begin() + i);
			continue;
		}
		if(triggered && trap_data && trap_data->max_dmg <= 0) {
			// Bull Horn Trap: "a loud tone when the alarm is tripped" (alerts the trapper)
			pushToast(trap_name + ": alarm tripped!");
			m_placed_mines.erase(m_placed_mines.begin() + i);
			continue;
		}
		if(triggered) {
			if(is_item_trap)
				pushToast(trap_name + " was tripped!"); // claymore: "alert the trapper"
			EntityRef source_ref = m_pc ? m_pc->entityRef() : EntityRef();
			float mine_dmg = mine.damage;
			for(int n = 0; n < m_world.entityCount(); n++) {
				Actor *other = m_world.refEntity<Actor>(n);
				if(!other || other->isDead())
					continue;
				float d = min(distance(other->pos(), mine.pos),
							  distance(other->boundingBox().center(), mine.pos));
				if(d <= mine.radius) {
					float falloff = clamp(1.0f - d / (mine.radius * 1.25f), 0.35f, 1.0f);
					float3 dir = other->pos() - mine.pos;
					float len = length(dir);
					float3 force =
						len > 0.001f ? (dir / len) * 22.0f : float3(0.0f, 10.0f, 0.0f);
					if(trap_data) {
						// Retail Min..Max Damage x ammo variant; variant armour x scales DT/DR
						float rolled = float(trap_data->min_dmg) +
									   float(trap_data->max_dmg - trap_data->min_dmg) *
										   m_world.random();
						float dmg = rolled * trap_data->dmg_mult * mine_dmg * falloff;
						other->onImpact(trap_data->damage_type, dmg, force, source_ref, 0.0f,
										1.0f - trap_data->armour_mult);
						// Retail trap `Special Damage Type` (e.g. stun / knockover / poison)
						if(trap_data->special != SpecialDamage::none)
							Impact::applySpecialDamage(other, trap_data->special, dmg, force);
					} else {
						other->onImpact(DamageType::explosive, mine_dmg * falloff, force,
										source_ref);
					}
				}
			}
			audio::playSound("grenadeexplode", 1.0f);
			pushToast(trap_name + " detonated!");
			m_placed_mines.erase(m_placed_mines.begin() + i);
		} else {
			i++;
		}
	}

	Str map_name = m_world.mapName();
	string map_str(map_name);
	bool is_combat_tut =
		map_name == "tut2a.xml" || map_name == "tut2b.xml" || map_name == "tut2c.xml";
	bool is_mission = startsWithIgnoreCase(map_str, "mission");

	int living = 0;
	int living_vips = 0;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Actor *actor = m_world.refEntity<Actor>(n);
		if(!actor || actor->isDead() || actor->isDying())
			continue;
		if(actor->factionId() > 0)
			living++;
		else if(is_mission && actor->factionId() == 0 && !actor->tag().empty() &&
				!isValidIndex(findPC(actor->ref())))
			living_vips++;
	}
	m_living_enemies = living;
	// Retail kill experience for units the squad killed (any side)
	int kill_xp = 0;
	for(int n = 0; n < m_world.entityCount(); n++) {
		Actor *actor = m_world.refEntity<Actor>(n);
		if(!actor || actor->killCounted() || !(actor->isDead() || actor->isDying()))
			continue;
		actor->setKillCounted();
		EntityRef killer = actor->lastAttacker();
		if(!killer || killer == actor->ref() || !isValidIndex(findPC(killer)))
			continue;
		// Retail Actor death (0x54cf60..0x54d06f): a squad kill of a unit whose team is not
		// hostile to the squad (own side or neutral) costs the main character 100 reputation
		// if it was the killer's target, else 10. Retail reads the base matrix (world+0x520),
		// so in-game alignment changes (0x502200, e.g. the damage that killed it) do not count.
		bool not_hostile =
			actor->factionId() == 0 || actor->factionId() <= FactionRelations::neutralFactionId(0);
		if(const auto &rel = m_world.factions(); rel.isValid() && actor->retailTeam() >= 0 &&
												 actor->retailTeam() < rel.teamCount())
			not_hostile = actor->retailTeam() == rel.squadTeam() ||
						  rel.baseAlignment(actor->retailTeam(), rel.squadTeam()) >= 0;
		if(not_hostile) {
			const Actor *killer_actor = m_world.refEntity<Actor>(killer);
			campaignState().karma -=
				killer_actor && killer_actor->isAttacking(actor->ref()) ? 100 : 10;
		}
		// Retail Actor death 0x54d077..0x54d1a5 -> 0x502200 (after the karma): the victim's team alignment
		// towards the squad drops by 4 if it was the killer's attack target, else by 2
		{
			const Actor *killer_actor = m_world.refEntity<Actor>(killer);
			retailAlignmentEvent(killer, actor->ref(),
								 killer_actor && killer_actor->isAttacking(actor->ref()) ?
									 retail_alignment_kill_target :
									 retail_alignment_kill_other);
		}
		// Retail bug S13: squadmates counted too ("Gained 1 experience points." for killing one),
		// although Squad::OnKill (0x4e05c8) means to skip units of the squad's own team; fixed:
		// no kill XP for a squad member (its XP still sets the level for Rabid below)
		int victim_xp = 0;
		if(SoldierRPG *victim_rpg = soldierRPGForEntity(actor->ref())) {
			victim_xp = victim_rpg->xp;
		} else {
			sscanf(actor->retailUnarmed().c_str(), "%d", &victim_xp);
			kill_xp += retailKillXP(*actor);
		}
		// Rabid (trait 22, BOS.exe 0x54daec): the killer gains min(2 + victim level / 3, 10) AP
		// (unrounded; victim level from its XP, 0x57e260)
		if(SoldierRPG *krpg = soldierRPGForEntity(killer); krpg && hasPerkName(*krpg, "Rabid")) {
			int victim_level = 1;
			while(victim_level < retail::max_level &&
				  victim_xp >= retail::xpForLevel(victim_level + 1))
				victim_level++;
			krpg->ap += retailRabidKillAP(victim_level);
		}
	}
	// Retail pools TB kill XP until combat ends ("Gained N experience points" on the way back
	// to real time, FINDINGS R3.6; Squad::OnKill 0x4e061c).
	if(kill_xp > 0 && isTurnBasedMode(combatMode()))
		m_tb_kill_xp_pool += kill_xp;
	else if(kill_xp > 0)
		awardKillXP(kill_xp);

	if(is_mission && living_vips < m_living_vips)
		pushToast("Warning: Friendly VIP casualty!");
	m_living_vips = living_vips;

	// Passive trap detection scan every 0.5s
	m_npc_unarmed_accum -= time_diff;
	if(m_npc_unarmed_accum <= 0.0) {
		m_npc_unarmed_accum = 2.0;
		updateNpcUnarmed();
	}
	m_trap_scan_accum += time_diff;
	if(m_trap_scan_accum >= 0.5) {
		m_trap_scan_accum = std::fmod(m_trap_scan_accum, 0.5);
		if(auto scan_client_it = m_clients.find(0); scan_client_it != m_clients.end()) {
			for(const auto &pc_entry : scan_client_it->second.pcs) {
				const Actor *pc_actor = m_world.refEntity<Actor>(pc_entry.entityRef());
				if(!pc_actor || pc_actor->isDead())
					continue;
				const SoldierRPG &pc_rpg = soldierRPG(pc_entry.character().name());
				if(pc_rpg.unconscious)
					continue;
				// Detection uses the unit's current Perception (stats +0xd, BOS.exe 0x608a60:
				// SPECIAL after traits / chems / armour, clamped to [1, racial max + 2]).
				int eff_per = clamp(pc_rpg.per +
										pc_actor->inventory().armour().proto().effect("perception"),
									1, retail::raceRules(pc_rpg.race).stat_max[1] + 2);
				for(int n = 0; n < m_world.entityCount(); n++) {
					const Trigger *tr = m_world.refEntity<Trigger>(n);
					if(!tr || tr->classId() != TriggerClassId::trap_zone || !tr->isActive() ||
					   tr->tag() == "PlayerMine")
						continue;
					int trap_idx = tr->ref().index();
					if(m_detected_traps.count(trap_idx) > 0)
						continue;
					// Retail detection range (retailTrapDetectRange), retail tiles; no roll
					int range = retailTrapDetectRange(eff_per, pc_rpg.skills[(int)SkillId::traps],
													  tr->trapDifficulty(), tr->trapSkillRoll());
					float dist = distance(pc_actor->boundingBox(), tr->boundingBox());
					// Trap::Think (0x5cdf80) also needs line of sight from the trap to the unit
					// (0x553790 -> unit visibility 0x4ff340): no detection through walls
					auto trapInSight = [&] {
						const FBox &pb = pc_actor->boundingBox(), &tb = tr->boundingBox();
						float3 eye(pb.center().x, pb.max().y - 1.0f, pb.center().z);
						float3 spot(tb.center().x, tb.min().y + 1.0f, tb.center().z);
						float len = distance(eye, spot);
						if(len <= 1.0f)
							return true;
						Intersection hit = m_world.trace(
							Segment3F(eye, spot),
							{Flags::wall_tile | Flags::door | Flags::occluding, pc_actor->ref()});
						return !hit || hit.distance() + 1.0f >= len;
					};
					if(dist < float(range) * retail_tile_units && trapInSight()) {
						m_detected_traps.insert(trap_idx);
						// log_trapFound: "<user> discovered an active <thing>."
						string thing = "trap";
						if(!tr->trapProto().empty())
							if(ProtoIndex pidx = findProto(tr->trapProto(), ProtoId::other);
							   pidx.isValid())
								thing = static_cast<const OtherItemProto &>(getProto(pidx)).name;
						pushToast(pc_entry.character().name() + " discovered an active " + thing +
								  ".");
					}
				}
			}
		}
	}

	bool overlapping_bunker_exit = false;
	bool overlapping_radiation = false;
	auto client_it = m_clients.find(0);
	if(client_it != m_clients.end()) {
		for(const auto &pc_entry : client_it->second.pcs) {
			Actor *actor = m_world.refEntity<Actor>(pc_entry.entityRef());
			if(!actor || actor->isDead())
				continue;

			SoldierRPG &rpg = soldierRPG(pc_entry.character().name());
			if(!m_enemy_turn)
				actor->setBonusAC(0);

			// Retail has no bleed-out (catalogue row 177): a PC left at <= 0 HP (e.g. by a script
			// or a stale save) is dead.
			if(rpg.unconscious || actor->hitPoints() <= 0) {
				rpg.unconscious = false;
				rpg.bleedout_accum = 0.0;
				if(actor->hitPoints() <= 0 && !actor->isDying()) {
					rpg.kia = true;
					actor->setOrder(POrder(new DieOrder(DeathId::normal)), true);
					continue;
				}
			}

			// Retail timed item effects: the mission game clock runs 3x mission time
			// (retail_lab FINDINGS R2.21: 1 game hour = 1 200 000 ms)
			tickRetailItems(actor, rpg, pc_entry.character().name(),
							time_diff * retail_game_seconds_per_mission_second);

			// Tick temporary chem timers and skill cooldowns
			if(rpg.rad_resist_timer > 0.0)
				rpg.rad_resist_timer = max(0.0, rpg.rad_resist_timer - time_diff);
			if(rpg.first_aid_cooldown > 0.0)
				rpg.first_aid_cooldown = max(0.0, rpg.first_aid_cooldown - time_diff);
			if(rpg.doctor_cooldown > 0.0)
				rpg.doctor_cooldown = max(0.0, rpg.doctor_cooldown - time_diff);
			if(rpg.buffout_timer > 0.0) {
				rpg.buffout_timer -= time_diff;
				if(rpg.buffout_timer <= 0.0) {
					rpg.buffout_timer = 0.0;
					rpg.str -= rpg.buffout_str_bonus;
					rpg.end -= rpg.buffout_end_bonus;
					rpg.buffout_str_bonus = 0;
					rpg.buffout_end_bonus = 0;
					clampRacialStats(rpg);
					int new_max_hp = soldierMaxHP(actor, &rpg);
					actor->setMaxHitPoints(new_max_hp);
					if(actor->hitPoints() > new_max_hp)
						actor->setHitPoints(new_max_hp);
					pushToast(pc_entry.character().name() + ": Buffout wore off");
				}
			}
			if(rpg.mentats_timer > 0.0) {
				rpg.mentats_timer -= time_diff;
				if(rpg.mentats_timer <= 0.0) {
					rpg.mentats_timer = 0.0;
					rpg.per -= rpg.mentats_per_bonus;
					rpg.intel -= rpg.mentats_int_bonus;
					rpg.cha -= rpg.mentats_cha_bonus;
					rpg.mentats_per_bonus = 0;
					rpg.mentats_int_bonus = 0;
					rpg.mentats_cha_bonus = 0;
					clampRacialStats(rpg);
					pushToast(pc_entry.character().name() + ": Mentats wore off");
				}
			}
			if(rpg.psycho_timer > 0.0) {
				rpg.psycho_timer -= time_diff;
				if(rpg.psycho_timer <= 0.0) {
					rpg.psycho_timer = 0.0;
					rpg.intel += rpg.psycho_int_penalty;
					rpg.psycho_int_penalty = 0;
					clampRacialStats(rpg);
					pushToast(pc_entry.character().name() + ": Psycho wore off");
				}
			}
			if(rpg.jet_timer > 0.0) {
				rpg.jet_timer -= time_diff;
				if(rpg.jet_timer <= 0.0) {
					rpg.jet_timer = 0.0;
					rpg.ap = min(rpg.ap, effectiveMaxAP(rpg));
					pushToast(pc_entry.character().name() + ": Jet wore off");
				}
			}
			if(rpg.voodoo_timer > 0.0) {
				rpg.voodoo_timer -= time_diff;
				if(rpg.voodoo_timer <= 0.0) {
					rpg.voodoo_timer = 0.0;
					pushToast(pc_entry.character().name() + ": Voodoo wore off");
				}
			}
			if(rpg.alcohol_timer > 0.0) {
				rpg.alcohol_timer -= time_diff;
				if(rpg.alcohol_timer <= 0.0) {
					rpg.alcohol_timer = 0.0;
					rpg.str = max(1, rpg.str - rpg.alcohol_str_bonus);
					rpg.per += rpg.alcohol_per_penalty;
					rpg.intel += rpg.alcohol_int_penalty;
					rpg.alcohol_str_bonus = 0;
					rpg.alcohol_per_penalty = 0;
					rpg.alcohol_int_penalty = 0;
					clampRacialStats(rpg);
					pushToast(pc_entry.character().name() + ": Alcohol wore off");
				}
			}
			if(rpg.healing_powder_timer > 0.0) {
				rpg.healing_powder_timer -= time_diff;
				if(rpg.healing_powder_timer <= 0.0)
					rpg.healing_powder_timer = 0.0;
			}
			if(rpg.mutie_timer > 0.0) {
				rpg.mutie_timer -= time_diff;
				if(rpg.mutie_timer <= 0.0) {
					rpg.mutie_timer = 0.0;
					pushToast(pc_entry.character().name() + ": Mutie wore off");
				}
			}
			if(rpg.afterburner_timer > 0.0) {
				rpg.afterburner_timer -= time_diff;
				if(rpg.afterburner_timer <= 0.0) {
					rpg.afterburner_timer = 0.0;
					rpg.ap = min(rpg.ap, effectiveMaxAP(rpg));
					pushToast(pc_entry.character().name() + ": Afterburner Gum wore off");
				}
			}
			if(rpg.super_stim_timer > 0.0) {
				rpg.super_stim_timer -= time_diff;
				if(rpg.super_stim_timer <= 0.0) {
					rpg.super_stim_timer = 0.0;
					int delayed_dmg = rpg.super_stim_pending_dmg;
					rpg.super_stim_pending_dmg = 0;
					if(delayed_dmg > 0 && !actor->isDead()) {
						int safe_dmg = min(delayed_dmg, max(0, actor->hitPoints() - 1));
						if(safe_dmg > 0)
							adjustActorHP(actor, -safe_dmg);
						pushToast(pc_entry.character().name() + ": Super Stimpak wear-off (-" +
								  std::to_string(safe_dmg) + " HP)");
					}
				}
			}
			if(rpg.addiction_timer > 0.0) {
				rpg.addiction_timer -= time_diff;
				if(rpg.addiction_timer <= 0.0) {
					rpg.addiction_timer = 0.0;
					pushToast(pc_entry.character().name() + " overcame chem withdrawal!");
				}
			}
			if(rpg.stealth_boy_timer > 0.0) {
				rpg.stealth_boy_timer -= time_diff;
				if(rpg.stealth_boy_timer <= 0.0) {
					rpg.stealth_boy_timer = 0.0;
					rpg.skills[(int)SkillId::sneak] =
						max(0, rpg.skills[(int)SkillId::sneak] - rpg.stealth_boy_sneak_bonus);
					rpg.stealth_boy_sneak_bonus = 0;
					pushToast(pc_entry.character().name() + ": Stealth Boy wore off");
				}
			}

			// Poison tick every 5s (-2 HP, decrement poison); robots are immune
			if(rpg.poison > 0) {
				if(isRobotSoldier(rpg, actor)) {
					rpg.poison = 0;
					rpg.poison_accum = 0.0;
				} else {
					rpg.poison_accum += time_diff;
					if(rpg.poison_accum >= 5.0) {
						int pticks = int(rpg.poison_accum / 5.0);
						rpg.poison_accum -= double(pticks) * 5.0;
						// Retail poisonResist: 5*EN (not with Fast Metabolism) + race + Snakeater 25/rank
						float poison_resist =
							clamp(float(retailDerivedStats(rpg).poison_resist) / 100.0f, 0.0f, 1.0f);
						for(int pt = 0; pt < pticks && rpg.poison > 0 && !actor->isDead(); pt++) {
							if(poison_resist <= 0.0f || m_world.random() >= poison_resist)
								adjustActorHP(actor, -2);
							rpg.poison = max(0, rpg.poison - 1);
							if(actor->hitPoints() <= 0) {
								rpg.kia = true;
								actor->setOrder(POrder(new DieOrder(DeathId::normal)), true);
								pushToast(pc_entry.character().name() + " succumbed to poison!");
							}
						}
					}
					if(actor->isDead())
						continue;
				}
			}

			// Retail has no instant radiation death: radiation kills only through the negative
			// healRate of natural healing (0x57c770, tickNaturalHealing)

			// Glowing One radioactive aura, BOS.exe 0x57cb90 (from the actor think 0x56c7aa, every
			// 10000 ms of game time, first at once): a unit with the Glowing One trait
			// (actor+0xd80 = stats+0x133) gives every unit within 10 tiles (0x421360, radius
			// 10.0) that does not glow itself (vfunc 0x360 0x56cec0: Glowing One or radiation
			// >= 400) 2.0 rads via vfunc 0x5e0 (0x57b4c0), scaled by 1 - radResist / 100
			// (retail bug C15 fixed: retail used trunc(radResist / 100)).
			// No side, race or robot test.
			if(hasTrait(rpg, "Glowing One")) {
				rpg.glowing_aura_accum -= time_diff;
				while(rpg.glowing_aura_accum <= 0.0) {
					rpg.glowing_aura_accum += 10.0;
					for(const auto &ally_entry : client_it->second.pcs) {
						if(ally_entry.entityRef() == actor->ref())
							continue;
						Actor *ally_actor = m_world.refEntity<Actor>(ally_entry.entityRef());
						if(!ally_actor || ally_actor->isDead())
							continue;
						if(distance(actor->pos(), ally_actor->pos()) >
						   10.0f * world_units_per_retail_tile)
							continue;
						SoldierRPG &ally_rpg = soldierRPG(ally_entry.character().name());
						if(hasTrait(ally_rpg, "Glowing One") || ally_rpg.radiation >= 400)
							continue;
						int gain = retailGlowingAuraRads(retailDerivedStats(ally_rpg).rad_resist);
						if(gain > 0)
							addRadiation(ally_actor, ally_rpg, gain); // + Rad Child (0x57b630)
						else
							ally_rpg.radiation = clamp(ally_rpg.radiation + gain, 0, 1000);
					}
					// Retail doses every unit, NPCs included (they keep their own radiation)
					doseNpcsAround(*actor, 10.0f * world_units_per_retail_tile);
				}
			}

			// Regenerate AP in CTB mode
			// Manual p.13/p.29: "Characters with more APs regenerate them faster", scaled by
			// bos.cfg game.ctbSpeed (= 1). MEASURED: a full pool refills in ~7 s (FINDINGS §12).
			if(campaignState().combat_mode == CombatMode::ctb) {
				constexpr float ctb_speed = 1.0f, full_refill_seconds = retail_ctb_full_refill_seconds;
				float max_ap = effectiveMaxAP(rpg);
				rpg.ap = min(max_ap, rpg.ap + float(time_diff) * ctb_speed * max_ap /
												  full_refill_seconds);
			}

			// fin28: overwatch fires through the SentryAI think (0x53df00 off the unit's turn with
			// +0xfe8 armed), in the squad sentry loop below

			FBox actor_box = actor->boundingBox();
			bool pc_in_radiation = false;
			for(int n = 0; n < m_world.entityCount(); n++) {
				Trigger *trigger = m_world.refEntity<Trigger>(n);
				if(!trigger)
					continue;

				if(trigger->classId() == TriggerClassId::exit_zone && trigger->isActive()) {
					if(overlaps(actor_box, trigger->boundingBox())) {
						if(trigger->tag() == "BunkerExit") {
							overlapping_bunker_exit = true;
							if(!m_in_bunker_exit) {
								m_in_bunker_exit = true;
								m_pending_speech_tag = "OPEN_WORLD_MAP";
							}
						} else if(m_pending_next_map.empty() && !m_trigger_vm.scriptEndsMission()) {
							// Maps whose triggers end the mission (End Mission / Goto Mission,
							// usually on "All Alive at Exit Grid") are left only through them;
							// the exit grid alone leaves maps without such a script.
							bool blocked_by_cohesion = false;
							if(is_mission && !map_str.starts_with("bunker") && m_living_enemies > 0) {
								int conscious_pcs = 0;
								bool has_straggler = false;
								float3 exit_center = trigger->boundingBox().center();
								for(const auto &other_pc : client_it->second.pcs) {
									const Actor *oa = m_world.refEntity<Actor>(other_pc.entityRef());
									if(!oa || oa->isDead())
										continue;
									if(soldierRPG(other_pc.character().name()).unconscious)
										continue;
									conscious_pcs++;
									if(distance(oa->pos(), exit_center) > 30.0f &&
									   distance(oa->boundingBox(), trigger->boundingBox()) > 30.0f)
										has_straggler = true;
								}
								if(conscious_pcs > 1 && has_straggler) {
									blocked_by_cohesion = true;
									if(m_exit_cohesion_toast_cooldown <= 0.0) {
										pushToast("Gather your squad at the exit grid!");
										m_exit_cohesion_toast_cooldown = 2.5;
									}
								}
							}
							if(blocked_by_cohesion)
								continue;
							// Route by the retail campaign table first: exit targets baked into
							// older converted maps sent mission04 to bunker01 and m24/m25 to
							// bunker05.
							if(isRandomEncounterMap(map_str)) {
								// Retail: leaving an encounter returns to the world map
								if(!m_encounter_exit_requested) {
									m_encounter_exit_requested = true;
									syncSquadToCampaignState();
									requestWorldMap();
								}
								continue;
							}
							if(isTutorialMap(m_world.mapName())) {
								// Standalone tutorial: its exit grid leads back to the menu
								requestReturnToMenu();
								continue;
							}
							string next = nextCampaignMap(m_world.mapName());
							if(next.empty())
								next = trigger->targetMap();
							if(next == "VICTORY") {
								syncSquadToCampaignState();
								if(!m_victory_triggered) {
									m_victory_triggered = true;
									m_pending_speech_tag = "CAMPAIGN_VICTORY";
								}
							} else if(!next.empty()) {
								string cur_map = m_world.mapName();
								// Retail marks a mission complete only through its triggers
								// (Mission Complete / End Mission)
								syncSquadToCampaignState();
								finalizeMissionDebrief(cur_map, false);
								printf("Exit zone reached! Advancing to %s\n", next.c_str());
								m_pending_next_map = std::move(next);
							}
						}
					}
				} else if(trigger->classId() == TriggerClassId::speech_zone) {
					const string &stag = trigger->tag();
					if(!stag.empty() && !stag.starts_with("MISSION_TIMER:") &&
					   !stag.starts_with("OBJECTIVE_TEXT:") && !stag.starts_with("SCRIPT_RULE:") &&
					   stag != m_last_speech_zone &&
					   overlaps(actor_box, trigger->boundingBox())) {
						m_last_speech_zone = stag;
						m_pending_speech_tag = stag;
					}
				} else if(trigger->classId() == TriggerClassId::trap_zone && trigger->isActive()) {
					// Retail Trap::Think (BOS.exe 0x5cdf80): a pressure mine goes off when a unit
					// in contact is moving (Walk / Run / Climb actions); sneaking does not
					// matter and standing on it does not set it off. Light Step: it goes off
					// only with rand() <= 0.2 (here rolled once per step onto the mine).
					int trap_idx = trigger->ref().index();
					bool contact = overlaps(actor_box, trigger->boundingBox());
					if(!contact)
						m_light_step_traps.erase(trap_idx);
					auto act = actor->action();
					bool moving = act == Action::walk || act == Action::run ||
								  act == Action::climb_up || act == Action::climb_down;
					if(trigger->tag() != "PlayerMine" && contact && moving) {
						if(m_light_step_traps.count(trap_idx) > 0)
							continue;
						if(hasPerkName(rpg, "Light Step") && m_world.random() > 0.2f) {
							m_light_step_traps.insert(trap_idx);
							pushToast(pc_entry.character().name() + " avoided trap (Light Step)!");
							continue;
						}
						int dmg = trigger->damage() > 0 ? trigger->damage() : 35;
						if(!detonateRetailMapTrap(*trigger))
							actor->onImpact(DamageType::explosive, float(dmg),
											float3(0.0f, 8.0f, 0.0f), trigger->ref());
						trigger->setActive(false);
						m_detected_traps.erase(trap_idx);
						pushToast("Triggered mine/trap!");
					}
				} else if(trigger->classId() == TriggerClassId::radiation_zone &&
						  trigger->isActive()) {
					if(overlaps(actor_box, trigger->boundingBox())) {
						overlapping_radiation = true;
						if(!m_in_radiation_zone) {
							m_in_radiation_zone = true;
							pushToast("Entering radiation zone!");
						}
						if(!pc_in_radiation) {
							pc_in_radiation = true;
							rpg.rad_accum += time_diff;
							if(rpg.rad_accum >= 0.5) {
								int ticks = int(rpg.rad_accum / 0.5);
								rpg.rad_accum -= double(ticks) * 0.5;
								if(rpg.rad_resist_timer <= 0.0 && !isRobotSoldier(rpg, actor)) {
									// Retail radiationResist: 2*EN (not with Fast Metabolism) + race
									// + Rad Resistance 15/rank + Glowing One 35
									float rad_scale = clamp(
										1.0f - float(retailDerivedStats(rpg).rad_resist) / 100.0f,
										0.0f, 1.0f);
									int rad_gain = 0;
									for(int t = 0; t < ticks; t++)
										if(m_world.random() < rad_scale)
											rad_gain++;
									addRadiation(actor, rpg, rad_gain); // + Rad Child
								}
							}
						}
					}
				} else if(trigger->classId() == TriggerClassId::force_barrier &&
						  trigger->isActive()) {
					FBox barrier_box = trigger->boundingBox();
					if(overlaps(actor_box, barrier_box)) {
						if(actor->currentOrder() == OrderTypeId::move)
							actor->setOrder(POrder(new IdleOrder()), true);

						float push_neg_x = actor_box.max().x - barrier_box.min().x;
						float push_pos_x = barrier_box.max().x - actor_box.min().x;
						float push_neg_z = actor_box.max().z - barrier_box.min().z;
						float push_pos_z = barrier_box.max().z - actor_box.min().z;

						float best_push = push_neg_x;
						float3 push(-(push_neg_x + 0.5f), 0.0f, 0.0f);
						if(push_pos_x < best_push) {
							best_push = push_pos_x;
							push = float3(push_pos_x + 0.5f, 0.0f, 0.0f);
						}
						if(push_neg_z < best_push) {
							best_push = push_neg_z;
							push = float3(0.0f, 0.0f, -(push_neg_z + 0.5f));
						}
						if(push_pos_z < best_push)
							push = float3(0.0f, 0.0f, push_pos_z + 0.5f);

						actor->setPos(actor->pos() + push);
						actor_box = actor->boundingBox();

						if(m_barrier_toast_cooldown <= 0.0) {
							pushToast("Force barrier active - find a switch/console [E]!");
							m_barrier_toast_cooldown = 2.0;
						}
					}
				}
			}
			if(!pc_in_radiation)
				rpg.rad_accum = 0.0;
		}
	}
	if(!overlapping_bunker_exit)
		m_in_bunker_exit = false;
	if(!overlapping_radiation)
		m_in_radiation_zone = false;

	// Squad AI stances for all alive idle PCs in CTB and Real-Time modes. fin28: in TB / ITB the
	// SentryAI think (0x53df00) returns at once on the unit's own turn (vfunc 0x7fc = 0x570be0)
	// and unless overwatch is armed (vfunc 0x80c, +0xfe8): it runs only for an armed unit off its
	// turn, which is retail's overwatch
	const bool tb_sentry = isTurnBasedMode(combatMode());
	{
		Actor *leader = m_pc ? m_world.refEntity<Actor>(m_pc->entityRef()) : nullptr;
		int follow_slot = 1;
		for(int i = 0; i < pcCount(); i++) {
			PlayableCharacter *p = pcAt(i);
			if(!p)
				continue;
			Actor *actor = m_world.refEntity<Actor>(p->entityRef());
			if(!actor || actor->isDead())
				continue;
			bool is_active = (i == m_active_pc);
			int my_slot = is_active ? 0 : follow_slot++;
			SoldierRPG &rpg = soldierRPG(p->character().name());
			// (the SentryAI think also runs during its own walk-up, 0x53e58d)
			// (fin26: a command waiting out its reaction delay keeps the unit busy too)
			if(rpg.in_vehicle || rpg.unconscious || actor->hasPendingOrders() ||
			   (actor->currentOrder() != OrderTypeId::idle && !actor->isSentryWalkUp()))
				continue;
			if(tb_sentry && (!rpg.overwatch || sentryOwnTurn(i)))
				continue;
			const bool overwatch_think = tb_sentry;

			SentryMode sentry = sentryMode(i);
			// Commanded target (+0x1bd): FreeFT's CTB persistent attack. Retail's 0x53f480 looks
			// at it before the Off test, so an Off sentry still thinks while it has one.
			EntityRef commanded;
			if(auto it = m_auto_attacks.find(actor->ref()); it != m_auto_attacks.end()) {
				// its attack order was just sent (updateAutoAttacks / the click): wait for it
				if(it->second.issued)
					continue;
				commanded = it->second.target;
			}
			if(sentry == SentryMode::passive)
				rpg.sentry_alert = false;
			if(m_squad_stance == SquadStance::follow && sentry == SentryMode::passive &&
			   !commanded && !rpg.overwatch) {
				if(!is_active && leader && !leader->isDead() &&
				   distance(actor->pos(), leader->pos()) > 14.0f) {
					float3 target =
						leader->pos() +
						computeFormationOffset(m_squad_formation, my_slot, leader->dirAngle());
					FBox test_box(target, target + actor->bboxSize());
					if(!m_world.isInside(test_box))
						target = leader->pos();
					int3 dest_i((int)std::lround(target.x), (int)std::lround(target.y),
								(int)std::lround(target.z));
					actor->setOrder(POrder(new MoveOrder(dest_i, true)), true);
				}
			} else if(sentry != SentryMode::passive || commanded || rpg.overwatch) {
				// Retail SentryAI (0x53df00 think, 0x53f480 target search; combat_rules.h)
				double now = m_world.currentTime();
				if(now < rpg.sentry_next_think)
					continue;
				rpg.sentry_next_think = now + retail_sentry_think_seconds;
				const ActorInventory &sinv = actor->inventory();
				int retail_mode = sentry == SentryMode::passive	  ? 0 :
								  sentry == SentryMode::defensive ? 1 :
																	2;
				FBox abox = actor->boundingBox();
				float a_radius = retailBBoxRadiusTiles(abox.width(), abox.depth());
				auto gapTo = [&](const Entity *u) {
					FBox ubox = u->boundingBox();
					return retailSurfaceDistanceTiles(
						distance(abox.center(), ubox.center()),
						a_radius + retailBBoxRadiusTiles(ubox.width(), ubox.depth()));
				};
				// vfunc 0x480: alive (retail turrets are actors: FreeFT Turrets count too)
				auto living = [&](EntityRef ref) -> ThinkingEntity * {
					ThinkingEntity *u = ref ? m_world.refEntity<ThinkingEntity>(ref) : nullptr;
					return u && !u->isDead() && !u->isDying() ? u : nullptr;
				};
				bool cmd_alive = living(commanded) != nullptr;

				// 0x53f480 every 0.5 s (+0x1a9); in between the last target is kept
				if(now >= rpg.sentry_next_search) {
					rpg.sentry_next_search = now + retail_sentry_search_seconds;
					// (retail bug A19 fixed: the commanded target is kept seen or not; an overwatch think
					// off the unit's turn does not walk, so it keeps retail's seen test)
					bool cmd_ok =
						cmd_alive && (!overwatch_think || actor->canSee(commanded, false));
					std::vector<RetailSentryUnit> attackers, enemies;
					for(auto aref : rpg.sentry_attackers)
						if(const ThinkingEntity *u = m_world.refEntity<ThinkingEntity>(aref)) {
							RetailSentryUnit unit;
							unit.id = aref.index();
							unit.alive = !u->isDead() && !u->isDying();
							unit.visible = unit.alive && actor->canSee(aref, false);
							unit.ready = unit.visible && actor->retailSentryGateOpen(*u, sentryThreshold(i));
							unit.gap = gapTo(u);
							attackers.push_back(unit);
						}
					// 0x4e3fd0: living units of teams hostile to the unit's within 100 units;
					// hidden popup turrets are skipped
					float search_radius = retail_sentry_search_radius * world_units_per_retail_tile;
					for(int n = 0; n < m_world.entityCount(); n++) {
						bool hidden = false;
						ThinkingEntity *other = m_world.refEntity<Actor>(n);
						if(!other)
							if(const Turret *turret = m_world.refEntity<Turret>(n)) {
								other = m_world.refEntity<ThinkingEntity>(n);
								auto act = turret->action();
								hidden = retailSentryTurretHidden(
									turret->proto().canHide(),
									act != TurretAction::hiding && act != TurretAction::hidden);
							}
						if(!other || other == actor || other->isDead() || other->isDying() ||
						   !m_world.factionsHostile(actor->factionId(), other->factionId()))
							continue;
						float d = distance(abox.center(), other->boundingBox().center());
						if(d > search_radius)
							continue;
						RetailSentryUnit unit;
						unit.id = n;
						unit.hidden_turret = hidden;
						unit.visible = actor->canSee(other->ref(), false);
						unit.ready = unit.visible && !hidden &&
									 actor->retailSentryGateOpen(*other, sentryThreshold(i));
						float dt = d / world_units_per_retail_tile;
						unit.dist_sq = dt * dt;
						enemies.push_back(unit);
					}
					// (armed: the Off / Defensive tests 0x53edd0 / 0x53ee40 fail in every mode, so
					// an overwatch unit searches as Aggressive after its commanded target)
					auto search = retailSentrySearch(retail_mode, rpg.overwatch, commanded.index(), cmd_ok,
													 attackers, enemies);
					// Defensive: an enemy in sight but no attacker flashes the tab (Manual p.17)
					rpg.sentry_alert = search.alert;
					const Entity *found =
						search.target >= 0 ? m_world.refEntity<Entity>(search.target) : nullptr;
					rpg.sentry_target = found ? found->ref() : EntityRef();
					if(!search.found)
						continue;
				}
				ThinkingEntity *best_hostile = living(rpg.sentry_target);
				if(best_hostile) {
					// SentryAI 0x53fc80: Hand1's weapon not ready (0x53fed0) -> swap to Hand2;
					// Hand2's not ready either -> swap back, no shot this think. FreeFT swaps
					// with an order (no AP) and shoots on the next think.
					{
						int active = sinv.activeHand();
						const Item &held = sinv.handItem(active);
						bool held_weapon = !held.isDummy() && held.type() == ItemType::weapon;
						bool ready = actor->retailSentryReady(*best_hostile, active);
						bool other_ready = !ready && active == 0 && held_weapon &&
										   actor->retailSentryReady(*best_hostile, 1);
						auto swap = retailSentryHandSwap(ready, !overwatch_think, active, held_weapon,
														 other_ready);
						if(swap == RetailHandSwap::swap_back)
							continue;
						if(swap == RetailHandSwap::swap) {
							actor->setOrder(POrder(EquipItemOrder::selectHand(1)), true);
							continue;
						}
					}
					// 0x53e2c7: the active item must be a weapon (natural punch / kick included)
					{
						const Item &held = sinv.handItem(sinv.activeHand());
						if(!held.isDummy() && held.type() != ItemType::weapon)
							continue;
					}
					const Weapon w = sinv.weapon();
					// Auto-reload if magazine is empty and compatible ammo is in backpack
					// (0x53fed0: flag 0x08 with compatible ammo orders the reload)
					if(w.needAmmo() && sinv.ammo().count == 0) {
						int ammo_id = sinv.find(sinv.ammo().item);
						if(ammo_id == -1) {
							for(int k = 0; k < sinv.size(); k++) {
								if(w.canUseAmmo(sinv[k].item)) {
									ammo_id = k;
									break;
								}
							}
						}
						if(ammo_id != -1) {
							float reload_ap = float(w.proto().ap_reload > 0 ? w.proto().ap_reload : 2);
							if(combatMode() != CombatMode::ctb || rpg.ap >= reload_ap) {
								if(combatMode() == CombatMode::ctb)
									rpg.ap = max(0.0f, rpg.ap - reload_ap);
								actor->setOrder(POrder(new EquipItemOrder(sinv[ammo_id].item)),
												true);
							}
						}
						continue;
					}
					// The weapon's current mode (FreeFT: Mode[0], as validateAttackMode)
					auto vmode = actor->validateAttackMode(none);
					if(!vmode)
						continue;
					AttackMode mode = *vmode;
					// 0x6115f0 (0x610d20 with param_7 = 1): every flag, the AP one (0x80) included
					// (0x61125b tests the AP in every mode; only FreeFT's AP-free mode has none)
					RetailAttackCheck check;
					if(combatMode() != CombatMode::real_time)
						check.ap = rpg.ap;
					int flags = actor->retailAttackFlags(mode, *best_hostile, -1, check);
					int chance = int(actor->estimateHitChance(w, best_hostile) * 100.0f);
					float range_tiles = w.range(mode) / world_units_per_retail_tile;
					bool is_cmd = best_hostile->ref() == commanded;
					auto shot = retailSentryShot(flags, chance, sentryThreshold(i), is_cmd, cmd_alive,
												 range_tiles, gapTo(best_hostile),
												 overwatch_think || !is_cmd ||
												 actor->canSee(commanded, false));
					if(shot == RetailSentryShot::none)
						continue;
					// past the range / threshold gate: the next think in 0.075 s
					rpg.sentry_next_think = now + retail_sentry_engaged_think_seconds;
					if(shot == RetailSentryShot::pursue) {
						// 0x53e58d: every 1 s (+0x1a5) a new move (vfunc 0x464) to the target's
						// position, running with the unit's run flag (+0x102e, vfunc 0x818);
						// FreeFT paths to the nearest free spot by the target
						if(now >= rpg.sentry_next_pursue) {
							rpg.sentry_next_pursue = now + retail_sentry_pursue_seconds;
							int3 dest;
							if(m_world.findClosestPos(dest, (int3)actor->pos(),
													  encloseIntegral(best_hostile->boundingBox()),
													  actor->ref())) {
								auto *move = new MoveOrder(dest, actor->retailRunFlag());
								move->m_sentry_walkup = true;
								actor->setOrder(POrder(move), true);
							}
						}
						continue;
					}
					if(shot == RetailSentryShot::face) {
						// 0x53eaf6..0x53ed83: the unit only turns to the target (at once, no
						// animation; its turn: always in real time, never for an overwatch think)
						if(overwatch_think)
							continue;
						FBox tbox = best_hostile->boundingBox();
						if(length((tbox.center() - abox.center()).xz()) > 0.01f)
							actor->faceAt(tbox.center());
						continue;
					}
					// FreeFT stance limit (no animation for the weapon in this stance)
					if(!w.isDummy() && !actor->proto().canUseWeapon(w.classId(), actor->stance()))
						continue;
					// Item vfunc 0x684 (aimed shot: no Fast Shot, the aimed toggle, Can Call
					// Shot; FreeFT's toggle = a non-zero aim zone): the shot is aimed at the
					// sentry's own location (+0x1b5: Torso unless a commanded attack set
					// another), else unaimed (0); 0x5da3d0 adds the targeted AP when aimed
					bool aimed = retailWeaponAimedShot(hasTrait(rpg, "Fast Shot"), rpg.aim_zone != 0,
													   w.proto().canCallShot(mode));
					int zone = aimed ? rpg.sentry_aim_zone : 0;
					float ap_cost = float(weaponAPCost(actor, mode, zone));
					// fin28: an overwatch shot is free (0x54dc40: off the unit's turn with +0xfe8
					// armed the attack's AP become 0); the attack then disarms (onRetailAttack)
					if(overwatch_think || combatMode() != CombatMode::ctb || rpg.ap >= ap_cost) {
						if(combatMode() == CombatMode::ctb)
							rpg.ap = max(0.0f, rpg.ap - ap_cost);
						auto *order = new AttackOrder(mode, best_hostile->ref());
						order->m_aim_zone = zone;
						actor->setOrder(POrder(order), true);
					}
				}
			}
		}
	}

	// Converted map trap zones under units outside the squad (the squad is handled in the PC
	// loop above, with Light Step). Retail Trap::Think (BOS.exe 0x5cdf80) has no side check:
	// a map mine goes off under any moving unit (Walk / Run / Climb), NPCs included.
	{
		std::set<int> squad_refs;
		if(auto sq_it = m_clients.find(0); sq_it != m_clients.end())
			for(const auto &pc_entry : sq_it->second.pcs)
				squad_refs.insert(pc_entry.entityRef().index());
		for(int n = 0; n < m_world.entityCount(); n++) {
			Trigger *trigger = m_world.refEntity<Trigger>(n);
			if(!trigger || trigger->classId() != TriggerClassId::trap_zone ||
			   !trigger->isActive() || trigger->tag() == "PlayerMine")
				continue;
			FBox trap_box = trigger->boundingBox();
			for(int k = 0; k < m_world.entityCount(); k++) {
				Actor *unit = m_world.refEntity<Actor>(k);
				if(!unit || unit->isDead() || squad_refs.count(unit->ref().index()))
					continue;
				auto act = unit->action();
				bool moving = act == Action::walk || act == Action::run ||
							  act == Action::climb_up || act == Action::climb_down;
				if(!moving || !overlaps(unit->boundingBox(), trap_box))
					continue;
				int dmg = trigger->damage() > 0 ? trigger->damage() : 35;
				if(!detonateRetailMapTrap(*trigger)) {
					// knock-back away from the trap centre (a purely vertical force has no
					// fall direction: GetHitOrder normalises its xz part)
					float3 away = unit->pos() - trap_box.center();
					away.y = 0.0f;
					away = length(away) > 0.01f ? normalize(away) : float3(1.0f, 0.0f, 0.0f);
					unit->onImpact(DamageType::explosive, float(dmg), away * 8.0f + float3(0, 4, 0),
								   trigger->ref());
				}
				trigger->setActive(false);
				m_detected_traps.erase(trigger->ref().index());
				break;
			}
		}
	}

	// Detonate player-planted mines when living hostiles step on them
	for(int n = 0; n < m_world.entityCount(); n++) {
		Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(!trigger || trigger->classId() != TriggerClassId::trap_zone || !trigger->isActive() ||
		   trigger->tag() != "PlayerMine")
			continue;
		FBox mine_box = trigger->boundingBox();
		for(int k = 0; k < m_world.entityCount(); k++) {
			Actor *hostile = m_world.refEntity<Actor>(k);
			if(!hostile || hostile->factionId() <= 0 || hostile->isDead())
				continue;
			if(overlaps(hostile->boundingBox(), mine_box)) {
				int dmg = trigger->damage() > 0 ? trigger->damage() : 65;
				// knock-back away from the mine centre (a purely vertical force has no fall
				// direction: GetHitOrder normalises its xz part, as for map traps in 22c529f)
				float3 away = hostile->pos() - mine_box.center();
				away.y = 0.0f;
				away = length(away) > 0.01f ? normalize(away) : float3(1.0f, 0.0f, 0.0f);
				hostile->onImpact(DamageType::explosive, float(dmg),
								  away * 10.0f + float3(0.0f, 5.0f, 0.0f), trigger->ref());
				trigger->setActive(false);
				pushToast("Enemy triggered Frag Mine!");
				break;
			}
		}
	}

	// Retail TriggerManager (0x67a3d8, single player): the mission fails when the squad leader
	// (player 1's first unit) is no longer alive; a built-in trigger then shows "Failure" and
	// failure01..04 and ends on the Death Screen (TriggerVM::startLeaderDeathFailure).
	if(is_mission && !m_mission_complete && !m_mission_failed &&
	   !m_trigger_vm.leaderDeathFailureStarted()) {
		const Actor *leader = nullptr;
		if(auto client_it = m_clients.find(0);
		   client_it != m_clients.end() && !client_it->second.pcs.empty())
			leader = m_world.refEntity<Actor>(client_it->second.pcs[0].entityRef());
		if(leader && !leader->isDead())
			m_had_living_pc = true;
		else if(m_had_living_pc)
			m_trigger_vm.startLeaderDeathFailure();
	}

	// Retail missions and the combat tutorials end only through their trigger actions
	// (End Mission / Goto Mission, catalogue §5): no clear-the-map fallback.

	if(is_combat_tut && m_mission_complete && m_pending_next_map.empty()) {
		m_complete_timer -= time_diff;
		if(m_complete_timer <= 0.0) {
			string next = nextCampaignMap(map_name);
			if(next.empty())
				requestReturnToMenu();
			else {
				syncSquadToCampaignState();
				printf("Mission complete! Advancing to %s\n", next.c_str());
				m_pending_next_map = std::move(next);
			}
		}
	}
}


// ---------------------------------------------------------------------------------------------
// Retail item use: timed consumables, books, traps, tool charges, natural attacks (catalogue §2)

namespace {

	class SoldierEffectHost : public RetailEffectHost {
	  public:
		SoldierEffectHost(SinglePlayerMode &mode, World &world, Actor *actor, SoldierRPG &rpg,
						  string name)
			: m_mode(mode), m_world(world), m_actor(actor), m_rpg(rpg), m_name(std::move(name)) {}

		void adjustHP(int delta) override {
			if(m_actor && !m_actor->isDead()) {
				if(delta > 0)
					delta = min(delta, max(0, soldierMaxHP(m_actor, &m_rpg) - m_actor->hitPoints()));
				adjustActorHP(m_actor, delta);
			} else if(m_rpg.saved_hp > 0) {
				m_rpg.saved_hp =
					clamp(m_rpg.saved_hp + delta, 1, max(1, retailDerivedStats(m_rpg).max_hp));
			}
		}
		void message(const string &text) override {
			m_mode.pushToast((m_name.empty() ? string() : m_name + " ") + text);
		}
		float random() override { return m_world.random(); }
		void statsChanged() override {
			if(m_actor && !m_actor->isDead())
				m_actor->setMaxHitPoints(soldierMaxHP(m_actor, &m_rpg));
			recalcMaxAP(m_rpg);
		}
		int hitPoints() const override {
			if(m_actor && !m_actor->isDead())
				return m_actor->hitPoints();
			return m_rpg.saved_hp > 0 ? m_rpg.saved_hp : 1000;
		}
		void knockDown() override {
			if(m_actor && !m_actor->isDead() && !m_actor->isDying())
				// Retail: "Overdosed" + "Unconscious", ~19 s in real time (FINDINGS R2.20)
				m_actor->setOrder(POrder(new GetHitOrder(float3(1.0f, 0.0f, 0.0f),
														 retail_overdose_knockout_seconds)),
								  true);
		}
		void kill() override {
			if(m_actor && !m_actor->isDead())
				m_actor->onImpact(DamageType::bludgeoning, 100000.0f, float3(0.0f, 0.0f, 0.0f),
								  EntityRef());
			else
				m_rpg.saved_hp = 1; // off-map: retail kills; keep the soldier at 1 HP
		}

	  private:
		SinglePlayerMode &m_mode;
		World &m_world;
		Actor *m_actor;
		SoldierRPG &m_rpg;
		string m_name;
	};

	bool isUnarmedProgressionRace(const SoldierRPG &rpg) {
		// races.txt: BOS ... BOSElder (incl. Ghoul, Mutant) share punch_table / kick_table
		string race = toLower(rpg.race);
		return race.empty() || race == "human" || race == "ghoul" || race == "mutant";
	}

	const WeaponProto *bestNaturalWeapon(const char *prefix, int first, int last, int level,
										 int unarmed, int str, int agi) {
		const WeaponProto *best = nullptr;
		for(int v = first; v <= last; v++) {
			ProtoIndex index = findProto(string(prefix) + std::to_string(v), ProtoId::weapon);
			if(!index.isValid())
				continue;
			auto &proto = static_cast<const WeaponProto &>(getProto(index));
			if(!proto.unarmed_req)
				continue;
			auto &req = *proto.unarmed_req;
			if(level >= req.level && unarmed >= req.unarmed && str >= req.str && agi >= req.agi)
				best = &proto;
		}
		return best;
	}

	const WeaponProto *bestNaturalWeapon(const char *prefix, int first, int last,
										 const SoldierRPG &rpg, int str) {
		const WeaponProto *best = nullptr;
		for(int v = first; v <= last; v++) {
			ProtoIndex index = findProto(string(prefix) + std::to_string(v), ProtoId::weapon);
			if(!index.isValid())
				continue;
			auto &proto = static_cast<const WeaponProto &>(getProto(index));
			if(!proto.unarmed_req)
				continue;
			auto &req = *proto.unarmed_req;
			if(rpg.level >= req.level && rpg.skills[(int)SkillId::unarmed] >= req.unarmed &&
			   str >= req.str && rpg.agi >= req.agi)
				best = &proto;
		}
		return best;
	}

	int retailSkillId(Str name) {
		static const char *names[] = {"smallGuns", "bigGuns",	"energyWeapons", "unarmed",
									  "meleeWeapons", "throwing", "firstAid",	   "doctor",
									  "sneak",		"lockpick", "steal",		   "traps",
									  "science",	"repair",	"pilot",		   "barter",
									  "gambling",	"outdoorsman"};
		for(int n = 0; n < arraySize(names); n++)
			if(name == names[n])
				return n;
		return -1;
	}

}

SoldierRPG *SinglePlayerMode::retailItemUser(Actor *actor, string &name) {
	name.clear();
	if(!actor || actor->isDead())
		return nullptr;
	PCIndex pc_idx = findPC(actor->ref());
	if(PlayableCharacter *p = pc(pc_idx))
		name = p->character().name();
	else if(m_pc)
		name = m_pc->character().name();
	if(name.empty())
		return nullptr;
	SoldierRPG &rpg = soldierRPG(name);
	return rpg.unconscious ? nullptr : &rpg;
}

int SinglePlayerMode::applyRetailConsumable(Actor *actor, SoldierRPG &rpg, const string &name,
											const OtherItemProto &proto) {
	SoldierEffectHost host(*this, m_world, actor, rpg, name);
	return useRetailConsumable(rpg, proto, host);
}

bool SinglePlayerMode::consumeRetailItem(Actor *actor, SoldierRPG &rpg, const string &name,
										 int entry_id) {
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	if(entry_id < 0 || entry_id >= inv.size() || inv[entry_id].item.type() != ItemType::other)
		return false;
	if(isRobotSoldier(rpg, actor)) {
		pushToast("Robots are immune to biological chems!");
		return false;
	}
	const auto &proto = static_cast<const OtherItemProto &>(inv[entry_id].item.proto());
	// Chem Reliant / Chem Resistant / Flower Child addiction modifiers (FreeFT values)
	float add_mult = 1.0f;
	if(hasTrait(rpg, "Chem Reliant"))
		add_mult *= 2.0f;
	if(hasTrait(rpg, "Chem Resistant"))
		add_mult *= 0.35f;
	if(hasPerkName(rpg, "Flower Child"))
		add_mult *= 0.50f;
	inv.remove(entry_id, 1);
	SoldierEffectHost host(*this, m_world, actor, rpg, name);
	int healed = useRetailConsumable(rpg, proto, host, add_mult);
	pushToast("Used " + proto.name + (healed > 0 ? " (+" + std::to_string(healed) + " HP)" : string()));
	return true;
}

bool SinglePlayerMode::detonateRetailMapTrap(Trigger &trap) {
	if(trap.trapProto().empty())
		return false;
	ProtoIndex pidx = findProto(trap.trapProto(), ProtoId::other);
	if(!pidx.isValid())
		return false;
	const auto &proto = static_cast<const OtherItemProto &>(getProto(pidx));
	if(!proto.trap)
		return false;
	const auto &td = *proto.trap;
	float3 center = trap.boundingBox().center();
	float radius = max(1.0f, td.radius) * retail_tile_units;
	vector<EntityRef> victims;
	for(int n = 0; n < m_world.entityCount(); n++) {
		Actor *other = m_world.refEntity<Actor>(n);
		if(other && !other->isDead() &&
		   (distance(other->boundingBox(), trap.boundingBox()) <= 0.0f ||
			distance(other->boundingBox().center(), center) <= radius))
			victims.push_back(other->ref());
	}
	for(auto ref : victims) {
		Actor *other = m_world.refEntity<Actor>(ref);
		if(!other)
			continue;
		float d = distance(other->boundingBox().center(), center);
		float falloff = clamp(1.0f - d / (radius * 1.25f), 0.35f, 1.0f);
		float rolled = float(td.min_dmg) + float(td.max_dmg - td.min_dmg) * m_world.random();
		float3 dir = other->pos() - center;
		float len = length(dir);
		float3 force = len > 0.001f ? (dir / len) * 22.0f : float3(0.0f, 10.0f, 0.0f);
		other->onImpact(td.damage_type, rolled * td.dmg_mult * falloff, force, trap.ref(), 0.0f,
						1.0f - td.armour_mult);
	}
	if(td.damage_type == DamageType::explosive)
		audio::playSound("grenadeexplode", 1.0f);
	pushToast(proto.name + " triggered!");
	return true;
}

EntityRef SinglePlayerMode::findTrapTarget(const float3 &pos, float max_dist) const {
	EntityRef best;
	float best_dist = max_dist;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Entity *ent = m_world.refEntity<Entity>(n);
		if(!ent || !isOneOf(ent->typeId(), EntityId::door, EntityId::container))
			continue;
		if(ent->typeId() == EntityId::container &&
		   static_cast<const Container *>(ent)->isAlwaysOpened())
			continue;
		float d = distance(ent->boundingBox(), FBox(pos, pos));
		if(d <= best_dist) {
			best_dist = d;
			best = ent->ref();
		}
	}
	return best;
}


bool SinglePlayerMode::placeRetailTrap(Actor *actor, SoldierRPG &rpg, int entry_id) {
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	if(entry_id < 0 || entry_id >= inv.size() || inv[entry_id].item.type() != ItemType::other)
		return false;
	const auto &proto = static_cast<const OtherItemProto &>(inv[entry_id].item.proto());
	if(!proto.trap)
		return false;
	const auto &td = *proto.trap;

	// Retail Item Traps are set on a door or container ("Use it to trap doors, objects etc.")
	EntityRef target;
	if(td.kind == RetailTrapKind::item) {
		target = findTrapTarget(actor->boundingBox().center(), 12.0f);
		const Entity *tent = m_world.refEntity<Entity>(target);
		if(!tent || trapTargetOpen(tent)) {
			pushToast("Cannot trap that."); // retail log_trapCannot
			return false;
		}
	}

	// Retail "Set Trap" action cost (BOS.exe table): 4 AP
	if(combatMode() != CombatMode::real_time &&
	   !spendAP(float(retailApCost(ApCostType::set_trap)))) {
		pushToast(format("Not enough AP to set % (% AP)", proto.name,
						 retailApCost(ApCostType::set_trap)));
		return false;
	}
	inv.remove(entry_id, 1);

	// Retail Traps roll (BOS.exe 0x5cf330): Traps - Difficulty, margin kept as Skill Roll
	auto set = retailSetTrap(rpg.skills[(int)SkillId::traps], td.difficulty,
							 hasPerkName(rpg, "Demolition Expert"), hasPerkName(rpg, "Crazy Bomber"),
							 rollD100(m_world), rollD100(m_world), retailCritFailTraits(rpg).doubled,
							 retailCritFailTraits(rpg).can_crit_fail);

	PlacedMine mine;
	mine.pos = actor->pos();
	mine.owner_faction = actor->factionId();
	mine.owner = actor->ref();
	mine.proto_id = proto.id;
	mine.radius = max(1.0f, td.radius) * retail_tile_units;
	mine.damage = 1.0f; // damage multiplier (Demolition Expert: Skill Roll 100 only)
	bool beacon = td.kind == RetailTrapKind::beacon;
	mine.timed = td.kind == RetailTrapKind::timer || beacon;
	mine.skill_roll = set.skill_roll;
	if(const Entity *tent = m_world.refEntity<Entity>(target)) {
		mine.target = target;
		mine.pos = tent->boundingBox().center();
	}
	// Timer mines: retail lets the player set the timer; Detonation TimeLo when given, else 5 s
	// (mis06_dynamite: 5001 ms)
	mine.arm_timer = mine.timed ? float(td.timer_ms > 0 ? td.timer_ms : 5000) * 0.001f : 1.5f;
	if(beacon)
		mine.arm_timer = 30.0f; // BOS.exe 0x5d2f75: Beacon detonation time = now + 30000 ms
	if(set.set_off && !beacon) {
		// Critical failure: the trap goes off in the setter's hands
		mine.timed = true;
		mine.armed = true;
		mine.arm_timer = 0.0f;
		m_placed_mines.push_back(mine);
		pushToast("Fumbled carelessly and set off the " + proto.name + "!"); // log_trapCriticalFail
		return true;
	}
	m_placed_mines.push_back(mine);
	if(td.kind == RetailTrapKind::item)
		pushToast("Trapped the " +
				  string(m_world.refEntity<Entity>(target)->typeId() == EntityId::door ? "door" :
																						  "container") +
				  " with " + proto.name + ".");
	else if(td.kind == RetailTrapKind::trigger)
		pushToast("Set " + proto.name + " (use the Detonator to set it off).");
	else
		pushToast(mine.timed ? format("Set % (% s)", proto.name, int(mine.arm_timer + 0.5f)) :
							   "Set " + proto.name + "!");
	return true;
}

bool SinglePlayerMode::useRetailDetonator(Actor *actor) {
	// Retail TrapTrigger: sets off the user's side's Trigger Mines (Remote Det. Trap)
	int count = 0;
	for(auto &mine : m_placed_mines) {
		if(mine.owner_faction != actor->factionId() || mine.proto_id.empty())
			continue;
		ProtoIndex pidx = findProto(mine.proto_id, ProtoId::other);
		if(!pidx.isValid())
			continue;
		auto &tproto = static_cast<const OtherItemProto &>(getProto(pidx));
		if(!tproto.trap || tproto.trap->kind != RetailTrapKind::trigger)
			continue;
		mine.timed = true;
		mine.armed = true;
		mine.arm_timer = 0.0f;
		count++;
	}
	pushToast(count ? "Detonator: charges set off!" : "Detonator: no remote charges set.");
	return count > 0;
}

// Retail SkillConsumable in a hand (First Aid / Doctor / Repair need the kit in a hand,
// BOS.exe 0x548474: the action's item, else the actor's hand item): one use is taken from the kit
// itself ("Remaining uses", vfunc 0x6c8); at 0 the kit is destroyed and the hand refills from an
// identical backpack stack.
bool SinglePlayerMode::useToolCharge(Actor *actor, SoldierRPG &rpg, const char *skill) {
	if(!actor)
		return false;
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	int hand = inv.findSkillToolHand(skill);
	if(hand == -1)
		return false;
	Item kit = inv.handItem(hand);
	int left = kit.usesLeft() - 1;
	if(left <= 0) {
		inv.consumeHand(hand, 1);
		pushToast(kit.name() + " used up.");
	} else {
		kit.setUsesLeft(left);
		inv.replaceHandItem(hand, kit);
	}
	return true;
}

bool SinglePlayerMode::useRetailItem(Actor *actor, const Item &item, bool &handled) {
	handled = false;
	if(item.isDummy() || item.type() != ItemType::other)
		return false;
	const auto &proto = static_cast<const OtherItemProto &>(item.proto());
	bool is_book = !proto.book_skill.empty();
	bool is_consumable = proto.isRetailConsumable() && proto.id != "stimpak" &&
						 isOneOf(proto.category, "drug", "drink", "food");
	bool is_detonator = proto.category == "detonator";
	if(!proto.trap && !is_book && !is_consumable && !is_detonator)
		return false;
	handled = true;
	if(is_detonator)
		return !actor->isDead() && useRetailDetonator(actor);

	string name;
	SoldierRPG *rpg = retailItemUser(actor, name);
	if(!rpg)
		return false;
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	int entry_id = inv.find(item);
	if(entry_id == -1)
		return false;

	if(proto.trap)
		return placeRetailTrap(actor, *rpg, entry_id);
	if(!hasAPForItemUse(*this, rpg)) {
		pushToast("Not enough AP to use " + proto.name);
		return false;
	}
	UseItemAPGuard ap_guard(*this, inv);
	if(is_book) {
		int skill = retailSkillId(proto.book_skill);
		if(skill == -1)
			return false;
		inv.remove(entry_id, 1);
		// Retail increment (BOS.exe 0x5c08a2, FINDINGS R2.19): min(15, (100 - bought) / 3) on
		// the skill's bought points, x1.5 Comprehension; the book is used up even at +0.
		int gain =
			retailBookGain(retailBoughtSkillPoints(*rpg, skill), hasPerkName(*rpg, "Comprehension"));
		rpg->skills[skill] += gain; // ui24: 0x5c06c0 has no 300 cap
		pushToast("Read " + proto.name + ": +" + std::to_string(gain) + " " +
				  SoldierRPG::skillName(skill) + "!");
		return true;
	}
	return consumeRetailItem(actor, *rpg, name, entry_id);
}

void SinglePlayerMode::tickNaturalHealing(double mission_seconds) {
	// BOS.exe 0x4fc84e: one game-wide timer; when a period has passed, every entity's natural
	// heal (vfunc 0x5ec = 0x57c770) runs with t = elapsed / period. AI-owned actors are skipped
	// (vfunc 0xfc), so only the player's units heal.
	m_natural_heal_clock += max(0.0, mission_seconds);
	if(m_natural_heal_clock < retail::natural_heal_period)
		return;
	double t = m_natural_heal_clock / retail::natural_heal_period;
	m_natural_heal_clock = 0.0;
	auto client_it = m_clients.find(0);
	if(client_it == m_clients.end())
		return;
	for(const auto &pc_entry : client_it->second.pcs) {
		Actor *actor = m_world.refEntity<Actor>(pc_entry.entityRef());
		if(!actor || actor->isDead() || actor->isDying() || actor->hitPoints() <= 0)
			continue;
		SoldierRPG &rpg = soldierRPG(pc_entry.character().name());
		int heal_rate = retailDerivedStats(rpg).heal_rate;
		int gain = retail::naturalHealHP(heal_rate, t);
		int missing = max(0, soldierMaxHP(actor, &rpg) - actor->hitPoints());
		if(min(gain, missing) > 0)
			adjustActorHP(actor, min(gain, missing)); // 0x56f040 clamps to max HP
		// A negative healRate (radiation levels 2+, table 0x8a9110) takes HP:
		// HP = trunc(HP + (healRate + 0.5) t); at 0 HP the unit dies, "radiationDeath" when
		// irradiated (vfunc 0x608 = 0x57d470: radiation level > 0), else "genericHealDeath".
		if(int loss = retail::naturalHealLoss(actor->hitPoints(), heal_rate, t); loss > 0) {
			if(loss >= actor->hitPoints()) {
				rpg.kia = true;
				bool rad = retailRadiationLevel(rpg.radiation) > 0;
				actor->setOrder(POrder(new DieOrder(rad ? DeathId::melt : DeathId::normal)), true);
				// sys/retail_messages maps these to log_radiationDeath / log_genericHealDeath
				pushToast(pc_entry.character().name() +
						  (rad ? " died from lethal radiation poisoning!" : " has died."));
				continue;
			}
			adjustActorHP(actor, -loss);
		}
		rpg.bandages = retail::naturalHealBandages(rpg.bandages, t);
		actor->naturalHealInjuries(rpg.intel, retailDerivedStats(rpg).heal_rate,
							retailPerkRank(rpg, "Cancerous Growth") > 0, t);
	}
}

void SinglePlayerMode::tickRetailItems(Actor *actor, SoldierRPG &rpg, const string &name,
									   double game_seconds) {
	SoldierEffectHost host(*this, m_world, actor, rpg, name);
	if(actor && !actor->isDead()) {
		const auto &armour = actor->inventory().armour();
		syncEquipmentEffects(rpg, armour.isDummy() ? nullptr : &armour.proto(), host);
	}
	// Radiation sickness level 0x57ba60: "radDamage_%d" combat message, modifiers 0x57bb50
	if(int level = syncRadiationEffects(rpg, host); level > 0) {
		static const char *fallback[6] = {
			"", "<user> looks very nauseous.",
			"<user> looks very nauseous, and after some mild vomiting, slightly fatigued.",
			"<user> is very fatigued, the vomiting does not stop, and recovery time is impaired.",
			"<user> is hemorrhaging violently, is very sick, and hair is falling out.",
			"<user> is hemorrhaging violently and continuously. The vomitus is stained red from "
			"their blood. Skin is falling off of bones."};
		string text =
			locale::get(("log_radDamage" + std::to_string(level)).c_str(), fallback[level]);
		for(size_t p = text.find("<user>"); p != string::npos; p = text.find("<user>"))
			text.replace(p, 6, name);
		if(!text.empty())
			pushToast(text);
	}
	advanceTimedEffects(rpg, game_seconds, host);

	// Retail unarmed progression: punchVersion0-7 / kickVersion1-7 by level, Unarmed, ST, AG
	if(actor && !actor->isDead() && isUnarmedProgressionRace(rpg) && !isRobotSoldier(rpg, actor)) {
		int str = effectiveStrength(rpg, actor);
		auto *punch = bestNaturalWeapon("_punch_v", 0, 7, rpg, str);
		auto *kick = bestNaturalWeapon("_kick_v", 1, 7, rpg, str);
		if(punch || kick)
			actor->setNaturalWeapons(punch, kick);
	}
}

void SinglePlayerMode::updateNpcUnarmed() {
	// Retail re-selects every humanoid's unarmed slots from races.txt punch_table / kick_table
	// (BOS.exe 0x54f4e0); converted NPCs carry their retail level / Unarmed / ST / AG.
	for(int n = 0; n < m_world.entityCount(); n++) {
		Actor *actor = m_world.refEntity<Actor>(n);
		if(!actor || actor->isDead() || actor->retailUnarmed().empty() ||
		   findPC(actor->ref()).pc_id != -1)
			continue;
		auto &base = actor->proto().actor->punch_weapon;
		if(!base.isValid() || !isOneOf(base->id, "_punch_light", "_punch_heavy"))
			continue; // creatures and robots keep their innate attacks
		int xp = 0, unarmed = 0, str = 0, agi = 0;
		if(sscanf(actor->retailUnarmed().c_str(), "%d %d %d %d", &xp, &unarmed, &str, &agi) != 4)
			continue;
		int level = retail::levelForXP(xp);
		auto *punch = bestNaturalWeapon("_punch_v", 0, 7, level, unarmed, str, agi);
		auto *kick = bestNaturalWeapon("_kick_v", 1, 7, level, unarmed, str, agi);
		if(punch || kick)
			actor->setNaturalWeapons(punch, kick);
	}
}

void SinglePlayerMode::advanceSquadGameTime(double game_seconds) {
	auto &state = campaignState();
	for(const auto &name : state.squad_roster) {
		auto it = state.soldiers.find(name);
		if(it == state.soldiers.end() || it->second.kia)
			continue;
		SoldierEffectHost host(*this, m_world, nullptr, it->second, name);
		advanceTimedEffects(it->second, game_seconds, host);
	}
}

bool SinglePlayerMode::chargeSkillAP(SoldierRPG &rpg, int skill_id) {
	if(campaignState().combat_mode == CombatMode::real_time)
		return true;
	float cost = float(skillAPCost(skill_id));
	bool long_skill = skill_id == int(SkillId::first_aid) || skill_id == int(SkillId::doctor) ||
					  skill_id == int(SkillId::repair);
	if(long_skill) {
		rpg.ap = retailLongSkillAPAfter(rpg.ap, cost);
		return true;
	}
	if(rpg.ap < cost) {
		pushToast("Not enough AP!");
		return false;
	}
	rpg.ap -= cost;
	return true;
}

string SinglePlayerMode::useMedicalSkill(Actor *medic, Actor *target, int skill_id) {
	SoldierRPG *rpg = medic ? soldierRPGForEntity(medic->ref()) : nullptr;
	if(!rpg || !target || target->isDead())
		return "";
	bool doctor = skill_id == int(SkillId::doctor);
	// Repair on a unit (0x579a0b): only a non-living one (robots); it then takes the First Aid
	// path with the Repair skill and a repair item (log_repairRequiresItem, 0x57b12f)
	bool repair = skill_id == int(SkillId::repair);
	if(!doctor && !repair && skill_id != int(SkillId::first_aid))
		return "";
	if(repair && target->isOrganic())
		return "";
	string user = combat_text::actorName(medic), thing = combat_text::actorName(target);
	auto reason = [&](const char *key, const char *fallback, int amount = 0,
					  const string &location = {}) {
		string text = locale::get(("log_" + string(key)).c_str(), fallback);
		auto sub = [&](const string &tag, const string &val) {
			for(size_t pos; (pos = text.find(tag)) != string::npos;)
				text.replace(pos, tag.size(), val);
		};
		sub("<user>", user);
		sub("<thing>", thing);
		sub("<amount>", std::to_string(amount));
		sub("<location_string>", location);
		return text;
	};
	if(!chargeSkillAP(*rpg, skill_id))
		return "";

	int max_hp = soldierMaxHPForEntity(target->ref());
	if(max_hp <= 0)
		max_hp = int(target->proto().actor->hit_points);
	int missing = max(0, max_hp - int(target->hitPoints()));
	SoldierRPG *trpg = soldierRPGForEntity(target->ref());
	int injuries = target->injuries();
	bool crippled = (injuries & ~int(Actor::injury_winded_any)) != 0;
	bool needs = missing > 0 ||
				 (doctor && ((trpg && (trpg->bandages > 0 || trpg->unconscious)) || crippled));
	if(!needs)
		return reason("healDoesntNeed", "<thing> does not need healing.");
	if(!doctor && trpg && trpg->bandages >= 3)
		return reason("healBandaged", "<thing> is fully Bandaged.");
	// Retail: the kit must be in a hand (0x548474); else "requires a Firstaid item."
	if(repair ? !useToolCharge(medic, *rpg, "repair") : !consumeSkillKitUse(medic, *rpg, skill_id))
		return repair ? reason("repairRequiresItem", "<user> requires a repair item.") :
			   doctor ? reason("healRequiresDoctor", "<user> requires a Doctor item.") :
						reason("healRequiresFirstAid", "<user> requires a Firstaid item.");

	int skill = rpg->skills[skill_id];
	// 0x579adc: the target's Tight Nuts trait (actor+0xd87) halves the Repair skill
	if(repair)
		skill = retailRepairSkill(skill, trpg && retailHasTrait(*trpg, "Tight Nuts"));
	int healer = retailPerkRank(*rpg, "Healer");
	int heal_rate = trpg ? retailDerivedStats(*trpg).heal_rate : 1;
	auto rand01 = [] { return float((std::rand() & 0x7fff) + 1) * (1.0f / 32768.0f); };
	int xp = 0;
	if(doctor && trpg && trpg->unconscious && skill > 50) {
		trpg->unconscious = false; // 0x57a8f5: revive, +15 XP
		xp += 15;
	}
	int d100_a = std::rand() % 100 + 1;
	auto roll = retailMedicRoll(*rpg, skill, d100_a, std::rand() % 100 + 1);
	bool success = roll.success, crit = roll.critical; // retail bug S2: crit was always set
	string msg;
	if(!doctor) {
		if(success) {
			int lo, hi;
			retail::firstAidHealRange(skill, healer, crit, lo, hi);
			int v = retail::healRoll(lo, hi, heal_rate, rand01(), rand01());
			adjustActorHP(target, min(v, missing));
			if(trpg)
				trpg->bandages++;
			xp += retailSkillXP(min(v, missing));
			msg = int(target->hitPoints()) >= max_hp ?
					  reason("healFull", "<thing> was fully healed.") :
					  reason("heal", "<thing> was healed for <amount> hitpoints.", v);
		} else if(!crit) {
			msg = reason("healFail", "<user> failed to heal <thing>.");
		} else {
			// Critical failure (0x57a2b9): a random slot 1..7 is injured by the injure vfunc
			// 0x410 (0x54fa30), which fails if the slot is already set. Slot 6 is a second
			// Winded slot (rules8: 1 and 6 both Winded), so it is injured like slot 1.
			int loc = 1 + std::rand() % 7;
			static const int loc_bits[8] = {0,
											Actor::injury_winded,
											Actor::injury_concussed,
											Actor::injury_blinded,
											Actor::injury_right_arm,
											Actor::injury_left_arm,
											Actor::injury_winded2,
											Actor::injury_left_leg};
			int bit = loc_bits[loc];
			bool injured = !(injuries & bit);
			if(injured)
				target->addInjuries(bit);
			msg = injured ? reason("healCriticalFail", "<location_string> was injured.", 0,
								   combat_text::locationName("Humanoid", loc)) :
							reason("healFail", "<user> failed to heal <thing>.");
		}
	} else if(success) {
		bool had_bandages = trpg && trpg->bandages > 0;
		if(crippled && crit) {
			// all locations at once on a critical roll (healAllCripples), 15 XP each
			int count = 0;
			for(int b = Actor::injury_concussed; b <= Actor::injury_left_leg; b <<= 1)
				count += (injuries & b) ? 1 : 0;
			target->clearInjuries();
			xp += 15 * count;
			msg = reason("healAllCripples", "Healed all cripples on <thing>.");
		} else if(crippled) {
			// 0x57ab2b: without a critical the slot loop stops after the first healed slot
			// (retail bug S2: never reached in retail), 15 XP, reason.txt healLocation
			int slot = Actor::firstInjurySlot(injuries);
			target->healInjuries(Actor::injurySlotBit(slot));
			xp += 15;
			msg = reason("healLocation", "<location_string> was healed.", 0,
						 combat_text::locationName("Humanoid", slot));
		}
		if(crit && !had_bandages && !crippled) {
			adjustActorHP(target, missing); // 0x57abc3: full heal (critical only), 30 XP
			// Retail bug S3: 0x57ac0c decremented unconditionally, so the counter went to -1
			// and gave an extra First Aid use; fixed: it stops at 0
			if(trpg)
				trpg->bandages = max(0, trpg->bandages - 1);
			xp += 30;
			msg = reason("healFull", "<thing> was fully healed.");
		} else {
			// 0x57ac75: no missing-HP check here (the heal is then 0, XP still clamped to 15)
			if(trpg) {
				trpg->bandages = max(0, trpg->bandages - 1); // bug S3: not below 0
				// 0x57ac90: the patient's overdose counter (actor+0x29d) drops by 15, unclamped
				SoldierEffectHost host(*this, m_world, target, *trpg,
									   combat_text::actorName(target));
				addOverdose(*trpg, -15, host);
			}
			int lo, hi;
			retail::doctorHealRange(skill, healer, lo, hi);
			int v = retail::healRoll(lo, hi, heal_rate, rand01(), rand01());
			if(min(v, missing) > 0)
				adjustActorHP(target, min(v, missing));
			xp += retailSkillXP(min(v, missing));
			string heal = int(target->hitPoints()) >= max_hp ?
							  reason("healFull", "<thing> was fully healed.") :
							  reason("heal", "<thing> was healed for <amount> hitpoints.", v);
			msg = msg.empty() ? heal : msg + " " + heal;
		}
	} else if(!crit) {
		msg = reason("healFail", "<user> failed to heal <thing>."); // 0x57afb5
	} else {
		// Failure on a critical roll damages the patient 1..9 HP (0x57aeae; measured 9)
		int dmg = std::rand() % 9 + 1;
		// (applied directly: whether armour reduces it is not traced)
		int hp = int(target->hitPoints());
		target->adjustHitPoints(-min(dmg, hp));
		if(hp - dmg <= 0)
			target->onImpact(DamageType::bludgeoning, 1.0f, float3(0.0f, 0.0f, 0.0f), medic->ref());
		msg = reason("tookDamage", "<thing> was damaged for <amount> hitpoints.", dmg);
	}
	if(xp > 0)
		awardXP(xp, doctor ? "Doctor" : "First Aid", medic->ref());
	return msg;
}

string SinglePlayerMode::useLockpick(Actor *user, Entity *target) {
	SoldierRPG *rpg = user ? soldierRPGForEntity(user->ref()) : nullptr;
	if(!user || (!dynamic_cast<Door *>(target) && !dynamic_cast<Container *>(target)))
		return "";
	if(rpg && !chargeSkillAP(*rpg, int(SkillId::lockpick)))
		return "";
	int skill = (rpg ? rpg->skills[int(SkillId::lockpick)] : 30) + itemSkillBonus(user, "lockpick");
	int xp_value = 0;
	string msg = applyLockpick(target, skill, combat_text::actorName(user), xp_value);
	// xpflag (doors 0x5ad6e9 / 0x5ad79b, containers 0x5b1eeb / 0x5b1fa0). Retail bug S9: retail
	// gave XP only when the object's xpflag was already set (and set it either way); map objects
	// start with 0, so the first pick gave nothing, later ones did, and lock / unlock repeats
	// farmed XP. Fixed: the flag means "XP given", as the item Repair site 0x5c2730 reads it:
	// XP for the first success on an object (unlock or lock), none after, so no relock XP.
	if(xp_value > 0 && !takeObjectXPFlag(target->ref()))
		awardXP(retailSkillXP(xp_value), "Lockpick", user->ref());
	return msg;
}

string SinglePlayerMode::applyLockpick(Entity *target, int skill, const string &name,
									   int &out_xp_value) {
	out_xp_value = 0;
	Door *door = dynamic_cast<Door *>(target);
	Container *cont = dynamic_cast<Container *>(target);
	if(!door && !cont)
		return "";
	string thing = door ? "door" : "container";
	int diff = door ? door->lockDifficulty() : cont->lockDifficulty();
	int eff = skill - diff; // "Chance to Unlock" is subtracted
	bool locked = door ? door->isLocked() : cont->isLocked();
	auto line = [&](const char *key, const char *fallback) {
		string text = locale::get(key, fallback);
		for(auto [tag, val] : {std::pair<string, string>{"<user>", name}, {"<thing>", thing}})
			for(size_t pos; (pos = text.find(tag)) != string::npos;)
				text.replace(pos, tag.size(), val);
		return text;
	};
	// 0x5ad5a2: skill roll 0x60fd60 on Lockpick - lock Difficulty; its margin D is kept
	int d100_a = std::rand() % 100 + 1, d100_b = std::rand() % 100 + 1;
	auto roll = retailSkillRoll(eff, 0, d100_a, d100_b);
	if(!roll.success)
		return eff < 10 ? line("log_lockpickImpossible",
							   "<user> failed to pick the lock on the <thing>. It seems very difficult.") :
						  line("log_lockpickFail", "<user> failed to pick the lock on the <thing>.");
	if(!locked) {
		// Locking: Difficulty = max(D, 10), XP 15 (0x5ad784; only while the xpflag is clear)
		int new_diff = max(roll.margin, 10);
		if(door) {
			door->setLocked(true);
			door->setLockDifficulty(new_diff);
		} else {
			cont->setLocked(true);
			cont->setLockDifficulty(new_diff);
		}
		out_xp_value = 15;
		return line("log_lockpickLocked", "<user> locked the <thing>.");
	}
	if(door)
		door->setLocked(false);
	else
		cont->setLocked(false);
	out_xp_value = max(diff, 1); // 0x5ad3f0: XP = lock difficulty (clamped by retailSkillXP)
	return line("log_lockpickUnlocked", "<user> unlocked the <thing>.");
}

bool SinglePlayerMode::takeObjectXPFlag(EntityRef ref) {
	return !m_xpflag_entities.insert(ref.index()).second;
}

}
