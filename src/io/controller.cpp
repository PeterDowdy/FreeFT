// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "io/controller.h"

#include "audio/device.h"
#include "game/actor.h"
#include "game/all_orders.h"
#include "game/brain.h"
#include "game/game_mode.h"
#include "game/item.h"
#include "game/pc_controller.h"
#include "game/single_player_mode.h"
#include "game/turret.h"
#include "game/visibility.h"
#include "gfx/scene_renderer.h"
#include "hud/console.h"
#include "hud/hud.h"
#include "hud/target_info.h"
#include "res_manager.h"
#include "sys/gfx_device.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

namespace io {

static const float s_exit_anim_length = 0.7f;
static const float2 target_info_size(200.0f, 80.0f);

static string s_profiler_stats;

namespace fs = std::filesystem;

static fs::path mapsRootDir() {
	std::error_code ec;
	fs::path res_maps = fs::path(ResManager::instance().dataPath()) / "maps";
	if(fs::exists(res_maps, ec) && fs::is_directory(res_maps, ec))
		return res_maps;
	fs::path local_maps("data/maps");
	if(fs::exists(local_maps, ec) && fs::is_directory(local_maps, ec))
		return local_maps;
	return res_maps;
}

bool mapFileExists(const string &map_name) {
	if(map_name.empty())
		return false;
	std::error_code ec;
	fs::path root = mapsRootDir();
	fs::path full = root / map_name;
	if(!fs::exists(full, ec) || !fs::is_regular_file(full, ec))
		return false;
	if(map_name.size() > 4 && map_name.ends_with(".mod")) {
		string base_xml = map_name.substr(0, map_name.size() - 4) + ".xml";
		fs::path base_full = root / base_xml;
		if(!fs::exists(base_full, ec) || !fs::is_regular_file(base_full, ec))
			return false;
	}
	return true;
}

vector<string> discoverMaps() {
	vector<string> maps;
	std::error_code ec;
	fs::path root = mapsRootDir();
	if(!fs::exists(root, ec) || !fs::is_directory(root, ec))
		return maps;

	for(fs::recursive_directory_iterator it(root, ec), end; it != end && !ec; it.increment(ec)) {
		if(!it->is_regular_file(ec))
			continue;
		string ext = it->path().extension().string();
		for(char &c : ext)
			c = (char)std::tolower((unsigned char)c);
		if(ext == ".mod" || ext == ".xml") {
			fs::path rel = fs::relative(it->path(), root, ec);
			if(!ec)
				maps.push_back(rel.generic_string());
		}
	}

	std::sort(maps.begin(), maps.end());
	return maps;
}

static vector<string> splitWhitespace(const string &str) {
	vector<string> out;
	size_t i = 0, n = str.size();
	while(i < n) {
		while(i < n && std::isspace((unsigned char)str[i]))
			i++;
		if(i >= n)
			break;
		size_t start = i;
		while(i < n && !std::isspace((unsigned char)str[i]))
			i++;
		out.push_back(str.substr(start, i - start));
	}
	return out;
}

static bool parseInt(const string &s, int &out) {
	if(s.empty())
		return false;
	char *end = nullptr;
	long val = std::strtol(s.c_str(), &end, 10);
	if(!end || *end != '\0')
		return false;
	out = (int)val;
	return true;
}

static bool parseFloat(const string &s, float &out) {
	if(s.empty())
		return false;
	char *end = nullptr;
	float val = std::strtof(s.c_str(), &end);
	if(!end || *end != '\0')
		return false;
	out = val;
	return true;
}

static bool parseBool(const string &s, bool &out) {
	if(s == "1" || s == "true" || s == "on") {
		out = true;
		return true;
	}
	if(s == "0" || s == "false" || s == "off") {
		out = false;
		return true;
	}
	return false;
}

static string localeFileForMap(Str map_name) {
	if(map_name == "tut1.xml")
		return "locale/missions/tutorial1/tutorial1.txt";
	if(map_name == "tut2a.xml")
		return "locale/missions/tutorial2/tut2a.txt";
	if(map_name == "tut2b.xml")
		return "locale/missions/tutorial2/tut2b.txt";
	if(map_name == "tut2c.xml")
		return "locale/missions/tutorial2/tut2c.txt";
	return "";
}

static string readLocaleFileBytes(const fs::path &path) {
	std::ifstream file(path, std::ios::binary);
	if(!file)
		return "";
	string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	if(raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
		// UTF-16LE -> ASCII/UTF-8 subset
		string ascii;
		ascii.reserve(raw.size() / 2);
		for(size_t i = 2; i + 1 < raw.size(); i += 2) {
			unsigned char lo = (unsigned char)raw[i];
			unsigned char hi = (unsigned char)raw[i + 1];
			ascii.push_back(hi == 0 ? (char)lo : '?');
		}
		return ascii;
	}
	if(raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB &&
	   (unsigned char)raw[2] == 0xBF) {
		return raw.substr(3);
	}
	return raw;
}

static void parseLocaleText(const string &text, std::map<string, string> &out) {
	size_t i = 0, n = text.size();
	auto skipWSAndComments = [&]() {
		while(i < n) {
			if(std::isspace((unsigned char)text[i])) {
				i++;
			} else if(i + 1 < n && text[i] == '/' && text[i + 1] == '/') {
				while(i < n && text[i] != '\n')
					i++;
			} else {
				break;
			}
		}
	};

	while(i < n) {
		skipWSAndComments();
		if(i >= n)
			break;

		size_t key_start = i;
		while(i < n && (std::isalnum((unsigned char)text[i]) || text[i] == '_'))
			i++;
		if(i == key_start) {
			i++;
			continue;
		}
		string key = text.substr(key_start, i - key_start);

		skipWSAndComments();
		if(i >= n || text[i] != '=')
			continue;
		i++;
		skipWSAndComments();
		if(i >= n || text[i] != '{')
			continue;
		i++;

		string value;
		while(i < n && text[i] != '}') {
			if(text[i] == '\r') {
				i++;
				continue;
			}
			if(text[i] == '\\' && i + 1 < n) {
				char next = text[i + 1];
				if(next == 'n') {
					value.push_back('\n');
					i += 2;
					continue;
				}
				if(next == 't') {
					value.push_back(' ');
					i += 2;
					continue;
				}
			}
			value.push_back(text[i++]);
		}
		if(i < n && text[i] == '}')
			i++;

		out[key] = std::move(value);
	}
}

static string wrapText(const Font &font, const string &text, float max_width) {
	string result;
	size_t start = 0;
	while(start <= text.size()) {
		size_t nl = text.find('\n', start);
		string para =
			nl == string::npos ? text.substr(start) : text.substr(start, nl - start);

		if(para.empty()) {
			if(!result.empty())
				result.push_back('\n');
		} else {
			auto words = splitWhitespace(para);
			string line;
			for(const auto &word : words) {
				string candidate = line.empty() ? word : (line + " " + word);
				if(!line.empty() && float(font.evalExtents(candidate).width()) > max_width) {
					if(!result.empty())
						result.push_back('\n');
					result += line;
					line = word;
				} else {
					line = std::move(candidate);
				}
			}
			if(!line.empty()) {
				if(!result.empty())
					result.push_back('\n');
				result += line;
			}
		}

		if(nl == string::npos)
			break;
		start = nl + 1;
	}
	return result;
}

void Controller::setProfilerStats(string stats) { s_profiler_stats = std::move(stats); }

Controller::Controller(GfxDevice &gfx_device, PWorld world, bool debug_info)
	: m_gfx_device(gfx_device), m_world(world), m_viewer(world), m_view_pos(0, 0),
	  m_last_mouse_pos(0, 0), m_time_multiplier(1.0), m_debug_ai(false), m_debug_navi(false),
	  m_show_debug_info(debug_info), m_peek_occluders(false), m_cursor_mode(CursorMode::none),
	  m_show_cursor_hit_chance(false), m_cursor_hit_chance(0.0f),
	  m_screen_ray(float3(), float3(0, 0, 1)), m_is_exiting(0), m_god_mode(false),
	  m_hud_cycle_step(0) {
	DASSERT(world);
	int2 resolution = m_gfx_device.window_ref->size();
	m_console = std::make_shared<hud::HudConsole>(resolution);
	m_hud = std::make_shared<hud::Hud>(world, resolution);
	m_target_info = make_shared<hud::HudTargetInfo>(FRect(target_info_size));
	m_target_info->setVisible(false, false);

	m_game_mode = m_world->gameMode();
	ASSERT(m_game_mode);
	updatePC();

	centerCameraOnPC();
	m_last_look_at = float3(0, 0, 0);

	if(m_world->isClient())
		m_hud->showLayer(hud::layer_character);

	if(singlePlayerMode()) {
		loadLocaleStrings();
		Str map_name = m_world->mapName();
		if(map_name == "tut1.xml") {
			showDialogue(
				"Tutorial 1 - Basic Training",
				lookupLocale("MISSION_TUTORIAL1_BRIEF",
							 "Welcome to Brotherhood of Steel Basic Training. Move through the "
							 "training rooms, practice shooting targets, and speak to Paladin "
							 "Ziskele before stepping into the Exit Grid."));
		} else if(map_name == "tut2a.xml") {
			showDialogue(
				"Tutorial 2A - Squad Combat",
				lookupLocale("MISSION_TUT2A_BRIEF",
							 "Eliminate all hostile targets using your squad. Press 1-6 to select "
							 "squad members, 0 to command all, and P for Tactical Pause."));
		} else if(map_name == "tut2b.xml") {
			showDialogue(
				"Tutorial 2B - Tactical Maneuvers",
				lookupLocale("MISSION_TUT2B_BRIEF",
							 "Use tactical positioning, stances (Q/A/Z), and squad coordination to "
							 "neutralize all hostiles."));
		} else if(map_name == "tut2c.xml") {
			showDialogue(
				"Tutorial 2C - Combined Arms",
				lookupLocale("MISSION_TUT2C_BRIEF",
							 "Eliminate all enemy forces to complete tactical training and report "
							 "to Bunker Alpha."));
		}
	}
}

Controller::~Controller() {}

string Controller::consumeRequestedMap() {
	string out = std::move(m_requested_map);
	m_requested_map.clear();
	return out;
}

void Controller::healActor(Actor *actor) {
	if(!actor || actor->isDead())
		return;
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

void Controller::cycleMap(int delta) {
	if(m_world->mode() != World::Mode::single_player) {
		printf("Map switching is only available in single player mode\n");
		return;
	}
	auto maps = discoverMaps();
	if(maps.empty()) {
		printf("No maps found under data/maps/\n");
		return;
	}
	string current = m_world->mapName();
	int cur_idx = -1;
	for(int i = 0; i < (int)maps.size(); i++) {
		if(maps[i] == current) {
			cur_idx = i;
			break;
		}
	}
	int next_idx = cur_idx >= 0 ? (cur_idx + delta + (int)maps.size()) % (int)maps.size() :
								  (delta >= 0 ? 0 : (int)maps.size() - 1);
	m_requested_map = maps[next_idx];
	printf("Switching to map [%d/%d]: %s\n", next_idx, (int)maps.size(), m_requested_map.c_str());
}

void Controller::cycleHudLayer() {
	static const int s_cycle_layers[] = {hud::layer_inventory, hud::layer_character,
										 hud::layer_class, hud::layer_options, hud::layer_none};
	static const int s_cycle_count = (int)(sizeof(s_cycle_layers) / sizeof(s_cycle_layers[0]));
	int layer = s_cycle_layers[m_hud_cycle_step % s_cycle_count];
	m_hud_cycle_step = (m_hud_cycle_step + 1) % s_cycle_count;
	m_hud->showLayer(layer);
}

void Controller::centerCameraOnPC() {
	if(const Actor *actor = getActor()) {
		int2 resolution = m_gfx_device.window_ref->size();
		m_view_pos = int2(worldToScreen(actor->pos())) - resolution / 2;
	}
}

SinglePlayerMode *Controller::singlePlayerMode() const {
	return dynamic_cast<SinglePlayerMode *>(m_game_mode);
}

void Controller::loadLocaleStrings() {
	m_locale_strings.clear();
	string rel = localeFileForMap(m_world->mapName());
	if(rel.empty())
		return;

	std::error_code ec;
	fs::path path = fs::path(ResManager::instance().dataPath()) / rel;
	if(!fs::exists(path, ec) || !fs::is_regular_file(path, ec)) {
		fs::path fallback = fs::path("data") / rel;
		if(fs::exists(fallback, ec) && fs::is_regular_file(fallback, ec))
			path = fallback;
		else
			return;
	}

	string content = readLocaleFileBytes(path);
	if(!content.empty())
		parseLocaleText(content, m_locale_strings);
}

string Controller::lookupLocale(const string &key, const string &fallback) const {
	auto it = m_locale_strings.find(key);
	if(it != m_locale_strings.end() && !it->second.empty())
		return it->second;
	return fallback;
}

void Controller::showDialogue(string title, string text) {
	if(text.empty())
		return;
	string cleaned;
	cleaned.reserve(text.size());
	for(size_t i = 0; i < text.size(); i++) {
		if(text[i] == '<' && i + 2 < text.size() && (text[i + 1] == 'C' || text[i + 1] == 'c')) {
			size_t close = text.find('>', i + 2);
			if(close != string::npos && close - i <= 8) {
				i = close;
				continue;
			}
		}
		cleaned.push_back(text[i]);
	}
	m_dialogue_title = std::move(title);
	m_dialogue_text = std::move(cleaned);
	m_dialogue_open = true;
}

void Controller::dismissDialogue() { m_dialogue_open = false; }

void Controller::handleSpeechTag(const string &tag) {
	Str map_name = m_world->mapName();
	if(map_name == "tut1.xml") {
		if(tag == "Room1Dummy2") {
			showDialogue("Basic Training - Combat",
						 lookupLocale("TUTO1_TUTOR_1_C",
									  "Right-click on the target dummy to attack. Hold Shift + "
									  "right-click for burst or special attacks."));
		} else if(tag == "Room2") {
			showDialogue("Basic Training - Stances",
						 lookupLocale("TUTO1_TUTOR_1_E",
									  "Press Q to stand, A to crouch, and Z to go prone. Crouching "
									  "and prone improve accuracy and reduce your profile."));
		} else if(tag == "Room3") {
			showDialogue("Basic Training - Interaction",
						 lookupLocale("TUTO1_TUTOR_1_G",
									  "Left-click doors and containers to interact with them. "
									  "Press I to open your inventory."));
		} else if(tag == "Room4") {
			showDialogue("Basic Training - Weapons & Reload",
						 lookupLocale("TUTO1_TUTOR_1_I",
									  "Watch your line of sight and ammunition. Press R to reload "
									  "your equipped weapon."));
		} else if(tag == "SneakZone") {
			showDialogue("Basic Training - Stealth",
						 lookupLocale("TUTO1_TUTOR_1_M",
									  "Use crouch (A) or prone (Z) to stay concealed when "
									  "approaching hostile targets."));
		} else if(tag == "BOSElder") {
			showDialogue("Paladin Ziskele",
						 lookupLocale("TUTO1_TUTOR_1_Q",
									  "Well done, Initiate. Speak with Paladin Ziskele or step "
									  "into the Exit Grid to advance to Tactical Training."));
		} else if(m_locale_strings.count(tag)) {
			showDialogue("Training Instructor", m_locale_strings[tag]);
		}
	} else if(tag == "SUCCESS") {
		string key = map_name == "tut2a.xml" ? "TUT2A_SUCCESS" :
					 map_name == "tut2b.xml" ? "TUT2B_SUCCESS" :
					 map_name == "tut2c.xml" ? "TUT2C_SUCCESS" :
											   "";
		string text = key.empty() ?
						  "Mission Complete! All hostiles neutralized. Advancing..." :
						  lookupLocale(key, "Mission Complete! All hostiles neutralized. Advancing...");
		showDialogue("Mission Complete", text);
	} else if(m_locale_strings.count(tag)) {
		showDialogue("Briefing", m_locale_strings[tag]);
	}
}

// TODO: better name
void Controller::updatePC() {
	const GameClient *client = m_game_mode->currentClient();
	const vector<PlayableCharacter> &pcs = client ? client->pcs : vector<PlayableCharacter>();

	if(pcs.empty()) {
		if(!m_pc)
			return;
		m_pc.reset();
		m_pc_controller.reset();
		m_actor_ref = EntityRef();
		m_viewer.setSpectator(m_actor_ref);
		m_hud->setPCController(m_pc_controller);
		return;
	}

	int idx = 0;
	if(const auto *sp = singlePlayerMode())
		idx = clamp(sp->activePCIndex(), 0, (int)pcs.size() - 1);

	if(m_pc && pcs[idx] == *m_pc)
		return;

	m_pc = make_shared<PlayableCharacter>(pcs[idx]);
	m_pc_controller = m_pc ? make_shared<PCController>(*m_world, *m_pc) : nullptr;

	m_actor_ref = m_pc ? m_pc->entityRef() : EntityRef();
	m_viewer.setSpectator(m_actor_ref);
	m_hud->setPCController(m_pc_controller);
}

Actor *Controller::getActor() {
	Actor *actor = nullptr;
	if(m_pc)
		actor = m_world->refEntity<Actor>(m_pc->entityRef());
	return actor;
}

void Controller::sendOrder(game::POrder &&order) {
	if(m_pc && m_world)
		m_world->sendOrder(std::move(order), m_pc->entityRef());
}

void Controller::onInput(const InputEvent &event) {
	if(m_console->handleInput(event))
		return;

	if(m_dialogue_open) {
		if(event.keyDown('`') || event.keyDown('~') || event.keyDown(InputKey::f1)) {
			m_console->setVisible(m_console->isVisible() ^ 1);
		} else if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
				  event.keyDown(InputKey::esc) || event.mouseButtonDown(InputButton::left)) {
			dismissDialogue();
		}
		return;
	}

	if(m_hud->handleInput(event))
		return;

	if((event.mouseButtonPressed(InputButton::left) && event.pressed(InputModifier::lctrl)) ||
	   event.mouseButtonPressed(InputButton::middle))
		m_view_pos -= event.mouseMove();
	if(event.isMouseEvent())
		m_last_mouse_pos = event.mousePos();

	bool mouse_over_hud = m_console->isMouseOver(event) || m_hud->isMouseOver(event);

	Actor *actor = getActor();
	if(actor && actor->isDead())
		actor = nullptr;

	if(m_god_mode && m_world->mode() == World::Mode::single_player && actor)
		healActor(actor);

	if(event.keyDown('`') || event.keyDown('~') || event.keyDown(InputKey::f1))
		m_console->setVisible(m_console->isVisible() ^ 1);
	else if(event.keyDown('p') && m_world->mode() == World::Mode::single_player)
		m_tactical_pause = !m_tactical_pause;
	else if(event.keyDown('0')) {
		if(auto *sp = singlePlayerMode(); sp && sp->pcCount() > 1)
			m_command_all_squad = !m_command_all_squad;
	} else if(event.keyDown('1') || event.keyDown('2') || event.keyDown('3') ||
			  event.keyDown('4') || event.keyDown('5') || event.keyDown('6')) {
		if(auto *sp = singlePlayerMode(); sp && sp->pcCount() > 1) {
			int idx = event.key() - '1';
			if(idx >= 0 && idx < sp->pcCount()) {
				sp->selectPC(idx);
				updatePC();
				centerCameraOnPC();
			}
		}
	} else if(event.keyDown('h'))
		m_hud->setVisible(m_hud->isVisible() ^ 1);
	else if(event.keyDown('i'))
		m_hud->showLayer(hud::layer_inventory);
	else if(event.keyDown('c'))
		m_hud->showLayer(hud::layer_character);
	else if(event.keyDown('o'))
		m_hud->showLayer(hud::layer_options);
	else if(event.keyDown('v'))
		m_hud->showLayer(hud::layer_class);
	else if(event.keyDown('s'))
		m_hud->showLayer(hud::layer_stats);
	else if(event.keyDown('q')) {
		if(m_pc_controller)
			m_pc_controller->setStance(Stance::stand);
	} else if(event.keyDown('a')) {
		if(m_pc_controller)
			m_pc_controller->setStance(Stance::crouch);
	} else if(event.keyDown('z')) {
		if(m_pc_controller)
			m_pc_controller->setStance(Stance::prone);
	} else if(event.keyDown('r')) {
		if(m_pc_controller)
			m_pc_controller->reload();
	} else if(event.keyDown(InputKey::space) || event.keyDown(InputKey::home)) {
		centerCameraOnPC();
	} else if(event.keyDown(InputKey::tab)) {
		m_peek_occluders = !m_peek_occluders;
		m_viewer.setHideOccluders(m_peek_occluders);
	} else if(event.keyDown(InputKey::lalt)) {
		m_viewer.setHideOccluders(true);
	} else if(event.keyUp(InputKey::lalt)) {
		m_viewer.setHideOccluders(m_peek_occluders);
	} else if(event.keyDown(InputKey::f5) && m_world->mode() == World::Mode::single_player) {
		cycleMap(1);
	} else if(event.keyDown(InputKey::f6) && m_world->mode() == World::Mode::single_player) {
		cycleMap(-1);
	} else if(event.keyDown(InputKey::f7) && m_world->mode() == World::Mode::single_player) {
		cycleHudLayer();
	}

	if(event.isMouseOverEvent() && mouse_over_hud) {
		m_isect = m_full_isect = Intersection();
	} else if(event.isMouseOverEvent() && !mouse_over_hud) {
		m_screen_ray = screenRay((int2)event.mousePos() + m_view_pos);

		FlagsType flags = Flags::walkable_tile |
						  (Flags::entity & ~(Flags::projectile | Flags::impact | Flags::trigger));
		m_isect =
			m_viewer.pixelIntersect((int2)event.mousePos() + m_view_pos, {flags, m_actor_ref});
		Segment3F screen_ray(m_screen_ray.origin(), m_screen_ray.at(2048.0f));
		if(m_isect.empty() || m_isect.isTile())
			m_isect = m_viewer.trace(screen_ray, {flags, m_actor_ref});

		// TODO: pixel intersect may find an intersection, but the ray doesn't necessarily
		// has to intersect bounding box of the object
		m_full_isect = m_viewer.pixelIntersect((int2)event.mousePos() + m_view_pos, m_actor_ref);
		if(m_full_isect.empty())
			m_full_isect = m_viewer.trace(screen_ray, m_actor_ref);

		if(!m_full_isect.empty() && actor) {
			// TODO: send it only, when no other order is in progress (or has been sent and
			// wasn't finished)
			if(m_full_isect.distance() < (float)inf && m_full_isect.distance() > (float)-inf) {
				float3 look_at = m_screen_ray.at(m_full_isect.distance());
				if(look_at != m_last_look_at &&
				   distance(look_at.xz(), actor->boundingBox().center().xz()) > 5.0f) {
					m_world->sendOrder(new LookAtOrder(look_at), m_actor_ref);
					m_last_look_at = look_at;
				}
			}
		}
	} else if(event.mouseButtonDown(InputButton::left) && !event.pressed(InputModifier::lctrl)) {
		Entity *entity = m_world->refEntity(m_isect);

		if(entity) {
			if(auto *clicked_actor = dynamic_cast<Actor *>(entity);
			   clicked_actor && clicked_actor->factionId() == 0 && !clicked_actor->isDead() &&
			   !m_game_mode->isValidIndex(m_game_mode->findPC(clicked_actor->ref()))) {
				string text = lookupLocale("TUTO1_TUTOR_1_Q", "");
				if(text.empty())
					text = lookupLocale(
						"TUTO1_TUTOR_1_R",
						"Good work, Initiate! Step into the Exit Grid nearby to advance to "
						"Tactical Training.");
				showDialogue("Paladin Ziskele", text);
			} else {
				m_world->sendOrder(new InteractOrder(entity->ref()), m_actor_ref);
			}
		} else if(m_isect.isTile()) {
			// TODO: pixel intersect always returns distance == 0
			int3 wpos = int3(m_screen_ray.at(m_isect.distance()) + float3(0, 0.5f, 0));

			bool run =
				actor &&
				!event.pressed(
					InputModifier::lshift); // && distance(float3(wpos), actor->pos()) > 10.0f;
			if(auto *sp = singlePlayerMode(); sp && m_command_all_squad && sp->pcCount() > 1) {
				for(int i = 0; i < sp->pcCount(); i++) {
					PlayableCharacter *member = sp->pcAt(i);
					Actor *member_actor =
						member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
					if(member_actor && !member_actor->isDead())
						m_world->sendOrder(new MoveOrder(wpos, run), member->entityRef());
				}
			} else {
				m_world->sendOrder(new MoveOrder(wpos, run), m_actor_ref);
			}
		}
	} else if(event.mouseButtonDown(InputButton::right) && actor) {
		Maybe<AttackMode> mode;
		if(event.pressed(InputModifier::lshift)) {
			const Weapon &weapon = actor->inventory().weapon();
			if(weapon.proto().attack_modes & AttackMode::burst)
				mode = AttackMode::burst;
			else if(weapon.canKick())
				mode = AttackMode::kick;
		}

		const Intersection &target_isect = !m_isect.empty() ? m_isect : m_full_isect;
		if(!target_isect.empty()) {
			Entity *entity = m_world->refEntity(target_isect);
			float3 target_pos;
			if(!entity) {
				float dist = target_isect.distance();
				target_pos = (dist < (float)inf && dist > (float)-inf) ?
								 m_screen_ray.at(dist) :
								 m_viewer.refBBox(target_isect).center();
			}

			if(auto *sp = singlePlayerMode(); sp && m_command_all_squad && sp->pcCount() > 1) {
				for(int i = 0; i < sp->pcCount(); i++) {
					PlayableCharacter *member = sp->pcAt(i);
					Actor *member_actor =
						member ? m_world->refEntity<Actor>(member->entityRef()) : nullptr;
					if(!member_actor || member_actor->isDead())
						continue;
					if(entity)
						m_world->sendOrder(new AttackOrder(mode, entity->ref()),
										   member->entityRef());
					else
						m_world->sendOrder(new AttackOrder(mode, target_pos), member->entityRef());
				}
			} else {
				if(entity)
					m_world->sendOrder(new AttackOrder(mode, entity->ref()), m_actor_ref);
				else
					m_world->sendOrder(new AttackOrder(mode, target_pos), m_actor_ref);
			}
		}
	} else if(event.keyDown('T') && !m_isect.empty() && actor) {
		float3 pos = m_screen_ray.at(m_isect.distance());
		actor->setPos((float3)int3(pos + float3(0.5f, 0.5f, 0.5f)));
		actor->fixPosition();
	}
}

void Controller::update(double time_diff) {
	updatePC();

	auto resolution = m_gfx_device.window_ref->size();
	Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	if(actor)
		audio::setListener(actor->pos(), actor->estimateMove(1.0f), normalize(float3(-1, 0, -1)));
	else {
		Ray3F mid_ray = screenRay(m_view_pos + resolution / 2);
		auto isect = m_world->trace(Segment3F(mid_ray.origin(), mid_ray.at(2048.0f)));
		if(isect) {
			float3 listener_pos = mid_ray.at(isect.distance());
			audio::setListener(listener_pos, float3(0, 0, 0), normalize(float3(-1, 0, -1)));
		}
	}

	if(actor && actor->isDead())
		actor = nullptr;

	if(m_god_mode && m_world->mode() == World::Mode::single_player && actor)
		healActor(actor);

	if(!m_is_exiting) {
		for(auto event : m_gfx_device.window_ref->inputEvents())
			onInput(event);
		m_is_exiting = m_hud->exitRequested();
	}

	m_console->update(time_diff);
	m_hud->update(time_diff);
	if(m_hud->consumeCenterCameraRequest())
		centerCameraOnPC();
	m_target_info->update(time_diff);

	if(GameMode *game_mode = m_world->gameMode()) {
		UserMessage message = game_mode->userMessage(UserMessageType::main);

		bool not_empty = !message.text.empty();
		hud::animateValue(m_main_message.anim_time, time_diff * 10.0f, not_empty);
		if(not_empty || m_main_message.anim_time < 0.01f)
			m_main_message.message = message;
	}

	if(auto *sp = singlePlayerMode()) {
		string speech_tag = sp->consumeSpeechTag();
		if(!speech_tag.empty())
			handleSpeechTag(speech_tag);
	}

	{
		Entity *target_entity = m_world->refEntity(m_isect);
		Actor *target_actor = dynamic_cast<Actor *>(target_entity);
		Turret *target_turret = dynamic_cast<Turret *>(target_entity);
		float2 info_size = m_target_info->rect().size();
		float2 pos = (float2)m_last_mouse_pos - float2(info_size.x * 0.5f, info_size.y + 30.0f);
		pos.x = clamp(pos.x, 0.0f, (float)resolution.x - info_size.x);
		if(pos.y < 0.0f)
			pos.y = m_last_mouse_pos.y + 40.0f;
		m_target_info->setPos(pos);

		float hit_chance = 0.0f;
		bool has_ranged_weapon = false;
		if(actor) {
			const Weapon &weapon = actor->inventory().weapon();
			has_ranged_weapon = weapon.hasRangedAttack();
			if(!m_isect.empty() && has_ranged_weapon) {
				FBox bbox = m_viewer.refBBox(m_isect);
				hit_chance = actor->estimateHitChance(weapon, bbox);
			}
		}

		const PlayableCharacter *pc =
			target_actor ? m_game_mode->pc(m_game_mode->findPC(target_actor->ref())) : nullptr;
		const GameModeClient *gm_client = dynamic_cast<const GameModeClient *>(m_game_mode);
		if(gm_client && target_actor) {
			auto stats = gm_client->stats();
			for(const auto &stat : stats)
				if(stat.client_id == target_actor->clientId()) {
					m_target_info->setStats(stat);
					break;
				}
		}

		bool show_target_info = false;
		if(pc && target_actor) {
			m_target_info->setCharacter(make_shared<Character>(pc->character()));
			m_target_info->setHealth(target_actor->hitPoints() /
									 target_actor->proto().actor->hit_points);
			m_target_info->setHitChance(hit_chance);
			const GameClient *target_client = m_game_mode->client(target_actor->clientId());
			m_target_info->setName(target_client ? target_client->nick_name :
												   target_actor->proto().id);
			show_target_info = true;
		} else if(target_actor && !target_actor->isDead()) {
			m_target_info->setCharacter(nullptr);
			m_target_info->setStats({target_actor->proto().id, -1, 0, 0});
			float max_hp = target_actor->proto().actor->hit_points;
			m_target_info->setHealth(max_hp > 0.0f ? target_actor->hitPoints() / max_hp : 0.0f);
			m_target_info->setHitChance(hit_chance);
			m_target_info->setName(target_actor->proto().id);
			show_target_info = true;
		} else if(target_turret && !target_turret->isDead()) {
			m_target_info->setCharacter(nullptr);
			m_target_info->setStats({target_turret->proto().id, -1, 0, 0});
			float max_hp = target_turret->proto().hit_points;
			m_target_info->setHealth(max_hp > 0.0f ? target_turret->hitPoints() / max_hp : 0.0f);
			m_target_info->setHitChance(hit_chance);
			m_target_info->setName(target_turret->proto().id);
			show_target_info = true;
		}

		m_target_info->setVisible(show_target_info);

		bool is_attackable =
			(target_actor && !target_actor->isDead()) || (target_turret && !target_turret->isDead());
		bool is_interactable =
			target_entity &&
			(target_entity->flags() & (Flags::door | Flags::container | Flags::item));
		bool is_destructible = target_entity && (target_entity->flags() & Flags::door);

		if(is_attackable)
			m_cursor_mode = CursorMode::attack;
		else if(is_interactable)
			m_cursor_mode = CursorMode::interact;
		else
			m_cursor_mode = CursorMode::none;

		m_show_cursor_hit_chance = has_ranged_weapon && (is_attackable || is_destructible);
		m_cursor_hit_chance = m_show_cursor_hit_chance ? hit_chance : 0.0f;
	}

	while(true) {
		string command = m_console->getCommand();
		if(command.empty())
			break;

		auto strings = splitWhitespace(command);
		if(strings.empty())
			continue;

		const string &cmd = strings[0];
		bool is_sp = m_world->mode() == World::Mode::single_player;

		if(cmd == "help") {
			printf("Available commands:\n"
				   "  help                      - show this help\n"
				   "  maps                      - list discovered maps with 0-based index\n"
				   "  map <name_or_index>       - switch to map by name or index (SP)\n"
				   "  mission <N>               - switch to missionNN.mod or missionNN.xml (SP)\n"
				   "  bunker <N>                - switch to bunkerNN.xml (SP)\n"
				   "  tut <id>                  - switch to tut<id>.xml (SP)\n"
				   "  next_map / prev_map       - cycle to next/previous map (SP, F5/F6)\n"
				   "  ui <target>               - inv|char|class|stats|options|none|hud_on|hud_off|menu\n"
				   "  spawn <proto_id> [count]  - spawn 1..10 enemy actors near cursor/player (SP)\n"
				   "  tp <x> <y> <z>            - teleport player to coordinates (SP)\n"
				   "  kill_all                  - kill all non-player living actors (SP)\n"
				   "  god [0|1]                 - toggle invulnerability (SP)\n"
				   "  heal                      - restore player HP to max (SP)\n"
				   "  center                    - center camera on player\n"
				   "  debug <0|1>               - toggle debug overlay\n"
				   "  navi_debug <0|1>          - toggle navigation debug\n"
				   "  ai_debug <0|1>            - toggle AI debug\n"
				   "  time_mul <float>          - set simulation time multiplier (0..10)\n"
				   "  see_all <0|1>             - toggle visibility fog-of-war\n"
				   "SP QA hotkeys: F5=next map, F6=prev map, F7=cycle HUD layers\n");
		} else if(cmd == "maps") {
			auto maps = discoverMaps();
			if(maps.empty()) {
				printf("No maps found under data/maps/\n");
			} else {
				for(int i = 0; i < (int)maps.size(); i++)
					printf("[%d] %s\n", i, maps[i].c_str());
			}
		} else if(cmd == "map") {
			if(!is_sp) {
				printf("map is only available in single player mode\n");
			} else if(strings.size() != 2) {
				printf("Usage: map <name_or_index>\n");
			} else {
				int idx = -1;
				if(parseInt(strings[1], idx)) {
					auto maps = discoverMaps();
					if(idx >= 0 && idx < (int)maps.size()) {
						m_requested_map = maps[idx];
						printf("Switching to map [%d]: %s\n", idx, m_requested_map.c_str());
					} else {
						printf("Error: map index %d out of range (0..%d)\n", idx,
							   (int)maps.size() - 1);
					}
				} else if(mapFileExists(strings[1])) {
					m_requested_map = strings[1];
				} else if(mapFileExists(strings[1] + ".mod")) {
					m_requested_map = strings[1] + ".mod";
				} else if(mapFileExists(strings[1] + ".xml")) {
					m_requested_map = strings[1] + ".xml";
				} else {
					printf("Error: map '%s' not found under data/maps/\n", strings[1].c_str());
				}
			}
		} else if(cmd == "mission") {
			int num = -1;
			if(!is_sp) {
				printf("mission is only available in single player mode\n");
			} else if(strings.size() != 2 || !parseInt(strings[1], num) || num < 0) {
				printf("Usage: mission <N>\n");
			} else {
				string mod_name = stdFormat("mission%02d.mod", num);
				string xml_name = stdFormat("mission%02d.xml", num);
				if(mapFileExists(mod_name))
					m_requested_map = mod_name;
				else if(mapFileExists(xml_name))
					m_requested_map = xml_name;
				else
					printf("Error: neither '%s' nor '%s' found under data/maps/\n",
						   mod_name.c_str(), xml_name.c_str());
			}
		} else if(cmd == "bunker") {
			int num = -1;
			if(!is_sp) {
				printf("bunker is only available in single player mode\n");
			} else if(strings.size() != 2 || !parseInt(strings[1], num) || num < 0) {
				printf("Usage: bunker <N>\n");
			} else {
				string xml_name = stdFormat("bunker%02d.xml", num);
				if(mapFileExists(xml_name))
					m_requested_map = xml_name;
				else
					printf("Error: '%s' not found under data/maps/\n", xml_name.c_str());
			}
		} else if(cmd == "tut") {
			if(!is_sp) {
				printf("tut is only available in single player mode\n");
			} else if(strings.size() != 2) {
				printf("Usage: tut <id>\n");
			} else {
				string xml_name = "tut" + strings[1] + ".xml";
				if(mapFileExists(xml_name))
					m_requested_map = xml_name;
				else
					printf("Error: '%s' not found under data/maps/\n", xml_name.c_str());
			}
		} else if(cmd == "next_map") {
			cycleMap(1);
		} else if(cmd == "prev_map") {
			cycleMap(-1);
		} else if(cmd == "ui") {
			if(strings.size() != 2) {
				printf("Usage: ui <inv|char|class|stats|options|none|hud_on|hud_off|menu>\n");
			} else {
				const string &target = strings[1];
				if(target == "inv")
					m_hud->showLayer(hud::layer_inventory);
				else if(target == "char")
					m_hud->showLayer(hud::layer_character);
				else if(target == "class")
					m_hud->showLayer(hud::layer_class);
				else if(target == "stats")
					m_hud->showLayer(hud::layer_stats);
				else if(target == "options")
					m_hud->showLayer(hud::layer_options);
				else if(target == "none") {
					m_hud_cycle_step = 0;
					m_hud->showLayer(hud::layer_none);
				} else if(target == "hud_on")
					m_hud->setVisible(true);
				else if(target == "hud_off")
					m_hud->setVisible(false);
				else if(target == "menu")
					m_is_exiting = 1;
				else
					printf("Invalid ui target: %s\n", target.c_str());
			}
		} else if(cmd == "spawn") {
			if(!is_sp) {
				printf("spawn is only available in single player mode\n");
			} else if(strings.size() < 2 || strings.size() > 3) {
				printf("Usage: spawn <proto_id> [count]\n");
			} else {
				int count = 1;
				if(strings.size() == 3) {
					if(!parseInt(strings[2], count)) {
						printf("Invalid spawn count: %s\n", strings[2].c_str());
						continue;
					}
					count = clamp(count, 1, 10);
				}
				ProtoIndex proto_idx = findProto(strings[1], ProtoId::actor);
				if(!proto_idx.isValid()) {
					printf("Error: unknown actor proto '%s'\n", strings[1].c_str());
					continue;
				}
				const Proto &proto = getProto(proto_idx);

				float3 base_pos(0.0f, 0.0f, 0.0f);
				bool have_pos = false;
				if(!m_isect.empty() && m_isect.distance() < (float)inf &&
				   m_isect.distance() > (float)-inf) {
					base_pos = m_screen_ray.at(m_isect.distance());
					have_pos = true;
				} else if(actor) {
					base_pos = actor->pos() + float3(6.0f, 0.0f, 6.0f);
					have_pos = true;
				}
				if(!have_pos) {
					printf("Error: no valid cursor or player position to spawn at\n");
					continue;
				}

				int spawned_count = 0;
				for(int i = 0; i < count; i++) {
					float3 offset(float(i % 3) * 4.0f, 0.0f, float(i / 3) * 4.0f);
					float3 spawn_pos = base_pos + offset;
					EntityRef ref = m_world->addNewEntity<Actor>(spawn_pos, proto);
					if(Actor *spawned = m_world->refEntity<Actor>(ref)) {
						spawned->setFactionId(1);
						spawned->fixPosition();
						spawned->attachAI<ActorBrain>(m_world.get());
						spawned_count++;
					}
				}
				printf("Spawned %d '%s' actor(s) near (%.1f, %.1f, %.1f)\n", spawned_count,
					   strings[1].c_str(), base_pos.x, base_pos.y, base_pos.z);
			}
		} else if(cmd == "tp") {
			float x = 0.0f, y = 0.0f, z = 0.0f;
			if(!is_sp || !actor) {
				printf("tp is only available for a living player in single player mode\n");
			} else if(strings.size() != 4 || !parseFloat(strings[1], x) ||
					  !parseFloat(strings[2], y) || !parseFloat(strings[3], z)) {
				printf("Usage: tp <x> <y> <z>\n");
			} else {
				actor->setPos(float3(x, y, z));
				actor->fixPosition();
				centerCameraOnPC();
				printf("Teleported player to (%.1f, %.1f, %.1f)\n", actor->pos().x, actor->pos().y,
					   actor->pos().z);
			}
		} else if(cmd == "kill_all" || cmd == "killall") {
			if(!is_sp) {
				printf("kill_all is only available in single player mode\n");
			} else {
				int killed = 0;
				for(int n = 0; n < m_world->entityCount(); n++) {
					Actor *other = m_world->refEntity<Actor>(n);
					if(!other || other->ref() == m_actor_ref ||
					   m_game_mode->isValidIndex(m_game_mode->findPC(other->ref())) ||
					   other->isDead() || other->isDying())
						continue;
					other->onImpact(DamageType::laser, 1e6f, float3(0, 0, 0), m_actor_ref);
					if(!other->isDead() && !other->isDying())
						m_world->removeEntity(other->ref());
					killed++;
				}
				printf("Killed %d non-player actor(s)\n", killed);
			}
		} else if(cmd == "god") {
			if(!is_sp) {
				printf("god is only available in single player mode\n");
			} else if(strings.size() == 1) {
				m_god_mode = !m_god_mode;
				printf("God mode: %s\n", m_god_mode ? "ON" : "OFF");
			} else if(strings.size() == 2) {
				bool enabled = false;
				if(!parseBool(strings[1], enabled)) {
					printf("Usage: god [0|1]\n");
				} else {
					m_god_mode = enabled;
					printf("God mode: %s\n", m_god_mode ? "ON" : "OFF");
				}
			} else {
				printf("Usage: god [0|1]\n");
			}
		} else if(cmd == "heal") {
			if(is_sp && actor) {
				int max_hp = int(actor->proto().actor->hit_points);
				healActor(actor);
				printf("Player healed to %d/%d HP\n", actor->hitPoints(), max_hp);
			} else {
				printf("heal is only available for a living player in single player mode\n");
			}
		} else if(cmd == "center") {
			centerCameraOnPC();
		} else if(strings.size() == 2) {
			const char *param = strings[1].c_str();
			if(cmd == "debug")
				m_show_debug_info = fromString<bool>(param);
			else if(cmd == "navi_debug")
				m_debug_navi = fromString<bool>(param);
			else if(cmd == "ai_debug")
				m_debug_ai = fromString<bool>(param);
			else if(cmd == "time_mul")
				m_time_multiplier = clamp(fromString<float>(param), 0.0f, 10.0f);
			else if(cmd == "see_all")
				m_viewer.setSeeAll(fromString<bool>(param));
			else
				printf("Invalid command: %s\n", cmd.c_str());
		} else {
			printf("Invalid command: %s\n", command.c_str());
		}
	}
}

void Controller::updateView(double time_diff) { m_viewer.update(time_diff); }

void Controller::draw(Canvas2D &canvas) const {
	auto viewport = canvas.viewport();
	SceneRenderer scene_renderer(viewport, m_view_pos);
	m_viewer.addToRender(scene_renderer);

	if(!m_isect.empty())
		scene_renderer.addBox(m_world->refBBox(m_isect), ColorId::yellow);

	if(m_debug_navi) {
		const NaviMap *navi_map = m_world->naviMap(m_actor_ref);
		if(navi_map)
			navi_map->visualize(scene_renderer, false);
	}
	m_last_path.visualize(3, scene_renderer);
	scene_renderer.render(canvas);

	if(m_show_debug_info)
		drawDebugInfo(canvas);

	m_hud->draw(canvas);
	m_target_info->draw(canvas);
	drawSquadBar(canvas);
	drawObjectiveHud(canvas);
	drawTacticalPauseBadge(canvas);
	drawDialogueOverlay(canvas);
	drawCursorIndicator(canvas);
	m_console->draw(canvas);

	if(!m_main_message.empty()) {
		auto &font = res::getFont("transformers_48");
		FRect rect(float2(viewport.width(), 30.0f));
		rect += float2(0.0f, m_console->rect().height());
		auto text_color = (IColor)mulAlpha(ColorId::white, m_main_message.anim_time);
		auto shadow_color = (IColor)mulAlpha(ColorId::black, m_main_message.anim_time);
		font.draw(canvas, rect, {text_color, shadow_color, HAlign::center}, m_main_message.text());
	}
}

void Controller::drawCursorIndicator(Canvas2D &canvas) const {
	if(m_cursor_mode == CursorMode::none && !m_show_cursor_hit_chance)
		return;

	float2 center = float2(m_last_mouse_pos);

	if(m_cursor_mode != CursorMode::none) {
		FColor reticle_color = m_cursor_mode == CursorMode::attack ?
								   FColor(1.0f, 0.25f, 0.2f, 0.9f) :
								   FColor(0.2f, 0.9f, 1.0f, 0.9f);
		canvas.setMaterial({});
		float prev_width = canvas.segmentWidth();
		canvas.setSegmentWidth(1.5f);
		canvas.addSegment(center + float2(-10.0f, 0.0f), center + float2(-4.0f, 0.0f),
						  reticle_color);
		canvas.addSegment(center + float2(4.0f, 0.0f), center + float2(10.0f, 0.0f), reticle_color);
		canvas.addSegment(center + float2(0.0f, -10.0f), center + float2(0.0f, -4.0f),
						  reticle_color);
		canvas.addSegment(center + float2(0.0f, 4.0f), center + float2(0.0f, 10.0f), reticle_color);
		canvas.addEllipse(center, float2(7.0f, 7.0f), mulAlpha(reticle_color, 0.65f), 20);
		canvas.setSegmentWidth(prev_width);
	}

	if(m_show_cursor_hit_chance) {
		auto &font = res::getFont("liberation_16");
		float clamped = clamp(m_cursor_hit_chance, 0.0f, 1.0f);
		string pct_text = stdFormat("%.0f%%", clamped * 100.0f);
		float2 text_size = float2(font.evalExtents(pct_text).size());
		float2 vp_size = float2(canvas.viewport().size());

		float2 badge_pos = center + float2(14.0f, -text_size.y - 8.0f);
		badge_pos.x = clamp(badge_pos.x, 4.0f, max(4.0f, vp_size.x - text_size.x - 12.0f));
		badge_pos.y = clamp(badge_pos.y, 4.0f, max(4.0f, vp_size.y - text_size.y - 8.0f));

		FRect badge_rect(badge_pos - float2(4.0f, 2.0f), badge_pos + text_size + float2(4.0f, 2.0f));
		FColor badge_accent = clamped >= 0.7f  ? FColor(0.35f, 1.0f, 0.45f, 0.95f) :
							  clamped >= 0.35f ? FColor(1.0f, 0.85f, 0.25f, 0.95f) :
												 FColor(1.0f, 0.35f, 0.25f, 0.95f);

		canvas.setMaterial({});
		canvas.addFilledRect(badge_rect, FColor(0.05f, 0.05f, 0.08f, 0.78f));
		canvas.addRect(badge_rect, mulAlpha(badge_accent, 0.75f));
		font.draw(canvas, badge_pos, {(IColor)badge_accent, ColorId::black}, pct_text);
	}
}

void Controller::drawDebugInfo(Canvas2D &out) const {
	auto &font = res::getFont("liberation_16");

	if(m_debug_ai) {
		for(int n = 0; n < m_world->entityCount(); n++) {
			const ThinkingEntity *entity = m_world->refEntity<ThinkingEntity>(n);
			const Brain *ai = entity ? entity->AI() : nullptr;
			if(ai) {
				string status = ai->status();
				FRect screen_rect = worldToScreen(entity->boundingBox());
				FRect text_rect = FRect(float2(200, 50)) +
								  float2(screen_rect.center().x, screen_rect.y()) -
								  float2(m_view_pos);
				text_rect -= float2(text_rect.width() * 0.5f, 0.0f);
				font.draw(out, text_rect, {ColorId::white, ColorId::black, HAlign::center}, status);
			}
		}
	}

	Actor *actor = m_world->refEntity<Actor>(m_actor_ref);
	Actor *target_actor = m_world->refEntity<Actor>(m_isect);
	float3 isect_pos = m_screen_ray.at(m_isect.distance());

	const char *navi_status = "";
	if(m_debug_navi) {
		const NaviMap *navi_map = m_world->naviMap(m_actor_ref);
		if(navi_map) {
			int src = navi_map->findQuad((int3)actor->pos(), actor->ref().index());
			int dst = navi_map->findQuad((int3)isect_pos);
			navi_status = navi_map->isReachable(src, dst) ? "reachable" : "unreachable";
		}
	}

	TextFormatter fmt;
	fmt("View:(%)\nRay:(%) %\n", m_view_pos, isect_pos, navi_status);

	if(actor) {
		float3 actor_pos = actor->pos();
		fmt("Actor pos:(%)\nHP: % ", int3(actor_pos), actor->hitPoints());
		if(target_actor)
			fmt("Target HP: %", target_actor->hitPoints());

		const Weapon &weapon = actor->inventory().weapon();
		if(!m_isect.empty() && weapon.hasRangedAttack()) {
			FBox bbox = m_viewer.refBBox(m_isect);
			float hit_chance = actor->estimateHitChance(actor->inventory().weapon(), bbox);
			fmt.stdFormat("\nHit chance: %.0f%%", hit_chance * 100.0f);
		}
		fmt("\n\n");
	}

	fmt("%", s_profiler_stats);

	int2 extents = font.evalExtents(fmt.text()).size();
	extents.y = (extents.y + 19) / 20 * 20;
	int2 pos = out.viewport().max() - extents - int2(4, 4);
	out.addFilledRect(FRect((float2)pos, (float2)out.viewport().size()),
					  FColor(0.0f, 0.0f, 0.0f, 0.3f));
	font.draw(out, (float2)(pos + int2(2, 2)), {ColorId::white, ColorId::black}, fmt.text());
}

void Controller::drawSquadBar(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp || sp->pcCount() <= 1)
		return;

	auto &font = res::getFont("liberation_16");
	float x = 12.0f;
	float y = 12.0f;
	float pad_x = 8.0f;
	float pad_y = 4.0f;

	for(int i = 0; i < sp->pcCount(); i++) {
		const PlayableCharacter *member = sp->pcAt(i);
		if(!member)
			continue;

		const Actor *member_actor = m_world->refEntity<Actor>(member->entityRef());
		bool alive = member_actor && !member_actor->isDead();
		int hp = alive ? int(member_actor->hitPoints()) : 0;
		string label = alive ? stdFormat("[%d] %s %dHP", i + 1, member->character().name().c_str(), hp) :
							   stdFormat("[%d] %s DEAD", i + 1, member->character().name().c_str());

		float2 text_size = float2(font.evalExtents(label).size());
		FRect card(float2(x, y), float2(x + text_size.x + pad_x * 2.0f, y + text_size.y + pad_y * 2.0f));

		bool selected = (i == sp->activePCIndex()) || (m_command_all_squad && alive);
		FColor bg = selected ? FColor(0.08f, 0.14f, 0.08f, 0.86f) : FColor(0.05f, 0.06f, 0.07f, 0.78f);
		FColor border = !alive ? FColor(0.65f, 0.25f, 0.25f, 0.85f) :
						m_command_all_squad ? FColor(1.0f, 0.85f, 0.25f, 0.95f) :
						selected ? FColor(0.35f, 1.0f, 0.45f, 0.95f) :
								   FColor(0.45f, 0.5f, 0.48f, 0.7f);
		FColor text_col = !alive ? FColor(0.75f, 0.4f, 0.4f, 0.9f) :
						  selected ? FColor(1.0f, 0.95f, 0.65f, 1.0f) :
									 FColor(0.85f, 0.88f, 0.85f, 0.95f);

		canvas.setMaterial({});
		canvas.addFilledRect(card, bg);
		canvas.addRect(card, border);
		font.draw(canvas, float2(x + pad_x, y + pad_y), {(IColor)text_col, ColorId::black}, label);
		x = card.ex() + 6.0f;
	}

	string all_label = m_command_all_squad ? "[0] ALL: ON" : "[0] All";
	float2 all_size = float2(font.evalExtents(all_label).size());
	FRect all_rect(float2(x, y), float2(x + all_size.x + pad_x * 2.0f, y + all_size.y + pad_y * 2.0f));
	FColor all_border = m_command_all_squad ? FColor(1.0f, 0.85f, 0.25f, 0.95f) :
											  FColor(0.45f, 0.5f, 0.48f, 0.7f);
	FColor all_text = m_command_all_squad ? FColor(1.0f, 0.9f, 0.35f, 1.0f) :
											FColor(0.75f, 0.78f, 0.75f, 0.9f);
	canvas.setMaterial({});
	canvas.addFilledRect(all_rect, FColor(0.05f, 0.06f, 0.07f, 0.82f));
	canvas.addRect(all_rect, all_border);
	font.draw(canvas, float2(x + pad_x, y + pad_y), {(IColor)all_text, ColorId::black}, all_label);
}

void Controller::drawObjectiveHud(Canvas2D &canvas) const {
	const auto *sp = singlePlayerMode();
	if(!sp)
		return;

	string map_name = m_world->mapName();
	if(!map_name.starts_with("tut"))
		return;

	string obj_text;
	if(map_name == "tut1.xml") {
		if(sp->initialEnemies() > 0)
			obj_text = stdFormat("Targets: %d/%d remaining | Reach Exit Grid", sp->livingEnemies(),
								 sp->initialEnemies());
		else
			obj_text = "Objective: Reach Exit Grid";
	} else if(sp->isMissionComplete()) {
		obj_text = "Mission Complete! Advancing...";
	} else {
		obj_text = stdFormat("Enemies: %d/%d remaining", sp->livingEnemies(), sp->initialEnemies());
	}

	auto &font = res::getFont("liberation_16");
	float2 text_size = float2(font.evalExtents(obj_text).size());
	float2 vp_size = float2(canvas.viewport().size());
	float pad_x = 10.0f, pad_y = 5.0f;
	float w = text_size.x + pad_x * 2.0f;
	float h = text_size.y + pad_y * 2.0f;
	FRect box(float2(vp_size.x - w - 12.0f, 12.0f), float2(vp_size.x - 12.0f, 12.0f + h));

	FColor border = sp->isMissionComplete() ? FColor(0.35f, 1.0f, 0.45f, 0.95f) :
											  FColor(0.75f, 0.68f, 0.30f, 0.9f);
	canvas.setMaterial({});
	canvas.addFilledRect(box, FColor(0.04f, 0.06f, 0.05f, 0.84f));
	canvas.addRect(box, border);
	font.draw(canvas, float2(box.x() + pad_x, box.y() + pad_y),
			  {(IColor)FColor(0.95f, 0.95f, 0.85f, 1.0f), ColorId::black}, obj_text);
}

void Controller::drawTacticalPauseBadge(Canvas2D &canvas) const {
	if(!m_tactical_pause)
		return;

	auto &font = res::getFont("liberation_16");
	string label = "[TACTICAL PAUSE - Press P to resume]";
	float2 text_size = float2(font.evalExtents(label).size());
	float2 vp_size = float2(canvas.viewport().size());
	float pad_x = 14.0f, pad_y = 6.0f;
	float w = text_size.x + pad_x * 2.0f;
	float h = text_size.y + pad_y * 2.0f;
	float x = (vp_size.x - w) * 0.5f;
	float y = 12.0f;
	FRect box(float2(x, y), float2(x + w, y + h));

	canvas.setMaterial({});
	canvas.addFilledRect(box, FColor(0.12f, 0.08f, 0.02f, 0.90f));
	canvas.addRect(box, FColor(1.0f, 0.78f, 0.2f, 0.95f));
	font.draw(canvas, float2(x + pad_x, y + pad_y),
			  {(IColor)FColor(1.0f, 0.88f, 0.35f, 1.0f), ColorId::black}, label);
}

void Controller::drawDialogueOverlay(Canvas2D &canvas) const {
	if(!m_dialogue_open)
		return;

	auto &font = res::getFont("liberation_16");
	float2 vp_size = float2(canvas.viewport().size());
	float pad = 18.0f;
	float panel_w = clamp(vp_size.x - 100.0f, 340.0f, 680.0f);
	float inner_w = panel_w - pad * 2.0f;

	string wrapped = wrapText(font, m_dialogue_text, inner_w);
	float2 title_size = float2(font.evalExtents(m_dialogue_title).size());
	float2 body_size = float2(font.evalExtents(wrapped).size());
	string footer = "[Press ENTER / ESC or Click to continue]";
	float2 footer_size = float2(font.evalExtents(footer).size());

	float panel_h =
		min(vp_size.y - 80.0f, pad + title_size.y + 12.0f + body_size.y + 18.0f + footer_size.y + pad);
	float2 top_left((vp_size.x - panel_w) * 0.5f, (vp_size.y - panel_h) * 0.5f);
	FRect panel(top_left, top_left + float2(panel_w, panel_h));

	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 0.38f));
	canvas.addFilledRect(panel, FColor(0.04f, 0.06f, 0.05f, 0.93f));
	canvas.addRect(panel, FColor(0.80f, 0.70f, 0.32f, 0.95f));

	float title_y = panel.y() + pad;
	font.draw(canvas, float2(panel.x() + pad, title_y),
			  {(IColor)FColor(1.0f, 0.86f, 0.35f, 1.0f), ColorId::black}, m_dialogue_title);

	float sep_y = title_y + title_size.y + 6.0f;
	canvas.setMaterial({});
	canvas.addSegment(float2(panel.x() + pad, sep_y), float2(panel.ex() - pad, sep_y),
					  FColor(0.65f, 0.58f, 0.28f, 0.75f));

	font.draw(canvas, float2(panel.x() + pad, sep_y + 8.0f),
			  {(IColor)FColor(0.92f, 0.94f, 0.90f, 1.0f), ColorId::black}, wrapped);

	float footer_x = panel.ex() - pad - footer_size.x;
	float footer_y = panel.ey() - pad - footer_size.y;
	font.draw(canvas, float2(footer_x, footer_y),
			  {(IColor)FColor(0.55f, 0.85f, 0.55f, 0.95f), ColorId::black}, footer);
}
}
