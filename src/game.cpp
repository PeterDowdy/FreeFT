// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "audio/device.h"
#include "game/base.h"
#include "io/game_loop.h"
#include "io/main_menu_loop.h"
#include "net/client.h"
#include "net/server.h"
#include "net/socket.h"
#include "res_manager.h"
#include "sys/config.h"
#include "sys/gfx_device.h"

#include <fwk/io/file_system.h>
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

static bool s_is_closing = false;

static Ex<net::Address> parseConnectAddress(const string &str) {
	constexpr int default_port = 54321;
	string host = str;
	int port = default_port;

	auto colon = str.rfind(':');
	if(colon != string::npos) {
		host = str.substr(0, colon);
		string port_str = str.substr(colon + 1);
		if(port_str.empty())
			return FWK_ERROR("Invalid port in address '%'", str);
		for(char c : port_str)
			if(c < '0' || c > '9')
				return FWK_ERROR("Invalid port in address '%'", str);
		port = atoi(port_str.c_str());
		if(port <= 0 || port > 65535)
			return FWK_ERROR("Port out of range in address '%'", str);
	}
	if(host.empty())
		return FWK_ERROR("Empty host in address '%'", str);

	u32 ip = EX_PASS(net::resolveName(host));
	return net::Address(ip, (u16)port);
}

void ctrlCHandler() {
	printf("Closing...\n");
	s_is_closing = true;
}

struct GameApp {
	GameApp(GfxDevice &gfx_device, io::PLoop main_loop)
		: m_gfx_device(gfx_device), m_main_loop(std::move(main_loop)) {}

	bool mainLoop() {
		double time = getTime();
		double time_diff = (time - m_last_time);
		m_last_time = time;

		if(s_is_closing)
			m_main_loop->exit();
		if(!m_main_loop->tick(time_diff))
			return false;

		int2 window_size = m_gfx_device.window_ref->size();
		Canvas2D canvas(IRect(window_size), Orient2D::y_down);
		m_main_loop->draw(canvas);
		m_gfx_device.drawFrame(canvas).check();
		TextureCache::instance().nextFrame().check();
		audio::tick();
		return true;
	}

	static bool mainLoop(VulkanWindow &, void *ptr) { return ((GameApp *)ptr)->mainLoop(); }

  private:
	GfxDevice &m_gfx_device;
	io::PLoop m_main_loop;
	double m_last_time = getTime() - 1.0f / 60.0f;
};

Ex<int> exMain(int argc, char **argv) {
	Config config("game");

	// TODO: don't use rand()
	srand((int)getTime());

	net::ServerConfig server_config;
	string map_name;
	string connect_addr;
	string nick_name = "Player";
	bool init_audio = true;
	bool no_music = false;

	for(int a = 1; a < argc; a++) {
		if(strcmp(argv[a], "-res") == 0) {
			ASSERT(a + 2 < argc);
			config.resolution = {atoi(argv[a + 1]), atoi(argv[a + 2])};
			ASSERT(config.resolution.x >= 0 && config.resolution.y >= 0);
			a += 2;
		} else if(strcmp(argv[a], "-pos") == 0) {
			ASSERT(a + 2 < argc);
			int2 window_pos(atoi(argv[a + 1]), atoi(argv[a + 2]));
			ASSERT(window_pos.x >= 0 && window_pos.y >= 0);
			config.window_pos = window_pos;
			a += 2;
		} else if(strcmp(argv[a], "-nosound") == 0)
			init_audio = false;
		else if(strcmp(argv[a], "-nomusic") == 0)
			no_music = true;
		else if(strcmp(argv[a], "-fullscreen") == 0)
			config.fullscreen_on = true;
		else if(strcmp(argv[a], "-server") == 0) {
			ASSERT(a + 1 < argc);
			auto xml_config = std::move(XmlDocument::load(argv[a + 1]).get()); // TODO
			auto server_node = xml_config.child("server");
			ASSERT(server_node);

			server_config = net::ServerConfig(server_node);
			ASSERT(server_config.isValid());
			init_audio = false;
			a++;
		} else if(strcmp(argv[a], "-connect") == 0) {
			ASSERT(a + 1 < argc);
			connect_addr = argv[++a];
		} else if(strcmp(argv[a], "-nick") == 0) {
			ASSERT(a + 1 < argc);
			nick_name = argv[++a];
		} else {
			map_name = argv[a];
		}
	}
	config.resolution = vmax(config.resolution, int2(640, 480));

	if(init_audio) {
		audio::initDevice();
		audio::setSfxVolume(config.sfx_volume);
		audio::setMusicVolume(config.music_volume);
		audio::setVoiceVolume(config.voice_volume);
		audio::setAmbientVolume(config.sfx_volume);
		audio::setMoviesVolume(1.0f);
		audio::disableMusic(no_music);
	}

	Dynamic<GfxDevice> gfx_device;
	Dynamic<TextureCache> tex_cache;
	audio::initSoundMap();

	bool console_mode = server_config.isValid() && server_config.m_console_mode;
	if(!console_mode) {
		gfx_device = EX_PASS(GfxDevice::create("game", config));
		tex_cache.emplace(*gfx_device->device_ref);
	}

	ResManager res_mgr(gfx_device ? gfx_device->device_ref : Maybe<VDeviceRef>(), console_mode);
	game::loadData(true);
	io::PLoop main_loop;

	// TODO: if errors happen here, run menu normally
	if(server_config.isValid()) {
		map_name = server_config.m_map_name;
		printf("Creating server: %s (map: %s)\n", server_config.m_server_name.c_str(),
			   map_name.c_str());
		net::PServer server(new net::Server(server_config));
		PWorld world(new World(map_name, World::Mode::server));
		server->setWorld(world);
		main_loop.reset(new io::GameLoop(gfx_device.get(), std::move(server), false));
		if(console_mode) {
			handleCtrlC(ctrlCHandler);
			printf("Press Ctrl+C to exit...\n");
			fflush(stdout);
		}
	} else if(!connect_addr.empty()) {
		DASSERT(gfx_device);
		auto addr = EX_PASS(parseConnectAddress(connect_addr));
		printf("Connecting to %s as '%s'...\n", addr.toString().c_str(), nick_name.c_str());
		fflush(stdout);

		net::PClient client(new net::Client());
		client->connect(addr, nick_name, "");

		double start_time = getTime();
		while(client->mode() == net::Client::Mode::connecting) {
			client->beginFrame();
			client->finishFrame();
			if(getTime() - start_time > 10.0)
				return FWK_ERROR("Timed out connecting to %", addr.toString());
			sleep(0.01);
		}

		if(client->mode() == net::Client::Mode::refused)
			return FWK_ERROR("Connection refused by %: %", addr.toString(),
							 net::describe(client->refuseReason()));
		if(client->mode() != net::Client::Mode::waiting_for_world_update)
			return FWK_ERROR("Failed to connect to %", addr.toString());

		string level_map = client->levelInfo().map_name;
		printf("Connected! Loading map: %s\n", level_map.c_str());
		fflush(stdout);
		PWorld world(new World(level_map, World::Mode::client));
		client->setWorld(world);
		main_loop.reset(new io::GameLoop(*gfx_device, std::move(client), false));
	} else if(!map_name.empty()) {
		DASSERT(gfx_device);
		printf("Loading map: %s\n", map_name.c_str());
		game::PWorld world(new World(map_name, World::Mode::single_player));
		main_loop.reset(new io::GameLoop(*gfx_device, world, false));
	}

	if(!main_loop) {
		if(console_mode)
			gfx_device = EX_PASS(GfxDevice::create("game", config));
		main_loop.reset(new io::MainMenuLoop(*gfx_device));
	}

	if(console_mode && !gfx_device) {
		double last_time = getTime() - 1.0 / 60.0;
		while(true) {
			double time = getTime();
			double time_diff = time - last_time;
			last_time = time;
			if(s_is_closing)
				main_loop->exit();
			if(!main_loop->tick(time_diff))
				break;
			sleep(0.01);
		}
		return 0;
	}

	GameApp app(*gfx_device, std::move(main_loop));
	gfx_device->window_ref->runMainLoop(&GameApp::mainLoop, &app);

	/*	PTexture atlas = tex_cache.atlas();
	Image tex;
	atlas->download(tex);
	Saver("atlas.tga") << tex;*/

	return 0;
}

int main(int argc, char **argv) {
	// The game reads data/ (and keeps its settings and saves there) relative to the working
	// directory; start in the executable's directory, so that it also works when started from a
	// file manager (on macOS that starts programs in the home directory).
	if(auto exe_path = executablePath(); !exe_path.empty())
		FilePath::setCurrent(exe_path.parent()).ignore();

	auto result = exMain(argc, argv);
	if(!result) {
		result.error().print();
		return 1;
	}
	return *result;
}
