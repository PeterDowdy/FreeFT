// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/ai_tactics.h"
#include "game/retail_effects.h"
#include "game/save_info.h"
#include "game/game_mode.h"
#include "game/trigger_vm.h"
#include "game/vehicle.h"
#include "game/world_map.h"
#include <functional>
#include <deque>
#include <map>
#include <set>

namespace game {

class Trigger;

struct RetailRecruit;

enum class CombatMode { real_time, ctb, turn_based, itb };

enum class Difficulty { easy = 0, normal = 1, hard = 2, insane = 3 };

enum class SkillId : int {
	small_guns = 0,
	big_guns,
	energy_weapons,
	unarmed,
	melee,
	throwing,
	first_aid,
	doctor,
	sneak,
	lockpick,
	steal,
	traps,
	science,
	repair,
	pilot,
	barter,
	gambling,
	outdoorsman,
	count
};

enum class AimZone { torso, head, eyes, arms, legs, groin };

enum class SquadFormation { line, wedge, column, box };

enum class SquadStance { aggressive, defensive, guard, follow };

struct PendingGrenade {
	float3 start_pos, target_pos, cur_pos;
	float elapsed = 0.0f, duration = 0.65f;
	float damage_mult = 1.0f;
	EntityRef source_ref;
	string grenade_type = "frag_grenade";
	string proto_id; // the thrown item's weapon proto (per-entity hit roll at detonation)
};

struct PlacedMine {
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	int owner_faction = 0;
	float radius = 16.0f;
	float damage = 75.0f;
	bool armed = false;
	float arm_timer = 1.5f;
	// Retail trap data (Other_items trap_* columns); empty proto_id: legacy frag mine
	string proto_id;
	bool timed = false; // timer mine: explodes when arm_timer runs out
	// Retail "Skill Roll": the setter's Traps roll margin (100 with Demolition Expert); added to
	// the trap's Difficulty when someone else disarms it
	int skill_roll = 0;
	// Not saved: owner actor (never boggled when disarming), trapped door / container of an
	// Item Trap (found again by position) and its last open state
	EntityRef owner;
	EntityRef target;
	bool target_open = false;
};

struct SoldierRPG {
	static constexpr int skill_count = (int)SkillId::count;
	static const char *skillName(int idx);

	int str = 6, per = 6, end = 6, cha = 5, intel = 6, agi = 7, lck = 5;
	int sequence() const {
		int seq = 2 * per;
		for(const auto &p : perks) {
			if(p == "Cautious Nature")
				seq += 3;
		}
		for(const auto &t : traits)
			if(t == "Kamikaze")
				seq += 5;
		return seq;
	}
	int level = 1, xp = 0, skill_points = 0, pending_perk_points = 0;
	// Retail Derived[0]: HP gained from level-ups (-1 = unknown, estimated for old saves)
	int level_hp = -1;
	// Retail levSincePerk counter; new characters start at 1 (exe 0x607bf9)
	int levels_since_perk = 1;
	// Retail actor ESH `missionscom`: +1 for each "Mission Complete" trigger action (the player's
	// own character always, other squad members with a 25% chance; BOS.exe 0x56ce20).
	int missions_completed = 0;
	// Retail actor ESH `Rank` of a recruit (rank index); -1 = the player's own character, whose
	// rank is computed from CH, missionscom and reputation (character_rules playerRankIndex).
	int esh_rank = -1;
	// Retail skills = SPECIAL formula + tags + traits + bought (see character_rules.h);
	// these defaults are the formula values for the default 6/6/6/5/6/7/5 soldier.
	int skills[skill_count] = {33, 14, 14, 56, 46, 28, 54, 12, 21,
							   23, 21, 23, 24, 18, 26, 20, 27, 24};
	int radiation = 0;
	double rad_accum = 0.0;
	int poison = 0;
	double poison_accum = 0.0;
	string race = "human";
	bool crippled_leg = false, crippled_arm = false, sneaking = false, overwatch = false,
		 in_vehicle = false, unconscious = false, kia = false;
	int aim_zone = 0;
	// Retail crit injuries (Actor::InjuryBits; arms/legs mirror crippled_arm / crippled_leg)
	int injuries = 0;
	// Night Person: PE & IN currently carry the day penalty (-2 from the stored night value,
	// less where the [1, racial max + 2] clamp stopped it: night_person_shift = the PE / IN
	// change actually made; old saves: -2)
	bool night_person_day = false;
	int night_person_shift[2] = {-2, -2};
	bool mutate_used = false; // Mutate! trait swap spent
	double bleedout_accum = 0.0;
	double regen_accum = 0.0;
	double glowing_aura_accum = 0.0;
	float ap = 10.0f, max_ap = 10.0f;
	double rad_resist_timer = 0.0;
	double buffout_timer = 0.0;
	double mentats_timer = 0.0;
	double psycho_timer = 0.0;
	double stealth_boy_timer = 0.0;
	double super_stim_timer = 0.0;
	double jet_timer = 0.0;
	double voodoo_timer = 0.0;
	double alcohol_timer = 0.0;
	double healing_powder_timer = 0.0;
	double mutie_timer = 0.0;
	double afterburner_timer = 0.0;
	double addiction_timer = 0.0;
	double first_aid_cooldown = 0.0;
	double doctor_cooldown = 0.0;
	// Retail bandage counter (actor+0x285): +1 per First Aid success, -1 per Doctor success;
	// at 3 the soldier is "fully Bandaged" and First Aid is refused (0x57ded0). Natural healing
	// lowers it by one per heal (0x57c7ed, tickNaturalHealing).
	int bandages = 0;
	// Retail per-character sentry (Manual p.17-18, catalogue §3.14): mode Off / Defensive /
	// Aggressive and the accuracy threshold level 0..3 (95/66/33/1%, right-click).
	// -1 = follow the squad-wide stance.
	int sentry_mode = -1;
	int sentry_threshold = 2; // SentryAI +0x1b1 = 33 % at 0x53de60
	// Defensive "returns fire": the last attacker of this soldier and when it hit.
	EntityRef last_attacker;
	double last_hit_time = -100.0;
	// SentryAI attackers list (+0x1c5, vfunc 0x2e4): hostile units that hit this one (not saved)
	vector<EntityRef> sentry_attackers;
	// Defensive: "alert you when an enemy is spotted by flashing their character tab".
	bool sentry_alert = false;
	// SentryAI state: the target of the last search (+0x1b9), the next
	// think (+0x171: 0.15 s, 0.075 s with a target in reach), the next search (+0x1a9: 0.5 s),
	// the next walk-up step to a commanded melee target (+0x1a5: 1 s) and the aim location of
	// aimed sentry shots (+0x1b5, FreeFT aim zone; Torso = aim_zone_aimed_torso by default, the
	// commanded attack's location otherwise; 0x53de60 / 0x53ef20).
	// fin19b: the SentryAI save (0x5402e0) writes mode (+0x1ad), repathTime (+0x1a5), accuracy
	// (+0x1b1), location (+0x1b5), currentTarget (+0x1b9) and userTarget (+0x1bd); the think /
	// search times (+0x171 / +0x1a9) and the attackers list (+0x1c5) are not saved. FreeFT keeps
	// the same: sentry_mode, sentry_threshold, sentry_aim_zone, sentry_next_pursue (saved as the
	// time left), sentry_target and the commanded target (the CTB persistent attack).
	EntityRef sentry_target;
	double sentry_next_think = 0.0, sentry_next_search = 0.0, sentry_next_pursue = 0.0;
	int sentry_aim_zone = 6;
	// The sentry state of a mid-mission save, applied once the map is loaded (entity indices)
	struct SentrySaved {
		bool valid = false;
		int target = -1, user_target = -1, user_mode = -1;
		bool user_kick = false;
		float user_ap = 0.0f;
		double repath = 0.0; // seconds left of +0x1a5
	} sentry_saved;
	int buffout_str_bonus = 0, buffout_end_bonus = 0;
	int mentats_per_bonus = 0, mentats_int_bonus = 0, mentats_cha_bonus = 0;
	int psycho_int_penalty = 0;
	int alcohol_str_bonus = 0, alcohol_per_penalty = 0, alcohol_int_penalty = 0;
	int super_stim_pending_dmg = 0;
	int stealth_boy_sneak_bonus = 0;
	vector<int> tag_skills;
	vector<string> perks;
	vector<string> traits;
	// ui25: built in the character creator (new or MODIFY'd prefab). Retail keeps the creator's
	// build log in the actor's attributes (+0x6c; its first record, type 0, sets the race:
	// 0x60aee0 / 0x60bd30); the SP character sheet shows SAVE only while that log starts with
	// a type 0 record (0x45b0a0 -> 0x60aeb0)
	bool creator_built = false;

	// Persistent gear snapshot
	string actor_proto = "male";
	string portrait_icon;
	// Retail CharCreate HAIR / SKIN / OTHER (prefabs: their .ent Hair / Skin / Team)
	SpriteColors colors;
	int saved_hp = -1;
	string equipped_armour;
	// Hand1 / Hand2 stacks (saved item keys, see savedItemKey) and the active hand
	string saved_hands[2];
	int saved_hand_counts[2] = {0, 0};
	int active_hand = 0;
	// Save version 1 only: the one weapon slot and its ammo (loaded into Hand1)
	string equipped_weapon, equipped_ammo;
	int equipped_ammo_count = 0;
	vector<Pair<string, int>> saved_items;

	// Retail timed item effects (chem stages, addiction, equipment; retail_effects.h)
	vector<TimedEffect> timed_effects;
	double overdose_accum = 0.0;
};

// The squad's vehicle; empty (no vehicle) until one is boarded or restored. Max HP comes from
// the retail vehicle .ent (VehicleSpec) when it is set.
struct VehicleState {
	bool active = false;
	string type;
	float3 pos = float3(0, 0, 0);
	float dir_angle = 0.0f;
	int hp = 0, max_hp = 0;
	float speed_mult = 1.0f;
	bool has_cannon = false;
	int seat_capacity = 4;
	int cannon_ammo = 0;
	int max_cannon_ammo = 0;
	double ram_cooldown = 0.0;
	vector<int> passenger_pcs;
};

struct ContainerDelta {
	int entity_idx = -1;
	vector<pair<string, int>> items;
};

struct WorldDeltaState {
	string map_name;
	std::map<string, float3> pc_positions;
	vector<int3> dead_actor_positions;
	vector<int3> open_door_positions;
	vector<int> unlocked_containers;
	vector<int> xpflag_entities;
	vector<ContainerDelta> container_deltas;
	vector<int3> inactive_trigger_positions;
	string trigger_vm_state;
	bool vehicle_active = false;
	bool vehicle_parked = false;
	string vehicle_type;
	float3 vehicle_pos = float3(0.0f, 0.0f, 0.0f);
	float vehicle_angle = 0.0f;
	int vehicle_hp = 0;
	int vehicle_cannon_ammo = -1;
	vector<PlacedMine> placed_mines;
	// Items lying on the ground (ItemEntity): saved key, count, position. When
	// ground_items_saved, a restore replaces the map's ground items with these (repaired,
	// dropped, picked-up items survive a mid-mission save / load).
	struct GroundItem {
		string key;
		int count = 1;
		float3 pos;
	};
	vector<GroundItem> ground_items;
	bool ground_items_saved = false;
	// Units of the map that are not in the squad, by entity index (the map's own order) and
	// proto: position, heading, HP, dead or alive and what they carry. A dead unit is restored
	// as a corpse where it fell (retail keeps bodies in the saved map), not removed.
	struct ActorState {
		int idx = -1;
		string proto;
		float3 pos;
		float angle = 0.0f;
		int hp = 0;
		bool dead = false;
		int active_hand = 0;
		string armour;
		string hands[2];
		int hand_counts[2] = {0, 0};
		vector<Pair<string, int>> items;
		// A unit spawned after the map load (not in the map file): re-created from these
		bool spawned = false;
		int faction = 0, max_hp = 0, xp_reward = 0;
		bool ai = false;
		string tag, retail_unarmed;
		// Retail team / player / taunt prefix of a spawned unit (random encounter forces);
		// -1 / empty: none
		int team = -1, player = -1;
		string taunt;
	};
	vector<ActorState> actor_states;
	// fin22: the retail random encounter team matrix was set on this map (0x4f7690)
	bool encounter_teams = false;
};

// A vehicle left parked in a bunker. Retail keeps it in that bunker's own saved map only
// (FINDINGS R5.1: bunker01.sav holds it, other bunkers show nothing; no list in save.cam).
struct BunkerVehicle {
	string type;
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	float angle = 0.0f;
	int hp = -1;
};
struct CampaignState;
// Adds calendar ms to the campaign clock (days / hours / minutes / ms carried); no squad timers
void addCampaignClockMs(CampaignState &, i64 calendar_ms);

struct CampaignState {
	bool starting_campaign = false; // consumed when the new stock campaign spawns
	int scrip = 2500;
	vector<string> squad_roster = {"Rex"};
	string vehicle = "None (On Foot)";
	int vehicle_hp = -1;
	// Heading of the squad's vehicle when it left the last map: retail keeps it on arrival
	float vehicle_angle = 0.0f;
	// Vehicles parked in each bunker, by lower-case map name. Retail has no shared motor pool:
	// a vehicle stays in the bunker it was left in.
	std::map<string, vector<BunkerVehicle>> bunker_vehicles;
	bool unlock_all_missions = false;
	std::set<string> completed_missions;
	std::set<string> seen_movies; // Pip-Boy Archives (normalized names, e.g. "ss01.bik")
	std::set<string> unlocked_missions;
	int quartermaster_tier = 0;
	int recruit_pool_tier = 0;
	int karma = 0;
	string rank = "Initiate";
	std::map<string, SoldierRPG> soldiers;
	CombatMode combat_mode = CombatMode::ctb;
	Difficulty difficulty = Difficulty::normal;
	bool tough_guy = false;
	std::map<string, int> global_vars;
	// Retail clock (BOS.exe 0x6ad6a0): time 0 = 1 Jan 2197 06:29; campaign_days 1 = 1 Jan 2197
	// (retailDate(campaign_days - 1)), 365-day years
	int campaign_days = 1;
	int campaign_hours = 6;
	int campaign_minutes = 29; // retail clock runs in 20-minute world-map steps
	// Calendar ms within the minute: the clock also runs in missions (retail_light.h,
	// retailTurnPassClockRaw), 3 game ms per world ms
	int campaign_ms = 0;
	float world_map_return_x = -1.0f;
	float world_map_return_y = -1.0f;
	vector<string> seen_special_encounters;
	// Fired specials / traders (FINDINGS R7.1): retail adds a marker (0x6bcc72) at the squad's
	// position when the special loads, truncated to int, keyed by lower-case map file. The
	// marker stays on the world map (green circle + name) and re-enters the map when clicked.
	std::map<string, int2> special_markers;
	vector<string> vehicle_trunk;
	std::set<string> hired_recruits;
	// Retail campaign tables (bos.cam): tags added by "Modify RecruitPool list" and
	// "Add items to QuarterMaster list", and per-force "Set Random Encounter Enable" overrides.
	std::set<string> recruit_pool_tags = {"mission00"};
	std::set<string> quartermaster_tags;
	// Retail quartermaster stock is written back after each barter (BOS.exe 0x454fcc):
	// per item ("<proto_type>:<proto_id>") count bought (-) / sold (+) on top of the tag stock.
	std::map<string, int> qm_stock_delta;
	// Retail per-trader GambleHate (actor +0x1a8, saved), keyed by the trader's tag
	std::map<string, int> gamble_hate;
	std::map<string, int> random_force_enabled;
	string pending_encounter_force;
	WorldFogOfWar world_fow;
	WorldDeltaState world_delta;
	// Retail per-map saved state (BOS.exe 0x6a0020, called when the squad leaves for the world
	// map 0x6a2fd7 and on a game save 0x6a1659): a location map (core mission, bunker, fired
	// special) is written to user/$$current$$/<map>.sav and the location's MissionFile points
	// there, so re-entering loads the map as it was left. Random encounters go to random.sav
	// and are never re-entered. Keyed by lower-case map file; no squad positions (the squad
	// arrives at the map's spawn) and no squad vehicle.
	std::map<string, WorldDeltaState> map_states;
	// Retail CampaignMission State (+0x24): 0 Covered (hidden), 1 UnCovered (a circle labelled
	// mission_unknown "Unknown", 0x6bc114), 2 Visited (named; unlocked_missions). Locations set
	// UnCovered by "Set Mission State"; entering one makes it Visited (0x6ba72d).
	std::set<string> uncovered_missions;
	// Retail campaign +0xcd: the locations in the order they became Visited (0x6a87d0 appends a
	// name once). Filled by arriving on a location (0x6ba73b), Set Mission State Visited
	// (0x689b9e), Goto Mission (0x6812c7) and Open Mission (0x6a8257). The world map's
	// right-hand list (0x6b52be) shows exactly this list, in this order. Lower-case map files.
	vector<string> visited_locations;
	// Retail campaign +0x101: the missions an "Open Mission" action queued (0x68a210 ->
	// 0x6a7c30, in action order, repeats kept). They open (State Visited, appended to the
	// location list, briefing) only when the squad talks to the General: 0x5472d0 -> world
	// handler slot 0x38 = WGameMain 0x477510 -> 0x6a7dd0 for each, then the queue is cleared.
	vector<string> pending_open_missions;
};

// Appends a core location (mission or bunker) to CampaignState::visited_locations once
void noteLocationVisited(CampaignState &, Str map_or_key);
// Opens the queued missions (CampaignState::pending_open_missions; BOS.exe 0x477510 ->
// 0x6a7dd0): each becomes Visited and is appended to the location list. Returns the keys
// that were opened, in order.
vector<string> applyPendingOpenMissions(CampaignState &);

// Retail location maps keep their state when left (core missions, bunkers, specials); random
// encounter landscapes (missionY*) and the tutorials do not
bool mapKeepsState(Str map_name);
string mapStateKey(Str map_name);

class SinglePlayerMode : public GameMode {
  public:
	SinglePlayerMode(World &world, Character character);
	~SinglePlayerMode() override;

	static CampaignState &campaignState();
	static SinglePlayerMode *activeInstance() { return s_active_instance; }

	GameModeId typeId() const override { return GameModeId::single_player; }
	void tick(double time_diff) override;

	static string nextCampaignMap(Str current_map);
	// Retail tutorials (tut1, tut2a-c) are standalone: finishing one returns to the main menu.
	static bool isTutorialMap(Str map_name);
	static bool saveCampaign(const string &current_map);
	static bool loadCampaign(string &out_map);
	static bool saveCampaignSlot(const string &slot_name, const string &current_map);
	static bool loadCampaignSlot(const string &slot_name, string &out_map);
	static vector<string> listSaveSlots();
	// Retail <saveh> fields of the current game (save_info.h); no pictures
	static SaveHeader makeSaveHeader(const string &slot_name, const string &current_map,
									 bool on_world_map);
	string consumeNextMap();
	string consumeSpeechTag();

	int pcCount() const;
	int activePCIndex() const { return m_active_pc; }
	void selectPC(int index);
	PlayableCharacter *pcAt(int index);
	const PlayableCharacter *pcAt(int index) const;

	bool recruitMember(const string &name, int cost, const string &actor_proto = "male");
	int recruitCost(int base_cost) const;
	bool dismissMember(const string &name);
	// Retail "Change Player" to / away from player 1 (catalogue §5g): a map unit joins the squad as
	// a controllable member for the rest of the mission (mission19 Elders, Z01/Z03 Pipboy) and
	// leaves it again. Mission-only: such units are not added to the campaign roster.
	bool adoptMissionPC(EntityRef ref);
	bool releaseMissionPC(EntityRef ref);
	bool isMissionPC(EntityRef ref) const;
	bool useStimpak(Actor *actor, int *out_healed = nullptr, string *out_item_name = nullptr);

	SoldierRPG &soldierRPG(const string &name);
	static void clampRacialStats(SoldierRPG &rpg);
	// New character from base SPECIAL + tags + traits: applies trait modifiers, racial clamps and
	// derives skills/AP per retail rules
	static void finalizeNewSoldier(SoldierRPG &rpg);
	SoldierRPG *activeSoldierRPG();
	const SoldierRPG *activeSoldierRPG() const;
	SoldierRPG *soldierRPGForEntity(EntityRef ref);
	const SoldierRPG *soldierRPGForEntity(EntityRef ref) const;
	int soldierMaxHPForEntity(EntityRef ref) const;
	// Adds rads (after resistance) to a squad member: Rad Child heals trunc(0.2 x rads) HP up to
	// max HP (BOS.exe 0x57b630)
	void addRadiation(Actor *actor, SoldierRPG &rpg, int amount);
	float rpgDamageMultiplier(EntityRef ref, const Weapon &weapon, float rand01,
							  bool &out_crit, bool allow_aimed = true) const;
	float rpgDefenseMultiplier(EntityRef ref, DamageType dmg_type = DamageType::bullet) const;
	// Retail difficulty factor f for an attack (combat_rules.h retailDifficultyFactor): damage
	// x f, hit chance + trunc((f - 1) * 40); 1 unless squad <-> AI team.
	float difficultyFactor(const Actor &attacker, const Actor &target) const;
	// True while `target` is a sneaking squad member that `observer` does not spot (retail
	// sneak detection, BOS.exe 0x5a2120)
	bool sneakHidden(const Entity *observer, EntityRef target) const;
	// The detection test behind sneakHidden (BOS.exe 0x5a2120), shared with the MP server:
	// true when `observer` spots `sneaker` (its sheet `srpg`; `orpg` the observer's sheet, null
	// for NPCs). `light`: light level at the sneaker (retailLightAt); `multiplayer`: the
	// x2 range (world+0x7c9). No LOS test.
	static bool sneakSpotted(const Entity &observer, const Actor &sneaker, const SoldierRPG &srpg,
							 const SoldierRPG *orpg, float light, bool multiplayer);
	double worldTime() const;
	static const vector<string> &availablePerks();
	static const vector<string> &availableTraits();
	bool canChoosePerk(const string &perk_name) const;
	// tag_skill: skill picked in the UI for Tag! (char_pickTag); -1 = lowest untagged combat skill
	bool choosePerk(const string &perk_name, int tag_skill = -1);
	bool toggleTrait(const string &trait_name);
	// Mutate! perk: swaps one trait for another (once); UI prompt: char_loseTrait/char_pickTrait
	bool mutateTrait(const string &lose, const string &pick);
	bool hasAwareness() const;
	int barterBuyPrice(int base_price) const;
	int barterSellPrice(int base_price) const;
	int itemBuyPrice(const Item &item) const;
	int itemSellPrice(const Item &item) const;
	int activeBarterSkill() const;
	string brotherhoodRank() const;
	int brotherhoodRankIndex() const;
	// Retail rank of one soldier (computed live; BOS.exe 0x56cae0)
	int soldierRankIndex(const SoldierRPG &rpg) const;
	// Recruit screen VIEW on a recruit not in the squad (r4_recruit3): the sheet of the pool
	// recruit (its .ent stats, or the saved soldier of one hired before) and its Pts.
	Maybe<SoldierRPG> recruitPreviewRPG(const string &name) const;
	int recruitPreviewPoints(const string &name) const;
	// Retail reputation is per actor (actor+0xfed, vfunc 0x350 = 0x56cdd0, clamped to +-1000), but
	// every change goes to the main character ("Add %d reputation to main character", 0x684380;
	// kill penalty 0x54d06f), so recruits always have 0. FreeFT keeps the main character's value
	// in CampaignState::karma.
	int soldierReputation(const SoldierRPG &rpg) const;
	// Retail "Mission Complete" action: missionscom for the squad (BOS.exe 0x68a4ac)
	void creditMissionComplete();
	vector<string> unlockedQuartermasterItems() const;
	string consumePendingGuiOpen();
	// The squad's vehicle on this map (driven, or parked in its vehicle zone): its position
	bool vehicleWorldPos(float3 &out) const;
	bool vehicleNeedsRepair() const;
	// Vehicle under a world position (the squad's vehicle or a parked motor-pool / map
	// vehicle zone); `zone` empty means the squad's vehicle
	bool vehicleAt(const float3 &pos, float radius, EntityRef &zone, float3 &center) const;
	bool vehicleZonePos(EntityRef zone, float3 &out) const;
	// Retail Repair skill on the vehicle (BOS.exe 0x58b4c0): AP, repair item use, roll, HP;
	// returns the reason.txt log line ("" if the AP were refused)
	string repairVehicle(Actor *user, EntityRef zone = {});
	// Repair skill used on an item the soldier carries (retail item vtable +0x3d0, 0x5c2730)
	string repairItem(Actor *user, const Item &item);
	// ... and on an item lying on the ground (an ItemEntity)
	string repairGroundItem(Actor *user, EntityRef item);
	string repairItemWith(Actor *user, const Item &item,
						  const std::function<bool(const Item &)> &store);
	static string canonicalVehicleType(const string &name);
	static void vehicleStatsForType(const string &name, int &out_max_hp, int &out_seats);
	bool storeInVehicleTrunk(int inv_idx);
	bool takeFromVehicleTrunk(int trunk_idx);

	// Retail world-map travel (BOS.exe 0x6ba780; game/world_map.h). worldMapEntered() adds the
	// 20 minutes of entering / loading the map. beginWorldMapTravel() starts a leg between two
	// locations (bos.cam positions); worldMapTravelAdvance() replays the retail frames of
	// `real_seconds`: each moves the squad 30 * S px per second (S = V * T * 1.75, T from the
	// terrain map), adds 20 minutes and rolls the bos.cam cell's special and random-force
	// encounters. When `enc.fired`, travel stops: a special loads `map` at once; for forces,
	// if `ask`, show "Do you wish to encounter: <label>?" (YES loads `map`, NO resumes travel),
	// otherwise load `map` at once. The chosen forces are queued in pending_encounter_force.
	struct WorldMapEncounter {
		bool fired = false;
		bool ask = false;
		bool special = false;
		string map;
		string label;
	};
	struct WorldMapTravel {
		float progress = 0.0f; // fraction of the leg travelled
		bool arrived = false;
		bool stopped = false; // impassable terrain or off the map: the squad stops
		WorldMapEncounter enc;
	};
	void worldMapEntered();
	void beginWorldMapTravel(const string &from_map, const string &to_map, float leg_px);
	// Leg between two world-map pixel positions (a fired special's marker or the spot where the
	// squad met an encounter); the map names are for the marker checks only
	void beginWorldMapTravelPx(float2 from_px, float2 to_px, const string &from_map,
							   const string &to_map);
	// World-map pixel position of a location: a core location's bos.cam Loc, or a fired
	// special's marker; none for unplaced specials and unknown maps
	static Maybe<float2> worldMapLocationPx(const string &map);
	// The squad's position on the world map while it is not travelling: the location of
	// `cur_map`, else the spot where it met the last encounter (world_map_return)
	static Maybe<float2> worldMapSquadPx(const string &cur_map);
	// Map file under data/maps matching `map` case-insensitively (retail names such as
	// missionz03.xml are converted as MissionZ03.xml); empty if none
	static string resolveMapFile(const string &map);
	float2 worldMapPos() const { return m_wm_pos; }
	WorldMapTravel worldMapTravelAdvance(double real_seconds);
	WorldMapEncounter worldMapEncounterRoll(float2 pos, float speed, bool explorer,
											int best_outdoorsman);
	void advanceCampaignMinutes(int minutes);
	// Mission clock (retail_light.h): raw retail clock units, x3 on the calendar
	void advanceMissionClockRaw(i64 raw);
	void advanceMissionClockTurnPass(int groups);
	WorldFogOfWar &worldFogOfWar() { return campaignState().world_fow; }
	const VehicleInstance &activeVehicleInstance() const { return m_vehicle_inst; }
	// Retail Steal (BOS.exe 0x559920): the steal window moves one item stack at a time. Each
	// move pays the "steal" AP and rolls min(Steal - difficulty, 95) against rand15 % 100.
	// plant = false takes the victim's backpack stack `inv_idx`, plant = true puts the thief's
	// stack onto the victim. Returns the log line (empty on success); `caught` is set when the
	// thief was caught (the window closes).
	string stealItem(Actor *thief, Actor *victim, int inv_idx, int count, bool plant,
					 bool &caught);
	// Steal difficulty -100 term (0x559cf3 / 0x559d47): asleep (BaseAI +0x1db) or knocked out
	static bool stealVictimOut(const Actor &victim, const SoldierRPG *vrpg);
	// The difficulty of stealing `item` (a stack of `stack_count`) from `victim`; shared with
	// the MP server. `vrpg`: the victim's sheet (PCs), else its retail NPC attributes.
	static int stealDifficulty(const Actor &thief, const SoldierRPG &trpg, bool thief_sneaking,
							   const Actor &victim, const SoldierRPG *vrpg, bool victim_out,
							   const Item &item, int stack_count);
	bool isTrapDetected(EntityRef ref) const;
	// Experience for every living squad member, or only for `only`
	void awardXP(int amount, const char *reason = nullptr, EntityRef only = EntityRef());
	void awardKillXP(int amount);
	static int retailKillXP(const Actor &victim);
	// int(max(XP Reward, 1) * 2^((level - 1) / 4)), level from the victim's experience
	static int retailKillXP(int xp_reward, int victim_xp);
	static int skillPointCost(int current_skill);
	bool spendSkillPoint(const string &name, int skill_index);
	// for_weapon: the weapon of another hand (the inactive bay's AP, retail R6.1); default the
	// actor's active weapon
	int weaponAPCost(const Actor *actor, AttackMode mode, int aim_zone,
					 bool kick_special = false, const Weapon *for_weapon = nullptr) const;
	float movementAPCost(float world_dist) const;
	// Same for a given squad member: his own stance, Tunnel Rat and Bonus Move.
	float movementAPCost(EntityRef member_ref, float world_dist, bool climb = false) const;
	// Same along the grid path from `from` to `to` (straight + 45-degree diagonal segments,
	// retail_lab FINDINGS R2.10); prefer this over the distance overload.
	float movementAPCost(const float3 &from, const float3 &to) const;
	// Retail CTB persistent attack (retail_lab FINDINGS §1): after an attack click the soldier
	// keeps attacking that target whenever his AP refill to `ap_cost`. Ends when he gets any
	// other order, the target dies, the weapon is empty or the game leaves CTB. The caller has
	// already sent (and paid for) the first attack.
	void setAutoAttack(EntityRef attacker, EntityRef target, Maybe<AttackMode> mode,
					   bool kick_special, float ap_cost);
	void clearAutoAttack(EntityRef attacker) { m_auto_attacks.erase(attacker); }
	// fin27: SentryAI 0x2c4 (0x53edb0) after a move / pick-up / use command: the commanded target
	// (the persistent attack) and the current sentry target are dropped
	void clearSentryTargets(EntityRef unit);
	// fin28: SentryAI vfunc 0x7fc (0x570be0) for squad slot `pc_index`: always true outside TB /
	// ITB; in TB / ITB the player side's turn (ITB: this unit's), and not after arming overwatch
	bool sentryOwnTurn(int pc_index) const;
	// fin28: retail overwatch (see toggleOverwatch): disarmed when the unit's side's turn starts
	void disarmOverwatch(EntityRef unit);
	// fin28: 0x54dc40 when a squad unit's attack fires: disarm (Twitch Gamer roll aside) and give
	// back `charged_ap` on a Twitch Gamer free attack
	void onRetailAttack(EntityRef unit, float charged_ap);
	bool hasAutoAttack(EntityRef attacker) const { return m_auto_attacks.count(attacker) > 0; }
	EntityRef autoAttackTarget(EntityRef attacker) const {
		auto it = m_auto_attacks.find(attacker);
		return it == m_auto_attacks.end() ? EntityRef() : it->second.target;
	}
	// Retail measured stance-change AP: 2 per step (FINDINGS §11).
	static float stanceChangeAPCost(Stance from, Stance to);
	bool spendAP(float cost, bool is_weapon_attack = false);
	// Retail: moving an item from the inventory into a hand, 2 AP (lab FINDINGS §11), halved by
	// Quick Pockets (perk.txt "Costs for actions in your inventory are halfed")
	static float handMoveAPCost(const SoldierRPG *);
	// Retail AP for using an object (ActionTypes `activate` 2: doors, also a failed try on a
	// locked door) or picking an item up (`pickup` 1), MEASURED in TB (FINDINGS R2.11).
	// Charged to the squad member `actor` outside real time; false if the AP are missing.
	bool chargeInteractionAP(EntityRef actor, bool pickup);
	// fin21: retail charges an attack command's AP when the attack runs (0x54a980 -> 0x610d20:
	// flag 0x80 when the AP are below the mode's cost); FreeFT's click charges it up front. An
	// attack command that is refused, or that first moves (0x546100), gives that charge back here
	// (outside real time), and the attack after the move pays with chargeCommandAttackAP.
	void refundCommandAttackAP(EntityRef actor, float cost);
	// fin23: a TB / ITB move pays each step as it is taken (0x55ba20, retailMoveStep): the cost
	// of `step_dist` world units (movementAPCost) comes off the squad member's AP; false: the
	// move stops before this step (the AP would drop below `reserve`, the Alt-click reserve
	// +0x102f, or they reached 0). Always true in CTB / real time and for units without a sheet.
	// fin24: AI units pay from their enemy-turn AP (enemyTurnAP) on their own turn, the same way
	// (0x55ba20 charges every actor); `climb`: a ladder step (retail_move_climb rate).
	bool payMoveStep(EntityRef actor, float step_dist, float reserve, bool climb = false);
	// fin22 / fin23: whether a TB / ITB move click can take a step at all (else the click shows
	// "Not enough AP to move"): the AP above `reserve` pay for some of `walk_dist`.
	bool canStartMove(EntityRef actor, float walk_dist, float reserve) const;
	// The attack queued after the approach: false (nothing charged) when the AP are short.
	bool chargeCommandAttackAP(EntityRef actor, float cost);
	// AP cost of using skill `skill_id` (SkillId index) from the retail ActionTypes table.
	// Long skills (First Aid 10, Doctor 15, Repair 15) keep their cost; see chargeSkillAP.
	int skillAPCost(int skill_id) const;
	// Weapon skill % used for the retail to-hit roll, or -1 if `ref` has no RPG sheet.
	// `mode_skill` is the retail per-mode skill name (smallGuns, bigGuns, energyWeapons,
	// unarmed, meleeWeapons, throwing); empty = choose by weapon class.
	int weaponSkill(EntityRef ref, const Weapon &weapon, const string &mode_skill = {}) const;
	// Perception used by the retail range modifier (incl. Sharpshooter), -1 if no RPG sheet.
	int hitChancePerception(EntityRef ref) const;
	// Additive to-hit terms of the retail hit function (BOS.exe 0x615e80) that depend on the
	// sheet: Targeting Computer (+15 vs hostiles, -15 otherwise) and the vehicle term.
	int hitChanceBonus(EntityRef ref, const Entity *target, const Weapon &weapon) const;
	// Bonehead: true if a critical knock-out on `ref` is resisted.
	bool resistsKnockout(EntityRef ref, float rand01) const;
	// Consumes one use of the retail skill item `kit_id` (first_aid_kit / doctors_bag /
	// repair_kit) carried by `medic`; opens a new kit from the inventory when needed.
	bool consumeSkillKitUse(Actor *medic, SoldierRPG &rpg, int skill_id);
	// Retail AP charge of a skill use (BOS.exe 0x54877a / 0x570400): First Aid, Doctor and
	// Repair (type 2) run even with fewer AP than the cost and then take all AP; the others
	// (type 0) are refused without the full cost. Charged when the action starts, before the
	// skill resolves, so a missing kit still costs the AP (FINDINGS R3.7). False if refused.
	bool chargeSkillAP(SoldierRPG &rpg, int skill_id);
	// Retail First Aid / Doctor (BOS.exe 0x579550) by `medic` on `target`: charges the AP,
	// consumes a kit use before the roll, rolls (95% cap), heals or fails (First Aid crit fail
	// injures a location; Doctor failure damages the target 1..9 HP). Returns the retail log
	// line (reason.txt), empty if nothing happened.
	string useMedicalSkill(Actor *medic, Actor *target, int skill_id);
	// Retail Lockpick (BOS.exe 0x5ad3f0): 2 AP per attempt; success iff d100 <= min(skill -
	// lock difficulty, 95); unlocks a locked door / container, locks an unlocked one.
	string useLockpick(Actor *user, Entity *target);
	// The roll and lock change of useLockpick (no AP, no XP), shared with the MP server: returns
	// the log line; out_xp_value is the XP value of a success (before the xpflag test), else 0.
	static string applyLockpick(Entity *target, int skill, const string &user_name,
								int &out_xp_value);
	// Retail xpflag test-and-set: returns the object's flag before setting it to 1
	bool takeObjectXPFlag(EntityRef ref);
	void endTurn();
	void setCombatMode(CombatMode mode);
	// Cycles the Turn Based preference Off (CTB) -> Individual -> Squad; while in combat the
	// mode switches immediately. Returns the resulting combat mode.
	CombatMode cycleCombatMode();
	// Retail game options `turnBasedSingle` (0 Off/CTB, 1 Individual, 2 Squad) and
	// `fastTurnBased`. Outside combat play is always CTB (real-time); when combat begins the
	// game switches to the chosen turn-based mode and back when it ends (catalogue §3.1).
	void setTurnBasedOptions(int turn_based_mode, bool fast_turn_based);
	int turnBasedPreference() const { return m_tb_preference; }
	bool fastTurnBased() const { return m_fast_tb; }
	bool inCombat() const { return m_in_combat; }
	// sp_test: start combat with `hostile` engaged (keeps a TB mode from dropping to CTB)
	void engageForTest(EntityRef hostile) {
		m_in_combat = true;
		m_combat_engaged.push_back(hostile);
	}
	// END CMBT (Manual p.18): ends combat at once (retail never refuses; attacking hostiles fight
	// on in real time). Returns true if combat ended (false during the enemy turn).
	bool requestEndCombat();
	// True while any living hostile is engaged with the player side.
	bool detectHostilities() const;
	CombatMode combatMode() const;
	bool isEnemyTurn() const { return m_enemy_turn; }
	bool isActiveEnemyTurnEntity(EntityRef ref) const;
	float enemyTurnAP(EntityRef ref) const;
	bool consumeEnemyTurnAP(EntityRef ref, float cost);
	// fin24: the BaseAI turn-end test of 0x5128f0 (aiTurnContinues) for an AI unit on its turn;
	// false: the unit's turn is over (its AP are then 0)
	bool enemyTurnThink(EntityRef ref, bool busy);
	// Max AP of an AI unit's turn budget (0 when it has none)
	float enemyTurnMaxAP(EntityRef ref) const;
	bool isTurnBasedPlayerTurn() const {
		CombatMode m = combatMode();
		return (m == CombatMode::turn_based || m == CombatMode::itb) && !m_enemy_turn;
	}
	float enemyTurnRemaining() const { return float(m_enemy_turn_timer); }
	void setPendingCameraTarget(const float3 &pos);
	bool hasPendingCameraTarget() const { return m_has_pending_camera_target; }
	float3 consumePendingCameraTarget();

	bool toggleSneak();
	bool toggleOverwatch();
	void endUnitTurnForOverwatch();
	bool throwGrenade(const float3 &target_pos);
	const vector<PendingGrenade> &activeGrenades() const { return m_grenades; }
	int aimZone(const Actor *actor = nullptr) const;
	void setAimZone(int zone, const Actor *actor = nullptr);
	void setAimZone(AimZone z, const Actor *actor = nullptr) { setAimZone(int(z), actor); }
	bool applyVehicleHullDamage(EntityRef pc_ref, float raw_damage);
	// The squad vehicle's driver (the active PC if it rides, else the first living rider)
	Actor *vehicleDriver();
	// Damage a hit on the hull does after the hull armour (VehicleInstance::takeHullDamage)
	int vehicleHullArmourDamage(float raw_damage) const;
	// Retail radiation of units outside the squad (Glowing One aura, radiation zones)
	void updateNpcRadiation(double time_diff);
	void doseNpcsAround(const Actor &source, float radius);
	bool fireVehicleCannon(const float3 &target_pos);
	void customizeLeader(const string &name, int s, int p, int e, int c, int i, int a, int l,
						 int tag0, int tag1, int tag2);
	bool disarmNearbyTrap();
	// science_skill: used through the Science skill (retail ScienceSwitch skill use 0x5baac0)
	// rather than a plain Use
	bool toggleNearbySwitch(bool science_skill = false);
	bool disarmOrInteract();
	bool lootNearbyContainer();
	bool lootNearbyCorpse();
	bool boardNearbyVehicle();
	// Bunker maps: park every salvaged vehicle in the motor pool (near the squad's entry)
	// Bunker map load: re-creates the vehicles parked in this bunker
	void placeBunkerVehicles();
	// Retail arrival (BOS.exe 0x4f5a10 -> 0x4f6720) on every map: each arriving squad member
	// and the vehicle take the spawn slot of their list index around the SpawnPoint, then the
	// ring search for a free cell; riders stay inside the vehicle. `vehicle`: the squad brings
	// its campaign vehicle (no vehicle restored from a save).
	void placeArrivingSquad(bool vehicle);
	// Tutorials (BOS.exe 0x4c9420 -> 0x637050 -> 0x4f4fb0 with an empty arrival list): nothing
	// is placed through 0x4f6720; the squad is the map's player-1 units, standing where the map
	// puts them ("player_char:<stem>" zones, in map order)
	void placeTutorialSquad();
	// The SpawnPoint the squad arrives at (0x4f71f0 / 0x4f7350: a random one of the least used
	// SinglePlayerSpawn zones; maps converted without tags: the first player spawn zone)
	EntityRef arrivalSpawnZone() const { return m_arrival_spawn; }
	void recordBunkerVehicles();
	SquadFormation squadFormation() const { return m_squad_formation; }
	void cycleSquadFormation();
	static const char *formationName(SquadFormation f);
	SquadStance squadStance() const { return m_squad_stance; }
	void setSquadStance(SquadStance s);
	// Per-character sentry mode (SentryMode::passive = retail Off) for PC slot `pc_index`.
	SentryMode sentryMode(int pc_index) const;
	void setSentryMode(int pc_index, SentryMode mode);
	// Accuracy threshold % below which the sentry won't fire (95/66/33/1).
	int sentryThreshold(int pc_index) const;
	void setSentryThreshold(int pc_index, int level);
	bool sentryAlert(int pc_index) const;
	void cycleSquadStance();
	static const char *stanceName(SquadStance s);
	void moveSquadInFormation(const float3 &dest, bool run);
	float carryWeight(const Actor *actor) const;
	float maxCarryWeight(const SoldierRPG &rpg) const;
	bool isEncumbered(const Actor *actor) const;
	bool isMinimapJammed() const { return m_trigger_vm.isMinimapJammed(); }
	const VehicleState &vehicleState() const { return m_vehicle; }
	EntityRef parkedVehicleZone() const { return m_parked_vehicle_zone; }
	bool useRadAway(Actor *actor);
	bool useChem(Actor *actor, const string &chem_id = "");
	bool useUtilityItem(Actor *actor);
	// Retail data-driven item use (timed chems, books, traps); handled: item is one of those
	bool useRetailItem(Actor *actor, const Item &item, bool &handled);
	// Advances retail timed effects of the squad outside missions (world map travel / rest)
	void advanceSquadGameTime(double game_seconds);
	void syncSquadToCampaignState();
	// fin19b: SentryAI save (0x5402e0): the squad's sentry state into SoldierRPG::sentry_saved
	// before a mid-mission save, and back once the saved map is loaded
	void captureSentryState();
	void restoreSentryState(bool state_restored);
	// fin19b: the SentryAI walks up to this commanded target (0x53e58d: a weapon reaching under
	// 5 retail units and a gap above its reach); the CTB persistent attack leaves it to the walk-up
	bool sentryWalksUpTo(const Actor &, const Entity &target, Maybe<AttackMode>) const;
	void saveWorldDelta();
	void loadWorldDelta();
	// The squad leaves this map for the world map or another map: a location map's state goes
	// to CampaignState::map_states (retail 0x6a0020), the mid-mission delta is cleared
	void rememberLeftMap();
	// This map was loaded with the state it had when the squad last left it
	bool mapStateRestored() const { return m_map_state_restored; }
	void pushToast(string msg);
	// Night by the campaign clock (Night Person, Ghost, Night Vision)
	bool isNight() const;
	// Retail light level at an entity (retail_light.h, BOS.exe 0x4f2e40): the map's time of
	// day by the campaign clock, shadow toward the sun and the map's Light entities
	float lightAt(const Entity *) const;
	i64 retailClock() const;
	// The unit fires from the squad vehicle while it moves (0x617b90 / 0x616c4c)
	bool firesFromMovingVehicle(EntityRef) const;
	// Entity +0x193 (the vehicle a unit rides) as an AI target (BaseAI 0x5203c0 replaces such a
	// target with the vehicle): FreeFT's squad vehicle has no entity, so its driver (the first
	// passenger) stands in for it; hits on any passenger go to the hull. Empty if not riding.
	EntityRef vehicleTargetOf(EntityRef) const;
	// Retail in-game alignment change 0x502200 (retailAlignmentChange) for a squad unit (the
	// human player) acting on an AI unit: the AI unit's team alignment towards the squad's team
	// changes in the current matrix only (it drifts back). `only_if_friendly`: the attack caller
	// 0x54eba0 applies it only while that alignment is > 0.
	void retailAlignmentEvent(EntityRef squad_unit, EntityRef ai_unit, int amount,
							  bool only_if_friendly = false);
	// Light factor of the retail hit roll for `attacker` (combat_rules retailLightFactor): 1 with
	// a Night Scope weapon or when attacker or target is a Glowing One (BOS.exe 0x61641a).
	float hitLightFactor(EntityRef attacker, const Entity *target, const Weapon &weapon) const;
	// The same for a multiplayer attacker (its sheet `sheet`; the world's MP clock)
	static float mpHitLightFactor(const World &, const SoldierRPG *sheet, const Entity *target,
								  const Weapon &weapon);
	void updateNightPerson(SoldierRPG &);
	string consumeToast();
	int remainingObjectives() const;

	void setScriptVar(const string &name, int val);
	void setGlobalVar(const string &name, int val);
	bool hasGlobalVar(const string &name) const;
	int scriptVar(const string &name, int default_val = 0) const;
	void setMissionTimer(double seconds);
	double missionTimer() const { return m_mission_timer; }
	const vector<string> &scriptObjectives() const { return m_script_objectives; }
	void addScriptObjective(const string &obj);
	void completeScriptObjective(const string &obj);
	void triggerMissionComplete(const string &next_map = "");
	// Retail End Mission "Win Screen" (0x680b50 flag 0x8bddbe, shown by 0x63783d): the
	// mission is complete and the end screen (gui/back/winscreen.jpg, misc_victory, CLOSE ->
	// main menu) follows; no debrief or campaign-complete box.
	void triggerWinScreen();
	bool isWinScreen() const { return m_win_screen; }
	// Retail "Mission Complete <key>": marks the location complete without leaving the map.
	void markMissionComplete(const string &mission_key);
	// Retail "End Mission: World Map" from a bunker.
	void requestWorldMap();
	void requestReturnToMenu() { m_return_to_menu = true; }
	bool returnToMenuRequested() const { return m_return_to_menu; }
	// Currently open interface ("Loot", "Char", "Inv" or ""), for the "Gui Open" condition.
	void setOpenGui(string gui, string other_unit) {
		m_open_gui = std::move(gui);
		m_open_gui_other = std::move(other_unit);
	}
	const string &openGui() const { return m_open_gui; }
	// Retail ending (mission26 end_A..end_D movie), 0 if none played
	void setRetailEnding(char ending) { m_retail_ending = ending; }
	char retailEnding() const { return m_retail_ending; }
	const string &openGuiOther() const { return m_open_gui_other; }
	// Random encounters: spawn the retail force on a missionY landscape. Returns units spawned.
	// team: the force's retail team (retailEncounterTeam); -1 derives it from the force alone
	int spawnRandomForce(const string &force_name, int seed, int force_index = 0, int team = -1);
	void triggerMissionFailed(const string &reason);
	bool isMissionFailed() const { return m_mission_failed; }
	const string &missionFailReason() const { return m_mission_fail_reason; }
	void dismissMissionFail();
	const TriggerVM &triggerVM() const { return m_trigger_vm; }
	TriggerVM &triggerVM() { return m_trigger_vm; }

	const vector<string> &debriefLines() const;
	bool isDebriefPending() const { return m_debrief_pending; }
	const string &debriefTitle() const { return m_debrief_title; }
	void dismissDebrief();
	void openDebrief(const string &title = "");
	bool isInCombat() const;

	const vector<PlacedMine> &placedMines() const { return m_placed_mines; }

	int livingEnemies() const { return m_living_enemies; }
	int initialEnemies() const { return m_initial_enemies; }
	int initialVips() const { return m_initial_vips; }
	int livingVips() const { return m_living_vips; }
	int initialObjectives() const { return m_initial_objectives; }
	bool isMissionComplete() const { return m_mission_complete; }

  private:
	SoldierRPG *retailItemUser(Actor *actor, string &name);
	bool consumeRetailItem(Actor *actor, SoldierRPG &rpg, const string &name, int entry_id);
	int applyRetailConsumable(Actor *actor, SoldierRPG &rpg, const string &name,
							  const OtherItemProto &);
	bool placeRetailTrap(Actor *actor, SoldierRPG &rpg, int entry_id);
	// Sets off a converted retail map trap (trap_zone with a trap proto): retail Min..Max damage x
	// ammo variant, damage type and radius from Other_items. False if the trap has no retail data.
	bool detonateRetailMapTrap(Trigger &trap);
	bool useRetailDetonator(Actor *actor);
	void updateNpcUnarmed();
	bool disarmPlacedMine(Actor *actor, SoldierRPG &rpg, float max_dist);
	EntityRef findTrapTarget(const float3 &pos, float max_dist) const;
	bool useToolCharge(Actor *actor, SoldierRPG &rpg, const char *skill);
	void tickRetailItems(Actor *actor, SoldierRPG &rpg, const string &name, double game_seconds);
	// Retail natural healing of the squad (BOS.exe 0x4fc84e / 0x57c770), mission seconds
	void tickNaturalHealing(double mission_seconds);

	static ActorInventory defaultSquadInventory();
	static ActorInventory tutorial1Inventory();
	static ActorInventory buildInventoryFromSnapshot(const SoldierRPG &rpg);
	int applyWorldDelta();
	void finalizeMissionDebrief(const string &map_str, bool is_victory);
	void buildITBUnifiedQueue();
	void advanceITBUnifiedTurn();
	void initEnemyTurnAP(EntityRef ref);
	void syncVehicleInstanceFromState();
	void syncVehicleTrunkFromCampaign();
	bool squadHasPerk(const char *perk_name) const;
	int squadPerkRank(const string &perk_name) const;

	static SinglePlayerMode *s_active_instance;
	static void applyRetailRecruitStats(SoldierRPG &, const RetailRecruit &);
	string m_open_gui, m_open_gui_other;
	char m_retail_ending = 0;
	bool m_encounter_exit_requested = false;

	PlayableCharacter *m_pc = nullptr;
	int m_active_pc = 0;
	vector<EntityRef> m_pc_spawn_zones;
	EntityRef m_arrival_spawn;
	// Entity slots holding the map's own units at load (before the squad and anything spawned
	// later). A unit in another slot was spawned after the map load (a script, a random force):
	// it is saved with its proto and state and re-created (retail 0x6a0020 saves the whole map).
	vector<bool> m_map_actor_slots;
	// applyWorldDelta: saved index of a re-created spawned unit -> its new entity index
	std::map<int, int> m_delta_index_remap;

	string m_pending_next_map;
	bool m_mission_complete = false;
	bool m_return_to_menu = false;
	bool m_mission_failed = false;
	string m_mission_fail_reason;
	bool m_had_living_pc = false;
	bool m_victory_triggered = false;
	bool m_win_screen = false;
	double m_complete_timer = 0.0;
	int m_initial_enemies = 0;
	int m_living_enemies = 0;
	std::map<string, int> m_script_vars;
	vector<string> m_script_objectives;
	double m_mission_timer = -1.0;
	double m_natural_heal_clock = 0.0; // mission seconds since the last natural heal
	int m_initial_vips = 0;
	// fin22: the retail random encounter team matrix is in force on this map (0x4f7690); saved
	// with the map state (WorldDeltaState::encounter_teams)
	bool m_encounter_teams = false;
	int m_living_vips = 0;
	int m_initial_objectives = 0;
	double m_barrier_toast_cooldown = 0.0;
	double m_exit_cohesion_toast_cooldown = 0.0;
	double m_trap_scan_accum = 0.0;
	double m_npc_unarmed_accum = 0.0;
	std::set<int> m_detected_traps;
	std::set<int> m_light_step_traps;

	string m_last_speech_zone;
	string m_pending_speech_tag;
	string m_active_notification;
	bool m_in_bunker_exit = false;
	bool m_in_radiation_zone = false;
	std::deque<string> m_toasts;

	vector<PendingGrenade> m_grenades;
	VehicleState m_vehicle;
	VehicleInstance m_vehicle_inst;
	bool m_vehicle_initialized = false;
	EntityRef m_parked_vehicle_zone;
	int m_aim_zone = 0;
	vector<int3> m_removed_actor_positions;
	bool m_has_key_doors_rule = false;
	vector<string> m_world_text_rules;
	bool m_world_text_announced = false;
	double m_mission_elapsed = 0.0;
	bool m_enemy_turn = false;
	double m_enemy_turn_timer = 0.0;
	vector<EntityRef> m_enemy_turn_queue;
	int m_enemy_turn_idx = 0;
	double m_enemy_unit_timer = 0.0;
	double m_enemy_unit_elapsed = 0.0;
	double m_enemy_group_move_time = -1.0; // fin24: m_enemy_unit_elapsed when a unit last moved
	static constexpr double enemy_turn_cap_seconds = 30.0;
	float m_wm_leg_px = 0.0f, m_wm_travelled_px = 0.0f, m_wm_frame_accum = 0.0f;
	float m_wm_from_radius = 0.0f, m_wm_to_radius = 0.0f;
	float2 m_wm_pos, m_wm_target;
	bool m_wm_has_pos = false;
	bool m_vehicle_requires_repair = false; // boarded vehicle's "Requires Repair Object"
	float m_wm_terrain = 1.0f; // retail [wm+0x102]
	string m_wm_from_map, m_wm_to_map;
	vector<int> m_itb_pc_queue;
	int m_itb_pc_idx = 0;
	vector<EntityRef> m_itb_unified_queue;
	int m_itb_unified_idx = 0;
	std::map<int, EnemyTurnAP> m_enemy_turn_ap;
	struct AutoAttack {
		EntityRef target;
		Maybe<AttackMode> mode;
		bool kick_special = false;
		float ap_cost = 0.0f;
		bool issued = true; // an attack order was sent and has not been seen running yet
		double wait = 0.0;
	};
	std::map<EntityRef, AutoAttack> m_auto_attacks;
	void updateAutoAttacks(double time_diff);
	int m_tb_preference = 0;
	bool m_fast_tb = false;
	bool m_in_combat = false;
	double m_mission_clock_frac = 0.0; // world seconds not yet added to the clock (< 1 ms)
	double m_combat_quiet_time = 0.0;
	// Hostiles that took part in the current combat: retail combat does not end while one of
	// them lives, even out of sight (FINDINGS R3.6).
	vector<EntityRef> m_combat_engaged;
	// Hostiles engaged when END CMBT was pressed: they fight on in real time without restarting
	// combat until they drop their PC target (retail4 R4.7).
	vector<EntityRef> m_end_combat_ignored;
	// Retail kill XP earned in turn-based mode, paid when the game returns to real time
	// (Squad::OnKill 0x4e0617 pools it while the TB flag is set; 0x5071c5 flushes it).
	int m_tb_kill_xp_pool = 0;
	void noteEngagedHostiles();
	bool engagedHostileAlive() const;
	void flushTBKillXP();
	void updateCombatState(double time_diff);
	CombatMode preferredCombatMode() const;
	// STB: index one past the last queue entry of the current enemy squad.
	int enemyGroupEnd(int start) const;
	int squadTurnGroups() const; // player squad + enemy groups of the Squad TB round
	void beginEnemyGroup(int start);
	bool m_has_pending_camera_target = false;
	float3 m_pending_camera_target = float3(0.0f, 0.0f, 0.0f);
	TriggerVM m_trigger_vm;
	bool m_debrief_pending = false;
	string m_debrief_title;
	vector<PlacedMine> m_placed_mines;
	// Retail per-object "xpflag" (entity+0x189): 0 for every map-placed object (Entity ctor
	// 0x5e0963, no .mis stores it); entity indices whose flag is set
	std::set<int> m_xpflag_entities;
	bool m_map_state_restored = false;
	SquadFormation m_squad_formation = SquadFormation::wedge;
	SquadStance m_squad_stance = SquadStance::follow;
};

}
