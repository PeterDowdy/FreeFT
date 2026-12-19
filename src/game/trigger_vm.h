// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include <array>

#include "game/base.h"
#include "game/entity.h"
#include <map>
#include <set>

namespace game {

class World;
class SinglePlayerMode;

struct TriggerOp {
	bool is_condition = false;
	string name;
	string p1;
	string p2;
	string p3;
	string p4;
	int v = 0;
	int v2 = 0;
	string cmp_op;
	bool negate = false;
	bool is_or = false;
	bool campaign = false; // retail "Campaign" scope: variable persists across maps
	string loc;			   // retail Location argument (named zone), e.g. Zone of death "Location"
	bool outside = false;  // Zone of death "Outside location"
	bool blocking = false; // action "blocking" (action +0x6): later actions wait until it is done
};

struct TriggerRule {
	string name;
	bool repeatable = false;
	bool enabled = true;
	bool fired = false;
	bool executing = false;
	int action_pc = 0;
	double wait_remaining = 0.0;
	double cooldown = 0.0;
	// Retail scheduler (Trigger::Think 0x679050): conditions are checked when next_check < now,
	// then next_check = now + interval (Trigger +0x4, 1 s or 2 s in the retail maps)
	double interval = 1.0;
	double next_check = 0.0;
	// Latest end time of a started non-blocking Wait; the trigger completes after it
	double pending_wait_end = 0.0;
	// Has a Speech Occured / Skill Use Occured / Right Click on Tab condition: retail never polls
	// these (+0x26 bit 1 clear) and checks them when the event happens (0x67a760)
	bool event_driven = false;
	vector<TriggerOp> conditions;
	vector<TriggerOp> actions;
};

struct TriggerTimer {
	double remaining = 0.0;
	bool active = false;
	bool paused = false;
	bool expired = false;
	bool descending = true;
};

struct MapWaypoint {
	string tag;
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	// Retail WayPoint fields: Waypoint Index, Next Waypoint List (indices; empty: none), Pause
	// Time, Action ("Look Around", "Magic Low", ...), Repeat Action, Use Direction and facing
	int index = 0;
	vector<int> next;
	float pause = 0.0f;
	string action;
	bool repeat = false, use_dir = false;
	float angle = 0.0f;
};

// Move state set on a player's Controller by a "Player Move State - *" trigger action
// (controller vfuncs 0x210..0x228: Controller Type and, for WayPoint / Follow, Move Target Tag)
struct AIMoveState {
	string type, tag;
	// Working Zone set by Stationary / Perimeter / Flee (controller vfunc 0x1cc = 0x528210, the
	// action's "At" zone, default "Anywhere"); empty: the controller keeps its zone
	string zone;
};

class TriggerVM {
  public:
	TriggerVM() = default;

	void loadForMap(ZStr map_name);
	void tick(double dt, World &world, SinglePlayerMode &sp);

	// Shared helpers (also used by the random-encounter force spawner)
	static ProtoIndex retailItemProto(const string &retail_name);
	static bool spawnPositionNear(World &world, const float3 &anchor, const float3 &bbox_size,
								  float3 &out_pos);

	string serializeState() const;
	void deserializeState(const string &data);

	const vector<string> &debriefLines() const { return m_debrief_lines; }
	// ScienceSwitch vfunc 0x480 (0x5bb040): alive while its sequence is "default" or "off";
	// any other (Kill Entity's death sequence) makes Use print log_brokenScience (0x5ba0f5)
	bool isSwitchBroken(const string &tag) const { return m_broken_switches.count(tag) > 0; }
	void breakSwitch(const string &tag) { m_broken_switches.insert(tag); }
	void addDebriefLine(const string &line);
	// A unit's speech node was shown (click speech); feeds the "Speech Occured" condition.
	void noteSpeechOccurred(const string &node) {
		if(!node.empty())
			m_speeches_fired.insert(node);
	}
	void clearDebriefLines() { m_debrief_lines.clear(); }

	int triggerCount() const { return (int)m_triggers.size(); }
	const vector<TriggerRule> &rules() const { return m_triggers; }
	// The map's script ends the mission itself (an End Mission / Goto Mission action)
	bool scriptEndsMission() const;
	// The script switches the exit grids on (Toggle Exit Grids with Exit Grids On)
	bool scriptTogglesExitGridsOn() const;
	// A unit used the retail switch / node `tag` (Use or Science): its script state flips
	// between 1 (initial) and 0. True if the map's script refers to the object.
	bool useScriptObject(const string &tag);
	const vector<ProtoIndex> &taggedItemProtos() const { return m_tagged_item_protos; }
	// A retail tagged item (its instance carries the Tag Name; maps converted before the
	// per-instance flag: any item of a tagged item's proto)
	bool isTaggedItem(const Item &) const;
	const std::map<string, int> &variables() const { return m_vars; }
	const std::map<string, int> &objectStates() const { return m_object_states; }

	// sp_test --endings helpers
	// Actors and breakables a Quantity / Can See / Object condition counts (its p1 or p2 when
	// `second`), dead ones included.
	vector<Entity *> conditionSubjects(const TriggerOp &op, World &world, SinglePlayerMode &sp,
									   bool second = false) const;
	// True if `cond` would hold after the Set Variable action `setter` (other state unchanged).
	bool setterSatisfies(const TriggerOp &setter, const TriggerOp &cond, World &world,
						 SinglePlayerMode &sp) const;
	int firedCount() const { return m_fired_count; }
	bool isMinimapJammed() const { return m_minimap_jammed; }
	const vector<MapWaypoint> &waypoints() const { return m_waypoints; }
	// Latest trigger-set move state of the unit's player (by "player_<N>" or tag); null: the
	// map's Controller values apply
	const AIMoveState *aiMoveStateOf(const Actor &) const;

	// Re-applies the team changes (Set Team Alignment Matrix / Change Team / Change Player) made
	// by triggers before the state was saved: the world is rebuilt from the map on load.
	void reapplyTeamChanges(World &world, SinglePlayerMode *sp = nullptr);
	// Runs one action op directly (sp_test harness)
	void runAction(const TriggerOp &op, World &world, SinglePlayerMode &sp) {
		execAction(op, world, sp);
	}
	bool runCondition(const TriggerOp &op, World &world, SinglePlayerMode &sp) const {
		return evalCondition(op, world, sp);
	}

	string speechForActor(const string &tag) const;
	string consumePendingMovie();

	// Front-end windows requested by trigger actions. Retail Display World Text (0x683920) and
	// Display Debrief open the WTutor message window (0x4d0510, global 0x8bc494); a Force Speech
	// of a talking-head node opens the speech window (WSpeech 0x4cf4b0, WGameMain +0x136); other
	// speech nodes float over the unit (0x4fb020). Both windows freeze the world (world+0x2da via
	// 0x4fc800) until DONE, and Trigger::Think (0x6790db) stops walking actions while one is open.
	// The actions are held until the front end has taken the request; it then pauses the world.
	struct UiRequest {
		enum Kind { world_text, speech } kind = world_text;
		string title, text; // world text: title (title_<key> / title_success / title_failure), key
		string unit;		// speech: the speaking unit's tag
		string node;		// speech: the node name (or line key)
	};
	vector<UiRequest> consumeUiRequests();
	bool hasUiRequests() const { return !m_ui_requests.empty(); }
	// Retail TriggerManager (0x67a3d8): in single player, when player 1's first unit (the squad
	// leader) is no longer alive, a trigger is built (0x68a8c0) with Wait 3 s, Display World
	// Text failure01..04 (picked once per map at before_first_tick, 0x67a500), Wait 1 s and
	// End Mission: Death Screen.
	void startLeaderDeathFailure();
	bool leaderDeathFailureStarted() const { return m_leader_failure_started; }
	const string &failureTextKey() const { return m_failure_key; }

  private:
	bool evalCondition(const TriggerOp &op, World &world, SinglePlayerMode &sp) const;
	bool evalConditionRaw(const TriggerOp &op, World &world, SinglePlayerMode &sp) const;
	void execAction(const TriggerOp &op, World &world, SinglePlayerMode &sp);
	// Retail team actions on converted maps; true if the op changed teams (it is then logged).
	// `sp`: Change Player to / from player 1 also adds / removes the unit as a squad member.
	bool applyTeamOp(const TriggerOp &op, World &world, SinglePlayerMode *sp = nullptr);
	void applyPlayerPriority(const TriggerOp &op, World &world, SinglePlayerMode &sp);

	vector<TriggerRule> m_triggers;
	std::map<string, int> m_vars;
	std::map<string, TriggerTimer> m_timers;
	std::map<string, int> m_object_states;
	std::map<string, string> m_speech_bindings;
	std::set<string> m_speeches_fired;
	std::set<string> m_completed_objectives;
	vector<string> m_debrief_lines;
	vector<MapWaypoint> m_waypoints;
	vector<ProtoIndex> m_tagged_item_protos; // protos of the map's retail tagged items
	bool m_tagged_instances = false;		  // the map's items carry tagged="1"
	int countTaggedItems(const Actor *a) const;
	vector<std::pair<string, AIMoveState>> m_ai_move_states; // by player spec, in order
	vector<TriggerOp> m_team_ops; // applied team actions, saved with the state
	// Damaged / destroyed / switched-off breakables by rounded position (saved with the state:
	// the world is rebuilt from the map on load): hit points, script state
	std::map<std::array<int, 3>, std::pair<int, int>> m_breakable_states;
	// Light entities switched by Set Object Script State (tag -> on), saved: the world's
	// lights are rebuilt from the map on load
	std::map<string, int> m_light_states;
	std::set<string> m_broken_switches; // saved ("BS:tag")
	void recordBreakables(World &world);
	void restoreBreakables(World &world);
	string m_pending_movie;
	vector<UiRequest> m_ui_requests;
	string m_failure_key = "failure01";
	bool m_leader_failure_started = false;
	double m_clock = 0.0; // retail world time (world+0x2f7) as seen by the trigger scheduler
	// Runs the rule's actions from action_pc; false while a blocking Wait / hold stops it
	bool runRuleActions(TriggerRule &rule, World &world, SinglePlayerMode &sp);
	bool actionsHeld() const;
	int m_fired_count = 0;
	bool m_minimap_jammed = false;
};

}
