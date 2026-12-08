// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/single_player_mode.h"
#include "game/actor.h"
#include "game/world.h"

namespace game {

SinglePlayerMode::SinglePlayerMode(World &world, Character character) : GameMode(world, 0) {
	attachAIs();
	//		for(int n =0; n < m_world.entityCount(); n++)
	//			if(m_world.refEntity<Trigger>(n) && m_world.refEntity<Trigger>(n)->factionId() > 0)
	//				m_world.removeEntity(m_world.refEntity(n)->ref());

	GameClient client;
	client.nick_name = character.name();
	client.pcs.emplace_back(PlayableCharacter(character, CharacterClass::defaultId()));
	m_clients[0] = client;

	m_pc = pc(PCIndex(0, 0));
	DASSERT(m_pc);

	ASSERT(!world.isServer() && !world.isClient());

	EntityRef spawn_zone = findSpawnZone(0);
	if(!spawn_zone) {
		// Fall back to any spawn zone on the map, or synthesize one on a walkable NaviMap quad
		for(int n = 0; n < m_world.entityCount() && !spawn_zone; n++) {
			if(auto *trigger = m_world.refEntity<Trigger>(n))
				if(trigger->classId() == TriggerClassId::spawn_zone)
					spawn_zone = trigger->ref();
		}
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
				float3 bmin(float(quad.rect.x()), float(quad.min_height), float(quad.rect.y()));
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
	}

	respawnPC(PCIndex(0, 0), spawn_zone, inventory);
}

void SinglePlayerMode::tick(double time_diff) { GameMode::tick(time_diff); }

}
