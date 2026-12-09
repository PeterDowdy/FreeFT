// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/trigger_vm.h"

#include "audio/device.h"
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
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sstream>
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

void splitMetricCmp(const string &spec, string &out_metric, string &out_cmp) {
	size_t colon = spec.find(':');
	if(colon != string::npos) {
		out_metric = toLower(spec.substr(0, colon));
		out_cmp = spec.substr(colon + 1);
	} else {
		out_metric.clear();
		out_cmp = spec;
	}
}

bool isHumanPlayerRef(const string &spec) {
	return spec.empty() || ciEquals(spec, "player_1") || spec == "1";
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

string escapeVmField(const string &in) {
	string out;
	out.reserve(in.size());
	for(unsigned char c : in) {
		if(c == '%' || c == ';' || c == '=' || c == ',' || c == ':' || c == '\n' || c == '\r') {
			char buf[4];
			std::snprintf(buf, sizeof(buf), "%%%02X", (unsigned)c);
			out += buf;
		} else {
			out.push_back((char)c);
		}
	}
	return out;
}

string unescapeVmField(const string &in) {
	string out;
	out.reserve(in.size());
	for(size_t i = 0; i < in.size(); i++) {
		if(in[i] == '%' && i + 2 < in.size()) {
			char hex[3] = {in[i + 1], in[i + 2], '\0'};
			char *end = nullptr;
			long v = std::strtol(hex, &end, 16);
			if(end && *end == '\0') {
				out.push_back((char)v);
				i += 2;
				continue;
			}
		}
		out.push_back(in[i]);
	}
	return out;
}

vector<string> splitChar(const string &s, char delim) {
	vector<string> out;
	size_t start = 0;
	while(start <= s.size()) {
		size_t pos = s.find(delim, start);
		if(pos == string::npos) {
			out.push_back(s.substr(start));
			break;
		}
		out.push_back(s.substr(start, pos - start));
		start = pos + 1;
	}
	return out;
}

} // namespace

void TriggerVM::addDebriefLine(const string &line) {
	if(line.empty())
		return;
	if(std::find(m_debrief_lines.begin(), m_debrief_lines.end(), line) == m_debrief_lines.end())
		m_debrief_lines.push_back(line);
}

string TriggerVM::speechForActor(const string &tag) const {
	if(tag.empty())
		return "";
	auto it = m_speech_bindings.find(tag);
	if(it != m_speech_bindings.end())
		return it->second;
	bool want_death = (tag.size() >= 6 && ciEquals(tag.substr(0, 6), "death_"));
	for(const auto &kv : m_speech_bindings) {
		if(!want_death && kv.first.size() >= 6 && ciEquals(kv.first.substr(0, 6), "death_"))
			continue;
		if(ciEquals(kv.first, tag))
			return kv.second;
	}
	for(const auto &kv : m_speech_bindings) {
		if(!want_death && kv.first.size() >= 6 && ciEquals(kv.first.substr(0, 6), "death_"))
			continue;
		if(ciContains(kv.first, tag) || ciContains(tag, kv.first))
			return kv.second;
	}
	return "";
}

string TriggerVM::consumePendingMovie() {
	string out = std::move(m_pending_movie);
	m_pending_movie.clear();
	return out;
}

string TriggerVM::serializeState() const {
	std::ostringstream oss;
	bool first = true;
	auto emitSep = [&]() {
		if(!first)
			oss << ';';
		first = false;
	};

	emitSep();
	oss << "M:" << m_fired_count << ',' << (m_minimap_jammed ? 1 : 0);

	for(const auto &kv : m_vars) {
		emitSep();
		oss << "V:" << escapeVmField(kv.first) << '=' << kv.second;
	}
	for(const auto &kv : m_timers) {
		const TriggerTimer &tm = kv.second;
		emitSep();
		oss << "T:" << escapeVmField(kv.first) << '=' << tm.remaining << ',' << (tm.active ? 1 : 0)
			<< ',' << (tm.paused ? 1 : 0) << ',' << (tm.expired ? 1 : 0) << ','
			<< (tm.descending ? 1 : 0);
	}
	for(size_t i = 0; i < m_triggers.size(); i++) {
		const TriggerRule &r = m_triggers[i];
		if(r.fired || !r.enabled) {
			emitSep();
			oss << "R:" << i << '=' << (r.fired ? 1 : 0) << ',' << (r.enabled ? 1 : 0);
		}
	}
	for(const auto &kv : m_object_states) {
		emitSep();
		oss << "O:" << escapeVmField(kv.first) << '=' << kv.second;
	}
	for(const auto &s : m_speeches_fired) {
		emitSep();
		oss << "S:" << escapeVmField(s);
	}
	for(const auto &c : m_completed_objectives) {
		emitSep();
		oss << "C:" << escapeVmField(c);
	}
	for(const auto &d : m_debrief_lines) {
		emitSep();
		oss << "D:" << escapeVmField(d);
	}
	return oss.str();
}

void TriggerVM::deserializeState(const string &data) {
	if(data.empty())
		return;

	m_vars.clear();
	m_timers.clear();
	m_object_states.clear();
	m_speeches_fired.clear();
	m_completed_objectives.clear();
	m_debrief_lines.clear();
	m_pending_movie.clear();
	m_fired_count = 0;
	m_minimap_jammed = false;
	for(auto &rule : m_triggers) {
		rule.fired = false;
		rule.enabled = true;
		rule.executing = false;
		rule.action_pc = 0;
		rule.wait_remaining = 0.0;
		rule.cooldown = 0.0;
	}

	auto tokens = splitChar(data, ';');
	for(const string &tok : tokens) {
		if(tok.size() < 2 || tok[1] != ':')
			continue;
		char kind = tok[0];
		string payload = tok.substr(2);
		if(kind == 'M') {
			auto parts = splitChar(payload, ',');
			if(parts.size() >= 2) {
				m_fired_count = std::atoi(parts[0].c_str());
				m_minimap_jammed = (std::atoi(parts[1].c_str()) != 0);
			}
		} else if(kind == 'V') {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				string k = unescapeVmField(payload.substr(0, eq));
				int v = std::atoi(payload.substr(eq + 1).c_str());
				if(!k.empty())
					m_vars[std::move(k)] = v;
			}
		} else if(kind == 'T') {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				string k = unescapeVmField(payload.substr(0, eq));
				auto parts = splitChar(payload.substr(eq + 1), ',');
				if(!k.empty() && parts.size() >= 5) {
					TriggerTimer tm;
					tm.remaining = std::strtod(parts[0].c_str(), nullptr);
					tm.active = (std::atoi(parts[1].c_str()) != 0);
					tm.paused = (std::atoi(parts[2].c_str()) != 0);
					tm.expired = (std::atoi(parts[3].c_str()) != 0);
					tm.descending = (std::atoi(parts[4].c_str()) != 0);
					m_timers[std::move(k)] = tm;
				}
			}
		} else if(kind == 'R') {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				int idx = std::atoi(payload.substr(0, eq).c_str());
				auto parts = splitChar(payload.substr(eq + 1), ',');
				if(idx >= 0 && idx < (int)m_triggers.size() && parts.size() >= 2) {
					m_triggers[idx].fired = (std::atoi(parts[0].c_str()) != 0);
					m_triggers[idx].enabled = (std::atoi(parts[1].c_str()) != 0);
				}
			}
		} else if(kind == 'O') {
			size_t eq = payload.find('=');
			if(eq != string::npos) {
				string k = unescapeVmField(payload.substr(0, eq));
				int v = std::atoi(payload.substr(eq + 1).c_str());
				if(!k.empty())
					m_object_states[std::move(k)] = v;
			}
		} else if(kind == 'S') {
			string s = unescapeVmField(payload);
			if(!s.empty())
				m_speeches_fired.insert(std::move(s));
		} else if(kind == 'C') {
			string c = unescapeVmField(payload);
			if(!c.empty())
				m_completed_objectives.insert(std::move(c));
		} else if(kind == 'D') {
			addDebriefLine(unescapeVmField(payload));
		}
	}
}

void TriggerVM::loadForMap(ZStr map_name) {
	m_triggers.clear();
	m_vars.clear();
	m_timers.clear();
	m_object_states.clear();
	m_speech_bindings.clear();
	m_speeches_fired.clear();
	m_completed_objectives.clear();
	m_debrief_lines.clear();
	m_pending_movie.clear();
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
	XmlDocument sp_doc_holder;
	if(!script_node && Str(map_name).endsWith(".xml")) {
		string mstr(map_name);
		string sp_rel = format("maps/%.sp.xml", mstr.substr(0, mstr.size() - 4));
		string sp_full = format("%%", res_mgr.dataPath(), sp_rel);
		if(std::filesystem::exists(sp_full, ec)) {
			auto sp_data = res_mgr.getOther(sp_rel);
			if(!sp_data.empty()) {
				if(auto ex_sp = XmlDocument::make(sp_data)) {
					sp_doc_holder = std::move(*ex_sp);
					script_node = sp_doc_holder.child("trigger_script");
				}
			}
		}
	}
	if(!script_node)
		return;

	for(auto tr_node = script_node.child("tr"); tr_node; tr_node = tr_node.sibling("tr")) {
		TriggerRule rule;
		rule.name = string(tr_node.tryAttrib("name", ""));
		rule.repeatable = (tr_node.tryAttrib<int>("rep", 0) != 0);

		for(auto op_node = tr_node.child("op"); op_node; op_node = op_node.sibling("op")) {
			TriggerOp op;
			string kind = string(op_node.tryAttrib("kind", "act"));
			op.name = string(op_node.tryAttrib("name", ""));
			string op_lo = toLower(op.name);
			op.is_condition =
				(kind == "cond" || op_lo == "object script state" || op_lo == "can see" ||
				 op_lo == "skill use occured" || op_lo == "skill use occurred" ||
				 op_lo == "quantity - player kills" || op_lo == "difficulty" ||
				 op_lo == "combat mode" || op_lo == "skill check" || op_lo == "team alignment");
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
		bool found = (it != m_vars.end()) || sp.hasGlobalVar(op.p1);
		if(it != m_vars.end())
			cur = it->second;
		else
			cur = sp.scriptVar(op.p1, 0);

		string p2_lo = toLower(op.p2);
		if(p2_lo == "t" || p2_lo == "true" || p2_lo == "yes" || p2_lo == "on")
			return cur != 0;
		if(p2_lo == "f" || p2_lo == "false" || p2_lo == "no" || p2_lo == "off")
			return cur == 0;
		if(!p2_lo.empty() && p2_lo != "=" && p2_lo != "==" && p2_lo != "!=" && p2_lo != "<>" &&
		   p2_lo != ">" && p2_lo != ">=" && p2_lo != "<" && p2_lo != "<=" &&
		   p2_lo.find("equal") == string::npos && p2_lo.find("greater") == string::npos &&
		   p2_lo.find("less") == string::npos && p2_lo.find("at least") == string::npos &&
		   p2_lo.find("at most") == string::npos) {
			// Literal non-operator string value: require var to be set and non-zero (or matching int)
			char *end = nullptr;
			long expected = std::strtol(op.p2.c_str(), &end, 10);
			if(end && end != op.p2.c_str() && *end == '\0')
				return cur == (int)expected;
			return found && cur != 0;
		}
		return compareInt(cur, op.v, op.p2);
	}

	if(lo == "quantity - player") {
		string metric, cmp;
		splitMetricCmp(op.p2, metric, cmp);
		if(isHumanPlayerRef(op.p1)) {
			int alive_pcs = 0;
			int dead_pcs = 0;
			for(int i = 0; i < sp.pcCount(); i++) {
				const PlayableCharacter *p = sp.pcAt(i);
				if(!p)
					continue;
				const Actor *a = world.refEntity<Actor>(p->entityRef());
				if(!a || a->isDead())
					dead_pcs++;
				else
					alive_pcs++;
			}
			int val = (metric == "deaths") ? dead_pcs : alive_pcs;
			return compareInt(val, op.v, cmp);
		}
		int alive_matched = 0;
		int dead_matched = 0;
		int total_matched = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a || !actorMatchesTag(a, op.p1))
				continue;
			total_matched++;
			if(a->isDead())
				dead_matched++;
			else
				alive_matched++;
		}
		if(total_matched == 0)
			return false;
		int val = (metric == "deaths") ? dead_matched : alive_matched;
		return compareInt(val, op.v, cmp);
	}

	if(lo == "quantity - player kills") {
		string metric, cmp;
		splitMetricCmp(op.p2, metric, cmp);
		int dead_hostiles = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(a && a->isDead() && a->factionId() > 0)
				dead_hostiles++;
		}
		int sp_kills = std::max(0, sp.initialEnemies() - sp.livingEnemies());
		int kills = std::max(dead_hostiles, sp_kills);
		return compareInt(kills, op.v, cmp);
	}

	if(lo == "quantity - team") {
		string metric, cmp;
		splitMetricCmp(op.p2, metric, cmp);
		int target_faction = parseFactionSpec(op.p1, 2);
		int alive_count = 0;
		int dead_count = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a)
				continue;
			bool match = (target_faction == 0) ?
							 (a->factionId() == 0) :
							 (a->factionId() == target_faction ||
							  (target_faction == 2 && a->factionId() > 0));
			if(!match)
				continue;
			if(a->isDead())
				dead_count++;
			else
				alive_count++;
		}
		int val = (metric == "deaths") ? dead_count : alive_count;
		return compareInt(val, op.v, cmp);
	}

	if(lo == "quantity - unit" || lo == "quantity - entity" || lo == "quantity - mission") {
		if(op.p1.empty() && op.p2.empty() && op.v == 0)
			return false;
		string metric, cmp;
		splitMetricCmp(op.p2, metric, cmp);
		int alive_count = 0;
		int dead_count = 0;
		int total_matched = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a)
				continue;
			bool match = op.p1.empty() ? (a->factionId() > 0) : actorMatchesTag(a, op.p1);
			if(!match)
				continue;
			total_matched++;
			if(a->isDead()) {
				dead_count++;
			} else {
				alive_count++;
				if(metric == "hitpoints" && compareInt(a->hitPoints(), op.v, cmp))
					return true;
			}
		}
		if(metric == "hitpoints")
			return false;
		if(!op.p1.empty() && total_matched == 0)
			return false;
		int val = (metric == "deaths") ? dead_count : alive_count;
		return compareInt(val, op.v, cmp);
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

	if(lo == "check object script state" || lo == "object script state" || lo == "switch state" ||
	   lo == "check switch") {
		if(op.p1.empty())
			return false;
		auto it = m_object_states.find(op.p1);
		if(it == m_object_states.end())
			return false;
		return compareInt(it->second, op.v, op.p2);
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

	if(lo == "can see") {
		vector<Actor *> pcs;
		for(int i = 0; i < sp.pcCount(); i++) {
			const PlayableCharacter *p = sp.pcAt(i);
			if(!p)
				continue;
			Actor *pc = world.refEntity<Actor>(p->entityRef());
			if(pc && !pc->isDead())
				pcs.push_back(pc);
		}
		if(pcs.empty())
			return false;

		if(isHumanPlayerRef(op.p1) && !op.p1.empty()) {
			for(int n = 0; n < world.entityCount(); n++) {
				Actor *target = world.refEntity<Actor>(n);
				if(!target || target->isDead())
					continue;
				bool match = op.p2.empty() ? (target->factionId() > 0) : actorMatchesTag(target, op.p2);
				if(!match)
					continue;
				for(Actor *pc : pcs) {
					if(pc->canSee(target->ref()))
						return true;
				}
			}
			return false;
		}

		bool p1_is_team = (op.p1.size() >= 5 && ciEquals(op.p1.substr(0, 5), "team_"));
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			bool match = op.p1.empty() ? (a->factionId() > 0) :
						 (p1_is_team ? (a->factionId() > 0) : actorMatchesTag(a, op.p1));
			if(!match)
				continue;
			for(Actor *pc : pcs) {
				if(a->canSee(pc->ref()))
					return true;
			}
		}
		return false;
	}

	if(lo == "skill use occured" || lo == "skill use occurred") {
		if(op.p1.empty()) {
			for(const auto &kv : m_vars) {
				if(kv.first.size() > 6 && kv.first.compare(0, 6, "event_") == 0 && kv.second != 0)
					return true;
			}
			return false;
		}
		string key = "event_" + op.p1;
		auto it = m_vars.find(key);
		if(it != m_vars.end() && it->second != 0)
			return true;
		return sp.scriptVar(key, 0) != 0;
	}

	if(lo == "objective complete" || lo == "check objective") {
		if(op.p1.empty())
			return sp.remainingObjectives() == 0;
		return m_completed_objectives.find(op.p1) != m_completed_objectives.end();
	}

	if(lo == "difficulty" || lo == "check difficulty") {
		int cur_diff = int(SinglePlayerMode::campaignState().difficulty);
		string p1_lo = toLower(op.p1);
		int target = op.v;
		if(p1_lo == "easy" || p1_lo == "wimpy")
			target = 0;
		else if(p1_lo == "normal")
			target = 1;
		else if(p1_lo == "hard" || p1_lo == "tough")
			target = 2;
		else if(!p1_lo.empty()) {
			char *end = nullptr;
			long parsed = std::strtol(p1_lo.c_str(), &end, 10);
			if(end && end != p1_lo.c_str() && *end == '\0')
				target = (int)parsed;
		}
		return compareInt(cur_diff, target, op.p2);
	}

	if(lo == "combat mode" || lo == "check combat mode") {
		CombatMode cur = sp.combatMode();
		string p1_lo = toLower(op.p1);
		if(p1_lo.find("real") != string::npos || p1_lo == "rt")
			return cur == CombatMode::real_time;
		if(p1_lo == "ctb" || p1_lo.find("continuous") != string::npos)
			return cur == CombatMode::ctb;
		if(p1_lo == "itb" || p1_lo.find("individual") != string::npos)
			return cur == CombatMode::itb;
		if(p1_lo == "stb" || p1_lo.find("squad") != string::npos ||
		   p1_lo.find("turn") != string::npos)
			return cur == CombatMode::turn_based || cur == CombatMode::itb;
		return compareInt(int(cur), op.v, op.p2);
	}

	if(lo == "skill check" || lo == "check skill") {
		string sk_lo = toLower(op.p1);
		int skill_idx = -1;
		for(int i = 0; i < SoldierRPG::skill_count; i++) {
			string sname = toLower(SoldierRPG::skillName(i));
			if(sk_lo == sname || (!sk_lo.empty() && sname.find(sk_lo) != string::npos)) {
				skill_idx = i;
				break;
			}
		}
		if(skill_idx == -1 && !sk_lo.empty()) {
			char *end = nullptr;
			long parsed = std::strtol(sk_lo.c_str(), &end, 10);
			if(end && end != sk_lo.c_str() && *end == '\0' && parsed >= 0 &&
			   parsed < SoldierRPG::skill_count)
				skill_idx = (int)parsed;
		}
		if(skill_idx < 0 || skill_idx >= SoldierRPG::skill_count)
			return false;

		int best_skill = 0;
		bool found_pc = false;
		for(int i = 0; i < sp.pcCount(); i++) {
			const PlayableCharacter *p = sp.pcAt(i);
			if(!p)
				continue;
			const Actor *a = world.refEntity<Actor>(p->entityRef());
			if(!a || a->isDead())
				continue;
			const SoldierRPG &rpg = sp.soldierRPG(p->character().name());
			best_skill = max(best_skill, rpg.skills[skill_idx]);
			found_pc = true;
		}
		if(!found_pc)
			return false;
		return compareInt(best_skill, op.v, op.p2.empty() ? ">=" : op.p2);
	}

	if(lo == "team alignment" || lo == "check team alignment" || lo == "team alignment matrix") {
		int expected_faction = parseFactionSpec(op.p2, op.v >= 0 ? op.v : 0);
		bool found_any = false;
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			if(!op.p1.empty() && !actorMatchesTag(a, op.p1))
				continue;
			found_any = true;
			bool aligned = (expected_faction == 0) ? (a->factionId() == 0) : (a->factionId() > 0);
			if(aligned)
				return true;
		}
		if(!found_any && !op.p1.empty()) {
			int team_faction = parseFactionSpec(op.p1, 2);
			return (expected_faction == 0) ? (team_faction == 0) : (team_faction > 0);
		}
		return false;
	}

	return false;
}

void TriggerVM::execAction(const TriggerOp &op, World &world, SinglePlayerMode &sp) {
	string lo = toLower(op.name);

	if(lo == "set campaign variable" || lo == "set global variable") {
		if(!op.p1.empty()) {
			int val = op.v;
			string p2_lo = toLower(op.p2);
			if(p2_lo == "t" || p2_lo == "true" || p2_lo == "yes" || p2_lo == "on")
				val = 1;
			else if(p2_lo == "f" || p2_lo == "false" || p2_lo == "no" || p2_lo == "off")
				val = 0;
			m_vars[op.p1] = val;
			sp.setGlobalVar(op.p1, val);
		}
		return;
	}

	if(lo == "set variable" || lo == "set mission variable") {
		if(!op.p1.empty()) {
			int val = op.v;
			string p2_lo = toLower(op.p2);
			if(p2_lo == "t" || p2_lo == "true" || p2_lo == "yes" || p2_lo == "on")
				val = 1;
			else if(p2_lo == "f" || p2_lo == "false" || p2_lo == "no" || p2_lo == "off")
				val = 0;
			m_vars[op.p1] = val;
			if(sp.hasGlobalVar(op.p1))
				sp.setGlobalVar(op.p1, val);
			else
				sp.setScriptVar(op.p1, val);
		}
		return;
	}

	if(lo == "modify variable" || lo == "add variable" || lo == "increment variable") {
		if(!op.p1.empty()) {
			int delta = (op.v != 0) ? op.v : 1;
			auto it = m_vars.find(op.p1);
			int cur = (it != m_vars.end()) ? it->second : sp.scriptVar(op.p1, 0);
			int nv = cur + delta;
			m_vars[op.p1] = nv;
			if(sp.hasGlobalVar(op.p1))
				sp.setGlobalVar(op.p1, nv);
			else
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
			string label = (!op.p1.empty() && !op.p2.empty()) ? (op.p1 + ": " + op.p2) : key;
			sp.pushToast("[Radio] " + label);
		}
		return;
	}

	if(lo == "set random speech" || lo == "set click speech") {
		if(!op.p1.empty())
			m_speech_bindings[op.p1] = op.p2;
		return;
	}

	if(lo == "add experience" || lo == "add experience to player") {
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

		bool has_anchor = false;
		float3 anchor_pos(0.0f, 0.0f, 0.0f);
		if(!op.p1.empty()) {
			if(const Trigger *near_zone = findZoneTrigger(world, op.p1)) {
				has_anchor = true;
				anchor_pos = near_zone->boundingBox().center();
			} else {
				for(int n = 0; n < world.entityCount(); n++) {
					const Actor *a = world.refEntity<Actor>(n);
					if(a && actorMatchesTag(a, op.p1)) {
						has_anchor = true;
						anchor_pos = a->pos();
						break;
					}
				}
			}
			if(!has_anchor)
				return;
		}
		int changed = 0;
		for(int n = 0; n < world.entityCount(); n++) {
			Door *door = world.refEntity<Door>(n);
			if(!door)
				continue;
			if(has_anchor && distance(door->pos(), anchor_pos) > 40.0f)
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
		if(toLower(op.p1).find("fail") != string::npos ||
		   toLower(op.p2).find("fail") != string::npos)
			sp.triggerMissionFailed(op.p1);
		else
			sp.triggerMissionComplete(op.p1);
		return;
	}

	if(lo == "open mission") {
		if(!op.p1.empty()) {
			m_vars["mission_open_" + op.p1] = 1;
			sp.setGlobalVar("mission_open_" + op.p1, 1);
			SinglePlayerMode::campaignState().unlocked_missions.insert(op.p1);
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

	if(lo == "modify recruitpool" || lo == "modify recruitpool list") {
		int delta = (op.v != 0 ? op.v : 1);
		m_vars["recruit_pool"] += delta;
		auto &cs = SinglePlayerMode::campaignState();
		cs.recruit_pool_tier += delta;
		sp.setGlobalVar("recruit_pool", cs.recruit_pool_tier);
		sp.pushToast("Brotherhood Recruit Pool updated.");
		return;
	}

	if(lo == "modify quartermaster" || lo == "add items to quartermaster list") {
		int bonus = op.v > 0 ? op.v : 250;
		auto &cs = SinglePlayerMode::campaignState();
		cs.quartermaster_tier += 1;
		cs.scrip += bonus;
		sp.setGlobalVar("quartermaster_tier", cs.quartermaster_tier);
		sp.pushToast("Quartermaster requisition updated (Tier " +
					 std::to_string(cs.quartermaster_tier) + ", +" + std::to_string(bonus) +
					 " Scrip)");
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

	if(lo == "jam/unjam minimap") {
		m_minimap_jammed = (op.v != 0);
		sp.pushToast(m_minimap_jammed ? "Warning: Minimap signal jammed!" :
										"Minimap signal restored.");
		return;
	}

	if(lo == "modify karma" || lo == "modify reputation" || lo == "add reputation") {
		int delta = (op.v != 0) ? op.v : 5;
		SinglePlayerMode::campaignState().karma += delta;
		sp.pushToast("Karma " + string(delta > 0 ? "+" : "") + std::to_string(delta));
		return;
	}

	if(lo == "play wav") {
		string snd = !op.p1.empty() ? op.p1 : op.p2;
		if(!snd.empty()) {
			string stem = toLower(std::filesystem::path(snd).stem().string());
			if(!stem.empty())
				audio::playSound(stem.c_str(), 1.0f);
		}
		return;
	}

	if(lo == "play bink movie") {
		string mv;
		if(ciContains(op.p1, ".bik"))
			mv = op.p1;
		else if(ciContains(op.p2, ".bik"))
			mv = op.p2;
		else
			mv = !op.p1.empty() ? op.p1 : op.p2;
		if(!mv.empty()) {
			m_vars["last_bink_movie"] = 1;
			m_pending_movie = mv;
			sp.pushToast("Playing briefing video: " + mv);
		}
		return;
	}

	if(lo == "give item from npc to human") {
		string item_name = !op.p2.empty() ? op.p2 : op.p1;
		if(!item_name.empty()) {
			ProtoIndex pid = findProto(item_name.c_str(), ProtoId::weapon);
			if(!pid.isValid())
				pid = findProto(item_name.c_str(), ProtoId::ammo);
			if(!pid.isValid())
				pid = findProto(item_name.c_str(), ProtoId::armour);
			if(!pid.isValid())
				pid = findProto(item_name.c_str(), ProtoId::other);
			if(pid.isValid()) {
				if(PlayableCharacter *p = sp.pcAt(sp.activePCIndex())) {
					if(Actor *pc = world.refEntity<Actor>(p->entityRef()))
						pc->giveItem(Item(pid), op.v > 0 ? op.v : 1);
				}
			}
			sp.pushToast("Received item: " + item_name);
		}
		return;
	}

	if(lo == "goto mission") {
		sp.triggerMissionComplete(!op.p1.empty() ? op.p1 : "NEXT");
		return;
	}

	if(lo == "set mission state") {
		m_vars["mission_state"] = op.v;
		if(!op.p1.empty())
			m_vars["mission_state_" + op.p1] = op.v;
		if(ciContains(op.p1, "complete") || ciContains(op.p1, "win"))
			sp.triggerMissionComplete(op.p1);
		return;
	}

	if(lo == "set random encounter enable") {
		m_vars["random_encounters_enabled"] = (op.v != 0) ? 1 : 0;
		return;
	}

	if(lo == "player move state - stationary" || lo == "player move state - deactivate") {
		bool deactivate = (lo == "player move state - deactivate");
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(!a || a->isDead() || a->factionId() == 0)
				continue;
			if(op.p1.empty() || actorMatchesTag(a, op.p1)) {
				a->setOrder(POrder(new IdleOrder()));
				if(deactivate)
					m_object_states["deactivated_" + a->tag()] = 1;
			}
		}
		return;
	}

	if(lo == "player priority - move state" || lo == "player priority - aggression" ||
	   lo == "player priority - mobility" || lo == "player priority - kill player" ||
	   lo == "player priority - kill unit") {
		bool hostile_prio = (lo == "player priority - aggression" ||
							 lo == "player priority - kill player" ||
							 lo == "player priority - kill unit");
		if(hostile_prio && !op.p1.empty()) {
			for(int n = 0; n < world.entityCount(); n++) {
				Actor *a = world.refEntity<Actor>(n);
				if(a && !a->isDead() && actorMatchesTag(a, op.p1) && a->factionId() == 0)
					continue;
				if(a && !a->isDead() && actorMatchesTag(a, op.p1))
					a->setFactionId(2);
			}
		}
		m_vars["ai_priority_" + op.p1] = op.v;
		return;
	}

	if(lo == "change player") {
		int new_faction = parseFactionSpec(op.p2.empty() ? op.p1 : op.p2, op.v >= 0 ? op.v : 0);
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *a = world.refEntity<Actor>(n);
			if(a && !a->isDead() && !op.p1.empty() && actorMatchesTag(a, op.p1))
				a->setFactionId(new_faction);
		}
		return;
	}

	if(lo == "center view") {
		float3 target_pos(0.0f, 0.0f, 0.0f);
		bool found = false;
		if(!op.p1.empty()) {
			m_vars["center_view_" + op.p1] = 1;
			if(const Trigger *zone = findZoneTrigger(world, op.p1)) {
				target_pos = zone->boundingBox().center();
				found = true;
			} else {
				for(int n = 0; n < world.entityCount(); n++) {
					const Actor *a = world.refEntity<Actor>(n);
					if(a && actorMatchesTag(a, op.p1)) {
						target_pos = a->pos();
						found = true;
						break;
					}
				}
			}
		}
		if(!found) {
			if(PlayableCharacter *p = sp.pcAt(sp.activePCIndex())) {
				if(const Actor *pc_actor = world.refEntity<Actor>(p->entityRef())) {
					target_pos = pc_actor->pos();
					found = true;
				}
			}
		}
		if(found)
			sp.setPendingCameraTarget(target_pos);
		return;
	}

	if(lo == "set death text") {
		if(!op.p1.empty())
			m_speech_bindings["death_" + op.p1] = op.p2;
		string death_msg = !op.p2.empty() ? op.p2 : op.p1;
		if(!death_msg.empty())
			sp.setCustomDeathText(std::move(death_msg));
		return;
	}

	if(lo == "gui open") {
		if(!op.p1.empty())
			sp.pushToast("Interface: " + op.p1);
		return;
	}

	if(lo == "can see" || lo == "skill use occured") {
		if(!op.p1.empty())
			m_vars["event_" + op.p1] = 1;
		return;
	}

	if(lo == "add text to debrief text list") {
		string line = !op.p1.empty() ? op.p1 : op.p2;
		if(!line.empty())
			addDebriefLine(line);
		return;
	}

	if(lo == "display debrief window and text") {
		if(!m_debrief_lines.empty())
			sp.openDebrief();
		return;
	}

	if(lo == "player move state - waypoint" || lo == "player move state - patrol") {
		const Trigger *zone = findZoneTrigger(world, op.p2.empty() ? op.p1 : op.p2);
		if(!zone && !op.p1.empty() && !op.p2.empty())
			zone = findZoneTrigger(world, op.p1);

		auto computeWaypointForActor = [&](const Actor *a) -> float3 {
			if(zone)
				return zone->boundingBox().center();
			static const float3 kFallbackOffsets[] = {
				float3(12.0f, 0.0f, 0.0f),  float3(-12.0f, 0.0f, 0.0f),
				float3(0.0f, 0.0f, 12.0f),  float3(0.0f, 0.0f, -12.0f),
				float3(8.0f, 0.0f, 8.0f),   float3(-8.0f, 0.0f, -8.0f),
			};
			for(const float3 &off : kFallbackOffsets) {
				float3 cand = a->pos() + off;
				FBox test_box(cand + float3(0.0f, 1.0f, 0.0f),
							  cand + float3(0.0f, 1.0f, 0.0f) + a->bboxSize());
				if(world.isInside(test_box))
					return cand;
			}
			return a->pos() + float3(8.0f, 0.0f, 0.0f);
		};

		int registered = 0;
		if(!op.p1.empty()) {
			for(int n = 0; n < world.entityCount(); n++) {
				Actor *a = world.refEntity<Actor>(n);
				if(!a || a->isDead())
					continue;
				if(actorMatchesTag(a, op.p1)) {
					sp.registerPatrolWaypoint(a->ref(), computeWaypointForActor(a));
					registered++;
				}
			}
		}
		if(registered == 0) {
			for(int n = 0; n < world.entityCount(); n++) {
				Actor *a = world.refEntity<Actor>(n);
				if(!a || a->isDead())
					continue;
				if(a->factionId() > 0 || !a->tag().empty()) {
					sp.registerPatrolWaypoint(a->ref(), computeWaypointForActor(a));
				}
			}
		}
		return;
	}
}

} // namespace game
