// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"

// Readers for the retail Fallout Tactics mission (.mis) structures used by the map converter:
// the <entity_file> slot table (so that entity references like Actor.Hand1 or Container.Inventory
// can be resolved), the player/team alignment matrix and the retail item -> FreeFT item mapping.
namespace game::retail {

// One field of a retail <esh> record; offset/size point at the value bytes in the .mis buffer.
struct EshField {
	string name;
	int type = 0;
	int offset = 0;
	int size = 0;
};

struct Entity {
	int cls = -1; // index into EntityTable::classes; -1: empty slot
	int salt = 0;
	vector<EshField> fields;

	bool valid() const { return cls >= 0; }
	const EshField *find(Str name) const;
};

class EntityTable {
  public:
	EntityTable(CSpan<char> bytes) : m_bytes(bytes) {}

	// Parses <entity_file> (at entity_file_pos) up to end_pos (first <world_zone>).
	// Returns false if parsing stopped early; slots parsed so far are kept.
	bool parse(int entity_file_pos, int end_pos);

	int size() const { return m_slots.size(); }
	const Entity &operator[](int idx) const { return m_slots[idx]; }
	Str className(const Entity &ent) const;

	// Entity references are (salt << 16) | (slot index + 1).
	const Entity *resolve(i32 ref) const;
	const Entity *ref(const Entity &, Str field) const;

	string str(const Entity &, Str field) const;
	Maybe<int> integer(const Entity &, Str field) const;
	Maybe<float> real(const Entity &, Str field) const;
	bool flag(const Entity &, Str field) const;
	// Type-6 float vector (e.g. a ColorVector "Hair": r, g, b, amount, desat); empty if absent.
	vector<float> reals(const Entity &, Str field) const;
	// Binary <attribs> table (197 x i32, catalogue §2.0) inside a nested value such as an
	// Actor's "Attributes"; empty if the field has none.
	vector<int> attribs(const Entity &, Str field) const;
	// Integer `key` inside a nested <esh> value such as "Current Attributes" (hitPoints) or
	// a structured "Attributes" (DerivedStats maxHitPoints); searches the whole nested blob.
	Maybe<int> nestedInteger(const Entity &, Str field, Str key) const;

	// Lowercase basename without ".ent" of the entity's EntPath.
	string fileName(const Entity &) const;

  private:
	i32 readI32(int off) const;

	CSpan<char> m_bytes;
	vector<string> m_classes;
	vector<Entity> m_slots;
};

// Players (each with a team) and the team alignment matrix (+10 friend .. -10 enemy).
struct TeamTable {
	vector<int> player_team;
	vector<string> team_names;
	vector<vector<int>> alignment;

	bool parse(CSpan<char> bytes);
	// The squad is player 1; its team (1 if the map leaves it at 0 / "No Team").
	int squadTeam() const;
	// Team of a player (the squad's team for player 1). None if unknown.
	Maybe<int> teamOf(int player_index) const;
	// Alignment between the team of `player_index` and the player squad's team:
	// the lower of the two directions. None if unknown.
	Maybe<int> alignmentToSquad(int player_index) const;
};

struct ItemProto {
	const char *proto_type = nullptr;
	const char *proto_id = nullptr;
	int box_count = 0; // ammo: retail stack size (Ammo box_count), used when a map gives no Count
};

// Maps a retail item entity to its FreeFT item proto: by entity file name, then by sprite.
Maybe<ItemProto> mapItem(Str file_name, Str sprite);

// FreeFT actor proto for a retail actor sprite (e.g. "sprites/characters/MetalMale.spr").
// `default_armour` is the armour that the sprite itself shows (e.g. MetalMale -> metal_armour),
// used when the retail actor has no Armour reference.
struct ActorSpriteMapping {
	const char *proto_id = nullptr;
	const char *default_armour = nullptr;
};
Maybe<ActorSpriteMapping> mapActorSprite(Str sprite);

// True if FreeFT has an Actor_armours row "<actor>:<armour>".
bool hasActorArmour(Str actor_proto, Str armour_proto);
// Every Actor_armours row id ("<actor>:<armour>") the converter may emit.
CSpan<const char *> actorArmourRows();

}
