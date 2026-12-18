// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

// Retail Fallout Tactics campaign tables (bos.cam / campaign.txt) and helpers that resolve
// campaign keys used by mission triggers (MISSION_NAME_xx, mission_name_Bxx, bunkerNN, ...)
// to FreeFT map files.

#include "game/base.h"
#include <map>
#include <set>

namespace game::retail {

enum class LocationKind { core, special, trader };

struct Location {
	const char *map_file;  // e.g. "mission09.xml"
	const char *name_key;  // lower-case locale key, e.g. "mission_name_08"
	const char *name;	   // English name from generic_mission.txt ("" if none)
	char act;			   // mission_to_cd.txt act letter ('A'..'F', '-' if none)
	int radius;
	bool start_visited;
	bool is_bunker; // bunkers and traders (isBunker flag)
	LocationKind kind;
};

enum class ForceKind { actor, corpse, item };

struct ForceMember {
	const char *entity; // retail entity stem, e.g. "raider_04_range"
	int level;
	int chance;
	ForceKind kind;	   // corpses (Actors/Dead) and items are scenery for the encounter
	const char *sprite; // e.g. "characters/RaiderMale"
	const char *hand1;	// retail weapon entity stems
	const char *hand2;
	const char *armour;
	int hit_points;
};

struct Force {
	const char *name;
	const char *align; // critter / bad / good
	int min_units, max_units;
	bool enabled;
	char cd_code;
	int first_member, member_count;
};

struct QuartermasterEntry {
	const char *tag;
	const char *item; // retail entity stem, e.g. "berettaPistol"
	int count;		  // -1000 removes the item from stock
};

struct Recruit {
	const char *pool_tag; // tag added by "Modify RecruitPool list"
	const char *ent;
	const char *name;
	const char *desc;
	const char *rank; // retail rank id, e.g. "SeniorInitiate"
	const char *sprite;
	const char *actor_proto;
	const char *race;
	const char *armour; // retail armour entity stem (may be empty)
	int hit_points;
	int xp;
	int special[7];
	int skill_bonus[18]; // retail skill point additions, FT skill order
	int tags[4];		 // tagged skill indices, -1 terminated
};

extern const Location g_locations[];
extern const int g_location_count;
extern const char *const g_landscapes[];
extern const int g_landscape_count;
extern const ForceMember g_force_members[];
extern const Force g_forces[];
extern const int g_force_count;
extern const QuartermasterEntry g_quartermaster[];
extern const int g_quartermaster_count;
extern const Recruit g_recruits[];
extern const int g_recruit_count;

// Retail BoS rank ladder (manual p.55, misc.txt name_*): 0 = Initiate .. 12 = General.
constexpr int rank_count = 13;
const char *rankId(int idx);   // "SeniorInitiate"
const char *rankName(int idx); // "Senior Initiate"
int rankIndex(Str rank);	   // accepts id or display name; -1 if unknown

// Locations
const Location *findLocationByKey(Str key);	 // "MISSION_NAME_20", "mission_name_B03", "bunker02"
const Location *findLocationByMap(Str map); // "mission25.xml", "mission25", "Mission25.mis"
string mapForKey(Str key);					 // "" if unknown
string bunkerForAct(char act);				 // 'A' -> "bunker01.xml"; "" if none
// Where the player goes after leaving a map through its exit grid ("World Map" in retail).
// Core missions return to the bunker of their act, mission24 -> mission25 -> mission26 chain
// (Goto Mission), mission26 -> "VICTORY", tutorials are standalone ("").
string exitDestination(Str map);
// True when the location starts uncovered in the retail campaign (mission01).
bool startsUnlocked(Str map);

// Random forces
const Force *findForce(Str name);
bool forceEnabled(const Force &force, const std::map<string, int> &overrides);
// Pick an enabled force at random. Retail forces carry an act code: 'Z' forces are available
// everywhere, the others only once their family is enabled by the bunker triggers.
const Force *pickForce(const std::map<string, int> &overrides, int rand_value,
					   bool spawnable_only = true);
struct SpawnedUnit {
	const ForceMember *member;
	int level;
};
vector<SpawnedUnit> rollForceUnits(const Force &force, int rand_seed);
const char *pickLandscape(int rand_value);

// FreeFT actor proto for a retail sprite ("characters/RaiderMale"). Matches the actor and
// actor-armour proto sprites first, then a small family table; invalid when FreeFT has no
// matching actor (e.g. cockroaches, Komodo lizard).
struct ActorSpriteMatch {
	ProtoIndex actor;
	ProtoIndex armour; // armour implied by an armoured sprite (MutantArmour, ...)
};
ActorSpriteMatch actorProtoForSprite(Str sprite);
// True when every actor member of the force has a FreeFT actor proto.
bool forceSpawnable(const Force &force);

// Quartermaster stock for the tags added so far (cumulative; -1000 entries remove items).
vector<pair<string, int>> quartermasterStock(const std::set<string> &tags);

// Recruits
const Recruit *findRecruit(Str name);
vector<const Recruit *> recruitsForTags(const std::set<string> &tags);

} // namespace game::retail
