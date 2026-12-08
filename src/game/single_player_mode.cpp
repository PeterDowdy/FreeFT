// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/single_player_mode.h"
#include "game/actor.h"
#include "game/world.h"

namespace game {

string SinglePlayerMode::nextCampaignMap(Str current_map) {
	if(current_map == "tut1.xml")
		return "tut2a.xml";
	if(current_map == "tut2a.xml")
		return "tut2b.xml";
	if(current_map == "tut2b.xml")
		return "tut2c.xml";
	if(current_map == "tut2c.xml")
		return "bunker01.xml";
	return "";
}

SinglePlayerMode::SinglePlayerMode(World &world, Character character) : GameMode(world, 0) {
	if(Str(m_world.mapName()) != "tut1.xml")
		attachAIs();

	ASSERT(!world.isServer() && !world.isClient());

	// Collect all player spawn zones (faction 0), up to 6
	vector<EntityRef> zones;
	for(int n = 0; n < m_world.entityCount() && (int)zones.size() < 6; n++) {
		if(auto *trigger = m_world.refEntity<Trigger>(n)) {
			if(trigger->classId() == TriggerClassId::spawn_zone && trigger->factionId() == 0)
				zones.push_back(trigger->ref());
		}
	}

	if(zones.empty()) {
		// Fall back to any spawn zone on the map, or synthesize one on a walkable NaviMap quad
		EntityRef spawn_zone;
		for(int n = 0; n < m_world.entityCount() && !spawn_zone; n++) {
			if(auto *trigger = m_world.refEntity<Trigger>(n))
				if(trigger->classId() == TriggerClassId::spawn_zone)
					spawn_zone = trigger->ref();
		}
		if(!spawn_zone) {
			FBox fallback_box(float3(16.0f, 0.0f, 16.0f), float3(48.0f, 16.0f, 48.0f));
			if(const NaviMap *navi = m_world.naviMap(2)) {
				int2 center = m_world.tileMap().dimensions() / 2;
				int best_q = -1;
				float best_score = -1.0f;
				for(int q = 0; q < navi->quadCount(); q++) {
					const auto &quad = (*navi)[q];
					if(quad.is_disabled || quad.rect.width() < 6 || quad.rect.height() < 6)
						continue;
					float area = float(quad.rect.width() * quad.rect.height());
					float dist = distance(float2(quad.rect.center()), float2(center));
					float score = area / (1.0f + dist * 0.05f);
					if(score > best_score) {
						best_score = score;
						best_q = q;
					}
				}
				if(best_q != -1) {
					const auto &quad = (*navi)[best_q];
					float3 bmin(float(quad.rect.x()), float(quad.min_height),
								float(quad.rect.y()));
					float3 bmax(float(quad.rect.ex()), float(quad.max_height) + 16.0f,
								float(quad.rect.ey()));
					fallback_box = FBox(bmin, bmax);
				}
			}
			printf("Info: No spawn zone found on map '%s', using fallback spawn area.\n",
				   m_world.mapName());
			auto trigger = PEntity(new Trigger(TriggerClassId::spawn_zone, fallback_box));
			static_cast<Trigger *>(trigger.get())->setFactionId(0);
			spawn_zone = m_world.addEntity(std::move(trigger));
		}
		zones.push_back(spawn_zone);
	}

	static const char *s_squad_names[6] = {"Rex", "Stitch", "Farsight", "Jax", "Ice", "Fargo"};

	GameClient client;
	client.nick_name = s_squad_names[0];
	for(int i = 0; i < (int)zones.size(); i++) {
		Character member(s_squad_names[i], "CORE_prefab2", "male");
		client.pcs.emplace_back(PlayableCharacter(member, CharacterClass::defaultId()));
	}
	m_clients[0] = client;

	m_active_pc = 0;
	m_pc = pc(PCIndex(0, 0));
	DASSERT(m_pc);

	ActorInventory inventory;
	{
		inventory.add(findProto("plasma_rifle", ProtoId::weapon), 1);
		inventory.add(findProto("laser_rifle", ProtoId::weapon), 1);
		inventory.add(findProto("heavy_laser_rifle", ProtoId::weapon), 1);
		inventory.add(findProto("uzi", ProtoId::weapon), 1);
		inventory.add(findProto("rocket_launcher", ProtoId::weapon), 1);
		inventory.add(findProto("ak47", ProtoId::weapon), 1);
		inventory.add(findProto("beretta", ProtoId::weapon), 1);
		inventory.add(findProto("gatling_laser", ProtoId::weapon), 1);
		inventory.add(findProto("m60", ProtoId::weapon), 1);
		inventory.add(findProto("pulse_rifle", ProtoId::weapon), 1);

		inventory.add(findProto("leather_armour", ProtoId::armour), 1);
		inventory.add(findProto("power_armour", ProtoId::armour), 1);
		inventory.add(findProto("metal_armour", ProtoId::armour), 1);
		inventory.add(findProto("mutant_armour", ProtoId::armour), 1);
		inventory.add(findProto("ghoul_armour", ProtoId::armour), 1);

		inventory.add(findProto("762mm", ProtoId::ammo), 250);
		inventory.add(findProto("9mm_ap", ProtoId::ammo), 100);
		inventory.add(findProto("9mm_ball", ProtoId::ammo), 100);
		inventory.add(findProto("9mm_jhp", ProtoId::ammo), 100);
		inventory.add(findProto("rocket_ap", ProtoId::ammo), 100);
		inventory.add(findProto("fusion_cell", ProtoId::ammo), 300);

		int armour_id = inventory.find(findProto("leather_armour", ProtoId::armour));
		if(armour_id != -1)
			inventory.equip(armour_id);
		int weapon_id = inventory.find(findProto("uzi", ProtoId::weapon));
		if(weapon_id != -1)
			inventory.equip(weapon_id);
		int ammo_id = inventory.find(findProto("9mm_ball", ProtoId::ammo));
		if(ammo_id != -1)
			inventory.equip(ammo_id, 30);
	}

	for(int i = 0; i < (int)zones.size(); i++)
		respawnPC(PCIndex(0, i), zones[i], inventory);

	m_initial_enemies = 0;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Actor *actor = m_world.refEntity<Actor>(n);
		if(actor && actor->factionId() > 0 && !actor->isDead())
			m_initial_enemies++;
	}
	m_living_enemies = m_initial_enemies;
}

string SinglePlayerMode::consumeNextMap() {
	string out = std::move(m_pending_next_map);
	m_pending_next_map.clear();
	return out;
}

string SinglePlayerMode::consumeSpeechTag() {
	string out = std::move(m_pending_speech_tag);
	m_pending_speech_tag.clear();
	return out;
}

int SinglePlayerMode::pcCount() const {
	const GameClient *c = client(0);
	return c ? (int)c->pcs.size() : 0;
}

void SinglePlayerMode::selectPC(int index) {
	int count = pcCount();
	if(count <= 0)
		return;
	m_active_pc = clamp(index, 0, count - 1);
	m_pc = pc(PCIndex(0, m_active_pc));
}

PlayableCharacter *SinglePlayerMode::pcAt(int index) { return pc(PCIndex(0, index)); }

const PlayableCharacter *SinglePlayerMode::pcAt(int index) const { return pc(PCIndex(0, index)); }

void SinglePlayerMode::tick(double time_diff) {
	GameMode::tick(time_diff);

	int living = 0;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Actor *actor = m_world.refEntity<Actor>(n);
		if(actor && actor->factionId() > 0 && !actor->isDead())
			living++;
	}
	m_living_enemies = living;

	auto client_it = m_clients.find(0);
	if(client_it != m_clients.end()) {
		for(const auto &pc_entry : client_it->second.pcs) {
			const Actor *actor = m_world.refEntity<Actor>(pc_entry.entityRef());
			if(!actor || actor->isDead())
				continue;

			FBox actor_box = actor->boundingBox();
			for(int n = 0; n < m_world.entityCount(); n++) {
				const Trigger *trigger = m_world.refEntity<Trigger>(n);
				if(!trigger)
					continue;

				if(trigger->classId() == TriggerClassId::exit_zone) {
					if(m_pending_next_map.empty() && overlaps(actor_box, trigger->boundingBox())) {
						string next = !trigger->targetMap().empty() ?
										  trigger->targetMap() :
										  nextCampaignMap(m_world.mapName());
						if(!next.empty()) {
							printf("Exit zone reached! Advancing to %s\n", next.c_str());
							m_pending_next_map = std::move(next);
						}
					}
				} else if(trigger->classId() == TriggerClassId::speech_zone) {
					if(!trigger->tag().empty() && trigger->tag() != m_last_speech_zone &&
					   overlaps(actor_box, trigger->boundingBox())) {
						m_last_speech_zone = trigger->tag();
						m_pending_speech_tag = trigger->tag();
					}
				}
			}
		}
	}

	Str map_name = m_world.mapName();
	bool is_combat_tut =
		map_name == "tut2a.xml" || map_name == "tut2b.xml" || map_name == "tut2c.xml";
	if(is_combat_tut && m_initial_enemies > 0 && m_living_enemies == 0 && !m_mission_complete) {
		m_mission_complete = true;
		m_complete_timer = 2.5;
		m_pending_speech_tag = "SUCCESS";
	}

	if(m_mission_complete && m_pending_next_map.empty()) {
		m_complete_timer -= time_diff;
		if(m_complete_timer <= 0.0) {
			string next = nextCampaignMap(map_name);
			if(!next.empty()) {
				printf("Mission complete! Advancing to %s\n", next.c_str());
				m_pending_next_map = std::move(next);
			}
		}
	}
}

}
