// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/death_match.h"
#include "game/actor.h"
#include "game/trigger.h"
#include "game/world.h"
#include "net/base.h"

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
	  max_pcs(1), is_respawning(false) {}

void DeathMatchServer::ClientInfo::save(MemoryStream &sr) const {
	sr.pack(next_respawn_time, kills, self_kills, deaths, team_id, max_pcs, is_respawning);
}

void DeathMatchServer::ClientInfo::load(MemoryStream &sr) {
	sr.unpack(next_respawn_time, kills, self_kills, deaths, team_id, max_pcs, is_respawning);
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

		if(notify_client)
			replicateClientInfo(client_id, -1);
	}
}

void DeathMatchServer::onKill(EntityRef target_ref, EntityRef killer_ref) {
	PCIndex target_idx = findPC(target_ref);
	PCIndex killer_idx = findPC(killer_ref);
	PlayableCharacter *target_pc = pc(target_idx);
	PlayableCharacter *killer_pc = pc(killer_idx);

	bool self_kill = killer_ref == target_ref;
	if(target_pc) {
		m_client_infos[target_idx.client_id].deaths++;
		if(self_kill)
			m_client_infos[target_idx.client_id].self_kills++;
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
	GameModeServer::onClientDisconnected(client_id);
	m_client_infos.erase(client_id);
	m_objective_cooldowns.erase(client_id);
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
