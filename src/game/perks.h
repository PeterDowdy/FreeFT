// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"

namespace game {

struct PerkDef {
	string id;
	string name;
	int min_level = 3;
	int max_ranks = 1;
	int min_str = 0;
	int min_per = 0;
	int min_end = 0;
	int min_cha = 0;
	int min_int = 0;
	int min_agi = 0;
	int min_lck = 0;
	int min_skill_idx = -1;
	int min_skill_val = 0;
	string races = "all";
	string desc;

	int minSpecial(int idx) const {
		switch(idx) {
		case 0: return min_str;
		case 1: return min_per;
		case 2: return min_end;
		case 3: return min_cha;
		case 4: return min_int;
		case 5: return min_agi;
		case 6: return min_lck;
		default: return 0;
		}
	}
};

struct TraitDef {
	string id;
	string name;
	string races = "all";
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

	// Human/Ghoul: 3 levels, Mutant/Deathclaw/Robot/Dog: 4 levels, +1 if Skilled
	static int perkLevelInterval(const string &race, bool has_skilled_trait);

	bool isRaceAllowed(const string &allowed_races, const string &race) const;
	bool meetsRequirements(const PerkDef &p, int level, const int special[7], const int skills[15],
						   const string &race, int current_ranks) const;

  private:
	void ensureLoaded() const;
	bool parseXmlDocument(const fwk::XmlDocument &doc) const;
	void loadFallback() const;

	mutable bool m_loaded = false;
	mutable vector<PerkDef> m_perks;
	mutable vector<TraitDef> m_traits;
};

}
