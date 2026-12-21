// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/chr_format.h"
#include "game/game_mode.h"
#include "game/mp_options.h"
#include "game/mp_screens.h"
#include "game/retail_light.h"
#include <deque>
#include <functional>
#include <map>
#include <set>

namespace game {

struct SoldierRPG;
class MpEffectHost;

struct CtfFlag {
	int team = 0;
	float3 home_pos = float3(0, 0, 0);
	float3 pos = float3(0, 0, 0);
	int carrier_client = -1;
	EntityRef carrier_ref;
	bool at_home = true;
	double dropped_timer = 0.0;
};

struct ScavengerTag {
	int id = 0;
	float3 pos = float3(0, 0, 0);
	int carrier_client = -1;
	EntityRef carrier_ref;
	int last_owner_client = -1;
	bool collected = false;
};

struct ReplicatedVehicle {
	int client_id = -1;
	string type;
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	float dir_angle = 0.0f;
	int hp = 0;
	int seat = 0;
	int vehicle_id = 0;
	bool has_cannon = false;
	float cannon_cooldown = 0.0f;
};

class DeathMatch {
  public:
	using CtfFlag = ::game::CtfFlag;
	using ScavengerTag = ::game::ScavengerTag;
	using ReplicatedVehicle = ::game::ReplicatedVehicle;

	virtual ~DeathMatch() = default;
	virtual vector<ReplicatedVehicle> activeVehicles() const = 0;
	virtual bool fireClientVehicleCannon(int client_id, const float3 &target_pos) { return false; }
	virtual bool dismountClientVehicle(int client_id) { return false; }

	virtual const vector<CtfFlag> &ctfFlags() const {
		static const vector<CtfFlag> empty;
		return empty;
	}
	virtual const vector<ScavengerTag> &scavengerTags() const {
		static const vector<ScavengerTag> empty;
		return empty;
	}
	virtual bool isMatchOver() const { return false; }
	virtual const string &winnerText() const {
		static const string empty;
		return empty;
	}
	// Did this client win the finished match (its team in team modes)
	virtual bool clientWon(int client_id) const { return false; }
	virtual double matchTimeRemaining() const { return 0.0; }
	virtual int teamScore(int team) const { return 0; }
	virtual bool isTeamMode() const { return false; }
	// Number of teams in team modes (net.numTeams, up to 8; CTF and Assault use 2)
	virtual int teamCount() const { return isTeamMode() ? 2 : 0; }
	virtual int clientTeam(int client_id) const { return 0; }
	// End screen table (retail5 R5.6): team name, frags (the team's kills), winning team or -1
	virtual string teamName(int team) const { return "Team " + toString(team + 1); }
	virtual int teamFrags(int team) const { return 0; }
	virtual int winnerTeam() const { return -1; }
	virtual bool isTurnBased() const { return false; }
	// mp30: game.turnBasedMulti (world+0x791): 0 Off (CTB), 1 Individual (world+0x427 = 1: every
	// unit is its own group, 0x509700), 2 Squad (world+0x427 = 2: a squad moves at once, 0x509480)
	virtual int turnBasedMode() const { return isTurnBased() ? 2 : 0; }
	// Individual mode: the unit whose turn it is (the current group's unit); none otherwise
	virtual EntityRef activeTurnUnit() const { return EntityRef(); }
	virtual int activeTurnClient() const { return -1; }
	virtual double turnTimeRemaining() const { return 0.0; }
	virtual float activeTurnAp() const { return 0.0f; }
	virtual float clientTurnAp(int client_id) const { return 0.0f; }
	// mp29: a unit's SentryAI state as the server keeps it (Squad 0x4e0130 gives every unit of a
	// human squad one, no MP test): mode +0x1ad (0 Off, 1 Defensive, 2 Aggressive), accuracy
	// threshold level (sentryThresholdPercent, +0x1b1), Defensive alert (the flashing tab) and
	// overwatch armed (actor +0xfe8)
	struct SentryView {
		int mode = 0, threshold = 2;
		bool alert = false, armed = false;
		int ap = -1, max_ap = -1; // the server's AP of the unit (whole points; -1: unknown)
		bool operator==(const SentryView &) const = default;
	};
	virtual SentryView sentryView(EntityRef) const { return {}; }
	// Turn-based game: whether it is the unit's own turn (vfunc 0x7fc = 0x570be0: its side's
	// turn and the unit has not ended its own turn, e.g. by arming overwatch). Always true
	// outside turn-based games.
	virtual bool unitOwnTurn(EntityRef) const { return true; }
	virtual int pointBudget() const { return 5000; }
	// Retail server options (line of sight, time of day, team observer, ...)
	virtual const MpServerOptions &serverOptions() const {
		static const MpServerOptions defaults;
		return defaults;
	}
	virtual int lightingHour() const { return 12; }
	virtual i64 worldClock() const { return retailMpClock(12); }
	// Actors whose sight the local player shares (net.lineOfSightType, net.spectateAlliesOnly).
	// Returns false when everything is visible (line of sight Off, or a free observer).
	virtual bool visionRefs(vector<EntityRef> &out) const { return false; }

	// Retail game_setup (hosted games): between games the server waits in the lobby for the
	// host's Start Game; a client that joined during a game waits there too
	// (game_setup_panel, gameSetupWait1 / 2)
	virtual bool isLobby() const { return false; }
	virtual bool isHostedGame() const { return false; }
	virtual bool isClientWaiting(int client_id) const { return false; }
	virtual const MpGameSetup &gameSetup() const {
		static const MpGameSetup defaults;
		return defaults;
	}

	virtual void sendChatMessage(const string &msg) {}
	virtual const std::deque<string> &chatLog() const {
		static const std::deque<string> empty;
		return empty;
	}

	// Retail Say: (the ' bar, message 0x12e, see mpSayShow): the text is spoken over the
	// player's current unit. The server relays it to every player with no range check; the
	// receiving view shows it as floating text in the speaker's colour when it shows the unit.
	struct SayEvent {
		int client_id = -1; // speaker (-1: the server's own player)
		EntityRef speaker;
		string text;
	};
	virtual void sendSay(EntityRef speaker, const string &text) {}
	// Says received since the last call (with a unit in this world)
	vector<SayEvent> drainSayEvents() {
		vector<SayEvent> out;
		out.swap(m_say_events);
		return out;
	}

	// Server notices that retail shows in an OK message box rather than in the chat log
	// (START GAME with a player not ready: net_playersReady, r7_A_st1)
	vector<string> drainNoticeBoxes() {
		vector<string> out;
		out.swap(m_notice_boxes);
		return out;
	}

  protected:
	vector<SayEvent> m_say_events;
	vector<string> m_notice_boxes;
};

// MP sides: in team modes units of another team (faction), otherwise units of another player
bool mpEnemies(const World &, const Actor &, const Actor &);

class DeathMatchServer : public GameModeServer, public DeathMatch {
  public:
	static constexpr int respawn_delay = 5;
	// net.squadSelectTime runs on the client's RECRUITS (0x4d8520); the server's own check of
	// it waits this much longer so that a squad sent at 0:00 still counts
	static constexpr double squad_time_slack = 2.0;
	static constexpr double objective_cooldown = 5.0;
	static constexpr int objective_score = 5;
	static constexpr int ctf_score_limit = 3;
	static constexpr int dm_score_limit = 25;
	static constexpr double ctf_flag_return_delay = 30.0;
	static constexpr double rematch_delay = 10.0;
	static constexpr double turn_duration = 20.0;
	static constexpr float attack_ap_cost = 4.0f;

	using AdminCallback = std::function<bool(int client_id, bool ban, const string &reason)>;
	using UnbanCallback = std::function<bool(const string &ip)>;

	//TODO: decrease data sent over the net
	DeathMatchServer(World &world, string mode = "deathmatch", int squad_size = 1,
					 double time_limit = 600.0, int score_limit = 0, bool friendly_fire = false,
					 int turn_based = 0, int point_budget = 5000);

	void setAdminCallback(AdminCallback cb) { m_admin_callback = std::move(cb); }
	void setUnbanCallback(UnbanCallback cb) { m_unban_callback = std::move(cb); }
	// Clients allowed to use host commands (/start, /kick, /ban, /unban, /password)
	void setIsAdminCallback(std::function<bool(int client_id)> cb) {
		m_is_admin_callback = std::move(cb);
	}
	void setPasswordCallback(std::function<void(const string &)> cb) {
		m_password_callback = std::move(cb);
	}
	// Retail game_setup. `hosted`: a player hosts the game (ServerConfig::m_local_admin): the
	// server starts in the lobby, returns to it after each game and Start Game (the host's
	// /start) reloads the mission through the start callback. Dedicated servers rematch on
	// their own (FreeFT).
	void setGameSetup(const MpGameSetup &, bool hosted);
	void setSetupCallback(std::function<void(const MpGameSetup &)> cb) {
		m_setup_callback = std::move(cb);
	}
	void setStartCallback(std::function<void()> cb) { m_start_callback = std::move(cb); }
	bool isLobby() const override { return m_lobby; }
	bool isHostedGame() const override { return m_hosted; }
	bool isClientWaiting(int client_id) const override;
	const MpGameSetup &gameSetup() const override { return m_setup; }
	// The all-squads-ready gate (0x63e090 / 0x63e0d0): held players, squads released, started
	bool isClientHeld(int client_id) const { return m_start_gate.count(client_id) > 0; }
	MpStartGate startGate() const { return m_gate; }
	// Squads, teams and chat kept over a mission reload (retail keeps the squads between
	// games: "Experience and level-ups now propagated through multiple maps", 1.27)
	struct Carry {
		std::map<int, GameClient> clients;
		std::map<int, vector<CustomSoldierDef>> soldier_defs;
		std::map<int, int> team_overrides;
		std::set<int> spectators;
		std::deque<string> chat_log;
		int games_played = 0;
	};
	Carry exportCarry() const;
	// Starts the game on the reloaded mission with the carried squads
	void importCarry(Carry);

	GameModeId typeId() const override { return GameModeId::death_match; }
	const string &modeName() const { return m_mode_name; }
	int squadSize() const { return m_squad_size; }
	int effectiveScoreLimit() const;
	// Retail game.friendlyFire is a chance (0-100%) that a squaddie in the line of fire is hit;
	// every call rolls it once.
	bool friendlyFire() const;
	void setOptions(const MpServerOptions &);
	// The soldier sheet (SPECIAL / skills / perks / traits) a client sent for this PC
	const CustomSoldierDef *soldierDef(EntityRef) const;
	// Retail bandage counter of a soldier (First Aid / Doctor / natural healing)
	int bandages(EntityRef) const;
	// Skilldex skills on the MP server (sneak toggle, lockpick, steal, traps, science, repair;
	// First Aid / Doctor go through useMedicalSkill). Returns the retail log line for the user.
	string useMpSkill(int client_id, EntityRef user, EntityRef target, int skill_id);
	// One move of the steal window (BOS.exe 0x559920, SinglePlayerMode::stealItem rules): the
	// victim's backpack stack `inv_idx` to the thief, or (plant) the thief's onto the victim.
	string mpSteal(int client_id, EntityRef thief, EntityRef victim, int inv_idx, int count,
				   bool plant);
	// Use of the item in a hand ([ / ], useHand1 / useHand2 0x49efa0): traps are set (Traps roll
	// 0x5cf330), the detonator sets off the user's trigger traps
	string useMpHandItem(int client_id, EntityRef user, int hand);
	// Use of a backpack item from the inventory screen (double-click / USE, as SP's
	// useRetailItem): chems, drinks, food, books and stimpaks straight from the backpack stack
	// `inv_idx` (its proto id must be `proto_id`), through useMpConsumable
	string useMpBackpackItem(int client_id, EntityRef user, int inv_idx, const string &proto_id);
	// Level-up spending of one soldier (skill raises, perks) sent by the character screen
	string mpLevelUp(int client_id, EntityRef pc, MemoryStream &actions);
	// The unit's live sheet (blk1): the soldier sheet plus its running retail timed effects
	// (chem / drink stages, withdrawal, overdose counter; retail keeps them on the unit's stats,
	// the same unit code in MP). Null when the unit has none; Actor::combatSheet returns it.
	const SoldierRPG *mpLiveSheet(EntityRef) const;
	// fin26: a player's attack command dropped from the unit's queue before it ran (retail
	// 0x545a10; retail only charges an attack when it runs): CTB AP paid by payCtbAP come back
	void refundCtbAttackAP(EntityRef actor_ref, const Order &order);
	// fin28: the SentryAI commanded target (+0x1bd) in MP. Retail gives every unit of a human
	// squad a SentryAI (Squad 0x4e0130, +0x159 == 2, no MP test) with mode Off (0x53de60), and a
	// CTB attack command sets the target (0x546760 -> 0x2e0 only with world+0x427 == 0); the
	// think 0x53df00 then shoots it (commanded first in 0x53f480, before the Off test). A move,
	// pick-up or use command clears it (0x576c8a -> 0x2c4); an attack replaces it.
	void setCommandedTarget(EntityRef unit, const AttackOrder &);
	// (0x2c4 = 0x53edb0 also drops the current target +0x1b9)
	void clearCommandedTarget(EntityRef unit) {
		m_commanded.erase(unit);
		if(auto it = m_sentry.find(unit); it != m_sentry.end())
			it->second.target = EntityRef();
	}
	// mp29: the sentry commands (dispatcher 0x0e mode -> brain 0x2c8, 0x0f accuracy -> 0x2d0;
	// no MP or TB test there: retail's HUD / keys only send them outside TB, 0x49eb60) and the
	// overwatch command (0x20, dispatcher 0x576819: TB / ITB, full AP, arms +0xfe8 and ends the
	// unit's turn, 0x5072c0). Return the refusal line for the client (empty when done).
	string setMpSentry(int client_id, EntityRef unit, int mode, int threshold_level);
	string mpOverwatch(int client_id, EntityRef unit);
	SentryView sentryView(EntityRef) const override;
	bool unitOwnTurn(EntityRef) const override;
	// SentryAI attackers list (0x53ef80), overwatch disarm by the attack (0x54dc40, no Twitch
	// Gamer roll in MP), the TB step AP of a move (0x55ba20)
	void onUnitHit(EntityRef victim, EntityRef source) override;
	void onUnitAttackFired(EntityRef unit) override;
	bool payUnitMoveStep(EntityRef unit, float step_dist, float reserve, bool climb) override;
	// The unit's AP: CTB (regenerated) and TB (refilled when its squad's turn starts)
	float unitAP(EntityRef unit) const;
	EntityRef commandedTarget(EntityRef unit) const {
		auto it = m_commanded.find(unit);
		return it == m_commanded.end() ? EntityRef() : it->second.target;
	}
	// Max HP change of the live sheet's effects against the plain sheet (0 without effects)
	int mpEffectMaxHPDelta(EntityRef) const;
	// Player-set traps a client knows about: its own side's and those its units detected
	// (0x5ce341); the Traps skill can disarm them (0x5d0750)
	bool mpTrapKnown(int trap_index, int client_id) const;
	// Runs every unit's timed effects for `game_seconds` (the server tick passes the world
	// clock's game time; tools use it to skip hours)
	void advanceMpEffects(double game_seconds);
	// The kill XP a squad holds in turn-based play (Squad +0x3f, 0x4e061c)
	int killXPPool(int client_id) const;
	// Traps set by players in this game
	int mpTrapCount() const { return (int)m_mp_traps.size(); }
	// Retail MP experience (net.allowXP, world+0x7b9): XP and level of a soldier in this game.
	// Gained XP lives only as long as the game (no carry-over: retail quirk kept).
	struct MpXpState {
		int xp = 0;			 // total: the sheet's XP + gained in this game
		int gained = 0;		 // gained in this game
		int level = 1;		 // level from xp
		int level_hp = 0;	 // max HP gained from level-ups in this game
		int skill_points = 0, perk_points = 0, levels_since_perk = 0;
		// The soldier's sheet after level-up spending in this game (character screen DONE,
		// 0x467900 -> 0x634aa0); like the XP it does not carry over
		bool has_game_def = false;
		CustomSoldierDef game_def;
	};
	const MpXpState *mpXpState(EntityRef) const;
	// The XP state of a soldier at the start of a game (the sheet's XP and its level)
	static MpXpState newMpXpState(int sheet_xp);
	// ... with the sheet's unspent level-up points and perk counter (review sheet, fin22)
	static MpXpState newMpXpState(const CustomSoldierDef &sheet);
	// Adds XP to `st` and applies the level-ups (retailApplyLevelUp with `sheet`); returns the
	// number of levels gained
	static int applyMpXP(MpXpState &st, const SoldierRPG &sheet, int amount);
	// One level-up spending step on a soldier's game sheet (retail char screen, 0x60fbc3 skill
	// raise / 0x60ec70 perk eligibility): kind 0 raises skill `skill` for skillPointCost points
	// (+1, +2 tagged); kind 1 takes perk `perk` for a perk point. False if not allowed.
	static bool applyMpLevelUp(CustomSoldierDef &def, int &skill_points, int &perk_points,
							   int level, int kind, int skill, const string &perk);
	// Gives `amount` XP (retail AddExperience 0x576fb0: nothing in MP unless Allow XP is on) to
	// the soldier `ref`; level-ups add their HP. Returns false if XP is off.
	bool addMpXP(EntityRef ref, int amount);
	const MpServerOptions &serverOptions() const override { return m_options; }
	int lightingHour() const override { return m_clock.hour(); }
	i64 worldClock() const override { return m_clock.clock_ms; }
	bool isTeamMode() const override;
	int teamCount() const override;
	int clientTeam(int client_id) const override { return clientTeamFaction(client_id); }
	string teamName(int team) const override { return teamDisplayName(team); }
	int teamFrags(int team) const override;
	int winnerTeam() const override { return m_winner_team; }
	bool isTurnBased() const override { return m_turn_based; }
	int turnBasedMode() const override { return m_turn_based ? m_tb_mode : 0; }
	EntityRef activeTurnUnit() const override { return m_active_turn_unit; }
	int activeTurnClient() const override { return m_active_turn_client; }
	double turnTimeRemaining() const override { return m_turn_based ? max(0.0, m_turn_timer) : 0.0; }
	float activeTurnAp() const override { return clientTurnAp(m_active_turn_client); }
	// mp30: command 0x0d (characterEndTurn, 0x477a80 -> dispatcher 0x576319): on the unit's own
	// turn its leftover AP become AC (0x814) and its turn ends (0x5072c0)
	string mpEndUnitTurn(int client_id, EntityRef unit);
	// mp30: the turn groups in their order (0x510a90 / 0x510310): the current one is
	// turnGroupIndex(); each holds the client and its units
	struct TurnGroup {
		int client_id = -1;
		vector<EntityRef> units;
		float key = 0.0f; // 0x50b160: mean of current PE x AP / max AP over the units
	};
	const vector<TurnGroup> &turnGroups() const { return m_tb_groups; }
	int turnGroupIndex() const { return m_tb_group_idx; }
	float clientTurnAp(int client_id) const override;
	int pointBudget() const override { return m_point_budget; }

	void tick(double time_diff) override;
	void onMessage(MemoryStream &, MessageId, int source_id) override;
	vector<ReplicatedVehicle> activeVehicles() const override;
	bool fireClientVehicleCannon(int client_id, const float3 &target_pos) override;
	bool dismountClientVehicle(int client_id) override;

	const vector<CtfFlag> &ctfFlags() const override { return m_ctf_flags; }
	const vector<ScavengerTag> &scavengerTags() const override { return m_scavenger_tags; }
	bool isMatchOver() const override { return m_match_over; }
	const string &winnerText() const override { return m_winner_text; }
	bool clientWon(int client_id) const override {
		return isTeamMode() ? m_winner_team >= 0 && clientTeam(client_id) == m_winner_team :
							  m_winner_client >= 0 && client_id == m_winner_client;
	}
	double matchTimeRemaining() const override { return max(0.0, m_match_time_limit - m_match_elapsed); }
	int teamScore(int team) const override {
		return (team >= 0 && team < mp_max_teams) ? m_team_scores[team] : 0;
	}

	void sendChatMessage(const string &msg) override;
	const std::deque<string> &chatLog() const override { return m_chat_log; }
	void sendSay(EntityRef speaker, const string &text) override;
	// Relays a Say: from `client_id` (-1: the server's player) to every client
	void relaySay(int client_id, EntityRef speaker, const string &text);

	struct ClientInfo {
		ClientInfo();
		void save(MemoryStream &) const;
		void load(MemoryStream &);

		double next_respawn_time;
		int kills, self_kills, deaths;
		int team_id;
		int max_pcs;
		bool is_respawning;
		bool in_vehicle = false;
		string vehicle_type;
		float vehicle_angle = 0.0f;
		int vehicle_hp = 0;
		int vehicle_seat = 0;
		int vehicle_id = 0;
		float vehicle_cannon_cooldown = 0.0f;
		bool is_spectator = false;
		bool is_ready = false;
		bool is_waiting = false; // joined during a game in progress (game_setup_panel)
		// Lobby list (mp12, r5_mpB2): the Team drop-down is on Auto-Select (no /team pick), and
		// the client is the host (its row always shows the ready check)
		bool team_auto = true;
		bool is_host = false;
	};

  private:
	struct ScavengerTrack {
		EntityRef actor_ref;
		int max_item_count = 0;
	};

	void ensureSpawnZones();
	void initCtfFlags();
	void updateCtfFlags(double time_diff, bool &state_dirty);
	void dropClientFlags(int client_id, const float3 *drop_pos = nullptr,
						 EntityRef carrier_filter = EntityRef());
	void initScavengerTags();
	void updateScavengerTags(double time_diff, bool &state_dirty);
	void dropClientScavengerTags(int client_id, const float3 *drop_pos = nullptr,
								 EntityRef carrier_filter = EntityRef());
	void checkVictoryConditions();
	void resetMatch();
	void startClock();
	void tickClock(double time_diff);
	void resetSkirmishRound();
	void replicateMatchState(int target_id);
	void broadcastChatLine(const string &line);
	void sendTeamChatLine(int team, const string &line);
	void sendSystemMessage(int target_id, const string &line);
	// mp30: ends the current group's turn (0x507610: squadEndTurn 0x22, /endturn, the timer
	// 0x5079c0) and starts the next group's; builds the groups when none exist (0x506b30)
	void advanceTurn();
	// mp30: retail's turn groups (0x506b30 / 0x509480 / 0x509700, sorted by 0x510a90)
	void rebuildTurnGroups();
	float turnGroupKey(const TurnGroup &) const;
	bool turnGroupHasTurn(const TurnGroup &) const;
	void startTurnGroup(int idx);
	void passTurnGroups();
	bool unitLiving(EntityRef) const;
	bool hasLivingPC(int client_id) const;
	bool checkLastSideStanding();
	bool hasRetailAssaultGoals();
	bool updateRetailAssault(double time_diff);
	void receiveSoldierDefs(int client_id, MemoryStream &);
	void applySoldierDef(const PCIndex &, bool keep_damage = false);
	string teamDisplayName(int team) const;
	string teamWinText(int team) const;
	string changePassword(const string &command);
	void startGame(int requester);
	void receiveGameSetup(int client_id, MemoryStream &);
	void reportOutOfSync(int client_id);
	string useMedicalSkill(int client_id, EntityRef medic, EntityRef patient, int skill_id);
	void replicateGameSetup(int target_id);
	void enterLobby();
	ActorInventory pcInventory(const PCIndex &, const PlayableCharacter &) const;
	double turnTimeLimit() const;
	static int estimateClassCost(int class_id);
	void countTeamActors(int total_pcs[mp_max_teams], int alive_pcs[mp_max_teams],
						 EntityRef exclude_ref = EntityRef()) const;

	int clientTeamFaction(int client_id) const;
	int hostTeamFaction() const;
	int findOpenSeat(int vehicle_id) const;
	void dismountClient(int client_id, bool replicate_self);
	void onClientConnected(int client_id, const string &nick_name) override;
	void onClientDisconnected(int client_id) override;
	void onKill(EntityRef target, EntityRef killer) override;
	void replicateClientInfo(int client_id, int target_id);

	string m_mode_name;
	int m_squad_size;
	int m_next_vehicle_id = 1;
	double m_match_time_limit = 600.0;
	int m_score_limit = 0;
	bool m_friendly_fire = false;
	bool m_turn_based = false;
	int m_tb_mode = 0; // mp30: 0 Off, 1 Individual, 2 Squad (game.turnBasedMulti)
	vector<TurnGroup> m_tb_groups;
	int m_tb_group_idx = -1;
	EntityRef m_active_turn_unit;
	int m_point_budget = 5000;
	MpServerOptions m_options;
	int m_lighting_hour = 12; // the game's start hour
	RetailMpClock m_clock;	  // world clock while a game runs (mp12)
	int m_games_played = 0;
	bool m_all_games_played = false;
	double m_server_clock = 0.0;
	std::set<pair<int, int>> m_dead_pcs; // (client, pc) killed while respawning is off
	std::map<int, double> m_client_join_time;
	std::map<int, vector<CustomSoldierDef>> m_soldier_defs;
	int m_active_turn_client = -1;
	double m_turn_timer = turn_duration;
	AdminCallback m_admin_callback;
	UnbanCallback m_unban_callback;
	std::function<bool(int)> m_is_admin_callback;
	std::function<void(const string &)> m_password_callback;
	std::function<void(const MpGameSetup &)> m_setup_callback;
	std::function<void()> m_start_callback;
	MpGameSetup m_setup;
	bool m_hosted = false;
	bool m_lobby = false;
	Carry m_carry;
	// Retail all-squads-ready gate (mp14, mpStartGateStep): the players of a hosted game at its
	// start are held until each has a squad, then spawn together; the start message closes
	// their CONNECTING lists once every held squad is in
	std::set<int> m_start_gate;
	MpStartGate m_gate;
	double m_gate_armed_time = 0.0;
	void armStartGate(const std::set<int> &players);
	void updateStartGate();
	std::set<int> m_out_of_sync; // players reported out of sync (once each, 0x632c90)
	// Mutable per-soldier state retail keeps on the unit (the sheets are read-only here)
	friend class MpEffectHost;
	struct MpPcState {
		int bandages = 0; // actor+0x285: First Aid +1 (max 3), Doctor -1, natural healing
		double sneak_check = 0.0; // server clock of the next Sneak::Update test (0x5a1fe0)
		// Retail timed effects on the unit (blk1): `live` = `live_def` + the effects' deltas
		// (SoldierRPG::timed_effects keeps the effects and their applied mods)
		std::shared_ptr<SoldierRPG> live;
		CustomSoldierDef live_def;
	};
	// The live sheet of a unit, created / rebuilt from its soldier sheet (level-up spending,
	// books) with the running effects re-applied; null for a unit without a sheet
	SoldierRPG *mpLiveSheetFor(EntityRef);
	// Chems, drinks, food and books from a hand, or (inv_idx >= 0) from that backpack stack
	// (useRetailConsumable / retailBookGain, as SP)
	string useMpConsumable(int client_id, Actor &actor, int hand, int inv_idx = -1);
	// Advances every unit's timed effects by the world clock's game time
	void tickMpEffects();
	i64 m_effects_clock = -1;
	void mpStatsChanged(Actor &actor);
	// Traps skill on a player-set trap in reach (0x5d0750); "" if there is none
	string disarmMpTrap(int client_id, Actor &user, const SoldierRPG &rpg, bool &found);
	void detectMpTraps();
	std::map<pair<int, int>, MpXpState> m_pc_xp; // (client, pc) of this game
	std::set<int> m_xpflag_objects; // retail xpflag of map objects (lockpick, science)
	MpXpState &mpXp(const PCIndex &);
	void mpKillXP(EntityRef target, EntityRef killer);
	void tickSneak();
	string toggleMpSneak(int client_id, Actor &actor);
	// Charges the AP of a Skilldex skill: short skills need the full cost, long ones (Repair)
	// run with fewer AP and take all. False if refused (not this client's turn, too few AP).
	bool chargeMpSkillAP(int client_id, Actor &actor, int skill_id);
	std::map<EntityRef, MpPcState> m_pc_state;
	// Retail Squad kill-XP pool (+0x3f): in TB (world+0x427) a kill adds to it (0x4e061c) and
	// the squad gets it when its turn starts (0x50a10d, MP only) or combat ends (0x5071fc)
	std::map<int, int> m_kill_xp_pool;
	void awardSquadKillXP(int client_id, int amount);
	void flushKillXPPool(int client_id);
	std::map<int, int> m_steal_caught; // per client: how often a thief was caught
	// The private state of a client's soldiers (XP, level-up points, the game sheet, caught
	// counter); sent after every change
	void sendPcState(int client_id);
	struct MpTrap {
		float3 pos;
		string proto_id;
		int owner_client = -1;
		EntityRef owner, target;
		int skill_roll = 0;
		float radius = 16.0f;
		bool timed = false, armed = false, target_open = false;
		float arm_timer = 1.5f;
		std::set<int> detected_by; // clients whose units found it (log_trapFound, 0x5ce341)
	};
	vector<MpTrap> m_mp_traps;
	void tickMpTraps(double time_diff);
	bool chargeMpAP(int client_id, Actor &actor, float cost, bool long_action);
	bool m_skirmish_round_started = false;
	bool m_skirmish_round_awarded = false;
	bool m_skirmish_round_reset_pending = false;
	int m_assault_attacker_team = 0;
	bool m_assault_halftime_swapped = false;
	// Retail assault: the map's goal switches (tag "GoalSwitch", the "MP - Team Victory"
	// condition). Attackers (team 1) win by throwing one; defenders (team 0) win on time.
	vector<EntityRef> m_assault_goals;
	bool m_assault_goals_scanned = false;
	double m_assault_goal_progress = 0.0;
	std::map<int, double> m_assault_capture_progress;
	double m_match_elapsed = 0.0;
	double m_match_sync_timer = 0.0;
	int m_team_scores[mp_max_teams] = {};
	bool m_match_over = false;
	double m_rematch_timer = 0.0;
	string m_winner_text;
	int m_winner_team = -1, m_winner_client = -1; // winning team (team modes) or client, -1 none
	vector<CtfFlag> m_ctf_flags;
	vector<ScavengerTag> m_scavenger_tags;
	std::deque<string> m_chat_log;

	std::map<int, ClientInfo> m_client_infos;
	std::map<int, int> m_team_overrides;
	// Per-soldier action points (actor +0x289): CTB regenerates them at net ctbSpeed (ap_regen
	// %); turn-based games (mp29) refill them when the soldier's squad's turn starts (0x509bd0)
	// and charge each move step (0x55ba20) and attack from them
	std::map<EntityRef, float> m_ctb_ap;
	float &unitAPSlot(const Actor &);
	void tickCtbAP(double time_diff);
	struct MpCommanded {
		EntityRef target;
		int aim_zone = 0; // the command's aim location (0x2e0 -> +0x1b5 when non-zero)
	};
	std::map<EntityRef, MpCommanded> m_commanded;
	// mp29: the rest of each unit's SentryAI (+0x1ad mode, +0x1b1 accuracy, +0x1b9 target,
	// +0x1c5 attackers, think / search / walk-up timers +0x171 / +0x1a9 / +0x1a5), the overwatch
	// flag (+0xfe8) and the unit's turn bit (+0xb2 0x40, cleared by 0x5072c0)
	struct MpSentry {
		int mode = 0;	   // 0x53de60: Off
		int threshold = 2; // 33 %
		bool alert = false, armed = false, turn_done = false;
		EntityRef target;
		vector<EntityRef> attackers;
		double next_think = 0.0, next_search = 0.0, next_pursue = 0.0;
	};
	std::map<EntityRef, MpSentry> m_sentry;
	std::map<int, vector<pair<EntityRef, SentryView>>> m_sentry_sent;
	void tickMpSentries();
	void sendSentryState(int client_id, bool force);
	// Squad TB: a unit's turn ended (overwatch, a long skill); the squad's turn passes when no
	// living unit has its turn left (0x5072c0)
	void endUnitTurn(EntityRef unit);
	// Retail natural healing in multiplayer (0x4fc84e: period 30 s when world+0x7c9 is set)
	double m_natural_heal_clock = 0.0;
	void tickNaturalHealing(double time_diff);
	// Returns false (and tells the client) if the soldier lacks AP for the order; else pays.
	bool payCtbAP(int client_id, EntityRef actor_ref, const Order &order);
	std::map<int, double> m_objective_cooldowns;
	std::map<pair<int, int>, ScavengerTrack> m_scavenger_tracks;
	std::map<int, EntityRef> m_vehicle_drivers;
	std::map<int, int> m_vehicle_driver_last_hp;
	std::map<int, double> m_vehicle_ram_cooldowns;
	std::map<int, double> m_vehicle_reboard_cooldowns;
	std::map<int, double> m_vehicle_sync_timers;
	std::map<int, float3> m_vehicle_last_pos;
};

class DeathMatchClient : public GameModeClient, public DeathMatch {
  public:
	typedef DeathMatchServer::ClientInfo ClientInfo;

	DeathMatchClient(World &world, int client_id, const string &nick_name);

	GameModeId typeId() const override { return GameModeId::death_match; }
	void tick(double time_diff) override;
	void onMessage(MemoryStream &, MessageId, int source_id) override;
	vector<ReplicatedVehicle> activeVehicles() const override;
	bool fireClientVehicleCannon(int client_id, const float3 &target_pos) override;
	bool dismountClientVehicle(int client_id) override;

	const vector<CtfFlag> &ctfFlags() const override { return m_ctf_flags; }
	const vector<ScavengerTag> &scavengerTags() const override { return m_scavenger_tags; }
	bool isMatchOver() const override { return m_match_over; }
	const string &winnerText() const override { return m_winner_text; }
	bool clientWon(int client_id) const override {
		return isTeamMode() ? m_winner_team >= 0 && clientTeam(client_id) == m_winner_team :
							  m_winner_client >= 0 && client_id == m_winner_client;
	}
	double matchTimeRemaining() const override { return max(0.0, m_match_time_limit - m_match_elapsed); }
	int teamScore(int team) const override {
		return (team >= 0 && team < mp_max_teams) ? m_team_scores[team] : 0;
	}
	bool isTeamMode() const override { return m_is_team_mode; }
	int teamCount() const override { return m_is_team_mode ? m_team_count : 0; }
	int clientTeam(int client_id) const override;
	string teamName(int team) const override;
	int teamFrags(int team) const override;
	int winnerTeam() const override { return m_winner_team; }
	bool isTurnBased() const override { return m_turn_based; }
	int turnBasedMode() const override { return m_turn_based ? m_tb_mode : 0; }
	EntityRef activeTurnUnit() const override { return m_active_turn_unit; }
	int activeTurnClient() const override { return m_active_turn_client; }
	double turnTimeRemaining() const override { return m_turn_based ? max(0.0, m_turn_timer) : 0.0; }
	float activeTurnAp() const override { return m_turn_based ? m_active_turn_ap : 0.0f; }
	float clientTurnAp(int client_id) const override {
		return (m_turn_based && client_id == m_active_turn_client) ? m_active_turn_ap : 0.0f;
	}
	int pointBudget() const override { return m_point_budget; }
	const MpServerOptions &serverOptions() const override { return m_options; }
	int lightingHour() const override { return m_clock.hour(); }
	i64 worldClock() const override { return m_clock.clock_ms; }
	bool visionRefs(vector<EntityRef> &out) const override;
	// Joins `preferred_team` (team modes) and spawns the squad: one PC per soldier (classed
	// for the server's spawn rules) and the soldier sheets / retail kits sent to the server.
	// Returns the number of PCs added. Also used by freeft_mp_stress.
	int submitSquad(const vector<CustomSoldierDef> &squad, int preferred_team);
	// Joined, with client info and match state from the server
	bool hasJoined() const;
	// Retail player_list status of a client
	string connectStatus(int client_id) const;
	// Ready flag of a client (server's /ready toggle, replicated in ClientInfo)
	bool isClientReady(int client_id) const;
	// Lobby list (r5_mpB2): Team drop-down on Auto-Select / the host's row
	bool isClientTeamAuto(int client_id) const;
	bool isClientHost(int client_id) const;
	bool isLocalSpectator() const { return m_current_info.is_spectator; }
	// CONNECTING list (mp14): open from the squad pick until the server's start message (0xce)
	// has come and the own squad is in the world; then Tab shows SCORES (session+0x24d)
	bool isConnecting() const;
	MpStartGate startGate() const { return m_gate; }
	MpConnectStatus connectListStatus(int client_id) const;
	int maxSquadSize() const { return m_max_pcs; }
	bool isLobby() const override { return m_lobby; }
	bool isHostedGame() const override { return m_hosted; }
	bool isClientWaiting(int client_id) const override;
	const MpGameSetup &gameSetup() const override { return m_setup; }
	// Host only: sends changed game_setup settings (Mission ... / Options ... / Host ...)
	void sendGameSetup(const MpGameSetup &);
	// Tells the server this client's game differs (retail message 0xcf), once
	void reportOutOfSync();
	// Skilldex First Aid / Doctor on `patient` (the server checks range, AP, kit and rolls)
	void sendMedicalSkill(EntityRef medic, EntityRef patient, int skill_id);
	// Other Skilldex skills: Sneak (target ignored), Lockpick, Steal, Traps, Science, Repair
	void sendSkill(EntityRef user, EntityRef target, int skill_id);
	// Steal window move (DeathMatchServer::mpSteal)
	void sendSteal(EntityRef thief, EntityRef victim, int inv_idx, int count, bool plant);
	// Use of a hand item ([ / ]): DeathMatchServer::useMpHandItem
	void sendUseHandItem(EntityRef user, int hand);
	// Use of a backpack item (inventory screen): DeathMatchServer::useMpBackpackItem
	void sendUseBackpackItem(EntityRef user, int inv_idx, const string &proto_id);
	// Level-up spending: kind 0 raises skill `skill`, kind 1 takes perk `perk`
	struct LevelUpAction {
		int kind = 0, skill = -1;
		string perk;
	};
	void sendLevelUp(EntityRef pc, const vector<LevelUpAction> &);
	// The server's caught counter of this client (the steal window closes when it moves)
	int stealCaughtCount() const { return m_steal_caught; }
	// The server's state of one of this client's soldiers (DeathMatchServer::sendPcState)
	struct PcSheet {
		EntityRef ref;
		int xp = 0, level = 1, skill_points = 0, perk_points = 0;
		CustomSoldierDef def;
		// The unit's running timed effects (blk1): SPECIAL / skill deltas they apply now and
		// the effects themselves (serializeTimedEffects); empty without effects
		int special_delta[7] = {};
		int skill_delta[18] = {};
		string effects;
	};
	const PcSheet *pcSheet(EntityRef) const;
	// mp29: the sentry / overwatch commands of the HUD and keys (DeathMatchServer::setMpSentry /
	// mpOverwatch) and the server's SentryAI state of the own soldiers
	void sendSentry(EntityRef unit, int mode, int threshold_level);
	void sendOverwatch(EntityRef unit);
	// mp30: command 0x0d for one unit (characterEndTurn ends each selected unit's turn)
	void sendEndUnitTurn(EntityRef unit);
	SentryView sentryView(EntityRef) const override;
	bool unitOwnTurn(EntityRef) const override;
	// The sheet this client sent for one of its own soldiers (the Skilldex values), else null
	const CustomSoldierDef *ownSoldierDef(EntityRef) const;

	void sendChatMessage(const string &msg) override;
	const std::deque<string> &chatLog() const override { return m_chat_log; }
	void sendSay(EntityRef speaker, const string &text) override;

	const vector<GameClientStats> stats() const override;
	const UserMessage userMessage(UserMessageType) override;

  private:
	void onClientDisconnected(int client_id) override;

	ClientInfo m_current_info;
	std::map<int, ClientInfo> m_client_infos;
	bool m_is_team_mode = false;
	int m_team_count = 2;
	double m_match_time_limit = 600.0;
	int m_score_limit = 0;
	bool m_friendly_fire = false;
	bool m_turn_based = false;
	int m_tb_mode = 0;
	EntityRef m_active_turn_unit;
	int m_point_budget = 5000;
	int m_active_turn_client = -1;
	double m_turn_timer = 0.0;
	float m_active_turn_ap = 0.0f;
	MpServerOptions m_options;
	int m_lighting_hour = 12; // the game's start hour
	RetailMpClock m_clock;	  // world clock while a game runs (mp12)
	bool m_all_games_played = false;
	double m_match_elapsed = 0.0;
	int m_team_scores[mp_max_teams] = {};
	bool m_match_over = false;
	double m_rematch_timer = 0.0;
	string m_winner_text;
	int m_winner_team = -1, m_winner_client = -1; // winning team (team modes) or client, -1 none
	vector<CtfFlag> m_ctf_flags;
	vector<ScavengerTag> m_scavenger_tags;
	std::deque<string> m_chat_log;
	MpGameSetup m_setup;
	bool m_hosted = false, m_lobby = false;
	bool m_clock_synced = false;
	bool m_out_of_sync_sent = false;
	MpStartGate m_gate;
	bool m_connect_closed = false; // session+0x24d
	vector<CustomSoldierDef> m_own_defs; // sheets sent with submitSquad, in PC order
	vector<PcSheet> m_pc_sheets;
	int m_steal_caught = 0;
	std::map<EntityRef, SentryView> m_sentry_views;
};

// MP natural-heal rate (0x57c770): the sheet's healRate with the unit's radiation level (rads)
// applied, as the SP squad's radiation effect does
int mpNaturalHealRate(const SoldierRPG &sheet, int rads);

}
