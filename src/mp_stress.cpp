// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "audio/device.h"
#include "game/actor.h"
#include "game/all_orders.h"
#include "game/base.h"
#include "game/character.h"
#include "game/character_rules.h"
#include "game/combat_rules.h"
#include "game/death_match.h"
#include "game/mp_char_sheet.h"
#include "game/game_mode.h"
#include "game/mp_options.h"
#include "game/item.h"
#include "game/retail_effects.h"
#include "game/single_player_mode.h"
#include "game/trigger.h"
#include "game/world.h"
#include "net/base.h"
#include "net/client.h"
#include "net/server.h"
#include "net/socket.h"
#include "res_manager.h"
#include "sys/locale.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <set>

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
	// In-match rules coverage: clients join with premade squads and fight
	bool squads = false;
	int squad_size = 2;
	string mode = "auto";
	int los = -1; // net.lineOfSightType override (-1: server default)
	bool respawn = false;
	bool verify = false;
	bool expect_goal = false;
	string password; // --password: the server's password (mp15)
	// Retail game_setup flow: a hosted server (local admin) starts in the lobby; bot00 is the
	// host, changes the mission to `setup_map` and starts the game once the others are Ready;
	// the last bot joins during the game and must wait (game_setup_panel)
	bool hosted = false;
	bool desync = false; // bot01 reports out of sync (retail 0xcf path)
	bool medic = false;  // bots use First Aid on their wounded soldiers
	bool skills = false; // Allow XP on; even bots sneak (MP sneak detection, kill XP)
	bool chems = false;  // bot00 uses a chem, a book and a trap from a hand, then disarms it
	bool review_sheet = false; // bot00's first soldier is leveled on the MP review sheet (fin22)
	bool commanded = false;	   // fin28: bot00's attack command sets the SentryAI commanded target
	bool sentry_mp = false;	   // mp29: bot00's soldier in sentry Off / Aggressive (CTB)
	bool overwatch_mp = false; // mp29: turn-based server; bot00 arms overwatch
	int turn_based = 0;		   // mp29 / mp30: game.turnBasedMulti (0 Off, 1 Individual, 2 Squad)
	int turn_time = 0;		   // mp30: net.turnTimeLimit (seconds, 0 = none)
	string setup_map = "Skirmish/Industrial Disease.xml";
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
		   "  --squads            Clients submit a premade squad (retail pool + kit) and fight\n"
		   "  --squad-size <N>    Server squad size with --squads (default: 2)\n"
		   "  --mode <name>       Server game mode (default: auto = map's retail type)\n"
		   "  --los <0|1|2>       Line of sight: Squad / Team / Off\n"
		   "  --respawn           Enable net.respawning (1 s delay)\n"
		   "  --verify            Fail unless the in-match checks pass (sheets, kits, LOS,\n"
		   "                      and with --respawn at least one respawn)\n"
		   "  --expect-goal       With --verify: attackers must throw the Assault goal switch\n"
		   "  --password <p>      Passworded server: the bots join with it, a probe client with a\n"
		   "                      wrong one must be refused (Password was not correct)\n"
		   "  --hosted            Hosted game: lobby, host mission change + Start Game, a late\n"
		   "                      joiner waits (implies --squads; checks with --verify)\n"
		   "  --setup-map <name>  Mission the host picks with --hosted\n"
		   "  --medic             Odd bots use First Aid (bandage counter, natural healing);\n"
		   "                      use with --respawn so the match runs past 30 s\n"
		   "  --skills            Allow XP on, even bots use the Skilldex Sneak: sneakers stay\n"
		   "                      hidden from enemy clients until detected; kills give XP\n"
		   "  --chems             bot00's soldier uses Buffout, a book and a Remote Det. Trap\n"
		   "                      from a hand; the server's timed stages, the replicated sheet\n"
		   "                      and the Traps skill on the set trap are checked (self-hosted)\n"
		   "  --review-sheet      bot00's first soldier gets 3 x Level +, skill points and a perk\n"
		   "                      on the MP review sheet (Edit Char.); the server must keep its\n"
		   "                      XP, level HP and unspent points (Custom Characters on)\n"
		   "  --desync            bot01 reports out of sync; the others must see it once\n"
		   "  --commanded         bot00 attacks bot01's (held) soldier once: the server keeps\n"
		   "                      shooting it (SentryAI commanded target, CTB) until a move\n"
		   "                      (use --churn 0: a reconnect is a new player)\n"
		   "  --sentry-mp         bot00's soldier next to a held enemy: sentry Off never shoots,\n"
		   "                      the Aggressive button makes the server shoot it (CTB; --churn 0)\n"
		   "  --overwatch-mp      Turn-based server: bot00 asks for overwatch with spent AP\n"
		   "                      (refused) and full AP (armed, the soldier's turn ends); an\n"
		   "                      enemy next to it is shot for free, which disarms it (--churn 0)\n"
		   "  --turn-based        The server's turn-based option (Squad)\n"
		   "  --individual        With --turn-based: Individual mode (one unit at a time). Checks\n"
		   "                      the group order (PE x AP / max AP, highest first), that only\n"
		   "                      the active unit takes orders, End Turn (leftover AP -> AC),\n"
		   "                      the AP refill at each round's end, the client's active unit\n"
		   "  --turn-time <s>     net.turnTimeLimit in seconds (a group's turn ends on time)\n"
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
		} else if(std::strcmp(argv[i], "--squads") == 0) {
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--hosted") == 0) {
			opts.hosted = true;
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--skills") == 0) {
			opts.skills = true;
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--chems") == 0) {
			opts.chems = true;
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--commanded") == 0) {
			opts.commanded = true;
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--sentry-mp") == 0) {
			opts.sentry_mp = true;
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--overwatch-mp") == 0) {
			opts.overwatch_mp = true;
			opts.turn_based = max(opts.turn_based, 2);
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--turn-based") == 0) {
			opts.turn_based = opts.turn_based == 1 ? 1 : 2;
		} else if(std::strcmp(argv[i], "--individual") == 0) {
			opts.turn_based = 1;
		} else if(std::strcmp(argv[i], "--turn-time") == 0) {
			const char *val = requireValue("--turn-time");
			if(!val)
				return false;
			opts.turn_time = std::atoi(val);
		} else if(std::strcmp(argv[i], "--review-sheet") == 0) {
			opts.review_sheet = true;
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--medic") == 0) {
			opts.medic = true;
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--desync") == 0) {
			opts.desync = true;
			opts.squads = true;
		} else if(std::strcmp(argv[i], "--setup-map") == 0) {
			const char *val = requireValue("--setup-map");
			if(!val)
				return false;
			opts.setup_map = val;
		} else if(std::strcmp(argv[i], "--squad-size") == 0) {
			const char *val = requireValue("--squad-size");
			if(!val)
				return false;
			opts.squad_size = clamp(std::atoi(val), 1, 6);
		} else if(std::strcmp(argv[i], "--mode") == 0) {
			const char *val = requireValue("--mode");
			if(!val)
				return false;
			opts.mode = val;
		} else if(std::strcmp(argv[i], "--los") == 0) {
			const char *val = requireValue("--los");
			if(!val)
				return false;
			opts.los = clamp(std::atoi(val), 0, 2);
		} else if(std::strcmp(argv[i], "--respawn") == 0) {
			opts.respawn = true;
		} else if(std::strcmp(argv[i], "--verify") == 0) {
			opts.verify = true;
		} else if(std::strcmp(argv[i], "--password") == 0) {
			const char *val = requireValue("--password");
			if(!val)
				return false;
			opts.password = val;
		} else if(std::strcmp(argv[i], "--expect-goal") == 0) {
			opts.expect_goal = true;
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
	bool squad_sent = false;
	int steal_caught = 0; // the server caught counter seen (--skills)
};

// In-match rule checks (self-hosted, --squads)
struct MatchChecks {
	int sheet_checks = 0, sheet_failures = 0;
	int kit_checks = 0, kit_failures = 0;
	int los_checks = 0, los_failures = 0;
	int deaths = 0, respawns = 0;
	int forced_death_tick = -1; // --respawn --verify: a death forced when the bots made none
	int server_blood = 0, client_blood = 0; // blood events (World::bloodEvent replication)
	bool goal_thrown = false;
	std::set<int> ready_status; // bots whose player_list status reached "Ready"
	string winner;
	std::map<std::pair<int, int>, EntityRef> pc_refs;	 // (client, pc) -> last actor
	std::map<std::pair<int, int>, bool> pc_was_dead;
	// --hosted
	int lobby_spawn_failures = 0; // living PCs while the server was in the lobby
	bool setup_sent = false, started = false, wrong_map = false, lobby_returned = false;
	std::set<int> start_sent;
	int reloads_seen = 0;
	bool late_waiting = false, late_spawn_failure = false, late_played = false;
	std::set<int> carried_squads; // bots whose squad spawned after the reload
	std::set<pair<int, int>> ready_sent; // (round, bot)
	// mp14 all-squads gate: held games seen, held squads alive before the release, bots whose
	// CONNECTING list was up and then closed in game
	int gate_holds = 0, gate_failures = 0;
	std::set<int> connecting_seen, connect_closed;
	int out_of_sync = 0; // "out of sync" chat lines seen by bots (same data: must stay 0)
	// mp15 Say: (retail 0x12e) bot 0 speaks over its unit; every bot's world has the unit, so
	// every bot gets the floating text (no range check, retail 0x63e860)
	int says_sent = 0, say_wrong = 0;
	std::set<int> say_receivers;
	int level_checks = 0; // bots whose map checksum matched the server's
	// --medic
	int medic_requests = 0, max_bandages = 0;
	bool bandages_decayed = false;
	std::map<EntityRef, int> last_bandages;
	// --skills
	int sneak_requests = 0, max_sneaking = 0, sneak_reveals = 0, max_xp_gained = 0;
	int max_level_hp = 0, sneak_vision_checks = 0, sneak_vision_failures = 0;
	std::map<EntityRef, bool> was_sneaking;
	// --skills: steal window moves, level-up spending (char screen DONE)
	int steal_requests = 0, steals_caught = 0, levelup_requests = 0, levelups_applied = 0;
	std::set<EntityRef> spent_sheets;
	// --chems (blk1): MP chems / books / player-set traps
	int chem_phase = 0, chem_wait = 0, chem_sends = 0;
	EntityRef chem_ref;
	int chem_str0 = 0, chem_str1 = 0, chem_skill0 = 0, chem_traps0 = 0;
	bool chem_used = false, chem_replicated = false, chem_crash = false, chem_ended = false;
	bool book_used = false, book_replicated = false, trap_set = false, trap_disarmed = false;
	// --review-sheet (fin22): the leveled soldier as sent and as the server keeps it
	bool sheet_sent = false;
	CustomSoldierDef sheet_def;
	int sheet_level = 0, sheet_seen = 0, sheet_wrong = 0, sheet_top_skill = 0, sheet_cap_skill = 0;
	int sheet_barter0 = 0; // ui24: Barter before the sheet's points
	// ui25: the premade's tags went through the .chr file; its name plate (0x64f5d0)
	bool sheet_tags_ok = false;
	string sheet_plate, sheet_display_name;
	bool sheet_chr_ok = false;
	// ui27: bot01's creator-made Bruiser + Gifted human (the trait SPECIAL modifiers, 0x6080c0)
	bool custom_sent = false, custom_ok = false;
	CustomSoldierDef custom_def;
	int custom_seen = 0, custom_wrong = 0;
	int chem_hp_failures = 0, chem_trap_tries = 0;
	// fin18: a chem and a book used straight from the backpack (inventory screen)
	bool pack_chem_used = false, pack_book_used = false;
	int pack_skill0 = 0, pack_count0 = 0;
	// fin27 (--chems): bot00's other soldier puts armour on and takes it off while it walks; the
	// server's unit (a replacement actor with the armoured sprite) keeps walking, the client sees it
	int armour_phase = 0, armour_wait = 0, armour_tries = 0;
	EntityRef armour_ref;
	Item armour_item;
	float3 armour_at;
	// mp29: the walk's destination and the soldier's HP when the change was sent: a hit in the
	// fight (a damage reaction or a knockdown ends the walk) is a retry, not a failure
	int3 armour_dest;
	float armour_hp = 0.0f;
	int armour_disturbed = 0;
	bool armour_on_walk = false, armour_off_walk = false, armour_replicated = false;
	int armour_failures = 0;
	// fin28 (--commanded): bot00's soldier gets one attack command on bot01's soldier (held: no
	// orders of its own, kept alive); the server sets the commanded target and attacks again
	// without another command; a move command clears it
	int cmd_phase = 0, cmd_wait = 0, cmd_tries = 0, cmd_attacks = 0;
	EntityRef cmd_shooter, cmd_target;
	bool cmd_set = false, cmd_refired = false, cmd_cleared = false, cmd_was_attacking = false;
	// mp29 (--sentry-mp / --overwatch-mp)
	int sn_phase = 0, sn_wait = 0, sn_tries = 0;
	EntityRef sn_shooter, sn_target;
	bool sn_off_fired = false, sn_fired = false, sn_server_mode = false, sn_client_mode = false,
		 sn_back_off = false;
	int ow_phase = 0, ow_wait = 0, ow_tries = 0;
	EntityRef ow_shooter, ow_walker, ow_target;
	float ow_full_ap = 0.0f, ow_shooter_ap = 0.0f;
	bool ow_tb_move_paid = false, ow_refused = false, ow_armed = false, ow_client_armed = false,
		 ow_fired = false, ow_free = false, ow_disarmed = false;
	// mp30 (--individual): the turn groups seen on the server every tick, bot00's driver
	int ind_last_idx = -2, ind_passes = 0, ind_rounds = 0, ind_timer_passes = 0;
	EntityRef ind_last_unit;
	double ind_last_timer = 0.0;
	int ind_not_single = 0, ind_unsorted = 0, ind_bad_order = 0, ind_bad_active = 0,
		ind_own_turn_bad = 0, ind_refill_bad = 0, ind_refill_checks = 0, ind_bad_key = 0;
	int ind_phase = 0, ind_wait = 0, ind_tries = 0;
	EntityRef ind_active, ind_other;
	float ind_other_ap = 0.0f, ind_active_full = 0.0f, ind_ap_left = 0.0f;
	float3 ind_other_pos;
	bool ind_refused = false, ind_active_paid = false, ind_ended = false, ind_ac_ok = false,
		 ind_client_seen = false, ind_client_own_ok = true;
	// Soldiers whose spawn kit was verified: retail combat can later drop or destroy the weapon
	// (fumble "drops his weapon", CriticalHitDropWeapon / CriticalHitWeaponDamage)
	std::set<EntityRef> kits_verified;
};

// --skills: a steal window move on an enemy in reach (its first backpack stack) and the
// char screen's DONE with one skill point spent when the server sheet has points
void driveStealAndLevelUp(DeathMatchClient &dmc, World &world, const GameClient &cur,
						  int &caught_seen, MatchChecks &checks) {
	if(dmc.stealCaughtCount() != caught_seen) {
		checks.steals_caught += dmc.stealCaughtCount() - caught_seen;
		caught_seen = dmc.stealCaughtCount();
	}
	for(const auto &pc : cur.pcs) {
		const Actor *a = world.refEntity<Actor>(pc.entityRef());
		if(!a || a->isDead())
			continue;
		if(const auto *sheet = dmc.pcSheet(a->ref());
		   sheet && sheet->skill_points >= retail::skillPointCost(sheet->def.skills[10])) {
			dmc.sendLevelUp(a->ref(), {{0, 10, {}}}); // Steal +1
			checks.levelup_requests++;
		}
		for(int n = 0; n < world.entityCount(); n++) {
			const Actor *v = world.refEntity<Actor>(n);
			if(!v || v == a || v->isDead() || v->clientId() == a->clientId() ||
			   distance(a->boundingBox(), v->boundingBox()) > 24.0f)
				continue;
			const auto &vinv = v->inventory();
			for(int k = 0; k < vinv.size(); k++)
				// misc items only: the bots keep their weapons and ammo to fight on
				if(!vinv[k].item.isDummy() && vinv[k].count > 0 &&
				   vinv[k].item.type() == ItemType::other) {
					dmc.sendSteal(a->ref(), v->ref(), k, 1, false);
					checks.steal_requests++;
					return;
				}
		}
	}
}

// --chems (blk1): bot00's first living soldier gets items in HAND 2 on the server and uses them
// through the client ([ / ] -> kClientMsgUseHandItem), then the Traps skill on its trap
namespace {
	bool giveHand2(Actor &actor, const char *id) {
		ProtoIndex pidx = findProto(id, ProtoId::other);
		if(!pidx.isValid())
			return false;
		auto &inv = const_cast<ActorInventory &>(actor.inventory());
		int entry = inv.add(Item(pidx), 1);
		if(entry == -1 || !inv.equipHand(entry, 1, 1))
			return false;
		actor.replicate();
		return true;
	}
	bool hasItem(const Actor &actor, const char *id) {
		const auto &inv = actor.inventory();
		for(int k = 0; k < inv.size(); k++)
			if(inv[k].item.id() == id)
				return true;
		for(int h = 0; h < ActorInventory::num_hands; h++)
			if(!inv.handEmpty(h) && inv.handItem(h).id() == id)
				return true;
		return false;
	}
	int packCount(const Actor &actor, const char *id) {
		int n = 0;
		const auto &inv = actor.inventory();
		for(int k = 0; k < inv.size(); k++)
			if(inv[k].item.id() == id)
				n += inv[k].count;
		return n;
	}
	const TimedEffect *findDose(const SoldierRPG *rpg, const char *id) {
		if(rpg)
			for(auto &e : rpg->timed_effects)
				if(e.isDose() && e.item == id)
					return &e;
		return nullptr;
	}
}

// fin27 (--chems): armour put on / taken off mid-walk through the client's orders. Retail
// changes the armour at once (commands 6 / 7 in the dispatcher) and the walk goes on; FreeFT
// replaces the actor to change its sprite, and the replacement takes the move over.
namespace {
	Item usableArmour(const Actor &actor) {
		const auto &aproto = actor.proto();
		for(int n = 0; n < countProtos(ProtoId::armour); n++) {
			const Proto &p = getProto(n, ProtoId::armour);
			if(p.is_dummy)
				continue;
			Item item(p.index());
			if(findProto(aproto.actor->id + ":" + p.id, ProtoId::actor_armour) &&
			   actor.retailCanUse(item, RetailUseParams::not_held) == RetailUseReason::ok)
				return item;
		}
		return Item();
	}
	bool wearsArmour(const Actor &actor, const Item &item) {
		return actor.inventory().armour() == item &&
			   actor.proto().id == actor.proto().actor->id + ":" + item.id();
	}
	bool wearsNoArmour(const Actor &actor) {
		return actor.inventory().armour().isDummy() && actor.proto().id == actor.proto().actor->id;
	}
}

void driveArmour(World &sworld, World &cworld, const GameClient &cur, EntityRef avoid,
				 MatchChecks &c) {
	Actor *actor = c.armour_ref ? sworld.refEntity<Actor>(c.armour_ref) : nullptr;
	if(c.armour_phase >= 6)
		return;
	if(c.armour_phase > 0 && (!actor || actor->isDead() || actor->isDying())) {
		c.armour_phase = 0;
		c.armour_ref = EntityRef();
	}
	if(c.armour_phase == 0) {
		if(c.armour_tries > 200)
			return;
		// mp29: the first soldier that can wear an armour and walk: not unconscious (HP <= 0,
		// bleeding out: every order it gets falls back to the dying one, which reset this
		// driver each tick for the rest of the match). `actor` still holds the soldier just
		// dropped above: start from none
		actor = nullptr;
		for(const auto &pc : cur.pcs)
			if(Actor *a = sworld.refEntity<Actor>(pc.entityRef());
			   a && !a->isDead() && !a->isDying() && a->hitPoints() > 0 && a->ref() != avoid) {
				c.armour_item = usableArmour(*a);
				if(!c.armour_item.isDummy()) {
					actor = a;
					break;
				}
			}
		if(!actor)
			return; // (counted only when a soldier starts: a wait for one must not use them up)
		c.armour_tries++;
		c.armour_ref = actor->ref();
		if(!actor->inventory().armour().isDummy() || actor->inventory().find(c.armour_item) == -1) {
			const_cast<ActorInventory &>(actor->inventory()).add(c.armour_item, 1);
			actor->replicate();
		}
		c.armour_phase = actor->inventory().armour() == c.armour_item ? 3 : 1;
		c.armour_wait = 0;
	}
	auto startWalk = [&]() {
		// a walk of 4 - 16 units the server can path (mp29: diagonals and shorter walks too, so
		// a soldier in a corner of the map still finds one)
		Path path;
		int3 from = int3(actor->pos());
		for(int d = 16; d >= 4; d -= 4)
			for(int3 off : {int3(d, 0, 0), int3(-d, 0, 0), int3(0, 0, d), int3(0, 0, -d),
							int3(d, 0, d), int3(-d, 0, d), int3(d, 0, -d), int3(-d, 0, -d)})
				if(sworld.findPath(path, from, from + off, actor->ref()) && !path.empty()) {
					cworld.sendOrder(new MoveOrder(from + off, false), actor->ref());
					c.armour_dest = from + off;
					return true;
				}
		return false;
	};
	switch(c.armour_phase) {
	case 1: // walk, then put the armour on once it walks
	case 3: // walk, then take it off
		if(c.armour_wait == 0 && !startWalk()) {
			c.armour_phase = 0; // nowhere to walk: another try later
			return;
		}
		if(c.armour_wait == 0)
			c.armour_at = actor->pos(); // where the walk starts
		c.armour_wait++;
		// mp29: only once the unit walks: the move waits its reaction delay first (0.07 - 0.5 s,
		// 0x104b), and an equip in the delay empties the queue (the move is dropped, as in
		// retail), so a change sent 4 ticks after the order failed whenever the delay was longer
		if(actor->currentOrder() == OrderTypeId::move && c.armour_wait > 4 &&
		   distance(actor->pos(), c.armour_at) > 0.5f * world_units_per_retail_tile) {
			c.armour_at = actor->pos();
			c.armour_hp = actor->hitPoints();
			if(c.armour_phase == 1)
				cworld.sendOrder(new EquipItemOrder(c.armour_item), actor->ref());
			else
				cworld.sendOrder(new UnequipItemOrder(ItemType::armour), actor->ref());
			c.armour_phase++;
			c.armour_wait = 0;
		} else if(c.armour_wait > 120) {
			c.armour_wait = 0; // the walk never started: send it again
		}
		break;
	case 2:
	case 4: {
		bool on = c.armour_phase == 2;
		bool worn = wearsArmour(*actor, c.armour_item);
		bool bare = wearsNoArmour(*actor);
		c.armour_wait++;
		// mp29: the soldier stays in the match's fight (--chems runs with the others' fight
		// orders); a hit ends the walk with its damage reaction or knockdown, which says nothing
		// about the armour change: try the step again (how often the network timing lets a
		// shot land in the window is not fixed, so this was an intermittent failure under load)
		if(actor->hitPoints() < c.armour_hp) {
			c.armour_disturbed++;
			c.armour_phase = on ? 1 : 3;
			c.armour_wait = 0;
			break;
		}
		if(on ? worn : bare) {
			// changed while the walk goes on: the unit moves on after the change
			if(c.armour_wait < 1000) {
				c.armour_at = actor->pos();
				c.armour_wait = 1000;
			}
			if(c.armour_wait < 1030)
				break; // let it walk on
			// the walk went on: it moved after the change, or it had (nearly) arrived
			float to_dest = distance(actor->pos(), float3(c.armour_dest));
			bool walked = distance(actor->pos(), c.armour_at) > 1.0f ||
						  to_dest < 1.5f * world_units_per_retail_tile;
			const Actor *ca = cworld.refEntity<Actor>(c.armour_ref);
			bool client_ok = ca && (on ? wearsArmour(*ca, c.armour_item) : wearsNoArmour(*ca));
			// bfa1: a fighting unit that steps into the rest of the walk (knocked back, walking up
			// to shoot) stops it as it would any walk. If the unit still moved on after the change
			// the walk went on; else the step is tried again (the AI fixes changed the match's
			// random draws, and mission02.mod then put a ghoul in the way)
			auto blocked = [&]() {
				float3 from = actor->pos(), to = float3(c.armour_dest);
				float len = distance(from, to), half = actor->boundingBox().width() * 0.5f;
				for(int n = 0; n < sworld.entityCount(); n++) {
					const Actor *o = sworld.refEntity<Actor>(n);
					if(!o || o == actor || o->isDead())
						continue;
					FBox box = o->boundingBox();
					for(float t = 0.0f; t <= len; t += 0.5f) {
						float3 p = from + (to - from) * (len > 0.0f ? t / len : 0.0f);
						if(p.x >= box.min().x - half && p.x <= box.max().x + half &&
						   p.z >= box.min().z - half && p.z <= box.max().z + half)
							return true;
					}
				}
				return false;
			};
			if(!walked && blocked()) {
				if(distance(actor->pos(), c.armour_at) > 0.25f) {
					walked = true;
				} else {
					c.armour_disturbed++;
					c.armour_phase = on ? 1 : 3;
					c.armour_wait = 0;
					break;
				}
			}
			if(walked)
				(on ? c.armour_on_walk : c.armour_off_walk) = true;
			else
				c.armour_failures++;
			if(client_ok)
				c.armour_replicated = true;
			c.armour_phase = on ? 3 : 6;
			c.armour_wait = 0;
		} else if(c.armour_wait > 120 && c.armour_wait < 1000) {
			c.armour_failures++;
			c.armour_phase = on ? 1 : 3;
			c.armour_wait = 0;
		}
		break;
	}
	}
}

void driveCommanded(DeathMatchServer &dms, World &sworld, World &cworld, const GameClient &cur,
					MatchChecks &c) {
	if(c.cmd_phase >= 4)
		return;
	Actor *shooter = c.cmd_shooter ? sworld.refEntity<Actor>(c.cmd_shooter) : nullptr;
	Actor *target = c.cmd_target ? sworld.refEntity<Actor>(c.cmd_target) : nullptr;
	if(c.cmd_phase > 0 && (!shooter || shooter->isDead() || !target || target->isDead())) {
		c.cmd_phase = 0; // somebody died: another try
		c.cmd_target = EntityRef();
	}
	if(c.cmd_phase == 0) {
		if(c.cmd_tries > 20)
			return;
		shooter = nullptr;
		for(const auto &pc : cur.pcs)
			if(Actor *a = sworld.refEntity<Actor>(pc.entityRef()); a && !a->isDead() && !a->isDying()) {
				shooter = a;
				break;
			}
		target = nullptr;
		for(int n = 0; shooter && n < sworld.entityCount() && !target; n++) {
			Actor *a = sworld.refEntity<Actor>(n);
			bool own = false;
			for(const auto &pc : cur.pcs)
				own |= a && pc.entityRef() == a->ref();
			if(a && !own && !a->isDead() && !a->isDying() && a->combatSheet())
				target = a;
		}
		if(!shooter || !target)
			return; // (squads not spawned yet)
		c.cmd_tries++;
		int3 spot;
		float3 want = shooter->pos() + float3(1.5f, 0.0f, 0.0f) * world_units_per_retail_tile;
		if(!sworld.findClosestPos(spot, (int3)shooter->pos(), IBox(int3(want), int3(want) + int3(1)),
								  shooter->ref()))
			return;
		c.cmd_shooter = shooter->ref();
		c.cmd_target = target->ref();
		target->setPos(float3(spot));
		target->fixPosition();
		target->setOrder(POrder(new IdleOrder()), true);
		target->replicate();
		shooter->setOrder(POrder(new IdleOrder()), true);
		shooter->faceAt(target->boundingBox().center());
		shooter->replicate();
		c.cmd_phase = 1;
		c.cmd_wait = 0;
		c.cmd_attacks = 0;
		return;
	}
	c.cmd_wait++;
	// keep the target where it is and alive
	target->setHitPoints(target->maxHitPoints());
	bool attacking = shooter->currentOrder() == OrderTypeId::attack &&
					 shooter->lastAttackTarget() == c.cmd_target;
	if(attacking && !c.cmd_was_attacking)
		c.cmd_attacks++;
	c.cmd_was_attacking = attacking;
	switch(c.cmd_phase) {
	case 1: // one attack command through the client
		if(c.cmd_wait == 10) {
			cworld.sendOrder(new AttackOrder(shooter->validateAttackMode(none), c.cmd_target),
							 c.cmd_shooter);
			c.cmd_phase = 2;
			c.cmd_wait = 0;
		}
		break;
	case 2: // the server sets the target and attacks again on its own (AP refill in CTB)
		if(dms.commandedTarget(c.cmd_shooter) == c.cmd_target)
			c.cmd_set = true;
		if(c.cmd_attacks >= 2) {
			c.cmd_refired = true;
			c.cmd_phase = 3;
			c.cmd_wait = 0;
		} else if(c.cmd_wait > 1200) {
			c.cmd_phase = 3; // no second attack
			c.cmd_wait = 0;
		}
		break;
	case 3: // a move command clears it
		if(c.cmd_wait == 1)
			cworld.sendOrder(new MoveOrder(int3(shooter->pos()), false), c.cmd_shooter);
		if(c.cmd_wait > 30) {
			c.cmd_cleared = !dms.commandedTarget(c.cmd_shooter);
			c.cmd_phase = 4;
		}
		break;
	}
}

// mp29: places an enemy soldier 1.5 tiles from `shooter`, idle, facing it (the --sentry-mp /
// --overwatch-mp target); false while the squads are not spawned
Actor *placeSentryTarget(World &sworld, const GameClient &cur, Actor *shooter) {
	Actor *target = nullptr;
	for(int n = 0; shooter && n < sworld.entityCount() && !target; n++) {
		Actor *a = sworld.refEntity<Actor>(n);
		bool own = false;
		for(const auto &pc : cur.pcs)
			own |= a && pc.entityRef() == a->ref();
		if(a && !own && !a->isDead() && !a->isDying() && a->combatSheet())
			target = a;
	}
	if(!shooter || !target)
		return nullptr;
	int3 spot;
	float3 want = shooter->pos() + float3(1.5f, 0.0f, 0.0f) * world_units_per_retail_tile;
	if(!sworld.findClosestPos(spot, (int3)shooter->pos(), IBox(int3(want), int3(want) + int3(1)),
							  shooter->ref()))
		return nullptr;
	target->setPos(float3(spot));
	target->fixPosition();
	target->setOrder(POrder(new IdleOrder()), true);
	target->replicate();
	shooter->setOrder(POrder(new IdleOrder()), true);
	shooter->faceAt(target->boundingBox().center());
	shooter->replicate();
	return target;
}

vector<Actor *> livingPCs(World &sworld, const GameClient &cur) {
	vector<Actor *> out;
	for(const auto &pc : cur.pcs)
		if(Actor *a = sworld.refEntity<Actor>(pc.entityRef()); a && !a->isDead() && !a->isDying())
			out.push_back(a);
	return out;
}

// mp29 (--sentry-mp, CTB): bot00's soldier next to a held enemy: Off (the MP default, 0x53de60)
// never shoots; the HUD's Aggressive button (command 0x0e through the client) makes the server's
// SentryAI shoot it with no attack command; the client sees the mode in the server's state
void driveSentryMp(DeathMatchServer &dms, World &sworld, DeathMatchClient &dmc, World &cworld,
				   const GameClient &cur, MatchChecks &c) {
	if(c.sn_phase >= 4)
		return;
	Actor *shooter = c.sn_shooter ? sworld.refEntity<Actor>(c.sn_shooter) : nullptr;
	Actor *target = c.sn_target ? sworld.refEntity<Actor>(c.sn_target) : nullptr;
	if(c.sn_phase > 0 && (!shooter || shooter->isDead() || !target || target->isDead())) {
		c.sn_phase = 0;
		c.sn_target = EntityRef();
	}
	if(c.sn_phase == 0) {
		if(c.sn_tries > 20)
			return;
		auto own = livingPCs(sworld, cur);
		shooter = own.empty() ? nullptr : own.front();
		target = placeSentryTarget(sworld, cur, shooter);
		if(!target)
			return;
		c.sn_tries++;
		c.sn_shooter = shooter->ref();
		c.sn_target = target->ref();
		if(dms.sentryView(c.sn_shooter).mode != 0) // a retry: back to Off first
			dmc.sendSentry(c.sn_shooter, 0, -1);
		c.sn_phase = 1;
		c.sn_wait = 0;
		return;
	}
	c.sn_wait++;
	target->setHitPoints(target->maxHitPoints());
	bool attacking = shooter->currentOrder() == OrderTypeId::attack;
	switch(c.sn_phase) {
	case 1: // Off: 150 ticks without a shot
		if(attacking)
			c.sn_off_fired = true;
		if(c.sn_wait > 150) {
			dmc.sendSentry(c.sn_shooter, 2, -1);
			c.sn_phase = 2;
			c.sn_wait = 0;
		}
		break;
	case 2: // Aggressive: the server shoots on its own; the client's view follows
		if(dms.sentryView(c.sn_shooter).mode == 2)
			c.sn_server_mode = true;
		if(cworld.gameMode() && dmc.sentryView(c.sn_shooter).mode == 2 && c.sn_server_mode)
			c.sn_client_mode = true;
		if(attacking && !dms.commandedTarget(c.sn_shooter))
			c.sn_fired = true;
		if(c.sn_fired || c.sn_wait > 1200) {
			dmc.sendSentry(c.sn_shooter, 0, -1);
			c.sn_phase = 3;
			c.sn_wait = 0;
		}
		break;
	case 3: // back to Off
		if(c.sn_wait > 60) {
			c.sn_back_off = dms.sentryView(c.sn_shooter).mode == 0;
			c.sn_phase = 4;
		}
		break;
	}
}

// mp29 (--overwatch-mp, turn-based server): on bot00's turn its second soldier walks (AP below
// the maximum) and asks for overwatch: refused (log_overwatchRequiresAP); the first one asks
// with full AP: armed, its turn is over (0x5072c0); an enemy next to it is then shot for free
// (0x54dc40) and the shot disarms it
void driveOverwatchMp(DeathMatchServer &dms, World &sworld, DeathMatchClient &dmc, World &cworld,
					  const GameClient &cur, MatchChecks &c) {
	if(c.ow_phase >= 6)
		return;
	if(c.ow_phase > 0 && c.ow_phase < 5 && dms.activeTurnClient() != dmc.currentClientId()) {
		c.ow_phase = 0; // the turn passed (timer) before the steps were done: next turn
		return;
	}
	auto own = livingPCs(sworld, cur);
	if(c.ow_phase == 0) {
		if(c.ow_tries > 20 || own.size() < 2 || dms.activeTurnClient() != dmc.currentClientId())
			return;
		c.ow_tries++;
		c.ow_shooter = own[0]->ref();
		c.ow_walker = own[1]->ref();
		c.ow_phase = 1;
		c.ow_wait = 0;
		return;
	}
	Actor *shooter = sworld.refEntity<Actor>(c.ow_shooter);
	Actor *walker = sworld.refEntity<Actor>(c.ow_walker);
	if(!shooter || shooter->isDead() || !walker || walker->isDead()) {
		c.ow_phase = 0;
		return;
	}
	c.ow_wait++;
	switch(c.ow_phase) {
	case 1: // the walker spends AP
		if(c.ow_wait == 1) {
			c.ow_full_ap = dms.unitAP(c.ow_walker);
			int3 dest = int3(walker->pos()) + int3(3, 0, 0) * int(world_units_per_retail_tile);
			cworld.sendOrder(new MoveOrder(dest, false), c.ow_walker);
		}
		if(dms.unitAP(c.ow_walker) < c.ow_full_ap && walker->currentOrder() == OrderTypeId::idle) {
			c.ow_tb_move_paid = true;
			dmc.sendOverwatch(c.ow_walker);
			c.ow_phase = 2;
			c.ow_wait = 0;
		} else if(c.ow_wait > 300) {
			dmc.sendOverwatch(c.ow_walker); // the walk failed: the refusal is still checked
			c.ow_phase = 2;
			c.ow_wait = 0;
		}
		break;
	case 2:
		if(c.ow_wait > 30) {
			c.ow_refused = !dms.sentryView(c.ow_walker).armed && dms.unitOwnTurn(c.ow_walker);
			c.ow_shooter_ap = dms.unitAP(c.ow_shooter);
			dmc.sendOverwatch(c.ow_shooter);
			c.ow_phase = 3;
			c.ow_wait = 0;
		}
		break;
	case 3: // armed: the unit's turn is over; the client sees it
		if(dms.sentryView(c.ow_shooter).armed && !dms.unitOwnTurn(c.ow_shooter))
			c.ow_armed = true;
		if(c.ow_armed && dmc.sentryView(c.ow_shooter).armed)
			c.ow_client_armed = true;
		if(c.ow_armed && c.ow_client_armed) {
			c.ow_phase = 4;
			c.ow_wait = 0;
		} else if(c.ow_wait > 120) {
			c.ow_phase = 0;
		}
		break;
	case 4: { // an enemy next to it: shot for free, then disarmed
		Actor *target = c.ow_target ? sworld.refEntity<Actor>(c.ow_target) : nullptr;
		if(c.ow_wait == 1 || !target || target->isDead()) {
			target = placeSentryTarget(sworld, cur, shooter);
			c.ow_target = target ? target->ref() : EntityRef();
		}
		if(target)
			target->setHitPoints(target->maxHitPoints());
		if(shooter->currentOrder() == OrderTypeId::attack) {
			c.ow_fired = true;
			c.ow_free = dms.unitAP(c.ow_shooter) >= c.ow_shooter_ap;
			c.ow_phase = 5;
			c.ow_wait = 0;
		} else if(c.ow_wait > 1500) {
			c.ow_phase = 6;
		}
		break;
	}
	case 5:
		if(c.ow_wait > 30) {
			c.ow_disarmed = !dms.sentryView(c.ow_shooter).armed;
			c.ow_phase = 6;
		}
		break;
	}
}

// mp30 (--individual): the server's turn groups every tick. Individual mode (world+0x427 = 1):
// one unit per group (0x509700), groups by key highest first (0x510a90: mean PE x AP / max AP,
// 0x50b160), the active unit is the current group's, the next group follows in the list (or
// the first after the round's end, when every unit has its full AP again: 0x50ae90), and only
// the active unit has its own turn (vfunc 0x7fc)
void observeTurnGroups(DeathMatchServer &dms, World &sworld, MatchChecks &c) {
	if(dms.turnBasedMode() != 1)
		return;
	const auto &groups = dms.turnGroups();
	int idx = dms.turnGroupIndex();
	if(idx < 0 || idx >= (int)groups.size())
		return;
	for(int g = 0; g < (int)groups.size(); g++) {
		if(groups[g].units.size() != 1)
			c.ind_not_single++;
		if(g + 1 < (int)groups.size() && groups[g].key < groups[g + 1].key)
			c.ind_unsorted++;
	}
	EntityRef active = dms.activeTurnUnit();
	if(active != groups[idx].units[0])
		c.ind_bad_active++;
	if(idx != c.ind_last_idx || active != c.ind_last_unit) {
		if(c.ind_last_idx >= 0) {
			c.ind_passes++;
			if(c.ind_last_timer < 0.1)
				c.ind_timer_passes++;
			if(idx <= c.ind_last_idx) { // the round's end: the first group again
				if(idx != 0)
					c.ind_bad_order++;
				c.ind_rounds++;
				for(const auto &g : groups)
					for(EntityRef ref : g.units)
						if(const Actor *a = sworld.refEntity<Actor>(ref); a && !a->isDead()) {
							c.ind_refill_checks++;
							// the first group's unit may already have moved this tick
							if(ref != active && dms.sentryView(ref).ap != dms.sentryView(ref).max_ap)
								c.ind_refill_bad++;
							// the key: current PE x AP / max AP (full AP: PE)
							const SoldierRPG *sheet = a->combatSheet();
							if(ref != active && sheet && std::abs(g.key - float(sheet->per)) > 0.01f)
								c.ind_bad_key++;
						}
			}
		}
		c.ind_last_idx = idx;
		c.ind_last_unit = active;
	}
	c.ind_last_timer = dms.turnTimeRemaining();
	int own = 0;
	for(const auto &g : groups)
		for(EntityRef ref : g.units)
			if(dms.unitOwnTurn(ref) && ref != active)
				own++;
	if(own > 0)
		c.ind_own_turn_bad++;
}

// mp30 (--individual): on a turn of one of bot00's soldiers, its other soldier is ordered to
// walk (refused: not its turn), the active one walks (paid from its AP), then End Turn (0x0d):
// its leftover AP become its AC (0x814) and the next group's turn starts
void driveIndividualMp(DeathMatchServer &dms, World &sworld, DeathMatchClient &dmc, World &cworld,
					   const GameClient &cur, MatchChecks &c) {
	if(dmc.turnBasedMode() == 1 && dmc.activeTurnUnit() && dmc.activeTurnUnit() == dms.activeTurnUnit())
		c.ind_client_seen = true;
	for(const auto &pc : cur.pcs)
		if(pc.entityRef() != dmc.activeTurnUnit() && dmc.unitOwnTurn(pc.entityRef()))
			c.ind_client_own_ok = false;
	if(c.ind_phase >= 4)
		return;
	auto own = livingPCs(sworld, cur);
	if(c.ind_phase == 0) {
		if(c.ind_tries > 20 || own.size() < 2 || dms.activeTurnClient() != dmc.currentClientId())
			return;
		EntityRef active = dms.activeTurnUnit();
		Actor *a = sworld.refEntity<Actor>(active);
		if(!a || !dms.unitOwnTurn(active) || dms.unitAP(active) < 4.0f)
			return;
		c.ind_tries++;
		c.ind_active = active;
		c.ind_other = own[0]->ref() == active ? own[1]->ref() : own[0]->ref();
		c.ind_active_full = dms.unitAP(active);
		c.ind_other_ap = dms.unitAP(c.ind_other);
		c.ind_other_pos = sworld.refEntity<Actor>(c.ind_other)->pos();
		c.ind_phase = 1;
		c.ind_wait = 0;
		int3 dest = int3(c.ind_other_pos) + int3(3, 0, 0) * int(world_units_per_retail_tile);
		cworld.sendOrder(new MoveOrder(dest, false), c.ind_other);
		int3 dest2 = int3(a->pos()) + int3(0, 0, 1) * int(world_units_per_retail_tile);
		cworld.sendOrder(new MoveOrder(dest2, false), c.ind_active);
		return;
	}
	Actor *active = sworld.refEntity<Actor>(c.ind_active);
	Actor *other = sworld.refEntity<Actor>(c.ind_other);
	if(!active || active->isDead() || !other || other->isDead() ||
	   (c.ind_phase < 3 && dms.activeTurnUnit() != c.ind_active)) {
		c.ind_phase = 0; // the turn passed (timer) or a soldier died: try on a later turn
		return;
	}
	c.ind_wait++;
	switch(c.ind_phase) {
	case 1:
		if(dms.unitAP(c.ind_active) < c.ind_active_full - 0.01f)
			c.ind_active_paid = true;
		if(c.ind_wait >= 30) {
			c.ind_refused = dms.unitAP(c.ind_other) == c.ind_other_ap &&
							distance(other->pos(), c.ind_other_pos) < 0.5f;
			c.ind_phase = 2;
			c.ind_wait = 0;
		}
		break;
	case 2:
		if(c.ind_wait >= 6 && (active->currentOrder() == OrderTypeId::idle || c.ind_wait >= 40)) {
			dmc.sendEndUnitTurn(c.ind_active);
			c.ind_phase = 3;
			c.ind_wait = 0;
		}
		break;
	case 3:
		if(dms.activeTurnUnit() != c.ind_active) {
			c.ind_ended = true;
			// the turn is over: no more steps are paid (0x55ba20 needs its own turn)
			c.ind_ap_left = dms.unitAP(c.ind_active);
			c.ind_ac_ok = active->bonusAC() == retailLeftoverApAC(c.ind_ap_left);
			c.ind_phase = c.ind_refused && c.ind_active_paid && c.ind_ac_ok ? 4 : 0;
		} else if(c.ind_wait > 60) {
			c.ind_phase = 0;
		}
		break;
	}
}

void driveChems(DeathMatchServer &dms, World &sworld, DeathMatchClient &dmc, World &cworld,
				const GameClient &cur, MatchChecks &c) {
	Actor *actor = c.chem_ref ? sworld.refEntity<Actor>(c.chem_ref) : nullptr;
	if(c.chem_phase > 0 && (!actor || actor->isDead() || actor->isDying())) {
		c.chem_phase = 0; // the soldier died: start again with another one
		c.chem_ref = EntityRef();
	}
	if(c.chem_phase == 0) {
		for(const auto &pc : cur.pcs)
			if(Actor *a = sworld.refEntity<Actor>(pc.entityRef()); a && !a->isDead() && !a->isDying()) {
				actor = a;
				break;
			}
		if(!actor)
			return;
		c.chem_ref = actor->ref();
		// mp29: a trap set by a soldier who died is not this one's: only the setter (the trap's
		// owner handle, 0x5d0750 +0x146) is never boggled, so another one would be boggled on
		// every try; the new soldier sets a trap of its own
		c.chem_phase = c.chem_used ? (c.book_used ? 6 : 4) : 1;
		if(c.trap_disarmed)
			c.chem_phase = c.pack_chem_used ? (c.pack_book_used ? 13 : 11) : 9;
		c.chem_wait = 0;
		c.chem_sends = 0;
	}
	auto resend = [&](int hand) {
		// every 40 ticks (the use-item AP may be short in real time), 8 tries
		if(c.chem_wait++ % 40 == 0 && c.chem_sends < 8) {
			dmc.sendUseHandItem(c.chem_ref, hand);
			c.chem_sends++;
		}
		return c.chem_sends < 8 || c.chem_wait % 40 != 0;
	};
	const SoldierRPG *live = dms.mpLiveSheet(c.chem_ref);
	const CustomSoldierDef *def = dms.soldierDef(c.chem_ref);
	if(!def)
		return;
	switch(c.chem_phase) {
	case 1: // Buffout into HAND 2
		c.chem_str0 = def->special[0];
		if(giveHand2(*actor, "buffout")) {
			c.chem_phase = 2;
			c.chem_wait = c.chem_sends = 0;
		}
		break;
	case 2: // used on the server: stage 1, ST up; the owner's sheet shows it
		if(const TimedEffect *dose = findDose(live, "buffout")) {
			c.chem_used = true;
			c.chem_str1 = live->str;
			// Stage 1 ST +2 EN +3 AG +2, clamped to the racial maxima: the live sheet is the
			// soldier sheet plus what the dose applied, and the dose raised something
			int applied = 0;
			for(auto &[name, v] : dose->mods)
				if(name == "strength" || name == "endurance" || name == "agility")
					applied += v;
			int live_sum = live->str + live->end + live->agi;
			int def_sum = def->special[0] + def->special[2] + def->special[5];
			if(!dose->applied || live_sum != def_sum + applied ||
			   (applied <= 0 && def_sum < 3 * 10))
				c.chem_hp_failures++;
			if(const auto *sheet = dmc.pcSheet(c.chem_ref);
			   sheet && sheet->effects.find("buffout") != string::npos &&
			   sheet->special_delta[0] == live->str - def->special[0])
				c.chem_replicated = true;
			if(c.chem_replicated)
				c.chem_phase = 3;
		} else if(!resend(1))
			c.chem_phase = 4; // never used: reported by the checks
		break;
	case 3: // 7 game hours: the secondary (crash) stage; 20 more: over
		dms.advanceMpEffects(7 * 3600.0);
		if(const TimedEffect *dose = findDose(dms.mpLiveSheet(c.chem_ref), "buffout");
		   dose && dose->stage == 1 && dms.mpLiveSheet(c.chem_ref)->str < c.chem_str1)
			c.chem_crash = true;
		dms.advanceMpEffects(20 * 3600.0);
		live = dms.mpLiveSheet(c.chem_ref);
		if(!findDose(live, "buffout")) {
			bool addicted = false;
			if(live)
				for(auto &e : live->timed_effects)
					addicted |= e.stage == TimedEffect::addiction_stage;
			c.chem_ended = addicted || (!live && actor->combatSheet() &&
										actor->combatSheet()->str == c.chem_str0);
		}
		c.chem_phase = 4;
		break;
	case 4: // a book: Zen and the Art of Piloting
		c.chem_skill0 = def->skills[(int)SkillId::pilot];
		if(giveHand2(*actor, "zen_and_piloting")) {
			c.chem_phase = 5;
			c.chem_wait = c.chem_sends = 0;
		}
		break;
	case 5:
		if(def->skills[(int)SkillId::pilot] > c.chem_skill0 ||
		   (c.chem_skill0 >= 100 && !hasItem(*actor, "zen_and_piloting"))) {
			c.book_used = true;
			if(const auto *sheet = dmc.pcSheet(c.chem_ref);
			   sheet && sheet->def.skills[(int)SkillId::pilot] == def->skills[(int)SkillId::pilot])
				c.book_replicated = true;
			if(c.book_replicated)
				c.chem_phase = 6;
		} else if(!resend(1))
			c.chem_phase = 6;
		break;
	case 6: // a Remote Det. Trap (no contact trigger: the setter stands on it)
		c.chem_traps0 = dms.mpTrapCount();
		if(giveHand2(*actor, "sensor_mine")) {
			c.chem_phase = 7;
			c.chem_wait = c.chem_sends = 0;
		}
		break;
	case 7:
		if(dms.mpTrapCount() > c.chem_traps0) {
			c.trap_set = true;
			c.chem_phase = 8;
			c.chem_wait = c.chem_sends = 0;
		} else if(!resend(1))
			c.chem_phase = 9;
		break;
	case 8: // the Traps skill on it (own trap: never boggled; a plain failure leaves it set)
		if(dms.mpTrapCount() <= c.chem_traps0) {
			if(hasItem(*actor, "sensor_mine")) {
				c.trap_disarmed = true; // the item came back
				c.chem_phase = 9;
			} else if(++c.chem_trap_tries < 4) {
				c.chem_phase = 6; // a critical failure set it off: another trap
			} else
				c.chem_phase = 9;
		} else if(c.chem_wait > 0) {
			c.chem_wait--; // the last try's answer
		} else if(c.chem_sends < 30 &&
				  dms.unitAP(c.chem_ref) + 0.01f >= float(ap_cost::traps())) {
			// mp29: a try only when the AP cover it (one the AP do not cover is refused without a
			// word, so a fixed number of sends at a fixed pace ran out on a low Traps skill
			// whenever the rolls went the wrong way); a plain failure leaves the trap: again
			c.chem_sends++;
			c.chem_wait = 20;
			dmc.sendSkill(c.chem_ref, c.chem_ref, (int)SkillId::traps);
		} else if(c.chem_sends >= 30) {
			c.chem_phase = 9;
		}
		break;
	case 9: // fin18: Mentats into the backpack, used from there (kClientMsgUseBackpackItem)
	case 11: { // then First Aid Book from the backpack
		const char *id = c.chem_phase == 9 ? "mentats" : "first_aid_book";
		ProtoIndex pidx = findProto(id, ProtoId::other);
		auto &inv = const_cast<ActorInventory &>(actor->inventory());
		if(!pidx.isValid() || inv.add(Item(pidx), 1) == -1) {
			c.chem_phase = 13;
			break;
		}
		actor->replicate();
		c.pack_count0 = packCount(*actor, id);
		c.pack_skill0 = def->skills[(int)SkillId::first_aid];
		c.chem_phase++;
		c.chem_wait = c.chem_sends = 0;
		break;
	}
	case 10:
	case 12: {
		bool chem = c.chem_phase == 10;
		const char *id = chem ? "mentats" : "first_aid_book";
		bool done = chem ? findDose(live, "mentats") != nullptr :
						   def->skills[(int)SkillId::first_aid] > c.pack_skill0 ||
							   (c.pack_skill0 >= 100 && packCount(*actor, id) < c.pack_count0);
		if(done) {
			(chem ? c.pack_chem_used : c.pack_book_used) = true;
			c.chem_phase = chem ? 11 : 13;
		} else if(c.chem_wait++ % 40 == 0 && c.chem_sends < 8) {
			// the client's copy of the unit: the stack index the inventory screen would use
			const Actor *ca = cworld.refEntity<Actor>(c.chem_ref);
			ProtoIndex pidx = findProto(id, ProtoId::other);
			int idx = ca && pidx.isValid() ? ca->inventory().find(Item(pidx)) : -1;
			if(idx != -1)
				dmc.sendUseBackpackItem(c.chem_ref, idx, id);
			c.chem_sends++;
		} else if(c.chem_sends >= 8 && c.chem_wait % 40 == 0)
			c.chem_phase = chem ? 11 : 13;
		break;
	}
	default:
		break;
	}
}

// ui27: a character as the retail creator makes it (0x60ba20 spins, 0x60a960 DONE): a human
// with Bruiser + Gifted, ST raised while base + traits stays below the max (base 7 = 10), the
// other points into PE; the current SPECIAL adds the traits. `kit`: the items it carries.
// `ok`: the creator's rules held, the server check passes, a tampered sheet fails it and the
// base / current SPECIAL survive a .chr file
CustomSoldierDef creatorCustomSoldier(const CustomSoldierDef &kit, int port, bool &ok) {
	CustomSoldierDef def;
	def.name = "Custom01";
	def.race = "human";
	def.actor_proto = "male";
	def.traits = {"Bruiser", "Gifted"};
	def.tag_skills = {0, 3, 8};
	int base[7] = {5, 5, 5, 5, 5, 5, 5};
	auto left = [&] {
		int sum = 0;
		for(int v : base)
			sum += v;
		return creatorSpecialPool(def.race) - sum;
	};
	for(int stat : {0, 1})
		while(creatorCanRaise(base, def.race, def.traits, stat, left()))
			base[stat]++;
	ok = base[0] == 7 && base[1] == 8 && left() == 0 &&
		 creatorSpecialInRange(base, def.race, def.traits);
	soldierSetBaseSpecial(def, base);
	ok &= def.special[0] == 10 && def.special[1] == 9 && def.special[6] == 6;
	for(int k = 0; k < CustomSoldierDef::kNumSkills; k++)
		def.skills[k] = mpSkillBaseline(def, k);
	def.items = kit.items;
	def.item_counts = kit.item_counts;
	def.item_values = kit.item_values;
	ok &= mpSpecialError(def).empty();
	CustomSoldierDef tampered = def;
	tampered.special[0]++;
	ok &= !mpSpecialError(tampered).empty();
	string chr = format("/tmp/freeft_mp_stress_%_custom.chr", port);
	CustomSoldierDef loaded;
	ok &= saveChrFile(chr, def) && loadChrFile(chr, loaded);
	std::remove(chr.c_str());
	ok &= std::equal(loaded.special, loaded.special + 7, def.special) &&
		  std::equal(loaded.base_special, loaded.base_special + 7, def.base_special);
	return loaded;
}

// Premade squad for bot `slot`: consecutive pool soldiers (retail sheets and kits)
vector<CustomSoldierDef> premadeSquad(int slot, int size) {
	const auto &pool = mpPremadePool();
	vector<CustomSoldierDef> out;
	if(pool.empty())
		return out;
	for(int i = 0; i < size; i++) {
		// Skip animals: their kits are empty and FreeFT has no dog / brahmin MP classes
		for(int tries = 0; tries < (int)pool.size(); tries++) {
			const auto &def = pool[(slot * size + i + tries) % pool.size()];
			if(def.race == "human" || def.race == "ghoul" || def.race == "mutant") {
				out.push_back(def);
				break;
			}
		}
	}
	return out;
}

// A lethal hit on one PC whose client has another living PC (so the match goes on)
bool forceOneDeath(DeathMatchServer &dms, World &world) {
	for(const auto &cid : dms.clientIds()) {
		const GameClient *client = dms.client(cid);
		if(!client)
			continue;
		vector<Actor *> alive;
		for(const auto &pc : client->pcs)
			if(Actor *actor = world.refEntity<Actor>(pc.entityRef()))
				if(!actor->isDead() && !actor->isDying())
					alive.push_back(actor);
		if(alive.size() < 2)
			continue;
		Actor *victim = alive.back();
		victim->onImpact(DamageType::bullet, float(victim->hitPoints() + 10000),
						 float3(0.0f, 0.0f, 0.0f), EntityRef());
		return victim->isDead() || victim->isDying() || victim->hitPoints() <= 0;
	}
	return false;
}

void checkServer(DeathMatchServer &dms, World &world, MatchChecks &checks) {
	for(const auto &cid : dms.clientIds())
		if(const GameClient *client = dms.client(cid))
			for(const auto &pc : client->pcs) {
				int b = dms.bandages(pc.entityRef());
				checks.max_bandages = max(checks.max_bandages, b);
				int &last = checks.last_bandages[pc.entityRef()];
				if(b < last && b >= 0)
					checks.bandages_decayed = true; // natural healing (or Doctor)
				last = b;
				if(b > 3)
					checks.max_bandages = 99; // First Aid refuses at 3
			}
	for(int n = 0; n < world.entityCount(); n++) {
		const Actor *actor = world.refEntity<Actor>(n);
		if(!actor || actor->clientId() < 0 || actor->isDead() || actor->isDying())
			continue;
		const CustomSoldierDef *def = dms.soldierDef(actor->ref());
		if(!def)
			continue;
		checks.sheet_checks++;
		const auto *xp = dms.mpXpState(actor->ref());
		if(checks.sheet_sent && def->name == checks.sheet_def.name) {
			checks.sheet_seen++;
			const auto &want = checks.sheet_def;
			if(def->xp != want.xp || def->hp_bonus != want.hp_bonus || !xp ||
			   def->skills[0] != want.skills[0] || def->skills[15] != want.skills[15] ||
			   def->skills[17] != want.skills[17] || def->portrait != want.portrait ||
			   xp->level != checks.sheet_level || (xp->gained == 0 && (xp->skill_points != want.skill_points ||
			   xp->perk_points != want.perk_points)))
				checks.sheet_wrong++;
		}
		if(checks.custom_sent && def->name == checks.custom_def.name) {
			checks.custom_seen++;
			const auto &want = checks.custom_def;
			if(!std::equal(def->special, def->special + 7, want.special) ||
			   !std::equal(def->base_special, def->base_special + 7, want.base_special) ||
			   actor->maxHitPoints() < soldierMaxHitPoints(want))
				checks.custom_wrong++;
		}
		int level_hp = xp ? xp->level_hp : 0; // Allow XP level-ups of this game
		if(actor->maxHitPoints() !=
		   soldierMaxHitPoints(*def) + level_hp + dms.mpEffectMaxHPDelta(actor->ref())) {
			checks.sheet_failures++;
		}
		if(xp && xp->has_game_def && checks.spent_sheets.insert(actor->ref()).second)
			checks.levelups_applied++;
		if(xp) {
			checks.max_xp_gained = max(checks.max_xp_gained, xp->gained);
			checks.max_level_hp = max(checks.max_level_hp, xp->level_hp);
		}
		if(!def->items.empty() && !checks.kits_verified.count(actor->ref())) {
			checks.kits_verified.insert(actor->ref());
			checks.kit_checks++;
			auto kit = mpSoldierInventory(*def, actor->proto().id);
			const auto &inv = actor->inventory();
			const string &want = kit.weapon().proto().id;
			if(!kit.weapon().isDummy() && inv.weapon().proto().id != want &&
			   inv.secondaryWeapon().proto().id != want)
				checks.kit_failures++;
		}
	}
	for(const auto &cid : dms.clientIds()) {
		const GameClient *client = dms.client(cid);
		if(!client)
			continue;
		for(int i = 0; i < (int)client->pcs.size(); i++) {
			auto key = std::make_pair(cid, i);
			EntityRef ref = client->pcs[i].entityRef();
			const Actor *actor = world.refEntity<Actor>(ref);
			bool dead = !actor || actor->isDead() || actor->isDying();
			auto prev = checks.pc_refs.find(key);
			if(prev != checks.pc_refs.end() && checks.pc_was_dead[key] && actor && !dead &&
			   prev->second != ref)
				checks.respawns++;
			if(actor && dead && !checks.pc_was_dead[key])
				checks.deaths++;
			if(ref)
				checks.pc_refs[key] = ref;
			if(actor)
				checks.pc_was_dead[key] = dead;
		}
	}
	int sneaking = 0;
	for(int n = 0; n < world.entityCount(); n++) {
		const Actor *actor = world.refEntity<Actor>(n);
		if(!actor || actor->clientId() < 0)
			continue;
		bool &was = checks.was_sneaking[actor->ref()];
		if(was && !actor->mpSneaking() && !actor->isDead())
			checks.sneak_reveals++; // detected (or toggled off: bots only toggle on)
		was = actor->mpSneaking();
		sneaking += was ? 1 : 0;
	}
	checks.max_sneaking = max(checks.max_sneaking, sneaking);
	if(dms.isMatchOver() && checks.winner.empty())
		checks.winner = dms.winnerText();
	if(dms.winnerText() == "Attackers Win!")
		checks.goal_thrown = true;
}

// --hosted, server side: nobody spawns in the lobby; after Start Game the mission is the
// host's pick and the carried squads spawn; the late joiner waits during game 1 and plays in
// game 2 (the host sets a 10 s game time limit, so game 1 ends and the lobby returns)
void checkHosted(DeathMatchServer &dms, World &world, net::Server &server,
				 const StressOptions &opts, MatchChecks &checks) {
	checks.reloads_seen = server.levelReloads();
	if(server.levelReloads() > 0 && !checks.started) {
		checks.started = true;
		if(world.mapName() != opts.setup_map)
			checks.wrong_map = true;
	}
	if(dms.isLobby() && checks.started)
		checks.lobby_returned = true;
	MpStartGate gate = dms.startGate();
	if(!gate.started && !dms.isLobby())
		checks.gate_holds++;
	for(const auto &cid : dms.clientIds()) {
		const GameClient *client = dms.client(cid);
		if(!client)
			continue;
		bool living = false;
		for(const auto &pc : client->pcs)
			if(const Actor *a = world.refEntity<Actor>(pc.entityRef()); a && !a->isDead())
				living = true;
		if(dms.isLobby() && living && !dms.isMatchOver())
			checks.lobby_spawn_failures++;
		if(!gate.released && dms.isClientHeld(cid) && living)
			checks.gate_failures++;
		bool late = client->nick_name == stdFormat("bot%02d", opts.clients - 1);
		if(late) {
			if(dms.isClientWaiting(cid))
				checks.late_waiting = true;
			if(living && !dms.isLobby() && server.levelReloads() == 1)
				checks.late_spawn_failure = true;
			if(living && server.levelReloads() >= 2)
				checks.late_played = true;
		} else if(living && checks.started) {
			checks.carried_squads.insert(cid);
		}
	}
}

// --hosted, client side: bot00 sets the mission and starts each game once the others are
// Ready; the others toggle Ready once per lobby
void driveHosted(int bot, DeathMatchClient &dmc, const StressOptions &opts, size_t num_bots,
				 MatchChecks &checks) {
	if(!dmc.hasJoined() || !dmc.isLobby())
		return;
	int own = dmc.currentClientId();
	int round = checks.reloads_seen;
	if(bot != 0) {
		if(!dmc.isClientReady(own) && !dmc.isClientWaiting(own) &&
		   !checks.ready_sent.count({round, bot})) {
			dmc.sendChatMessage("/ready");
			checks.ready_sent.insert({round, bot});
		}
		return;
	}
	if(!checks.setup_sent) {
		MpGameSetup setup = dmc.gameSetup();
		setup.map_name = opts.setup_map;
		setup.time_limit = 10.0f;
		dmc.sendGameSetup(setup);
		checks.setup_sent = true;
		return;
	}
	if(checks.start_sent.count(round) || dmc.gameSetup().map_name != opts.setup_map)
		return;
	int ready = 0, others = 0;
	for(const auto &st : dmc.stats())
		if(st.client_id != own) {
			others++;
			ready += dmc.isClientReady(st.client_id) ? 1 : 0;
		}
	// Game 1: all but the host and the late joiner; game 2: everyone
	int expected = round == 0 ? (int)num_bots - (num_bots > 2 ? 2 : 1) : others;
	if(ready >= expected && others > 0) {
		dmc.sendChatMessage("/start");
		checks.start_sent.insert(round);
	}
}

// --skills: a sneaking enemy is invisible to the client's soldiers (Actor::canSee)
void checkSneakVision(const DeathMatchClient &dmc, World &world, MatchChecks &checks) {
	const GameClient *cur = dmc.currentClient();
	if(!cur)
		return;
	for(int n = 0; n < world.entityCount(); n++) {
		Actor *enemy = world.refEntity<Actor>(n);
		if(!enemy || !enemy->mpSneaking() || enemy->isDead())
			continue;
		for(const auto &pc : cur->pcs) {
			Actor *own = world.refEntity<Actor>(pc.entityRef());
			if(!own || own->isDead() || !mpEnemies(world, *own, *enemy))
				continue;
			checks.sneak_vision_checks++;
			if(own->canSee(enemy->ref(), true))
				checks.sneak_vision_failures++;
		}
	}
}

// Line of sight: the client may only share the sight of its own squad (Squad) or team (Team)
void checkVision(const DeathMatchClient &dmc, World &world, MatchChecks &checks) {
	vector<EntityRef> refs;
	int los = dmc.serverOptions().line_of_sight;
	bool limited = dmc.visionRefs(refs);
	const GameClient *cur = dmc.currentClient();
	if(!cur || cur->pcs.empty())
		return;
	checks.los_checks++;
	if(los == 2) {
		if(limited)
			checks.los_failures++;
		return;
	}
	if(!limited)
		return; // observer with a free camera
	int my_id = dmc.currentClientId();
	int my_team = dmc.clientTeam(my_id);
	for(auto ref : refs) {
		const Actor *actor = world.refEntity<Actor>(ref);
		if(!actor)
			continue;
		bool own = actor->clientId() == my_id;
		bool ally = dmc.isTeamMode() && dmc.clientTeam(actor->clientId()) == my_team;
		if(!(own || (los == 1 && ally)))
			checks.los_failures++;
	}
}

// Bot order for one PC: attackers head for the Assault goal, everyone else for the nearest enemy
Order *fightOrder(World &world, const DeathMatchClient &dmc, const Actor &actor,
				  vector<float3> &goals) {
	int my_id = dmc.currentClientId();
	bool team_mode = dmc.isTeamMode();
	int my_team = dmc.clientTeam(my_id);
	if(!goals.empty() && team_mode && my_team == 1)
		return new MoveOrder(int3(goals.front()), true);

	const Actor *best = nullptr;
	float best_dist = 0.0f;
	for(int n = 0; n < world.entityCount(); n++) {
		const Actor *other = world.refEntity<Actor>(n);
		if(!other || other == &actor || other->clientId() < 0 || other->isDead() ||
		   other->isDying() || other->clientId() == my_id)
			continue;
		if(team_mode && dmc.clientTeam(other->clientId()) == my_team)
			continue;
		float dist = distance(other->pos(), actor.pos());
		if(!best || dist < best_dist) {
			best = other;
			best_dist = dist;
		}
	}
	if(!best)
		return nullptr;
	if(best_dist > 25.0f)
		return new MoveOrder(int3(best->pos()), true);
	return new AttackOrder(actor.validateAttackMode(none), best->ref());
}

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
		cfg.m_game_mode_name = opts.mode;
		if(opts.squads) {
			cfg.m_squad_size = opts.squad_size;
			// premade pool only (retail default); --medic buys a First Aid Kit, which needs the
			// store and so Custom Characters on (retail5 R5.6: no equipment step otherwise)
			cfg.m_options.custom_chars = opts.medic || opts.review_sheet;
			cfg.m_options.squad_select_time = 0;
		}
		if(opts.los >= 0)
			cfg.m_options.line_of_sight = opts.los;
		if(opts.skills)
			cfg.m_options.allow_xp = true;
		if(opts.respawn) {
			cfg.m_options.respawning = true;
			cfg.m_options.respawn_delay = 1;
		}
		cfg.m_local_admin = opts.hosted;
		cfg.m_turn_based = opts.turn_based;
		if(opts.turn_time > 0) {
			cfg.m_options.turn_time_limit = opts.turn_time;
		}
		cfg.m_password = opts.password;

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
	int orders_fight = 0;
	int squads_submitted = 0;
	// Bots that submitted a squad (a churned bot resubmits after reconnecting, so this is the
	// count the player_list Ready check compares with, not squads_submitted)
	std::set<int> submitted_bots;
	MatchChecks checks;

	using Clock = std::chrono::steady_clock;

	// --password: one extra client joins with a wrong password and must be refused
	std::unique_ptr<net::Client> pw_probe;
	string pw_probe_result = "not run";
	if(!opts.password.empty()) {
		pw_probe = std::make_unique<net::Client>(0);
		pw_probe->connect(target_addr, "PwProbe", opts.password + "x");
		pw_probe_result = "no answer";
	}

	for(int tick = 0; tick < opts.ticks; tick++) {
		if(pw_probe && tick > 0) {
			pw_probe->beginFrame();
			pw_probe->finishFrame();
			if(pw_probe->mode() == net::Client::Mode::refused) {
				pw_probe_result = pw_probe->refuseReason() == net::RefuseReason::wrong_password ?
									  "refused (wrong password)" :
									  format("refused (%)", net::describe(pw_probe->refuseReason()));
				pw_probe.reset();
			} else if(pw_probe->mode() == net::Client::Mode::waiting_for_world_update ||
					  pw_probe->mode() == net::Client::Mode::playing) {
				pw_probe_result = "ACCEPTED";
				pw_probe.reset();
			}
		}
		if(self_hosted) {
			auto t0 = Clock::now();
			server->beginFrame();
			server_world = server->world(); // replaced by a mission reload (--hosted)
			server_world->simulate(dt);
			checks.server_blood = max(checks.server_blood, server_world->bloodFx().eventCount());
			server->finishFrame();
			auto t1 = Clock::now();
			server_tick_ms.push_back(
				std::chrono::duration<double, std::milli>(t1 - t0).count());
			if(opts.squads)
				if(auto *dms = dynamic_cast<DeathMatchServer *>(server_world->gameMode())) {
					checkServer(*dms, *server_world, checks);
					observeTurnGroups(*dms, *server_world, checks); // mp30
					// Whether the bots' random fire kills anyone is chaotic, so with --respawn
					// --verify a death is forced half way when none happened yet: one PC of a
					// squad that has another living member gets a lethal hit through the
					// normal damage path (Actor::onImpact). The respawn itself (server death
					// handling, delay, new actor) is still what the check requires.
					if(opts.respawn && opts.verify && checks.deaths == 0 &&
					   checks.forced_death_tick < 0 && tick >= opts.ticks / 2 &&
					   tick < opts.ticks - 180)
						if(forceOneDeath(*dms, *server_world))
							checks.forced_death_tick = tick;
					if(opts.hosted)
						checkHosted(*dms, *server_world, *server, opts, checks);
				}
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
				} else if(opts.hosted && i == opts.clients - 1 && opts.clients > 2 &&
						  !checks.started) {
					continue; // the late joiner connects during the game
				} else if(slot.pending_connect && handshaking < max_concurrent_handshakes) {
					slot.client = std::make_unique<net::Client>(0);
					slot.client->connect(target_addr, slot.nick, opts.password);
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
					checks.client_blood =
						max(checks.client_blood, slot.world->bloodFx().eventCount());

					if(auto *gm = dynamic_cast<GameModeClient *>(slot.world->gameMode())) {
						const GameClient *cur = gm->currentClient();
						auto *dmc = dynamic_cast<DeathMatchClient *>(gm);
						if(opts.squads && dmc) {
							if(opts.hosted)
								driveHosted(i, *dmc, opts, slots.size(), checks);
							if(opts.desync && i == 1 && dmc->hasJoined())
								dmc->reportOutOfSync();
							if(opts.skills && cur && i % 2 == 0 && tick % 60 == (i * 7) % 60)
								for(const auto &pc : cur->pcs)
									if(const Actor *a = slot.world->refEntity<Actor>(pc.entityRef());
									   a && !a->isDead() && !a->mpSneaking()) {
										dmc->sendSkill(a->ref(), a->ref(), 8); // Skilldex Sneak
										checks.sneak_requests++;
										break;
									}
							if(opts.skills && tick % 10 == 0)
								checkSneakVision(*dmc, *slot.world, checks);
							// rare and late: steal AP must not starve the fight (respawn checks)
							if(opts.skills && cur && tick >= opts.ticks * 4 / 5 &&
							   tick % 150 == (i * 37) % 150)
								driveStealAndLevelUp(*dmc, *slot.world, *cur, slot.steal_caught,
													 checks);
							if(opts.chems && i == 0 && cur && server_world && tick >= 240)
								if(auto *dms = dynamic_cast<DeathMatchServer *>(
									   server_world->gameMode()))
									driveChems(*dms, *server_world, *dmc, *slot.world, *cur,
											   checks);
							if(opts.chems && i == 0 && cur && server_world && tick >= 300)
								driveArmour(*server_world, *slot.world, *cur, checks.chem_ref,
											checks);
							if(opts.commanded && i == 0 && cur && server_world && tick >= 240)
								if(auto *dms = dynamic_cast<DeathMatchServer *>(
									   server_world->gameMode()))
									driveCommanded(*dms, *server_world, *slot.world, *cur, checks);
							if(opts.sentry_mp && i == 0 && cur && server_world && tick >= 240)
								if(auto *dms = dynamic_cast<DeathMatchServer *>(
									   server_world->gameMode()))
									driveSentryMp(*dms, *server_world, *dmc, *slot.world, *cur,
												  checks);
							if(opts.overwatch_mp && i == 0 && cur && server_world && tick >= 240)
								if(auto *dms = dynamic_cast<DeathMatchServer *>(
									   server_world->gameMode()))
									driveOverwatchMp(*dms, *server_world, *dmc, *slot.world, *cur,
													 checks);
							if(opts.turn_based == 1 && i == 0 && cur && server_world && tick >= 240)
								if(auto *dms = dynamic_cast<DeathMatchServer *>(
									   server_world->gameMode()))
									driveIndividualMp(*dms, *server_world, *dmc, *slot.world, *cur,
													  checks);
							if(opts.medic && cur && i % 2 == 1 && tick % 40 == i % 40)
								for(const auto &pc : cur->pcs)
									// the server's HP: the client sees the proto's max HP
									if(auto *a = server_world ?
													 server_world->refEntity<Actor>(pc.entityRef()) :
													 nullptr;
									   a && !a->isDead() && a->hitPoints() < a->maxHitPoints()) {
										dmc->sendMedicalSkill(a->ref(), a->ref(), 6);
										checks.medic_requests++;
										break;
									}
							if(!slot.squad_sent && dmc->hasJoined() && cur && cur->pcs.empty()) {
								int team = dmc->isTeamMode() ? i % max(2, dmc->teamCount()) : 0;
								auto squad = premadeSquad(i, opts.squad_size);
								if(opts.medic && i % 2 == 1) // medics hold a First Aid Kit in HAND 2
									for(auto &def : squad) {
										auto hands = mpSoldierHands(def);
										def.items.push_back("entities/items/Enhancers/firstAidKit.ent");
										def.explicit_hands = true;
										def.hands[0] = hands[0];
										def.hands[1] = (int)def.items.size() - 1;
									}
								if(opts.review_sheet && i == 0 && !squad.empty()) {
									// Edit Char.: Level + three times, the points into the
									// first skill but one step, a perk if one is due. fin23: a
									// .chr skill of 199 % goes past FreeFT's old 200 cap
									squad[0].skills[0] = max(squad[0].skills[0], 199);
									MpCharSheet sheet(squad[0]);
									for(int l = 0; l < 3; l++)
										sheet.levelUp();
									while(sheet.raiseSkill(0))
										;
									checks.sheet_top_skill = sheet.def().skills[0];
									sheet.lowerSkill(0);
									{ // and stops at retail's 300 (0x60a490)
										CustomSoldierDef top = squad[0];
										top.skills[0] = 296;
										MpCharSheet top_sheet(top);
										for(int l = 0; l < 3; l++)
											top_sheet.levelUp();
										while(top_sheet.raiseSkill(0))
											;
										checks.sheet_cap_skill = top_sheet.def().skills[0];
									}
									if(auto perks = sheet.eligiblePerks(); !perks.empty())
										sheet.choosePerk(perks[0]);
									// ui24: Barter (one of the 3 skills MP sheets lacked) gets
									// the leftover points
									checks.sheet_barter0 = sheet.def().skills[15];
									while(sheet.raiseSkill(15))
										;
									squad[0] = sheet.def();
									// ui25: the plate shows locale name_<Display Name>
									checks.sheet_plate = soldierSheetName(squad[0]);
									checks.sheet_display_name = squad[0].display_name;
									squad[0].name = "Sheet00";
									// ... and a creator portrait (0x45b650) other than the
									// premade's; the sheet goes through a .chr file and back
									auto ports = retailPortraitList(squad[0].race, squad[0].actor_proto == "female");
									if(ports.size() > 1)
										squad[0].portrait = ports[1];
									string chr = format("/tmp/freeft_mp_stress_%_sheet.chr", opts.port);
									CustomSoldierDef loaded;
									checks.sheet_chr_ok = saveChrFile(chr, squad[0]) && loadChrFile(chr, loaded);
									std::remove(chr.c_str());
									for(int k = 0; k < CustomSoldierDef::kNumSkills; k++)
										checks.sheet_chr_ok &= loaded.skills[k] == squad[0].skills[k];
									checks.sheet_chr_ok &= loaded.portrait == squad[0].portrait &&
														   !loaded.portrait.empty();
									// ui25: tags are in .chr files (retail attribute 62)
									checks.sheet_tags_ok = !squad[0].tag_skills.empty() &&
														   loaded.tag_skills == squad[0].tag_skills;
									checks.sheet_chr_ok &= checks.sheet_tags_ok;
									squad[0] = loaded;
									checks.sheet_def = squad[0];
									checks.sheet_level = sheet.level();
									checks.sheet_sent = true;
								}
								if(opts.review_sheet && i == 1 && !squad.empty()) {
									squad[0] = creatorCustomSoldier(squad[0], opts.port, checks.custom_ok);
									checks.custom_def = squad[0];
									checks.custom_sent = true;
								}
								if(dmc->submitSquad(squad, team) > 0) {
									slot.squad_sent = true;
									slot.pc_added = true;
									squads_submitted++;
									submitted_bots.insert(i);
								}
							}
							if(dmc->isConnecting())
								checks.connecting_seen.insert(i);
							else if(checks.connecting_seen.count(i) && dmc->startGate().started &&
									dmc->connectStatus(dmc->currentClientId()) == "Ready")
								checks.connect_closed.insert(i);
							for(auto &say : dmc->drainSayEvents()) {
								if(say.text != "mp15 say")
									continue;
								if(slot.world->refEntity<Actor>(say.speaker))
									checks.say_receivers.insert(i);
								else
									checks.say_wrong++;
							}
							if(self_hosted && i == 0 && cur && tick % 150 == 75)
								for(const auto &pc : cur->pcs)
									if(const Actor *a = slot.world->refEntity<Actor>(pc.entityRef());
									   a && !a->isDead()) {
										dmc->sendSay(pc.entityRef(), "mp15 say");
										checks.says_sent++;
										break;
									}
							if(self_hosted && tick % 10 == 0) {
								checkVision(*dmc, *slot.world, checks);
								int seen = 0;
								for(const auto &line : dmc->chatLog())
									seen += line.find("out of sync") != string::npos && line.rfind("You", 0) != 0;
								checks.out_of_sync = max(checks.out_of_sync, seen);
								if(server_world &&
								   string(slot.world->mapName()) == server_world->mapName() &&
								   slot.world->levelChecksum() == server_world->levelChecksum())
									checks.level_checks++;
								if(dmc->connectStatus(dmc->currentClientId()) == "Ready")
									checks.ready_status.insert(i);
							}
							if(cur && tick % 30 == i % 30) {
								vector<float3> goals;
								for(int n = 0; n < slot.world->entityCount(); n++)
									if(auto *trig = slot.world->refEntity<Trigger>(n);
									   trig && trig->classId() == TriggerClassId::switch_zone &&
									   trig->tag() == "GoalSwitch")
										goals.push_back(trig->boundingBox().center());
								for(const auto &pc : cur->pcs) {
									const Actor *actor =
										slot.world->refEntity<Actor>(pc.entityRef());
									if(!actor || actor->isDead())
										continue;
									if(opts.medic && i % 2 == 1)
										break; // --medic: odd bots keep their AP for First Aid
									if(opts.chems && i == 0)
										break; // --chems: bot00 keeps its AP for the items
									if(opts.commanded && (i == 0 || pc.entityRef() == checks.cmd_target))
										continue; // --commanded: the shooter and the target are held
									if((opts.sentry_mp || opts.overwatch_mp) &&
									   (i == 0 || pc.entityRef() == checks.sn_target ||
										pc.entityRef() == checks.ow_target))
										continue; // mp29: bot00's soldiers and the target are held
									if(Order *order = fightOrder(*slot.world, *dmc, *actor, goals))
										if(slot.world->sendOrder(order, pc.entityRef())) {
											total_orders++;
											orders_fight++;
										}
								}
							}
						} else if(!slot.pc_added && cur && cur->pcs.empty()) {
							Character ch(slot.nick, "mp_hm01", "male");
							if(gm->addPC(PlayableCharacter(ch, male_class_id)))
								slot.pc_added = true;
						}

						if(!opts.squads && cur && !cur->pcs.empty()) {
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
				slot.squad_sent = false;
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
	vector<string> check_failures;
	if(!opts.password.empty() && pw_probe_result != "refused (wrong password)")
		passed = false; // the wrong-password probe was let in (or got no answer)
	if(opts.squads && opts.verify && self_hosted) {
		if(squads_submitted == 0)
			check_failures.push_back("no squad was submitted");
		if(checks.sheet_checks == 0 || checks.sheet_failures > 0)
			check_failures.push_back("soldier sheets (max HP) not applied");
		if(checks.kit_checks == 0 || checks.kit_failures > 0)
			check_failures.push_back("retail kits not in inventories");
		if(checks.los_checks == 0 || checks.los_failures > 0)
			check_failures.push_back("line of sight shares enemy vision");
		int waiting_bots = opts.hosted && opts.clients > 2 ? 1 : 0; // the late joiner
		if((int)checks.ready_status.size() < (int)submitted_bots.size() - waiting_bots)
			check_failures.push_back("player_list status never reached Ready");
		if(checks.server_blood > 0 && checks.client_blood == 0)
			check_failures.push_back("blood events were not sent to the clients");
		if(opts.respawn && checks.respawns == 0)
			check_failures.push_back("nobody respawned");
		if(opts.expect_goal && !checks.goal_thrown)
			check_failures.push_back("attackers did not throw the goal switch");
		// With --desync bot01 is reported exactly once (0x632c90 flag), else never
		if(checks.out_of_sync != (opts.desync ? 1 : 0))
			check_failures.push_back(format("out of sync reported % times", checks.out_of_sync));
		if(self_hosted && checks.level_checks == 0)
			check_failures.push_back("map checksums never matched");
		if(opts.medic) {
			if(checks.max_bandages == 0)
				check_failures.push_back("First Aid never bandaged anyone");
			if(checks.max_bandages > 3)
				check_failures.push_back("bandage counter went above 3");
			if(!checks.bandages_decayed)
				check_failures.push_back("natural healing never took bandages off");
		}
		if(opts.skills) {
			if(checks.sneak_requests == 0 || checks.max_sneaking == 0)
				check_failures.push_back("nobody entered Sneak");
			if(checks.sneak_vision_failures > 0)
				check_failures.push_back("a sneaking enemy was visible before detection");
			if(checks.deaths > 0 && checks.max_xp_gained == 0)
				check_failures.push_back("kills gave no XP with Allow XP on");
			if(checks.levelup_requests > 0 && checks.levelups_applied == 0)
				check_failures.push_back("level-up spending never reached the server sheet");
		}
		if(opts.review_sheet && (checks.sheet_seen == 0 || checks.sheet_wrong > 0))
			check_failures.push_back("the review sheet's level-ups did not reach the server");
		// fin23: the sheet raises a skill past 200 and stops at retail's 300 (0x60a490, 0x4639e0)
		if(opts.review_sheet && (checks.sheet_def.skills[0] <= 200 || checks.sheet_cap_skill < 299 ||
								 checks.sheet_cap_skill > 300))
			check_failures.push_back("the review sheet's skill cap is not retail's 300");
		// ui24: the 18 skills (Barter raised) and the portrait survive the sheet, a .chr file
		// and the server
		if(opts.review_sheet && (!checks.custom_ok || checks.custom_seen == 0 || checks.custom_wrong > 0))
			check_failures.push_back("the creator-made character's trait SPECIAL did not reach the server");
		if(opts.review_sheet && (!checks.sheet_chr_ok || checks.sheet_def.portrait.empty() ||
								 checks.sheet_def.skills[15] <= checks.sheet_barter0))
			check_failures.push_back("the review sheet's Barter / portrait did not round trip");
		// ui25: a premade's name plate is its locale name (Stein, not MP_HM04) and its tags
		// survive the .chr file
		if(opts.review_sheet) {
			string want = locale::get(("name_" + checks.sheet_display_name).c_str(),
									  checks.sheet_display_name.c_str());
			if(checks.sheet_display_name.empty() || checks.sheet_plate != want ||
			   (locale::loadedCount() > 0 && checks.sheet_plate == checks.sheet_display_name))
				check_failures.push_back("the review sheet's name plate is not the locale name");
			if(!checks.sheet_tags_ok)
				check_failures.push_back("the premade's tags did not survive the .chr file");
		}
		if(opts.chems) {
			if(!checks.chem_used || checks.chem_hp_failures > 0)
				check_failures.push_back("Buffout from a hand did not raise ST on the server");
			if(!checks.chem_replicated)
				check_failures.push_back("the owner's sheet did not show the running chem");
			if(!checks.chem_crash || !checks.chem_ended)
				check_failures.push_back("Buffout stages did not run / end over game time");
			if(!checks.book_used || !checks.book_replicated)
				check_failures.push_back("the book did not raise Pilot on the game sheet");
			if(!checks.trap_set || !checks.trap_disarmed)
				check_failures.push_back("the set trap was not disarmed with the Traps skill");
			if(!checks.pack_chem_used || !checks.pack_book_used)
				check_failures.push_back("a chem / book from the backpack was not used");
			// fin27: armour on / off mid-walk: changed at once, the walk goes on, the client
			// sees the armoured sprite
			if(!checks.armour_on_walk || !checks.armour_off_walk || !checks.armour_replicated ||
			   checks.armour_failures > 0)
				check_failures.push_back("armour put on / taken off mid-walk stopped the walk");
		}
		// fin28: the commanded target in MP CTB
		if(opts.commanded && (!checks.cmd_set || !checks.cmd_refired || !checks.cmd_cleared))
			check_failures.push_back("the attack command's commanded target was not kept / shot / "
									 "cleared on the server");
		// mp29: the SentryAI modes in MP CTB; overwatch in MP TB
		if(opts.sentry_mp && (checks.sn_off_fired || !checks.sn_fired || !checks.sn_server_mode ||
							  !checks.sn_client_mode || !checks.sn_back_off))
			check_failures.push_back("the MP sentry modes (Off / Aggressive, client -> server -> "
									 "client) did not work");
		if(opts.overwatch_mp && (!checks.ow_tb_move_paid || !checks.ow_refused || !checks.ow_armed ||
								 !checks.ow_client_armed || !checks.ow_fired || !checks.ow_free ||
								 !checks.ow_disarmed))
			check_failures.push_back("MP turn-based overwatch (AP test, arm, free shot, disarm) "
									 "did not work");
		// mp30: MP Individual turn-based mode
		if(opts.turn_based == 1 && opts.squads &&
		   (checks.ind_not_single || checks.ind_unsorted || checks.ind_bad_order ||
			checks.ind_bad_active || checks.ind_own_turn_bad || checks.ind_refill_bad ||
			checks.ind_bad_key || checks.ind_passes < 4 || checks.ind_rounds < 1 ||
			checks.ind_refill_checks == 0 || !checks.ind_refused || !checks.ind_active_paid ||
			!checks.ind_ended || !checks.ind_ac_ok || !checks.ind_client_seen ||
			!checks.ind_client_own_ok || (opts.turn_time > 0 && checks.ind_timer_passes == 0)))
			check_failures.push_back("MP Individual turn-based mode (group order, active unit, "
									 "End Turn, AP refill) did not work");
		if(checks.says_sent > 0 && (checks.say_receivers.size() < 2 || checks.say_wrong > 0))
			check_failures.push_back("a Say: did not reach the other players' views");
		if(opts.hosted) {
			if(checks.lobby_spawn_failures > 0)
				check_failures.push_back("squads spawned in the lobby");
			if(!checks.started || checks.wrong_map)
				check_failures.push_back("Start Game did not load the host's mission");
			if((int)checks.carried_squads.size() < opts.clients - 2)
				check_failures.push_back("squads were not carried over the reload");
			if(opts.clients > 2 && (!checks.late_waiting || checks.late_spawn_failure))
				check_failures.push_back("late joiner did not wait in game_setup");
			if(checks.connect_closed.empty())
				check_failures.push_back("no CONNECTING list closed on the start message");
			if(!checks.lobby_returned || checks.reloads_seen < 2)
				check_failures.push_back("no second game after the lobby");
			if(opts.clients > 2 && !checks.late_played)
				check_failures.push_back("late joiner did not play the second game");
			if(checks.gate_holds == 0)
				check_failures.push_back("the all-squads gate never held a game");
			if(checks.gate_failures > 0)
				check_failures.push_back("a held squad spawned before every squad was in");
		}
		passed = passed && check_failures.empty();
	}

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
	if(!opts.password.empty())
		printf("Wrong password:     %s\n", pw_probe_result.c_str());
	if(opts.squads) {
		printf("Squads submitted:   %d (fight orders=%d)\n", squads_submitted, orders_fight);
		printf("Soldier sheets:     %d checks, %d failures; kits: %d checks, %d failures\n",
			   checks.sheet_checks, checks.sheet_failures, checks.kit_checks, checks.kit_failures);
		printf("Line of sight:      %d checks, %d failures\n", checks.los_checks,
			   checks.los_failures);
		printf("Deaths / respawns:  %d / %d\n", checks.deaths, checks.respawns);
		if(checks.forced_death_tick >= 0)
			printf("Forced death:       tick %d (the bots killed nobody before it)\n",
				   checks.forced_death_tick);
		printf("Blood events:       server %d, best client %d\n", checks.server_blood,
			   checks.client_blood);
		printf("Status 'Ready':     %d bots\n", (int)checks.ready_status.size());
		printf("Say:                %d sent, %d bots showed it\n", checks.says_sent,
			   (int)checks.say_receivers.size());
		printf("CONNECTING:         %d bots saw it, %d saw it close\n",
			   (int)checks.connecting_seen.size(), (int)checks.connect_closed.size());
		if(opts.hosted)
			printf("Squads gate:        %d held ticks, %d early spawns\n", checks.gate_holds,
				   checks.gate_failures);
		if(opts.medic)
			printf("First Aid:          %d requests, max bandages %d, decayed %d\n",
				   checks.medic_requests, checks.max_bandages, (int)checks.bandages_decayed);
		if(opts.skills)
			printf("Sneak / XP:         %d requests, max sneaking %d, reveals %d, vision %d "
				   "checks %d failures; max XP gained %d, max level HP %d\n",
				   checks.sneak_requests, checks.max_sneaking, checks.sneak_reveals,
				   checks.sneak_vision_checks, checks.sneak_vision_failures, checks.max_xp_gained,
				   checks.max_level_hp);
		if(opts.skills)
			printf("Steal / level-up:   %d steal moves, %d caught; %d level-up requests, %d "
				   "sheets spent\n",
				   checks.steal_requests, checks.steals_caught, checks.levelup_requests,
				   checks.levelups_applied);
		if(opts.review_sheet)
			printf("Review sheet:       level %d, XP %d, level HP %d, %d skill / %d perk points, "
				   "top skill %d%% (sent %d%%), from 296%%: %d%%; Barter %d%% -> %d%%, portrait %s, "
				   "plate '%s' (%s), tags %s, .chr round trip %s; %d server checks, %d wrong\n",
				   checks.sheet_level, checks.sheet_def.xp, checks.sheet_def.hp_bonus,
				   checks.sheet_def.skill_points, checks.sheet_def.perk_points,
				   checks.sheet_top_skill, checks.sheet_def.skills[0], checks.sheet_cap_skill,
				   checks.sheet_barter0, checks.sheet_def.skills[15],
				   checks.sheet_def.portrait.c_str(), checks.sheet_plate.c_str(),
				   checks.sheet_display_name.c_str(), checks.sheet_tags_ok ? "kept" : "LOST",
				   checks.sheet_chr_ok ? "ok" : "FAILED",
				   checks.sheet_seen, checks.sheet_wrong);
		if(opts.review_sheet)
			printf("Creator custom:     %s base ST %d PE %d -> current ST %d PE %d LK %d, rules / .chr %s; "
				   "%d server checks, %d wrong\n",
				   checks.custom_def.name.c_str(), checks.custom_def.base_special[0],
				   checks.custom_def.base_special[1], checks.custom_def.special[0],
				   checks.custom_def.special[1], checks.custom_def.special[6],
				   checks.custom_ok ? "ok" : "FAILED", checks.custom_seen, checks.custom_wrong);
		if(opts.chems)
			printf("Chems / book / trap: buffout used=%d replicated=%d crash=%d ended=%d; "
				   "book used=%d replicated=%d; trap set=%d disarmed=%d\n",
				   (int)checks.chem_used, (int)checks.chem_replicated, (int)checks.chem_crash,
				   (int)checks.chem_ended, (int)checks.book_used, (int)checks.book_replicated,
				   (int)checks.trap_set, (int)checks.trap_disarmed);
		if(opts.chems)
			printf("Backpack use:       mentats used=%d; book used=%d\n",
				   (int)checks.pack_chem_used, (int)checks.pack_book_used);
		if(opts.commanded)
			printf("Commanded target:   set=%d refired=%d (attacks %d) cleared=%d tries=%d\n",
				   (int)checks.cmd_set, (int)checks.cmd_refired, checks.cmd_attacks,
				   (int)checks.cmd_cleared, checks.cmd_tries);
		if(opts.sentry_mp)
			printf("Sentry MP:          off_fired=%d server_mode=%d client_mode=%d fired=%d "
				   "back_off=%d tries=%d\n",
				   (int)checks.sn_off_fired, (int)checks.sn_server_mode, (int)checks.sn_client_mode,
				   (int)checks.sn_fired, (int)checks.sn_back_off, checks.sn_tries);
		if(opts.overwatch_mp)
			printf("Overwatch MP TB:    move_paid=%d refused=%d armed=%d client=%d fired=%d "
				   "free=%d disarmed=%d tries=%d\n",
				   (int)checks.ow_tb_move_paid, (int)checks.ow_refused, (int)checks.ow_armed,
				   (int)checks.ow_client_armed, (int)checks.ow_fired, (int)checks.ow_free,
				   (int)checks.ow_disarmed, checks.ow_tries);
		if(opts.turn_based == 1)
			printf("Individual TB:      passes=%d rounds=%d timer=%d not_single=%d unsorted=%d "
				   "bad_order=%d bad_active=%d own_bad=%d refill=%d/%d bad_key=%d refused=%d "
				   "paid=%d ended=%d ac=%d client=%d client_own=%d tries=%d\n",
				   checks.ind_passes, checks.ind_rounds, checks.ind_timer_passes,
				   checks.ind_not_single, checks.ind_unsorted, checks.ind_bad_order,
				   checks.ind_bad_active, checks.ind_own_turn_bad, checks.ind_refill_bad,
				   checks.ind_refill_checks, checks.ind_bad_key, (int)checks.ind_refused,
				   (int)checks.ind_active_paid, (int)checks.ind_ended, (int)checks.ind_ac_ok,
				   (int)checks.ind_client_seen, (int)checks.ind_client_own_ok, checks.ind_tries);
		if(opts.chems)
			printf("Armour mid-walk:    on=%d off=%d client=%d failures=%d tries=%d hit=%d\n",
				   (int)checks.armour_on_walk, (int)checks.armour_off_walk,
				   (int)checks.armour_replicated, checks.armour_failures, checks.armour_tries,
				   checks.armour_disturbed);
		printf("Out of sync:        %d reports, %d map checksum matches\n", checks.out_of_sync,
			   checks.level_checks);
		if(opts.hosted)
			printf("Hosted game:        reloads=%d carried=%d late_waiting=%d late_played=%d "
				   "lobby_returned=%d lobby_spawns=%d\n",
				   checks.reloads_seen, (int)checks.carried_squads.size(),
				   (int)checks.late_waiting, (int)checks.late_played,
				   (int)checks.lobby_returned, checks.lobby_spawn_failures);
		printf("Match result:       %s%s\n", checks.winner.empty() ? "(running)" : checks.winner.c_str(),
			   checks.goal_thrown ? " [goal switch thrown]" : "");
		for(const auto &fail : check_failures)
			printf("CHECK FAILED:       %s\n", fail.c_str());
	}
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
