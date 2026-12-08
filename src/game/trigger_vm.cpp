// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/trigger_vm.h"

#include "game/actor.h"
#include "game/all_orders.h"
#include "game/brain.h"
#include "game/door.h"
#include "game/proto.h"
#include "game/single_player_mode.h"
#include "game/trigger.h"
#include "game/world.h"
#include "res_manager.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fwk/io/xml.h>

namespace game {

namespace {

bool ciEquals(const string &a, const string &b) {
	if(a.size() != b.size())
		return false;
	for(size_t i = 0; i < a.size(); i++) {
		unsigned char ca = (unsigned char)a[i];
		unsigned char cb = (unsigned char)b[i];
		if(ca >= 'A' && ca <= 'Z')
			ca = (unsigned char)(ca - 'A' + 'a');
		if(cb >= 'A' && cb <= 'Z')
			cb = (unsigned char)(cb - 'A' + 'a');
		if(ca != cb)
			return false;
	}
	return true;
}

bool ciContains(const string &haystack, const string &needle) {
	if(needle.empty())
		return true;
	string lh = toLower(haystack);
	string ln = toLower(needle);
	return lh.find(ln) != string::npos;
}

bool compareInt(int lhs, int rhs, const string &cmp_str) {
	string lo = toLower(cmp_str);
	if(lo.empty() || lo == "=" || lo == "==" || lo == "equal" || lo == "equals" ||
	   lo == "is equal to")
		return lhs == rhs;
	if(lo == "!=" || lo == "<>" || lo == "not equal" || lo == "not equal to" ||
	   lo == "is not equal to")
		return lhs != rhs;
	if(lo == ">=" || lo == "greater or equal" || lo == "at least" ||
	   lo == "greater than or equal to")
		return lhs >= rhs;
	if(lo == "<=" || lo == "less or equal" || lo == "at most" || lo == "less than or equal to")
		return lhs <= rhs;
	if(lo == ">" || lo == "greater" || lo == "greater than" || lo == "more than")
		return lhs > rhs;
	if(lo == "<" || lo == "less" || lo == "less than" || lo == "fewer than")
		return lhs < rhs;
	return lhs == rhs;
}

int parseFactionSpec(const string &spec, int fallback) {
	if(spec.empty())
		return fallback;
	string lo = toLower(spec);
	if(lo.find("player") != string::npos || lo.find("bos") != string::npos ||
	   lo.find("brotherhood") != string::npos || lo.find("friendly") != string::npos ||
	   lo.find("ally") != string::npos || lo.find("civilian") != string::npos ||
	   lo.find("neutral") != string::npos)
		return 0;
	if(lo.find("enemy") != string::npos || lo.find("hostile") != string::npos ||
	   lo.find("raider") != string::npos || lo.find("mutant") != string::npos ||
	   lo.find("reaver") != string::npos || lo.find("robot") != string::npos)
		return 2;
	char *end = nullptr;
	long val = std::strtol(spec.c_str(), &end, 10);
	if(end && end != spec.c_str() && *end == '\0')
		return (int)val;
	return fallback;
}

bool actorMatchesTag(const Actor *actor, const string &tag) {
	if(!actor)
		return false;
	if(tag.empty())
		return true;
	if(!actor->tag().empty() && (ciEquals(actor->tag(), tag) || ciContains(actor->tag(), tag)))
		return true;
	return false;
}

const Trigger *findZoneTrigger(World &world, const string &zone_name) {
	if(zone_name.empty())
		return nullptr;
	const Trigger *partial = nullptr;
	for(int n = 0; n < world.entityCount(); n++) {
		const Trigger *tr = world.refEntity<Trigger>(n);
		if(!tr || tr->tag().empty())
			continue;
		if(ciEquals(tr->tag(), zone_name))
			return tr;
		if(!partial && ciContains(tr->tag(), zone_name))
			partial = tr;
	}
	return partial;
}

bool findSpawnPositionNear(World &world, const float3 &anchor, const float3 &bbox_size,
						   float3 &out_pos) {
	static const float2 kOffsets[] = {
		{0.0f, 0.0f},   {4.0f, 0.0f},   {-4.0f, 0.0f},  {0.0f, 4.0f},   {0.0f, -4.0f},
		{8.0f, 4.0f},   {-8.0f, 4.0f},  {8.0f, -4.0f},  {-8.0f, -4.0f}, {12.0f, 0.0f},
		{-12.0f, 0.0f}, {0.0f, 12.0f},  {0.0f, -12.0f},
	};
	for(const auto &off : kOffsets) {
		float3 cand(anchor.x + off.x, max(0.0f, anchor.y), anchor.z + off.y);
		float3 test_pos = cand + float3(0.0f, 1.0f, 0.0f);
		FBox bbox(test_pos, test_pos + bbox_size);
		if(world.isInside(bbox) && world.findAny(bbox, {Flags::all | Flags::colliding}).empty()) {
			out_pos = cand;
			return true;
		}
	}
	if(const NaviMap *navi = world.naviMap(2)) {
		float best_dist_sq = 1e30f;
		bool found = false;
		for(int q = 0; q < navi->quadCount(); q++) {
			const auto &quad = (*navi)[q];
			if(quad.is_disabled || quad.rect.width() < 4 || quad.rect.height() < 4)
				continue;
			float2 qc(float(quad.rect.center().x), float(quad.rect.center().y));
			float dsq = distanceSq(qc, float2(anchor.x, anchor.z));
			if(dsq < best_dist_sq) {
				float3 cand(qc.x, float(quad.max_height), qc.y);
				float3 test_pos = cand + float3(0.0f, 1.0f, 0.0f);
				FBox bbox(test_pos, test_pos + bbox_size);
				if(world.isInside(bbox) &&
				   world.findAny(bbox, {Flags::all | Flags::colliding}).empty()) {
					best_dist_sq = dsq;
					out_pos = cand;
					found = true;
				}
			}
		}
		if(found)
			return true;
	}
	return false;
}

const Proto *resolveSpawnProto(const string &hint) {
	string lo = toLower(hint);
	const char *candidates[] = {
		"raider_male",  "raider_female",  "raider_huge",    "reaver_male",  "mutant",
		"ghoul",        "deathclaw",      "rad_scorpion",   "robot",        "robot_security",
		"robot_hover",  "robot_behemoth", "dog",            "wolf",         "male",
	};
	for(const char *cand : candidates) {
		if(!lo.empty() && lo.find(cand) != string::npos) {
			ProtoIndex pidx = findProto(cand, ProtoId::actor);
			if(pidx.isValid())
				return &getProto(pidx);
		}
	}
	if(lo.find("raider") != string::npos) {
		ProtoIndex pidx = findProto("raider_male", ProtoId::actor);
		if(pidx.isValid())
			return &getProto(pidx);
	}
	if(lo.find("reaver") != string::npos) {
		ProtoIndex pidx = findProto("reaver_male", ProtoId::actor);
		if(pidx.isValid())
			return &getProto(pidx);
	}
	if(lo.find("scorpion") != string::npos) {
		ProtoIndex pidx = findProto("rad_scorpion", ProtoId::actor);
		if(pidx.isValid())
			return &getProto(pidx);
	}
	ProtoIndex fallback = findProto("raider_male", ProtoId::actor);
	if(fallback.isValid())
		return &getProto(fallback);
	fallback = findProto("male", ProtoId::actor);
	if(fallback.isValid())
		return &getProto(fallback);
	return nullptr;
}

} // namespace

void TriggerVM::loadForMap(ZStr map_name) {
	m_triggers.clear();
	m_vars.clear();
	m_timers.clear();
	m_object_states.clear();
	m_speech_bindings.clear();
	m_speeches_fired.clear();
	m_completed_objectives.clear();
	m_fired_count = 0;
	m_minimap_jammed = false;

	if(!map_name || map_name[0] == '\0')
		return;
	if(Str(map_name).endsWith(".mod"))
		return;

	auto &res_mgr = ResManager::instance();
	auto full_path = format("%maps/%", res_mgr.dataPath(), map_name);
	std::error_code ec;
	if(!std::filesystem::exists(full_path, ec))
		return;

	auto xml_data = res_mgr.getOther(format("maps/%", map_name));
	if(xml_data.empty())
		return;

	auto ex_doc = XmlDocument::make(xml_data);
	if(!ex_doc)
		return;

	auto script_node = ex_doc->child("trigger_script");
	if(!script_node)
		return;

	for(auto tr_node = script_node.child("tr"); tr_node; tr_node = tr_node.sibling("tr")) {
		TriggerRule rule;
		rule.name = string(tr_node.tryAttrib("name", ""));
		rule.repeatable = (tr_node.tryAttrib<int>("rep", 0) != 0);

		for(auto op_node = tr_node.child("op"); op_node; op_node = op_node.sibling("op")) {
			TriggerOp op;
			string kind = string(op_node.tryAttrib("kind", "act"));
			op.is_condition = (kind == "cond");
			op.name = string(op_node.tryAttrib("name", ""));
			op.p1 = string(op_node.tryAttrib("p1", ""));
			op.p2 = string(op_node.tryAttrib("p2", ""));
			op.v = op_node.tryAttrib<int>("v", 0);
			if(op.name.empty())
				continue;
			if(op.is_condition)
				rule.conditions.push_back(std::move(op));
			else
				rule.actions.push_back(std::move(op));
		}

		if(!rule.conditions.empty() || !rule.actions.empty())
			m_triggers.push_back(std::move(rule));
	}
}

void TriggerVM::tick(double dt, World &world, SinglePlayerMode &sp) {
	if(dt <= 0.0 || m_triggers.empty())
		return;
	if(dt > 1.0)
		dt = 1.0;

	// Advance internal script timers
	for(auto &kv : m_timers) {
		TriggerTimer &tm = kv.second;
		if(!tm.active || tm.paused)
			continue;
		if(tm.descending) {
			tm.remaining -= dt;
			if(tm.remaining <= 0.0) {
				tm.remaining = 0.0;
				tm.active = false;
				tm.expired = true;
			}
		} else {
			tm.remaining += dt;
		}
	}

	constexpr int kMaxTriggersPerTick = 20;
	int fired_this_tick = 0;

	for(auto &rule : m_triggers) {
		if(fired_this_tick >= kMaxTriggersPerTick)
			break;
		if(!rule.enabled)
			continue;

		// Resume delayed action list after a Wait op
		if(rule.executing) {
			rule.wait_remaining -= dt;
			if(rule.wait_remaining > 0.0)
				continue;

			bool paused_again = false;
			while(rule.action_pc < (int)rule.actions.size()) {
				const TriggerOp &op = rule.actions[rule.action_pc++];
				if(ciEquals(op.name, "Wait")) {
					double wait_secs = op.v > 0 ? double(op.v) : 1.0;
					rule.wait_remaining = wait_secs;
					paused_again = true;
					break;
				}
				execAction(op, world, sp);
			}
			if(!paused_again) {
				rule.executing = false;
				rule.action_pc = 0;
				rule.fired = true;
				if(rule.repeatable)
					rule.cooldown = 1.0;
			}
			fired_this_tick++;
			continue;
		}

		if(rule.fired && !rule.repeatable)
			continue;
		if(rule.repeatable && rule.cooldown > 0.0) {
			rule.cooldown = max(0.0, rule.cooldown - dt);
			if(rule.cooldown > 0.0)
				continue;
		}

		// Evaluate all conditions (AND)
		bool all_ok = true;
		for(const auto &cond : rule.conditions) {
			if(!evalCondition(cond, world, sp)) {
				all_ok = false;
				break;
			}
		}
		if(!all_ok)
			continue;

		fired_this_tick++;
		m_fired_count++;

		bool paused = false;
		for(int i = 0; i < (int)rule.actions.size(); i++) {
			const TriggerOp &op = rule.actions[i];
			if(ciEquals(op.name, "Wait")) {
				double wait_secs = op.v > 0 ? double(op.v) : 1.0;
				rule.wait_remaining = wait_secs;
				rule.action_pc = i + 1;
				rule.executing = true;
				paused = true;
				break;
			}
			execAction(op, world, sp);
		}

		if(!paused) {
			rule.fired = true;
			if(rule.repeatable)
				rule.cooldown = 1.0;
		}
	}
}

bool TriggerVM::evalCondition(const TriggerOp &op, World &world, SinglePlayerMode &sp) const {
	string lo = toLower(op.name);

	if(lo == "always" || lo == "true")
		return true;
	if(lo == "never" || lo == "false")
		return false;

	if(lo == "variable" || lo == "mission variable" || lo == "campaign variable" ||
	   lo == "global variable") {
		int cur = 0;
		auto it = m_vars.find(op.p1);
		if(it != m_vars.end())
			cur = it->second;
		else
			cur = sp.scriptVar(op.p1, 0);
		return compareInt(cur, op.v, op.p2);
	}

	if(lo == "quantity - player") {
		int alive_pcs = 0;
		for(int i = 0; i < sp.pcCount(); i++) {
			const PlayableCharacter *p = sp.pcAt(i);
			if(!p)
				continue;
			const Actor *a = world.refEntity<Actor>(p->entityRef());
			if(a && !a->isDead())
				alive_pcs++;
		}
		return compareInt(alive_pcs, op.v, op.p2);
	}

	if(lo == "quantity - team") {
		int target_faction = parseFactionSpec(op.p1, 2);
		int count = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(target_faction == 0) {
				if(a->factionId() == 0)
					count++;
			} else {
				if(a->factionId() == target_faction || (target_faction == 2 && a->factionId() > 0))
					count++;
			}
		}
		return compareInt(count, op.v, op.p2);
	}

	if(lo == "quantity - unit" || lo == "quantity - entity" || lo == "quantity - mission") {
		int count = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(op.p1.empty()) {
				if(a->factionId() > 0)
					count++;
			} else if(actorMatchesTag(a, op.p1)) {
				count++;
			}
		}
		return compareInt(count, op.v, op.p2);
	}

	if(lo == "quantity - vehicle") {
		int count = sp.vehicleState().active ? 1 : 0;
		if(count == 0) {
			for(int n = 0; n < world.entityCount(); n++) {
				const Trigger *tr = world.refEntity<Trigger>(n);
				if(tr && tr->classId() == TriggerClassId::vehicle_zone && tr->isActive())
					count++;
			}
		}
		return compareInt(count, op.v, op.p2);
	}

	if(lo == "quantity - inventory" || lo == "item in inventory" || lo == "has item") {
		if(op.p1.empty())
			return false;
		int total = 0;
		for(int i = 0; i < sp.pcCount(); i++) {
			const PlayableCharacter *p = sp.pcAt(i);
			if(!p)
				continue;
			const Actor *a = world.refEntity<Actor>(p->entityRef());
			if(!a || a->isDead())
				continue;
			const auto &inv = a->inventory();
			for(int idx = 0; idx < inv.size(); idx++) {
				const auto &entry = inv[idx];
				if(entry.count > 0 && ciContains(entry.item.name(), op.p1))
					total += entry.count;
			}
		}
		return compareInt(total, op.v > 0 ? op.v : 1, op.p2.empty() ? ">=" : op.p2);
	}

	if(lo == "unit in zone" || lo == "player in zone" || lo == "team in zone" ||
	   lo == "entity in zone" || lo == "vehicle in zone") {
		const Trigger *zone = findZoneTrigger(world, op.p2.empty() ? op.p1 : op.p2);
		if(!zone)
			zone = findZoneTrigger(world, op.p1);
		if(!zone || !zone->isActive())
			return false;
		FBox zbox = zone->boundingBox();

		if(lo == "player in zone" || lo == "vehicle in zone" || op.p2.empty()) {
			for(int i = 0; i < sp.pcCount(); i++) {
				const PlayableCharacter *p = sp.pcAt(i);
				if(!p)
					continue;
				const Actor *a = world.refEntity<Actor>(p->entityRef());
				if(a && !a->isDead() && overlaps(a->boundingBox(), zbox))
					return true;
			}
			return false;
		}

		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(actorMatchesTag(a, op.p1) && overlaps(a->boundingBox(), zbox))
				return true;
		}
		return false;
	}

	if(lo == "all alive at exit grid") {
		vector<FBox> exit_boxes;
		for(int n = 0; n < world.entityCount(); n++) {
			const Trigger *tr = world.refEntity<Trigger>(n);
			if(tr && tr->classId() == TriggerClassId::exit_zone && tr->isActive())
				exit_boxes.push_back(tr->boundingBox());
		}
		if(exit_boxes.empty())
			return false;

		int living_pcs = 0;
		for(int i = 0; i < sp.pcCount(); i++) {
			const PlayableCharacter *p = sp.pcAt(i);
			if(!p)
				continue;
			const Actor *a = world.refEntity<Actor>(p->entityRef());
			if(!a || a->isDead())
				continue;
			living_pcs++;
			bool in_any_exit = false;
			FBox abox = a->boundingBox();
			for(const auto &ebox : exit_boxes) {
				if(overlaps(abox, ebox)) {
					in_any_exit = true;
					break;
				}
			}
			if(!in_any_exit)
				return false;
		}
		return living_pcs > 0;
	}

	if(lo == "speech occured" || lo == "speech occurred") {
		if(op.p1.empty())
			return !m_speeches_fired.empty();
		for(const auto &s : m_speeches_fired) {
			if(ciEquals(s, op.p1) || ciContains(s, op.p1))
				return true;
		}
		return false;
	}

	if(lo == "check object script state" || lo == "switch state" || lo == "check switch") {
		auto it = m_object_states.find(op.p1);
		int state = (it != m_object_states.end()) ? it->second : 0;
		return compareInt(state, op.v, op.p2);
	}

	if(lo == "timer" || lo == "check timer" || lo == "timer expired") {
		if(!op.p1.empty()) {
			auto it = m_timers.find(op.p1);
			if(it == m_timers.end())
				return false;
			if(it->second.expired)
				return true;
			return it->second.descending ? (it->second.remaining <= double(op.v)) :
										   (it->second.remaining >= double(op.v));
		}
		double mt = sp.missionTimer();
		return mt >= 0.0 && mt <= double(op.v);
	}

	if(lo == "player move state") {
		const PlayableCharacter *p = sp.pcAt(sp.activePCIndex());
		if(!p)
			return false;
		const Actor *a = world.refEntity<Actor>(p->entityRef());
		if(!a || a->isDead())
			return false;
		const SoldierRPG *rpg = sp.activeSoldierRPG();
		string state = toLower(op.p1);
		if(state.find("sneak") != string::npos)
			return rpg ? rpg->sneaking : (a->stance() == Stance::crouch);
		if(state.find("crouch") != string::npos)
			return a->stance() == Stance::crouch;
		if(state.find("prone") != string::npos)
			return a->stance() == Stance::prone;
		if(state.find("stand") != string::npos)
			return a->stance() == Stance::stand;
		if(state.find("run") != string::npos)
			return a->action() == Action::run;
		if(state.find("walk") != string::npos)
			return a->action() == Action::walk;
		if(state.find("idle") != string::npos)
			return a->action() == Action::idle;
		return false;
	}

	if(lo == "door state" || lo == "is door open") {
		bool want_open = (op.v != 0);
		for(int n = 0; n < world.entityCount(); n++) {
			const Door *door = world.refEntity<Door>(n);
			if(door && door->isOpened() == want_open)
				return true;
		}
		return false;
	}

	if(lo == "health" || lo == "unit health" || lo == "check health") {
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(actorMatchesTag(a, op.p1))
				return compareInt(a->hitPoints(), op.v, op.p2.empty() ? "<=" : op.p2);
		}
		return false;
	}

	if(lo == "unit alive" || lo == "is alive") {
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(a && !a->isDead() && actorMatchesTag(a, op.p1))
				return true;
		}
		return false;
	}

	if(lo == "unit dead" || lo == "is dead") {
		bool found_any = false;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(a && actorMatchesTag(a, op.p1)) {
				found_any = true;
				if(!a->isDead())
					return false;
			}
		}
		return found_any;
	}

	if(lo == "random" || lo == "chance") {
		int pct = op.v > 0 ? clamp(op.v, 1, 100) : 50;
		return (world.random() * 100.0f) < float(pct);
	}

	if(lo == "objective complete" || lo == "check objective") {
		if(op.p1.empty())
			return sp.remainingObjectives() == 0;
		return m_completed_objectives.find(op.p1) != m_completed_objectives.end();
	}

	return false;
}

void TriggerVM::execAction(const TriggerOp &op, World &world, SinglePlayerMode &sp) {
	string lo = toLower(op.name);

	if(lo == "set variable") {
		if(!op.p1.empty()) {
			m_vars[op.p1] = op.v;
			sp.setScriptVar(op.p1, op.v);
		}
		return;
	}

	if(lo == "modify variable" || lo == "add variable" || lo == "increment variable") {
		if(!op.p1.empty()) {
			int delta = (op.v != 0) ? op.v : 1;
			int nv = m_vars[op.p1] + delta;
			m_vars[op.p1] = nv;
			sp.setScriptVar(op.p1, nv);
		}
		return;
	}

	if(lo == "display world text") {
		string msg = !op.p1.empty() ? op.p1 : op.p2;
		if(!msg.empty())
			sp.pushToast(std::move(msg));
		return;
	}

	if(lo == "force speech") {
		string key = !op.p1.empty() ? op.p1 : op.p2;
		if(!key.empty()) {
			m_speeches_fired.insert(key);
			if(!op.p2.empty())
				m_speeches_fired.insert(op.p2);
			sp.pushToast("[Radio] " + key);
		}
		return;
	}

	if(lo == "set random speech" || lo == "set click speech") {
		if(!op.p1.empty())
			m_speech_bindings[op.p1] = op.p2;
		return;
	}

	if(lo == "add experience") {
		int xp = op.v > 0 ? op.v : 100;
		sp.awardXP(xp, op.p1.empty() ? "Mission event" : op.p1.c_str());
		return;
	}

	if(lo == "add objective") {
		string obj = !op.p1.empty() ? op.p1 : op.p2;
		if(!obj.empty()) {
			sp.addScriptObjective(obj);
			sp.pushToast("New Objective: " + obj);
		}
		return;
	}

	if(lo == "complete objective") {
		string obj = !op.p1.empty() ? op.p1 : op.p2;
		if(!obj.empty()) {
			m_completed_objectives.insert(obj);
			sp.completeScriptObjective(obj);
			sp.pushToast("Objective Complete: " + obj);
		}
		return;
	}

	if(lo == "set timer") {
		double secs = op.v > 0 ? double(op.v) : 60.0;
		string tname = op.p1.empty() ? string("MissionTimer") : op.p1;
		TriggerTimer &tm = m_timers[tname];
		tm.remaining = secs;
		tm.active = true;
		tm.paused = false;
		tm.expired = false;
		tm.descending = true;
		sp.setMissionTimer(secs);
		return;
	}

	if(lo == "show timer") {
		if(op.v == 0) {
			sp.setMissionTimer(-1.0);
			return;
		}
		auto it = m_timers.find(op.p1);
		if(it != m_timers.end() && it->second.remaining > 0.0)
			sp.setMissionTimer(it->second.remaining);
		return;
	}

	if(lo == "stop timer" || lo == "pause timer") {
		if(!op.p1.empty()) {
			auto it = m_timers.find(op.p1);
			if(it != m_timers.end()) {
				if(lo == "pause timer")
					it->second.paused = true;
				else
					it->second.active = false;
			}
		}
		sp.setMissionTimer(-1.0);
		return;
	}

	if(lo == "set object script state") {
		if(!op.p1.empty()) {
			m_object_states[op.p1] = op.v;
			for(int n = 0; n < world.entityCount(); n++) {
				Trigger *tr = world.refEntity<Trigger>(n);
				if(tr && !tr->tag().empty() &&
				   (ciEquals(tr->tag(), op.p1) || ciContains(tr->tag(), op.p1)))
					tr->setActive(op.v != 0);
			}
		}
		return;
	}

	if(lo == "lock/unlock door" || lo == "open/close door" || lo == "unlock door" ||
	   lo == "lock door") {
		bool want_open = (lo == "unlock door") || (lo != "lock door" && op.v != 0);
		Actor *leader = nullptr;
		if(PlayableCharacter *p = sp.pcAt(sp.activePCIndex()))
			leader = world.refEntity<Actor>(p->entityRef());

		const Trigger *near_zone = findZoneTrigger(world, op.p1);
		int changed = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			Door *door = world.refEntity<Door>(n);
			if(!door)
				continue;
			if(near_zone && distance(door->pos(), near_zone->boundingBox().center()) > 40.0f)
				continue;
			if(door->isOpened() != want_open) {
				door->interact(leader);
				changed++;
			}
		}
		if(changed > 0)
			sp.pushToast(want_open ? "Door unlocked!" : "Door locked!");
		return;
	}

	if(lo == "kill entity") {
		if(op.p1.empty())
			return;
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(actorMatchesTag(a, op.p1))
				a->onImpact(DamageType::laser, 9999.0f, float3(0.0f, 0.0f, 0.0f), a->ref());
		}
		return;
	}

	if(lo == "damage entity") {
		if(op.p1.empty())
			return;
		float dmg = float(op.v > 0 ? op.v : 25);
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(actorMatchesTag(a, op.p1))
				a->onImpact(DamageType::laser, dmg, float3(0.0f, 0.0f, 0.0f), a->ref());
		}
		return;
	}

	if(lo == "set team alignment matrix" || lo == "change team") {
		int new_faction = parseFactionSpec(op.p2.empty() ? op.p1 : op.p2, op.v >= 0 ? op.v : 2);
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(op.p1.empty() || actorMatchesTag(a, op.p1))
				a->setFactionId(new_faction);
		}
		return;
	}

	if(lo == "toggle exit grids") {
		bool enable = (op.v != 0);
		for(int n = 0; n < world.entityCount(); n++) {
			Trigger *tr = world.refEntity<Trigger>(n);
			if(!tr || tr->classId() != TriggerClassId::exit_zone)
				continue;
			if(op.p1.empty() || ciEquals(tr->tag(), op.p1) || ciContains(tr->tag(), op.p1))
				tr->setActive(enable);
		}
		sp.pushToast(enable ? "Exit grid enabled!" : "Exit grid disabled!");
		return;
	}

	if(lo == "spawn" || lo == "spawn entity" || lo == "spawn unit" || lo == "enable" ||
	   lo == "enable entity") {
		// First check if op.p1 matches an inactive trigger to re-enable
		bool reenabled = false;
		if(!op.p1.empty()) {
			for(int n = 0; n < world.entityCount(); n++) {
				Trigger *tr = world.refEntity<Trigger>(n);
				if(tr && !tr->isActive() && !tr->tag().empty() &&
				   (ciEquals(tr->tag(), op.p1) || ciContains(tr->tag(), op.p1))) {
					tr->setActive(true);
					reenabled = true;
				}
			}
		}
		if(reenabled && (lo == "enable" || lo == "enable entity"))
			return;

		const Proto *proto = resolveSpawnProto(op.p1);
		if(!proto)
			return;

		float3 anchor(float(world.tileMap().dimensions().x) * 0.5f, 0.0f,
					  float(world.tileMap().dimensions().y) * 0.5f);
		if(const Trigger *zone = findZoneTrigger(world, op.p2.empty() ? op.p1 : op.p2))
			anchor = zone->boundingBox().center();
		else if(PlayableCharacter *p = sp.pcAt(sp.activePCIndex())) {
			if(Actor *pc_actor = world.refEntity<Actor>(p->entityRef()))
				anchor = pc_actor->pos() + float3(24.0f, 0.0f, 24.0f);
		}

		ActorInventory inv;
		if(ProtoIndex w = findProto("ak47", ProtoId::weapon); w.isValid()) {
			int wid = inv.add(Item(w), 1);
			if(wid != -1)
				inv.equip(wid);
		}
		if(ProtoIndex am = findProto("762mm", ProtoId::ammo); am.isValid()) {
			int aid = inv.add(Item(am), 60);
			if(aid != -1)
				inv.equip(aid, 30);
		}

		PEntity ent(new Actor(*proto, inv));
		float3 spawn_pos;
		if(!findSpawnPositionNear(world, anchor, ent->bboxSize(), spawn_pos))
			return;

		ent->setPos(spawn_pos);
		EntityRef ref = world.addEntity(std::move(ent));
		if(Actor *spawned = world.refEntity<Actor>(ref)) {
			spawned->fixPosition();
			int faction = parseFactionSpec(op.p1 + " " + op.p2, 2);
			spawned->setFactionId(faction);
			if(!op.p1.empty())
				spawned->setTag(op.p1);
			if(faction > 0)
				spawned->attachAI<ActorBrain>(&world);
		}
		return;
	}

	if(lo == "disable" || lo == "disable entity" || lo == "disable trigger") {
		if(!op.p1.empty()) {
			for(int n = 0; n < world.entityCount(); n++) {
				Trigger *tr = world.refEntity<Trigger>(n);
				if(tr && !tr->tag().empty() &&
				   (ciEquals(tr->tag(), op.p1) || ciContains(tr->tag(), op.p1)))
					tr->setActive(false);
			}
			for(auto &rule : m_triggers) {
				if(ciEquals(rule.name, op.p1))
					rule.enabled = false;
			}
		}
		return;
	}

	if(lo == "enable trigger") {
		if(!op.p1.empty()) {
			for(auto &rule : m_triggers) {
				if(ciEquals(rule.name, op.p1))
					rule.enabled = true;
			}
		}
		return;
	}

	if(lo == "end mission" || lo == "mission complete") {
		sp.triggerMissionComplete(op.p1);
		return;
	}

	if(lo == "open mission") {
		if(!op.p1.empty()) {
			m_vars["mission_open_" + op.p1] = 1;
			sp.pushToast("Mission unlocked: " + op.p1);
		}
		return;
	}

	if(lo == "brain extraction") {
		sp.pushToast("Brain Extraction complete — Vault 0 Calculator neutralized!");
		sp.triggerMissionComplete("VICTORY");
		return;
	}

	if(lo == "zone of death") {
		const Trigger *zone = findZoneTrigger(world, op.p1);
		float dmg = float(op.v > 0 ? op.v : 50);
		if(zone) {
			FBox zbox = zone->boundingBox();
			for(int n = 0; n < world.entityCount(); n++) {
				Actor *a = world.refEntity<Actor>(n);
				if(a && !a->isDead() && overlaps(a->boundingBox(), zbox))
					a->onImpact(DamageType::electric, dmg, float3(0.0f, 6.0f, 0.0f), zone->ref());
			}
		}
		sp.pushToast("Warning: Zone of death activated!");
		return;
	}

	if(lo == "modify recruitpool") {
		m_vars["recruit_pool"] += (op.v != 0 ? op.v : 1);
		sp.pushToast("Brotherhood Recruit Pool updated.");
		return;
	}

	if(lo == "modify quartermaster") {
		int bonus = op.v > 0 ? op.v : 250;
		SinglePlayerMode::campaignState().scrip += bonus;
		sp.pushToast("Quartermaster requisition updated (+" + std::to_string(bonus) + " Scrip)");
		return;
	}

	if(lo == "jam minimap") {
		m_minimap_jammed = true;
		sp.pushToast("Warning: Minimap signal jammed!");
		return;
	}

	if(lo == "unjam minimap") {
		m_minimap_jammed = false;
		sp.pushToast("Minimap signal restored.");
		return;
	}

	if(lo == "modify karma" || lo == "modify reputation") {
		SinglePlayerMode::campaignState().karma += op.v;
		if(op.v != 0)
			sp.pushToast("Karma " + string(op.v > 0 ? "+" : "") + std::to_string(op.v));
		return;
	}
}

} // namespace game
