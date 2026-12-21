// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.
//
// Retail Fallout Tactics multiplayer server options (bos.cfg net.* / game.* keys,
// gui_text optionsNet_*) and the multiplayer map table (<mph> headers of the 12 retail MP
// missions, see tools/extract_mp_maps.py). Catalogue §6.2-6.5.

#pragma once

#include "game/base.h"
#include "game/chr_format.h"
#include "game/inventory.h"
#include <array>

namespace game {

// Retail <mph> game types
enum class MpGameType { skirmish = 1, assault = 2, ctf = 3, scavenger = 4 };

// FreeFT DeathMatchServer mode name for a retail game type
const char *mpModeForGameType(int type);
// Retail game type for a FreeFT mode name (deathmatch/team_deathmatch -> skirmish)
int mpGameTypeForMode(Str mode);
// Retail label used for the points limit: Frags / Points / Caps / Items
const char *mpPointsLimitLabel(int type);

struct MpMapInfo {
	string file;			// relative to data/maps/, e.g. "Assault/Lost Vault.xml"
	int type = 1;			// MpGameType
	int max_players = 16;
	vector<string> teams; // retail team name keys (team_defenders, Team 1, ...)
	string name_key, desc_key, author;
};

// data/mp_maps.xml (empty if missing)
const vector<MpMapInfo> &mpMapInfos();
const MpMapInfo *findMpMap(Str map_name);

// Retail premade character pool (tables/mplayer.txt, see tools/extract_mp_pool.py)
const vector<CustomSoldierDef> &mpPremadePool();
// Retail MP store item entity paths (tables/multiplayer items.txt)
const vector<string> &mpStoreItems();
// Pool soldier with the same sheet, or nullptr (net.customChars off allows only these)
const CustomSoldierDef *findPremade(const CustomSoldierDef &);
// ui26: a pool premade of the sheet's race whose SPECIAL is the sheet's without the review
// sheet's Gain perks (a leveled premade: the Display Name does not travel on the wire).
// Premades keep retail's SPECIAL, which may lie outside the creator's limits (mp_br01 ST 9 +
// Bruiser = 11)
const CustomSoldierDef *premadeSpecialOrigin(const CustomSoldierDef &);
// ui24: a portrait a sheet may carry: one of the retail creator's choices for its race and sex
// (0x45b650) or a premade's own (its .chr Display Name); anything else (or none) becomes the
// creator's default (mpDefaultPortrait). The server applies it to every received sheet.
string mpValidPortrait(const CustomSoldierDef &);

// MP store category of a retail item path: the folder under entities/items/ or
// entities/weapons/ (Ammo, Armor, Drinks, Drugs, Enhancers, Food, Pistols, Rifles, ...)
string mpItemCategory(Str item_path);
// Store categories in data order
vector<string> mpStoreCategories();
// FreeFT item proto of a retail item entity path (invalid if unmapped / not loaded) and the
// count of one store purchase (ammo: retail box size)
ProtoIndex mpItemProto(Str item_path, int *count = nullptr);
// Display name (FreeFT proto name, else the entity file name) and retail ValueBase
string mpItemName(Str item_path);
int mpItemValue(Str item_path);
// Points for a soldier (retail unit cost, BOS.exe 0x4d8230): trunc((character value +
// ValueBase x count of all its items) / 10). Store purchases cost trunc(ValueBase / 10) x count
// (mpItemValue, 0x630a90).
int mpSoldierCost(const CustomSoldierDef &);
// Stack count / retail unit ValueBase of items[n]: the kit's (item_counts / item_values), else
// 1 (an ammo box for ammo) / the store .ent value
int mpItemCount(const CustomSoldierDef &, int n);
int mpItemUnitValue(const CustomSoldierDef &, int n);
// Sets item_counts / item_values from the premade kit for the items that match it (in order);
// store purchases and non-pool soldiers get the defaults. The server applies it to every
// received soldier so a client cannot change kit counts.
void mpApplyKitStacks(CustomSoldierDef &);
// Inserts `item` at items[idx] with its count / unit value (0: default); counts / values stay
// aligned, hand indices are not changed
void mpInsertSoldierItem(CustomSoldierDef &, int idx, const string &item, int count = 0,
						 int value = 0);
// A pool soldier whose kit differs from its premade kit (items bought or sold in the store)
bool mpStoreChanged(const CustomSoldierDef &);
// Empty if every item is a store item or part of the soldier's premade kit; else the offender
string mpInvalidItem(const CustomSoldierDef &);
// Inventory from the soldier's retail items for `actor_proto`: first weapon equipped with
// matching ammo, first armour that the actor sprite can show. Empty if nothing maps.
ActorInventory mpSoldierInventory(const CustomSoldierDef &, const string &actor_proto);
// A PC's spawn kit (mp14): the sheet's items when the client sent a sheet (empty for the pool's
// Deathclaw mp_dc04 and dog mp_dg01: retail gives them nothing, they use claws / bite), else
// `class_kit` (FreeFT's class kit for a PC sent without a sheet)
ActorInventory mpSpawnInventory(const CustomSoldierDef *sheet, const string &actor_proto,
								const ActorInventory &class_kit);
// HAND 1 / HAND 2 items of a sheet (indices into items, -1 empty): the explicit hands, else the
// first two weapons
std::array<int, 2> mpSoldierHands(const CustomSoldierDef &);
// Removes items[idx], keeping the hand indices valid (a hand holding it becomes empty)
void mpEraseSoldierItem(CustomSoldierDef &, int idx);

// Retail team name for `team` on `map_name` (<mph> header: team_defenders -> Defenders,
// "Team 1", "Team1", ...). Maps without an <mph> header use Red / Blue / Team N.
string mpTeamName(Str map_name, int team);
// Number of teams named by the map's <mph> header (0 if the map has none)
int mpMapTeamCount(Str map_name);

struct MpServerOptions {
	// Defaults are the shipped core/bos.cfg values
	int line_of_sight = 0;		// net.lineOfSightType: 0 Squad, 1 Team, 2 Off
	int time_of_day = 0;		// net.timeOfDay: 0 Default, 1 Pre-Dawn, 2 Day, 3 Evening, 4 Night, 5 Random
	int ap_regen = 100;			// game.ctbSpeed as percent (25..200)
	int num_games = 1;			// net.numGames: games before the server stops rematching
	bool allow_xp = false;		// net.allowXP
	bool custom_chars = false;	// net.customChars: false = premade pool only
	int squad_select_time = 120; // net.squadSelectTime (seconds, 0 = no limit)
	bool team_observer = false; // net.spectateAlliesOnly
	bool respawning = false;	// net.respawning
	int respawn_delay = 5;		// optionsNet_respawnDelay (no shipped key; FreeFT default)
	int turn_time_limit = 0;	// net.turnTimeLimitOn ? net.turnTimeLimit : 0 (seconds)
	int friendly_fire = 25;		// game.friendlyFire as percent chance (0..100)
	int num_teams = 2;			// net.numTeams (2..8)
	bool allow_team_changes = true; // net.allowTeamChanges
	// net.bandwidth: 1 Super Low, 2 Low (modem), 3 Medium (cable), 4 High (LAN); caps the
	// server's per-client send rate at 1..4 packets per frame (4 = FreeFT's old fixed rate)
	int bandwidth = 4;

	void load(CXmlNode);
	void save(XmlNode) const;
	void save(MemoryStream &) const;
	void load(MemoryStream &);

	// Lighting hour for the time-of-day option; `random_seed` picks the Random hour
	int lightingHour(int random_seed = 0) const;
};

// The host's game_setup settings (retail WGameSetup Mission ... / Options ... / Host ...):
// the mission and options of the next game and the CreateServer box values. The server
// replicates them to the clients (the password only to the host); the host sends changed
// settings between games and Start Game reloads the mission with them.
struct MpGameSetup {
	string map_name;			// mission of the next game, relative to data/maps/
	string game_mode = "auto"; // "auto": the map's retail <mph> game type
	string server_name, password;
	int max_players = 16;
	int squad_size = 6;
	float time_limit = 900.0f;
	int score_limit = 3;
	int turn_based = 0; // mp30: game.turnBasedMulti 0 Off, 1 Individual, 2 Squad
	int point_budget = 10000;
	MpServerOptions options;

	void save(MemoryStream &) const;
	void load(MemoryStream &);
	// Clamps the values to the ranges the HOST / OPTIONS screens offer
	void sanitize();
};

static constexpr int mp_max_teams = 8;
static constexpr int mp_default_game_points = 10000; // net.gamePoints, per character (1.27)

}
