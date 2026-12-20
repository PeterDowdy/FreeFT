// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"
#include "game/entity.h"
#include "game/retail_formulas.h"

// Retail Fallout Tactics combat text (catalogue 4g):
//  - combat log lines in locale/game/combat.txt formats (CombatHitTarget_N, CombatMissTarget,
//    Combat*Critical*, location strings, CombatAmount*, Extra<Race>Death<Type>, pronouns)
//  - floating popups above actors: POPUP_* status strings, taunts.txt barks
//  - language filter (locale/game/badwords.txt)
// Game code reports events; the controller drains the queues each frame.
namespace game {

struct CritResult;
struct FumbleResult;

namespace combat_text {

	enum class MsgClass {
		system, // always logged (Message Flow: Very Little and up)
		combat, // hit / miss / death lines (Message Flow: Default and up)
		info,	// inconsequential FreeFT toasts (Message Flow: All)
		status, // consequential non-combat FreeFT toasts: skill / item results (Few and up)
	};
	enum class Sex { male, female, thing };

	// Message Flow option (0=Very Little, 1=Few, 2=Default, 3=All): is this class logged?
	bool passesMessageFlow(MsgClass, int message_flow);
	// Message Flow class of a FreeFT status / toast message: mission, objective, promotion and
	// save messages are system; turn / AP / ammo / enemy messages are combat; skill and item
	// results are status; UI feedback (selection, fire mode, refusals) is info.
	MsgClass classifyStatusMessage(Str text);

	// ---- pure formatting helpers (unit tested) ----
	string amountString(int damage);
	// Replaces <attacker> <target> <person> <amount> <amount_string> <location_string>
	// <critical_string> and <sex1_*> / <sex2_*> pronoun tokens.
	struct Party {
		string name;
		Sex sex = Sex::thing;
	};
	string substitute(Str templ, const Party &first, const Party *second, int amount = 0,
					  Str location = "", Str critical = "");
	// FreeFT aim zone (0 torso,1 head,2 eyes,3 arms,4 legs,5 groin) -> combat.txt location id
	int retailLocation(int aim_zone);
	string locationName(Str race, int retail_location);
	// "CombatHitTarget_N" variant 1..3 picked from the damage share of the target's max HP
	int hitVariant(int damage, int max_hp);
	string hitLine(const Party &attacker, const Party &target, int damage, int max_hp,
				   Str location, Str critical);
	string criticalHitSuffix(const CritResult &, Sex target_sex);
	string criticalMissSuffix(const FumbleResult &, Sex attacker_sex, bool dropped_weapon);
	string deathLine(const Party &person, Str race, DeathId);
	// Language filter: badwords.txt replacements (case-insensitive, spaces significant)
	string filterLanguage(Str text);

	// ---- actor classification ----
	string actorName(const class Actor *);
	Sex actorSex(const class Actor *);
	string combatRace(const class Actor *); // combat.txt race ("Humanoid", "Deathclaw", ...)
	string tauntRace(const class Actor *);	// taunts.txt prefix ("" = no barks)

	// ---- event reporting (called from game code) ----
	// Hit location of the shot about to damage target (consumed by reportDamage)
	void noteHitLocation(EntityRef attacker, EntityRef target, int aim_zone);
	// Aim zone noted for the attack in flight (0 = none / not noted)
	int pendingAimZone(EntityRef attacker, EntityRef target);
	void noteCritical(EntityRef attacker, EntityRef target, const CritResult &, int aim_zone);
	void reportDamage(const class Actor *attacker, const class Actor *target, int damage,
					  int aim_zone);
	void reportMiss(const class Actor *attacker, const class Actor *target);
	void reportCriticalMiss(const class Actor *attacker, const class Actor *target,
							const FumbleResult &, bool dropped_weapon);
	void reportDeath(const class Actor *person, DeathId);
	// Attack taunt (raised by reportDamage after an attack that did damage, BOS.exe 0x54e101)
	void reportAttack(const class Actor *attacker);
	// taunts.txt <race>_Advance / <race>_Flee barks from AI demeanour changes
	void reportAdvance(const class Actor *);
	void reportFlee(const class Actor *);
	void post(string text, MsgClass);
	void popup(EntityRef target, string text, bool is_bark = false);

	// Retail bug A20 fix: the taunt event a damaged target raises for its hit location (retail
	// combat.txt location 1..8; 0: none -> Damage): taunts.txt category and event
	std::pair<const char *, RetailTaunt> damageTaunt(int location);
	// Random taunt line for "<race>_<category>" (e.g. Generic_Missed); empty if none.
	string randomTaunt(Str race, Str category);

	// ---- consumed by the controller ----
	struct Message {
		string text;
		MsgClass cls;
	};
	struct Popup {
		EntityRef target;
		string text;
		bool is_bark = false;
	};
	vector<Message> drainMessages();
	vector<Popup> drainPopups();
	void clear();

	// Gameplay options mirrored from the Config by the controller
	void setOptions(int message_flow, bool language_filter, int violence_level);
	int violenceLevel();
	bool languageFilterOn();
}
}
