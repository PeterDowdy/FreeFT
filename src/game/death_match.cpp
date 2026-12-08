// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/death_match.h"
#include "game/actor.h"
#include "game/trigger.h"
#include "game/world.h"
#include "net/base.h"
#include <cmath>

namespace game {

namespace {
	int countInventoryItems(const ActorInventory &inv) {
		int total = 0;
		for(int n = 0; n < inv.size(); n++)
			total += inv[n].count;
		return total;
	}
}

DeathMatchServer::ClientInfo::ClientInfo()
	: next_respawn_time(respawn_delay), kills(0), self_kills(0), deaths(0), team_id(0),
	  max_pcs(1), is_respawning(false), in_vehicle(false), vehicle_angle(0.0f), vehicle_hp(250) {}

void DeathMatchServer::ClientInfo::save(MemoryStream &sr) const {
	sr.pack(next_respawn_time, kills, self_kills, deaths, team_id, max_pcs, is_respawning);
	sr.pack(in_vehicle, vehicle_angle, vehicle_hp);
	sr << vehicle_type;
}

void DeathMatchServer::ClientInfo::load(MemoryStream &sr) {
	sr.unpack(next_respawn_time, kills, self_kills, deaths, team_id, max_pcs, is_respawning);
	if(!sr.atEnd()) {
		sr.unpack(in_vehicle, vehicle_angle, vehicle_hp);
		sr >> vehicle_type;
	} else {
		in_vehicle = false;
		vehicle_type.clear();
		vehicle_angle = 0.0f;
		vehicle_hp = 250;
	}
}

DeathMatchServer::DeathMatchServer(World &world, string mode, int squad_size)
	: GameModeServer(world), m_mode_name(std::move(mode)), m_squad_size(clamp(squad_size, 1, 4)) {
	if(m_mode_name != "deathmatch" && m_mode_name != "skirmish" && m_mode_name != "ctf" &&
	   m_mode_name != "assault" && m_mode_name != "scavenger")
		m_mode_name = "deathmatch";
	attachAIs();
}

bool DeathMatchServer::isTeamMode() const {
	return m_mode_name == "skirmish" || m_mode_name == "ctf" || m_mode_name == "assault";
}

int DeathMatchServer::clientTeamFaction(int client_id) const {
	return isTeamMode() ? (client_id & 1) : 0;
}

void DeathMatchServer::tick(double time_diff) {
	GameModeServer::tick(time_diff);

	bool is_objective_mode = (m_mode_name == "ctf" || m_mode_name == "assault");
	bool is_scavenger_mode = (m_mode_name == "scavenger");

	for(auto &it : m_clients) {
		int client_id = it.first;
		ClientInfo &info = m_client_infos[client_id];
		info.team_id = clientTeamFaction(client_id);
		info.max_pcs = m_squad_size;
		vector<PlayableCharacter> &pcs = it.second.pcs;

		bool client_dirty = false;
		bool any_needs_respawn = false;

		for(int i = 0; i < (int)pcs.size(); i++) {
			EntityRef actor_ref = pcs[i].entityRef();
			const Actor *actor = m_world.refEntity<Actor>(actor_ref);
			if(actor_ref && !actor) {
				pcs[i].setEntityRef(EntityRef());
				client_dirty = true;
			}
			if(!actor || actor->isDead())
				any_needs_respawn = true;
		}
		if(client_dirty)
			replicateClient(client_id);

		bool needs_respawn = any_needs_respawn && !pcs.empty();
		bool notify_client = false;

		if(!needs_respawn) {
			if(info.is_respawning) {
				info.is_respawning = false;
				notify_client = true;
			}
		} else if(!info.is_respawning) {
			info.is_respawning = true;
			info.next_respawn_time = respawn_delay + time_diff;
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
					if(actor && !actor->isDead())
						continue;

					EntityRef spawn_zone = findSpawnZone(team_faction);
					if(!spawn_zone)
						spawn_zone = findSpawnZone(0);

					const ActorInventory &inv = pcs[i].characterClass().inventory(true);
					if(respawnPC(PCIndex(client_id, i), spawn_zone, inv)) {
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

		if(is_objective_mode) {
			double &cooldown = m_objective_cooldowns[client_id];
			if(cooldown > 0.0)
				cooldown = max(0.0, cooldown - time_diff);

			if(cooldown <= 0.0) {
				int team_faction = clientTeamFaction(client_id);
				bool scored = false;

				for(int i = 0; i < (int)pcs.size() && !scored; i++) {
					const Actor *actor = m_world.refEntity<Actor>(pcs[i].entityRef());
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
							 trigger->factionId() != team_faction);
						if(is_objective) {
							info.kills += objective_score;
							cooldown = objective_cooldown;
							notify_client = true;
							scored = true;
							break;
						}
					}
				}
			}
		}

		if(is_scavenger_mode) {
			for(int i = 0; i < (int)pcs.size(); i++) {
				EntityRef actor_ref = pcs[i].entityRef();
				const Actor *actor = m_world.refEntity<Actor>(actor_ref);
				if(!actor || actor->isDead())
					continue;

				int current_items = countInventoryItems(actor->inventory());
				auto key = pair<int, int>(client_id, i);
				auto track_it = m_scavenger_tracks.find(key);
				if(track_it == m_scavenger_tracks.end() ||
				   !(track_it->second.actor_ref == actor_ref)) {
					m_scavenger_tracks[key] = ScavengerTrack{actor_ref, current_items};
				} else if(current_items > track_it->second.max_item_count) {
					info.kills += (current_items - track_it->second.max_item_count);
					track_it->second.max_item_count = current_items;
					notify_client = true;
				}
			}
		}

		if(!info.in_vehicle) {
			for(int i = 0; i < (int)pcs.size() && !info.in_vehicle; i++) {
				const Actor *actor = m_world.refEntity<Actor>(pcs[i].entityRef());
				if(!actor || actor->isDead())
					continue;

				vector<ObjectRef> found;
				m_world.findAll(found, actor->boundingBox(), {Flags::trigger});
				for(ObjectRef ref : found) {
					const Trigger *trigger = m_world.refEntity<Trigger>(ref);
					if(!trigger || !trigger->isActive() ||
					   trigger->classId() != TriggerClassId::vehicle_zone)
						continue;

					info.in_vehicle = true;
					info.vehicle_type = trigger->tag().empty() ? string("Hummer") : trigger->tag();
					info.vehicle_hp = 250;
					info.vehicle_angle = actor->dirAngle();
					m_vehicle_drivers[client_id] = pcs[i].entityRef();
					m_vehicle_ram_cooldowns[client_id] = 0.0;
					m_vehicle_sync_timers[client_id] = 0.0;
					m_vehicle_last_pos[client_id] = actor->pos();
					notify_client = true;
					break;
				}
			}
		} else {
			Actor *driver = nullptr;
			if(auto dit = m_vehicle_drivers.find(client_id); dit != m_vehicle_drivers.end())
				driver = m_world.refEntity<Actor>(dit->second);
			if(!driver || driver->isDead()) {
				info.in_vehicle = false;
				m_vehicle_drivers.erase(client_id);
				m_vehicle_ram_cooldowns.erase(client_id);
				m_vehicle_sync_timers.erase(client_id);
				m_vehicle_last_pos.erase(client_id);
				notify_client = true;
			} else {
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
						if(isTeamMode() && clientTeamFaction(other_it.first) == driver_team)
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
								target->onImpact(DamageType::bludgeoning, 20.0f, force,
												 driver->ref());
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
		}

		if(notify_client)
			replicateClientInfo(client_id, -1);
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
		out.push_back(ReplicatedVehicle{client_id,
										info.vehicle_type.empty() ? string("Hummer") : info.vehicle_type,
										driver->pos(), info.vehicle_angle, info.vehicle_hp});
	}
	return out;
}

void DeathMatchServer::onKill(EntityRef target_ref, EntityRef killer_ref) {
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
			if(dit == m_vehicle_drivers.end() || dit->second == target_ref) {
				tinfo.in_vehicle = false;
				m_vehicle_drivers.erase(target_idx.client_id);
				m_vehicle_ram_cooldowns.erase(target_idx.client_id);
				m_vehicle_sync_timers.erase(target_idx.client_id);
				m_vehicle_last_pos.erase(target_idx.client_id);
			}
		}
		replicateClientInfo(target_idx.client_id, -1);
	}

	if(target_pc && killer_pc && !self_kill) {
		m_client_infos[killer_idx.client_id].kills++;
		replicateClientInfo(killer_idx.client_id, -1);
	}
}

void DeathMatchServer::onMessage(MemoryStream &sr, MessageId msg_type, int source_id) {
	if(msg_type == MessageId::update_client_info) {
	} else
		GameModeServer::onMessage(sr, msg_type, source_id);
}

void DeathMatchServer::replicateClientInfo(int client_id, int target_id) {
	auto temp = memorySaver();
	temp << MessageId::update_client_info;
	encodeInt(temp, client_id);
	m_client_infos[client_id].save(temp);
	m_world.sendMessage(temp.data(), target_id);
}

void DeathMatchServer::onClientConnected(int client_id, const string &nick_name) {
	GameModeServer::onClientConnected(client_id, nick_name);
	ClientInfo info;
	info.team_id = clientTeamFaction(client_id);
	info.max_pcs = m_squad_size;
	m_client_infos[client_id] = info;
	m_objective_cooldowns[client_id] = 0.0;
	replicateClientInfo(client_id, -1);
	for(const auto &it : m_client_infos)
		replicateClientInfo(it.first, client_id);
}

void DeathMatchServer::onClientDisconnected(int client_id) {
	if(auto it = m_client_infos.find(client_id); it != m_client_infos.end() && it->second.in_vehicle) {
		it->second.in_vehicle = false;
		replicateClientInfo(client_id, -1);
	}
	GameModeServer::onClientDisconnected(client_id);
	m_client_infos.erase(client_id);
	m_objective_cooldowns.erase(client_id);
	m_vehicle_drivers.erase(client_id);
	m_vehicle_ram_cooldowns.erase(client_id);
	m_vehicle_sync_timers.erase(client_id);
	m_vehicle_last_pos.erase(client_id);
	for(auto it = m_scavenger_tracks.begin(); it != m_scavenger_tracks.end();) {
		if(it->first.first == client_id)
			it = m_scavenger_tracks.erase(it);
		else
			++it;
	}
}

DeathMatchClient::DeathMatchClient(World &world, int client_id, const string &nick_name)
	: GameModeClient(world, client_id, nick_name) {}

void DeathMatchClient::tick(double time_diff) {
	GameModeClient::tick(time_diff);

	if(m_current_info.is_respawning)
		m_current_info.next_respawn_time -= time_diff;
}

void DeathMatchClient::onMessage(MemoryStream &sr, MessageId msg_type, int source_id) {
	if(msg_type == MessageId::update_client_info) {
		ClientInfo new_info;
		int client_id = decodeInt(sr);
		new_info.load(sr);
		m_client_infos[client_id] = new_info;
		if(client_id == m_current_id) {
			m_current_info = new_info;
			m_max_pcs = clamp(new_info.max_pcs, 1, 4);
		}
	} else
		GameModeClient::onMessage(sr, msg_type, source_id);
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
		out.push_back(ReplicatedVehicle{client_id,
										info.vehicle_type.empty() ? string("Hummer") : info.vehicle_type,
										driver->pos(), info.vehicle_angle, info.vehicle_hp});
	}
	return out;
}

const vector<GameClientStats> DeathMatchClient::stats() const {
	vector<GameClientStats> out;
	for(const auto &info : m_client_infos) {
		auto client_it = m_clients.find(info.first);
		string nick_name = client_it == m_clients.end() ? string() : client_it->second.nick_name;
		out.emplace_back(
			GameClientStats{nick_name, info.first, info.second.kills, info.second.deaths});
	}
	return out;
}

const UserMessage DeathMatchClient::userMessage(UserMessageType type) {
	if(type == UserMessageType::main) {
		if(m_current_info.is_respawning) {
			int time = (int)(m_current_info.next_respawn_time + 0.9999f);
			if(time > 0)
				return UserMessage{format("Respawning in %...", time)};
		}
	} else if(type == UserMessageType::log) {
	}

	return UserMessage();
}

}
