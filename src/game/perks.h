// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"

namespace game {

// Perk record mirroring the retail BOS.exe perk table (@0x4a4500, catalogue §1.5)
struct PerkDef {
	static constexpr int below_racial_max = -1000;

	string id;
	string name;
	int retail_index = -1;
	int min_level = 3;
	int max_ranks = 1;
	bool disabled = false; // retail rank -1: never offered
	// Retail SPECIAL requirement: N > 0 at least N, N < 0 must be under |N|,
	// below_racial_max: stat must be below the racial maximum
	int special_req[7] = {0, 0, 0, 0, 0, 0, 0};
	// Skill requirements (SkillId order); skill_op: 0/1 = OR, 2 = AND
	int skill1 = -1, skill1_val = 0;
	int skill2 = -1, skill2_val = 0;
	int skill_op = 0;
	string effect_stat;
	int effect_amount = 0;
	string exclude_races; // retail race names, substring match
	string only_race;
	string races = "all"; // legacy FreeFT allow-list
	string desc;

	int minSpecial(int idx) const {
		return idx >= 0 && idx < 7 && special_req[idx] > 0 ? special_req[idx] : 0;
	}
};

struct TraitDef {
	string id;
	string name;
	string races = "all";
	bool racial = false;
	string desc;
};

class PerkDatabase {
  public:
	static PerkDatabase &instance();

	PerkDatabase() = default;

	bool loadFromFile(const string &path);

	const vector<PerkDef> &allPerks() const;
	const vector<TraitDef> &allTraits() const;
	const PerkDef *findPerk(const string &name) const;
	const TraitDef *findTrait(const string &name) const;

	// Retail levels per perk: Human 3, Ghoul/Mutant/Deathclaw 4, Dog 2, Robot 99 (never); +1 Skilled
	static int perkLevelInterval(const string &race, bool has_skilled_trait);

	// Retail skill name (e.g. "firstAid") -> SkillId index, -1 if unknown
	static int retailSkillIndex(const string &name);
	// FreeFT race id -> retail race name (Human, Ghoul, Mutant, Deathclaw, RobotHumanoid, Dog)
	static const char *retailRaceName(const string &race);

	bool isRaceAllowed(const string &allowed_races, const string &race) const;
	bool isPerkRaceAllowed(const PerkDef &p, const string &race) const;
	// Retail eligibility (exe 0x60ec70). special = current stats, racial_max = race maxima,
	// skills = all 18 skills in SkillId order.
	bool meetsRequirements(const PerkDef &p, int level, const int special[7],
						   const int racial_max[7], const int skills[18], const string &race,
						   int current_ranks) const;

  private:
	void ensureLoaded() const;
	bool parseXmlDocument(const fwk::XmlDocument &doc) const;
	void loadFallback() const;

	mutable bool m_loaded = false;
	mutable vector<PerkDef> m_perks;
	mutable vector<TraitDef> m_traits;
};

}
