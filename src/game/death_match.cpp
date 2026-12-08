// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/death_match.h"
#include "game/actor.h"
#include "game/trigger.h"
#include "game/world.h"
#include "net/base.h"
#include <cctype>
#include <cmath>

namespace game {

namespace {
	constexpr int kClientMsgFireVehicleCannon = 1;

	int countInventoryItems(const ActorInventory &inv) {
		int total = 0;
		for(int n = 0; n < inv.size(); n++)
			total += inv[n].count;
		return total;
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

DeathMatchServer::ClientInfo::ClientInfo()
	: next_respawn_time(respawn_delay), kills(0), self_kills(0), deaths(0), team_id(0),
	  max_pcs(1), is_respawning(false), in_vehicle(false), vehicle_angle(0.0f), vehicle_hp(250),
	  vehicle_seat(0), vehicle_id(0), vehicle_cannon_cooldown(0.0f) {}

void DeathMatchServer::ClientInfo::save(MemoryStream &sr) const {
	sr.pack(next_respawn_time, kills, self_kills, deaths, team_id, max_pcs, is_respawning);
	sr.pack(in_vehicle, vehicle_angle, vehicle_hp);
	sr << vehicle_type;
	sr.pack(vehicle_seat, vehicle_id, vehicle_cannon_cooldown);
}

void DeathMatchServer::ClientInfo::load(MemoryStream &sr) {
	sr.unpack(next_respawn_time, kills, self_kills, deaths, team_id, max_pcs, is_respawning);
	if(!sr.atEnd()) {
		sr.unpack(in_vehicle, vehicle_angle, vehicle_hp);
		sr >> vehicle_type;
		if(!sr.atEnd()) {
			sr.unpack(vehicle_seat, vehicle_id, vehicle_cannon_cooldown);
		} else {
			vehicle_seat = 0;
			vehicle_id = 0;
			vehicle_cannon_cooldown = 0.0f;
		}
	} else {
		in_vehicle = false;
		vehicle_type.clear();
		vehicle_angle = 0.0f;
		vehicle_hp = 250;
		vehicle_seat = 0;
		vehicle_id = 0;
		vehicle_cannon_cooldown = 0.0f;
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
				m_vehicle_ram_cooldowns.erase(other_it.first);
				m_vehicle_sync_timers.erase(other_it.first);
				m_vehicle_last_pos.erase(other_it.first);
				replicateClientInfo(other_it.first, -1);
			}
		}
	}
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

		if(info.vehicle_cannon_cooldown > 0.0f) {
			info.vehicle_cannon_cooldown =
				max(0.0f, info.vehicle_cannon_cooldown - float(time_diff));
		}

		if(!info.in_vehicle) {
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
					info.vehicle_hp = 250;
					info.vehicle_angle = actor->dirAngle();
					info.vehicle_cannon_cooldown = 0.0f;
					m_vehicle_drivers[client_id] = pcs[i].entityRef();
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
			if(isTeamMode() && clientTeamFaction(other_pc.client_id) == shooter_team)
				continue;
			if(auto oinfo = m_client_infos.find(other_pc.client_id);
			   oinfo != m_client_infos.end() && oinfo->second.in_vehicle &&
			   oinfo->second.vehicle_id == info.vehicle_id && info.vehicle_id > 0)
				continue;
		} else if(isTeamMode() && other->factionId() == shooter_team) {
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
	return true;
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
			if(dit == m_vehicle_drivers.end() || dit->second == target_ref)
				dismountClient(target_idx.client_id, false);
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
		if(!sr.atEnd()) {
			int cmd = 0;
			sr.unpack(cmd);
			if(cmd == kClientMsgFireVehicleCannon && !sr.atEnd()) {
				float3 target_pos;
				sr.unpack(target_pos);
				fireClientVehicleCannon(source_id, target_pos);
			}
		}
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
	if(auto it = m_client_infos.find(client_id); it != m_client_infos.end() && it->second.in_vehicle)
		dismountClient(client_id, true);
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
