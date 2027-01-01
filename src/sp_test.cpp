// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#include "audio/device.h"
#include "base.h"
#include "game/actor.h"
#include "game/breakable.h"
#include "game/container.h"
#include "game/door.h"
#include "game/item.h"
#include "game/all_orders.h"
#include "game/brain.h"
#include "game/base.h"
#include "game/character.h"
#include "game/character_rules.h"
#include "game/combat_rules.h"
#include "game/combat_text.h"
#include "game/retail_media.h"
#include "game/retail_prefabs.h"
#include "game/retail_effects.h"
#include "game/armour.h"
#include "game/retail_placement.h"
#include "game/retail_campaign.h"
#include "game/trigger_vm.h"
#include "game/single_player_mode.h"
#include "game/save_info.h"
#include <fstream>
#include <sstream>
#include "game/world_map.h"
#include "game/turret.h"
#include "game/world.h"
#include "game/visibility.h"
#include "navi_map.h"
#include "res_manager.h"
#include <fwk/math/rotation.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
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

		// The front end plays a requested movie at once; retail holds trigger actions until it
		// has played (TriggerVM::actionsHeld), so the harness takes it here
		string played_movie;
		auto stepTicks = [&](int count) {
			int n = std::min(count, std::max(0, total_ticks - ticks_done));
			for(int i = 0; i < n; i++) {
				world.simulate(dt);
				ticks_done++;
				if(sp_mode) {
					if(string m = sp_mode->triggerVM().consumePendingMovie(); !m.empty())
						played_movie = m;
					// The front end opens trigger windows and the player presses DONE
					sp_mode->triggerVM().consumeUiRequests();
					sp_mode->dismissDebrief();
				}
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
			if(movie.empty())
				movie = played_movie;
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
// Retail per-instance item data and the two hands (items9)
static int testRetailHandsAndInstances(World &world, SinglePlayerMode &sp, Actor *actor,
									   SoldierRPG &rpg) {
	int failures = 0;
	auto check = [&](bool ok, const char *what) {
		printf("  %-60s %s\n", what, ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto item = [](const char *id, ProtoId type) {
		ProtoIndex idx = findProto(id, type);
		return idx.isValid() ? Item(idx) : Item();
	};
	auto &inv = const_cast<ActorInventory &>(actor->inventory());

	// Instance data: tagged / uses / loaded ammo / broken make different items
	Item cell = item("fusion_battery", ProtoId::other), tagged_cell = cell;
	tagged_cell.setTagged(true);
	check(!cell.isDummy() && !(cell == tagged_cell) && cell.sameProto(tagged_cell),
		  "tagged item differs from an untagged one of its proto");
	Inventory box;
	box.add(cell, 2);
	box.add(tagged_cell, 1);
	check(box.size() == 2, "tagged and untagged items do not stack");
	Item kit = item("first_aid_kit", ProtoId::other);
	check(kit.maxUses() == 5 && kit.usesLeft() == 5, "First Aid Kit has 5 uses (retail)");
	Item used_kit = kit;
	used_kit.setUsesLeft(3);
	Item mp5 = item("mp5", ProtoId::weapon), ball = item("9mm_ball", ProtoId::ammo);
	Item loaded = mp5;
	loaded.setLoaded(ball, 30);
	loaded.setBroken(true);
	Item parsed = mp5;
	check(parsed.parseStateString(loaded.stateString()) && parsed == loaded &&
			  loaded.stateString() == "b,a9mm_ball*30",
		  "item state text round trip (broken, loaded ammo)");
	Item parsed_kit = kit;
	check(parsed_kit.parseStateString(used_kit.stateString()) && parsed_kit.usesLeft() == 3,
		  "kit uses round trip");
	check(fabs(loaded.weight() - (mp5.weight() + 30 * ball.weight())) < 0.01f,
		  "a loaded weapon weighs its ammo");

	// Hands: any item, stacks, the active hand
	while(!inv.handEmpty(0))
		inv.unequipHand(0);
	while(!inv.handEmpty(1))
		inv.unequipHand(1);
	inv.setActiveHand(0);
	int sid = inv.add(item("stimpak", ProtoId::other), 3);
	int stims = sid == -1 ? 0 : inv[sid].count;
	check(sid != -1 && inv.equipHand(sid, 1, stims) && inv.handCount(1) == stims &&
			  inv.find(item("stimpak", ProtoId::other)) == -1,
		  "stimpak stack in Hand2, not in the backpack list");
	int wid = inv.add(mp5, 1);
	check(inv.equipHand(wid, 0, 1) && inv.weapon() == mp5, "MP5 in Hand1 is the active weapon");
	int aid = inv.add(ball, 50);
	check(inv.equip(aid, 50) && inv.ammo().count == 30 && inv.ammo().item == ball,
		  "ammo loads into the hand weapon (magazine 30)");
	check(inv.swapWeapons() && inv.activeHand() == 1 && inv.weapon() == inv.dummyWeapon() &&
			  inv.handCount(0) == 1,
		  "U toggles the active hand, the items stay put");
	inv.swapWeapons();
	int back = inv.unequipHand(0);
	check(back != -1 && inv[back].item.loadedCount() == 30,
		  "a weapon put in the backpack keeps its loaded ammo");
	inv.equipHand(inv.find(inv[back].item), 0, 1);
	check(inv.handItem(0).loadedCount() == 30 && inv.ammo().count == 30,
		  "the weapon comes back loaded");

	// Binary save of the hands
	{
		auto saver = memorySaver();
		inv.save(saver);
		auto data = saver.data();
		vector<char> bytes(data.begin(), data.end());
		auto loader = memoryLoader(bytes);
		ActorInventory copy;
		copy.load(loader);
		check(copy.handItem(0) == inv.handItem(0) && copy.handCount(1) == inv.handCount(1) &&
				  copy.activeHand() == inv.activeHand(),
			  "hands survive the binary save");
	}

	// Moving an item into a hand: retail 2 AP, Quick Pockets 1
	SoldierRPG plain;
	check(SinglePlayerMode::handMoveAPCost(&plain) == 2.0f, "hand move costs 2 AP");
	plain.perks.push_back("Quick Pockets");
	check(SinglePlayerMode::handMoveAPCost(&plain) == 1.0f, "Quick Pockets halves it");

	// First Aid needs the kit in a hand; the uses live on the kit
	actor->setHitPoints(max(1, actor->hitPoints() / 3));
	rpg.ap = 100.0f;
	rpg.bandages = 0;
	inv.add(kit, 2);
	string msg = sp.useMedicalSkill(actor, actor, int(SkillId::first_aid));
	check(msg.find("requires a Firstaid item") != string::npos,
		  "First Aid without a kit in hand: requires a Firstaid item");
	inv.unequipHand(1); // stimpaks back
	inv.equipHand(inv.find(kit), 1, 1);
	int uses_before = inv.handItem(1).usesLeft();
	for(int n = 0; n < 2; n++) {
		rpg.bandages = 0;
		rpg.ap = 100.0f;
		actor->setHitPoints(1);
		msg = sp.useMedicalSkill(actor, actor, int(SkillId::first_aid));
	}
	check(uses_before == 5 && inv.handItem(1).usesLeft() == 3 && inv.find(kit) != -1,
		  "two First Aid uses take 2 of the 5 uses of the kit in hand");
	for(int n = 0; n < 3; n++) {
		rpg.bandages = 0;
		rpg.ap = 100.0f;
		actor->setHitPoints(1);
		msg = sp.useMedicalSkill(actor, actor, int(SkillId::first_aid));
	}
	check(inv.handItem(1) == kit && inv.handItem(1).usesLeft() == 5 && inv.find(kit) == -1,
		  "a used-up kit is replaced by the next one from the backpack");

	// ItemsTagged: the tag is on the instance
	inv.add(tagged_cell, 1);
	inv.add(cell, 2);
	check(sp.triggerVM().isTaggedItem(tagged_cell) && !sp.triggerVM().isTaggedItem(cell),
		  "ItemsTagged: the tagged instance counts, its untagged twin does not");

	// Critical miss "damaging his weapon": the weapon becomes Broken, not destroyed
	check(actor->breakEquippedWeapon() && inv.weapon().isBroken() && !inv.handEmpty(0),
		  "damaged weapon is Broken and stays in the hand");

	// Retail item Repair (0x5c2730): Repair skill on the Broken weapon clears the flag
	{
		int old_repair = rpg.skills[int(SkillId::repair)];
		rpg.skills[int(SkillId::repair)] = 0;
		rpg.ap = 100.0f;
		Item broken = inv.handItem(0);
		sp.repairItem(actor, broken);
		check(inv.weapon().isBroken(), "Repair 0: the roll fails, the weapon stays Broken");
		rpg.skills[int(SkillId::repair)] = 95;
		bool fixed = false;
		for(int n = 0; n < 40 && !fixed; n++) {
			rpg.ap = 100.0f;
			sp.repairItem(actor, inv.handItem(0));
			fixed = !inv.weapon().isBroken();
		}
		check(fixed && !inv.handEmpty(0), "Repair 95: the weapon is repaired in the hand");
		rpg.ap = 100.0f;
		string msg = sp.repairItem(actor, inv.handItem(0));
		check(msg.find("does not need") != string::npos, "repairing a sound weapon: doesn't need");
		// xpflag (item byte +0x189): 15 XP the first time only; <amount> is the repair amount (15) every time (U3)
		check(inv.handItem(0).xpFlag(), "the repaired weapon has its xpflag set");
		check(actor->breakEquippedWeapon() && inv.weapon().isBroken() && inv.weapon().xpFlag(),
			  "breaking it again keeps the xpflag");
		int xp_before = rpg.xp;
		msg.clear();
		for(int n = 0; n < 40 && inv.weapon().isBroken(); n++) {
			rpg.ap = 100.0f;
			msg = sp.repairItem(actor, inv.handItem(0));
		}
		check(!inv.weapon().isBroken() && rpg.xp == xp_before &&
				  msg.find(" 15 ") != string::npos,
			  (string("second repair of the item: no XP, \"repaired for 15 points\" (retail bug U3 "
					  "fixed; retail said 0) (") + msg + ")")
				  .c_str());
		// An item on the ground (an ItemEntity): repaired where it lies, XP once
		Item ground_item = inv.handItem(0);
		ground_item.setBroken(true);
		ground_item.setXpFlag(false);
		EntityRef ground_ref =
			world.addNewEntity<ItemEntity>(actor->pos(), ground_item, 1);
		xp_before = rpg.xp;
		msg.clear();
		for(int n = 0; n < 40; n++) {
			auto *ground = world.refEntity<ItemEntity>(ground_ref);
			if(!ground || !ground->item().isBroken())
				break;
			rpg.ap = 100.0f;
			msg = sp.repairGroundItem(actor, ground_ref);
		}
		auto *ground = world.refEntity<ItemEntity>(ground_ref);
		check(ground && !ground->item().isBroken() && ground->item().xpFlag() &&
				  rpg.xp > xp_before && msg.find("15") != string::npos,
			  (string("Repair on a ground item: repaired in place, 15 XP (") + msg + ")").c_str());
		// Ground items are in the world delta: the repaired item survives a mid-mission
		// save / load (the delta replaces the map's ground items)
		if(ground) {
			float3 gpos = ground->pos();
			sp.saveWorldDelta();
			world.removeEntity(ground_ref);
			Item fake = ground_item; // a broken copy that must be dropped by the restore
			world.addNewEntity<ItemEntity>(gpos + float3(4, 0, 0), fake, 1);
			sp.loadWorldDelta();
			int found = 0, broken = 0;
			for(int n = 0; n < world.entityCount(); n++)
				if(auto *g = world.refEntity<ItemEntity>(n);
				   g && g->item().id() == ground_item.id() && distance(g->pos(), gpos) < 8.0f) {
					found++;
					broken += g->item().isBroken() ? 1 : 0;
					if(!g->item().xpFlag())
						broken++;
				}
			check(found == 1 && broken == 0,
				  "world delta: the repaired ground item is restored (repaired, xpflag)");
		}
		rpg.skills[int(SkillId::repair)] = old_repair;
	}

	// Retail bug S9 (fixed): lockpick XP for the first success on an object only (retail gave
	// none for the first pick, then XP for every pick and relock)
	{
		Container *box = nullptr;
		for(int n = 0; n < world.entityCount() && !box; n++)
			box = world.refEntity<Container>(n);
		if(box) {
			int old_lockpick = rpg.skills[int(SkillId::lockpick)];
			rpg.skills[int(SkillId::lockpick)] = 95;
			auto pick = [&](bool want_locked) {
				for(int n = 0; n < 40 && box->isLocked() != want_locked; n++) {
					rpg.ap = 100.0f;
					sp.useLockpick(actor, box);
				}
			};
			box->setLocked(true);
			box->setLockDifficulty(0);
			int xp0 = rpg.xp;
			pick(false);
			int xp1 = rpg.xp;
			pick(true);
			pick(false);
			int xp2 = rpg.xp;
			check(!box->isLocked() && xp1 > xp0 && xp2 == xp1,
				  stdFormat("bugfix S9: first unlock gives XP (+%d), relock and unlock again none (+%d)",
							xp1 - xp0, xp2 - xp1)
					  .c_str());
			rpg.skills[int(SkillId::lockpick)] = old_lockpick;
		} else
			printf("  (no container here; S9 check skipped)\n");
	}

	// Retail bug S11 (fixed): a successful steal from another unit gives 15 XP (retail: none;
	// the 15 XP went to a take that failed)
	{
		Actor *victim = nullptr;
		for(int n = 0; n < world.entityCount() && !victim; n++)
			if(auto *a = world.refEntity<Actor>(n); a && a != actor && !a->isDead() &&
			   !a->isDying() && a->inventory().size() > 0 && !sp.soldierRPGForEntity(a->ref()))
				victim = a;
		if(victim) {
			int old_steal = rpg.skills[int(SkillId::steal)];
			rpg.skills[int(SkillId::steal)] = 300;
			// a seed whose roll (rand15 % 100) is not one of the 95 % cap's misses (96..99)
			unsigned seed = 1;
			while(std::srand(seed), (std::rand() & 0x7fff) % 100 > 95)
				seed++;
			std::srand(seed);
			rpg.ap = 100.0f;
			int xp0 = rpg.xp, items0 = victim->inventory().size();
			bool caught = false;
			sp.stealItem(actor, victim, 0, 1, false, caught);
			int got = rpg.xp - xp0;
			check(!caught && got == 15,
				  stdFormat("bugfix S11: a successful steal gives 15 XP (got %d, caught %d, items %d -> %d)",
							got, int(caught), items0, victim->inventory().size())
					  .c_str());
			xp0 = rpg.xp;
			std::srand(seed);
			rpg.ap = 100.0f;
			sp.stealItem(actor, victim, 999, 1, false, caught); // stack no longer there
			check(rpg.xp == xp0, "bugfix S11: a take that cannot happen gives no XP");
			rpg.skills[int(SkillId::steal)] = old_steal;
		} else
			printf("  (no NPC with items here; S11 check skipped)\n");
	}

	// Retail bugs S2 / S3 (fixed): the Doctor's full heal needs a real critical roll, and it
	// leaves an empty bandage counter at 0 (retail: -1, an extra First Aid use)
	if(Item bag = item("doctors_bag", ProtoId::other); !bag.isDummy()) {
		Item prev_hand = inv.handItem(1);
		inv.add(bag, 1);
		if(!inv.handEmpty(1))
			inv.unequipHand(1);
		inv.equipHand(inv.find(bag), 1, 1);
		int old_doctor = rpg.skills[int(SkillId::doctor)];
		actor->clearInjuries();
		rpg.unconscious = false;
		auto doctor = [&](int skill) {
			rpg.skills[int(SkillId::doctor)] = skill;
			rpg.bandages = 0;
			rpg.ap = 100.0f;
			if(inv.handEmpty(1) || inv.handItem(1).usesLeft() <= 1) {
				inv.add(bag, 1);
				inv.unequipHand(1);
				inv.equipHand(inv.find(bag), 1, 1);
			}
			actor->setHitPoints(1);
			return sp.useMedicalSkill(actor, actor, int(SkillId::doctor));
		};
		// Doctor 300: a critical (margin / 10 >= 20) comes within a few tries
		int full = 0, below_zero = 0;
		for(int n = 0; n < 40 && full < 2; n++) {
			string msg = doctor(300);
			full += msg.find("fully healed") != string::npos;
			below_zero += rpg.bandages < 0;
		}
		check(full > 0 && below_zero == 0,
			  "bugfix S3: Doctor full heals leave the bandage counter at 0, not -1");
		// Doctor 40: mostly not critical, so partial heals (retail: every success healed fully)
		int partial = 0;
		for(int n = 0; n < 40 && !partial; n++)
			partial += doctor(40).find("healed for") != string::npos;
		check(partial > 0, "bugfix S2: a non-critical Doctor success heals part, not all");
		rpg.skills[int(SkillId::doctor)] = old_doctor;
		// the hand as it was (the later checks use it)
		inv.unequipHand(1);
		while(inv.find(bag) != -1)
			inv.remove(inv.find(bag), inv[inv.find(bag)].count);
		if(int id = prev_hand.isDummy() ? -1 : inv.find(prev_hand); id != -1)
			inv.equipHand(id, 1, 1);
	}
	return failures;
}

// Retail CanUseItem (Actor vfunc 0x570) outside attacks (items14): armour slot refusal
// (0x5546b0), hand items allowed but unusable (red WIIHand bay 0x4924b0), item use 0x548c40
static int testRetailUseChecks(World &world, Actor *actor, SoldierRPG &rpg) {
	int failures = 0;
	auto check = [&](bool ok, const char *what) {
		printf("  %-60s %s\n", what, ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto item = [](const char *id, ProtoId type) {
		ProtoIndex idx = findProto(id, type);
		return idx.isValid() ? Item(idx) : Item();
	};
	EntityRef ref = actor->ref();
	ActorInventory *invp = &const_cast<ActorInventory &>(actor->inventory());
	auto step = [&](int n) {
		for(int i = 0; i < n; i++)
			world.simulate(1.0 / 60.0);
		actor = world.refEntity<Actor>(ref);
		// (an armour swap replaces the actor: its inventory with it)
		invp = &const_cast<ActorInventory &>(actor->inventory());
	};
	using R = RetailUseReason;
	// (an earlier check's random criticals may have crippled the unit: these checks start whole)
	rpg.crippled_arm = rpg.crippled_leg = false;
	rpg.injuries = 0;
	actor->healInjuries(~0);

	// Armour: diablo_plate's .ent Requirements ST 75 refuse it; leather armour goes on
	Item plate = item("diablo_plate", ProtoId::armour), leather = item("leather_armour", ProtoId::armour);
	check(!plate.isDummy() && Armour(plate).proto().min_str == 75, "diablo_plate: retail ST 75 loaded");
	if(!plate.isDummy() && !leather.isDummy()) {
		actor->giveItem(plate, 1);
		actor->giveItem(leather, 1);
		check(actor->retailCanUse(plate, RetailUseParams::not_held) == R::bad_requirements,
			  "diablo_plate: CanUseItem badRequirements (ST < 75)");
		world.sendOrder(new EquipItemOrder(plate), ref);
		step(120);
		check(!(invp->armour() == plate) && invp->find(plate) != -1,
			  "diablo_plate is refused by the armour slot");
		if(actor->canEquipItem(leather)) {
			world.sendOrder(new EquipItemOrder(leather), ref);
			step(120);
			check(invp->armour() == leather, "leather armour (no requirement) goes on");
			// Retail bug C13 fixed: a vehicle ram goes through the target's armour
			if(invp->armour() == leather) {
				int hp = actor->hitPoints();
				actor->setHitPoints(hp + 100);
				actor->onRetailRam(12, float3(), EntityRef());
				int taken = hp + 100 - actor->hitPoints();
				actor->setHitPoints(hp);
				check(taken >= 0 && taken < 12, "a ram of 12 on leather armour does less (C13)");
			}
		}
	}

	// Hand: a weapon above the unit's ST goes into the hand but is unusable (red bay)
	Item gun = item("minigun", ProtoId::weapon);
	if(!gun.isDummy()) {
		int old_str = rpg.str;
		rpg.str = 3;
		actor->giveItem(gun, 1);
		invp->equipHand(invp->find(gun), 1, 1);
		check(invp->handItem(1) == gun, "a weapon above the unit's ST still goes into a hand");
		check(actor->retailCanUse(invp->handItem(1), 1) == R::bad_requirements &&
				  retailHandBayTint(false, false).r == 1.5f &&
				  retailHandBayTint(false, false).g == 0.0f,
			  "its bay is red (CanUseItem badRequirements)");
		rpg.str = 10;
		check(actor->retailCanUse(invp->handItem(1), 1) == R::ok, "with ST 10 the minigun is usable");
		rpg.str = old_str;
		invp->unequipHand(1);
	}

	// Item use from a hand: Hand1 needs the left arm, Hand2 the right one
	Item stim = item("stimpak", ProtoId::other);
	if(!stim.isDummy()) {
		actor->giveItem(stim, 2);
		Item hand0 = invp->handItem(0);
		int hand0_count = invp->handEmpty(0) ? 0 : invp->handCount(0);
		invp->unequipHand(0);
		invp->equipHand(invp->find(stim), 0, 1);
		invp->equipHand(invp->find(stim), 1, 1);
		actor->addInjuries(Actor::injury_left_arm);
		check(actor->retailCanUse(invp->handItem(0), 0) == R::left_arm_broken &&
				  actor->retailCanUse(invp->handItem(1), 1) == R::ok,
			  "crippled left arm: Hand1 stimpak refused, Hand2 one usable");
		check(actor->retailCanUse(stim, RetailUseParams::not_held) == R::ok,
			  "a backpack item is not checked against the arms");
		actor->healInjuries(Actor::injury_left_arm);
		invp->unequipHand(0);
		invp->unequipHand(1);
		if(hand0_count > 0 && invp->find(hand0) != -1)
			invp->equipHand(invp->find(hand0), 0, hand0_count);
	}
	return failures;
}

// Retail bugfix line, bfw: I3 (AI uses the super stimpak), I5 (pulse rifle ST 3), M1 (a
// mission counts once), M2 (mission01's death text key)
static int testBugfixBfwItemsCampaign(World &world, SinglePlayerMode &sp, Actor *actor) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-60s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	// I3: the AI heal pick scores the super stimpak by its first stage (+75 HP) and uses it
	ProtoIndex super_idx = findProto("super_stimpak", ProtoId::other);
	if(super_idx.isValid() && actor->maxHitPoints() > 1) {
		Item super_stim(super_idx);
		auto &inv = const_cast<ActorInventory &>(actor->inventory());
		for(auto id : {"ultra_stimpak", "trauma_kit", "healing_powder", "stimpak"}) {
			ProtoIndex other = findProto(id, ProtoId::other);
			for(int n; other.isValid() && (n = inv.find(Item(other))) != -1;)
				inv.remove(n, inv[n].count);
		}
		actor->giveItem(super_stim, 1);
		int old_hp = actor->hitPoints();
		actor->setHitPoints(1);
		int before = inv.find(super_stim) == -1 ? 0 : inv[inv.find(super_stim)].count;
		bool used = actor->useStimpakFromInventory();
		int after = inv.find(super_stim) == -1 ? 0 : inv[inv.find(super_stim)].count;
		check(used && after == before - 1 &&
				  actor->hitPoints() == min(actor->maxHitPoints(), 1 + 75),
			  format("AI uses the super stimpak: +75 HP (HP %, bug I3 fixed)", actor->hitPoints()));
		actor->setHitPoints(old_hp);
	} else
		check(false, "super_stimpak proto and a unit with HP");

	// I5: the prototype pulse rifle needs ST 3, as its description says
	ProtoIndex pulse = findProto("yk42b_pulse_rifle", ProtoId::weapon);
	check(pulse.isValid() && Weapon(Item(pulse)).proto().min_str == 3,
		  "prototype pulse rifle needs ST 3 (bug I5 fixed)");

	// M1: two Mission Complete actions for one mission credit the player character once
	auto &state = SinglePlayerMode::campaignState();
	vector<Pair<string, int>> counts;
	for(auto &name : state.squad_roster)
		if(auto it = state.soldiers.find(name); it != state.soldiers.end() && it->second.esh_rank < 0)
			counts.emplace_back(name, it->second.missions_completed);
	TriggerOp op;
	op.name = "Mission Complete";
	op.p1 = "MISSION_NAME_BFW_TEST";
	for(int n = 0; n < 3; n++)
		sp.triggerVM().runAction(op, world, sp);
	bool once = !counts.empty();
	for(auto &[name, count] : counts)
		once &= state.soldiers[name].missions_completed == count + 1;
	check(once, "a mission completed twice counts once (bug M1 fixed)");

	// M2: mission01's Set Death Text M01_FAILUREA1 shows M01_FAILUREA
	string old_key = sp.triggerVM().failureTextKey();
	TriggerOp death;
	death.name = "Set Death Text";
	death.p1 = "M01_FAILUREA1";
	sp.triggerVM().runAction(death, world, sp);
	check(sp.triggerVM().failureTextKey() == "M01_FAILUREA",
		  "mission01 death text uses M01_FAILUREA (bug M2 fixed)");
	// M5: mission05's Set Death Text M01_FAILUREA4 shows M05_FAILUREA4
	death.p1 = "M01_FAILUREA4";
	sp.triggerVM().runAction(death, world, sp);
	check(sp.triggerVM().failureTextKey() == "M05_FAILUREA4",
		  "mission05 death text uses M05_FAILUREA4 (bug M5 fixed)");
	death.p1 = old_key;
	sp.triggerVM().runAction(death, world, sp);
	return failures;
}

// ai16: empty Hand2 kicks (0x5581a0), attack check flags in one place (0x610d20)
static int testAi16KickAndFlags(World &world, Actor *actor, SinglePlayerMode &sp) {
	int failures = 0;
	auto check = [&](bool ok, const char *what) {
		printf("  %-60s %s\n", what, ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	const Actor *target = nullptr;
	for(int n = 0; n < world.entityCount() && !target; n++)
		if(const Actor *a = world.refEntity<Actor>(n); a && a != actor && !a->isDead())
			target = a;
	if(!target || !actor->kickWeapon()) {
		check(false, "a second unit and a kick weapon");
		return failures;
	}
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	Item hand0 = inv.handItem(0), hand1 = inv.handItem(1);
	int count0 = inv.handEmpty(0) ? 0 : inv.handCount(0), count1 = inv.handEmpty(1) ? 0 : inv.handCount(1);
	int active = inv.activeHand();
	inv.unequipHand(0);
	inv.unequipHand(1);

	inv.setActiveHand(0);
	check(!inv.handIsKick(0) && inv.weapon() == inv.dummyWeapon(), "empty Hand1: the punch");
	auto m0 = actor->validateAttackMode(none);
	check(m0 && *m0 != AttackMode::kick, "empty Hand1 attacks with a punch mode");
	check(!actor->validateAttackMode(AttackMode::kick), "no kick from an empty Hand1");
	inv.setActiveHand(1);
	check(inv.handIsKick(1) && inv.weapon().proto().id == actor->kickWeapon()->id,
		  "empty Hand2: the natural kick is the attack item");
	auto m1 = actor->validateAttackMode(none);
	check(m1 && *m1 == AttackMode::kick, "empty Hand2 attacks in kick mode");
	check(sp.weaponAPCost(actor, AttackMode::kick, 0) == actor->kickWeapon()->apCost(AttackMode::kick),
		  "kick AP from the kick proto's mode");
	check(!(actor->retailAttackFlags(none, *target) & attack_bad_weapon),
		  "kick: no flag 0x04");
	// Retail bug C12 fixed: Bonus HtH Attacks = HtH attacks cost 1 AP less, no damage bonus
	if(SoldierRPG *hth_rpg = sp.soldierRPGForEntity(actor->ref())) {
		int kick_ap = sp.weaponAPCost(actor, AttackMode::kick, 0);
		bool crit = false;
		float dmg = sp.rpgDamageMultiplier(actor->ref(), inv.dummyWeapon(), 0.5f, crit);
		hth_rpg->perks.push_back("Bonus HtH Attacks");
		check(sp.weaponAPCost(actor, AttackMode::kick, 0) == max(2, kick_ap - 1),
			  "Bonus HtH Attacks: kick costs 1 AP less (C12)");
		check(sp.rpgDamageMultiplier(actor->ref(), inv.dummyWeapon(), 0.5f, crit) == dmg,
			  "Bonus HtH Attacks: no unarmed damage bonus (C12)");
		hth_rpg->perks.pop_back();
	}
	actor->addInjuries(Actor::injury_left_leg);
	check(actor->retailCanAttackWith(false) == RetailUseReason::leg_broken,
		  "kick with a crippled leg: Leg broken (CanUseItem kick slot)");
	actor->healInjuries(Actor::injury_left_leg);
	check(actor->retailCanAttackWith(false) == RetailUseReason::ok, "kick with healthy legs");
	inv.setActiveHand(0);

	// 0x610d20 flags computed in one place
	check(actor->retailAttackFlags(none, *actor) & attack_bad_target, "itself: flag 0x20");
	RetailAttackCheck no_ap;
	no_ap.ap = 0.0f;
	check(actor->retailAttackFlags(none, *target, -1, no_ap) & attack_bad_ap, "0 AP: flag 0x80");
	RetailAttackCheck lots;
	lots.ap = 100.0f;
	check(!(actor->retailAttackFlags(none, *target, -1, lots) & attack_bad_ap), "100 AP: no 0x80");
	actor->addInjuries(Actor::injury_arms);
	check(actor->retailAttackFlags(none, *target) & attack_too_injured, "both arms: flag 0x200");
	actor->healInjuries(Actor::injury_arms);
	check(!(actor->retailAttackFlags(none, *target) & attack_too_injured), "healed arms: no 0x200");

	if(count0 > 0 && inv.find(hand0) != -1)
		inv.equipHand(inv.find(hand0), 0, count0);
	if(count1 > 0 && inv.find(hand1) != -1)
		inv.equipHand(inv.find(hand1), 1, count1);
	inv.setActiveHand(active);
	return failures;
}

// ai15: attack check 0x610d20 flag 0x04 and the SentryAI hand swap 0x53fc80 / 0x53fed0
static int testAi15AttackCheck(World &world, Actor *actor, SoldierRPG &rpg) {
	int failures = 0;
	auto check = [&](bool ok, const char *what) {
		printf("  %-60s %s\n", what, ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto item = [](const char *id, ProtoId type) {
		ProtoIndex idx = findProto(id, type);
		return idx.isValid() ? Item(idx) : Item();
	};
	EntityRef ref = actor->ref();
	const Actor *target = nullptr;
	for(int n = 0; n < world.entityCount() && !target; n++)
		if(const Actor *a = world.refEntity<Actor>(n); a && a != actor && !a->isDead())
			target = a;
	if(!target) {
		check(false, "a second unit for the attack check");
		return failures;
	}
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	Item hand0 = inv.handItem(0), hand1 = inv.handItem(1);
	int count0 = inv.handEmpty(0) ? 0 : inv.handCount(0), count1 = inv.handEmpty(1) ? 0 : inv.handCount(1);
	int active = inv.activeHand();
	inv.unequipHand(0);
	inv.unequipHand(1);

	// A stimpak in the active hand is the attack's item: flag 0x04, the attack is refused
	Item stim = item("stimpak", ProtoId::other);
	if(!stim.isDummy()) {
		actor->giveItem(stim, 1);
		inv.equipHand(inv.find(stim), 0, 1);
		inv.setActiveHand(0);
		check(actor->retailAttackFlags(none, *target) & attack_bad_weapon,
			  "stimpak in the active hand: attack flag 0x04 (CombatFailBadWeapon)");
		world.sendOrder(new AttackOrder(Maybe<AttackMode>(), target->ref()), ref);
		for(int i = 0; i < 5; i++)
			world.simulate(1.0 / 60.0);
		actor = world.refEntity<Actor>(ref);
		check(actor->currentOrder() != OrderTypeId::attack, "the attack with it is refused");
		inv.unequipHand(0);
	}
	check(!(actor->retailAttackFlags(none, *target) & attack_bad_weapon),
		  "empty hand: the punch is a weapon (no flag 0x04)");

	// Sentry: a Hand1 minigun above the unit's ST is not ready, a Hand2 knife is: swap
	Item gun = item("minigun", ProtoId::weapon), knife = item("knife", ProtoId::weapon);
	if(!gun.isDummy() && !knife.isDummy()) {
		int old_str = rpg.str;
		rpg.str = 3;
		actor->giveItem(gun, 1);
		actor->giveItem(knife, 1);
		inv.equipHand(inv.find(gun), 0, 1);
		inv.equipHand(inv.find(knife), 1, 1);
		inv.setActiveHand(0);
		bool r0 = actor->retailSentryReady(*target, 0), r1 = actor->retailSentryReady(*target, 1);
		check(!r0 && r1, "sentry: Hand1 minigun (ST 3) not ready, Hand2 knife ready");
		check(retailSentryHandSwap(r0, true, 0, true, r1) == RetailHandSwap::swap,
			  "sentry swaps to Hand2");
		rpg.str = 10;
		check(actor->retailSentryReady(*target, 0) || (actor->retailAttackFlags(none, *target, 0) &
														attack_bad_ammo),
			  "with ST 10 the minigun passes CanUseItem");
		rpg.str = old_str;
		inv.unequipHand(0);
		inv.unequipHand(1);
	}
	if(count0 > 0 && inv.find(hand0) != -1)
		inv.equipHand(inv.find(hand0), 0, count0);
	if(count1 > 0 && inv.find(hand1) != -1)
		inv.equipHand(inv.find(hand1), 1, count1);
	inv.setActiveHand(active);
	return failures;
}

// ai17: SentryAI leftovers: a hostile hit clears the commanded target, the 0.15 s think, the
// aimed-Torso sentry shot (aim zone 6), turrets as candidates, flag 0x20 for the own vehicle
static int testAi17Sentry(World &world, Actor *actor, SinglePlayerMode &sp, SoldierRPG &rpg) {
	int failures = 0;
	auto check = [&](bool ok, const char *what) {
		printf("  %-60s %s\n", what, ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	EntityRef ref = actor->ref();
	Actor *target = nullptr;
	for(int n = 0; n < world.entityCount() && !target; n++)
		if(Actor *a = world.refEntity<Actor>(n); a && a != actor && !a->isDead() &&
		   !sp.isValidIndex(sp.findPC(a->ref())))
			target = a;
	if(!target) {
		check(false, "a second unit for the sentry checks");
		return failures;
	}
	// a hostile faction for the target
	int old_faction = target->factionId(), hostile = -1;
	for(int f = 0; f < 64 && hostile == -1; f++)
		if(world.factionsHostile(actor->factionId(), f) && world.factionsHostile(f, actor->factionId()))
			hostile = f;
	if(hostile == -1) {
		check(false, "a faction hostile to the squad");
		return failures;
	}
	target->setFactionId(hostile);
	// CTB (the persistent attack exists only there); the mode is put back at the end
	CombatMode old_cm = SinglePlayerMode::campaignState().combat_mode;
	float old_ap = rpg.ap;
	SinglePlayerMode::campaignState().combat_mode = CombatMode::ctb;

	// The commanded target (CTB persistent attack) and its aim location (0x53ef20)
	int old_zone = rpg.aim_zone;
	rpg.aim_zone = 1; // head
	sp.setAutoAttack(ref, target->ref(), none, false, 4.0f);
	check(sp.hasAutoAttack(ref), "CTB attack command: commanded target set");
	const Weapon w = actor->inventory().weapon();
	bool call_shot = w.isDummy() || w.proto().canCallShot(*getFirst(w.attackModes()));
	check(!call_shot || rpg.sentry_aim_zone == 1, "the command's aim location becomes +0x1b5");
	rpg.sentry_aim_zone = aim_zone_aimed_torso;
	rpg.aim_zone = old_zone;
	// 0x53ef80 -> 0x2c4: a hostile hit drops the sentry target. Retail bug A18 fixed: the
	// commanded target (the persistent attack) is kept (retail dropped it, even when the shooter
	// was that target). No AP: the kept attack does not fire during the check.
	rpg.sentry_target = target->ref();
	rpg.sentry_next_think = 1e9;
	rpg.ap = 0.0f;
	actor->onImpact(DamageType::bludgeoning, 0.0f, float3(), target->ref());
	check(sp.hasAutoAttack(ref) && sp.autoAttackTarget(ref) == target->ref(),
		  "hit by its target: commanded target kept (A18)");
	check(!rpg.sentry_target && rpg.sentry_next_think == 0.0,
		  "hit by a hostile: sentry target cleared, think due at once");
	for(int f = 0; f < 120 && actor->currentOrder() != OrderTypeId::idle; f++) {
		world.simulate(1.0 / 60.0);
		actor = world.refEntity<Actor>(ref);
	}
	check(sp.hasAutoAttack(ref), "after the hit: the persistent attack goes on (A18)");
	sp.clearAutoAttack(ref);
	rpg.sentry_target = EntityRef();
	bool listed = false;
	for(auto a : rpg.sentry_attackers)
		listed |= a == target->ref();
	check(listed, "hit by a hostile: attacker listed (0x2e4)");

	// fin27: the dispatcher clears the SentryAI's targets (0x2c4) only after a move, pick-up,
	// use, item / skill use (commands 0 / 3 / 4 / 0x16 / 0x17): Stop and hand / inventory
	// commands keep the commanded target (the persistent attack); a move drops it
	{
		sp.setAutoAttack(ref, target->ref(), none, false, 1e6f); // (never affordable: no shot)
		rpg.sentry_target = target->ref();
		world.sendOrder(new IdleOrder(), ref); // Stop
		bool after_stop = sp.hasAutoAttack(ref) && rpg.sentry_target == target->ref();
		world.sendOrder(EquipItemOrder::selectHand(actor->inventory().activeHand()), ref);
		bool after_hand = sp.hasAutoAttack(ref);
		for(int f = 0; f < 30; f++) {
			world.simulate(1.0 / 60.0);
			actor = world.refEntity<Actor>(ref);
		}
		bool waits = sp.hasAutoAttack(ref);
		// (a move to where the unit stands: the command clears the targets, the unit stays)
		world.sendOrder(new MoveOrder(int3(actor->pos()), false), ref);
		bool after_move = !sp.hasAutoAttack(ref) && !rpg.sentry_target;
		check(after_stop && after_hand && waits && after_move,
			  "commanded target: kept by Stop / hand, dropped by a move (0x576c8a)");
		for(int f = 0; f < 600 && (actor->currentOrder() != OrderTypeId::idle ||
								   actor->hasPendingOrders() || actor->commandDelay() > 0.0f);
			f++) {
			world.simulate(1.0 / 60.0);
			actor = world.refEntity<Actor>(ref);
		}
		sp.clearAutoAttack(ref);
		rpg.sentry_target = EntityRef();
	}

	// Aimed Torso (aim zone 6): no to-hit penalty, the targeted AP, the Torso crit location
	check(retailAimPenalty(aim_zone_aimed_torso) == 0, "aimed Torso: no to-hit penalty");
	check(retailLocationFromAimZone(aim_zone_aimed_torso, 0.3f) == RetailLoc::torso &&
			  retailLocationFromAimZone(0, 0.3f) == RetailLoc::none,
		  "aimed Torso: location Torso (unaimed: none)");
	check(retailLocationCritBonus(retailLocationFromAimZone(aim_zone_aimed_torso, 0.3f)) == 3,
		  "aimed Torso: crit bonus 3");
	if(auto m = actor->validateAttackMode(none)) {
		int c0 = sp.weaponAPCost(actor, *m, 0), c6 = sp.weaponAPCost(actor, *m, aim_zone_aimed_torso);
		check(c6 == c0 + ap_cost::targeted() || (c0 == 2 && c6 <= 2 + ap_cost::targeted()),
			  "aimed Torso: + targeted AP (0x5da3d0)");
		check(std::abs(actor->retailHitChance(w, target, false, 0) -
					   actor->retailHitChance(w, target, false, aim_zone_aimed_torso)) < 1e-5f,
			  "aimed Torso: same hit chance as unaimed");
		AttackOrder order(*m, target->ref());
		order.m_aim_zone = aim_zone_aimed_torso;
		auto saver = memorySaver();
		order.save(saver);
		vector<char> bytes(saver.data().begin(), saver.data().end());
		auto loader = memoryLoader(bytes);
		AttackOrder loaded(loader);
		check(loaded.m_aim_zone == aim_zone_aimed_torso, "AttackOrder keeps its aim zone (save)");
	}

	// Flag 0x20: only the unit itself here (not riding)
	check((actor->retailAttackFlags(none, *actor) & attack_bad_target) &&
			  !(actor->retailAttackFlags(none, *target) & attack_bad_target),
		  "flag 0x20: self yes, another unit no");

	// The think timer: an Aggressive sentry thinks, then waits 0.15 s (+0x171) (the target is
	// no longer hostile, so the sentry has nothing to do)
	sp.clearAutoAttack(ref);
	rpg.sentry_attackers.clear();
	target->setFactionId(old_faction);
	int old_active = actor->inventory().activeHand();
	int pc = -1;
	for(int i = 0; i < sp.pcCount(); i++)
		if(const PlayableCharacter *p = sp.pcAt(i); p && p->entityRef() == ref)
			pc = i;
	if(pc != -1) {
		SentryMode old_mode = sp.sentryMode(pc);
		sp.setSentryMode(pc, SentryMode::aggresive);
		rpg.sentry_next_think = 0.0;
		rpg.sentry_next_search = 0.0;
		actor->setOrder(POrder(new IdleOrder()), true);
		for(int f = 0; f < 120 && rpg.sentry_next_think == 0.0; f++)
			world.simulate(1.0 / 60.0);
		actor = world.refEntity<Actor>(ref);
		double now = world.currentTime();
		printf("  (sentry think at %.3f: next think %.3f, next search %.3f)\n", now,
			   rpg.sentry_next_think, rpg.sentry_next_search);
		check(rpg.sentry_next_think > now - 0.05 && rpg.sentry_next_think <= now + 0.15 + 1e-6,
			  "sentry think: next one within 0.15 s");
		check(rpg.sentry_next_search > now - 0.05 && rpg.sentry_next_search <= now + 0.5 + 1e-6 &&
				  rpg.sentry_next_search - rpg.sentry_next_think > 0.3,
			  "sentry search: next one 0.5 s ahead");
		sp.setSentryMode(pc, old_mode);
		actor->setOrder(POrder(new IdleOrder()), true);
		world.simulate(1.0 / 60.0);
		const_cast<ActorInventory &>(actor->inventory()).setActiveHand(old_active);
	}
	SinglePlayerMode::campaignState().combat_mode = old_cm;
	rpg.ap = old_ap;
	return failures;
}

// fin19b: the SentryAI save (0x5402e0: mode, accuracy, location, repathTime, currentTarget,
// userTarget) survives a mid-mission save / load; the walk-up to a commanded melee target
// re-paths every 1 s (0x53e58d) with the unit's run flag (+0x102e, set by every move 0x55d808)
int testFin19bSentry(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const char *what) {
		printf("  %-70s %s\n", what, ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	namespace fs = std::filesystem;
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	state = CampaignState();
	state.combat_mode = CombatMode::ctb;
	auto enter = [&]() {
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		return world;
	};
	const string slot = "fin19b_sentry_check";
	int target_idx = -1;
	double pursue_left = 0.75;
	{
		auto world = enter();
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
		Actor *actor = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
		if(!actor) {
			check(false, "a squad member");
			state = saved_state;
			return failures;
		}
		EntityRef ref = actor->ref();
		SoldierRPG &rpg = *sp->soldierRPGForEntity(ref);
		auto step = [&](int n) {
			for(int i = 0; i < n; i++)
				world->simulate(1.0 / 60.0);
			actor = world->refEntity<Actor>(ref);
		};
		step(2);
		check(actor->retailRunFlag(), "+0x102e is 1 after the actor reset (0x56ab49)");
		actor->setOrder(POrder(new MoveOrder((int3)actor->pos(), false)), true);
		step(2);
		check(!actor->retailRunFlag(), "a walking move clears +0x102e (0x55d808)");
		actor->setOrder(POrder(new MoveOrder((int3)actor->pos(), true)), true);
		step(2);
		bool can_run = actor->proto().simpleAnimId(Action::run, actor->stance()) != -1;
		check(actor->retailRunFlag() == can_run, "a running move sets it (when the unit can run)");

		// A unit the squad member sees, out of melee reach
		for(int n = 0; n < world->entityCount() && target_idx < 0; n++) {
			Actor *a = world->refEntity<Actor>(n);
			if(!a || a == actor || a->isDead() || sp->isValidIndex(sp->findPC(a->ref())))
				continue;
			float d = distance(a->boundingBox(), actor->boundingBox());
			if(d > 4.0f * world_units_per_retail_tile && d < 30.0f * world_units_per_retail_tile &&
			   actor->canSee(a->ref(), false))
				target_idx = n;
		}
		// none in sight: the nearest map unit is put 6 tiles away, in sight
		for(int n = 0, best = -1; target_idx < 0 && n <= world->entityCount(); n++) {
			if(n < world->entityCount()) {
				Actor *a = world->refEntity<Actor>(n);
				if(a && a != actor && !a->isDead() && !sp->isValidIndex(sp->findPC(a->ref())) &&
				   (best < 0 || distance(a->pos(), actor->pos()) <
									distance(world->refEntity<Actor>(best)->pos(), actor->pos())))
					best = n;
				continue;
			}
			if(best < 0)
				break;
			Actor *a = world->refEntity<Actor>(best);
			for(int dir = 0; dir < 16 && target_idx < 0; dir++) {
				float ang = dir * 2.0f * 3.14159265f / 16.0f;
				float3 want = actor->pos() + float3(std::cos(ang), 0.0f, std::sin(ang)) * 6.0f *
												 world_units_per_retail_tile;
				int3 spot;
				if(!world->findClosestPos(spot, (int3)actor->pos(),
										  IBox(int3(want), int3(want) + int3(1, 1, 1)), actor->ref()))
					continue;
				a->setPos(float3(spot));
				float d = distance(a->boundingBox(), actor->boundingBox());
				if(d > 4.0f * world_units_per_retail_tile && actor->canSee(a->ref(), false))
					target_idx = best;
			}
		}
		if(target_idx < 0) {
			check(false, "a seen unit out of reach");
			state = saved_state;
			return failures;
		}
		EntityRef tref = world->refEntity<Actor>(target_idx)->ref();
		sp->setAutoAttack(ref, tref, none, false, 3.0f);
		sp->setSentryMode(0, SentryMode::aggresive);
		rpg.sentry_threshold = 0;
		rpg.sentry_aim_zone = 3;
		rpg.sentry_target = tref;
		rpg.sentry_next_pursue = world->currentTime() + pursue_left;
		rpg.sentry_next_think = 1e9; // keep the state as set until the save
		check(sp->autoAttackTarget(ref) == tref, "commanded target (userTarget +0x1bd) set");
		check(SinglePlayerMode::saveCampaignSlot(slot, map_name), "mid-mission save");
	}
	string loaded_map;
	check(SinglePlayerMode::loadCampaignSlot(slot, loaded_map) && loaded_map == map_name,
		  "the save loads");
	{
		auto world = enter();
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
		Actor *actor = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
		if(!actor) {
			check(false, "the squad member after the load");
			state = saved_state;
			return failures;
		}
		EntityRef ref = actor->ref();
		SoldierRPG &rpg = *sp->soldierRPGForEntity(ref);
		double now = world->currentTime();
		check(rpg.sentry_aim_zone == 3, "load: aim location kept (location +0x1b5)");
		check(rpg.sentry_target && rpg.sentry_target.index() == target_idx,
			  "load: sentry target kept (currentTarget +0x1b9)");
		EntityRef cmd = sp->autoAttackTarget(ref);
		check(cmd && cmd.index() == target_idx, "load: commanded target kept (userTarget +0x1bd)");
		check(sp->sentryMode(0) == SentryMode::aggresive && rpg.sentry_threshold == 0,
			  "load: mode (+0x1ad) and accuracy (+0x1b1) kept");
		check(std::abs(rpg.sentry_next_pursue - (now + pursue_left)) < 0.05,
			  "load: repathTime (+0x1a5) kept");
		check(rpg.sentry_next_think == 0.0 && rpg.sentry_next_search == 0.0 &&
				  rpg.sentry_attackers.empty(),
			  "load: think / search times and attackers not saved (due at once)");

		// The walk-up: empty hands (the punch), run flag 0 -> the unit walks to the target
		auto &inv = const_cast<ActorInventory &>(actor->inventory());
		inv.unequipHand(0);
		inv.unequipHand(1);
		inv.setActiveHand(0);
		rpg.ap = rpg.max_ap = 100.0f;
		actor->setRetailRunFlag(false);
		rpg.sentry_next_pursue = 0.0;
		const Entity *target = world->refEntity<Entity>(cmd);
		check(target && sp->sentryWalksUpTo(*actor, *target, none),
			  "punch: the commanded target is out of reach");
		bool walking_up = false;
		for(int f = 0; f < 90 && !walking_up; f++) {
			world->simulate(1.0 / 60.0);
			actor = world->refEntity<Actor>(ref);
			walking_up = actor && actor->isSentryWalkUp();
		}
		check(walking_up, "sentry walks up to the commanded melee target (0x53e58d)");
		check(walking_up && actor->action() == Action::walk,
			  "the walk-up walks: the unit's run flag +0x102e is 0");
		check(sp->hasAutoAttack(ref), "the persistent attack waits during the walk-up");
		double first = rpg.sentry_next_pursue;
		int repaths = 0;
		for(int f = 0; f < 140; f++) {
			double before = rpg.sentry_next_pursue;
			world->simulate(1.0 / 60.0);
			actor = world->refEntity<Actor>(ref);
			repaths += rpg.sentry_next_pursue > before ? 1 : 0;
		}
		printf("  (walk-up: first step due %.2f, %d re-paths in 2.3 s, next at %.2f)\n", first,
			   repaths, rpg.sentry_next_pursue);
		check(repaths >= 1 && rpg.sentry_next_pursue - first >= 0.99,
			  "the walk-up re-paths to the target every 1 s (+0x1a5)");
	}
	std::error_code ec;
	fs::remove(saveFilePath(slot), ec);
	state = saved_state;
	return failures;
}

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
	// (ai17: first, while the unit is alive and idle)
	failures += testAi17Sentry(world, actor, *sp, rpg);
	actor = world.refEntity<Actor>(ref);

	// Mission clock (BOS.exe 0x4fc10b, 0x6adb60): real time runs the campaign clock at 3 game
	// seconds per world second; the light colours follow it
	{
		i64 clock0 = sp->retailClock();
		step(600); // 10 s of world time
		i64 passed = sp->retailClock() - clock0;
		check(passed >= 29800 && passed <= 30200,
			  stdFormat("mission clock: 10 s of real time = 30 game s (%lld ms)", (long long)passed)
				  .c_str());
		check(world.retailLightState().valid, "the world's light colours are set");
	}
	// Recruit screen VIEW on a pool recruit (r4_recruit3): Trevor's sheet, 245 Pts., and no
	// soldier entry is made for him
	{
		auto trevor = sp->recruitPreviewRPG("Trevor");
		check(trevor && trevor->str == 9 && trevor->xp == 1000 &&
				  sp->recruitPreviewPoints("Trevor") == 245 &&
				  !SinglePlayerMode::campaignState().soldiers.count("Trevor"),
			  "recruit VIEW: Trevor ST 9, 1000 XP, 245 Pts., not hired by viewing");
	}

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
	bool dose_left = false, addicted = false;
	for(auto &e : rpg.timed_effects) {
		dose_left |= e.isDose();
		addicted |= e.stage == TimedEffect::addiction_stage;
	}
	// The addiction roll (retail chance) depends on the shared RNG: an addicted soldier keeps
	// the addiction's penalties
	check(!dose_left && (addicted || (rpg.str == str && rpg.end == end && rpg.agi == agi)),
		  "Buffout ends after 24 game hours, stats restored");

	// Book: Zen and the Art of Piloting raises Pilot
	int pilot = rpg.skills[(int)SkillId::pilot];
	Item book = give("zen_and_piloting", ProtoId::other);
	sp->useRetailItem(actor, book, handled);
	check(handled && rpg.skills[(int)SkillId::pilot] > pilot, "Pilot book raises Pilot skill");

	// ui24: effective skills are not clamped (0x6088d0 adds the Modifiers, the skill formula
	// 0x60f320 clamps nothing; only a bought point stops at 300, 0x60a490)
	{
		SoldierRPG saved = rpg;
		struct Host : RetailEffectHost {
			void adjustHP(int) override {}
			float random() override { return 0.5f; }
		} host;
		ProtoIndex metal = findProto("metal_armour", ProtoId::armour);
		if(metal.isValid()) {
			auto &proto = static_cast<const ArmourProto &>(getProto(metal));
			syncEquipmentEffects(rpg, nullptr, host);
			int sneak = (int)SkillId::sneak;
			rpg.skills[sneak] = 10;
			syncEquipmentEffects(rpg, &proto, host);
			int worn = rpg.skills[sneak];
			syncEquipmentEffects(rpg, nullptr, host);
			check(worn == 10 + proto.effect("sneak") && worn < 0 && rpg.skills[sneak] == 10,
				  stdFormat("Metal Armour's Sneak %d: 10 %% -> %d %% worn, 10 %% off (no clamp)",
							proto.effect("sneak"), worn)
					  .c_str());
		}
		// Retail bug S8 (fixed): the Tesla Armour's rad resistance is only in its
		// Perks.radResistance field (20); Power Armour keeps its 30 (both fields 30)
		for(auto [id, want] : {std::pair<const char *, int>{"tesla_armour", 20}, {"power_armour", 30}}) {
			ProtoIndex index = findProto(id, ProtoId::armour);
			if(!index.isValid())
				continue;
			auto &proto = static_cast<const ArmourProto &>(getProto(index));
			syncEquipmentEffects(rpg, nullptr, host);
			int base = retailDerivedStats(rpg).rad_resist;
			syncEquipmentEffects(rpg, &proto, host);
			int worn = retailDerivedStats(rpg).rad_resist;
			syncEquipmentEffects(rpg, nullptr, host);
			check(worn - base == want, stdFormat("bugfix S8: %s gives +%d %% rad resistance (want %d)",
												 id, worn - base, want)
										   .c_str());
		}
		// A perk's flat bonus goes past 300 (Gambler +20 on 295 %)
		rpg.level = max(rpg.level, 30);
		rpg.pending_perk_points = max(rpg.pending_perk_points, 1);
		rpg.skills[(int)SkillId::gambling] = 295;
		if(sp->canChoosePerk("Gambler")) {
			sp->choosePerk("Gambler");
			check(rpg.skills[(int)SkillId::gambling] == 315, "Gambler +20 takes Gambling 295 % to 315 %");
		} else
			printf("  (Gambler not eligible here; skipped)\n");
		rpg = saved;
	}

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
	// The rest go too: the timed dynamite at the unit's feet would kill it in the next checks
	// (whose results then hung on the blast's random injuries)
	for(int n = 0; n < 8 && !sp->placedMines().empty(); n++)
		sp->disarmNearbyTrap();
	check(sp->placedMines().empty(), "the test's leftover traps are disarmed");

	failures += testRetailHandsAndInstances(world, *sp, actor, rpg);
	failures += testRetailUseChecks(world, actor, rpg);
	actor = world.refEntity<Actor>(ref);
	failures += testBugfixBfwItemsCampaign(world, *sp, actor);
	actor = world.refEntity<Actor>(ref);
	failures += testAi15AttackCheck(world, actor, rpg);
	actor = world.refEntity<Actor>(ref);
	failures += testAi16KickAndFlags(world, actor, *sp);
	actor = world.refEntity<Actor>(ref);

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

	if(map_name == "mission01.xml") {
		auto *observer = world->refEntity<Actor>(sp->pcAt(0)->entityRef());
		WorldViewer viewer(world, observer->ref());
		viewer.setSeeAll(true);
		viewer.update(1.0);
		int count = 0;
		Actor *first = nullptr;
		bool hidden = true;
		for(int n = 0; n < world->entityCount(); ++n) {
			auto *guard = world->refEntity<Actor>(n);
			if(!guard || guard->retailPlayer() != 22)
				continue;
			if(!first)
				first = guard;
			++count;
			const auto *spatial = world->refEntityDesc(n);
			hidden &= guard->dormancy() == Actor::Dormancy::deactivated &&
					  !viewer.isEntityShown(guard->ref()) && !observer->canSee(guard->ref()) &&
					  !observer->senses(guard->ref()) &&
					  !Flags::test(spatial->flags, Flags::actor | Flags::colliding);
		}
		check(count == 8 && hidden, "Eight authored sentries are hidden, undetectable and non-colliding");
		if(first) {
			TriggerOp activate;
			activate.name = "Player Move State - Stationary";
			activate.p1 = "player_22";
			sp->triggerVM().runAction(activate, *world, *sp);
			world->simulate(1.0 / 60.0);
			viewer.update(1.0);
			check(viewer.isEntityShown(first->ref()) &&
					  Flags::test(world->refEntityDesc(first->ref().index())->flags,
								  Flags::actor | Flags::colliding),
				  "Script activation restores the actor and its collision");
		}
	}

	// Retail bug A14 fixed: a squad hit on an AI unit lowers its team's alignment towards the
	// squad (0x54bb73 -> 0x502200) only when it does damage (retail: every damage event, so a
	// 0-damage hit made a neutral team hostile for good)
	{
		auto w = makeWorld();
		auto *wsp = dynamic_cast<SinglePlayerMode *>(w->gameMode());
		const auto &rel = w->factions();
		const PlayableCharacter *pc = wsp ? wsp->pcAt(0) : nullptr;
		Actor *victim = nullptr;
		for(int n = 0; n < w->entityCount() && pc && !victim; n++)
			if(auto *a = w->refEntity<Actor>(n);
			   a && !a->isDead() && !wsp->isMissionPC(a->ref()) && a->retailTeam() >= 0 &&
			   a->retailTeam() != rel.squadTeam() && a->factionId() != neutral_faction_id &&
			   rel.alignmentTowards(a->retailTeam(), rel.squadTeam()) > -10 &&
			   a->hitPoints() > 20)
				victim = a;
		check(victim != nullptr, "map has an AI unit to hit");
		if(victim) {
			int team = victim->retailTeam(), before = rel.alignmentTowards(team, rel.squadTeam());
			victim->onImpact(DamageType::bullet, 0.0f, float3(0.0f, 0.0f, 0.0f), pc->entityRef());
			check(rel.alignmentTowards(team, rel.squadTeam()) == before,
				  format("0-damage hit on team %: alignment stays %", rel.teamName(team), before));
			victim->onImpact(DamageType::bullet, 8.0f, float3(0.0f, 0.0f, 0.0f), pc->entityRef(),
							 0.0f, 1.0f);
			check(rel.alignmentTowards(team, rel.squadTeam()) ==
					  game::retailAlignmentChange(before, game::retail_alignment_damage),
				  format("8-damage hit: alignment % -> %", before,
						 rel.alignmentTowards(team, rel.squadTeam())));
		}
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
// Retail bunker vehicles (FINDINGS R5.1, R6.4): no shared motor pool; arriving in a vehicle
// places it by the retail formation slot + ring search (0x4f6720, veh17) with the riders inside,
// the member on foot beside it, and the vehicle facing away from the spawn. Hits on the vehicle never hurt the crew (0x588d90); when it
// is destroyed the crew is ejected unhurt.
int testBunkerVehicles(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-70s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &camp = SinglePlayerMode::campaignState();
	camp.vehicle = "None (On Foot)";
	camp.bunker_vehicles.clear();
	auto vehicleZones = [](World &w) {
		vector<const Trigger *> out;
		for(int n = 0; n < w.entityCount(); n++)
			if(const Trigger *tr = w.refEntity<Trigger>(n);
			   tr && tr->classId() == TriggerClassId::vehicle_zone && tr->isActive())
				out.push_back(tr);
		return out;
	};
	float3 spawn;
	string key;
	{
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		key = toLower(string(world->mapName()));
		const Trigger *sp_zone = nullptr;
		for(int n = 0; n < world->entityCount() && !sp_zone; n++)
			if(const Trigger *tr = world->refEntity<Trigger>(n);
			   tr && tr->classId() == TriggerClassId::spawn_zone)
				sp_zone = tr;
		if(!sp_zone) {
			check(false, "map has a spawn zone");
			return failures;
		}
		FBox sb = sp_zone->boundingBox();
		spawn = float3(sb.center().x, sb.min().y, sb.center().z);
		check(vehicleZones(*world).empty(), "on foot: no vehicle in the bunker (no motor pool)");
	}

	// Arrivals of the measured 3-man squads (retail6 R6.4, FINDINGS R5.1): the members, then the
	// vehicle, take the formation slot of their list index (vehicle = slot 3); riders stay
	// inside, the member on foot goes through the ring search from slot 2 before the vehicle,
	// and 0x505c20 tests sprite boxes (Buggy 16, Scout 18, Hummer 21, Tank / APC 22, walker 3).
	// Positions are retail (x, z) offsets from SinglePlayerSpawn; FreeFT = (-4 z, -4 x).
	auto freeftOffset = [](float rx, float rz) { return float3(-rz * 4.0f, 0.0f, -rx * 4.0f); };
	struct Arrival {
		shared_ptr<World> world;
		SinglePlayerMode *sp = nullptr;
	};
	auto arrive = [&](const char *type, Maybe<float2> apc_at) {
		camp.squad_roster = {"Rex", "Farsight", "Stitch"};
		camp.vehicle = type;
		camp.vehicle_angle = 0.0f;
		camp.vehicle_hp = 0;
		camp.bunker_vehicles.clear();
		if(apc_at) {
			BunkerVehicle apc;
			apc.type = "APC";
			apc.pos = spawn + freeftOffset(apc_at->x, apc_at->y);
			apc.hp = 200;
			camp.bunker_vehicles[key].push_back(apc);
		}
		Arrival out;
		out.world = make_shared<World>(map_name, World::Mode::single_player);
		out.world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		out.sp = dynamic_cast<SinglePlayerMode *>(out.world->gameMode());
		return out;
	};
	auto near = [](const float3 &a, const float3 &b) {
		return std::abs(a.x - b.x) < 0.01f && std::abs(a.z - b.z) < 0.01f;
	};
	auto checkArrival = [&](const char *type, Maybe<float2> apc_at, float2 veh_at,
							Maybe<float2> walker_at, const char *what) {
		auto arr = arrive(type, apc_at);
		const auto &v = arr.sp->vehicleState();
		float3 want = spawn + freeftOffset(veh_at.x, veh_at.y);
		bool ok = v.active && near(v.pos, want);
		// heading: away from the spawn point (0x717860 on pos - spawn)
		float3 d = v.pos - spawn;
		ok = ok && std::abs(angleDistance(v.dir_angle, vectorToAngle(normalize(float2(d.x, d.z))))) <
					   1e-3f;
		string walker = "none";
		int walkers = 0;
		for(int i = 0; i < arr.sp->pcCount(); i++) {
			const PlayableCharacter *pc = arr.sp->pcAt(i);
			const SoldierRPG *rpg = pc ? arr.sp->soldierRPGForEntity(pc->entityRef()) : nullptr;
			const Actor *a = pc ? arr.world->refEntity<Actor>(pc->entityRef()) : nullptr;
			if(!rpg || !a || rpg->in_vehicle)
				continue;
			walkers++;
			float3 o = a->pos() - spawn;
			walker = format("%% (% %)", walker == "none" ? "" : walker + " + ",
							pc->character().name(), -o.z / 4.0f, -o.x / 4.0f);
			if(walker_at)
				ok = ok && near(a->pos(), spawn + freeftOffset(walker_at->x, walker_at->y));
		}
		ok = ok && walkers == (walker_at ? 1 : 0);
		float3 o = v.pos - spawn;
		check(ok, format("% %: % lands at (% %) facing % deg, on foot: % (want % %)", type,
						 what, type, -o.z / 4.0f, -o.x / 4.0f, v.dir_angle * 180.0f / pi, walker,
						 veh_at.x, veh_at.y));
	};
	// Empty bunker (R5.1, R6.4 B02). Retail bug E4 fixed: the slot itself is tested first, so
	// the APC / Hummer / Tank land on slot 3, (-1.5, 0) (retail: the first ring-1 cell,
	// (-1.75, -0.25)); Scout / Buggy keep retail's spots (the member on foot is in the slot)
	checkArrival("APC", none, float2(-1.5f, 0.0f), none, "empty bunker");
	checkArrival("Hummer", none, float2(-1.5f, 0.0f), none, "empty bunker");
	checkArrival("Tank", none, float2(-1.5f, 0.0f), none, "empty bunker");
	checkArrival("Scout", none, float2(-2.25f, 0.75f), float2(-1.0f, -1.75f), "empty bunker");
	checkArrival("Buggy", none, float2(-2.0f, 0.5f), float2(-1.0f, -1.75f), "empty bunker");
	// Bunker Alpha with its APC parked or moved (R6.4: measured in B01 only)
	if(key.find("bunker01") != string::npos) {
		float2 parked(-1.75f, -0.25f);
		checkArrival("Buggy", parked, float2(3.0f, -4.5f), float2(-2.5f, -3.25f), "APC parked");
		checkArrival("Scout", parked, float2(3.25f, -4.75f), float2(-2.5f, -3.25f), "APC parked");
		checkArrival("Hummer", parked, float2(3.75f, -5.25f), none, "APC parked");
		checkArrival("Tank", parked, float2(3.75f, -5.25f), none, "APC parked");
		struct Moved {
			float2 apc, buggy, walker;
		};
		for(auto m : {Moved{{0.25f, -0.25f}, {-4.5f, -1.0f}, {-2.5f, -3.25f}},
					  Moved{{2.25f, -0.25f}, {-2.5f, 0.5f}, {-1.0f, -1.75f}},
					  Moved{{6.25f, -0.25f}, {-2.0f, 0.5f}, {-1.0f, -1.75f}},
					  Moved{{-5.75f, -0.25f}, {-1.0f, 0.5f}, {-1.0f, -1.75f}},
					  Moved{{-1.75f, 1.75f}, {-4.5f, -3.0f}, {-1.0f, -1.75f}},
					  Moved{{-1.75f, 3.75f}, {-3.5f, -2.0f}, {-1.0f, -1.75f}},
					  Moved{{-1.75f, -2.25f}, {-4.0f, 2.5f}, {1.5f, -3.75f}},
					  Moved{{-1.75f, -4.25f}, {-2.75f, 1.25f}, {-1.25f, -1.0f}},
					  Moved{{-1.75f, -8.25f}, {-2.0f, 0.5f}, {-1.0f, -1.75f}}})
			checkArrival("Buggy", m.apc, m.buggy, m.walker,
						 format("APC at (% %)", m.apc.x, m.apc.y).c_str());
	}
	camp.squad_roster = {"Rex"};
	camp.vehicle = "None (On Foot)";
	camp.bunker_vehicles.clear();

	// APC parked on the arrival spot; the squad arrives in the Buggy
	float ax = 0, az = 0;
	retailBunkerArrivalOffset(false, ax, az);
	BunkerVehicle apc;
	apc.type = "APC";
	apc.pos = spawn + float3(ax, 0.0f, az);
	apc.hp = 200;
	camp.bunker_vehicles[key].push_back(apc);
	camp.vehicle = "Buggy";
	camp.vehicle_angle = 1.25f;
	camp.vehicle_hp = 40;
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	auto zones = vehicleZones(*world);
	const Trigger *apc_zone = nullptr;
	for(auto *z : zones)
		if(SinglePlayerMode::canonicalVehicleType(z->tag()) == "APC")
			apc_zone = z;
	check(zones.size() == 1 && apc_zone && apc_zone->vehicleHP() == 200,
		  "the APC parked in this bunker is back, with its own HP");
	const auto &veh = sp->vehicleState();
	check(veh.active && SinglePlayerMode::canonicalVehicleType(veh.type) == "Buggy" &&
			  veh.hp == 40,
		  "arrives in the Buggy (HP kept from the previous map)");
	FBox buggy_box(veh.pos - float3(6, 0, 6), veh.pos + float3(6, 12, 6));
	check(apc_zone && !areOverlapping(buggy_box, apc_zone->boundingBox()),
		  format("Buggy pushed off the APC's spot (offset % % from the spawn)", veh.pos.x - spawn.x,
				 veh.pos.z - spawn.z));
	int inside = 0;
	for(int i = 0; i < sp->pcCount(); i++)
		if(const PlayableCharacter *pc = sp->pcAt(i))
			if(const SoldierRPG *rpg = sp->soldierRPGForEntity(pc->entityRef()))
				inside += rpg->in_vehicle;
	check(inside > 0 && inside == int(veh.passenger_pcs.size()), "the squad is still inside");

	// Leaving: both vehicles stay in this bunker only
	camp.bunker_vehicles.clear();
	sp->syncSquadToCampaignState();
	auto it = camp.bunker_vehicles.find(key);
	check(it != camp.bunker_vehicles.end() && it->second.size() == 1 &&
			  SinglePlayerMode::canonicalVehicleType(camp.vehicle) == "Buggy",
		  "leaving in the Buggy: the APC stays recorded in this bunker only");

	// Hits on the vehicle: the crew takes nothing; destroyed: ejected unhurt
	const PlayableCharacter *pc = sp->pcAt(veh.passenger_pcs.empty() ? 0 : veh.passenger_pcs[0]);
	Actor *crew = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
	if(crew) {
		int hp = crew->hitPoints(), vhp = veh.hp;
		crew->onImpact(DamageType::bullet, 15.0f, float3(), EntityRef());
		check(crew->hitPoints() == hp && veh.hp < vhp,
			  format("a hit on the Buggy: vehicle % -> % HP, crew unhurt", vhp, veh.hp));
		crew->onImpact(DamageType::bullet, 5000.0f, float3(), EntityRef());
		const SoldierRPG *rpg = sp->soldierRPGForEntity(crew->ref());
		check(!veh.active && rpg && !rpg->in_vehicle && crew->hitPoints() == hp && !crew->isDead(),
			  "destroyed: the crew is ejected unhurt");
	}
	camp.bunker_vehicles.clear();
	camp.vehicle = "None (On Foot)";
	return failures;
}

// fin20: a player's attack command on a target out of reach (BOS.exe 0x546760). A melee weapon
// (mode range in (0.5, 3.0) retail tiles) first makes one move (0x546100 -> vfunc 0x464, run =
// the command's run bit) to where the target stands at the click, then the queued attack
// (0x54a610) runs; the move does not follow the target. Any other weapon is refused out of
// range (0x54a980 -> 0x610d20 flag 0x10000000).
int testFin20AttackCommand(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-70s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	state = CampaignState();
	state.combat_mode = CombatMode::ctb;
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
	Actor *actor = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
	Actor *target = nullptr;
	for(int n = 0; actor && n < world->entityCount(); n++) {
		Actor *a = world->refEntity<Actor>(n);
		if(a && a != actor && !a->isDead() && !(a->flags() & Flags::inactive) &&
		   !sp->isValidIndex(sp->findPC(a->ref())) &&
		   (!target || distance(a->pos(), actor->pos()) < distance(target->pos(), actor->pos())))
			target = a;
	}
	if(!actor || !target) {
		check(false, "a squad member and a map unit");
		state = saved_state;
		return failures;
	}
	EntityRef ref = actor->ref(), tref = target->ref();
	auto step = [&](int n) {
		for(int i = 0; i < n; i++)
			world->simulate(1.0 / 60.0);
		actor = world->refEntity<Actor>(ref);
		target = world->refEntity<Actor>(tref);
	};
	// Isolate one actor's movement from the companions at the spawn.
	for(int p = 1; p < sp->pcCount(); ++p)
		if(auto *companion = world->refEntity<Actor>(sp->pcAt(p)->entityRef()))
			companion->deactivate();
	step(1);
	// keep the target still and out of the fight
	target->setFactionId(0);
	target->setOrder(POrder(new IdleOrder()), true);
	auto placeTarget = [&](float tiles) {
		for(int dir = 0; dir < 16; dir++) {
			float ang = dir * 2.0f * 3.14159265f / 16.0f;
			float3 want = actor->pos() + float3(std::cos(ang), 0.0f, std::sin(ang)) * tiles *
											 world_units_per_retail_tile;
			int3 spot;
			if(!world->findClosestPos(spot, (int3)actor->pos(),
									  IBox(int3(want), int3(want) + int3(1, 1, 1)), actor->ref()))
				continue;
			if(std::abs(distance(float3(spot), actor->pos()) - tiles * world_units_per_retail_tile) >
			   world_units_per_retail_tile)
				continue;
			target->setPos(float3(spot));
			target->fixPosition();
			Path route;
			if(!world->findPath(route, int3(actor->pos()), int3(target->pos()), ref) ||
			   route.empty())
				continue;
			return true;
		}
		return false;
	};
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	inv.unequipHand(0);
	inv.unequipHand(1);
	inv.setActiveHand(0);
	if(SoldierRPG *rpg = sp->soldierRPGForEntity(ref))
		rpg->ap = rpg->max_ap = 100.0f;
	float reach = actor->inventory().weapon().proto().retailModeRangeTiles(
		*actor->validateAttackMode(none));
	check(retailCommandApproaches(reach),
		  format("punch Maximum Range % tiles: in the melee window (0.5, 3.0)", reach));
	check(placeTarget(6.0f), "target put 6 tiles away");
	float3 spot0 = target->pos();
	auto command = [&](bool run) {
		auto *order = new AttackOrder(none, tref);
		order->m_player_command = true;
		order->m_command_run = run;
		world->sendOrder(order, ref);
	};
	command(false);
	for(int tick = 0; tick < 30 && !actor->isAttackApproach(); ++tick)
		step(1);
	check(actor->isAttackApproach() && !actor->retailRunFlag(),
		  "punch, out of reach: one move (walking: run bit 0) with the attack queued");
	// the target steps 6 tiles further: the move keeps going to where it stood at the click
	float3 start = actor->pos();
	// Let the first walking step occur before moving the fixture target.
	// This also lets the world refresh the target's teleported spatial entry.
	for(int tick = 0; tick < 60 && actor->isAttackApproach() && actor->pos() == start; ++tick)
		step(1);
	check(placeTarget(12.0f), "target moves on to 12 tiles");
	float3 spot1 = target->pos();
	for(int i = 0; i < 1200 && actor->isAttackApproach(); i++)
		step(1);
	float d0 = distance(actor->pos(), spot0), d1 = distance(actor->pos(), spot1);
	check(!actor->isAttackApproach() && d0 < d1 && d0 < 3.0f * world_units_per_retail_tile &&
			  actor->currentOrder() != OrderTypeId::attack,
		  format("the move ends by the click spot (% from it, % from the target), no tracking; "
				 "the attack out of reach is refused (moved % units)",
				 d0, d1, distance(start, actor->pos())));
	// a running command sets the run flag (0x55d808 via the command's run bit)
	command(true);
	for(int tick = 0; tick < 30 && !actor->isAttackApproach(); ++tick)
		step(1);
	bool can_run = actor->proto().simpleAnimId(Action::run, actor->stance()) != -1;
	check(actor->isAttackApproach() && actor->retailRunFlag() == can_run,
		  "run bit 1: the approach runs (when the unit can run)");
	actor->setOrder(POrder(new IdleOrder()), true);
	step(2);

	// A ranged weapon out of range: no approach, the command is refused
	ProtoIndex pidx = findProto("mp5", ProtoId::weapon);
	if(pidx.isValid()) {
		int wid = inv.add(Item(pidx), 1);
		inv.equipHand(wid, 0, 1);
		inv.setActiveHand(0);
		float range = actor->inventory().weapon().proto().retailModeRangeTiles(
			*actor->validateAttackMode(none));
		check(!retailCommandApproaches(range),
			  format("MP5 Maximum Range % tiles: outside the window", range));
		float tiles = range + 6.0f;
		if(placeTarget(tiles)) {
			float3 before = actor->pos();
			command(true);
			step(3);
			check(!actor->isAttackApproach() && actor->currentOrder() != OrderTypeId::track &&
					  actor->currentOrder() != OrderTypeId::attack &&
					  distance(before, actor->pos()) < 0.5f,
				  format("MP5, target % tiles away: refused, no move", tiles));
		} else
			check(false, "a spot beyond MP5 range");
	} else
		check(false, "mp5 proto");
	state = saved_state;
	return failures;
}

// fin21: the attack command's refusal message, AP refund and the TB approach AP (BOS.exe
// 0x545a80 -> 0x54a410 -> 0x624cf0 message, 0x55ba20 step AP, 0x54a980 AP check at the attack)
// fin22: Alt-click move reserve (0x49c730 flag 0x40 -> 0x631610 +0x17 bit 2 -> 0x546100 sets
// +0x102f to the active weapon mode's AP; 0x55ba20 stops a TB / ITB move before the AP drop below
// it; without the reserve the move walks until the AP run out)
int testFin22MoveReserve(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-70s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	state = CampaignState();
	state.combat_mode = CombatMode::turn_based;
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	state.combat_mode = CombatMode::turn_based;
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
	Actor *actor = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
	SoldierRPG *rpg = actor ? sp->soldierRPGForEntity(actor->ref()) : nullptr;
	const NaviMap *navi = actor ? world->naviMap(actor->ref()) : nullptr;
	int3 far_target;
	if(!actor || !rpg || !navi || !pickReachableTarget(*navi, (int3)actor->pos(), far_target)) {
		check(false, "a squad member and a far walkable spot");
		state = saved_state;
		return failures;
	}
	EntityRef ref = actor->ref();
	Actor *far_hostile = nullptr;
	for(int n = 0; n < world->entityCount(); n++) {
		Actor *a = world->refEntity<Actor>(n);
		if(a && !a->isDead() && a->factionId() > 0 &&
		   (!far_hostile || distance(a->pos(), actor->pos()) > distance(far_hostile->pos(), actor->pos())))
			far_hostile = a;
	}
	if(far_hostile)
		sp->engageForTest(far_hostile->ref());
	for(int i = 0; i < 2; i++)
		world->simulate(1.0 / 60.0);
	actor = world->refEntity<Actor>(ref);
	check(sp->combatMode() == CombatMode::turn_based && sp->isTurnBasedPlayerTurn(),
		  "TB combat, the player's turn");

	// fin23: every step is paid as it is taken (0x55ba20); the click only refuses a move no
	// step of which can be paid. Each case walks from where the last one stopped.
	float reserve = float(sp->weaponAPCost(actor, AttackMode::single, 0));
	int3 target;
	Path path;
	float cost = 0.0f;
	auto pickWalk = [&]() {
		actor = world->refEntity<Actor>(ref);
		for(int tries = 0; tries < 8; tries++) {
			if(!pickReachableTarget(*navi, (int3)actor->pos(), target))
				continue;
			if(world->findPath(path, int3(actor->pos()), target, ref) && !path.empty() &&
			   path.length() > 3.0f * world_units_per_retail_tile) {
				cost = sp->movementAPCost(ref, path.length());
				return true;
			}
		}
		return false;
	};
	auto send = [&](float res) {
		auto *move = new MoveOrder(target, false);
		move->m_ap_reserve = res;
		world->sendOrder(move, ref);
		// fin26: the walk starts after the command's reaction delay (0x104b), if any
		for(int i = 0; i < 60 && actor->hasPendingOrders(); i++)
			world->simulate(1.0 / 60.0);
	};
	auto run = [&](int frames) {
		for(int i = 0; i < frames; i++) {
			world->simulate(1.0 / 60.0);
			actor = world->refEntity<Actor>(ref);
			if(actor && actor->currentOrder() != OrderTypeId::move && !actor->hasPendingOrders() && i > 3)
				break;
		}
	};
	// the AP of one frame's walk at most (the step that is paid when the AP run out)
	float frame_ap = sp->movementAPCost(ref, actor->proto().actor->speeds[0] / 60.0f + 1.0f);
	check(reserve > 0.0f && frame_ap > 0.0f && frame_ap < 0.5f,
		  format("the weapon mode's AP (reserve) %, a frame's step % AP", reserve, frame_ap));

	// 1. AP for the walk and the reserve: the AP go down step by step, the whole walk is paid
	if(pickWalk()) {
		float ap0 = cost + reserve + 1.0f;
		rpg->ap = ap0;
		send(reserve);
		for(int i = 0; i < 20; i++)
			world->simulate(1.0 / 60.0);
		float mid = rpg->ap;
		check(mid < ap0 - 0.05f && mid > ap0 - cost + 0.5f,
			  format("walking: % of % AP paid so far, not the whole % up front", ap0 - mid, ap0, cost));
		run(60 * 30);
		check(distance(actor->pos(), float3(target)) < 2.0f && fabsf(rpg->ap - (ap0 - cost)) < 0.3f,
			  format("arrived, % AP paid for a % AP walk", ap0 - rpg->ap, cost));
	} else
		check(false, "a walk (1)");

	// 2. Alt: the walk stops before the AP drop below the weapon mode's AP
	if(pickWalk()) {
		float3 start = actor->pos();
		rpg->ap = reserve + cost * 0.5f;
		send(reserve);
		run(60 * 30);
		check(rpg->ap >= reserve && rpg->ap < reserve + frame_ap + 1e-3f &&
				  distance(actor->pos(), start) > 2.0f &&
				  distance(actor->pos(), float3(target)) > 3.0f,
			  format("Alt: stops short of the click with % AP kept (the weapon's %)", rpg->ap,
					 reserve));
	} else
		check(false, "a walk (2)");

	// 3. No reserve: the walk goes on until the AP are gone
	if(pickWalk()) {
		float3 start = actor->pos();
		rpg->ap = cost * 0.25f;
		send(0.0f);
		run(60 * 30);
		check(rpg->ap == 0.0f && distance(actor->pos(), start) > 1.0f &&
				  distance(actor->pos(), float3(target)) > 3.0f,
			  "no Alt: walks until the AP are 0, stops short");
	} else
		check(false, "a walk (3)");

	// 4. Interrupted (the Stop button / BACKSPACE, a recoil from a hit): the AP of the steps
	// not taken are kept
	for(int variant = 0; variant < 2; variant++) {
		if(!pickWalk()) {
			check(false, "a walk (4)");
			continue;
		}
		float ap0 = cost + 1.0f;
		rpg->ap = ap0;
		send(0.0f);
		for(int i = 0; i < 30; i++)
			world->simulate(1.0 / 60.0);
		actor = world->refEntity<Actor>(ref);
		if(variant == 0)
			actor->setOrder(POrder(new IdleOrder()), true);
		else
			actor->setOrder(POrder(new GetHitOrder(false)), true);
		run(60 * 3);
		float paid = ap0 - rpg->ap;
		for(int i = 0; i < 30; i++)
			world->simulate(1.0 / 60.0);
		check(paid > 0.05f && paid < cost - 1.0f && fabsf(ap0 - rpg->ap - paid) < 1e-4f,
			  format("%: % AP paid of a % AP walk, the rest kept",
					 variant == 0 ? "stopped" : "hit", paid, cost));
	}

	// 5. Blocked by a unit stepping into the path: the blocked step is not paid, the rest kept
	if(pickWalk()) {
		Actor *blocker = nullptr;
		for(int n = 0; n < world->entityCount() && !blocker; n++) {
			Actor *a = world->refEntity<Actor>(n);
			if(a && a != actor && !a->isDead() && a != far_hostile &&
			   !sp->isValidIndex(sp->findPC(a->ref())))
				blocker = a;
		}
		if(blocker) {
			PathPos pp;
			path.follow(pp, min(path.length() * 0.6f, 4.0f * world_units_per_retail_tile));
			float ap0 = cost + 1.0f;
			rpg->ap = ap0;
			send(0.0f);
			for(int i = 0; i < 3; i++)
				world->simulate(1.0 / 60.0);
			blocker->setPos(path.pos(pp));
			blocker->setOrder(POrder(new IdleOrder()), true);
			run(60 * 20);
			float paid = ap0 - rpg->ap;
			float walked = sp->movementAPCost(ref, distance(path.pos(PathPos()), actor->pos()));
			check(actor->currentOrder() != OrderTypeId::move && distance(actor->pos(), float3(target)) > 3.0f &&
					  paid < cost - 1.0f && paid > 0.05f && paid < walked + 1.0f,
				  format("blocked on the way: % AP paid (% for the distance), the rest kept", paid,
						 walked));
		} else
			check(false, "a unit to block the path");
	} else
		check(false, "a walk (5)");

	// 6. Saved in the middle of a walk: the save holds the AP paid so far (orders are not saved)
	if(pickWalk()) {
		const string slot = "fin23_move_check";
		float ap0 = cost + 1.0f;
		rpg->ap = ap0;
		send(0.0f);
		for(int i = 0; i < 40; i++)
			world->simulate(1.0 / 60.0);
		float at_save = rpg->ap;
		check(SinglePlayerMode::saveCampaignSlot(slot, map_name), "a save in the middle of a walk");
		auto keep = state;
		string loaded_map;
		check(SinglePlayerMode::loadCampaignSlot(slot, loaded_map) && loaded_map == map_name,
			  "the save loads");
		auto it = state.soldiers.find(pc->character().name());
		if(it == state.soldiers.end())
			for(auto &[k, v] : state.soldiers)
				printf("  (loaded soldier '%s')\n", k.c_str());
		check(it != state.soldiers.end() && fabsf(it->second.ap - at_save) < 1e-3f &&
				  at_save > ap0 - cost + 0.5f && at_save < ap0,
			  format("loaded AP % (% paid of a % AP walk, the rest kept)",
					 it != state.soldiers.end() ? it->second.ap : -1.0f, ap0 - at_save, cost));
		state = keep;
		rpg = sp->soldierRPGForEntity(ref); // the map was replaced
		std::error_code ec;
		std::filesystem::remove(saveFilePath(slot), ec);
	} else
		check(false, "a walk (6)");

	// 7. The click refuses only a move no step of which can be paid
	rpg->ap = reserve;
	check(!sp->canStartMove(ref, 8.0f, reserve) && sp->canStartMove(ref, 8.0f, 0.0f),
		  "Alt with only the reserve: \"Not enough AP to move\"; without Alt it walks");
	rpg->ap = 0.0f;
	check(!sp->canStartMove(ref, 8.0f, 0.0f), "0 AP: \"Not enough AP to move\"");
	// CTB: moves cost nothing, the reserve does nothing
	state.combat_mode = CombatMode::ctb;
	rpg->ap = 1.0f;
	check(sp->canStartMove(ref, 80.0f, reserve) && sp->payMoveStep(ref, 8.0f, reserve) &&
			  rpg->ap == 1.0f,
		  "CTB: the whole move, nothing charged");
	state = saved_state;
	return failures;
}

int testFin21AttackCommand(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-70s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	state = CampaignState();
	state.combat_mode = CombatMode::turn_based;
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	state.combat_mode = CombatMode::turn_based;
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
	Actor *actor = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
	Actor *target = nullptr;
	for(int n = 0; actor && n < world->entityCount(); n++) {
		Actor *a = world->refEntity<Actor>(n);
		if(a && a != actor && !a->isDead() && !sp->isValidIndex(sp->findPC(a->ref())) &&
		   (!target || distance(a->pos(), actor->pos()) < distance(target->pos(), actor->pos())))
			target = a;
	}
	SoldierRPG *rpg = actor ? sp->soldierRPGForEntity(actor->ref()) : nullptr;
	if(!actor || !target || !rpg) {
		check(false, "a squad member and a map unit");
		state = saved_state;
		return failures;
	}
	EntityRef ref = actor->ref(), tref = target->ref();
	auto step = [&](int n) {
		for(int i = 0; i < n; i++)
			world->simulate(1.0 / 60.0);
		actor = world->refEntity<Actor>(ref);
		target = world->refEntity<Actor>(tref);
	};
	target->setFactionId(0);
	target->setOrder(POrder(new IdleOrder()), true);
	// TB applies in combat only: engage a far hostile so the player turn lasts
	Actor *far_hostile = nullptr;
	for(int n = 0; n < world->entityCount(); n++) {
		Actor *a = world->refEntity<Actor>(n);
		if(a && a != target && !a->isDead() && a->factionId() > 0 &&
		   (!far_hostile || distance(a->pos(), actor->pos()) > distance(far_hostile->pos(), actor->pos())))
			far_hostile = a;
	}
	if(far_hostile)
		sp->engageForTest(far_hostile->ref());
	step(2);
	check(far_hostile && sp->combatMode() == CombatMode::turn_based && sp->isTurnBasedPlayerTurn(),
		  "TB combat, the player's turn");
	auto placeTarget = [&](float tiles) {
		for(int dir = 0; dir < 16; dir++) {
			float ang = dir * 2.0f * 3.14159265f / 16.0f;
			float3 want = actor->pos() + float3(std::cos(ang), 0.0f, std::sin(ang)) * tiles *
											 world_units_per_retail_tile;
			int3 spot;
			if(!world->findClosestPos(spot, (int3)actor->pos(),
									  IBox(int3(want), int3(want) + int3(1, 1, 1)), actor->ref()))
				continue;
			if(std::abs(distance(float3(spot), actor->pos()) - tiles * world_units_per_retail_tile) >
			   world_units_per_retail_tile)
				continue;
			target->setPos(float3(spot));
			target->fixPosition();
			target->setOrder(POrder(new IdleOrder()), true);
			return true;
		}
		return false;
	};
	auto command = [&](bool deferred_ap) {
		auto *order = new AttackOrder(none, tref);
		order->m_player_command = true;
		order->m_command_ap = deferred_ap;
		world->sendOrder(order, ref);
	};
	auto saw = [&](const char *text) {
		bool found = false;
		for(auto &msg : combat_text::drainMessages())
			found |= msg.text == text && msg.cls == combat_text::MsgClass::status;
		return found;
	};
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	rpg->max_ap = 100.0f;
	float max_ap = 0.0f;
	{
		float keep = rpg->ap;
		rpg->ap = 1000.0f;
		sp->refundCommandAttackAP(ref, 0.5f); // capped at the effective maximum
		max_ap = rpg->ap;
		rpg->ap = keep;
	}

	// 1. MP5 out of range: refused with combat.txt CombatFailBadRange, the click's AP come back
	ProtoIndex pidx = findProto("mp5", ProtoId::weapon);
	if(pidx.isValid()) {
		int wid = inv.add(Item(pidx), 1);
		inv.equipHand(wid, 0, 1);
		inv.setActiveHand(0);
		ProtoIndex ball = findProto("9mm_ball", ProtoId::ammo);
		if(ball.isValid())
			inv.equip(inv.add(Item(ball), 30), 30);
		check(inv.ammo().count > 0, "MP5 loaded (no refusal for ammo)");
		AttackMode mode = *actor->validateAttackMode(none);
		float range = actor->inventory().weapon().proto().retailModeRangeTiles(mode);
		float cost = float(sp->weaponAPCost(actor, mode, sp->aimZone(actor)));
		if(placeTarget(range + 6.0f)) {
			combat_text::drainMessages();
			rpg->ap = 20.0f; // the click charged `cost` already
			command(false);
			step(3);
			check(saw("Target out of range."),
				  "MP5 out of range: \"Target out of range.\" in the message window (Few+)");
			check(std::abs(rpg->ap - min(max_ap, 20.0f + cost)) < 0.01f,
				  format("MP5 refused: the click's % AP given back (AP %)", cost, rpg->ap));
		} else
			check(false, "a spot beyond MP5 range");
		inv.unequipHand(0);
	} else
		check(false, "mp5 proto");
	inv.unequipHand(1);
	inv.setActiveHand(0);
	actor->setOrder(POrder(new IdleOrder()), true);
	step(2);

	AttackMode punch = *actor->validateAttackMode(none);
	float punch_ap = float(sp->weaponAPCost(actor, punch, sp->aimZone(actor)));
	// The approach move's cost as AttackOrder computes it
	auto approachCost = [&]() {
		int3 dest;
		if(!world->findClosestPos(dest, int3(actor->pos()), encloseIntegral(target->boundingBox()),
								  ref))
			return -1.0f;
		float walk = retailGridPathLength(float(dest.x) - actor->pos().x,
										  float(dest.z) - actor->pos().z);
		Path path;
		if(world->findPath(path, int3(actor->pos()), dest, ref) && !path.empty())
			walk = max(walk, path.length());
		return sp->movementAPCost(ref, walk);
	};

	// 2. TB, AP for move and attack: the walk is paid, then the punch (0x54a980)
	if(placeTarget(6.0f)) {
		float move_ap = approachCost();
		rpg->ap = 60.0f;
		combat_text::drainMessages();
		command(true);
		step(12);
		check(actor->isAttackApproach() && rpg->ap < 60.0f && rpg->ap > 60.0f - move_ap + 0.5f,
			  format("TB approach: the walk is paid step by step (% AP walk, AP now %)", move_ap,
					 rpg->ap));
		float after_move = rpg->ap;
		for(int i = 0; i < 1200 && actor->isAttackApproach(); i++) {
			after_move = rpg->ap;
			step(1);
		}
		check(std::abs(after_move - (60.0f - move_ap)) < 0.4f,
			  format("the walk paid on arrival: % AP (% priced)", 60.0f - after_move, move_ap));
		step(2);
		check(std::abs(rpg->ap - (after_move - punch_ap)) < 0.01f,
			  format("then the queued punch pays its % AP (AP %)", punch_ap, rpg->ap));
	} else
		check(false, "target 6 tiles away (2)");
	actor->setOrder(POrder(new IdleOrder()), true);
	step(2);

	// 3. TB, AP for the move only: it arrives, the punch is refused (CombatFailBadAP)
	if(placeTarget(6.0f)) {
		float move_ap = approachCost();
		float left = max(0.0f, punch_ap - 1.0f);
		rpg->ap = move_ap + left;
		combat_text::drainMessages();
		command(true);
		step(2);
		for(int i = 0; i < 1200 && actor->isAttackApproach(); i++)
			step(1);
		step(2);
		check(saw("Need more action points.") && rpg->ap < punch_ap &&
				  std::abs(rpg->ap - left) < 0.5f &&
				  actor->currentOrder() != OrderTypeId::attack,
			  format("AP for the walk only: punch refused, \"Need more action points.\" (AP %)",
					 rpg->ap));
	} else
		check(false, "target 6 tiles away (3)");
	actor->setOrder(POrder(new IdleOrder()), true);
	step(2);

	// 4. TB, AP short of the walk: the unit walks until the AP run out, then the punch is
	// refused out of range
	if(placeTarget(8.0f)) {
		float move_ap = approachCost();
		float3 start = actor->pos();
		float dist0 = distance(actor->boundingBox(), target->boundingBox());
		rpg->ap = move_ap * 0.4f;
		combat_text::drainMessages();
		command(true);
		step(2);
		for(int i = 0; i < 1200 && actor->isAttackApproach(); i++)
			step(1);
		check(rpg->ap == 0.0f, format("AP for 0.4 of the walk (% of %): all spent on the move",
									  move_ap * 0.4f, move_ap));
		step(2);
		float dist1 = distance(actor->boundingBox(), target->boundingBox());
		check(dist1 < dist0 && dist1 > world_units_per_retail_tile && saw("Target out of range."),
			  format("stops short (moved %, % left to the target), \"Target out of range.\"",
					 distance(start, actor->pos()), dist1));
	} else
		check(false, "target 8 tiles away (4)");
	state = saved_state;
	return failures;
}

// Retail arrival (BOS.exe 0x4f4fb0 -> 0x4f5a10 -> 0x4f6720) on any map: a 3-man squad arrives
// on foot and in a Buggy / APC. Each arriving member takes the spawn slot of its list index
// around the SpawnPoint and the ring search from there (never the slot cell itself), faces
// away from the spawn point; the vehicle comes last (slot = list size) with its riders inside.
// mission01's pre-placed player characters (Farsight, Stitch) stand where the map puts them.
int testArrivals(const string &map_name, bool verbose) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		if(verbose || !ok)
			printf("  %-20s %-76s %s\n", map_name.c_str(), what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &camp = SinglePlayerMode::campaignState();
	auto saved = camp;
	string lo = toLower(map_name);
	if(lo.starts_with("tut")) {
		// fin20: a tutorial starts through the same mission start (0x637050 -> 0x4f4fb0) with
		// an empty arrival list: nobody goes through 0x4f6720; the squad is the map's player-1
		// units, each exactly where the map puts it (tut1: Rex; tut2a-c: two soldiers)
		camp = CampaignState();
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		vector<const Trigger *> own;
		for(int n = 0; n < world->entityCount(); n++)
			if(const Trigger *tr = world->refEntity<Trigger>(n);
			   tr && tr->classId() == TriggerClassId::spawn_zone && tr->tag().starts_with("player_char:"))
				own.push_back(tr);
		bool at_spots = sp && !own.empty() && sp->pcCount() == (int)own.size();
		string where;
		for(int i = 0; sp && i < sp->pcCount() && i < (int)own.size(); i++) {
			const PlayableCharacter *pc = sp->pcAt(i);
			const Actor *a = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
			FBox ob = own[i]->boundingBox();
			float3 spot(ob.center().x, ob.min().y, ob.center().z);
			at_spots &= a && distance(a->pos().xz(), spot.xz()) < 0.01f;
			where += format(" %:(% %)", own[i]->tag().substr(12), a ? a->pos().x : -1, a ? a->pos().z : -1);
		}
		check(at_spots, format("tutorial squad = the map's % player-1 units at their spots;%",
							   own.size(), where));
		camp = saved;
		return failures;
	}
	// fin20: mission21 / mission26 place their SpawnPoint without an EntPath; the arrival uses
	// it like on every other map (retail position from the .mis frame, FreeFT (-4z, 4y, -4x) -
	// map box minimum)
	if(lo == "mission21.xml" || lo == "mission26.xml") {
		camp = CampaignState();
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		const Trigger *spawn = sp ? world->refEntity<Trigger>(sp->arrivalSpawnZone()) : nullptr;
		float3 want = lo == "mission21.xml" ? float3(735, 15, 353) : float3(437, 47, 648);
		float3 got = spawn ? float3(spawn->boundingBox().center().x, spawn->boundingBox().min().y,
									spawn->boundingBox().center().z) :
							 float3(-1);
		check(spawn && spawn->tag() == "SinglePlayerSpawn" && distance(got, want) < 0.01f,
			  format("the retail SpawnPoint (no EntPath) is the arrival spawn: % (want %)", got, want));
		camp = saved;
	}
	for(const char *vehicle : {"None (On Foot)", "Buggy", "APC"}) {
		camp = CampaignState();
		camp.squad_roster = {"Rex", "Farsight", "Stitch"};
		camp.hired_recruits = {"Farsight", "Stitch"};
		camp.vehicle = vehicle;
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		const Trigger *spawn = sp ? world->refEntity<Trigger>(sp->arrivalSpawnZone()) : nullptr;
		if(!spawn) {
			check(false, "no spawn zone");
			break;
		}
		FBox sb = spawn->boundingBox();
		float3 sp_pos(sb.center().x, sb.min().y, sb.center().z);
		auto slot = [&](int k) {
			float sx = 0, sz = 0;
			retailSpawnSlotOffset(k, sx, sz);
			return sp_pos + float3(sx, 0, sz);
		};
		auto facesAway = [&](const float3 &p, float angle) {
			float2 d(p.x - sp_pos.x, p.z - sp_pos.z);
			return length(d) < 1e-3f ||
				   std::abs(angleDistance(angle, vectorToAngle(d / length(d)))) < 1e-3f;
		};
		bool on_foot = string(vehicle) == "None (On Foot)";
		const auto &veh = sp->vehicleState();
		int k = 0, riders = 0, walkers = 0;
		bool slots_ok = true, facing_ok = true, preplaced_ok = true;
		vector<FBox> boxes;
		string where;
		for(int i = 0; i < sp->pcCount(); i++) {
			const PlayableCharacter *pc = sp->pcAt(i);
			const Actor *a = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
			const SoldierRPG *rpg = pc ? sp->soldierRPGForEntity(pc->entityRef()) : nullptr;
			if(!a || !rpg)
				continue;
			// pre-placed?
			const Trigger *own = nullptr;
			if(const auto *rec = retail::findRecruit(pc->character().name())) {
				string stem = toLower(string(rec->ent));
				stem = stem.substr(0, stem.size() - 4);
				for(int n = 0; n < world->entityCount(); n++)
					if(const Trigger *tr = world->refEntity<Trigger>(n);
					   tr && tr->classId() == TriggerClassId::spawn_zone &&
					   tr->tag() == "player_char:" + stem)
						own = tr;
			}
			if(own) {
				FBox ob = own->boundingBox();
				preplaced_ok &= distance(float2(a->pos().xz()), float2(ob.center().xz())) < 1.5f;
				where += format(" %:pre-placed", pc->character().name());
				continue;
			}
			if(rpg->in_vehicle) {
				riders++;
				k++;
				continue;
			}
			walkers++;
			float3 s = slot(k++);
			float d = distance(float2(a->pos().xz()), float2(s.xz()));
			// the ring search never keeps the slot cell; it searches outward from it
			slots_ok &= d > 0.5f && d < 12.0f * 4.0f;
			facing_ok &= facesAway(a->pos(), a->dirAngle());
			boxes.push_back(retailCentredBox(a->pos(), float3(a->sprite().bboxSize())));
			where += format(" %:(% %)", pc->character().name(), (a->pos() - sp_pos).x,
							(a->pos() - sp_pos).z);
		}
		bool overlap = false;
		for(size_t i = 0; i < boxes.size(); i++)
			for(size_t j = i + 1; j < boxes.size(); j++)
				overlap |= areOverlapping(boxes[i], boxes[j]);
		check(slots_ok && facing_ok && !overlap && preplaced_ok,
			  format("% arrival: slot + ring search, facing away, no overlap;%", vehicle, where));
		if(on_foot) {
			check(!veh.active && riders == 0, "on foot: no vehicle");
			continue;
		}
		int seats = string(vehicle) == "Buggy" ? 2 : 3;
		float3 vs = slot(k);
		float vd = distance(float2(veh.pos.xz()), float2(vs.xz()));
		// retail bug E4 fixed: the vehicle may keep its slot cell (retail: never, ring 1 first)
		check(veh.active && riders == min(seats, k) && int(veh.passenger_pcs.size()) == riders &&
				  vd < 48.0f && facesAway(veh.pos, veh.dir_angle),
			  format("% arrives with % inside at slot % + ring search (% off), % on foot", vehicle,
					 riders, k, vd, walkers));
		// FreeFT no longer parks the squad's vehicle as a zone near the spawn
		int squad_zones = 0;
		for(int n = 0; n < world->entityCount(); n++)
			if(const Trigger *tr = world->refEntity<Trigger>(n);
			   tr && tr->classId() == TriggerClassId::vehicle_zone && tr->isActive() &&
			   SinglePlayerMode::canonicalVehicleType(tr->tag()) ==
				   SinglePlayerMode::canonicalVehicleType(vehicle) &&
			   distance(tr->boundingBox().center(), sp_pos) < 40.0f && lo.starts_with("mission"))
				squad_zones++;
		(void)squad_zones;
	}
	camp = saved;
	return failures;
}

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

	// Comparator "Exactly N" (retail code 2, FINDINGS R5.4): fires when the count equals N.
	// m06 generators (alive == 2): at once with both alive, not with one dead. m23 towers
	// (Deaths == 4): on the 4th death only. Run on a fresh world (the checks above broke some).
	{
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		vector<Breakable *> all;
		for(int n = 0; n < world->entityCount(); n++)
			if(auto *b = world->refEntity<Breakable>(n))
				all.push_back(b);
		std::map<string, vector<Breakable *>> by_tag;
		for(auto *b : all)
			if(!b->tag().empty() && !b->isDead() && !b->isStateBreakable())
				by_tag[b->tag()].push_back(b);
		for(auto &[tag, group] : by_tag) {
			int count = 0;
			for(auto *o : all)
				count += o->tag() == tag;
			if(count < 2 || int(group.size()) != count)
				continue;
			auto cond = [&](const char *p2, int v) {
				TriggerOp op;
				op.name = "Quantity - Unit";
				op.p1 = tag;
				op.p2 = p2;
				op.cmp_op = "==";
				op.v = v;
				return sp->triggerVM().runCondition(op, *world, *sp);
			};
			int n = count;
			bool all_alive = cond("==", n);
			bool deaths_none = !cond("Deaths:==", n);
			group[0]->onImpact(DamageType::bullet, 100000.0f, float3(), EntityRef());
			bool one_dead = group[0]->isDead() && !cond("==", n) && !cond("Deaths:==", n);
			bool last_fires = true;
			for(int i = 1; i < n; i++) {
				group[i]->onImpact(DamageType::bullet, 100000.0f, float3(), EntityRef());
				bool fires = cond("Deaths:==", n);
				last_fires &= group[i]->isDead() && fires == (i == n - 1);
			}
			check(all_alive && deaths_none && one_dead && last_fires,
				  format("Exactly %: '%' alive == % fires with all alive, Deaths == % only on the last",
						 n, tag, n, n));
			break;
		}
	}
	return failures;
}

// Retail mission endings (catalogue §5): missions end only through their triggers (End Mission /
// Goto Mission). For each map the harness plays the script forward like a player would: it
// kills the units a condition counts, moves the squad into the named locations and the exit
// grid, marks speech nodes as heard, uses the named objects and waits for timers; Variable
// conditions are traced back to the rules that set them. Units that a failure rule watches
// are never killed. Passes when a success ending (End Mission World Map / Win Screen /
// Goto Mission) fires without a failure.
struct EndingSolver {
	World &world;
	SinglePlayerMode &sp;
	TriggerVM &vm;
	vector<const Entity *> protected_units;
	std::map<string, int> attempts;
	string last_step;

	EndingSolver(World &w, SinglePlayerMode &s) : world(w), sp(s), vm(s.triggerVM()) {}

	static bool isEndAction(const TriggerOp &op) {
		return ciEqual(op.name, "End Mission") || ciEqual(op.name, "Goto Mission");
	}
	static bool ciEqual(const string &a, const char *b) {
		if(a.size() != strlen(b))
			return false;
		for(size_t i = 0; i < a.size(); i++)
			if(std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i]))
				return false;
		return true;
	}
	static string lower(string s) {
		for(char &c : s)
			c = (char)std::tolower((unsigned char)c);
		return s;
	}
	static bool isFailRule(const TriggerRule &r) {
		for(auto &op : r.actions)
			if(ciEqual(op.name, "End Mission")) {
				string d = lower(op.p1 + " " + op.p2);
				if(d.find("fail") != string::npos || d.find("death") != string::npos)
					return true;
			}
		return false;
	}
	static bool isSuccessRule(const TriggerRule &r) {
		bool end = false;
		for(auto &op : r.actions)
			end |= isEndAction(op);
		return end && !isFailRule(r);
	}

	void collectProtected() {
		for(auto &r : vm.rules())
			if(isFailRule(r))
				for(auto &c : r.conditions)
					if(lower(c.name).rfind("quantity", 0) == 0)
						for(Entity *e : vm.conditionSubjects(c, world, sp))
							protected_units.push_back(e);
	}
	bool isProtected(const Entity *e) const {
		return std::find(protected_units.begin(), protected_units.end(), e) !=
			   protected_units.end();
	}
	bool isPc(const Entity *e) const {
		for(int i = 0; i < sp.pcCount(); i++)
			if(auto *p = sp.pcAt(i); p && p->entityRef() == e->ref())
				return true;
		return false;
	}
	bool isDeadEnt(const Entity *e) const {
		if(auto *a = dynamic_cast<const Actor *>(e))
			return a->isDead();
		if(auto *b = dynamic_cast<const Breakable *>(e))
			return b->isDead();
		return true;
	}
	EntityRef pcRef() const {
		for(int i = 0; i < sp.pcCount(); i++)
			if(auto *p = sp.pcAt(i))
				if(auto *a = world.refEntity<Actor>(p->entityRef()); a && !a->isDead())
					return a->ref();
		return EntityRef();
	}
	vector<Actor *> livingPcs() const {
		vector<Actor *> out;
		for(int i = 0; i < sp.pcCount(); i++)
			if(auto *p = sp.pcAt(i))
				if(auto *a = world.refEntity<Actor>(p->entityRef()); a && !a->isDead())
					out.push_back(a);
		return out;
	}
	void moveInto(Entity *e, const FBox &box, int slot) {
		float3 c = box.center();
		float dx = float(slot % 3 - 1) * min(3.0f, box.width() * 0.25f);
		float dz = float(slot / 3 % 3 - 1) * min(3.0f, box.depth() * 0.25f);
		e->setPos(float3(c.x + dx - e->bboxSize().x * 0.5f, box.min().y,
						 c.z + dz - e->bboxSize().z * 0.5f));
		if(auto *a = dynamic_cast<Actor *>(e)) {
			a->fixPosition();
			a->setOrder(POrder(new IdleOrder), true);
		}
	}
	bool moveGroupInto(const vector<Entity *> &ents, const FBox &box) {
		int slot = 0;
		for(Entity *e : ents)
			if(!isDeadEnt(e))
				moveInto(e, box, slot++);
		return slot > 0;
	}
	const Trigger *zone(const string &name) const {
		const Trigger *partial = nullptr;
		for(int n = 0; n < world.entityCount(); n++)
			if(auto *tr = world.refEntity<Trigger>(n); tr && !tr->tag().empty()) {
				if(lower(tr->tag()) == lower(name))
					return tr;
				if(!partial && lower(tr->tag()).find(lower(name)) != string::npos)
					partial = tr;
			}
		return partial;
	}
	bool kill(Entity *e) {
		EntityRef src = pcRef();
		if(auto *a = dynamic_cast<Actor *>(e)) {
			for(int i = 0; i < 5 && !a->isDead(); i++)
				a->onImpact(DamageType::bullet, 100000.0f, float3(), src);
			return true;
		}
		if(auto *b = dynamic_cast<Breakable *>(e)) {
			b->kill(src);
			return true;
		}
		return false;
	}

	bool step(const string &what) {
		if(attempts[what]++ > 6)
			return false;
		last_step = what;
		printf("    step: %s\n", what.c_str());
		return true;
	}

	// One forward step for a false condition; true if something was done
	bool satisfy(const TriggerOp &c, int depth) {
		string lo = lower(c.name);
		string metric, cmp = c.cmp_op;
		if(auto colon = c.p2.find(':'); colon != string::npos)
			metric = lower(c.p2.substr(0, colon));
		if(lo == "never")
			return false;
		if(lo == "variable" || lo == "mission variable" || lo == "campaign variable") {
			auto &rules = vm.rules();
			for(size_t r = 0; r < rules.size(); r++) {
				if(isFailRule(rules[r]))
					continue;
				for(auto &a : rules[r].actions)
					if(ciEqual(a.name, "Set Variable") && lower(a.p1) == lower(c.p1) &&
					   vm.setterSatisfies(a, c, world, sp) && advance((int)r, depth + 1))
						return true;
			}
			return false;
		}
		if(lo == "all alive at exit grid") {
			for(int n = 0; n < world.entityCount(); n++)
				if(auto *tr = world.refEntity<Trigger>(n);
				   tr && tr->classId() == TriggerClassId::exit_zone && tr->isActive()) {
					vector<Entity *> pcs;
					for(Actor *a : livingPcs())
						pcs.push_back(a);
					return step("squad to exit grid " + tr->tag()) && moveGroupInto(pcs, tr->boundingBox());
				}
			// No active exit grid: a rule has to switch it on
			auto &rules = vm.rules();
			for(size_t r = 0; r < rules.size(); r++)
				if(!isFailRule(rules[r]))
					for(auto &a : rules[r].actions)
						if(ciEqual(a.name, "Toggle Exit Grids") && a.v != 0 &&
						   advance((int)r, depth + 1))
							return true;
			return false;
		}
		if(lo == "speech occured" || lo == "speech occurred") {
			vm.noteSpeechOccurred(c.p1);
			return step("speech " + c.p1);
		}
		if(lo == "timer") {
			// A pending "Zone of death ... Outside location" (mission24 nuke): the squad shelters
			// inside the location while the timer runs out
			for(auto &r : vm.rules())
				for(auto &a : r.actions)
					if(ciEqual(a.name, "Zone of death") && a.outside && !a.loc.empty())
						if(const Trigger *tr = zone(a.loc)) {
							auto pcs = livingPcs();
							bool inside = true;
							for(Actor *pc : pcs)
								inside &= overlaps(pc->boundingBox(), tr->boundingBox());
							if(!inside) {
								vector<Entity *> movers(pcs.begin(), pcs.end());
								return step("squad shelters in " + a.loc) &&
									   moveGroupInto(movers, tr->boundingBox());
							}
						}
			return step("wait for timer " + c.p1);
		}
		if(lo == "object script state") {
			for(int n = 0; n < world.entityCount(); n++)
				if(auto *b = world.refEntity<Breakable>(n);
				   b && b->isStateBreakable() && !b->isDead() && lower(b->tag()) == lower(c.p1)) {
					b->interact(nullptr);
					return step("use " + c.p1);
				}
			if(const Trigger *tr = zone(c.p1)) {
				// Science on a switch / node: the squad leader walks up to it and uses it
				auto pcs = livingPcs();
				if(!pcs.empty() && step("science on " + c.p1)) {
					moveInto(pcs[0], tr->boundingBox(), 0);
					// A skilled user, so the (non-retail) hack roll cannot make the run flaky
					if(SoldierRPG *rpg = sp.activeSoldierRPG())
						rpg->skills[(int)SkillId::science] =
							max(rpg->skills[(int)SkillId::science], 100);
					sp.toggleNearbySwitch(true);
					if(getenv("ENDINGS_DEBUG")) {
						auto &st = vm.objectStates();
						auto it = st.find(c.p1);
						printf("      state %s = %d (active pc %s)\n", c.p1.c_str(),
							   it == st.end() ? -1 : it->second,
							   sp.pcAt(sp.activePCIndex()) &&
									   sp.pcAt(sp.activePCIndex())->entityRef() == pcs[0]->ref() ?
								   "moved" : "other");
						for(auto &r : vm.rules())
							for(auto &cc : r.conditions)
								if(lower(cc.p1) == lower(c.p1) || r.name.find("VICTORY") != string::npos)
									printf("        %s [%s%s] cond %s v=%d -> %d\n", r.name.c_str(), cc.p1.c_str(),
										   r.fired ? "fired " : "", r.enabled ? "" : "disabled",
										   cc.v, (int)vm.runCondition(cc, world, sp));
					}
					return true;
				}
			}
			printf("    cannot operate object %s\n", c.p1.c_str());
			return false;
		}
		if(lo == "can see") {
			auto obs = vm.conditionSubjects(c, world, sp);
			auto tgt = vm.conditionSubjects(c, world, sp, true);
			if(tgt.empty()) {
				for(Actor *a : livingPcs())
					tgt.push_back(a);
			}
			for(Entity *t : tgt)
				if(!isDeadEnt(t)) {
					FBox box(t->pos() - float3(6, 0, 6), t->pos() + float3(6, 4, 6));
					vector<Entity *> movers;
					for(Entity *o : obs)
						if(!isDeadEnt(o) && o != t)
							movers.push_back(o);
					return step("can see: " + c.p1 + " -> " + c.p2) && moveGroupInto(movers, box);
				}
			return false;
		}
		if(lo.rfind("quantity", 0) == 0) {
			auto subjects = vm.conditionSubjects(c, world, sp);
			if(!c.loc.empty() && metric.empty() &&
			   (cmp == ">" || cmp == ">=" || (cmp == "==" && c.v > 0))) {
				if(const Trigger *tr = zone(c.loc)) {
					vector<Entity *> movers;
					for(Entity *e : subjects)
						if(!isDeadEnt(e))
							movers.push_back(e);
					// The squad's vehicle (a vehicle_zone carrying the unit tag): drive it there
					for(int n = 0; movers.empty() && n < world.entityCount(); n++)
						if(auto *vz = world.refEntity<Trigger>(n);
						   vz && vz->classId() == TriggerClassId::vehicle_zone &&
						   lower(vz->targetMap()) == lower(c.p1)) {
							float3 cc = tr->boundingBox().center(), sz = vz->boundingBox().size();
							vz->setBox(FBox(float3(cc.x - sz.x * 0.5f, tr->boundingBox().min().y,
												   cc.z - sz.z * 0.5f),
											float3(cc.x + sz.x * 0.5f, tr->boundingBox().min().y + sz.y,
												   cc.z + sz.z * 0.5f)));
							bool now = vm.runCondition(c, world, sp);
							return step("drive " + c.p1 + " to " + c.loc + (now ? "" : " (condition still false)"));
						}
					// "Exactly N" (mission23 General_Encountered_Zone == 1): only N go in
					if(cmp == "==" && c.v > 0 && (int)movers.size() > c.v)
						movers.resize(c.v);
					return step(c.p1 + " into " + c.loc) && moveGroupInto(movers, tr->boundingBox());
				}
			}
			bool want_fewer_alive =
				lo == "quantity - player kills" || metric == "deaths" ||
				(metric.empty() && (cmp.empty() || cmp == "<" || cmp == "<=" || cmp == "=="));
			if(metric == "itemstagged" && (cmp == ">" || cmp == ">=" || cmp == "==")) {
				// Pick up a tagged mission item lying on the map / in a container / on a body
				auto pcs = livingPcs();
				if(pcs.empty())
					return false;
				auto isTagged = [&](const Item &it) { return vm.isTaggedItem(it); };
				for(int n = 0; n < world.entityCount(); n++) {
					if(auto *ie = world.refEntity<ItemEntity>(n); ie && isTagged(ie->item())) {
						const_cast<ActorInventory &>(pcs[0]->inventory()).add(ie->item(), ie->count());
						world.removeEntity(ie->ref());
						return step("pick up tagged " + ie->item().id());
					}
					Inventory *inv = nullptr;
					if(auto *c = world.refEntity<Container>(n))
						inv = &c->inventory();
					else if(auto *a = world.refEntity<Actor>(n); a && a->isDead())
						inv = &const_cast<ActorInventory &>(a->inventory());
					if(inv)
						for(int i = 0; i < inv->size(); i++)
							if(isTagged((*inv)[i].item)) {
								Item it = (*inv)[i].item;
								inv->remove(i, 1);
								const_cast<ActorInventory &>(pcs[0]->inventory()).add(it, 1);
								return step("take tagged " + it.id());
							}
				}
				// Carried by a living unit: kill it (unless protected) and loot the body
				for(int n = 0; n < world.entityCount(); n++)
					if(auto *a = world.refEntity<Actor>(n);
					   a && !a->isDead() && !isPc(a) && !isProtected(a))
						for(int i = 0; i < a->inventory().size(); i++)
							if(isTagged(a->inventory()[i].item) && kill(a))
								return step("kill carrier of tagged item");
				return false;
			}
			if(metric == "hitpoints" && (cmp == ">" || cmp == ">=")) {
				for(Entity *e : subjects)
					if(auto *a = dynamic_cast<Actor *>(e);
					   a && !a->isDead() && a->hitPoints() < a->maxHitPoints()) {
						a->setHitPoints(a->maxHitPoints());
						return step("heal " + c.p1);
					}
				printf("    %s: hit points cannot reach %s %d\n", c.p1.c_str(), cmp.c_str(), c.v);
				return false;
			}
			if(metric == "hitpoints") {
				for(Entity *e : subjects)
					if(auto *a = dynamic_cast<Actor *>(e); a && !a->isDead() && !isPc(a)) {
						a->setHitPoints(1);
						return step("wound " + c.p1);
					}
				return false;
			}
			if(want_fewer_alive) {
				for(Entity *e : subjects)
					if(!isDeadEnt(e) && !isPc(e) && !isProtected(e) && kill(e))
						return step(format("kill % #%", c.p1, e->ref().index()));
				int prot = 0, alive = 0;
				for(Entity *e : subjects)
					if(!isDeadEnt(e)) {
						alive++;
						prot += isProtected(e);
					}
				printf("    cannot reduce %s: %d subjects, %d alive, %d protected\n", c.p1.c_str(),
					   (int)subjects.size(), alive, prot);
				return false;
			}
			return false;
		}
		return false;
	}

	// Moves rule `r` one step towards firing; true if something was done
	bool advance(int r, int depth) {
		if(depth > 8)
			return false;
		const TriggerRule &rule = vm.rules()[r];
		if(rule.executing)
			return true;
		if(rule.fired && !rule.repeatable)
			return false;
		if(!rule.enabled) {
			auto &rules = vm.rules();
			for(size_t e = 0; e < rules.size(); e++)
				for(auto &a : rules[e].actions)
					if(ciEqual(a.name, "Enable Trigger") && lower(a.p1) == lower(rule.name) &&
					   advance((int)e, depth + 1))
						return true;
			return false;
		}
		for(auto &c : rule.conditions)
			if(!vm.runCondition(c, world, sp))
				return satisfy(c, depth);
		return false; // all true: fires on the next tick
	}
};

// Returns 0 on a success ending, 1 otherwise
int testMissionEnding(const string &map_name) {
	auto &camp = SinglePlayerMode::campaignState();
	camp.completed_missions.clear();
	camp.karma = 0;
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	if(!sp) {
		printf("  %-16s FAILED (no single player mode)\n", map_name.c_str());
		return 1;
	}
	EndingSolver solver(*world, *sp);
	solver.collectProtected();
	// The squad and the units a failure rule watches are kept alive (the harness plays the
	// script, not the fights)
	std::set<int> reported_deaths;
	double elapsed = 0.0;
	// Retail bunkers have no "mission complete": their success ending is End Mission World Map
	// (EXIT THE BUNKER), which opens the world map (the game consumes the OPEN_WORLD_MAP tag)
	const retail::Location *loc = retail::findLocationByMap(map_name);
	bool is_bunker = loc && loc->is_bunker;
	bool world_map_exit = false;
	auto tick = [&](double secs) {
		for(int i = 0; i < int(secs * 60.0); i++) {
			world->simulate(1.0 / 60.0);
			sp->tick(1.0 / 60.0);
			sp->triggerVM().consumePendingMovie(); // the front end plays it
			// Trigger windows (message / speech window, debrief): opened and closed with DONE
			sp->triggerVM().consumeUiRequests();
			sp->dismissDebrief();
			if(sp->consumeSpeechTag() == "OPEN_WORLD_MAP" && is_bunker)
				world_map_exit = true;
			auto keep = [](Entity *e) {
				if(auto *a = dynamic_cast<Actor *>(e); a && !a->isDead() && !a->isDying())
					a->setHitPoints(max(a->hitPoints(), 5000));
			};
			for(int p = 0; p < sp->pcCount(); p++)
				if(auto *pc = sp->pcAt(p))
					if(auto *a = world->refEntity<Actor>(pc->entityRef());
					   a && (a->isDead() || a->isDying()) && !reported_deaths.count(p)) {
						reported_deaths.insert(p);
						const Entity *k = world->refEntity(a->lastAttacker());
						printf("    PC %d died at %.1f s (attacker: %s)\n", p, elapsed,
							   k ? (dynamic_cast<const Actor *>(k) ?
										static_cast<const Actor *>(k)->tag().c_str() :
										"entity") :
								   "none");
					}
			elapsed += 1.0 / 60.0;
			if(const char *dbg = getenv("ENDINGS_DEBUG_STATE")) {
				static int last = -2;
				auto &st = sp->triggerVM().objectStates();
				auto it = st.find(dbg);
				int cur = it == st.end() ? -1 : it->second;
				if(cur != last) {
					printf("      [%.2f] %s -> %d\n", elapsed, dbg, cur);
					last = cur;
				}
			}
			for(Actor *a : solver.livingPcs())
				keep(a);
			for(const Entity *e : solver.protected_units)
				keep(const_cast<Entity *>(e));
		}
	};
	auto &rules = sp->triggerVM().rules();
	vector<int> goals;
	for(size_t r = 0; r < rules.size(); r++)
		if(EndingSolver::isSuccessRule(rules[r]))
			goals.push_back((int)r);
	printf("%s: %d rules, %d success endings, %d protected units\n", map_name.c_str(),
		   (int)rules.size(), (int)goals.size(), (int)solver.protected_units.size());
	if(goals.empty()) {
		printf("  FAILED: no End Mission / Goto Mission success rule\n");
		return 1;
	}
	// Nothing ends on its own: 30 s with no player action must leave the mission running
	tick(30.0);
	if(sp->isMissionComplete() || sp->isMissionFailed() || world_map_exit) {
		printf("  %-70s FAILED\n", (map_name + ": still running after 30 s idle").c_str());
		if(sp->isMissionFailed())
			printf("    mission failed: %s\n", sp->missionFailReason().c_str());
		for(auto &r : rules)
			if(r.fired)
				printf("    fired: %s\n", r.name.c_str());
		return 1;
	}
	printf("  %-70s ok\n", (map_name + ": still running after 30 s idle").c_str());
	int idle = 0;
	for(int round = 0; round < 400 && idle < 40; round++) {
		if(sp->isMissionFailed() || sp->isMissionComplete() || world_map_exit)
			break;
		bool did = false;
		for(int g : goals)
			if((did = solver.advance(g, 0)))
				break;
		idle = did ? 0 : idle + 1;
		tick(did ? 1.0 : 2.0);
	}
	auto fired = [&](const char *action) {
		for(auto &r : rules)
			if(r.fired)
				for(auto &op : r.actions)
					if(EndingSolver::ciEqual(op.name, action))
						return true;
		return false;
	};
	bool ok = (sp->isMissionComplete() || world_map_exit) && !sp->isMissionFailed();
	bool marked = fired("Mission Complete");
	printf("  %-70s %s\n",
		   (map_name + ": success ending" + (world_map_exit ? " (bunker exit to world map)" : "") +
			(marked ? " (Mission Complete fired)" : ""))
			   .c_str(),
		   ok ? "ok" : "FAILED");
	if(!ok) {
		if(sp->isMissionFailed())
			printf("    mission failed: %s\n", sp->missionFailReason().c_str());
		for(int g : goals) {
			printf("    goal \"%s\"%s%s\n", rules[g].name.c_str(), rules[g].enabled ? "" : " (disabled)",
				   rules[g].fired ? " (fired)" : "");
			for(auto &c : rules[g].conditions)
				printf("      %s %s %s %s%s %d loc=%s: %s\n", c.name.c_str(), c.p1.c_str(),
					   c.p2.c_str(), c.negate ? "!" : "", c.cmp_op.c_str(), c.v, c.loc.c_str(),
					   sp->triggerVM().runCondition(c, *world, *sp) ? "true" : "false");
		}
		string vars, states;
		for(auto &[k, v] : sp->triggerVM().variables())
			vars += format(" %=%", k, v);
		for(auto &[k, v] : sp->triggerVM().objectStates())
			states += format(" %=%", k, v);
		printf("    variables:%s\n    object states:%s\n", vars.c_str(), states.c_str());
	}
	return ok ? 0 : 1;
}

// mp29: the overwatch armed flag (+0xfe8) is part of retail's actor stream (0x572a20, actor
// vfunc 0x824, written by the entity registry save 0x5eb1c0 / read by 0x5eae50), so a save
// keeps it: save version 7 writes <overwatch>; a save without the tag (version <= 6) loads it
// disarmed
int testMp29OverwatchSave(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-70s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	auto enter = [&]() {
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		return world;
	};
	auto armedAfterLoad = [&](const string &slot, bool &loaded) {
		string loaded_map;
		loaded = SinglePlayerMode::loadCampaignSlot(slot, loaded_map) && loaded_map == map_name;
		auto world = enter();
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
		SoldierRPG *rpg = pc ? sp->soldierRPGForEntity(pc->entityRef()) : nullptr;
		return rpg && rpg->overwatch;
	};
	state = CampaignState();
	state.combat_mode = CombatMode::ctb;
	const string slot = "mp29_overwatch_check", old_slot = "mp29_overwatch_old";
	bool written = false;
	{
		auto world = enter();
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
		SoldierRPG *rpg = pc ? sp->soldierRPGForEntity(pc->entityRef()) : nullptr;
		if(!rpg) {
			check(false, "a squad member");
			state = saved_state;
			return failures;
		}
		rpg->overwatch = true;
		written = SinglePlayerMode::saveCampaignSlot(slot, map_name);
	}
	check(written, "a save with overwatch armed");
	string text;
	{
		std::ifstream in(saveFilePath(slot));
		std::stringstream ss;
		ss << in.rdbuf();
		text = ss.str();
	}
	check(current_save_version == 7 && text.find("<overwatch>1</overwatch>") != string::npos,
		  "save version 7 writes the armed flag (0x572a20: +0xfe8)");
	bool loaded = false;
	bool armed = armedAfterLoad(slot, loaded);
	check(loaded && armed, "load: overwatch still armed");
	// an older save: no tag -> disarmed (0x56aa17 zeroes it)
	{
		string old = text;
		for(size_t pos; (pos = old.find("      <overwatch>1</overwatch>\n")) != string::npos;)
			old.erase(pos, strlen("      <overwatch>1</overwatch>\n"));
		std::ofstream out(saveFilePath(old_slot));
		out << old;
	}
	armed = armedAfterLoad(old_slot, loaded);
	check(loaded && !armed, "a save without the flag (version <= 6) loads disarmed");
	std::error_code ec;
	std::filesystem::remove(saveFilePath(slot), ec);
	std::filesystem::remove(saveFilePath(old_slot), ec);
	state = saved_state;
	return failures;
}

// fin28: the SentryAI commanded target (+0x1bd) outside CTB and retail overwatch. The attack
// command sets it only in CTB (0x546760 -> 0x2e0 with world+0x427 == 0); in TB / ITB the think
// 0x53df00 does nothing on the unit's turn (0x7fc) and runs off it only with overwatch armed
// (0x80c): commanded target first (any sentry mode), else Aggressive (0x53edd0 / 0x53ee40 fail
// while armed); the shot is free and disarms (0x54dc40); the next turn start disarms (0x509bd0);
// arming ends the unit's turn (0x5072c0). Back in CTB the target is shot again.
int testFin28CommandedTarget(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-70s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	state = CampaignState();
	state.combat_mode = CombatMode::ctb;
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	state.combat_mode = CombatMode::ctb;
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
	Actor *actor = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
	Actor *hostile = nullptr;
	for(int n = 0; actor && n < world->entityCount(); n++) {
		Actor *a = world->refEntity<Actor>(n);
		if(a && !a->isDead() && !a->isDormant() && a->factionId() > 0 &&
		   !sp->isValidIndex(sp->findPC(a->ref())) && dynamic_cast<ActorBrain *>(a->AI()) &&
		   (!hostile || distance(a->pos(), actor->pos()) < distance(hostile->pos(), actor->pos())))
			hostile = a;
	}
	if(!actor || !hostile) {
		check(false, "a squad member and an AI unit");
		state = saved_state;
		return failures;
	}
	EntityRef ref = actor->ref(), href = hostile->ref();
	for(int n = 0; n < world->entityCount(); n++)
		if(Entity *e = world->refEntity(n); e && e != actor && e != hostile &&
		   (dynamic_cast<Actor *>(e) || dynamic_cast<Turret *>(e)))
			world->removeEntity(e->ref());
	auto *brain = dynamic_cast<ActorBrain *>(hostile->AI());
	brain->setNature(AINature::dummy);
	hostile->setMaxHitPoints(100000);
	hostile->setHitPoints(100000);
	int hostile_faction = hostile->factionId();
	// next to the squad member, facing it
	{
		int3 spot;
		float3 want = actor->pos() + float3(1.5f, 0.0f, 0.0f) * world_units_per_retail_tile;
		if(world->findClosestPos(spot, (int3)actor->pos(), IBox(int3(want), int3(want) + int3(1)),
								 ref)) {
			hostile->setPos(float3(spot));
			hostile->fixPosition();
		}
	}
	actor->faceAt(hostile->boundingBox().center());
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	inv.unequipHand(0);
	inv.unequipHand(1);
	inv.setActiveHand(0);
	SoldierRPG &rpg = *sp->soldierRPGForEntity(ref);
	sp->selectPC(0);
	sp->setSentryMode(0, SentryMode::passive); // Off
	sp->engageForTest(href);
	auto step = [&](int n) {
		for(int i = 0; i < n; i++)
			world->simulate(1.0 / 60.0);
		actor = world->refEntity<Actor>(ref);
		hostile = world->refEntity<Actor>(href);
	};
	bool in_reach = false;
	if(auto m = actor->validateAttackMode(none)) {
		RetailAttackCheck chk;
		in_reach = actor->retailAttackFlags(*m, *hostile, -1, chk) == 0 && actor->canSee(href, false);
	}
	check(in_reach, "the AI unit is next to the squad member, seen, punch in reach");
	auto idle = [&]() {
		actor->setOrder(POrder(new IdleOrder()), true);
		step(2);
	};
	// waits up to `frames` for an attack order of the squad member on `t`; the AP when it started
	auto waitAttack = [&](EntityRef t, int frames, float &ap_at, bool while_enemy_turn) {
		for(int f = 0; f < frames; f++) {
			if(while_enemy_turn && !sp->isEnemyTurn())
				return false;
			step(1);
			if(actor->currentOrder() == OrderTypeId::attack && actor->lastAttackTarget() == t) {
				ap_at = rpg.ap;
				return true;
			}
		}
		return false;
	};
	auto finishAttack = [&]() {
		for(int f = 0; f < 600 && actor->currentOrder() == OrderTypeId::attack; f++)
			step(1);
	};

	// 1. CTB attack command: the commanded target; TB keeps it
	sp->setAutoAttack(ref, href, none, false, 1e6f); // (the re-attack itself never affordable)
	check(sp->autoAttackTarget(ref) == href, "CTB attack command: commanded target set (0x2e0)");
	sp->setCombatMode(CombatMode::turn_based);
	step(2);
	check(sp->combatMode() == CombatMode::turn_based && sp->isTurnBasedPlayerTurn(),
		  "squad TB, the player's turn");
	check(sp->autoAttackTarget(ref) == href, "TB: the commanded target is kept");
	sp->setAutoAttack(ref, ref, none, false, 1.0f);
	check(sp->autoAttackTarget(ref) == href,
		  "TB attack command: the commanded target is not touched (0x427 != 0)");
	// 2. On the unit's own turn the sentry does nothing (0x7fc), Off or not
	float ap0 = rpg.ap;
	bool fired = false;
	for(int f = 0; f < 120 && !fired; f++) {
		step(1);
		fired = actor->currentOrder() == OrderTypeId::attack;
	}
	check(!fired && rpg.ap == ap0 && sp->autoAttackTarget(ref) == href,
		  "TB, own turn: no shot at the commanded target, AP kept, target kept");
	// 3. Overwatch: full AP, arms, ends the unit's turn (one-unit squad: the enemy turn starts)
	rpg.ap = rpg.max_ap - 1.0f;
	check(!sp->toggleOverwatch() && !rpg.overwatch, "overwatch refused without full AP");
	rpg.ap = rpg.max_ap;
	check(sp->toggleOverwatch() && rpg.overwatch, "overwatch armed with full AP (0x808(1))");
	step(1);
	check(sp->isEnemyTurn(), "arming ended the unit's (the squad's) turn: enemy turn (0x5072c0)");
	// 4. Off the unit's turn, armed: the commanded target is shot first (mode Off), for free
	float ap_before = rpg.ap, ap_at = -1.0f;
	bool shot = waitAttack(href, 180, ap_at, true);
	check(shot, "enemy turn, overwatch, sentry Off: shoots the commanded target (0x53f480 (1))");
	check(shot && ap_at == ap_before, format("the overwatch shot is free (AP % -> %)", ap_before,
											 ap_at));
	finishAttack();
	check(!rpg.overwatch, "the shot disarms overwatch (0x54dc40 -> 0x808(0))");
	for(int f = 0; f < 60 * 20 && !sp->isTurnBasedPlayerTurn(); f++)
		step(1);
	check(sp->isTurnBasedPlayerTurn(), "the player's turn comes back");
	// 5. Defensive with no attacker and no commanded target: armed searches as Aggressive
	sp->clearAutoAttack(ref);
	rpg.sentry_attackers.clear();
	sp->setSentryMode(0, SentryMode::defensive);
	idle();
	rpg.ap = rpg.max_ap;
	check(sp->toggleOverwatch() && rpg.overwatch, "overwatch armed again (Defensive)");
	step(1);
	shot = sp->isEnemyTurn() && waitAttack(href, 180, ap_at, true);
	check(shot, "armed Defensive, no attacker: shoots the nearest seen enemy (0x53ee40 fails)");
	finishAttack();
	for(int f = 0; f < 60 * 20 && !sp->isTurnBasedPlayerTurn(); f++)
		step(1);
	// 6. The next turn start disarms (0x509bd0): no enemy near, so the squad's turn comes back
	hostile->setFactionId(0);
	idle();
	rpg.ap = rpg.max_ap;
	check(sp->toggleOverwatch() && sp->isTurnBasedPlayerTurn() && !rpg.overwatch,
		  "no enemy: the squad's next turn starts at once and disarms (0x509bd0)");
	hostile->setFactionId(hostile_faction);
	sp->engageForTest(href);
	// 7. ITB: arming ends the unit's own turn, the AI unit's comes; the commanded target set in
	// CTB is shot
	sp->setSentryMode(0, SentryMode::passive);
	sp->setCombatMode(CombatMode::ctb);
	step(1);
	sp->setAutoAttack(ref, href, none, false, 1e6f);
	sp->setCombatMode(CombatMode::itb);
	step(2);
	for(int f = 0; f < 60 * 20 && sp->isEnemyTurn(); f++)
		step(1);
	idle();
	sp->selectPC(0);
	rpg.ap = rpg.max_ap;
	bool armed = sp->toggleOverwatch() && rpg.overwatch;
	step(1);
	check(armed && sp->isEnemyTurn(), "ITB: arming ends the unit's turn, the AI unit's turn starts");
	shot = waitAttack(href, 180, ap_at, true);
	check(shot && sp->autoAttackTarget(ref) == href,
		  "ITB, off its turn: shoots the commanded target; the target stays");
	finishAttack();
	for(int f = 0; f < 60 * 20 && sp->isEnemyTurn(); f++)
		step(1);
	// 8. Back in CTB the commanded target is shot again (the sentry think, AP from the pool)
	sp->setCombatMode(CombatMode::ctb);
	idle();
	rpg.ap = rpg.max_ap;
	rpg.sentry_next_think = 0.0;
	rpg.sentry_next_search = 0.0;
	shot = waitAttack(href, 240, ap_at, false);
	check(shot, "CTB again: the commanded target kept through TB / ITB is shot (0x53df00)");
	finishAttack();
	sp->clearAutoAttack(ref);
	// 9. A weapon taken out of the hand mid-walk (0x554b90 -> 0x368 = 0x541430): the walk
	// animation of the new active item (unarmed), from its first frame; the walk goes on
	hostile->setFactionId(0);
	ProtoIndex kidx = findProto("knife", ProtoId::weapon);
	if(kidx.isValid()) {
		idle();
		int kid = inv.add(Item(kidx), 1);
		inv.equipHand(kid, 0, 1);
		inv.setActiveHand(0);
		int3 dest = (int3)actor->pos();
		Path path;
		for(int d = 40; d >= 12 && dest == (int3)actor->pos(); d -= 4)
			for(int3 off : {int3(d, 0, 0), int3(-d, 0, 0), int3(0, 0, d), int3(0, 0, -d)})
				if(world->findPath(path, (int3)actor->pos(), (int3)actor->pos() + off, ref) &&
				   !path.empty()) {
					dest = (int3)actor->pos() + off;
					break;
				}
		world->sendOrder(new MoveOrder(dest, false), ref);
		for(int i = 0; i < 90 && (actor->currentOrder() != OrderTypeId::move || actor->frameIdx() < 4);
			i++)
			step(1);
		int frame0 = actor->frameIdx();
		bool walking = actor->currentOrder() == OrderTypeId::move;
		world->sendOrder(new UnequipItemOrder(ItemType::weapon, 0), ref);
		int unarmed_walk = actor->proto().animId(actor->action(), actor->stance(), WeaponClass::unarmed);
		int frame1 = actor->frameIdx();
		bool unarmed_seq = actor->seqIdx() == unarmed_walk;
		step(6);
		check(walking && frame0 >= 4 && frame1 <= 1 && unarmed_walk != -1 && unarmed_seq &&
				  actor->currentOrder() == OrderTypeId::move,
			  format("knife taken out mid-walk: walk animation restarts unarmed (frame % -> %), "
					 "the walk goes on",
					 frame0, frame1));
	}
	hostile->setFactionId(hostile_faction);
	state = saved_state;
	return failures;
}

// Retail ladders (ladders.h): a squad member climbs every ladder of the map up and back down
// fin24: an AI unit's TB move pays each step from its enemy-turn AP as it is taken (0x55ba20
// charges every actor, SinglePlayerMode::payMoveStep), stops when they are gone, and its turn
// ends by BaseAI 0x5128f0's rules (enemyTurnThink): AP below 1, or no AP change while idle.
int testFin24AITurn(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-70s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	state = CampaignState();
	state.combat_mode = CombatMode::turn_based;
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	state.combat_mode = CombatMode::turn_based;
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
	Actor *actor = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
	Actor *hostile = nullptr;
	for(int n = 0; actor && n < world->entityCount(); n++) {
		Actor *a = world->refEntity<Actor>(n);
		if(a && !a->isDead() && !a->isDormant() && a->factionId() > 0 &&
		   !sp->isValidIndex(sp->findPC(a->ref())) && dynamic_cast<ActorBrain *>(a->AI()) &&
		   (!hostile || distance(a->pos(), actor->pos()) < distance(hostile->pos(), actor->pos())))
			hostile = a;
	}
	if(!actor || !hostile) {
		check(false, "a squad member and an AI unit");
		state = saved_state;
		return failures;
	}
	EntityRef ref = actor->ref(), href = hostile->ref();
	// One AI unit: the others (and turrets) are taken off the map
	for(int n = 0; n < world->entityCount(); n++)
		if(Entity *e = world->refEntity(n); e && e != actor && e != hostile &&
		   (dynamic_cast<Actor *>(e) || dynamic_cast<Turret *>(e)))
			world->removeEntity(e->ref());
	const NaviMap *hnavi = world->naviMap(href);
	// The AI unit 10 - 25 tiles from the squad member, on a spot it can walk from
	auto farSpot = [&](const int3 &from, float lo, float hi, int3 &out) {
		for(int q = 0; hnavi && q < hnavi->quadCount(); q++) {
			const auto &quad = (*hnavi)[q];
			if(quad.is_disabled || quad.rect.width() < 2 || quad.rect.height() < 2)
				continue;
			int3 c(quad.rect.center().x, (int)quad.min_height, quad.rect.center().y);
			float d = distance(float3(from), float3(c));
			if(d >= lo && d <= hi && hnavi->isReachable(from, c)) {
				out = c;
				return true;
			}
		}
		return false;
	};
	int3 spot;
	if(!farSpot((int3)actor->pos(), 40.0f, 100.0f, spot)) {
		check(false, "a spot for the AI unit");
		state = saved_state;
		return failures;
	}
	hostile->setPos(float3(spot));
	auto *brain = dynamic_cast<ActorBrain *>(hostile->AI());
	AINature nature = brain->nature();
	brain->setNature(AINature::dummy); // part 1 drives the unit's move itself
	sp->engageForTest(href);
	auto step = [&](int n) {
		for(int i = 0; i < n; i++)
			world->simulate(1.0 / 60.0);
		actor = world->refEntity<Actor>(ref);
		hostile = world->refEntity<Actor>(href);
	};
	step(2);
	check(sp->combatMode() == CombatMode::turn_based && sp->isTurnBasedPlayerTurn(),
		  "TB combat, the player's turn");
	sp->endTurn();
	step(1);
	check(sp->isEnemyTurn() && sp->isActiveEnemyTurnEntity(href), "the AI unit's turn");
	float ap0 = sp->enemyTurnAP(href);

	// 1. A walk longer than its AP: paid step by step, stops where the AP are gone
	int3 target;
	Path path;
	float cost = 0.0f;
	bool found = false;
	for(float lo : {60.0f, 40.0f, 24.0f})
		if(farSpot((int3)hostile->pos(), lo, 400.0f, target) &&
		   world->findPath(path, (int3)hostile->pos(), target, href) && !path.empty()) {
			cost = sp->movementAPCost(href, path.length());
			if(cost > ap0 + 1.0f) {
				found = true;
				break;
			}
		}
	if(found) {
		world->sendOrder(new MoveOrder(target, false), href);
		float walked = 0.0f;
		float3 last = hostile->pos();
		float max_drop = 0.0f, prev_ap = ap0;
		for(int i = 0; i < 20; i++) {
			step(1);
			walked += distance(hostile->pos(), last);
			last = hostile->pos();
			max_drop = max(max_drop, prev_ap - sp->enemyTurnAP(href));
			prev_ap = sp->enemyTurnAP(href);
		}
		float mid = sp->enemyTurnAP(href);
		check(mid < ap0 - 0.05f && mid > ap0 - 2.0f && max_drop < 0.5f,
			  format("walking: % of % AP paid so far (at most % a frame), not % up front",
					 ap0 - mid, ap0, max_drop, cost));
		for(int i = 0; i < 60 * 30 && hostile->currentOrder() == OrderTypeId::move; i++) {
			step(1);
			walked += distance(hostile->pos(), last);
			last = hostile->pos();
		}
		float walk_cost = sp->movementAPCost(href, walked);
		check(sp->enemyTurnAP(href) == 0.0f && distance(hostile->pos(), float3(target)) > 3.0f &&
				  fabsf(walk_cost - ap0) < 0.5f,
			  format("stopped short at 0 AP: walked % AP worth of its %", walk_cost, ap0));
	} else
		check(false, "a walk longer than the AI unit's AP");

	// 2. Its turn ends once it is out of AP; the player's turn comes back
	int frames = 0;
	while(frames < 60 * 10 && !sp->isTurnBasedPlayerTurn()) {
		step(1);
		frames++;
	}
	check(sp->isTurnBasedPlayerTurn() && frames < 60 * 3,
		  format("the enemy turn ended % s after the AP ran out", frames / 60.0f));

	// 3. An idle unit (nothing to do, its AP unchanged) ends its turn on its own (0x5128f0)
	sp->endTurn();
	frames = 0;
	while(frames < 60 * 40 && !sp->isTurnBasedPlayerTurn()) {
		step(1);
		frames++;
	}
	check(sp->isTurnBasedPlayerTurn() && frames < 60,
		  format("an idle AI unit's turn ends after % s with its AP kept", frames / 60.0f));

	// 4. Its own brain: the turn ends, and no move is paid when it is ordered
	brain->setNature(nature);
	hostile->setPos(float3(spot));
	sp->endTurn();
	frames = 0;
	bool upfront = false, moved = false;
	auto was = hostile->currentOrder();
	float ap_prev = sp->enemyTurnAP(href);
	while(frames < 60 * 60 && !sp->isTurnBasedPlayerTurn()) {
		step(1);
		frames++;
		if(!hostile || hostile->isDead())
			break;
		auto now = hostile->currentOrder();
		float ap = sp->enemyTurnAP(href);
		bool moving = isOneOf(now, OrderTypeId::move, OrderTypeId::track);
		if(moving && !isOneOf(was, OrderTypeId::move, OrderTypeId::track) && ap_prev - ap > 0.5f)
			upfront = true;
		moved |= moving;
		was = now;
		ap_prev = ap;
	}
	check(sp->isTurnBasedPlayerTurn() && !upfront,
		  format("its own turn ends after % s (moved: %), no move paid up front", frames / 60.0f,
				 moved ? "yes" : "no"));
	state = saved_state;
	return failures;
}

// A poor but legal shot still fires when the tactic leaves a converted raider in place.
static int testRetailRangedAI(const string &map_name) {
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	state = CampaignState();
	auto run = [&]() -> bool {
		World world(map_name, World::Mode::single_player);
		world.assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab1", "male"));
		auto *sp = dynamic_cast<SinglePlayerMode *>(world.gameMode());
		Actor *target = sp && sp->pcAt(0) ? world.refEntity<Actor>(sp->pcAt(0)->entityRef()) : nullptr;
		if(!target)
			return false;
		target->setMaxHitPoints(500);
		target->setHitPoints(500);
		Actor *shooter = nullptr;
		for(int n = 0; n < world.entityCount(); n++) {
			Actor *candidate = world.refEntity<Actor>(n);
			if(!candidate || !candidate->AI() || candidate->isDormant() ||
			   !world.factionsHostile(candidate->factionId(), target->factionId()))
				continue;
			int tactic;
			bool cover, sneak, sleep;
			candidate->retailBaseAI(tactic, cover, sneak, sleep);
			if(tactic == int(AITactic::hold) && !sleep && candidate->inventory().weapon().hasRangedAttack()) {
				shooter = candidate;
				break;
			}
		}
		if(!shooter)
			return false;
		for(int n = 0; n < world.entityCount(); n++)
			if(Entity *e = world.refEntity(n); e && e != shooter && e != target &&
			   (dynamic_cast<Actor *>(e) || dynamic_cast<Turret *>(e)))
				world.removeEntity(e->ref());
		auto *brain = static_cast<ActorBrain *>(shooter->AI());
		brain->setMoveState("Stationary", "");
		brain->setMovePriority(9);
		auto &inv = const_cast<ActorInventory &>(shooter->inventory());
		Weapon weapon = inv.weapon();
		if(weapon.needAmmo() && inv.ammo().count == 0) {
			int entry = inv.findAmmo(weapon);
			if(entry < 0 || !inv.equip(entry, 1))
				return false;
		}
		auto mode = shooter->validateAttackMode(none);
		if(!mode)
			return false;
		const NaviMap *nav = world.naviMap(shooter->ref());
		const int3 start = int3(target->pos());
		float chance = 0.0f;
		for(int q = 0; nav && q < nav->quadCount(); q++) {
			const auto &quad = (*nav)[q];
			int3 pos(quad.rect.center().x, (int)quad.min_height, quad.rect.center().y);
			float range = distance(float3(pos), float3(start));
			if(quad.is_disabled || range < 24.0f || range > 76.0f || !nav->isReachable(start, pos))
				continue;
			shooter->setPos(float3(pos));
			shooter->setDir(normalize((target->pos() - shooter->pos()).xz()));
			if(!shooter->canSee(target->ref()) || shooter->retailAttackFlags(mode, *target))
				continue;
			target->setBonusAC(0);
			chance = shooter->retailHitChance(weapon, target, false, 0);
			if(chance > 0.25f)
				target->setBonusAC(int(std::ceil(chance * 100.0f)) - 22);
			chance = shooter->retailHitChance(weapon, target, false, 0);
			if(chance > 0.0f && chance < 0.30f)
				break;
			chance = 0.0f;
		}
		if(chance == 0.0f) {
			printf("  No clear 1–29%% shot found for the stationary raider\n");
			return false;
		}
		float3 before = shooter->pos();
		int rounds = inv.ammo().count;
		for(int i = 0; i < 60 * 8 && inv.ammo().count >= rounds; ++i)
			world.simulate(1.0 / 60.0);
		bool fired = inv.ammo().count < rounds;
		bool held = distance(shooter->pos(), before) < 1.0f;
		printf("  Stationary raider, %.0f%% shot: %s, ammo %d -> %d\n", chance * 100.0f,
			   held ? "held position" : "moved", rounds, inv.ammo().count);
		return fired && held;
	};
	bool passed = run();
	state = saved_state;
	return passed ? 0 : 1;
}

// fin24: a ladder climb pays each step at the climbing rate (0x55ba20 factor 1.0: 1 AP per
// tile) and stops where the AP run out; the unit hangs there (Climb) and its next move climbs
// on up or down (LadderMap::hangingPath).
int testFin24LadderAP(World &world, SinglePlayerMode &sp, EntityRef ref, EntityRef keeper,
					  const LadderMap::Link &link) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("    %-68s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &state = SinglePlayerMode::campaignState();
	if(!world.refEntity<Actor>(keeper)) {
		// (MP Assault maps, MissionZ18: no hostile to keep combat, and with it TB, going)
		printf("    (TB climb check skipped: no hostile on the map to keep combat going)\n");
		return 0;
	}
	CombatMode saved_mode = state.combat_mode;
	state.combat_mode = CombatMode::turn_based;
	SoldierRPG *rpg = sp.soldierRPGForEntity(ref);
	Actor *actor = world.refEntity<Actor>(ref);
	if(!rpg || !actor) {
		check(false, "a squad member with a sheet");
		state.combat_mode = saved_mode;
		return failures;
	}
	// TB lasts while combat does: the one hostile testLadders keeps (deactivated, far away) is
	// engaged
	if(Actor *k = world.refEntity<Actor>(keeper)) {
		sp.engageForTest(keeper);
		if(const NaviMap *navi = world.naviMap(keeper))
			for(int q = 0; q < navi->quadCount(); q++) {
				const auto &quad = (*navi)[q];
				int3 p = asXZY(quad.rect.min(), (int)quad.max_height);
				if(!quad.is_disabled && quad.rect.width() >= 4 && quad.rect.height() >= 4 &&
				   distance(float2(p.xz()), float2(link.bottom.xz())) > 60.0f) {
					k->setPos(float3(p));
					break;
				}
			}
	}
	auto step = [&](int n) {
		for(int i = 0; i < n; i++) {
			world.simulate(1.0 / 60.0);
			actor = world.refEntity<Actor>(ref);
			actor->setHitPoints(max(actor->hitPoints(), 5000));
		}
	};
	auto settle = [&]() {
		for(int i = 0; i < 60 * 40 && (actor->currentOrder() == OrderTypeId::move ||
										actor->hasPendingOrders());
			i++)
			step(1);
		step(3);
	};
	check(fabsf(sp.movementAPCost(ref, 4.0f, true) - 1.0f) < 1e-4f &&
			  fabsf(sp.movementAPCost(ref, 4.0f, true) / sp.movementAPCost(ref, 4.0f) - 1.5f) < 1e-3f,
		  "a climbed tile costs 1 AP, 1.5 times a walked one");
	// Up the ladder; once on it, AP for 40 % of the rest of the climb
	auto stopMidClimb = [&](float &paid, float &climbed) {
		actor->setPos(float3(link.bottom));
		step(2);
		rpg->ap = 100.0f;
		world.sendOrder(new MoveOrder(link.top, false), ref);
		for(int i = 0; i < 60 * 20 && actor->action() != Action::climb_up; i++)
			step(1);
		if(actor->action() != Action::climb_up)
			return false;
		float y0 = actor->pos().y;
		paid = (float(link.top.y) - y0) / world_units_per_retail_tile * 0.4f;
		rpg->ap = paid;
		settle();
		climbed = actor->pos().y - y0;
		return true;
	};
	float paid = 0.0f, climbed = 0.0f;
	if(stopMidClimb(paid, climbed)) {
		float rate = climbed > 0.5f ? paid / (climbed / world_units_per_retail_tile) : 0.0f;
		check(rpg->ap == 0.0f && world.isHangingOnLadder(ref) &&
				  actor->pos().y > float(link.bottom.y) && actor->pos().y < float(link.top.y) &&
				  rate > 0.8f && rate < 1.25f,
			  format("out of AP mid-climb: hangs at y % (% - %), % AP for % tiles up",
					 actor->pos().y, link.bottom.y, link.top.y, paid,
					 climbed / world_units_per_retail_tile));
		if(actor->proto().climbAnimId(Action::climb) != -1)
			check(actor->action() == Action::climb, "hanging: the Climb animation");
		// next turn: on down the ladder
		rpg->ap = 100.0f;
		world.sendOrder(new MoveOrder(link.bottom, false), ref);
		settle();
		check(distance(actor->pos(), float3(link.bottom)) < 2.5f && !world.isHangingOnLadder(ref),
			  format("with AP again: climbs down from there (at % % %)", actor->pos().x,
					 actor->pos().y, actor->pos().z));
	} else
		check(false, "the climb starts");
	if(stopMidClimb(paid, climbed)) {
		rpg->ap = 100.0f;
		world.sendOrder(new MoveOrder(link.top, false), ref);
		settle();
		check(distance(actor->pos(), float3(link.top)) < 2.5f && !world.isHangingOnLadder(ref),
			  format("with AP again: climbs on up from there (at % % %)", actor->pos().x,
					 actor->pos().y, actor->pos().z));
		// CTB: a stop on the ladder never happens (no AP charge)
	} else
		check(false, "the second climb starts");
	state.combat_mode = saved_mode;
	rpg->ap = 100.0f;
	return failures;
}

// fin25: commands to a climbing unit (0x5747e0): Stop hangs it on the ladder at once
// (0x55cf90 -> 0x542ac0: Climb), a new move paths from where it is (0x55d660), an attack or a
// stance change is refused and the climb goes on (0x546760 / 0x5464d0). Hanging is the climb
// animation (0x541cf0), so a climber stopped 1 or 2 above the foot hangs too. A unit that
// hangs prices a move at the climb rate (move cursor 0x55aff0).
int testFin25LadderCommands(World &world, SinglePlayerMode &sp, EntityRef ref,
							const LadderMap::Link &link) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("    %-68s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	Actor *actor = world.refEntity<Actor>(ref);
	if(!actor) {
		check(false, "a squad member");
		return failures;
	}
	auto step = [&](int n) {
		for(int i = 0; i < n; i++) {
			world.simulate(1.0 / 60.0);
			actor = world.refEntity<Actor>(ref);
			actor->setHitPoints(max(actor->hitPoints(), 5000));
		}
	};
	auto settle = [&]() {
		for(int i = 0; i < 60 * 40 && (actor->currentOrder() == OrderTypeId::move ||
										actor->hasPendingOrders());
			i++)
			step(1);
		step(3);
	};
	bool has_climb_anim = actor->proto().climbAnimId(Action::climb) != -1;
	// From the foot, up, until the unit is `rise` above the foot in the climb animation
	auto startClimb = [&](float rise) {
		actor->setPos(float3(link.bottom));
		actor->setOrder(POrder(new IdleOrder()), true);
		step(2);
		world.sendOrder(new MoveOrder(link.top, false), ref);
		for(int i = 0; i < 60 * 30; i++) {
			if(actor->action() == Action::climb_up &&
			   actor->pos().y >= float(link.bottom.y) + rise)
				return true;
			step(1);
		}
		return false;
	};
	float mid = float(link.top.y - link.bottom.y) * 0.5f;
	if(link.top.y - link.bottom.y < 6) {
		printf("    (ladder too short for the fin25 checks)\n");
		return 0;
	}

	// Stop mid-climb: idle at once, hanging, and it stays there
	if(startClimb(mid)) {
		float y0 = actor->pos().y;
		world.sendOrder(new IdleOrder(), ref);
		step(3);
		float y1 = actor->pos().y;
		step(60);
		check(actor->currentOrder() == OrderTypeId::idle && world.isHangingOnLadder(ref) &&
				  fabsf(y1 - y0) < 1.5f && fabsf(actor->pos().y - y1) < 0.01f &&
				  (!has_climb_anim || actor->action() == Action::climb),
			  format("Stop mid-climb: hangs at once at y % (stopped at %)", actor->pos().y, y0));
		check(actor->isClimbing() == has_climb_anim,
			  "hanging: isClimbing (move cursor at the climb rate)");
		// a hanging unit's move climbs on from there
		world.sendOrder(new MoveOrder(link.bottom, false), ref);
		settle();
		check(distance(actor->pos(), float3(link.bottom)) < 2.5f && !world.isHangingOnLadder(ref) &&
				  !actor->isClimbing(),
			  format("then down from there, standing at the foot (at % % %)", actor->pos().x,
					 actor->pos().y, actor->pos().z));
	} else
		check(false, "the climb starts (Stop)");

	// A new move mid-climb: it turns back at once (no climb to the top first)
	if(startClimb(mid)) {
		float y0 = actor->pos().y, max_y = y0;
		world.sendOrder(new MoveOrder(link.bottom, false), ref);
		// fin26: during the command's reaction delay (0x104b) the climb goes on; the new move
		// paths from where the unit is when the delay ends
		for(int i = 0; i < 60 * 40 && actor->hasPendingOrders(); i++) {
			step(1);
			y0 = max_y = actor->pos().y;
		}
		for(int i = 0; i < 60 * 40 && (actor->currentOrder() == OrderTypeId::move ||
										actor->hasPendingOrders());
			i++) {
			step(1);
			max_y = max(max_y, actor->pos().y);
		}
		step(3);
		check(max_y < y0 + 1.5f && distance(actor->pos(), float3(link.bottom)) < 2.5f,
			  format("a new move mid-climb paths from there: highest y % (ordered at %), at the "
					 "foot",
					 max_y, y0));
	} else
		check(false, "the climb starts (new move)");

	// An attack or a stance change while climbing is refused; the climb goes on to the top
	if(startClimb(mid)) {
		bool attack_taken = world.sendOrder(new AttackOrder(none, float3(link.bottom)), ref);
		bool stance_taken = world.sendOrder(new ChangeStanceOrder(Stance::crouch), ref);
		bool still_climbing =
			actor->currentOrder() == OrderTypeId::move && !actor->hasPendingOrders();
		settle();
		check(!attack_taken && !stance_taken && still_climbing &&
				  distance(actor->pos(), float3(link.top)) < 2.5f &&
				  actor->stance() == Stance::stand,
			  format("attack / stance change refused while climbing; the climb ends at the top "
					 "(at % % %)",
					 actor->pos().x, actor->pos().y, actor->pos().z));
	} else
		check(false, "the climb starts (attack)");

	// Stopped 1 - 2 above the foot: still hanging (retail tests the animation)
	if(has_climb_anim && startClimb(0.6f)) {
		float y0 = actor->pos().y;
		if(y0 < float(link.bottom.y) + 2.4f) {
			world.sendOrder(new IdleOrder(), ref);
			step(30);
			check(world.isHangingOnLadder(ref) && actor->action() == Action::climb &&
					  actor->pos().y > float(link.bottom.y) &&
					  actor->pos().y <= float(link.bottom.y) + 2.0f,
				  format("Stop just above the foot: hangs at y % (foot %)", actor->pos().y,
						 link.bottom.y));
			Path path;
			bool found = world.findPath(path, int3(actor->pos()), link.bottom, ref);
			check(found && !path.empty() && path.isClimb(PathPos()),
				  "its path to the foot climbs down the ladder");
			world.sendOrder(new MoveOrder(link.bottom, false), ref);
			settle();
			check(distance(actor->pos(), float3(link.bottom)) < 2.5f &&
					  !world.isHangingOnLadder(ref),
				  "then stands at the foot");
		} else
			printf("    (first climb step above 2.4: near-foot check skipped)\n");
	}
	actor->setOrder(POrder(new IdleOrder()), true);
	step(2);
	return failures;
}

// fin26: every command empties the unit's queue (0x545a10); a queued command waits out the
// random reaction delay draw(0, (15 - maxAP) * 0.04 + 0.1) when it is over 0.07 (0x57669f),
// and a pending delay is not rolled again; while climbing a use (command 4, 0x548c40) is refused
// and the inventory commands (5 / 6 / 7) run at once, the climb going on.
int testFin26Commands(World &world, SinglePlayerMode &sp, EntityRef ref, EntityRef other,
					  const LadderMap::Link &link) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("    %-68s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	Actor *actor = world.refEntity<Actor>(ref);
	SoldierRPG *rpg = sp.soldierRPGForEntity(ref);
	if(!actor || !rpg) {
		check(false, "a squad member");
		return failures;
	}
	auto step = [&](int n) {
		for(int i = 0; i < n; i++) {
			world.simulate(1.0 / 60.0);
			actor = world.refEntity<Actor>(ref);
			actor->setHitPoints(max(actor->hitPoints(), 5000));
		}
	};
	auto settle = [&]() {
		for(int i = 0; i < 60 * 40 && (actor->currentOrder() == OrderTypeId::move ||
										actor->hasPendingOrders());
			i++)
			step(1);
		step(3);
	};
	if(link.top.y - link.bottom.y < 6) {
		printf("    (ladder too short for the fin26 checks)\n");
		return 0;
	}
	float saved_max_ap = rpg->max_ap;
	rpg->max_ap = 5.0f; // delays up to 0.5 s

	// The reaction delay: some moves start at once, the others after their delay (> 0.07,
	// < 0.5 s), never sooner; a second command during a delay waits for the same delay and is
	// the only one that runs (the first is dropped)
	int delayed = 0, at_once = 0, early = 0, late = 0, rerolled = 0, both_ran = 0;
	for(int n = 0; n < 24; n++) {
		actor->setPos(float3(link.bottom));
		actor->setOrder(POrder(new IdleOrder()), true);
		step(40); // any delay of the last round is over
		world.sendOrder(new MoveOrder(link.top, false), ref);
		float delay = actor->commandDelay();
		if(delay <= 0.0f) {
			at_once++;
			continue;
		}
		delayed++;
		if(delay <= 0.07f || delay > 0.5f)
			late++;
		// a second command half way: not rolled again, it replaces the first
		int frames = 0;
		bool second = (n % 2) == 0;
		bool first_ran = false;
		while(actor->hasPendingOrders() && frames < 60) {
			if(actor->currentOrder() == OrderTypeId::move)
				first_ran = true;
			if(second && frames == 2) {
				float left = actor->commandDelay();
				world.sendOrder(new MoveOrder(link.bottom + int3(0, 0, 0), false), ref);
				if(fabsf(actor->commandDelay() - left) > 1e-5f)
					rerolled++;
			}
			step(1);
			frames++;
		}
		if(first_ran)
			early++;
		// started within a frame of the delay's end, not before
		if(frames < int(delay * 60.0f) - 1 || frames > int(delay * 60.0f) + 2)
			late++;
		if(second) {
			// the second move (to where the unit stands) ends at once: the first never ran
			step(3);
			if(actor->currentOrder() == OrderTypeId::move || actor->pos().y > link.bottom.y + 1.0f)
				both_ran++;
		}
	}
	check(delayed > 0 && at_once > 0 && early == 0 && late == 0,
		  format("reaction delay: % of 24 moves delayed (0.07 - 0.5 s, started on time), % at once",
				 delayed, at_once));
	check(rerolled == 0 && both_ran == 0,
		  "a command during a delay waits for it; the queue holds only the last command");

	// Queue emptying: two moves in one frame while walking: only the last one runs
	{
		actor->setPos(float3(link.bottom));
		actor->setOrder(POrder(new IdleOrder()), true);
		step(40);
		rpg->max_ap = 20.0f; // no delay
		world.sendOrder(new MoveOrder(link.top, false), ref);
		step(4);
		world.sendOrder(new MoveOrder(link.top, false), ref);
		world.sendOrder(new MoveOrder(link.bottom, false), ref);
		float max_y = actor->pos().y;
		for(int i = 0; i < 60 * 20 && (actor->currentOrder() == OrderTypeId::move ||
										actor->hasPendingOrders());
			i++) {
			step(1);
			max_y = max(max_y, actor->pos().y);
		}
		check(max_y < float(link.bottom.y) + 3.0f &&
				  distance(actor->pos(), float3(link.bottom)) < 2.5f,
			  format("two commands at once: only the last runs (highest y %, foot %)", max_y,
					 link.bottom.y));
	}

	// While climbing: a use is refused, an equip / drop runs at once and the climb goes on
	rpg->max_ap = 20.0f;
	actor->setPos(float3(link.bottom));
	actor->setOrder(POrder(new IdleOrder()), true);
	step(2);
	world.sendOrder(new MoveOrder(link.top, false), ref);
	for(int i = 0; i < 60 * 30 && !(actor->action() == Action::climb_up &&
									  actor->pos().y >= float(link.bottom.y) + 2.5f);
		i++)
		step(1);
	if(actor->action() == Action::climb_up) {
		bool use_taken = other && world.sendOrder(new InteractOrder(other), ref);
		ProtoIndex knife = findProto("knife", ProtoId::weapon);
		bool equipped = false, dropped = false;
		if(knife.isValid()) {
			actor->giveItem(Item(knife), 2);
			bool taken = world.sendOrder(new EquipItemOrder(Item(knife), 0), ref);
			equipped = taken && actor->inventory().handItem(0) == Item(knife) &&
					   actor->isClimbing() && actor->currentOrder() == OrderTypeId::move &&
					   !actor->hasPendingOrders();
			int idx = actor->inventory().find(Item(knife));
			int count = idx == -1 ? 0 : actor->inventory()[idx].count;
			taken = world.sendOrder(new DropItemOrder(Item(knife), 1), ref);
			int idx2 = actor->inventory().find(Item(knife));
			int count2 = idx2 == -1 ? 0 : actor->inventory()[idx2].count;
			dropped = taken && count2 == count - 1 && actor->isClimbing() &&
					  !actor->hasPendingOrders();
		}
		// Retail bug I2 (fixed): a steal while climbing is refused before the steal AP are
		// charged (retail paid them, then refused)
		bool steal_kept_ap = true;
		if(Actor *victim = other ? world.refEntity<Actor>(other) : nullptr; victim) {
			CombatMode old_cm = SinglePlayerMode::campaignState().combat_mode;
			SinglePlayerMode::campaignState().combat_mode = CombatMode::ctb;
			float old_ap = rpg->ap;
			rpg->ap = 20.0f;
			bool caught = false;
			sp.stealItem(actor, victim, 0, 1, false, caught);
			steal_kept_ap = rpg->ap == 20.0f && !caught && actor->isClimbing();
			rpg->ap = old_ap;
			SinglePlayerMode::campaignState().combat_mode = old_cm;
		}
		check(steal_kept_ap, "steal while climbing: refused, no AP spent (bug I2 fixed)");
		bool still = actor->currentOrder() == OrderTypeId::move && actor->isClimbing();
		settle();
		check(!use_taken && still && distance(actor->pos(), float3(link.top)) < 2.5f,
			  format("use refused while climbing; the climb ends at the top (at % % %)",
					 actor->pos().x, actor->pos().y, actor->pos().z));
		check(equipped && dropped, "equip / drop while climbing: done at once, still climbing");
	} else
		check(false, "the climb starts (fin26)");

	// Walking: an equip runs at once and the walk goes on (FreeFT stopped the walk)
	{
		actor->setPos(float3(link.bottom));
		actor->setOrder(POrder(new IdleOrder()), true);
		step(2);
		int3 dest = link.bottom;
		Path path;
		for(int d = 40; d >= 12 && dest == link.bottom; d -= 4)
			for(int3 off : {int3(d, 0, 0), int3(-d, 0, 0), int3(0, 0, d), int3(0, 0, -d)})
				if(world.findPath(path, link.bottom, link.bottom + off, ref) && !path.empty() &&
				   path.length() < float(d) * 1.5f && !path.isClimb(PathPos())) {
					dest = link.bottom + off;
					break;
				}
		ProtoIndex knife = findProto("knife", ProtoId::weapon);
		if(dest != link.bottom && knife.isValid()) {
			actor->giveItem(Item(knife), 1);
			world.sendOrder(new UnequipItemOrder(ItemType::weapon, 0), ref);
			step(3);
			world.sendOrder(new MoveOrder(dest, false), ref);
			for(int i = 0; i < 60 && actor->currentOrder() != OrderTypeId::move; i++)
				step(1);
			step(6);
			bool walking = actor->currentOrder() == OrderTypeId::move && !actor->isClimbing();
			bool taken = world.sendOrder(new EquipItemOrder(Item(knife), 0), ref);
			bool at_once = taken && actor->inventory().handItem(0) == Item(knife) &&
						   actor->currentOrder() == OrderTypeId::move && !actor->hasPendingOrders();
			float3 at_equip = actor->pos();
			step(10);
			bool goes_on = actor->currentOrder() == OrderTypeId::move &&
						   distance(actor->pos(), at_equip) > 1.0f;
			settle();
			check(walking && at_once && goes_on && distance(actor->pos(), float3(dest)) < 5.0f,
				  format("equip while walking: done at once, the walk goes on (% % %, % from its end)",
						 walking, at_once, goes_on, distance(actor->pos(), float3(dest))));
		} else
			printf("    (no straight walk from the foot: walking equip check skipped)\n");
	}
	actor->setOrder(POrder(new IdleOrder()), true);
	step(2);
	rpg->max_ap = saved_max_ap;
	return failures;
}

// fin27: armour put on / taken off while the unit climbs or walks. Retail changes it at once
// (commands 6 / 7 in the dispatcher; the armour's slot hook 0x5bf690 swaps the sprite) and the
// move goes on; FreeFT replaces the actor to change the sprite, and the replacement takes over
// the running move (Actor::takeOverFrom). Checked in real time, CTB, TB and ITB: the armour is
// on (off) at once, the unit keeps its ref, its move, its climb animation and its queued
// command with the reaction delay, and it arrives.
int testFin27Armour(World &world, SinglePlayerMode &sp, EntityRef ref, EntityRef keeper,
					const LadderMap::Link &link) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("    %-68s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	Actor *actor = world.refEntity<Actor>(ref);
	SoldierRPG *rpg = sp.soldierRPGForEntity(ref);
	if(!actor || !rpg) {
		check(false, "a squad member");
		return failures;
	}
	if(link.top.y - link.bottom.y < 6)
		return 0;
	// an armour the unit can wear, with an armoured sprite
	Item armour;
	const auto &base = *actor->proto().actor;
	for(int n = 0; n < countProtos(ProtoId::armour) && armour.isDummy(); n++) {
		const Proto &p = getProto(n, ProtoId::armour);
		if(p.is_dummy)
			continue;
		Item item(p.index());
		if(findProto(base.id + ":" + p.id, ProtoId::actor_armour) &&
		   actor->retailCanUse(item, RetailUseParams::not_held) == RetailUseReason::ok)
			armour = item;
	}
	if(armour.isDummy()) {
		printf("    (no armour with a sprite for %s: armour checks skipped)\n", base.id.c_str());
		return 0;
	}
	string armoured_id = base.id + ":" + armour.id();
	auto step = [&](int n) {
		for(int i = 0; i < n; i++) {
			world.simulate(1.0 / 60.0);
			actor = world.refEntity<Actor>(ref);
			actor->setHitPoints(max(actor->hitPoints(), 5000));
			rpg->ap = max(rpg->ap, 50.0f);
		}
	};
	auto settle = [&]() {
		for(int i = 0; i < 60 * 40 && actor && (actor->currentOrder() == OrderTypeId::move ||
												 actor->hasPendingOrders());
			i++)
			step(1);
		step(3);
	};
	auto reset = [&]() {
		if(!actor->inventory().armour().isDummy()) {
			world.sendOrder(new UnequipItemOrder(ItemType::armour), ref);
			step(2);
		}
		actor->setPos(float3(link.bottom));
		actor->setOrder(POrder(new IdleOrder()), true);
		step(40); // any delay is over; any armour swap done
	};
	auto worn = [&](bool on) {
		return on ? actor->inventory().armour() == armour && actor->proto().id == armoured_id :
					actor->inventory().armour().isDummy() && actor->proto().id == base.id;
	};
	auto &state = SinglePlayerMode::campaignState();
	CombatMode saved_mode = state.combat_mode;
	float saved_max_ap = rpg->max_ap;
	rpg->max_ap = 20.0f; // no reaction delay (maxAP 20: r = draw(0, 0) never > 0.07)
	bool has_keeper = world.refEntity<Actor>(keeper) != nullptr;
	if(Actor *k = world.refEntity<Actor>(keeper)) {
		sp.engageForTest(keeper);
		if(const NaviMap *navi = world.naviMap(keeper))
			for(int q = 0; q < navi->quadCount(); q++) {
				const auto &quad = (*navi)[q];
				int3 pq = asXZY(quad.rect.min(), (int)quad.max_height);
				if(!quad.is_disabled && quad.rect.width() >= 4 && quad.rect.height() >= 4 &&
				   distance(float2(pq.xz()), float2(link.bottom.xz())) > 60.0f) {
					k->setPos(float3(pq));
					break;
				}
			}
	}
	for(CombatMode mode : {CombatMode::real_time, CombatMode::ctb, CombatMode::turn_based,
						   CombatMode::itb}) {
		if(!has_keeper && (mode == CombatMode::turn_based || mode == CombatMode::itb))
			continue; // (no hostile to keep combat going)
		const char *mname = mode == CombatMode::real_time ? "RT" :
							mode == CombatMode::ctb		  ? "CTB" :
							mode == CombatMode::turn_based ? "TB" :
															 "ITB";
		state.combat_mode = mode;
		// Up the ladder, armour on mid-climb; down, armour off mid-climb
		for(bool on : {true, false}) {
			if(on) {
				reset();
				actor->giveItem(armour, 1);
			} else {
				actor->setOrder(POrder(new IdleOrder()), true);
				step(10);
			}
			int3 dest = on ? link.top : link.bottom;
			world.sendOrder(new MoveOrder(dest, false), ref);
			Action::Type want = on ? Action::climb_up : Action::climb_down;
			float mid = float(link.bottom.y + link.top.y) * 0.5f;
			for(int i = 0; i < 60 * 30 && !(actor->action() == want &&
											  (on ? actor->pos().y >= float(link.bottom.y) + 2.5f :
													actor->pos().y <= mid));
				i++)
				step(1);
			if(actor->action() != want || (on != worn(false))) {
				check(false, format("% climb % starts (%)", mname, on ? "up" : "down", on));
				continue;
			}
			bool taken = on ? world.sendOrder(new EquipItemOrder(armour), ref) :
							  world.sendOrder(new UnequipItemOrder(ItemType::armour), ref);
			bool at_once = taken && (on ? actor->inventory().armour() == armour :
										  actor->inventory().armour().isDummy()) &&
						   !actor->hasPendingOrders();
			float y0 = actor->pos().y;
			step(1);
			bool swapped = actor && worn(on) && actor->ref() == ref && sp.isValidIndex(sp.findPC(ref));
			bool climbing = actor->currentOrder() == OrderTypeId::move && actor->action() == want;
			step(10);
			bool goes_on = on ? actor->pos().y > y0 + 0.3f : actor->pos().y < y0 - 0.3f;
			settle();
			check(at_once && swapped && climbing && goes_on &&
					  distance(actor->pos(), float3(dest)) < 2.5f,
				  format("% armour % mid-climb: at once %, new sprite %, climbs on % %, arrives "
						 "(% from the %)",
						 mname, on ? "on" : "off", at_once, swapped, climbing, goes_on,
						 distance(actor->pos(), float3(dest)), on ? "top" : "foot"));
		}
		// Walking from the foot: armour on mid-walk, then off mid-walk on the way back
		reset();
		int3 dest = link.bottom;
		Path path;
		for(int d = 40; d >= 12 && dest == link.bottom; d -= 4)
			for(int3 off : {int3(d, 0, 0), int3(-d, 0, 0), int3(0, 0, d), int3(0, 0, -d)})
				if(world.findPath(path, link.bottom, link.bottom + off, ref) && !path.empty() &&
				   path.length() < float(d) * 1.5f && !path.isClimb(PathPos())) {
					dest = link.bottom + off;
					break;
				}
		if(dest == link.bottom) {
			printf("    (no straight walk from the foot: walking armour check skipped)\n");
			continue;
		}
		actor->giveItem(armour, 1);
		for(bool on : {true, false}) {
			int3 to = on ? dest : link.bottom;
			world.sendOrder(new MoveOrder(to, false), ref);
			for(int i = 0; i < 60 && actor->currentOrder() != OrderTypeId::move; i++)
				step(1);
			step(6);
			// fin28: well into the walk cycle, so the restart shows
			for(int i = 0; i < 60 && actor->frameIdx() < 4; i++)
				step(1);
			int frame0 = actor->frameIdx();
			bool walking = actor->currentOrder() == OrderTypeId::move && !actor->isClimbing();
			Action::Type walk_action = actor->action();
			bool taken = on ? world.sendOrder(new EquipItemOrder(armour), ref) :
							  world.sendOrder(new UnequipItemOrder(ItemType::armour), ref);
			float3 at_equip = actor->pos();
			step(1);
			bool swapped = worn(on) && actor->currentOrder() == OrderTypeId::move &&
						   actor->action() == walk_action;
			// fin28: the walk animation starts again from its first frame (0x5bf690 -> vfunc
			// 0xc -> 0x5df6d0); one 15 fps animation tick may have passed
			check(frame0 >= 4 && actor->frameIdx() <= 2,
				  format("% armour % mid-walk: the walk animation restarts (frame % -> %)", mname,
						 on ? "on" : "off", frame0, actor->frameIdx()));
			step(10);
			bool goes_on = actor->currentOrder() == OrderTypeId::move &&
						   distance(actor->pos(), at_equip) > 1.0f;
			settle();
			check(walking && taken && swapped && goes_on &&
					  distance(actor->pos(), float3(to)) < 5.0f,
				  format("% armour % mid-walk: at once, same walk anim %, walks on %, arrives (% "
						 "from its end)",
						 mname, on ? "on" : "off", swapped, goes_on,
						 distance(actor->pos(), float3(to))));
		}
	}
	// A command waiting out its reaction delay: the equip command empties the queue first, as
	// every retail command (0x5747e0 -> 0x545a10), and leaves the delay alone; the running walk
	// goes on through the swap and arrives
	state.combat_mode = CombatMode::real_time;
	{
		reset();
		actor->giveItem(armour, 1);
		rpg->max_ap = 20.0f;
		world.sendOrder(new MoveOrder(link.top, false), ref);
		for(int i = 0; i < 60 && actor->currentOrder() != OrderTypeId::move; i++)
			step(1);
		step(4);
		rpg->max_ap = 5.0f; // delays up to 0.5 s
		float delay = 0.0f;
		for(int n = 0; n < 40 && delay <= 0.0f; n++) {
			world.sendOrder(new MoveOrder(link.bottom + int3(1, 0, 0), false), ref);
			delay = actor->commandDelay();
		}
		bool queued = delay > 0.0f && actor->hasPendingOrders();
		world.sendOrder(new EquipItemOrder(armour), ref);
		bool emptied = !actor->hasPendingOrders() && actor->commandDelay() == delay;
		step(1);
		bool kept = worn(true) && actor->commandDelay() > 0.0f &&
					actor->commandDelay() < delay && actor->currentOrder() == OrderTypeId::move;
		settle();
		// (a roll of no delay ran its move at once: the walk may be that one)
		bool arrived = distance(actor->pos(), float3(link.top)) < 2.5f ||
					   distance(actor->pos(), float3(link.bottom + int3(1, 0, 0))) < 2.5f;
		check(queued && emptied && kept && arrived,
			  format("equip during a delay: queue emptied, delay kept, the walk arrives (% % % %)",
					 queued, emptied, kept, arrived));
		rpg->max_ap = 20.0f;
	}
	// Standing still: drop / equip / unequip are done at once with no animation (retail only
	// re-sets the current animation, 0x5546b0 / 0x554b90); armour too
	{
		reset();
		actor->giveItem(armour, 1);
		bool taken = world.sendOrder(new EquipItemOrder(armour), ref);
		bool at_once = taken && actor->inventory().armour() == armour &&
					   actor->currentOrder() == OrderTypeId::idle && !actor->hasPendingOrders();
		step(1);
		bool idle = worn(true) && actor->action() == Action::idle;
		world.sendOrder(new UnequipItemOrder(ItemType::armour), ref);
		step(1);
		bool off = worn(false) && actor->action() == Action::idle;
		check(at_once && idle && off,
			  format("standing: armour on / off at once, no animation (% % %)", at_once, idle, off));
	}
	// Saved in the middle of the walk the armour was put on in: the save holds it (orders are not
	// saved), and a unit spawned from that inventory has the armoured sprite
	{
		reset();
		actor->giveItem(armour, 1);
		world.sendOrder(new MoveOrder(link.top, false), ref);
		for(int i = 0; i < 60 && actor->currentOrder() != OrderTypeId::move; i++)
			step(1);
		step(4);
		world.sendOrder(new EquipItemOrder(armour), ref);
		step(1);
		bool walking = worn(true) && actor->currentOrder() == OrderTypeId::move;
		const PlayableCharacter *pc = nullptr;
		for(int i = 0; i < sp.pcCount(); i++)
			if(const PlayableCharacter *p = sp.pcAt(i); p && p->entityRef() == ref)
				pc = p;
		string name = pc ? pc->character().name() : string();
		const string slot = "fin27_armour_check";
		auto keep = state;
		bool saved = !name.empty() && SinglePlayerMode::saveCampaignSlot(slot, world.mapName());
		string loaded_map;
		bool loaded = saved && SinglePlayerMode::loadCampaignSlot(slot, loaded_map);
		auto it = state.soldiers.find(name);
		bool in_save = loaded && it != state.soldiers.end() &&
					   it->second.equipped_armour == armour.id();
		state = keep;
		rpg = sp.soldierRPGForEntity(ref);
		std::error_code ec;
		std::filesystem::remove(saveFilePath(slot), ec);
		ActorInventory inv = actor->inventory();
		Actor spawned(*actor->proto().actor, inv);
		check(walking && in_save && spawned.proto().id == armoured_id,
			  format("armour put on mid-walk: in the save (% % %), respawned armoured %", walking,
					 saved, loaded, spawned.proto().id == armoured_id));
		settle();
	}
	reset();
	int idx = actor->inventory().find(armour);
	if(idx != -1)
		const_cast<ActorInventory &>(actor->inventory()).remove(idx, actor->inventory()[idx].count);
	state.combat_mode = saved_mode;
	rpg->max_ap = saved_max_ap;
	return failures;
}

int testLadders(const string &map_name, bool verbose) {
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	const PlayableCharacter *pc = sp ? sp->pcAt(0) : nullptr;
	Actor *actor = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
	if(!actor) {
		printf("  %-16s FAILED (no squad member)\n", map_name.c_str());
		return 1;
	}
	const NaviMap *navi = world->naviMap(actor->boundingBox());
	const LadderMap &ladders = world->ladders();
	const auto &links = ladders.links(*navi);
	int failures = 0, climbed = 0;
	std::function<void()> clear_ladder;
	auto moveTo = [&](const int3 &target, bool &saw_climb) {
		world->sendOrder(new MoveOrder(target, false), actor->ref());
		for(int i = 0; i < 60 * 40; i++) {
			clear_ladder();
			world->simulate(1.0 / 60.0);
			sp->tick(1.0 / 60.0);
			actor->setHitPoints(max(actor->hitPoints(), 5000));
			if(actor->currentOrder() == OrderTypeId::move &&
			   actor->currentPath().empty() == false &&
			   isOneOf(actor->action(), Action::climb, Action::climb_up, Action::climb_down))
				saw_climb = true;
			if(actor->currentOrder() != OrderTypeId::move && !actor->hasPendingOrders() && i > 2) {
				if(verbose && distance(actor->pos(), float3(target)) >= 2.5f)
				{
					printf("      move ended after %d ticks (order %d) at %.1f %.1f %.1f\n", i, actor->currentOrder() ? (int)*actor->currentOrder() : -1,
						   actor->pos().x, actor->pos().y, actor->pos().z);
					for(int n = 0; n < world->entityCount(); n++)
						if(Entity *e = world->refEntity(n); e && e != actor &&
						   distance(e->pos().xz(), actor->pos().xz()) < 12.0f)
							printf("        near: %s idx %d at %.1f %.1f %.1f pc %d\n",
								   typeid(*e).name(), n, e->pos().x, e->pos().y, e->pos().z,
								   sp->findPC(e->ref()));
				}
				break;
			}
		}
		return distance(actor->pos(), float3(target)) < 2.5f;
	};
	// The other units (guards, raiders shooting the tester) are taken off the map: this checks
	// the climb, not the fights. One hostile is kept, deactivated, for the TB climb check
	// (combat, and with it TB, lasts while an engaged hostile lives)
	EntityRef keeper;
	for(int n = 0; n < world->entityCount(); n++)
		if(Actor *a = world->refEntity<Actor>(n);
		   a && a != actor && !keeper && a->factionId() > 0 && !a->isDead()) {
			a->deactivate();
			a->setOrder(POrder(new IdleOrder()), true);
			keeper = a->ref();
		}
	for(int n = 0; n < world->entityCount(); n++)
		if(Entity *other = world->refEntity(n);
		   other && other != actor && other->ref() != keeper &&
		   (dynamic_cast<Actor *>(other) || dynamic_cast<Turret *>(other)))
			world->removeEntity(other->ref());
	world->simulate(1.0 / 60.0);
	for(auto &link : links) {
		// a free spot far from this ladder for the units standing near it
		float3 spawn = actor->pos();
		for(int q = 0; q < navi->quadCount(); q++) {
			const auto &quad = (*navi)[q];
			int3 p = asXZY(quad.rect.min(), (int)quad.max_height);
			if(!quad.is_disabled && quad.rect.width() >= 8 && quad.rect.height() >= 8 &&
			   distance(float2(p.xz()), float2(link.bottom.xz())) > 40.0f) {
				spawn = float3(p);
				break;
			}
		}
		// Units at the foot or the top (guards, wanderers) are kept away: this checks the climb
		clear_ladder = [&, spawn, link]() {
			for(int n = 0; n < world->entityCount(); n++)
				if(Actor *other = world->refEntity<Actor>(n); other && other != actor)
					if(distance(other->pos().xz(), float2(link.bottom.xz())) < 8.0f ||
					   distance(other->pos().xz(), float2(link.top.xz())) < 8.0f)
						other->setPos(spawn);
		};
		clear_ladder();
		actor->setPos(float3(link.bottom));
		if(verbose) {
			for(int n = 0; n < world->entityCount(); n++)
				if(Entity *e = world->refEntity(n); e && e != actor) {
					FBox b = e->boundingBox();
					if(distance(b.center().xz(), float2(link.bottom.xz())) < 6.0f)
						printf("      near foot: %s type %d at %.1f %.1f %.1f size %.1f %.1f %.1f\n",
							   typeid(*e).name(), (int)e->typeId(), b.x(), b.y(), b.z(),
							   b.width(), b.height(), b.depth());
				}
			Path path;
			bool found = world->findPath(path, link.bottom, link.top, actor->ref());
			printf("    ladder %d: bottom %d %d %d top %d %d %d path %s len %.1f, climb anim %d\n",
				   link.column, link.bottom.x, link.bottom.y, link.bottom.z, link.top.x,
				   link.top.y, link.top.z, found ? "found" : "none", found ? path.length() : 0.0f,
				   actor->proto().climbAnimId(Action::climb));
			Path back;
			bool bfound = world->findPath(back, link.top, link.bottom, actor->ref());
			printf("      down path %s len %.1f\n", bfound ? "found" : "none", bfound ? back.length() : 0.0f);
		}
		bool climb_up = false, climb_down = false;
		bool up = moveTo(link.top, climb_up);
		float3 top_pos = actor->pos();
		if(verbose) {
			Path back;
			bool bfound = world->findPath(back, int3(actor->pos()), link.bottom, actor->ref());
			printf("      from top: down path %s len %.1f immobile %d\n", bfound ? "found" : "none",
				   bfound ? back.length() : 0.0f, (int)actor->isImmobile());
		}
		bool down = up && moveTo(link.bottom, climb_down);
		const IBox &col = ladders.column(link.column).box;
		bool ok = up && down && climb_up && climb_down;
		if(verbose || !ok)
			printf("    ladder %d (%d %d %d - %d %d %d): up %s%s, down %s%s (top at %.0f %.0f %.0f)\n",
				   link.column, col.x(), col.y(), col.z(), col.ex(), col.ey(), col.ez(),
				   up ? "ok" : "FAILED", climb_up ? "" : " (no climb anim)",
				   down ? "ok" : "FAILED", climb_down ? "" : " (no climb anim)", top_pos.x,
				   top_pos.y, top_pos.z);
		if(ok)
			climbed++;
		else
			failures++;
	}
	// fin24: the AP of a TB climb, on the first ladder climbed
	for(auto &link : links) {
		failures += testFin24LadderAP(*world, *sp, actor->ref(), keeper, link);
		break;
	}
	// fin25: Stop / a new order while climbing, the hanging test
	for(auto &link : links) {
		failures += testFin25LadderCommands(*world, *sp, actor->ref(), link);
		failures += testFin26Commands(*world, *sp, actor->ref(), keeper, link);
		EntityRef aref = actor->ref();
		failures += testFin27Armour(*world, *sp, aref, keeper, link);
		actor = world->refEntity<Actor>(aref); // (replaced by the armour swaps)
		break;
	}
	// Every ladder must be usable. Retail bug E1 fixed: mission19's two whose foot hangs in the
	// air in the retail data (no tile top between the ground at y 15 and the foot at y 60 / 64)
	// reach down to the ground
	for(int c = 0; c < ladders.columnCount(); c++) {
		int3 m = ladders.column(c).box.min();
		bool mid_air = toLower(map_name) == "mission19.xml" &&
					   (m == int3(648, 60, 327) || m == int3(656, 64, 294));
		if(mid_air) {
			auto *l = ladders.link(*navi, c);
			printf("    retail bug E1 (foot in mid-air): %s\n",
				   l ? format("reaches the floor at y %", l->bottom.y).c_str() : "no link");
			if(!l || l->bottom.y >= m.y)
				failures++;
		}
		if(!ladders.link(*navi, c)) {
			printf("    no stand position: %s\n", ladders.describeUnlinked(*navi, c).c_str());
			failures++;
		}
	}
	printf("  %-24s %d ladders, %d with stand positions, %d climbed, %d failed\n",
		   map_name.c_str(), ladders.columnCount(), (int)links.size(), climbed, failures);
	return failures;
}

// blk2: retail NPC checks on one map. Every actor has its retail sprite (unique actors such as
// mission23 Kerr = wounded_merchant, armour combos from the BOS.exe 0x628980 rule); a Looter
// (last10) walks to the corpse that holds its controller's tagged item (mission06 / mission11:
// the Detonator) and takes it; a Glowing One squad member doses NPCs too (0x57cb90, NPC
// radiation kept on the Actor).
int testRetailNpcs(const string &map_name) {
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
	auto hasItem = [](const Actor &a, const string &loot_proto) {
		auto colon = loot_proto.find(':');
		if(colon == string::npos)
			return false;
		auto type = maybeFromString<ProtoId>(loot_proto.substr(0, colon));
		ProtoIndex pid = type ? findProto(loot_proto.substr(colon + 1), *type) : ProtoIndex();
		if(!pid.isValid())
			return false;
		const auto &inv = a.inventory();
		for(int i = 0; i < inv.size(); i++)
			if(inv[i].count > 0 && inv[i].item.proto().index() == pid)
				return true;
		auto same = [&](const Item &item) { return !item.isDummy() && item.proto().index() == pid; };
		return same(inv.handItem(0)) || same(inv.handItem(1)) || same(inv.armour());
	};

	auto world = makeWorld();
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	if(!sp)
		return 1;
	int actors = 0, dummy = 0;
	std::map<string, int> by_proto;
	for(int n = 0; n < world->entityCount(); n++)
		if(auto *a = world->refEntity<Actor>(n)) {
			actors++;
			by_proto[a->proto().id]++;
			if(&a->sprite() == &Sprite::getDummy()) {
				dummy++;
				printf("    no sprite: %s\n", a->proto().id.c_str());
			}
		}
	check(actors > 0 && dummy == 0, format("all % actors have their retail sprite", actors));
	if(toLower(map_name) == "mission23.xml")
		check(by_proto.count("wounded_merchant") == 1, "mission23 Kerr is the retail Wounded Merchant");

	// Looters: kill the carrier of the tagged item; the Looter must end up holding it
	vector<pair<EntityRef, string>> looters;
	for(int n = 0; n < world->entityCount(); n++)
		if(auto *a = world->refEntity<Actor>(n); a && !a->isDead() && !a->retailLootProto().empty())
			if(auto *br = dynamic_cast<ActorBrain *>(a->AI()); br && br->nature() == AINature::looter)
				looters.emplace_back(a->ref(), a->retailLootProto());
	if(!looters.empty()) {
		auto [looter_ref, loot] = looters.front();
		Actor *looter = world->refEntity<Actor>(looter_ref);
		Actor *carrier = nullptr;
		float best = inf;
		for(int n = 0; n < world->entityCount(); n++)
			if(auto *a = world->refEntity<Actor>(n);
			   a && a != looter && !a->isDead() && hasItem(*a, loot))
				if(float d = distance(a->pos(), looter->pos()); d < best) {
					best = d;
					carrier = a;
				}
		check(carrier != nullptr, format("map has a unit carrying the Looter item %", loot));
		if(carrier) {
			// Put the carrier next to the Looter, in its seeCorpse sphere (0x62f500). These
			// Looters are Stationary with Move Type Priority 10, so the controller (0x52b920)
			// lets them loot only a corpse they need not walk to.
			float2 dir = looter->dir();
			for(float d = 1.0f; d < 12.0f; d += 0.5f) {
				carrier->setPos(looter->pos() + float3(dir.x, 0.0f, dir.y) * d);
				if(areAdjacent(*looter, *carrier))
					break;
			}
			check(areAdjacent(*looter, *carrier), "carrier placed next to the Looter");
			for(int i = 0; i < 5 && !carrier->isDead(); i++)
				carrier->onImpact(DamageType::bullet, 100000.0f, float3(), EntityRef());
			bool got = false;
			for(int i = 0; i < 60 * 90 && !got; i++) {
				world->simulate(1.0 / 60.0);
				// trigger VM not run: in mission11 a script kills the Looter while it loots
				got = !looter->isDead() && hasItem(*looter, loot);
			}
			check(got, format("Looter '%' takes % from the corpse", looter->tag(), loot));
		}
	}

	// Glowing One squad member: an NPC within 10 tiles gets its dose at once
	{
		auto world2 = makeWorld();
		auto *sp2 = dynamic_cast<SinglePlayerMode *>(world2->gameMode());
		const PlayableCharacter *pc = sp2 ? sp2->pcAt(0) : nullptr;
		Actor *pa = pc ? world2->refEntity<Actor>(pc->entityRef()) : nullptr;
		SoldierRPG *rpg = pc ? sp2->soldierRPGForEntity(pc->entityRef()) : nullptr;
		Actor *npc = nullptr;
		for(int n = 0; n < world2->entityCount() && pa; n++)
			if(auto *a = world2->refEntity<Actor>(n);
			   a && a != pa && !a->isDead() && !sp2->soldierRPGForEntity(a->ref()) && !a->npcGlows() &&
			   a->npcRadResist() < 100)
				if(!npc || distance(a->pos(), pa->pos()) < distance(npc->pos(), pa->pos()))
					npc = a;
		// The nearest NPC is moved next to the squad member (within the 10-tile aura)
		if(npc && distance(npc->pos(), pa->pos()) >= 10.0f * world_units_per_retail_tile)
			npc->setPos(pa->pos() + float3(5.0f * world_units_per_retail_tile, 0.0f, 0.0f));
		if(pa && rpg && npc) {
			rpg->traits.push_back("Glowing One");
			int before = npc->npcRadiation();
			sp2->tick(1.0 / 60.0);
			// retail bug C15 fixed: 2 x (100 - resist) / 100 (retail: 2 below 100 % resist)
			check(npc->npcRadiation() == before + retailGlowingAuraRads(npc->npcRadResist()),
				  format("Glowing One aura doses NPC '%' (% -> % rads)", npc->proto().id, before,
						 npc->npcRadiation()));
		} else
			check(false, "map has a squad member and an NPC for the aura check");
	}
	return failures;
}

// Every actor must stand on the navigation map of its size; units walking a waypoint route
// must reach their route (World::findPath, or findClosestPos as ActorBrain::wanderMove does)
int testNavigation(const string &map_name, bool verbose) {
	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	world->simulate(1.0 / 60.0);
	int failures = 0, actors = 0, routes = 0;
	for(int n = 0; n < world->entityCount(); n++) {
		Actor *actor = world->refEntity<Actor>(n);
		if(!actor || actor->isDead())
			continue;
		actors++;
		FBox box = actor->boundingBox();
		const NaviMap *navi = world->naviMapAt(box, int3(actor->pos()), n);
		string name = actor->proto().id + (actor->tag().empty() ? "" : " '" + actor->tag() + "'");
		if(!navi) {
			printf("    %s: %s at %.0f %.0f %.0f: no navi map for size %.1f x %.1f\n",
				   map_name.c_str(), name.c_str(), actor->pos().x, actor->pos().y,
				   actor->pos().z, box.width(), box.depth());
			failures++;
			continue;
		}
		int3 pos(actor->pos());
		// NaviMap::findPath starts from a free quad within 4 cells of the unit
		// (or one step up)
		bool on_map = false;
		for(int dy = 0; dy <= 1; dy++)
			for(int r = 0; r <= 4 && !on_map; r++)
				for(int dz = -r; dz <= r && !on_map; dz++)
					for(int dx = -r; dx <= r && !on_map; dx++)
						on_map = navi->findQuad(pos + int3(dx, dy, dz), n) != -1;
		// Retail places these units in spots closed in by tiles (a merchant inside his stall,
		// a raider in a tent, mutants between wall tiles, a scorpion on a ledge cut off from
		// its route); they stay put
		static const struct {
			const char *map;
			int x, z;
		} known[] = {{"MissionZ06.xml", 355, 133}, {"mission02.xml", 130, 391},
					 {"mission05.xml", 421, 103}, {"mission09.xml", 1067, 621},
					 {"mission09.xml", 401, 245}, {"mission09.xml", 515, 294}};
		bool is_known = false;
		for(auto &k : known)
			is_known |= map_name == k.map && pos.x == k.x && pos.z == k.z;
		if(!on_map) {
			printf("    %s: %s at %d %d %d (size %d): not on the navi map%s\n", map_name.c_str(),
				   name.c_str(), pos.x, pos.y, pos.z, navi->agentSize(),
				   is_known ? " (known retail placement)" : "");
			if(verbose)
				for(int e = 0; e < world->entityCount(); e++)
					if(Entity *other = world->refEntity(e); other && other != actor &&
					   distance(other->boundingBox(), box) < 3.0f) {
						FBox b = other->boundingBox();
						printf("      near: %s %s box %.0f %.0f %.0f - %.0f %.0f %.0f\n",
							   typeid(*other).name(), other->sprite().resourceName().c_str(), b.x(), b.y(),
							   b.z(), b.ex(), b.ey(), b.ez());
					}
			if(verbose)
				for(int q = 0; q < navi->quadCount(); q++) {
					const auto &quad = (*navi)[q];
					if(distance(float2(quad.rect.center()), float2(pos.xz())) < 12.0f)
						printf("      quad %d: %d %d - %d %d h %d..%d%s\n", q, quad.rect.x(),
							   quad.rect.y(), quad.rect.ex(), quad.rect.ey(), quad.min_height,
							   quad.max_height, quad.is_disabled ? " disabled" : "");
				}
			failures += is_known ? 0 : 1;
			continue;
		}
		auto *brain = dynamic_cast<ActorBrain *>(actor->AI());
		if(!brain || (brain->moveType() != "Waypoints" && brain->moveType() != "RandomWaypoints"))
			continue;
		auto route = brain->routePositions();
		if(route.empty())
			continue;
		routes++;
		int reached = 0;
		for(auto &wp : route) {
			Path path;
			int3 spot;
			int r = int(2.0f * world_units_per_retail_tile);
			IBox near((int3)wp - int3(r, 0, r), (int3)wp + int3(r + 1, 4, r + 1));
			if(world->findPath(path, pos, (int3)wp, actor->ref()) ||
			   world->findClosestPos(spot, pos, near, actor->ref()))
				reached++;
			else if(verbose)
				printf("      %s: waypoint %.0f %.0f %.0f unreachable\n", name.c_str(), wp.x, wp.y,
					   wp.z);
		}
		if(reached == 0) {
			printf("    %s: %s at %d %d %d (size %d): none of its %d waypoints reachable%s\n",
				   map_name.c_str(), name.c_str(), pos.x, pos.y, pos.z, navi->agentSize(),
				   (int)route.size(), is_known ? " (known retail placement)" : "");
			failures += is_known ? 0 : 1;
		} else if(verbose)
			printf("    %s: %d of %d waypoints reachable\n", name.c_str(), reached,
				   (int)route.size());
	}
	if(verbose && routes) {
		// One minute of play: how far the units on routes get from their spawn
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		vector<pair<Actor *, float3>> movers;
		for(int n = 0; n < world->entityCount(); n++)
			if(Actor *a = world->refEntity<Actor>(n); a && !a->isDead())
				if(auto *b = dynamic_cast<ActorBrain *>(a->AI());
				   b && (b->moveType() == "Waypoints" || b->moveType() == "RandomWaypoints"))
					movers.emplace_back(a, a->pos());
		for(int i = 0; i < 60 * 60; i++) {
			world->simulate(1.0 / 60.0);
			if(sp)
				sp->tick(1.0 / 60.0);
		}
		for(auto &[a, start] : movers)
			if(world->refEntity<Actor>(a->ref()) == a)
				printf("    %s '%s': moved %.1f from spawn in 60 s\n", a->proto().id.c_str(),
					   a->tag().c_str(), distance(a->pos(), start));
	}
	printf("  %-24s %d actors, %d on routes, %d failed\n", map_name.c_str(), actors, routes,
		   failures);
	return failures;
}

// The stock Brahmin Wood opening squad, measured with Mick selected on the retail screen.
int testStartingEquipment() {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-76s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += !ok;
	};

	struct StartingEquipment {
		const char *name;
		const char *hands[2];
		const char *loaded_ammo;
		int loaded_count;
		vector<std::pair<const char *, int>> backpack;
	};
	const StartingEquipment expected[] = {
		{"Mick", {"sharpened_spear", "stimpak"}, "", 0,
		 {{"frag_grenade_item", 1}, {"rock", 10}, {"knife", 1}, {"sharpened_spear", 2},
		  {"broken_bottle", 1}, {"mp5", 1}, {"booze", 1}, {"happy_pie", 1},
		  {"nuka_cola", 1}, {"9mm_ball", 72}}},
		{"Farsight", {"hunting_rifle", "knife"}, "762mm", 10,
		 {{"beretta", 1}, {"762mm", 40}, {"stimpak", 10}, {"9mm_ball", 24}}},
		{"Stitch", {"ithaca_shotgun", "knife"}, "12ga_shells", 5,
		 {{"12ga_shells", 15}, {"first_aid_kit", 1}, {"doctors_bag", 1}, {"9mm_ball", 24},
		  {"stimpak", 10}, {"beretta", 1}}},
	};

	const string map_name = "mission01.xml";
	auto enter = [&]() {
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Player", "CORE_prefab2", "male"));
		return world;
	};
	auto verify = [&](World &world, const char *when, bool reloaded) {
		const auto *sp = dynamic_cast<const SinglePlayerMode *>(world.gameMode());
		check(sp && sp->pcCount() == arraySize(expected), format("%: a three-person squad", when));
		for(int i = 0; sp && i < min(sp->pcCount(), arraySize(expected)); ++i) {
			const auto &want = expected[i];
			const PlayableCharacter *pc = sp->pcAt(i);
			const Actor *actor = pc ? world.refEntity<Actor>(pc->entityRef()) : nullptr;
			check(actor && pc->character().name() == want.name,
				  format("%: % in squad slot %", when, want.name, i));
			if(!actor)
				continue;
			const auto &inv = actor->inventory();
			check(inv.armour().id() == "leather_armour" && inv.activeHand() == 0,
				  format("%: % leather armour and active Hand1", when, want.name));
			for(int hand = 0; hand < 2; ++hand) {
				const Item &held = inv.handItem(hand);
				int loaded_count = hand == 0 ? want.loaded_count : 0;
				check(held.id() == want.hands[hand] && inv.handCount(hand) == 1 &&
						  held.loadedCount() == loaded_count &&
						  (loaded_count == 0 || held.loadedAmmo().id() == want.loaded_ammo),
					  format("%: % Hand% is % with % rounds (got % with %)", when, want.name, hand + 1,
							 want.hands[hand], loaded_count, held.id(), held.loadedCount()));
			}

			check(inv.size() == int(want.backpack.size()), format("%: % backpack size", when, want.name));
			for(int n = 0; n < min(inv.size(), int(want.backpack.size())); ++n) {
				const auto &[id, count] = want.backpack[n];
				int expected_count = count + (reloaded && i == 1 && string(id) == "762mm" ? 1 : 0);
				const auto &entry = inv[n];
				check(entry.item.id() == id && entry.count == expected_count &&
						  (string(id) != "mp5" || entry.item.loadedCount() == 0),
					  format("%: % backpack slot % is % x% (got % x%)", when, want.name, n, id,
							 expected_count, entry.item.id(), entry.count));
			}
		}
	};

	auto &campaign = SinglePlayerMode::campaignState();
	auto saved_campaign = campaign;
	campaign = CampaignState();
	campaign.starting_campaign = true;
	const auto &prefab = retailPrefabs()[0];
	string leader = retailPrefabName(prefab);
	campaign.squad_roster = {leader};
	campaign.soldiers[leader] = retailPrefabSoldier(prefab);

	const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
	const string slot = format("starting_equipment_%", timestamp);
	const auto path = saveFilePath(slot);
	bool written = false;
	bool attempted_write = false;
	{
		auto world = enter();
		verify(*world, "Fresh campaign", false);
		check(!campaign.starting_campaign, "Fresh-campaign equipment grant is consumed");
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		const PlayableCharacter *pc = sp && sp->pcCount() > 1 ? sp->pcAt(1) : nullptr;
		Actor *farsight = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
		const auto ammo = findProto("762mm", ProtoId::ammo);
		check(farsight && ammo.isValid(), "Farsight can receive a distinct round for the save check");
		if(farsight && ammo.isValid() && !fs::exists(path)) {
			// This extra cartridge distinguishes restoring the save from granting the kit again.
			farsight->giveItem(Item(ammo), 1);
			attempted_write = true;
			written = SinglePlayerMode::saveCampaignSlot(slot, map_name);
		}
	}
	check(written, "Saved the starting squad with one additional round in Farsight's backpack");
	if(written) {
		string loaded_map;
		campaign = CampaignState();
		bool loaded = SinglePlayerMode::loadCampaignSlot(slot, loaded_map) && loaded_map == map_name;
		check(loaded, "Loaded the saved squad into Brahmin Wood");
		if(loaded) {
			auto world = enter();
			verify(*world, "Reloaded campaign", true);
			// Use the disposable reloaded world so this probe cannot change the save.
			auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
			const auto *pc = sp && sp->pcCount() > 1 ? sp->pcAt(1) : nullptr;
			auto *fs = pc ? world->refEntity<Actor>(pc->entityRef()) : nullptr;
			Actor *target = nullptr;
			for(int n = 0; fs && n < world->entityCount(); ++n) {
				auto *a = world->refEntity<Actor>(n);
				if(a && !a->isDead() && world->factionsHostile(fs->factionId(), a->factionId())) {
					target = a;
					break;
				}
			}
			check(fs && target, "Farsight and a living hostile for the visibility check");
			if(fs && target) {
				const auto ref = target->ref();
				// Find a clear direction outside the old 10.5-tile fog cutoff.
				for(int i = 0; i < 16; ++i) {
					float angle = i * 3.14159265f / 8;
					float3 dir(std::cos(angle), 0, std::sin(angle));
					target->setPos(fs->pos() + dir * (20 * world_units_per_retail_tile));
					if(world->isInside(target->boundingBox()) && fs->canSee(ref))
						break;
				}
				WorldViewer viewer(world, fs->ref());
				viewer.update(0.1);
				check(fs->canSee(ref) && !fs->senses(ref) && viewer.hasDirectSight(ref),
					  "Farsight and the squad view agree on direct sight at 20 tiles");
				target->setPos(fs->pos() + float3(52 * world_units_per_retail_tile, 0, 0));
				viewer.update(0.1);
				check(!fs->canSee(ref) && !viewer.hasDirectSight(ref),
					  "A fading target beyond 50 tiles loses direct sight immediately");
			}
		}
		takeSaveJustLoaded();
	}
	if(attempted_write) {
		std::error_code error;
		fs::remove(path, error);
		check(!error, "Removed the temporary test save");
	}
	campaign = std::move(saved_campaign);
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
		   "  --tb <0|1|2>     Turn-based option during the run: 0 off (continuous), 1 individual,\n"
		   "                   2 squad turns; reports combat / turn changes\n"
		   "  --force <name>   Inject a retail random force (campaign.txt) into missionY maps\n"
		   "                   (several: \"a;b\")\n"
		   "  --encounters <map> Random encounter checks on a missionY map: each force's own\n"
		   "                   team and player, forces fight each other, save / load\n"
		   "  --items <map>    Retail item / combat command checks (use, sentry, attack command,\n"
		   "                   Alt-click move reserve)\n"
		   "  --starting-equipment Check Mick's opening squad loadouts and their save round trip\n"
		   "  --bunker-vehicles <map> Bunker vehicle checks (arrival in a vehicle, crew hits)\n"
		   "  --teams <map>    Retail team action checks (alignment / Change Team / save)\n"
		   "  --breakables <map> Retail breakable scenery checks (damage / explosion / triggers)\n"
		   "  --specials <map> World-map special / trader firing and marker checks (retail7 R7.1)\n"
		   "  --npcs <map>     Retail NPC checks: actor sprites, Looter item, NPC radiation\n"
		   "  --arrivals <map|all>  Retail arrival placement (spawn slots, ring search, vehicle)\n"
		   "  --reentry <map>  Leave a location map and re-enter it: the map as it was left\n"
		   "  --endings <map|all> Play each campaign mission's triggers to a success ending\n"
		   "  --ladders <map|all> Climb every ladder of the map up and down\n"
		   "  --navi <map|all> Every actor stands on its navi map and reaches its route\n"
		   "  --help, -h       Show this help message\n",
		   prog);
}

}

// camp16 (retail7 FINDINGS R7.1): every special / trader has exactly one bos.cam cell; walking
// through it fires the special within a few px, with no prompt; the marker is the squad's
// position truncated to int, it is saved, and the special never fires again. Z27 has no cell.
int testSpecialEncounters(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-78s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	struct Measured {
		const char *map;
		int cx, cy;
	};
	// FINDINGS R7.1 table (campaign.txt `specials` order); Z27 has no cell
	static const Measured s_cells[] = {
		{"missionz01.xml", 32, 11}, {"missionz02.xml", 57, 28}, {"missionz03.xml", 43, 21},
		{"missionz04.xml", 29, 21}, {"missionz05.xml", 17, 19}, {"missionz06.xml", 53, 17},
		{"missionz07.xml", 56, 14}, {"missionz08.xml", 47, 18}, {"missionz09.xml", 37, 25},
		{"missionz10.xml", 33, 18}, {"missionz11.xml", 23, 26}, {"missionz12.xml", 36, 31},
		{"missionz14.xml", 44, 29}, {"missionz15.xml", 47, 13}, {"missionz16.xml", 27, 24},
		{"missionz17.xml", 40, 19}, {"missionz18.xml", 43, 25}, {"missionz19.xml", 60, 21},
		{"missionz20.xml", 26, 18}, {"missionz21.xml", 22, 8},	{"missionz22.xml", 49, 10},
		{"missionz23.xml", 61, 7},	{"missionz24.xml", 51, 20}, {"missionz25.xml", 32, 26},
		{"missionz26.xml", 16, 23}, {"missionz27.xml", -1, -1}, {"missiont01.xml", 50, 12},
		{"missiont02.xml", 58, 18}, {"missiont03.xml", 40, 28}, {"missiont04.xml", 32, 30},
	};
	const auto &wdata = RetailWorldData::instance();
	if(!wdata.hasCells()) {
		check(false, "data/campaign/world_cells.txt loaded");
		return failures;
	}
	// The cells' special weights: one cell per special, Z 40 / T 80
	vector<vector<int3>> found(30);
	for(int cx = 0; cx < 65; cx++)
		for(int cy = 0; cy < 34; cy++)
			if(const auto *cell = wdata.cell(float2(cx * 75 + 1, cy * 75 + 1)))
				for(auto &[idx, w] : cell->specials)
					if(idx >= 0 && idx < 30)
						found[idx].push_back(int3(cx, cy, w));
	for(int i = 0; i < 30; i++) {
		const auto &m = s_cells[i];
		bool trader = m.map[7] == 't';
		bool ok = m.cx < 0 ? found[i].empty() :
							 found[i].size() == 1 && found[i][0] == int3(m.cx, m.cy, trader ? 80 : 40);
		check(ok, format("% cell %", m.map, m.cx < 0 ? string("none") : format("% % (w %)", m.cx, m.cy, trader ? 80 : 40)));
	}

	auto world = make_shared<World>(map_name, World::Mode::single_player);
	world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
	auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
	if(!sp) {
		check(false, "single player mode");
		return failures;
	}
	auto &state = SinglePlayerMode::campaignState();
	auto saved = state;
	state.seen_special_encounters.clear();
	state.special_markers.clear();
	// Random forces off, so only the specials can fire
	for(int f = 0; f < retail::g_force_count; f++)
		state.random_force_enabled[retail::g_forces[f].name] = 0;
	std::srand(1234);

	// Walk 50 px east from 5 px inside the cell's west edge, middle row (the lab's route)
	auto walk = [&](float2 start, float dir) {
		sp->beginWorldMapTravelPx(start, start + float2(50.0f * dir, 0.0f), "", "");
		SinglePlayerMode::WorldMapTravel tr;
		for(int n = 0; n < 4000; n++) {
			tr = sp->worldMapTravelAdvance(0.01);
			if(tr.enc.fired || tr.arrived || tr.stopped)
				break;
		}
		return tr;
	};
	int fired = 0;
	float max_px = 0.0f;
	for(int i = 0; i < 30; i++) {
		const auto &m = s_cells[i];
		if(m.cx < 0)
			continue;
		// Z23's west edge is impassable: the lab entered it from the east (4620 562)
		float dir = string(m.map) == "missionz23.xml" ? -1.0f : 1.0f;
		float2 start(dir > 0.0f ? m.cx * 75 + 5.0f : m.cx * 75 + 70.0f, m.cy * 75 + 37.5f);
		auto tr = walk(start, dir);
		float2 pos = sp->worldMapPos();
		string key = m.map;
		auto it = state.special_markers.find(key);
		bool ok = tr.enc.fired && tr.enc.special && !tr.enc.ask &&
				  toLower(tr.enc.map) == key && it != state.special_markers.end() &&
				  it->second == int2(int(pos.x), int(pos.y)) && it->second.x / 75 == m.cx &&
				  it->second.y / 75 == m.cy &&
				  std::find(state.seen_special_encounters.begin(), state.seen_special_encounters.end(),
							key) != state.seen_special_encounters.end() &&
				  state.world_map_return_x == pos.x && state.world_map_return_y == pos.y;
		float px = (pos.x - start.x) * dir;
		max_px = max(max_px, px);
		fired += ok ? 1 : 0;
		check(ok, format("% fires (% px in), marker % %", m.map, px,
						 it != state.special_markers.end() ? it->second.x : -1,
						 it != state.special_markers.end() ? it->second.y : -1));
		// The map loads by its converted (case-preserving) file name
		check(!tr.enc.map.empty() && fs::exists(fs::path("data/maps") / tr.enc.map),
			  format("% resolves to data/maps/%", m.map, tr.enc.map));
		// Once fired it is out of the list: the same walk again only arrives
		auto again = walk(start + float2(30.0f * dir, 0.0f), dir);
		check(!again.enc.fired && (again.arrived || again.stopped), format("% does not fire again", m.map));
	}
	check(fired == 29, format("29 specials fired (%), furthest % px into the cell", fired, max_px));
	check(max_px < 30.0f, "each fired within a few px of travel");
	// The world map's position of a fired special and of the squad standing on it
	auto z03 = SinglePlayerMode::worldMapLocationPx("MissionZ03.xml");
	check(z03 && *z03 == float2(state.special_markers["missionz03.xml"]),
		  "Z03's location is its marker");
	// Saved and loaded with the campaign
	auto markers = state.special_markers;
	string slot = "camp16_specials_check";
	bool saved_ok = SinglePlayerMode::saveCampaignSlot(slot, map_name);
	state.special_markers.clear();
	string loaded_map;
	bool loaded_ok = saved_ok && SinglePlayerMode::loadCampaignSlot(slot, loaded_map);
	check(loaded_ok && state.special_markers == markers,
		  format("% markers saved and loaded", (int)markers.size()));
	std::error_code ec;
	fs::remove(saveFilePath(slot), ec);
	state = saved;
	return failures;
}

// camp17 (BOS.exe 0x6a0020 / 0x6a2fd7 / 0x6ba704): a location map left for the world map is
// kept as it was left (user/$$current$$/<map>.sav) and re-entering loads it: bodies where they
// fell with what was left on them, units' HP and positions, open doors, ground items, switched
// off triggers and the trigger state. The saved maps go into the campaign save.
static string joinStrings(const vector<string> &v) {
	string out;
	for(const auto &x : v)
		out += (out.empty() ? "" : ", ") + x;
	return out;
}

// --encounters <missionY map> (fin22): a random encounter with several forces. Retail 0x4f7690
// gives force i AI player i + 2 and the team of its Force Alignment (good 1 = the squad's, bad 2,
// critter 3, 4 ...), and sets the all-hostile team matrix (1 on the diagonal, -10 elsewhere), so
// forces fight each other. Checks the teams, the factions, a fight between two forces and a
// mid-mission save / load.
int testEncounters(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-78s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	state = CampaignState();
	state.combat_mode = CombatMode::ctb;
	const char *forces[4] = {"RaiderFight02_Medium", "Komodo02_Medium", "TribalWarParty",
							 "Radscorp02_Medium"};
	const int want_team[4] = {2, 3, 1, 4};
	auto enter = [&]() {
		auto world = make_shared<World>(map_name, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		return world;
	};
	auto unitsOf = [](World &w, int player) {
		vector<Actor *> out;
		for(int n = 0; n < w.entityCount(); n++)
			if(Actor *a = w.refEntity<Actor>(n);
			   a && !a->isDead() && !a->isDying() && a->retailPlayer() == player)
				out.push_back(a);
		return out;
	};
	auto checkTeams = [&](World &w, const char *when) {
		const auto &rel = w.factions();
		bool matrix = rel.isValid() && rel.teamCount() >= 9 && rel.alignmentTowards(2, 3) == -10 &&
					  rel.alignmentTowards(1, 4) == -10 && rel.baseAlignment(3, 3) == 1 &&
					  rel.baseAlignment(0, 0) == -10 && rel.baseAlignment(2, 1) == -10;
		check(matrix, format("% the team matrix: 1 on the diagonal, -10 elsewhere, [0][0] -10", when));
		for(int f = 0; f < 4; f++) {
			auto units = unitsOf(w, retailEncounterPlayer(f));
			bool ok = !units.empty();
			int faction = units.empty() ? -99 : units[0]->factionId();
			for(auto *a : units)
				ok &= a->retailTeam() == want_team[f] && a->factionId() == faction &&
					  rel.teamOfPlayer(retailEncounterPlayer(f)) == want_team[f];
			bool squad_side = want_team[f] == 1;
			ok &= squad_side ? faction == 0 : w.factionsHostile(0, faction) && w.factionsHostile(faction, 0);
			check(ok, format("% % (% units): player %, team %, %", when, forces[f], (int)units.size(),
							 retailEncounterPlayer(f), want_team[f],
							 squad_side ? "on the squad's side" : "hostile to the squad"));
		}
		auto fac = [&](int f) {
			auto units = unitsOf(w, retailEncounterPlayer(f));
			return units.empty() ? -99 : units[0]->factionId();
		};
		check(fac(0) != fac(1) && w.factionsHostile(fac(0), fac(1)) && w.factionsHostile(fac(1), fac(0)) &&
				  w.factionsHostile(fac(1), fac(3)) && w.factionsHostile(fac(0), fac(3)),
			  format("% raiders, komodos and radscorpions are enemies of each other", when));
		check(w.factionsHostile(fac(2), fac(0)) && w.factionsHostile(fac(2), fac(1)),
			  format("% the good force is hostile to the bad and critter forces", when));
	};

	int next_critter = 3;
	check(retailEncounterTeam("good", next_critter) == 1 && retailEncounterTeam("BAD", next_critter) == 2 &&
			  retailEncounterTeam("critter", next_critter) == 3 &&
			  retailEncounterTeam("critter", next_critter) == 4 && retailEncounterTeam("x", next_critter) == 0,
		  "Force Alignment -> team: good 1, bad 2, critter 3, 4 ..., other 0");
	next_critter = 7;
	retailEncounterTeam("critter", next_critter);
	check(retailEncounterTeam("critter", next_critter) == 8 && retailEncounterTeam("critter", next_critter) == 8,
		  "critter teams stop at 8");

	const string slot = "fin22_encounter_check";
	{
		state.pending_encounter_force = string(forces[0]) + ";" + forces[1] + ";" + forces[2] + ";" + forces[3];
		auto world = enter();
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		if(!sp || !sp->pcAt(0)) {
			check(false, "the encounter map with a squad");
			state = saved_state;
			return failures;
		}
		checkTeams(*world, "spawn:");

		// Two forces alone: one raider next to one komodo, everybody else gone, the squad far
		// away. The AI picks the other force as its enemy.
		auto raiders = unitsOf(*world, 2), komodos = unitsOf(*world, 3);
		if(raiders.empty() || komodos.empty()) {
			check(false, "a raider and a komodo");
			state = saved_state;
			return failures;
		}
		EntityRef raider = raiders[0]->ref(), komodo = komodos[0]->ref();
		for(int n = 0; n < world->entityCount(); n++)
			if(Actor *a = world->refEntity<Actor>(n); a && a->retailPlayer() >= 2 &&
			   a->ref() != raider && a->ref() != komodo)
				world->removeEntity(a->ref());
		// The squad stays within 90 units (FreeFT's AI looks at non-squad enemies only with a squad
		// member that close) but far enough for the two forces to prefer each other
		Actor *ra = world->refEntity<Actor>(raider);
		for(int i = 0; i < sp->pcCount(); i++)
			if(Actor *pc = world->refEntity<Actor>(sp->pcAt(i)->entityRef())) {
				float3 pos;
				float3 away = pc->pos() - ra->pos();
				away.y = 0.0f;
				away = length(away) > 1.0f ? away / length(away) : float3(1, 0, 0);
				if(TriggerVM::spawnPositionNear(*world, ra->pos() + away * 70.0f, pc->bboxSize(), pos)) {
					pc->setPos(pos);
					pc->fixPosition();
				}
			}
		if(Actor *ko = world->refEntity<Actor>(komodo)) {
			float3 pos;
			if(TriggerVM::spawnPositionNear(*world, ra->pos() + float3(4, 0, 0), ko->bboxSize(), pos)) {
				ko->setPos(pos);
				ko->fixPosition();
			}
		}
		int raider_hp = ra->hitPoints(), komodo_hp = world->refEntity<Actor>(komodo)->hitPoints();
		bool fought = false;
		for(int t = 0; t < 60 * 40 && !fought; t++) {
			world->simulate(1.0 / 60.0);
			Actor *r = world->refEntity<Actor>(raider), *k = world->refEntity<Actor>(komodo);
			fought = !r || !k || r->hitPoints() < raider_hp || k->hitPoints() < komodo_hp;
		}
		bool aimed = false;
		auto brainTarget = [&](EntityRef ref) {
			const Actor *a = world->refEntity<Actor>(ref);
			const auto *brain = a ? dynamic_cast<const ActorBrain *>(a->AI()) : nullptr;
			return brain ? brain->target() : EntityRef();
		};
		aimed = brainTarget(raider) == komodo || brainTarget(komodo) == raider;
		check(fought && aimed, "the raider and the komodo fight each other (one targets the other, one is hurt)");

		// Mid-mission save and load: teams, players and the matrix come back
		world.reset();
		state.pending_encounter_force = string(forces[0]) + ";" + forces[1] + ";" + forces[2] + ";" + forces[3];
		world = enter();
		sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		sp->syncSquadToCampaignState();
		sp->saveWorldDelta();
		bool ok = SinglePlayerMode::saveCampaignSlot(slot, map_name);
		string loaded_map;
		ok = ok && SinglePlayerMode::loadCampaignSlot(slot, loaded_map) && loaded_map == map_name;
		check(ok && state.world_delta.encounter_teams, "mid-mission save and load");
	}
	{
		check(state.pending_encounter_force.empty(), "the force is not injected again on the load");
		auto world = enter();
		checkTeams(*world, "load:");
	}
	state = saved_state;
	return failures;
}

int testMapReentry(const string &map_name) {
	int failures = 0;
	auto check = [&](bool ok, const string &what) {
		printf("  %-78s %s\n", what.c_str(), ok ? "ok" : "FAILED");
		failures += ok ? 0 : 1;
	};
	auto &state = SinglePlayerMode::campaignState();
	auto saved_state = state;
	state = CampaignState();
	const string other_map = "bunker01.xml";

	check(mapKeepsState(map_name) && mapKeepsState("bunker03.xml") &&
			  mapKeepsState("MissionZ03.xml") && mapKeepsState("MissionT01.xml") &&
			  !mapKeepsState("missionY01.xml") && !mapKeepsState("tut1.xml"),
		  "kept: core missions, bunkers, specials / traders; not random encounters, tutorials");

	auto enter = [&](const string &map) {
		auto world = make_shared<World>(map, World::Mode::single_player);
		world->assignGameMode<SinglePlayerMode>(Character("Tester", "CORE_prefab2", "male"));
		return world;
	};
	auto isPC = [](SinglePlayerMode &sp, EntityRef ref) {
		for(int i = 0; i < sp.pcCount(); i++)
			if(const PlayableCharacter *pc = sp.pcAt(i); pc && pc->entityRef() == ref)
				return true;
		return false;
	};

	struct Snapshot {
		int dead_idx = -1, live_idx = -1;
		string dead_proto, live_proto;
		float3 dead_pos, live_pos;
		int live_hp = 0;
		int door_idx = -1;
		int trigger_idx = -1;
		float3 dropped_pos;
		string dropped_id;
		int removed_item_idx = -1;
		float3 removed_item_pos;
		// Units spawned after the map load (retail 0x6a0020 saves the whole map)
		string spawned_proto;
		float3 spawned_pos, spawned_dead_pos;
		int sentry_target_idx = -1;
		int spawned_hp = 0, spawned_faction = 0;
	} snap;
	auto findTagged = [](World &w, const string &tag) {
		vector<Actor *> out;
		for(int n = 0; n < w.entityCount(); n++)
			if(Actor *a = w.refEntity<Actor>(n); a && a->tag() == tag)
				out.push_back(a);
		return out;
	};

	{
		auto world = enter(map_name);
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		check(sp && !sp->mapStateRestored(), "first entry: the converted map");
		if(!sp) {
			state = saved_state;
			return failures;
		}
		float3 pc_pos = sp->pcAt(0) ? world->refEntity<Actor>(sp->pcAt(0)->entityRef())->pos() :
									  float3();
		// Two units of the map: one killed after it was moved and looted, one hurt and moved
		for(int n = 0; n < world->entityCount(); n++) {
			Actor *a = world->refEntity<Actor>(n);
			if(!a || a->isDead() || isPC(*sp, a->ref()))
				continue;
			if(snap.dead_idx < 0)
				snap.dead_idx = n;
			else if(snap.live_idx < 0)
				snap.live_idx = n;
		}
		check(snap.dead_idx >= 0 && snap.live_idx >= 0, "map units found");
		if(Actor *a = world->refEntity<Actor>(snap.dead_idx)) {
			a->setPos(a->pos() + float3(3, 0, 0));
			a->fixPosition();
			a->onImpact(DamageType::bullet, 5000.0f, float3(), EntityRef());
			for(int n = 0; n < 600 && !a->isDead(); n++)
				world->simulate(1.0 / 60.0);
			a->clearInventory(); // looted
			snap.dead_proto = a->proto().id;
			snap.dead_pos = a->pos();
			check(a->isDead(), "unit killed");
		}
		if(Actor *a = world->refEntity<Actor>(snap.live_idx)) {
			a->setPos(a->pos() + float3(0, 0, 2));
			a->fixPosition();
			a->setHitPoints(1);
			snap.live_proto = a->proto().id;
			snap.live_pos = a->pos();
			snap.live_hp = a->hitPoints();
		}
		for(int n = 0; n < world->entityCount() && snap.door_idx < 0; n++)
			if(Door *d = world->refEntity<Door>(n); d && !d->isOpened()) {
				d->setLocked(false);
				d->interact(nullptr);
				for(int t = 0; t < 120 && !d->isOpened(); t++)
					world->simulate(1.0 / 60.0);
				if(d->isOpened())
					snap.door_idx = n;
			}
		for(int n = 0; n < world->entityCount() && snap.trigger_idx < 0; n++)
			if(Trigger *t = world->refEntity<Trigger>(n);
			   t && t->isActive() && t->classId() != TriggerClassId::spawn_zone &&
			   t->classId() != TriggerClassId::exit_zone) {
				t->setActive(false);
				snap.trigger_idx = n;
			}
		for(int n = 0; n < world->entityCount() && snap.removed_item_idx < 0; n++)
			if(auto *g = world->refEntity<ItemEntity>(n)) {
				snap.removed_item_idx = n;
				snap.removed_item_pos = g->pos();
				world->removeEntity(g->ref());
			}
		ProtoIndex stim = findProto("stimpak", ProtoId::other);
		if(stim.isValid()) {
			snap.dropped_pos = pc_pos + float3(1, 0, 1);
			snap.dropped_id = "stimpak";
			world->addNewEntity<ItemEntity>(snap.dropped_pos, Item(stim), 2);
		}
		sp->triggerVM().breakSwitch("camp17_switch");
		// Two units spawned after the load (as a script or a random force does): one hurt and
		// hostile, one killed
		if(Actor *src = world->refEntity<Actor>(snap.live_idx)) {
			for(int k = 0; k < 2; k++) {
				ActorInventory inv;
				PEntity ent(new Actor(src->proto(), inv));
				float3 pos;
				if(!TriggerVM::spawnPositionNear(*world, src->pos() + float3(8 + 6 * k, 0, 8),
												  ent->bboxSize(), pos))
					continue;
				ent->setPos(pos);
				Actor *a = world->refEntity<Actor>(world->addEntity(std::move(ent)));
				a->fixPosition();
				a->setTag(k == 0 ? "fin19a_spawned" : "fin19a_spawned_dead");
				a->setFactionId(k == 0 ? 2 : 0);
				a->setXpReward(77);
				if(k == 0) {
					a->attachAI<ActorBrain>(world.get());
					a->setHitPoints(3);
					snap.spawned_proto = a->proto().id;
					snap.spawned_hp = a->hitPoints();
					snap.spawned_faction = a->factionId();
				} else {
					a->onImpact(DamageType::bullet, 5000.0f, float3(), EntityRef());
					for(int n = 0; n < 600 && !a->isDead(); n++)
						world->simulate(1.0 / 60.0);
					snap.spawned_dead_pos = a->pos();
				}
			}
			auto sp_units = findTagged(*world, "fin19a_spawned");
			if(!sp_units.empty())
				snap.spawned_pos = sp_units[0]->pos();
			check(sp_units.size() == 1 && findTagged(*world, "fin19a_spawned_dead").size() == 1 &&
					  findTagged(*world, "fin19a_spawned_dead")[0]->isDead(),
				  "two units spawned after the map load (one hurt, one killed)");
		}
		if(Actor *a = world->refEntity<Actor>(snap.live_idx)) {
			snap.live_pos = a->pos();
			snap.live_hp = a->hitPoints();
		}
		sp->syncSquadToCampaignState();
		sp->rememberLeftMap();
		auto it = state.map_states.find(mapStateKey(map_name));
		int spawned_states = 0;
		if(it != state.map_states.end())
			for(const auto &st : it->second.actor_states)
				spawned_states += st.spawned;
		check(spawned_states == 2, format("the 2 spawned units are kept as spawned (%)", spawned_states));
		check(it != state.map_states.end() && !it->second.actor_states.empty() &&
				  it->second.pc_positions.empty() && !it->second.vehicle_active &&
				  state.world_delta.map_name.empty(),
			  format("leaving %: its state kept (% units), no squad positions", map_name,
					 it != state.map_states.end() ? (int)it->second.actor_states.size() : 0));
	}

	auto verify = [&](const char *when, bool kept_state = true) {
		auto world = enter(map_name);
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		check(sp && sp->mapStateRestored() == kept_state,
			  format("% %", when, kept_state ? "re-entry: the map as it was left" :
											   "load: the mid-mission delta, not a re-entry"));
		if(!sp)
			return;
		check(!state.map_states.count(mapStateKey(map_name)),
			  format("% the kept state is taken off the list while on the map", when));
		Actor *dead = world->refEntity<Actor>(snap.dead_idx);
		check(dead && dead->proto().id == snap.dead_proto && dead->isDead() &&
				  distance(dead->pos(), snap.dead_pos) < 0.5f && dead->inventory().empty(),
			  format("% the body lies where the unit fell, looted", when));
		Actor *live = world->refEntity<Actor>(snap.live_idx);
		check(live && live->proto().id == snap.live_proto && !live->isDead() &&
				  live->hitPoints() == snap.live_hp && distance(live->pos(), snap.live_pos) < 1.0f,
			  format("% a hurt unit keeps its HP (% / %) and position (% off)", when, snap.live_hp,
					 live ? live->hitPoints() : -99,
					 live ? distance(live->pos(), snap.live_pos) : -1.0f));
		// The spawned hostile unit's position as restored, before the door wait below gives the AI
		// time: an idle unit may wander off (its random draws decide that), which is not what this
		// check is about
		float spawned_off = -1.0f;
		if(auto units = findTagged(*world, "fin19a_spawned"); units.size() == 1)
			spawned_off = distance(units[0]->pos(), snap.spawned_pos);
		const Door *door = snap.door_idx >= 0 ? world->refEntity<Door>(snap.door_idx) : nullptr;
		bool door_ok = snap.door_idx < 0;
		for(int t = 0; t < 120 && door && !door_ok; t++) {
			door_ok = door->isOpened();
			world->simulate(1.0 / 60.0);
		}
		check(door_ok, format("% the opened door is open", when));
		const Trigger *trig =
			snap.trigger_idx >= 0 ? world->refEntity<Trigger>(snap.trigger_idx) : nullptr;
		check(snap.trigger_idx < 0 || (trig && !trig->isActive()),
			  format("% the switched-off trigger stays off", when));
		int dropped = 0, removed = 0;
		for(int n = 0; n < world->entityCount(); n++)
			if(auto *g = world->refEntity<ItemEntity>(n)) {
				if(g->item().id() == snap.dropped_id && distance(g->pos(), snap.dropped_pos) < 2.0f)
					dropped += g->count();
				if(snap.removed_item_idx >= 0 && distance(g->pos(), snap.removed_item_pos) < 0.1f)
					removed++;
			}
		check(snap.dropped_id.empty() || dropped == 2, format("% the dropped stimpaks lie there", when));
		check(removed == 0, format("% the picked-up ground item is gone", when));
		check(sp->triggerVM().isSwitchBroken("camp17_switch"), format("% trigger state kept", when));
		{
			auto units = findTagged(*world, "fin19a_spawned");
			auto dead = findTagged(*world, "fin19a_spawned_dead");
			Actor *u = units.size() == 1 ? units[0] : nullptr;
			check(u && u->proto().id == snap.spawned_proto && !u->isDead() &&
					  u->hitPoints() == snap.spawned_hp && u->factionId() == snap.spawned_faction &&
					  u->xpReward() == 77 && u->AI() != nullptr && spawned_off >= 0.0f && spawned_off < 1.0f,
				  format("% a unit spawned after the load is back once (% found): % HP %, faction %, "
						 "AI %, % off (want % HP %)",
						 when, (int)units.size(), u ? u->proto().id : string("-"),
						 u ? u->hitPoints() : -99, u ? u->factionId() : -99, u && u->AI(),
						 spawned_off, snap.spawned_proto, snap.spawned_hp));
			check(dead.size() == 1 && dead[0]->isDead() &&
					  distance(dead[0]->pos(), snap.spawned_dead_pos) < 0.5f,
				  format("% a spawned unit killed before leaving lies there (% found)", when,
						 (int)dead.size()));
			if(!kept_state) { // fin19b: a sentry target saved by index finds the re-created unit
				const PlayableCharacter *pc = sp->pcAt(0);
				const SoldierRPG *rpg = pc ? sp->soldierRPGForEntity(pc->entityRef()) : nullptr;
				auto t = findTagged(*world, "fin19a_target");
				check(t.size() == 1 && rpg && rpg->sentry_target == t[0]->ref() &&
						  t[0]->ref().index() != snap.sentry_target_idx,
					  format("% the sentry target (a spawned unit, saved as %) is the re-created "
							 "unit (now %)", when, snap.sentry_target_idx,
							 t.size() == 1 ? t[0]->ref().index() : -1));
			}
			if(u) {
				snap.spawned_pos = u->pos();
				snap.spawned_hp = u->hitPoints();
			}
		}
		// No squad unit stands at the old spots: the squad comes in at the map's spawn
		int living_pcs = 0;
		for(int i = 0; i < sp->pcCount(); i++)
			if(const PlayableCharacter *pc = sp->pcAt(i))
				if(const Actor *a = world->refEntity<Actor>(pc->entityRef()); a && !a->isDead())
					living_pcs++;
		check(living_pcs > 0, format("% the squad arrives (% units)", when, living_pcs));
		if(live) { // the unit may have walked on meanwhile: the map is kept as it is now
			snap.live_pos = live->pos();
			snap.live_hp = live->hitPoints();
		}
		sp->syncSquadToCampaignState();
		sp->rememberLeftMap();
		check(state.map_states.count(mapStateKey(map_name)) == 1,
			  format("% leaving again keeps it", when));
	};

	// Another location in between; it is kept too
	{
		auto world = enter(other_map);
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		if(sp) {
			sp->syncSquadToCampaignState();
			sp->rememberLeftMap();
		}
		check(state.map_states.count(mapStateKey(other_map)) == 1 &&
				  state.map_states.count(mapStateKey(map_name)) == 1,
			  format("% kept as well", other_map));
	}
	verify("first");

	// Saved mid-campaign (on another map) and loaded: the kept maps come back
	string slot = "camp17_reentry_check";
	auto kept = state.map_states;
	bool saved_ok = SinglePlayerMode::saveCampaignSlot(slot, other_map);
	state.map_states.clear();
	string loaded_map;
	bool loaded_ok = saved_ok && SinglePlayerMode::loadCampaignSlot(slot, loaded_map);
	bool same = loaded_ok && state.map_states.size() == kept.size();
	for(const auto &[key, st] : kept) {
		auto it = state.map_states.find(key);
		same &= it != state.map_states.end() &&
				it->second.actor_states.size() == st.actor_states.size() &&
				it->second.ground_items.size() == st.ground_items.size() &&
				it->second.open_door_positions.size() == st.open_door_positions.size() &&
				it->second.trigger_vm_state == st.trigger_vm_state;
		if(it != state.map_states.end())
			for(size_t i = 0; same && i < st.actor_states.size(); i++) {
				const auto &a = st.actor_states[i], &b = it->second.actor_states[i];
				same &= a.idx == b.idx && a.proto == b.proto && a.dead == b.dead &&
						a.hp == b.hp && a.items == b.items && a.hands[0] == b.hands[0] &&
						a.hand_counts[0] == b.hand_counts[0] && a.armour == b.armour &&
						distance(a.pos, b.pos) < 0.01f;
			}
	}
	check(same, format("% kept maps saved and loaded with the campaign", (int)kept.size()));
	verify("after load");

	// A mid-mission save of the re-entered map supersedes the kept one
	{
		auto world = enter(map_name);
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		if(sp) {
			// A sentry target spawned after a unit that is gone again: on the load it is
			// re-created at a lower index (the saved index names some other slot)
			auto units = findTagged(*world, "fin19a_spawned");
			Actor *target = nullptr;
			if(units.size() == 1) {
				EntityRef temp;
				for(int k = 0; k < 2; k++) {
					ActorInventory inv;
					PEntity ent(new Actor(units[0]->proto(), inv));
					float3 pos;
					if(!TriggerVM::spawnPositionNear(*world, units[0]->pos() + float3(-8 - 6 * k, 0, 8),
													  ent->bboxSize(), pos))
						continue;
					ent->setPos(pos);
					Actor *a = world->refEntity<Actor>(world->addEntity(std::move(ent)));
					a->fixPosition();
					a->setFactionId(2);
					if(k == 0)
						temp = a->ref();
					else {
						a->setTag("fin19a_target");
						target = a;
					}
				}
				if(temp && target) {
					snap.sentry_target_idx = target->ref().index();
					world->removeEntity(temp);
				}
			}
			const PlayableCharacter *pc = sp->pcAt(0);
			if(SoldierRPG *rpg = pc ? sp->soldierRPGForEntity(pc->entityRef()) : nullptr;
			   rpg && target) {
				rpg->sentry_target = target->ref();
				rpg->sentry_next_think = 1e9;
			}
			sp->syncSquadToCampaignState();
			sp->saveWorldDelta();
			bool ok = SinglePlayerMode::saveCampaignSlot(slot, map_name);
			ok = ok && SinglePlayerMode::loadCampaignSlot(slot, loaded_map);
			check(ok && state.world_delta.map_name == map_name &&
					  !state.map_states.count(mapStateKey(map_name)),
				  "mid-mission save: the map's own delta, no second copy");
		}
	}
	verify("mid-mission load", false);

	// Unknown locations (State UnCovered): entering one makes it Visited
	state.uncovered_missions.insert("mission02.xml");
	{
		auto world = enter("mission02.xml");
		check(!state.uncovered_missions.count("mission02.xml") &&
				  state.unlocked_missions.count("mission02.xml"),
			  "entering an Unknown (UnCovered) location makes it Visited");
	}

	// World-map location list (campaign +0xcd, 0x6a87d0): the locations in the order they
	// became Visited. A new campaign enters Brahmin Wood; its script sets Bunker Alpha Visited
	// (r3_bw_wm: "Brahmin Wood", "Bunker Alpha"); the bunker opens missions; arriving appends.
	{
		state = CampaignState();
		auto world = enter("mission01.xml");
		auto *sp = dynamic_cast<SinglePlayerMode *>(world->gameMode());
		TriggerOp op;
		op.name = "Set Mission State";
		op.p1 = "mission_name_B01";
		op.p2 = "Visited";
		if(sp)
			sp->triggerVM().runAction(op, *world, *sp);
		check(state.visited_locations == vector<string>{"mission01.xml", "bunker01.xml"},
			  format("list after Brahmin Wood: % (retail: Brahmin Wood, Bunker Alpha)",
					 joinStrings(state.visited_locations)));
		auto world2 = enter("bunker01.xml");
		auto *sp2 = dynamic_cast<SinglePlayerMode *>(world2->gameMode());
		op.name = "Open Mission";
		op.p1 = "mission_name_03";
		op.p2.clear();
		if(sp2)
			sp2->triggerVM().runAction(op, *world2, *sp2);
		op.p1 = "mission_name_02";
		if(sp2)
			sp2->triggerVM().runAction(op, *world2, *sp2);
		// fin20: ActionOpenMission only queues (campaign +0x101, 0x6a7c30); nothing opens until
		// the squad talks to the General (0x5472d0 -> 0x477510 -> 0x6a7dd0)
		check(state.visited_locations == vector<string>{"mission01.xml", "bunker01.xml"} &&
				  !state.unlocked_missions.count("mission03.xml") &&
				  !state.unlocked_missions.count("mission02.xml") &&
				  state.pending_open_missions ==
					  vector<string>{"mission_name_03", "mission_name_02"},
			  format("Open Mission queues: list %, pending %", joinStrings(state.visited_locations),
					 joinStrings(state.pending_open_missions)));
		{
			bool ok = SinglePlayerMode::saveCampaignSlot(slot, "bunker01.xml");
			auto before = state.pending_open_missions;
			state.pending_open_missions.clear();
			string lm;
			ok = ok && SinglePlayerMode::loadCampaignSlot(slot, lm);
			check(ok && state.pending_open_missions == before,
				  "the queued missions are saved with the campaign");
		}
		auto opened = applyPendingOpenMissions(state);
		check(opened == vector<string>{"mission_name_03", "mission_name_02"} &&
				  state.pending_open_missions.empty() &&
				  state.unlocked_missions.count("mission03.xml") &&
				  state.unlocked_missions.count("mission02.xml"),
			  "talking to the General opens them in action order and clears the queue");
		auto world3 = enter("mission03.xml");
		check(state.visited_locations == vector<string>{"mission01.xml", "bunker01.xml",
														"mission03.xml", "mission02.xml"},
			  format("Open Mission appends in order; arriving again adds nothing: %",
					 joinStrings(state.visited_locations)));
		auto world4 = enter("MissionZ03.xml");
		check(state.visited_locations.size() == 4, "a special is not in the list");
		bool ok = SinglePlayerMode::saveCampaignSlot(slot, "mission03.xml");
		auto before = state.visited_locations;
		state.visited_locations.clear();
		string lm;
		ok = ok && SinglePlayerMode::loadCampaignSlot(slot, lm);
		check(ok && state.visited_locations == before, "the list is saved with the campaign");
	}

	std::error_code ec;
	fs::remove(saveFilePath(slot), ec);
	state = saved_state;
	return failures;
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
			failures += testFin19bSentry(argv[a + 1]);
			failures += testFin20AttackCommand(argv[a + 1]);
			failures += testFin21AttackCommand(argv[a + 1]);
			failures += testFin22MoveReserve(argv[a + 1]);
			failures += testFin24AITurn(argv[a + 1]);
			failures += testRetailRangedAI(argv[a + 1]);
			failures += testFin28CommandedTarget(argv[a + 1]);
			failures += testMp29OverwatchSave(argv[a + 1]);
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--starting-equipment") == 0) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Retail starting equipment checks on mission01.xml:\n");
			int failures = testStartingEquipment();
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--encounters") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Retail random encounter checks on %s:\n", argv[a + 1]);
			int failures = testEncounters(argv[a + 1]);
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
		} else if(strcmp(argv[a], "--npcs") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Retail NPC checks on %s:\n", argv[a + 1]);
			int failures = testRetailNpcs(argv[a + 1]);
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--specials") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Special encounter checks on %s:\n", argv[a + 1]);
			int failures = testSpecialEncounters(argv[a + 1]);
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--reentry") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Map re-entry checks on %s:\n", argv[a + 1]);
			int failures = testMapReentry(argv[a + 1]);
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--bunker-vehicles") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Bunker vehicle checks on %s:\n", argv[a + 1]);
			int failures = testBunkerVehicles(argv[a + 1]);
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--arrivals") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			vector<string> maps;
			if(strcmp(argv[a + 1], "all") == 0) {
				for(auto &m : discoverMaps(fs::path(res_mgr.dataPath()) / "maps"))
					if(m.ends_with(".xml") && m.find(".mod") == string::npos &&
					   (m.rfind("mission", 0) == 0 || m.rfind("Mission", 0) == 0 ||
						m.rfind("bunker", 0) == 0 || m.rfind("tut", 0) == 0))
						maps.push_back(m);
			} else
				maps.push_back(argv[a + 1]);
			printf("Arrival placement checks on %s:\n", argv[a + 1]);
			int failures = 0;
			for(auto &m : maps)
				failures += testArrivals(m, maps.size() == 1);
			printf("%d failures (%d maps)\n", failures, (int)maps.size());
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--breakables") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			printf("Retail breakable checks on %s:\n", argv[a + 1]);
			int failures = testRetailBreakables(argv[a + 1]);
			printf("%d failures\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--endings") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			vector<string> maps;
			if(strcmp(argv[a + 1], "all") == 0) {
				for(auto &m : discoverMaps(fs::path(res_mgr.dataPath()) / "maps"))
					if((m.rfind("mission", 0) == 0 && m.find("missionY") == string::npos &&
						m.find("missionZ") == string::npos && m.ends_with(".xml")) ||
					   m.rfind("tut2", 0) == 0 ||
					   (m.rfind("bunker", 0) == 0 && m.ends_with(".xml")))
						maps.push_back(m);
			} else
				maps.push_back(argv[a + 1]);
			int failures = 0;
			for(auto &m : maps)
				failures += testMissionEnding(m);
			printf("%d of %d maps without a success ending\n", failures, (int)maps.size());
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--ladders") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			vector<string> maps;
			if(strcmp(argv[a + 1], "all") == 0) {
				for(auto &m : discoverMaps(fs::path(res_mgr.dataPath()) / "maps"))
					if(m.ends_with(".xml") && m.find(".mod") == string::npos)
						maps.push_back(m);
			} else
				maps.push_back(argv[a + 1]);
			int failures = 0, with_ladders = 0;
			for(auto &m : maps) {
				int f = testLadders(m, maps.size() == 1);
				failures += f;
			}
			(void)with_ladders;
			printf("%d ladder climbs failed\n", failures);
			return failures ? 1 : 0;
		} else if(strcmp(argv[a], "--navi") == 0 && a + 1 < argc) {
			audio::initSoundMap();
			ResManager res_mgr(none, true);
			game::loadData(true);
			vector<string> maps;
			if(strcmp(argv[a + 1], "all") == 0) {
				for(auto &m : discoverMaps(fs::path(res_mgr.dataPath()) / "maps"))
					if(m.ends_with(".xml") && m.find(".mod") == string::npos)
						maps.push_back(m);
			} else
				maps.push_back(argv[a + 1]);
			int failures = 0;
			for(auto &m : maps)
				failures += testNavigation(m, maps.size() == 1);
			printf("%d actors off the navi map or cut off from their route\n", failures);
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
