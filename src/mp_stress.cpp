// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "audio/device.h"
#include "game/actor.h"
#include "game/all_orders.h"
#include "game/base.h"
#include "game/character.h"
#include "game/death_match.h"
#include "game/game_mode.h"
#include "game/world.h"
#include "net/base.h"
#include "net/client.h"
#include "net/server.h"
#include "net/socket.h"
#include "res_manager.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>

using namespace game;

namespace {

struct StressOptions {
	int clients = 8;
	int ticks = 300;
	string map = "mission02.mod";
	int port = 27150;
	string connect_str;
	double churn = 0.01;
	double orders = 0.25;
	int seed = 42;
};

struct TickStats {
	double avg = 0.0;
	double p95 = 0.0;
	double max_val = 0.0;
};

TickStats computeStats(vector<double> samples) {
	TickStats out;
	if(samples.empty())
		return out;

	double sum = 0.0;
	for(double v : samples)
		sum += v;
	out.avg = sum / (double)samples.size();

	std::sort(samples.begin(), samples.end());
	size_t p95_idx = (size_t)((double)(samples.size() - 1) * 0.95);
	out.p95 = samples[p95_idx];
	out.max_val = samples.back();
	return out;
}

bool parseIpv4(const string &host, u32 &out_ip) {
	unsigned int a = 0, b = 0, c = 0, d = 0;
	char extra = 0;
	if(std::sscanf(host.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) == 4 && a <= 255 &&
	   b <= 255 && c <= 255 && d <= 255) {
		out_ip = (a << 24) | (b << 16) | (c << 8) | d;
		return true;
	}
	return false;
}

bool parseAddress(const string &spec, net::Address &out) {
	auto colon = spec.rfind(':');
	if(colon == string::npos || colon == 0 || colon + 1 >= spec.size())
		return false;

	string host = spec.substr(0, colon);
	int port = std::atoi(spec.substr(colon + 1).c_str());
	if(port <= 0 || port > 65535)
		return false;

	u32 ip = 0;
	if(!parseIpv4(host, ip)) {
		auto resolved = net::resolveName(host);
		if(!resolved) {
			resolved.error().print();
			return false;
		}
		ip = *resolved;
	}

	out = net::Address(ip, (u16)port);
	return true;
}

void printUsage(const char *prog) {
	printf("Usage: %s [options]\n"
		   "  --clients <N>       Number of clients (default: 8, max: 32)\n"
		   "  --ticks <N>         Number of simulation ticks (default: 300)\n"
		   "  --map <name>        Map name for self-hosted mode (default: mission02.mod)\n"
		   "  --port <port>       UDP port for self-hosted server (default: 27150)\n"
		   "  --connect <ip:port> Connect to an external server instead of self-hosting\n"
		   "  --churn <prob>      Per-tick disconnect/reconnect probability (default: 0.01)\n"
		   "  --orders <prob>     Per-tick random order probability per live PC (default: 0.25)\n"
		   "  --seed <int>        PRNG seed (default: 42)\n"
		   "  --help              Show this help\n",
		   prog);
}

bool parseArgs(int argc, char **argv, StressOptions &opts) {
	for(int i = 1; i < argc; i++) {
		auto requireValue = [&](const char *flag) -> const char * {
			if(i + 1 >= argc) {
				fprintf(stderr, "Missing value for %s\n", flag);
				return nullptr;
			}
			return argv[++i];
		};

		if(std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
			printUsage(argv[0]);
			std::exit(0);
		} else if(std::strcmp(argv[i], "--clients") == 0) {
			const char *val = requireValue("--clients");
			if(!val)
				return false;
			opts.clients = std::atoi(val);
		} else if(std::strcmp(argv[i], "--ticks") == 0) {
			const char *val = requireValue("--ticks");
			if(!val)
				return false;
			opts.ticks = std::atoi(val);
		} else if(std::strcmp(argv[i], "--map") == 0) {
			const char *val = requireValue("--map");
			if(!val)
				return false;
			opts.map = val;
		} else if(std::strcmp(argv[i], "--port") == 0) {
			const char *val = requireValue("--port");
			if(!val)
				return false;
			opts.port = std::atoi(val);
		} else if(std::strcmp(argv[i], "--connect") == 0) {
			const char *val = requireValue("--connect");
			if(!val)
				return false;
			opts.connect_str = val;
		} else if(std::strcmp(argv[i], "--churn") == 0) {
			const char *val = requireValue("--churn");
			if(!val)
				return false;
			opts.churn = std::atof(val);
		} else if(std::strcmp(argv[i], "--orders") == 0) {
			const char *val = requireValue("--orders");
			if(!val)
				return false;
			opts.orders = std::atof(val);
		} else if(std::strcmp(argv[i], "--seed") == 0) {
			const char *val = requireValue("--seed");
			if(!val)
				return false;
			opts.seed = std::atoi(val);
		} else {
			fprintf(stderr, "Unknown argument: %s\n", argv[i]);
			return false;
		}
	}

	if(opts.clients < 1 || opts.clients > 32) {
		fprintf(stderr, "--clients must be between 1 and 32 (got %d)\n", opts.clients);
		return false;
	}
	if(opts.ticks < 1) {
		fprintf(stderr, "--ticks must be >= 1 (got %d)\n", opts.ticks);
		return false;
	}
	if(opts.port <= 0 || opts.port > 65535) {
		fprintf(stderr, "--port must be between 1 and 65535 (got %d)\n", opts.port);
		return false;
	}
	if(opts.churn < 0.0 || opts.churn > 1.0) {
		fprintf(stderr, "--churn must be in [0, 1] (got %f)\n", opts.churn);
		return false;
	}
	if(opts.orders < 0.0 || opts.orders > 1.0) {
		fprintf(stderr, "--orders must be in [0, 1] (got %f)\n", opts.orders);
		return false;
	}
	return true;
}

int pickMaleClassId() {
	for(int id = 1; id < CharacterClass::count(); id++) {
		if(CharacterClass::get(id).isValidForActor("male"))
			return id;
	}
	return CharacterClass::defaultId();
}

struct ClientSlot {
	std::unique_ptr<net::Client> client;
	PWorld world;
	string nick;
	bool ever_played = false;
	bool pc_added = false;
	bool pending_connect = true;
	bool counted_failure = false;
	int reconnect_cooldown = 0;
};

bool isHandshaking(const ClientSlot &slot) {
	if(!slot.client)
		return false;
	auto mode = slot.client->mode();
	return mode == net::Client::Mode::connecting ||
		   mode == net::Client::Mode::waiting_for_world_update ||
		   mode == net::Client::Mode::world_updated;
}

}

int main(int argc, char **argv) {
	StressOptions opts;
	if(!parseArgs(argc, argv, opts)) {
		printUsage(argv[0]);
		return 1;
	}

	const bool self_hosted = opts.connect_str.empty();
	net::Address target_addr;
	if(self_hosted) {
		target_addr = net::Address((127u << 24) | 1u, (u16)opts.port);
	} else {
		if(!parseAddress(opts.connect_str, target_addr)) {
			fprintf(stderr, "Invalid --connect address: %s (expected ip:port)\n",
					opts.connect_str.c_str());
			return 1;
		}
	}

	std::srand((unsigned int)opts.seed);
	std::mt19937 rng((unsigned int)opts.seed);
	std::uniform_real_distribution<double> uni01(0.0, 1.0);
	std::uniform_int_distribution<int> offset_dist(-12, 12);

	audio::initSoundMap();
	ResManager res_mgr(none, true);
	game::loadData(true);

	const int male_class_id = pickMaleClassId();

	std::unique_ptr<net::Server> server;
	PWorld server_world;
	if(self_hosted) {
		net::ServerConfig cfg;
		cfg.m_console_mode = true;
		cfg.m_port = opts.port;
		cfg.m_max_players = min(32, max(16, opts.clients));
		cfg.m_map_name = opts.map;
		cfg.m_server_name = "StressServer";

		printf("Starting self-hosted StressServer on %s (map: %s, max_players: %d)\n",
			   target_addr.toString().c_str(), cfg.m_map_name.c_str(), cfg.m_max_players);
		server = std::make_unique<net::Server>(cfg);
		server_world.reset(new World(opts.map, World::Mode::server));
		server->setWorld(server_world);
	} else {
		printf("Connecting %d clients to external server %s\n", opts.clients,
			   target_addr.toString().c_str());
	}

	std::vector<ClientSlot> slots(opts.clients);
	for(int i = 0; i < opts.clients; i++) {
		char nick_buf[32];
		std::snprintf(nick_buf, sizeof(nick_buf), "bot%02d", i);
		slots[i].nick = nick_buf;
	}

	constexpr double dt = 1.0 / 60.0;
	constexpr int max_concurrent_handshakes = net::LocalHost::max_unverified_hosts - 1;

	vector<double> server_tick_ms;
	vector<double> client_tick_ms;
	if(self_hosted)
		server_tick_ms.reserve(opts.ticks);
	client_tick_ms.reserve(opts.ticks * opts.clients);

	int peak_concurrent = 0;
	int churn_cycles = 0;
	int total_orders = 0;
	int orders_move = 0;
	int orders_attack = 0;
	int orders_stance = 0;
	int orders_look = 0;
	int refused_count = 0;
	int timeout_count = 0;

	using Clock = std::chrono::steady_clock;

	for(int tick = 0; tick < opts.ticks; tick++) {
		if(self_hosted) {
			auto t0 = Clock::now();
			server->beginFrame();
			server_world->simulate(dt);
			server->finishFrame();
			auto t1 = Clock::now();
			server_tick_ms.push_back(
				std::chrono::duration<double, std::milli>(t1 - t0).count());
		}

		int handshaking = 0;
		for(const auto &slot : slots)
			if(isHandshaking(slot))
				handshaking++;

		int playing_now = 0;
		const bool allow_churn = opts.churn > 0.0 && tick < opts.ticks - 20;

		for(int i = 0; i < opts.clients; i++) {
			ClientSlot &slot = slots[i];

			if(!slot.client) {
				if(slot.reconnect_cooldown > 0) {
					slot.reconnect_cooldown--;
				} else if(slot.pending_connect && handshaking < max_concurrent_handshakes) {
					slot.client = std::make_unique<net::Client>(0);
					slot.client->connect(target_addr, slot.nick, "");
					slot.pending_connect = false;
					slot.pc_added = false;
					slot.counted_failure = false;
					handshaking++;
				}
				continue;
			}

			auto t0 = Clock::now();
			slot.client->beginFrame();

			auto mode = slot.client->mode();
			if(mode == net::Client::Mode::refused) {
				if(!slot.counted_failure) {
					fprintf(stderr, "[tick %d] Client %s refused: %s\n", tick, slot.nick.c_str(),
							net::describe(slot.client->refuseReason()));
					refused_count++;
					slot.counted_failure = true;
				}
			} else if(mode == net::Client::Mode::timeout) {
				if(!slot.counted_failure) {
					fprintf(stderr, "[tick %d] Client %s timed out\n", tick, slot.nick.c_str());
					timeout_count++;
					slot.counted_failure = true;
				}
			}

			if(slot.client->needWorldUpdate()) {
				slot.world.reset(new World(slot.client->levelInfo().map_name, World::Mode::client));
				slot.client->setWorld(slot.world);
				slot.pc_added = false;
			}

			if(slot.client->mode() == net::Client::Mode::playing) {
				slot.ever_played = true;
				playing_now++;

				if(slot.world) {
					slot.world->simulate(dt);

					if(auto *gm = dynamic_cast<GameModeClient *>(slot.world->gameMode())) {
						const GameClient *cur = gm->currentClient();
						if(!slot.pc_added && cur && cur->pcs.empty()) {
							Character ch(slot.nick, "mp_hm01", "male");
							if(gm->addPC(PlayableCharacter(ch, male_class_id)))
								slot.pc_added = true;
						}

						if(cur && !cur->pcs.empty()) {
							EntityRef actor_ref = cur->pcs.front().entityRef();
							const Actor *actor = slot.world->refEntity<Actor>(actor_ref);
							if(actor && !actor->isDead() && uni01(rng) < opts.orders) {
								const float3 pos = actor->pos();
								int kind = (int)(rng() % 4);
								Order *order = nullptr;

								if(kind == 0) {
									int3 target = int3(pos) + int3(offset_dist(rng), 0,
																   offset_dist(rng));
									bool run = (rng() % 2) == 0;
									order = new MoveOrder(target, run);
									orders_move++;
								} else if(kind == 1) {
									float3 target_pos =
										pos +
										float3((float)offset_dist(rng), 0.0f,
											   (float)offset_dist(rng));
									auto atk_mode = actor->validateAttackMode(none);
									order = new AttackOrder(atk_mode, target_pos);
									orders_attack++;
								} else if(kind == 2) {
									static const Stance stances[3] = {Stance::prone, Stance::crouch,
																	  Stance::stand};
									order = new ChangeStanceOrder(stances[rng() % 3]);
									orders_stance++;
								} else {
									int dx = offset_dist(rng);
									int dz = offset_dist(rng);
									if(dx == 0 && dz == 0)
										dx = 5;
									float3 look_pos = pos + float3((float)dx, 0.0f, (float)dz);
									order = new LookAtOrder(look_pos);
									orders_look++;
								}

								if(order && slot.world->sendOrder(order, actor_ref))
									total_orders++;
							}
						}
					}
				}
			}

			slot.client->finishFrame();
			auto t1 = Clock::now();
			client_tick_ms.push_back(
				std::chrono::duration<double, std::milli>(t1 - t0).count());

			if(allow_churn && slot.client->mode() == net::Client::Mode::playing &&
			   uni01(rng) < opts.churn) {
				slot.client->disconnect();
				slot.world.reset();
				slot.client.reset();
				slot.pc_added = false;
				slot.pending_connect = true;
				slot.reconnect_cooldown = 5 + (int)(rng() % 11);
				churn_cycles++;
			}
		}

		if(playing_now > peak_concurrent)
			peak_concurrent = playing_now;

		fwk::sleep(0.002);
	}

	int clients_ever_played = 0;
	for(const auto &slot : slots)
		if(slot.ever_played)
			clients_ever_played++;

	bool shutdown_verified = true;
	int shutdown_active_before = 0;
	int shutdown_disconnected_after = 0;

	if(self_hosted) {
		vector<int> active_indices;
		for(int i = 0; i < opts.clients; i++) {
			if(slots[i].client && slots[i].client->mode() != net::Client::Mode::disconnected)
				active_indices.push_back(i);
		}
		shutdown_active_before = (int)active_indices.size();

		// Destroy server to emit ChunkType::leave to all connected clients.
		server.reset();
		server_world.reset();

		for(int pump = 0; pump < 20; pump++) {
			int disconnected = 0;
			for(int idx : active_indices) {
				slots[idx].client->beginFrame();
				if(slots[idx].client->mode() == net::Client::Mode::disconnected)
					disconnected++;
			}
			shutdown_disconnected_after = disconnected;
			if(disconnected == shutdown_active_before)
				break;
			fwk::sleep(0.002);
		}

		shutdown_verified = (shutdown_disconnected_after == shutdown_active_before);
	}

	// Clean up clients before ResManager teardown.
	for(auto &slot : slots) {
		if(slot.client)
			slot.client->disconnect();
		slot.world.reset();
		slot.client.reset();
	}

	TickStats srv_stats = computeStats(server_tick_ms);
	TickStats cli_stats = computeStats(client_tick_ms);

	bool passed = (clients_ever_played == opts.clients) && (refused_count == 0) &&
				  (timeout_count == 0) && (!self_hosted || shutdown_verified);

	printf("\n=== FreeFT Multiplayer Stress Test Report ===\n");
	printf("Mode:               %s\n", self_hosted ? "self-hosted loopback" : "external server");
	printf("Target:             %s\n", target_addr.toString().c_str());
	if(self_hosted)
		printf("Map:                %s\n", opts.map.c_str());
	printf("Ticks:              %d (dt=%.4fs, seed=%d)\n", opts.ticks, dt, opts.seed);
	printf("Clients reached play: %d / %d\n", clients_ever_played, opts.clients);
	printf("Peak concurrent:    %d\n", peak_concurrent);
	printf("Churn cycles:       %d\n", churn_cycles);
	printf("Orders sent:        %d (move=%d, attack=%d, stance=%d, look=%d)\n", total_orders,
		   orders_move, orders_attack, orders_stance, orders_look);
	printf("Errors:             refused=%d, timeout=%d\n", refused_count, timeout_count);
	if(self_hosted) {
		printf("Server tick (ms):   avg=%.3f  p95=%.3f  max=%.3f\n", srv_stats.avg, srv_stats.p95,
			   srv_stats.max_val);
	}
	printf("Client tick (ms):   avg=%.3f  p95=%.3f  max=%.3f\n", cli_stats.avg, cli_stats.p95,
		   cli_stats.max_val);
	if(self_hosted) {
		printf("Shutdown verify:    %s (%d / %d active clients received leave)\n",
			   shutdown_verified ? "PASS" : "FAIL", shutdown_disconnected_after,
			   shutdown_active_before);
	} else {
		printf("Shutdown verify:    SKIPPED (external server mode)\n");
	}
	printf("RESULT:             %s\n", passed ? "PASS" : "FAIL");

	return passed ? 0 : 1;
}
