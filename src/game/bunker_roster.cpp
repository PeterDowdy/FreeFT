// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/bunker_roster.h"
#include "game/character_rules.h"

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
	static const vector<RetailRecruit> s_recruits = {
		// ======================== BUNKER ALPHA (Act 1 — 12 Recruits) ========================
		{"Farsight", "human", "female",
		 "Sharp-eyed Brotherhood scout from the Chicago outskirts. Excels at long-range recon "
		 "and precision rifle marksmanship.",
		 1, 0, 350, {5, 9, 5, 5, 6, 8, 6}, {"Small Guns", "Sneak", "Outdoorsman"}, "hunting_rifle"},
		{"Stitch", "human", "male",
		 "Field medic who patched up tribal militias before joining Bunker Alpha. Keeps squads "
		 "alive under sustained raider fire.",
		 1, 0, 350, {5, 6, 6, 6, 8, 6, 5}, {"First Aid", "Doctor", "Small Guns"}, "beretta"},
		{"Jax", "human", "male",
		 "Steadfast Brotherhood trooper trained in close-quarters assault and lock-breaching.",
		 1, 0, 400, {7, 6, 7, 5, 5, 7, 5}, {"Small Guns", "Lockpick", "Melee"}, "shotgun"},
		{"Brian", "human", "male",
		 "Burly heavy-weapons hopeful who lugs surplus machine guns and repairs squad vehicles.",
		 1, 0, 450, {8, 5, 8, 4, 5, 6, 5}, {"Big Guns", "Repair", "Melee"}, "m60"},
		{"Ice", "human", "female",
		 "Cool-headed infiltration specialist who disables traps and picks locks without a sound.",
		 1, 0, 420, {5, 8, 5, 5, 7, 8, 6}, {"Sneak", "Lockpick", "Traps"}, "mp5"},
		{"Robin", "human", "female",
		 "Agile skirmisher raised among Illinois river scavengers. Deadly with submachine guns "
		 "and throwing blades.",
		 1, 0, 380, {5, 7, 6, 6, 6, 8, 6}, {"Small Guns", "Throwing", "Outdoorsman"}, "uzi"},
		{"Trevor", "human", "male",
		 "Former convoy mechanic and driver. Keeps Hummers running and lays down suppressive fire.",
		 1, 0, 420, {7, 6, 6, 5, 7, 6, 5}, {"Pilot", "Repair", "Small Guns"}, "grease_gun"},
		{"Stein", "human", "male",
		 "Methodical demolitions engineer who treats landmines and booby traps like clockwork.",
		 1, 0, 460, {6, 7, 6, 4, 8, 6, 5}, {"Traps", "Science", "Throwing"}, "colt_45"},
		{"Rage", "human", "male",
		 "Fierce tribal brawler recruited after the raid on Brahmin Wood. Charges straight into "
		 "melee with zero hesitation.",
		 1, 0, 360, {9, 5, 8, 3, 4, 7, 5}, {"Melee", "Throwing", "Outdoorsman"}, "spear"},
		{"Dillon", "human", "male",
		 "Disciplined rifleman and quartermaster's nephew with a knack for haggling salvage.",
		 1, 0, 400, {6, 7, 6, 7, 6, 7, 5}, {"Small Guns", "Barter", "First Aid"}, "m14_rifle"},
		{"Max", "human", "male",
		 "Veteran highway patroller who knows every crumbling overpass between Chicago and Peoria.",
		 1, 1, 500, {7, 7, 7, 5, 6, 7, 6}, {"Small Guns", "Pilot", "Outdoorsman"}, "sawed_off"},
		{"Jo", "human", "female",
		 "Resourceful combat scribe trained in battlefield triage and improvised electronics.",
		 1, 1, 480, {5, 7, 6, 6, 8, 7, 5}, {"Science", "First Aid", "Small Guns"}, "sig_sauer"},

		// ======================== BUNKER BETA (Act 2 — 12 Recruits) ========================
		{"Rebecca", "human", "female",
		 "Crack marksman from the Illinois frontier who can thread a bullet through a raider "
		 "visor at two hundred paces.",
		 2, 1, 650, {5, 9, 6, 6, 7, 8, 6}, {"Small Guns", "Sneak", "First Aid"}, "sniper_rifle"},
		{"Mandy", "human", "female",
		 "Fearless shotgunner and squad breacher who clears Beastlord dens room by room.",
		 2, 1, 620, {7, 7, 7, 5, 6, 8, 5}, {"Small Guns", "Traps", "Lockpick"}, "pancor_jackhammer"},
		{"Charon", "ghoul", "ghoul",
		 "Centuries-old ghoul sniper with nerves of steel and total immunity to radiation zones.",
		 2, 1, 750, {6, 9, 7, 3, 7, 7, 7}, {"Small Guns", "Sneak", "Outdoorsman"}, "sniper_rifle"},
		{"Harold", "ghoul", "ghoul",
		 "Weathered ghoul wasteland survivor and master medic who remembers the world before the "
		 "bombs fell.",
		 2, 1, 700, {5, 7, 6, 6, 8, 6, 8}, {"Doctor", "First Aid", "Barter"}, "deagle"},
		{"Ridiculous", "ghoul", "ghoul",
		 "Eccentric ghoul demolitions nut who laughs through radiation storms and lobs explosives "
		 "with uncanny precision.",
		 2, 2, 780, {6, 7, 8, 4, 6, 7, 9}, {"Throwing", "Traps", "Big Guns"}, "flamer"},
		{"Kevin", "human", "male",
		 "Steady Brotherhood rifleman transferred from Bunker Alpha's perimeter garrison.",
		 2, 1, 580, {7, 7, 7, 5, 6, 7, 5}, {"Small Guns", "Repair", "First Aid"}, "ak47"},
		{"Daisy", "human", "female",
		 "Former caravan guard who trades effortlessly with nervous Midwestern townsfolk.",
		 2, 1, 560, {6, 7, 6, 8, 7, 7, 6}, {"Small Guns", "Barter", "Doctor"}, "tommy_gun"},
		{"Jessie", "human", "female",
		 "Quiet recon specialist who tracks Beastlord packs across central Illinois.",
		 2, 1, 600, {5, 8, 6, 5, 6, 9, 6}, {"Sneak", "Outdoorsman", "Small Guns"}, "fn_p90"},
		{"Toni", "human", "female",
		 "Aggressive front-line assault trooper who favors automatic rifles and rapid flanks.",
		 2, 2, 680, {7, 7, 7, 5, 6, 8, 5}, {"Small Guns", "Melee", "Throwing"}, "m16"},
		{"Ripper", "human", "raider_male",
		 "Reformed raider enforcer serving under Brotherhood probation. Brutal in close quarters.",
		 2, 1, 600, {9, 6, 8, 3, 4, 7, 5}, {"Melee", "Small Guns", "Traps"}, "ripper"},
		{"Storm", "human", "female",
		 "Tactical specialist experimenting with early Brotherhood laser prototypes.",
		 2, 2, 740, {5, 8, 6, 5, 8, 8, 6}, {"Energy Weapons", "Science", "Sneak"}, "laser_pistol"},
		{"Sarge", "human", "male",
		 "Grizzled drill instructor who barks orders and anchors the squad's heavy fire base.",
		 2, 2, 760, {8, 7, 8, 6, 6, 6, 5}, {"Big Guns", "Small Guns", "First Aid"}, "m249_saw"},

		// ======================== BUNKER GAMMA (Act 3 — 12 Recruits) ========================
		{"Joe", "mutant", "mutant",
		 "Gammorin-era Super Mutant defector who rejected the Warlord's crusade to fight beside "
		 "the Brotherhood.",
		 3, 2, 1100, {10, 6, 10, 3, 5, 6, 5}, {"Big Guns", "Melee", "Outdoorsman"}, "browning_m2"},
		{"Shauri", "mutant", "mutant",
		 "Towering Super Mutant veteran armed with a heavy minigun and surprising tactical patience.",
		 3, 2, 1150, {10, 7, 9, 3, 6, 6, 5}, {"Big Guns", "Repair", "Melee"}, "light_minigun"},
		{"Rachele", "human", "female",
		 "Elite Brotherhood field surgeon trained to stabilize power-armoured knights under fire.",
		 3, 2, 920, {5, 8, 6, 7, 9, 7, 6}, {"Doctor", "First Aid", "Energy Weapons"}, "laser_rifle"},
		{"Kerr", "human", "male",
		 "Savvy Missouri trader-turned-scout with encyclopedic knowledge of regional black markets.",
		 3, 2, 850, {6, 7, 6, 8, 7, 7, 7}, {"Barter", "Small Guns", "Lockpick"}, "fn_fal"},
		{"Riddick", "human", "male",
		 "Nocturnal assassin and night-vision specialist who strikes from pitch-black alleys.",
		 3, 2, 980, {8, 9, 7, 4, 6, 9, 6}, {"Sneak", "Melee", "Small Guns"}, "combat_knife"},
		{"Alice", "human", "female",
		 "Precision sniper who hunted Super Mutant patrols across the ruins of St. Louis.",
		 3, 2, 950, {5, 10, 6, 5, 7, 8, 7}, {"Small Guns", "Sneak", "Traps"}, "sniper_rifle"},
		{"Bob", "human", "male",
		 "Dependable Brotherhood heavy gunner who treats a minigun like an extension of his arms.",
		 3, 2, 960, {9, 6, 8, 5, 5, 7, 5}, {"Big Guns", "Repair", "Pilot"}, "minigun"},
		{"Hairball", "deathclaw", "deathclaw",
		 "Intelligent Midwestern furry Deathclaw freed from Beastlord pens. Tears through armour.",
		 3, 3, 1300, {10, 8, 9, 2, 5, 9, 6}, {"Melee", "Sneak", "Outdoorsman"}, "finger_claws"},
		{"Laddie", "dog", "dog",
		 "Cyber-trained Brotherhood war hound with razor instincts for ambushes and buried mines.",
		 3, 2, 700, {7, 10, 8, 5, 4, 10, 7}, {"Melee", "Outdoorsman", "Sneak"}, "finger_claws"},
		{"Skitters", "ghoul", "ghoul",
		 "Twitchy ghoul safecracker who can bypass pre-war Vault-Tec security doors in seconds.",
		 3, 2, 840, {5, 8, 6, 4, 8, 9, 7}, {"Lockpick", "Traps", "Sneak"}, "enfield_xl70e"},
		{"Buzz", "human", "male",
		 "Adrenaline-fueled APC driver and field mechanic who loves high-speed desert runs.",
		 3, 2, 880, {7, 7, 7, 5, 7, 8, 6}, {"Pilot", "Repair", "Small Guns"}, "m16"},
		{"Stoner", "human", "male",
		 "Laid-back rocket specialist who stays weirdly calm while anti-tank warheads fly.",
		 3, 3, 1020, {8, 7, 7, 5, 6, 6, 7}, {"Big Guns", "Throwing", "Outdoorsman"},
		 "rocket_launcher"},

		// ======================== BUNKER DELTA (Act 4 — 10 Recruits) ========================
		{"Claw", "deathclaw", "deathclaw",
		 "Apex Midwestern Deathclaw warrior sworn to the Brotherhood's honor code.",
		 4, 3, 1550, {10, 9, 10, 2, 5, 10, 6}, {"Melee", "Outdoorsman", "Sneak"}, "finger_claws"},
		{"Fang", "deathclaw", "deathclaw",
		 "Feral-looking but fiercely loyal Deathclaw pack hunter who flanks enemy heavy weapons.",
		 4, 3, 1500, {10, 8, 9, 2, 6, 10, 7}, {"Melee", "Sneak", "Traps"}, "finger_claws"},
		{"K9-Unit", "dog", "dog",
		 "Armoured Brotherhood scout dog bred in Bunker Delta to track Reaver tech-raiders.",
		 4, 3, 900, {8, 10, 8, 4, 5, 10, 8}, {"Melee", "Outdoorsman", "Sneak"}, "finger_claws"},
		{"Malice", "human", "reaver_female",
		 "Ex-Reaver energy-weapon zealot who defected when the robot armies overwhelmed Kansas.",
		 4, 3, 1280, {6, 9, 7, 4, 8, 8, 6}, {"Energy Weapons", "Science", "Repair"}, "plasma_rifle"},
		{"Wrath", "human", "reaver_male",
		 "Former Reaver heavy trooper clad in salvaged plating, specializing in high-caliber fire.",
		 4, 3, 1320, {9, 7, 8, 4, 6, 7, 5}, {"Big Guns", "Energy Weapons", "Melee"}, "bozar"},
		{"Tempest", "human", "female",
		 "Knight-Sergeant armed with experimental plasma optics and battlefield hacking tools.",
		 4, 3, 1350, {6, 9, 7, 6, 9, 8, 6}, {"Energy Weapons", "Science", "Lockpick"},
		 "heavy_laser_rifle"},
		{"Viper", "human", "female",
		 "Silent strike specialist trained to neutralize Reaver EMP turrets before the squad moves.",
		 4, 3, 1250, {6, 9, 7, 5, 7, 9, 7}, {"Sneak", "Traps", "Small Guns"}, "gauss_pistol"},
		{"Babs", "human", "female",
		 "Veteran Paladin-candidate and demolitions expert with a fondness for super sledges.",
		 4, 3, 1300, {9, 7, 8, 5, 6, 8, 6}, {"Melee", "Big Guns", "Doctor"}, "super_sledge"},
		{"Mother", "human", "female",
		 "Senior trauma surgeon who has saved dozens of squads across the Kansas plains.",
		 4, 3, 1200, {5, 8, 7, 7, 9, 7, 7}, {"Doctor", "First Aid", "Energy Weapons"},
		 "plasma_pistol"},
		{"Clarice", "human", "bos_scribe",
		 "Head Scribe liaison from Bunker Delta, master of pre-war terminals and robotic telemetry.",
		 4, 3, 1260, {5, 8, 6, 6, 10, 7, 6}, {"Science", "Repair", "Energy Weapons"}, "pulse_pistol"},

		// ======================== BUNKER EPSILON (Act 5 — 6 Recruits) ========================
		{"Pip-Bot", "robot", "robot",
		 "Reprogrammed Brotherhood humanoid combat chassis retrofitted for Vault 0 infiltration.",
		 5, 4, 1800, {9, 9, 10, 1, 8, 8, 5}, {"Energy Weapons", "Science", "Repair"}, "pulse_rifle"},
		{"Steel", "robot", "robot_security",
		 "Heavy security automaton captured outside Canyon City and rewired with Brotherhood IFF.",
		 5, 4, 2100, {10, 8, 10, 1, 7, 7, 5}, {"Big Guns", "Energy Weapons", "Repair"},
		 "gatling_laser"},
		{"Hover-9", "robot", "robot_hover",
		 "High-speed reconnaissance hoverbot with optical sensors and precision gauss armament.",
		 5, 4, 1950, {7, 10, 9, 1, 9, 10, 6}, {"Energy Weapons", "Sneak", "Science"}, "gauss_rifle"},
		{"Pacifier-X", "robot", "robot_pacification",
		 "Salvaged Calculator pacification unit rebuilt by Epsilon scribes into a walking bunker.",
		 5, 4, 2400, {10, 9, 10, 1, 8, 7, 5}, {"Big Guns", "Energy Weapons", "Traps"},
		 "gauss_minigun"},
		{"Paladin Vance", "human", "male",
		 "Decorated Senior Paladin of the Colorado front, veteran of Cheyenne Mountain recon.",
		 5, 4, 2000, {9, 9, 9, 7, 7, 8, 7}, {"Energy Weapons", "Big Guns", "Small Guns"},
		 "vindicator"},
		{"Scribe Helena", "human", "bos_scribe",
		 "Chief cybernetics specialist at Bunker Epsilon—indispensable for breaching Vault 0.",
		 5, 4, 1850, {6, 9, 7, 7, 10, 8, 7}, {"Science", "Doctor", "Energy Weapons"}, "pulse_rifle"},
	};
	return s_recruits;
}

vector<const RetailRecruit *> BunkerRoster::availableRecruits(int bunker_tier, int player_rank_idx,
															  const std::set<string> &hired_names) {
	int tier = std::max(1, std::min(5, bunker_tier));
	int rank = std::max(0, player_rank_idx);

	vector<const RetailRecruit *> out;
	for(const auto &r : allRecruits()) {
		if(r.min_bunker > tier)
			continue;
		if(retail::recruitTierRankIndex(r.min_rank_idx) > rank)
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

vector<DynamicStockItem> BunkerRoster::buildQuartermasterStock(int bunker_tier, int bonus_tier,
															   const vector<string> &unlocked_items) {
	int effective_tier = std::max(1, std::min(5, bunker_tier + std::max(0, bonus_tier)));

	static const DynamicStockItem kCatalog[] = {
		// ---- Tier 1: Bunker Alpha (Early Small Arms, Leather/Metal Armour, Basic Meds) ----
		{"Beretta M92FS", "beretta", ProtoId::weapon, 3, 1},
		{"Colt .45", "colt_45", ProtoId::weapon, 2, 1},
		{"Uzi SMG", "uzi", ProtoId::weapon, 2, 1},
		{"Pump Shotgun", "shotgun", ProtoId::weapon, 2, 1},
		{"Hunting Rifle", "hunting_rifle", ProtoId::weapon, 2, 1},
		{"Combat Knife", "combat_knife", ProtoId::weapon, 3, 1},
		{"Leather Armour", "leather_armour", ProtoId::armour, 3, 1},
		{"Metal Armour", "metal_armour", ProtoId::armour, 2, 1},
		{"9mm Ball Ammo", "9mm_ball", ProtoId::ammo, 80, 1},
		{".45 Cal Ammo", "45_cal", ProtoId::ammo, 60, 1},
		{"12ga Shells", "12ga_shells", ProtoId::ammo, 48, 1},
		{"7.62mm Ammo", "762mm", ProtoId::ammo, 60, 1},
		{"Stimpak", "stimpak", ProtoId::other, 8, 1},
		{"First Aid Kit", "first_aid_kit", ProtoId::other, 3, 1},
		{"Lockpick Set", "lockpick", ProtoId::other, 2, 1},
		{"Frag Grenade", "frag_grenade", ProtoId::other, 4, 1},
		{"Repair Kit", "repair_kit", ProtoId::other, 2, 1},

		// ---- Tier 2: Bunker Beta (Assault Rifles, Sniper, Mk II Armour, Rad Meds) ----
		{"AK-47", "ak47", ProtoId::weapon, 2, 2},
		{"MP5 SMG", "mp5", ProtoId::weapon, 2, 2},
		{"M14 Rifle", "m14_rifle", ProtoId::weapon, 2, 2},
		{"Sniper Rifle", "sniper_rifle", ProtoId::weapon, 2, 2},
		{"M60 Machine Gun", "m60", ProtoId::weapon, 1, 2},
		{"Flamer", "flamer", ProtoId::weapon, 1, 2},
		{"Leather Armour Mk II", "leather_armour_mk2", ProtoId::armour, 2, 2},
		{"Metal Armour Mk II", "metal_armour_mk2", ProtoId::armour, 2, 2},
		{"Ghoul Armour", "ghoul_armour", ProtoId::armour, 2, 2},
		{"5.56mm Ammo", "556mm", ProtoId::ammo, 100, 2},
		{"9mm AP Ammo", "9mm_ap", ProtoId::ammo, 80, 2},
		{"Flamer Fuel", "flamer_fuel", ProtoId::ammo, 40, 2},
		{".303 Ammo", "303_cal", ProtoId::ammo, 60, 2}, // M14 / Bozar (retail calibre)
		{"Super Stimpak", "super_stimpak", ProtoId::other, 4, 2},
		{"RadAway", "rad_away", ProtoId::other, 4, 2},
		{"Rad-X", "rad_x", ProtoId::other, 4, 2},
		{"Doctor's Bag", "doctors_bag", ProtoId::other, 2, 2},
		{"Buffout", "buffout", ProtoId::other, 3, 2},
		{"Mentats", "mentats", ProtoId::other, 3, 2},

		// ---- Tier 3: Bunker Gamma (Heavy Weapons, Combat Armour, Early Energy) ----
		{"M16A1", "m16", ProtoId::weapon, 2, 3},
		{"FN FAL", "fn_fal", ProtoId::weapon, 2, 3},
		{"Pancor Jackhammer", "pancor_jackhammer", ProtoId::weapon, 1, 3},
		{"M249 SAW", "m249_saw", ProtoId::weapon, 2, 3},
		{"Browning M2", "browning_m2", ProtoId::weapon, 1, 3},
		{"Rocket Launcher", "rocket_launcher", ProtoId::weapon, 1, 3},
		{"Laser Rifle", "laser_rifle", ProtoId::weapon, 2, 3},
		{"Power Fist", "power_fist", ProtoId::weapon, 1, 3},
		{"Combat Armour", "combat_armour", ProtoId::armour, 3, 3},
		{"Environmental Armour", "environmental_armour", ProtoId::armour, 2, 3},
		{"Mutant Armour", "mutant_armour", ProtoId::armour, 2, 3},
		{"Rocket AP", "rocket_ap", ProtoId::ammo, 12, 3},
		{"Microfusion Cell", "fusion_cell", ProtoId::ammo, 80, 3},
		{".50 BMG Ammo", "50_bmg", ProtoId::ammo, 50, 3}, // Browning M2 (retail calibre)
		{"Electronic Lockpick", "electronic_lockpick", ProtoId::other, 2, 3},
		{"Trauma Kit", "trauma_kit", ProtoId::other, 3, 3},
		{"Frag Mine", "mine_frag", ProtoId::other, 4, 3},
		{"Psycho", "psycho", ProtoId::other, 3, 3},

		// ---- Tier 4: Bunker Delta (Plasma, Tesla, Power Armour, EMP) ----
		{"Minigun", "minigun", ProtoId::weapon, 2, 4},
		{"Bozar", "bozar", ProtoId::weapon, 1, 4},
		{"Heavy Laser Rifle", "heavy_laser_rifle", ProtoId::weapon, 2, 4},
		{"Plasma Rifle", "plasma_rifle", ProtoId::weapon, 2, 4},
		{"Pulse Pistol", "pulse_pistol", ProtoId::weapon, 2, 4},
		{"Gauss Pistol", "gauss_pistol", ProtoId::weapon, 1, 4},
		{"Super Sledge", "super_sledge", ProtoId::weapon, 2, 4},
		{"Tesla Armour", "tesla_armour", ProtoId::armour, 2, 4},
		{"Environmental Armour Mk II", "environmental_armour_mk2", ProtoId::armour, 2, 4},
		{"Power Armour", "power_armour", ProtoId::armour, 2, 4},
		{"Mutant Armour Mk II", "mutant_armour_mk2", ProtoId::armour, 2, 4},
		{"2mm EC Ammo", "2mm_ec", ProtoId::ammo, 60, 4},
		{"Small Energy Cell", "sec_cell", ProtoId::ammo, 60, 4}, // pulse / laser pistols
		{"Pulse Grenade", "pulse_grenade", ProtoId::other, 6, 4},
		{"Plasma Grenade", "plasma_grenade", ProtoId::other, 4, 4},
		{"Stealth Boy", "stealth_boy", ProtoId::other, 2, 4},
		{"Fusion Battery", "fusion_battery", ProtoId::other, 6, 4},

		// ---- Tier 5: Bunker Epsilon (Endgame Gauss, Pulse, Power Armour Mk II) ----
		{"Pulse Rifle", "pulse_rifle", ProtoId::weapon, 2, 5},
		{"Gauss Rifle", "gauss_rifle", ProtoId::weapon, 2, 5},
		{"Gauss Minigun", "gauss_minigun", ProtoId::weapon, 1, 5},
		{"Vindicator Minigun", "vindicator", ProtoId::weapon, 1, 5},
		{"Gatling Laser", "gatling_laser", ProtoId::weapon, 2, 5},
		{"Power Armour Mk II", "power_armour_mk2", ProtoId::armour, 2, 5},
		{"2mm EC Bulk Pack", "2mm_ec", ProtoId::ammo, 120, 5},
		{"Microfusion Bulk Pack", "fusion_cell", ProtoId::ammo, 160, 5},
		{"Pulse Grenade Crate", "pulse_grenade", ProtoId::other, 10, 5},
		{"Fusion Battery Pack", "fusion_battery", ProtoId::other, 10, 5},
	};

	vector<DynamicStockItem> stock;
	for(const auto &item : kCatalog) {
		if(item.min_bunker > effective_tier)
			continue;
		DynamicStockItem copy = item;
		// Bonus tier slightly increases consumable & ammo stock quantities
		if(bonus_tier > 0 && (copy.proto_type == ProtoId::ammo || copy.proto_type == ProtoId::other))
			copy.count += std::max(1, (copy.count * bonus_tier) / 3);
		stock.push_back(std::move(copy));
	}

	// Append explicitly unlocked quest / salvage items (deduplicated by proto_id)
	for(const auto &proto_id : unlocked_items) {
		if(proto_id.empty())
			continue;
		string low = toLowerAscii(proto_id);
		bool exists = false;
		for(auto &existing : stock) {
			if(toLowerAscii(existing.proto_id) == low) {
				existing.count += 1;
				exists = true;
				break;
			}
		}
		if(!exists) {
			DynamicStockItem extra;
			extra.label = prettyLabelFromProto(proto_id);
			extra.proto_id = proto_id;
			extra.proto_type = inferProtoType(proto_id);
			extra.count = (extra.proto_type == ProtoId::ammo) ? 40 : 1;
			extra.min_bunker = 1;
			stock.push_back(std::move(extra));
		}
	}

	return stock;
}

} // namespace game
