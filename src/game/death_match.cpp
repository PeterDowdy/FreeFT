// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/death_match.h"
#include "game/mp_char_sheet.h"
#include "game/mp_screens.h"
#include "game/retail_effects.h"
#include "game/retail_formulas.h"
#include "game/actor.h"
#include "game/chr_format.h"
#include "game/all_orders.h"
#include "game/character_rules.h"
#include "game/combat_rules.h"
#include "game/combat_text.h"
#include "game/orders/idle.h"
#include "game/single_player_mode.h"
#include "game/weapon.h"
#include "game/trigger.h"
#include "game/world.h"
#include "net/base.h"
#include "sys/locale.h"
#include <cctype>
#include <cmath>
#include <set>

namespace game {

static float ctbMaxAP(const Actor &actor) {
	// Retail AP: 5 + AG / 2 (character_rules.h); actors without a sheet: 10 (UNDOCUMENTED)
	if(const SoldierRPG *sheet = actor.combatSheet())
		return float(max(1, retailDerivedStats(*sheet).max_ap));
	return 10.0f;
}


namespace {
	constexpr int kClientMsgFireVehicleCannon = 1;
	constexpr int kClientMsgDismountVehicle = 2;
	constexpr int kClientMsgChat = 3;
	constexpr int kClientMsgSoldierDefs = 4;
	constexpr int kClientMsgGameSetup = 5;
	constexpr int kClientMsgOutOfSync = 6; // retail message 0xcf {player}
	constexpr int kClientMsgMedicalSkill = 7; // First Aid / Doctor {medic, patient, skill}
	constexpr int kClientMsgSkill = 8; // other Skilldex skills {user, target, skill}
	constexpr int kClientMsgSteal = 9; // steal window move {thief, victim, index, count, plant}
	constexpr int kClientMsgUseHandItem = 10; // [ / ] {user, hand}
	constexpr int kClientMsgLevelUp = 11; // character screen DONE {pc, n, actions}
	constexpr int kClientMsgSay = 12; // Say: bar (retail 0x12e) {speaker, text}
	constexpr int kClientMsgUseBackpackItem = 13; // inventory USE {user, index, proto id}
	constexpr int kClientMsgSentry = 14;	// mp29: commands 0x0e / 0x0f {unit, mode, threshold}
	constexpr int kClientMsgOverwatch = 15; // mp29: command 0x20 {unit}
	constexpr int kClientMsgEndUnitTurn = 16; // mp30: command 0x0d {unit}

	constexpr int kServerMsgMatchState = -100;
	constexpr int kServerMsgChat = -101;
	constexpr int kServerMsgGameSetup = -102;
	constexpr int kServerMsgPcState = -103; // own soldiers: XP, points, game sheet, caught
	constexpr int kServerMsgSay = -104; // relayed Say: {client, nick, speaker, text}
	constexpr int kServerMsgSentry = -105; // mp29: own soldiers' SentryAI {n, unit, mode, ...}
	constexpr size_t kMaxChatLog = 50;

	void pushChatLine(std::deque<string> &log, const string &line) {
		log.push_back(line);
		while(log.size() > kMaxChatLog)
			log.pop_front();
	}

	// Per-server, per-tag set of clients who have already scored on that tag (prevents ping-pong farming)
	std::map<const DeathMatchServer *, std::map<int, std::set<int>>> s_scavenger_scored_clients;

	struct PendingMpSquad {
		bool active = false;
		int preferred_team = 0;
		vector<CustomSoldierDef> squad;
	};
	PendingMpSquad s_pending_mp_squad;

	struct DmClientJoinState {
		bool has_client_info = false;
		bool has_match_state = false;
		bool applied = false;
	};
	std::map<const DeathMatchClient *, DmClientJoinState> s_dm_client_join_state;

	string resolveSoldierActorProto(const CustomSoldierDef &s) {
		auto tryProto = [](const string &name) -> bool {
			ProtoIndex idx = findProto(name, ProtoId::actor);
			return idx.isValid() && idx.type() == ProtoId::actor;
		};
		if(s.race == "mutant" || s.actor_proto == "super_mutant" || s.actor_proto == "mutant") {
			if(tryProto("mutant"))
				return "mutant";
		}
		if(s.race == "ghoul" || s.actor_proto == "ghoul") {
			if(tryProto("ghoul"))
				return "ghoul";
		}
		if(s.actor_proto == "female" && tryProto("female"))
			return "female";
		if(!s.actor_proto.empty() && tryProto(s.actor_proto)) {
			// Ensure at least one non-civilian class or default class supports it
			for(int i = 0; i < CharacterClass::count(); i++) {
				if(CharacterClass::get(i).isValidForActor(s.actor_proto))
					return s.actor_proto;
			}
		}
		return "male";
	}

	int resolveSoldierClassId(const CustomSoldierDef &s, const string &proto, int budget_left) {
		auto classCost = [](int cid) {
			if(!CharacterClass::isValidId(cid))
				return 1000;
			return 1000 + max(0, CharacterClass::get(cid).tier()) * 1000;
		};

		const char *preferred = "Infantry";
		if(proto == "mutant") {
			if(s.weapon_id == "sniper_rifle")
				preferred = "Heavy Sniper";
			else if(s.weapon_id == "minigun_avenger" || s.weapon_id == "rocket_launcher")
				preferred = "Heavy Gunner";
			else if(s.weapon_id == "plasma_rifle")
				preferred = "Laser Gunner";
			else
				preferred = "Infantry";
		} else if(proto == "ghoul") {
			if(s.weapon_id == "sniper_rifle" || s.weapon_id == "plasma_rifle")
				preferred = "Sniper";
			else
				preferred = "Scout";
		} else {
			if(s.weapon_id == "sniper_rifle" || s.weapon_id == "plasma_rifle")
				preferred = "Sniper";
			else if(s.weapon_id == "pistol_9mm" || s.weapon_id == "smg_mp5")
				preferred = "Scout";
			else
				preferred = "Infantry";
		}

		// 1. Exact preferred class name valid for actor and within budget
		for(int i = 0; i < CharacterClass::count(); i++) {
			const CharacterClass &cls = CharacterClass::get(i);
			if(cls.name() == preferred && cls.isValidForActor(proto) &&
			   classCost(i) <= budget_left)
				return i;
		}
		// 2. Any non-civilian class valid for actor and within budget
		for(int i = 1; i < CharacterClass::count(); i++) {
			const CharacterClass &cls = CharacterClass::get(i);
			if(cls.isValidForActor(proto) && classCost(i) <= budget_left)
				return i;
		}
		// 3. Fallback to default class if within budget
		int def_id = CharacterClass::defaultId();
		if(classCost(def_id) <= budget_left)
			return def_id;
		return -1;
	}

	bool vehicleHasCannon(const string &vehicle_type) {
		string lower;
		const string &src = vehicle_type.empty() ? string("Hummer") : vehicle_type;
		lower.reserve(src.size());
		for(char c : src)
			lower.push_back((char)std::tolower((unsigned char)c));
		return lower.find("tank") != string::npos || lower.find("apc") != string::npos ||
			   lower.find("hummer") != string::npos || lower.find("armored") != string::npos;
	}
}

void setPendingMpSquad(int preferred_team, const vector<CustomSoldierDef> &squad) {
	s_pending_mp_squad.active = !squad.empty();
	s_pending_mp_squad.preferred_team = clamp(preferred_team, 0, mp_max_teams - 1);
	s_pending_mp_squad.squad = squad;
}

void clearPendingMpSquad() {
	s_pending_mp_squad.active = false;
	s_pending_mp_squad.preferred_team = 0;
	s_pending_mp_squad.squad.clear();
}

DeathMatchServer::ClientInfo::ClientInfo()
	: next_respawn_time(respawn_delay), kills(0), self_kills(0), deaths(0), team_id(0),
	  max_pcs(1), is_respawning(false), in_vehicle(false), vehicle_angle(0.0f), vehicle_hp(0),
	  vehicle_seat(0), vehicle_id(0), vehicle_cannon_cooldown(0.0f), is_spectator(false),
	  is_ready(false) {}

void DeathMatchServer::ClientInfo::save(MemoryStream &sr) const {
	sr.pack(next_respawn_time, kills, self_kills, deaths, team_id, max_pcs, is_respawning);
	sr.pack(in_vehicle, vehicle_angle, vehicle_hp);
	sr << vehicle_type;
	sr.pack(vehicle_seat, vehicle_id, vehicle_cannon_cooldown);
	sr.pack(is_spectator, is_ready, is_waiting);
	sr.pack(team_auto, is_host);
}

void DeathMatchServer::ClientInfo::load(MemoryStream &sr) {
	sr.unpack(next_respawn_time, kills, self_kills, deaths, team_id, max_pcs, is_respawning);
	if(!sr.atEnd()) {
		sr.unpack(in_vehicle, vehicle_angle, vehicle_hp);
		sr >> vehicle_type;
		if(!sr.atEnd()) {
			sr.unpack(vehicle_seat, vehicle_id, vehicle_cannon_cooldown);
			if(!sr.atEnd()) {
				sr.unpack(is_spectator);
				if(!sr.atEnd())
					sr.unpack(is_ready);
				else
					is_ready = false;
				is_waiting = false;
				if(!sr.atEnd())
					sr.unpack(is_waiting);
				team_auto = true;
				is_host = false;
				if(!sr.atEnd())
					sr.unpack(team_auto, is_host);
			} else {
				is_spectator = false;
				is_ready = false;
			}
		} else {
			vehicle_seat = 0;
			vehicle_id = 0;
			vehicle_cannon_cooldown = 0.0f;
			is_spectator = false;
			is_ready = false;
		}
	} else {
		in_vehicle = false;
		vehicle_type.clear();
		vehicle_angle = 0.0f;
		vehicle_hp = 0;
		vehicle_seat = 0;
		vehicle_id = 0;
		vehicle_cannon_cooldown = 0.0f;
		is_spectator = false;
		is_ready = false;
	}
}

DeathMatchServer::DeathMatchServer(World &world, string mode, int squad_size, double time_limit,
								   int score_limit, bool friendly_fire, int turn_based,
								   int point_budget)
	: GameModeServer(world), m_mode_name(std::move(mode)), m_squad_size(clamp(squad_size, 1, 6)),
	  m_match_time_limit(max(0.0, time_limit)), // 0 = until all enemy squads are defeated
	  m_score_limit(max(0, score_limit)), m_friendly_fire(friendly_fire), m_turn_based(turn_based != 0),
	  m_tb_mode(turn_based == 1 ? 1 : turn_based != 0 ? 2 : 0), m_point_budget(clamp(point_budget, 500, 100000)) {
	if(m_mode_name != "deathmatch" && m_mode_name != "team_deathmatch" &&
	   m_mode_name != "skirmish" && m_mode_name != "ctf" && m_mode_name != "assault" &&
	   m_mode_name != "scavenger")
		m_mode_name = "deathmatch";
	attachAIs();
	ensureSpawnZones();
	if(m_mode_name == "ctf")
		initCtfFlags();
	if(m_mode_name == "scavenger")
		initScavengerTags();
}

// Retail per-map team names (<mph> header), Red / Blue / Team N elsewhere
string DeathMatchServer::teamDisplayName(int team) const {
	return mpTeamName(m_world.mapName(), team);
}

int DeathMatchServer::teamFrags(int team) const {
	int out = 0;
	for(const auto &it : m_client_infos)
		if(clientTeam(it.first) == team)
			out += it.second.kills;
	return out;
}

string DeathMatchClient::teamName(int team) const { return mpTeamName(m_world.mapName(), team); }

int DeathMatchClient::teamFrags(int team) const {
	int out = 0;
	for(const auto &it : m_client_infos)
		if(clientTeam(it.first) == team)
			out += it.second.kills;
	return out;
}

// The only team with living PCs while at least two teams have squads, or -1
static int soleSurvivingTeam(const int *total_pcs, const int *alive_pcs, int team_count) {
	int teams_present = 0, teams_alive = 0, survivor = -1;
	for(int t = 0; t < team_count; t++) {
		if(total_pcs[t] > 0)
			teams_present++;
		if(alive_pcs[t] > 0) {
			teams_alive++;
			survivor = t;
		}
	}
	return teams_present >= 2 && teams_alive == 1 ? survivor : -1;
}

static int teamsAlive(const int *alive_pcs, int team_count) {
	int out = 0;
	for(int t = 0; t < team_count; t++)
		out += alive_pcs[t] > 0;
	return out;
}

void DeathMatchServer::setOptions(const MpServerOptions &options) {
	m_options = options;
	m_friendly_fire = m_options.friendly_fire > 0;
	m_lighting_hour = m_options.lightingHour(std::rand());
	// Default time of day keeps the map's own start hour (world+0x62f / +0x630; Lost Vault 3)
	if(const auto &lighting = m_world.retailLighting();
	   m_options.time_of_day == 0 && lighting.has_start_hour && lighting.start_hour >= 0)
		m_lighting_hour = lighting.start_hour;
	startClock();
	m_turn_timer = turnTimeLimit();
}

bool DeathMatchServer::friendlyFire() const {
	if(m_options.friendly_fire <= 0)
		return false;
	return m_options.friendly_fire >= 100 || std::rand() % 100 < m_options.friendly_fire;
}

double DeathMatchServer::turnTimeLimit() const {
	// net.turnTimeLimitOn is off by default: a turn then lasts until /endturn or AP run out
	return m_options.turn_time_limit > 0 ? double(m_options.turn_time_limit) : 0.0;
}

bool DeathMatchServer::checkLastSideStanding() {
	// Without respawning (retail default) the game ends when one squad / team is left
	if(m_options.respawning || m_mode_name == "skirmish" || m_match_elapsed < 3.0)
		return false;
	std::map<int, bool> side_alive; // side -> any PC alive or still to spawn
	for(const auto &cit : m_clients) {
		auto ci = m_client_infos.find(cit.first);
		if((ci != m_client_infos.end() && ci->second.is_spectator) || cit.second.pcs.empty())
			continue;
		int side = isTeamMode() ? clientTeamFaction(cit.first) : cit.first;
		bool &alive = side_alive[side];
		for(int i = 0; i < (int)cit.second.pcs.size(); i++) {
			const Actor *actor = m_world.refEntity<Actor>(cit.second.pcs[i].entityRef());
			if(actor ? (!actor->isDead() && !actor->isDying()) :
					   !m_dead_pcs.count({cit.first, i}))
				alive = true;
		}
	}
	if(side_alive.size() < 2)
		return false;
	int alive_count = 0, winner = -1;
	for(const auto &[side, alive] : side_alive)
		if(alive) {
			alive_count++;
			winner = side;
		}
	if(alive_count > 1)
		return false;
	m_match_over = true;
	if(alive_count == 0) {
		m_winner_text = "Draw!";
		m_winner_team = m_winner_client = -1;
	} else if(isTeamMode()) {
		m_winner_text = teamWinText(winner);
		m_winner_team = winner;
	} else {
		const GameClient *c = client(winner);
		m_winner_text =
			format("% Wins!", (c && !c->nick_name.empty()) ? c->nick_name : format("Player%", winner));
		m_winner_client = winner;
	}
	return true;
}

bool DeathMatchServer::hasRetailAssaultGoals() {
	if(!m_assault_goals_scanned) {
		m_assault_goals_scanned = true;
		for(int n = 0; n < m_world.entityCount(); n++) {
			const Trigger *trigger = m_world.refEntity<Trigger>(n);
			// Downtown / Robotica / Lost Vault: the "GoalSwitch" switch; Uphill Battle: the
			// "Goal" fuel tanks (converted as objective zones), all of which must go.
			if(trigger && ((trigger->classId() == TriggerClassId::switch_zone &&
							trigger->tag() == "GoalSwitch") ||
						   (trigger->classId() == TriggerClassId::objective_zone &&
							trigger->tag() == "Goal")))
				m_assault_goals.push_back(trigger->ref());
		}
		if(!m_assault_goals.empty()) {
			m_assault_attacker_team = 1; // retail team order: team_defenders, team_attackers
			printf("Assault: %d retail goal(s)\n", (int)m_assault_goals.size());
		}
	}
	return !m_assault_goals.empty();
}

bool DeathMatchServer::updateRetailAssault(double time_diff) {
	// An attacker must stand at the goal switch for 3 s to throw it
	bool attacker_at_goal = false;
	int thrower = -1;
	EntityRef goal_ref;
	for(const auto &cit : m_clients) {
		if(auto ci = m_client_infos.find(cit.first);
		   (ci != m_client_infos.end() && ci->second.is_spectator) ||
		   clientTeamFaction(cit.first) != m_assault_attacker_team)
			continue;
		for(const auto &pc : cit.second.pcs) {
			const Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
			if(!actor || actor->isDead() || actor->isDying())
				continue;
			for(EntityRef goal : m_assault_goals) {
				const Trigger *trigger = m_world.refEntity<Trigger>(goal);
				if(trigger && trigger->isActive() &&
				   areOverlapping(trigger->boundingBox(), actor->boundingBox())) {
					attacker_at_goal = true;
					thrower = cit.first;
					goal_ref = goal;
				}
			}
		}
	}
	m_assault_goal_progress = attacker_at_goal ? m_assault_goal_progress + time_diff : 0.0;
	if(m_assault_goal_progress < 3.0)
		return false;

	// Fuel-tank goals: the attacker blows this one up; the attackers win when none is left
	if(Trigger *goal = m_world.refEntity<Trigger>(goal_ref);
	   goal && goal->classId() == TriggerClassId::objective_zone) {
		goal->setActive(false);
		m_assault_goal_progress = 0.0;
		int left = 0;
		for(EntityRef other : m_assault_goals)
			if(const Trigger *t = m_world.refEntity<Trigger>(other); t && t->isActive())
				left++;
		const string line = format("A goal was destroyed (% left).", left);
		pushChatLine(m_chat_log, line);
		broadcastChatLine(line);
		if(left > 0)
			return false;
	}

	m_team_scores[m_assault_attacker_team]++;
	if(thrower >= 0) {
		m_client_infos[thrower].kills++;
		replicateClientInfo(thrower, -1);
	}
	m_match_over = true;
	m_winner_text = "Attackers Win!";
	m_winner_team = m_assault_attacker_team;
	m_rematch_timer = rematch_delay;
	const string line = "The attackers threw the goal switch!";
	pushChatLine(m_chat_log, line);
	broadcastChatLine(line);
	return true;
}

float DeathMatchServer::clientTurnAp(int client_id) const {
	// mp29: the squad's AP left (each soldier has its own, actor +0x289)
	if(!m_turn_based || client_id < 0)
		return 0.0f;
	// mp30: Individual mode: the active unit's AP (the selected unit's, 0x509bd0)
	if(m_tb_mode == 1 && client_id == m_active_turn_client)
		return m_active_turn_unit ? unitAP(m_active_turn_unit) : 0.0f;
	float sum = 0.0f;
	if(auto cit = m_clients.find(client_id); cit != m_clients.end())
		for(const auto &pc : cit->second.pcs)
			if(const Actor *a = m_world.refEntity<Actor>(pc.entityRef()); a && !a->isDead())
				sum += unitAP(pc.entityRef());
	return sum;
}

int DeathMatchServer::effectiveScoreLimit() const {
	if(m_score_limit > 0)
		return m_score_limit;
	return m_mode_name == "ctf" ? ctf_score_limit : dm_score_limit;
}

int DeathMatchServer::teamCount() const {
	if(!isTeamMode())
		return 0;
	if(m_mode_name == "ctf" || m_mode_name == "assault")
		return 2;
	return clamp(m_options.num_teams, 2, mp_max_teams);
}

void DeathMatchServer::countTeamActors(int total_pcs[mp_max_teams], int alive_pcs[mp_max_teams],
									   EntityRef exclude_ref) const {
	for(int t = 0; t < mp_max_teams; t++)
		total_pcs[t] = alive_pcs[t] = 0;
	for(const auto &cit : m_clients) {
		if(auto ci = m_client_infos.find(cit.first);
		   ci != m_client_infos.end() && ci->second.is_spectator)
			continue;
		int team = clientTeamFaction(cit.first);
		if(team < 0 || team >= mp_max_teams)
			continue;
		for(const auto &pc : cit.second.pcs) {
			total_pcs[team]++;
			EntityRef ref = pc.entityRef();
			if(exclude_ref && ref == exclude_ref)
				continue;
			const Actor *actor = m_world.refEntity<Actor>(ref);
			if(actor && !actor->isDead() && !actor->isDying())
				alive_pcs[team]++;
		}
	}
}

void DeathMatchServer::ensureSpawnZones() {
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(trigger && trigger->classId() == TriggerClassId::spawn_zone)
			return;
	}

	const int2 map_dims = m_world.tileMap().dimensions();
	vector<float3> spawn_positions;

	const NaviMap *navi = m_world.naviMap(2);
	if(!navi || navi->quadCount() == 0)
		navi = m_world.naviMap(1);

	if(navi && navi->quadCount() > 0) {
		vector<int> walkable;
		walkable.reserve(navi->quadCount());
		float min_x = 1e9f, min_z = 1e9f, max_x = -1e9f, max_z = -1e9f;
		for(int q = 0; q < navi->quadCount(); q++) {
			const NaviMap::Quad &quad = (*navi)[q];
			if(quad.is_disabled)
				continue;
			walkable.push_back(q);
			float2 c = float2(quad.rect.center());
			min_x = min(min_x, c.x);
			min_z = min(min_z, c.y);
			max_x = max(max_x, c.x);
			max_z = max(max_z, c.y);
		}

		if(!walkable.empty()) {
			const float2 targets[4] = {
				float2(min_x + (max_x - min_x) * 0.15f, min_z + (max_z - min_z) * 0.15f),
				float2(min_x + (max_x - min_x) * 0.85f, min_z + (max_z - min_z) * 0.85f),
				float2(min_x + (max_x - min_x) * 0.15f, min_z + (max_z - min_z) * 0.85f),
				float2(min_x + (max_x - min_x) * 0.85f, min_z + (max_z - min_z) * 0.15f),
			};

			for(int t = 0; t < 4; t++) {
				int best_q = -1;
				float best_dist_sq = 1e30f;
				for(int pass = 0; pass < 2 && best_q < 0; pass++) {
					for(int q : walkable) {
						const NaviMap::Quad &quad = (*navi)[q];
						float2 c = float2(quad.rect.center());
						if(pass == 0) {
							bool too_close = false;
							for(const float3 &prev : spawn_positions) {
								if(distanceSq(c, prev.xz()) < 64.0f) {
									too_close = true;
									break;
								}
							}
							if(too_close)
								continue;
						}
						float dsq = distanceSq(c, targets[t]);
						if(dsq < best_dist_sq) {
							best_dist_sq = dsq;
							best_q = q;
						}
					}
				}
				if(best_q >= 0) {
					const NaviMap::Quad &quad = (*navi)[best_q];
					float2 c = float2(quad.rect.center());
					spawn_positions.emplace_back(c.x, (float)quad.max_height, c.y);
				}
			}
		}
	}

	if(spawn_positions.size() < 2) {
		spawn_positions.clear();
		float x0 = max(4.0f, (float)map_dims.x * 0.2f);
		float x1 = max(x0 + 8.0f, (float)map_dims.x * 0.8f);
		float z0 = max(4.0f, (float)map_dims.y * 0.2f);
		float z1 = max(z0 + 8.0f, (float)map_dims.y * 0.8f);
		spawn_positions.emplace_back(x0, 0.0f, z0);
		spawn_positions.emplace_back(x1, 0.0f, z1);
		spawn_positions.emplace_back(x0, 0.0f, z1);
		spawn_positions.emplace_back(x1, 0.0f, z0);
	}

	const bool team_mode = isTeamMode();
	for(int i = 0; i < (int)spawn_positions.size(); i++) {
		const float3 &p = spawn_positions[i];
		float bx = clamp(p.x - 6.0f, 1.0f, max(1.0f, (float)map_dims.x - 13.0f));
		float bz = clamp(p.z - 6.0f, 1.0f, max(1.0f, (float)map_dims.y - 13.0f));
		float3 bmin(bx, p.y, bz);
		float3 bmax(min((float)map_dims.x - 1.0f, bx + 12.0f), p.y + 4.0f,
					min((float)map_dims.y - 1.0f, bz + 12.0f));
		PEntity ent(new Trigger(TriggerClassId::spawn_zone, FBox(bmin, bmax)));
		Trigger *trig = static_cast<Trigger *>(ent.get());
		trig->setFactionId(team_mode ? (i & 1) : 0);
		trig->setActive(true);
		m_world.addEntity(std::move(ent));
	}
}

void DeathMatchServer::initCtfFlags() {
	m_ctf_flags.clear();
	const int2 map_dims = m_world.tileMap().dimensions();
	float3 corner0(max(8.0f, (float)map_dims.x * 0.15f), 0.0f,
				   max(8.0f, (float)map_dims.y * 0.15f));
	float3 corner1(max(16.0f, (float)map_dims.x * 0.85f), 0.0f,
				   max(16.0f, (float)map_dims.y * 0.85f));

	float3 pos[2] = {corner0, corner1};
	bool found[2] = {false, false};

	for(int n = 0; n < m_world.entityCount(); n++) {
		const Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(!trigger || trigger->classId() != TriggerClassId::spawn_zone)
			continue;
		int fid = trigger->factionId();
		if((fid == 0 || fid == 1) && !found[fid]) {
			FBox box = trigger->boundingBox();
			pos[fid] = float3(box.center().x, box.min().y, box.center().z);
			found[fid] = true;
		}
	}

	if(distance(pos[0].xz(), pos[1].xz()) < 16.0f) {
		pos[1] = distance(pos[0].xz(), corner1.xz()) >= 16.0f ? corner1 : corner0;
	}

	m_ctf_flags.push_back(CtfFlag{0, pos[0], pos[0], -1, EntityRef(), true, 0.0});
	m_ctf_flags.push_back(CtfFlag{1, pos[1], pos[1], -1, EntityRef(), true, 0.0});
}

void DeathMatchServer::dropClientFlags(int client_id, const float3 *drop_pos,
									   EntityRef carrier_filter) {
	bool changed = false;
	for(auto &flag : m_ctf_flags) {
		if(flag.carrier_client == client_id &&
		   (!carrier_filter || flag.carrier_ref == carrier_filter)) {
			flag.carrier_client = -1;
			flag.carrier_ref = EntityRef();
			flag.at_home = false;
			flag.dropped_timer = ctf_flag_return_delay;
			if(drop_pos)
				flag.pos = *drop_pos;
			changed = true;
		}
	}
	if(changed)
		replicateMatchState(-1);
}

void DeathMatchServer::initScavengerTags() {
	m_scavenger_tags.clear();
	s_scavenger_scored_clients[this].clear();
	constexpr int kNumTags = 8;
	const int2 map_dims = m_world.tileMap().dimensions();

	const NaviMap *navi = m_world.naviMap(2);
	if(!navi || navi->quadCount() == 0)
		navi = m_world.naviMap(1);

	vector<float3> positions;
	if(navi && navi->quadCount() > 0) {
		vector<int> walkable;
		walkable.reserve(navi->quadCount());
		for(int q = 0; q < navi->quadCount(); q++) {
			if(!(*navi)[q].is_disabled)
				walkable.push_back(q);
		}
		if(!walkable.empty()) {
			int step = max(1, (int)walkable.size() / kNumTags);
			for(int i = 0; i < (int)walkable.size() && (int)positions.size() < kNumTags;
				i += step) {
				const NaviMap::Quad &quad = (*navi)[walkable[i]];
				float2 c = float2(quad.rect.center());
				bool too_close = false;
				for(const float3 &prev : positions) {
					if(distanceSq(c, prev.xz()) < 36.0f) {
						too_close = true;
						break;
					}
				}
				if(!too_close)
					positions.emplace_back(c.x, (float)quad.max_height, c.y);
			}
			// Fill any remaining slots without strict distance constraint
			for(int i = 0; i < (int)walkable.size() && (int)positions.size() < kNumTags; i++) {
				const NaviMap::Quad &quad = (*navi)[walkable[i]];
				float2 c = float2(quad.rect.center());
				positions.emplace_back(c.x, (float)quad.max_height, c.y);
			}
		}
	}

	if(positions.empty()) {
		float w = max(24.0f, (float)map_dims.x);
		float h = max(24.0f, (float)map_dims.y);
		for(int i = 0; i < kNumTags; i++) {
			float fx = 0.2f + 0.6f * float(i % 4) / 3.0f;
			float fz = 0.25f + 0.5f * float(i / 4);
			positions.emplace_back(w * fx, 0.0f, h * fz);
		}
	}

	for(int i = 0; i < (int)positions.size(); i++) {
		ScavengerTag tag;
		tag.id = i + 1;
		tag.pos = positions[i];
		tag.carrier_client = -1;
		tag.carrier_ref = EntityRef();
		tag.last_owner_client = -1;
		tag.collected = false;
		m_scavenger_tags.push_back(tag);
	}
}

void DeathMatchServer::dropClientScavengerTags(int client_id, const float3 *drop_pos,
											   EntityRef carrier_filter) {
	bool changed = false;
	for(auto &tag : m_scavenger_tags) {
		if(tag.carrier_client == client_id &&
		   (!carrier_filter || tag.carrier_ref == carrier_filter)) {
			tag.carrier_client = -1;
			tag.carrier_ref = EntityRef();
			tag.collected = false;
			if(drop_pos)
				tag.pos = *drop_pos;
			changed = true;
		}
	}
	if(changed)
		replicateMatchState(-1);
}

void DeathMatchServer::updateScavengerTags(double time_diff, bool &state_dirty) {
	if(m_mode_name != "scavenger" || m_match_over)
		return;
	if(m_scavenger_tags.empty()) {
		initScavengerTags();
		state_dirty = true;
	}

	for(auto &tag : m_scavenger_tags) {
		if(tag.carrier_client >= 0) {
			const Actor *carrier =
				tag.carrier_ref ? m_world.refEntity<Actor>(tag.carrier_ref) : nullptr;
			if(!carrier || carrier->isDead() ||
			   m_clients.find(tag.carrier_client) == m_clients.end()) {
				tag.carrier_client = -1;
				tag.carrier_ref = EntityRef();
				tag.collected = false;
				state_dirty = true;
			} else {
				tag.pos = carrier->pos();
			}
			continue;
		}

		// Uncarried pickup on the ground: check if any living PC collects it
		for(const auto &cit : m_clients) {
			int cid = cit.first;
			if(auto ci = m_client_infos.find(cid);
			   ci != m_client_infos.end() && ci->second.is_spectator)
				continue;
			bool picked_up = false;
			for(const auto &pc : cit.second.pcs) {
				const Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
				if(!actor || actor->isDead())
					continue;
				if(distance(actor->pos().xz(), tag.pos.xz()) <= 4.0f) {
					tag.carrier_client = cid;
					tag.carrier_ref = actor->ref();
					tag.pos = actor->pos();
					tag.collected = true;
					tag.last_owner_client = cid;
					auto &scored_clients = s_scavenger_scored_clients[this][tag.id];
					if(scored_clients.insert(cid).second) {
						m_client_infos[cid].kills += 1;
						replicateClientInfo(cid, -1);
						checkVictoryConditions();
					}
					if(!m_match_over && !m_scavenger_tags.empty()) {
						int held_count = 0;
						for(const auto &t : m_scavenger_tags) {
							if(t.carrier_client == cid)
								held_count++;
						}
						if(held_count >= (int)m_scavenger_tags.size()) {
							const GameClient *c = client(cid);
							string nick = (c && !c->nick_name.empty()) ? c->nick_name :
																		 format("Player%", cid);
							m_match_over = true;
							m_winner_text = format("% collected all tags!", nick);
							m_winner_client = cid;
							m_rematch_timer = rematch_delay;
							for(const auto &mc : m_clients) {
								for(const auto &mpc : mc.second.pcs) {
									if(Actor *mactor = m_world.refEntity<Actor>(mpc.entityRef())) {
										if(!mactor->isDead() && !mactor->isDying())
											mactor->setOrder(POrder(new IdleOrder()), true);
									}
								}
							}
							for(int n = 0; n < m_world.entityCount(); n++) {
								if(ThinkingEntity *ent = m_world.refEntity<ThinkingEntity>(n)) {
									if(ent->AI() && !ent->isDead() && !ent->isDying())
										ent->setOrder(POrder(new IdleOrder()), true);
								}
							}
							pushChatLine(m_chat_log, m_winner_text);
							broadcastChatLine(m_winner_text);
						}
					}
					state_dirty = true;
					picked_up = true;
					break;
				}
			}
			if(picked_up)
				break;
		}
	}
}

void DeathMatchServer::updateCtfFlags(double time_diff, bool &state_dirty) {
	if(m_mode_name != "ctf" || m_ctf_flags.size() < 2 || m_match_over)
		return;

	for(auto &flag : m_ctf_flags) {
		if(flag.carrier_client >= 0) {
			const Actor *carrier =
				flag.carrier_ref ? m_world.refEntity<Actor>(flag.carrier_ref) : nullptr;
			if(!carrier || carrier->isDead() ||
			   m_clients.find(flag.carrier_client) == m_clients.end()) {
				flag.carrier_client = -1;
				flag.carrier_ref = EntityRef();
				flag.at_home = false;
				flag.dropped_timer = ctf_flag_return_delay;
				state_dirty = true;
				continue;
			}
			flag.pos = carrier->pos();
			flag.at_home = false;
			flag.dropped_timer = 0.0;

			int carrier_team = clientTeamFaction(flag.carrier_client);
			if(carrier_team >= 0 && carrier_team < 2 && carrier_team != flag.team) {
				const CtfFlag &home_flag = m_ctf_flags[carrier_team];
				if(home_flag.at_home && distance(flag.pos.xz(), home_flag.home_pos.xz()) <= 8.0f) {
					m_team_scores[carrier_team] += 1;
					m_client_infos[flag.carrier_client].kills += 5;
					replicateClientInfo(flag.carrier_client, -1);

					flag.carrier_client = -1;
					flag.carrier_ref = EntityRef();
					flag.pos = flag.home_pos;
					flag.at_home = true;
					flag.dropped_timer = 0.0;
					state_dirty = true;
					checkVictoryConditions();
				}
			}
		} else {
			bool touched = false;
			for(const auto &cit : m_clients) {
				int cid = cit.first;
				int team = clientTeamFaction(cid);
				for(const auto &pc : cit.second.pcs) {
					const Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
					if(!actor || actor->isDead())
						continue;
					if(distance(actor->pos().xz(), flag.pos.xz()) <= 5.0f) {
						if(team != flag.team) {
							flag.carrier_client = cid;
							flag.carrier_ref = actor->ref();
							flag.at_home = false;
							flag.dropped_timer = 0.0;
							flag.pos = actor->pos();
							state_dirty = true;
							touched = true;
							break;
						} else if(!flag.at_home) {
							flag.pos = flag.home_pos;
							flag.at_home = true;
							flag.carrier_client = -1;
							flag.carrier_ref = EntityRef();
							flag.dropped_timer = 0.0;
							state_dirty = true;
							touched = true;
							break;
						}
					}
				}
				if(touched)
					break;
			}

			if(!touched && !flag.at_home) {
				if(flag.dropped_timer <= 0.0)
					flag.dropped_timer = ctf_flag_return_delay;
				flag.dropped_timer -= time_diff;
				if(flag.dropped_timer <= 0.0) {
					flag.pos = flag.home_pos;
					flag.at_home = true;
					flag.carrier_client = -1;
					flag.carrier_ref = EntityRef();
					flag.dropped_timer = 0.0;
					state_dirty = true;
				}
			}
		}
	}
}

void DeathMatchServer::checkVictoryConditions() {
	if(m_match_over)
		return;

	const int score_limit = effectiveScoreLimit();

	if(m_mode_name == "ctf") {
		if(m_team_scores[0] >= score_limit) {
			m_match_over = true;
			m_winner_text = teamWinText(0);
			m_winner_team = 0;
		} else if(m_team_scores[1] >= score_limit) {
			m_match_over = true;
			m_winner_text = teamWinText(1);
			m_winner_team = 1;
		}
	} else if(isTeamMode()) {
		for(int t = 0; t < teamCount(); t++)
			if(m_team_scores[t] >= score_limit) {
				m_match_over = true;
				m_winner_text = teamWinText(t);
				m_winner_team = t;
				break;
			}
	} else {
		for(const auto &it : m_client_infos) {
			if(it.second.kills >= score_limit) {
				const GameClient *c = client(it.first);
				string nick =
					(c && !c->nick_name.empty()) ? c->nick_name : format("Player%", it.first);
				m_match_over = true;
				m_winner_text = format("% Wins!", nick);
				m_winner_client = it.first;
				break;
			}
		}
	}

	if(!m_match_over)
		checkLastSideStanding();

	if(!m_match_over && m_match_time_limit > 0.0 && m_match_elapsed >= m_match_time_limit) {
		m_match_elapsed = m_match_time_limit;
		m_match_over = true;
		if(m_mode_name == "assault" && hasRetailAssaultGoals()) {
			m_winner_text = "Defenders Win!"; // the goal held until time ran out
			m_winner_team = 1 - m_assault_attacker_team;
			// retail5 R5.6 (r5_mpA_end2): the Defenders score 1 for holding to the time limit
			m_team_scores[m_winner_team] += 1;
		} else if(isTeamMode()) {
			int best = 0;
			bool tied = false;
			for(int t = 1; t < teamCount(); t++) {
				if(m_team_scores[t] > m_team_scores[best]) {
					best = t;
					tied = false;
				} else if(m_team_scores[t] == m_team_scores[best]) {
					tied = true;
				}
			}
			m_winner_text = tied ? string("Draw!") : teamWinText(best);
			m_winner_team = tied ? -1 : best;
		} else {
			int best_kills = -1;
			int best_client = -1;
			bool tied = false;
			for(const auto &it : m_client_infos) {
				if(it.second.kills > best_kills) {
					best_kills = it.second.kills;
					best_client = it.first;
					tied = false;
				} else if(it.second.kills == best_kills) {
					tied = true;
				}
			}
			if(best_client < 0 || tied) {
				m_winner_text = "Draw!";
				m_winner_client = -1;
			} else {
				const GameClient *c = client(best_client);
				string nick =
					(c && !c->nick_name.empty()) ? c->nick_name : format("Player%", best_client);
				m_winner_text = format("% Wins!", nick);
				m_winner_client = best_client;
			}
		}
	}

	if(m_match_over) {
		m_rematch_timer = rematch_delay;
		for(const auto &cit : m_clients) {
			for(const auto &pc : cit.second.pcs) {
				if(Actor *actor = m_world.refEntity<Actor>(pc.entityRef())) {
					if(!actor->isDead() && !actor->isDying())
						actor->setOrder(POrder(new IdleOrder()), true);
				}
			}
		}
		for(int n = 0; n < m_world.entityCount(); n++) {
			if(ThinkingEntity *ent = m_world.refEntity<ThinkingEntity>(n)) {
				if(ent->AI() && !ent->isDead() && !ent->isDying())
					ent->setOrder(POrder(new IdleOrder()), true);
			}
		}
	}
}

void DeathMatchServer::startClock() {
	// Each game starts its map at the game's hour (0x4f2c10); the colours are set at once
	m_clock.start(m_lighting_hour);
	m_world.setRetailClock(m_clock.clock_ms);
	m_world.resetRetailLight();
}

void DeathMatchServer::tickClock(double time_diff) {
	// World tick (0x4fc10b): real time only; TB adds per turn pass (advanceTurn). The 120-frame
	// light fade (0x4f24e0) runs as in SP.
	if(!m_turn_based)
		m_clock.realTime(time_diff);
	m_world.setRetailClock(m_clock.clock_ms);
	m_world.updateRetailLight(m_clock.clock_ms, time_diff);
}

void DeathMatchServer::resetMatch() {
	startClock();
	m_dead_pcs.clear();
	m_pc_xp.clear(); // a new game: MP XP does not carry over (retail quirk)
	m_kill_xp_pool.clear();
	m_mp_traps.clear();
	for(auto &st : m_pc_state)
		st.second.live.reset(); // a new game: no chems running (blk1)
	for(int &score : m_team_scores)
		score = 0;
	m_match_elapsed = 0.0;
	m_match_over = false;
	m_skirmish_round_started = false;
	m_skirmish_round_awarded = false;
	m_skirmish_round_reset_pending = false;
	m_assault_attacker_team = m_mode_name == "assault" && hasRetailAssaultGoals() ? 1 : 0;
	m_assault_goal_progress = 0.0;
	m_assault_halftime_swapped = false;
	m_assault_capture_progress.clear();
	m_rematch_timer = 0.0;
	m_active_turn_client = -1;
	m_active_turn_unit = EntityRef();
	m_tb_groups.clear();
	m_tb_group_idx = -1;
	m_turn_timer = turnTimeLimit();
	m_ctb_ap.clear();
	m_sentry.clear();
	m_commanded.clear();
	m_winner_text.clear();
	m_winner_team = m_winner_client = -1;

	m_objective_cooldowns.clear();
	s_scavenger_scored_clients.erase(this);
	m_vehicle_drivers.clear();
	m_vehicle_driver_last_hp.clear();
	m_vehicle_ram_cooldowns.clear();
	m_vehicle_reboard_cooldowns.clear();
	m_vehicle_sync_timers.clear();
	m_vehicle_last_pos.clear();

	for(auto &it : m_client_infos) {
		it.second.kills = 0;
		it.second.self_kills = 0;
		it.second.deaths = 0;
		it.second.is_respawning = false;
		it.second.next_respawn_time = m_options.respawn_delay;
		it.second.in_vehicle = false;
		it.second.vehicle_type.clear();
		it.second.vehicle_angle = 0.0f;
		it.second.vehicle_hp = 0;
		it.second.vehicle_seat = 0;
		it.second.vehicle_id = 0;
		it.second.vehicle_cannon_cooldown = 0.0f;
		it.second.is_ready = false;
		it.second.is_waiting = false; // back from the lobby (time out) for the new game
		m_client_join_time[it.first] = m_server_clock; // RECRUITS starts again
	}

	for(auto &cit : m_clients) {
		int client_id = cit.first;
		if(m_client_infos[client_id].is_spectator)
			continue;
		int team_faction = clientTeamFaction(client_id);
		auto &pcs = cit.second.pcs;
		bool all_spawned = true;
		bool any_spawned = false;
		for(int i = 0; i < (int)pcs.size(); i++) {
			EntityRef spawn_zone = findSpawnZone(team_faction);
			if(!spawn_zone)
				spawn_zone = findSpawnZone(0);
			const ActorInventory inv = pcInventory(PCIndex(client_id, i), pcs[i]);
			if(respawnPC(PCIndex(client_id, i), spawn_zone, inv)) {
				applySoldierDef(PCIndex(client_id, i));
				if(Actor *spawned = m_world.refEntity<Actor>(pcs[i].entityRef()))
					spawned->setFactionId(team_faction);
				any_spawned = true;
			} else {
				all_spawned = false;
			}
		}
		if(any_spawned)
			replicateClient(client_id);
		if(!all_spawned && !pcs.empty()) {
			auto &info = m_client_infos[client_id];
			info.is_respawning = true;
			info.next_respawn_time = 0.25;
		}
	}

	for(auto &it : m_client_infos)
		replicateClientInfo(it.first, -1);

	if(m_mode_name == "ctf") {
		if(m_ctf_flags.empty()) {
			initCtfFlags();
		} else {
			for(auto &flag : m_ctf_flags) {
				flag.pos = flag.home_pos;
				flag.carrier_client = -1;
				flag.carrier_ref = EntityRef();
				flag.at_home = true;
				flag.dropped_timer = 0.0;
			}
		}
	}

	if(m_mode_name == "scavenger")
		initScavengerTags();

	const string line = "New match started!";
	pushChatLine(m_chat_log, line);
	broadcastChatLine(line);
}

void DeathMatchServer::resetSkirmishRound() {
	m_dead_pcs.clear();
	m_skirmish_round_started = false;
	m_vehicle_drivers.clear();
	m_vehicle_driver_last_hp.clear();
	m_vehicle_ram_cooldowns.clear();
	m_vehicle_reboard_cooldowns.clear();
	m_vehicle_sync_timers.clear();
	m_vehicle_last_pos.clear();

	for(auto &it : m_client_infos) {
		it.second.is_respawning = false;
		it.second.next_respawn_time = m_options.respawn_delay;
		it.second.in_vehicle = false;
		it.second.vehicle_type.clear();
		it.second.vehicle_angle = 0.0f;
		it.second.vehicle_hp = 0;
		it.second.vehicle_seat = 0;
		it.second.vehicle_id = 0;
		it.second.vehicle_cannon_cooldown = 0.0f;
		it.second.is_ready = false;
	}

	for(auto &cit : m_clients) {
		int client_id = cit.first;
		if(m_client_infos[client_id].is_spectator)
			continue;
		int team_faction = clientTeamFaction(client_id);
		auto &pcs = cit.second.pcs;
		bool all_spawned = true;
		bool any_spawned = false;
		for(int i = 0; i < (int)pcs.size(); i++) {
			EntityRef spawn_zone = findSpawnZone(team_faction);
			if(!spawn_zone)
				spawn_zone = findSpawnZone(0);
			const ActorInventory inv = pcInventory(PCIndex(client_id, i), pcs[i]);
			if(respawnPC(PCIndex(client_id, i), spawn_zone, inv)) {
				applySoldierDef(PCIndex(client_id, i));
				if(Actor *spawned = m_world.refEntity<Actor>(pcs[i].entityRef()))
					spawned->setFactionId(team_faction);
				any_spawned = true;
			} else {
				all_spawned = false;
			}
		}
		if(any_spawned)
			replicateClient(client_id);
		if(!all_spawned && !pcs.empty()) {
			auto &info = m_client_infos[client_id];
			info.is_respawning = true;
			info.next_respawn_time = 0.25;
		}
	}

	for(auto &it : m_client_infos)
		replicateClientInfo(it.first, -1);
}

void DeathMatchServer::replicateMatchState(int target_id) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	encodeInt(temp, kServerMsgMatchState);
	bool team_mode = isTeamMode();
	temp.pack(team_mode, m_match_time_limit, m_match_elapsed, m_team_scores[0], m_team_scores[1],
			  m_match_over, m_rematch_timer);
	temp << m_winner_text;
	temp.pack(m_winner_team, m_winner_client);
	encodeInt(temp, (int)m_ctf_flags.size());
	for(const auto &f : m_ctf_flags)
		temp.pack(f.team, f.home_pos, f.pos, f.carrier_client, f.at_home, f.dropped_timer);
	temp.pack(m_turn_based, m_active_turn_client, m_turn_timer, m_point_budget);
	float active_ap = clientTurnAp(m_active_turn_client);
	temp.pack(active_ap);
	encodeInt(temp, (int)m_scavenger_tags.size());
	for(const auto &tag : m_scavenger_tags)
		temp.pack(tag.id, tag.pos, tag.carrier_client, tag.last_owner_client, tag.collected);
	m_options.save(temp);
	temp.pack(m_lighting_hour, m_all_games_played);
	encodeInt(temp, teamCount());
	for(int t = 2; t < mp_max_teams; t++)
		encodeInt(temp, m_team_scores[t]);
	temp.pack(m_hosted, m_lobby);
	temp.pack(m_clock.clock_ms);
	temp.pack(m_gate.released, m_gate.started); // mp14: 0xcc / 0xce
	temp.pack(m_tb_mode);						 // mp30: Individual / Squad
	m_active_turn_unit.save(temp);
	m_world.sendMessage(temp.data(), target_id);
}

void DeathMatchServer::sendSystemMessage(int target_id, const string &line) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	encodeInt(temp, kServerMsgChat);
	temp << line;
	m_world.sendMessage(temp.data(), target_id);
}

int DeathMatchServer::estimateClassCost(int class_id) {
	if(!CharacterClass::isValidId(class_id))
		return 1000;
	const CharacterClass &cls = CharacterClass::get(class_id);
	return 1000 + max(0, cls.tier()) * 1000;
}

bool DeathMatchServer::hasLivingPC(int client_id) const {
	auto ci = m_client_infos.find(client_id);
	if(ci != m_client_infos.end() && ci->second.is_spectator)
		return false;
	auto it = m_clients.find(client_id);
	if(it == m_clients.end())
		return false;
	for(const auto &pc : it->second.pcs) {
		const Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
		if(actor && !actor->isDead() && !actor->isDying())
			return true;
	}
	return false;
}

// --- mp30: retail turn groups (Individual and Squad turn-based multiplayer) ------------------
// 0x506b30 starts TB: world+0x427 = 1 when game.turnBasedMulti (world+0x791) is 1 (Individual),
// else 2 (Squad). It walks the squads (world+0x733, squad order) and builds one group (0x18
// bytes: units vector, key +0x10, start time +0x14) per squad in Squad mode (0x509480) or one
// per unit in Individual mode (0x509700). 0x510a90 sorts them by the key, highest first (a
// stable insertion sort below 17 groups; 0x5106a0 introsort above). The key (0x50b160) is the
// mean over the group's units of current PE (stats block 0x57c +0xd) x AP / max AP (0x5a4).
// 0x509bd0 starts a group: per unit overwatch off (0x808), leftover-AP AC cleared (0x810),
// turn left (+0xfe7 = 1, 0x800), and the selection restored (+0xb2 0x40 from +0x167; with no
// unit selected the first one is), the timer starts (+0x14 = now), the squad's held kill XP
// is paid (0x4e0640) and the owner hears yourTurn.wav (HUD 0x54). AP are not refilled there:
// when the last group is done (0x5072c0 / 0x507610) every unit gets its AP back (0x50ae90 ->
// 0x5a8(1)), the keys are taken again and the groups re-sorted (0x510310, same order rule),
// and the first group starts. Every group change adds 7 s / groups to the clock.

bool DeathMatchServer::unitLiving(EntityRef ref) const {
	const Actor *a = m_world.refEntity<Actor>(ref);
	return a && !a->isDead() && !a->isDying();
}

float DeathMatchServer::turnGroupKey(const TurnGroup &group) const {
	float sum = 0.0f;
	int count = 0;
	for(EntityRef ref : group.units) {
		const Actor *a = m_world.refEntity<Actor>(ref);
		if(!a)
			continue;
		const SoldierRPG *sheet = a->combatSheet();
		int pe = sheet ? sheet->per : 5;
		sum += retailTurnGroupUnitKey(pe, unitAP(ref), ctbMaxAP(*a));
		count++;
	}
	return count ? sum / float(count) : 0.0f;
}

bool DeathMatchServer::turnGroupHasTurn(const TurnGroup &group) const {
	// 0x50abd0: a unit of the group the player controls (0x480) with its turn left (0x804)
	for(EntityRef ref : group.units) {
		if(!unitLiving(ref) || findPC(ref).client_id != group.client_id)
			continue;
		auto it = m_sentry.find(ref);
		if(it == m_sentry.end() || !it->second.turn_done)
			return true;
	}
	return false;
}

void DeathMatchServer::rebuildTurnGroups() {
	// Squads in order (FreeFT: client id order, each squad's soldiers in its order). The
	// previous order is kept for the re-sort (0x510310 sorts the last round's vector); soldiers
	// and squads who joined since come last, the dead are dropped.
	auto eligible = [&](int cid) {
		auto ci = m_client_infos.find(cid);
		return (ci == m_client_infos.end() || !ci->second.is_spectator) && hasLivingPC(cid);
	};
	vector<TurnGroup> groups;
	std::set<EntityRef> seen_units;
	std::set<int> seen_clients;
	for(auto &g : m_tb_groups) {
		if(!eligible(g.client_id))
			continue;
		if(m_tb_mode == 1) {
			if(g.units.empty() || !unitLiving(g.units[0]) || findPC(g.units[0]).client_id != g.client_id)
				continue;
			seen_units.insert(g.units[0]);
			groups.push_back(g);
		} else if(seen_clients.insert(g.client_id).second) {
			groups.push_back(g);
		}
	}
	for(const auto &cit : m_clients) {
		int cid = cit.first;
		if(!eligible(cid))
			continue;
		if(m_tb_mode == 1) {
			for(const auto &pc : cit.second.pcs)
				if(unitLiving(pc.entityRef()) && !seen_units.count(pc.entityRef()))
					groups.push_back(TurnGroup{cid, {pc.entityRef()}, 0.0f});
		} else if(!seen_clients.count(cid)) {
			groups.push_back(TurnGroup{cid, {}, 0.0f});
		}
	}
	for(auto &g : groups) {
		if(m_tb_mode != 1) { // 0x509480: the squad's units
			g.units.clear();
			if(auto cit = m_clients.find(g.client_id); cit != m_clients.end())
				for(const auto &pc : cit->second.pcs)
					if(unitLiving(pc.entityRef()))
						g.units.push_back(pc.entityRef());
		}
		g.key = turnGroupKey(g);
	}
	vector<float> keys;
	for(auto &g : groups)
		keys.push_back(g.key);
	std::vector<int> order = retailTurnGroupOrder(keys.data(), (int)keys.size());
	m_tb_groups.clear();
	for(int i : order)
		m_tb_groups.push_back(std::move(groups[i]));
}

void DeathMatchServer::startTurnGroup(int idx) {
	m_tb_group_idx = idx;
	const TurnGroup &g = m_tb_groups[idx];
	m_active_turn_client = g.client_id;
	m_active_turn_unit = m_tb_mode == 1 && !g.units.empty() ? g.units[0] : EntityRef();
	m_turn_timer = turnTimeLimit();
	for(EntityRef ref : g.units) {
		auto &sentry = m_sentry[ref];
		sentry.armed = false;	   // 0x808(0)
		sentry.turn_done = false; // 0x800(1)
		if(Actor *a = m_world.refEntity<Actor>(ref))
			a->setBonusAC(0); // 0x810: +0x95d = 0
	}
	// 0x509bd0 -> 0x50a10d: in MP the group's squad gets its held kill XP
	flushKillXPPool(m_active_turn_client);
}

void DeathMatchServer::passTurnGroups() {
	// 0x5072c0 / 0x507610: the next group with a unit that has its turn; past the last one
	// every unit gets its AP back (0x50ae90 -> 0x5a8(1)), the groups are re-keyed and re-sorted
	// (0x510310) and the first starts
	bool started = false;
	while(m_tb_group_idx + 1 < (int)m_tb_groups.size()) {
		startTurnGroup(m_tb_group_idx + 1);
		if(turnGroupHasTurn(m_tb_groups[m_tb_group_idx])) {
			started = true;
			break;
		}
	}
	if(!started) {
		for(const auto &g : m_tb_groups)
			for(EntityRef ref : g.units)
				if(const Actor *a = m_world.refEntity<Actor>(ref); a && !a->isDead())
					unitAPSlot(*a) = ctbMaxAP(*a);
		// FreeFT squads who joined or respawned since get their full AP at the round's end too
		for(const auto &cit : m_clients)
			for(const auto &pc : cit.second.pcs)
				if(const Actor *a = m_world.refEntity<Actor>(pc.entityRef()); a && !a->isDead())
					unitAPSlot(*a) = ctbMaxAP(*a);
		rebuildTurnGroups();
		if(m_tb_groups.empty()) {
			m_tb_group_idx = -1;
			m_active_turn_client = -1;
			m_active_turn_unit = EntityRef();
			m_turn_timer = turnTimeLimit();
			return;
		}
		startTurnGroup(0);
	}
	// 0x5074ee / 0x507820: the clock gets 7 s / groups on every group change
	m_clock.turnPass((int)m_tb_groups.size());
	m_world.setRetailClock(m_clock.clock_ms);

	const GameClient *c = client(m_active_turn_client);
	string nick =
		(c && !c->nick_name.empty()) ? c->nick_name : format("Player%", m_active_turn_client);
	if(m_tb_mode == 1 && m_active_turn_unit) {
		PCIndex idx = findPC(m_active_turn_unit);
		if(const PlayableCharacter *p = isValidIndex(idx) ? pc(idx) : nullptr)
			nick = format("%'s %", nick, p->character().name());
	}
	string line =
		turnTimeLimit() > 0.0 ?
			format("[TURN] %'s turn (%s) - type /endturn to finish.", nick, (int)turnTimeLimit()) :
			format("[TURN] %'s turn - type /endturn to finish.", nick);
	pushChatLine(m_chat_log, line);
	broadcastChatLine(line);
	replicateMatchState(-1);
}

void DeathMatchServer::advanceTurn() {
	if(!m_turn_based)
		return;
	if(m_tb_group_idx < 0 || m_tb_group_idx >= (int)m_tb_groups.size()) {
		// 0x506b30: TB starts; the groups are built from full AP (the units start the game
		// with them) and the first group starts
		rebuildTurnGroups();
		m_tb_group_idx = -1;
		if(m_tb_groups.empty()) {
			m_active_turn_client = -1;
			m_active_turn_unit = EntityRef();
			m_turn_timer = turnTimeLimit();
			return;
		}
		passTurnGroups();
		return;
	}
	// 0x507610 -> 0x50a9f0(0): every unit of the group: its orders dropped (0x660 / 0x290), its
	// turn over (0x800(0)) and its leftover AP as AC (0x814: +0x95d = AP, truncated)
	for(EntityRef ref : m_tb_groups[m_tb_group_idx].units) {
		Actor *actor = m_world.refEntity<Actor>(ref);
		if(!actor || actor->isDead() || actor->isDying())
			continue;
		actor->setOrder(POrder(new IdleOrder()), true);
		auto &sentry = m_sentry[ref];
		if(!sentry.turn_done)
			actor->setBonusAC(retailLeftoverApAC(unitAP(ref)));
		sentry.turn_done = true;
	}
	passTurnGroups();
}

void DeathMatchServer::broadcastChatLine(const string &line) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	encodeInt(temp, kServerMsgChat);
	temp << line;
	m_world.sendMessage(temp.data(), -1);
}

void DeathMatchServer::relaySay(int client_id, EntityRef speaker, const string &text_in) {
	string text = text_in.size() > 256 ? text_in.substr(0, 256) : text_in;
	const GameClient *c = client_id >= 0 ? client(client_id) : nullptr;
	string nick = client_id < 0 ? string("Server") :
				  (c && !c->nick_name.empty()) ? c->nick_name : format("Player%", client_id);
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	encodeInt(temp, kServerMsgSay);
	encodeInt(temp, client_id);
	temp << nick;
	speaker.save(temp);
	temp << text;
	m_world.sendMessage(temp.data(), -1);
	// The server's own view (a listen server): as a client would show it
	if(m_world.refEntity<Actor>(speaker)) {
		if(m_say_events.size() < 64) // a dedicated server never drains them
			m_say_events.push_back({client_id, speaker, text});
	} else
		pushChatLine(m_chat_log, format("%: %", nick, text));
}

void DeathMatchServer::sendSay(EntityRef speaker, const string &text) {
	if(!text.empty())
		relaySay(-1, speaker, text);
}

void DeathMatchServer::sendTeamChatLine(int team, const string &line) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	encodeInt(temp, kServerMsgChat);
	temp << line;
	for(const auto &it : m_clients) {
		if(clientTeamFaction(it.first) == team)
			m_world.sendMessage(temp.data(), it.first);
	}
}

string DeathMatchServer::changePassword(const string &command) {
	// Retail CHANGE PASSWORD dialog (multiplayerPCTitle / multiplayerPCNew): "/password <new>",
	// an empty password opens the server
	string pass = command.size() > 10 ? command.substr(10) : string();
	while(!pass.empty() && pass.back() == ' ')
		pass.pop_back();
	if(pass.size() > 32)
		pass.resize(32);
	if(!m_password_callback)
		return "[Server]: Password can't be changed on this server.";
	m_password_callback(pass);
	m_setup.password = pass;
	replicateGameSetup(-1);
	return pass.empty() ? string("[Server]: Password removed.") :
						  format("[Server]: New password: %", pass);
}

void DeathMatchServer::setGameSetup(const MpGameSetup &setup, bool hosted) {
	m_setup = setup;
	m_setup.map_name = m_world.mapName();
	m_hosted = hosted;
	m_lobby = hosted; // a hosted server starts in game_setup
}

bool DeathMatchServer::isClientWaiting(int client_id) const {
	auto it = m_client_infos.find(client_id);
	return it != m_client_infos.end() && it->second.is_waiting;
}

void DeathMatchServer::replicateGameSetup(int target_id) {
	auto send = [&](int target, bool with_password) {
		MpGameSetup copy = m_setup;
		if(!with_password)
			copy.password.clear();
		auto temp = memorySaver();
		temp << MessageId::update_client_info;
		encodeInt(temp, kServerMsgGameSetup);
		copy.save(temp);
		m_world.sendMessage(temp.data(), target);
	};
	// The password goes only to the host (CreateServer box), not to the other players
	for(const auto &it : m_clients)
		if(target_id == -1 || it.first == target_id)
			send(it.first, m_is_admin_callback && m_is_admin_callback(it.first));
}

void DeathMatchServer::receiveGameSetup(int client_id, MemoryStream &sr) {
	MpGameSetup setup;
	setup.load(sr);
	if(!m_hosted || !m_is_admin_callback || !m_is_admin_callback(client_id)) {
		sendSystemMessage(client_id, "Only the server host can change the game setup.");
		return;
	}
	// Retail: Mission ... and Options ... are game_setup buttons, i.e. between games
	if(!m_lobby) {
		sendSystemMessage(client_id, "The game setup can only be changed between games.");
		replicateGameSetup(client_id);
		return;
	}
	if(setup.map_name.empty() ||
	   (setup.map_name != m_world.mapName() && !findMpMap(setup.map_name)))
		setup.map_name = m_setup.map_name;
	m_setup = setup;
	if(m_password_callback)
		m_password_callback(m_setup.password);
	if(m_setup_callback)
		m_setup_callback(m_setup);
	replicateGameSetup(-1);
}

void DeathMatchServer::startGame(int requester) {
	if(!m_hosted || !m_start_callback) {
		resetMatch();
		replicateMatchState(-1);
		return;
	}
	if(!m_lobby) {
		if(requester >= 0)
			sendSystemMessage(requester, "The game is already in progress.");
		return;
	}
	// Retail Start Game (0x484925): every other player must be Ready (net_playersReady)
	for(const auto &it : m_clients) {
		if(it.first == requester ||
		   (requester < 0 && m_is_admin_callback && m_is_admin_callback(it.first)))
			continue;
		auto ci = m_client_infos.find(it.first);
		if(ci != m_client_infos.end() && (ci->second.is_spectator || ci->second.is_ready))
			continue;
		string msg = locale::get("net_playersReady", "Not all players were ready");
		if(requester >= 0)
			sendSystemMessage(requester, msg);
		else
			pushChatLine(m_chat_log, msg);
		return;
	}
	m_start_callback();
}

void DeathMatchServer::enterLobby() {
	m_lobby = true;
	for(auto &it : m_client_infos) {
		it.second.is_waiting = false;
		it.second.is_ready = false;
		// r5_mpA_after: back in the lobby the host's Team is Auto-Select again (the other
		// players keep their pick)
		if(m_is_admin_callback && m_is_admin_callback(it.first)) {
			m_team_overrides.erase(it.first);
			it.second.team_id = clientTeamFaction(it.first);
		}
	}
	for(const auto &it : m_client_infos)
		replicateClientInfo(it.first, -1);
	replicateMatchState(-1);
}

DeathMatchServer::Carry DeathMatchServer::exportCarry() const {
	Carry out;
	for(const auto &it : m_clients) {
		GameClient gc = it.second;
		for(auto &pc : gc.pcs)
			pc.setEntityRef(EntityRef());
		out.clients[it.first] = std::move(gc);
	}
	out.soldier_defs = m_soldier_defs;
	out.team_overrides = m_team_overrides;
	for(const auto &it : m_client_infos)
		if(it.second.is_spectator)
			out.spectators.insert(it.first);
	out.chat_log = m_chat_log;
	out.games_played = m_games_played;
	return out;
}

void DeathMatchServer::importCarry(Carry carry) {
	m_carry = std::move(carry);
	m_chat_log = m_carry.chat_log;
	m_games_played = m_carry.games_played;
	m_lobby = false; // Start Game: this mission load is the next game
	// Start Game (0x63f0b0) puts every Ready player in the game (record+5); they are held
	// until each has picked a squad
	std::set<int> players;
	for(const auto &it : m_carry.clients)
		if(!m_carry.spectators.count(it.first))
			players.insert(it.first);
	armStartGate(players);
}

void DeathMatchServer::armStartGate(const std::set<int> &players) {
	m_start_gate = players;
	m_gate = {};
	m_gate.released = m_gate.started = players.empty();
	m_gate_armed_time = m_server_clock;
}

void DeathMatchServer::updateStartGate() {
	if(m_gate.started)
		return;
	// A player who left before the start is dropped (0x63da00); after a mission reload the
	// carried players reconnect one by one, so a missing one is waited for a while
	constexpr double reconnect_wait = 30.0;
	for(auto it = m_start_gate.begin(); it != m_start_gate.end();) {
		auto ci = m_client_infos.find(*it);
		bool present = m_clients.count(*it) > 0;
		bool pending = !present && m_carry.clients.count(*it) &&
					   m_server_clock - m_gate_armed_time < reconnect_wait;
		if((!present && !pending) || (present && ci != m_client_infos.end() && ci->second.is_spectator))
			it = m_start_gate.erase(it);
		else
			++it;
	}
	vector<MpGatePlayer> players;
	for(int cid : m_start_gate) {
		MpGatePlayer p;
		if(auto cit = m_clients.find(cid); cit != m_clients.end()) {
			const auto &pcs = cit->second.pcs;
			p.has_squad = !pcs.empty();
			p.spawned = p.has_squad;
			for(const auto &pc : pcs)
				if(!m_world.refEntity<Actor>(pc.entityRef()))
					p.spawned = false;
			auto ci = m_client_infos.find(cid);
			p.in_lobby = ci != m_client_infos.end() && ci->second.is_waiting;
		}
		players.push_back(p);
	}
	MpStartGate prev = m_gate;
	m_gate = mpStartGateStep(m_gate, players);
	if(m_gate.released && !prev.released) {
		// 0xcc to everyone: the held squads spawn now, together
		for(int cid : m_start_gate) {
			auto &info = m_client_infos[cid];
			if(info.is_waiting || info.is_spectator)
				continue;
			info.is_respawning = true;
			info.next_respawn_time = 0.0;
		}
	}
	if(m_gate.released != prev.released || m_gate.started != prev.started)
		replicateMatchState(-1);
}

string DeathMatchServer::teamWinText(int team) const {
	string name = teamDisplayName(team);
	// "Red Team Wins!", "Team 3 Wins!", "Defenders Win!"
	if(name == "Red" || name == "Blue")
		return format("% Team Wins!", name);
	if(name.ends_with("s"))
		return format("% Win!", name);
	return format("% Wins!", name);
}

void DeathMatchServer::sendChatMessage(const string &msg) {
	if(msg.empty())
		return;
	string trimmed = msg.size() > 256 ? msg.substr(0, 256) : msg;
	if(trimmed.compare(0, 6, "/kick ") == 0 || trimmed.compare(0, 5, "/ban ") == 0) {
		bool is_ban = trimmed.compare(0, 5, "/ban ") == 0;
		string rest = trimmed.substr(is_ban ? 5 : 6);
		size_t pos = 0;
		while(pos < rest.size() && rest[pos] == ' ')
			pos++;
		size_t end_id = pos;
		while(end_id < rest.size() && rest[end_id] != ' ')
			end_id++;
		string id_str = rest.substr(pos, end_id - pos);
		string reason = end_id < rest.size() ? rest.substr(end_id + 1) : string();
		bool numeric = !id_str.empty();
		for(char c : id_str)
			if(c < '0' || c > '9')
				numeric = false;
		if(!numeric) {
			pushChatLine(m_chat_log, format("Usage: /% <client_id> [reason]", is_ban ? "ban" : "kick"));
			return;
		}
		int target_id = atoi(id_str.c_str());
		if(m_admin_callback && m_admin_callback(target_id, is_ban, reason)) {
			string line = format("[Server]: % client #%.", is_ban ? "Banned" : "Kicked", target_id);
			pushChatLine(m_chat_log, line);
			broadcastChatLine(line);
		} else {
			pushChatLine(m_chat_log, format("[Server]: Client #% not found.", target_id));
		}
		return;
	}
	if(trimmed.compare(0, 7, "/unban ") == 0) {
		string ip = trimmed.substr(7);
		while(!ip.empty() && ip.front() == ' ')
			ip.erase(ip.begin());
		while(!ip.empty() && ip.back() == ' ')
			ip.pop_back();
		if(ip.empty()) {
			pushChatLine(m_chat_log, "Usage: /unban <ip>");
			return;
		}
		if(m_unban_callback && m_unban_callback(ip)) {
			string line = format("[Server]: Unbanned IP %.", ip);
			pushChatLine(m_chat_log, line);
			broadcastChatLine(line);
		} else {
			pushChatLine(m_chat_log, format("[Server]: IP '%' is not banned.", ip));
		}
		return;
	}
	if(trimmed.compare(0, 9, "/password") == 0) {
		pushChatLine(m_chat_log, changePassword(trimmed));
		return;
	}
	if(trimmed == "/start") {
		startGame(-1);
		return;
	}
	if(trimmed == "/ready") {
		int host_cid = -1;
		if(m_clients.find(0) != m_clients.end())
			host_cid = 0;
		else if(!m_clients.empty())
			host_cid = m_clients.begin()->first;
		if(host_cid < 0) {
			pushChatLine(m_chat_log, "No players connected yet.");
			return;
		}
		ClientInfo &hinfo = m_client_infos[host_cid];
		hinfo.is_ready = !hinfo.is_ready;
		int ready_count = 0, total_count = 0;
		for(const auto &cit : m_clients) {
			auto ci = m_client_infos.find(cit.first);
			if(ci != m_client_infos.end() && ci->second.is_spectator)
				continue;
			total_count++;
			if(ci != m_client_infos.end() && ci->second.is_ready)
				ready_count++;
		}
		const GameClient *hc = client(host_cid);
		string hnick =
			(hc && !hc->nick_name.empty()) ? hc->nick_name : format("Player%", host_cid);
		string line = format("% is % (%/%)", hnick, hinfo.is_ready ? "READY" : "NOT READY",
							 ready_count, total_count);
		pushChatLine(m_chat_log, line);
		broadcastChatLine(line);
		replicateClientInfo(host_cid, -1);
		return;
	}
	if(trimmed == "/endturn") {
		if(m_turn_based)
			advanceTurn();
		else
			pushChatLine(m_chat_log, "Turn-based mode is not enabled.");
		return;
	}
	if(trimmed.compare(0, 3, "/t ") == 0) {
		string payload = trimmed.substr(3);
		if(payload.empty())
			return;
		if(!isTeamMode()) {
			pushChatLine(m_chat_log, "Team chat is only available in team modes.");
			return;
		}
		int host_team = hostTeamFaction();
		string line = format("Team:Server: %", payload); // retail "Team:Name: text"
		pushChatLine(m_chat_log, line);
		sendTeamChatLine(host_team, line);
	} else {
		string line = format("Server: %", trimmed); // retail "Name: text"
		pushChatLine(m_chat_log, line);
		broadcastChatLine(line);
	}
}

bool DeathMatchServer::isTeamMode() const {
	return m_mode_name == "team_deathmatch" || m_mode_name == "skirmish" || m_mode_name == "ctf" ||
		   m_mode_name == "assault";
}

int DeathMatchServer::clientTeamFaction(int client_id) const {
	if(!isTeamMode())
		return 0;
	auto it = m_team_overrides.find(client_id);
	if(it != m_team_overrides.end())
		return it->second;
	return client_id % max(2, teamCount());
}

int DeathMatchServer::hostTeamFaction() const {
	if(!isTeamMode())
		return 0;
	if(m_clients.find(0) != m_clients.end())
		return clientTeamFaction(0);
	if(!m_clients.empty())
		return clientTeamFaction(m_clients.begin()->first);
	return 0;
}

int DeathMatchServer::findOpenSeat(int vehicle_id) const {
	if(vehicle_id <= 0)
		return -1;
	bool occupied[4] = {false, false, false, false};
	for(const auto &it : m_client_infos) {
		const ClientInfo &ci = it.second;
		if(ci.in_vehicle && ci.vehicle_id == vehicle_id && ci.vehicle_seat >= 0 &&
		   ci.vehicle_seat < 4)
			occupied[ci.vehicle_seat] = true;
	}
	for(int seat = 1; seat < 4; seat++) {
		if(!occupied[seat])
			return seat;
	}
	return -1;
}

void DeathMatchServer::dismountClient(int client_id, bool replicate_self) {
	auto it = m_client_infos.find(client_id);
	if(it == m_client_infos.end())
		return;
	ClientInfo &info = it->second;
	bool was_driver = info.in_vehicle && info.vehicle_seat == 0 && info.vehicle_id > 0;
	int old_vehicle_id = info.vehicle_id;

	info.in_vehicle = false;
	info.vehicle_seat = 0;
	info.vehicle_id = 0;
	info.vehicle_cannon_cooldown = 0.0f;
	m_vehicle_drivers.erase(client_id);
	m_vehicle_driver_last_hp.erase(client_id);
	m_vehicle_ram_cooldowns.erase(client_id);
	m_vehicle_sync_timers.erase(client_id);
	m_vehicle_last_pos.erase(client_id);
	if(replicate_self)
		replicateClientInfo(client_id, -1);

	if(was_driver) {
		for(auto &other_it : m_client_infos) {
			if(other_it.first == client_id)
				continue;
			ClientInfo &pinfo = other_it.second;
			if(pinfo.in_vehicle && pinfo.vehicle_id == old_vehicle_id) {
				pinfo.in_vehicle = false;
				pinfo.vehicle_seat = 0;
				pinfo.vehicle_id = 0;
				pinfo.vehicle_cannon_cooldown = 0.0f;
				m_vehicle_drivers.erase(other_it.first);
				m_vehicle_driver_last_hp.erase(other_it.first);
				m_vehicle_ram_cooldowns.erase(other_it.first);
				m_vehicle_sync_timers.erase(other_it.first);
				m_vehicle_last_pos.erase(other_it.first);
				replicateClientInfo(other_it.first, -1);
			}
		}
	}
}

bool DeathMatchServer::dismountClientVehicle(int client_id) {
	auto it = m_client_infos.find(client_id);
	if(it == m_client_infos.end() || !it->second.in_vehicle)
		return false;
	dismountClient(client_id, true);
	m_vehicle_reboard_cooldowns[client_id] = 2.0;
	return true;
}

void DeathMatchServer::tick(double time_diff) {
	bool match_state_dirty = false;
	m_server_clock += time_diff;
	if(!m_turn_based)
		tickCtbAP(time_diff);
	tickMpSentries();
	tickNaturalHealing(time_diff);
	tickSneak();
	tickMpTraps(time_diff);
	detectMpTraps();
	tickMpEffects();
	// The owners' private soldier state (XP, level-up points, game sheet) every 5 s
	if(int(m_server_clock / 5.0) != int((m_server_clock - time_diff) / 5.0))
		for(auto &cit : m_clients)
			if(!cit.second.pcs.empty())
				sendPcState(cit.first);
	// Hosted game over: back to game_setup until the host starts the next game
	if(m_hosted && m_match_over && !m_lobby)
		enterLobby();
	if(m_lobby) {
		m_match_sync_timer += time_diff;
		if(m_match_sync_timer >= 0.5) {
			m_match_sync_timer = 0.0;
			replicateMatchState(-1);
		}
		return;
	}
	if(m_all_games_played) {
		// net.numGames reached: the server stops rematching on this map
		m_match_sync_timer += time_diff;
		if(m_match_sync_timer >= 0.5) {
			m_match_sync_timer = 0.0;
			replicateMatchState(-1);
		}
		return;
	}
	if(!m_match_over) {
		m_match_elapsed += time_diff;
		bool prev_over = m_match_over;
		checkVictoryConditions();
		if(m_match_over != prev_over) {
			m_match_sync_timer = 0.0;
			replicateMatchState(-1);
			return;
		}
	} else {
		m_rematch_timer = max(0.0, m_rematch_timer - time_diff);
		if(m_rematch_timer <= 0.0 && m_games_played + 1 >= m_options.num_games) {
			m_games_played++;
			m_all_games_played = true;
			const string line = format("All % game(s) played.", m_options.num_games);
			pushChatLine(m_chat_log, line);
			broadcastChatLine(line);
			replicateMatchState(-1);
			return;
		}
		if(m_rematch_timer <= 0.0) {
			m_games_played++;
			resetMatch();
			match_state_dirty = true;
		} else {
			m_match_sync_timer += time_diff;
			if(m_match_sync_timer >= 0.5) {
				m_match_sync_timer = 0.0;
				replicateMatchState(-1);
			}
			return;
		}
	}

	tickClock(time_diff);
	GameModeServer::tick(time_diff);

	bool skirmish_mid_round = false;
	if(m_mode_name == "skirmish") {
		int total_pcs[mp_max_teams], alive_pcs[mp_max_teams];
		countTeamActors(total_pcs, alive_pcs);
		if(teamsAlive(alive_pcs, teamCount()) >= 2) {
			m_skirmish_round_started = true;
			skirmish_mid_round = true;
		}
	}

	updateStartGate();
	for(auto &it : m_clients) {
		int client_id = it.first;
		ClientInfo &info = m_client_infos[client_id];
		info.team_id = clientTeamFaction(client_id);
		info.max_pcs = m_squad_size;
		vector<PlayableCharacter> &pcs = it.second.pcs;
		if(info.is_waiting)
			continue; // game_setup_panel: the squad spawns in the next game

		// net.squadSelectTime: RECRUITS runs out (0x4d8520): squad_outOfTime in a message box,
		// the window closes with 0x10 and no squad is sent; the client does not load the map
		// and goes back round its loop to the game setup lobby (0x637a5b -> 0x63778d), where
		// it waits for the next game. Its record stays in this game (record+5); retail bug P2
		// (it held the all-squads gate) is fixed in mpStartGateStep.
		if(!info.is_spectator && pcs.empty() && m_options.squad_select_time > 0) {
			auto jt = m_client_join_time.find(client_id);
			if(jt != m_client_join_time.end() &&
			   m_server_clock - jt->second > m_options.squad_select_time + squad_time_slack) {
				info.is_waiting = true;
				sendSystemMessage(client_id,
								  locale::get("squad_outOfTime", "You have run out of time."));
				replicateClientInfo(client_id, -1);
				continue;
			}
		}
		// The all-squads-ready gate: a held player's squad waits for the others' (0x63e090)
		if(!m_gate.released && m_start_gate.count(client_id))
			continue;

		if(info.is_spectator) {
			bool removed_any = false;
			for(auto &pc : pcs) {
				if(pc.entityRef()) {
					m_world.removeEntity(pc.entityRef());
					pc.setEntityRef(EntityRef());
					removed_any = true;
				}
			}
			if(removed_any)
				replicateClient(client_id);
			if(info.is_respawning) {
				info.is_respawning = false;
				replicateClientInfo(client_id, -1);
			}
			continue;
		}

		bool client_dirty = false;
		bool any_needs_respawn = false;

		for(int i = 0; i < (int)pcs.size(); i++) {
			EntityRef actor_ref = pcs[i].entityRef();
			const Actor *actor = m_world.refEntity<Actor>(actor_ref);
			if(actor_ref && !actor) {
				pcs[i].setEntityRef(EntityRef());
				client_dirty = true;
			}
			// net.respawning off (retail default): the dead stay dead until the next game
			if(actor && actor->isDead() && !m_options.respawning)
				m_dead_pcs.insert({client_id, i});
			if((!actor || actor->isDead()) && !m_dead_pcs.count({client_id, i}))
				any_needs_respawn = true;
		}
		if(client_dirty)
			replicateClient(client_id);

		bool needs_respawn = any_needs_respawn && !pcs.empty();
		bool notify_client = false;

		if(skirmish_mid_round) {
			if(info.is_respawning) {
				info.is_respawning = false;
				notify_client = true;
			}
		} else {
			if(!needs_respawn) {
				if(info.is_respawning) {
					info.is_respawning = false;
					notify_client = true;
				}
			} else if(!info.is_respawning) {
				info.is_respawning = true;
				info.next_respawn_time = m_options.respawn_delay + time_diff;
				notify_client = true;
			}

			if(info.is_respawning && !pcs.empty()) {
				info.next_respawn_time -= time_diff;
				if(info.next_respawn_time <= 0.0) {
					int team_faction = clientTeamFaction(client_id);
					bool all_spawned = true;
					bool any_spawned = false;

					for(int i = 0; i < (int)pcs.size(); i++) {
						const Actor *actor = m_world.refEntity<Actor>(pcs[i].entityRef());
						if((actor && !actor->isDead()) || m_dead_pcs.count({client_id, i}))
							continue;

						EntityRef spawn_zone = findSpawnZone(team_faction);
						if(!spawn_zone)
							spawn_zone = findSpawnZone(0);

						const ActorInventory inv = pcInventory(PCIndex(client_id, i), pcs[i]);
						if(respawnPC(PCIndex(client_id, i), spawn_zone, inv)) {
				applySoldierDef(PCIndex(client_id, i));
							if(Actor *spawned = m_world.refEntity<Actor>(pcs[i].entityRef()))
								spawned->setFactionId(team_faction);
							any_spawned = true;
						} else {
							all_spawned = false;
						}
					}

					if(any_spawned)
						replicateClient(client_id);

					if(all_spawned) {
						info.is_respawning = false;
					} else {
						info.is_respawning = true;
						info.next_respawn_time = 0.25;
					}

					notify_client = true;
				}
			}
		}

		if(info.vehicle_cannon_cooldown > 0.0f) {
			info.vehicle_cannon_cooldown =
				max(0.0f, info.vehicle_cannon_cooldown - float(time_diff));
		}

		double &reboard_cd = m_vehicle_reboard_cooldowns[client_id];
		if(reboard_cd > 0.0)
			reboard_cd = max(0.0, reboard_cd - time_diff);

		if(!info.in_vehicle) {
			if(reboard_cd > 0.0) {
				if(notify_client)
					replicateClientInfo(client_id, -1);
				continue;
			}
			int my_team = clientTeamFaction(client_id);
			for(int i = 0; i < (int)pcs.size() && !info.in_vehicle; i++) {
				Actor *actor = m_world.refEntity<Actor>(pcs[i].entityRef());
				if(!actor || actor->isDead())
					continue;

				// Check if near a friendly teammate's active vehicle with an open passenger seat
				if(isTeamMode()) {
					for(const auto &other_it : m_client_infos) {
						int other_id = other_it.first;
						const ClientInfo &other_info = other_it.second;
						if(other_id == client_id || !other_info.in_vehicle ||
						   other_info.vehicle_seat != 0 || other_info.vehicle_id <= 0)
							continue;
						if(clientTeamFaction(other_id) != my_team)
							continue;

						const Actor *driver_actor = nullptr;
						if(auto dit = m_vehicle_drivers.find(other_id);
						   dit != m_vehicle_drivers.end())
							driver_actor = m_world.refEntity<Actor>(dit->second);
						if(!driver_actor || driver_actor->isDead())
							continue;

						if(distance(actor->pos(), driver_actor->pos()) <= 4.0f) {
							int open_seat = findOpenSeat(other_info.vehicle_id);
							if(open_seat > 0) {
								info.in_vehicle = true;
								info.vehicle_seat = open_seat;
								info.vehicle_id = other_info.vehicle_id;
								info.vehicle_type = other_info.vehicle_type.empty() ?
														string("Hummer") :
														other_info.vehicle_type;
								info.vehicle_hp = other_info.vehicle_hp;
								info.vehicle_angle = other_info.vehicle_angle;
								info.vehicle_cannon_cooldown = 0.0f;
								m_vehicle_drivers[client_id] = pcs[i].entityRef();
								m_vehicle_sync_timers[client_id] = 0.0;
								actor->setPos(driver_actor->pos());
								actor->setDirAngle(other_info.vehicle_angle);
								actor->replicate();
								notify_client = true;
								break;
							}
						}
					}
					if(info.in_vehicle)
						break;
				}

				vector<ObjectRef> found;
				m_world.findAll(found, actor->boundingBox(), {Flags::trigger});
				for(ObjectRef ref : found) {
					const Trigger *trigger = m_world.refEntity<Trigger>(ref);
					if(!trigger || !trigger->isActive() ||
					   trigger->classId() != TriggerClassId::vehicle_zone)
						continue;

					info.in_vehicle = true;
					info.vehicle_seat = 0;
					info.vehicle_id = m_next_vehicle_id++;
					info.vehicle_type = trigger->tag().empty() ? string("Hummer") : trigger->tag();
					info.vehicle_hp = VehicleSpec::forType(info.vehicle_type).max_hp; // retail .ent
					info.vehicle_angle = actor->dirAngle();
					info.vehicle_cannon_cooldown = 0.0f;
					m_vehicle_drivers[client_id] = pcs[i].entityRef();
					m_vehicle_driver_last_hp[client_id] = actor->hitPoints();
					m_vehicle_ram_cooldowns[client_id] = 0.0;
					m_vehicle_sync_timers[client_id] = 0.0;
					m_vehicle_last_pos[client_id] = actor->pos();
					notify_client = true;
					break;
				}
			}
		} else if(info.vehicle_seat == 0) {
			Actor *driver = nullptr;
			if(auto dit = m_vehicle_drivers.find(client_id); dit != m_vehicle_drivers.end())
				driver = m_world.refEntity<Actor>(dit->second);
			if(!driver || driver->isDead()) {
				dismountClient(client_id, false);
				notify_client = true;
			} else {
				int cur_hp = driver->hitPoints();
				auto hpit = m_vehicle_driver_last_hp.find(client_id);
				if(hpit != m_vehicle_driver_last_hp.end() && cur_hp < hpit->second) {
					int dmg = hpit->second - cur_hp;
					info.vehicle_hp = max(0, info.vehicle_hp - dmg);
					notify_client = true;
					if(info.vehicle_hp <= 0) {
						SoundId explode_snd("rocketexplode");
						if(explode_snd.isValid())
							m_world.replicateSound(explode_snd, driver->pos(),
												   SoundType::explosion);
						dismountClient(client_id, false);
						m_vehicle_reboard_cooldowns[client_id] = 2.0;
						notify_client = true;
					}
				}
				if(!info.in_vehicle) {
					if(notify_client)
						replicateClientInfo(client_id, -1);
					continue;
				}
				m_vehicle_driver_last_hp[client_id] = cur_hp;

				constexpr float kPi = 3.14159265358979323846f;
				constexpr float kTwoPi = 2.0f * kPi;
				float target_angle = driver->dirAngle();
				float diff = target_angle - info.vehicle_angle;
				while(diff > kPi)
					diff -= kTwoPi;
				while(diff < -kPi)
					diff += kTwoPi;
				float max_step = 3.0f * float(time_diff);
				float prev_angle = info.vehicle_angle;
				if(std::abs(diff) <= max_step)
					info.vehicle_angle = target_angle;
				else
					info.vehicle_angle += (diff > 0.0f ? max_step : -max_step);

				double &sync_timer = m_vehicle_sync_timers[client_id];
				sync_timer += time_diff;
				if(std::abs(info.vehicle_angle - prev_angle) > 1e-4f && sync_timer >= 0.1) {
					sync_timer = 0.0;
					notify_client = true;
				}

				float3 cur_pos = driver->pos();
				float speed = 0.0f;
				if(auto pit = m_vehicle_last_pos.find(client_id);
				   pit != m_vehicle_last_pos.end() && time_diff > 1e-4) {
					speed = distance(cur_pos.xz(), pit->second.xz()) / float(time_diff);
				}
				m_vehicle_last_pos[client_id] = cur_pos;

				double &ram_cd = m_vehicle_ram_cooldowns[client_id];
				if(ram_cd > 0.0)
					ram_cd = max(0.0, ram_cd - time_diff);

				bool moving_fast = driver->action() == Action::run ||
								   length(driver->estimateMove(1.0f)) > 2.0f || speed > 2.0f;
				if(moving_fast && ram_cd <= 0.0) {
					int driver_team = clientTeamFaction(client_id);
					bool rammed = false;
					for(auto &other_it : m_clients) {
						if(other_it.first == client_id)
							continue;
						if(!friendlyFire() && isTeamMode() &&
						   clientTeamFaction(other_it.first) == driver_team)
							continue;
						if(auto oinfo = m_client_infos.find(other_it.first);
						   oinfo != m_client_infos.end() && oinfo->second.in_vehicle &&
						   oinfo->second.vehicle_id == info.vehicle_id && info.vehicle_id > 0)
							continue;
						for(auto &other_pc : other_it.second.pcs) {
							Actor *target = m_world.refEntity<Actor>(other_pc.entityRef());
							if(!target || target->isDead() || target->isDying())
								continue;
							if(distance(cur_pos, target->pos()) <= 10.0f) {
								float3 push = target->pos() - cur_pos;
								float plen = length(push);
								float3 force = plen > 0.01f ? (push / plen) * 12.0f :
															  float3(0.0f, 0.0f, 0.0f);
								// Retail ram (combat_rules.h retailRamDamage): the driver's
								// Pilot roll through the target's armour (retail bug C13
								// fixed), full damage to teammates when friendly fire is on
								// (FINDINGS R6.5)
								const SoldierRPG *dsheet = driver->combatSheet();
								int pilot = dsheet ? dsheet->skills[(int)SkillId::pilot] : 0;
								int dmg = retailRamDamage(pilot, driver->action() == Action::run,
														  m_world.random());
								target->onRetailRam(dmg, force, driver->ref());
								ram_cd = 1.0;
								rammed = true;
								break;
							}
						}
						if(rammed)
							break;
					}
				}
			}
		} else {
			Actor *pax = nullptr;
			if(auto pit = m_vehicle_drivers.find(client_id); pit != m_vehicle_drivers.end())
				pax = m_world.refEntity<Actor>(pit->second);

			const ClientInfo *driver_info = nullptr;
			const Actor *driver_actor = nullptr;
			for(const auto &other_it : m_client_infos) {
				if(other_it.first == client_id)
					continue;
				const ClientInfo &cand = other_it.second;
				if(cand.in_vehicle && cand.vehicle_seat == 0 && cand.vehicle_id == info.vehicle_id) {
					if(auto dit = m_vehicle_drivers.find(other_it.first);
					   dit != m_vehicle_drivers.end()) {
						const Actor *da = m_world.refEntity<Actor>(dit->second);
						if(da && !da->isDead()) {
							driver_info = &cand;
							driver_actor = da;
						}
					}
					break;
				}
			}

			if(!pax || pax->isDead() || !driver_info || !driver_actor) {
				dismountClient(client_id, false);
				notify_client = true;
			} else {
				if(distance(pax->pos(), driver_actor->pos()) > 0.01f ||
				   std::abs(pax->dirAngle() - driver_info->vehicle_angle) > 0.01f) {
					pax->setPos(driver_actor->pos());
					pax->setDirAngle(driver_info->vehicle_angle);
					pax->replicate();
				}
				float prev_angle = info.vehicle_angle;
				info.vehicle_angle = driver_info->vehicle_angle;
				info.vehicle_hp = driver_info->vehicle_hp;
				info.vehicle_type = driver_info->vehicle_type;

				double &sync_timer = m_vehicle_sync_timers[client_id];
				sync_timer += time_diff;
				if(std::abs(info.vehicle_angle - prev_angle) > 1e-4f && sync_timer >= 0.1) {
					sync_timer = 0.0;
					notify_client = true;
				}
			}
		}

		if(notify_client)
			replicateClientInfo(client_id, -1);
	}

	updateCtfFlags(time_diff, match_state_dirty);
	updateScavengerTags(time_diff, match_state_dirty);

	if(m_mode_name == "assault" && !m_match_over && hasRetailAssaultGoals()) {
		if(updateRetailAssault(time_diff))
			match_state_dirty = true;
	} else if(m_mode_name == "assault" && !m_match_over) {
		if(!m_assault_halftime_swapped && m_match_time_limit > 0.0 &&
		   m_match_elapsed >= m_match_time_limit * 0.5) {
			m_assault_halftime_swapped = true;
			m_assault_attacker_team = 1 - m_assault_attacker_team;
			m_assault_capture_progress.clear();
			m_objective_cooldowns.clear();

			const string line = "Halftime! Attackers and Defenders swapped!";
			pushChatLine(m_chat_log, line);
			broadcastChatLine(line);

			for(auto &cit : m_clients) {
				int cid = cit.first;
				ClientInfo &cinfo = m_client_infos[cid];
				if(cinfo.is_spectator)
					continue;
				if(cinfo.in_vehicle)
					dismountClient(cid, false);
				int team_faction = clientTeamFaction(cid);
				auto &pcs = cit.second.pcs;
				bool all_spawned = true;
				bool any_spawned = false;
				for(int i = 0; i < (int)pcs.size(); i++) {
					EntityRef spawn_zone = findSpawnZone(team_faction);
					if(!spawn_zone)
						spawn_zone = findSpawnZone(0);
					const ActorInventory inv = pcInventory(PCIndex(cid, i), pcs[i]);
					if(respawnPC(PCIndex(cid, i), spawn_zone, inv)) {
				applySoldierDef(PCIndex(cid, i));
						if(Actor *spawned = m_world.refEntity<Actor>(pcs[i].entityRef()))
							spawned->setFactionId(team_faction);
						any_spawned = true;
					} else {
						all_spawned = false;
					}
				}
				if(any_spawned)
					replicateClient(cid);
				if(!all_spawned && !pcs.empty()) {
					cinfo.is_respawning = true;
					cinfo.next_respawn_time = 0.25;
				} else {
					cinfo.is_respawning = false;
				}
				replicateClientInfo(cid, -1);
			}
			match_state_dirty = true;
		} else {
			for(auto &cd : m_objective_cooldowns) {
				if(cd.second > 0.0)
					cd.second = max(0.0, cd.second - time_diff);
			}

			std::map<int, int> active_zone_capturer;
			for(const auto &cit : m_clients) {
				int cid = cit.first;
				if(auto ci = m_client_infos.find(cid);
				   ci != m_client_infos.end() && ci->second.is_spectator)
					continue;
				if(clientTeamFaction(cid) != m_assault_attacker_team)
					continue;
				for(const auto &pc : cit.second.pcs) {
					const Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
					if(!actor || actor->isDead())
						continue;
					vector<ObjectRef> found;
					m_world.findAll(found, actor->boundingBox(), {Flags::trigger});
					for(ObjectRef ref : found) {
						const Trigger *trigger = m_world.refEntity<Trigger>(ref);
						if(!trigger || !trigger->isActive())
							continue;
						bool is_objective =
							trigger->classId() == TriggerClassId::objective_zone ||
							trigger->classId() == TriggerClassId::exit_zone ||
							(trigger->classId() == TriggerClassId::spawn_zone &&
							 trigger->factionId() != m_assault_attacker_team);
						if(is_objective)
							active_zone_capturer.emplace(ref.index(), cid);
					}
				}
			}

			for(auto &prog : m_assault_capture_progress) {
				if(active_zone_capturer.find(prog.first) == active_zone_capturer.end())
					prog.second = 0.0;
			}

			for(const auto &zc : active_zone_capturer) {
				int zone_idx = zc.first;
				int capturer_cid = zc.second;
				double &cooldown = m_objective_cooldowns[zone_idx];
				if(cooldown > 0.0)
					continue;

				double &progress = m_assault_capture_progress[zone_idx];
				progress += time_diff;
				if(progress >= 3.0) {
					progress = 0.0;
					cooldown = objective_cooldown;
					m_client_infos[capturer_cid].kills += 10;
					m_team_scores[m_assault_attacker_team] += 10;
					replicateClientInfo(capturer_cid, -1);

					string line = format("% Team captured an objective!",
										 teamDisplayName(m_assault_attacker_team));
					pushChatLine(m_chat_log, line);
					broadcastChatLine(line);

					match_state_dirty = true;
					checkVictoryConditions();
					if(m_match_over)
						break;
				}
			}
		}
	}

	if(m_turn_based && !m_match_over) {
		bool active_valid = (m_active_turn_client >= 0 &&
							 m_clients.find(m_active_turn_client) != m_clients.end());
		if(active_valid) {
			auto ci = m_client_infos.find(m_active_turn_client);
			if(ci != m_client_infos.end() && ci->second.is_spectator)
				active_valid = false;
		}
		if(!active_valid) {
			advanceTurn();
		} else if(m_tb_group_idx >= 0 && m_tb_group_idx < (int)m_tb_groups.size() &&
				  !turnGroupHasTurn(m_tb_groups[m_tb_group_idx])) {
			// mp30: the group's units died on their turn (0x57f080 ends a falling unit's own
			// turn, 0x5072c0): the next group's turn
			passTurnGroups();
		} else if(turnTimeLimit() > 0.0) {
			m_turn_timer -= time_diff;
			if(m_turn_timer <= 0.0) {
				// 0x5079c0: the group's time (net.turnTimeLimit from its start, +0x14) is up:
				// log_outOfTime for every unit with its turn left (0x50b260), then 0x507610
				if(m_tb_group_idx >= 0 && m_tb_group_idx < (int)m_tb_groups.size())
					for(EntityRef ref : m_tb_groups[m_tb_group_idx].units) {
						auto sit = m_sentry.find(ref);
						if(!unitLiving(ref) || (sit != m_sentry.end() && sit->second.turn_done))
							continue;
						PCIndex idx = findPC(ref);
						if(const PlayableCharacter *p = isValidIndex(idx) ? pc(idx) : nullptr) {
							string line = locale::get("log_outOfTime", "<user> run out of time.");
							if(auto pos = line.find("<user>"); pos != string::npos)
								line.replace(pos, 6, p->character().name());
							sendSystemMessage(idx.client_id, line);
						}
					}
				advanceTurn();
			}
		}
	}

	if(m_mode_name == "skirmish" && !m_match_over) {
		if(m_skirmish_round_reset_pending) {
			m_skirmish_round_reset_pending = false;
			resetSkirmishRound();
			match_state_dirty = true;
		}
		int total_pcs[mp_max_teams], alive_pcs[mp_max_teams];
		countTeamActors(total_pcs, alive_pcs);
		bool several_alive = teamsAlive(alive_pcs, teamCount()) >= 2;
		if(several_alive)
			m_skirmish_round_started = true;
		if(m_skirmish_round_awarded) {
			if(several_alive)
				m_skirmish_round_awarded = false;
		} else if(m_skirmish_round_started) {
			int winner_team = soleSurvivingTeam(total_pcs, alive_pcs, teamCount());
			if(winner_team >= 0) {
				m_team_scores[winner_team]++;
				m_skirmish_round_awarded = true;
				string line = format("% Team eliminated the opposition! (+1 round point)",
									 teamDisplayName(winner_team));
				pushChatLine(m_chat_log, line);
				broadcastChatLine(line);
				checkVictoryConditions();
				if(!m_match_over)
					resetSkirmishRound();
				match_state_dirty = true;
			}
		}
	}

	bool any_flag_carried = false;
	for(const auto &f : m_ctf_flags) {
		if(f.carrier_client >= 0)
			any_flag_carried = true;
	}
	m_match_sync_timer += time_diff;
	double sync_interval = any_flag_carried ? 0.25 : 1.0;
	if(match_state_dirty || m_match_sync_timer >= sync_interval) {
		m_match_sync_timer = 0.0;
		replicateMatchState(-1);
	}
}

vector<ReplicatedVehicle> DeathMatchServer::activeVehicles() const {
	vector<ReplicatedVehicle> out;
	for(const auto &it : m_client_infos) {
		int client_id = it.first;
		const ClientInfo &info = it.second;
		if(!info.in_vehicle)
			continue;
		const Actor *driver = nullptr;
		if(auto dit = m_vehicle_drivers.find(client_id); dit != m_vehicle_drivers.end())
			driver = m_world.refEntity<Actor>(dit->second);
		if(!driver || driver->isDead()) {
			auto cit = m_clients.find(client_id);
			if(cit != m_clients.end()) {
				for(const auto &pc : cit->second.pcs) {
					const Actor *cand = m_world.refEntity<Actor>(pc.entityRef());
					if(cand && !cand->isDead()) {
						driver = cand;
						break;
					}
				}
			}
		}
		if(!driver || driver->isDead())
			continue;
		string vtype = info.vehicle_type.empty() ? string("Hummer") : info.vehicle_type;
		out.push_back(ReplicatedVehicle{client_id, vtype, driver->pos(), info.vehicle_angle,
										info.vehicle_hp, info.vehicle_seat, info.vehicle_id,
										vehicleHasCannon(vtype), info.vehicle_cannon_cooldown});
	}
	return out;
}

bool DeathMatchServer::fireClientVehicleCannon(int client_id, const float3 &target_pos) {
	if(m_match_over)
		return false;
	if(m_turn_based && m_active_turn_client >= 0 && client_id != m_active_turn_client)
		return false;
	Actor *tb_shooter = nullptr; // mp29: TB pays the cannon from the driver's own AP
	if(m_turn_based && m_active_turn_client == client_id) {
		if(auto dit = m_vehicle_drivers.find(client_id); dit != m_vehicle_drivers.end())
			tb_shooter = m_world.refEntity<Actor>(dit->second);
		float cur_ap = tb_shooter ? unitAP(tb_shooter->ref()) : 0.0f;
		if(cur_ap < attack_ap_cost) {
			sendSystemMessage(client_id,
							  format("Not enough AP for cannon (% / % AP).", (int)cur_ap,
									 (int)attack_ap_cost));
			return false;
		}
	}
	auto it = m_client_infos.find(client_id);
	if(it == m_client_infos.end())
		return false;
	ClientInfo &info = it->second;
	if(!info.in_vehicle || info.vehicle_cannon_cooldown > 0.0f)
		return false;

	string vtype = info.vehicle_type.empty() ? string("Hummer") : info.vehicle_type;
	if(!vehicleHasCannon(vtype))
		return false;

	Actor *shooter = nullptr;
	if(auto dit = m_vehicle_drivers.find(client_id); dit != m_vehicle_drivers.end())
		shooter = m_world.refEntity<Actor>(dit->second);
	if(!shooter || shooter->isDead()) {
		if(auto cit = m_clients.find(client_id); cit != m_clients.end()) {
			for(const auto &pc : cit->second.pcs) {
				Actor *cand = m_world.refEntity<Actor>(pc.entityRef());
				if(cand && !cand->isDead()) {
					shooter = cand;
					break;
				}
			}
		}
	}
	if(!shooter || shooter->isDead())
		return false;

	constexpr float max_range = 45.0f;
	constexpr float blast_radius = 6.0f;
	constexpr float max_damage = 65.0f;

	float3 origin = shooter->pos();
	float3 delta = target_pos - origin;
	float dist = length(delta);
	float3 impact_pos = dist > max_range ? origin + (delta / dist) * max_range : target_pos;

	int shooter_team = clientTeamFaction(client_id);
	for(int n = 0; n < m_world.entityCount(); n++) {
		Actor *other = m_world.refEntity<Actor>(n);
		if(!other || other == shooter || other->isDead() || other->isDying())
			continue;

		PCIndex other_pc = findPC(other->ref());
		if(other_pc.client_id >= 0) {
			if(other_pc.client_id == client_id)
				continue;
			if(!friendlyFire() && isTeamMode() &&
			   clientTeamFaction(other_pc.client_id) == shooter_team)
				continue;
			if(auto oinfo = m_client_infos.find(other_pc.client_id);
			   oinfo != m_client_infos.end() && oinfo->second.in_vehicle &&
			   oinfo->second.vehicle_id == info.vehicle_id && info.vehicle_id > 0)
				continue;
		} else if(!friendlyFire() && isTeamMode() && other->factionId() == shooter_team) {
			continue;
		}

		float d = min(distance(other->pos(), impact_pos),
					  distance(other->boundingBox().center(), impact_pos));
		if(d <= blast_radius) {
			float falloff = clamp(1.0f - (d / blast_radius) * 0.5f, 0.5f, 1.0f);
			float damage = max_damage * falloff;
			float3 push = other->pos() - impact_pos;
			float plen = length(push);
			float3 force = plen > 0.001f ? (push / plen) * 18.0f : float3(0.0f, 8.0f, 0.0f);
			other->onImpact(DamageType::explosive, damage, force, shooter->ref());
		}
	}

	info.vehicle_cannon_cooldown = 2.5f;

	SoundId fire_snd("rocketlaunchersingle");
	if(fire_snd.isValid())
		m_world.replicateSound(fire_snd, origin, SoundType::shooting);
	SoundId explode_snd("rocketexplode");
	if(explode_snd.isValid())
		m_world.replicateSound(explode_snd, impact_pos, SoundType::explosion);

	replicateClientInfo(client_id, -1);
	if(m_turn_based && m_active_turn_client == client_id && tb_shooter) {
		float &ap = unitAPSlot(*tb_shooter);
		ap = max(0.0f, ap - attack_ap_cost);
		replicateMatchState(-1);
	}
	return true;
}

void DeathMatchServer::onKill(EntityRef target_ref, EntityRef killer_ref) {
	if(m_match_over)
		return;
	mpKillXP(target_ref, killer_ref);
	PCIndex target_idx = findPC(target_ref);
	PCIndex killer_idx = findPC(killer_ref);
	PlayableCharacter *target_pc = pc(target_idx);
	PlayableCharacter *killer_pc = pc(killer_idx);

	bool self_kill = killer_ref == target_ref;
	if(target_pc) {
		ClientInfo &tinfo = m_client_infos[target_idx.client_id];
		tinfo.deaths++;
		if(self_kill)
			tinfo.self_kills++;
		if(tinfo.in_vehicle) {
			auto dit = m_vehicle_drivers.find(target_idx.client_id);
			if(dit == m_vehicle_drivers.end() || dit->second == target_ref)
				dismountClient(target_idx.client_id, false);
		}
		if(const Actor *target_actor = m_world.refEntity<Actor>(target_ref)) {
			float3 drop_pos = target_actor->pos();
			dropClientFlags(target_idx.client_id, &drop_pos, target_ref);
			dropClientScavengerTags(target_idx.client_id, &drop_pos, target_ref);
		} else {
			dropClientFlags(target_idx.client_id, nullptr, target_ref);
			dropClientScavengerTags(target_idx.client_id, nullptr, target_ref);
		}
		replicateClientInfo(target_idx.client_id, -1);
	}

	if(target_pc && killer_pc && !self_kill) {
		int killer_team = clientTeamFaction(killer_idx.client_id);
		int target_team = clientTeamFaction(target_idx.client_id);
		bool is_team_kill = isTeamMode() && killer_team == target_team;
		if(is_team_kill)
			m_client_infos[killer_idx.client_id].self_kills++;
		else
			m_client_infos[killer_idx.client_id].kills++;
		replicateClientInfo(killer_idx.client_id, -1);

		bool state_changed = false;
		if(!is_team_kill && isTeamMode() && m_mode_name != "ctf" && killer_team >= 0 &&
		   killer_team < mp_max_teams && killer_team != target_team) {
			if(m_mode_name == "skirmish") {
				int total_pcs[mp_max_teams], alive_pcs[mp_max_teams];
				countTeamActors(total_pcs, alive_pcs, target_ref);
				if(m_skirmish_round_started && !m_skirmish_round_awarded && target_team >= 0 &&
				   target_team < mp_max_teams &&
				   soleSurvivingTeam(total_pcs, alive_pcs, teamCount()) == killer_team) {
					m_team_scores[killer_team]++;
					m_skirmish_round_awarded = true;
					m_skirmish_round_reset_pending = true;
					string line = format("% Team eliminated the opposition! (+1 round point)",
										 teamDisplayName(killer_team));
					pushChatLine(m_chat_log, line);
					broadcastChatLine(line);
					state_changed = true;
				}
			} else {
				m_team_scores[killer_team]++;
				state_changed = true;
			}
		}
		bool prev_over = m_match_over;
		checkVictoryConditions();
		if(m_match_over)
			m_skirmish_round_reset_pending = false;
		if(state_changed || m_match_over != prev_over)
			replicateMatchState(-1);
	}
}

void DeathMatchServer::onMessage(MemoryStream &sr, MessageId msg_type, int source_id) {
	if(msg_type == MessageId::actor_order) {
		if(m_match_over)
			return;
		if(m_turn_based && m_active_turn_client >= 0 && source_id != m_active_turn_client)
			return;
		if(auto ci = m_client_infos.find(source_id);
		   ci != m_client_infos.end() && ci->second.is_spectator)
			return;
		if(m_turn_based) {
			EntityRef actor_ref;
			POrder order;
			actor_ref.load(sr);
			order.reset(Order::construct(sr));
			if(!order)
				return;

			auto cit = m_clients.find(source_id);
			if(cit == m_clients.end())
				return;
			bool owns_actor = false;
			for(const auto &pc : cit->second.pcs) {
				if(pc.entityRef() == actor_ref) {
					owns_actor = true;
					break;
				}
			}
			if(!owns_actor)
				return;

			// mp29: retail TB uses the soldiers' own AP (game.turnBasedMulti): moves pay each
			// step as it is taken (0x55ba20, payUnitMoveStep), an attack its weapon mode's AP;
			// a soldier whose turn ended (overwatch, 0x5072c0) takes no orders. A TB attack
			// command neither sets nor clears the commanded target (0x546760, CTB only).
			if(!unitOwnTurn(actor_ref)) {
				sendSystemMessage(source_id, "It is not this soldier's turn.");
				return;
			}
			if(payCtbAP(source_id, actor_ref, *order) && sendOrder(std::move(order), actor_ref))
				replicateMatchState(-1);
			return;
		}
		// Retail MP is Continuous Turn Based: attacks cost the weapon's AP and AP regenerate
		// at the server's AP Regeneration Rate (catalogue §6.3, §3.1 row 10).
		EntityRef actor_ref;
		POrder order;
		actor_ref.load(sr);
		order.reset(Order::construct(sr));
		auto cit = m_clients.find(source_id);
		if(!order || cit == m_clients.end())
			return;
		for(const auto &pc : cit->second.pcs)
			if(pc.entityRef() == actor_ref) {
				// fin28: 0x546760 sets the commanded target before the attack is checked or paid
				if(order->typeId() == OrderTypeId::attack)
					setCommandedTarget(actor_ref, static_cast<const AttackOrder &>(*order));
				if(payCtbAP(source_id, actor_ref, *order))
					sendOrder(std::move(order), actor_ref);
				break;
			}
		return;
	}
	if(msg_type == MessageId::update_client) {
		GameClient pending;
		pending.load(sr);
		if((int)pending.pcs.size() > m_squad_size) {
			sendSystemMessage(source_id, "Squad size exceeds server limit!");
			replicateClient(source_id, source_id);
			return;
		}
		int max_unit_cost = 0; // net.gamePoints applies per character (1.27)
		for(auto &pc : pending.pcs) {
			int class_id = pc.classId();
			if(!CharacterClass::isValidId(class_id) ||
			   !CharacterClass::get(class_id).isValidForActor(pc.character().proto().id))
				class_id = CharacterClass::defaultId();
			pc.setClassId(class_id);
			max_unit_cost = max(max_unit_cost, estimateClassCost(class_id));
		}
		if(max_unit_cost > m_point_budget) {
			sendSystemMessage(source_id, "Loadout exceeds point budget!");
			replicateClient(source_id, source_id);
			return;
		}
		GameClient &existing = m_clients[source_id];
		if(!pending.nick_name.empty()) {
			existing.nick_name = pending.nick_name;
			if(existing.nick_name.size() > 32)
				existing.nick_name.resize(32);
		}
		auto despawn_pc = [&](EntityRef old_ref) {
			if(!old_ref)
				return;
			if(const Actor *old_actor = m_world.refEntity<Actor>(old_ref)) {
				float3 drop_pos = old_actor->pos();
				dropClientFlags(source_id, &drop_pos, old_ref);
				dropClientScavengerTags(source_id, &drop_pos, old_ref);
			} else {
				dropClientFlags(source_id, nullptr, old_ref);
				dropClientScavengerTags(source_id, nullptr, old_ref);
			}
			if(auto ci = m_client_infos.find(source_id);
			   ci != m_client_infos.end() && ci->second.in_vehicle) {
				auto dit = m_vehicle_drivers.find(source_id);
				if(dit == m_vehicle_drivers.end() || dit->second == old_ref)
					dismountClient(source_id, true);
			}
			m_world.removeEntity(old_ref);
		};
		vector<PlayableCharacter> updated_pcs;
		updated_pcs.reserve(pending.pcs.size());
		for(int i = 0; i < (int)pending.pcs.size(); i++) {
			int class_id = pending.pcs[i].classId();
			if(!CharacterClass::isValidId(class_id) ||
			   !CharacterClass::get(class_id).isValidForActor(pending.pcs[i].character().proto().id))
				class_id = CharacterClass::defaultId();
			PlayableCharacter sanitized(pending.pcs[i].character(), class_id);
			if(i < (int)existing.pcs.size()) {
				EntityRef old_ref = existing.pcs[i].entityRef();
				if(existing.pcs[i].character() == pending.pcs[i].character()) {
					sanitized.setEntityRef(old_ref);
				} else if(old_ref) {
					despawn_pc(old_ref);
				}
			}
			updated_pcs.push_back(std::move(sanitized));
		}
		for(int i = (int)pending.pcs.size(); i < (int)existing.pcs.size(); i++) {
			if(existing.pcs[i].entityRef())
				despawn_pc(existing.pcs[i].entityRef());
		}
		existing.pcs = std::move(updated_pcs);
		replicateClient(source_id);
		return;
	}
	if(msg_type == MessageId::update_client_info) {
		if(!sr.atEnd()) {
			int cmd = 0;
			sr.unpack(cmd);
			if(cmd == kClientMsgFireVehicleCannon && !sr.atEnd()) {
				float3 target_pos;
				sr.unpack(target_pos);
				fireClientVehicleCannon(source_id, target_pos);
			} else if(cmd == kClientMsgDismountVehicle) {
				dismountClientVehicle(source_id);
			} else if(cmd == kClientMsgSoldierDefs && !sr.atEnd()) {
				receiveSoldierDefs(source_id, sr);
			} else if(cmd == kClientMsgGameSetup && !sr.atEnd()) {
				receiveGameSetup(source_id, sr);
			} else if(cmd == kClientMsgOutOfSync) {
				reportOutOfSync(source_id);
			} else if(cmd == kClientMsgMedicalSkill && !sr.atEnd()) {
				EntityRef medic, patient;
				int skill_id = 0;
				medic.load(sr);
				patient.load(sr);
				sr.unpack(skill_id);
				string msg = useMedicalSkill(source_id, medic, patient, skill_id);
				if(!msg.empty())
					sendSystemMessage(source_id, msg);
			} else if(cmd == kClientMsgSkill && !sr.atEnd()) {
				EntityRef user, target;
				int skill_id = 0;
				user.load(sr);
				target.load(sr);
				sr.unpack(skill_id);
				string msg = useMpSkill(source_id, user, target, skill_id);
				if(!msg.empty())
					sendSystemMessage(source_id, msg);
			} else if(cmd == kClientMsgSteal && !sr.atEnd()) {
				EntityRef thief, victim;
				int inv_idx = -1, count = 0, plant = 0;
				thief.load(sr);
				victim.load(sr);
				sr.unpack(inv_idx, count, plant);
				string msg = mpSteal(source_id, thief, victim, inv_idx, count, plant != 0);
				if(!msg.empty())
					sendSystemMessage(source_id, msg);
			} else if(cmd == kClientMsgUseHandItem && !sr.atEnd()) {
				EntityRef user;
				int hand = 0;
				user.load(sr);
				sr.unpack(hand);
				string msg = useMpHandItem(source_id, user, hand);
				if(!msg.empty())
					sendSystemMessage(source_id, msg);
			} else if(cmd == kClientMsgUseBackpackItem && !sr.atEnd()) {
				EntityRef user;
				int inv_idx = -1;
				string proto_id;
				user.load(sr);
				sr.unpack(inv_idx);
				sr >> proto_id;
				string msg = useMpBackpackItem(source_id, user, inv_idx, proto_id);
				if(!msg.empty())
					sendSystemMessage(source_id, msg);
			} else if(cmd == kClientMsgSentry && !sr.atEnd()) {
				EntityRef unit;
				int mode = -1, threshold = -1;
				unit.load(sr);
				sr.unpack(mode, threshold);
				string msg = setMpSentry(source_id, unit, mode, threshold);
				if(!msg.empty())
					sendSystemMessage(source_id, msg);
			} else if(cmd == kClientMsgOverwatch && !sr.atEnd()) {
				EntityRef unit;
				unit.load(sr);
				string msg = mpOverwatch(source_id, unit);
				if(!msg.empty())
					sendSystemMessage(source_id, msg);
			} else if(cmd == kClientMsgEndUnitTurn && !sr.atEnd()) {
				EntityRef unit;
				unit.load(sr);
				string msg = mpEndUnitTurn(source_id, unit);
				if(!msg.empty())
					sendSystemMessage(source_id, msg);
			} else if(cmd == kClientMsgLevelUp && !sr.atEnd()) {
				EntityRef pc_ref;
				pc_ref.load(sr);
				string msg = mpLevelUp(source_id, pc_ref, sr);
				if(!msg.empty())
					sendSystemMessage(source_id, msg);
			} else if(cmd == kClientMsgSay && !sr.atEnd()) {
				// Retail 0x63e1a0: the server takes the speaker's handle as sent and relays
				// 0x12e to every player in the game (0x63e860, no range check). FreeFT only
				// drops a unit that is not the sender's own.
				EntityRef speaker;
				string text;
				speaker.load(sr);
				sr >> text;
				bool own = !speaker;
				if(auto cit = m_clients.find(source_id); cit != m_clients.end())
					for(const auto &pc : cit->second.pcs)
						if(speaker && pc.entityRef() == speaker)
							own = true;
				if(own && !text.empty())
					relaySay(source_id, speaker, text);
			} else if(cmd == kClientMsgChat && !sr.atEnd()) {
				string msg;
				sr >> msg;
				if(!msg.empty()) {
					if(msg.size() > 256)
						msg.resize(256);
					const GameClient *c = client(source_id);
					string nick = (c && !c->nick_name.empty()) ? c->nick_name :
																 format("Player%", source_id);
					bool admin_cmd = msg == "/start" || msg.compare(0, 6, "/kick ") == 0 ||
									 msg.compare(0, 5, "/ban ") == 0 ||
									 msg.compare(0, 7, "/unban ") == 0 ||
									 msg.compare(0, 9, "/password") == 0;
					if(admin_cmd && m_is_admin_callback && m_is_admin_callback(source_id)) {
						// The GUI host's own client (see ServerConfig::m_local_admin)
						if(msg.compare(0, 9, "/password") == 0)
							sendSystemMessage(source_id, changePassword(msg));
						else if(msg == "/start")
							startGame(source_id);
						else
							sendChatMessage(msg);
					} else if(msg.compare(0, 9, "/password") == 0) {
						sendSystemMessage(source_id, "Only the server host can change the password.");
					} else if(msg == "/spec") {
						ClientInfo &info = m_client_infos[source_id];
						info.is_spectator = !info.is_spectator;
						if(info.is_spectator) {
							if(info.in_vehicle)
								dismountClient(source_id, false);
							dropClientFlags(source_id, nullptr);
							dropClientScavengerTags(source_id, nullptr);
							if(auto cit = m_clients.find(source_id); cit != m_clients.end()) {
								for(auto &pc : cit->second.pcs) {
									if(pc.entityRef()) {
										m_world.removeEntity(pc.entityRef());
										pc.setEntityRef(EntityRef());
									}
								}
								replicateClient(source_id);
							}
							info.is_respawning = false;
							string line = format("% is now spectating.", nick);
							pushChatLine(m_chat_log, line);
							broadcastChatLine(line);
							if(m_turn_based && m_active_turn_client == source_id)
								advanceTurn();
						} else {
							info.is_respawning = true;
							info.next_respawn_time = 0.25;
							string line = format("% joined the match.", nick);
							pushChatLine(m_chat_log, line);
							broadcastChatLine(line);
						}
						replicateClientInfo(source_id, -1);
					} else if(msg.compare(0, 6, "/team ") == 0) {
						bool lobby_choice = !m_options.allow_team_changes && hasLivingPC(source_id);
						if(!isTeamMode()) {
							sendSystemMessage(source_id,
											  "Team switching is only available in team modes.");
						} else if(lobby_choice) {
							// net.allowTeamChanges off: teams are fixed once the squad has spawned
							sendSystemMessage(source_id, "Team changes are not allowed on this server.");
						} else {
							string arg = msg.substr(6);
							int new_team = -1;
							// "/team auto": the lobby's Auto-Select entry (drops the pick)
							bool auto_team = toLower(arg) == "auto";
							if(auto_team) {
								m_team_overrides.erase(source_id);
								new_team = clientTeamFaction(source_id);
							} else if(arg == "red" || arg == "Red")
								new_team = 0;
							else if(arg == "blue" || arg == "Blue")
								new_team = 1;
							else if(arg.size() == 1 && arg[0] >= '0' && arg[0] <= '9')
								new_team = arg[0] - '0';
							if(new_team >= teamCount())
								new_team = -1;
							for(int t = 0; t < teamCount() && new_team < 0; t++)
								if(toLower(arg) == toLower(teamDisplayName(t)))
									new_team = t;
							if(new_team < 0) {
								string names;
								for(int t = 0; t < teamCount(); t++)
									names += (t ? string(", ") : string()) + toString(t) + " " + teamDisplayName(t);
								sendSystemMessage(source_id,
												  format("Usage: /team 0..% (%)", teamCount() - 1,
														 names));
							} else {
								if(!auto_team)
									m_team_overrides[source_id] = new_team;
								ClientInfo &info = m_client_infos[source_id];
								info.team_id = new_team;
								if(info.in_vehicle)
									dismountClient(source_id, false);
								dropClientFlags(source_id, nullptr);
								dropClientScavengerTags(source_id, nullptr);
								if(auto cit = m_clients.find(source_id); cit != m_clients.end()) {
									for(auto &pc : cit->second.pcs) {
										if(pc.entityRef()) {
											m_world.removeEntity(pc.entityRef());
											pc.setEntityRef(EntityRef());
										}
									}
									replicateClient(source_id);
								}
								if(!info.is_spectator) {
									info.is_respawning = true;
									info.next_respawn_time = 0.25;
								}
								replicateClientInfo(source_id, -1);
								string line = format("% switched to % Team.", nick,
													 teamDisplayName(new_team));
								pushChatLine(m_chat_log, line);
								broadcastChatLine(line);
							}
						}
					} else if(msg.compare(0, 7, "/class ") == 0) {
						string query = msg.substr(7);
						string qlower;
						qlower.reserve(query.size());
						for(char ch : query)
							qlower.push_back((char)std::tolower((unsigned char)ch));
						int found_id = -1;
						bool is_num = !query.empty();
						for(char ch : query)
							if(ch < '0' || ch > '9')
								is_num = false;
						if(is_num) {
							int cand = atoi(query.c_str());
							if(CharacterClass::isValidId(cand))
								found_id = cand;
						}
						if(found_id < 0) {
							for(int i = 0; i < CharacterClass::count(); i++) {
								string cname = CharacterClass::get(i).name();
								string clower;
								clower.reserve(cname.size());
								for(char ch : cname)
									clower.push_back((char)std::tolower((unsigned char)ch));
								if(clower == qlower || clower.find(qlower) != string::npos) {
									found_id = i;
									break;
								}
							}
						}
						if(found_id < 0) {
							sendSystemMessage(source_id, format("Unknown class '%'.", query));
						} else {
							int total_cost = estimateClassCost(found_id); // per character
							if(total_cost > m_point_budget) {
								sendSystemMessage(
									source_id,
									format("Class '%' exceeds point budget (% / % pts).",
										   CharacterClass::get(found_id).name(), total_cost,
										   m_point_budget));
							} else if(auto cit = m_clients.find(source_id); cit != m_clients.end()) {
								for(auto &pc : cit->second.pcs)
									pc.setClassId(found_id);
								replicateClient(source_id);
								sendSystemMessage(
									source_id,
									format("Class set to '%' (% / % pts). Applies on respawn.",
										   CharacterClass::get(found_id).name(), total_cost,
										   m_point_budget));
							}
						}
					} else if(msg == "/ready") {
						ClientInfo &info = m_client_infos[source_id];
						info.is_ready = !info.is_ready;
						int ready_count = 0, total_count = 0;
						for(const auto &cit : m_clients) {
							auto ci = m_client_infos.find(cit.first);
							if(ci != m_client_infos.end() && ci->second.is_spectator)
								continue;
							total_count++;
							if(ci != m_client_infos.end() && ci->second.is_ready)
								ready_count++;
						}
						string line = format("% is % (%/%)", nick,
											 info.is_ready ? "READY" : "NOT READY", ready_count,
											 total_count);
						pushChatLine(m_chat_log, line);
						broadcastChatLine(line);
						replicateClientInfo(source_id, -1);
					} else if(msg == "/start") {
						sendSystemMessage(source_id, "Only the server host can use /start.");
					} else if(msg == "/endturn") {
						if(!m_turn_based)
							sendSystemMessage(source_id, "Turn-based mode is not enabled.");
						else if(source_id != m_active_turn_client)
							sendSystemMessage(source_id, "It is not your turn.");
						else
							advanceTurn();
					} else if(msg.compare(0, 6, "/kick ") == 0 || msg.compare(0, 5, "/ban ") == 0 ||
							  msg.compare(0, 7, "/unban ") == 0) {
						sendSystemMessage(source_id, "Only the server host can use admin commands.");
					} else if(msg.compare(0, 3, "/t ") == 0) {
						string payload = msg.substr(3);
						if(!payload.empty()) {
							if(!isTeamMode()) {
								sendSystemMessage(source_id,
												  "Team chat is only available in team modes.");
							} else {
								int team_faction = clientTeamFaction(source_id);
								// Retail Shift+Enter: "Team:Name: text", own team only
								string line = format("Team:%: %", nick, payload);
								if(team_faction == hostTeamFaction())
									pushChatLine(m_chat_log, line);
								sendTeamChatLine(team_faction, line);
							}
						}
					} else {
						// Retail Shout (Enter) and lobby chat: "Name: text" to all. "/w name ..."
						// is not parsed (retail5 R5.6): it goes out literally like any line
						string line = format("%: %", nick, msg);
						pushChatLine(m_chat_log, line);
						broadcastChatLine(line);
					}
				}
			}
		}
	} else
		GameModeServer::onMessage(sr, msg_type, source_id);
}

void DeathMatchServer::replicateClientInfo(int client_id, int target_id) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	encodeInt(temp, client_id);
	ClientInfo &info = m_client_infos[client_id];
	info.team_auto = m_team_overrides.find(client_id) == m_team_overrides.end();
	info.is_host = m_is_admin_callback && m_is_admin_callback(client_id);
	info.save(temp);
	m_world.sendMessage(temp.data(), target_id);
}

void DeathMatchServer::onClientConnected(int client_id, const string &nick_name) {
	GameModeServer::onClientConnected(client_id, nick_name);
	ClientInfo info;
	bool carried = false;
	if(auto it = m_carry.clients.find(client_id); it != m_carry.clients.end()) {
		// Back from a mission reload: the squad, sheets and team of the last game
		GameClient gc = std::move(it->second);
		gc.nick_name = nick_name;
		m_clients[client_id] = std::move(gc);
		m_carry.clients.erase(it);
		if(auto dit = m_carry.soldier_defs.find(client_id); dit != m_carry.soldier_defs.end())
			m_soldier_defs[client_id] = dit->second;
		if(auto tit = m_carry.team_overrides.find(client_id); tit != m_carry.team_overrides.end())
			m_team_overrides[client_id] = tit->second;
		info.is_spectator = m_carry.spectators.count(client_id) > 0;
		replicateClient(client_id, -1);
		carried = true;
	}
	// Retail game_setup_panel: a player who joins a hosted game in progress waits for its end
	info.is_waiting = m_hosted && !carried && !m_lobby && !m_match_over;
	info.team_id = clientTeamFaction(client_id);
	info.max_pcs = m_squad_size;
	m_client_infos[client_id] = info;
	m_client_join_time[client_id] = m_server_clock;
	replicateClientInfo(client_id, -1);
	for(const auto &it : m_client_infos)
		replicateClientInfo(it.first, client_id);
	replicateMatchState(client_id);
	replicateGameSetup(client_id);
}

void DeathMatchServer::receiveSoldierDefs(int client_id, MemoryStream &sr) {
	int count = decodeInt(sr);
	if(count <= 0 || count > m_squad_size) {
		sendSystemMessage(client_id, "Squad size exceeds server limit!");
		return;
	}
	vector<CustomSoldierDef> defs(count);
	for(auto &def : defs) {
		if(sr.atEnd())
			return;
		loadSoldier(sr, def);
		// Level HP: the pool's for a premade, plus what the levels gained on the review sheet
		// can give (Level +, fin22); never more than the sheet's END / Lifegiver allow
		const CustomSoldierDef *premade = findPremade(def);
		{
			int base_hp = premade ? premade->hp_bonus : 0, base_xp = premade ? premade->xp : 0;
			int gained = mpMaxLevelHP(def, mpLevelForXP(def.xp)) -
						 mpMaxLevelHP(def, mpLevelForXP(min(base_xp, def.xp)));
			def.hp_bonus = clamp(def.hp_bonus, base_hp, base_hp + max(0, gained));
		}
		// Kit stack counts and values come from the pool too (unit cost 0x4d8230)
		mpApplyKitStacks(def);
		// ui24: the portrait is a retail creator choice or a premade's own
		def.portrait = premade && def.portrait.empty() ? premade->portrait : mpValidPortrait(def);
		if(!m_options.custom_chars && !premade && !mpPremadePool().empty()) {
			sendSystemMessage(client_id,
							  "Custom characters are not allowed on this server; pick premade "
							  "characters.");
			return;
		}
		// Custom characters follow the retail creator's racial SPECIAL limits and point pool
		// (a leveled premade keeps retail's SPECIAL, ui26)
		// ui27: a premade's base SPECIAL is its pool entry's (+ the sheet's Gain perks); a
		// custom one's is checked with the current values that follow from it
		if(const CustomSoldierDef *origin = premade ? premade : premadeSpecialOrigin(def)) {
			int creator[7];
			mpCreatorSpecial(def, creator);
			for(int i = 0; i < CustomSoldierDef::kNumSpecial; i++)
				def.base_special[i] = origin->base_special[i] + def.special[i] - creator[i];
		} else if(string err = mpSpecialError(def); !err.empty()) {
			sendSystemMessage(client_id, format("Invalid character %: %", def.name, err));
			return;
		}
		// retail5 R5.6: with Custom Characters off the "store" is the RECRUITS screen only;
		// recruits come with their own kit and there is no equipment step
		if(!m_options.custom_chars && premade && mpStoreChanged(def)) {
			sendSystemMessage(client_id, format("% must keep the recruit's own equipment.", def.name));
			return;
		}
		if(string bad = mpInvalidItem(def); !bad.empty()) {
			sendSystemMessage(client_id, format("% is not sold in the multiplayer store.", bad));
			return;
		}
		if(mpSoldierCost(def) > m_point_budget) {
			sendSystemMessage(client_id, format("You must choose a squad with less than % points.",
												m_point_budget));
			return;
		}
	}
	m_soldier_defs[client_id] = std::move(defs);
	for(auto it = m_pc_xp.begin(); it != m_pc_xp.end();) // a new squad starts from its sheets
		it = it->first.first == client_id ? m_pc_xp.erase(it) : std::next(it);
	m_kill_xp_pool.erase(client_id);
	if(auto cit = m_clients.find(client_id); cit != m_clients.end())
		for(int i = 0; i < (int)cit->second.pcs.size(); i++)
			applySoldierDef(PCIndex(client_id, i), true);
	sendPcState(client_id);
}

ActorInventory DeathMatchServer::pcInventory(const PCIndex &index,
											const PlayableCharacter &pc) const {
	// Retail items from the soldier's sheet (premade kit + MP store); the class kit only for a PC
	// sent without a sheet. A sheet with no items spawns with nothing: the pool's Deathclaw
	// (mp_dc04) and dog (mp_dg01) have an empty .chr kit and fight with claws / bite (mp14).
	auto it = m_soldier_defs.find(index.client_id);
	const CustomSoldierDef *sheet = nullptr;
	if(it != m_soldier_defs.end() && index.pc_id >= 0 && index.pc_id < (int)it->second.size())
		sheet = &it->second[index.pc_id];
	return mpSpawnInventory(sheet, pc.character().proto().id,
							sheet ? ActorInventory() : pc.characterClass().inventory(true));
}

const CustomSoldierDef *DeathMatchServer::soldierDef(EntityRef ref) const {
	PCIndex idx = findPC(ref);
	if(idx.client_id < 0)
		return nullptr;
	// The sheet with this game's level-up spending
	if(auto xit = m_pc_xp.find({idx.client_id, idx.pc_id});
	   xit != m_pc_xp.end() && xit->second.has_game_def)
		return &xit->second.game_def;
	auto it = m_soldier_defs.find(idx.client_id);
	if(it == m_soldier_defs.end() || idx.pc_id < 0 || idx.pc_id >= (int)it->second.size())
		return nullptr;
	return &it->second[idx.pc_id];
}

void DeathMatchServer::applySoldierDef(const PCIndex &index, bool keep_damage) {
	auto it = m_soldier_defs.find(index.client_id);
	if(it == m_soldier_defs.end() || index.pc_id < 0 || index.pc_id >= (int)it->second.size())
		return;
	const PlayableCharacter *pc = this->pc(index);
	Actor *actor = pc ? m_world.refEntity<Actor>(pc->entityRef()) : nullptr;
	if(!actor || actor->isDead())
		return;
	int max_hp = soldierMaxHitPoints(it->second[index.pc_id]);
	if(auto xit = m_pc_xp.find({index.client_id, index.pc_id}); xit != m_pc_xp.end()) {
		if(xit->second.has_game_def) // Gain Strength / Endurance taken in this game
			max_hp = soldierMaxHitPoints(xit->second.game_def);
		max_hp += xit->second.level_hp; // level-ups of this game
	}
	max_hp += mpEffectMaxHPDelta(actor->ref()); // running chems (EN, maxHitPoints)
	int damage = keep_damage ? max(0, actor->maxHitPoints() - actor->hitPoints()) : 0;
	actor->setMaxHitPoints(max_hp);
	actor->setHitPoints(max(1, max_hp - damage));
}

void DeathMatchServer::onClientDisconnected(int client_id) {
	m_soldier_defs.erase(client_id);
	for(auto it = m_pc_xp.begin(); it != m_pc_xp.end();)
		it = it->first.first == client_id ? m_pc_xp.erase(it) : std::next(it);
	if(auto it = m_client_infos.find(client_id); it != m_client_infos.end() && it->second.in_vehicle)
		dismountClient(client_id, true);
	dropClientFlags(client_id, nullptr);
	dropClientScavengerTags(client_id, nullptr);
	GameModeServer::onClientDisconnected(client_id);
	m_client_infos.erase(client_id);
	m_team_overrides.erase(client_id);
	m_sentry_sent.erase(client_id);
	m_vehicle_drivers.erase(client_id);
	m_vehicle_driver_last_hp.erase(client_id);
	m_vehicle_ram_cooldowns.erase(client_id);
	m_vehicle_reboard_cooldowns.erase(client_id);
	m_vehicle_sync_timers.erase(client_id);
	m_vehicle_last_pos.erase(client_id);
	if(auto sit = s_scavenger_scored_clients.find(this); sit != s_scavenger_scored_clients.end()) {
		for(auto &tag_entry : sit->second)
			tag_entry.second.erase(client_id);
	}
	if(m_turn_based && m_active_turn_client == client_id)
		advanceTurn();
}

DeathMatchClient::DeathMatchClient(World &world, int client_id, const string &nick_name)
	: GameModeClient(world, client_id, nick_name) {
	s_dm_client_join_state[this] = DmClientJoinState{};
}

void DeathMatchClient::tick(double time_diff) {
	GameModeClient::tick(time_diff);

	if(m_current_info.is_respawning)
		m_current_info.next_respawn_time -= time_diff;
	if(m_current_info.vehicle_cannon_cooldown > 0.0f) {
		m_current_info.vehicle_cannon_cooldown =
			max(0.0f, m_current_info.vehicle_cannon_cooldown - float(time_diff));
	}
	for(auto &it : m_client_infos) {
		if(it.second.vehicle_cannon_cooldown > 0.0f) {
			it.second.vehicle_cannon_cooldown =
				max(0.0f, it.second.vehicle_cannon_cooldown - float(time_diff));
		}
	}
	if(!m_match_over && m_match_time_limit > 0.0)
		m_match_elapsed = min(m_match_time_limit, m_match_elapsed + time_diff);
	if(m_match_over && m_rematch_timer > 0.0)
		m_rematch_timer = max(0.0, m_rematch_timer - time_diff);
	if(m_turn_based && !m_match_over && m_turn_timer > 0.0 && m_options.turn_time_limit > 0)
		m_turn_timer = max(0.0, m_turn_timer - time_diff);
	// CONNECTING closes on the start message (0xce, client 0x632c50 sets session+0x24d) once
	// the own squad is in the world; a squad that joins without a hold closes it on spawn
	if(!m_connect_closed && m_gate.started && !m_current.pcs.empty())
		for(const auto &pc : m_current.pcs)
			if(const Actor *actor = m_world.refEntity<Actor>(pc.entityRef()); actor && !actor->isDead())
				m_connect_closed = true;
	if(m_lobby || m_match_over)
		m_connect_closed = false;
	// The world clock runs between the server's match states as on the server (tickClock)
	if(!m_lobby && !m_all_games_played && !m_match_over) {
		if(!m_turn_based)
			m_clock.realTime(time_diff);
		m_world.setRetailClock(m_clock.clock_ms);
		m_world.updateRetailLight(m_clock.clock_ms, time_diff);
	}
}

void DeathMatchClient::onMessage(MemoryStream &sr, MessageId msg_type, int source_id) {
	if(msg_type == MessageId::update_client_info) {
		int client_id = decodeInt(sr);
		if(client_id == kServerMsgMatchState) {
			if(!sr.atEnd()) {
				sr.unpack(m_is_team_mode, m_match_time_limit, m_match_elapsed, m_team_scores[0],
						  m_team_scores[1], m_match_over, m_rematch_timer);
				sr >> m_winner_text;
				sr.unpack(m_winner_team, m_winner_client);
				int flag_count = decodeInt(sr);
				m_ctf_flags.clear();
				if(flag_count > 0 && flag_count <= 8) {
					m_ctf_flags.reserve(flag_count);
					for(int i = 0; i < flag_count && !sr.atEnd(); i++) {
						CtfFlag f;
						sr.unpack(f.team, f.home_pos, f.pos, f.carrier_client, f.at_home,
								  f.dropped_timer);
						m_ctf_flags.push_back(f);
					}
				}
				if(!sr.atEnd())
					sr.unpack(m_turn_based, m_active_turn_client, m_turn_timer, m_point_budget);
				if(!sr.atEnd())
					sr.unpack(m_active_turn_ap);
				if(!sr.atEnd()) {
					int tag_count = decodeInt(sr);
					m_scavenger_tags.clear();
					if(tag_count > 0 && tag_count <= 64) {
						m_scavenger_tags.reserve(tag_count);
						for(int i = 0; i < tag_count && !sr.atEnd(); i++) {
							ScavengerTag tag;
							sr.unpack(tag.id, tag.pos, tag.carrier_client, tag.last_owner_client,
									  tag.collected);
							m_scavenger_tags.push_back(tag);
						}
					}
				}
				if(!sr.atEnd()) {
					m_options.load(sr);
					sr.unpack(m_lighting_hour, m_all_games_played);
					if(!m_clock_synced) {
						m_clock.start(m_lighting_hour);
						m_world.setRetailClock(m_clock.clock_ms);
					}
				}
				if(!sr.atEnd()) {
					m_team_count = clamp(decodeInt(sr), 2, mp_max_teams);
					for(int t = 2; t < mp_max_teams && !sr.atEnd(); t++)
						m_team_scores[t] = decodeInt(sr);
				}
				if(!sr.atEnd())
					sr.unpack(m_hosted, m_lobby);
				if(!sr.atEnd()) {
					i64 clock = 0;
					sr.unpack(clock);
					if(clock < m_clock.clock_ms - 60000 || !m_clock_synced)
						m_world.resetRetailLight(); // a new game's map start
					m_clock.clock_ms = clock;
					m_clock_synced = true;
					m_world.setRetailClock(clock);
				}
				if(!sr.atEnd()) {
					sr.unpack(m_gate.released, m_gate.started);
					if(!m_gate.started)
						m_connect_closed = false; // a new held game: CONNECTING again
				}
				if(!sr.atEnd()) {
					sr.unpack(m_tb_mode);
					m_active_turn_unit.load(sr);
				}
				s_dm_client_join_state[this].has_match_state = true;
			}
		} else if(client_id == kServerMsgGameSetup) {
			if(!sr.atEnd())
				m_setup.load(sr);
		} else if(client_id == kServerMsgPcState) {
			int count = clamp(decodeInt(sr), 0, 6);
			vector<PcSheet> sheets(count);
			for(auto &sheet : sheets) {
				if(sr.atEnd())
					break;
				sheet.ref.load(sr);
				sr.unpack(sheet.xp, sheet.level, sheet.skill_points, sheet.perk_points);
				loadSoldier(sr, sheet.def);
			}
			if(!sr.atEnd())
				m_steal_caught = decodeInt(sr);
			for(auto &sheet : sheets) {
				if(sr.atEnd())
					break;
				if(!decodeInt(sr))
					continue;
				for(int &d : sheet.special_delta)
					d = decodeInt(sr);
				for(int &d : sheet.skill_delta)
					d = decodeInt(sr);
				sr >> sheet.effects;
			}
			m_pc_sheets = std::move(sheets);
		} else if(client_id == kServerMsgSentry) {
			int count = clamp(decodeInt(sr), 0, 6);
			std::map<EntityRef, SentryView> views;
			for(int i = 0; i < count && !sr.atEnd(); i++) {
				EntityRef ref;
				ref.load(sr);
				SentryView view;
				view.mode = clamp(decodeInt(sr), 0, 2);
				view.threshold = clamp(decodeInt(sr), 0, sentry_threshold_count - 1);
				int flags = decodeInt(sr);
				view.alert = flags & 1;
				view.armed = flags & 2;
				view.ap = clamp(decodeInt(sr), -1, 99);
				view.max_ap = clamp(decodeInt(sr), -1, 99);
				views[ref] = view;
			}
			m_sentry_views = std::move(views);
		} else if(client_id == kServerMsgSay) {
			if(!sr.atEnd()) {
				int speaker_client = decodeInt(sr);
				string nick, text;
				EntityRef speaker;
				sr >> nick;
				speaker.load(sr);
				sr >> text;
				// Retail client 0x632fe2: a unit this world has gets the floating text
				// (ClientWindow 0x4776e0); otherwise the line goes to the chat log (0x6330a0)
				if(m_world.refEntity<Actor>(speaker)) {
					if(m_say_events.size() < 64)
						m_say_events.push_back({speaker_client, speaker, text});
				} else if(!text.empty())
					pushChatLine(m_chat_log, format("%: %", nick, text));
			}
		} else if(client_id == kServerMsgChat) {
			if(!sr.atEnd()) {
				string line;
				sr >> line;
				if(line == locale::get("net_playersReady", "Not all players were ready")) {
					if(m_notice_boxes.size() < 8)
						m_notice_boxes.push_back(line);
				} else if(!line.empty())
					pushChatLine(m_chat_log, line);
			}
		} else if(client_id >= 0) {
			ClientInfo new_info;
			new_info.load(sr);
			m_client_infos[client_id] = new_info;
			if(client_id == m_current_id) {
				m_current_info = new_info;
				m_max_pcs = clamp(new_info.max_pcs, 1, 6);
				s_dm_client_join_state[this].has_client_info = true;
			}
		}

		auto &join_state = s_dm_client_join_state[this];
		if(s_pending_mp_squad.active && !join_state.applied && join_state.has_client_info &&
		   join_state.has_match_state) {
			join_state.applied = true;
			PendingMpSquad pending = std::move(s_pending_mp_squad);
			s_pending_mp_squad.active = false;
			s_pending_mp_squad.squad.clear();

			// Custom Characters off (mp12, R5.6): the squad is hired on the in-game RECRUITS
			// screen and the team picked in the lobby (Auto-Select by default)
			if(m_options.custom_chars)
				submitSquad(pending.squad, pending.preferred_team);
		}
	} else
		GameModeClient::onMessage(sr, msg_type, source_id);
}

int DeathMatchClient::submitSquad(const vector<CustomSoldierDef> &squad, int preferred_team) {
	if(m_is_team_mode && m_current_info.team_id != preferred_team)
		sendChatMessage(format("/team %", preferred_team));
	if(!m_current.pcs.empty())
		return 0;

	std::set<string> used_names;
	vector<CustomSoldierDef> sent_defs;
	vector<PlayableCharacter> new_pcs;
	int max_units = min(m_max_pcs, (int)squad.size());
	for(int i = 0; i < max_units; i++) {
		const auto &s = squad[i];
		string proto = resolveSoldierActorProto(s);
		int class_id = resolveSoldierClassId(s, proto, m_point_budget); // per character (1.27)
		if(class_id < 0)
			break;

		// A premade recruit plays under its characters.txt name with its own portrait (retail
		// HUD: "Jax", r5_mpA_scores)
		const CustomSoldierDef *premade = findPremade(s);
		string name = premade && s.name == premade->name ? mpRecruitName(*premade) :
					  s.name.empty()						   ? format("Soldier_%", i + 1) :
																 s.name;
		if((int)name.size() > Character::max_name_size)
			name.resize(Character::max_name_size);
		if(used_names.count(name)) {
			string suffix = format("_%", i + 1);
			if((int)(name.size() + suffix.size()) > Character::max_name_size)
				name.resize(max(0, Character::max_name_size - (int)suffix.size()));
			name += suffix;
		}
		used_names.insert(name);

		auto icons = Character::findIcons(proto);
		string icon = icons.empty() ? string("CORE_prefab2") : icons[i % icons.size()];
		if(premade) // every pool soldier has gui/char/<file> (data/mp_pool.xml)
			icon = mpRecruitFile(*premade);
		Character chr(name, icon, proto);
		chr.setColors(soldierColors(s)); // premade .ent colours / CharCreate HAIR, SKIN, OTHER
		new_pcs.emplace_back(chr, class_id);
		sent_defs.push_back(s);
		sent_defs.back().name = name;
	}
	// The server keeps each soldier's SPECIAL / skills / perks and retail kit (catalogue §6.5);
	// sent before the PCs so that their first spawn already uses the kit
	if(!sent_defs.empty()) {
		m_own_defs = sent_defs;
		auto temp = memorySaver();
		temp << MessageId::update_client_info;
		temp.pack(kClientMsgSoldierDefs);
		encodeInt(temp, (int)sent_defs.size());
		for(const auto &def : sent_defs)
			saveSoldier(temp, def);
		m_world.sendMessage(temp.data());
	}
	int added = 0;
	for(auto &pc : new_pcs)
		added += addPC(pc) ? 1 : 0;
	return added;
}

bool DeathMatchClient::hasJoined() const {
	auto it = s_dm_client_join_state.find(this);
	return it != s_dm_client_join_state.end() && it->second.has_client_info &&
		   it->second.has_match_state;
}

void DeathMatchClient::onClientDisconnected(int client_id) {
	GameModeClient::onClientDisconnected(client_id);
	m_client_infos.erase(client_id);
}

vector<ReplicatedVehicle> DeathMatchClient::activeVehicles() const {
	vector<ReplicatedVehicle> out;
	for(const auto &it : m_client_infos) {
		int client_id = it.first;
		const ClientInfo &info = it.second;
		if(!info.in_vehicle)
			continue;
		const GameClient *c = client(client_id);
		if(!c)
			continue;
		const Actor *driver = nullptr;
		for(const auto &pc : c->pcs) {
			const Actor *cand = m_world.refEntity<Actor>(pc.entityRef());
			if(cand && !cand->isDead()) {
				driver = cand;
				break;
			}
		}
		if(!driver)
			continue;
		string vtype = info.vehicle_type.empty() ? string("Hummer") : info.vehicle_type;
		out.push_back(ReplicatedVehicle{client_id, vtype, driver->pos(), info.vehicle_angle,
										info.vehicle_hp, info.vehicle_seat, info.vehicle_id,
										vehicleHasCannon(vtype), info.vehicle_cannon_cooldown});
	}
	return out;
}

bool DeathMatchClient::fireClientVehicleCannon(int client_id, const float3 &target_pos) {
	int target_client = client_id < 0 ? m_current_id : client_id;
	if(target_client != m_current_id)
		return false;
	if(!m_current_info.in_vehicle || m_current_info.vehicle_cannon_cooldown > 0.0f)
		return false;
	string vtype =
		m_current_info.vehicle_type.empty() ? string("Hummer") : m_current_info.vehicle_type;
	if(!vehicleHasCannon(vtype))
		return false;

	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgFireVehicleCannon, target_pos);
	m_world.sendMessage(temp.data());

	m_current_info.vehicle_cannon_cooldown = 2.5f;
	if(auto it = m_client_infos.find(m_current_id); it != m_client_infos.end())
		it->second.vehicle_cannon_cooldown = 2.5f;
	return true;
}

bool DeathMatchClient::dismountClientVehicle(int client_id) {
	int target_client = client_id < 0 ? m_current_id : client_id;
	if(target_client != m_current_id)
		return false;
	if(!m_current_info.in_vehicle)
		return false;

	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgDismountVehicle);
	m_world.sendMessage(temp.data());

	m_current_info.in_vehicle = false;
	m_current_info.vehicle_seat = 0;
	m_current_info.vehicle_id = 0;
	m_current_info.vehicle_cannon_cooldown = 0.0f;
	if(auto it = m_client_infos.find(m_current_id); it != m_client_infos.end()) {
		it->second.in_vehicle = false;
		it->second.vehicle_seat = 0;
		it->second.vehicle_id = 0;
		it->second.vehicle_cannon_cooldown = 0.0f;
	}
	return true;
}

int DeathMatchClient::clientTeam(int client_id) const {
	auto it = m_client_infos.find(client_id);
	if(it != m_client_infos.end())
		return it->second.team_id;
	return m_is_team_mode ? client_id % max(2, m_team_count) : 0;
}

bool DeathMatchClient::visionRefs(vector<EntityRef> &out) const {
	out.clear();
	if(m_options.line_of_sight == 2)
		return false;
	const int my_team = clientTeam(m_current_id);
	auto addLiving = [&](int client_id) {
		auto it = m_clients.find(client_id);
		if(it == m_clients.end())
			return;
		for(const auto &pc : it->second.pcs) {
			const Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
			if(actor && !actor->isDead())
				out.push_back(pc.entityRef());
		}
	};
	auto addAllies = [&] {
		if(!m_is_team_mode)
			return;
		for(const auto &it : m_clients)
			if(it.first != m_current_id && clientTeam(it.first) == my_team)
				addLiving(it.first);
	};
	addLiving(m_current_id);
	if(m_options.line_of_sight == 1)
		addAllies();
	if(out.empty() || m_current_info.is_spectator) {
		// Observer: allies only with "team observer", otherwise free camera
		if(!m_options.team_observer)
			return false;
		out.clear();
		addAllies();
	}
	return true;
}

void DeathMatchClient::sendSay(EntityRef speaker, const string &text) {
	if(text.empty())
		return;
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgSay);
	speaker.save(temp);
	temp << (text.size() > 256 ? text.substr(0, 256) : text);
	m_world.sendMessage(temp.data());
}

void DeathMatchClient::sendChatMessage(const string &msg) {
	if(msg.empty())
		return;
	string trimmed = msg.size() > 256 ? msg.substr(0, 256) : msg;
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgChat);
	temp << trimmed;
	m_world.sendMessage(temp.data());
}

bool DeathMatchClient::isClientTeamAuto(int client_id) const {
	auto it = m_client_infos.find(client_id);
	return it == m_client_infos.end() || it->second.team_auto;
}

bool DeathMatchClient::isClientHost(int client_id) const {
	auto it = m_client_infos.find(client_id);
	return it != m_client_infos.end() && it->second.is_host;
}

bool DeathMatchClient::isClientReady(int client_id) const {
	auto it = m_client_infos.find(client_id);
	return it != m_client_infos.end() && it->second.is_ready;
}

bool DeathMatchClient::isClientWaiting(int client_id) const {
	auto it = m_client_infos.find(client_id);
	return it != m_client_infos.end() && it->second.is_waiting;
}

static float ctbMaxAP(const Actor &actor);

string DeathMatchServer::useMedicalSkill(int client_id, EntityRef medic_ref, EntityRef patient_ref,
										 int skill_id) {
	// Retail First Aid (0x57a0aa) / Doctor (0x57ab00) on the MP server, the same rules as the
	// campaign (SinglePlayerMode::useMedicalSkill). The patient's bandage counter (actor+0x285)
	// lives in m_pc_state; the server's natural healing takes it down again.
	bool doctor = skill_id == int(SkillId::doctor);
	// Repair on a unit (0x579a0b): only on a non-living one (robots); it then takes the First
	// Aid path with the Repair skill and needs a repair item (log_repairRequiresItem, 0x57b12f).
	// On a living unit the skill is refused without a message (result flag 0x40, 0x57b20a).
	bool repair = skill_id == int(SkillId::repair);
	if((!doctor && !repair && skill_id != int(SkillId::first_aid)) || m_match_over || m_lobby)
		return "";
	if(auto ci = m_client_infos.find(client_id);
	   ci != m_client_infos.end() && (ci->second.is_spectator || ci->second.is_waiting))
		return "";
	auto cit = m_clients.find(client_id);
	if(cit == m_clients.end())
		return "";
	bool owns = false;
	for(const auto &pc : cit->second.pcs)
		owns |= pc.entityRef() == medic_ref;
	Actor *medic = m_world.refEntity<Actor>(medic_ref);
	Actor *target = m_world.refEntity<Actor>(patient_ref);
	if(!owns || !medic || !target || medic->isDead() || target->isDead() || target->isDying())
		return "";
	if(repair && target->isOrganic())
		return "";
	if(distance(medic->pos().xz(), target->pos().xz()) > 30.0f)
		return "Too far away.";
	const SoldierRPG *rpg = medic->combatSheet();
	if(!rpg)
		return "";

	string user = combat_text::actorName(medic), thing = combat_text::actorName(target);
	if(const CustomSoldierDef *def = soldierDef(medic_ref))
		user = def->name;
	if(const CustomSoldierDef *def = soldierDef(patient_ref))
		thing = def->name;
	auto reason = [&](const char *key, const char *fallback, int amount = 0,
					  const string &location = {}) {
		string text = locale::get(("log_" + string(key)).c_str(), fallback);
		auto put = [&](const string &tag, const string &val) {
			for(size_t pos; (pos = text.find(tag)) != string::npos;)
				text.replace(pos, tag.size(), val);
		};
		put("<user>", user);
		put("<thing>", thing);
		put("<amount>", std::to_string(amount));
		put("<location_string>", location);
		return text;
	};

	int max_hp = target->maxHitPoints();
	int missing = max(0, max_hp - int(target->hitPoints()));
	MpPcState &tstate = m_pc_state[patient_ref];
	int injuries = target->injuries();
	bool crippled = (injuries & ~int(Actor::injury_winded)) != 0;
	bool needs = missing > 0 || (doctor && (tstate.bandages > 0 || crippled));
	if(!needs)
		return reason("healDoesntNeed", "<thing> does not need healing.");
	if(!doctor && tstate.bandages >= 3)
		return reason("healBandaged", "<thing> is fully Bandaged.");

	// AP: the retail ActionTypes cost, less 2 per Stat! rank. First Aid / Doctor are "long
	// skills": with fewer AP they still run and take all AP (0x5705f4, FINDINGS R3.7)
	float ap = repair ? float(ap_cost::repair()) :
					   float(max(1, (doctor ? ap_cost::doctor() : ap_cost::firstAid()) -
										2 * retailPerkRank(*rpg, "Stat!")));
	if(m_turn_based && ((m_active_turn_client >= 0 && client_id != m_active_turn_client) ||
						!unitOwnTurn(medic_ref)))
		return "";
	{
		// mp29: the medic's own AP in TB too; a long skill with fewer AP takes them all and, in
		// TB, ends the unit's turn (0x5705f4 -> 0x5072c0)
		float &left = unitAPSlot(*medic);
		bool short_ap = left + 0.001f < ap;
		left = max(0.0f, left - ap);
		if(m_turn_based && short_ap)
			endUnitTurn(medic_ref);
	}

	// Kit: First Aid Kit 5 uses, Doctor's Bag 4 (the kit in a hand in retail, 0x548474)
	// The skill's item must be in a hand (0x548474: the action item, the same unit code in MP);
	// it keeps its own uses (per-instance item state). No backpack kit.
	auto &minv = const_cast<ActorInventory &>(medic->inventory());
	if(int hand = minv.findSkillToolHand(repair ? "repair" : doctor ? "doctor" : "firstAid");
	   hand != -1) {
		Item kit = minv.handItem(hand);
		int left = kit.usesLeft() - 1;
		if(left <= 0) {
			minv.consumeHand(hand, 1);
		} else {
			kit.setUsesLeft(left);
			minv.replaceHandItem(hand, kit);
		}
		medic->replicate();
	} else {
		return repair ? reason("repairRequiresItem", "<user> requires a repair item.") :
			   doctor ? reason("healRequiresDoctor", "<user> requires a Doctor item.") :
						reason("healRequiresFirstAid", "<user> requires a Firstaid item.");
	}

	int skill = rpg->skills[skill_id];
	int healer = retailPerkRank(*rpg, "Healer");
	const SoldierRPG *trpg = target->combatSheet();
	// 0x579adc: a Repair on a unit with the Tight Nuts trait (actor+0xd87, trait 23) uses
	// half the Repair skill
	if(repair && trpg)
		skill = retailRepairSkill(skill, retailHasTrait(*trpg, "Tight Nuts"));
	int heal_rate = trpg ? retailDerivedStats(*trpg).heal_rate : 1;
	auto rand01 = [] { return float((std::rand() & 0x7fff) + 1) * (1.0f / 32768.0f); };
	int d100_a = std::rand() % 100 + 1;
	auto roll = retailMedicRoll(*rpg, skill, d100_a, std::rand() % 100 + 1);
	bool success = roll.success, crit = roll.critical; // retail bug S2: crit was always set
	string msg;
	int xp = 0; // retail heal XP (0x57a1d4 ...), to the healer only
	if(!doctor) {
		if(success) {
			int lo, hi;
			retail::firstAidHealRange(skill, healer, crit, lo, hi);
			int v = retail::healRoll(lo, hi, heal_rate, rand01(), rand01());
			target->adjustHitPoints(min(v, missing));
			xp += retailSkillXP(min(v, missing));
			tstate.bandages++;
			msg = int(target->hitPoints()) >= max_hp ?
					  reason("healFull", "<thing> was fully healed.") :
					  reason("heal", "<thing> was healed for <amount> hitpoints.", v);
		} else if(!crit) {
			msg = reason("healFail", "<user> failed to heal <thing>.");
		} else {
			// Critical failure (0x57a2b9): a random location 1..7 is injured unless it is
			int loc = 1 + std::rand() % 7;
			static const int loc_bits[8] = {0,
											Actor::injury_winded,
											Actor::injury_concussed,
											Actor::injury_blinded,
											Actor::injury_right_arm,
											Actor::injury_left_arm,
											0,
											Actor::injury_left_leg};
			int bit = loc_bits[loc];
			bool injured = loc == 6 || (bit && !(injuries & bit));
			if(bit && injured)
				target->addInjuries(bit);
			msg = injured ? reason("healCriticalFail", "<location_string> was injured.", 0,
								   combat_text::locationName("Humanoid", loc)) :
							reason("healFail", "<user> failed to heal <thing>.");
		}
	} else if(success) {
		bool had_bandages = tstate.bandages > 0;
		if(crippled && crit) {
			for(int b = Actor::injury_concussed; b <= Actor::injury_left_leg; b <<= 1)
				xp += (injuries & b) ? 15 : 0; // 15 XP per location
			target->clearInjuries();
			msg = reason("healAllCripples", "Healed all cripples on <thing>.");
		} else if(crippled) {
			// 0x57ab2b: without a critical only the first injured slot (bug S2), 15 XP
			int slot = Actor::firstInjurySlot(injuries);
			target->healInjuries(Actor::injurySlotBit(slot));
			xp += 15;
			msg = reason("healLocation", "<location_string> was healed.", 0,
						 combat_text::locationName("Humanoid", slot));
		}
		if(crit && !had_bandages && !crippled) {
			xp += 30;
			target->adjustHitPoints(missing); // 0x57abc3: full heal (critical only)
			// Retail bug S3: 0x57ac0c decremented unconditionally, so the counter went to -1;
			// fixed: it stops at 0
			tstate.bandages = max(0, tstate.bandages - 1);
			msg = reason("healFull", "<thing> was fully healed.");
		} else {
			tstate.bandages = max(0, tstate.bandages - 1); // bug S3: not below 0
			int lo, hi;
			retail::doctorHealRange(skill, healer, lo, hi);
			int v = retail::healRoll(lo, hi, heal_rate, rand01(), rand01());
			if(min(v, missing) > 0)
				target->adjustHitPoints(min(v, missing));
			xp += retailSkillXP(min(v, missing));
			if(msg.empty())
				msg = int(target->hitPoints()) >= max_hp ?
						  reason("healFull", "<thing> was fully healed.") :
						  reason("heal", "<thing> was healed for <amount> hitpoints.", v);
		}
	} else {
		msg = reason("healFail", "<user> failed to heal <thing>.");
	}
	target->replicate();
	replicateMatchState(-1);
	if(xp > 0)
		addMpXP(medic_ref, xp);
	return msg;
}

int DeathMatchServer::bandages(EntityRef ref) const {
	auto it = m_pc_state.find(ref);
	return it == m_pc_state.end() ? 0 : it->second.bandages;
}

void DeathMatchServer::reportOutOfSync(int client_id) {
	// BOS.exe 0x632c90: each player is reported once; the player itself gets my_out_of_sync,
	// the others out_of_sync with <player> replaced by the name
	if(!m_clients.count(client_id) || !m_out_of_sync.insert(client_id).second)
		return;
	const GameClient *c = client(client_id);
	string nick = c && !c->nick_name.empty() ? c->nick_name : format("Player%", client_id);
	string other = locale::get("out_of_sync", "<player> has gone out of sync.");
	if(auto pos = other.find("<player>"); pos != string::npos)
		other.replace(pos, 8, nick);
	for(const auto &it : m_clients)
		if(it.first != client_id)
			sendSystemMessage(it.first, other);
	pushChatLine(m_chat_log, other);
	sendSystemMessage(client_id,
					  locale::get("my_out_of_sync",
								  "You're game has gone out of sync.  This means that your "
								  "version of events will probably be different to that of the "
								  "host's.  This can be caused for a variety of reasons, including "
								  "hacking or using incompatible mods, either on your machine, or "
								  "the host machine."));
}

void DeathMatchClient::sendMedicalSkill(EntityRef medic, EntityRef patient, int skill_id) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgMedicalSkill);
	medic.save(temp);
	patient.save(temp);
	temp.pack(skill_id);
	m_world.sendMessage(temp.data());
}

const CustomSoldierDef *DeathMatchClient::ownSoldierDef(EntityRef ref) const {
	for(int i = 0; i < (int)m_current.pcs.size() && i < (int)m_own_defs.size(); i++)
		if(m_current.pcs[i].entityRef() == ref)
			return &m_own_defs[i];
	return nullptr;
}

void DeathMatchClient::sendSkill(EntityRef user, EntityRef target, int skill_id) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgSkill);
	user.save(temp);
	target.save(temp);
	temp.pack(skill_id);
	m_world.sendMessage(temp.data());
}

void DeathMatchClient::sendSteal(EntityRef thief, EntityRef victim, int inv_idx, int count,
								  bool plant) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgSteal);
	thief.save(temp);
	victim.save(temp);
	temp.pack(inv_idx, count, int(plant));
	m_world.sendMessage(temp.data());
}

void DeathMatchClient::sendUseHandItem(EntityRef user, int hand) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgUseHandItem);
	user.save(temp);
	temp.pack(hand);
	m_world.sendMessage(temp.data());
}

void DeathMatchClient::sendUseBackpackItem(EntityRef user, int inv_idx, const string &proto_id) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgUseBackpackItem);
	user.save(temp);
	temp.pack(inv_idx);
	temp << proto_id;
	m_world.sendMessage(temp.data());
}

void DeathMatchClient::sendLevelUp(EntityRef pc_ref, const vector<LevelUpAction> &actions) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgLevelUp);
	pc_ref.save(temp);
	encodeInt(temp, (int)actions.size());
	for(const auto &action : actions) {
		encodeInt(temp, action.kind);
		encodeInt(temp, action.skill);
		temp << action.perk;
	}
	m_world.sendMessage(temp.data());
}

const DeathMatchClient::PcSheet *DeathMatchClient::pcSheet(EntityRef ref) const {
	for(const auto &sheet : m_pc_sheets)
		if(sheet.ref == ref)
			return &sheet;
	return nullptr;
}

void DeathMatchServer::sendPcState(int client_id) {
	auto cit = m_clients.find(client_id);
	if(cit == m_clients.end())
		return;
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	encodeInt(temp, kServerMsgPcState);
	int count = min((int)cit->second.pcs.size(), 6);
	encodeInt(temp, count);
	for(int i = 0; i < count; i++) {
		EntityRef ref = cit->second.pcs[i].entityRef();
		ref.save(temp);
		const MpXpState &st = mpXp(PCIndex(client_id, i));
		temp.pack(st.xp, st.level, st.skill_points, st.perk_points);
		const CustomSoldierDef *def = soldierDef(ref);
		saveSoldier(temp, def ? *def : CustomSoldierDef());
	}
	encodeInt(temp, m_steal_caught[client_id]);
	// blk1: the units' timed effects (deltas of the live sheet against the soldier sheet)
	for(int i = 0; i < count; i++) {
		EntityRef ref = cit->second.pcs[i].entityRef();
		const SoldierRPG *live = mpLiveSheet(ref);
		const CustomSoldierDef *def = soldierDef(ref);
		int flag = live && def ? 1 : 0;
		encodeInt(temp, flag);
		if(!flag)
			continue;
		const int live_special[7] = {live->str, live->per, live->end, live->cha,
									 live->intel, live->agi, live->lck};
		for(int s = 0; s < 7; s++)
			encodeInt(temp, live_special[s] - def->special[s]);
		for(int s = 0; s < 18; s++)
			encodeInt(temp, live->skills[s] - (s < CustomSoldierDef::kNumSkills ? def->skills[s] : 0));
		temp << serializeTimedEffects(live->timed_effects);
	}
	m_world.sendMessage(temp.data(), client_id);
}

void DeathMatchClient::reportOutOfSync() {
	if(m_out_of_sync_sent)
		return;
	m_out_of_sync_sent = true;
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgOutOfSync);
	m_world.sendMessage(temp.data());
}

void DeathMatchClient::sendGameSetup(const MpGameSetup &setup) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgGameSetup);
	setup.save(temp);
	m_world.sendMessage(temp.data());
}

MpConnectStatus DeathMatchClient::connectListStatus(int client_id) const {
	auto info = m_client_infos.find(client_id);
	bool in_game = !m_match_over && !m_lobby &&
				   !(info != m_client_infos.end() && info->second.is_waiting);
	bool has_squad = false, spawned = false;
	if(auto cit = m_clients.find(client_id); cit != m_clients.end()) {
		has_squad = !cit->second.pcs.empty();
		for(const auto &pc : cit->second.pcs)
			if(const Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
			   actor && !actor->isDead())
				spawned = true;
	}
	// "Spawning": the squads were released (0xcc) and this client is bringing them in
	return mpConnectStatus(in_game, has_squad, spawned, m_gate.released && !m_gate.started);
}

bool DeathMatchClient::isConnecting() const {
	if(!hasJoined() || m_connect_closed || m_lobby || m_match_over || m_all_games_played ||
	   m_current_info.is_spectator || m_current_info.is_waiting)
		return false;
	return !m_current.pcs.empty();
}

string DeathMatchClient::connectStatus(int client_id) const {
	// gui_text connectList_* / misc_observer / scoreList_lobbyTeam
	auto info = m_client_infos.find(client_id);
	if(info != m_client_infos.end() && info->second.is_spectator)
		return "Observer Mode";
	return mpConnectStatusText(connectListStatus(client_id));
}

const vector<GameClientStats> DeathMatchClient::stats() const {
	vector<GameClientStats> out;
	for(const auto &info : m_client_infos) {
		auto client_it = m_clients.find(info.first);
		string nick_name = client_it == m_clients.end() ? string() : client_it->second.nick_name;
		out.emplace_back(GameClientStats{nick_name, info.first, info.second.kills,
										 info.second.deaths, connectStatus(info.first)});
	}
	return out;
}

const UserMessage DeathMatchClient::userMessage(UserMessageType type) {
	if(type == UserMessageType::main) {
		if(m_all_games_played && m_match_over)
			return UserMessage{m_winner_text.empty() ? string("Game over") :
													   format("% - Game over", m_winner_text)};
		if(m_match_over) {
			int secs = (int)std::ceil(max(0.0, m_rematch_timer));
			if(!m_winner_text.empty() && secs > 0)
				return UserMessage{format("% - Next match in %s", m_winner_text, secs)};
			if(!m_winner_text.empty())
				return UserMessage{m_winner_text};
			if(secs > 0)
				return UserMessage{format("Next match in %s", secs)};
		}
		if(m_current_info.is_spectator)
			return UserMessage{"SPECTATING (type /spec to rejoin)"};
		if(m_current_info.is_respawning) {
			int time = (int)(m_current_info.next_respawn_time + 0.9999f);
			if(time > 0)
				return UserMessage{format("Respawning in %...", time)};
		}
		if(m_turn_based && m_active_turn_client >= 0) {
			int secs = (int)std::ceil(max(0.0, m_turn_timer));
			bool limit = m_options.turn_time_limit > 0;
			// mp30: Individual mode names the unit whose turn it is
			string unit_name;
			if(m_tb_mode == 1 && m_active_turn_unit) {
				PCIndex idx = findPC(m_active_turn_unit);
				if(const PlayableCharacter *p = isValidIndex(idx) ? pc(idx) : nullptr)
					unit_name = p->character().name();
			}
			if(m_active_turn_client == m_current_id) {
				string who = unit_name.empty() ? string("YOUR TURN") : format("YOUR TURN: %", unit_name);
				return limit ? UserMessage{format("% (%s, % AP) - /endturn", who, secs,
												  (int)m_active_turn_ap)} :
							   UserMessage{format("% (% AP) - /endturn", who, (int)m_active_turn_ap)};
			}
			const GameClient *c = client(m_active_turn_client);
			string nick = (c && !c->nick_name.empty()) ? c->nick_name :
														 format("Player%", m_active_turn_client);
			if(!unit_name.empty())
				nick = format("%'s %", nick, unit_name);
			return limit ? UserMessage{format("Waiting for %'s turn (%s)", nick, secs)} :
						   UserMessage{format("Waiting for %'s turn", nick)};
		}
	} else if(type == UserMessageType::log) {
	}

	return UserMessage();
}

}

namespace game {


void DeathMatchServer::tickCtbAP(double time_diff) {
	// Same base rate as single player CTB (a full pool in ~7 s at ctbSpeed 1, measured in SP:
	// retail_lab FINDINGS §12), scaled by the AP Regeneration Rate option (25..200 %).
	constexpr float full_refill_seconds = retail_ctb_full_refill_seconds;
	float speed = float(m_options.ap_regen) / 100.0f;
	for(auto it = m_ctb_ap.begin(); it != m_ctb_ap.end();) {
		const Actor *actor = m_world.refEntity<Actor>(it->first);
		if(!actor || actor->isDead()) {
			it = m_ctb_ap.erase(it);
			continue;
		}
		float max_ap = ctbMaxAP(*actor);
		it->second = min(max_ap, it->second + float(time_diff) * speed * max_ap / full_refill_seconds);
		++it;
	}
}

void DeathMatchServer::tickNaturalHealing(double time_diff) {
	// BOS.exe 0x4fc84e: one game-wide timer, period 3 600 000 ms, or 30 000 ms in a multiplayer
	// game (world+0x7c9). When it runs out every living actor not owned by an AI player gets the
	// natural heal 0x57c770 with t = elapsed / period: HP += trunc((healRate + 0.5) * t),
	// clamped to max HP (0x56f040), plus the injury-flag clearing (retailNaturalHealInjuries).
	m_natural_heal_clock += max(0.0, time_diff);
	if(m_natural_heal_clock < retail::natural_heal_period_mp)
		return;
	double t = m_natural_heal_clock / retail::natural_heal_period_mp;
	m_natural_heal_clock = 0.0;
	for(auto &it : m_clients)
		for(const PlayableCharacter &pc : it.second.pcs) {
			Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
			if(!actor || actor->isDead() || actor->isDying() || actor->hitPoints() <= 0)
				continue;
			const SoldierRPG *sheet = actor->combatSheet();
			// The live sheet (running chems / withdrawal: healRate deltas) when the unit has one
			if(auto st = m_pc_state.find(pc.entityRef()); st != m_pc_state.end() && st->second.live)
				sheet = st->second.live.get();
			int heal_rate = sheet ? mpNaturalHealRate(*sheet, actor->npcRadiation()) : 0;
			int gain = min(retail::naturalHealHP(heal_rate, t),
						   max(0, actor->maxHitPoints() - actor->hitPoints()));
			// A negative healRate (radiation levels 2+) takes HP; at 0 HP the unit dies,
			// "radiationDeath" when irradiated, else "genericHealDeath" (0x57c770, as SP)
			if(int loss = retail::naturalHealLoss(actor->hitPoints(), heal_rate, t); loss > 0) {
				if(loss >= actor->hitPoints()) {
					DeathId death =
						retailRadiationLevel(actor->npcRadiation()) > 0 ? DeathId::melt : DeathId::normal;
					actor->adjustHitPoints(-actor->hitPoints());
					actor->setOrder(POrder(new DieOrder(death)), true);
					combat_text::reportDeath(actor, death);
					onKill(actor->ref(), EntityRef());
					actor->replicate();
					continue;
				}
				actor->adjustHitPoints(-loss);
				actor->replicate();
			}
			int old_injuries = actor->injuries();
			// Bandage counter (actor+0x285) -= trunc(t + 0.5), not below 0 (0x57c770)
			if(auto st = m_pc_state.find(pc.entityRef()); st != m_pc_state.end())
				st->second.bandages = retail::naturalHealBandages(st->second.bandages, t);
			if(sheet)
				actor->naturalHealInjuries(sheet->intel, heal_rate,
										   retailPerkRank(*sheet, "Cancerous Growth") > 0, t);
			if(gain > 0)
				actor->adjustHitPoints(gain);
			if(gain > 0 || actor->injuries() != old_injuries)
				actor->replicate();
		}
}

int mpNaturalHealRate(const SoldierRPG &sheet, int rads) {
	// Radiation sickness (0x57ba60, table 0x8a9110) is not on MP sheets (the actor applies the
	// level's SPECIAL deltas in combat), so its EN and healRate deltas are added here, as the
	// SP squad's radiation effect does (syncRadiationEffects)
	auto pen = retailRadiationPenalty(retailRadiationLevel(rads));
	if(pen.special[2] == 0 && pen.heal_rate == 0)
		return retailDerivedStats(sheet).heal_rate;
	SoldierRPG rated = sheet;
	rated.end += pen.special[2];
	return retailDerivedStats(rated).heal_rate + pen.heal_rate;
}

void DeathMatchServer::refundCtbAttackAP(EntityRef actor_ref, const Order &order) {
	if(order.typeId() != OrderTypeId::attack)
		return;
	const Actor *actor = m_world.refEntity<Actor>(actor_ref);
	auto it = m_ctb_ap.find(actor_ref);
	if(!actor || it == m_ctb_ap.end())
		return;
	const auto &attack = static_cast<const AttackOrder &>(order);
	Weapon weapon = actor->inventory().weapon();
	AttackMode mode = attack.m_mode ? *attack.m_mode : AttackMode::single;
	it->second = min(ctbMaxAP(*actor), it->second + float(weapon.proto().apCost(mode)));
}

bool DeathMatchServer::payCtbAP(int client_id, EntityRef actor_ref, const Order &order) {
	// CTB movement is free (Manual p.29); TB moves pay each step (payUnitMoveStep)
	if(order.typeId() != OrderTypeId::attack)
		return true;
	const Actor *actor = m_world.refEntity<Actor>(actor_ref);
	if(!actor)
		return false;
	const auto &attack = static_cast<const AttackOrder &>(order);
	// The active hand's attack item (retail 0x5581a0: an empty Hand2 is the natural kick)
	Weapon weapon = actor->inventory().weapon();
	AttackMode mode = attack.m_mode ? *attack.m_mode : AttackMode::single;
	float cost = float(weapon.proto().apCost(mode));
	auto it = m_ctb_ap.find(actor_ref);
	if(it == m_ctb_ap.end())
		it = m_ctb_ap.emplace(actor_ref, ctbMaxAP(*actor)).first;
	if(it->second < cost) {
		sendSystemMessage(client_id, format("Not enough AP (% / % required).", (int)it->second,
											(int)cost));
		return false;
	}
	it->second -= cost;
	return true;
}

void DeathMatchServer::setCommandedTarget(EntityRef unit, const AttackOrder &order) {
	const Actor *actor = m_world.refEntity<Actor>(unit);
	// 0x546760 returns first when the unit is not alive (0x480), knocked out (0x450) or climbing
	// (0x378); an attack on a spot (no unit) leaves no target
	if(m_turn_based || !actor || actor->isDead() || actor->isDying() || actor->isClimbing() ||
	   !order.m_target || !m_world.refEntity<ThinkingEntity>(order.m_target))
		return;
	MpCommanded cmd;
	cmd.target = order.m_target;
	cmd.aim_zone = max(0, order.m_aim_zone);
	m_commanded[unit] = cmd;
	m_sentry[unit].next_think = 0.0; // 0x53ef20: next think at once
}

// --- mp29: the SentryAI, overwatch and the soldiers' own AP in multiplayer -------------------
// Retail runs the same unit code in MP: Squad 0x4e0130 gives every unit of a human squad a
// SentryAI (mode Off, 0x53de60), the HUD's sentry buttons / keys send commands 0x0e / 0x0f for
// the selected units outside TB (0x49eb60; no MP test anywhere: the game bar 0x4803a0 shows them
// whenever world+0x427 == 0 and the overwatch button instead in TB / ITB), the overwatch button /
// key sends command 0x20 for the active unit on its turn (0x49ec70), and MP turn-based games
// (game.turnBasedMulti) use the characters' real AP.

float &DeathMatchServer::unitAPSlot(const Actor &actor) {
	auto it = m_ctb_ap.find(actor.ref());
	if(it == m_ctb_ap.end())
		it = m_ctb_ap.emplace(actor.ref(), ctbMaxAP(actor)).first;
	return it->second;
}

float DeathMatchServer::unitAP(EntityRef unit) const {
	if(auto it = m_ctb_ap.find(unit); it != m_ctb_ap.end())
		return it->second;
	const Actor *actor = m_world.refEntity<Actor>(unit);
	return actor ? ctbMaxAP(*actor) : 0.0f;
}

DeathMatch::SentryView DeathMatchServer::sentryView(EntityRef unit) const {
	SentryView view;
	if(auto it = m_sentry.find(unit); it != m_sentry.end()) {
		view.mode = it->second.mode;
		view.threshold = it->second.threshold;
		view.alert = it->second.alert;
		view.armed = it->second.armed;
	}
	if(const Actor *actor = m_world.refEntity<Actor>(unit)) {
		view.ap = (int)std::floor(unitAP(unit) + 0.01f);
		view.max_ap = (int)std::floor(ctbMaxAP(*actor) + 0.01f);
	}
	return view;
}

bool DeathMatchServer::unitOwnTurn(EntityRef unit) const {
	if(!m_turn_based)
		return true; // 0x570be0: always outside TB / ITB
	PCIndex idx = findPC(unit);
	if(idx.client_id < 0 || idx.client_id != m_active_turn_client)
		return false;
	// mp30: only the current group's units (Individual: the one unit) have the turn
	if(m_tb_group_idx < 0 || m_tb_group_idx >= (int)m_tb_groups.size())
		return false;
	const auto &units = m_tb_groups[m_tb_group_idx].units;
	if(std::find(units.begin(), units.end(), unit) == units.end())
		return false;
	auto it = m_sentry.find(unit);
	return it == m_sentry.end() || (!it->second.turn_done && !it->second.armed);
}

string DeathMatchServer::mpEndUnitTurn(int client_id, EntityRef unit) {
	Actor *actor = m_world.refEntity<Actor>(unit);
	if(!actor || actor->isDead() || actor->isDying() || findPC(unit).client_id != client_id)
		return "";
	// dispatcher 0x576319: only on the unit's own turn (vfunc 0x7fc); 0x814 then 0x5072c0
	if(!m_turn_based || !unitOwnTurn(unit))
		return "";
	actor->setBonusAC(retailLeftoverApAC(unitAP(unit)));
	endUnitTurn(unit);
	return "";
}

string DeathMatchServer::setMpSentry(int client_id, EntityRef unit, int mode, int threshold) {
	const Actor *actor = m_world.refEntity<Actor>(unit);
	// 0x49eb60: the player's own living units (vfunc 0x480)
	if(!actor || actor->isDead() || actor->isDying() || findPC(unit).client_id != client_id)
		return "";
	MpSentry &st = m_sentry[unit];
	if(mode >= 0)
		st.mode = clamp(mode, 0, 2); // brain 0x2c8 = 0x540b60
	if(threshold >= 0)
		st.threshold = clamp(threshold, 0, sentry_threshold_count - 1); // 0x2d0 = 0x540b70
	if(st.mode == 0)
		st.alert = false;
	sendSentryState(client_id, false);
	return "";
}

string DeathMatchServer::mpOverwatch(int client_id, EntityRef unit) {
	Actor *actor = m_world.refEntity<Actor>(unit);
	if(!actor || actor->isDead() || actor->isDying() || findPC(unit).client_id != client_id)
		return "";
	// 0x49ec70 sends the command only in TB / ITB for the active unit on its turn (vfunc 0x7fc)
	if(!m_turn_based || !unitOwnTurn(unit))
		return "";
	MpSentry &st = m_sentry[unit];
	// dispatcher 0x576819: AP / max AP (vfunc 0x5a4) below 1.0 -> log_overwatchRequiresAP;
	// else log_overwatchEnabled, vfunc 0x808(1) (+0xfe8) and the unit's turn ends (0x5072c0)
	if(!retailOverwatchArms(unitAP(unit), ctbMaxAP(*actor)))
		return locale::get("log_overwatchRequiresAP", "Overwatch mode requires full action points.");
	st.armed = true;
	st.next_think = st.next_search = 0.0;
	sendSentryState(client_id, false);
	// mp30: 0x5072c0 -> 0x50a1a0(unit, 0) runs 0x814 too: the armed unit's AP become its AC
	actor->setBonusAC(retailLeftoverApAC(unitAP(unit)));
	endUnitTurn(unit);
	return locale::get("log_overwatchEnabled", "Overwatch mode enabled.");
}

void DeathMatchServer::endUnitTurn(EntityRef unit) {
	if(!m_turn_based)
		return;
	// 0x5072c0 -> 0x50a1a0: only a unit of the current group; its turn is over (0x800(0))
	if(m_tb_group_idx < 0 || m_tb_group_idx >= (int)m_tb_groups.size())
		return;
	const auto &units = m_tb_groups[m_tb_group_idx].units;
	if(std::find(units.begin(), units.end(), unit) == units.end())
		return;
	m_sentry[unit].turn_done = true;
	// 0x50abd0: the next group's turn starts when no unit of this one has its turn left
	if(!turnGroupHasTurn(m_tb_groups[m_tb_group_idx]))
		passTurnGroups();
	else
		replicateMatchState(-1);
}

void DeathMatchServer::onUnitHit(EntityRef victim, EntityRef source) {
	Actor *actor = m_world.refEntity<Actor>(victim);
	const Actor *src = m_world.refEntity<Actor>(source);
	// 0x54c5b3 -> vfunc 0x2e4 for a hostile (0x5e6a90) source
	if(!actor || !src || findPC(victim).client_id < 0 || !mpEnemies(m_world, *actor, *src))
		return;
	// 0x53ef80 starts with 0x2c4: the current target is dropped, the next think is due now.
	// Retail bug A18 fixed: the commanded target is kept (retail dropped it too; see
	// Actor::onImpact)
	MpSentry &st = m_sentry[victim];
	st.target = EntityRef();
	st.next_think = 0.0;
	// dead entries and those beyond min(weapon range, 40) are dropped, then the source added
	Weapon w = actor->inventory().weapon();
	float keep = 0.0f;
	for(auto amode : all<AttackMode>)
		if(w.attackModes() & amode)
			keep = max(keep, w.range(amode));
	keep = retailSentryAttackerKeepRange(keep / world_units_per_retail_tile);
	FBox box = actor->boundingBox();
	float radius = retailBBoxRadiusTiles(box.width(), box.depth());
	bool listed = false;
	for(int n = 0; n < (int)st.attackers.size();) {
		const ThinkingEntity *u = m_world.refEntity<ThinkingEntity>(st.attackers[n]);
		bool drop = !u || u->isDead() || u->isDying();
		if(!drop) {
			FBox ubox = u->boundingBox();
			drop = retailSurfaceDistanceTiles(distance(box.center(), ubox.center()),
											  radius + retailBBoxRadiusTiles(ubox.width(),
																			 ubox.depth())) > keep;
		}
		if(drop) {
			st.attackers.erase(st.attackers.begin() + n);
			continue;
		}
		listed |= st.attackers[n] == source;
		n++;
	}
	if(!listed)
		st.attackers.push_back(source);
}

void DeathMatchServer::onUnitAttackFired(EntityRef unit) {
	// 0x54dc40: the attack disarms overwatch (0x808(0)); the Twitch Gamer roll that can keep it
	// armed is skipped in MP (world+0x7c9)
	auto it = m_sentry.find(unit);
	if(it == m_sentry.end() || !it->second.armed)
		return;
	it->second.armed = false;
	if(PCIndex idx = findPC(unit); idx.client_id >= 0)
		sendSentryState(idx.client_id, false);
}

bool DeathMatchServer::payUnitMoveStep(EntityRef unit, float step_dist, float reserve, bool climb) {
	if(!m_turn_based || step_dist <= 0.0f || findPC(unit).client_id < 0)
		return true;
	const Actor *actor = m_world.refEntity<Actor>(unit);
	if(!actor)
		return true;
	// 0x55ba20 (as SinglePlayerMode::movementAPCost): AP per tile by stance (climbing on a
	// ladder), Tunnel Rat walks prone at the standing rate, Bonus Move +20 % per rank
	int stance = actor->stance() == Stance::crouch ? 1 : actor->stance() == Stance::prone ? 2 : 0;
	const SoldierRPG *sheet = actor->combatSheet();
	float cost = retailMoveStepCost(step_dist / world_units_per_retail_tile, stance, climb,
									sheet && retailPerkRank(*sheet, "Tunnel Rat") > 0,
									sheet ? retailPerkRank(*sheet, "Bonus Move") : 0);
	float &ap = unitAPSlot(*actor);
	auto step = retailMoveStep(ap, ctbMaxAP(*actor), cost, reserve);
	ap = step.ap;
	return step.walk;
}

void DeathMatchServer::sendSentryState(int client_id, bool force) {
	auto cit = m_clients.find(client_id);
	if(cit == m_clients.end())
		return;
	vector<pair<EntityRef, SentryView>> views;
	for(const auto &pc : cit->second.pcs)
		if(pc.entityRef())
			views.emplace_back(pc.entityRef(), sentryView(pc.entityRef()));
	auto &sent = m_sentry_sent[client_id];
	if(!force && sent == views)
		return;
	sent = views;
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	encodeInt(temp, kServerMsgSentry);
	encodeInt(temp, (int)views.size());
	for(const auto &[ref, view] : views) {
		ref.save(temp);
		encodeInt(temp, view.mode);
		encodeInt(temp, view.threshold);
		encodeInt(temp, (view.alert ? 1 : 0) | (view.armed ? 2 : 0));
		encodeInt(temp, view.ap);
		encodeInt(temp, view.max_ap);
	}
	m_world.sendMessage(temp.data(), client_id);
}

// SentryAI think 0x53df00 of every unit of every squad, the way the SP squad sentry loop runs it:
// every 0.15 s (0.075 s once past the range / threshold gate), only when the unit is idle (or in
// its own walk-up). CTB: in every mode with the commanded target first (0x53f480 (1), before the
// Off test). TB: the think returns at once on the unit's own turn (vfunc 0x7fc = 0x570be0) and
// unless overwatch is armed (vfunc 0x80c), so only an armed unit off its turn thinks; armed, the
// Off / Defensive tests 0x53edd0 / 0x53ee40 fail (Aggressive search after the commanded target),
// the shot is free (0x54dc40) and disarms (onUnitAttackFired); there is no facing and no hand
// swap off the unit's turn. The search: the commanded target (alive, seen); Off: nothing;
// Defensive: the nearest seen attacker (0x53ef80 list), else only the alert; the nearest seen
// enemy (mpEnemies: other players' units, other teams in team games) within 100 retail units.
// The attack check 0x6115f0 with the unit's AP (flag 0x80 in every mode) and the hit chance
// against the accuracy threshold decide (retailSentryShot): walk up to a melee commanded target
// every 1 s, fire (vfunc 0x4a0; CTB pays it from the unit's AP) or only face the target.
void DeathMatchServer::tickMpSentries() {
	double now = m_world.currentTime();
	auto alive = [&](EntityRef ref) -> ThinkingEntity * {
		ThinkingEntity *u = ref ? m_world.refEntity<ThinkingEntity>(ref) : nullptr;
		bool dying = u && u->typeId() == EntityId::actor && static_cast<Actor *>(u)->isDying();
		return u && !u->isDead() && !dying ? u : nullptr;
	};
	for(auto it = m_commanded.begin(); it != m_commanded.end();) {
		if(!alive(it->first) || !alive(it->second.target))
			it = m_commanded.erase(it);
		else
			++it;
	}
	for(auto it = m_sentry.begin(); it != m_sentry.end();) {
		if(!m_world.refEntity<Actor>(it->first) || findPC(it->first).client_id < 0)
			it = m_sentry.erase(it);
		else
			++it;
	}

	for(auto &cit : m_clients) {
		for(const auto &pc : cit.second.pcs) {
			Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
			if(!actor || actor->isDead() || actor->isDying())
				continue;
			MpSentry &st = m_sentry[actor->ref()];
			if(m_turn_based && (!st.armed || unitOwnTurn(actor->ref())))
				continue;
			const bool overwatch_think = m_turn_based;
			EntityRef commanded = commandedTarget(actor->ref());
			if(st.mode == 0)
				st.alert = false;
			if(st.mode == 0 && !commanded && !st.armed)
				continue;
			if(actor->hasPendingOrders() ||
			   (actor->currentOrder() != OrderTypeId::idle && !actor->isSentryWalkUp()))
				continue;
			if(now < st.next_think)
				continue;
			st.next_think = now + retail_sentry_think_seconds;

			FBox abox = actor->boundingBox();
			float a_radius = retailBBoxRadiusTiles(abox.width(), abox.depth());
			auto gapTo = [&](const Entity *u) {
				FBox ubox = u->boundingBox();
				return retailSurfaceDistanceTiles(
					distance(abox.center(), ubox.center()),
					a_radius + retailBBoxRadiusTiles(ubox.width(), ubox.depth()));
			};
			bool cmd_alive = alive(commanded) != nullptr;
			// 0x53f480 every 0.5 s (+0x1a9); in between the last target is kept
			if(now >= st.next_search) {
				st.next_search = now + retail_sentry_search_seconds;
				// (retail bug A19 fixed: the commanded target is kept seen or not; an overwatch think
				// off the unit's turn does not walk, so it keeps retail's seen test)
				bool cmd_ok =
					cmd_alive && (!overwatch_think || actor->canSee(commanded, false));
				std::vector<RetailSentryUnit> attackers, enemies;
				for(auto aref : st.attackers)
					if(const ThinkingEntity *u = m_world.refEntity<ThinkingEntity>(aref)) {
						RetailSentryUnit unit;
						unit.id = aref.index();
						unit.alive = alive(aref) != nullptr;
						unit.visible = unit.alive && actor->canSee(aref, false);
						unit.ready = unit.visible && actor->retailSentryGateOpen(
														 *u, sentryThresholdPercent(st.threshold));
						unit.gap = gapTo(u);
						attackers.push_back(unit);
					}
				float search_radius = retail_sentry_search_radius * world_units_per_retail_tile;
				for(int n = 0; n < m_world.entityCount(); n++) {
					const Actor *other = m_world.refEntity<Actor>(n);
					if(!other || other == actor || other->isDead() || other->isDying() ||
					   !mpEnemies(m_world, *actor, *other))
						continue;
					float d = distance(abox.center(), other->boundingBox().center());
					if(d > search_radius)
						continue;
					RetailSentryUnit unit;
					unit.id = n;
					unit.visible = actor->canSee(other->ref(), false);
					unit.ready = unit.visible && actor->retailSentryGateOpen(
													 *other, sentryThresholdPercent(st.threshold));
					float dt = d / world_units_per_retail_tile;
					unit.dist_sq = dt * dt;
					enemies.push_back(unit);
				}
				auto search = retailSentrySearch(st.mode, st.armed, commanded.index(), cmd_ok,
												 attackers, enemies);
				st.alert = search.alert;
				const Entity *found =
					search.target >= 0 ? m_world.refEntity<Entity>(search.target) : nullptr;
				st.target = found ? found->ref() : EntityRef();
				if(!search.found)
					continue;
			}
			ThinkingEntity *target = alive(st.target);
			if(!target)
				continue;
			const ActorInventory &inv = actor->inventory();
			{
				// 0x53fc80: Hand1's weapon not ready (0x53fed0) -> Hand2; neither -> swap back
				int active = inv.activeHand();
				const Item &held = inv.handItem(active);
				bool held_weapon = !held.isDummy() && held.type() == ItemType::weapon;
				bool ready = actor->retailSentryReady(*target, active);
				bool other_ready =
					!ready && active == 0 && held_weapon && actor->retailSentryReady(*target, 1);
				auto swap =
					retailSentryHandSwap(ready, !overwatch_think, active, held_weapon, other_ready);
				if(swap == RetailHandSwap::swap_back)
					continue;
				if(swap == RetailHandSwap::swap) {
					actor->setOrder(POrder(EquipItemOrder::selectHand(1)), true);
					continue;
				}
				// 0x53e2c7: the active item must be a weapon (the natural punch / kick included)
				if(!held.isDummy() && !held_weapon)
					continue;
			}
			const Weapon w = inv.weapon();
			float &ap = unitAPSlot(*actor);
			if(w.needAmmo() && inv.ammo().count == 0) {
				// 0x53fed0: flag 0x08 with compatible ammo orders the reload
				for(int k = 0; k < inv.size(); k++)
					if(w.canUseAmmo(inv[k].item)) {
						float reload_ap = float(w.proto().ap_reload > 0 ? w.proto().ap_reload : 2);
						if(m_turn_based || ap >= reload_ap) {
							if(!m_turn_based)
								ap -= reload_ap;
							actor->setOrder(POrder(new EquipItemOrder(inv[k].item)), true);
						}
						break;
					}
				continue;
			}
			auto vmode = actor->validateAttackMode(none);
			if(!vmode)
				continue;
			AttackMode mode = *vmode;
			RetailAttackCheck check;
			check.ap = ap; // 0x61125b: the AP flag in every mode
			int flags = actor->retailAttackFlags(mode, *target, -1, check);
			int chance = int(actor->estimateHitChance(w, target) * 100.0f);
			float range_tiles = w.range(mode) / world_units_per_retail_tile;
			bool is_cmd = target->ref() == commanded;
			auto shot = retailSentryShot(flags, chance, sentryThresholdPercent(st.threshold), is_cmd,
										 cmd_alive, range_tiles, gapTo(target),
										 overwatch_think || !is_cmd ||
											 actor->canSee(commanded, false));
			if(shot == RetailSentryShot::none)
				continue;
			st.next_think = now + retail_sentry_engaged_think_seconds;
			if(shot == RetailSentryShot::pursue) {
				if(now >= st.next_pursue) {
					st.next_pursue = now + retail_sentry_pursue_seconds;
					int3 dest;
					if(m_world.findClosestPos(dest, (int3)actor->pos(),
											  encloseIntegral(target->boundingBox()), actor->ref())) {
						auto *move = new MoveOrder(dest, actor->retailRunFlag());
						move->m_sentry_walkup = true;
						actor->setOrder(POrder(move), true);
					}
				}
				continue;
			}
			if(shot == RetailSentryShot::face) {
				// 0x53eaf6..0x53ed83: only on the unit's turn (always in CTB, never off-turn)
				if(overwatch_think)
					continue;
				FBox tbox = target->boundingBox();
				if(length((tbox.center() - abox.center()).xz()) > 0.01f)
					actor->faceAt(tbox.center());
				continue;
			}
			if(!w.isDummy() && !actor->proto().canUseWeapon(w.classId(), actor->stance()))
				continue;
			// the aim location only when the weapon aims (Fast Shot, its mode's Can Call Shot):
			// the commanded attack's (0x2e0 -> +0x1b5); FreeFT MP has no other aimed toggle
			int aim_zone = 0;
			if(auto cit2 = m_commanded.find(actor->ref()); cit2 != m_commanded.end())
				aim_zone = cit2->second.aim_zone;
			const SoldierRPG *sheet = actor->combatSheet();
			bool fast_shot = sheet && retailHasTrait(*sheet, "Fast Shot");
			int zone = retailWeaponAimedShot(fast_shot, aim_zone != 0, w.proto().canCallShot(mode)) ?
						   aim_zone :
						   0;
			// an overwatch shot is free (0x54dc40: off the unit's turn with +0xfe8 armed)
			float cost = overwatch_think ? 0.0f : float(w.proto().apCost(mode));
			if(ap < cost)
				continue;
			ap -= cost;
			auto *order = new AttackOrder(mode, target->ref());
			order->m_aim_zone = zone;
			actor->setOrder(POrder(order), true);
		}
	}
	for(auto &cit : m_clients)
		sendSentryState(cit.first, false);
}

void DeathMatchClient::sendSentry(EntityRef unit, int mode, int threshold_level) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgSentry);
	unit.save(temp);
	temp.pack(mode, threshold_level);
	m_world.sendMessage(temp.data());
	// shown at once; the server's state follows
	auto &view = m_sentry_views[unit];
	if(mode >= 0)
		view.mode = clamp(mode, 0, 2);
	if(threshold_level >= 0)
		view.threshold = clamp(threshold_level, 0, sentry_threshold_count - 1);
}

void DeathMatchClient::sendEndUnitTurn(EntityRef unit) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgEndUnitTurn);
	unit.save(temp);
	m_world.sendMessage(temp.data());
}

void DeathMatchClient::sendOverwatch(EntityRef unit) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	temp.pack(kClientMsgOverwatch);
	unit.save(temp);
	m_world.sendMessage(temp.data());
}

DeathMatch::SentryView DeathMatchClient::sentryView(EntityRef unit) const {
	auto it = m_sentry_views.find(unit);
	return it == m_sentry_views.end() ? SentryView() : it->second;
}

bool DeathMatchClient::unitOwnTurn(EntityRef unit) const {
	if(!m_turn_based)
		return true;
	// mp30: Individual mode: only the active unit
	if(m_tb_mode == 1 && unit != m_active_turn_unit)
		return false;
	return m_active_turn_client == m_current_id && !sentryView(unit).armed;
}

}
