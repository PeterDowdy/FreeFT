// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/perks.h"

#include <cctype>
#include <fwk/io/xml.h>

namespace game {

namespace {

string toLowerTrimmed(const string &s) {
	size_t start = 0;
	while(start < s.size() && std::isspace(static_cast<unsigned char>(s[start])))
		start++;
	size_t end = s.size();
	while(end > start && std::isspace(static_cast<unsigned char>(s[end - 1])))
		end--;
	string out;
	out.reserve(end - start);
	for(size_t i = start; i < end; i++)
		out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(s[i]))));
	return out;
}

string normalizeRace(const string &race) {
	string r = toLowerTrimmed(race);
	if(r.empty() || r == "reaver" || r == "male" || r == "female")
		return "human";
	if(r == "super_mutant" || r == "super mutant" || r == "supermutant")
		return "mutant";
	if(r == "humanoid_robot" || r == "pacification_bot" || r == "sec_bot")
		return "robot";
	return r;
}

}

PerkDatabase &PerkDatabase::instance() {
	static PerkDatabase s_instance;
	return s_instance;
}

bool PerkDatabase::loadFromFile(const string &path) {
	auto doc = fwk::XmlDocument::load(path.c_str());
	if(!doc)
		return false;
	m_perks.clear();
	m_traits.clear();
	if(!parseXmlDocument(*doc)) {
		m_perks.clear();
		m_traits.clear();
		return false;
	}
	m_loaded = true;
	return true;
}

bool PerkDatabase::parseXmlDocument(const fwk::XmlDocument &doc) const {
	fwk::CXmlNode root = doc.child("perks_db");
	fwk::CXmlNode perks_node = root ? root.child("perks") : doc.child("perks");
	fwk::CXmlNode traits_node = root ? root.child("traits") : doc.child("traits");

	if(perks_node) {
		for(fwk::CXmlNode node = perks_node.child("perk"); node; node = node.sibling("perk")) {
			PerkDef p;
			p.id = string(node.tryAttrib("id", ""));
			p.name = string(node.tryAttrib("name", ""));
			if(p.name.empty())
				continue;
			if(p.id.empty())
				p.id = toLowerTrimmed(p.name);
			p.min_level = node.tryAttrib<int>("min_level", 3);
			p.max_ranks = max(1, node.tryAttrib<int>("max_ranks", 1));
			p.min_str = node.tryAttrib<int>("min_str", 0);
			p.min_per = node.tryAttrib<int>("min_per", 0);
			p.min_end = node.tryAttrib<int>("min_end", 0);
			p.min_cha = node.tryAttrib<int>("min_cha", 0);
			p.min_int = node.tryAttrib<int>("min_int", 0);
			p.min_agi = node.tryAttrib<int>("min_agi", 0);
			p.min_lck = node.tryAttrib<int>("min_lck", 0);
			p.min_skill_idx = node.tryAttrib<int>("min_skill_idx", -1);
			p.min_skill_val = node.tryAttrib<int>("min_skill_val", 0);
			p.races = string(node.tryAttrib("races", "all"));
			p.desc = string(node.tryAttrib("desc", ""));
			m_perks.emplace_back(std::move(p));
		}
	}

	if(traits_node) {
		for(fwk::CXmlNode node = traits_node.child("trait"); node; node = node.sibling("trait")) {
			TraitDef t;
			t.id = string(node.tryAttrib("id", ""));
			t.name = string(node.tryAttrib("name", ""));
			if(t.name.empty())
				continue;
			if(t.id.empty())
				t.id = toLowerTrimmed(t.name);
			t.races = string(node.tryAttrib("races", "all"));
			t.desc = string(node.tryAttrib("desc", ""));
			m_traits.emplace_back(std::move(t));
		}
	}

	return !m_perks.empty() || !m_traits.empty();
}

void PerkDatabase::ensureLoaded() const {
	if(m_loaded)
		return;
	m_loaded = true;

	static const char *s_candidate_paths[] = {
		"data/perks.xml",
		"../data/perks.xml",
		"perks.xml",
	};

	for(const char *path : s_candidate_paths) {
		if(auto doc = fwk::XmlDocument::load(path)) {
			if(parseXmlDocument(*doc) && !m_perks.empty() && !m_traits.empty())
				return;
			m_perks.clear();
			m_traits.clear();
		}
	}

	loadFallback();
}

void PerkDatabase::loadFallback() const {
	auto addPerk = [&](const char *id, const char *name, int min_lv, int max_r, int s, int p,
					   int e, int c, int i, int a, int l, int sk_idx, int sk_val,
					   const char *races, const char *desc) {
		PerkDef def;
		def.id = id;
		def.name = name;
		def.min_level = min_lv;
		def.max_ranks = max_r;
		def.min_str = s;
		def.min_per = p;
		def.min_end = e;
		def.min_cha = c;
		def.min_int = i;
		def.min_agi = a;
		def.min_lck = l;
		def.min_skill_idx = sk_idx;
		def.min_skill_val = sk_val;
		def.races = races;
		def.desc = desc;
		m_perks.emplace_back(std::move(def));
	};

	addPerk("awareness", "Awareness", 3, 1, 0, 5, 0, 0, 0, 0, 0, -1, 0, "all",
			"Reveals exact enemy Hit Points, equipped weapon, and ammo count.");
	addPerk("toughness", "Toughness", 3, 3, 0, 0, 6, 0, 0, 0, 0, -1, 0, "all",
			"Increases general Damage Resistance by +10% per rank.");
	addPerk("bonus_hth_damage", "Bonus HtH Damage", 3, 3, 6, 0, 0, 0, 0, 6, 0, -1, 0, "all",
			"Adds +2 extra melee and unarmed damage per rank.");
	addPerk("bonus_move", "Bonus Move", 6, 2, 0, 0, 0, 0, 0, 5, 0, -1, 0, "all",
			"Grants 2 free movement Action Points per turn per rank.");
	addPerk("bonus_ranged_damage", "Bonus Ranged Damage", 6, 2, 0, 0, 0, 0, 0, 6, 6, -1, 0,
			"human,ghoul,mutant,robot", "Adds +2 ranged damage per projectile per rank.");
	addPerk("more_criticals", "More Criticals", 6, 3, 0, 0, 0, 0, 0, 0, 6, -1, 0, "all",
			"Increases Critical Hit chance by +5% per rank.");
	addPerk("educated", "Educated", 6, 3, 0, 0, 0, 0, 6, 0, 0, -1, 0, "human,ghoul,mutant,robot",
			"Grants +2 extra Skill Points per level per rank.");
	addPerk("better_criticals", "Better Criticals", 9, 1, 0, 6, 0, 0, 0, 4, 6, -1, 0, "all",
			"Adds +20% to critical hit severity table rolls.");
	addPerk("dodger", "Dodger", 9, 1, 0, 0, 0, 0, 0, 6, 0, -1, 0, "all",
			"Permanently increases Armor Class by +5.");
	addPerk("sharpshooter", "Sharpshooter", 9, 1, 0, 7, 0, 0, 6, 0, 0, -1, 0,
			"human,ghoul,mutant,robot", "Adds +2 effective Perception for ranged accuracy.");
	addPerk("action_boy", "Action Boy", 12, 2, 0, 0, 0, 0, 0, 5, 0, -1, 0, "all",
			"Grants +1 additional Action Point per turn per rank.");
	addPerk("lifegiver", "Lifegiver", 12, 2, 0, 0, 4, 0, 0, 0, 0, -1, 0, "all",
			"Grants +4 additional Hit Points per level per rank.");
	addPerk("bonus_hth_attacks", "Bonus HtH Attacks", 15, 1, 0, 0, 0, 0, 0, 6, 0, -1, 0, "all",
			"Reduces melee and unarmed attack AP cost by 1.");
	addPerk("bonus_rate_of_fire", "Bonus Rate of Fire", 15, 1, 0, 6, 0, 0, 6, 7, 0, -1, 0,
			"human,ghoul,mutant,robot", "Reduces ranged weapon attack AP cost by 1.");
	addPerk("slayer", "Slayer", 24, 1, 8, 0, 0, 0, 0, 8, 0, 3, 80, "all",
			"Every melee and unarmed hit becomes a Critical Hit.");
	addPerk("sniper", "Sniper", 24, 1, 0, 8, 0, 0, 0, 8, 0, 0, 80, "human,ghoul,mutant,robot",
			"Every ranged hit becomes a Critical Hit on a successful Luck check.");

	auto addTrait = [&](const char *id, const char *name, const char *races, const char *desc) {
		TraitDef def;
		def.id = id;
		def.name = name;
		def.races = races;
		def.desc = desc;
		m_traits.emplace_back(std::move(def));
	};

	addTrait("gifted", "Gifted", "all",
			 "+1 to all SPECIAL stats, -10% starting skills, -5 skill points per level.");
	addTrait("fast_shot", "Fast Shot", "human,ghoul,mutant,robot",
			 "Ranged attacks cost 1 less AP, but aimed shots are disabled.");
	addTrait("finesse", "Finesse", "all", "+10% Critical Hit chance, -30% base weapon damage.");
	addTrait("bruiser", "Bruiser", "human,ghoul,mutant,deathclaw",
			 "+2 Strength, -2 maximum Action Points.");
	addTrait("heavy_handed", "Heavy Handed", "all",
			 "+4 melee damage, -30% critical hit severity rolls.");
	addTrait("small_frame", "Small Frame", "human,ghoul,dog",
			 "+1 Agility, reduced carry weight capacity.");
	addTrait("kamikaze", "Kamikaze", "all", "+5 Sequence, base Armor Class reduced to 0.");
	addTrait("bloody_mess", "Bloody Mess", "all", "Violent and gruesome enemy death animations.");
	addTrait("fast_metabolism", "Fast Metabolism", "human,ghoul,mutant,deathclaw,dog",
			 "+2 Healing Rate, 0% base Radiation and Poison Resistance.");
	addTrait("one_hander", "One Hander", "human,ghoul,mutant",
			 "+20% one-handed weapon accuracy, -40% two-handed weapon accuracy.");
	addTrait("jinxed", "Jinxed", "all", "Half of all misses in combat become critical failures.");
	addTrait("good_natured", "Good Natured", "human,ghoul,mutant",
			 "+15% First Aid, Doctor, Barter, Outdoorsman; -10% combat skills.");
	addTrait("chem_reliant", "Chem Reliant", "human,ghoul,mutant,deathclaw",
			 "Double chem addiction chance, half withdrawal duration.");
	addTrait("chem_resistant", "Chem Resistant", "human,ghoul,mutant,deathclaw",
			 "Half chem addiction chance, half chem effect duration.");
	addTrait("night_person", "Night Person", "human,ghoul,mutant,deathclaw,dog",
			 "+1 INT and PER at night, -1 INT and PER during daylight.");
	addTrait("skilled", "Skilled", "all",
			 "+5 Skill Points per level, receive perks 1 level less frequently.");
	addTrait("glowing_one", "Glowing One", "ghoul",
			 "+50% Radiation Resistance, radioactive aura harms nearby organic allies.");
	addTrait("ham_fisted", "Ham Fisted", "mutant",
			 "Bonus unarmed Tag Skill, penalty to Small Guns, Lockpick, and Doctor.");
	addTrait("vat_skin", "Vat Skin", "mutant", "+10 Armor Class, -1 Perception and Charisma.");
	addTrait("tech_wizard", "Tech Wizard", "human,ghoul,robot",
			 "+15% Science, Repair, and Lockpick; -1 Perception.");
	addTrait("domesticated", "Domesticated", "dog",
			 "+2 Intelligence and Charisma, -2 base Melee Damage.");
	addTrait("sex_appeal", "Sex Appeal", "human",
			 "Improved reactions with opposite-sex NPCs, penalties with same-sex NPCs.");
}

const vector<PerkDef> &PerkDatabase::allPerks() const {
	ensureLoaded();
	return m_perks;
}

const vector<TraitDef> &PerkDatabase::allTraits() const {
	ensureLoaded();
	return m_traits;
}

const PerkDef *PerkDatabase::findPerk(const string &name) const {
	ensureLoaded();
	for(const auto &p : m_perks)
		if(p.name == name || p.id == name)
			return &p;
	string lower = toLowerTrimmed(name);
	for(const auto &p : m_perks)
		if(toLowerTrimmed(p.name) == lower || toLowerTrimmed(p.id) == lower)
			return &p;
	return nullptr;
}

const TraitDef *PerkDatabase::findTrait(const string &name) const {
	ensureLoaded();
	for(const auto &t : m_traits)
		if(t.name == name || t.id == name)
			return &t;
	string lower = toLowerTrimmed(name);
	for(const auto &t : m_traits)
		if(toLowerTrimmed(t.name) == lower || toLowerTrimmed(t.id) == lower)
			return &t;
	return nullptr;
}

int PerkDatabase::perkLevelInterval(const string &race, bool has_skilled_trait) {
	string r = normalizeRace(race);
	int base_interval = (r == "human" || r == "ghoul") ? 3 : 4;
	return base_interval + (has_skilled_trait ? 1 : 0);
}

bool PerkDatabase::isRaceAllowed(const string &allowed_races, const string &race) const {
	string allowed = toLowerTrimmed(allowed_races);
	if(allowed.empty() || allowed == "all")
		return true;

	string norm_race = normalizeRace(race);
	size_t pos = 0;
	while(pos < allowed.size()) {
		size_t comma = allowed.find(',', pos);
		string token =
			(comma == string::npos) ? allowed.substr(pos) : allowed.substr(pos, comma - pos);
		if(normalizeRace(token) == norm_race)
			return true;
		if(comma == string::npos)
			break;
		pos = comma + 1;
	}
	return false;
}

bool PerkDatabase::meetsRequirements(const PerkDef &p, int level, const int special[7],
									 const int skills[15], const string &race,
									 int current_ranks) const {
	if(current_ranks >= p.max_ranks)
		return false;
	if(level < p.min_level)
		return false;
	if(!isRaceAllowed(p.races, race))
		return false;

	if(special) {
		for(int i = 0; i < 7; i++) {
			int req = p.minSpecial(i);
			if(req > 0 && special[i] < req)
				return false;
		}
	}

	if(p.min_skill_idx >= 0 && p.min_skill_idx < 15 && p.min_skill_val > 0) {
		if(!skills || skills[p.min_skill_idx] < p.min_skill_val)
			return false;
	}

	return true;
}

}
