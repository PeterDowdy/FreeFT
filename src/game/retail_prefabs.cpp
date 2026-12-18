// This file is part of FreeFT. See license.txt for details.

#include "game/retail_prefabs.h"

#include "game/single_player_mode.h"
#include "sys/locale.h"

namespace game {

namespace {
	constexpr int sk(SkillId id) { return (int)id; }

	// entities.jsonl Special/prefab/prefab<N>.ent: Attributes Stats / Traits.age / Skills tg* /
	// OTraits (prefab1 is stored binary: attribs 0-6 SPECIAL, 14 age, tag bytes 0, 4, 5).
	// Every prefab is a 19-year-old human with a 40-point SPECIAL.
	const RetailPrefab s_prefabs[] = {
		{"CORE_prefab1", "Mick",
		 "Mick is not the brightest tool in the box, which is probably why he volunteered for the "
		 "BOS. They took him because he is handy with a gun.  Reasonably strong and agile, he has "
		 "the potential to become a good frontline soldier.",
		 false, 19, {8, 5, 7, 3, 5, 8, 4},
		 {sk(SkillId::small_guns), sk(SkillId::melee), sk(SkillId::throwing)}, {nullptr, nullptr}},
		{"CORE_prefab2", "Snake",
		 "Snake was found wandering the wastelands by Brotherhood scouts.  It transpired that there "
		 "had been a spate of robberies in his old village. Snake was the culprit.  He had two "
		 "choices; starve to death in the wastelands or have both hands removed.  It turns out he "
		 "has a third choice, serve the BOS.",
		 false, 19, {5, 7, 5, 4, 6, 8, 5},
		 {sk(SkillId::melee), sk(SkillId::sneak), sk(SkillId::steal)}, {"Small Frame", "Night Person"}},
		{"CORE_prefab3", "Peter",
		 "Peter trained under his father who was a medicine man for a small village.  One day he "
		 "was out of the village gathering herbs when the raiders attacked the village and wiped "
		 "out his family.  He now heals for the BOS in the hope that they will make the raiders "
		 "feel some of his pain.",
		 false, 19, {5, 6, 5, 6, 8, 6, 4},
		 {sk(SkillId::small_guns), sk(SkillId::first_aid), sk(SkillId::doctor)}, {"Good Natured", "Gifted"}},
		{"CORE_prefab4", "Betty",
		 "Betty is the youngest of a family of 10.  She inherited her mother's good looks and "
		 "steady hand, but also her father's exceptional eyesight.  She is a gifted markswoman at "
		 "range, but lacks the fast reactions needed for close quarter combat.",
		 true, 19, {4, 8, 5, 8, 6, 4, 5},
		 {sk(SkillId::small_guns), sk(SkillId::traps), sk(SkillId::outdoorsman)}, {"Finesse", "Skilled"}},
		{"CORE_prefab5", "Wilma",
		 "Wilma is the oldest of a family of 10 and specialises in the martial arts. She is only a "
		 "novice in most disciplines but already knows a hundred ways to kill a man. Coupled with "
		 "an exceptionally light step she can get in and kill when most heavier stronger men would "
		 "fail.",
		 true, 19, {8, 5, 6, 5, 5, 6, 5},
		 {sk(SkillId::unarmed), sk(SkillId::melee), sk(SkillId::throwing)}, {"Small Frame", "Finesse"}},
	};
}

CSpan<RetailPrefab> retailPrefabs() { return s_prefabs; }

string retailPrefabName(const RetailPrefab &p) {
	return locale::get((string("name_") + p.key).c_str(), p.name);
}

string retailPrefabStory(const RetailPrefab &p) {
	string out = locale::get((string("desc_") + p.key).c_str(), p.story);
	size_t first = out.find_first_not_of(' '), last = out.find_last_not_of(' ');
	return first == string::npos ? string() : out.substr(first, last - first + 1);
}

SoldierRPG retailPrefabSoldier(const RetailPrefab &p) {
	SoldierRPG rpg;
	rpg.str = p.special[0];
	rpg.per = p.special[1];
	rpg.end = p.special[2];
	rpg.cha = p.special[3];
	rpg.intel = p.special[4];
	rpg.agi = p.special[5];
	rpg.lck = p.special[6];
	rpg.race = "human";
	rpg.actor_proto = p.female ? "female" : "male";
	rpg.portrait_icon = p.key;
	rpg.tag_skills = {p.tags[0], p.tags[1], p.tags[2]};
	for(auto *t : p.traits)
		if(t)
			rpg.traits.emplace_back(t);
	SinglePlayerMode::finalizeNewSoldier(rpg);
	return rpg;
}

}
