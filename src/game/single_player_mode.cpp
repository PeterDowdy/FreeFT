// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/single_player_mode.h"
#include "game/actor.h"
#include "game/all_orders.h"
#include "game/world.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace game {

CampaignState &SinglePlayerMode::campaignState() {
	static CampaignState s_state;
	return s_state;
}

string SinglePlayerMode::nextCampaignMap(Str current_map) {
	if(current_map == "tut1.xml")
		return "tut2a.xml";
	if(current_map == "tut2a.xml")
		return "tut2b.xml";
	if(current_map == "tut2b.xml")
		return "tut2c.xml";
	if(current_map == "tut2c.xml")
		return "bunker01.xml";

	string map_str(current_map);
	if(map_str.starts_with("mission")) {
		int num = 0;
		bool has_digits = false;
		for(size_t i = 7; i < map_str.size() && std::isdigit((unsigned char)map_str[i]); i++) {
			num = num * 10 + (map_str[i] - '0');
			has_digits = true;
		}
		if(has_digits) {
			if(num >= 1 && num <= 4)
				return "bunker01.xml";
			if(num >= 5 && num <= 8)
				return "bunker02.xml";
			if(num >= 9 && num <= 12)
				return "bunker03.xml";
			if(num >= 15 && num <= 19)
				return "bunker04.xml";
			if(num >= 21 && num <= 25)
				return "bunker05.xml";
			if(num == 26)
				return "VICTORY";
		}
	}
	return "";
}

static string xmlEscape(const string &text) {
	string out;
	out.reserve(text.size());
	for(char c : text) {
		if(c == '&')
			out += "&amp;";
		else if(c == '<')
			out += "&lt;";
		else if(c == '>')
			out += "&gt;";
		else
			out.push_back(c);
	}
	return out;
}

static string xmlUnescape(const string &text) {
	string out;
	out.reserve(text.size());
	for(size_t i = 0; i < text.size(); i++) {
		if(text[i] == '&') {
			if(text.compare(i, 5, "&amp;") == 0) {
				out.push_back('&');
				i += 4;
				continue;
			}
			if(text.compare(i, 4, "&lt;") == 0) {
				out.push_back('<');
				i += 3;
				continue;
			}
			if(text.compare(i, 4, "&gt;") == 0) {
				out.push_back('>');
				i += 3;
				continue;
			}
		}
		out.push_back(text[i]);
	}
	return out;
}

static bool extractXmlTag(const string &line, const string &tag, string &out_val) {
	string open = "<" + tag + ">";
	string close = "</" + tag + ">";
	size_t a = line.find(open);
	if(a == string::npos)
		return false;
	a += open.size();
	size_t b = line.find(close, a);
	if(b == string::npos)
		return false;
	out_val = xmlUnescape(line.substr(a, b - a));
	return true;
}

bool SinglePlayerMode::saveCampaign(const string &current_map) {
	namespace fs = std::filesystem;
	std::error_code ec;
	fs::path save_path("data/campaign_save.xml");
	if(save_path.has_parent_path())
		fs::create_directories(save_path.parent_path(), ec);

	std::ofstream file(save_path, std::ios::out | std::ios::trunc);
	if(!file)
		return false;

	const auto &state = campaignState();
	file << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
	file << "<campaign>\n";
	file << "  <current_map>" << xmlEscape(current_map) << "</current_map>\n";
	file << "  <scrip>" << state.scrip << "</scrip>\n";
	file << "  <vehicle>" << xmlEscape(state.vehicle) << "</vehicle>\n";
	file << "  <owns_apc>" << (state.owns_apc ? 1 : 0) << "</owns_apc>\n";
	file << "  <squad_roster>\n";
	for(const auto &member : state.squad_roster)
		file << "    <member>" << xmlEscape(member) << "</member>\n";
	file << "  </squad_roster>\n";
	file << "  <completed_missions>\n";
	for(const auto &mission : state.completed_missions)
		file << "    <mission>" << xmlEscape(mission) << "</mission>\n";
	file << "  </completed_missions>\n";
	file << "</campaign>\n";
	return file.good();
}

bool SinglePlayerMode::loadCampaign(string &out_map) {
	std::ifstream file("data/campaign_save.xml");
	if(!file)
		return false;

	CampaignState loaded;
	loaded.squad_roster.clear();
	loaded.completed_missions.clear();
	string parsed_map;

	string line;
	while(std::getline(file, line)) {
		string val;
		if(extractXmlTag(line, "current_map", val)) {
			parsed_map = std::move(val);
		} else if(extractXmlTag(line, "scrip", val)) {
			char *end = nullptr;
			long v = std::strtol(val.c_str(), &end, 10);
			if(end && *end == '\0')
				loaded.scrip = (int)v;
		} else if(extractXmlTag(line, "vehicle", val)) {
			loaded.vehicle = std::move(val);
		} else if(extractXmlTag(line, "owns_apc", val)) {
			loaded.owns_apc = (val == "1" || val == "true");
		} else if(extractXmlTag(line, "member", val)) {
			if(!val.empty())
				loaded.squad_roster.push_back(std::move(val));
		} else if(extractXmlTag(line, "mission", val)) {
			if(!val.empty())
				loaded.completed_missions.insert(std::move(val));
		}
	}

	if(parsed_map.empty())
		return false;
	if(loaded.squad_roster.empty())
		loaded.squad_roster.push_back("Rex");
	if(loaded.vehicle.empty())
		loaded.vehicle = "None (On Foot)";

	campaignState() = std::move(loaded);
	out_map = std::move(parsed_map);
	return true;
}

ActorInventory SinglePlayerMode::defaultSquadInventory() {
	ActorInventory inventory;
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

	if(auto p = findProto("stimpak", ProtoId::other))
		inventory.add(p, 2);

	int armour_id = inventory.find(findProto("leather_armour", ProtoId::armour));
	if(armour_id != -1)
		inventory.equip(armour_id);
	int weapon_id = inventory.find(findProto("uzi", ProtoId::weapon));
	if(weapon_id != -1)
		inventory.equip(weapon_id);
	int ammo_id = inventory.find(findProto("9mm_ball", ProtoId::ammo));
	if(ammo_id != -1)
		inventory.equip(ammo_id, 30);
	return inventory;
}

SinglePlayerMode::SinglePlayerMode(World &world, Character character) : GameMode(world, 0) {
	string map_name = m_world.mapName();
	bool is_bunker = map_name.starts_with("bunker");
	bool is_tut = map_name.starts_with("tut");

	if(map_name != "tut1.xml" && !is_bunker)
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
	m_pc_spawn_zones = zones;

	static const char *s_squad_names[6] = {"Rex", "Stitch", "Farsight", "Jax", "Ice", "Fargo"};

	vector<string> spawn_names;
	if(is_tut) {
		for(int i = 0; i < (int)zones.size() && i < 6; i++)
			spawn_names.push_back(s_squad_names[i]);
	} else {
		auto &roster = campaignState().squad_roster;
		if(roster.empty())
			roster.push_back("Rex");
		int count = min((int)roster.size(), 6);
		for(int i = 0; i < count; i++)
			spawn_names.push_back(roster[i]);
	}

	GameClient client;
	client.nick_name = spawn_names.empty() ? string("Rex") : spawn_names[0];
	for(const auto &name : spawn_names) {
		Character member(name, "CORE_prefab2", "male");
		client.pcs.emplace_back(PlayableCharacter(member, CharacterClass::defaultId()));
	}
	m_clients[0] = client;

	m_active_pc = 0;
	m_pc = pc(PCIndex(0, 0));
	DASSERT(m_pc);

	ActorInventory inventory = defaultSquadInventory();
	for(int i = 0; i < (int)spawn_names.size(); i++)
		respawnPC(PCIndex(0, i), m_pc_spawn_zones[i % (int)m_pc_spawn_zones.size()], inventory);

	m_initial_enemies = 0;
	for(int n = 0; n < m_world.entityCount(); n++) {
		const Actor *actor = m_world.refEntity<Actor>(n);
		if(actor && actor->factionId() > 0 && !actor->isDead())
			m_initial_enemies++;
	}
	m_living_enemies = m_initial_enemies;
}

bool SinglePlayerMode::recruitMember(const string &name, int cost) {
	auto &state = campaignState();
	if(pcCount() >= 6 || state.scrip < cost || m_pc_spawn_zones.empty())
		return false;
	if(std::find(state.squad_roster.begin(), state.squad_roster.end(), name) !=
	   state.squad_roster.end())
		return false;

	auto client_it = m_clients.find(0);
	if(client_it == m_clients.end())
		return false;

	state.scrip -= cost;
	state.squad_roster.push_back(name);

	int new_idx = (int)client_it->second.pcs.size();
	Character member(name, "CORE_prefab2", "male");
	client_it->second.pcs.emplace_back(PlayableCharacter(member, CharacterClass::defaultId()));

	EntityRef zone = m_pc_spawn_zones[new_idx % (int)m_pc_spawn_zones.size()];
	respawnPC(PCIndex(0, new_idx), zone, defaultSquadInventory());
	m_pc = pc(PCIndex(0, m_active_pc));
	return true;
}

bool SinglePlayerMode::dismissMember(const string &name) {
	auto &state = campaignState();
	auto it = std::find(state.squad_roster.begin(), state.squad_roster.end(), name);
	if(it == state.squad_roster.end() || it == state.squad_roster.begin())
		return false;

	state.squad_roster.erase(it);

	auto client_it = m_clients.find(0);
	if(client_it != m_clients.end()) {
		auto &pcs = client_it->second.pcs;
		for(int i = 1; i < (int)pcs.size(); i++) {
			if(pcs[i].character().name() == name) {
				if(pcs[i].entityRef())
					m_world.removeEntity(pcs[i].entityRef());
				pcs.erase(pcs.begin() + i);
				break;
			}
		}
	}

	int count = pcCount();
	m_active_pc = count > 0 ? clamp(m_active_pc, 0, count - 1) : 0;
	m_pc = count > 0 ? pc(PCIndex(0, m_active_pc)) : nullptr;
	return true;
}

void SinglePlayerMode::healSquad() {
	auto client_it = m_clients.find(0);
	if(client_it == m_clients.end())
		return;

	for(const auto &pc_entry : client_it->second.pcs) {
		Actor *actor = m_world.refEntity<Actor>(pc_entry.entityRef());
		if(!actor || actor->isDead())
			continue;
		int max_hp = int(actor->proto().actor->hit_points);
		int missing = max_hp - actor->hitPoints();
		if(missing > 0) {
			float damage_res =
				clamp(1.0f - actor->inventory().armour().proto().damage_resistance, 0.01f, 1.0f);
			float heal_damage = -(float(missing) + 0.5f) / damage_res;
			actor->onImpact(DamageType::laser, heal_damage, float3(0, 0, 0), actor->ref());
			if(actor->currentOrder() == OrderTypeId::get_hit)
				actor->setOrder(POrder(new IdleOrder()), true);
		}
	}
}

bool SinglePlayerMode::useStimpak(Actor *actor, int *out_healed, string *out_item_name) {
	if(!actor || actor->isDead())
		return false;

	int max_hp = int(actor->proto().actor->hit_points);
	int missing = max_hp - actor->hitPoints();
	if(missing <= 0)
		return false;

	struct MedItem {
		const char *proto_id;
		const char *display_name;
		int heal_hp;
	};
	static constexpr MedItem s_med_items[3] = {
		{"super_stimpak", "Super Stimpak", 80},
		{"stimpak", "Stimpak", 40},
		{"first_aid_kit", "First Aid Kit", 30},
	};

	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	for(const auto &med : s_med_items) {
		ProtoIndex pidx = findProto(med.proto_id, ProtoId::other);
		if(!pidx.isValid())
			continue;
		int entry_id = inv.find(Item(pidx));
		if(entry_id == -1)
			continue;

		inv.remove(entry_id, 1);
		int heal_amount = min(missing, med.heal_hp);
		float damage_res =
			clamp(1.0f - actor->inventory().armour().proto().damage_resistance, 0.01f, 1.0f);
		float heal_damage = -(float(heal_amount) + 0.5f) / damage_res;
		actor->onImpact(DamageType::laser, heal_damage, float3(0, 0, 0), actor->ref());
		if(actor->currentOrder() == OrderTypeId::get_hit)
			actor->setOrder(POrder(new IdleOrder()), true);

		if(out_healed)
			*out_healed = heal_amount;
		if(out_item_name)
			*out_item_name = med.display_name;
		return true;
	}
	return false;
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

	bool overlapping_bunker_exit = false;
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
					if(overlaps(actor_box, trigger->boundingBox())) {
						if(trigger->tag() == "BunkerExit") {
							overlapping_bunker_exit = true;
							if(!m_in_bunker_exit) {
								m_in_bunker_exit = true;
								m_pending_speech_tag = "OPEN_WORLD_MAP";
							}
						} else if(m_pending_next_map.empty()) {
							string next = !trigger->targetMap().empty() ?
											  trigger->targetMap() :
											  nextCampaignMap(m_world.mapName());
							if(next == "VICTORY") {
								string cur_map = m_world.mapName();
								if(cur_map.starts_with("mission") && m_living_enemies == 0 &&
								   campaignState().completed_missions.find(cur_map) ==
									   campaignState().completed_missions.end()) {
									campaignState().completed_missions.insert(cur_map);
									campaignState().scrip += 500;
								}
								if(!m_victory_triggered) {
									m_victory_triggered = true;
									m_pending_speech_tag = "CAMPAIGN_VICTORY";
								}
							} else if(!next.empty()) {
								string cur_map = m_world.mapName();
								if(cur_map.starts_with("mission") && m_living_enemies == 0 &&
								   campaignState().completed_missions.find(cur_map) ==
									   campaignState().completed_missions.end()) {
									campaignState().completed_missions.insert(cur_map);
									campaignState().scrip += 500;
								}
								printf("Exit zone reached! Advancing to %s\n", next.c_str());
								m_pending_next_map = std::move(next);
							}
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
	if(!overlapping_bunker_exit)
		m_in_bunker_exit = false;

	Str map_name = m_world.mapName();
	string map_str(map_name);
	bool is_combat_tut =
		map_name == "tut2a.xml" || map_name == "tut2b.xml" || map_name == "tut2c.xml";
	bool is_mission = map_str.starts_with("mission");

	if(is_combat_tut && m_initial_enemies > 0 && m_living_enemies == 0 && !m_mission_complete) {
		m_mission_complete = true;
		m_complete_timer = 2.5;
		m_pending_speech_tag = "SUCCESS";
		campaignState().completed_missions.insert(map_str);
	} else if(is_mission && m_initial_enemies > 0 && m_living_enemies == 0 && !m_mission_complete) {
		m_mission_complete = true;
		if(campaignState().completed_missions.find(map_str) ==
		   campaignState().completed_missions.end()) {
			campaignState().completed_missions.insert(map_str);
			campaignState().scrip += 500;
		}
		if(map_str.starts_with("mission26")) {
			m_victory_triggered = true;
			m_pending_speech_tag = "CAMPAIGN_VICTORY";
		} else {
			m_pending_speech_tag = "MISSION_COMPLETE";
		}
	}

	if(is_combat_tut && m_mission_complete && m_pending_next_map.empty()) {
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
