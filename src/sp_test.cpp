// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "audio/device.h"
#include "base.h"
#include "game/actor.h"
#include "game/breakable.h"
#include "game/all_orders.h"
#include "game/base.h"
#include "game/character.h"
#include "game/retail_media.h"
#include "game/trigger_vm.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "navi_map.h"
#include "res_manager.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

using namespace game;

namespace {

namespace fs = std::filesystem;

string toLowerExt(const fs::path &p) {
	string ext = p.extension().string();
	for(char &c : ext)
		c = (char)std::tolower((unsigned char)c);
	return ext;
}

vector<string> discoverMaps(const fs::path &maps_dir) {
	vector<string> maps;
	std::error_code ec;
	if(!fs::exists(maps_dir, ec) || !fs::is_directory(maps_dir, ec))
		return maps;

	for(const auto &entry : fs::recursive_directory_iterator(maps_dir, ec)) {
		if(ec)
			break;
		if(!entry.is_regular_file(ec))
			continue;
		string ext = toLowerExt(entry.path());
		if(ext == ".mod" || (ext == ".xml" && !entry.path().filename().string().ends_with(".sp.xml"))) {
			fs::path rel = fs::relative(entry.path(), maps_dir, ec);
			if(!ec)
				maps.push_back(rel.generic_string());
		}
	}

	std::sort(maps.begin(), maps.end());
	return maps;
}

bool pickReachableTarget(const NaviMap &navi, const int3 &actor_pos, int3 &out_target) {
	int best_quad = -1;
	float best_score = -1.0f;

	for(int q = 0; q < navi.quadCount(); q++) {
		const auto &quad = navi[q];
		if(quad.is_disabled || quad.rect.width() < 2 || quad.rect.height() < 2)
			continue;
		int2 center = quad.rect.center();
		int3 candidate(center.x, (int)quad.min_height, center.y);
		float dist = distance(float3(actor_pos), float3(candidate));
		if(dist < 4.0f)
			continue;
		if(!navi.isReachable(actor_pos, candidate))
			continue;

		// Prefer a reachable target at a moderate distance (around 12-40 units)
		float score = 1.0f / (1.0f + std::fabs(dist - 20.0f));
		if(score > best_score) {
			best_score = score;
			best_quad = q;
			out_target = candidate;
		}
	}

	return best_quad != -1;
}

struct MapResult {
	string map_name;
	bool passed = false;
	double load_ms = 0.0;
	double sim_ms = 0.0;
	int entity_count = 0;
	int navi_quads = 0;
	string note;
};

// --tb N: Turn Based option (0 Off, 1 Individual, 2 Squad); reports combat/TB transitions.
int g_tb_option = -1;
string g_encounter_force; // --force: retail random force injected into missionY maps

MapResult testMap(const string &map_name, int total_ticks) {
	MapResult res;
	res.map_name = map_name;
	if(!g_encounter_force.empty())
		SinglePlayerMode::campaignState().pending_encounter_force = g_encounter_force;

	constexpr double dt = 1.0 / 60.0;

	try {
		auto t_load_start = std::chrono::steady_clock::now();
		World world(map_name, World::Mode::single_player);
		world.assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		auto t_load_end = std::chrono::steady_clock::now();
		res.load_ms =
			std::chrono::duration<double, std::milli>(t_load_end - t_load_start).count();

		GameMode *mode = world.gameMode();
		if(!mode) {
			res.note = "gameMode() is null";
			return res;
		}

		const PlayableCharacter *pc = mode->pc(PCIndex(0, 0));
		if(!pc) {
			res.note = "player PC (0,0) not found";
			return res;
		}

		EntityRef actor_ref = pc->entityRef();
		Actor *actor = actor_ref ? world.refEntity<Actor>(actor_ref) : nullptr;
		if(!actor) {
			res.note = "player Actor not spawned";
			return res;
		}
		if(actor->isDead() || actor->isDying() || actor->hitPoints() <= 0) {
			res.note = "player Actor not alive at spawn";
			return res;
		}

		res.entity_count = world.entityCount();
		const NaviMap *navi = world.naviMap(actor_ref);
		res.navi_quads = navi ? navi->quadCount() : 0;

		auto t_sim_start = std::chrono::steady_clock::now();
		int ticks_done = 0;

		auto *sp_mode = dynamic_cast<SinglePlayerMode *>(mode);
		if(sp_mode && g_tb_option >= 0)
			sp_mode->setTurnBasedOptions(g_tb_option, false);
		bool saw_combat = false, saw_tb = false, saw_enemy_turn = false, back_to_ctb = false;

		auto stepTicks = [&](int count) {
			int n = std::min(count, std::max(0, total_ticks - ticks_done));
			for(int i = 0; i < n; i++) {
				world.simulate(dt);
				ticks_done++;
				if(sp_mode && g_tb_option >= 0) {
					bool tb = sp_mode->combatMode() == CombatMode::turn_based ||
							  sp_mode->combatMode() == CombatMode::itb;
					saw_combat |= sp_mode->inCombat();
					saw_enemy_turn |= sp_mode->isEnemyTurn();
					if(saw_tb && !tb)
						back_to_ctb = true;
					saw_tb |= tb;
					// Auto-end player turns so enemy turns get exercised.
					if(tb && sp_mode->isTurnBasedPlayerTurn() && ticks_done % 30 == 0)
						sp_mode->endTurn();
				}
			}
		};

		// 1. Exercise stance changes (crouch -> stand)
		world.sendOrder(new ChangeStanceOrder(Stance::crouch), actor_ref);
		stepTicks(8);

		world.sendOrder(new ChangeStanceOrder(Stance::stand), actor_ref);
		stepTicks(8);

		// 2. Pick a reachable walkable target from NaviMap and issue MoveOrder
		actor = world.refEntity<Actor>(actor_ref);
		navi = actor ? world.naviMap(actor_ref) : nullptr;
		int3 move_target(0, 0, 0);
		bool has_move_target = false;
		if(actor && navi) {
			has_move_target = pickReachableTarget(*navi, (int3)actor->pos(), move_target);
			if(has_move_target)
				world.sendOrder(new MoveOrder(move_target, true), actor_ref);
		}
		stepTicks(14);

		// 3. Equip a ranged weapon (and ammo if needed), then issue a ranged AttackOrder
		actor = world.refEntity<Actor>(actor_ref);
		if(actor && !actor->isDead() && !actor->isDying()) {
			const auto &inv = actor->inventory();
			if(!inv.weapon().hasRangedAttack()) {
				for(int i = 0; i < inv.size(); i++) {
					if(inv[i].item.type() == ItemType::weapon) {
						Weapon w(inv[i].item);
						if(w.hasRangedAttack() && actor->canEquipItem(w)) {
							world.sendOrder(new EquipItemOrder(w), actor_ref);
							break;
						}
					}
				}
			}

			actor = world.refEntity<Actor>(actor_ref);
			if(actor && actor->inventory().weapon().needAmmo() &&
			   actor->inventory().ammo().count == 0) {
				int ammo_idx = actor->inventory().findAmmo(actor->inventory().weapon());
				if(ammo_idx != -1) {
					world.sendOrder(new EquipItemOrder(actor->inventory()[ammo_idx].item),
									actor_ref);
					stepTicks(10);
				}
			}

			actor = world.refEntity<Actor>(actor_ref);
			if(actor && !actor->isDead() && !actor->isDying()) {
				float3 attack_pos = has_move_target ?
										float3(move_target) + float3(0.0f, 4.0f, 0.0f) :
										actor->pos() + float3(20.0f, 4.0f, 0.0f);
				world.sendOrder(new AttackOrder(AttackMode::single, attack_pos), actor_ref);
			}
		}

		// 4. Simulate any remaining ticks
		stepTicks(total_ticks - ticks_done);

		auto t_sim_end = std::chrono::steady_clock::now();
		res.sim_ms = std::chrono::duration<double, std::milli>(t_sim_end - t_sim_start).count();

		res.entity_count = world.entityCount();
		if(!world.refEntity<Actor>(actor_ref)) {
			res.note = "player Actor disappeared during simulation";
			return res;
		}

		res.passed = true;
		res.note = has_move_target ? "ok" : "ok (no distant navi target)";
		if(sp_mode && g_tb_option >= 0)
			res.note += format(" combat:% tb:% enemy_turn:% back_to_ctb:%", saw_combat, saw_tb,
							   saw_enemy_turn, back_to_ctb);
		if(!g_encounter_force.empty()) {
			int units = 0;
			for(int n = 0; n < world.entityCount(); n++)
				if(const Actor *a = world.refEntity<Actor>(n))
					if(!a->isDead() && !mode->isValidIndex(mode->findPC(a->ref())))
						units++;
			res.note += " force:" + std::to_string(units);
		}

		// Scripted "Play Bink Movie" requests must resolve to a movie file (catalogue §6.13)
		if(auto *sp = dynamic_cast<SinglePlayerMode *>(world.gameMode())) {
			string movie = sp->triggerVM().consumePendingMovie();
			if(!movie.empty()) {
				// Reported, not failed: tut2a-c.bik need a re-run of `convert` to be present
				for(const auto &name : retail_media::splitMoviePlaylist(movie)) {
					bool found = !retail_media::findMovieFile(
										  string(ResManager::instance().dataPath()), name)
									  .empty();
					res.note += string(found ? " [movie " : " [MISSING movie ") + name + "]";
				}
			}
		}
	} catch(const std::exception &ex) {
		res.note = string("exception: ") + ex.what();
	} catch(...) {
		res.note = "unknown exception";
	}

	return res;
}

// --items <map>: retail item behaviour check (catalogue §2): timed chem stages, books, natural
// attack progression, multi-mode melee weapons, data-driven traps. Returns failure count.
int testRetailItems(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const char *what) {
		printf("  %-60s %s\n", what, ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	World world(map_name, World::Mode::single_player);
	world.assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	auto *sp = dynamic_cast<SinglePlayerMode *>(world.gameMode());
	const PlayableCharacter *pc = sp ? sp->pc(PCIndex(0, 0)) : nullptr;
	Actor *actor = pc ? world.refEntity<Actor>(pc->entityRef()) : nullptr;
	if(!actor) {
		printf("  no player actor\n");
		return 1;
	}
	EntityRef ref = actor->ref();
	SoldierRPG &rpg = *sp->soldierRPGForEntity(ref);
	auto give = [&](const char *id, ProtoId type) {
		ProtoIndex idx = findProto(id, type);
		if(idx.isValid())
			actor->giveItem(Item(idx), 1);
		return idx.isValid() ? Item(idx) : Item();
	};
	auto step = [&](int n) {
		for(int i = 0; i < n; i++)
			world.simulate(1.0 / 60.0);
		actor = world.refEntity<Actor>(ref);
	};
	step(2);

	// Buffout: 1° STR +2 END +3 AGI +2 for 6 game hours
	int str = rpg.str, end = rpg.end, agi = rpg.agi;
	bool handled = false;
	Item buffout = give("buffout", ProtoId::other);
	bool used = sp->useRetailItem(actor, buffout, handled);
	check(used && handled, "Buffout used through retail data");
	// The dose (the overdose counter is a separate entry, added first: BOS.exe 0x5c39a6)
	auto buffoutDose = [&]() -> const TimedEffect * {
		for(auto &e : rpg.timed_effects)
			if(e.isDose() && e.item == "buffout")
				return &e;
		return nullptr;
	};
	check(buffoutDose() && buffoutDose()->stage == 0 &&
			  buffoutDose()->remaining > 6 * 3600.0 - 1.0,
		  "Buffout stage 1 runs for 6 game hours");
	check(rpg.str >= str && rpg.end >= end && rpg.agi >= agi &&
			  (rpg.str + rpg.end + rpg.agi) > (str + end + agi),
		  "Buffout raises STR / END / AGI");
	step(30);
	check(!rpg.timed_effects.empty(), "effect still active after 0.5 s of game time");

	// Stage transition over game time (world-map hours): Buffout 2° STR -2 END -1 AGI -2
	{
		auto &camp = SinglePlayerMode::campaignState();
		camp.squad_roster.clear();
		for(auto &[name, srpg] : camp.soldiers)
			if(&srpg == &rpg)
				camp.squad_roster.push_back(name);
		printf("  (soldier: %s, effects %d)\n",
			   camp.squad_roster.empty() ? "?" : camp.squad_roster[0].c_str(),
			   (int)rpg.timed_effects.size());
	}
	sp->advanceSquadGameTime(7 * 3600.0);
	check(buffoutDose() && buffoutDose()->stage == 1 && rpg.str <= str &&
			  rpg.agi <= agi,
		  "Buffout secondary (crash) stage after 7 game hours");
	sp->advanceSquadGameTime(20 * 3600.0);
	bool dose_left = false;
	for(auto &e : rpg.timed_effects)
		dose_left |= e.isDose();
	check(!dose_left && rpg.str == str && rpg.end == end && rpg.agi == agi,
		  "Buffout ends after 24 game hours, stats restored");

	// Book: Zen and the Art of Piloting raises Pilot
	int pilot = rpg.skills[(int)SkillId::pilot];
	Item book = give("zen_and_piloting", ProtoId::other);
	sp->useRetailItem(actor, book, handled);
	check(handled && rpg.skills[(int)SkillId::pilot] > pilot, "Pilot book raises Pilot skill");

	// Natural attacks: unarmed progression proto chosen for the soldier
	check(actor->punchWeapon() && Str(actor->punchWeapon()->id).startsWith("_punch_v"),
		  "punch weapon from retail punch_table progression");
	check(actor->kickWeapon() && Str(actor->kickWeapon()->id).startsWith("_kick_v"),
		  "kick weapon from retail kick_table progression");

	// Knife: retail swing (default) + thrust (alternate, dmg x1.3, Melee AP 4)
	ProtoIndex knife_idx = findProto("knife", ProtoId::weapon);
	if(knife_idx.isValid()) {
		auto &knife = static_cast<const WeaponProto &>(getProto(knife_idx));
		auto alt = knife.alternateMeleeMode();
		check(alt && knife.findMode(*alt) && knife.findMode(*alt)->name == "thrust" &&
				  knife.apCost(*alt) == 4,
			  "knife has retail thrust mode (4 AP) besides swing");
		actor->giveItem(Item(knife_idx), 1);
		world.sendOrder(new EquipItemOrder(Item(knife_idx)), ref);
		step(20);
		auto mode = actor->validateAttackMode(none);
		check(mode && knife.findMode(*mode) && knife.findMode(*mode)->name == "swing",
			  "knife default attack is retail Mode[0] swing");
		check(actor->proto().attackAnimId(*alt, Stance::stand, WeaponClass::knife) != -1,
			  "thrust plays the knife's melee animation");
	}

	// Trap: T13 mine placed with retail data
	size_t mines = sp->placedMines().size();
	rpg.ap = max(rpg.ap, 10.0f);
	Item mine = give("mine_frag", ProtoId::other);
	sp->useRetailItem(actor, mine, handled);
	check(sp->placedMines().size() == mines + 1 && sp->placedMines().back().proto_id == "mine_frag" &&
			  fabs(sp->placedMines().back().radius - 20.0f) < 0.01f,
		  "T13 mine placed with retail radius (5 tiles)");
	rpg.ap = max(rpg.ap, 10.0f); // Set Trap costs 4 AP when the map is in turn-based combat
	Item dyn = give("dynamite_charge", ProtoId::other);
	sp->useRetailItem(actor, dyn, handled);
	check(sp->placedMines().size() == mines + 2 && sp->placedMines().back().timed,
		  "Dynamite set as a timer mine");
	check(sp->placedMines().back().skill_roll != 0 || rpg.skills[(int)SkillId::traps] == 25,
		  "set trap keeps the retail Traps roll margin (Skill Roll)");

	// Remote Det. Trap + Detonator (retail Trigger Mine / TrapTrigger)
	rpg.ap = max(rpg.ap, 10.0f);
	Item remote = give("sensor_mine", ProtoId::other);
	sp->useRetailItem(actor, remote, handled);
	check(sp->placedMines().size() == mines + 3 && !sp->placedMines().back().timed,
		  "Remote Det. Trap set, waiting for the detonator");
	Item det = give("detonator", ProtoId::other);
	sp->useRetailItem(actor, det, handled);
	check(handled && sp->placedMines().back().timed && sp->placedMines().back().armed,
		  "Detonator sets off the remote charge");

	// Disarming the squad's own trap (retail disarm roll; own side: no Skill Roll, never boggled)
	rpg.skills[(int)SkillId::traps] = 150;
	size_t before = sp->placedMines().size();
	sp->disarmNearbyTrap();
	check(sp->placedMines().size() == before - 1, "own trap disarmed with the Traps skill");

	// NPC humanoids: retail punch/kick progression from their converted Attributes
	step(10);
	int npc_total = 0, npc_prog = 0;
	for(int n = 0; n < world.entityCount(); n++) {
		const Actor *npc = world.refEntity<Actor>(n);
		if(!npc || npc->isDead() || npc->retailUnarmed().empty() || npc == actor)
			continue;
		auto &base = npc->proto().actor->punch_weapon;
		if(!base.isValid() || base->id != "_punch_light")
			continue;
		npc_total++;
		npc_prog += Str(npc->punchWeapon()->id).startsWith("_punch_v");
	}
	printf("  (NPC humanoids with retail Attributes: %d, on the progression: %d)\n", npc_total,
		   npc_prog);
	check(npc_total == 0 || npc_prog == npc_total, "NPC humanoids use the retail punch progression");
	return failures;
}

// Retail team actions (catalogue §5g.2): Set Team Alignment Matrix / Change Team / Change Player
// re-sign friendly and hostile team actors; the changes survive a save (world delta) reload.
int testRetailTeams(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-70s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto makeWorld = [&]() {
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		return world;
	};
	auto world = makeWorld();
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	const auto &factions = world->factions();
	if(!sp || !factions.isValid()) {
		printf("  map has no retail team table\n");
		return 1;
	}
	auto teamFactions = [](World &w, int team) {
		vector<int> out;
		for(int n = 0; n < w.entityCount(); n++)
			if(auto *e = w.refEntity<ThinkingEntity>(n); e && !e->isDead() && e->retailTeam() == team)
				out.push_back(e->factionId());
		return out;
	};
	auto allOf = [](const vector<int> &v, auto pred) {
		return !v.empty() && std::all_of(v.begin(), v.end(), pred);
	};

	// retail_lab FINDINGS §22 (mission01): the Brotherhood sentries and a raider 8 tiles away
	// ignore each other (Sentries (B) <-> Raiders (R) alignment 0 both ways)
	if(auto sentries = factions.findTeam("Sentries (B)"), raiders = factions.findTeam("Raiders (R)");
	   sentries && raiders) {
		vector<int> sf = teamFactions(*world, *sentries), rf = teamFactions(*world, *raiders);
		bool any_hostile = false;
		for(int a : sf)
			for(int b : rf)
				any_hostile |= world->factionsHostile(a, b) || world->factionsHostile(b, a);
		check(!sf.empty() && !rf.empty() && !any_hostile,
			  format("Sentries (%) and Raiders (%) ignore each other", sf.size(), rf.size()));
		check(allOf(rf, [&](int f) { return world->factionsHostile(f, 0); }),
			  "Raiders are hostile to the squad");
	}

	// Pick a friendly (faction 0) team and a hostile team present on the map
	Maybe<int> friendly, hostile;
	for(int t = 0; t < factions.teamCount(); t++) {
		if(t == factions.squadTeam())
			continue;
		auto facs = teamFactions(*world, t);
		if(!friendly && allOf(facs, [](int f) { return f == 0; }))
			friendly = t;
		if(!hostile && allOf(facs, [](int f) { return f > 0; }))
			hostile = t;
	}
	check(bool(friendly), "map has a friendly team with retail team ids");
	check(bool(hostile), "map has a hostile team");
	if(!friendly || !hostile)
		return failures;
	string fname = factions.teamName(*friendly), hname = factions.teamName(*hostile);
	string squad_name = factions.teamName(factions.squadTeam());

	TriggerOp align;
	align.name = "Set Team Alignment Matrix";
	align.p1 = fname;
	align.p2 = squad_name;
	align.v = -4;
	sp->triggerVM().runAction(align, *world, *sp);
	check(allOf(teamFactions(*world, *friendly), [](int f) { return f > 0; }),
		  "Set Team Alignment Matrix " + fname + " -> " + squad_name + " -4: team turns hostile");
	bool has_brain = false;
	for(int n = 0; n < world->entityCount(); n++)
		if(auto *a = world->refEntity<Actor>(n); a && a->retailTeam() == *friendly && !a->isDead())
			has_brain |= a->AI() != nullptr;
	check(has_brain, "re-aligned actors get an AI brain");

	// Change Team: a hostile player's units join the (now hostile) team and back
	int hostile_player = -1;
	for(int n = 0; n < world->entityCount(); n++)
		if(auto *a = world->refEntity<Actor>(n); a && !a->isDead() && a->retailTeam() == *hostile)
			hostile_player = a->retailPlayer();
	TriggerOp change;
	change.name = "Change Team";
	change.p1 = format("player_%", hostile_player);
	change.p2 = squad_name;
	sp->triggerVM().runAction(change, *world, *sp);
	int moved = 0, moved_friendly = 0;
	for(int n = 0; n < world->entityCount(); n++)
		if(auto *a = world->refEntity<Actor>(n);
		   a && !a->isDead() && a->retailPlayer() == hostile_player) {
			moved++;
			moved_friendly += a->factionId() == 0 && a->retailTeam() == factions.squadTeam();
		}
	check(moved > 0 && moved == moved_friendly,
		  format("Change Team player_% -> %: % units join the squad's side", hostile_player,
				 squad_name, moved));

	// Save / reload: the world is rebuilt from the map, the trigger state re-applies the changes
	string state = sp->triggerVM().serializeState();
	check(state.find("TO:") != string::npos, "team actions are saved with the trigger state");
	auto world2 = makeWorld();
	auto *sp2 = dynamic_cast<SinglePlayerMode *>(world2->gameMode());
	check(allOf(teamFactions(*world2, *friendly), [](int f) { return f == 0; }),
		  "fresh world: team is friendly again");
	sp2->triggerVM().deserializeState(state);
	sp2->triggerVM().reapplyTeamChanges(*world2);
	check(allOf(teamFactions(*world2, *friendly), [](int f) { return f > 0; }),
		  "reloaded state: alignment change re-applied");
	int moved2 = 0;
	for(int n = 0; n < world2->entityCount(); n++)
		if(auto *a = world2->refEntity<Actor>(n);
		   a && !a->isDead() && a->retailPlayer() == hostile_player && a->factionId() == 0)
			moved2++;
	check(moved2 == moved, "reloaded state: Change Team re-applied");
	check(sp2->triggerVM().serializeState().find("TO:") != string::npos,
		  "re-applied changes stay in the trigger state");

	// Change Player to player 1 (mission19 Elders, Z01/Z03 Pipboy): the unit becomes a
	// controllable squad member; given back to its player it leaves the squad.
	auto pickUnit = [&](World &w) -> Actor * {
		for(int n = 0; n < w.entityCount(); n++) {
			auto *a = w.refEntity<Actor>(n);
			if(!a || a->isDead() || a->tag().empty() || a->retailPlayer() <= 1 ||
			   a->retailPlayer() == hostile_player)
				continue;
			int same = 0;
			for(int m = 0; m < w.entityCount(); m++)
				if(auto *b = w.refEntity<Actor>(m); b && b->tag() == a->tag())
					same++;
			if(same == 1)
				return a;
		}
		return nullptr;
	};
	Actor *unit = pickUnit(*world2);
	check(unit != nullptr, "map has a uniquely tagged unit of another player");
	if(!unit)
		return failures;
	string unit_tag = unit->tag();
	int unit_player = unit->retailPlayer(), pcs_before = sp2->pcCount();
	TriggerOp give;
	give.name = "Change Player";
	give.p1 = unit_tag;
	give.p2 = "player_1";
	sp2->triggerVM().runAction(give, *world2, *sp2);
	check(sp2->pcCount() == pcs_before + 1 && sp2->isMissionPC(unit->ref()) &&
			  unit->factionId() == 0 && unit->clientId() == 0 && !unit->AI(),
		  "Change Player " + unit_tag + " -> player_1: controllable squad member");
	TriggerOp back = give;
	back.p2 = format("player_%", unit_player);
	sp2->triggerVM().runAction(back, *world2, *sp2);
	check(sp2->pcCount() == pcs_before && !sp2->isMissionPC(unit->ref()) &&
			  unit->retailPlayer() == unit_player,
		  "Change Player " + unit_tag + " -> " + back.p2 + ": leaves the squad");
	sp2->triggerVM().runAction(give, *world2, *sp2);
	string state2 = sp2->triggerVM().serializeState();
	auto world3 = makeWorld();
	auto *sp3 = dynamic_cast<SinglePlayerMode *>(world3->gameMode());
	int pcs3 = sp3->pcCount();
	sp3->triggerVM().deserializeState(state2);
	sp3->triggerVM().reapplyTeamChanges(*world3, sp3);
	check(sp3->pcCount() == pcs3 + 1, "reloaded state: the unit is a squad member again");
	return failures;
}

// Retail Breakable / StateBreakable scenery (catalogue §5a): converted entities, damage, death
// explosion, trigger conditions (Quantity - Unit, Object Script State) and Kill Entity.
int testRetailBreakables(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-70s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	vector<Breakable *> all;
	int dummy = 0;
	for(int n = 0; n < world->entityCount(); n++)
		if(auto *b = world->refEntity<Breakable>(n)) {
			all.push_back(b);
			dummy += &b->sprite() == &Sprite::getDummy();
		}
	check(!all.empty(), format("map has % retail breakables", all.size()));
	check(dummy == 0, format("every breakable has its retail sprite (% missing)", dummy));
	if(all.empty() || !sp)
		return failures + 1;
	auto tick = [&](int n) {
		for(int i = 0; i < n; i++) {
			world->simulate(1.0 / 60.0);
			sp->tick(1.0 / 60.0);
		}
	};

	// Stream round trip (MP replication / saves)
	{
		auto mem = memorySaver();
		all[0]->save(mem);
		auto loader = memoryLoader(mem.data());
		Breakable copy(loader);
		check(copy.hitPoints() == all[0]->hitPoints() && copy.tag() == all[0]->tag() &&
				  copy.params().max_damage == all[0]->params().max_damage,
			  "breakable survives a stream round trip");
	}

	// StateBreakable: using it switches it off; Object Script State follows
	for(auto *b : all) {
		if(!b->isStateBreakable() || b->tag().empty())
			continue;
		TriggerOp cond;
		cond.name = "Object Script State";
		cond.p1 = b->tag();
		cond.v = 0;
		cond.cmp_op = "==";
		bool before = sp->triggerVM().runCondition(cond, *world, *sp);
		b->interact(nullptr);
		bool after = sp->triggerVM().runCondition(cond, *world, *sp);
		check(!before && after && b->scriptState() == 0,
			  "StateBreakable " + b->tag() + ": Use turns it off (Object Script State 0)");
		b->interact(nullptr);
		break;
	}

	// Kill Entity + Quantity - Unit Deaths
	for(auto *b : all) {
		if(b->tag().empty() || b->isDead())
			continue;
		int same = 0;
		for(auto *o : all)
			same += o->tag() == b->tag();
		if(same != 1)
			continue;
		TriggerOp deaths;
		deaths.name = "Quantity - Unit";
		deaths.p1 = b->tag();
		deaths.p2 = "Deaths:>";
		deaths.cmp_op = ">";
		deaths.v = 0;
		bool before = sp->triggerVM().runCondition(deaths, *world, *sp);
		TriggerOp kill;
		kill.name = "Kill Entity";
		kill.p1 = b->tag();
		kill.p2 = "Explode";
		sp->triggerVM().runAction(kill, *world, *sp);
		bool after = sp->triggerVM().runCondition(deaths, *world, *sp);
		check(!before && after && b->isDead(),
			  "Kill Entity " + b->tag() + ": Quantity - Unit Deaths > 0");
		tick(10); // its death explosion
		break;
	}

	// Damage: (d - DT) * (1 - DR); an exploding breakable hurts a unit within Damage Radius
	for(auto *b : all) {
		const auto &p = b->params();
		if(b->isDead() || p.max_damage <= 0 || p.damage_radius <= 0.0f || p.dr[0] >= 100)
			continue;
		const PlayableCharacter *pc = sp->pcAt(0);
		Actor *victim = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
		if(!victim)
			break;
		float3 c = b->boundingBox().center();
		victim->setPos(float3(c.x + b->bboxSize().x * 0.5f + 1.0f, b->pos().y, c.z));
		victim->fixPosition();
		tick(30);
		if(b->isDead())
			continue;
		int hp_before = victim->hitPoints();
		int expected = Breakable::applyArmour(1.0f + p.dt[0], p.dt[0], p.dr[0]);
		int bhp = b->hitPoints();
		b->onImpact(DamageType::bullet, 1.0f + p.dt[0], float3(), EntityRef());
		check(b->hitPoints() == bhp - expected, format("bullet damage % after DT % / DR % pct",
													   1 + p.dt[0], p.dt[0], p.dr[0]));
		b->onImpact(DamageType::bullet, 10000.0f, float3(), EntityRef());
		check(b->isDead(), "breakable destroyed by damage");
		tick(4);
		check(victim->hitPoints() < hp_before,
			  format("death explosion (% - % dmg, radius %) hurts a unit next to it (% -> % HP)",
					 p.min_damage, p.max_damage, p.damage_radius, hp_before,
					 victim->hitPoints()));
		break;
	}

	// Save / reload: destroyed and switched-off breakables are restored from the trigger state
	tick(2);
	int dead = 0;
	for(auto *b : all)
		dead += b->isDead();
	string state = sp->triggerVM().serializeState();
	auto world2 = make_shared<World>(map_name, World::Mode::single_player);
	world2->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	auto *sp2 = dynamic_cast<SinglePlayerMode *>(world2->gameMode());
	sp2->triggerVM().deserializeState(state);
	sp2->triggerVM().reapplyTeamChanges(*world2, sp2);
	int dead2 = 0;
	for(int n = 0; n < world2->entityCount(); n++)
		if(auto *b = world2->refEntity<Breakable>(n))
			dead2 += b->isDead();
	check(dead > 0 && dead2 == dead,
		  format("reloaded state: % destroyed breakables stay destroyed (% restored)", dead, dead2));
	return failures;
}

void printUsage(const char *prog) {
	printf("Usage: %s [options]\n"
		   "Options:\n"
		   "  --list           Print all discovered maps under data/maps/ and exit 0\n"
		   "  --map <name>     Test only the specified map (relative to data/maps/)\n"
		   "  --all            Test all discovered maps (default if --map not given)\n"
		   "  --ticks <N>      Simulation ticks per map at 1/60s (default: 60)\n"
		   "  --max-maps <N>   Optional cap on number of maps tested\n"
		   "  --force <name>   Inject a retail random force (campaign.txt) into missionY maps\n"
		   "  --teams <map>    Retail team action checks (alignment / Change Team / save)\n"
		   "  --breakables <map> Retail breakable scenery checks (damage / explosion / triggers)\n"
		   "  --help, -h       Show this help message\n",
		   prog);
}

}

int main(int argc, char **argv) {
	bool list_only = false;
	bool test_all = false;
	string single_map;
	int ticks = 60;
	int max_maps = -1;

	for(int a = 1; a < argc; a++) {
		if(strcmp(argv[a], "--list") == 0) {
			list_only = true;
		} else if(strcmp(argv[a], "--all") == 0) {
			test_all = true;
		} else if(strcmp(argv[a], "--map") == 0) {
			if(a + 1 >= argc) {
				fprintf(stderr, "Error: --map requires an argument\n");
				return 1;
			}
			single_map = argv[++a];
		} else if(strcmp(argv[a], "--ticks") == 0) {
			if(a + 1 >= argc) {
				fprintf(stderr, "Error: --ticks requires an argument\n");
				return 1;
			}
			ticks = atoi(argv[++a]);
			if(ticks < 1) {
				fprintf(stderr, "Error: --ticks must be >= 1\n");
				return 1;
			}
		} else if(strcmp(argv[a], "--max-maps") == 0) {
			if(a + 1 >= argc) {
				fprintf(stderr, "Error: --max-maps requires an argument\n");
				return 1;
			}
			max_maps = atoi(argv[++a]);
			if(max_maps < 1) {
				fprintf(stderr, "Error: --max-maps must be >= 1\n");
				return 1;
			}
		} else if(strcmp(argv[a], "--items") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Retail item checks on %s:\n", argv[a + 1]);
			int failures = testRetailItems(argv[a + 1]);
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--teams") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Retail team checks on %s:\n", argv[a + 1]);
			int failures = testRetailTeams(argv[a + 1]);
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--breakables") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Retail breakable checks on %s:\n", argv[a + 1]);
			int failures = testRetailBreakables(argv[a + 1]);
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--tb") == 0 && a + 1 < argc) {
			g_tb_option = atoi(argv[++a]);
		} else if(strcmp(argv[a], "--force") == 0) {
			if(a + 1 >= argc) {
				fprintf(stderr, "Error: --force requires an argument\n");
				return 1;
			}
			g_encounter_force = argv[++a];
		} else if(strcmp(argv[a], "--help") == 0 || strcmp(argv[a], "-h") == 0) {
			printUsage(argv[0]);
			return 0;
		} else {
			fprintf(stderr, "Error: unknown option '%s'\n", argv[a]);
			printUsage(argv[0]);
			return 1;
		}
	}

	(void)test_all;

	audio::initSoundMap();
	ResManager res_mgr(none, true);

	fs::path maps_dir = fs::path(res_mgr.dataPath()) / "maps";
	std::error_code ec;
	if(!fs::exists(maps_dir, ec))
		maps_dir = fs::path("data/maps");

	vector<string> discovered = discoverMaps(maps_dir);

	if(list_only) {
		for(const auto &m : discovered)
			printf("%s\n", m.c_str());
		return 0;
	}

	vector<string> maps_to_test;
	if(!single_map.empty()) {
		maps_to_test.push_back(single_map);
	} else {
		maps_to_test = discovered;
		if(max_maps > 0 && (int)maps_to_test.size() > max_maps)
			maps_to_test.resize((size_t)max_maps);
	}

	if(maps_to_test.empty()) {
		fprintf(stderr, "Error: no maps found under %s\n", maps_dir.string().c_str());
		return 1;
	}

	game::loadData(true);

	printf("\nRunning FreeFT singleplayer QA harness (%zu map%s, %d ticks/map)...\n",
		   maps_to_test.size(), maps_to_test.size() == 1 ? "" : "s", ticks);

	vector<MapResult> results;
	results.reserve(maps_to_test.size());

	int passed = 0;
	int failed = 0;
	double total_load_ms = 0.0;
	double total_sim_ms = 0.0;

	for(size_t i = 0; i < maps_to_test.size(); i++) {
		printf("[%zu/%zu] Testing %s...\n", i + 1, maps_to_test.size(), maps_to_test[i].c_str());
		fflush(stdout);

		MapResult r = testMap(maps_to_test[i], ticks);
		if(r.passed)
			passed++;
		else
			failed++;
		total_load_ms += r.load_ms;
		total_sim_ms += r.sim_ms;
		results.push_back(std::move(r));
	}

	printf("\n%-42s %-6s %10s %10s %8s %9s  %s\n", "Map", "Status", "Load(ms)", "Sim(ms)",
		   "Entities", "NaviQuads", "Notes");
	printf("%-42s %-6s %10s %10s %8s %9s  %s\n",
		   "------------------------------------------", "------", "----------", "----------",
		   "--------", "---------", "--------------------");

	for(const auto &r : results) {
		printf("%-42s %-6s %10.1f %10.1f %8d %9d  %s\n", r.map_name.c_str(),
			   r.passed ? "PASS" : "FAIL", r.load_ms, r.sim_ms, r.entity_count, r.navi_quads,
			   r.note.c_str());
	}

	printf("\nTotals: %d maps, %d passed, %d failed (load: %.1f ms, sim: %.1f ms)\n",
		   (int)results.size(), passed, failed, total_load_ms, total_sim_ms);

	return failed == 0 ? 0 : 1;
}
