// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/trigger_vm.h"
#include "game/breakable.h"

#include "audio/device.h"
#include "game/actor.h"
#include "game/all_orders.h"
#include "game/brain.h"
#include "game/door.h"
#include "game/impact.h"
#include "game/proto.h"
#include "game/retail_campaign.h"
#include "game/retail_entities.h"
#include "game/retail_media.h"
#include "sys/locale.h"
#include "game/single_player_mode.h"
#include "game/trigger.h"
#include "game/world.h"
#include "res_manager.h"
#include "sys/locale.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <fwk/io/xml.h>

namespace game {

namespace {

bool ciEquals(const string &a, const string &b) {
	if(a.size() != b.size())
		return false;
	for(size_t i = 0; i < a.size(); i++) {
		unsigned char ca = (unsigned char)a[i];
		unsigned char cb = (unsigned char)b[i];
		if(ca >= 'A' && ca <= 'Z')
			ca = (unsigned char)(ca - 'A' + 'a');
		if(cb >= 'A' && cb <= 'Z')
			cb = (unsigned char)(cb - 'A' + 'a');
		if(ca != cb)
			return false;
	}
	return true;
}

// Retail campaign-scope variables (Set Variable with "Campaign" set) are all CVAR_* plus
// SPRINGFIELD_EXISTS; maps converted before the flag was emitted rely on the name.
bool isCampaignVariable(const string &name) {
	string up = name;
	while(!up.empty() && std::isspace((unsigned char)up.front()))
		up.erase(up.begin());
	for(char &c : up)
		c = (char)std::toupper((unsigned char)c);
	return up.starts_with("CVAR_") || up == "SPRINGFIELD_EXISTS";
}

bool ciContains(const string &haystack, const string &needle) {
	if(needle.empty())
		return true;
	string lh = toLower(haystack);
	string ln = toLower(needle);
	return lh.find(ln) != string::npos;
}

void splitMetricCmp(const string &spec, string &out_metric, string &out_cmp) {
	size_t colon = spec.find(':');
	if(colon != string::npos) {
		out_metric = toLower(spec.substr(0, colon));
		out_cmp = spec.substr(colon + 1);
	} else {
		out_metric.clear();
		out_cmp = spec;
	}
}

bool isHumanPlayerRef(const string &spec) {
	return spec.empty() || ciEquals(spec, "player_1") || spec == "1";
}

bool compareInt(int lhs, int rhs, const string &cmp_str) {
	string lo = toLower(cmp_str);
	if(lo.empty() || lo == "=" || lo == "==" || lo == "equal" || lo == "equals" ||
	   lo == "is equal to")
		return lhs == rhs;
	if(lo == "!=" || lo == "<>" || lo == "not equal" || lo == "not equal to" ||
	   lo == "is not equal to")
		return lhs != rhs;
	if(lo == ">=" || lo == "greater or equal" || lo == "at least" ||
	   lo == "greater than or equal to")
		return lhs >= rhs;
	if(lo == "<=" || lo == "less or equal" || lo == "at most" || lo == "less than or equal to")
		return lhs <= rhs;
	if(lo == ">" || lo == "greater" || lo == "greater than" || lo == "more than")
		return lhs > rhs;
	if(lo == "<" || lo == "less" || lo == "less than" || lo == "fewer than")
		return lhs < rhs;
	return lhs == rhs;
}

bool compareValue(int cur, const TriggerOp &op, const string &fallback_cmp = "") {
	string effective = !op.cmp_op.empty() ? op.cmp_op : fallback_cmp;
	string lo = toLower(effective);
	if(lo == "range" || lo == "between") {
		int lo_v = std::min(op.v, op.v2);
		int hi_v = std::max(op.v, op.v2);
		return cur >= lo_v && cur <= hi_v;
	}
	return compareInt(cur, op.v, effective);
}

ProtoIndex resolveRetailItemProto(const string &raw_name) {
	if(raw_name.empty())
		return ProtoIndex();

	// 0. The generated retail entity -> FreeFT proto map (retail_item_map.h) before any guess
	{
		string stem = toLower(raw_name);
		std::replace(stem.begin(), stem.end(), '\\', '/');
		if(auto slash = stem.rfind('/'); slash != string::npos)
			stem = stem.substr(slash + 1);
		if(stem.size() > 4 && stem.compare(stem.size() - 4, 4, ".ent") == 0)
			stem.resize(stem.size() - 4);
		if(auto mapped = retail::mapItem(stem, ""))
			if(auto type = maybeFromString<ProtoId>(mapped->proto_type))
				if(ProtoIndex mpid = findProto(mapped->proto_id, *type); mpid.isValid())
					return mpid;
	}

	// 1. Direct lookup across all item proto categories
	ProtoIndex pid = findProto(raw_name.c_str(), ProtoId::weapon);
	if(!pid.isValid())
		pid = findProto(raw_name.c_str(), ProtoId::ammo);
	if(!pid.isValid())
		pid = findProto(raw_name.c_str(), ProtoId::armour);
	if(!pid.isValid())
		pid = findProto(raw_name.c_str(), ProtoId::other);
	if(pid.isValid())
		return pid;

	// 2. Normalize retail name (strip path, extension, lowercase)
	string norm = toLower(raw_name);
	std::replace(norm.begin(), norm.end(), '\\', '/');
	if(auto slash = norm.rfind('/'); slash != string::npos)
		norm = norm.substr(slash + 1);
	if(norm.size() > 4 && norm.compare(norm.size() - 4, 4, ".ent") == 0)
		norm.resize(norm.size() - 4);

	auto tryId = [](const char *id, ProtoId ptype) -> ProtoIndex {
		return findProto(id, ptype);
	};

	// Direct lookup on normalized stem
	pid = tryId(norm.c_str(), ProtoId::weapon);
	if(!pid.isValid())
		pid = tryId(norm.c_str(), ProtoId::ammo);
	if(!pid.isValid())
		pid = tryId(norm.c_str(), ProtoId::armour);
	if(!pid.isValid())
		pid = tryId(norm.c_str(), ProtoId::other);
	if(pid.isValid())
		return pid;

	auto has = [&](const char *sub) { return norm.find(sub) != string::npos; };

	// Consumables, meds, grenades, traps, tools, keys
	if(has("ultra") && has("stim"))
		return tryId("ultra_stimpak", ProtoId::other);
	if(has("super") && has("stim"))
		return tryId("super_stimpak", ProtoId::other);
	if(has("stimpak") || has("stimpack") || has("stim"))
		return tryId("stimpak", ProtoId::other);
	if(has("rad-x") || has("rad_x") || has("radx"))
		return tryId("rad_x", ProtoId::other);
	if(has("radaway") || has("rad-away") || has("rad_away"))
		return tryId("rad_away", ProtoId::other);
	if(has("antidote"))
		return tryId("antidote", ProtoId::other);
	if(has("trauma"))
		return tryId("trauma_kit", ProtoId::other);
	if(has("paramedic"))
		return tryId("paramedic_bag", ProtoId::other);
	if(has("field") && has("medic"))
		return tryId("field_medic_kit", ProtoId::other);
	if(has("doctor") || has("docbag"))
		return tryId("doctors_bag", ProtoId::other);
	if(has("first") && has("book"))
		return tryId("first_aid_book", ProtoId::other);
	if(has("first") && has("aid"))
		return tryId("first_aid_kit", ProtoId::other);
	if(has("buffout"))
		return tryId("buffout", ProtoId::other);
	if(has("mentats"))
		return tryId("mentats", ProtoId::other);
	if(has("psycho"))
		return tryId("psycho", ProtoId::other);
	if(has("voodoo"))
		return tryId("voodoo", ProtoId::other);
	if(has("healing_powder") || has("healing powder"))
		return tryId("healing_powder", ProtoId::other);
	if(has("mutie"))
		return tryId("mutie", ProtoId::other);
	if(has("afterburner_gum") || has("afterburner"))
		return tryId("afterburner_gum", ProtoId::other);
	if(has("nuka"))
		return tryId("nuka_cola", ProtoId::other);
	if(has("roentgen") || has("rum"))
		return tryId("roentgen_rum", ProtoId::other);
	if(has("gamma") && has("gulp"))
		return tryId("gamma_gulp", ProtoId::other);
	if(has("rot_gut") || has("rot gut") || has("rotgut"))
		return tryId("rot_gut", ProtoId::other);
	if(has("beer"))
		return tryId("beer", ProtoId::other);
	if(has("booze"))
		return tryId("booze", ProtoId::other);
	if(has("iguana"))
		return tryId("iguana_on_a_stick", ProtoId::other);
	if(has("jerky"))
		return tryId("meat_jerky", ProtoId::other);
	if(has("maria") || has("locket"))
		return tryId("marias_locket", ProtoId::other);
	if(has("scrip"))
		return tryId("brotherhood_scrip", ProtoId::other);
	if(has("ringpull") || has("ring_pull") || has("ring pull"))
		return tryId("ringpulls", ProtoId::other);
	if(has("acid") && has("grenade"))
		return tryId("acid_grenade", ProtoId::weapon);
	if(has("emp") && has("grenade"))
		return tryId("emp_grenade", ProtoId::weapon);
	if(has("incendiary") && has("grenade"))
		return tryId("incendiary_grenade", ProtoId::weapon);
	if(has("plasma") && has("grenade"))
		return tryId("plasma_grenade", ProtoId::other);
	if(has("pulse") && has("grenade"))
		return tryId("pulse_grenade", ProtoId::other);
	if(has("flash") && (has("grenade") || has("bang")))
		return tryId("flash_grenade", ProtoId::other);
	if(has("frag") && has("grenade"))
		return tryId("frag_grenade", ProtoId::other);
	if(has("grenade") && !has("launcher") && !has("pistol") && !has("40mm"))
		return tryId("frag_grenade", ProtoId::other);
	if(has("molotov"))
		return tryId("molotov", ProtoId::other);
	if(has("plasma") && has("mine"))
		return tryId("plasma_mine", ProtoId::other);
	if((has("emp") || has("pulse")) && has("mine"))
		return tryId("emp_mine", ProtoId::other);
	if(has("sensor") && has("mine"))
		return tryId("sensor_mine", ProtoId::other);
	if(has("claymore"))
		return tryId("claymore_mine", ProtoId::other);
	if(has("antitank") || has("anti-tank") || has("anti_tank") || has("anti tank"))
		return tryId("antitank_mine", ProtoId::other);
	if(has("landmine") || has("land_mine") || has("land mine"))
		return tryId("landmine", ProtoId::other);
	if(has("mine") && !has("minigun"))
		return tryId("mine_frag", ProtoId::other);
	if((has("electronic") || has("elec")) && has("lockpick") &&
	   (has("mk2") || has("mkii") || has("mk 2") || has("2")))
		return tryId("electronic_lockpick_mk2", ProtoId::other);
	if((has("electronic") || has("elec")) && has("lockpick"))
		return tryId("electronic_lockpick", ProtoId::other);
	if(has("expanded") && has("lockpick"))
		return tryId("expanded_lockpick", ProtoId::other);
	if(has("lockpick"))
		return tryId("lockpick", ProtoId::other);
	if(has("super") && has("tool"))
		return tryId("super_tool_kit", ProtoId::other);
	if(has("tool_kit") || has("toolkit") || has("tool kit"))
		return tryId("tool_kit", ProtoId::other);
	if(has("repair") || has("wrench"))
		return tryId("repair_kit", ProtoId::other);
	if(has("holodisk") || has("holotape"))
		return tryId("quest_holodisk", ProtoId::other);
	if(has("access") || has("keycard") || has("passkey"))
		return tryId("access_card", ProtoId::other);
	if(has("prison") && has("key"))
		return tryId("prison_key", ProtoId::other);
	if(has("bunker") && has("key"))
		return tryId("bunker_key", ProtoId::other);
	if(has("vault") && has("key"))
		return tryId("vault_key", ProtoId::other);
	if(has("fusion") && has("battery"))
		return tryId("fusion_battery", ProtoId::other);
	if(has("guns") && has("bullets"))
		return tryId("guns_and_bullets", ProtoId::other);
	if(has("scout") && has("handbook"))
		return tryId("scout_handbook", ProtoId::other);
	if(has("science") && has("book"))
		return tryId("big_book_of_science", ProtoId::other);
	if(has("dean") || has("electronics"))
		return tryId("deans_electronics", ProtoId::other);

	// Armour
	if(has("armour") || has("armor")) {
		if(has("power"))
			return tryId((has("mk2") || has("advanced")) ? "power_armour_mk2" : "power_armour",
						 ProtoId::armour);
		if(has("tesla"))
			return tryId("tesla_armour", ProtoId::armour);
		if(has("environmental") || has("env"))
			return tryId(has("mk2") ? "environmental_armour_mk2" : "environmental_armour",
						 ProtoId::armour);
		if(has("metal"))
			return tryId(has("mk2") ? "metal_armour_mk2" : "metal_armour", ProtoId::armour);
		if(has("leather"))
			return tryId(has("mk2") ? "leather_armour_mk2" : "leather_armour", ProtoId::armour);
		if(has("reaver"))
			return tryId(has("mk2") ? "reaver_armour_mk2" : "reaver_armour", ProtoId::armour);
		if(has("raider"))
			return tryId(has("mk2") ? "raider_armour_mk2" : "raider_armour", ProtoId::armour);
		if(has("mutant"))
			return tryId(has("mk2") ? "mutant_armour_mk2" : "mutant_armour", ProtoId::armour);
		if(has("ghoul"))
			return tryId(has("mk2") ? "ghoul_armour_mk2" : "ghoul_armour", ProtoId::armour);
	}

	// Ammo (checked before weapons to avoid shotgun/gauss/rocket/energy collisions)
	bool looks_like_weapon = has("pistol") || has("smg") || has("beretta") || has("mauser") ||
							 has("colt") || has("magnum") || has("rifle") || has("deagle") ||
							 has("gun") || has("carbine") || has("revolver") || has("uzi") ||
							 has("mp5") || has("ak") || has("m16") || has("m60") || has("fn") ||
							 has("saw") || has("minigun") || has("launcher") || has("garand") ||
							 has("steyr") || has("aug") || has("g11") || has("caws") ||
							 has("neostead") || has("ithaca") || has("m79") || has("m240") ||
							 has("chauchat") || has("skorpion") || has("calico") ||
							 has("casull") || has("needler") || has("m29") || has("flamer") ||
							 has("scorcher") || has("yk32") || has("yk42");
	if(!looks_like_weapon || has("ammo")) {
		if(has("7.62") || has("762")) {
			return tryId("762mm", ProtoId::ammo);
		}
		if(has("5.56") || has("556")) {
			return tryId("556mm", ProtoId::ammo);
		}
		if(has("9mm") && has("ap"))
			return tryId("9mm_ap", ProtoId::ammo);
		if(has("9mm") && has("jhp"))
			return tryId("9mm_jhp", ProtoId::ammo);
		if(has("9mm"))
			return tryId("9mm_ball", ProtoId::ammo);
		if(has(".45") || has("45_cal") || has("45 cal"))
			return tryId("45_cal", ProtoId::ammo);
		if(has(".44") || has("44_mag") || has("44 mag")) {
			if(has("ap"))
				return tryId("44_mag_ap", ProtoId::ammo);
			if(has("jhp"))
				return tryId("44_mag_jhp", ProtoId::ammo);
			return tryId("44_mag", ProtoId::ammo);
		}
		if(has(".303") || has("303"))
			return tryId("303_cal", ProtoId::ammo);
		if(has("30-06") || has("30_06") || has("30.06") || has("3006"))
			return tryId("30_06", ProtoId::ammo);
		if(has("50") && has("du"))
			return tryId("50_du", ProtoId::ammo);
		if(has(".50") || has("50_bmg") || has("50 bmg") || has("50cal"))
			return tryId("50_bmg", ProtoId::ammo);
		if(has("40mm"))
			return tryId("40mm_grenade", ProtoId::ammo);
		if(has("needle") && !has("needler"))
			return tryId("needles", ProtoId::ammo);
		if(has("harpoon") && !has("spear"))
			return tryId("harpoon", ProtoId::ammo);
	}
	if(has("12ga") || has("12 ga") || has("shell")) {
		if(has("emp"))
			return tryId("12ga_emp", ProtoId::ammo);
		if(has("flechette"))
			return tryId("12ga_flechette", ProtoId::ammo);
		if(has("slug"))
			return tryId("12ga_slug", ProtoId::ammo);
		if(has("rubber"))
			return tryId("12ga_rubber", ProtoId::ammo);
		return tryId("12ga_shells", ProtoId::ammo);
	}
	if(has("2mm"))
		return tryId("2mm_ec", ProtoId::ammo);
	if(has("sec_cell") || has("small energy") || has("small_energy"))
		return tryId("sec_cell", ProtoId::ammo);
	if(has("energy cell") || has("fusion") || has("microfusion") ||
	   (has("cell") && !has("key") && !has("prison")))
		return tryId("fusion_cell", ProtoId::ammo);
	if(has("rocket") && !has("launcher")) {
		if(has("tesla"))
			return tryId("rocket_tesla", ProtoId::ammo);
		if(has("sabot"))
			return tryId("rocket_sabot", ProtoId::ammo);
		if(has("he"))
			return tryId("rocket_he", ProtoId::ammo);
		return tryId("rocket_ap", ProtoId::ammo);
	}
	if(has("fuel"))
		return tryId("flamer_fuel", ProtoId::ammo);
	if(has("ammo")) {
		if(has("gauss"))
			return tryId("2mm_ec", ProtoId::ammo);
		if(has("shotgun"))
			return tryId("12ga_shells", ProtoId::ammo);
		if(has("plasma") || has("laser") || has("pulse") || has("energy"))
			return tryId("fusion_cell", ProtoId::ammo);
		if(has("rocket"))
			return tryId("rocket_ap", ProtoId::ammo);
		if(has("flamer"))
			return tryId("flamer_fuel", ProtoId::ammo);
		if(has("45"))
			return tryId("45_cal", ProtoId::ammo);
		if(has("44"))
			return tryId("44_mag", ProtoId::ammo);
		return tryId("9mm_ball", ProtoId::ammo);
	}

	// Weapons
	if(has("gauss") && has("minigun"))
		return tryId("gauss_minigun", ProtoId::weapon);
	if(has("gauss") && has("pistol"))
		return tryId("gauss_pistol", ProtoId::weapon);
	if(has("gauss"))
		return tryId("gauss_rifle", ProtoId::weapon);
	if(has("yk42"))
		return tryId("yk42b_pulse_rifle", ProtoId::weapon);
	if(has("pulse") && has("pistol"))
		return tryId("pulse_pistol", ProtoId::weapon);
	if(has("pulse"))
		return tryId("pulse_rifle", ProtoId::weapon);
	if(has("plasma") && has("pistol"))
		return tryId("plasma_pistol", ProtoId::weapon);
	if(has("plasma"))
		return tryId("plasma_rifle", ProtoId::weapon);
	if(has("gatling"))
		return tryId("gatling_laser", ProtoId::weapon);
	if(has("laser") && has("pistol"))
		return tryId("laser_pistol", ProtoId::weapon);
	if(has("laser"))
		return tryId("laser_rifle", ProtoId::weapon);
	if(has("m79"))
		return tryId("m79_grenade_launcher", ProtoId::weapon);
	if(has("grenade") && has("pistol"))
		return tryId("grenade_pistol", ProtoId::weapon);
	if((has("rocket") && has("launcher")) || has("bazooka"))
		return tryId("rocket_launcher", ProtoId::weapon);
	if(has("hand") && has("flamer"))
		return tryId("hand_flamer", ProtoId::weapon);
	if(has("flamer") && !has("fuel"))
		return tryId("flamer", ProtoId::weapon);
	if(has("vindicator"))
		return tryId("vindicator", ProtoId::weapon);
	if(has("bozar"))
		return tryId("bozar", ProtoId::weapon);
	if(has("minigun"))
		return tryId("minigun", ProtoId::weapon);
	if(has("m240"))
		return tryId("m240b", ProtoId::weapon);
	if(has("chauchat"))
		return tryId("chauchat", ProtoId::weapon);
	if(has("sawed") || has("sawn"))
		return tryId("sawed_off", ProtoId::weapon);
	if(has("m249") || has("saw"))
		return tryId("m249_saw", ProtoId::weapon);
	if(has("browning") && (has("hp") || has("hi") || has("pistol") || has("9mm")))
		return tryId("browning_hp", ProtoId::weapon);
	if(has("bar_rifle") || has("browning_auto") || has("browning auto"))
		return tryId("bar_rifle", ProtoId::weapon);
	if(has("browning_m2") || has("browning m2") || has("m2_browning") || has("m2 browning") ||
	   has("browning"))
		return tryId("browning_m2", ProtoId::weapon);
	if(has("m60"))
		return tryId("m60", ProtoId::weapon);
	if(has("caws"))
		return tryId("hk_caws", ProtoId::weapon);
	if(has("ithaca"))
		return tryId("ithaca_shotgun", ProtoId::weapon);
	if(has("pancor") || has("jackhammer"))
		return tryId("pancor_jackhammer", ProtoId::weapon);
	if(has("shotgun"))
		return tryId("shotgun", ProtoId::weapon);
	if(has("sniper"))
		return tryId("sniper_rifle", ProtoId::weapon);
	if(has("garand") || has("m1_garand") || has("m1 garand"))
		return tryId("m1_garand", ProtoId::weapon);
	if(has("steyr") || has("aug"))
		return tryId("steyr_aug", ProtoId::weapon);
	if(has("g11"))
		return tryId("hk_g11", ProtoId::weapon);
	if(has("hunting"))
		return tryId("hunting_rifle", ProtoId::weapon);
	if(has("enfield"))
		return tryId("enfield_xl70e", ProtoId::weapon);
	if(has("m14_rifle"))
		return tryId("m14_rifle", ProtoId::weapon);
	if(has("m16"))
		return tryId("m16", ProtoId::weapon);
	if(has("fn_fal") || has("fn fal"))
		return tryId("fn_fal", ProtoId::weapon);
	if(has("ak47") || has("ak-47") || has("ak_47"))
		return tryId("ak47", ProtoId::weapon);
	if(has("10mm") && has("smg"))
		return tryId("10mm_smg", ProtoId::weapon);
	if(has("skorpion"))
		return tryId("skorpion_smg", ProtoId::weapon);
	if(has("mp5"))
		return tryId("mp5", ProtoId::weapon);
	if(has("p90"))
		return tryId("fn_p90", ProtoId::weapon);
	if(has("tommy") || has("thompson"))
		return tryId("tommy_gun", ProtoId::weapon);
	if(has("grease"))
		return tryId("grease_gun", ProtoId::weapon);
	if(has("uzi"))
		return tryId("uzi", ProtoId::weapon);
	if(has("mauser"))
		return tryId("9mm_mauser", ProtoId::weapon);
	if(has("casull"))
		return tryId("casull_revolver", ProtoId::weapon);
	if(has("m29") || has("model 29") || has("revolver"))
		return tryId("m29_revolver", ProtoId::weapon);
	if(has("needler"))
		return tryId("needler_pistol", ProtoId::weapon);
	if(has("calico") || has("m950"))
		return tryId("calico_m950", ProtoId::weapon);
	if(has("deagle") || has("desert"))
		return tryId("deagle", ProtoId::weapon);
	if(has("colt"))
		return tryId("colt_45", ProtoId::weapon);
	if(has("sig_sauer") || has("sig "))
		return tryId("sig_sauer", ProtoId::weapon);
	if(has("beretta"))
		return tryId("beretta", ProtoId::weapon);
	if(has("speargun") || has("spear_gun") || has("harpoon_gun"))
		return tryId("speargun", ProtoId::weapon);
	if(has("cattle") && has("prod"))
		return tryId("cattle_prod", ProtoId::weapon);
	if(has("mega") && has("fist"))
		return tryId("mega_power_fist", ProtoId::weapon);
	if(has("power") && has("fist"))
		return tryId("power_fist", ProtoId::weapon);
	if(has("sledge"))
		return tryId("super_sledge", ProtoId::weapon);
	if(has("ripper"))
		return tryId("ripper", ProtoId::weapon);
	if(has("wakizashi"))
		return tryId("wakizashi", ProtoId::weapon);
	if(has("monofilament"))
		return tryId("monofilament_knife", ProtoId::weapon);
	if(has("throwing") && has("knife"))
		return tryId("throwing_knife", ProtoId::weapon);
	if((has("throwing") && has("star")) || has("shuriken"))
		return tryId("throwing_star", ProtoId::weapon);
	if(has("combat") && has("knife"))
		return tryId("combat_knife", ProtoId::weapon);
	if(has("knife"))
		return tryId("knife", ProtoId::weapon);
	if(has("crowbar"))
		return tryId("crowbar", ProtoId::weapon);
	if(has("baseball") || has("bat"))
		return tryId("baseball_bat", ProtoId::weapon);
	if(has("sharpened") && has("spear"))
		return tryId("sharpened_spear", ProtoId::weapon);
	if(has("spear"))
		return tryId("spear", ProtoId::weapon);
	if(has("club"))
		return tryId("club", ProtoId::weapon);

	return ProtoIndex();
}

int parseFactionSpec(const string &spec, int fallback) {
	if(spec.empty())
		return fallback;
	string lo = toLower(spec);
	if(lo.find("player") != string::npos || lo.find("bos") != string::npos ||
	   lo.find("brotherhood") != string::npos || lo.find("friendly") != string::npos ||
	   lo.find("ally") != string::npos || lo.find("civilian") != string::npos ||
	   lo.find("neutral") != string::npos)
		return 0;
	if(lo.find("enemy") != string::npos || lo.find("hostile") != string::npos ||
	   lo.find("raider") != string::npos || lo.find("mutant") != string::npos ||
	   lo.find("reaver") != string::npos || lo.find("robot") != string::npos)
		return 2;
	char *end = nullptr;
	long val = std::strtol(spec.c_str(), &end, 10);
	if(end && end != spec.c_str() && *end == '\0')
		return (int)val;
	return fallback;
}

// Faction spec from parseFactionSpec vs an actor's faction id. "Hostile" (2) means any faction
// hostile to the squad (retail team factions are 2 + team, see FactionRelations); other
// numbers match exactly.
bool factionMatches(const World &world, int spec_faction, int faction_id) {
	if(spec_faction == 0)
		return faction_id == 0;
	if(spec_faction == 2)
		return world.factionsHostile(0, faction_id);
	return faction_id == spec_faction;
}
bool hostileToSquad(const World &world, int faction_id) { return world.factionsHostile(0, faction_id); }

// "player_<N>" / "team_<N>" references of retail trigger Player arguments
Maybe<int> parseIndexedRef(const string &spec, const char *prefix) {
	int len = strlen(prefix);
	if((int)spec.size() <= len || !ciEquals(spec.substr(0, len), prefix))
		return none;
	char *end = nullptr;
	long val = std::strtol(spec.c_str() + len, &end, 10);
	if(!end || *end != '\0' || val < 0)
		return none;
	return (int)val;
}

bool actorMatchesTag(const Actor *actor, const string &tag) {
	if(!actor)
		return false;
	if(tag.empty())
		return true;
	// Converted retail actors keep their Player index and Team (catalogue §5g.2)
	if(actor->retailPlayer() >= 0)
		if(auto player = parseIndexedRef(tag, "player_"))
			return actor->retailPlayer() == *player;
	if(actor->retailTeam() >= 0)
		if(auto team = parseIndexedRef(tag, "team_"))
			return actor->retailTeam() == *team;
	// Retail unit tags match whole (mission06 "Hillary" is not "Hillary Front Guard")
	return !actor->tag().empty() && ciEquals(actor->tag(), tag);
}

// Retail Breakable / StateBreakable scenery referenced by trigger unit tags (Quantity - Unit,
// Kill Entity, Object Script State): mission06 Generator, mission10 Gen1..4, mission22 Turbine1...
// Tags match whole, like unit tags.
bool breakableMatchesTag(const Breakable *b, const string &tag) {
	return b && !tag.empty() && !b->tag().empty() && ciEquals(b->tag(), tag);
}

template <class Func> int forEachBreakable(World &world, const string &tag, Func func) {
	int count = 0;
	for(int n = 0; n < world.entityCount(); n++)
		if(Breakable *b = world.refEntity<Breakable>(n); breakableMatchesTag(b, tag)) {
			func(*b);
			count++;
		}
	return count;
}

const Trigger *findZoneTrigger(World &world, const string &zone_name) {
	if(zone_name.empty())
		return nullptr;
	// Retail zone names match whole, like unit tags
	for(int n = 0; n < world.entityCount(); n++) {
		const Trigger *tr = world.refEntity<Trigger>(n);
		if(tr && !tr->tag().empty() && ciEquals(tr->tag(), zone_name))
			return tr;
	}
	return nullptr;
}

// Retail "at <Location>" argument of Quantity conditions: only units inside the zone count.
// Unknown zones (and older converted maps without the argument) do not filter.
bool actorInLocation(World &world, const Entity *actor, const string &loc) {
	if(loc.empty())
		return true;
	const Trigger *zone = findZoneTrigger(world, loc);
	return !zone || overlaps(actor->boundingBox(), zone->boundingBox());
}

bool findSpawnPositionNear(World &world, const float3 &anchor, const float3 &bbox_size,
						   float3 &out_pos) {
	static const float2 kOffsets[] = {
		{0.0f, 0.0f},   {4.0f, 0.0f},   {-4.0f, 0.0f},  {0.0f, 4.0f},   {0.0f, -4.0f},
		{8.0f, 4.0f},   {-8.0f, 4.0f},  {8.0f, -4.0f},  {-8.0f, -4.0f}, {12.0f, 0.0f},
		{-12.0f, 0.0f}, {0.0f, 12.0f},  {0.0f, -12.0f},
	};
	for(const auto &off : kOffsets) {
		float3 cand(anchor.x + off.x, max(0.0f, anchor.y), anchor.z + off.y);
		float3 test_pos = cand + float3(0.0f, 1.0f, 0.0f);
		FBox bbox(test_pos, test_pos + bbox_size);
		if(world.isInside(bbox) && world.findAny(bbox, {Flags::all | Flags::colliding}).empty()) {
			out_pos = cand;
			return true;
		}
	}
	if(const NaviMap *navi = world.naviMap(2)) {
		float best_dist_sq = 1e30f;
		bool found = false;
		for(int q = 0; q < navi->quadCount(); q++) {
			const auto &quad = (*navi)[q];
			if(quad.is_disabled || quad.rect.width() < 4 || quad.rect.height() < 4)
				continue;
			float2 qc(float(quad.rect.center().x), float(quad.rect.center().y));
			float dsq = distanceSq(qc, float2(anchor.x, anchor.z));
			if(dsq < best_dist_sq) {
				float3 cand(qc.x, float(quad.max_height), qc.y);
				float3 test_pos = cand + float3(0.0f, 1.0f, 0.0f);
				FBox bbox(test_pos, test_pos + bbox_size);
				if(world.isInside(bbox) &&
				   world.findAny(bbox, {Flags::all | Flags::colliding}).empty()) {
					best_dist_sq = dsq;
					out_pos = cand;
					found = true;
				}
			}
		}
		if(found)
			return true;
	}
	return false;
}

const Proto *resolveSpawnProto(const string &hint) {
	string lo = toLower(hint);
	const char *candidates[] = {
		"raider_male",  "raider_female",  "raider_huge",    "reaver_male",  "mutant",
		"ghoul",        "deathclaw",      "rad_scorpion",   "robot",        "robot_security",
		"robot_hover",  "robot_behemoth", "dog",            "wolf",         "male",
	};
	for(const char *cand : candidates) {
		if(!lo.empty() && lo.find(cand) != string::npos) {
			ProtoIndex pidx = findProto(cand, ProtoId::actor);
			if(pidx.isValid())
				return &getProto(pidx);
		}
	}
	if(lo.find("raider") != string::npos) {
		ProtoIndex pidx = findProto("raider_male", ProtoId::actor);
		if(pidx.isValid())
			return &getProto(pidx);
	}
	if(lo.find("reaver") != string::npos) {
		ProtoIndex pidx = findProto("reaver_male", ProtoId::actor);
		if(pidx.isValid())
			return &getProto(pidx);
	}
	if(lo.find("scorpion") != string::npos) {
		ProtoIndex pidx = findProto("rad_scorpion", ProtoId::actor);
		if(pidx.isValid())
			return &getProto(pidx);
	}
	ProtoIndex fallback = findProto("raider_male", ProtoId::actor);
	if(fallback.isValid())
		return &getProto(fallback);
	fallback = findProto("male", ProtoId::actor);
	if(fallback.isValid())
		return &getProto(fallback);
	return nullptr;
}

string escapeVmField(const string &in) {
	string out;
	out.reserve(in.size());
	for(unsigned char c : in) {
		if(c == '%' || c == ';' || c == '=' || c == ',' || c == ':' || c == '\n' || c == '\r') {
			char buf[4];
			std::snprintf(buf, sizeof(buf), "%%%02X", (unsigned)c);
			out += buf;
		} else {
			out.push_back((char)c);
		}
	}
	return out;
}

string unescapeVmField(const string &in) {
	string out;
	out.reserve(in.size());
	for(size_t i = 0; i < in.size(); i++) {
		if(in[i] == '%' && i + 2 < in.size()) {
			char hex[3] = {in[i + 1], in[i + 2], '\0'};
			char *end = nullptr;
			long v = std::strtol(hex, &end, 16);
			if(end && *end == '\0') {
				out.push_back((char)v);
				i += 2;
				continue;
			}
		}
		out.push_back(in[i]);
	}
	return out;
}

vector<string> splitChar(const string &s, char delim) {
	vector<string> out;
	size_t start = 0;
	while(start <= s.size()) {
		size_t pos = s.find(delim, start);
		if(pos == string::npos) {
			out.push_back(s.substr(start));
			break;
		}
		out.push_back(s.substr(start, pos - start));
		start = pos + 1;
	}
	return out;
}

template <class T> void pushCombatLogAndToast(T &sp, const string &msg) {
	if(msg.empty())
		return;
	if constexpr(requires(T &p, string s) { p.pushCombatLog(s); })
		sp.pushCombatLog(msg);
	sp.pushToast(msg);
}

bool isComparisonToken(const string &s) {
	string lo = toLower(s);
	return lo.empty() || lo == "=" || lo == "==" || lo == "!=" || lo == "<>" || lo == ">" ||
		   lo == ">=" || lo == "<" || lo == "<=" || lo == "range" || lo == "between" ||
		   lo.find("equal") != string::npos || lo.find("greater") != string::npos ||
		   lo.find("less") != string::npos || lo.find("at least") != string::npos ||
		   lo.find("at most") != string::npos;
}

bool isFactionKeyword(const string &spec) {
	string lo = toLower(spec);
	return (lo.size() >= 5 && lo.compare(0, 5, "team_") == 0) ||
		   (lo.size() >= 7 && lo.compare(0, 7, "player_") == 0) || lo == "enemy" ||
		   lo == "enemies" || lo == "hostile" || lo == "hostiles" || lo == "ally" ||
		   lo == "allies" || lo == "friendly" || lo == "friendlies" || lo == "neutral" ||
		   lo == "bos" || lo == "brotherhood" || lo == "raider" || lo == "raiders" ||
		   lo == "mutant" || lo == "mutants" || lo == "reaver" || lo == "reavers" ||
		   lo == "robot" || lo == "robots";
}

vector<Actor *> collectActorsForSpec(World &world, SinglePlayerMode &sp, const string &spec,
									 bool default_hostile) {
	vector<Actor *> out;
	if(spec.empty()) {
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(a && !a->isDead() &&
			   (default_hostile ? hostileToSquad(world, a->factionId()) : (a->factionId() == 0)))
				out.push_back(a);
		}
		return out;
	}
	if(isHumanPlayerRef(spec)) {
		for(int i = 0; i < sp.pcCount(); i++) {
			const PlayableCharacter *p = sp.pcAt(i);
			if(!p)
				continue;
			Actor *pc = world.refEntity<Actor>(p->entityRef());
			if(pc && !pc->isDead())
				out.push_back(pc);
		}
		return out;
	}
	for(int n = 0; n < world.entityCount(); n++) {
		Actor *a = world.refEntity<Actor>(n);
		if(a && !a->isDead() && actorMatchesTag(a, spec))
			out.push_back(a);
	}
	if(!out.empty())
		return out;
	if(isFactionKeyword(spec)) {
		int fac = parseFactionSpec(spec, default_hostile ? 2 : 0);
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(factionMatches(world, fac, a->factionId()))
				out.push_back(a);
		}
	}
	return out;
}

bool evalActorStat(const Actor *a, SinglePlayerMode &sp, const string &stat_name, int &out_val) {
	if(!a)
		return false;
	string lo = toLower(stat_name);
	const SoldierRPG *rpg = sp.soldierRPGForEntity(a->ref());
	if(lo == "hp" || lo == "health" || lo == "hitpoints" || lo == "hit points") {
		out_val = a->hitPoints();
		return true;
	}
	if(lo == "str" || lo == "strength") {
		out_val = rpg ? rpg->str : 5;
		return true;
	}
	if(lo == "per" || lo == "perception") {
		out_val = rpg ? rpg->per : 5;
		return true;
	}
	if(lo == "end" || lo == "endurance") {
		out_val = rpg ? rpg->end : 5;
		return true;
	}
	if(lo == "cha" || lo == "charisma") {
		out_val = rpg ? rpg->cha : 5;
		return true;
	}
	if(lo == "int" || lo == "intel" || lo == "intelligence") {
		out_val = rpg ? rpg->intel : 5;
		return true;
	}
	if(lo == "agi" || lo == "agility") {
		out_val = rpg ? rpg->agi : 5;
		return true;
	}
	if(lo == "lck" || lo == "luck") {
		out_val = rpg ? rpg->lck : 5;
		return true;
	}
	if(lo == "level" || lo == "lvl") {
		out_val = rpg ? rpg->level : 1;
		return true;
	}
	if(lo == "seq" || lo == "sequence") {
		out_val = rpg ? rpg->sequence() : 10;
		return true;
	}
	if(lo == "rad" || lo == "radiation") {
		out_val = rpg ? rpg->radiation : 0;
		return true;
	}
	if(lo == "poison") {
		out_val = rpg ? rpg->poison : 0;
		return true;
	}
	if(rpg) {
		for(int i = 0; i < SoldierRPG::skill_count; i++) {
			string sname = toLower(SoldierRPG::skillName(i));
			if(lo == sname || (!lo.empty() && sname.find(lo) != string::npos)) {
				out_val = rpg->skills[i];
				return true;
			}
		}
	}
	return false;
}

int countMatchingItems(const Actor *a, const string &item_spec, ProtoIndex resolved_pid) {
	if(!a)
		return 0;
	int total = 0;
	const auto &inv = a->inventory();
	for(int idx = 0; idx < inv.size(); idx++) {
		const auto &entry = inv[idx];
		if(entry.count <= 0)
			continue;
		bool match = ciContains(entry.item.name(), item_spec);
		if(!match && resolved_pid.isValid() && entry.item.proto().index() == resolved_pid)
			match = true;
		if(match)
			total += entry.count;
	}
	return total;
}

bool isPcEntity(SinglePlayerMode &sp, EntityRef ref) {
	for(int i = 0; i < sp.pcCount(); i++) {
		const PlayableCharacter *p = sp.pcAt(i);
		if(p && p->entityRef() == ref)
			return true;
	}
	return false;
}

} // namespace

ProtoIndex TriggerVM::retailItemProto(const string &retail_name) {
	return resolveRetailItemProto(retail_name);
}

bool TriggerVM::spawnPositionNear(World &world, const float3 &anchor, const float3 &bbox_size,
								  float3 &out_pos) {
	return findSpawnPositionNear(world, anchor, bbox_size, out_pos);
}

void TriggerVM::addDebriefLine(const string &line) {
	if(line.empty())
		return;
	if(std::find(m_debrief_lines.begin(), m_debrief_lines.end(), line) == m_debrief_lines.end())
		m_debrief_lines.push_back(line);
}

string TriggerVM::speechForActor(const string &tag) const {
	if(tag.empty())
		return "";
	auto it = m_speech_bindings.find(tag);
	if(it != m_speech_bindings.end())
		return it->second;
	bool want_death = (tag.size() >= 6 && ciEquals(tag.substr(0, 6), "death_"));
	for(const auto &kv : m_speech_bindings) {
		if(!want_death && kv.first.size() >= 6 && ciEquals(kv.first.substr(0, 6), "death_"))
			continue;
		if(ciEquals(kv.first, tag))
			return kv.second;
	}
	for(const auto &kv : m_speech_bindings) {
		if(!want_death && kv.first.size() >= 6 && ciEquals(kv.first.substr(0, 6), "death_"))
			continue;
		if(ciContains(kv.first, tag) || ciContains(tag, kv.first))
			return kv.second;
	}
	return "";
}

string TriggerVM::consumePendingMovie() {
	string out = std::move(m_pending_movie);
	m_pending_movie.clear();
	return out;
}

vector<TriggerVM::UiRequest> TriggerVM::consumeUiRequests() {
	vector<UiRequest> out = std::move(m_ui_requests);
	m_ui_requests.clear();
	return out;
}

void TriggerVM::startLeaderDeathFailure() {
	if(m_leader_failure_started)
		return;
	m_leader_failure_started = true;
	TriggerRule rule;
	rule.name = "leader_death_failure";
	rule.executing = true;
	TriggerOp op;
	op.name = "Wait";
	op.v = 3;
	op.blocking = true;
	rule.actions.push_back(op);
	op = {};
	op.name = "Display World Text";
	op.p1 = m_failure_key;
	op.blocking = true;
	rule.actions.push_back(op);
	op = {};
	op.name = "Wait";
	op.v = 1;
	op.blocking = true;
	rule.actions.push_back(op);
	op = {};
	op.name = "End Mission";
	op.p1 = "Death Screen";
	rule.actions.push_back(op);
	m_triggers.push_back(std::move(rule));
}

string TriggerVM::serializeState() const {
	std::ostringstream oss;
	bool first = true;
	auto emitSep = [&]() {
		if(!first)
			oss << ';';
		first = false;
	};

	emitSep();
	oss << "M:" << m_fired_count << ',' << (m_minimap_jammed ? 1 : 0);

	for(const auto &kv : m_vars) {
		emitSep();
		oss << "V:" << escapeVmField(kv.first) << '=' << kv.second;
	}
	for(const auto &kv : m_timers) {
		const TriggerTimer &tm = kv.second;
		emitSep();
		oss << "T:" << escapeVmField(kv.first) << '=' << tm.remaining << ',' << (tm.active ? 1 : 0)
			<< ',' << (tm.paused ? 1 : 0) << ',' << (tm.expired ? 1 : 0) << ','
			<< (tm.descending ? 1 : 0);
	}
	for(size_t i = 0; i < m_triggers.size(); i++) {
		const TriggerRule &r = m_triggers[i];
		if(r.executing || r.fired || !r.enabled) {
			emitSep();
			oss << "R:" << i << '=' << (r.fired ? 1 : 0) << ',' << (r.enabled ? 1 : 0) << ','
				<< (r.executing ? 1 : 0) << ',' << r.action_pc << ','
				<< (r.wait_remaining > 0.0 ? max(1e-3, r.wait_remaining - m_clock) : 0.0);
		}
	}
	for(const auto &kv : m_object_states) {
		emitSep();
		oss << "O:" << escapeVmField(kv.first) << '=' << kv.second;
	}
	for(const auto &kv : m_speech_bindings) {
		emitSep();
		oss << "SB:" << escapeVmField(kv.first) << '=' << escapeVmField(kv.second);
	}
	for(const auto &[spec, ms] : m_ai_move_states) {
		emitSep();
		oss << "AM:" << escapeVmField(spec) << ',' << escapeVmField(ms.type) << ','
			<< escapeVmField(ms.tag) << ',' << escapeVmField(ms.zone);
	}
	for(const auto &s : m_speeches_fired) {
		emitSep();
		oss << "S:" << escapeVmField(s);
	}
	for(const auto &c : m_completed_objectives) {
		emitSep();
		oss << "C:" << escapeVmField(c);
	}
	for(const auto &d : m_debrief_lines) {
		emitSep();
		oss << "D:" << escapeVmField(d);
	}
	for(const auto &op : m_team_ops) {
		emitSep();
		oss << "TO:" << escapeVmField(op.name) << ',' << escapeVmField(op.p1) << ','
			<< escapeVmField(op.p2) << ',' << op.v;
	}
	for(const auto &[tag, on] : m_light_states) {
		emitSep();
		oss << "LS:" << escapeVmField(tag) << '=' << on;
	}
	for(const auto &tag : m_broken_switches) {
		emitSep();
		oss << "BS:" << escapeVmField(tag);
	}
	for(const auto &[pos, st] : m_breakable_states) {
		emitSep();
		oss << "BK:" << pos[0] << ',' << pos[1] << ',' << pos[2] << ',' << st.first << ','
			<< st.second;
	}
	return oss.str();
}

void TriggerVM::deserializeState(const string &data) {
	if(data.empty())
		return;

	m_vars.clear();
	m_timers.clear();
	m_object_states.clear();
	m_speech_bindings.clear();
	m_ai_move_states.clear();
	m_speeches_fired.clear();
	m_completed_objectives.clear();
	m_debrief_lines.clear();
	m_team_ops.clear();
	m_breakable_states.clear();
	m_light_states.clear();
	m_broken_switches.clear();
	m_pending_movie.clear();
	m_fired_count = 0;
	m_minimap_jammed = false;
	for(auto &rule : m_triggers) {
		rule.fired = false;
		rule.enabled = true;
		rule.executing = false;
		rule.action_pc = 0;
		rule.wait_remaining = 0.0;
		rule.cooldown = 0.0;
	}

	auto tokens = splitChar(data, ';');
	for(const string &tok : tokens) {
		size_t colon = tok.find(':');
		if(colon == string::npos || colon == 0)
			continue;
		string kind = tok.substr(0, colon);
		string payload = tok.substr(colon + 1);
		if(kind == "M") {
			auto parts = splitChar(payload, ',');
			if(parts.size() >= 2) {
				m_fired_count = std::atoi(parts[0].c_str());
				m_minimap_jammed = (std::atoi(parts[1].c_str()) != 0);
			}
		} else if(kind == "V") {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				string k = unescapeVmField(payload.substr(0, eq));
				int v = std::atoi(payload.substr(eq + 1).c_str());
				if(!k.empty())
					m_vars[std::move(k)] = v;
			}
		} else if(kind == "T") {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				string k = unescapeVmField(payload.substr(0, eq));
				auto parts = splitChar(payload.substr(eq + 1), ',');
				if(!k.empty() && parts.size() >= 5) {
					TriggerTimer tm;
					tm.remaining = std::strtod(parts[0].c_str(), nullptr);
					tm.active = (std::atoi(parts[1].c_str()) != 0);
					tm.paused = (std::atoi(parts[2].c_str()) != 0);
					tm.expired = (std::atoi(parts[3].c_str()) != 0);
					tm.descending = (std::atoi(parts[4].c_str()) != 0);
					m_timers[std::move(k)] = tm;
				}
			}
		} else if(kind == "R") {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				int idx = std::atoi(payload.substr(0, eq).c_str());
				auto parts = splitChar(payload.substr(eq + 1), ',');
				if(idx >= 0 && idx < (int)m_triggers.size() && parts.size() >= 2) {
					m_triggers[idx].fired = (std::atoi(parts[0].c_str()) != 0);
					m_triggers[idx].enabled = (std::atoi(parts[1].c_str()) != 0);
					if(parts.size() >= 5) {
						m_triggers[idx].executing = (std::atoi(parts[2].c_str()) != 0);
						int pc = std::atoi(parts[3].c_str());
						m_triggers[idx].action_pc =
							std::clamp(pc, 0, (int)m_triggers[idx].actions.size());
						// saved as the time left of a blocking Wait; kept as its end time
						double left = std::max(0.0, std::strtod(parts[4].c_str(), nullptr));
						m_triggers[idx].wait_remaining = left > 0.0 ? m_clock + left : 0.0;
					}
				}
			}
		} else if(kind == "O") {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				string k = unescapeVmField(payload.substr(0, eq));
				int v = std::atoi(payload.substr(eq + 1).c_str());
				if(!k.empty())
					m_object_states[std::move(k)] = v;
			}
		} else if(kind == "SB") {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				string k = unescapeVmField(payload.substr(0, eq));
				string v = unescapeVmField(payload.substr(eq + 1));
				if(!k.empty())
					m_speech_bindings[std::move(k)] = std::move(v);
			}
		} else if(kind == "AM") {
			auto parts = splitChar(payload, ',');
			if(parts.size() >= 3)
				m_ai_move_states.emplace_back(
					unescapeVmField(parts[0]),
					AIMoveState{unescapeVmField(parts[1]), unescapeVmField(parts[2]),
								parts.size() >= 4 ? unescapeVmField(parts[3]) : string()});
		} else if(kind == "S") {
			string s = unescapeVmField(payload);
			if(!s.empty())
				m_speeches_fired.insert(std::move(s));
		} else if(kind == "C") {
			string c = unescapeVmField(payload);
			if(!c.empty())
				m_completed_objectives.insert(std::move(c));
		} else if(kind == "D") {
			addDebriefLine(unescapeVmField(payload));
		} else if(kind == "TO") {
			auto parts = splitChar(payload, ',');
			if(parts.size() >= 4) {
				TriggerOp op;
				op.name = unescapeVmField(parts[0]);
				op.p1 = unescapeVmField(parts[1]);
				op.p2 = unescapeVmField(parts[2]);
				op.v = std::atoi(parts[3].c_str());
				m_team_ops.push_back(std::move(op));
			}
		} else if(kind == "LS") {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				string k = unescapeVmField(payload.substr(0, eq));
				if(!k.empty())
					m_light_states[std::move(k)] = std::atoi(payload.substr(eq + 1).c_str());
			}
		} else if(kind == "BS") {
			if(!payload.empty())
				m_broken_switches.insert(unescapeVmField(payload));
		} else if(kind == "BK") {
			auto parts = splitChar(payload, ',');
			if(parts.size() >= 5) {
				std::array<int, 3> key = {std::atoi(parts[0].c_str()), std::atoi(parts[1].c_str()),
										  std::atoi(parts[2].c_str())};
				m_breakable_states[key] = {std::atoi(parts[3].c_str()), std::atoi(parts[4].c_str())};
			}
		}
	}
}

void TriggerVM::applyPlayerPriority(const TriggerOp &op, World &world, SinglePlayerMode &sp) {
	string lo = toLower(op.name);
	// Player argument ("player_<N>"); Kill Unit lists the unit first, the player second.
	bool p1_is_player = bool(parseIndexedRef(op.p1, "player_"));
	const string &player_spec = (lo == "player priority - kill unit" && !p1_is_player) ? op.p2 : op.p1;
	const string &other = &player_spec == &op.p1 ? op.p2 : op.p1;
	m_vars["ai_priority_" + player_spec] = op.v;

	vector<ActorBrain *> brains;
	for(int n = 0; n < world.entityCount(); n++) {
		Actor *a = world.refEntity<Actor>(n);
		if(!a || a->isDead() || isHumanPlayerRef(player_spec) || !actorMatchesTag(a, player_spec))
			continue;
		if(auto *brain = dynamic_cast<ActorBrain *>(a->AI()))
			brains.push_back(brain);
	}

	if(lo == "player priority - aggression") {
		for(auto *brain : brains)
			brain->setAggression(op.v);
	} else if(lo == "player priority - kill player") {
		// Kill Player (0x67e600): fields Player, Kill Player and With Urgency (0-10), like Kill
		// Unit's. Retail bug A7: the execute passes the urgency to controller vfunc 0x1d8 =
		// 0x528330, the Aggression setter, and ignores the Kill Player field, so the units never
		// went for that player. Fixed: every unit of the Kill Player player becomes a Kill Unit
		// style target (+ 10 score, 0x5206f0) of the AI player's units while the urgency is > 0.
		vector<EntityRef> targets;
		if(!other.empty())
			for(Actor *a : collectActorsForSpec(world, sp, other, false))
				targets.push_back(a->ref());
		for(auto *brain : brains)
			brain->setKillPlayerTargets(op.v > 0 ? targets : vector<EntityRef>());
	} else if(lo == "player priority - move state") {
		// Controller +0x1bd: demeanour decay scale (0x51f360), Attack floor timer (0x52d6b0) and
		// the turn-based pass rule (0x513024)
		for(auto *brain : brains)
			brain->setMovePriority(op.v);
	} else if(lo == "player priority - communication") {
		// Controller +0x21b: who gets the player's AI events (0x531e20)
		for(auto *brain : brains)
			brain->setCommunicate(op.v);
	} else if(lo == "player priority - kill unit") {
		// Kill Unit (0x67e990): the tagged unit scores + 10 as a target (0x5206f0)
		vector<EntityRef> targets;
		for(int n = 0; !other.empty() && n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(a && !a->isDead() && !a->tag().empty() && actorMatchesTag(a, other))
				targets.push_back(a->ref());
		}
		for(auto *brain : brains)
			brain->setPriorityTargets(op.v > 0 ? targets : vector<EntityRef>());
	}
	// Mobility (retail Controller +0x21f) is read by the wander destination 0x52bc40 and the
	// wander wait 0x52b5b0 (ActorBrain::startWander / executeWander); "Player Priority -
	// Mobility" has no handler in BOS.exe, so the .mis value stays.
}

const AIMoveState *TriggerVM::aiMoveStateOf(const Actor &actor) const {
	const AIMoveState *out = nullptr;
	for(const auto &[spec, state] : m_ai_move_states)
		if(actorMatchesTag(&actor, spec))
			out = &state;
	return out;
}

static std::array<int, 3> breakableKey(const Breakable &b) {
	return {int(std::lround(b.pos().x)), int(std::lround(b.pos().y)), int(std::lround(b.pos().z))};
}

void TriggerVM::recordBreakables(World &world) {
	for(int n = 0; n < world.entityCount(); n++)
		if(const Breakable *b = world.refEntity<Breakable>(n))
			if(b->hitPoints() != b->maxHitPoints() || b->scriptState() != 1)
				m_breakable_states[breakableKey(*b)] = {b->hitPoints(), b->scriptState()};
}

void TriggerVM::restoreBreakables(World &world) {
	if(m_breakable_states.empty())
		return;
	for(int n = 0; n < world.entityCount(); n++)
		if(Breakable *b = world.refEntity<Breakable>(n)) {
			auto it = m_breakable_states.find(breakableKey(*b));
			if(it != m_breakable_states.end())
				b->restoreState(it->second.first, it->second.second);
		}
}

void TriggerVM::reapplyTeamChanges(World &world, SinglePlayerMode *sp) {
	restoreBreakables(world);
	for(const auto &[tag, on] : m_light_states)
		world.setRetailLightsOn(tag, on != 0);
	auto ops = std::move(m_team_ops);
	m_team_ops.clear();
	for(const auto &op : ops)
		applyTeamOp(op, world, sp);
}

bool TriggerVM::applyTeamOp(const TriggerOp &op, World &world, SinglePlayerMode *sp) {
	const auto &factions = world.factions();
	if(!factions.isValid())
		return false;
	string lo = toLower(op.name);
	bool changed = false;

	if(lo == "set team alignment matrix") {
		// One-way alignment of team p1 towards team p2 (retail n x n matrix, -10..10)
		auto team = factions.findTeam(op.p1), towards = factions.findTeam(op.p2);
		if(!team || !towards)
			return false;
		world.setTeamAlignment(*team, *towards, op.v);
		changed = true;
	} else if(lo == "change team") {
		// Player p1 ("player_<N>") joins team p2: all its units (actors and turrets)
		auto player = parseIndexedRef(op.p1, "player_");
		auto team = factions.findTeam(op.p2);
		if(!team)
			return false;
		for(int n = 0; n < world.entityCount(); n++) {
			auto *entity = world.refEntity<ThinkingEntity>(n);
			if(!entity || entity->isDead())
				continue;
			bool match = player ? entity->retailPlayer() == *player :
								  actorMatchesTag(dynamic_cast<Actor *>(entity), op.p1);
			if(!match || (!player && op.p1.empty()))
				continue;
			world.setRetailTeam(entity->ref(), *team);
			changed = true;
		}
	} else if(lo == "change player") {
		// Unit p1 (tag) is given to player p2 ("player_<N>") and so to that player's team.
		// Player 1 is the human player: the unit becomes a controllable squad member for the
		// mission (mission19 Elders, MissionZ01/Z03 Pipboy); given back to another player it
		// leaves the squad again.
		auto player = parseIndexedRef(op.p2, "player_");
		if(!player || op.p1.empty())
			return false;
		auto team = factions.teamOfPlayer(*player);
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead() || a->tag().empty() || !actorMatchesTag(a, op.p1))
				continue;
			a->setRetailPlayer(*player);
			if(team)
				world.setRetailTeam(a->ref(), *team);
			if(sp) {
				if(*player == 1)
					sp->adoptMissionPC(a->ref());
				else
					sp->releaseMissionPC(a->ref());
			}
			changed = true;
		}
	} else {
		return false;
	}
	if(changed)
		m_team_ops.push_back(op);
	return changed;
}

void TriggerVM::loadForMap(ZStr map_name) {
	m_triggers.clear();
	m_vars.clear();
	m_timers.clear();
	m_object_states.clear();
	m_speech_bindings.clear();
	m_speeches_fired.clear();
	m_completed_objectives.clear();
	m_debrief_lines.clear();
	m_waypoints.clear();
	m_ai_move_states.clear();
	m_team_ops.clear();
	m_breakable_states.clear();
	m_light_states.clear();
	m_broken_switches.clear();
	m_pending_movie.clear();
	m_ui_requests.clear();
	m_leader_failure_started = false;
	// before_first_tick (0x67a500): failure%02d with rand() % 4 + 1
	m_failure_key = stdFormat("failure%02d", std::rand() % 4 + 1);
	m_fired_count = 0;
	m_clock = 0.0;
	m_minimap_jammed = false;

	if(!map_name || map_name[0] == '\0')
		return;
	if(Str(map_name).endsWith(".mod"))
		return;

	auto &res_mgr = ResManager::instance();
	auto full_path = format("%maps/%", res_mgr.dataPath(), map_name);
	std::error_code ec;
	if(!std::filesystem::exists(full_path, ec))
		return;

	auto xml_data = res_mgr.getOther(format("maps/%", map_name));
	if(xml_data.empty())
		return;

	auto ex_doc = XmlDocument::make(xml_data);
	if(!ex_doc)
		return;

	m_tagged_item_protos.clear();
	m_tagged_instances = false;
	auto loadWaypointsFromDoc = [&](const XmlDocument &doc) {
		if(auto states = doc.child("object_states"))
			for(auto node = states.child("object"); node; node = node.sibling("object"))
				if(string tag(node.tryAttrib("tag", "")); !tag.empty() && !m_object_states.count(tag))
					m_object_states[tag] = node.tryAttrib<int>("state", 1);
		if(auto tagged = doc.child("tagged_items"); tagged && tagged.tryAttrib<int>("instances", 0))
			m_tagged_instances = true;
		if(auto tagged = doc.child("tagged_items"))
			for(auto node = tagged.child("item"); node; node = node.sibling("item"))
				if(auto type = maybeFromString<ProtoId>(node.tryAttrib("proto_type", "")))
					if(ProtoIndex pid = findProto(node.tryAttrib("proto_id", ""), *type);
					   pid.isValid())
						m_tagged_item_protos.push_back(pid);
		if(auto wp_root = doc.child("waypoints")) {
			for(auto wp_node = wp_root.child("waypoint"); wp_node;
				wp_node = wp_node.sibling("waypoint")) {
				MapWaypoint wp;
				wp.tag = string(wp_node.tryAttrib("tag", ""));
				wp.pos = wp_node.tryAttrib<float3>("pos", float3(0.0f, 0.0f, 0.0f));
				wp.index = wp_node.tryAttrib<int>("index", 0);
				// "-1" or empty: no successor
				for(auto &part : splitChar(string(wp_node.tryAttrib("next", "")), ','))
					if(!part.empty() && std::atoi(part.c_str()) >= 0)
						wp.next.push_back(std::atoi(part.c_str()));
				wp.pause = wp_node.tryAttrib<float>("pause", 0.0f);
				wp.action = string(wp_node.tryAttrib("action", ""));
				wp.repeat = wp_node.tryAttrib<int>("repeat", 0) != 0;
				wp.use_dir = wp_node.tryAttrib<int>("use_dir", 0) != 0;
				wp.angle = wp_node.tryAttrib<float>("angle", 0.0f);
				m_waypoints.push_back(std::move(wp));
			}
		}
		for(auto wp_node = doc.child("waypoint"); wp_node;
			wp_node = wp_node.sibling("waypoint")) {
			MapWaypoint wp;
			wp.tag = string(wp_node.tryAttrib("tag", ""));
			wp.pos = wp_node.tryAttrib<float3>("pos", float3(0.0f, 0.0f, 0.0f));
			m_waypoints.push_back(std::move(wp));
		}
	};
	loadWaypointsFromDoc(*ex_doc);

	auto script_node = ex_doc->child("trigger_script");
	XmlDocument sp_doc_holder;
	if(!script_node && Str(map_name).endsWith(".xml")) {
		string mstr(map_name);
		string sp_rel = format("maps/%.sp.xml", mstr.substr(0, mstr.size() - 4));
		string sp_full = format("%%", res_mgr.dataPath(), sp_rel);
		if(std::filesystem::exists(sp_full, ec)) {
			auto sp_data = res_mgr.getOther(sp_rel);
			if(!sp_data.empty()) {
				if(auto ex_sp = XmlDocument::make(sp_data)) {
					sp_doc_holder = std::move(*ex_sp);
					loadWaypointsFromDoc(sp_doc_holder);
					script_node = sp_doc_holder.child("trigger_script");
				}
			}
		}
	}
	if(!script_node)
		return;

	for(auto tr_node = script_node.child("tr"); tr_node; tr_node = tr_node.sibling("tr")) {
		TriggerRule rule;
		rule.name = string(tr_node.tryAttrib("name", ""));
		rule.repeatable = (tr_node.tryAttrib<int>("rep", 0) != 0);
		rule.interval = tr_node.tryAttrib<float>("iv", 1.0f);

		for(auto op_node = tr_node.child("op"); op_node; op_node = op_node.sibling("op")) {
			TriggerOp op;
			string kind = string(op_node.tryAttrib("kind", ""));
			bool explicit_action = ciEquals(kind, "act") || ciEquals(kind, "action");
			op.name = string(op_node.tryAttrib("name", ""));
			string op_lo = toLower(op.name);
			bool is_known_cond =
				(op_lo == "object script state" || op_lo == "can see" ||
				 op_lo == "skill use occured" || op_lo == "skill use occurred" ||
				 op_lo == "quantity - player kills" || op_lo == "difficulty" ||
				 op_lo == "combat mode" || op_lo == "skill check" || op_lo == "team alignment" ||
				 op_lo == "unit stat" || op_lo == "check stat" || op_lo == "check unit stat" ||
				 op_lo == "actor stat" || op_lo == "stat check" || op_lo == "unit has item" ||
				 op_lo == "actor has item" || op_lo == "unit health percent" ||
				 op_lo == "check health percent");
			op.is_condition = ciEquals(kind, "cond") || (!explicit_action && is_known_cond);
			if(op_lo == "gui open") // retail condition; older converted maps list it as an action
				op.is_condition = true;
			op.p1 = string(op_node.tryAttrib("p1", ""));
			op.p2 = string(op_node.tryAttrib("p2", ""));
			op.p3 = string(op_node.tryAttrib("p3", ""));
			op.p4 = string(op_node.tryAttrib("p4", ""));
			// "Object State" (0x683211) defaults to 1: the ESH omits it when on
			bool state_op = op_lo == "object script state" || op_lo == "set object script state" ||
							op_lo == "check object script state";
			// "Player Priority - Kill Unit / Kill Player": "With Urgency (0-10)" defaults to 5
			// (0x67ebb1 / 0x67e7ad); the ESH omits it then (MissionZ14 NukaGuy's Kill Player)
			bool urgency_op = op_lo == "player priority - kill unit" ||
							  op_lo == "player priority - kill player";
			op.v = op_node.tryAttrib<int>("v", state_op ? 1 : urgency_op ? 5 : 0);
			op.v2 = op_node.tryAttrib<int>("v2", 0);
			op.cmp_op = string(op_node.tryAttrib("op", ""));
			op.negate = (op_node.tryAttrib<int>("negate", 0) != 0);
			op.is_or = ciEquals(string(op_node.tryAttrib("logic", "")), "or");
			op.campaign = (op_node.tryAttrib<int>("campaign", 0) != 0);
			op.loc = string(op_node.tryAttrib("loc", ""));
			op.outside = op_node.tryAttrib<int>("outside", 0) != 0;
			op.blocking = op_node.tryAttrib<int>("blk", 0) != 0;
			if(op.name.empty())
				continue;
			// 0x679520: these conditions clear the poll bit (+0x26 & 1)
			if(op.is_condition && (op_lo == "speech occured" || op_lo == "speech occurred" ||
								   op_lo == "skill use occured" || op_lo == "skill use occurred" ||
								   op_lo == "right click on tab"))
				rule.event_driven = true;
			if(op.is_condition)
				rule.conditions.push_back(std::move(op));
			else
				rule.actions.push_back(std::move(op));
		}

		if(!rule.conditions.empty() || !rule.actions.empty())
			m_triggers.push_back(std::move(rule));
	}
}

void TriggerVM::tick(double dt, World &world, SinglePlayerMode &sp) {
	if(dt <= 0.0)
		return;
	recordBreakables(world);
	if(dt > 1.0)
		dt = 1.0;

	if(m_triggers.empty())
		return;

	// Advance internal script timers
	for(auto &kv : m_timers) {
		TriggerTimer &tm = kv.second;
		if(!tm.active || tm.paused)
			continue;
		if(tm.descending) {
			tm.remaining -= dt;
			if(tm.remaining <= 0.0) {
				tm.remaining = 0.0;
				tm.active = false;
				tm.expired = true;
			}
		} else {
			tm.remaining += dt;
		}
	}

	// Retail TriggerManager::Think (0x67a180) runs Trigger::Think (0x679050) on each trigger in
	// list order (the .mis order, push_back 0x67a800). A trigger's conditions are checked when
	// next_check < now (then next_check = now + interval); all are ANDed and an empty list is
	// false (0x679c50). Once they hold, its actions start in the same pass, before the next
	// trigger is checked, so a later trigger already sees their effects. A blocking action that
	// is not done (Wait) stops the run; it resumes on a later tick. The fire count goes up when
	// every action is done; a non-repeatable trigger is then removed, a repeatable one reset
	// (0x6791d0) and checked again at its next_check.
	m_clock += dt;
	for(auto &rule : m_triggers) {
		if(!rule.enabled)
			continue;
		if(rule.fired && !rule.repeatable)
			continue;
		if(!rule.executing) {
			// Event triggers are checked on every tick here: FreeFT keeps their events as
			// flags instead of dispatching them (retail 0x67a760)
			if(!rule.event_driven) {
				if(!(rule.next_check < m_clock))
					continue;
				rule.next_check = m_clock + rule.interval;
			}
			if(rule.conditions.empty())
				continue;
			bool all_ok = true;
			for(const auto &cond : rule.conditions) {
				if(cond.is_or) {
					if(!all_ok)
						all_ok = evalCondition(cond, world, sp);
				} else if(all_ok)
					all_ok = evalCondition(cond, world, sp);
			}
			if(!all_ok)
				continue;
			rule.executing = true;
			rule.action_pc = 0;
			rule.wait_remaining = 0.0;
			rule.pending_wait_end = 0.0;
			m_fired_count++;
			static const bool trace = getenv("FREEFT_TRIGGER_TRACE") != nullptr;
			if(trace)
				printf("[trigger] %s\n", rule.name.c_str());
		}
		if(!runRuleActions(rule, world, sp))
			continue;
		rule.executing = false;
		rule.action_pc = 0;
		// A repeatable trigger is reset (0x6791d0) and checked again at its next_check
		rule.fired = true;
	}
}

bool TriggerVM::actionsHeld() const {
	// Trigger::Think checks after each action: game paused (world+0x319), the speech window
	// (WGameMain 0x8bc384 +0x136) or the message window (0x8bc494) holds the remaining actions.
	// FreeFT: a movie, message window or speech window requested by an action that the front
	// end has not taken yet (once open, the front end pauses the world, as retail's 0x4fc800).
	return !m_pending_movie.empty() || !m_ui_requests.empty();
}

bool TriggerVM::runRuleActions(TriggerRule &rule, World &world, SinglePlayerMode &sp) {
	// A blocking Wait in progress: Wait's Update (0x67fc10) is done once now > its end time
	if(rule.wait_remaining > 0.0) {
		if(rule.wait_remaining > m_clock)
			return false;
		rule.wait_remaining = 0.0;
	}
	while(rule.action_pc < (int)rule.actions.size()) {
		if(actionsHeld() || sp.isDebriefPending())
			return false;
		const TriggerOp &op = rule.actions[rule.action_pc++];
		if(ciEquals(op.name, "Wait")) {
			// Wait Start (0x67fbe0): end = now + seconds
			double end = m_clock + (op.v > 0 ? double(op.v) : 1.0);
			if(op.blocking) {
				rule.wait_remaining = end;
				return false;
			}
			rule.pending_wait_end = max(rule.pending_wait_end, end);
			continue;
		}
		execAction(op, world, sp);
	}
	if(actionsHeld() || sp.isDebriefPending())
		return false;
	return rule.pending_wait_end <= m_clock;
}

bool TriggerVM::evalCondition(const TriggerOp &op, World &world, SinglePlayerMode &sp) const {
	bool res = evalConditionRaw(op, world, sp);
	return op.negate ? !res : res;
}

bool TriggerVM::evalConditionRaw(const TriggerOp &op, World &world, SinglePlayerMode &sp) const {
	string lo = toLower(op.name);

	if(lo == "always" || lo == "true")
		return true;
	if(lo == "never" || lo == "false")
		return false;

	if(lo == "gui open") {
		// Gui: Loot / Char / Inv (empty: no interface open); Other Unit: loot target
		const string &open = sp.openGui();
		if(op.p1.empty())
			return open.empty();
		if(!ciEquals(open, op.p1))
			return false;
		const string &other = sp.openGuiOther();
		return op.p2.empty() || (!other.empty() && (ciContains(other, op.p2) || ciContains(op.p2, other)));
	}

	if(lo == "variable" || lo == "mission variable" || lo == "campaign variable" ||
	   lo == "global variable") {
		int cur = 0;
		auto it = m_vars.find(op.p1);
		bool found = (it != m_vars.end()) || sp.hasGlobalVar(op.p1);
		if(it != m_vars.end())
			cur = it->second;
		else
			cur = sp.scriptVar(op.p1, 0);

		if(!op.cmp_op.empty())
			return compareValue(cur, op, op.p2);
		string p2_lo = toLower(op.p2);
		if(p2_lo == "t" || p2_lo == "true" || p2_lo == "yes" || p2_lo == "on")
			return cur != 0;
		if(p2_lo == "f" || p2_lo == "false" || p2_lo == "no" || p2_lo == "off")
			return cur == 0;
		if(!p2_lo.empty() && p2_lo != "=" && p2_lo != "==" && p2_lo != "!=" && p2_lo != "<>" &&
		   p2_lo != ">" && p2_lo != ">=" && p2_lo != "<" && p2_lo != "<=" &&
		   p2_lo != "range" && p2_lo != "between" &&
		   p2_lo.find("equal") == string::npos && p2_lo.find("greater") == string::npos &&
		   p2_lo.find("less") == string::npos && p2_lo.find("at least") == string::npos &&
		   p2_lo.find("at most") == string::npos) {
			// Literal non-operator string value: require var to be set and non-zero (or matching int)
			char *end = nullptr;
			long expected = std::strtol(op.p2.c_str(), &end, 10);
			if(end && end != op.p2.c_str() && *end == '\0')
				return cur == (int)expected;
			return found && cur != 0;
		}
		return compareValue(cur, op, op.p2);
	}

	if(lo == "quantity - player") {
		string metric, cmp;
		splitMetricCmp(op.p2, metric, cmp);
		if(metric == "reputation") {
			// mission26 "Good Player" tests Reputation > 0; its "Bad Player" twin has no
			// comparator and is taken as the complement (<= 0).
			// Retail 0x4e1d19: the player quantity is the sum of the unit quantity (0x577900,
			// Reputation = unit+0xfed, no location test) over the player's units. Rep is per
			// actor, so this is the main character's Rep plus the recruits' (0).
			int rep = 0;
			for(int i = 0; i < sp.pcCount(); i++)
				if(const PlayableCharacter *p = sp.pcAt(i))
					if(const SoldierRPG *rpg = sp.soldierRPGForEntity(p->entityRef()))
						rep += sp.soldierReputation(*rpg);
			if(op.cmp_op.empty())
				return rep <= op.v;
			return compareValue(rep, op, cmp);
		}
		if(isHumanPlayerRef(op.p1)) {
			int alive_pcs = 0;
			int dead_pcs = 0;
			for(int i = 0; i < sp.pcCount(); i++) {
				const PlayableCharacter *p = sp.pcAt(i);
				if(!p)
					continue;
				const Actor *a = world.refEntity<Actor>(p->entityRef());
				if(!a || a->isDead())
					dead_pcs++;
				else if(actorInLocation(world, a, op.loc))
					alive_pcs++;
			}
			int val = (metric == "deaths") ? dead_pcs : alive_pcs;
			if(metric == "itemstagged") {
				val = 0;
				for(int i = 0; i < sp.pcCount(); i++)
					if(const PlayableCharacter *p = sp.pcAt(i))
						if(const Actor *a = world.refEntity<Actor>(p->entityRef());
						   a && !a->isDead())
							val += countTaggedItems(a);
			}
			return compareValue(val, op, cmp);
		}
		int alive_matched = 0;
		int dead_matched = 0;
		int total_matched = 0;
		int tagged = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a || !actorMatchesTag(a, op.p1))
				continue;
			total_matched++;
			if(a->isDead())
				dead_matched++;
			else if(actorInLocation(world, a, op.loc)) {
				alive_matched++;
				tagged += countTaggedItems(a);
			}
		}
		if(total_matched == 0)
			return false;
		int val = (metric == "deaths") ? dead_matched : metric == "itemstagged" ? tagged : alive_matched;
		return compareValue(val, op, cmp);
	}

	if(lo == "quantity - player kills") {
		string metric, cmp;
		splitMetricCmp(op.p2, metric, cmp);
		int dead_hostiles = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(a && a->isDead() && hostileToSquad(world, a->factionId()))
				dead_hostiles++;
		}
		int sp_kills = std::max(0, sp.initialEnemies() - sp.livingEnemies());
		int kills = std::max(dead_hostiles, sp_kills);
		return compareValue(kills, op, cmp);
	}

	if(lo == "quantity - team") {
		string metric, cmp;
		splitMetricCmp(op.p2, metric, cmp);
		int target_faction = parseFactionSpec(op.p1, 2);
		int alive_count = 0;
		int dead_count = 0;
		int tagged_count = 0;
		// Converted retail maps: count the units of the named retail team (the squad's PCs
		// belong to the squad's team).
		Maybe<int> retail_team =
			world.factions().isValid() ? world.factions().findTeam(op.p1) : Maybe<int>();
		if(!retail_team)
			if(auto idx = parseIndexedRef(op.p1, "team_"); idx && world.factions().isValid())
				retail_team = idx;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a)
				continue;
			if(retail_team) {
				bool is_pc = a->retailTeam() < 0 && sp.isValidIndex(sp.findPC(a->ref()));
				int team = a->retailTeam() >= 0 ? a->retailTeam() :
						   is_pc				 ? world.factions().squadTeam() :
						   a->factionId() != 0	 ? world.factions().teamOf(a->factionId()).orElse(-1) :
												   -1;
				if(team != *retail_team)
					continue;
				if(a->isDead())
					dead_count++;
				else if(actorInLocation(world, a, op.loc)) {
					alive_count++;
					tagged_count += countTaggedItems(a);
				}
				continue;
			}
			if(!factionMatches(world, target_faction, a->factionId()))
				continue;
			if(a->isDead())
				dead_count++;
			else {
				alive_count++;
				tagged_count += countTaggedItems(a);
			}
		}
		int val = (metric == "deaths")		? dead_count :
				  (metric == "itemstagged") ? tagged_count :
											  alive_count;
		return compareValue(val, op, cmp);
	}

	if(lo == "quantity - unit" || lo == "quantity - entity" || lo == "quantity - mission") {
		if(op.p1.empty() && op.p2.empty() && op.v == 0)
			return false;
		string metric, cmp;
		splitMetricCmp(op.p2, metric, cmp);
		int alive_count = 0;
		int dead_count = 0;
		int tagged_count = 0;
		int total_matched = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a)
				continue;
			bool match =
				op.p1.empty() ? hostileToSquad(world, a->factionId()) : actorMatchesTag(a, op.p1);
			if(!match)
				continue;
			total_matched++;
			if(a->isDead()) {
				dead_count++;
			} else if(actorInLocation(world, a, op.loc)) {
				alive_count++;
				tagged_count += countTaggedItems(a);
				if(metric == "hitpoints" && compareValue(a->hitPoints(), op, cmp))
					return true;
			}
		}
		// The squad's vehicle, named by its retail unit tag (kept in its vehicle_zone's
		// target_map by the converter): mission04 "Vehicle", mission09 "v_APC", mission24 "Nuke"
		if(!op.p1.empty() && total_matched == 0)
			for(int n = 0; n < world.entityCount(); n++) {
				const Trigger *vz = world.refEntity<Trigger>(n);
				if(!vz || vz->classId() != TriggerClassId::vehicle_zone || vz->targetMap().empty() ||
				   !ciEquals(vz->targetMap(), op.p1))
					continue;
				total_matched++;
				const auto &veh = sp.vehicleState();
				bool ours = vz->ref() == sp.parkedVehicleZone();
				if(ours && veh.hp <= 0) {
					dead_count++;
					continue;
				}
				FBox box = vz->boundingBox();
				if(ours && veh.active)
					box = FBox(veh.pos - float3(3, 0, 3), veh.pos + float3(3, 4, 3));
				const Trigger *zone = op.loc.empty() ? nullptr : findZoneTrigger(world, op.loc);
				if(!zone || overlaps(box, zone->boundingBox()))
					alive_count++;
			}
		bool hp_match = false;
		total_matched += forEachBreakable(world, op.p1, [&](const Breakable &b) {
			if(b.isDead())
				dead_count++;
			else if(actorInLocation(world, &b, op.loc)) {
				alive_count++;
				hp_match |= metric == "hitpoints" && compareValue(b.hitPoints(), op, cmp);
			}
		});
		if(metric == "hitpoints")
			return hp_match;
		if(!op.p1.empty() && total_matched == 0)
			return false;
		int val = (metric == "deaths")		? dead_count :
				  (metric == "itemstagged") ? tagged_count :
											  alive_count;
		return compareValue(val, op, cmp);
	}

	if(lo == "quantity - vehicle") {
		int count = sp.vehicleState().active ? 1 : 0;
		if(count == 0) {
			for(int n = 0; n < world.entityCount(); n++) {
				const Trigger *tr = world.refEntity<Trigger>(n);
				if(tr && tr->classId() == TriggerClassId::vehicle_zone && tr->isActive())
					count++;
			}
		}
		return compareValue(count, op, op.p2);
	}

	if(lo == "quantity - inventory" || lo == "item in inventory" || lo == "has item" ||
	   lo == "unit has item" || lo == "actor has item") {
		if(op.p1.empty())
			return false;

		bool actor_targeted = (lo == "unit has item" || lo == "actor has item") ||
							  (!op.p2.empty() && !isComparisonToken(op.p2));
		string item_spec = actor_targeted ? (!op.p2.empty() ? op.p2 : op.p1) : op.p1;
		string cmp_fallback = actor_targeted ? op.p3 : op.p2;
		if(cmp_fallback.empty())
			cmp_fallback = ">=";

		ProtoIndex resolved_pid = resolveRetailItemProto(item_spec);
		int total = 0;
		if(actor_targeted && !op.p2.empty() && !isHumanPlayerRef(op.p1)) {
			auto actors = collectActorsForSpec(world, sp, op.p1, false);
			for(const Actor *a : actors)
				total += countMatchingItems(a, item_spec, resolved_pid);
		} else {
			for(int i = 0; i < sp.pcCount(); i++) {
				const PlayableCharacter *p = sp.pcAt(i);
				if(!p)
					continue;
				const Actor *a = world.refEntity<Actor>(p->entityRef());
				if(!a || a->isDead())
					continue;
				total += countMatchingItems(a, item_spec, resolved_pid);
			}
		}
		if(!op.cmp_op.empty())
			return compareValue(total, op, cmp_fallback);
		return compareInt(total, op.v > 0 ? op.v : 1, cmp_fallback);
	}

	if(lo == "unit in zone" || lo == "player in zone" || lo == "team in zone" ||
	   lo == "entity in zone" || lo == "vehicle in zone") {
		const Trigger *zone = findZoneTrigger(world, op.p2.empty() ? op.p1 : op.p2);
		if(!zone)
			zone = findZoneTrigger(world, op.p1);
		if(!zone || !zone->isActive())
			return false;
		FBox zbox = zone->boundingBox();

		if(lo == "player in zone" || lo == "vehicle in zone" || op.p2.empty()) {
			for(int i = 0; i < sp.pcCount(); i++) {
				const PlayableCharacter *p = sp.pcAt(i);
				if(!p)
					continue;
				const Actor *a = world.refEntity<Actor>(p->entityRef());
				if(a && !a->isDead() && overlaps(a->boundingBox(), zbox))
					return true;
			}
			return false;
		}

		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(actorMatchesTag(a, op.p1) && overlaps(a->boundingBox(), zbox))
				return true;
		}
		return false;
	}

	if(lo == "all alive at exit grid") {
		vector<FBox> exit_boxes;
		for(int n = 0; n < world.entityCount(); n++) {
			const Trigger *tr = world.refEntity<Trigger>(n);
			if(tr && tr->classId() == TriggerClassId::exit_zone && tr->isActive())
				exit_boxes.push_back(tr->boundingBox());
		}
		if(exit_boxes.empty())
			return false;

		int living_pcs = 0;
		for(int i = 0; i < sp.pcCount(); i++) {
			const PlayableCharacter *p = sp.pcAt(i);
			if(!p)
				continue;
			const Actor *a = world.refEntity<Actor>(p->entityRef());
			if(!a || a->isDead())
				continue;
			living_pcs++;
			bool in_any_exit = false;
			FBox abox = a->boundingBox();
			for(const auto &ebox : exit_boxes) {
				if(overlaps(abox, ebox)) {
					in_any_exit = true;
					break;
				}
			}
			if(!in_any_exit)
				return false;
		}
		return living_pcs > 0;
	}

	if(lo == "speech occured" || lo == "speech occurred") {
		if(op.p1.empty())
			return !m_speeches_fired.empty();
		for(const auto &s : m_speeches_fired) {
			if(ciEquals(s, op.p1) || ciContains(s, op.p1))
				return true;
		}
		return false;
	}

	if(lo == "check object script state" || lo == "object script state" || lo == "switch state" ||
	   lo == "check switch") {
		if(op.p1.empty())
			return false;
		// StateBreakable (mission22 PowerPlant / Turbine1..2): its own on / off state
		Maybe<int> state;
		forEachBreakable(world, op.p1, [&](Breakable &b) {
			if(b.isStateBreakable() && !b.isDead() && !state)
				state = b.scriptState();
		});
		if(state)
			return compareValue(*state, op, op.p2);
		auto it = m_object_states.find(op.p1);
		if(it == m_object_states.end())
			return false;
		return compareValue(it->second, op, op.p2);
	}

	if(lo == "timer" || lo == "check timer" || lo == "timer expired") {
		if(!op.p1.empty()) {
			auto it = m_timers.find(op.p1);
			if(it == m_timers.end())
				return false;
			if(it->second.expired)
				return true;
			return it->second.descending ? (it->second.remaining <= double(op.v)) :
										   (it->second.remaining >= double(op.v));
		}
		double mt = sp.missionTimer();
		return mt >= 0.0 && mt <= double(op.v);
	}

	if(lo == "player move state") {
		const PlayableCharacter *p = sp.pcAt(sp.activePCIndex());
		if(!p)
			return false;
		const Actor *a = world.refEntity<Actor>(p->entityRef());
		if(!a || a->isDead())
			return false;
		const SoldierRPG *rpg = sp.activeSoldierRPG();
		string state = toLower(op.p1);
		if(state.find("sneak") != string::npos)
			return rpg ? rpg->sneaking : (a->stance() == Stance::crouch);
		if(state.find("crouch") != string::npos)
			return a->stance() == Stance::crouch;
		if(state.find("prone") != string::npos)
			return a->stance() == Stance::prone;
		if(state.find("stand") != string::npos)
			return a->stance() == Stance::stand;
		if(state.find("run") != string::npos)
			return a->action() == Action::run;
		if(state.find("walk") != string::npos)
			return a->action() == Action::walk;
		if(state.find("idle") != string::npos)
			return a->action() == Action::idle;
		return false;
	}

	if(lo == "door state" || lo == "is door open") {
		bool want_open = (op.v != 0);
		if(!op.p1.empty()) {
			bool found_tagged = false;
			for(int n = 0; n < world.entityCount(); n++) {
				const Door *door = world.refEntity<Door>(n);
				if(door && !door->tag().empty() && ciEquals(door->tag(), op.p1)) {
					found_tagged = true;
					if(door->isOpened() == want_open)
						return true;
				}
			}
			if(found_tagged)
				return false;
		}
		for(int n = 0; n < world.entityCount(); n++) {
			const Door *door = world.refEntity<Door>(n);
			if(door && door->isOpened() == want_open)
				return true;
		}
		return false;
	}

	if(lo == "health" || lo == "unit health" || lo == "check health" ||
	   lo == "unit health percent" || lo == "check health percent") {
		string metric, cmp;
		splitMetricCmp(op.p2, metric, cmp);
		if(cmp.empty())
			cmp = "<=";
		bool force_raw = (metric == "raw" || metric == "hp" || op.v > 100);
		auto actors = collectActorsForSpec(world, sp, op.p1, false);
		for(const Actor *a : actors) {
			int val = a->hitPoints();
			if(!force_raw) {
				float max_hp = a->proto().actor.isValid() ? max(1.0f, a->proto().actor->hit_points) : 100.0f;
				val = clamp(int(std::round(100.0f * float(a->hitPoints()) / max_hp)), 0, 100);
			}
			if(compareValue(val, op, cmp))
				return true;
		}
		return false;
	}

	if(lo == "unit stat" || lo == "check stat" || lo == "check unit stat" || lo == "actor stat" ||
	   lo == "stat check") {
		string target_spec;
		string stat_name;
		string cmp_fallback;
		if(!op.p2.empty() && !isComparisonToken(op.p2)) {
			target_spec = op.p1;
			splitMetricCmp(op.p2, stat_name, cmp_fallback);
			if(stat_name.empty()) {
				stat_name = op.p2;
				cmp_fallback = op.p3;
			}
		} else {
			target_spec = "player_1";
			stat_name = op.p1;
			cmp_fallback = op.p2;
		}
		if(stat_name.empty())
			return false;
		if(cmp_fallback.empty())
			cmp_fallback = ">=";

		auto actors = collectActorsForSpec(world, sp, target_spec, false);
		for(const Actor *a : actors) {
			int stat_val = 0;
			if(evalActorStat(a, sp, stat_name, stat_val) &&
			   compareValue(stat_val, op, cmp_fallback))
				return true;
		}
		return false;
	}

	if(lo == "unit alive" || lo == "is alive") {
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(a && !a->isDead() && actorMatchesTag(a, op.p1))
				return true;
		}
		return false;
	}

	if(lo == "unit dead" || lo == "is dead") {
		bool found_any = false;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(a && actorMatchesTag(a, op.p1)) {
				found_any = true;
				if(!a->isDead())
					return false;
			}
		}
		return found_any;
	}

	if(lo == "random" || lo == "chance") {
		int pct = op.v > 0 ? clamp(op.v, 1, 100) : 50;
		return (world.random() * 100.0f) < float(pct);
	}

	if(lo == "can see") {
		auto observers = collectActorsForSpec(world, sp, op.p1, true);
		if(observers.empty())
			return false;

		vector<Actor *> targets;
		if(!op.p2.empty()) {
			targets = collectActorsForSpec(world, sp, op.p2, true);
		} else if(isHumanPlayerRef(op.p1) && !op.p1.empty()) {
			targets = collectActorsForSpec(world, sp, "", true);
		} else {
			targets = collectActorsForSpec(world, sp, "player_1", false);
		}
		if(targets.empty())
			return false;

		for(Actor *obs : observers) {
			for(Actor *tgt : targets) {
				if(obs == tgt)
					continue;
				if(obs->canSee(tgt->ref(), false))
					return true;
			}
		}
		return false;
	}

	if(lo == "skill use occured" || lo == "skill use occurred") {
		if(op.p1.empty()) {
			for(const auto &kv : m_vars) {
				if(kv.first.size() > 6 && kv.first.compare(0, 6, "event_") == 0 && kv.second != 0)
					return true;
			}
			return false;
		}
		string key = "event_" + op.p1;
		auto it = m_vars.find(key);
		if(it != m_vars.end() && it->second != 0)
			return true;
		return sp.scriptVar(key, 0) != 0;
	}

	if(lo == "objective complete" || lo == "check objective") {
		if(op.p1.empty())
			return sp.remainingObjectives() == 0;
		return m_completed_objectives.find(op.p1) != m_completed_objectives.end();
	}

	if(lo == "difficulty" || lo == "check difficulty") {
		int cur_diff = int(SinglePlayerMode::campaignState().difficulty);
		string p1_lo = toLower(op.p1);
		int target = op.v;
		if(p1_lo == "easy" || p1_lo == "wimpy")
			target = 0;
		else if(p1_lo == "normal")
			target = 1;
		else if(p1_lo == "hard" || p1_lo == "tough")
			target = 2;
		else if(!p1_lo.empty()) {
			char *end = nullptr;
			long parsed = std::strtol(p1_lo.c_str(), &end, 10);
			if(end && end != p1_lo.c_str() && *end == '\0')
				target = (int)parsed;
		}
		if(!op.cmp_op.empty() && p1_lo.empty())
			return compareValue(cur_diff, op, op.p2);
		return compareInt(cur_diff, target, !op.cmp_op.empty() ? op.cmp_op : op.p2);
	}

	if(lo == "combat mode" || lo == "check combat mode") {
		CombatMode cur = sp.combatMode();
		string p1_lo = toLower(op.p1);
		if(p1_lo.find("real") != string::npos || p1_lo == "rt")
			return cur == CombatMode::real_time;
		if(p1_lo == "ctb" || p1_lo.find("continuous") != string::npos)
			return cur == CombatMode::ctb;
		if(p1_lo == "itb" || p1_lo.find("individual") != string::npos)
			return cur == CombatMode::itb;
		if(p1_lo == "stb" || p1_lo.find("squad") != string::npos ||
		   p1_lo.find("turn") != string::npos)
			return cur == CombatMode::turn_based || cur == CombatMode::itb;
		return compareValue(int(cur), op, op.p2);
	}

	if(lo == "skill check" || lo == "check skill") {
		string sk_lo = toLower(op.p1);
		int skill_idx = -1;
		for(int i = 0; i < SoldierRPG::skill_count; i++) {
			string sname = toLower(SoldierRPG::skillName(i));
			if(sk_lo == sname || (!sk_lo.empty() && sname.find(sk_lo) != string::npos)) {
				skill_idx = i;
				break;
			}
		}
		if(skill_idx == -1 && !sk_lo.empty()) {
			char *end = nullptr;
			long parsed = std::strtol(sk_lo.c_str(), &end, 10);
			if(end && end != sk_lo.c_str() && *end == '\0' && parsed >= 0 &&
			   parsed < SoldierRPG::skill_count)
				skill_idx = (int)parsed;
		}
		if(skill_idx < 0 || skill_idx >= SoldierRPG::skill_count)
			return false;

		int best_skill = 0;
		bool found_pc = false;
		for(int i = 0; i < sp.pcCount(); i++) {
			const PlayableCharacter *p = sp.pcAt(i);
			if(!p)
				continue;
			const Actor *a = world.refEntity<Actor>(p->entityRef());
			if(!a || a->isDead())
				continue;
			const SoldierRPG &rpg = sp.soldierRPG(p->character().name());
			best_skill = max(best_skill, rpg.skills[skill_idx]);
			found_pc = true;
		}
		if(!found_pc)
			return false;
		return compareValue(best_skill, op, op.p2.empty() ? ">=" : op.p2);
	}

	if(lo == "team alignment" || lo == "check team alignment" || lo == "team alignment matrix") {
		int expected_faction = parseFactionSpec(op.p2, op.v >= 0 ? op.v : 0);
		bool found_any = false;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(!op.p1.empty() && !actorMatchesTag(a, op.p1))
				continue;
			found_any = true;
			bool aligned = (expected_faction == 0) ? (a->factionId() == 0) :
													  hostileToSquad(world, a->factionId());
			if(aligned)
				return true;
		}
		if(!found_any && !op.p1.empty()) {
			int team_faction = parseFactionSpec(op.p1, 2);
			return (expected_faction == 0) ? (team_faction == 0) : (team_faction > 0);
		}
		return false;
	}

	return false;
}

void TriggerVM::execAction(const TriggerOp &op, World &world, SinglePlayerMode &sp) {
	string lo = toLower(op.name);

	if(lo == "set campaign variable" || lo == "set global variable") {
		if(!op.p1.empty()) {
			int val = op.v;
			string p2_lo = toLower(op.p2);
			if(p2_lo == "t" || p2_lo == "true" || p2_lo == "yes" || p2_lo == "on")
				val = 1;
			else if(p2_lo == "f" || p2_lo == "false" || p2_lo == "no" || p2_lo == "off")
				val = 0;
			m_vars[op.p1] = val;
			sp.setGlobalVar(op.p1, val);
		}
		return;
	}

	if(lo == "set variable" || lo == "set mission variable") {
		if(!op.p1.empty()) {
			int val = op.v;
			string p2_lo = toLower(op.p2);
			if(p2_lo == "t" || p2_lo == "true" || p2_lo == "yes" || p2_lo == "on")
				val = 1;
			else if(p2_lo == "f" || p2_lo == "false" || p2_lo == "no" || p2_lo == "off")
				val = 0;
			m_vars[op.p1] = val;
			if(op.campaign || isCampaignVariable(op.p1) || sp.hasGlobalVar(op.p1))
				sp.setGlobalVar(op.p1, val);
			else
				sp.setScriptVar(op.p1, val);
		}
		return;
	}

	if(lo == "modify variable" || lo == "add variable" || lo == "increment variable") {
		if(!op.p1.empty()) {
			int delta = (op.v != 0) ? op.v : 1;
			auto it = m_vars.find(op.p1);
			int cur = (it != m_vars.end()) ? it->second : sp.scriptVar(op.p1, 0);
			int nv = cur + delta;
			m_vars[op.p1] = nv;
			if(sp.hasGlobalVar(op.p1))
				sp.setGlobalVar(op.p1, nv);
			else
				sp.setScriptVar(op.p1, nv);
		}
		return;
	}

	if(lo == "display world text") {
		// 0x683920: the text is the locale key's string; the title is title_<key> if the
		// locale has it, else title_success / title_failure when the key holds "success" /
		// "fail" (lower case), else none. The key's mp3 plays as the voice.
		string key = !op.p1.empty() ? op.p1 : op.p2;
		if(!key.empty()) {
			UiRequest req;
			req.kind = UiRequest::world_text;
			req.text = key;
			string lo_key = toLower(key);
			if(const char *t = locale::get(("title_" + key).c_str(), ""); t && t[0])
				req.title = t;
			else if(lo_key.find("success") != string::npos)
				req.title = locale::get("title_success", "Success");
			else if(lo_key.find("fail") != string::npos)
				req.title = locale::get("title_failure", "Failure");
			m_ui_requests.push_back(std::move(req));
		}
		return;
	}

	if(lo == "force speech") {
		// 0x684e40 (single player only): the named speech node is said by the unit(s); a
		// talking-head node opens the speech window (0x4fb2b0), others float over the unit
		// (0x4fb020). The action itself is done at once (vfunc 0x44 = 0x684fd0 returns 1).
		string key = !op.p1.empty() ? op.p1 : op.p2;
		if(!key.empty()) {
			m_speeches_fired.insert(key);
			if(!op.p2.empty())
				m_speeches_fired.insert(op.p2);
			UiRequest req;
			req.kind = UiRequest::speech;
			req.unit = op.p2.empty() ? string() : op.p1;
			req.node = !op.p2.empty() ? op.p2 : op.p1;
			m_ui_requests.push_back(std::move(req));
		}
		return;
	}

	if(lo == "set random speech" || lo == "set click speech") {
		if(!op.p1.empty())
			m_speech_bindings[op.p1] = op.p2;
		return;
	}

	if(lo == "add experience" || lo == "add experience to player") {
		int xp = op.v > 0 ? op.v : 100;
		sp.awardXP(xp, op.p1.empty() ? "Mission event" : op.p1.c_str());
		return;
	}

	if(lo == "add objective") {
		string obj = !op.p1.empty() ? op.p1 : op.p2;
		if(!obj.empty()) {
			sp.addScriptObjective(obj);
			sp.pushToast("New Objective: " + obj);
		}
		return;
	}

	if(lo == "complete objective") {
		string obj = !op.p1.empty() ? op.p1 : op.p2;
		if(!obj.empty()) {
			m_completed_objectives.insert(obj);
			sp.completeScriptObjective(obj);
			sp.pushToast("Objective Complete: " + obj);
		}
		return;
	}

	if(lo == "set timer") {
		double secs = op.v > 0 ? double(op.v) : 60.0;
		string tname = op.p1.empty() ? string("MissionTimer") : op.p1;
		TriggerTimer &tm = m_timers[tname];
		tm.remaining = secs;
		tm.active = true;
		tm.paused = false;
		tm.expired = false;
		tm.descending = true;
		sp.setMissionTimer(secs);
		return;
	}

	if(lo == "show timer") {
		if(op.v == 0) {
			sp.setMissionTimer(-1.0);
			return;
		}
		auto it = m_timers.find(op.p1);
		if(it != m_timers.end() && it->second.remaining > 0.0)
			sp.setMissionTimer(it->second.remaining);
		return;
	}

	if(lo == "stop timer" || lo == "pause timer") {
		if(!op.p1.empty()) {
			auto it = m_timers.find(op.p1);
			if(it != m_timers.end()) {
				if(lo == "pause timer")
					it->second.paused = true;
				else
					it->second.active = false;
			}
		}
		sp.setMissionTimer(-1.0);
		return;
	}

	if(lo == "set object script state") {
		// Light entities with the tag: vfunc 0x7d4 = Light::setOn (0x59d430, +0x1d5)
		if(!op.p1.empty() && world.setRetailLightsOn(op.p1, op.v != 0) > 0)
			m_light_states[op.p1] = op.v != 0 ? 1 : 0;
		// The action calls the entity's script-state setter (vfunc 0x7d4, 0x6830d6). A plain
		// Switch (vtable 0x81ac64) inherits the empty base setter (0x50fd90), so its on flag
		// (+0x1a6, read by Object Script State through 0x5bb620) only changes when a unit uses
		// it. Retail bug M3, not fixed: mission25 "PRESERVE - Reset Terminals" (repeatable,
		// Always) never resets terminal_elevator / head_terminal. A working reset runs before
		// "VICTORY CONDITIONS" and "Head Terminal - Has Head" in the list order on the same
		// 1 s tick, clears the use before they see it and makes mission25 unwinnable.
		bool plain_switch = false;
		for(int n = 0; n < world.entityCount() && !op.p1.empty(); n++)
			if(const Trigger *tr = world.refEntity<Trigger>(n);
			   tr && tr->classId() == TriggerClassId::switch_zone && ciEquals(tr->tag(), op.p1) &&
			   tr->targetMap() == "Switch")
				plain_switch = true;
		if(plain_switch)
			return;
		if(!op.p1.empty()) {
			m_object_states[op.p1] = op.v;
			forEachBreakable(world, op.p1, [&](Breakable &b) {
				if(b.isStateBreakable())
					b.setScriptState(op.v != 0 ? 1 : 0);
			});
			for(int n = 0; n < world.entityCount(); n++) {
				Trigger *tr = world.refEntity<Trigger>(n);
				// A switch's state is its script state; the switch itself stays usable
				if(tr && !tr->tag().empty() && tr->classId() != TriggerClassId::switch_zone &&
				   ciEquals(tr->tag(), op.p1))
					tr->setActive(op.v != 0);
			}
		}
		return;
	}

	if(lo == "lock/unlock door" || lo == "open/close door" || lo == "unlock door" ||
	   lo == "lock door") {
		bool want_open = (lo == "unlock door") || (lo != "lock door" && op.v != 0);
		bool is_lock_op = (lo == "lock/unlock door" || lo == "unlock door" || lo == "lock door");
		Actor *leader = nullptr;
		if(PlayableCharacter *p = sp.pcAt(sp.activePCIndex()))
			leader = world.refEntity<Actor>(p->entityRef());

		int changed = 0;
		if(!op.p1.empty()) {
			bool matched_tagged = false;
			for(int n = 0; n < world.entityCount(); n++) {
				Door *door = world.refEntity<Door>(n);
				if(!door || door->tag().empty())
					continue;
				if(ciEquals(door->tag(), op.p1)) {
					matched_tagged = true;
					if(is_lock_op)
						door->setLocked(!want_open);
					if(door->isOpened() != want_open)
						door->interact(leader);
					changed++;
				}
			}
			if(matched_tagged) {
				if(changed > 0)
					sp.pushToast(want_open ? "Door unlocked!" : "Door locked!");
				return;
			}
		}

		bool has_anchor = false;
		float3 anchor_pos(0.0f, 0.0f, 0.0f);
		if(!op.p1.empty()) {
			if(const Trigger *near_zone = findZoneTrigger(world, op.p1)) {
				has_anchor = true;
				anchor_pos = near_zone->boundingBox().center();
			} else {
				for(int n = 0; n < world.entityCount(); n++) {
					const Actor *a = world.refEntity<Actor>(n);
					if(a && actorMatchesTag(a, op.p1)) {
						has_anchor = true;
						anchor_pos = a->pos();
						break;
					}
				}
			}
			if(!has_anchor)
				return;
		}
		for(int n = 0; n < world.entityCount(); n++) {
			Door *door = world.refEntity<Door>(n);
			if(!door)
				continue;
			if(has_anchor && distance(door->pos(), anchor_pos) > 40.0f)
				continue;
			if(is_lock_op)
				door->setLocked(!want_open);
			if(door->isOpened() != want_open) {
				door->interact(leader);
				changed++;
			} else if(is_lock_op) {
				changed++;
			}
		}
		if(changed > 0)
			sp.pushToast(want_open ? "Door unlocked!" : "Door locked!");
		return;
	}

	if(lo == "kill entity") {
		if(op.p1.empty())
			return;
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(actorMatchesTag(a, op.p1))
				a->onImpact(DamageType::laser, 9999.0f, float3(0.0f, 0.0f, 0.0f), a->ref());
		}
		forEachBreakable(world, op.p1, [&](Breakable &b) { b.kill(EntityRef()); });
		// A ScienceSwitch / PowerNode killed by its tag leaves its "default" / "off"
		// sequence: broken (0x5bb040)
		for(int n = 0; n < world.entityCount(); n++)
			if(const Trigger *tr = world.refEntity<Trigger>(n);
			   tr && tr->classId() == TriggerClassId::switch_zone &&
			   (tr->targetMap() == "ScienceSwitch" || tr->targetMap() == "PowerNode") &&
			   ciEquals(tr->tag(), op.p1))
				m_broken_switches.insert(tr->tag());
		return;
	}

	if(lo == "damage entity") {
		if(op.p1.empty())
			return;
		float dmg = float(op.v > 0 ? op.v : 25);
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(actorMatchesTag(a, op.p1))
				a->onImpact(DamageType::laser, dmg, float3(0.0f, 0.0f, 0.0f), a->ref());
		}
		forEachBreakable(world, op.p1, [&](Breakable &b) {
			b.onImpact(DamageType::laser, dmg, float3(), EntityRef());
		});
		return;
	}

	if(lo == "set team alignment matrix" || lo == "change team") {
		// Converted retail maps: real matrix / team semantics (catalogue §5g.2)
		if(world.factions().isValid()) {
			applyTeamOp(op, world);
			return;
		}
		// Legacy maps without a team table: faction flip
		int new_faction = parseFactionSpec(op.p2.empty() ? op.p1 : op.p2, op.v >= 0 ? op.v : 2);
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(op.p1.empty() || actorMatchesTag(a, op.p1))
				a->setFactionId(new_faction);
		}
		return;
	}

	if(lo == "toggle exit grids") {
		bool enable = (op.v != 0);
		for(int n = 0; n < world.entityCount(); n++) {
			Trigger *tr = world.refEntity<Trigger>(n);
			if(!tr || tr->classId() != TriggerClassId::exit_zone)
				continue;
			if(op.p1.empty() || ciEquals(tr->tag(), op.p1))
				tr->setActive(enable);
		}
		sp.pushToast(enable ? "Exit grid enabled!" : "Exit grid disabled!");
		return;
	}

	if(lo == "spawn" || lo == "spawn entity" || lo == "spawn unit" || lo == "enable" ||
	   lo == "enable entity") {
		// First check if op.p1 matches an inactive trigger to re-enable
		bool reenabled = false;
		if(!op.p1.empty()) {
			for(int n = 0; n < world.entityCount(); n++) {
				Trigger *tr = world.refEntity<Trigger>(n);
				if(tr && !tr->isActive() && !tr->tag().empty() &&
				   ciEquals(tr->tag(), op.p1)) {
					tr->setActive(true);
					reenabled = true;
				}
			}
		}
		if(reenabled && (lo == "enable" || lo == "enable entity"))
			return;

		const Proto *proto = resolveSpawnProto(op.p1);
		if(!proto)
			return;

		float3 anchor(float(world.tileMap().dimensions().x) * 0.5f, 0.0f,
					  float(world.tileMap().dimensions().y) * 0.5f);
		if(const Trigger *zone = findZoneTrigger(world, op.p2.empty() ? op.p1 : op.p2))
			anchor = zone->boundingBox().center();
		else if(PlayableCharacter *p = sp.pcAt(sp.activePCIndex())) {
			if(Actor *pc_actor = world.refEntity<Actor>(p->entityRef()))
				anchor = pc_actor->pos() + float3(24.0f, 0.0f, 24.0f);
		}

		ActorInventory inv;
		if(ProtoIndex w = findProto("ak47", ProtoId::weapon); w.isValid()) {
			int wid = inv.add(Item(w), 1);
			if(wid != -1)
				inv.equip(wid);
		}
		if(ProtoIndex am = findProto("762mm", ProtoId::ammo); am.isValid()) {
			int aid = inv.add(Item(am), 60);
			if(aid != -1)
				inv.equip(aid, 30);
		}

		PEntity ent(new Actor(*proto, inv));
		float3 spawn_pos;
		if(!findSpawnPositionNear(world, anchor, ent->bboxSize(), spawn_pos))
			return;

		ent->setPos(spawn_pos);
		EntityRef ref = world.addEntity(std::move(ent));
		if(Actor *spawned = world.refEntity<Actor>(ref)) {
			spawned->fixPosition();
			int faction = parseFactionSpec(op.p1 + " " + op.p2, 2);
			spawned->setFactionId(faction);
			if(!op.p1.empty())
				spawned->setTag(op.p1);
			if(isAiFaction(faction))
				spawned->attachAI<ActorBrain>(&world);
		}
		return;
	}

	if(lo == "disable" || lo == "disable entity" || lo == "disable trigger") {
		if(!op.p1.empty()) {
			for(int n = 0; n < world.entityCount(); n++) {
				Trigger *tr = world.refEntity<Trigger>(n);
				if(tr && !tr->tag().empty() &&
				   ciEquals(tr->tag(), op.p1))
					tr->setActive(false);
			}
			for(auto &rule : m_triggers) {
				if(ciEquals(rule.name, op.p1))
					rule.enabled = false;
			}
		}
		return;
	}

	if(lo == "enable trigger") {
		if(!op.p1.empty()) {
			for(auto &rule : m_triggers) {
				if(ciEquals(rule.name, op.p1))
					rule.enabled = true;
			}
		}
		return;
	}

	if(lo == "end mission") {
		// Exit to: World Map / Fail Screen / Death Screen / Win Screen (0x680b50: the screen
		// flags 0x8bddbd / 0x8bddbc / 0x8bddbe, shown by 0x63783d, then the main menu)
		string dest = toLower(op.p1 + " " + op.p2);
		if(dest.find("fail") != string::npos || dest.find("death") != string::npos) {
			sp.triggerMissionFailed(dest.find("death") != string::npos ? "death" : "fail");
		} else if(dest.find("win") != string::npos) {
			// mission26's VICTORY triggers play end_movie + end_A..D first, then this
			sp.triggerWinScreen();
		} else {
			string cur = world.mapName();
			const retail::Location *loc = retail::findLocationByMap(cur);
			bool encounter = toLower(cur).starts_with("missiony") ||
							 (loc && loc->kind == retail::LocationKind::special);
			if((loc && loc->is_bunker) || encounter)
				sp.requestWorldMap();
			else
				sp.triggerMissionComplete(SinglePlayerMode::nextCampaignMap(cur));
		}
		return;
	}

	if(lo == "mission complete") {
		// Marks MISSION_NAME_xx (or the bunker) complete; the map is left through the exit grid
		// or a following "End Mission".
		sp.markMissionComplete(op.p1);
		return;
	}

	if(lo == "open mission") {
		if(!op.p1.empty()) {
			m_vars["mission_open_" + op.p1] = 1;
			sp.setGlobalVar("mission_open_" + op.p1, 1);
			// Retail ActionOpenMission (vtable 0x82bbc8) -> 0x68a210 -> 0x6a7c30 only queues the
			// mission (campaign +0x101); it opens (Visited, location list, briefing) when the
			// squad next talks to the General (applyPendingOpenMissions, 0x477510 -> 0x6a7dd0)
			SinglePlayerMode::campaignState().pending_open_missions.push_back(op.p1);
		}
		return;
	}

	if(lo == "brain extraction") {
		// Retail: the extractor effect only; the trigger then sets Player_Gives_Brain /
		// General_Gives_Brain and the VICTORY triggers play end_A..end_D.
		sp.pushToast("Brain extraction in progress...");
		return;
	}

	if(lo == "zone of death") {
		// Retail: every unit inside the Location (or, with "Outside location", outside it; with no
		// Location, on the whole map: mission11 "Nuke is fired and everyone dies") dies with the
		// given Death Type (Melt: gas vent, nuke).
		const Trigger *zone = findZoneTrigger(world, op.loc);
		if(!op.loc.empty() && !zone)
			return;
		string death = toLower(op.p1);
		DamageType type = death == "melt"		 ? DamageType::plasma :
						  death == "electrify"	 ? DamageType::electric :
						  death == "fire"		 ? DamageType::fire :
						  death == "explode"	 ? DamageType::explosive :
						  death == "cut in half" ? DamageType::slashing :
												   DamageType::bludgeoning;
		vector<EntityRef> victims;
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			bool inside = !zone || overlaps(a->boundingBox(), zone->boundingBox());
			if(zone && op.outside ? !inside : inside)
				victims.push_back(a->ref());
		}
		for(auto ref : victims)
			if(Actor *a = world.refEntity<Actor>(ref))
				a->onImpact(type, 9999.0f, float3(0.0f, 0.0f, 0.0f), EntityRef());
		return;
	}

	if(lo == "modify recruitpool" || lo == "modify recruitpool list") {
		// Adds a recruitsPool tag (bos.cam): its recruits become available at the recruit master
		auto &cs = SinglePlayerMode::campaignState();
		if(!op.p1.empty() && !isComparisonToken(op.p1) && cs.recruit_pool_tags.insert(op.p1).second) {
			m_vars["recruit_unlock_" + op.p1] = 1;
			sp.setGlobalVar("recruit_unlock_" + op.p1, 1);
			if(!retail::recruitsForTags({op.p1}).empty())
				sp.pushToast("Brotherhood Recruit Pool updated.");
		}
		return;
	}

	if(lo == "modify quartermaster" || lo == "add items to quartermaster list") {
		// Adds a quarterMaster tag (campaign.txt): its items join (or with -1000 leave) the stock
		auto &cs = SinglePlayerMode::campaignState();
		if(!op.p1.empty() && !isComparisonToken(op.p1) && cs.quartermaster_tags.insert(op.p1).second) {
			m_vars["qm_unlock_" + op.p1] = 1;
			sp.setGlobalVar("qm_unlock_" + op.p1, 1);
			sp.pushToast("Quartermaster requisition list updated.");
		}
		return;
	}

	if(lo == "jam minimap") {
		m_minimap_jammed = true;
		sp.pushToast("Warning: Minimap signal jammed!");
		return;
	}

	if(lo == "unjam minimap") {
		m_minimap_jammed = false;
		sp.pushToast("Minimap signal restored.");
		return;
	}

	if(lo == "jam/unjam minimap") {
		m_minimap_jammed = (op.v != 0);
		sp.pushToast(m_minimap_jammed ? "Warning: Minimap signal jammed!" :
										"Minimap signal restored.");
		return;
	}

	if(lo == "modify karma" || lo == "modify reputation" || lo == "add reputation") {
		// Retail "Reputation Amount" (+-100 per use; titles on a +-1000 scale)
		int delta = op.v;
		if(delta == 0)
			return;
		SinglePlayerMode::campaignState().karma += delta;
		sp.pushToast("Reputation " + string(delta > 0 ? "+" : "") + std::to_string(delta));
		return;
	}

	if(lo == "play wav") {
		string snd = !op.p1.empty() ? op.p1 : op.p2;
		if(!snd.empty()) {
			string stem = toLower(std::filesystem::path(snd).stem().string());
			if(!stem.empty())
				audio::playSound(stem.c_str(), 1.0f);
		}
		return;
	}

	if(lo == "play bink movie") {
		string mv;
		if(ciContains(op.p1, ".bik"))
			mv = op.p1;
		else if(ciContains(op.p2, ".bik"))
			mv = op.p2;
		else
			mv = !op.p1.empty() ? op.p1 : op.p2;
		if(!mv.empty()) {
			m_vars["last_bink_movie"] = 1;
			m_pending_movie = mv;
			// mission26 ending movies end_A..end_D decide the campaign ending
			string lo_mv = toLower(mv);
			if(auto pos = lo_mv.find("end_"); pos != string::npos && pos + 4 < lo_mv.size()) {
				char c = lo_mv[pos + 4];
				if(c >= 'a' && c <= 'd')
					sp.setRetailEnding(char(c - 'a' + 'A'));
			}
		}
		return;
	}

	if(lo == "give item from npc to human") {
		string item_name = !op.p2.empty() ? op.p2 : op.p1;
		if(!item_name.empty()) {
			ProtoIndex pid = resolveRetailItemProto(item_name);
			if(!pid.isValid() && !op.p3.empty())
				pid = resolveRetailItemProto(op.p3);
			if(!pid.isValid() && !op.p1.empty() && item_name != op.p1)
				pid = resolveRetailItemProto(op.p1);
			if(pid.isValid()) {
				if(PlayableCharacter *p = sp.pcAt(sp.activePCIndex())) {
					if(Actor *pc = world.refEntity<Actor>(p->entityRef()))
						pc->giveItem(Item(pid), op.v > 0 ? op.v : 1);
				}
			}
			sp.pushToast("Received item: " + item_name);
		}
		return;
	}

	if(lo == "goto mission") {
		// mission24 -> MISSION_NAME_20 (mission25), mission25 -> MISSION_NAME_21 (mission26)
		string map = retail::mapForKey(op.p1);
		// 0x681290: the target is Visited and appended to the location list
		if(!map.empty())
			noteLocationVisited(SinglePlayerMode::campaignState(), map);
		if(map.empty())
			map = SinglePlayerMode::nextCampaignMap(world.mapName());
		if(!map.empty())
			sp.triggerMissionComplete(map);
		return;
	}

	if(lo == "set mission state") {
		// Set Mission <key>, State covered / visited / uncovered (world-map visibility)
		string state = toLower(op.p2);
		m_vars["mission_state"] = op.v;
		if(!op.p1.empty())
			m_vars["mission_state_" + op.p1] = state == "covered" ? 0 : 1;
		// Retail 0x689b70: the location's State (0 Covered, 1 UnCovered, 2 Visited)
		string map = retail::mapForKey(op.p1);
		if(!map.empty()) {
			auto &cs = SinglePlayerMode::campaignState();
			cs.unlocked_missions.erase(map);
			cs.uncovered_missions.erase(map);
			if(state == "uncovered")
				cs.uncovered_missions.insert(map);
			else if(state != "covered")
				cs.unlocked_missions.insert(map);
			if(state == "visited") // 0x689b70: State 2 appends it to the location list
				noteLocationVisited(cs, map);
		}
		return;
	}

	if(lo == "set random encounter enable") {
		// Per-force switch (campaign.txt "forces" enabled flag)
		if(!op.p1.empty())
			SinglePlayerMode::campaignState().random_force_enabled[op.p1] = op.v != 0 ? 1 : 0;
		return;
	}

	if(lo == "player move state - stationary" || lo == "player move state - deactivate" ||
	   lo == "player move state - wander" || lo == "player move state - perimeter" ||
	   lo == "player move state - follow" || lo == "player move state - flee" ||
	   lo == "player move state - waypoint") {
		// Retail move states set the player's Controller Type (controller vfuncs 0x210..0x228
		// -> 0x20c, which re-runs the type's setup and resets every unit, 0x531850): WayPoint
		// also sets Move Target Tag = p2 (the route's waypoint tag); the units then walk the
		// route in MoveWander (ActorBrain::startWander). Deactivate switches the player's units
		// off (like the entity "deactivated" flag); any other move state switches them on
		// again: mission22 "Trench4_Troops_Activate" / "Corridor_Rob_Activate" are Move State -
		// Stationary on deactivated players (catalogue §5f.2).
		// Decoded action executes (vtables 0x82aca4..0x82ae6c, entry 15): Deactivate -> controller
		// 0x210 ("Deactivate"), WayPoint -> 0x214 (tag p2, "Waypoints"), Stationary / Perimeter /
		// Flee -> 0x1cc (Working Zone from the action's zone; FreeFT keeps "Anywhere") then 0x218
		// / 0x21c / 0x224; Follow (0x67cba0) -> 0x220 "Follow" keeping the controller's own Move
		// Target Tag, aborted when the action names no unit; Wander (0x67c810) only logs "Wander
		// Zone disabled" and changes nothing (retail quirk).
		if(lo == "player move state - wander")
			return;
		bool deactivate = (lo == "player move state - deactivate");
		AIMoveState state;
		state.type = deactivate						   ? "Deactivate" :
					 lo == "player move state - waypoint" ? "Waypoints" :
					 lo == "player move state - perimeter" ? "PerimeterZone" :
					 lo == "player move state - follow"	   ? "Follow" :
					 lo == "player move state - flee"	   ? "Flee" :
															 "Stationary";
		if(lo == "player move state - waypoint")
			state.tag = op.p2;
		if(lo == "player move state - follow" && op.p2.empty())
			return; // "script did not specify a unit - aborting"
		// Stationary / Perimeter / Flee: 0x500230 looks the action's "At" zone up by name (an
		// unknown name, or no "At", gives "Anywhere": the whole map) and 0x528210 copies it
		if(isOneOf(lo, "player move state - stationary", "player move state - perimeter",
				   "player move state - flee"))
			state.zone = op.loc.empty() ? string("Anywhere") : op.loc;
		if(!op.p1.empty() && !isHumanPlayerRef(op.p1)) {
			for(int n = (int)m_ai_move_states.size() - 1; n >= 0; n--)
				if(ciEquals(m_ai_move_states[n].first, op.p1)) {
					if(state.zone.empty())
						state.zone = m_ai_move_states[n].second.zone;
					m_ai_move_states.erase(m_ai_move_states.begin() + n);
				}
			m_ai_move_states.emplace_back(op.p1, state);
		}
		bool by_player = bool(parseIndexedRef(op.p1, "player_"));
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead() || (!by_player && a->factionId() == 0))
				continue;
			if(isHumanPlayerRef(op.p1) && !op.p1.empty())
				continue;
			if(op.p1.empty() || actorMatchesTag(a, op.p1)) {
				if(deactivate) {
					a->deactivate();
					m_object_states["deactivated_" + a->tag()] = 1;
				} else {
					a->wakeUp();
				}
				a->setOrder(POrder(new IdleOrder()));
				if(auto *brain = dynamic_cast<ActorBrain *>(a->AI()))
					brain->setMoveState(state.type, state.tag, state.zone);
			}
		}
		return;
	}

	if(lo == "player priority - move state" || lo == "player priority - aggression" ||
	   lo == "player priority - mobility" || lo == "player priority - kill player" ||
	   lo == "player priority - kill unit") {
		applyPlayerPriority(op, world, sp);
		return;
	}

	if(lo == "change player") {
		if(world.factions().isValid()) {
			applyTeamOp(op, world, &sp);
			return;
		}
		int new_faction = parseFactionSpec(op.p2.empty() ? op.p1 : op.p2, op.v >= 0 ? op.v : 0);
		auto player = parseIndexedRef(op.p2, "player_");
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(a && !a->isDead() && !op.p1.empty() && actorMatchesTag(a, op.p1)) {
				a->setFactionId(new_faction);
				if(player && *player == 1)
					sp.adoptMissionPC(a->ref());
				else if(player)
					sp.releaseMissionPC(a->ref());
			}
		}
		return;
	}

	if(lo == "center view") {
		float3 target_pos(0.0f, 0.0f, 0.0f);
		bool found = false;
		if(!op.p1.empty()) {
			m_vars["center_view_" + op.p1] = 1;
			if(const Trigger *zone = findZoneTrigger(world, op.p1)) {
				target_pos = zone->boundingBox().center();
				found = true;
			} else {
				for(int n = 0; n < world.entityCount(); n++) {
					const Actor *a = world.refEntity<Actor>(n);
					if(a && actorMatchesTag(a, op.p1)) {
						target_pos = a->pos();
						found = true;
						break;
					}
				}
			}
		}
		if(!found) {
			if(PlayableCharacter *p = sp.pcAt(sp.activePCIndex())) {
				if(const Actor *pc_actor = world.refEntity<Actor>(p->entityRef())) {
					target_pos = pc_actor->pos();
					found = true;
				}
			}
		}
		if(found)
			sp.setPendingCameraTarget(target_pos);
		return;
	}

	if(lo == "set death text") {
		// 0x680870: replaces the text the leader-death failure shows (global 0x8bdc58).
		// Retail bug M2: mission01 sets M01_FAILUREA1, which is not in the locale, so the
		// Failure window was empty; fixed: it uses M01_FAILUREA, mission01's only leader-death
		// line (MIS_01_Speech.txt "FAILURE NOTICES").
		// Retail bug M5: mission05 sets M01_FAILUREA4, which no locale has (a mission01 prefix
		// on mission05's line); fixed: it uses M05_FAILUREA4, mission05's only leader-death line
		// (MIS_05_Speech.txt "NOTICES")
		if(!op.p1.empty()) {
			m_failure_key = op.p1;
			if(op.p1 == "M01_FAILUREA1")
				m_failure_key = "M01_FAILUREA";
			else if(op.p1 == "M01_FAILUREA4")
				m_failure_key = "M05_FAILUREA4";
		}
		return;
	}

	if(lo == "gui open") {
		string target = toLower(!op.p1.empty() ? op.p1 : op.p2);
		if(!target.empty()) {
			int gui_code = 5;
			string toast_msg = "Interface: " + (!op.p1.empty() ? op.p1 : op.p2);
			if(target.find("world") != string::npos || target == "map") {
				gui_code = 1;
				sp.setScriptVar("pending_gui_open_worldmap", 1);
				toast_msg = "Opening World Map...";
			} else if(target.find("barter") != string::npos ||
					  target.find("quartermaster") != string::npos ||
					  target.find("shop") != string::npos || target.find("store") != string::npos) {
				gui_code = 2;
				sp.setScriptVar("pending_gui_open_barter", 1);
				toast_msg = "Opening Quartermaster Barter...";
			} else if(target.find("recruit") != string::npos) {
				gui_code = 3;
				sp.setScriptVar("pending_gui_open_recruit", 1);
				toast_msg = "Opening Recruit Pool...";
			} else if(target.find("brief") != string::npos ||
					  target.find("debrief") != string::npos) {
				gui_code = 4;
				sp.setScriptVar("pending_gui_open_briefing", 1);
				toast_msg = "Opening Mission Briefing...";
			}
			sp.setScriptVar("pending_gui_open", gui_code);
			m_vars["pending_gui_open"] = gui_code;
			sp.pushToast(std::move(toast_msg));
		}
		return;
	}

	if(lo == "explosion at zone" || lo == "explosion" || lo == "detonate at zone" ||
	   lo == "explode zone" || lo == "create explosion") {
		float3 center(0.0f, 0.0f, 0.0f);
		bool found = false;
		const string &zspec = !op.p1.empty() ? op.p1 : op.p2;
		if(const Trigger *zone = findZoneTrigger(world, zspec)) {
			center = zone->boundingBox().center();
			found = true;
		} else if(!zspec.empty()) {
			for(int n = 0; n < world.entityCount(); n++) {
				const Actor *a = world.refEntity<Actor>(n);
				if(a && actorMatchesTag(a, zspec)) {
					center = a->pos();
					found = true;
					break;
				}
			}
		}
		if(found) {
			ProtoIndex imp_idx = findProto("explosion", ProtoId::impact);
			if(imp_idx.isValid()) {
				const auto &imp_proto = static_cast<const ImpactProto &>(getProto(imp_idx));
				float dmg_mod = (op.v > 0 && imp_proto.damage > 0.0f) ?
									(float(op.v) / imp_proto.damage) :
									1.0f;
				PEntity imp(new Impact(imp_proto, EntityRef(), EntityRef(), dmg_mod));
				imp->setPos(center);
				world.addEntity(std::move(imp));
			}
			pushCombatLogAndToast(sp, "Explosion detonated!");
		}
		return;
	}

	if(lo == "speech floating text" || lo == "float text" || lo == "floating text" ||
	   lo == "display floating text" || lo == "npc speech" || lo == "unit speech") {
		string formatted;
		if(!op.p1.empty() && !op.p2.empty()) {
			formatted = op.p1 + ": \"" + op.p2 + "\"";
			m_speeches_fired.insert(op.p1);
			m_speeches_fired.insert(op.p2);
		} else if(!op.p1.empty()) {
			formatted = op.p1;
			m_speeches_fired.insert(op.p1);
		} else if(!op.p2.empty()) {
			formatted = op.p2;
			m_speeches_fired.insert(op.p2);
		}
		if(!formatted.empty())
			pushCombatLogAndToast(sp, formatted);
		return;
	}

	if(lo == "set alliance" || lo == "set diplomacy" || lo == "set team alliance" ||
	   lo == "change alliance" || lo == "set hostility" || lo == "set faction alliance") {
		string rel_spec = !op.p3.empty() ? op.p3 : (!op.p2.empty() ? op.p2 : op.p1);
		string rel_lo = toLower(rel_spec);
		int new_faction = parseFactionSpec(rel_spec, op.v >= 0 ? op.v : 2);
		if(rel_lo.find("ally") != string::npos || rel_lo.find("friend") != string::npos ||
		   rel_lo.find("peace") != string::npos || rel_lo.find("neutral") != string::npos)
			new_faction = 0;
		else if(rel_lo.find("hostile") != string::npos || rel_lo.find("enemy") != string::npos ||
				rel_lo.find("war") != string::npos)
			new_faction = 2;

		auto actors = collectActorsForSpec(world, sp, op.p1, true);
		int updated = 0;
		for(Actor *a : actors) {
			if(isPcEntity(sp, a->ref()))
				continue;
			a->setFactionId(new_faction);
			if(isAiFaction(new_faction) && !a->AI())
				a->attachAI<ActorBrain>(&world);
			updated++;
		}
		if(!op.p1.empty())
			m_vars["alliance_" + op.p1] = new_faction;
		if(updated > 0)
			pushCombatLogAndToast(
				sp, (!op.p1.empty() ? op.p1 : string("Faction")) +
						(new_faction == 0 ? " is now allied!" : " turned hostile!"));
		return;
	}

	if(lo == "can see" || lo == "skill use occured") {
		if(!op.p1.empty())
			m_vars["event_" + op.p1] = 1;
		return;
	}

	if(lo == "add text to debrief text list") {
		string line = !op.p1.empty() ? op.p1 : op.p2;
		if(!line.empty())
			addDebriefLine(line);
		return;
	}

	if(lo == "display debrief window and text") {
		if(!m_debrief_lines.empty())
			sp.openDebrief();
		return;
	}
}

bool TriggerVM::scriptEndsMission() const {
	for(const auto &rule : m_triggers)
		for(const auto &op : rule.actions)
			if(ciEquals(op.name, "End Mission") || ciEquals(op.name, "Goto Mission"))
				return true;
	return false;
}

bool TriggerVM::isTaggedItem(const Item &item) const {
	if(item.isDummy())
		return false;
	if(m_tagged_instances || item.isTagged())
		return item.isTagged();
	return std::find(m_tagged_item_protos.begin(), m_tagged_item_protos.end(), item.index()) !=
		   m_tagged_item_protos.end();
}

// Retail "ItemsTagged" metric: items carrying a Tag Name in the unit's inventory (backpack,
// hands and the worn armour); the tag is per item instance.
int TriggerVM::countTaggedItems(const Actor *a) const {
	int count = 0;
	if(!a || m_tagged_item_protos.empty())
		return 0;
	const auto &inv = a->inventory();
	for(int i = 0; i < inv.size(); i++)
		if(isTaggedItem(inv[i].item))
			count += inv[i].count;
	for(int h = 0; h < ActorInventory::num_hands; h++)
		if(!inv.handEmpty(h) && isTaggedItem(inv.handItem(h)))
			count += inv.handCount(h);
	if(!inv.armour().isDummy() && isTaggedItem(inv.armour()))
		count++;
	return count;
}

bool TriggerVM::useScriptObject(const string &tag) {
	if(tag.empty())
		return false;
	bool named = false;
	for(const auto &rule : m_triggers) {
		for(const auto &op : rule.conditions)
			named |= ciEquals(op.p1, tag);
		for(const auto &op : rule.actions)
			named |= ciEquals(op.p1, tag);
	}
	if(!named)
		return false;
	auto it = m_object_states.find(tag);
	int cur = it == m_object_states.end() ? 1 : it->second;
	m_object_states[tag] = cur ? 0 : 1;
	return true;
}

bool TriggerVM::scriptTogglesExitGridsOn() const {
	for(const auto &rule : m_triggers)
		for(const auto &op : rule.actions)
			if(ciEquals(op.name, "Toggle Exit Grids") && op.v != 0)
				return true;
	return false;
}

vector<Entity *> TriggerVM::conditionSubjects(const TriggerOp &op, World &world,
											  SinglePlayerMode &sp, bool second) const {
	vector<Entity *> out;
	string lo = toLower(op.name);
	const string &spec = second ? op.p2 : op.p1;
	auto addPcs = [&]() {
		for(int i = 0; i < sp.pcCount(); i++)
			if(const PlayableCharacter *p = sp.pcAt(i))
				if(Actor *a = world.refEntity<Actor>(p->entityRef()))
					out.push_back(a);
	};
	if(lo == "quantity - team") {
		Maybe<int> team =
			world.factions().isValid() ? world.factions().findTeam(spec) : Maybe<int>();
		if(!team)
			if(auto idx = parseIndexedRef(spec, "team_"); idx && world.factions().isValid())
				team = idx;
		int fac = parseFactionSpec(spec, 2);
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a)
				continue;
			if(team) {
				bool is_pc = a->retailTeam() < 0 && sp.isValidIndex(sp.findPC(a->ref()));
				int t = a->retailTeam() >= 0 ? a->retailTeam() :
						is_pc				 ? world.factions().squadTeam() :
						a->factionId() != 0	 ? world.factions().teamOf(a->factionId()).orElse(-1) :
											   -1;
				if(t == *team)
					out.push_back(a);
			} else if(factionMatches(world, fac, a->factionId()))
				out.push_back(a);
		}
		return out;
	}
	if(lo == "quantity - player kills") {
		for(int n = 0; n < world.entityCount(); n++)
			if(Actor *a = world.refEntity<Actor>(n); a && hostileToSquad(world, a->factionId()))
				out.push_back(a);
		return out;
	}
	if(lo == "can see") {
		if(spec.empty() && !second)
			return out;
		if(isHumanPlayerRef(spec) && !spec.empty()) {
			addPcs();
			return out;
		}
		for(Actor *a : collectActorsForSpec(world, sp, spec, true))
			out.push_back(a);
		return out;
	}
	if((lo == "quantity - player" || lo == "all alive at exit grid") && isHumanPlayerRef(spec)) {
		addPcs();
		return out;
	}
	for(int n = 0; n < world.entityCount(); n++) {
		Actor *a = world.refEntity<Actor>(n);
		if(!a)
			continue;
		if(spec.empty() ? hostileToSquad(world, a->factionId()) : actorMatchesTag(a, spec))
			out.push_back(a);
	}
	forEachBreakable(world, spec, [&](Breakable &b) { out.push_back(&b); });
	return out;
}

bool TriggerVM::setterSatisfies(const TriggerOp &setter, const TriggerOp &cond, World &world,
								SinglePlayerMode &sp) const {
	// Same value rule as the Set Variable action
	int val = setter.v;
	string p2_lo = toLower(setter.p2);
	if(p2_lo == "t" || p2_lo == "true" || p2_lo == "yes" || p2_lo == "on")
		val = 1;
	else if(p2_lo == "f" || p2_lo == "false" || p2_lo == "no" || p2_lo == "off")
		val = 0;
	TriggerVM copy;
	copy.m_vars = m_vars;
	copy.m_vars[setter.p1] = val;
	return copy.evalCondition(cond, world, sp);
}

} // namespace game
