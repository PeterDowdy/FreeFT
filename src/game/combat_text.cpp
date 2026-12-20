// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/combat_text.h"

#include "game/actor.h"
#include "game/crit_table.h"
#include "game/retail_formulas.h"
#include "game/game_mode.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "sys/locale.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <mutex>
#include <random>

namespace game {
namespace combat_text {

namespace {

	vector<Message> s_messages;
	vector<Popup> s_popups;
	int s_message_flow = 2;
	bool s_language_filter = false;
	int s_violence = 2;

	struct PendingCrit {
		EntityRef attacker, target;
		string suffix;
		int aim_zone = 0;
		bool crit = false;
		bool knockout = false, knockdown = false, blind = false, cripple_arm = false,
			 cripple_leg = false, drop_weapon = false, weapon_damage = false;
		int injury_location = 0; // retail location of a crit injury (0 = none)
	};
	vector<PendingCrit> s_pending_crits;
	double s_clock = 0.0;

	std::mt19937 &rng() {
		static std::mt19937 gen(0x5eedf7u);
		return gen;
	}

	string lower(Str s) {
		string out(s);
		for(auto &c : out)
			c = (char)std::tolower((unsigned char)c);
		return out;
	}

	// combat.txt string (fallbacks keep the formats usable without locale data, e.g. in tests)
	string text(const char *key, const char *fallback) { return locale::get(key, fallback); }

	string pronoun(Sex sex, Str which) {
		const char *s = sex == Sex::male ? "Male" : sex == Sex::female ? "Female" : "Thing";
		string key = string("CombatSex") + s + string(which);
		static const std::map<string, const char *> fb = {
			{"CombatSexMaleHe", " he "},		   {"CombatSexMaleHim", " him "},
			{"CombatSexMaleHimself", " himself "}, {"CombatSexMaleHis", " his "},
			{"CombatSexFemaleHe", " she "},		   {"CombatSexFemaleHim", " her "},
			{"CombatSexFemaleHimself", " herself "}, {"CombatSexFemaleHis", " her "},
			{"CombatSexThingHe", " it "},		   {"CombatSexThingHim", " it "},
			{"CombatSexThingHimself", " itself "}, {"CombatSexThingHis", " its "},
		};
		auto it = fb.find(key);
		return text(key.c_str(), it != fb.end() ? it->second : " ");
	}

	void replaceAll(string &s, Str token, Str value) {
		size_t pos = 0;
		while((pos = s.find(token.data(), pos, token.size())) != string::npos) {
			s.replace(pos, token.size(), value.data(), value.size());
			pos += value.size();
		}
	}

	// taunts.txt has many lines per key (locale::get keeps only the first)
	const std::map<string, vector<string>> &taunts() {
		static std::map<string, vector<string>> table;
		static std::once_flag flag;
		std::call_once(flag, [] {
			std::ifstream file("data/locale/game/taunts.txt", std::ios::binary);
			if(!file)
				return;
			string line;
			while(std::getline(file, line)) {
				auto eq = line.find('='), lb = line.find('{'), rb = line.rfind('}');
				if(eq == string::npos || lb == string::npos || rb == string::npos || lb > rb ||
				   line.starts_with("//"))
					continue;
				string key = line.substr(0, eq);
				while(!key.empty() && std::isspace((unsigned char)key.back()))
					key.pop_back();
				table[key].push_back(line.substr(lb + 1, rb - lb - 1));
			}
		});
		return table;
	}

	struct BadWord {
		string from, to;
	};
	const vector<BadWord> &badWords() {
		static vector<BadWord> words;
		static std::once_flag flag;
		std::call_once(flag, [] {
			std::ifstream file("data/locale/game/badwords.txt", std::ios::binary);
			if(!file)
				return;
			string line;
			while(std::getline(file, line)) {
				auto a0 = line.find('{'), a1 = line.find('}', a0 == string::npos ? 0 : a0);
				if(a0 == string::npos || a1 == string::npos)
					continue;
				auto b0 = line.find('{', a1), b1 = line.find('}', b0 == string::npos ? 0 : b0);
				if(b0 == string::npos || b1 == string::npos)
					continue;
				words.push_back({lower(Str(line).substr(a0 + 1, a1 - a0 - 1)),
								 line.substr(b0 + 1, b1 - b0 - 1)});
			}
		});
		return words;
	}

	bool isPC(const Actor *actor) {
		auto *sp = SinglePlayerMode::activeInstance();
		if(!sp || !actor)
			return false;
		return sp->isValidIndex(sp->findPC(actor->ref()));
	}

	// Retail taunt timer per controller (Controller+0x264 / +0x268): last taunt time and unit.
	struct TauntState {
		double last_time = -1e9;
		int last_unit = -1;
	};
	std::map<int, TauntState> s_taunt_state; // faction -> state

	double tauntClock() {
		if(auto *sp = SinglePlayerMode::activeInstance())
			return sp->worldTime();
		return s_clock;
	}

	// Controller vfunc 0x238 = 0x52ac10: chance = clamp(p x 0.5 x (now - last - 2 s), 0, 1),
	// x 0.25 when the same unit taunted last.
	bool barkReady(const Actor *actor, RetailTaunt taunt) {
		if(!actor)
			return false;
		auto &state = s_taunt_state[actor->factionId()];
		double now = tauntClock();
		bool same_unit = state.last_unit == actor->ref().index();
		float chance =
			retailTauntChance(retailTauntBaseChance(taunt), now - state.last_time, same_unit);
		std::uniform_real_distribution<float> dist(0.0f, 1.0f);
		if(chance <= 0.0f || dist(rng()) >= chance)
			return false;
		state.last_time = now;
		state.last_unit = actor->ref().index();
		return true;
	}

	void bark(const Actor *actor, Str category, RetailTaunt taunt) {
		if(!actor || actor->isDead() || isPC(actor))
			return;
		string race = tauntRace(actor);
		if(race.empty() || !barkReady(actor, taunt))
			return;
		string line = randomTaunt(race, category);
		if(line.empty() && category == "Missed")
			line = randomTaunt(race, "Miss");
		if(!line.empty())
			popup(actor->ref(), line, true);
	}

	const char *s_location_popups[9] = {
		"",
		"POPUP_injuryTorso",
		"POPUP_injuryHead",
		"POPUP_injuryEyes",
		"POPUP_injuryRightArm",
		"POPUP_injuryLeftArm",
		"POPUP_injuryGroin",
		"POPUP_injuryLeftLeg",
		"POPUP_injuryRightLeg",
	};
	const char *s_popup_fallback[9] = {"",			"Winded",	"Concussed", "Blinded", "Crippled",
									   "Crippled", "Winded", "Crippled", "Crippled"};

}

bool passesMessageFlow(MsgClass cls, int flow) {
	// gui_text optionsGameHelp_messageFlow_1..4: "System messages only." / "No combat
	// messages." / "No inconsequential messages." / "All messages."
	switch(cls) {
	case MsgClass::system:
		return true;
	case MsgClass::status:
		return flow >= 1;
	case MsgClass::combat:
		return flow >= 2;
	case MsgClass::info:
		return flow >= 3;
	}
	return true;
}

MsgClass classifyStatusMessage(Str text) {
	string low(text);
	for(auto &c : low)
		c = (char)tolower((unsigned char)c);
	auto has = [&](const char *key) { return low.find(key) != string::npos; };
	auto starts = [&](const char *key) { return low.rfind(key, 0) == 0; };

	static const char *s_system[] = {
		"mission",	  "objective",	   "promoted",		"advanced to level", "level up",
		"saved",	  "save campaign", "saving only",	"warning:",			 "[radio]",
		"special encounter", "gather your squad", "reinforcements", "reputation",
		"received item", "selected perk", "trait", "quartermaster", "joined the squad"};
	for(auto *key : s_system)
		if(has(key))
			return MsgClass::system;

	static const char *s_combat[] = {"enemy",		  "enemies",	"turn",			 " ap",
									 "out of ammo",	  "overwatch",	"sentry",		 "cannon",
									 "mine",		  "unconscious", "revived",		 "weapon",
									 "attack mode",	  "took ",		"critical",		 "radiation zone",
									 "reload"};
	for(auto *key : s_combat)
		if(has(key))
			return MsgClass::combat;

	static const char *s_info_prefix[] = {"selected ", "fire mode", "aim zone", "camera zoom",
										  "no ",	   "nothing",	"need ",	"requires",
										  "moving into", "select target", "inventory full",
										  "cannot",	   "fog of war", "hud ",	"interface"};
	for(auto *key : s_info_prefix)
		if(starts(key))
			return MsgClass::info;
	if(has("is not locked") || has("already") || has("does not require") || has("only works") ||
	   has("immune") || has("must be used") || has("not currently"))
		return MsgClass::info;

	return MsgClass::status;
}

string amountString(int damage) {
	if(damage <= 0)
		return text("CombatAmountNoDamage", "no points of damage");
	if(damage == 1)
		return text("CombatAmountSingleDamage", "1 point of damage");
	string out = text("CombatAmountMultipleDamage", "<amount> points of damage");
	replaceAll(out, "<amount>", toString(damage));
	return out;
}

string substitute(Str templ, const Party &first, const Party *second, int amount, Str location,
				  Str critical) {
	string out(templ);
	// <critical_string> first: it carries its own pronoun tokens
	replaceAll(out, "<critical_string>", critical);
	replaceAll(out, "<amount_string>", amountString(amount));
	replaceAll(out, "<amount>", toString(amount));
	replaceAll(out, "<location_string>", location);
	replaceAll(out, "<attacker>", first.name);
	replaceAll(out, "<person>", first.name);
	if(second)
		replaceAll(out, "<target>", second->name);
	for(int idx = 1; idx <= 2; idx++) {
		const Party *p = idx == 1 ? &first : second;
		if(!p)
			continue;
		static const char *words[] = {"he", "him", "himself", "his", "other1", "other2"};
		static const char *keys[] = {"He", "Him", "Himself", "His", "Other1", "Other2"};
		for(int w = 0; w < 6; w++)
			replaceAll(out, "<sex" + toString(idx) + "_" + words[w] + ">", pronoun(p->sex, keys[w]));
	}
	return out;
}

int retailLocation(int aim_zone) {
	// combat.txt: 01 torso, 02 head, 03 eyes, 04 right arm, 05 left arm, 06 groin,
	// 07 left leg, 08 right leg; zone 6 = aimed Torso (crit_table.h aim_zone_aimed_torso)
	static const int map[7] = {1, 2, 3, 4, 7, 6, 1};
	return map[clamp(aim_zone, 0, 6)];
}

string locationName(Str race, int loc) {
	static const char *fb[9] = {"",			 "torso", "head",	  "eyes",	 "right arm",
								"left arm", "groin", "left leg", "right leg"};
	loc = clamp(loc, 1, 8);
	string key = "CombatLocation" + string(race) + "0" + toString(loc);
	string val = locale::get(key.c_str(), "");
	if(val.empty())
		val = locale::get(("CombatLocationHumanoid0" + toString(loc)).c_str(), fb[loc]);
	while(!val.empty() && val.back() == ' ')
		val.pop_back();
	return val;
}

int hitVariant(int damage, int max_hp) {
	// BOS.exe 0x621900 picks string variant trunc((Size - 1) * min(x, 1) + 0.5) + 1 with
	// x = damage * 0.0125 (= damage / 80, 0x6229c7); CombatHitTarget_Size = 3, so _1 below 20
	// damage, _2 from 20, _3 from 60, whatever the target's max HP. MEASURED (retail_lab FINDINGS
	// R2.24): _1 at 16, 19; _2 at 20..58 (same at max HP 60 and 330); _3 at 64..79.
	(void)max_hp;
	constexpr int size = 3;
	float x = std::min(float(std::max(damage, 0)) * 0.0125f, 1.0f);
	return int(double(size - 1) * double(x) + 0.5) + 1;
}

string hitLine(const Party &attacker, const Party &target, int damage, int max_hp, Str location,
			   Str critical) {
	bool crit = !critical.empty();
	string templ;
	if(!location.empty()) {
		templ = crit ? text("CombatCriticalHitTargetLocation",
							"<attacker> critically hit <target> in the <location_string> for "
							"<amount_string><critical_string>.") :
					   text("CombatHitTargetLocation",
							"<attacker> hit <target> in the <location_string> for <amount_string>.");
	} else if(crit) {
		templ = text("CombatCriticalHitTarget",
					 "<attacker> critically hit <target> for <amount_string><critical_string>.");
	} else {
		static const char *fb[3] = {
			"<attacker> hit <target> for <amount_string>.",
			"<attacker> really hit <target> hard, inflicting <amount_string>.",
			"<attacker> smacked the living shit out of <target> doing <amount_string>."};
		int v = hitVariant(damage, max_hp);
		templ = text(("CombatHitTarget_" + toString(v)).c_str(), fb[v - 1]);
	}
	// The critical suffix describes the target (pronouns -> <sex2_*>)
	string crit_txt(critical);
	replaceAll(crit_txt, "<sex1_", "<sex2_");
	return substitute(templ, attacker, &target, damage, location, crit_txt);
}

string criticalHitSuffix(const CritResult &cr, Sex) {
	vector<string> parts;
	if(cr.armor_bypass > 0.0f)
		parts.push_back(text("CriticalHitBypassArmour", " bypassing<sex1_his>defenses"));
	if(cr.instant_kill)
		parts.push_back(text("CriticalHitMegaDamage", " tearing<sex1_him>to pieces"));
	else if(cr.dmg_mult >= 2.0f || cr.double_damage)
		parts.push_back(text("CriticalHitDoubleDamage", " scoring a wicked hit"));
	if(cr.knockout)
		parts.push_back(text("CriticalHitKnockout", " knocking<sex1_him>unconscious"));
	else if(cr.knockdown)
		parts.push_back(text("CriticalHitKnockOver", " smashing<sex1_him>to the ground"));
	if(cr.weapon_damage)
		parts.push_back(text("CriticalHitWeaponDamage", " destroying<sex1_his>means of attack"));
	else if(cr.drop_weapon)
		parts.push_back(text("CriticalHitDropWeapon",
							 " neatly smacking<sex1_his>weapon out of<sex1_his>hands"));
	string out;
	for(size_t i = 0; i < parts.size(); i++) {
		if(i > 0)
			out += text("CriticalHitMultiple", ", and");
		out += parts[i];
	}
	return out;
}

string criticalMissSuffix(const FumbleResult &fr, Sex, bool dropped_weapon) {
	vector<string> parts;
	if(fr.drop_weapon && dropped_weapon)
		parts.push_back(text("CriticalMissDropWeapon", " dropping<sex1_his>weapon"));
	if(fr.lose_ammo)
		parts.push_back(text("CriticalMissLoseAmmo", " losing<sex1_his>ammo"));
	if(fr.drop_ammo)
		parts.push_back(text("CriticalMissDropAmmo", " dropping all<sex1_his>ammo"));
	if(fr.weapon_jam)
		parts.push_back(text("CriticalMissWeaponDamage", " damaging<sex1_his>weapon"));
	if(fr.self_hit)
		parts.push_back(text("CriticalMissHitSelf", " hitting<sex1_himself>"));
	if(fr.critical_self)
		parts.push_back(text("CriticalMissCriticalSelf", " critically hitting<sex1_himself>!"));
	if(fr.lose_turn || fr.lose_ap)
		parts.push_back(text("CriticalMissLoseAP", " stumbling badly"));
	if(parts.empty())
		parts.push_back(text("CriticalMissFumble", " must have been something in<sex1_his>eye"));
	string out;
	for(size_t i = 0; i < parts.size(); i++) {
		if(i > 0)
			out += text("CriticalHitMultiple", ", and");
		out += parts[i];
	}
	return out;
}

string deathLine(const Party &person, Str race, DeathId death) {
	static const EnumMap<DeathId, const char *> suffix = {
		{"", "Bighole", "Cutinhalf", "Electrify", "Explode", "Fire", "Melt", "Riddled"}};
	string val = locale::get(("Extra" + string(race) + "Death" + suffix[death]).c_str(), "");
	if(val.empty())
		val = locale::get(("Extra" + string(race) + "Death").c_str(), "");
	if(val.empty())
		val = locale::get((string("ExtraHumanoidDeath") + suffix[death]).c_str(), "");
	if(val.empty())
		val = text("ExtraHumanoidDeath", "<person> was killed.");
	return substitute(val, person, nullptr);
}

string filterLanguage(Str input) {
	const auto &words = badWords();
	if(words.empty())
		return string(input);
	string padded = " " + string(input) + " ";
	string low = lower(padded);
	for(const auto &w : words) {
		if(w.from.empty())
			continue;
		size_t pos = 0;
		while((pos = low.find(w.from, pos)) != string::npos) {
			string repl = w.to;
			// keep the capitalisation of the first letter
			for(size_t i = 0; i < repl.size() && pos + i < padded.size(); i++) {
				if(std::isalpha((unsigned char)repl[i])) {
					if(std::isupper((unsigned char)padded[pos + i]))
						repl[i] = (char)std::toupper((unsigned char)repl[i]);
					break;
				}
			}
			padded.replace(pos, w.from.size(), repl);
			low.replace(pos, w.from.size(), lower(repl));
			pos += repl.size();
		}
	}
	return padded.substr(1, padded.size() - 2);
}

string actorName(const Actor *actor) {
	if(!actor)
		return "Unknown";
	if(const auto *sp = SinglePlayerMode::activeInstance()) {
		if(const PlayableCharacter *pc = sp->pc(sp->findPC(actor->ref())))
			return pc->character().name();
	}
	// Retail: the unit's .ent / .mis "Display Name" through characters.txt (name_CORE_raider =
	// "Raider"), the same name as the hover label (controller.cpp formatActorDisplayName)
	if(!actor->retailDisplayName().empty())
		if(const char *name = locale::get(("name_" + actor->retailDisplayName()).c_str(), nullptr);
		   name && *name)
			return name;
	string raw = actor->proto().id;
	string low = lower(raw);
	if(low.find("dummy") != string::npos || lower(actor->tag()).find("dummy") != string::npos)
		return "Dummy";
	string out;
	bool cap = true;
	for(char c : raw) {
		if(c == '_' || c == '-' || c == ' ') {
			out.push_back(' ');
			cap = true;
		} else {
			out.push_back(cap ? (char)std::toupper((unsigned char)c) : c);
			cap = false;
		}
	}
	return out.empty() ? string("Unknown") : out;
}

string combatRace(const Actor *actor) {
	if(!actor)
		return "Humanoid";
	string id = lower(actor->proto().id);
	auto has = [&](const char *s) { return id.find(s) != string::npos; };
	if(has("egg"))
		return "DeathclawEgg";
	if(has("deathclaw") || has("bdc") || has("mdc") || has("sdc"))
		return "Deathclaw";
	if(has("wasp"))
		return "Wasp";
	if(has("scorpion"))
		return "Radscorpion";
	if(has("rat"))
		return "GiantRat";
	if(has("brahmin"))
		return "Brahmin";
	if(has("dog") || has("wolf"))
		return "Dog";
	if(has("lizard") || has("komodo"))
		return "Komodo";
	if(has("roach"))
		return "Cockroach";
	if(has("behemoth"))
		return "RobotBehemoth";
	if(has("robot"))
		return "RobotHumanoid";
	return "Humanoid";
}

Sex actorSex(const Actor *actor) {
	if(!actor)
		return Sex::thing;
	string id = lower(actor->proto().id);
	if(id.find("female") != string::npos)
		return Sex::female;
	return combatRace(actor) == "Humanoid" ? Sex::male : Sex::thing;
}

string tauntRace(const Actor *actor) {
	if(!actor)
		return "";
	// Retail: the unit's BaseAI "Taunts", "Racial" = the race table's taunt (0x52ac10 ->
	// 0x61f550), passed by the converter / the random encounter spawn
	if(const string &taunt = actor->retailTaunt(); !taunt.empty())
		return taunt == "None" ? string() : taunt;
	// FreeFT actors without retail data: guess the race from the proto id
	string id = lower(actor->proto().id);
	auto has = [&](const char *s) { return id.find(s) != string::npos; };
	string race = combatRace(actor);
	if(race == "Deathclaw")
		return "Deathclaw";
	if(race.starts_with("Robot"))
		return "Robot";
	if(race != "Humanoid")
		return "";
	if(has("mutant") || has("beastlord"))
		return "Mutant";
	if(has("ghoul"))
		return "Ghoul";
	if(has("tribal"))
		return "Tribal";
	if(has("reaver"))
		return "Reaver";
	if(has("dummy"))
		return "";
	if(has("citizen") || has("vault"))
		return "Wimpy";
	return "Generic";
}

string randomTaunt(Str race, Str category) {
	const auto &tab = taunts();
	auto it = tab.find(string(race) + "_" + string(category));
	if(it == tab.end() || it->second.empty())
		return "";
	std::uniform_int_distribution<int> dist(0, (int)it->second.size() - 1);
	return it->second[dist(rng())];
}

void post(string msg, MsgClass cls) {
	if(msg.empty())
		return;
	s_messages.push_back({std::move(msg), cls});
	if(s_messages.size() > 256)
		s_messages.erase(s_messages.begin());
}

void popup(EntityRef target, string msg, bool is_bark) {
	if(!target || msg.empty())
		return;
	if(s_language_filter)
		msg = filterLanguage(msg);
	s_popups.push_back({target, std::move(msg), is_bark});
	if(s_popups.size() > 64)
		s_popups.erase(s_popups.begin());
}

namespace {
	PendingCrit &pendingFor(EntityRef attacker, EntityRef target) {
		for(auto &p : s_pending_crits)
			if(p.attacker == attacker && p.target == target)
				return p;
		if(s_pending_crits.size() >= 16)
			s_pending_crits.erase(s_pending_crits.begin());
		s_pending_crits.push_back({});
		s_pending_crits.back().attacker = attacker;
		s_pending_crits.back().target = target;
		return s_pending_crits.back();
	}
}

int pendingAimZone(EntityRef attacker, EntityRef target) {
	for(const auto &p : s_pending_crits)
		if(p.attacker == attacker && p.target == target)
			return p.aim_zone;
	return 0;
}

void noteHitLocation(EntityRef attacker, EntityRef target, int aim_zone) {
	pendingFor(attacker, target).aim_zone = aim_zone;
}

void noteCritical(EntityRef attacker, EntityRef target, const CritResult &cr, int aim_zone) {
	PendingCrit &pc = pendingFor(attacker, target);
	pc.crit = true;
	pc.suffix = criticalHitSuffix(cr, Sex::thing);
	pc.aim_zone = aim_zone;
	pc.knockout = cr.knockout;
	pc.knockdown = cr.knockdown;
	pc.blind = cr.blind;
	pc.cripple_arm = cr.cripple_arm;
	pc.cripple_leg = cr.cripple_leg;
	pc.drop_weapon = cr.drop_weapon;
	pc.weapon_damage = cr.weapon_damage;
	pc.injury_location = cr.injury ? (int)cr.location : 0;
}

void reportDamage(const Actor *attacker, const Actor *target, int damage, int aim_zone) {
	if(!target)
		return;
	PendingCrit crit;
	bool is_crit = false;
	for(size_t i = 0; i < s_pending_crits.size(); i++) {
		const auto &p = s_pending_crits[i];
		if(p.target == target->ref() && (!attacker || p.attacker == attacker->ref())) {
			crit = p;
			is_crit = p.crit;
			aim_zone = p.aim_zone;
			s_pending_crits.erase(s_pending_crits.begin() + i);
			break;
		}
	}
	Party tgt{actorName(target), actorSex(target)};
	if(!attacker) {
		Party none{"Something", Sex::thing};
		post(substitute(text("CombatHitTarget_1", "<attacker> hit <target> for <amount_string>."),
						none, &tgt, damage),
			 MsgClass::combat);
		return;
	}
	Party att{actorName(attacker), actorSex(attacker)};
	int zone = aim_zone;
	string location = zone != 0 ? locationName(combatRace(target), retailLocation(zone)) : "";
	int max_hp = target->maxHitPoints() > 0 ? target->maxHitPoints() :
											  target->proto().actor->hit_points;
	string line;
	if(attacker == target) {
		string templ = is_crit ? text("CombatCriticalHitSelf", "<attacker> critically hit"
															   "<sex1_himself>for <amount_string>"
															   "<critical_string>.") :
								 text("CombatHitSelf",
									  "<attacker> hit<sex1_himself>for <amount_string>.");
		line = substitute(templ, att, nullptr, damage, "", is_crit ? Str(crit.suffix) : Str(""));
	} else {
		line = hitLine(att, tgt, damage, max_hp, location, is_crit ? Str(crit.suffix) : Str(""));
	}
	post(line, MsgClass::combat);

	// POPUP_* status text over the target
	if(is_crit && !target->isDead()) {
		if(crit.knockout)
			popup(target->ref(), text("POPUP_knockOut", "Knocked Out"));
		if(crit.weapon_damage)
			popup(target->ref(), text("POPUP_weaponDamage", "Damaged Weapon"));
		else if(crit.drop_weapon)
			popup(target->ref(), text("POPUP_dropWeapon", "Dropped Weapon"));
		int loc = crit.injury_location;
		if(loc > 0 && loc < 9)
			popup(target->ref(), text(s_location_popups[loc], s_popup_fallback[loc]));
	}

	// After an attack that did damage the attacker may taunt (0x54e101)
	if(damage > 0 && attacker != target)
		bark(attacker, "Attack", RetailTaunt::attack);
	// Retail bug A20: 0x52ac10's Damage and hit-location events (4..10) had no caller; fixed:
	// the target raises its hit location, else Damage
	if(damage > 0 && attacker != target && !target->isDead()) {
		auto event = damageTaunt(zone != 0 ? retailLocation(zone) : 0);
		bark(target, event.first, event.second);
	}
}

std::pair<const char *, RetailTaunt> damageTaunt(int location) {
	using T = RetailTaunt;
	switch(location) {
	case 1:
		return {"Torso", T::torso};
	case 2:
		return {"Head", T::head};
	case 3:
		return {"Eyes", T::eyes};
	case 4:
	case 5:
		return {"Arm", T::arm};
	case 6:
		return {"Groin", T::groin};
	case 7:
	case 8:
		return {"Leg", T::leg};
	}
	return {"Damage", T::damage};
}

void reportMiss(const Actor *attacker, const Actor *target) {
	if(!attacker)
		return;
	Party att{actorName(attacker), actorSex(attacker)};
	if(target) {
		Party tgt{actorName(target), actorSex(target)};
		post(substitute(text("CombatMissTarget", "<attacker> missed <target>."), att, &tgt),
			 MsgClass::combat);
		bark(target, "Missed", RetailTaunt::missed);
	} else {
		post(substitute(text("CombatMiss", "<attacker> missed."), att, nullptr), MsgClass::combat);
	}
}

void reportCriticalMiss(const Actor *attacker, const Actor *target, const FumbleResult &fr,
						bool dropped_weapon) {
	if(!attacker)
		return;
	Party att{actorName(attacker), actorSex(attacker)};
	string suffix = criticalMissSuffix(fr, att.sex, dropped_weapon);
	string line;
	if(target) {
		Party tgt{actorName(target), actorSex(target)};
		line = substitute(text("CombatCriticalMissTarget",
							   "<attacker> critically missed <target><critical_string>."),
						  att, &tgt, 0, "", suffix);
	} else {
		line = substitute(text("CombatCriticalMiss", "<attacker> critically missed<critical_string>"),
						  att, nullptr, 0, "", suffix);
	}
	post(line, MsgClass::combat);
	if(fr.drop_weapon && dropped_weapon)
		popup(attacker->ref(), text("POPUP_dropWeapon", "Dropped Weapon"));
	else if(fr.weapon_jam)
		popup(attacker->ref(), text("POPUP_weaponDamage", "Damaged Weapon"));
}

void reportDeath(const Actor *person, DeathId death) {
	if(!person)
		return;
	Party p{actorName(person), actorSex(person)};
	post(deathLine(p, combatRace(person), death), MsgClass::combat);
	s_pending_crits.erase(std::remove_if(s_pending_crits.begin(), s_pending_crits.end(),
										 [&](const PendingCrit &c) {
											 return c.target == person->ref();
										 }),
						  s_pending_crits.end());
}

// Retail base chances (0x52ac10): Advance 0.4, Attack 0.2, Missed 0.3, Flee 0.8
void reportAttack(const Actor *attacker) { bark(attacker, "Attack", RetailTaunt::attack); }
void reportAdvance(const Actor *actor) { bark(actor, "Advance", RetailTaunt::advance); }
void reportFlee(const Actor *actor) { bark(actor, "Flee", RetailTaunt::flee); }

vector<Message> drainMessages() {
	s_clock += 1.0 / 30.0; // coarse UI clock for bark cooldowns (drained once per frame)
	vector<Message> out;
	out.swap(s_messages);
	return out;
}

vector<Popup> drainPopups() {
	vector<Popup> out;
	out.swap(s_popups);
	return out;
}

void clear() {
	s_messages.clear();
	s_popups.clear();
	s_pending_crits.clear();
	s_taunt_state.clear();
}

void setOptions(int message_flow, bool language_filter, int violence_level) {
	s_message_flow = message_flow;
	s_language_filter = language_filter;
	s_violence = violence_level;
}

int violenceLevel() { return s_violence; }
bool languageFilterOn() { return s_language_filter; }

}
}
