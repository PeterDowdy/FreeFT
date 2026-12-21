// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/game_mode.h"
#include "game/actor.h"
#include "game/brain.h"
#include "game/inventory.h"
#include "game/tile.h"
#include "game/trigger.h"
#include "game/turret.h"
#include "game/world.h"
#include "net/base.h"
#include <algorithm>
#include <cmath>

namespace game {

void GameClient::save(MemoryStream &sr) const {
	sr << nick_name;
	encodeInt(sr, (int)pcs.size());
	for(const auto &pc : pcs)
		pc.save(sr);
}

void GameClient::load(MemoryStream &sr) {
	sr >> nick_name;
	int count = clamp(decodeInt(sr), 0, 8);
	pcs.clear();
	for(int n = 0; n < count; n++)
		pcs.emplace_back(PlayableCharacter(sr));
}

GameMode::GameMode(World &world, int current_id) : m_world(world), m_current_id(current_id) {
	if(!m_world.isClient())
		initAISpawnZones();
}

GameMode::~GameMode() {}

bool GameMode::sendOrder(POrder &&order, EntityRef entity_ref) {
	if(ThinkingEntity *entity = m_world.refEntity<ThinkingEntity>(entity_ref))
		return entity->setOrder(std::move(order));
	return false;
}

void GameMode::attachAIs() {
	for(int n = 0; n < m_world.entityCount(); n++) {
		Actor *actor = m_world.refEntity<Actor>(n);
		// Hostile and neutral team actors get an AI; neutrals attack only the teams their retail
		// alignment makes them hostile to, and defend themselves (catalogue §5f.2).
		if(actor && isAiFaction(actor->factionId()))
			actor->attachAI<ActorBrain>(&m_world);
		Turret *turret = m_world.refEntity<Turret>(n);
		if(turret) {
			turret->attachAI<ActorBrain>(&m_world);
			ActorBrain *brain = static_cast<ActorBrain *>(turret->AI());
			// Converted retail maps: team relations decide (friendly turrets attack every team
			// hostile to the squad, hostile turrets the squad's side).
			// Maps without relations: a friendly turret uses the legacy rule (every faction
			// id > 0 is hostile, so hostile teams 2+t of any index), others shoot the squad.
			if(!m_world.factions().isValid() && turret->factionId() != 0)
				brain->setEnemyFactions({0});
		}
	}
}

void GameMode::tick(double time_diff) {
	if(!m_world.isClient())
		spawnAIs(time_diff);
}

void GameMode::initAISpawnZones() {
	for(int n = 0; n < m_world.entityCount(); n++) {
		Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(trigger && trigger->classId() == TriggerClassId::spawn_zone &&
		   trigger->factionId() != 0) {
			AISpawnZone spawn;
			spawn.ref = trigger->ref();
			spawn.next_spawn_time = 0.0;
			spawn.entities.resize(trigger->spawnLimit());
			m_spawn_zones.emplace_back(spawn);
		}
	}
}

void GameMode::spawnAIs(double time_diff) {
	for(auto &spawn : m_spawn_zones) {
		const Trigger *spawn_zone = m_world.refEntity<Trigger>(spawn.ref);
		if(!spawn_zone)
			continue;

		spawn.next_spawn_time -= time_diff;
		if(spawn.next_spawn_time <= 0.0) {
			int idx = -1;

			for(int n = 0; n < (int)spawn.entities.size(); n++) {
				const Actor *ai = m_world.refEntity<Actor>(spawn.entities[n]);
				bool is_dead = ai && ai->isDead();

				if((idx == -1 && is_dead) || !ai)
					idx = n;
			}

			if(idx != -1) {
				m_world.removeEntity(spawn.entities[idx]);

				EntityRef ai = spawnActor(spawn.ref, getProto("rad_scorpion", ProtoId::actor),
										  ActorInventory());
				spawn.entities[idx] = ai;
				if(ai) {
					Actor *actor = m_world.refEntity<Actor>(ai);
					DASSERT(actor);
					actor->attachAI<ActorBrain>(&m_world);
				}
			}

			spawn.next_spawn_time = spawn_zone->spawnDelay();
		}
	}
}

game::EntityRef GameMode::findSpawnZone(int faction_id) const {
	Trigger *spawn_zone = nullptr;

	vector<Trigger *> spawn_zones;
	for(int n = 0; n < m_world.entityCount(); n++) {
		Trigger *trigger = m_world.refEntity<Trigger>(n);
		if(trigger && trigger->classId() == TriggerClassId::spawn_zone &&
		   trigger->factionId() == faction_id)
			spawn_zones.push_back(trigger);
	}

	return spawn_zones.empty() ? EntityRef() : spawn_zones[rand() % spawn_zones.size()]->ref();
}

EntityRef GameMode::spawnActor(EntityRef spawn_zone_ref, const Proto &proto,
							   const ActorInventory &inv) {
	const Trigger *spawn_zone = m_world.refEntity<Trigger>(spawn_zone_ref);
	if(!spawn_zone)
		return EntityRef();

	ActorInventory temp = inv;
	PEntity entity = (PEntity) new Actor(proto, temp);

	FBox spawn_box = spawn_zone->boundingBox();
	float3 bbox_size = entity->bboxSize();
	spawn_box = {spawn_box.min(), spawn_box.max() - float3(bbox_size.x, 0, bbox_size.z)};

	const int2 map_dims = m_world.tileMap().dimensions();
	const float max_x = max(1.0f, (float)map_dims.x - bbox_size.x - 1.0f);
	const float max_z = max(1.0f, (float)map_dims.y - bbox_size.z - 1.0f);

	auto trySpawnAt = [&](const float3 &candidate) -> bool {
		float3 test_pos = candidate + float3(0.0f, 1.0f, 0.0f);
		FBox bbox(test_pos, test_pos + bbox_size);
		if(!m_world.isInside(bbox))
			return false;
		ObjectRef isect = m_world.findAny(bbox, {Flags::all | Flags::colliding});
		return isect.empty();
	};

	float3 spawn_pos;
	bool found = false;

	// 1. Primary: random attempts inside the Trigger spawn zone box.
	int it_max = 100;
	for(int it = 0; it < it_max; it++) {
		float3 candidate = spawn_box.min() +
						   float3(frand() * spawn_box.width(), 0.0f, frand() * spawn_box.depth());
		if(trySpawnAt(candidate)) {
			spawn_pos = candidate;
			found = true;
			break;
		}
	}

	const float3 zone_center = spawn_zone->boundingBox().center();
	const float base_y = spawn_box.min().y;
	const NaviMap *navi = m_world.naviMap(2);

	// 2. Fallback 1: deterministic expanding ring search around the spawn zone center.
	if(!found) {
		for(int radius = 8; radius <= 80 && !found; radius += 4) {
			constexpr int num_angles = 16;
			for(int a = 0; a < num_angles; a++) {
				float angle = (float)a * (2.0f * pi / (float)num_angles);
				float x = clamp(zone_center.x + std::cos(angle) * (float)radius, 1.0f, max_x);
				float z = clamp(zone_center.z + std::sin(angle) * (float)radius, 1.0f, max_z);

				float y = base_y;
				if(navi) {
					int qid = navi->findQuad(int3((int)x, (int)base_y + 2, (int)z));
					if(qid < 0)
						qid = navi->findQuad(int3((int)x, 255, (int)z));
					if(qid < 0)
						continue;
					y = (float)(*navi)[qid].max_height;
				}

				float3 candidate(x, y, z);
				if(trySpawnAt(candidate)) {
					spawn_pos = candidate;
					found = true;
					break;
				}
			}
		}
	}

	// 3. Fallback 2: scan walkable quads on naviMap(2) sorted by distance to spawn zone center.
	if(!found && navi && navi->quadCount() > 0) {
		vector<pair<float, int>> quads;
		quads.reserve(navi->quadCount());
		float2 center_xz(zone_center.x, zone_center.z);

		for(int q = 0; q < navi->quadCount(); q++) {
			const NaviMap::Quad &quad = (*navi)[q];
			if(quad.is_disabled)
				continue;

			float2 qcenter = float2(quad.rect.center());
			quads.emplace_back(distanceSq(qcenter, center_xz), q);
		}

		std::sort(quads.begin(), quads.end(),
				  [](const pair<float, int> &a, const pair<float, int> &b) {
					  return a.first < b.first;
				  });

		int step_x = max(2, (int)std::ceil(bbox_size.x));
		int step_z = max(2, (int)std::ceil(bbox_size.z));

		for(const auto &entry : quads) {
			const NaviMap::Quad &quad = (*navi)[entry.second];
			float y = (float)quad.max_height;

			// Test quad center first.
			float cx = clamp((float)quad.rect.center().x - bbox_size.x * 0.5f, (float)quad.rect.x(),
							 max((float)quad.rect.x(), (float)quad.rect.ex() - bbox_size.x));
			float cz = clamp((float)quad.rect.center().y - bbox_size.z * 0.5f, (float)quad.rect.y(),
							 max((float)quad.rect.y(), (float)quad.rect.ey() - bbox_size.z));
			float3 center_cand(cx, y, cz);
			if(trySpawnAt(center_cand)) {
				spawn_pos = center_cand;
				found = true;
				break;
			}

			// Scan grid positions inside the quad.
			for(int z = quad.rect.y(); z < quad.rect.ey() && !found; z += step_z) {
				for(int x = quad.rect.x(); x < quad.rect.ex(); x += step_x) {
					float3 candidate((float)x, y, (float)z);
					if(trySpawnAt(candidate)) {
						spawn_pos = candidate;
						found = true;
						break;
					}
				}
			}
			if(found)
				break;
		}
	}

	if(!found)
		return EntityRef();

	entity->setPos(spawn_pos);
	EntityRef out = m_world.addEntity(std::move(entity));
	Actor *actor = m_world.refEntity<Actor>(out);
	actor->fixPosition();
	actor->setFactionId(spawn_zone->factionId());
	return out;
}

bool GameMode::respawnPC(const PCIndex &index, EntityRef spawn_zone, const ActorInventory &inv) {
	DASSERT(isValidIndex(index));

	PlayableCharacter *pc = this->pc(index);
	if(pc->entityRef())
		m_world.removeEntity(pc->entityRef());

	EntityRef actor_ref = spawnActor(spawn_zone, pc->character().proto(), inv);
	if(!actor_ref) {
		pc->setEntityRef(EntityRef());
		if(m_world.isServer()) {
			auto temp = memorySaver();
			temp << MessageId::update_client;
			encodeInt(temp, index.client_id);
			m_clients[index.client_id].save(temp);
			m_world.sendMessage(temp.data(), -1);
		}
		return false;
	}

	pc->setEntityRef(actor_ref);
	Actor *actor = m_world.refEntity<Actor>(actor_ref);
	DASSERT(actor);
	actor->setClientId(index.client_id);
	actor->setColors(pc->character().colors());
	return true;
}

GameClient *GameMode::client(int client_id) {
	auto it = m_clients.find(client_id);
	return it == m_clients.end() ? nullptr : &it->second;
}

PlayableCharacter *GameMode::pc(const PCIndex &index) {
	if(!isValidIndex(index))
		return nullptr;
	return &m_clients[index.client_id].pcs[index.pc_id];
}

bool GameMode::isValidIndex(const PCIndex &index) const {
	const GameClient *client = this->client(index.client_id);
	return client && index.pc_id >= 0 && index.pc_id < (int)client->pcs.size();
}

const PCIndex GameMode::findPC(EntityRef ref) const {
	if(const Actor *actor = m_world.refEntity<Actor>(ref))
		if(const GameClient *client = this->client(actor->clientId()))
			for(int n = 0; n < (int)client->pcs.size(); n++)
				if(client->pcs[n].entityRef() == ref)
					return PCIndex(actor->clientId(), n);
	return PCIndex();
}

GameModeServer::GameModeServer(World &world) : GameMode(world, -1) { ASSERT(world.isServer()); }

void GameModeServer::tick(double time_diff) { GameMode::tick(time_diff); }

void GameModeServer::onMessage(MemoryStream &sr, MessageId msg_type, int source_id) {
	if(msg_type == MessageId::actor_order) {
		EntityRef actor_ref;
		POrder order;
		actor_ref.load(sr);
		order.reset(Order::construct(sr));

		auto it = m_clients.find(source_id);
		if(it != m_clients.end() && order) {
			for(int n = 0; n < (int)it->second.pcs.size(); n++)
				if(it->second.pcs[n].entityRef() == actor_ref) {
					sendOrder(std::move(order), actor_ref);
					break;
				}
		}
	} else if(msg_type == MessageId::update_client) {
		m_clients[source_id].load(sr);
		//TODO: verification?
		replicateClient(source_id);
	}
}

void GameModeServer::replicateClient(int client_id, int target_id) {
	auto temp = memorySaver();
	temp << MessageId::update_client;
	encodeInt(temp, client_id);
	m_clients[client_id].save(temp);
	m_world.sendMessage(temp.data(), target_id);
}

void GameModeServer::onClientConnected(int client_id, const string &nick_name) {
	GameClient new_client;
	new_client.nick_name = nick_name;
	m_clients[client_id] = new_client;
	replicateClient(client_id, -1);
	for(auto &it : m_clients)
		replicateClient(it.first, client_id);
}

void GameModeServer::onClientDisconnected(int client_id) {
	auto del_it = m_clients.find(client_id);
	if(del_it != m_clients.end()) {
		for(auto &pc : del_it->second.pcs)
			m_world.removeEntity(pc.entityRef());
		m_clients.erase(del_it);

		auto temp = memorySaver();
		temp << MessageId::remove_client;
		encodeInt(temp, client_id);
		m_world.sendMessage(temp.data(), -1);
	}
}

GameModeClient::GameModeClient(World &world, int client_id, const string &nick_name)
	: GameMode(world, client_id) {
	m_current.nick_name = nick_name;
	ASSERT(world.isClient());
	m_max_pcs = 1;
}

void GameModeClient::tick(double time_diff) { GameMode::tick(time_diff); }

void GameModeClient::onMessage(MemoryStream &sr, MessageId msg_type, int source_id) {
	if(msg_type == MessageId::update_client) {
		GameClient new_client;
		int new_id = decodeInt(sr);
		new_client.load(sr);
		m_clients[new_id] = new_client;

		if(new_id == m_current_id)
			m_current = new_client;
	} else if(msg_type == MessageId::remove_client) {
		onClientDisconnected(decodeInt(sr));
	}
}

void GameModeClient::onClientDisconnected(int client_id) { m_clients.erase(client_id); }

bool GameModeClient::sendOrder(POrder &&order, EntityRef entity_ref) {
	if(!order || !entity_ref)
		return false;

	auto temp = memorySaver();
	temp << MessageId::actor_order;
	entity_ref.save(temp);
	temp << order->typeId();
	order->save(temp);
	m_world.sendMessage(temp.data());
	return true;
}

bool GameModeClient::addPC(const PlayableCharacter &new_char) {
	if((int)m_current.pcs.size() >= m_max_pcs)
		return false;

	for(const auto &pc : m_current.pcs)
		if(pc.character().name() == new_char.character().name())
			return false;

	m_current.pcs.push_back(new_char);
	auto temp = memorySaver();
	temp << MessageId::update_client;
	m_current.save(temp);
	m_world.sendMessage(temp.data());
	return true;
}

bool GameModeClient::setPCClassId(const Character &character, int class_id) {
	for(auto &pc : m_current.pcs)
		if(pc.character() == character) {
			pc.setClassId(class_id);
			auto temp = memorySaver();
			temp << MessageId::update_client;
			m_current.save(temp);
			m_world.sendMessage(temp.data());
			return true;
		}

	return false;
}

}
