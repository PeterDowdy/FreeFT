// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "io/game_loop.h"
#include "game/actor.h"
#include "game/brain.h"
#include "game/game_mode.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "io/controller.h"
#include "net/client.h"
#include "net/server.h"

using namespace game;

namespace io {

static const float s_transition_length = 0.7f;

GameLoop::GameLoop(const char *config_name, bool from_main)
	: m_config(config_name), m_from_main_menu(from_main) {
	if(from_main) {
		m_mode = mode_transitioning;
		m_next_mode = mode_normal;
		startTransition(Color(0, 0, 0, 255), Color(0, 0, 0, 0), trans_right, s_transition_length);
	} else {
		m_mode = mode_normal;
		m_next_mode = mode_normal;
	}
}

GameLoop::GameLoop(GfxDevice *gfx_device, net::PServer &&server, bool from_main)
	: GameLoop("server", from_main) {
	DASSERT(server && server->world());
	m_gfx_device = gfx_device;
	m_server = std::move(server);
	m_world = m_server->world();

	if(!m_server->config().m_console_mode && gfx_device && m_world) {
		DASSERT(gfx_device);
		m_controller.reset(new Controller(*gfx_device, m_world));
	}
}

GameLoop::GameLoop(GfxDevice &gfx_device, net::PClient &&client, bool from_main)
	: GameLoop("client", from_main) {
	DASSERT(client && client->world());
	m_gfx_device = &gfx_device;
	m_client = std::move(client);
	m_world = m_client->world();

	//TODO: wait until initial entity information is loaded?
	m_controller.reset(new Controller(gfx_device, m_world));
}

GameLoop::GameLoop(GfxDevice &gfx_device, game::PWorld world, bool from_main, bool loaded_from_save)
	: GameLoop("game", from_main) {
	DASSERT(world && world->mode() == World::Mode::single_player);
	m_gfx_device = &gfx_device;
	m_world = world;
	auto &cs = SinglePlayerMode::campaignState();
	// Retail game.difficulty is a global option: it also applies to loaded campaigns
	cs.difficulty = static_cast<game::Difficulty>(clamp(m_config.difficulty, 0, 3));
	if(!loaded_from_save)
		cs.tough_guy = m_config.tough_guy;
	m_world->assignGameMode<SinglePlayerMode>(Character("Player", "CORE_prefab2", "male"));
	m_controller.reset(new Controller(gfx_device, m_world));
}

GameLoop::~GameLoop() {}

bool GameLoop::onTick(double time_diff) {
	if(m_controller)
		m_controller->update(time_diff);

	if(m_world && !m_world->isClient() && !m_world->isServer() && m_controller) {
		string requested_map = m_controller->consumeRequestedMap();
		bool skip_sync = m_controller->consumeSkipSyncOnMapSwitch();
		if(requested_map.empty()) {
			if(auto *sp = dynamic_cast<SinglePlayerMode *>(m_world->gameMode()))
				requested_map = sp->consumeNextMap();
		}
		if(!requested_map.empty()) {
			if(!mapFileExists(requested_map)) {
				printf("Error: Map '%s' not found under data/maps/\n", requested_map.c_str());
			} else if(!m_gfx_device) {
				printf("Error: Cannot switch map without graphics device\n");
			} else {
				printf("Hot-switching singleplayer map to '%s'\n", requested_map.c_str());
				if(!skip_sync) {
					if(auto *sp = dynamic_cast<SinglePlayerMode *>(m_world->gameMode())) {
						sp->syncSquadToCampaignState();
						sp->rememberLeftMap(); // retail 0x6a0020: the map as it was left
					}
				}
				m_controller.reset();
				m_world.reset(new World(requested_map, World::Mode::single_player));
				m_world->assignGameMode<SinglePlayerMode>(
					Character("Player", "CORE_prefab2", "male"));
				m_controller.reset(new Controller(*m_gfx_device, m_world));
				m_controller->update(0.0);
			}
		}
	}

	bool paused = m_world && !m_world->isClient() && !m_world->isServer() && m_controller &&
				  m_controller->isSimulationPaused();

	if(m_server) {
		m_server->beginFrame();
		// Start Game in a hosted game reloads the mission (net::Server::reloadLevel)
		if(m_server->world() != m_world) {
			m_world = m_server->world();
			if(m_controller)
				m_controller.reset(new Controller(*m_gfx_device, m_world));
		}
	}
	if(m_client) {
		m_client->beginFrame();
		if(m_client->needWorldUpdate() && m_gfx_device) {
			// The server reloaded the mission: load it and answer level_loaded
			m_controller.reset();
			m_world.reset();
			m_world.reset(new World(m_client->levelInfo().map_name, World::Mode::client));
			m_client->setWorld(m_world);
			m_controller.reset(new Controller(*m_gfx_device, m_world));
		}
	}

	if(m_world && !paused && time_diff > 0.0)
		m_world->simulate(time_diff);

	if(m_server)
		m_server->finishFrame();
	if(m_client) {
		m_client->updateRemoteInterpolation(time_diff);
		m_client->finishFrame();
	}
	if(m_controller)
		m_controller->updateView(time_diff);

	if(m_mode == mode_normal) {
		int exit_request = m_controller ? m_controller->exitRequested() : 0;
		bool client_disconnected =
			m_client && (m_client->mode() == net::Client::Mode::disconnected ||
						 m_client->mode() == net::Client::Mode::timeout);
		if(exit_request || client_disconnected) {
			m_mode = mode_transitioning;
			bool to_main = (exit_request == 1 || (!exit_request && client_disconnected)) &&
						   m_from_main_menu;
			m_next_mode = to_main ? mode_exiting_to_main : mode_exiting_to_system;

			if(to_main)
				startTransition(Color(0, 0, 0, 0), ColorId::black, trans_left, s_transition_length);
			else
				startTransition(Color(255, 255, 255, 0), ColorId::white, trans_normal, 1.0f);
		}
	}

	if(m_mode == mode_exiting_to_system) {
		if(m_controller)
			m_controller.reset();
		if(m_world)
			m_world.reset();
		if(m_client)
			m_client.reset();
		if(m_server)
			m_server.reset();
		::exit(0);
	}

	return m_mode != mode_exiting_to_main;
}

void GameLoop::onDraw(Canvas2D &canvas) {
	if(m_controller)
		m_controller->draw(canvas);
}

void GameLoop::onTransitionFinished() {
	DASSERT(m_mode == mode_transitioning);
	m_mode = m_next_mode;
}

}
