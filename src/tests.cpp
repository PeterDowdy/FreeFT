// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#include "game/blood_fx.h"
#include "game/ammo.h"
#include "game/ladders.h"
#include "game/path.h"
#include "game/actor.h"
#include "game/orders/attack.h"
#include "game/orders/move.h"
#include <fwk/io/file_system.h>
#include <set>
#include "game/retail_barter.h"
#include "game/trigger_vm.h"
#include "game/breakable.h"
#include "game/retail_effects.h"
#include "base.h"
#include "res_manager.h"
#include <fwk/gfx/font.h>
#include <fwk/gfx/image.h>
#include "sys/retail_messages.h"
#include "sys/retail_markup.h"
#include "sys/locale.h"
#include "game/mission_minimap.h"
#include "game/combat_rules.h"
#include "game/retail_placement.h"
#include "game/retail_light.h"
#include "game/burst_rules.h"
#include "game/character_rules.h"
#include "game/chr_format.h"
#include "game/crit_table.h"
#include "game/entity.h"
#include "game/entity_map.h"
#include "game/impact.h"
#include "game/mp_options.h"
#include "game/mp_screens.h"
#include "game/retail_visibility.h"
#include "game/perks.h"
#include "game/projectile.h"
#include "game/bunker_roster.h"
#include "game/character_rules.h"
#include "game/retail_campaign.h"
#include "game/retail_formulas.h"
#include "game/single_player_mode.h"
#include "game/death_match.h"
#include "game/retail_list_scroll.h"
#include "game/save_info.h"
#include "game/faction.h"
#include "game/mp_char_sheet.h"
#include "game/retail_entities.h"
#include "game/retail_media.h"
#include "game/sprite.h"
#include "game/sprite_colors.h"
#include "game/tile_map.h"
#include "game/vehicle.h"
#include "game/weapon.h"
#include "game/world_map.h"
#include "grid.h"
#include "navi_heightmap.h"
#include "navi_map.h"
#include "net/server.h"
#include "sys/retail_keys.h"
#include "game/combat_text.h"
#include "game/brain.h"

#include <cmath>
#include "game/retail_prefabs.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <fwk/io/file_stream.h>
#include <fwk/io/memory_stream.h>
#include <fwk/sys/input.h>

using namespace game;

namespace {

int g_failed = 0;
int g_passed = 0;

#undef CHECK
#define CHECK(expr)                                                                                \
	do {                                                                                           \
		if(!(expr)) {                                                                              \
			printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #expr);                             \
			g_failed++;                                                                            \
			return;                                                                                \
		}                                                                                          \
	} while(0)

#define CHECK_NEAR(a, b, eps)                                                                      \
	do {                                                                                           \
		float _va = (a), _vb = (b);                                                                \
		if(!(std::fabs(_va - _vb) <= (eps))) {                                                     \
			printf("  FAIL [%s:%d]: %s (%.6f) != %s (%.6f)\n", __FILE__, __LINE__, #a, _va, #b,   \
				   _vb);                                                                           \
			g_failed++;                                                                            \
			return;                                                                                \
		}                                                                                          \
	} while(0)

struct TestGrid : public Grid {
	using Grid::Grid;
	using Grid::nodeCoords;
};

struct TestEntityMap : public EntityMap {
	using EntityMap::EntityMap;
	using EntityMap::updateOccluderId;
};

Sprite makeDummySprite() {
	auto tmp_path =
		(std::filesystem::temp_directory_path() / "freeft_test_dummy.sprite").string();
	{
		auto saver = fileSaver(tmp_path);
		ASSERT(saver);
		saver->saveSignature("SPRITE");
		saver->pack(int2(0, 0), int3(2, 4, 2));

		Sprite::Sequence seq;
		seq.name = "Idle";
		seq.frame_count = 1;
		seq.dir_count = 1;
		seq.first_frame = 0;
		seq.palette_id = 0;
		seq.overlay_id = -1;
		*saver << u32(1);
		seq.save(*saver);

		vector<Sprite::Frame> frames(1);
		frames[0].id = 0;
		*saver << u32(1);
		saver->saveData(frames);

		*saver << IRect(0, 0, 10, 10);
		*saver << u32(0); // palettes
		*saver << u32(0); // images
	}

	Sprite sprite;
	{
		auto loader = fileLoader(tmp_path);
		ASSERT(loader);
		sprite.load(*loader, true).check();
	}
	std::error_code ec;
	std::filesystem::remove(tmp_path, ec);
	return sprite;
}

class DummyEntity : public Entity {
  public:
	DummyEntity(const Sprite &sprite, const FBox &custom_bbox)
		: Entity(sprite), m_custom_bbox(custom_bbox) {}

	Entity *clone() const override { return new DummyEntity(*this); }
	FlagsType flags() const override { return Flags::dynamic_entity | Flags::colliding; }
	EntityId typeId() const override { return EntityId::trigger; }
	const FBox boundingBox() const override { return m_custom_bbox + pos(); }

	void setCustomBBox(const FBox &box) { m_custom_bbox = box; }

  private:
	FBox m_custom_bbox;
};

void testGridOutOfBounds() {
	printf("[TEST] Grid::nodeCoords & add/update/remove out-of-bounds...\n");
	TestGrid grid(int2(96, 96)); // 4x4 nodes (node_size = 24)
	int2 dims = grid.dimensions();
	CHECK(dims.x == 96 && dims.y == 96);

	// Out-of-bounds negative box
	IRect neg_coords = grid.nodeCoords(FBox(-50.0f, 0.0f, -50.0f, -10.0f, 5.0f, -10.0f));
	CHECK(neg_coords.x() >= 0 && neg_coords.y() >= 0);
	CHECK(neg_coords.ex() < 4 && neg_coords.ey() < 4);
	CHECK(neg_coords.x() <= neg_coords.ex() && neg_coords.y() <= neg_coords.ey());

	// Out-of-bounds far positive box
	IRect far_coords = grid.nodeCoords(FBox(500.0f, 0.0f, 500.0f, 600.0f, 5.0f, 600.0f));
	CHECK(far_coords.x() >= 0 && far_coords.y() >= 0);
	CHECK(far_coords.ex() == 3 && far_coords.ey() == 3);
	CHECK(far_coords.x() <= far_coords.ex() && far_coords.y() <= far_coords.ey());

	// Spanning negative to beyond max
	IRect span_coords = grid.nodeCoords(FBox(-100.0f, 0.0f, -100.0f, 500.0f, 10.0f, 500.0f));
	CHECK(span_coords.x() == 0 && span_coords.y() == 0);
	CHECK(span_coords.ex() == 3 && span_coords.ey() == 3);

	// Add / update / remove with out-of-bounds and multi-node boxes
	int dummy1 = 1, dummy2 = 2;
	int id1 = grid.findFreeObject();
	grid.add(id1, Grid::ObjectDef(&dummy1, FBox(-30.0f, 0.0f, -30.0f, -5.0f, 4.0f, -5.0f),
								  IRect(0, 0, 10, 10), 1));
	CHECK(grid[id1].ptr == &dummy1);

	// Move across multiple nodes to far out-of-bounds
	bool changed = grid.update(
		id1, Grid::ObjectDef(&dummy1, FBox(200.0f, 0.0f, 200.0f, 250.0f, 4.0f, 250.0f),
							 IRect(0, 0, 10, 10), 1));
	CHECK(changed);

	// Update spanning multiple nodes
	changed = grid.update(
		id1, Grid::ObjectDef(&dummy1, FBox(10.0f, 0.0f, 10.0f, 60.0f, 4.0f, 60.0f),
							 IRect(0, 0, 10, 10), 1));
	CHECK(changed);

	int id2 = grid.findFreeObject();
	grid.add(id2, Grid::ObjectDef(&dummy2, FBox(20.0f, 0.0f, 20.0f, 26.0f, 4.0f, 26.0f),
								  IRect(0, 0, 10, 10), 1));
	int found = grid.findAny(FBox(18.0f, 0.0f, 18.0f, 28.0f, 4.0f, 28.0f), id1, 1);
	CHECK(found == id2);

	grid.remove(id1);
	grid.remove(id2);
	CHECK(grid[id1].ptr == nullptr);
	CHECK(grid[id2].ptr == nullptr);

	g_passed++;
	printf("  PASS\n");
}

void testEntityMapDegenerateBBox() {
	printf("[TEST] EntityMap add/update/remove & updateOccluderId with degenerate bboxes...\n");
	Sprite dummy_sprite = makeDummySprite();
	TileMap tile_map(int2(96, 96));
	TestEntityMap entity_map(tile_map, int2(96, 96));

	// Normal entity
	int id_normal = entity_map.add(
		Dynamic<Entity>(new DummyEntity(dummy_sprite, FBox(10.0f, 0.0f, 10.0f, 14.0f, 8.0f, 14.0f))));
	CHECK(id_normal >= 0);
	CHECK(entity_map[id_normal].ptr != nullptr);
	CHECK(entity_map[id_normal].occluder_id == -1);

	// Empty (point) bounding box (e.g. opened sliding door)
	int id_empty = entity_map.add(
		Dynamic<Entity>(new DummyEntity(dummy_sprite, FBox(20.0f, 0.0f, 20.0f, 20.0f, 0.0f, 20.0f))));
	CHECK(id_empty >= 0);
	entity_map.updateOccluderId(id_empty);
	CHECK(entity_map[id_empty].occluder_id == -1);

	// Zero-height bounding box (e.g. dead actor)
	int id_flat = entity_map.add(
		Dynamic<Entity>(new DummyEntity(dummy_sprite, FBox(30.0f, 0.0f, 30.0f, 34.0f, 0.0f, 34.0f))));
	CHECK(id_flat >= 0);
	entity_map.updateOccluderId(id_flat);
	CHECK(entity_map[id_flat].occluder_id == -1);

	// Update normal entity to degenerate empty box and out-of-bounds position
	auto *ent = static_cast<DummyEntity *>(entity_map[id_normal].ptr);
	ent->setCustomBBox(FBox(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f));
	ent->setPos(float3(-25.0f, 0.0f, 150.0f));
	entity_map.update(id_normal);
	CHECK(entity_map[id_normal].occluder_id == -1);

	// Remove all
	entity_map.remove(id_normal);
	entity_map.remove(id_empty);
	entity_map.remove(id_flat);
	CHECK(entity_map[id_normal].ptr == nullptr);
	CHECK(entity_map[id_empty].ptr == nullptr);
	CHECK(entity_map[id_flat].ptr == nullptr);

	g_passed++;
	printf("  PASS\n");
}

// Mirrors Projectile::addToRender fade-in / fade-out alpha formula
float computeProjectileAlpha(float speed, float distance, float max_range) {
	float alpha = 1.0f;
	if(speed != 0.0f) {
		float fade_in = clamp((distance - 10.0f) * 0.05f, 0.0f, 1.0f);
		float fade_out = 1.0f;
		if(max_range > 0.0f) {
			float fade_dist = max(10.0f, max_range * 0.15f);
			fade_out = clamp((max_range - distance) / fade_dist, 0.0f, 1.0f);
		}
		alpha = min(fade_in, fade_out);
	}
	return alpha;
}

// Mirrors Impact::applyDamage quadratic distance falloff formula
float computeImpactStrength(const FBox &center_box, const FBox &target_box, float range) {
	if(range <= 0.0f)
		return 0.0f;
	float dist = distance(center_box, target_box) / range;
	return (dist < 0.0f || dist >= 1.0f) ? 0.0f : (1.0f - dist) * (1.0f - dist);
}

void testProjectileAndImpactMath() {
	printf("[TEST] Projectile & Impact distance falloff math and bounds checks...\n");

	// Stationary projectile (flamer: speed == 0) always has alpha == 1
	CHECK_NEAR(computeProjectileAlpha(0.0f, 0.0f, 8.0f), 1.0f, 1e-5f);
	CHECK_NEAR(computeProjectileAlpha(0.0f, 8.0f, 8.0f), 1.0f, 1e-5f);

	// Moving projectile fade-in near origin and fade-out near max_range
	CHECK_NEAR(computeProjectileAlpha(200.0f, 0.0f, 500.0f), 0.0f, 1e-5f);
	CHECK_NEAR(computeProjectileAlpha(200.0f, 20.0f, 500.0f), 0.5f, 1e-5f);
	CHECK_NEAR(computeProjectileAlpha(200.0f, 100.0f, 500.0f), 1.0f, 1e-5f);
	CHECK_NEAR(computeProjectileAlpha(200.0f, 500.0f, 500.0f), 0.0f, 1e-5f);
	CHECK_NEAR(computeProjectileAlpha(200.0f, 550.0f, 500.0f), 0.0f, 1e-5f);
	// Mid-fade-out: fade_dist = max(10, 500*0.15) = 75; at 462.5 => (500-462.5)/75 = 0.5
	CHECK_NEAR(computeProjectileAlpha(200.0f, 462.5f, 500.0f), 0.5f, 1e-5f);

	// Impact area quadratic falloff
	FBox epicenter(float3(10.0f, 0.0f, 10.0f), float3(10.0f, 0.0f, 10.0f));
	FBox target_at_center(float3(9.0f, 0.0f, 9.0f), float3(11.0f, 4.0f, 11.0f));
	FBox target_half(float3(25.0f, 0.0f, 9.0f), float3(27.0f, 4.0f, 11.0f)); // dist = 15
	FBox target_edge(float3(40.0f, 0.0f, 9.0f), float3(42.0f, 4.0f, 11.0f)); // dist = 30
	FBox target_far(float3(60.0f, 0.0f, 9.0f), float3(62.0f, 4.0f, 11.0f));  // dist = 50

	CHECK_NEAR(computeImpactStrength(epicenter, target_at_center, 30.0f), 1.0f, 1e-5f);
	CHECK_NEAR(computeImpactStrength(epicenter, target_half, 30.0f), 0.25f, 1e-5f);
	CHECK_NEAR(computeImpactStrength(epicenter, target_edge, 30.0f), 0.0f, 1e-5f);
	CHECK_NEAR(computeImpactStrength(epicenter, target_far, 30.0f), 0.0f, 1e-5f);
	CHECK_NEAR(computeImpactStrength(epicenter, target_at_center, 0.0f), 0.0f, 1e-5f);

	// Force normalization guard near zero length
	float3 zero_force = float3(0.0f, 0.0f, 0.0f);
	float len = length(zero_force);
	float3 norm_force = len > big_epsilon ? zero_force * (10.0f / len) : float3(0.0f, 0.0f, 0.0f);
	CHECK(std::isfinite(norm_force.x) && std::isfinite(norm_force.y) &&
		  std::isfinite(norm_force.z));
	CHECK_NEAR(length(norm_force), 0.0f, 1e-5f);

	g_passed++;
	printf("  PASS\n");
}

void testNaviMapPathfinding() {
	printf("[TEST] NaviMap quad creation & pathfinding on synthetic NaviHeightmap...\n");

	// Build a 64x64 walkable floor at height 1 with a wall blocking x=[30,34), z=[0,48)
	// leaving a navigable corridor at z=[48,64).
	NaviHeightmap heightmap(int2(64, 64));
	vector<IBox> walkable = {IBox(0, 0, 0, 64, 1, 64)};
	vector<IBox> blockers = {IBox(30, 0, 0, 34, 10, 48)};
	heightmap.update(walkable, blockers);
	CHECK(heightmap.levelCount() >= 1);

	NaviMap navi_map(2);
	navi_map.update(heightmap);
	navi_map.updateReachability();
	CHECK(navi_map.quadCount() > 0);

	int3 start(4, 1, 4);
	int3 goal(56, 1, 4);
	CHECK(navi_map.isReachable(start, goal));

	vector<int3> path;
	bool found = navi_map.findPath(path, start, goal);
	CHECK(found);
	CHECK(path.size() >= 2);
	CHECK(path.back() == goal);

	// Dynamic collider blocking the remaining corridor at z=[48,64)
	navi_map.addCollider(IBox(30, 0, 46, 34, 10, 64), 42);
	navi_map.updateReachability();
	CHECK(!navi_map.isReachable(start, goal));
	vector<int3> blocked_path;
	CHECK(!navi_map.findPath(blocked_path, start, goal));

	// Removing dynamic colliders restores reachability
	navi_map.removeColliders();
	navi_map.updateReachability();
	CHECK(navi_map.isReachable(start, goal));

	g_passed++;
	printf("  PASS\n");
}

void testCritAndFumbleTables() {
	printf("[TEST] Retail critical hit tables (BOS.exe 0x8A6C54), crit chance & fumbles...\n");
	auto half = []() { return 0.5f; };
	auto zero = []() { return 0.0f; };

	// Raw BOS.exe bytes
	int torso_total = 0;
	for(int k = 0; k < 9; k++)
		torso_total += retailCritWeight(CritTable::general, 1, k);
	CHECK(torso_total == 98);
	CHECK(retailCritWeight(CritTable::general, 4, 4) == 12); // right arm: drop right weapon
	CHECK(retailCritWeight(CritTable::general, 5, 5) == 12); // left arm: drop left weapon
	CHECK(retailCritWeight(CritTable::general, 7, 2) == 40); // legs: knock over
	CHECK(retailCritWeight(CritTable::melee, 4, 4) == 35);
	CHECK(retailCritWeight(CritTable::unarmed, 3, 3) == 50);
	CHECK(retailLocationCritBonus(RetailLoc::eyes) == 30);
	CHECK(retailLocationCritBonus(RetailLoc::torso) == 3);
	CHECK(retailLocationFromAimZone(0, 0.3f) == RetailLoc::none);
	CHECK(retailLocationFromAimZone(3, 0.3f) == RetailLoc::right_arm);
	CHECK(retailLocationFromAimZone(4, 0.7f) == RetailLoc::left_leg);

	// General table walk: torso {25, 25, 30, 13, 0, 0, 5, 0, 0}
	CHECK(rollRetailCrit(CritTable::general, RetailLoc::torso, 1, half).bypass_armour);
	CHECK(rollRetailCrit(CritTable::general, RetailLoc::torso, 30, half).double_damage);
	CHECK(rollRetailCrit(CritTable::general, RetailLoc::torso, 60, half).knockdown);
	CritResult winded = rollRetailCrit(CritTable::general, RetailLoc::torso, 85, half);
	CHECK(winded.injury && winded.winded && !winded.cripple_arm);
	CritResult arm = rollRetailCrit(CritTable::general, RetailLoc::right_arm, 75, half);
	CHECK(arm.cripple_arm && arm.right_side);
	CHECK(rollRetailCrit(CritTable::general, RetailLoc::right_arm, 85, half).drop_weapon);
	CHECK(rollRetailCrit(CritTable::general, RetailLoc::head, 90, half).knockout);
	CHECK(!rollRetailCrit(CritTable::general, RetailLoc::none, 85, half).winded);
	// Multiple: roll >= row total (98) -> rand(50, 93) = 71 (knock over) + rand(1, 49) = 25
	// (double damage)
	CritResult multi = rollRetailCrit(CritTable::general, RetailLoc::torso, 100, half);
	CHECK(multi.multiple && multi.knockdown && multi.double_damage && !multi.bypass_armour);
	// HtH walk (retail bug C1 fixed): melee table, location none reads its row
	// {15, 0, 30, 10, 20, 20, 5, 5, 0} (retail's column walk read {15, 25, 20, ...})
	CHECK(rollRetailCrit(CritTable::melee, RetailLoc::none, 10, half).bypass_armour);
	CHECK(rollRetailCrit(CritTable::melee, RetailLoc::none, 20, half).knockdown);

	// Effect roll
	CHECK(retailCritEffectRoll(9, false, false, zero) == 1);
	CHECK(retailCritEffectRoll(9, false, false, half) == 55);
	CHECK(retailCritEffectRoll(9, true, false, half) == 66);
	CHECK(retailCritEffectRoll(9, true, true, half) == 33);
	CHECK(retailCritEffectRoll(500, false, false, half) == 100);

	// Damage multiplier
	CritResult dd;
	dd.double_damage = true;
	CHECK_NEAR(retailCritDamageMultiplier(dd, false, half), 2.0f, 1e-5f);
	CritResult mega;
	mega.mega_damage = true;
	CHECK_NEAR(retailCritDamageMultiplier(mega, true, half), 4.0f, 1e-5f);
	CHECK_NEAR(retailCritDamageMultiplier(mega, false, half), 10.0f, 1e-5f);

	// Crit chance
	RetailCritChanceParams p;
	p.crit_stat = 5;
	p.location = RetailLoc::head;
	p.mode_crit = 15;
	p.sneaking = true;
	CHECK(retailGeneralCritChance(p) == 35);
	p.doctor = 75;
	CHECK(retailGeneralCritChance(p) == 38);
	RetailCritChanceParams h;
	h.crit_stat = 5;
	h.strength = 6;
	h.target_ac = 10;
	h.weapon_skill = 90;
	CHECK(retailHtHCritChance(h) == 29);
	h.unarmed = true;
	CHECK(retailHtHCritChance(h) == 34);
	h.slayer = true;
	CHECK(retailHtHCritChance(h) == 94);

	// Critical misses: the 8 retail outcomes
	CHECK(rollFumbleTable(0, true).fumble);
	CHECK(rollFumbleTable(99, true).critical_self);
	CHECK(rollFumbleTable(25, true).drop_ammo);
	CHECK(rollFumbleTable(30, false).lose_ap);
	for(int r = 0; r < 100; r++) {
		FumbleResult f = rollFumbleTable(r, false);
		CHECK(!f.lose_ammo && !f.drop_ammo);
	}

	g_passed++;
	printf("  PASS\n");
}

EntityRef makeTestEntityRef(int index, int unique_id) {
	auto saver = memorySaver();
	encodeInt(saver, index);
	encodeInt(saver, unique_id);
	auto loader = memoryLoader(saver.data());
	EntityRef ref;
	ref.load(loader);
	return ref;
}

void testRetailCharacterRules() {
	printf("[TEST] Retail character rules (XP curve, skills, AP, HP, races)...\n");

	// XP table (exe @0x4a3e74) and x1.25 / 2 significant digits beyond level 15
	int xp_expected[] = {0,		1000,	2000,	4000,	7000,	10000,	15000, 20000,
						 30000, 45000,	60000,	80000,	100000, 130000, 170000, 210000,
						 260000, 330000, 410000, 510000, 640000, 810000};
	for(int l = 1; l <= 22; l++)
		CHECK(retail::xpForLevel(l) == xp_expected[l - 1]);
	CHECK(retail::levelForXP(0) == 1);
	CHECK(retail::levelForXP(1999) == 2);
	CHECK(retail::levelForXP(170000) == 15);
	CHECK(retail::levelForXP(2000000000) == retail::max_level);

	// Skill formulas (exe 0x60f320)
	int sp[7] = {6, 5, 7, 4, 5, 8, 5}; // S P E C I A L
	CHECK(retail::skillBase((int)SkillId::small_guns, sp) == 37);
	CHECK(retail::skillBase((int)SkillId::unarmed, sp) == 58);
	CHECK(retail::skillBase((int)SkillId::first_aid, sp) == 50);
	CHECK(retail::skillBase((int)SkillId::gambling, sp) == 25);
	CHECK(retail::skillBase((int)SkillId::outdoorsman, sp) == 24);
	CHECK(retail::skillGainPerPoint(false) == 1 && retail::skillGainPerPoint(true) == 2);

	// AP = 5 + AG/2; HP per level 3 + EN/2
	CHECK(retail::baseActionPoints(8) == 9 && retail::baseActionPoints(5) == 7);
	CHECK(retail::hpPerLevel(5, false, 0) == 5 && retail::hpPerLevel(8, true, 1) == 18);

	SoldierRPG rpg;
	rpg.str = 6, rpg.per = 5, rpg.end = 7, rpg.cha = 4, rpg.intel = 5, rpg.agi = 8, rpg.lck = 5;
	rpg.tag_skills = {(int)SkillId::small_guns};
	rpg.traits = {"Gifted"};
	SinglePlayerMode::finalizeNewSoldier(rpg);
	CHECK(rpg.agi == 9 && rpg.str == 7);
	CHECK(rpg.skills[(int)SkillId::small_guns] == 5 + 4 * 9 + 20 - 10);
	auto d = retailDerivedStats(rpg);
	CHECK(d.max_ap == 9);
	CHECK(d.max_hp == 15 + 7 + 2 * 8);
	CHECK(d.skill_rate == 5 + 2 * 6 - 5);
	CHECK(d.perk_rate == 3);
	rpg.perks = {"Action Boy"};
	CHECK(retailDerivedStats(rpg).max_ap == 10);
	rpg.traits.push_back("Kamikaze");
	CHECK(retailDerivedStats(rpg).max_ap == 10);

	// Level-ups: perks every 3 levels for humans, HP 3 + EN/2
	SoldierRPG lv;
	SinglePlayerMode::finalizeNewSoldier(lv);
	int perks = 0;
	for(int l = 2; l <= 9; l++) {
		lv.level = l;
		auto lu = retailApplyLevelUp(lv);
		CHECK(lu.hp_gain == 3 + lv.end / 2);
		perks += lu.perk ? 1 : 0;
		CHECK(lu.perk == (l % 3 == 0));
	}
	CHECK(perks == 3);

	// Races
	CHECK(retail::raceRules("super_mutant").hp_base == 25);
	CHECK(retail::raceRules("ghoul").perk_rate == 4);
	CHECK(retail::raceRules("dog").perk_rate == 2);
	CHECK(retail::raceRules("robot").perk_rate == retail::never_perk_rate);
	CHECK(retail::raceRules("deathclaw").stat_max[5] == 16);
	SoldierRPG robby;
	robby.race = "robot";
	robby.str = 10, robby.per = 7, robby.end = 7, robby.cha = 1, robby.intel = 4, robby.agi = 8,
	robby.lck = 5;
	robby.level_hp = 30;
	auto rd = retailDerivedStats(robby);
	CHECK(rd.max_hp == 54); // recruits/robby.ent
	CHECK(rd.rad_resist == 100 && rd.poison_resist == 100);
	CHECK(rd.skill_rate == 5 + 8 + 5);
	// Brotherhood ranks & reputation titles (exe @0x4a8f30 / @0x4a8f6c)
	CHECK(string(retail::rankName(0)) == "Civilian" && string(retail::rankName(13)) == "General");
	CHECK(retail::rankIndex("Knight Commander") == 8 && retail::rankIndex("Elder") == -1);
	CHECK(retail::playerRankIndex(3, 0, 0, 0) == 1 && retail::playerRankIndex(3, 99, 0, 0) == 13);
	CHECK(string(retail::reputationTitle(1001)) == "Savior Of The Wasteland");
	CHECK(string(retail::reputationTitle(1000)) == "Guardian Of The Wastes");
	CHECK(string(retail::reputationTitle(100)) == "Warrior");
	CHECK(string(retail::reputationTitle(-99)) == "Warrior");
	CHECK(string(retail::reputationTitle(-100)) == "Betrayer");
	CHECK(string(retail::reputationTitle(-1000)) == "Demon Spawn");

	SoldierRPG lvr = robby;
	lvr.levels_since_perk = 1;
	for(int l = 2; l <= 50; l++) {
		lvr.level = l;
		CHECK(!retailApplyLevelUp(lvr).perk);
	}

	g_passed++;
	printf("  PASS\n");
}

void testPerksVehiclesAndWorldMap() {
	printf("[TEST] PerkDatabase (101 retail perks, 27 traits), VehicleInstance & WorldFogOfWar...\n");

	// 1. PerkDatabase verification (retail BOS.exe perk table @0x4a4500)
	auto &pdb = PerkDatabase::instance();
	CHECK(pdb.allPerks().size() == 101);
	CHECK(pdb.allTraits().size() == 27);
	CHECK(pdb.findPerk("Sniper") != nullptr);
	CHECK(pdb.findPerk("Road Warrior") != nullptr);
	CHECK(pdb.findTrait("Fast Shot") != nullptr);
	CHECK(pdb.findTrait("Sex Appeal") == nullptr);
	CHECK(pdb.findTrait("Domesticated") && pdb.findTrait("Domesticated")->races == "deathclaw");
	for(const char *removed : {"Animal Friend", "Brawny", "Earlier Sequence", "Empathy", "Scrounger"})
		CHECK(pdb.findPerk(removed) == nullptr);
	for(const char *added : {"Bracing", "Bonehead", "Stat!", "Rad Child", "Bonsai", "Psychotic",
							 "Brutish Hulk"})
		CHECK(pdb.findPerk(added) != nullptr);
	// Retail rank -1 perks exist but are never offered
	const PerkDef *cautious = pdb.findPerk("Cautious Nature");
	CHECK(cautious && cautious->disabled);
	int racial_max[7] = {10, 10, 10, 10, 10, 10, 10};
	int sp[7] = {10, 10, 10, 10, 10, 10, 10};
	int sk[18];
	for(int &v : sk)
		v = 100;
	CHECK(!pdb.meetsRequirements(*cautious, 20, sp, racial_max, sk, "human", 0));
	const PerkDef *action_boy = pdb.findPerk("Action Boy");
	CHECK(action_boy && action_boy->min_level == 12 && action_boy->max_ranks == 2);
	CHECK(pdb.meetsRequirements(*action_boy, 12, sp, racial_max, sk, "human", 1));
	CHECK(!pdb.meetsRequirements(*action_boy, 12, sp, racial_max, sk, "human", 2));
	CHECK(!pdb.meetsRequirements(*action_boy, 11, sp, racial_max, sk, "human", 0));
	// "must be under" requirement (Heave Ho!: ST < 9)
	const PerkDef *heave = pdb.findPerk("Heave Ho!");
	CHECK(heave && heave->special_req[0] == -9);
	CHECK(!pdb.meetsRequirements(*heave, 6, sp, racial_max, sk, "human", 0));
	sp[0] = 8;
	CHECK(pdb.meetsRequirements(*heave, 6, sp, racial_max, sk, "human", 0));
	// "below racial max" requirement (Gain Strength)
	const PerkDef *gain_str = pdb.findPerk("Gain Strength");
	CHECK(gain_str && gain_str->special_req[0] == PerkDef::below_racial_max);
	CHECK(pdb.meetsRequirements(*gain_str, 12, sp, racial_max, sk, "human", 0));
	sp[0] = 10;
	CHECK(!pdb.meetsRequirements(*gain_str, 12, sp, racial_max, sk, "human", 0));
	// Two skill requirements with OR (Mr. Fixit) / AND (Master Thief: Steal & Lockpick)
	const PerkDef *fixit = pdb.findPerk("Mr. Fixit");
	CHECK(fixit && fixit->skill_op == 1);
	for(int &v : sk)
		v = 0;
	sk[(int)SkillId::science] = 40;
	CHECK(pdb.meetsRequirements(*fixit, 12, sp, racial_max, sk, "human", 0));
	CHECK(!pdb.meetsRequirements(*fixit, 12, sp, racial_max, sk, "deathclaw", 0));
	const PerkDef *mthief = pdb.findPerk("Master Thief");
	CHECK(mthief && mthief->skill_op == 2 && mthief->skill1 == (int)SkillId::steal);
	sk[(int)SkillId::steal] = 50;
	CHECK(!pdb.meetsRequirements(*mthief, 12, sp, racial_max, sk, "human", 0));
	sk[(int)SkillId::lockpick] = 50;
	CHECK(pdb.meetsRequirements(*mthief, 12, sp, racial_max, sk, "human", 0));
	// Race only / exclusions
	const PerkDef *rad_child = pdb.findPerk("Rad Child");
	CHECK(rad_child && pdb.meetsRequirements(*rad_child, 3, sp, racial_max, sk, "ghoul", 0));
	CHECK(!pdb.meetsRequirements(*rad_child, 3, sp, racial_max, sk, "human", 0));
	const PerkDef *more_crit = pdb.findPerk("More Criticals");
	CHECK(more_crit && !pdb.meetsRequirements(*more_crit, 6, sp, racial_max, sk, "super_mutant", 0));

	// 2. VehicleInstance: hull DT/DR mitigation, seat boarding/firing ports, weighted trunk limits
	VehicleInstance apc("APC", 1, float3(10.0f, 0.0f, 10.0f), 0.0f, 0);
	CHECK(apc.type == "APC");
	CHECK(!apc.spec().has_turret); // retail APC: driver + 7 passengers, no gunner
	CHECK(apc.spec().seat_capacity == 8);
	CHECK(apc.spec().firing_ports == 4);
	CHECK(apc.hp == apc.max_hp && apc.hp == 350);

	// Hull DT (14) & DR (0.55) mitigation
	int hp_before = apc.hp;
	int crew_leak_small = apc.takeHullDamage(10, false); // below DT 14 -> 0 damage
	CHECK(crew_leak_small == 0);
	CHECK(apc.hp == hp_before);
	int crew_leak_med = apc.takeHullDamage(54, false); // (54-14)=40, *(1-0.55)=18 hull dmg
	CHECK(crew_leak_med == 0);
	CHECK(apc.hp < hp_before && apc.hp > hp_before - 54);
	CHECK(!apc.destroyed);

	// Seat boarding & firing ports (seat 0 = driver; no turret, so seats 1.. are firing ports)
	EntityRef driver = makeTestEntityRef(1, 101);
	EntityRef port1 = makeTestEntityRef(2, 102);
	EntityRef port2 = makeTestEntityRef(3, 103);
	EntityRef port3 = makeTestEntityRef(4, 104);
	int seat = -1;
	CHECK(apc.board(driver, seat) && seat == 0);
	CHECK(apc.board(port1, seat) && seat == 1);
	CHECK(apc.board(port2, seat) && seat == 2);
	CHECK(apc.board(port3, seat) && seat == 3);
	CHECK(apc.hasDriver() && !apc.hasGunner());
	CHECK(apc.occupantCount() == 4);
	CHECK(!apc.canFireFromPort(driver));
	CHECK(apc.canFireFromPort(port1));
	CHECK(apc.canFireFromPort(port3));
	CHECK(apc.disembark(port3));
	CHECK(apc.occupantCount() == 3);

	// Retail seat counts; only the Tank has a gunner/turret
	// (driver + Num Passangers, + the gunner on the Tank; veh17: the Buggy / Scout carry 2)
	CHECK(VehicleSpec::forType("Buggy").seat_capacity == 2);
	CHECK(VehicleSpec::forType("Scouter").seat_capacity == 2);
	CHECK(VehicleSpec::forType("Hummer").seat_capacity == 7);
	CHECK(VehicleSpec::forType("NukeAPC").seat_capacity == 3 && !VehicleSpec::forType("NukeAPC").has_turret);
	VehicleInstance tank("Tank", 2, float3(0.0f), 0.0f, 0);
	CHECK(tank.spec().has_turret && tank.spec().seat_capacity == 5);
	CHECK(tank.board(driver, seat) && seat == 0 && tank.board(port1, seat) && seat == 1);
	CHECK(tank.hasGunner());

	// Weighted trunk limits (APC trunk capacity = 500 lbs)
	CHECK_NEAR(apc.trunkCapacity(), 500.0f, 1e-3f);
	CHECK(apc.addTrunkItem("minigun", 2, 100.0f));
	CHECK_NEAR(apc.trunkWeight(), 200.0f, 1e-3f);
	CHECK(apc.addTrunkItem("power_armour", 1, 250.0f));
	CHECK_NEAR(apc.trunkWeight(), 450.0f, 1e-3f);
	CHECK(!apc.addTrunkItem("heavy_crate", 1, 100.0f)); // exceeds 500 lbs
	string removed_id;
	CHECK(apc.removeTrunkItem(0, 1, removed_id) && removed_id == "minigun");
	CHECK_NEAR(apc.trunkWeight(), 350.0f, 1e-3f);

	// Destruction test
	int overkill = apc.takeHullDamage(2000, true);
	CHECK(apc.destroyed && apc.hp == 0 && overkill > 0);

	// 3. WorldFogOfWar: revealAround, sampleVisibility, serialize/deserialize round-trip
	WorldFogOfWar fow;
	fow.reset();
	CHECK_NEAR(fow.sampleVisibility(float2(0.50f, 0.50f)), 0.0f, 1e-5f);
	CHECK_NEAR(fow.exploredFraction(), 0.0f, 1e-5f);

	// Retail 0x6a3e60: the squad's bos.cam cell explored, the 8 around it seen (Scout:
	// 3 x 3 explored, 5 x 5 seen)
	fow.revealAround(float2(0.50f, 0.50f), false);
	float vis_center = fow.sampleVisibility(float2(0.50f, 0.50f));
	float vis_far = fow.sampleVisibility(float2(0.05f, 0.05f));
	CHECK(vis_center > 0.90f);
	CHECK_NEAR(vis_far, 0.0f, 1e-5f);
	CHECK_NEAR(fow.exploredFraction(), (1.0f + 8 * 0.5f) / (65 * 34), 1e-5f);
	CHECK(fow.isExplored(32 + 1, 17 + 1) && !fow.isExplored(32 + 2, 17));
	CHECK(fow.isFullyExplored(32, 17) && !fow.isFullyExplored(32 + 1, 17));
	{
		WorldFogOfWar scout;
		scout.revealAround(float2(0.50f, 0.50f), true);
		CHECK_NEAR(scout.exploredFraction(), (9.0f + 16 * 0.5f) / (65 * 34), 1e-5f);
		CHECK(scout.isFullyExplored(33, 18) && !scout.isFullyExplored(34, 17) &&
			  scout.isExplored(34, 19));
	}

	string encoded = fow.serialize();
	CHECK(!encoded.empty());
	WorldFogOfWar restored;
	restored.reset();
	CHECK(restored.deserialize(encoded));
	CHECK_NEAR(restored.sampleVisibility(float2(0.50f, 0.50f)), vis_center, 0.02f);
	CHECK_NEAR(restored.sampleVisibility(float2(0.05f, 0.05f)), 0.0f, 1e-5f);
	CHECK_NEAR(restored.exploredFraction(), fow.exploredFraction(), 0.02f);

	g_passed++;
	printf("  PASS\n");
}

void testRetailWeaponModes() {
	printf("[TEST] Retail weapon modes: BOS.exe AP-cost table & tables.fods mode parsing...\n");

	// BOS.exe action-cost table (catalogue §2.1 / §3)
	CHECK(retailApCost(ApCostType::punch) == 3);
	CHECK(retailApCost(ApCostType::kick) == 4);
	CHECK(retailApCost(ApCostType::h2h_jab) == 6);
	CHECK(retailApCost(ApCostType::h2h_exp_jab) == 8);
	CHECK(retailApCost(ApCostType::melee_cheap) == 3);
	CHECK(retailApCost(ApCostType::melee) == 4);
	CHECK(retailApCost(ApCostType::melee_exp) == 5);
	CHECK(retailApCost(ApCostType::ranged_single_cheap) == 3);
	CHECK(retailApCost(ApCostType::ranged_single) == 4);
	CHECK(retailApCost(ApCostType::ranged_single_exp) == 6);
	CHECK(retailApCost(ApCostType::ranged_burst) == 5);
	CHECK(retailApCost(ApCostType::ranged_spray) == 6);
	CHECK(retailApCost(ApCostType::throw_cheap) == 3);
	CHECK(retailApCost(ApCostType::throw_exp) == 6);
	CHECK(retailApCost(ApCostType::set_trap) == 4);
	CHECK(retail_reload_ap == 2 && retail_use_item_ap == 1);

	// Beretta M9FS: single (Short 22, AP4, aim) / triple (Short 17, x3, AP5)
	auto modes = parseWeaponModes(
		"single|single|short_range|22|1|ranged_single|1|1|0|straight|smallGuns|1|0;"
		"burst|triple|short_range|17|3|ranged_burst|0|0.9|0|burst|smallGuns|1|0");
	CHECK(modes.size() == 2);
	CHECK(modes[0].mode == AttackMode::single && modes[0].name == "single");
	CHECK(modes[0].range_class == RangeClass::short_range);
	CHECK(fabs(modes[0].max_range - 22.0f) < 1e-4f);
	CHECK(modes[0].can_call_shot && modes[0].ap_type == ApCostType::ranged_single);
	CHECK(modes[1].mode == AttackMode::burst && modes[1].ammo_usage == 3);
	CHECK(!modes[1].can_call_shot && fabs(modes[1].damage_mult - 0.9f) < 1e-4f);
	CHECK(modes[1].spread == SpreadType::burst && modes[1].skill == "smallGuns");

	// Empty fields fall back to defaults
	auto melee = parseWeaponModes("swing|swing|melee||1|melee_cheap|1|1|0|straight|meleeWeapons|1|0");
	CHECK(melee.size() == 1 && melee[0].max_range == 0.0f);
	CHECK(melee[0].ap_type == ApCostType::melee_cheap && retailApCost(melee[0].ap_type) == 3);
	CHECK(parseWeaponModes("").empty());

	g_passed++;
	printf("  PASS\n");
}

void testRetailTimedEffects() {
	printf("[TEST] Retail timed item effects: stage / addiction parsing, save format, derived mods...\n");

	CHECK(fabs(parseRetailDuration("6h") - 6 * 3600.0) < 1e-6);
	CHECK(fabs(parseRetailDuration("10m") - 600.0) < 1e-6);
	CHECK(fabs(parseRetailDuration("1m") - 60.0) < 1e-6);

	// Buffout (catalogue §2 Consumables): 1° STR +2 END +3 AGI +2 (6 h), 2° STR -2 ... (18 h)
	auto stages = parseRetailStages(
		"6h|strength:2 endurance:3 agility:2|;18h|strength:-2 endurance:-1 agility:-2|;");
	CHECK(stages.size() == 3 && stages[0].enabled && stages[1].enabled && !stages[2].enabled);
	CHECK(fabs(stages[0].duration - 21600.0) < 1e-6 && stages[0].attribs.size() == 3);
	CHECK(stages[1].attribs[1].first == "endurance" && stages[1].attribs[1].second == -1);
	// RadAway: status-only stages
	auto radaway = parseRetailStages("2h||radPoints:-35;4h||radPoints:-50;1m||radPoints:-75");
	CHECK(radaway.size() == 3 && radaway[2].status[0].second == -75 && radaway[2].attribs.empty());

	auto add = parseRetailAddiction("25|48h|strength:-2 endurance:-2 agility:-3 buffoutAddiction:1");
	CHECK(add && add->chance == 25 && fabs(add->duration - 48 * 3600.0) < 1e-6);
	CHECK(add->attribs.size() == 4 && add->attribs[3].first == "buffoutAddiction");
	CHECK(!parseRetailAddiction(""));

	// Save format round trip
	vector<TimedEffect> effects(2);
	effects[0].item = "psycho";
	effects[0].stage = 1;
	effects[0].remaining = 1234.5;
	effects[0].overdose = 80;
	effects[0].applied = true;
	effects[0].mods = {{"intelligence", -2}, {"normalResist", -25}};
	effects[1].item = "power_armour";
	effects[1].stage = TimedEffect::equipment_stage;
	auto loaded = deserializeTimedEffects(serializeTimedEffects(effects));
	CHECK(loaded.size() == 2 && loaded[0].item == "psycho" && loaded[0].stage == 1);
	CHECK(fabs(loaded[0].remaining - 1234.5) < 0.05 && loaded[0].overdose == 80 && loaded[0].applied);
	CHECK(loaded[0].mods.size() == 2 && loaded[0].mods[1].second == -25);
	CHECK(loaded[1].stage == TimedEffect::equipment_stage && loaded[1].mods.empty());

	// Derived mods: Psycho DR normal +50, Rad-X radiationResist +50, overdose points
	SoldierRPG rpg;
	auto base = retailDerivedStats(rpg);
	TimedEffect psycho;
	psycho.item = "psycho";
	psycho.applied = true;
	psycho.overdose = 80;
	psycho.mods = {{"normalResist", 50}, {"radiationResist", 50}, {"maxActionPoints", 2}};
	rpg.timed_effects.push_back(psycho);
	auto with = retailDerivedStats(rpg);
	CHECK(with.resist[(int)RetailDamageType::normal] == base.resist[(int)RetailDamageType::normal] + 50);
	CHECK(with.rad_resist == base.rad_resist + 50 && with.max_ap == base.max_ap + 2);
	CHECK(overdosePoints(rpg) == 0 && !isWithdrawing(rpg)); // counter, not per dose

	// Unarmed progression requirements (races.txt punch_table row 5: level 9, unarmed 100, ST 5, AG 7)
	auto req = parseUnarmedReq("9|100|5|7");
	CHECK(req && req->level == 9 && req->unarmed == 100 && req->str == 5 && req->agi == 7);
	CHECK(!parseUnarmedReq(""));

	g_passed++;
	printf("  PASS\n");
}

void testRetailConversionMapping() {
	printf("[TEST] Retail map conversion: actor sprites, armour, items & team alignment...\n");
	using namespace game::retail;

	// Actor sprites (catalogue §5a): armour sprites map to body + equipped armour
	auto metal = mapActorSprite("sprites/characters/MetalMale.spr");
	CHECK(metal && Str(metal->proto_id) == "male" && Str(metal->default_armour) == "metal_armour");
	auto tribal = mapActorSprite("sprites/characters/TribalMaleLarge.spr");
	CHECK(tribal && Str(tribal->proto_id) == "tribal_large" && !tribal->default_armour);
	auto mtt = mapActorSprite("sprites/robots/MTT.spr");
	CHECK(mtt && Str(mtt->proto_id) == "robot_tank");
	auto roach = mapActorSprite("sprites/critters/SDC.spr");
	CHECK(roach && Str(roach->proto_id) == "roach_small");
	CHECK(!mapActorSprite("sprites/misc/barrel.spr"));

	CHECK(hasActorArmour("male", "metal_armour"));
	CHECK(hasActorArmour("raider_large", "raider_armour_mk2"));
	CHECK(!hasActorArmour("dog", "metal_armour"));

	// Items by retail identity (catalogue §2 Top Gap 1); "2" suffix is Mk II
	auto ithaca = mapItem("ithacashotgun", "");
	CHECK(ithaca && Str(ithaca->proto_type) == "weapon" && Str(ithaca->proto_id) == "ithaca_shotgun");
	auto metal2 = mapItem("bosmetal2", "");
	CHECK(metal2 && Str(metal2->proto_id) == "metal_armour_mk2");
	auto wrench = mapItem("monkeywrench", "");
	CHECK(wrench && Str(wrench->proto_id) == "monkey_wrench");
	CHECK(!mapItem("no_such_item", "sprites/nothing.spr"));
	// Loose ammo without a map Count is one retail box; innate robot guns have their own protos
	auto shells = mapItem("ammo12guage", "");
	CHECK(shells && Str(shells->proto_id) == "12ga_shells" && shells->box_count == 20);
	auto robot_laser = mapItem("robotlaser", "");
	CHECK(robot_laser && Str(robot_laser->proto_id) == "robot_laser");
	CHECK(mapActorSprite("sprites/items/Mission Specific/Random Encounters/TreadmillMan.spr"));

	// Team alignment (catalogue §5f.2): squad team 0 falls back to team 1
	TeamTable teams;
	teams.player_team = {0, 0, 2, 3};
	teams.alignment = {{0, 0, 0, 0}, {0, 10, -10, 0}, {0, -10, 10, 5}, {0, 5, 5, 10}};
	CHECK(teams.alignmentToSquad(1) == 10);
	CHECK(teams.alignmentToSquad(2) == -10);
	CHECK(teams.alignmentToSquad(3) == 0); // min of both directions: neutral
	CHECK(!teams.alignmentToSquad(7));

	// Pairwise relations (mission01 teams: BOS 1, Tribals 2, Raiders 3, Sentries 5)
	game::FactionRelations rel;
	vector<vector<int>> m01 = {{0, 0, 0, 0, 0, 0},	{0, 10, 3, -10, 0, 0}, {0, 0, 10, -5, 10, 0},
							   {0, -10, -5, 10, 0, 0}, {0, 0, 10, 0, 10, 0}, {0, 0, 0, 0, 0, 10}};
	CHECK(rel.hostile(2, 5) && rel.hostile(0, 2) && !rel.hostile(2, -3)); // legacy rule
	rel.setTeams({"No Team", "BOS", "Tribals", "Raiders", "Team 4", "Sentries"}, m01, 1);
	int raiders = rel.factionOf(3), tribals = rel.factionOf(2), sentries = rel.factionOf(5);
	CHECK(raiders == 5 && tribals == -4 && sentries == -7 && rel.factionOf(1) == 0);
	CHECK(rel.hostile(raiders, 0) && rel.hostile(0, raiders));
	CHECK(rel.hostile(raiders, tribals) && rel.hostile(tribals, raiders));
	CHECK(!rel.hostile(sentries, raiders) && !rel.hostile(0, tribals) && !rel.hostile(tribals, 0));
	CHECK(!rel.hostile(1, raiders) && rel.hostile(1, 0)); // hostile turrets: squad only
	rel.setAlignment(5, 3, -10);
	CHECK(rel.hostile(sentries, raiders) && rel.findTeam("sentries") == 5 && rel.findTeam("3 Raiders (R)") == 3);
	rel.setAlignment(5, 1, -4);
	CHECK(rel.factionOf(5) == 7);

	g_passed++;
	printf("  PASS\n");
}

void testCombatText() {
	printf("[TEST] Retail combat.txt log formats (4g)...\n");
	using namespace game::combat_text;
	Party att{"Stitch", Sex::male}, tgt{"Farsight", Sex::female}, rat{"Rat", Sex::thing};
	CHECK(amountString(0) == "no points of damage");
	CHECK(amountString(1) == "1 point of damage");
	CHECK(amountString(7) == "7 points of damage");
	// Absolute damage thresholds 20 / 60 (BOS.exe 0x621900, retail_lab FINDINGS R2.24)
	CHECK(hitVariant(2, 40) == 1 && hitVariant(19, 40) == 1 && hitVariant(20, 40) == 2);
	CHECK(hitVariant(59, 40) == 2 && hitVariant(60, 40) == 3 && hitVariant(64, 630) == 3);
	CHECK(hitVariant(13, 30) == 1 && hitVariant(13, 33) == 1); // retail_lab FINDINGS 24
	CHECK(hitLine(att, tgt, 7, 40, "", "") == "Stitch hit Farsight for 7 points of damage.");
	CHECK(hitLine(att, tgt, 7, 40, "head", "") ==
		  "Stitch hit Farsight in the head for 7 points of damage.");
	CHECK(hitLine(att, tgt, 30, 40, "", "") ==
		  "Stitch really hit Farsight hard, inflicting 30 points of damage.");
	CHECK(hitLine(att, tgt, 64, 630, "", "") ==
		  "Stitch smacked the living shit out of Farsight doing 64 points of damage.");
	CHECK(hitLine(att, tgt, 9, 40, "eyes", " knocking<sex1_him>unconscious") ==
		  "Stitch critically hit Farsight in the eyes for 9 points of damage knocking her "
		  "unconscious.");
	CHECK(substitute("<attacker> hit<sex1_himself>for <amount_string>.", rat, nullptr, 1) ==
		  "Rat hit itself for 1 point of damage.");
	CHECK(retailLocation(0) == 1 && retailLocation(1) == 2 && retailLocation(2) == 3 &&
		  retailLocation(5) == 6);
	CHECK(passesMessageFlow(MsgClass::system, 0) && !passesMessageFlow(MsgClass::combat, 1) &&
		  passesMessageFlow(MsgClass::combat, 2) && !passesMessageFlow(MsgClass::info, 2));
	CHECK(deathLine(rat, "Humanoid", DeathId::normal).find("Rat") != string::npos);
}

void testRetailKeys() {
	printf("[TEST] Retail keys.cfg hotkey table (4a)...\n");
	auto parsed = retail_keys::parse("// c\n<alt>X = {quit}\n<ctrl>F7 = {setGroup1}\n"
									 "lbracket = {useHand1} // x\nbogus = {nope}\n");
	CHECK(parsed.size() == 3);
	CHECK(parsed[0].alt && !parsed[0].ctrl && parsed[0].key == 'x' && parsed[0].function == "quit");
	CHECK(parsed[1].ctrl && parsed[1].key == InputKey::f7);
	CHECK(parsed[2].key == '[');

	using retail_keys::match;
	auto is = [](const char *got, const char *want) { return got && string(got) == want; };
	CHECK(is(match('1', false, false, false), "sneak"));
	CHECK(is(match('8', false, false, false), "repair"));
	CHECK(is(match(InputKey::f1, false, false, false), "select1"));
	CHECK(is(match(InputKey::f6, false, false, true), "modSelect6"));
	CHECK(is(match(InputKey::f12, false, false, false), "selectAll"));
	CHECK(is(match(InputKey::f9, false, true, false), "setGroup3"));
	CHECK(is(match(InputKey::f11, false, false, false), "recallGroup5"));
	CHECK(is(match('S', true, false, false), "quickSave"));
	CHECK(is(match('l', false, true, false), "load"));
	CHECK(is(match('s', false, false, false), "skilldex"));
	CHECK(is(match(InputKey::backspace, false, false, false), "characterEndTurn/stop"));
	CHECK(is(match(' ', false, true, false), "squadEndTurn"));
	CHECK(is(match(' ', false, false, false), "cycleMembers"));
	CHECK(is(match('w', false, false, false), "stop"));
	CHECK(is(match('t', false, false, false), "toggleTargettedShot"));
	CHECK(is(match('y', false, false, false), "cycleWeaponModes"));
	CHECK(is(match('u', false, false, false), "swapHands"));
	CHECK(is(match(',', false, false, false), "sentryOff"));
	CHECK(is(match('>', false, false, false), "sentryScout"));
	CHECK(is(match('/', false, false, false), "sentryOn"));
	CHECK(is(match('-', false, false, false), "rotateLeft"));
	CHECK(is(match('=', false, false, false), "rotateRight"));
	CHECK(is(match(']', false, false, false), "useHand2"));
	CHECK(is(match(InputKey::insert, false, false, false), "pause"));
	CHECK(is(match(InputKey::kp_enter, false, false, false), "toggleMinimap"));
	CHECK(is(match(InputKey::enter, false, false, false), "shout/toggleTurnBased"));
	CHECK(is(match(InputKey::enter, false, false, true), "teamChat"));
	CHECK(match('x', false, false, false) == nullptr);
	CHECK(match('s', false, true, true) == nullptr);
	CHECK(retail_keys::keyLabel("quickLoad") == "Alt+L");
	CHECK(retail_keys::keyLabel("setGroup5") == "Ctrl+F11");
	CHECK(retail_keys::bindings().size() == 76);

	g_passed++;
	printf("  PASS\n");
}

void testRetailCampaignGraph() {
	printf("[TEST] Retail campaign tables: mission keys, exits, forces, recruits, quartermaster...\n");
	using namespace game::retail;

	// Retail generic_mission keys -> maps (mission08 is the optional Springfield, key _00)
	CHECK(mapForKey("mission_name_00") == "mission08.xml");
	CHECK(mapForKey("MISSION_NAME_08") == "mission09.xml");
	CHECK(mapForKey("mission_name_12") == "mission15.xml");
	CHECK(mapForKey("mission_name_19") == "mission24.xml");
	CHECK(mapForKey("mission_name_20") == "mission25.xml");
	CHECK(mapForKey("mission_name_B03") == "bunker03.xml");
	CHECK(mapForKey("bunker02") == "bunker02.xml");
	CHECK(mapForKey("mission_name_99").empty());

	// Exit routing per mission_to_cd acts; Cheyenne Mtn -> Vault 0 -> mission26 -> ending
	CHECK(exitDestination("mission03.xml") == "bunker01.xml");
	CHECK(exitDestination("mission04.xml") == "bunker02.xml");
	CHECK(exitDestination("mission08.xml") == "bunker02.xml");
	CHECK(exitDestination("mission12.xml") == "bunker03.xml");
	CHECK(exitDestination("mission19.xml") == "bunker04.xml");
	CHECK(exitDestination("mission23.xml") == "bunker05.xml");
	CHECK(exitDestination("mission24.xml") == "mission25.xml");
	CHECK(exitDestination("mission25.xml") == "mission26.xml");
	CHECK(exitDestination("mission26.xml") == "VICTORY");
	CHECK(exitDestination("bunker01.xml").empty());
	CHECK(startsUnlocked("mission01.xml") && !startsUnlocked("mission02.xml"));

	// campaign.txt: 109 random forces, 42 Y landscapes, 66 bos.cam recruits
	CHECK(g_force_count == 109);
	CHECK(g_landscape_count == 42);
	CHECK(g_recruit_count == 66);

	const Force *raiders = findForce("RaiderFight03_Hard");
	CHECK(raiders != nullptr);
	if(raiders) {
		for(int seed = 0; seed < 50; seed++) {
			auto units = rollForceUnits(*raiders, seed * 7919);
			CHECK((int)units.size() >= raiders->min_units && (int)units.size() <= raiders->max_units);
		}
		std::map<string, int> off = {{raiders->name, 0}};
		CHECK(!forceEnabled(*raiders, off));
	}

	// Stitch: Initiate, tags Small Guns / First Aid / Doctor
	const Recruit *stitch = findRecruit("Stitch");
	CHECK(stitch && stitch->tags[0] == 0 && stitch->tags[1] == 6 && stitch->tags[2] == 7);
	CHECK(recruitsForTags({"mission00"}).size() < recruitsForTags({"mission00", "mission01"}).size());

	// BunkerRoster is the retail pool: rank from the .ent, gated by pool tags
	CHECK(game::BunkerRoster::allRecruits().size() == 66);
	const auto *mother = game::BunkerRoster::findRecruit("Mother");
	CHECK(mother && mother->race == "deathclaw" && mother->pool_tag == "mission07" &&
		  mother->min_rank_idx == game::retail::rankIndex("Junior Knight"));
	CHECK(!game::BunkerRoster::findRecruit("Gunnison"));
	auto initial = game::BunkerRoster::availableRecruits({"mission00"}, 1);
	CHECK(initial.size() == 5); // Robin, Jax, Stitch, Farsight, Torn

	// Quartermaster: later tags remove stock with -1000
	auto has = [](const vector<pair<string, int>> &stock, const char *item) {
		for(auto &e : stock)
			if(e.first == item)
				return true;
		return false;
	};
	auto qm4 = quartermasterStock({"mission01", "mission02", "mission03", "mission04"});
	auto qm5 = quartermasterStock({"mission01", "mission02", "mission03", "mission04", "mission05"});
	CHECK(!qm4.empty() && !has(qm5, "sapGlove"));

	g_passed++;
	printf("  PASS\n");
}

void testRetailMedia() {
	printf("[TEST] Retail media: movie paths, mission music sets, speech nodes, VO lookup...\n");
	using namespace retail_media;
	CHECK(normalizeMovieName("movie\\ss01.bik") == "ss01.bik");
	CHECK(normalizeMovieName("movie/nuked_brahmin.bik") == "nuked_brahmin.bik");
	CHECK(normalizeMovieName("LOCALE\\MISSIONS\\TUTORIAL2\\tut2a.bik") ==
		  "missions/tutorial2/tut2a.bik");
	CHECK(normalizeMovieName("intro") == "intro.bik");
	auto playlist = splitMoviePlaylist("movie\\end_movie.bik;movie\\end_A.bik");
	CHECK(playlist.size() == 2 && playlist[0] == "end_movie.bik" && playlist[1] == "end_a.bik");
	CHECK(movieTitleKey("ss01.bik") == "movie_name_ss01");
	CHECK(battleEndStinger("data/music/battle/MX_BA_RAI.mp3") == "MX_BA_RAI_END");
	CHECK(battleEndStinger("MX_BA_RAI_END").empty());

	namespace fs = std::filesystem;
	fs::path tmp = fs::temp_directory_path() / "freeft_retail_media_test";
	std::error_code ec;
	fs::remove_all(tmp, ec);
	fs::create_directories(tmp / "movies/missions/tutorial2", ec);
	fs::create_directories(tmp / "music/locale/missions/mission02", ec);
	for(const char *f : {"movies/SS01.bik", "movies/missions/tutorial2/tut2a.bik",
						 "music/locale/missions/mission02/M02_Cypher_B00_W.mp3",
						 "music/locale/missions/mission02/M02_Cypher_B00_Wclean.mp3",
						 "music/locale/missions/mission02/M02_Charon_A00_W.mp3"})
		if(FILE *fp = fopen((tmp / f).string().c_str(), "wb"))
			fclose(fp);
	string root = tmp.string() + "/";
	resetCaches();
	CHECK(findMovieFile(root, "movie\\ss01.bik").ends_with("SS01.bik"));
	CHECK(findMovieFile(root, "LOCALE\\MISSIONS\\TUTORIAL2\\tut2a.bik").ends_with("tut2a.bik"));
	CHECK(findMovieFile(root, "movie\\nope.bik").empty());
	CHECK(findVoiceFile(root, "M02_Cypher_B00_W", false).ends_with("M02_Cypher_B00_W.mp3"));
	CHECK(findVoiceFile(root, "m02_cypher_b00_w", true).ends_with("M02_Cypher_B00_Wclean.mp3"));
	CHECK(findVoiceFile(root, "M02_Charon_A00_W", true).ends_with("M02_Charon_A00_W.mp3"));
	CHECK(findVoiceFile(root, "M02_Nobody", false).empty());

	// data/mission_media.xml (extracted from the retail .mis headers)
	auto m01 = missionMusicSet(root, "mission01.xml");
	CHECK(m01 && m01->base == "MX_ENV_DES" && m01->extra.size() == 3);
	if(m01) {
		auto tracks = musicSetTracks(*m01);
		CHECK(tracks.size() == 6 && tracks[0] == "MX_ENV_DES1.mp3" &&
			  tracks[1] == "MX_ENV_DES_SS1.mp3" && tracks[2] == "MX_ENV_DES2.mp3" &&
			  tracks[5] == "MX_ENV_DES_SP1.mp3");
	}
	auto b04 = missionMusicSet(root, "maps/bunker04.xml");
	CHECK(b04 && b04->base == "MX_ENV_DES");
	auto m04 = missionMusicSet(root, "Mission04.xml");
	CHECK(m04 && m04->base == "MX_ENV_URB");
	auto m25 = missionMusicSet(root, "mission25.xml");
	CHECK(m25 && m25->base == "MX_ENV_CAL" && m25->extra.size() == 1);
	CHECK(!missionMusicSet(root, "mission09.xml"));
	const SpeechNode *node = findSpeechNode(root, "mission02.xml", "nCypher_MainDialogue");
	CHECK(node && node->talk && node->lines.size() == 1 &&
		  node->lines[0].first == "M02_Cypher_C00_W" && node->lines[0].second == "evPC_TalkToCypher");
	const SpeechNode *ditty = findSpeechNode(root, "mission02.xml", "ncharon_ditty");
	CHECK(ditty && !ditty->talk && ditty->lines.size() == 4);
	resetCaches();
	fs::remove_all(tmp, ec);

	g_passed++;
	printf("  PASS\n");
}

}

void testRetailCombatRules() {
	printf("[TEST] Retail AP table, hit chance, sentry thresholds, stimpak...\n");

	// BOS.exe ActionTypes table (VA 0x8A8A30): 40 records
	CHECK(retailActionTypeCount() == 40);
	CHECK(retailActionCost("Ranged Single", -1) == 4);
	CHECK(retailActionCost("Ranged Single Cheap", -1) == 3);
	CHECK(retailActionCost("Ranged Single Expensive", -1) == 6);
	CHECK(retailActionCost("Ranged Burst", -1) == 5);
	CHECK(retailActionCost("Ranged Spray", -1) == 6);
	CHECK(retailActionCost("Throw", -1) == 3);
	CHECK(retailActionCost("Throw Expensive", -1) == 6);
	CHECK(retailActionCost("H2H (Punch)", -1) == 3);
	CHECK(retailActionCost("H2H (Kick)", -1) == 4);
	CHECK(retailActionCost("H2H Expensive (Jab)", -1) == 8);
	CHECK(retailActionCost("Melee Cheap", -1) == 3);
	CHECK(retailActionCost("Melee", -1) == 4);
	CHECK(retailActionCost("Melee Expensive", -1) == 5);
	CHECK(retailActionCost("Set Trap", -1) == 4);
	CHECK(retailActionCost("ranged single cheap", -1) == 3); // case-insensitive
	CHECK(retailActionCost("no such action", 7) == 7);
	CHECK(retailActionCost("", 7) == 7);
	CHECK(ap_cost::reload() == 2 && ap_cost::stance() == 2 && ap_cost::targeted() == 1);
	CHECK(ap_cost::useItem() == 1 && ap_cost::pickup() == 1 && ap_cost::drop() == 1);
	CHECK(ap_cost::moveItem() == 1 && ap_cost::activate() == 2 && ap_cost::equip() == 2);
	CHECK(ap_cost::firstAid() == 10 && ap_cost::doctor() == 15 && ap_cost::repair() == 15);
	CHECK(ap_cost::traps() == 4 && ap_cost::sneak() == 2 && ap_cost::lockpick() == 2);
	CHECK(findRetailActionType("firstAid")->flag == 2);
	CHECK(findRetailActionType("Ranged Burst")->category == 5);

	// Aimed-shot penalties (BOS.exe body table 0x8A8DAC)
	CHECK(retailAimPenalty(0) == 0);
	CHECK(retailAimPenalty(1) == 20);
	CHECK(retailAimPenalty(2) == 30);
	CHECK(retailAimPenalty(3) == 15);
	CHECK(retailAimPenalty(4) == 10);
	CHECK(retailAimPenalty(5) == 15);

	// Hit chance: base = skill, minus AC and aim penalty, capped at 95
	HitChanceParams p;
	p.skill = 80;
	p.perception = 5;
	p.distance = 6.0f * world_units_per_retail_tile; // no close bonus, no range penalty at PE5
	CHECK(retailRangeModifier(p.distance, 5, RetailRangeClass::short_range) == 0.0f);
	CHECK(retailHitChance(p) == 80);
	p.target_ac = 15;
	CHECK(retailHitChance(p) == 65);
	p.aim_zone = 2;
	CHECK(retailHitChance(p) == 35);
	p.aim_zone = 0;
	p.target_ac = 0;
	p.skill = 200;
	CHECK(retailHitChance(p) == max_hit_chance);
	p.skill = 5;
	p.target_ac = 50;
	CHECK(retailHitChance(p) == 0);
	// Melee ignores range
	p.skill = 60;
	p.target_ac = 0;
	p.distance = 20.0f * world_units_per_retail_tile;
	p.is_ranged = false;
	p.perception = 1;
	CHECK(retailHitChance(p) == 60);
	p.is_ranged = true;

	// Sentry thresholds (Manual p.18)
	CHECK(sentryThresholdPercent(0) == 95);
	CHECK(sentryThresholdPercent(1) == 66);
	CHECK(sentryThresholdPercent(2) == 33);
	CHECK(sentryThresholdPercent(3) == 1);

	// Stimpak 5..20 (stimPack.ent)
	CHECK(retailStimpakHeal(0.0f) == 5);
	CHECK(retailStimpakHeal(0.9999f) == 20);
	for(int i = 0; i < 100; i++) {
		int v = retailStimpakHeal(float(i) / 100.0f);
		CHECK(v >= 5 && v <= 20);
	}
	CHECK(retail_friendly_fire_scale == 0.25f);

	// aitable.txt natures / demeanour weights
	CHECK(aiNatureFromName("Coward") == AINature::coward);
	CHECK(aiNatureFromName("aggressor") == AINature::aggressor);
	CHECK(aiNatureFromName("nonsense") == AINature::def);
	CHECK(aiStartingWeight(AIDemeanour::attack) == 4);
	CHECK(aiNatureWeight(AINature::aggressor, AIDemeanour::attack) == 8);
	CHECK(aiEventWeight(AIEvent::override_flee, AIDemeanour::move_flee) == 20);
	g_passed++;
	printf("  PASS\n");
}

void testMpServerOptions() {
	printf("[TEST] MP server options, map table, ServerConfig retail defaults...\n");
	using namespace game;
	// Retail bos.cfg defaults
	MpServerOptions def;
	CHECK(def.line_of_sight == 0 && def.time_of_day == 0 && def.num_games == 1);
	CHECK(!def.allow_xp && !def.custom_chars && !def.respawning && !def.team_observer);
	CHECK(def.squad_select_time == 120 && def.friendly_fire == 25 && def.num_teams == 2);
	CHECK(def.turn_time_limit == 0 && def.ap_regen == 100 && def.allow_team_changes);

	CHECK(string(mpModeForGameType(1)) == "skirmish");
	CHECK(string(mpModeForGameType(2)) == "assault");
	CHECK(string(mpModeForGameType(3)) == "ctf");
	CHECK(string(mpModeForGameType(4)) == "scavenger");
	CHECK(mpGameTypeForMode("deathmatch") == 1 && mpGameTypeForMode("ctf") == 3);
	CHECK(string(mpPointsLimitLabel(3)) == "Caps" && string(mpPointsLimitLabel(1)) == "Frags");

	// XML round trip, legacy bool friendly fire, clamping
	MpServerOptions opt;
	opt.line_of_sight = 1;
	opt.time_of_day = 4;
	opt.num_games = 3;
	opt.allow_xp = true;
	opt.respawning = true;
	opt.respawn_delay = 15;
	opt.turn_time_limit = 30;
	opt.friendly_fire = 75;
	opt.num_teams = 8;
	opt.team_observer = true;
	XmlDocument doc;
	XmlNode node = doc.addChild("server");
	opt.save(node);
	MpServerOptions loaded;
	loaded.load(doc.child("server"));
	CHECK(loaded.line_of_sight == 1 && loaded.time_of_day == 4 && loaded.num_games == 3);
	CHECK(loaded.allow_xp && loaded.respawning && loaded.respawn_delay == 15);
	CHECK(loaded.turn_time_limit == 30 && loaded.friendly_fire == 75 && loaded.num_teams == 8);
	CHECK(loaded.team_observer);
	CHECK(loaded.lightingHour() == 0); // Night: midnight (BOS.exe 0x48edf0)

	XmlDocument legacy;
	XmlNode lnode = legacy.addChild("server");
	lnode.addAttrib("friendly_fire", "true");
	lnode.addAttrib("num_teams", 12);
	MpServerOptions lopt;
	lopt.load(legacy.child("server"));
	CHECK(lopt.friendly_fire == 25 && lopt.num_teams == mp_max_teams);

	// Network round trip
	auto saver = memorySaver();
	opt.save(saver);
	auto loader = memoryLoader(saver.data());
	MpServerOptions net_opt;
	net_opt.load(loader);
	CHECK(net_opt.num_teams == 8 && net_opt.turn_time_limit == 30 && net_opt.team_observer);

	// Map table from data/mp_maps.xml (tools/extract_mp_maps.py)
	CHECK(mpMapInfos().size() == 12);
	if(const auto *lv = findMpMap("Assault/Lost Vault.xml")) {
		CHECK(lv->type == 2 && lv->max_players == 16 && lv->teams.size() == 2);
		CHECK(lv->teams[0] == "team_defenders");
	} else {
		CHECK(false && "Lost Vault missing");
	}
	const auto *junk = findMpMap("data/maps/Skirmish/junkyard.xml");
	CHECK(junk && junk->type == 1 && junk->teams.size() == 8);
	CHECK(findMpMap("mission02.mod") == nullptr);

	// ServerConfig retail defaults and game type from the map header
	net::ServerConfig cfg;
	CHECK(cfg.m_squad_size == 6 && cfg.m_point_budget == 10000 && cfg.m_score_limit == 3);
	CHECK(cfg.m_time_limit == 900.0f && cfg.m_game_mode_name == "auto");
	cfg.m_map_name = "Assault/Lost Vault.xml";
	CHECK(cfg.resolvedGameMode() == "assault");
	cfg.m_map_name = "mission02.mod";
	CHECK(cfg.resolvedGameMode() == "deathmatch");
	cfg.m_game_mode_name = "ctf";
	CHECK(cfg.resolvedGameMode() == "ctf");

	XmlDocument sdoc;
	XmlNode snode = sdoc.addChild("server");
	snode.addAttrib("map_name", "CTF/Motor Sports.xml");
	snode.addAttrib("time_limit", 0);
	snode.addAttrib("respawning", true);
	net::ServerConfig parsed(sdoc.child("server"));
	CHECK(parsed.resolvedGameMode() == "ctf" && parsed.m_time_limit == 0.0f);
	CHECK(parsed.m_options.respawning);

	// Soldier sheets travel to the server intact (and clamped)
	CustomSoldierDef soldier;
	soldier.name = "Farsight";
	soldier.special[0] = 8; // ST
	soldier.special[2] = 6; // EN
	soldier.skills[3] = 150;
	soldier.perks = {"sharpshooter", "toughness"};
	soldier.traits = {"gifted"};
	soldier.weapon_id = "sniper_rifle";
	auto ssave = memorySaver();
	saveSoldier(ssave, soldier);
	auto sload = memoryLoader(ssave.data());
	CustomSoldierDef got;
	loadSoldier(sload, got);
	CHECK(got.name == "Farsight" && got.special[0] == 8 && got.special[2] == 6);
	CHECK(got.skills[3] == 150 && got.perks.size() == 2 && got.perks[1] == "toughness");
	CHECK(got.traits.size() == 1 && got.weapon_id == "sniper_rifle");
	CHECK(soldierMaxHitPoints(got) == 15 + 8 + 12);
	CustomSoldierDef cheat;
	cheat.special[0] = 99;
	cheat.skills[0] = 999;
	auto csave = memorySaver();
	saveSoldier(csave, cheat);
	auto cload = memoryLoader(csave.data());
	loadSoldier(cload, got);
	CHECK(got.special[0] == CustomSoldierDef::kMaxSpecial && got.skills[0] == CustomSoldierDef::kMaxSkill);

	// Retail premade pool (39 .chr) and MP store (214 items)
	const auto &pool = mpPremadePool();
	CHECK(pool.size() == 39);
	CHECK(mpStoreItems().size() == 214);
	int over_budget = 0, max_cost = 0;
	for(const auto &premade : pool) {
		int cost = evaluatePointBuyCost(premade);
		max_cost = max(max_cost, cost);
		over_budget += cost > mp_default_game_points;
	}
	printf("  premade pool: max cost %d, %d over %d\n", max_cost, over_budget,
		   mp_default_game_points);
	const CustomSoldierDef *hm04 = nullptr;
	for(const auto &premade : pool)
		if(premade.name == "mp_hm04")
			hm04 = &premade;
	// ui26: retail base ST 6 / PE 8 + Gifted (+1 each, 0x6080c0) = current 7 / 9 (0x6088d0)
	CHECK(hm04 && hm04->special[0] == 7 && hm04->special[1] == 9 && hm04->hp_bonus == 24);
	CHECK(hm04->weapon_id == "sniper_rifle" && hm04->armour_id == "metal");
	CHECK(!hm04->perks.empty() && hm04->perks[0] == "awareness");
	CustomSoldierDef renamed = *hm04;
	renamed.name = "Farsight";
	renamed.hp_bonus = 0;
	renamed.weapon_id = "pistol_9mm";
	CHECK(findPremade(renamed) == hm04);
	renamed.special[0]++;
	CHECK(findPremade(renamed) == nullptr);
	CHECK(soldierMaxHitPoints(*hm04) == 15 + 7 + 14 + 24); // current ST / EN (Gifted)
	g_passed++;
	printf("  PASS\n");
}

void testCombat3Rules() {
	printf("[TEST] Combat3: cell melee ammo usage, legacy faction hostility, MP sheet damage...\n");
	// Cattle prod overload uses 10 charges (retail Mode[1] Ammo Usage)
	auto modes = parseWeaponModes("thrust|swing|melee||1|melee_cheap|1|1|0|straight|meleeWeapons|1|0;"
								  "swing|overload|melee||10|melee_exp|1|0.33|0|straight|meleeWeapons|1|0");
	CHECK(modes.size() == 2 && modes[0].ammo_usage == 1 && modes[1].ammo_usage == 10);
	CHECK(fabs(modes[1].damage_mult - 0.33f) < 0.001f);
	// Legacy maps: the squad is hostile to every AI team id 2+t, not just 1 and 2
	game::FactionRelations rel;
	CHECK(rel.hostile(0, 2) && rel.hostile(0, 7) && rel.hostile(0, 1) && !rel.hostile(0, -1));
	CHECK(game::isAiFaction(7) && game::isAiFaction(-4) && !game::isAiFaction(0) &&
		  !game::isAiFaction(-1));

	g_passed++;
	printf("  PASS\n");
}

// Message Flow classification of FreeFT's own status toasts (ui2)
void testStatusMessageFlow() {
	using namespace game::combat_text;
	printf("Testing Message Flow status classification...\n");
	CHECK(classifyStatusMessage("MISSION FAILED: Rex died") == MsgClass::system);
	CHECK(classifyStatusMessage("New Objective: Find the generator") == MsgClass::system);
	CHECK(classifyStatusMessage("Promoted to Brotherhood Knight") == MsgClass::system);
	CHECK(classifyStatusMessage("Enemy turn in progress!") == MsgClass::combat);
	CHECK(classifyStatusMessage("Not enough AP!") == MsgClass::combat);
	CHECK(classifyStatusMessage("Out of ammo! Press R to reload.") == MsgClass::combat);
	CHECK(classifyStatusMessage("Lockpick succeeded: door unlocked!") == MsgClass::status);
	CHECK(classifyStatusMessage("Used RadAway (-50 RAD)") == MsgClass::status);
	CHECK(classifyStatusMessage("Selected 3 of 4 squad members") == MsgClass::info);
	CHECK(classifyStatusMessage("Door is not locked.") == MsgClass::info);
	CHECK(classifyStatusMessage("No grenades in inventory!") == MsgClass::info);
	// Very Little: system only; Few: + status; Default: + combat; All: + info
	CHECK(!passesMessageFlow(MsgClass::status, 0) && passesMessageFlow(MsgClass::status, 1) &&
		  !passesMessageFlow(MsgClass::combat, 1) && !passesMessageFlow(MsgClass::info, 2) &&
		  passesMessageFlow(MsgClass::info, 3));
	g_passed++;
	printf("  PASS\n");
}

static void testMpStoreTeamsAndKits() {
	printf("[TEST] MP store categories, retail kits on the wire, per-map team names...\n");
	// Store folders = retail "multiplayer items.txt" groups
	CHECK(mpItemCategory("entities/weapons/Rifles/ak47Rifle.ent") == "Rifles");
	CHECK(mpItemCategory("entities/items/Ammo/ammo762mm.ent") == "Ammo");
	CHECK(mpItemCategory("bogus.ent") == "");
	auto cats = mpStoreCategories();
	std::map<string, int> per_cat;
	for(const auto &item : mpStoreItems())
		per_cat[mpItemCategory(item)]++;
	CHECK(per_cat["Ammo"] == 30 && per_cat["Armor"] == 13 && per_cat["Pistols"] == 17 &&
		  per_cat["Rifles"] == 18 && per_cat["Rocket"] == 1);
	CHECK(cats.size() == per_cat.size());

	// Premade kits come from the retail .chr inventories
	const CustomSoldierDef *hm04 = nullptr;
	for(const auto &premade : mpPremadePool())
		if(premade.name == "mp_hm04")
			hm04 = &premade;
	CHECK(hm04 && !hm04->items.empty());
	if(hm04) {
		CHECK(mpInvalidItem(*hm04).empty()); // its own kit is always allowed
		CustomSoldierDef bought = *hm04;
		bought.items.push_back("entities/weapons/Rifles/ak47Rifle.ent"); // a store item
		CHECK(mpInvalidItem(bought).empty());
		bought.items.push_back("entities/weapons/Special/notInStore.ent");
		CHECK(mpInvalidItem(bought) == "entities/weapons/Special/notInStore.ent");

		auto saver = memorySaver();
		saveSoldier(saver, bought);
		auto loader = memoryLoader(saver.data());
		CustomSoldierDef got;
		loadSoldier(loader, got);
		CHECK(got.items == bought.items && got.xp == bought.xp);
	}
	// Retail MP creator per race (retail_lab FINDINGS §15): pools, limits, character value
	CustomSoldierDef human;
	CHECK(mpSpecialError(human).empty() && evaluatePointBuyCost(human) >= 100);
	{ // ui27: the check works on the base SPECIAL (soldierSetBaseSpecial)
		int b[7] = {10, 10, 5, 5, 5, 5, 5}; // 45 > 40 points
		soldierSetBaseSpecial(human, b);
		CHECK(!mpSpecialError(human).empty());
	}
	CustomSoldierDef claw;
	claw.race = "deathclaw";
	soldierSetBaseSpecial(claw, mpRaceRules("deathclaw").start);
	CHECK(mpSpecialError(claw).empty() && mpRaceRules("deathclaw").pool == 40);
	CHECK(creatorSpecialPool("deathclaw") == 40 && creatorSpecialPool("ghoul") == 42);
	claw.base_special[5] = 14; // AG up to 16, but only 5 free points: 9 -> 14
	soldierSetBaseSpecial(claw, claw.base_special);
	CHECK(mpSpecialError(claw).empty());
	claw.base_special[0] = 9;
	soldierSetBaseSpecial(claw, claw.base_special);
	CHECK(!mpSpecialError(claw).empty());
	CHECK(mpRaceRules("robot").value == 2000 && mpRaceRules("dog").value == 25 &&
		  mpRaceRules("ghoul").pool == 42 && mpRaceRules("robot").min[6] == 5 &&
		  mpRaceRules("robot").max[6] == 5);
	CHECK(splitItemList("a.ent;b.ent;;c.ent") == vector<string>({"a.ent", "b.ent", "c.ent"}));

	// Team names from the <mph> headers (generic_mission.txt for team_defenders/attackers)
	CHECK(mpTeamName("Assault/Downtown.xml", 0) == "Defenders");
	CHECK(mpTeamName("Assault/Downtown.xml", 1) == "Attackers");
	CHECK(mpTeamName("Skirmish/Junkyard", 7) == "Team 8");
	CHECK(mpTeamName("CTF/Motor Sports.xml", 3) == "Team4");
	CHECK(mpMapTeamCount("Skirmish/Junkyard.xml") == 8 && mpMapTeamCount("CTF/Motor Sports") == 4);
	CHECK(mpTeamName("mission02.mod", 0) == "Red" && mpTeamName("mission02.mod", 2) == "Team 3");

	// net.bandwidth (shipped bos.cfg: 4 = High) survives the option stream
	MpServerOptions opts;
	CHECK(opts.bandwidth == 4);
	opts.bandwidth = 2;
	auto osave = memorySaver();
	opts.save(osave);
	MpServerOptions oload;
	auto oloader = memoryLoader(osave.data());
	oload.load(oloader);
	CHECK(oload.bandwidth == 2);
	g_passed++;
	printf("  PASS\n");
}

static void testRetailBattleMusic() {
	printf("[TEST] Retail battle music by foe race (BOS.exe weight table)...\n");
	using namespace retail_media;
	CHECK(retailRaceIndex("raider_huge") == 6 && retailRaceIndex("robot_behemoth") == 25);
	CHECK(retailRaceIndex("male:metal_armour") == 0 && retailRaceIndex("male") == 2);
	vector<string> none;
	CHECK(retailBattleTrack("mission03.xml", none) == "MX_BA_GEN");
	CHECK(retailBattleTrack("mission26.xml", none) == "MX_BA_FIN");
	vector<string> mutants = {"mutant", "mutant", "raider_male"};
	CHECK(retailBattleTrack("mission10.xml", mutants) == "MX_BA_MUT");
	vector<string> robots = {"robot_behemoth", "mutant", "mutant"};
	CHECK(retailBattleTrack("mission20.xml", robots) == "MX_BA_ROB"); // 5.0 vs 3.6
	vector<string> reavers = {"reaver_male", "ghoul"};
	CHECK(retailBattleTrack("mission15.xml", reavers) == "MX_BA_REA");
	// Retail bug U8 fixed: the argmax loop started at track 1, so raiders alone gave GEN; now
	// the raiders' family (track 0) plays
	vector<string> raiders = {"raider_male", "raider_huge"};
	CHECK(retailBattleTrack("mission02.xml", raiders) == "MX_BA_RAI");
	vector<string> raider_tie = {"raider_male", "male"}; // 1.1 RAI vs 1.0 TRI
	CHECK(retailBattleTrack("mission02.xml", raider_tie) == "MX_BA_RAI");

	g_passed++;
	printf("  PASS\n");
}

void testRetailTrapsOverdoseBooks() {
	printf("[TEST] Retail skill roll, traps, overdose and books (BOS.exe)...\n");
	// Skill roll (0x60fd60 / 0x60fdf0)
	auto r = retailSkillRoll(50, 0, 30, 5);
	CHECK(r.success && r.margin == 20 && !r.critical);
	CHECK(retailSkillRoll(50, 0, 30, 2).critical);
	r = retailSkillRoll(20, 0, 50, 4);
	CHECK(!r.success && r.margin == -30 && r.critical);
	CHECK(!retailSkillRoll(20, 0, 50, 5).critical);
	CHECK(retailSkillRoll(20, 0, 50, 8, true).critical && !retailSkillRoll(20, 0, 50, 9, true).critical);
	CHECK(!retailSkillRoll(120, 0, 99, 50).success); // 95 % cap above a roll of 95

	// Setting a trap (0x5cf330): Skill Roll = margin of Traps - Difficulty
	auto set = retailSetTrap(60, 25, false, false, 10, 50);
	CHECK(set.skill_roll == 25 && !set.set_off);
	CHECK(retailSetTrap(60, 25, true, false, 10, 50).skill_roll == 100);
	CHECK(retailSetTrap(20, 25, false, false, 60, 2).set_off);
	CHECK(!retailSetTrap(20, 25, false, true, 60, 2).set_off); // Crazy Bomber

	// Disarming (0x5d0750)
	RetailDisarmParams p;
	p.traps_skill = 60;
	p.difficulty = 25;
	p.skill_roll = 25;
	int diff = 0;
	CHECK(retailDisarmTrap(p, 1, 50, &diff) == RetailDisarmOutcome::boggled && diff == 50);
	p.traps_skill = 100;
	p.skill_roll = 0;
	CHECK(retailDisarmTrap(p, 50, 50) == RetailDisarmOutcome::disarmed);
	CHECK(retailDisarmTrap(p, 100, 50) == RetailDisarmOutcome::failed);
	p.same_team = true;
	CHECK(retailDisarmTrap(p, 100, 50) == RetailDisarmOutcome::disarmed);
	p.same_team = false;
	p.traps_skill = 80;
	CHECK(retailDisarmTrap(p, 100, 2) == RetailDisarmOutcome::set_off);
	p.crazy_bomber = true;
	CHECK(retailDisarmTrap(p, 100, 2) == RetailDisarmOutcome::failed);
	CHECK(retailSkillXP(5) == 15 && retailSkillXP(50) == 50 && retailSkillXP(400) == 150);

	// Books (0x5c08a2)
	CHECK(retailBookGain(40, false) == 15 && retailBookGain(70, false) == 10);
	CHECK(retailBookGain(70, true) == 15 && retailBookGain(91, true) == 4);
	CHECK(retailBookGain(100, false) == 0 && retailBookGain(150, true) == 0);

	// Overdose (0x57c1d0 / 0x57c400 / 0x57d440): EN 5 -> overdosed above 125, death above 200
	struct Host : RetailEffectHost {
		int hp = 50, knocked = 0, killed = 0;
		void adjustHP(int d) override { hp += d; }
		float random() override { return 0.5f; }
		int hitPoints() const override { return hp; }
		void knockDown() override { knocked++; }
		void kill() override { killed++; }
	} host;
	SoldierRPG rpg;
	rpg.end = 5;
	CHECK(overdoseThreshold(5) == 125 && overdoseDeathThreshold(5) == 200);
	CHECK(!addOverdose(rpg, 100, host) && overdosePoints(rpg) == 100 && host.knocked == 0);
	CHECK(addOverdose(rpg, 30, host) && host.knocked == 1 && host.killed == 0);
	// first tick at 30 game s: 5 s of mission time per tick, pushed by the 2nd dose
	advanceTimedEffects(rpg, 2.0 * overdose_tick + 0.1, host);
	CHECK(overdosePoints(rpg) == 129 && host.hp == 49);
	advanceTimedEffects(rpg, 3600.0, host); // decays to 0 at 1 point / tick
	CHECK(overdosePoints(rpg) == 0 && rpg.timed_effects.empty());
	CHECK(host.hp == 46); // 1 damage per tick only while above 125 (129 .. 126)
	addOverdose(rpg, 210, host);
	CHECK(host.killed == 1);

	g_passed++;
	printf("  PASS\n");
}

static void testRetailTeamActions() {
	printf("[TEST] Retail team names, player teams, trigger team-op state...\n");
	FactionRelations rel;
	vector<vector<int>> m = {{10, 0, 0}, {0, 10, -5}, {0, -5, 10}};
	rel.setTeams({"No Team", "1 BOS (B)", "Raiders (R)"}, m, 1);
	rel.setPlayerTeams({0, 1, 2, 2, 1});
	CHECK(rel.findTeam("1 BOS (B)") == 1);
	CHECK(rel.findTeam("bos") == 1);		// retail triggers: "BOS" -> "1 BOS (B)"
	CHECK(rel.findTeam("2 Raiders") == 2);	// "<index> <name>"
	CHECK(rel.findTeam("Team 2") == 2);
	CHECK(rel.findTeam("Raiders") == 2);
	CHECK(!rel.findTeam("Ghouls"));
	CHECK(rel.teamOfPlayer(1) == 1 && rel.teamOfPlayer(3) == 2 && !rel.teamOfPlayer(7));
	CHECK(rel.factionOf(2) == 2 + 2 && rel.factionOf(1) == 0);
	rel.setAlignment(2, 1, 10);
	rel.setAlignment(1, 2, 10);
	CHECK(rel.factionOf(2) == 0);

	XmlDocument doc;
	auto node = doc.addChild("entity_map");
	rel.save(node);
	FactionRelations loaded;
	loaded.load(node);
	CHECK(loaded.isValid() && loaded.teamCount() == 3 && loaded.teamOfPlayer(4) == 1 &&
		  loaded.factionOf(2) == 0);

	// Team actions are kept in the trigger state (re-applied on load)
	TriggerVM vm;
	vm.deserializeState("M:0,0;TO:Set Team Alignment Matrix,Raiders (R),1 BOS (B),-5;"
						"TO:Change Team,player_3,1 BOS (B),0");
	string state = vm.serializeState();
	CHECK(state.find("TO:Set Team Alignment Matrix,Raiders (R),1 BOS (B),-5") != string::npos);
	CHECK(state.find("TO:Change Team,player_3,1 BOS (B),0") != string::npos);
	g_passed++;
	printf("  PASS\n");
}

static void testStandaloneTutorials() {
	printf("[TEST] Standalone tutorials, retail world map positions...\n");
	for(const char *map : {"tut1.xml", "tut2a.xml", "tut2b.xml", "tut2c.xml"}) {
		CHECK(SinglePlayerMode::isTutorialMap(map));
		CHECK(SinglePlayerMode::nextCampaignMap(map).empty());
	}
	CHECK(!SinglePlayerMode::isTutorialMap("mission01.xml"));

	// Retail world map positions (bos.cam Loc x / Loc y) for every core location and bunker
	const auto *m01 = retail::findLocationByMap("mission01.xml");
	CHECK(m01 && m01->loc_x == 4326 && m01->loc_y == 868);
	int placed = 0;
	for(int i = 0; i < retail::g_location_count; i++) {
		const auto &loc = retail::g_locations[i];
		if(loc.kind != retail::LocationKind::core)
			continue;
		CHECK(loc.loc_x > 0 && loc.loc_x < retail::world_map_width);
		CHECK(loc.loc_y > 0 && loc.loc_y < retail::world_map_height);
		placed++;
	}
	CHECK(placed == 27);

	g_passed++;
	printf("  PASS\n");
}

// Pip-Boy briefing map data (data/mission_minimaps.xml) parsing (ui2)
void testMissionMinimaps() {
	printf("Testing Pip-Boy briefing map data...\n");
	auto maps = game::parseMissionMinimaps(
		"<mission_minimaps><mission name=\"Mission01\" width=\"510\" height=\"260\">"
		"<marker key=\"M01_MiniMap_03\" x=\"221\" y=\"152\" size=\"1\" kind=\"0\" "
		"step=\"2\"/><marker key=\"M01_MiniMap_12\" x=\"214\" y=\"231\" size=\"7\" "
		"kind=\"2\" step=\"0\"/></mission></mission_minimaps>");
	CHECK(maps.size() == 1 && maps[0].mission == "mission01" && maps[0].image_size == int2(510, 260));
	CHECK(maps.size() == 1 && maps[0].markers.size() == 2);
	if(maps.size() == 1 && maps[0].markers.size() == 2) {
		auto &a = maps[0].markers[0], &b = maps[0].markers[1];
		CHECK(a.number() == 3 && a.pos == int2(221, 152) && a.size == 1 && a.step == 2);
		CHECK(b.number() == 12 && b.size == 2 && b.kind == game::MinimapMarker::squad);
	}
	// The committed data covers the retail campaign missions
	if(auto *m02 = game::findMissionMinimap("mission02.mod", "data/"))
		CHECK(m02->markers.size() == 12);
	g_passed++;
	printf("  PASS\n");
}

// retail_lab FINDINGS §16 (SPECIAL words) and the hover health label (misc.txt healthStatus*)
static void testRetailUiLabels() {
	printf("[TEST] Retail SPECIAL rating words and health labels...\n");
	CHECK(game::retailStatRatingWord(1) == "V. Bad" && game::retailStatRatingWord(4) == "Fair");
	CHECK(game::retailStatRatingWord(7) == "V. Good" && game::retailStatRatingWord(9) == "Excellent");
	CHECK(game::retailStatRatingWord(10) == "Heroic" && game::retailStatRatingWord(13) == "Heroic");
	// 10/37 HP is "Almost Dead" in retail
	CHECK(game::healthStatusFromHP(10.0f / 37.0f) == game::HealthStatus::near_death);
	CHECK(string(game::describe(game::HealthStatus::near_death)) == "Almost Dead");
	CHECK(string(game::describe(game::HealthStatus::seriously_wounded)) == "Severely Wounded");
	CHECK(game::healthStatusFromHP(1.0f) == game::HealthStatus::unhurt &&
		  game::healthStatusFromHP(0.8f) == game::HealthStatus::wounded &&
		  game::healthStatusFromHP(0.0f) == game::HealthStatus::dead);

	g_passed++;
	printf("  PASS\n");
}

// Retail Breakable damage (BOS.exe 0x591d33): Threshold, then Resist %; damage categories
void testRetailBreakables() {
	printf("Testing retail breakable damage rules...\n");
	using game::Breakable;
	// mis06_generator: DT normal 5, DR normal 75 %
	CHECK(Breakable::applyArmour(25.0f, 5, 75) == 5);
	CHECK(Breakable::applyArmour(4.0f, 5, 75) == 0);
	CHECK(Breakable::applyArmour(30.0f, 0, 0) == 30);
	// Siren: DR 100 % in every category -> indestructible by damage (only Kill Entity)
	CHECK(Breakable::applyArmour(500.0f, 0, 100) == 0);
	CHECK(Breakable::retailDamageCategory(game::DamageType::bullet) == Breakable::dmg_normal);
	CHECK(Breakable::retailDamageCategory(game::DamageType::laser) == Breakable::dmg_energy);
	CHECK(Breakable::retailDamageCategory(game::DamageType::plasma) == Breakable::dmg_energy);
	CHECK(Breakable::retailDamageCategory(game::DamageType::explosive) == Breakable::dmg_explode);
	CHECK(Breakable::retailDamageCategory(game::DamageType::electric) ==
		  Breakable::dmg_electrical);
	CHECK(Breakable::retailDamageCategory(game::DamageType::fire) == Breakable::dmg_fire);
	// Trap detection range (BOS.exe 0x5ce341): PE + min(0, Traps - Difficulty - Skill Roll) / 5
	CHECK(game::retailTrapDetectRange(5, 0, 25, 0) == 0);
	CHECK(game::retailTrapDetectRange(6, 0, 25, 0) == 1);
	CHECK(game::retailTrapDetectRange(5, 50, 25, 0) == 5);
	CHECK(game::retailTrapDetectRange(8, 40, 25, 30) == 5); // margin -15 -> -3
	CHECK(game::retailTrapDetectRange(8, 40, 25, 19) == 8); // margin -4 -> 0 (truncation)
	g_passed++;
	printf("  PASS\n");
}

static void testRetailMeasuredHitChance() {
	printf("Retail measured hit chance (retail_lab FINDINGS 4-9)...\n");
	using namespace game;
	// Mick: Small Guns 77, PE5, MP5 (Short); target Farsight AC 22
	auto hit = [](float tiles, int skill = 77, int pe = 5, int ac = 22) {
		HitChanceParams p;
		p.skill = skill;
		p.perception = pe;
		p.target_ac = ac;
		p.distance = tiles * world_units_per_retail_tile;
		return retailHitChance(p);
	};
	CHECK(hit(1) == 82);
	CHECK(hit(2) == 74);
	CHECK(hit(3) == 67);
	CHECK(hit(4) == 59);
	CHECK(hit(5) == 55 && hit(6) == 55 && hit(7) == 55);
	CHECK(hit(8) == 51);
	CHECK(hit(9) == 45);
	CHECK(hit(10) == 39);
	CHECK(hit(11) == 33);
	CHECK(hit(12) == 27);
	// diagonal points (Euclidean distance)
	CHECK(hit(1.41f) == 79 && hit(2.12f) == 73 && hit(2.83f) == 68);
	CHECK(hit(3.54f) == 63 && hit(4.24f) == 57 && hit(4.95f) == 55);
	// skill and AC are 1:1
	CHECK(hit(2, 57) == 54 && hit(6, 57) == 35);
	CHECK(hit(2, 77, 5, 25) == 71 && hit(6, 77, 5, 25) == 52);
	// PE 8 and PE 2
	CHECK(hit(2, 77, 8) == 74 && hit(6, 77, 8) == 55 && hit(10, 77, 8) == 55);
	CHECK(hit(2, 77, 2) == 74 && hit(6, 77, 2) == 39);
	// cap 95
	CHECK(hit(2, 117) == 95 && hit(1, 137) == 95);
	// Stance (FINDINGS 5): shooter crouch +5 / prone +15, target crouch -2 / prone -4
	CHECK(retailShooterStanceBonus(0) == 0 && retailShooterStanceBonus(1) == 5 &&
		  retailShooterStanceBonus(2) == 15);
	CHECK(retailTargetStancePenalty(0) == 0 && retailTargetStancePenalty(1) == 2 &&
		  retailTargetStancePenalty(2) == 4);
	HitChanceParams p;
	p.skill = 77;
	p.target_ac = 22;
	p.distance = 10.0f * world_units_per_retail_tile;
	p.stance_bonus = retailShooterStanceBonus(2);
	CHECK(retailHitChance(p) == 54);
	p.stance_bonus = 0;
	p.target_stance_penalty = retailTargetStancePenalty(2);
	CHECK(retailHitChance(p) == 35);
	p.target_stance_penalty = 0;
	// Aimed shots at d=10 (FINDINGS 6): torso 39, head 19, eyes 9, arms/groin 24, legs 29
	int aimed[6] = {39, 19, 9, 24, 29, 24};
	for(int z = 0; z < 6; z++) {
		p.aim_zone = z;
		CHECK(retailHitChance(p) == aimed[z]);
	}
	// Targeted single costs +1 AP; single 4, burst 5 (FINDINGS 6/7)
	CHECK(ap_cost::targeted() == 1);
	CHECK(retailActionCost("Ranged Single", 0) == 4 && retailActionCost("Ranged Burst", 0) == 5);
	// Stimpak (FINDINGS 18): 5..20, use from hand 2 AP
	CHECK(retailStimpakHeal(0.0f) == 5 && retailStimpakHeal(0.99999f) == 20);
	CHECK(ap_cost::useConsumable() == 2 && ap_cost::equip() == 2);
	// Movement AP (FINDINGS 10): walk 3 tiles = 2 AP, 1.25 tiles = 0.833; crouched 3 = 3.529
	CHECK(std::abs(3.0f * retailMoveAPPerTile(0) - 2.0f) < 0.001f);
	CHECK(std::abs(1.25f * retailMoveAPPerTile(0) - 0.8333f) < 0.001f);
	CHECK(std::abs(3.0f * retailMoveAPPerTile(1) - 3.5294f) < 0.001f);
	CHECK(std::abs(2.25f * retailMoveAPPerTile(1) - 2.6471f) < 0.001f);
	// Stance AP (FINDINGS 11): 2 per step, prone -> stand 4
	CHECK(retailStanceChangeAP(0, 1) == 2 && retailStanceChangeAP(1, 2) == 2);
	CHECK(retailStanceChangeAP(2, 0) == 4 && retailStanceChangeAP(0, 0) == 0);
	g_passed++; printf("  PASS\n"); }

// campaign4: retail kill XP (Actor::GetXPValue 0x57d940) and skill XP clamp
void testRetailKillXP() {
	printf("testRetailKillXP\n");
	CHECK(SinglePlayerMode::retailKillXP(10, 0) == 10); // level 1
	CHECK(SinglePlayerMode::retailKillXP(0, 0) == 1);	 // XP Reward floored at 1
	int l5 = retail::xpForLevel(5);
	CHECK(SinglePlayerMode::retailKillXP(10, l5) == 20); // level 5: x2
	CHECK(SinglePlayerMode::retailKillXP(16, retail::xpForLevel(2)) == 19); // 16 * 2^0.25
	CHECK(retailSkillXP(3) == 15 && retailSkillXP(40) == 40 && retailSkillXP(900) == 150);
	g_passed++; printf("  PASS\n"); }

// retail_lab FINDINGS round 2 (combat5): range classes, prone / grid-path AP, health labels,
// books, drug clock, overdose, difficulty, ammo variants
static void testCombat5RetailRound2() {
	printf("[TEST] Retail measured round 2 (range classes, AP, books, drugs, difficulty)...\n");
	using namespace game;
	auto hit = [](float tiles, RetailRangeClass rc, int pe = 5) {
		HitChanceParams p;
		p.skill = 77;
		p.perception = pe;
		p.target_ac = 22;
		p.range_class = rc;
		p.distance = tiles * world_units_per_retail_tile;
		return retailHitChance(p);
	};
	// R2.4b hunting rifle (Long): no close bonus, free range (16 PE + 4) / 6 tiles, floor 0
	auto L = RetailRangeClass::long_range, S = RetailRangeClass::scoped;
	for(float d : {1.0f, 2.0f, 6.0f, 8.0f, 10.0f, 12.0f, 14.0f})
		CHECK(hit(d, L) == 55);
	CHECK(hit(16, L) == 43 && hit(18, L) == 31 && hit(20, L) == 19 && hit(22, L) == 7);
	CHECK(hit(26, L) == 0);
	CHECK(hit(20, L, 8) == 55 && hit(26, L, 8) == 31);
	CHECK(hit(6, L, 2) == 55 && hit(8, L, 2) == 43 && hit(10, L, 2) == 31);
	// Sniper rifle (Scoped)
	for(float d : {1.0f, 3.0f, 6.0f, 10.0f, 16.0f})
		CHECK(hit(d, S) == 55);
	CHECK(hit(22, S) == 27 && hit(26, S) == 3 && hit(30, S) == 0);
	CHECK(hit(30, S, 8) == 39 && hit(10, S, 2) == 39 && hit(12, S, 2) == 27);
	CHECK(retailCloseBonus(world_units_per_retail_tile, L) == 0.0f &&
		  retailCloseBonus(world_units_per_retail_tile, RetailRangeClass::short_range) > 26.0f);

	// R2.10 prone crawl 20/13 per tile, along the grid path
	CHECK(std::abs(2.5f * retailMoveAPPerTile(2) - 3.846f) < 0.001f);
	CHECK(std::abs(retailGridPathLength(1.75f, -1.5f) - 2.371f) < 0.001f);
	CHECK(std::abs(retailGridPathLength(1.75f, 1.5f) * retailMoveAPPerTile(2) - 3.648f) < 0.002f);
	CHECK(retailGridPathLength(3.0f, 0.0f) == 3.0f);
	// R2.11 door 2 AP, pick-up 1 AP
	CHECK(ap_cost::activate() == 2 && ap_cost::pickup() == 1);

	// R2.24b health labels: Unhurt only at full, Wounded 3hp >= 2max, Severely 3hp >= max
	using HS = HealthStatus;
	auto both = [](int hp, int mx, HS want) {
		return healthStatusFromHP(hp, mx) == want && healthStatusFromHP(float(hp) / float(mx)) == want;
	};
	CHECK(both(30, 30, HS::unhurt) && both(29, 30, HS::wounded) && both(20, 30, HS::wounded));
	CHECK(both(19, 30, HS::seriously_wounded) && both(10, 30, HS::seriously_wounded));
	CHECK(both(9, 30, HS::near_death) && both(1, 30, HS::near_death));
	CHECK(both(38, 38, HS::unhurt) && both(37, 38, HS::wounded) && both(26, 38, HS::wounded));
	CHECK(both(25, 38, HS::seriously_wounded) && both(13, 38, HS::seriously_wounded));
	CHECK(both(12, 38, HS::near_death) && both(10, 37, HS::near_death));
	CHECK(both(299, 300, HS::wounded) && healthStatusFromHP(0, 30) == HS::dead);

	// R2.19 books: gain = min(15, (100 - bought) / 3) on bought points, IN-independent
	int bought[] = {0, 15, 23, 33, 43, 53, 58, 63, 68, 73, 78, 83, 90, 97, 98, 103, 143};
	int gains[] = {15, 15, 15, 15, 15, 15, 14, 12, 10, 9, 7, 5, 3, 1, 0, 0, 0};
	for(int n = 0; n < arraySize(bought); n++)
		CHECK(retailBookGain(bought[n], false) == gains[n]);
	CHECK(retailBookGain(80, false) == 6 && retailBookGain(95, false) == 1);
	CHECK(retailBookGain(0, true) == 22); // Comprehension x1.5 (BOS.exe 0x5c09f1)
	SoldierRPG rpg;
	rpg.tag_skills = {0};
	retailInitSkills(rpg);
	CHECK(retailBoughtSkillPoints(rpg, 0) == 0 && retailBoughtSkillPoints(rpg, 12) == 0);
	rpg.skills[0] += 20; // tagged Small Guns, +20 bought (57% -> 77% on the sheet)
	CHECK(retailBoughtSkillPoints(rpg, 0) == 20);
	CHECK(retailBookGain(retailBoughtSkillPoints(rpg, 0), false) == 15);

	// R2.21 drug clock: buffout 6 h ends 7 200 000 ms of mission time after use
	CHECK(std::abs(parseRetailDuration("6h") / retail_game_seconds_per_mission_second - 7200.0) <
		  1e-6);
	CHECK(std::abs(parseRetailDuration("18h") / retail_game_seconds_per_mission_second -
				   21600.0) < 1e-6);
	CHECK(std::abs(overdose_tick / retail_game_seconds_per_mission_second - 5.0) < 1e-9);

	// R2.20 overdose brackets: first dose n with n * points > 15 * EN + 50, EN = current EN
	// clamped to racial max + 2 (human 12)
	auto firstOD = [](int points, int en, int en_per_dose) {
		for(int n = 1; n < 20; n++) {
			int cur = std::min(12, en + en_per_dose * (n - 1));
			if(n * points > overdoseThreshold(cur))
				return n;
		}
		return 0;
	};
	CHECK(firstOD(35, 1, 0) == 2 && firstOD(35, 4, 0) == 4 && firstOD(35, 7, 0) == 5);
	CHECK(firstOD(35, 16, 0) == 7);						   // mentats
	CHECK(firstOD(80, 7, 0) == 2 && firstOD(80, 10, 0) == 3); // psycho
	CHECK(firstOD(50, 7, 3) == 5);						   // buffout raises EN itself
	// The overdosed state wastes the dose and does not kill below 20 * (EN + 5)
	struct Host : RetailEffectHost {
		int knocked = 0, killed = 0;
		void adjustHP(int) override {}
		float random() override { return 0.5f; }
		void knockDown() override { knocked++; }
		void kill() override { killed++; }
	} host;
	SoldierRPG od;
	od.end = 7;
	CHECK(!addOverdose(od, 80, host) && !isOverdosed(od));
	CHECK(addOverdose(od, 80, host) && isOverdosed(od) && host.knocked == 1 && host.killed == 0);
	CHECK(retail_overdose_knockout_seconds > 18.0f && retail_overdose_knockout_seconds < 20.0f);

	// R2.26 difficulty (BOS.exe 0x61B990): squad <-> AI only
	CHECK(retailDifficultyFactor(3, true, false, true, false) == 1.0f);	// squad on squad
	CHECK(retailDifficultyFactor(3, false, true, false, true) == 1.0f);	// AI on AI
	CHECK(retailDifficultyFactor(3, false, true, true, false) == 2.0f);	// AI hits squad
	CHECK(retailDifficultyFactor(3, true, false, false, true) == 0.5f);	// squad hits AI
	CHECK(retailDifficultyFactor(1, true, false, false, true) == 1.0f);
	auto hitMod = [](int diff, bool player_attacks) {
		return retailDifficultyHitModifier(player_attacks ?
			retailDifficultyFactor(diff, true, false, false, true) :
			retailDifficultyFactor(diff, false, true, true, false));
	};
	CHECK(hitMod(0, true) == 17 && hitMod(0, false) == -12);
	CHECK(hitMod(1, true) == 0 && hitMod(1, false) == 0);
	CHECK(hitMod(2, true) == -9 && hitMod(2, false) == 11);
	CHECK(hitMod(3, true) == -20 && hitMod(3, false) == 40);
	// Measured damage per firing interval vs hostiles (Easy x1.7, Hard x0.6, Insane x0.33) is
	// 1/m times the change in hit chance from a 74% shot
	auto dealt = [&](int diff) {
		float f = retailDifficultyFactor(diff, true, false, false, true);
		return f * float(std::min(95, 74 + hitMod(diff, true))) / 74.0f;
	};
	CHECK(std::abs(dealt(0) - 1.7f) < 0.1f && std::abs(dealt(2) - 0.6f) < 0.1f &&
		  std::abs(dealt(3) - 0.33f) < 0.05f);
	// Damage taken by the squad per hit: Easy x0.6, Hard x1.1-1.2, Insane x1.8 (n = 5..18)
	CHECK(retailDifficultyMult(0) < 0.75f && retailDifficultyMult(2) > 1.05f &&
		  retailDifficultyMult(3) > 1.7f);
	HitChanceParams hp;
	hp.skill = 77;
	hp.target_ac = 22;
	hp.distance = 6.0f * world_units_per_retail_tile;
	hp.difficulty_modifier = hitMod(3, true);
	CHECK(retailHitChance(hp) == 35);

	// R2.25 ammo variants (tables.fods 9mm: Ball 0.9 / 1.2, AP 0.75 / 0.5, JHP 1.6 / 1.2)
	float raw = 15.0f; // MP5 10-20
	float ball = retailArmourDamage(raw * 0.9f, 0, 0, 1.2f);
	float ap = retailArmourDamage(raw * 0.75f, 0, 0, 0.5f);
	float jhp = retailArmourDamage(raw * 1.6f, 0, 0, 1.2f);
	CHECK(std::abs(jhp / ball - 1.7f) < 0.1f && std::abs(ap / ball - 0.84f) < 0.02f);
	float ball_a = retailArmourDamage(raw * 0.9f, 2, 0.25f, 1.2f) / ball;
	float ap_a = retailArmourDamage(raw * 0.75f, 2, 0.25f, 0.5f) / ap;
	float jhp_a = retailArmourDamage(raw * 1.6f, 2, 0.25f, 1.2f) / jhp;
	CHECK(ap_a > jhp_a && jhp_a > ball_a); // measured kept share 71% / 59% / 51%
	CHECK(std::abs(ap_a - 0.71f) < 0.1f && std::abs(jhp_a - 0.59f) < 0.06f &&
		  std::abs(ball_a - 0.51f) < 0.08f);

	g_passed++;
	printf("  PASS\n");
}


// Retail campaign prefabs (entities/Special/prefab/prefab1..5.ent) and the values retail's
// select-character screen shows for Mick (campaign_duel/retail/02_select_char.png)
static void testRetailPrefabs() {
	printf("Test: retail prefab characters\n");
	auto prefabs = game::retailPrefabs();
	CHECK(prefabs.size() == 5);
	const char *names[5] = {"Mick", "Snake", "Peter", "Betty", "Wilma"};
	const int hp[5] = {37, 30, 33, 29, 35}; // .ent Current Attributes hitPoints
	for(int i = 0; i < 5; i++) {
		CHECK(string(prefabs[i].name) == names[i] && prefabs[i].age == 19);
		int sum = 0;
		for(int v : prefabs[i].special)
			sum += v;
		CHECK(sum == 40);
		auto rpg = game::retailPrefabSoldier(prefabs[i]);
		CHECK(game::retailDerivedStats(rpg).max_hp == hp[i]);
	}
	auto mick = game::retailPrefabSoldier(prefabs[0]);
	auto d = game::retailDerivedStats(mick);
	CHECK(d.armor_class == 8 && d.max_ap == 9 && d.melee_damage == 3);
	CHECK(mick.skills[(int)game::SkillId::small_guns] == 57);
	CHECK(mick.skills[(int)game::SkillId::melee] == 72);
	CHECK(mick.skills[(int)game::SkillId::throwing] == 52);
	CHECK(prefabs[3].female && prefabs[4].female && !prefabs[0].female);
	g_passed++; printf("  PASS\n"); }

// Retail message gate (catalogue §4 messages): FreeFT toasts become retail locale strings or go
static void testRetailMessageGate() {
	printf("[TEST] Retail message gate...\n");
	using retail_messages::toRetail;
	std::map<string, string> mission = {{"M01_OBJ1", "Kill the raider leader Tiny."}};
	// FreeFT-only messages are dropped
	CHECK(toRetail("Enemy turn in progress!", mission, "Mick").empty());
	CHECK(toRetail("Warning: Friendly VIP casualty!", mission, "Mick").empty());
	CHECK(toRetail("Objective neutralized (+150 XP)!", mission, "Mick").empty());
	CHECK(toRetail("Camera Zoom: 125%", mission, "Mick").empty());
	// mission text passes
	CHECK(toRetail("Kill the raider leader Tiny.", mission, "Mick") == "Kill the raider leader Tiny.");
	CHECK(toRetail("New Objective: Kill the raider leader Tiny.", mission, "Mick") != "");
	if(locale::loadedCount() > 0) {
		CHECK(toRetail("Not enough AP to reload (2 AP)", mission, "Mick") == "Not enough action points.");
		CHECK(toRetail("Magazine is already full.", mission, "Mick") == "The weapon is already full.");
		CHECK(toRetail("Disarmed the Frag Mine.", mission, "Mick") == "Mick disarmed the Frag Mine.");
		CHECK(toRetail("Lockpick succeeded: door unlocked!", mission, "Mick") == "Mick unlocked the door.");
		CHECK(toRetail("Mick has been detected.", mission, "Farsight") == "Mick has been detected.");
		CHECK(toRetail("+150 XP (Objective)", mission, "Mick") == "Gained 150 experience points.");
	}
	g_passed++; printf("  PASS\n"); }

// Retail barter / gamble rules (BOS.exe 0x553b40 / 0x5544f0 / 0x455e70)
static void testRetailBarterRules() {
	printf("[TEST] Retail barter and gamble rules...\n");
	using namespace game;
	// retail_lab r3_barter3: Mick (Barter 12, Rep 100) takes Lockpicks (ValueBase 500) from
	// quartermaster Octavius (Barter 147): $618
	RetailBarterSide mick, octavius;
	mick.barter = 12;
	octavius.barter = 147;
	octavius.quarter_master = true;
	CHECK(retailBuyPrice(mick, octavius, 100, 500, 1, false) == 618);
	CHECK(retailBuyPrice(mick, octavius, 100, 1, 250, true) == 250); // scrip: face value
	// ... and pays $182 for an MP5 (ValueBase 1200; retail_lab ROUND 3)
	CHECK(retailSellPrice(mick, octavius, 100, 1200, 1, 0, false, false) == 182);
	// Selling never pays more than 90% of the buy price, nor the trader's own view
	int sell = retailSellPrice(mick, octavius, 100, 500, 1, 0, false, false);
	CHECK(sell > 0 && sell <= int(0.9f * 618));
	// Bulk: the 4th+ item of a kind is worth less to a plain trader (N = 3)
	RetailBarterSide trader;
	trader.barter = 12;
	int one = retailSellPrice(mick, trader, 0, 100, 1, 0, false, false);
	int fourth = retailSellPrice(mick, trader, 0, 100, 1, 3, false, false);
	CHECK(fourth < one);
	CHECK(std::abs(retailBarterFactor(300, false) - 2.0f) < 1e-4f);
	CHECK(std::abs(retailBarterFactor(-300, true) - 0.4f) < 1e-4f);
	// Gamble: an even stake is taken; staking > 90% of the pot is refused with line 0
	mick.charisma = 5;
	auto g = retailGamble(mick, trader, 0, 100, 100, 0);
	CHECK(!g.refused && g.won);
	g = retailGamble(mick, trader, 0, 950, 50, 0);
	CHECK(g.refused && g.refusal_line == 0);
	// GambleHate makes him refuse; the line follows the hate (hate 30, pct 50: margin -15)
	g = retailGamble(mick, trader, 30, 100, 100, 0);
	CHECK(g.refused && g.refusal_line == 4);
	mick.charisma = 8;
	g = retailGamble(mick, trader, 0, 200, 100, 99); // loses a stake > 100: hate - 2
	CHECK(!g.won && g.new_gamble_hate == -2);
	g_passed++; printf("  PASS\n"); }

// Retail segment recolouring (BOS.exe 0x708e70 palette transform, CharCreate colour tables)
static void testRetailSpriteColors() {
	printf("Retail sprite colours...\n");
	using namespace game;
	auto near = [](Color c, int r, int g, int b) {
		return std::abs(c.r - r) <= 1 && std::abs(c.g - g) <= 1 && std::abs(c.b - b) <= 1;
	};
	CHECK(retailHairColors().size() == 9);
	CHECK(retailSkinColors().size() == 8);
	CHECK(retailOtherColors().size() == 16);
	const SegmentColor &hair0 = retailHairColors()[0]; // (255, 240, 20), desat 50 %, amount 75 %
	CHECK(std::abs(hair0.amount - 0.75f) < 1e-6f && std::abs(hair0.desat - 0.5f) < 1e-6f);
	CHECK(std::abs(hair0.rgb.y - 240.0f / 255.0f) < 1e-6f);
	CHECK(retailOtherColors()[1].amount == 1.0f); // orange (255, 135, 0, 50, 100)

	// Identity (amount 0) keeps the palette byte-exact
	CHECK(SegmentColor().apply(Color(200, 100, 50, 7)) == Color(200, 100, 50, 7));
	Color grey = hair0.apply(Color(128, 128, 128, 255));
	CHECK(near(grey, 128, 122, 39) && grey.a == 255);
	CHECK(near(hair0.apply(Color(200, 100, 50)), 169, 101, 17));
	// White at 100 / 100 fully desaturates (luma .212671 / .71516 / .072169)
	CHECK(near(SegmentColor(float3(1, 1, 1), 1.0f, 1.0f).apply(Color(200, 100, 50)), 117, 117, 117));
	CHECK(near(SegmentColor(float3(0, 0, 0), 1.0f, 1.0f).apply(Color(10, 20, 30)), 0, 0, 0));

	// CharCreate: HAIR -> hair segment, SKIN -> skin, OTHER -> team; base untouched
	SpriteColors cc = retailCreationColors(0, 0, 0);
	CHECK(cc[SpriteSegment::base].isIdentity() && !cc.isIdentity());
	CHECK(cc[SpriteSegment::hair] == retailHairColors()[0]);
	CHECK(cc[SpriteSegment::skin] == retailSkinColors()[0]);
	CHECK(cc[SpriteSegment::team] == retailOtherColors()[0]);
	CHECK(retailCreationColors(99, -1, 3)[SpriteSegment::team] == retailOtherColors()[3]);
	CHECK(retailCreationColors(99, -1, 3)[SpriteSegment::hair] == retailHairColors()[0]);

	// Save / load and text round trips
	{
		auto saver = memorySaver();
		cc.save(saver);
		auto data = saver.data();
		auto loader = memoryLoader(data);
		SpriteColors back;
		back.load(loader);
		CHECK(back == cc);
		CHECK(SpriteColors::fromString(cc.toString()) == cc);
		CHECK(SpriteColors().toString().empty() && SpriteColors::fromString("").isIdentity());
	}

	// Sprite::recolor transforms each layer's palette with its own segment colour
	Sprite::MultiPalette pal;
	for(int l = 0; l < Sprite::layer_count; l++) {
		pal.offset[l] = l * 2;
		pal.colors.push_back(Color(200, 100, 50));
		pal.colors.push_back(Color(128, 128, 128));
	}
	SpriteColors only_hair;
	only_hair[SpriteSegment::hair] = hair0;
	auto out = Sprite::recolor(pal, only_hair);
	CHECK(out.colors[0] == pal.colors[0] && out.colors[2] == pal.colors[2] && out.colors[6] == pal.colors[6]);
	CHECK(near(out.colors[4], 169, 101, 17) && near(out.colors[5], 128, 122, 39));

	// Prefabs keep their .ent colours (prefab1 Mick: Team green 0.0588 / 0.588 / 0)
	auto mick = retailPrefabColors(retailPrefabs()[0]);
	CHECK(std::abs(mick[SpriteSegment::team].rgb.y - 0.588235319f) < 1e-6f);
	CHECK(mick[SpriteSegment::base].isIdentity());
	CHECK(retailPrefabSoldier(retailPrefabs()[2]).colors == retailPrefabColors(retailPrefabs()[2]));
	g_passed++; printf("  PASS\n"); }

// Retail .ent sprite colours for recruits and MP soldiers (polish)
static void testRetailEntColors() {
	printf("Retail .ent sprite colours (recruits, MP soldiers)...\n");
	using namespace game;
	// recruits/hm01.ent (Robin): Skin (1, .784, .471, amount .743, desat .5), Hair, no Team
	const RetailRecruit *robin = BunkerRoster::findRecruit("Robin");
	CHECK(robin != nullptr);
	if(robin) {
		auto cols = SpriteColors::fromString(robin->colors);
		CHECK(cols[SpriteSegment::base].isIdentity() && cols[SpriteSegment::team].isIdentity());
		CHECK(std::abs(cols[SpriteSegment::skin].amount - 0.742857158f) < 1e-6f);
		CHECK(std::abs(cols[SpriteSegment::skin].rgb.y - 0.784313798f) < 1e-6f);
		CHECK(std::abs(cols[SpriteSegment::hair].rgb.x - 0.323076904f) < 1e-6f);
	}
	int with_colors = 0;
	for(auto &r : BunkerRoster::allRecruits())
		with_colors += r.colors.empty() ? 0 : 1;
	CHECK(with_colors > 50);

	// MP soldier: picks override the premade's .ent colours per segment, -1 keeps them
	CustomSoldierDef def;
	CHECK(soldierColors(def).isIdentity());
	def.colors = "skin 1 0.5 0.25 0.75 0.5; team 0 0 1 1 0";
	def.color_picks[0] = 2;
	auto c = soldierColors(def);
	CHECK(c[SpriteSegment::hair] == retailHairColors()[2]);
	CHECK(c[SpriteSegment::skin] == SegmentColor(float3(1, 0.5f, 0.25f), 0.75f, 0.5f));
	CHECK(c[SpriteSegment::team] == SegmentColor(float3(0, 0, 1), 1.0f, 0.0f));
	def.color_picks[2] = 15;
	CHECK(soldierColors(def)[SpriteSegment::team] == retailOtherColors()[15]);
	g_passed++; printf("  PASS\n"); }

// retail_lab/FINDINGS.md ROUND 3: rank (R3.2), night hit chance (R3.5).
static void testRules6RetailRound3() {
	printf("testRules6RetailRound3...\n");
	using namespace game;
	// R3.2 rank, measured on Mick (CH/2 = 1): Rep 100, missionscom -> rank
	const int mc[][2] = {{0, 1},  {2, 1},  {3, 1},	{4, 2},	  {5, 2},	{6, 3},	  {7, 3},
						 {8, 4},  {10, 5}, {12, 6}, {16, 8}, {20, 10}, {26, 13}};
	for(auto &m : mc)
		CHECK(retail::playerRankIndex(3, m[0], 100, 0) == m[1]);
	// missionscom 2, Rep -> rank
	const int rp[][2] = {{400, 1},	{1000, 2}, {1500, 2}, {2000, 2},
						 {4000, 2}, {-1000, 1}, {-3000, 1}};
	for(auto &r : rp)
		CHECK(retail::playerRankIndex(3, 2, r[0], 0) == r[1]);
	// missionscom 3 / 4 at various Rep
	const int r34[][3] = {{300, 2, 2},	{700, 2, 3},   {1500, 3, 3},
						  {3000, 3, 3}, {-300, 1, 1}, {-2000, 1, 1}};
	for(auto &r : r34) {
		CHECK(retail::playerRankIndex(3, 3, r[0], 0) == r[1]);
		CHECK(retail::playerRankIndex(3, 4, r[0], 0) == r[2]);
	}
	CHECK(retail::playerRankIndex(3, 3, 1000, 0) == 3);
	CHECK(retail::playerRankIndex(3, 6, 6000, 0) == 4);
	// Negative reputation does subtract (BOS.exe clamps the term to -3): measured 8 @ -1000 -> 2
	CHECK(retail::playerRankIndex(3, 8, -1000, 0) == 2);
	// Brown Noser (+1) at missionscom 2 -> 2; the clamp to 13 comes last
	CHECK(retail::playerRankIndex(3, 2, 100, 1) == 2);
	CHECK(retail::playerRankIndex(3, 40, 2000, 2) == 13);
	// Recruits: ESH Rank + missionscom / 2 (truncated)
	CHECK(retail::recruitRankIndex(2, 3, 0) == 3);
	CHECK(retail::recruitRankIndex(0, 0, 0) == 1);
	// Reputation titles (measured: -300 Sword, 300 Defender, 400 Shield, 700 Guardian, 1500 Savior)
	CHECK(string(retail::reputationTitle(-300)) == "Sword Of Despair");
	CHECK(string(retail::reputationTitle(0)) == "Warrior");
	CHECK(string(retail::reputationTitle(300)) == "Defender");
	CHECK(string(retail::reputationTitle(400)) == "Shield Of Hope");
	CHECK(string(retail::reputationTitle(700)) == "Guardian Of The Wastes");
	CHECK(string(retail::reputationTitle(1500)) == "Savior Of The Wasteland");

	// R3.5 night: MP5 (Short), skill 77 + bought 20 -> same rig as §4, target AC 22.
	// Day PE5 (round 1) and night PE5 / PE8 (round 3), d in tiles.
	// R3.5's random encounter: 4 Jun 2197 23:32, moon 1 (retail_light.h)
	const float r35_light = retailLightLevel(retailTimeOfDay(i64(4455673117) * 3), false, float3());
	CHECK(retailLightFactor(1.0f, 0) == 1.0f);
	CHECK(std::abs(retailLightFactor(r35_light, 1) - (r35_light + 0.2f)) < 1e-6f);
	CHECK(retailLightFactor(r35_light, 3) == 1.0f);
	HitChanceParams p;
	p.skill = 77;
	p.target_ac = 22;
	p.perception = 5;
	const int day[][2] = {{2, 74}, {3, 67}, {4, 59}, {5, 55}, {6, 55}, {8, 51}, {10, 39}, {12, 27}};
	const int night[][2] = {{2, 74}, {3, 67}, {4, 57}, {5, 47}, {6, 41}, {8, 29}, {10, 17}, {12, 5}};
	for(auto &d : day) {
		p.distance = float(d[0]) * world_units_per_retail_tile;
		p.light = 1.0f;
		CHECK(retailHitChance(p) == d[1]);
	}
	for(auto &d : night) {
		p.distance = float(d[0]) * world_units_per_retail_tile;
		p.light = r35_light; // R3.5's random map (combat10: surface distance)
		CHECK(retailHitChance(p) == d[1]);
	}
	p.perception = 8;
	p.distance = 10.0f * world_units_per_retail_tile;
	CHECK(retailHitChance(p) == 28);
	p.distance = 14.0f * world_units_per_retail_tile;
	CHECK(retailHitChance(p) == 4);

	// R3.3 world map: 20 game minutes per retail frame; Bunker Alpha -> Brahmin Wood (149 px)
	// took a median ~160 game hours on foot.
	float fpp = retailWorldMapFramesPerPixel(1.0f, false);
	float leg_hours = 149.0f * fpp * float(retail_wm_minutes_per_frame) / 60.0f;
	CHECK(leg_hours > 150.0f && leg_hours < 170.0f);
	CHECK(retailWorldMapFramesPerPixel(3.0f, false) < fpp / 2.9f); // vehicles: fewer frames
	CHECK(retailWorldMapFramesPerPixel(1.0f, true) < fpp);		  // Pathfinder
	CHECK(retailWorldMapVehicleSpeed("None (On Foot)") == 1.0f);
	CHECK(retailWorldMapVehicleSpeed("APC") == 2.0f && retailWorldMapVehicleSpeed("Hummer") == 3.0f);
	// Encounter roll per frame on foot (B = 50): 0.035; per pixel it does not depend on V
	CHECK(std::abs(retailEncounterChancePerFrame(retailWorldMapSpeedFactor(1.0f, false)) - 0.035f) <
		  1e-6f);
	float per_px_foot = retailEncounterChancePerFrame(retailWorldMapSpeedFactor(1.0f, false)) * fpp;
	float per_px_car = retailEncounterChancePerFrame(retailWorldMapSpeedFactor(3.0f, false)) *
					   retailWorldMapFramesPerPixel(3.0f, false);
	CHECK(std::abs(per_px_foot - per_px_car) < 1e-5f);
	CHECK(std::abs(retailExtraForceChance() - 0.2f) < 1e-6f);
	// YES/NO prompt: rand % 100 < best Outdoorsman (rand % 50 for all-good groups)
	CHECK(retailEncounterAsks(1234, 35, false) && !retailEncounterAsks(1235, 35, false));
	CHECK(retailEncounterAsks(1240, 41, true) && !retailEncounterAsks(1240, 40, false));
	CHECK(retailEncounterAsks(99, 100, false));

	// R3.7 skills (measured "~0.6 x skill"; the exe range mean is ~0.7 x skill). Roll: d100 <= min(skill, 95), so 100% fails on 96..100.
	CHECK(retail::skillRollSucceeds(100, 95) && !retail::skillRollSucceeds(100, 96));
	CHECK(retail::skillRollSucceeds(20, 20) && !retail::skillRollSucceeds(20, 21));
	// Lockpick: Chance to Unlock is subtracted (chest 10, skill 23 -> 13%; door 999 never)
	CHECK(!retail::skillRollSucceeds(23 - 10, 14) && retail::skillRollSucceeds(103 - 10, 50));
	CHECK(!retail::skillRollSucceeds(103 - 999, 1));
	// First Aid heals measured on a 130-HP target: 20% -> 12, 50% -> 30/33, 100% -> 63
	const int fa[][3] = {{20, 12, 12}, {50, 30, 33}, {100, 63, 63}};
	for(auto &f : fa) {
		int lo, hi;
		retail::firstAidHealRange(f[0], 0, true, lo, hi);
		CHECK(lo <= f[1] && f[2] <= hi);
	}
	int lo, hi;
	retail::firstAidHealRange(100, 0, true, lo, hi);
	CHECK(lo == 52 && hi == 86);
	retail::firstAidHealRange(100, 1, false, lo, hi);
	CHECK(lo == 26 + 4 && hi == 43 + 4);
	retail::doctorHealRange(60, 0, lo, hi);
	CHECK(lo == 21 && hi == 34);
	// heal roll stays in range; the mean draw (u2 = 0.5 -> n = 0) is the middle
	CHECK(retail::healRoll(52, 86, 1, 0.5f, 0.5f) == 69);
	for(float u1 : {0.0001f, 0.3f, 1.0f})
		for(float u2 : {0.0f, 0.5f, 1.0f}) {
			int v = retail::healRoll(10, 16, 1, u1, u2);
			CHECK(v >= 10 && v <= 16);
		}
	// AP: First Aid 10, Doctor 15, Lockpick 2 (ActionTypes 0x8a8a30, measured R3.7)
	CHECK(ap_cost::firstAid() == 10 && ap_cost::doctor() == 15 && ap_cost::lockpick() == 2);
	g_passed++; printf("  PASS\n"); }

static void testFinalVehicleRepair() {
	printf("testFinalVehicleRepair...\n");
	using namespace game;
	// Vehicle::Repair (BOS.exe 0x58bdda): a = skill*35/100, [2a, 3.5a]
	int lo, hi;
	retail::vehicleRepairRange(50, lo, hi); // a = 17
	CHECK(lo == 34 && hi == 59);
	retail::vehicleRepairRange(100, lo, hi); // a = 35
	CHECK(lo == 70 && hi == 122);
	retail::vehicleRepairRange(2, lo, hi); // a = 0
	CHECK(lo == 0 && hi == 0);
	// the draw stays inside the range (+1 is added by the caller, 0x58e80a)
	for(float u : {0.001f, 0.3f, 0.5f, 0.9f, 1.0f}) {
		int v = retail::healRoll(34, 59, 1, u, 1.0f - u * 0.5f);
		CHECK(v >= 34 && v <= 59);
	}
	// retail vehicle max HP (entities/vehicles/*.ent maxHitPoints)
	CHECK(VehicleSpec::forType("Buggy").max_hp == 100);
	CHECK(VehicleSpec::forType("Scouter").max_hp == 150);
	CHECK(VehicleSpec::forType("Hummer").max_hp == 200);
	CHECK(VehicleSpec::forType("APC").max_hp == 350);
	CHECK(VehicleSpec::forType("Tank").max_hp == 500);
	CHECK(VehicleSpec::forType("NukeAPC").max_hp == 350);
	g_passed++; printf("  PASS\n"); }

static void testFinalMpCharCreateRules() {
	printf("testFinalMpCharCreateRules...\n");
	using namespace game;
	// MP Create Char. runs on CharCreate (SP race rules): they must give legal MP characters
	for(const char *race : {"human", "super_mutant", "ghoul", "deathclaw", "robot"}) {
		const auto &sp = retail::raceRules(race);
		const auto &mp = mpRaceRules(race);
		int pool = 5;
		for(int i = 0; i < 7; i++) {
			pool += sp.stat_median[i];
			if(sp.stat_min[i] != mp.min[i] || sp.stat_max[i] != mp.max[i])
				printf("  %s stat %d: SP %d..%d MP %d..%d\n", race, i, sp.stat_min[i],
					   sp.stat_max[i], mp.min[i], mp.max[i]);
		}
		if(pool != mp.pool)
			printf("  %s pool: SP %d MP %d\n", race, pool, mp.pool);
		CHECK(pool <= mp.pool);
	}
	g_passed++; printf("  PASS\n"); }

// ai7: converted NPC skills from the retail Attributes (catalogue §3 NPC skills)
static void testAi7NpcRetailSkills() {
	printf("testAi7NpcRetailSkills\n");
	// mission01 raider: S6 P7 E6 C4 I6 A6 L5, tags small guns / unarmed / melee (25), no points
	string npc = "6 7 6 4 6 6 5 25 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0";
	int v = -1;
	CHECK(Actor::parseRetailSkills(npc, (int)SkillId::small_guns, v) && v == 5 + 4 * 6 + 20);
	CHECK(Actor::parseRetailSkills(npc, (int)SkillId::big_guns, v) && v == 2 * 6);
	CHECK(Actor::parseRetailSkills(npc, (int)SkillId::unarmed, v) && v == 30 + 2 * 12 + 20);
	CHECK(Actor::parseRetailSkills(npc, (int)SkillId::throwing, v) && v == 4 * 6);
	// bought points (attribs 44..61) are added; negative totals clamp to 0
	string vet = "10 9 9 3 2 6 5 10 0 32 0 -52 -42 0 0 0 0 0 0 0 0 0 0 0 0 0";
	CHECK(Actor::parseRetailSkills(vet, (int)SkillId::big_guns, v) && v == 2 * 6 + 20 + 32);
	CHECK(Actor::parseRetailSkills(vet, (int)SkillId::unarmed, v) && v == 30 + 2 * 16 + 20 - 52);
	CHECK(Actor::parseRetailSkills(vet, (int)SkillId::melee, v) && v == 20 + 2 * 16 - 42);
	CHECK(!Actor::parseRetailSkills("", (int)SkillId::small_guns, v));
	CHECK(!Actor::parseRetailSkills("1 2 3", (int)SkillId::small_guns, v));
	g_passed++; printf("  PASS\n"); }

// ai7: natural healing (0x57c770) and Doctor's overdose -15 (0x57ac90)
static void testAi7NaturalHealingOverdose() {
	printf("testAi7NaturalHealingOverdose\n");
	CHECK(retail::naturalHealHP(1, 1.0) == 1);
	CHECK(retail::naturalHealHP(2, 1.0) == 2);
	CHECK(retail::naturalHealHP(3, 1.5) == 5); // trunc(3.5 * 1.5)
	CHECK(retail::naturalHealBandages(3, 1.0) == 2);
	CHECK(retail::naturalHealBandages(1, 1.6) == 0); // trunc(2.1) = 2, clamped at 0
	CHECK(retail::naturalHealBandages(-1, 1.0) == 0); // a negative counter is reset to 0
	CHECK(retail::natural_heal_period == 3600.0 && retail::natural_heal_period_mp == 30.0);

	struct Host : RetailEffectHost {
		int hp = 50;
		int hitPoints() const override { return hp; }
		void adjustHP(int d) override { hp += d; }
		float random() override { return 0.5f; }
	} host;
	SoldierRPG rpg;
	rpg.end = 5;
	// Doctor on a clean patient: retail left the counter at -15, banking immunity (bug S4);
	// fixed: it stops at 0, so the next dose counts in full
	addOverdose(rpg, -15, host);
	CHECK(overdosePoints(rpg) == 0 && rpg.timed_effects.empty());
	RetailEffectHost &h = host;
	advanceTimedEffects(rpg, 100.0, h);
	CHECK(overdosePoints(rpg) == 0);
	addOverdose(rpg, 20, host);
	CHECK(overdosePoints(rpg) == 20);
	addOverdose(rpg, -15, host);
	CHECK(overdosePoints(rpg) == 5);
	addOverdose(rpg, -15, host);
	CHECK(overdosePoints(rpg) == 0);
	// Trap disarm XP (0x5d0c22): needs D > Difficulty; retail also needed an xpflag no trap has
	// (bug S10); fixed: XP unless already given
	CHECK(retailDisarmXP(true, 60, 25, false) == 60);
	CHECK(retailDisarmXP(true, 200, 25, false) == 150);
	CHECK(retailDisarmXP(true, 25, 25, false) == 0); // own side / Skill Roll 0
	CHECK(retailDisarmXP(false, 60, 25, false) == 0);
	CHECK(retailDisarmXP(true, 60, 25, true) == 0); // XP already given
	g_passed++; printf("  PASS\n"); }

// ai7: retail Aggression flee gate (0x51b3ea): no MoveFlee while damage < aggression/10.
static void testAi7AggressionFleeGate() {
	printf("testAi7AggressionFleeGate\n");
	using namespace game;
	CHECK(!aiFleeAllowedByAggression(10, 1.0f, 100.0f));   // aggression 10: never flees
	CHECK(!aiFleeAllowedByAggression(10, 50.0f, 100.0f));
	CHECK(aiFleeAllowedByAggression(5, 50.0f, 100.0f));    // damage 0.5 >= 0.5
	CHECK(!aiFleeAllowedByAggression(5, 51.0f, 100.0f));
	CHECK(aiFleeAllowedByAggression(0, 100.0f, 100.0f));   // aggression 0: always may flee
	g_passed++;
	printf("  PASS\n");
}

// ai7: retail Trap Type "Beacon" parses as its own kind (30 s, removed on expiry, no blast).
static void testAi7BeaconTrapKind() {
	printf("testAi7BeaconTrapKind\n");
	using namespace game;
	CHECK(fromString<RetailTrapKind>("beacon") == RetailTrapKind::beacon);
	CHECK(fromString<RetailTrapKind>("timer") == RetailTrapKind::timer);
	g_passed++;
	printf("  PASS\n");
}

// world7: bos.cam cells, specials / Explorer, landscape pick, terrain T, vehicle broken rule
static void testWorld7WorldMapAndVehicles() {
	printf("testWorld7WorldMapAndVehicles\n");
	// Specials (0x6bad60): r = rand15 % min(sumW, 100); acc += w / 10 * F, F = 0.004 * S * 100
	// (1.5 with Explorer); the first with acc > r fires
	vector<Pair<int>> specials = {{3, 40}};
	CHECK(retailSpecialRoll(specials, 0, 1.0f, false) == 3);	 // acc 1.6 > 0
	CHECK(retailSpecialRoll(specials, 1, 1.0f, false) == 3);	 // r 1 < 1.6
	CHECK(retailSpecialRoll(specials, 2, 1.0f, false) == -1);	 // r 2 > 1.6
	CHECK(retailSpecialRoll(specials, 5, 1.0f, true) == 3);		 // Explorer: 6 > 5
	CHECK(retailSpecialRoll(specials, 6, 1.0f, true) == -1);
	CHECK(retailSpecialRoll({}, 0, 1.0f, true) == -1);
	// Landscape pick (0x6bab20; retail bug W3 fixed): first running sum > r, only listed ones
	vector<Pair<int>> lands = {{4, 10}, {7, 30}};
	CHECK(retailLandscapePick(lands, 42, 0) == 4);
	CHECK(retailLandscapePick(lands, 42, 9) == 4);
	CHECK(retailLandscapePick(lands, 42, 10) == 7);
	CHECK(retailLandscapePick(lands, 42, 11) == 7);
	// Forces: r = rand15 % sumW, first running sum > r
	vector<Pair<int>> forces = {{0, 50}, {9, 50}};
	auto all = [](int) { return true; };
	CHECK(retailForcePick(forces, 49, all) == 0);
	CHECK(retailForcePick(forces, 50, all) == 9);
	CHECK(retailForcePick(forces, 10, [](int i) { return i == 9; }) == 9);
	// Cells: column-major grid, 75 px per cell
	RetailWorldData data;
	CHECK(data.loadCells("grid 4 3 75\n1 2 F 5:20 S 0:40 L 3:10\n"));
	const RetailWorldCell *cell = data.cell(float2(80.0f, 160.0f));
	CHECK(cell && cell->forces.size() == 1 && cell->forces[0].first == 5 &&
		  cell->forces[0].second == 20 && cell->specials.size() == 1 &&
		  cell->landscapes[0].first == 3);
	CHECK(data.cell(float2(10.0f, 10.0f)) && data.cell(float2(10.0f, 10.0f))->forces.empty());
	CHECK(!data.cell(float2(400.0f, 10.0f)));
	// Terrain T: pixel at half resolution / 255; 1 off the map
	CHECK_NEAR(data.terrain(float2(5.0f, 5.0f)), 1.0f, 1e-6f);
	data.setTerrain(int2(2, 2), {255, 0, 51, 255});
	CHECK_NEAR(data.terrain(float2(2.0f, 0.0f)), 0.0f, 1e-6f);
	CHECK_NEAR(data.terrain(float2(0.0f, 2.0f)), 0.2f, 1e-6f);
	CHECK(data.terrain(float2(2.0f, 0.0f)) < retail_wm_impassable_terrain);
	// Speed factor S = V * T * 1.75 (* 1.25 Pathfinder)
	CHECK_NEAR(retailWorldMapSpeedFactor(1.0f, false, 0.5f), 0.875f, 1e-6f);
	CHECK_NEAR(retailWorldMapSpeedFactor(2.0f, true, 1.0f), 4.375f, 1e-5f);
	// Vehicle broken (0x588d00): flag, or HP < 20% of max (mission19 tank: 60 / 500)
	CHECK(retail::vehicleBroken(60, 500, false));
	CHECK(!retail::vehicleBroken(100, 500, false));
	CHECK(retail::vehicleBroken(500, 500, true));
	g_passed++;
	printf("  PASS\n");
}
// combat7: BOS.exe combat terms (hit function 0x615e80, skill roll 0x60fdf0, 0x5dbc30, 0x4f2e40)
static void testCombat7RetailTerms() {
	printf("testCombat7RetailTerms...\n");
	using namespace game;
	// Range classes: Only Long uses the Scoped PE coefficient (0x616713, K/4 = 5)
	CHECK(retailRangePenalty(30.0f * 4.0f, 5, RetailRangeClass::only_long) ==
		  retailRangePenalty(30.0f * 4.0f, 5, RetailRangeClass::scoped));
	CHECK(retailRangePenalty(30.0f * 4.0f, 5, RetailRangeClass::long_range) == 180.0f - 84.0f);
	// Minimum range: OnlyLong 15 tiles (0x5dbc30), strict comparison (0x611476)
	CHECK(retailMinimumRange(RetailRangeClass::only_long) == 15.0f);
	CHECK(retailMinimumRange(RetailRangeClass::scoped) == 0.0f);
	CHECK(retailTooClose(14.9f * 4.0f, RetailRangeClass::only_long));
	CHECK(!retailTooClose(15.0f * 4.0f, RetailRangeClass::only_long, 0.0f));
	CHECK(retailTooClose(15.0f * 4.0f, RetailRangeClass::only_long, 0.5f)); // surface 14.5
	CHECK(!retailTooClose(1.0f, RetailRangeClass::long_range));
	// Light level (0x4f2e40): 0.5 x (r + g + b) of C in the open / (C + 2 k C) / 3 in shadow,
	// plus point lights
	{
		RetailTimeOfDay tod;
		tod.ambient = float3(0.3f, 0.3f, 0.3f);
		tod.sun_factor = 0.5f;
		CHECK(std::abs(retailLightLevel(tod, false, float3()) - 0.45f) < 1e-5f);
		CHECK(std::abs(retailLightLevel(tod, true, float3()) - 0.3f) < 1e-5f);
		CHECK(std::abs(retailLightLevel(tod, false, float3(0.2f, 0.2f, 0.2f)) - 0.75f) < 1e-5f);
		CHECK(retailLightLevel(tod, false, float3(1.0f, 1.0f, 1.0f)) == 1.0f);
	}
	// Skill roll crit-fail traits (0x60fe82..0x60fffd)
	CHECK(retailSkillRoll(20, 0, 50, 8, true).critical);
	CHECK(!retailSkillRoll(20, 0, 50, 1, false, false).critical); // robot: never
	CHECK(!retailSkillRoll(20, 0, 50, 1, false, false).success);
	{
		SoldierRPG rpg;
		rpg.race = "human";
		CHECK(!retailCritFailTraits(rpg).doubled && retailCritFailTraits(rpg).can_crit_fail);
		rpg.traits = {"Fear the Reaper"};
		CHECK(retailCritFailTraits(rpg).doubled);
		rpg.traits = {"Jinxed"};
		CHECK(retailCritFailTraits(rpg).doubled);
		rpg.race = "robot";
		rpg.traits = {};
		CHECK(!retailCritFailTraits(rpg).can_crit_fail);
		rpg.traits = {"Beta Software"};
		CHECK(retailCritFailTraits(rpg).can_crit_fail);
	}
	g_passed++; printf("  PASS\n"); }

// ai7: converted NPC trait bools (Targeting Computer / Jinxed) from retail_skills.
static void testAi7NpcRetailTraits() {
	printf("testAi7NpcRetailTraits\n");
	using namespace game;
	string base = "5 6 5 5 5 6 5 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0";
	CHECK(!Actor::parseRetailTrait(base, Actor::retail_trait_targeting_computer)); // old maps
	string tc = base + " " + toString(1u << 24) + " 0";
	CHECK(Actor::parseRetailTrait(tc, Actor::retail_trait_targeting_computer));
	CHECK(!Actor::parseRetailTrait(tc, Actor::retail_trait_jinxed));
	string jx = base + " 512 0";
	CHECK(Actor::parseRetailTrait(jx, Actor::retail_trait_jinxed));
	CHECK(Actor::parseRetailTrait(base + " 0 2", 33)); // second mask
	g_passed++;
	printf("  PASS\n");
}


// ui8: retail bitmap font strips (gui/font/fnt_*.png): magenta markers in row 0 start each cell;
// a glyph runs from its marker to the next one (BOS.exe 0x76fc60), characters 32, 33, ...
static void testUi8RetailBitmapFont() {
	printf("testUi8RetailBitmapFont\n");
	Image img(int2(10, 4), IColor(255, 255, 255, 0));
	auto px = img.pixels<IColor>();
	for(int x : {0, 3, 7, 9})
		px(int2(x, 0)) = IColor(255, 0, 255, 0);
	px(int2(4, 2)) = IColor(255, 255, 255, 255);
	px(int2(4, 1)).a = 25;
	px(int2(5, 1)).a = 26;
	px(int2(6, 1)).a = 229;
	px(int2(7, 1)).a = 230;
	auto font = makeRetailBitmapFont(std::move(img));
	CHECK(font.hasValue());
	if(font) {
		const auto &glyphs = font->core.glyphs();
		auto space = glyphs.find(32), bang = glyphs.find(33), quote = glyphs.find(34);
		CHECK(space && bang && quote);
		if(space && bang && quote) {
			// ui10: the space advances 1 px more than its cell (retail word gaps, r4_tutor_long_text)
			CHECK(space->value.x_advance == 4 && bang->value.x_advance == 4 &&
				  quote->value.x_advance == 2);
			// ui26: cells start after their marker and keep every row (0x77f0e0 / 0x77f2d0)
			CHECK(bang->value.tex_pos == short2(4, 0) && bang->value.size == short2(4, 4));
		}
		CHECK(font->core.lineHeight() == 4);
		// the marker row is cleared so it never shows
		const auto coverage = font->image.pixels<IColor>();
		CHECK(coverage(int2(4, 1)).a == 0 && coverage(int2(5, 1)).a == 26);
		CHECK(coverage(int2(6, 1)).a == 229 && coverage(int2(7, 1)).a == 255);
		CHECK(font->image.pixels<IColor>()(int2(3, 0)).a == 0);
	}
	Image blank(int2(4, 4), IColor(255, 255, 255, 0));
	CHECK(!makeRetailBitmapFont(std::move(blank)));
	g_passed++; printf("  PASS\n"); }

static void testRules8NaturalHealInjuries() {
	printf("testRules8NaturalHealInjuries\n");
	using A = Actor;
	int all = A::injury_winded | A::injury_concussed | A::injury_blinded | A::injury_arms |
			  A::injury_legs;
	// t <= 0.5: nothing
	CHECK(A::naturalHealInjuries(all, 0.5, false, 1, 10, 0.0f) == all);
	// slots 1/2/6 (Winded, Concussed) always; the roll u < IN*0.01 fails here
	CHECK(A::naturalHealInjuries(all, 1.0, false, 1, 5, 0.9f) ==
		  (all & ~(A::injury_winded | A::injury_concussed)));
	// roll passes: one more slot in order 3 (blind), 4 (R arm), 5 (L arm), 7 (L leg), 8 (R leg)
	CHECK(A::naturalHealInjuries(all, 1.0, false, 1, 5, 0.01f) ==
		  (A::injury_arms | A::injury_legs));
	CHECK(A::naturalHealInjuries(A::injury_legs, 1.0, false, 1, 5, 0.01f) == A::injury_right_leg);
	// Cancerous Growth: no roll; retail healed two slots at t just above 1 (bug S5); fixed: one
	// per heal step, trunc(t + 0.5)
	CHECK(A::naturalHealInjuries(A::injury_arms | A::injury_legs, 1.02, true, 1, 1, 0.99f) ==
		  (A::injury_left_arm | A::injury_legs));
	CHECK(A::naturalHealInjuries(A::injury_arms | A::injury_legs, 2.1, true, 1, 1, 0.99f) ==
		  A::injury_legs);
	CHECK(A::naturalHealInjuries(A::injury_arms, 0.7, true, 1, 1, 0.99f) == A::injury_left_arm);
	CHECK(A::naturalHealInjuries(A::injury_arms, 1.0, true, 1, 1, 0.99f) == A::injury_left_arm);
	// healRate * t > 1000 also heals
	CHECK(A::naturalHealInjuries(A::injury_blinded, 1.0, false, 1001, 1, 0.99f) == 0);
	g_passed++;
	printf("  PASS\n");
}

// ui9: retail leader-death failure trigger (TriggerManager 0x67a3d8 / 0x68a8c0)
static void testUi9LeaderDeathFailure() {
	printf("testUi9LeaderDeathFailure\n");
	TriggerVM vm;
	vm.loadForMap("");
	// before_first_tick (0x67a500): failure01..04
	const string &key = vm.failureTextKey();
	CHECK(key.size() == 9 && key.starts_with("failure0") && key[8] >= '1' && key[8] <= '4');
	CHECK(!vm.leaderDeathFailureStarted());
	vm.startLeaderDeathFailure();
	vm.startLeaderDeathFailure(); // built once
	CHECK(vm.leaderDeathFailureStarted());
	CHECK(vm.rules().size() == 1);
	const auto &rule = vm.rules().back();
	CHECK(rule.executing && rule.actions.size() == 4);
	CHECK(rule.actions[0].name == "Wait" && rule.actions[0].v == 3 && rule.actions[0].blocking);
	CHECK(rule.actions[1].name == "Display World Text" && rule.actions[1].p1 == key);
	CHECK(rule.actions[2].name == "Wait" && rule.actions[2].v == 1);
	CHECK(rule.actions[3].name == "End Mission" && rule.actions[3].p1 == "Death Screen");
	CHECK(!vm.hasUiRequests());
	g_passed++; printf("  PASS\n"); }

static void testMp9RetailMpRules() {
	printf("Testing mp9 retail MP rules (time of day, prices, game setup)...\n");
	// Time of day (BOS.exe 0x48edf0): Default/Day noon, Pre-Dawn 6, Evening 17, Night 0
	MpServerOptions opt;
	int want[5] = {12, 6, 12, 17, 0};
	for(int t = 0; t < 5; t++) {
		opt.time_of_day = t;
		CHECK(opt.lightingHour() == want[t]);
	}
	opt.time_of_day = 5;
	bool seen23 = false;
	for(int seed = 0; seed < 200; seed++) {
		int h = opt.lightingHour(seed * 7919);
		CHECK(h >= 0 && h <= 23);
		seen23 |= h == 23;
	}
	// retail bug P3 fixed: Random can give 23:00 (retail rand15 % 23 never did)
	CHECK(seen23 && opt.lightingHour(23) == 23 && opt.lightingHour(24) == 0);

	// Character value (0x607e20): race base + XP term; skills and perks cost nothing
	CustomSoldierDef human;
	human.weapon_id = human.armour_id = "none"; // no legacy FreeFT gear
	human.ammo_count = 0;
	CHECK(mpCharacterValue(human) == 1000 && evaluatePointBuyCost(human) == 100);
	CustomSoldierDef skilled = human;
	for(auto &skill : skilled.skills)
		skill = 150;
	skilled.perks.push_back("bonusMove");
	CHECK(evaluatePointBuyCost(skilled) == 100);
	skilled.xp = 1000; // sqrt(1) * 1000
	CHECK(mpCharacterValue(skilled) == 2000);
	CustomSoldierDef dog;
	dog.race = "dog";
	dog.xp = 4000; // sqrt(4) * 1000 / 2
	CHECK(mpCharacterValue(dog) == 250 + 1000);
	CustomSoldierDef robot;
	robot.race = "robot";
	CHECK(mpCharacterValue(robot) == 20000);

	// Store price (0x630a90): trunc(ValueBase / 10) per unit x count
	int priced = 0;
	for(const auto &item : mpStoreItems()) {
		int count = 1;
		ProtoIndex idx = mpItemProto(item, &count);
		if(!idx.isValid())
			continue;
		int base = static_cast<const ItemProto &>(getProto(idx)).value;
		CHECK(mpItemValue(item) == max(0, base) / 10 * max(1, count));
		priced++;
	}
	printf("  %d store items priced\n", priced); // 0 when the protos are not loaded

	// Game setup message round trip and clamps
	MpGameSetup setup;
	setup.map_name = "Skirmish/Junkyard.xml";
	setup.server_name = "ab";
	setup.password = "secret";
	setup.max_players = 99;
	setup.squad_size = 0;
	setup.options.time_of_day = 4;
	auto saver = memorySaver();
	setup.save(saver);
	auto loader = memoryLoader(saver.data());
	MpGameSetup got;
	got.load(loader);
	CHECK(got.map_name == setup.map_name && got.password == "secret");
	CHECK(got.server_name.size() == 4 && got.max_players == 32 && got.squad_size == 1);
	CHECK(got.options.time_of_day == 4);
	g_passed++; printf("  PASS\n"); }

static void testWorld9BloodFx() {
	printf("World9 retail blood fx...\n");
	using namespace game;
	// 0x54cb34: n = clamp(int(ln(damage * 0.5)), 1, 10), x2 at Maximum Blood
	CHECK(BloodFx::dropCount(3, 2) == 1);
	CHECK(BloodFx::dropCount(10, 2) == 1);  // ln 5 = 1.6
	CHECK(BloodFx::dropCount(20, 2) == 2);  // ln 10 = 2.3
	CHECK(BloodFx::dropCount(50, 2) == 3);  // ln 25 = 3.2
	CHECK(BloodFx::dropCount(50, 3) == 6);
	CHECK(BloodFx::dropCount(100000, 2) == 10);
	CHECK(BloodFx::dropCount(100000, 3) == 20);
	// 0x5954d3: > 30 gushing, > 14 spraying, else spurting; robots spark
	CHECK(string(BloodFx::hitSprite(31, false)) == "impactfx/BloodGushing");
	CHECK(string(BloodFx::hitSprite(30, false)) == "impactfx/BloodSpraying");
	CHECK(string(BloodFx::hitSprite(15, false)) == "impactfx/BloodSpraying");
	CHECK(string(BloodFx::hitSprite(14, false)) == "impactfx/BloodSpurting");
	CHECK(string(BloodFx::hitSprite(50, true)) == "impactfx/RobotSparks");
	g_passed++; printf("  PASS\n"); }

static void testWorld9Ladders() {
	printf("World9 retail ladders...\n");
	using namespace game;
	// Instance flag 0x10 "Climbable" is set on exactly these tiles in the retail maps
	CHECK(LadderMap::isLadderTileName(
		"Generic tiles/Ladders/Generic_Object_Metal_Ladder Small Rusty_O1_1_NW"));
	CHECK(LadderMap::isLadderTileName(
		"Ruined City/Ruined city objects/FireEscape/City_Object_Metal_Ladder_O1_1_SE"));
	CHECK(!LadderMap::isLadderTileName(
		"Ruined City/Ruined city objects/FireEscape/City_Object_Metal_LadderFoldedUp_O3_1_NE"));
	CHECK(!LadderMap::isLadderTileName(
		"Wasteland/Wasteland OBJECTS/Pumping Station/Waste_Object_Metal_PumpLadder_O2_1_NE"));
	// A climb is a vertical path segment
	vector<int3> nodes = {{10, 5, 10}, {10, 5, 12}, {10, 20, 12}, {12, 20, 12}, {20, 20, 12}};
	CHECK(!isClimbSegment(nodes[0], nodes[1]) && isClimbSegment(nodes[1], nodes[2]));
	Path path(nodes);
	PathPos pos;
	CHECK(!path.isClimb(pos) && path.nearClimb(pos));
	pos.node_id = 1;
	CHECK(path.isClimb(pos) && path.climbDir(pos) == 1);
	pos.node_id = 3;
	CHECK(!path.isClimb(pos) && path.nearClimb(pos) && path.climbDir(pos) == 0);
	CHECK(std::abs(path.length() - 2.0f - 15.0f - 10.0f) < 0.01f);
	g_passed++; printf("  PASS\n"); }

// save9: retail save header (<saveh>): description, leader, location, date, faces and the
// 280x165 / 128x76 pictures stored in the save; date / size labels; save list file names
static void testSave9SaveHeader() {
	printf("testSave9SaveHeader...\n");
	namespace fs = std::filesystem;
	auto gradient = [](int2 size, int seed) {
		PodVector<IColor> pixels(size.x * size.y);
		for(int y = 0; y < size.y; y++)
			for(int x = 0; x < size.x; x++)
				pixels[y * size.x + x] = IColor(u8(x * 7 + seed), u8(y * 3), u8((x ^ y) + seed), 255);
		return Image(std::move(pixels), size, VColorFormat::rgba8_unorm);
	};
	auto samePixels = [](const Image &a, const Image &b) {
		if(a.size() != b.size())
			return false;
		for(int y = 0; y < a.height(); y++)
			for(int x = 0; x < a.width(); x++) {
				auto ca = a.row<IColor>(y)[x], cb = b.row<IColor>(y)[x];
				if(ca.r != cb.r || ca.g != cb.g || ca.b != cb.b)
					return false;
			}
		return true;
	};

	// Pictures: gzip + base64 RGB round trip
	Image preview = gradient(save_preview_size, 5), thumb = gradient(save_thumbnail_size, 9);
	auto encoded = encodeSaveImage(preview);
	CHECK(!encoded.empty());
	auto decoded = decodeSaveImage(encoded, save_preview_size);
	CHECK(decoded && samePixels(*decoded, preview));
	CHECK(!decodeSaveImage(encoded, int2(10, 10))); // wrong size is refused

	// Header round trip (escaping, faces, pictures, version)
	SaveHeader header;
	header.description = "R3 <Bunker> & Alpha";
	header.leader = "Mick";
	header.location = "Bunker Alpha";
	header.date = "Jan 3 2197.  11:32";
	header.faces = {"CORE_prefab1", "mp_hf01", "CORE_rex"};
	header.preview = preview;
	header.thumbnail = thumb;
	string text = "<?xml version=\"1.0\"?>\n<campaign>\n" + formatSaveHeader(header) +
				  "  <current_map>bunker01.xml</current_map>\n</campaign>\n";
	auto parsed = parseSaveHeader(text, true);
	CHECK(parsed.version == current_save_version && current_save_version == 7);
	CHECK(parsed.description == header.description && parsed.leader == "Mick");
	CHECK(parsed.location == "Bunker Alpha" && parsed.date == header.date);
	CHECK(parsed.faces == header.faces);
	CHECK(samePixels(parsed.preview, preview) && samePixels(parsed.thumbnail, thumb));
	auto no_images = parseSaveHeader(text, false);
	CHECK(no_images.preview.empty() && no_images.leader == "Mick");
	// Version-1 saves (no header) still parse, without fields
	auto old = parseSaveHeader("<campaign>\n  <current_map>mission01.xml</current_map>\n", true);
	CHECK(old.version == 1 && old.description.empty() && old.preview.empty());

	// Retail labels: "%s %d %d.  %02d:%02d" (r3_ld: "Jan 1 2197.  06:29"), "%dK"
	CHECK(retailSaveDate(1, 6, 29) == "Jan 1 2197.  06:29");
	CHECK(retailSaveDate(3, 11, 32) == "Jan 3 2197.  11:32");
	CHECK(retailSaveDate(32, 0, 5) == "Feb 1 2197.  00:05");
	CHECK(retailSaveDate(366, 23, 59) == "Jan 1 2198.  23:59");
	CHECK(retailSaveSize(437573) == "427K" && retailSaveSize(274222) == "267K");
	CHECK(retailSaveSize(543741) == "530K"); // floor: 274222 bytes is 267K, not 268K

	// Descriptions: retail refuses \/:*?<>|; saves are named by their description
	CHECK(!hasInvalidSaveChars("R3 WorldMap after M1"));
	CHECK(hasInvalidSaveChars("a/b") && hasInvalidSaveChars("why?") && hasInvalidSaveChars("x|y"));
	CHECK(saveFilePath("R3 WorldMap after M1") == fs::path("data/saves/R3 WorldMap after M1.xml"));
	CHECK(saveFilePath("quicksave") == fs::path("data/campaign_save.xml"));
	CHECK(saveFilePath("slot1") == fs::path("data/saves/slot1.xml"));

	// Locations: core names, Wastelands on the world map / outside core locations
	CHECK(saveLocationName("mission01.xml", false) == "Brahmin Wood");
	CHECK(string(saveLocationName("bunker01.xml", false)).ends_with("Bunker Alpha"));
	CHECK(saveLocationName("bunker01.xml", true) == "Wastelands");
	CHECK(saveLocationName("tut1.xml", false) == "Wastelands");

	// Picture of the game view: the top of the frame at 280:165 (the HUD bar is cut off)
	{
		PodVector<IColor> pixels(800 * 600);
		for(int y = 0; y < 600; y++)
			for(int x = 0; x < 800; x++)
				pixels[y * 800 + x] = y < 472 ? IColor(200, 40, 40, 255) : IColor(0, 0, 255, 255);
		Image frame(std::move(pixels), int2(800, 600), VColorFormat::rgba8_unorm);
		CHECK(retailSaveShotRect(int2(800, 600), 128, 1.0f) == IRect(0, 0, 800, 472));
		auto pic = makeSavePicture(frame, retailSaveShotRect(int2(800, 600), 128, 1.0f),
								   save_preview_size);
		CHECK(pic.size() == save_preview_size);
		bool all_red = true;
		for(int y = 0; y < pic.height(); y++)
			for(auto c : pic.row<IColor>(y))
				all_red &= c.r == 200 && c.b == 40;
		CHECK(all_red);
		CHECK(makeSaveThumbnail(pic).size() == save_thumbnail_size);
	}

	// Full save: the header goes to the top of the campaign save, the save still loads
	{
		string slot = "save9 unit test";
		setNextSaveContext(preview, thumb, false);
		CHECK(SinglePlayerMode::saveCampaignSlot(slot, "mission01.xml"));
		auto loaded = loadSaveHeader(saveFilePath(slot), true);
		CHECK(loaded && loaded->version == current_save_version && loaded->description == slot);
		CHECK(loaded && loaded->location == "Brahmin Wood");
		CHECK(loaded && samePixels(loaded->preview, preview));
		CHECK(loaded && samePixels(loaded->thumbnail, thumb));
		auto files = listSaveFiles();
		bool listed = false;
		for(auto &f : files)
			listed |= f.slot == slot && f.size > 0;
		CHECK(listed);
		string map;
		CHECK(SinglePlayerMode::loadCampaignSlot(slot, map) && map == "mission01.xml");
		// The next save has no pictures unless the controller provides them again
		CHECK(SinglePlayerMode::saveCampaignSlot(slot, "mission01.xml"));
		auto again = loadSaveHeader(saveFilePath(slot), true);
		CHECK(again && again->preview.empty());
		std::error_code ec;
		fs::remove(saveFilePath(slot), ec);
	}
	g_passed++; printf("  PASS\n"); }

static void testLast10RetailTerms() {
	printf("testLast10RetailTerms\n");
	// Glowing One aura dose 0x57b4c0, retail bug C15 fixed: trunc(2 - 2 * radResist / 100)
	CHECK(retailGlowingAuraRads(0) == 2 && retailGlowingAuraRads(49) == 1);
	CHECK(retailGlowingAuraRads(50) == 1 && retailGlowingAuraRads(99) == 0);
	CHECK(retailGlowingAuraRads(100) == 0 && retailGlowingAuraRads(250) == 0);
	// Cover gate 0x616dfe, retail bug C10 fixed: the full distance >= 3 tiles counts (retail:
	// only |dx|)
	CHECK(retailCoverGate(12.0f, 0.0f, 0.0f));
	CHECK(retailCoverGate(0.0f, 0.0f, 12.0f));
	CHECK(retailCoverGate(-8.0f, 0.0f, 9.0f));
	CHECK(!retailCoverGate(8.0f, 0.0f, 8.0f));
	// Hit geometry terms of 0x615e80
	HitChanceParams p;
	p.distance = 20.0f * world_units_per_retail_tile; // d = 30: no close-range terms
	CHECK(retailHitGeometryModifier(p) == 0);
	p.cover_rays_blocked = 1;
	CHECK(retailHitGeometryModifier(p) == -7); // trunc(30 / 4)
	p.cover_rays_blocked = 4;
	CHECK(retailHitGeometryModifier(p) == -30);
	p.cover_rays_blocked = 0;
	p.line_objects = 3;
	CHECK(retailHitGeometryModifier(p) == -15);
	p.line_objects = 9;
	CHECK(retailHitGeometryModifier(p) == -20);
	p.line_objects = 0;
	p.target_large = true;
	p.height_above = 12.7f;
	CHECK(retailHitGeometryModifier(p) == 15 + 12);
	p.height_above = 80.0f;
	CHECK(retailHitGeometryModifier(p) == 15 + 30);
	p.target_large = false;
	p.height_above = -5.0f;
	CHECK(retailHitGeometryModifier(p) == 0);
	// Melee defence: 1 tile centre, surface 0.375 (d = 0.5625) vs a ranged attacker, target
	// Unarmed 100 (combat10: 0x61bbc0 surface distance)
	p.distance = world_units_per_retail_tile;
	p.target_defence_skill = 100;
	p.is_ranged = true;
	CHECK(retailHitGeometryModifier(p) == -26); // trunc(0.8125 * 100 * 0.33)
	p.is_ranged = false;
	CHECK(retailHitGeometryModifier(p) == 0);
	p.target_prone = true; // d = 1.5 < 2
	CHECK(retailHitGeometryModifier(p) == 20);
	// Range end: R = 20 tiles, r = 0.9 -> trunc(0.1 * 80 * 5) = 40
	CHECK(retailRangeEndScaling(80, 18.0f * world_units_per_retail_tile, 20.0f, 0.0f) == 39 ||
		  retailRangeEndScaling(80, 18.0f * world_units_per_retail_tile, 20.0f, 0.0f) == 40);
	// combat10: surface distance 18 - 0.625 -> r 0.869 -> trunc(0.131 * 80 * 5) = 52
	CHECK(retailRangeEndScaling(80, 18.0f * world_units_per_retail_tile, 20.0f) == 52);
	CHECK(retailRangeEndScaling(80, 10.0f * world_units_per_retail_tile, 20.0f) == 80);
	CHECK(retailRangeEndScaling(80, 14.0f * world_units_per_retail_tile, 15.0f) == 80);
	// Looter seeCorpse: only MiscEatCorpse (aitable Looter 8 + seeCorpse 8) and MiscInvestigate
	// carry weight; with eat-corpse allowed and every other demeanour off it is always picked
	{
		// Looter seeCorpse: MiscInvestigate 0.3 + 0.7 * 0.56 = 0.692, MiscEatCorpse 0.64; once
		// investigate cannot start (reset to 0.3) eating the corpse is on top
		AIDemeanourWeights w;
		w.init(AINature::looter);
		w.onEvent(AIEvent::see_corpse);
		CHECK(w.top() == AIDemeanour::misc_investigate);
		CHECK(std::abs(w.weight(AIDemeanour::misc_eat_corpse) - 0.64f) < 1e-4f);
		w.reset(AIDemeanour::misc_investigate, false);
		CHECK(w.top() == AIDemeanour::misc_eat_corpse);
		CHECK(aiNatureFromName("Looter") == AINature::looter);
	}
	// First Aid crit failure slot 6: second Winded slot, counts as Winded
	CHECK(Actor::injury_winded_any == (Actor::injury_winded | Actor::injury_winded2));
	CHECK(Actor::naturalHealInjuries(Actor::injury_winded2, 1.0, false, 0, 0, 1.0f) == 0);
	g_passed++; printf("  PASS\n"); }

static void testRules9BinaryAnswers() {
	printf("testRules9BinaryAnswers\n");
	// Knockover 0x61a0b3: 100 x mode multiplier x Knock Down Chance (default 0.1)
	CHECK_NEAR(retailKnockoverChance(1.0f, retail_default_knock_down_chance), 10.0f, 1e-4f);
	CHECK_NEAR(retailKnockoverChance(10.0f, retail_default_knock_down_chance), 100.0f, 1e-3f);
	CHECK(retailKnockoverChance(10.0f, 0.0f) == 0.0f);
	// Stun 0x551960: 1 s per damage point, stacking
	CHECK_NEAR(retailStunAfterHit(0.0f, 7.0f), 7.0f, 1e-5f);
	CHECK_NEAR(retailStunAfterHit(3.0f, 7.0f), 10.0f, 1e-5f);
	CHECK_NEAR(retailStunAfterHit(-1.0f, 2.0f), 2.0f, 1e-5f);
	// Area falloff 0x613836: clamp(1.2 - d / R, 0.75, 1.2), d >= 0.2
	CHECK_NEAR(retailBlastFalloff(0.0f, 10.0f), 1.18f, 1e-4f);
	CHECK_NEAR(retailBlastFalloff(2.0f, 10.0f), 1.0f, 1e-4f);
	CHECK_NEAR(retailBlastFalloff(10.0f, 10.0f), 0.75f, 1e-4f);
	CHECK_NEAR(retailBlastFalloff(0.0f, 1000.0f), 1.2f, 1e-3f);
	// Per-entity hit roll
	CHECK(retailBlastHitMult(-51) == 0.0f);
	CHECK_NEAR(retailBlastHitMult(-50), 0.25f, 1e-5f);
	CHECK_NEAR(retailBlastHitMult(0), 0.75f, 1e-5f);
	CHECK(retailBlastHitMult(1) == 1.0f);
	// Sneak 0x5a2120: bin4 example, PE 5 guard in daylight (light 0.75 -> 0.8333), walking
	SneakDetectParams sp;
	sp.sneak = 60;
	sp.light = 0.75f;
	sp.walking = true;
	float r = retailSneakDetectRange(sp);
	CHECK_NEAR(r, 27.0f * 80.0f / 160.0f * (1.25f * 2.0f / 3.0f) * 1.5f, 1e-3f);
	CHECK(retailSneakDetected(sp, r - 0.1f) && !retailSneakDetected(sp, r + 0.1f));
	sp.walking = false;
	sp.posture = 1;
	CHECK_NEAR(retailSneakDetectRange(sp), r / 1.5f * 0.8f, 1e-3f);
	sp.facing_angle = 180.0f; // behind the observer: facing factor 0
	CHECK(retailSneakDetectRange(sp) == 0.0f && !retailSneakDetected(sp, 0.0f));
	sp.facing_angle = 120.0f;
	CHECK_NEAR(retailSneakDetectRange(sp), r / 1.5f * 0.8f * 0.5f, 1e-3f);
	sp.facing_angle = 0.0f;
	sp.running = true; // running without Silent Running: detected at once
	CHECK(retailSneakDetected(sp, 50.0f) && !retailSneakDetected(sp, 61.0f));
	sp.silent_running = true;
	CHECK(!retailSneakDetected(sp, 50.0f));
	sp = SneakDetectParams();
	sp.sneak = 0;
	CHECK(retailSneakDetected(sp, 30.0f)); // Sneak <= 0 always fails
	sp.sneak = 100;
	sp.burrowed = true;
	CHECK(!retailSneakDetected(sp, 10.5f));
	sp.light = 0.49f;
	sp.ghost = true; // x1.2 skill in the dark
	SneakDetectParams no_ghost = sp;
	no_ghost.ghost = false;
	CHECK(retailSneakDetectRange(sp) < retailSneakDetectRange(no_ghost));
	// Taunts 0x52ac10
	CHECK(retailTauntBaseChance(RetailTaunt::advance) == 0.4f);
	CHECK(retailTauntBaseChance(RetailTaunt::flee) == 0.8f);
	CHECK(retailTauntChance(0.4f, 2.0, false) == 0.0f);
	CHECK_NEAR(retailTauntChance(0.4f, 4.0, false), 0.4f, 1e-5f);
	CHECK_NEAR(retailTauntChance(0.4f, 4.0, true), 0.1f, 1e-5f);
	CHECK(retailTauntChance(0.2f, 100.0, false) == 1.0f);
	// Radiation 0x57b4c0 / Rad Child 0x57b630 / Rabid 0x54daec
	// retail bug C15 fixed: resistance below 100 % reduces the rads
	CHECK(retailRadImpactPoints(30, 0) == 30 && retailRadImpactPoints(30, 50) == 15);
	CHECK(retailRadImpactPoints(30, 99) == 0 && retailRadImpactPoints(30, 100) == 0);
	CHECK(retailRadImpactPoints(30, 20) == 24 && retailRadImpactPoints(30, 250) == 0);
	CHECK(retailRadChildHeal(50) == 10 && retailRadChildHeal(4) == 0 && retailRadChildHeal(-5) == 0);
	CHECK_NEAR(retailRabidKillAP(12), 6.0f, 1e-5f);
	CHECK_NEAR(retailRabidKillAP(1), 2.0f + 1.0f / 3.0f, 1e-5f);
	CHECK(retailRabidKillAP(30) == 10.0f);
	// Force members 0x6ade4d (bin4: Radscorp01_Easy L = 3)
	// (retail bugs W1 / W2 fixed: signed clamp(P - L, -3, 6); count min..max)
	CHECK(retailForceMemberLevel(3, 1) == 1);
	CHECK(retailForceMemberLevel(3, 3) == 3);
	CHECK(retailForceMemberLevel(3, 12) == 9);
	CHECK(retailForceMemberLevel(10, 1) == 7); // down to L - 3
	CHECK(retailForceMemberCount(2, 4, 0) == 2);
	CHECK(retailForceMemberCount(2, 4, 32767) == 4); // max reachable
	CHECK(retailForceMemberCount(4, 4, 32767) == 4);
	{
		using namespace game::retail;
		const Force *scorps = findForce("Radscorp01_Easy");
		CHECK(scorps != nullptr);
		if(scorps)
			for(int seed = 0; seed < 40; seed++)
				for(auto &u : rollForceUnits(*scorps, seed, 1)) {
					CHECK(u.level == max(1, u.member->level + clamp(1 - u.member->level, -3, 6)));
					CHECK(u.member->endurance > 0);
				}
	}
	// Type-2 skills: retail charged twice (0x5705f4 + 0x55ec61); bug S1 fixed: once
	CHECK(retailLongSkillAPAfter(10.0f, 4.0f) == 6.0f);
	CHECK(retailLongSkillAPAfter(10.0f, 6.0f) == 4.0f);
	CHECK(retailLongSkillAPAfter(9.0f, 10.0f) == 0.0f);
	// Floating text 0x4a04a3: clamp(400 ms x length, 1 s, 6 s)
	CHECK(retailFloatingTextSeconds(1) == 1.0f);
	CHECK_NEAR(retailFloatingTextSeconds(5), 2.0f, 1e-5f);
	CHECK(retailFloatingTextSeconds(40) == 6.0f);
	// Calendar 0x6ad6a0: day 0 = 1 Jan 2197, 365-day years
	RetailDate d0 = retailDate(0);
	CHECK(d0.day == 1 && d0.month == 1 && d0.year == 2197);
	RetailDate d1 = retailDate(31 + 28);
	CHECK(d1.day == 1 && d1.month == 3 && d1.year == 2197);
	RetailDate d2 = retailDate(364);
	CHECK(d2.day == 31 && d2.month == 12 && d2.year == 2197);
	RetailDate d3 = retailDate(365 * 4);
	CHECK(d3.day == 1 && d3.month == 1 && d3.year == 2201);
	CHECK(retailMonthImageIndex(1) == 1 && retailMonthImageIndex(12) == 12); // bug W4 fixed: DEC
	CHECK(retailDateText(0) == "Jan 1 2197");
	CampaignState fresh;
	CHECK(fresh.campaign_days == 1 && fresh.campaign_hours == retail_start_hour &&
		  fresh.campaign_minutes == retail_start_minute);
	CHECK(retail_stunt_man_mult == 0.75f);
	g_passed++; printf("  PASS\n"); }

void testArt9RetailActorSprites() {
	printf("[TEST] art9: unique retail actor sprites, BOS.exe armour sprite combos, item maps...\n");
	using namespace game::retail;

	// Unique mission / encounter sprites get their own protos (Kerr is no citizen_male)
	auto kerr = mapActorSprite("sprites/items/Mission Specific/Mission23/Wounded Merchant.spr");
	CHECK(kerr && Str(kerr->proto_id) == "wounded_merchant");
	auto ghost = mapActorSprite("sprites/items/Mission Specific/Random Encounters/BrahminGhost.spr");
	CHECK(ghost && Str(ghost->proto_id) == "brahmin_ghost");
	auto b1000 = mapActorSprite("sprites/items/Mission Specific/Random Encounters/BrahminTerminator.spr");
	CHECK(b1000 && Str(b1000->proto_id) == "brahmin_terminator");
	auto jar = mapActorSprite("sprites/items/Mission Specific/Mission25/BrainJarSW.spr");
	CHECK(jar && Str(jar->proto_id) == "brain_jar");
	CHECK(mapActorSprite("sprites/Tileset Sprites/Robotic/CryoMed Monitor 02 SW.spr"));
	CHECK(retail_media::retailRaceIndex("wounded_merchant") == 45);
	CHECK(retail_media::retailRaceIndex("mutant_test_subject") == 34);

	// BOS.exe 0x628980: armour sprite per race; humans in Brahmin armour, ghouls in Power
	CHECK(hasActorArmour("male", "brahmin_armour"));
	CHECK(hasActorArmour("raider_male", "metal_armour"));
	CHECK(hasActorArmour("reaver_female", "leather_armour_mk2"));
	CHECK(hasActorArmour("ghoul", "power_armour_mk2"));
	CHECK(hasActorArmour("ghoul", "environmental_armour"));
	CHECK(!hasActorArmour("ghoul", "leather_armour"));
	CHECK(!hasActorArmour("mutant", "metal_armour"));
	CHECK(hasActorArmour("mutant", "diablo_plate"));

	// The converter's Actor_armours list matches data/tables.fods
	auto fods = fwk::loadFile("data/tables.fods");
	CHECK(fods);
	if(fods) {
		string text(fods->begin(), fods->end());
		auto begin = text.find("table:name=\"Actor_armours\"");
		auto end = text.find("<table:table ", begin + 1);
		CHECK(begin != string::npos);
		std::set<string> sheet_ids;
		for(auto pos = text.find("<text:p>", begin); pos < end; pos = text.find("<text:p>", pos + 1)) {
			auto close = text.find("</text:p>", pos);
			string value = text.substr(pos + 8, close - pos - 8);
			if(value.find(':') != string::npos && value.find(' ') == string::npos)
				sheet_ids.insert(value);
		}
		std::set<string> code_ids;
		for(auto *row : actorArmourRows())
			code_ids.insert(row);
		CHECK(sheet_ids == code_ids);
		CHECK(sheet_ids.size() >= 100);
	}

	// Brahmin armour and the Detonator (TrapTrigger: mission06 Gen_Det, mission11 Defcon_Detonator)
	auto brahmin = mapItem("z19_brahminarmor", "");
	CHECK(brahmin && Str(brahmin->proto_id) == "brahmin_armour");
	auto det = mapItem("mis06_detonator", "");
	CHECK(det && Str(det->proto_type) == "other" && Str(det->proto_id) == "detonator");
	auto det11 = mapItem("mis11_defcon_detonator", "");
	CHECK(det11 && Str(det11->proto_id) == "detonator");
	auto uber = mapItem("mis26_uberweapon", "");
	CHECK(uber && Str(uber->proto_id) == "barnaky_gun");
	g_passed++; printf("  PASS\n"); }

void testAi9DemeanourWeights() {
	printf("[TEST] ai9: retail demeanour weights, Move State priority, Communicate, Recoil...\n");
	using namespace game;
	auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
	// 0x51f360 decay scale clamp((P - 5) * 0.2 + 1, 0.2, 1.4)
	CHECK(near(aiDecayFactor(0), 0.2f));
	CHECK(near(aiDecayFactor(5), 1.0f));
	CHECK(near(aiDecayFactor(7), 1.4f));
	CHECK(near(aiDecayFactor(10), 1.4f));
	CHECK(near(aiDecayFactor(4), 0.8f));
	// init: base = starting * 0.1, at rest MoveWander (0.5) is on top
	AIDemeanourWeights w;
	w.init(AINature::def);
	CHECK(near(w.weight(AIDemeanour::attack), 0.4f));
	CHECK(w.top() == AIDemeanour::move_wander);
	// seeTarget, Default: Attack 0.4 + 0.6 * (0.6 * 0.5) = 0.58
	w.onEvent(AIEvent::see_target);
	CHECK(near(w.weight(AIDemeanour::attack), 0.58f));
	CHECK(near(w.weight(AIDemeanour::move_flee), 0.28f));
	CHECK(near(w.weight(AIDemeanour::misc_trigger_alarm), 0.4f)); // Default has no alarm pref
	CHECK(w.top() == AIDemeanour::attack);
	// decay: 0.04 / 7 per second times the factor; P = 5: 0.08 / 7 after 2 s
	AIDemeanourWeights d = w;
	d.decay(2.0f, 5, false);
	CHECK(near(d.weight(AIDemeanour::attack), 0.58f - 0.08f / 7.0f));
	// never below base; Attack floor 0.65 while a threat is recent
	d.decay(1000.0f, 10, false);
	CHECK(near(d.weight(AIDemeanour::attack), 0.4f));
	AIDemeanourWeights f = w;
	f.decay(1.0f, 0, true);
	CHECK(near(f.weight(AIDemeanour::attack), 0.65f));
	CHECK(near(aiAttackFloorSeconds(10, 0), 30.0f));
	CHECK(near(aiAttackFloorSeconds(5, 10), 7.5f));
	// start bump 0.3: 0.58 + 0.42 * 0.3 * 0.5
	w.bump(AIDemeanour::attack, 0.3f);
	CHECK(near(w.weight(AIDemeanour::attack), 0.58f + 0.42f * 0.15f));
	// reset (k = 0): back to base
	w.reset(AIDemeanour::attack, false);
	CHECK(near(w.weight(AIDemeanour::attack), 0.4f));
	CHECK(w.top() == AIDemeanour::move_wander);
	// Squeeler sees a target: MiscTriggerAlarm 0.4 + 0.6 * 0.7 = 0.82 beats Attack
	AIDemeanourWeights q;
	q.init(AINature::squeeler);
	q.onEvent(AIEvent::see_target);
	CHECK(q.top() == AIDemeanour::misc_trigger_alarm);
	CHECK(near(q.topWeight(), 0.82f));
	// Coward: one seeTarget leaves Attack (0.472) under MoveWander (0.5)
	AIDemeanourWeights c;
	c.init(AINature::coward);
	c.onEvent(AIEvent::see_target);
	CHECK(near(c.weight(AIDemeanour::attack), 0.472f));
	CHECK(c.top() == AIDemeanour::move_wander);
	// Dummy: no nature preference, events change nothing
	AIDemeanourWeights z;
	z.init(AINature::dummy);
	z.onEvent(AIEvent::took_damage);
	CHECK(near(z.weight(AIDemeanour::attack), 0.4f));
	// RepairBot's MiscAssistHeal starts at 1.0; MoveCover can never get on top
	AIDemeanourWeights r;
	r.init(AINature::repair_bot);
	CHECK(r.top() == AIDemeanour::misc_assist_heal);
	for(int n = 0; n < ai_nature_count; n++)
		for(int e = 0; e < ai_event_count; e++)
			CHECK(aiEventWeight(AIEvent(e), AIDemeanour::move_cover) == 0 &&
				  aiNatureWeight(AINature(n), AIDemeanour::move_cover) == 0);
	// Turn-based pass (0x513024): top weight <= 0.5 and P < 7
	CHECK(aiPassesTurn(0.5f, 0));
	CHECK(!aiPassesTurn(0.58f, 0));
	CHECK(!aiPassesTurn(0.5f, 7));
	// Communicate radius C * C + 2 tiles
	CHECK(near(aiCommunicateRadiusTiles(5), 27.0f));
	CHECK(near(aiCommunicateRadiusTiles(0), 2.0f));
	// Recoil: damage > maxHP / 10 or idle
	CHECK(retailRecoils(6, 59, false));
	CHECK(!retailRecoils(5, 59, false));
	CHECK(retailRecoils(1, 59, true));
	CHECK(!retailRecoils(0, 59, true));
	// Controller defaults
	CHECK(ai_default_aggression == 10 && ai_default_move_priority == 0 &&
		  ai_default_communicate == 10);
	g_passed++; printf("  PASS\n"); }


// ai10: retail demeanour bodies (attack moves, cover picker, wander wait, attack floor) and NPC
// radiation levels
static void testAi10DemeanourBodies() {
	printf("[TEST] ai10: retail attack moves, cover spots, wander wait, floor, NPC radiation...\n");
	using namespace game;
	using M = AIAttackMove;
	auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
	// Attack execute 0x519d50: Hold with a good shot fires
	CHECK(aiAttackMove(AITactic::hold, 20, 12, true, true, 60, false, 0.5f) == M::fire);
	// no line of fire: Hold / Advance approach, out of range without line: advance to cover
	CHECK(aiAttackMove(AITactic::hold, 20, 12, true, false, 60, false, 0.5f) == M::approach);
	CHECK(aiAttackMove(AITactic::hold, 20, 30, false, false, 60, false, 0.5f) == M::advance_cover);
	// Hold back-off: reposition, range > 5, closer than 5 tiles
	CHECK(aiAttackMove(AITactic::hold, 20, 4, true, true, 60, true, 0.9f) == M::back_off);
	CHECK(aiAttackMove(AITactic::hold, 20, 6, true, true, 60, true, 0.9f) == M::fire);
	// Retreat: backs off within 10 tiles, retreats out of the line of fire
	CHECK(aiAttackMove(AITactic::retreat, 20, 8, true, true, 60, true, 0.9f) == M::back_off);
	CHECK(aiAttackMove(AITactic::retreat, 20, 8, true, false, 60, false, 0.9f) == M::retreat);
	// Advance: with reposition and roll < 0.8 moves to cover, else fires
	CHECK(aiAttackMove(AITactic::advance, 20, 12, true, true, 60, true, 0.5f) == M::advance_cover);
	CHECK(aiAttackMove(AITactic::advance, 20, 12, true, true, 60, true, 0.9f) == M::fire);
	CHECK(aiAttackMove(AITactic::advance, 20, 30, false, true, 60, false, 0.9f) == M::advance_cover);
	// Flank always moves while it has a line of fire
	CHECK(aiAttackMove(AITactic::flank, 20, 12, true, true, 60, false, 0.5f) == M::flank);
	CHECK(aiAttackMove(AITactic::flank, 20, 12, true, true, 60, true, 0.5f) == M::flank_cover);
	CHECK(aiAttackMove(AITactic::flank, 20, 12, true, false, 60, true, 0.5f) == M::approach);
	// short range weapon: approach
	CHECK(aiAttackMove(AITactic::retreat, 2, 3, false, true, 60, false, 0.5f) == M::approach);
	// low chance (< 30): no fire, mode stays 0 for Hold (0x515130 then decides)
	CHECK(aiAttackMove(AITactic::hold, 20, 12, true, true, 20, false, 0.5f) == M::fire);
	// step: back-off 10 tiles, else min(10, dist - 5)
	CHECK(near(aiAttackStepTiles(M::back_off, 3), 10.0f));
	CHECK(near(aiAttackStepTiles(M::approach, 30), 10.0f));
	CHECK(near(aiAttackStepTiles(M::approach, 8), 3.0f));
	CHECK(aiAttackStepTiles(M::flank, 4) < 0.0f);
	// Cover picker 0x515990: unit at x=0, target at x=30
	float unit[3] = {0, 0, 0}, target[3] = {30, 0, 0}, out[3];
	AICoverBox boxes[3] = {
		{{9, 0, -1}, {11, 2, 1}},	 // between, 20 from the target: qualifies
		{{4, 0, -1}, {6, 0.2f, 1}}, // too low
		{{24, 0, -1}, {26, 2, 1}},	 // 5 from the target: too near it
	};
	CHECK(aiPickCoverSpot(unit, 1.0f, target, M::approach, boxes, 3, out));
	// the side away from the target (min x), z centred (|dx| > 2 |dz|), pushed back by size / 4
	CHECK(near(out[0], 9.0f - 0.25f) && near(out[2], 0.0f));
	CHECK(!aiPickCoverSpot(unit, 1.0f, target, M::approach, boxes + 1, 2, out));
	// back-off modes need cover farther from the target than the unit (A3 fixed)
	CHECK(!aiPickCoverSpot(unit, 1.0f, target, M::back_off, boxes, 1, out));
	AICoverBox behind = {{-36, 0, -1}, {-34, 2, 1}}; // farther from the target than the unit
	CHECK(aiPickCoverSpot(unit, 1.0f, target, M::back_off, &behind, 1, out) && near(out[0], -36.25f));
	// Wander wait (0x52b5b0): Stationary 10..30 s (x 0.1 with Rand Move), else 20 - 2 Mobility
	CHECK(near(aiWanderWaitSeconds(true, 10, false, 0.0f), 10.0f));
	CHECK(near(aiWanderWaitSeconds(true, 10, false, 1.0f), 30.0f));
	CHECK(near(aiWanderWaitSeconds(true, 10, true, 0.5f), 2.0f));
	CHECK(near(aiWanderWaitSeconds(false, 3, false, 0.5f), 14.0f));
	// Attack floor (0x52d6b0): (A - P + 10) * 1.5 s; no record: no floor (A10 fixed)
	CHECK(!aiAttackFloorActive(false, 0.0, 10, 0));
	CHECK(aiAttackFloorActive(true, 30.0, 10, 0));
	CHECK(!aiAttackFloorActive(true, 30.5, 10, 0));
	CHECK(!aiAttackFloorActive(true, 16.0, 0, 0));
	// Radiation levels (0x57ba60) and penalties (0x8a9110)
	CHECK(retailRadiationLevel(99) == 0 && retailRadiationLevel(100) == 1);
	CHECK(retailRadiationLevel(199) == 1 && retailRadiationLevel(200) == 2);
	CHECK(retailRadiationLevel(399) == 2 && retailRadiationLevel(400) == 3);
	CHECK(retailRadiationLevel(599) == 3 && retailRadiationLevel(600) == 4);
	CHECK(retailRadiationLevel(999) == 4 && retailRadiationLevel(1000) == 5);
	auto p2 = retailRadiationPenalty(2), p4 = retailRadiationPenalty(4);
	CHECK(p2.special[0] == -1 && p2.special[5] == -1 && p2.heal_rate == -3 && p2.special[2] == 0);
	CHECK(p4.special[1] == -3 && p4.special[4] == -1 && p4.special[5] == -5 && p4.heal_rate == -10);
	// Luck column: retail never applied it (bug S6); fixed: -5 / -15 / -20 at levels 3..5
	CHECK(retailRadiationPenalty(5).special[6] == -20 && retailRadiationPenalty(0).heal_rate == 0);
	CHECK(retailRadiationPenalty(3).special[6] == -5 && p4.special[6] == -15 && p2.special[6] == 0);
	// NPC skills with radiation penalties: level 2 (AG -1), level 3 (ST -2, AG -2)
	string npc = "6 7 6 4 6 6 5 25 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0";
	int v = -1;
	CHECK(Actor::parseRetailSkills(npc, (int)SkillId::small_guns, v, p2.special) &&
		  v == 5 + 4 * 5 + 20);
	auto p3 = retailRadiationPenalty(3);
	CHECK(Actor::parseRetailSkills(npc, (int)SkillId::unarmed, v, p3.special) &&
		  v == 30 + 2 * 8 + 20);
	g_passed++; printf("  PASS\n"); }
static void testBurst9RetailBurstRules() {
	printf("testBurst9RetailBurstRules\n");
	// Fire cone angle in half turns (acos / pi); retail bug C9 fixed: cos < -1 -> 1 (behind)
	CHECK_NEAR(retailFireConeAngle(1.0f), 0.0f, 1e-6f);
	CHECK_NEAR(retailFireConeAngle(0.0f), 0.5f, 1e-6f);
	CHECK_NEAR(retailFireConeAngle(-1.0f), 1.0f, 1e-6f);
	CHECK_NEAR(retailFireConeAngle(-1.0000001f), 1.0f, 1e-6f);
	CHECK_NEAR(retailFireConeAngle(1.0000001f), 0.0f, 1e-6f);
	CHECK_NEAR(retailFireConeAngle(std::cos(0.12f * 3.14159265f)), 0.12f, 1e-4f);
	// Gates: Burst 0.12, Cone / Spray 0.17, Radial none, others 0.12
	CHECK(retailInFireCone(RetailSpread::burst, 0.119f));
	CHECK(!retailInFireCone(RetailSpread::burst, 0.121f));
	CHECK(retailInFireCone(RetailSpread::cone, 0.169f));
	CHECK(!retailInFireCone(RetailSpread::cone, 0.171f));
	CHECK(retailInFireCone(RetailSpread::spray, 0.15f));
	CHECK(!retailInFireCone(RetailSpread::none, 0.15f));
	CHECK(retailInFireCone(RetailSpread::radial, 0.9f));
	CHECK(parseRetailSpread("Burst") == RetailSpread::burst);
	CHECK(parseRetailSpread("Cone") == RetailSpread::cone);
	CHECK(parseRetailSpread("") == RetailSpread::none);
	CHECK_NEAR(retailBurstSphereRadius(16.0f), 19.0f, 1e-6f);

	// Cone term: 100 (1 - a) within 2 tiles, else 100 (1 - a^2) f
	CHECK(retailBystanderConeTerm(0.0f, 1.0f, 8.0f) == 100);
	CHECK(retailBystanderConeTerm(0.125f, 1.5f, 8.0f) == 87);
	CHECK(retailBystanderConeTerm(0.0f, 4.0f, 8.0f) == 100);
	CHECK(retailBystanderConeTerm(0.0f, 10.0f, 8.0f) == 25); // f = (10 - 8) / 8
	// Exclusions: friendly not standing near the aim distance; anyone beyond twice the aim
	CHECK(retailBystanderExcluded(9.0f, 8.0f, true, false));
	CHECK(!retailBystanderExcluded(9.0f, 8.0f, true, true));
	CHECK(!retailBystanderExcluded(9.0f, 8.0f, false, false));
	CHECK(!retailBystanderExcluded(4.0f, 8.0f, true, false));
	CHECK(retailBystanderExcluded(16.5f, 8.0f, false, true));
	CHECK(!retailBystanderExcluded(15.0f, 8.0f, false, true));

	// Bystander chance 0x617b90, clamped to [0, 40]; retail bugs C2, C4-C7 fixed (the signs
	// of 0x615e80)
	BystanderHitParams p;
	p.skill = 50;
	p.distance = 3.0f; // close bonus (1 - 3/6) * 30 = 15
	p.aim_distance = 8.0f;
	p.target_ac = 50;
	// 15 - 50 (AC) - 50 (100 - skill) - 0 (darkness, full light) + 100 (cone) = 15
	CHECK(retailBystanderHitChance(p) == 15);
	p.difficulty_modifier = 10; // C4: added (retail subtracted it)
	CHECK(retailBystanderHitChance(p) == 25);
	p.light = 0.0f; // C7: darkness 15 subtracted (retail added it whatever the light)
	CHECK(retailBystanderHitChance(p) == 10);
	p.light = 0.5f; // trunc(0.5 * 15) = 7
	CHECK(retailBystanderHitChance(p) == 18);
	p.light = 1.0f;
	p.blind = true; // C6: -50 (retail added it)
	CHECK(retailBystanderHitChance(p) == 0);
	p.blind = false;
	p.cover_rays_blocked = 4; // -30 at 3 tiles or more
	CHECK(retailBystanderHitChance(p) == 0);
	p.distance = 2.5f; // cover rays ignored inside 3 tiles; close bonus 17; cone 100 (1 - 0) * 1
	CHECK(retailBystanderHitChance(p) == 27);
	p.prone = true; // within 2 tiles only
	CHECK(retailBystanderHitChance(p) == 27);
	p.distance = 1.5f; // close 22, cone 100 (1 - a)
	p.target_ac = 70;
	p.prone = false;
	CHECK(retailBystanderHitChance(p) == 12);
	p.prone = true; // C5: +20 (retail -20)
	CHECK(retailBystanderHitChance(p) == 32);
	p = BystanderHitParams();
	p.skill = 100;
	p.distance = 10.0f; // no close bonus; cone 100 * (10 - 8) / 8 = 25
	p.aim_distance = 8.0f;
	p.targeting_computer = true; // +15
	CHECK(retailBystanderHitChance(p) == 40);
	p.right_arm_crippled = true; // C2: either arm -20 (retail read the left arm twice)
	CHECK(retailBystanderHitChance(p) == 20);
	p.right_arm_crippled = false;
	p.left_arm_crippled = true;
	CHECK(retailBystanderHitChance(p) == 20);
	p.right_arm_crippled = true; // both arms -80
	CHECK(retailBystanderHitChance(p) == 0);
	p.right_arm_crippled = false;
	p.winded_or_concussed = true; // -20 - 30
	CHECK(retailBystanderHitChance(p) == 0);
	p.winded_or_concussed = false;
	p.large = true; // +15
	CHECK(retailBystanderHitChance(p) == 35);
	p.height_above = 50.0f; // +30 max
	CHECK(retailBystanderHitChance(p) == 40);

	// Round distribution 0x614ac0
	auto always = []() { return 0.0f; };
	auto never = []() { return 0.999f; };
	vector<int> chances = {60, 30, -1, 20};
	CHECK(retailBurstTotal(chances, 80) == 130);
	CHECK(retailBurstTotal({10}, 95) == 100); // at least 100
	vector<int> hits = retailBurstHits(chances, 10, 80, always);
	CHECK(hits == (vector<int>{5, 2, 0, 2}));
	hits = retailBurstHits(chances, 10, 80, never);
	CHECK(hits == (vector<int>{0, 0, 0, 0}));
	// 70 cap per round for the other units; retail bug C8 fixed: not for the primary target
	hits = retailBurstHits({95, 95}, 10, 100, always);
	CHECK(hits == (vector<int>{4, 4}));
	// primary 95: k = trunc(95 * 10 / 190 + 0.5) = 5; the other 70: trunc(700 / 190 + 0.5) = 4
	hits = retailBurstHits({95, 95}, 10, 100, always, 0);
	CHECK(hits == (vector<int>{5, 4}));
	CHECK(retailBurstShare(95, 10, 190, 10, false) == 5);
	CHECK(retailBurstShare(95, 10, 190, 10) == 4);
	auto at90 = []() { return 0.9f; }; // trunc(90) < 95 hits, < 70 misses
	hits = retailBurstHits({95, 95}, 10, 100, at90, 1);
	CHECK(hits == (vector<int>{0, 5}));
	// At least one round, at most the rounds left
	CHECK(retailBurstShare(1, 5, 101, 5) == 1);
	hits = retailBurstHits({70, 70}, 3, 100, always);
	CHECK(hits == (vector<int>{2, 1}));
	// Rolls: trunc(rand * 100) < c
	int calls = 0;
	auto alternate = [&]() { return (calls++ % 2) ? 0.5f : 0.1f; };
	hits = retailBurstHits({40}, 4, 100, alternate); // k = trunc(40 * 4 / 100 + 0.5) = 2
	CHECK(hits == (vector<int>{1}));

	// Shotgun cone damage: 2.5 - 2 d / range, clamped [0.2, 2.5]
	CHECK_NEAR(retailConeDamageMultiplier(0.0f, 14.0f), 2.5f, 1e-6f);
	CHECK_NEAR(retailConeDamageMultiplier(7.0f, 14.0f), 1.5f, 1e-6f);
	CHECK_NEAR(retailConeDamageMultiplier(14.0f, 14.0f), 0.5f, 1e-6f);
	CHECK_NEAR(retailConeDamageMultiplier(28.0f, 14.0f), 0.2f, 1e-6f);
	g_passed++; printf("  PASS\n"); }

// world10: ambient overlay scheduling, ladder climb speed, blood decal sort boxes, blood fx
// replication id, armour by race
static int s_world10_rand = 0;
static int world10Rand() { return s_world10_rand; }

static void testWorld10RetailWorld() {
	printf("World10 overlays, climb speed, blood sorting, armour by race...\n");
	using namespace game;
	using retail_media::EnvMusicScheduler;
	using Act = EnvMusicScheduler::Action;

	// BOS.exe 0x4f4600: the base track starts at once; overlays play over it every 10..20 s
	// (0x71ccc0 channel -2: a sample, not the music stream); 240..540 s of silence after it
	EnvMusicScheduler env;
	int idx = -1, variant = 0;
	s_world10_rand = 16384; // uniform(lo, hi) == (lo + hi) / 2
	CHECK(env.update(1.0, false, 3, world10Rand, idx, variant) == Act::start_base);
	CHECK(variant == 1);
	env.onBaseStarted(1.0, world10Rand);
	CHECK(std::abs(env.overlay_due - 16.0) < 1e-6);
	CHECK(env.update(10.0, true, 3, world10Rand, idx, variant) == Act::none);
	s_world10_rand = 5; // 5 % 3 == 2
	CHECK(env.update(17.0, true, 3, world10Rand, idx, variant) == Act::play_overlay);
	CHECK(idx == 2 && env.last_overlay == 2);
	// The overlay does not stop the base: the scheduler keeps reporting it as playing
	CHECK(env.update(17.5, true, 3, world10Rand, idx, variant) == Act::none);
	// No overlays declared: none are played
	EnvMusicScheduler bare;
	bare.onBaseStarted(0.0, world10Rand);
	CHECK(bare.update(100.0, true, 0, world10Rand, idx, variant) == Act::none);
	// The stream stops: silence, then the next variant
	s_world10_rand = 0;
	CHECK(env.update(200.0, false, 3, world10Rand, idx, variant) == Act::none);
	CHECK(std::abs(env.next_base - 440.0) < 1e-6);
	CHECK(env.update(300.0, false, 3, world10Rand, idx, variant) == Act::none);
	s_world10_rand = 1;
	CHECK(env.update(441.0, false, 3, world10Rand, idx, variant) == Act::start_base);
	CHECK(variant == 2);

	// Climb speed: the per-entry movement of StandClimbup / StandClimbdown against StandWalk
	auto near = [](float a, float b) { return std::abs(a - b) < 1e-3f; };
	CHECK(near(climbSpeedFactor("characters/LeatherMale", true), 0.5714f));
	CHECK(near(climbSpeedFactor("characters/Mutant", true), 0.5714f));
	CHECK(near(climbSpeedFactor("characters/Mutant", false), 0.3810f));
	CHECK(near(climbSpeedFactor("characters/RaiderMaleHuge", true), 0.5714f)); // retail bug E2 fixed (0.0571)
	CHECK(climbSpeedFactor("characters/Pipboy", false) > climbSpeedFactor("characters/Pipboy", true));
	CHECK(near(climbSpeedFactor("no such sprite", true), 0.5714f));

	// Blood decals: a zero-height box on the floor, spanning the floor area of the sprite rect
	FBox pool = BloodFx::renderBox(BloodFx::Kind::pool, IRect(-12, -6, 12, 6));
	CHECK(pool.min().y == 0.0f && pool.max().y == 0.0f);
	CHECK(pool.width() > 1.0f && pool.depth() > 1.0f);
	CHECK(near(pool.center().x, 0.0f) && near(pool.center().z, 0.0f));
	FBox spurt = BloodFx::renderBox(BloodFx::Kind::spurt, IRect(-12, -6, 12, 6));
	CHECK(spurt.height() > 0.0f);
	// Replicated to MP clients as its own message
	CHECK(MessageId::blood_fx != MessageId::sound && toString(MessageId::blood_fx) == Str("blood_fx"));

	// Armour by race (locale race.txt: mutants cannot wear human armour, deathclaws no armour):
	// BOS.exe 0x628980 builds the sprite from race + armour type, Actor_armours lists the pairs
	CHECK(retail::hasActorArmour("mutant", "mutant_armour"));
	CHECK(!retail::hasActorArmour("mutant", "leather_armour"));
	CHECK(!retail::hasActorArmour("mutant", "power_armour"));
	CHECK(!retail::hasActorArmour("male", "mutant_armour"));
	CHECK(!retail::hasActorArmour("deathclaw", "leather_armour"));
	CHECK(!retail::hasActorArmour("dog", "leather_armour"));
	CHECK(retail::hasActorArmour("female", "power_armour"));
	g_passed++; printf("  PASS\n"); }

// combat10: 0x61bbc0 surface distance, clock light, Spray / Radial, squad radiation levels
static void testCombat10Rules() {
	printf("testCombat10Rules\n");
	using namespace game;
	// 0x61bbc0: centre distance - (bbox x + z) / 16 per entity, at least 0.001
	CHECK(retailBBoxRadiusTiles(3, 3) == 0.375f && retailBBoxRadiusTiles(2, 2) == 0.25f);
	CHECK(std::abs(retailSurfaceDistanceTiles(4.0f * 4.0f, 0.625f) - 3.375f) < 1e-5f);
	CHECK(retailSurfaceDistanceTiles(0.0f, 0.625f) == 0.001f);
	CHECK(std::abs(retailHitDistance(8.0f, 0.5f) - 2.25f) < 1e-5f);
	// Close bonus trunc(30 (1 - d/6)): Mick + Farsight at 1, 2, 3, 4 tiles -> 27, 19, 12, 4
	const int close[4] = {27, 19, 12, 4};
	for(int t = 1; t <= 4; t++)
		CHECK(retailCloseBonus(t * 4.0f) == float(close[t - 1]));
	// Bigger units (two 4x4 mutants, r 1.0) get more bonus at the same centre distance
	CHECK(retailCloseBonus(8.0f, 1.0f) == 22.0f);
	// Range penalty trunc(4 d - L K PE): PE5 Short at 10 tiles = trunc(56.25 - 40) = 16
	CHECK(retailRangePenalty(40.0f, 5, RetailRangeClass::short_range) == 16.0f);
	// R4.3 light (retail_light.h; the lab saves: 3 Jan 2197 from 11:52, 4 Jan after midnight):
	// night 0.527 (moon 3) -> hit 20, dawn 06:21 -> 28, dusk 17:21 -> 24, day 39
	auto light_at = [](int h, int m) {
		return retailLightLevel(retailTimeOfDay(retailClockMs(h < 11 ? 4 : 3, h, m)), false,
								float3());
	};
	CHECK(retailRangePenalty(40.0f, 5, RetailRangeClass::short_range, light_at(0, 21)) == 35.0f);
	auto hit_at = [&](int h, int m) {
		HitChanceParams p;
		p.skill = 77;
		p.target_ac = 22;
		p.distance = 40.0f;
		p.light = light_at(h, m);
		return retailHitChance(p);
	};
	CHECK(hit_at(0, 21) == 20 && hit_at(5, 21) == 20 && hit_at(18, 21) == 20);
	CHECK(hit_at(6, 21) == 28 && hit_at(17, 21) == 24);
	CHECK(hit_at(7, 21) == 39 && hit_at(11, 52) == 39 && hit_at(16, 21) == 39);
	// Spray chance cap 70, close-friend skip within sqrt(6) surface tiles
	CHECK(retailSprayChance(95) == 70 && retailSprayChance(40) == 40);
	CHECK(retailCloseFriendSkipped(true, false, 2.4f) && !retailCloseFriendSkipped(true, false, 2.5f));
	CHECK(!retailCloseFriendSkipped(true, true, 1.0f) && !retailCloseFriendSkipped(false, false, 1.0f));
	CHECK(parseRetailSpread("Spray") == RetailSpread::spray && retailInFireCone(RetailSpread::spray, 0.16f));
	CHECK(retailInFireCone(RetailSpread::radial, 0.9f));
	// Natural healing with a negative healRate: HP = trunc(HP + (hr + 0.5) t)
	CHECK(retail::naturalHealLoss(20, -1, 1.0) == 1);  // trunc(19.5)
	CHECK(retail::naturalHealLoss(20, -10, 1.0) == 10); // trunc(10.5)
	CHECK(retail::naturalHealLoss(20, 2, 1.0) == 0);
	// Squad radiation levels: modifiers of table 0x8a9110 as one effect, swapped on a change
	struct Host : RetailEffectHost {
		int hp = 50;
		int hitPoints() const override { return hp; }
		void adjustHP(int d) override { hp += d; }
		float random() override { return 0.5f; }
	} host;
	SoldierRPG rpg;
	rpg.str = 6;
	rpg.agi = 7;
	rpg.end = 6;
	rpg.radiation = 50;
	CHECK(syncRadiationEffects(rpg, host) == -1 && rpg.timed_effects.empty());
	rpg.radiation = 250; // level 2: ST -1, AG -1, healRate -3
	CHECK(syncRadiationEffects(rpg, host) == 2);
	CHECK(rpg.str == 5 && rpg.agi == 6 && timedEffectMod(rpg, "healRate") == -3);
	CHECK(radiationEffectLevel(rpg) == 2 && syncRadiationEffects(rpg, host) == -1);
	rpg.radiation = 1000; // level 5
	CHECK(syncRadiationEffects(rpg, host) == 5);
	CHECK(rpg.str == 0 || rpg.str == 1); // 6 - 6, clamped by the racial minimum
	CHECK(rpg.end == 1 && timedEffectMod(rpg, "healRate") == -10);
	CHECK(deserializeTimedEffects(serializeTimedEffects(rpg.timed_effects)).size() == 1);
	rpg.radiation = 0;
	CHECK(syncRadiationEffects(rpg, host) == 0);
	CHECK(rpg.str == 6 && rpg.agi == 7 && rpg.end == 6 && rpg.timed_effects.empty());
	g_passed++; printf("  PASS\n"); }

static void testAi11ControllerMoves() {
	printf("[TEST] ai11: controller wander steps, waypoints, follow slots, target score...\n");
	using namespace game;
	auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
	// 0x52bc40: a 12-tile leg with Mobility 3 is cut to 3 / 9 of it, weight 0.3
	float v1[3] = {12, 0, 0};
	auto st = aiControllerStep(v1, 3, true);
	CHECK(near(st.fraction, 3.0f / 9.0f) && near(st.weight, 0.3f));
	// Mobility >= 9 or a leg < 5 tiles: the whole way, weight 1
	CHECK(near(aiControllerStep(v1, 9, true).fraction, 1.0f) &&
		  near(aiControllerStep(v1, 9, true).weight, 1.0f));
	float v2[3] = {4, 0, 0};
	CHECK(near(aiControllerStep(v2, 2, true).fraction, 1.0f));
	// a height difference over 1 tile: the whole way, weight Mobility * 0.1
	float v3[3] = {12, 2, 0};
	CHECK(near(aiControllerStep(v3, 4, true).fraction, 1.0f) &&
		  near(aiControllerStep(v3, 4, true).weight, 0.4f));
	// outside the Working Zone the step is the whole leg
	CHECK(near(aiControllerStep(v1, 3, false).fraction, 1.0f) &&
		  near(aiControllerStep(v1, 3, false).weight, 0.3f));
	// 0x5322d0: a third of the leg, 2..6 tiles
	CHECK(near(aiWaypointArrivalRadius(3.0f), 2.0f) && near(aiWaypointArrivalRadius(12.0f), 4.0f) &&
		  near(aiWaypointArrivalRadius(30.0f), 6.0f));
	// 0x51c486: run above weight 7 (Group Move / Follow catching up), MTP > 8 or turn-based
	CHECK(aiWanderRuns(10.0f, 0, false) && !aiWanderRuns(1.0f, 8, false) &&
		  aiWanderRuns(1.0f, 9, false) && aiWanderRuns(0.3f, 0, true));
	// 0x52b920: Stationary with MTP > 8 never moves
	CHECK(!aiControllerCanMove(true, 9) && aiControllerCanMove(true, 8) &&
		  aiControllerCanMove(false, 10));
	// 0x52b5b0: waypoint Pause Time, else 20 - 2 * Mobility; Stationary ignores pauses
	CHECK(near(aiWanderWaitSeconds(false, 5, false, 0.5f, 4.0f), 4.0f));
	CHECK(near(aiWanderWaitSeconds(false, 5, false, 0.5f, 0.0f), 10.0f));
	CHECK(near(aiWanderWaitSeconds(true, 5, true, 0.5f, 4.0f), 2.0f));
	// 0x532b40: random entry of the Next Waypoint List, -1 when empty
	int next[4] = {0, 1, 3, 4};
	CHECK(aiNextWaypoint(next, 4, 0.0f) == 0 && aiNextWaypoint(next, 4, 0.6f) == 3 &&
		  aiNextWaypoint(next, 4, 0.999f) == 4 && aiNextWaypoint(next, 0, 0.5f) == -1);
	// 0x5326e0: slot 0 behind, even slots right, odd slots left
	CHECK(aiFormationSide(0) == 0.0f && aiFormationSide(1) == -2.0f &&
		  aiFormationSide(2) == 2.0f && aiFormationSide(3) == -4.0f);
	// 0x5206f0: hostile only; nearer, more hostile and Kill Unit targets score higher
	CHECK(aiTargetScore(5.0f, 0, 1.0f, false, true) == 0.0f);
	float base = aiTargetScore(0.0f, -10, 1.0f, false, true);
	CHECK(near(base, 0.1f / 3.0f + 0.5f + 1.0f));
	CHECK(aiTargetScore(10.0f, -10, 1.0f, false, true) < base);
	CHECK(near(aiTargetScore(0.0f, -10, 1.0f, false, false), base * 0.25f));
	CHECK(near(aiTargetScore(0.0f, -10, 1.0f, true, true), base + 10.0f));
	CHECK(aiTargetScore(0.0f, -10, 1.0f, false, true) > aiTargetScore(0.0f, -2, 1.0f, false, true));
	// 0x531b10: + 0.1 per repeated event up to 1.5
	CHECK(near(aiThreatRecordValue(1), 1.0f) && near(aiThreatRecordValue(3), 1.2f) &&
		  near(aiThreatRecordValue(20), 1.5f));
	// Attack: heal past half HP with 30 %; hold fire after a dodge without line of fire
	CHECK(aiAttackHeals(40, 100, 0.2f) && !aiAttackHeals(40, 100, 0.3f) &&
		  !aiAttackHeals(60, 100, 0.0f));
	CHECK(aiAttackHoldsFire(true, false, 5, AITactic::hold) &&
		  !aiAttackHoldsFire(true, false, 5, AITactic::advance) &&
		  !aiAttackHoldsFire(true, true, 5, AITactic::hold) &&
		  !aiAttackHoldsFire(false, false, 5, AITactic::hold) &&
		  !aiAttackHoldsFire(true, false, 10, AITactic::hold));
	// converter: "aggression mtp communicate mobility type group rand tag"
	bool group = false, rand_move = false;
	string tag;
	Actor::parseRetailAIMove("10 0 10 4 Waypoints 1 0 WP Fleeing Cows", group, rand_move, tag);
	CHECK(group && !rand_move && tag == "WP Fleeing Cows");
	Actor::parseRetailAIMove("10 0 10 10 Stationary", group, rand_move, tag);
	CHECK(!group && !rand_move && tag.empty());
	Actor::parseRetailAIMove("10 0 10 10 Follow 0 1 ", group, rand_move, tag);
	CHECK(!group && rand_move && tag.empty());
	g_passed++; printf("  PASS\n"); }

static void testMp10SneakSkillsXp() {
	printf("testMp10SneakSkillsXp\n");
	// MP sneak (0x5a2120 / 0x54544f): the same deterministic range, doubled in MP
	SneakDetectParams sp;
	sp.sneak = 60;
	sp.observer_per = 6;
	float r = retailSneakDetectRange(sp);
	sp.multiplayer = true;
	CHECK_NEAR(retailSneakDetectRange(sp), 2.0f * r, 1e-3f);
	CHECK(retailSneakDetected(sp, 1.5f * r) && !retailSneakDetected(sp, 2.0f * r + 0.1f));
	sp.multiplayer = false;
	CHECK(!retailSneakDetected(sp, 1.5f * r));
	// Still the 60-tile observer cut-off, and running without Silent Running fails at once
	sp.multiplayer = true;
	sp.running = true;
	CHECK(retailSneakDetected(sp, 59.0f) && !retailSneakDetected(sp, 61.0f));

	// MP XP (net.allowXP): a soldier starts the game at the sheet's level
	auto st = DeathMatchServer::newMpXpState(retail::xpForLevel(3));
	CHECK(st.level == 3 && st.gained == 0 && st.level_hp == 0);
	auto st1 = DeathMatchServer::newMpXpState(0);
	CHECK(st1.level == 1);
	SoldierRPG sheet;
	sheet.end = 6;
	// Not enough for a level: XP only
	CHECK(DeathMatchServer::applyMpXP(st1, sheet, retail::xpForLevel(2) - 1) == 0);
	CHECK(st1.level == 1 && st1.level_hp == 0);
	// Crossing level 2 and 3 at once: two level-ups, retail HP per level each
	int to_l3 = retail::xpForLevel(3) - st1.xp;
	CHECK(DeathMatchServer::applyMpXP(st1, sheet, to_l3) == 2);
	CHECK(st1.level == 3);
	CHECK(st1.level_hp == 2 * retail::hpPerLevel(6, false, 0));
	CHECK(st1.skill_points > 0);
	CHECK(st1.gained == retail::xpForLevel(3));
	// Kill XP: an MP soldier's XP Reward is 0, so max(0, 1) x 2^((level - 1) / 4)
	CHECK(SinglePlayerMode::retailKillXP(0, 0) == 1);
	CHECK(SinglePlayerMode::retailKillXP(0, retail::xpForLevel(5)) == 2);

	// MP equip HAND 1 / HAND 2 hold any item (a kit in a hand: 0x548474 uses the hand item)
	CustomSoldierDef kit;
	kit.items = {"entities/weapons/Rifles/ak47Rifle.ent", "entities/items/Enhancers/firstAidKit.ent"};
	kit.explicit_hands = true;
	kit.hands[0] = 0;
	kit.hands[1] = 1;
	if(mpItemProto(kit.items[0]).isValid() && mpItemProto(kit.items[1]).isValid()) {
		// Only with the protos loaded (data converted)
		CustomSoldierDef premade = kit;
		premade.explicit_hands = false;
		auto hands = mpSoldierHands(premade);
		CHECK(hands[0] == 0 && hands[1] == -1); // default: the weapons
		hands = mpSoldierHands(kit);
		CHECK(hands[0] == 0 && hands[1] == 1);
		ActorInventory inv = mpSoldierInventory(kit, "male");
		CHECK(!inv.handEmpty(1) && inv.handItem(1).type() == ItemType::other);
		CHECK(inv.findSkillToolHand("firstAid") == 1);
	} else {
		printf("  hand inventory checks skipped: protos not loaded\n");
	}
	auto saver = memorySaver();
	saveSoldier(saver, kit);
	auto loader = memoryLoader(saver.data());
	CustomSoldierDef got;
	loadSoldier(loader, got);
	CHECK(got.explicit_hands && got.hands[0] == 0 && got.hands[1] == 1);
	mpEraseSoldierItem(got, 0); // the rifle goes: HAND 1 empty, the kit index shifts
	CHECK(got.hands[0] == -1 && got.hands[1] == 0 && got.items.size() == 1);
	g_passed++; printf("  PASS\n"); }
// items9: retail per-instance item state and the hand AP cost (data-backed checks: sp_test --items)
static void testItems9ItemStateAndHands() {
	printf("testItems9ItemStateAndHands\n");
	ItemState plain, tagged;
	tagged.tagged = true;
	CHECK(plain.empty() && !tagged.empty() && !(plain == tagged));
	ItemState kit;
	kit.uses_left = 3;
	CHECK(!kit.empty());
	ItemState broken;
	broken.broken = true;
	CHECK(!broken.empty() && !(broken == plain));

	// Moving an item into a hand: ActionTypes "equip" 2 AP, Quick Pockets halves it (perk.txt)
	SoldierRPG rpg;
	CHECK(SinglePlayerMode::handMoveAPCost(&rpg) == 2.0f);
	rpg.perks.push_back("Quick Pockets");
	CHECK(SinglePlayerMode::handMoveAPCost(&rpg) == 1.0f);
	CHECK(ActorInventory::num_hands == 2);
	g_passed++;
	printf("  PASS\n");
}

// mp11: retail steal (0x559920), Tight Nuts repair (0x579adc), MP level-up spending
static void testMp11StealRepairLevelUp() {
	printf("testMp11StealRepairLevelUp\n");
	// Difficulty: trunc(PE * 0.1 * Steal) + trunc(2 * n * max(W / n, 0.1)) + 25 facing
	RetailStealParams p;
	p.victim_per = 6;
	p.victim_steal = 45;			   // 27
	p.stack_weight = 3.0f;			   // 2 * 1 * 3 = 6
	CHECK(retailStealDifficulty(p) == 33);
	p.stack_count = 10;
	p.stack_weight = 0.5f;			   // 0.05 per item -> 0.1 floor: 2 * 10 * 0.1 = 2
	CHECK(retailStealDifficulty(p) == 29);
	p.facing_angle = 90.0f;			   // the victim faces the thief
	CHECK(retailStealDifficulty(p) == 54);
	p.facing_angle = 89.0f;
	CHECK(retailStealDifficulty(p) == 29);
	p.pickpocket = true;			   // Pickpocket: no weight and no facing term
	p.facing_angle = 180.0f;
	CHECK(retailStealDifficulty(p) == 27);
	p.thief_sneaking = true;		   // -25
	CHECK(retailStealDifficulty(p) == 2);
	p.victim_knocked_down = true;	   // -20
	CHECK(retailStealDifficulty(p) == -18);
	p.victim_out = true;			   // -100 instead of -20
	CHECK(retailStealDifficulty(p) == -98);
	// Roll: min(skill - diff, 95) - rand%100 < 0 fails; a 95 cap even against -98
	CHECK(retailStealSucceeds(50, 20, 30) && !retailStealSucceeds(50, 20, 31));
	CHECK(retailStealSucceeds(80, -98, 95) && !retailStealSucceeds(80, -98, 96));
	// Bluff Master: CH >= trunc(max(CH + 1, 10) * rand15 / 32768)
	CHECK(retailBluffMasterRoll(5, 0) && retailBluffMasterRoll(5, 19660)); // trunc(5.9998) = 5
	CHECK(!retailBluffMasterRoll(5, 22000));	 // trunc(10 * 0.671) = 6 > 5
	CHECK(retailBluffMasterRoll(10, 32767));	 // trunc(11 * 0.99997) = 10
	// Caught (0x502200, 5): alignment above 3 halves, then -5, clamped to -10..10
	CHECK(retailStealCaughtAlignment(10) == 0);
	CHECK(retailStealCaughtAlignment(3) == -2);
	CHECK(retailStealCaughtAlignment(-8) == -10);
	CHECK(retail_steal_xp == 15); // bug S11: for a completed steal (retail: a failed take)

	// Repair on a Tight Nuts unit: (int)(skill * 0.5)
	CHECK(retailRepairSkill(75, true) == 37 && retailRepairSkill(75, false) == 75);

	// MP level-up spending on the game sheet (char screen DONE)
	CustomSoldierDef def;
	def.skills[0] = 50;
	def.tag_skills = {1};
	def.skills[1] = 50;
	int skp = retail::skillPointCost(50) * 2, pp = 0;
	CHECK(DeathMatchServer::applyMpLevelUp(def, skp, pp, 3, 0, 0, {}));
	CHECK(def.skills[0] == 51);
	CHECK(DeathMatchServer::applyMpLevelUp(def, skp, pp, 3, 0, 1, {}));
	CHECK(def.skills[1] == 52); // tagged: +2 per point
	CHECK(skp == 0 && !DeathMatchServer::applyMpLevelUp(def, skp, pp, 3, 0, 0, {}));
	CHECK(!DeathMatchServer::applyMpLevelUp(def, skp, pp, 3, 0, 99, {}));
	// No perk point, no perk; an unknown perk is refused without spending the point
	CHECK(!DeathMatchServer::applyMpLevelUp(def, skp, pp, 3, 1, -1, "Bluff Master"));
	pp = 1;
	CHECK(!DeathMatchServer::applyMpLevelUp(def, skp, pp, 3, 1, -1, "No Such Perk") && pp == 1);
	// Tag skills go over the net with the sheet
	auto saver = memorySaver();
	saveSoldier(saver, def);
	auto loader = memoryLoader(saver.data());
	CustomSoldierDef got;
	loadSoldier(loader, got);
	CHECK(got.tag_skills.size() == 1 && got.tag_skills[0] == 1 && got.skills[1] == 52);
	g_passed++; printf("  PASS\n"); }

// combat10: attack with the other hand (useHand1 / useHand2) and in-flight burst rounds survive
// the attack order's save / load
static void testCombat10HandAttackOrder() {
	printf("testCombat10HandAttackOrder\n");
	AttackOrder order(AttackMode::burst, float3(1, 2, 3));
	order.m_hand = 1;
	order.m_restore_hand = 0;
	order.m_retail_rounds.resize(2);
	order.m_retail_rounds[1].damage_mod = 0.5f;
	auto saver = memorySaver();
	order.save(saver);
	auto loader = memoryLoader(saver.data());
	Order *loaded = new AttackOrder(loader);
	CHECK(loaded->typeId() == OrderTypeId::attack);
	if(loaded) {
		auto *att = static_cast<AttackOrder *>(loaded);
		CHECK(att->m_hand == 1 && att->m_restore_hand == 0);
		CHECK(att->m_retail_rounds.size() == 2);
		CHECK(att->m_retail_rounds.size() == 2 && att->m_retail_rounds[1].damage_mod == 0.5f);
		delete loaded;
	}
	AttackOrder plain(none, float3(0, 0, 0));
	auto saver2 = memorySaver();
	plain.save(saver2);
	auto loader2 = memoryLoader(saver2.data());
	Order *loaded2 = new AttackOrder(loader2);
	CHECK(static_cast<AttackOrder *>(loaded2)->m_hand == -1);
	delete loaded2;
	g_passed++; printf("  PASS\n"); }

static void testAi12TargetWeaponsHealing() {
	printf("testAi12TargetWeaponsHealing\n");
	using namespace game;
	// 0x5203c0: +0x21b set, rand >= 0.5, Attack floor down: target dropped
	CHECK(aiTargetUpdateDropsTarget(true, 0.5f, false));
	CHECK(!aiTargetUpdateDropsTarget(true, 0.49f, false));
	CHECK(!aiTargetUpdateDropsTarget(true, 0.9f, true));
	CHECK(!aiTargetUpdateDropsTarget(false, 0.9f, false));
	// 0x505880: one-way alignment, row = own team; "No Team" -10
	FactionRelations rel;
	rel.setTeams({"No Team", "BOS", "Raiders", "Tribals"},
				 {{0, 0, 0, 0}, {0, 10, -10, 5}, {0, -10, 10, -3}, {0, 2, 4, 10}}, 1);
	CHECK(rel.alignmentTowards(2, 3) == -3 && rel.alignmentTowards(3, 2) == 4);
	CHECK(rel.alignmentTowards(0, 2) == -10 && rel.alignmentTowards(2, 0) == -10);
	CHECK(rel.alignment(2, 3) == -3); // the lower direction (hostility test) is unchanged
	// 0x520ac0 hand swap, Cyborg General threshold, burst friendly-fire terms
	CHECK(aiSwapsHands(false, true, 20.0f, 1.0f, 0.9f));
	CHECK(!aiSwapsHands(true, true, 20.0f, 30.0f, 0.0f));
	CHECK(aiSwapsHands(true, true, 1.0f, 20.0f, 0.9f));
	CHECK(aiSwapsHands(true, true, 1.0f, 1.0f, 0.29f) && !aiSwapsHands(true, true, 1.0f, 1.0f, 0.3f));
	CHECK(!aiSwapsHands(true, false, 1.0f, 20.0f, 0.0f));
	CHECK(aiGeneralModeThreshold(0.05f, 0.0f) == 0 && aiGeneralModeThreshold(0.5f, 0.0f) == 1);
	CHECK(aiGeneralModeThreshold(0.5f, 0.99f) == 3 && aiGeneralModeThreshold(0.5f, 0.6f) == 2);
	CHECK(aiBurstFireTerm(-10, 50) == 50.0f && aiBurstFireTerm(10, 30) == -30.0f);
	// 0x5c5210: only instant hitPoints consumables; HP fraction after use, else 1 - overflow
	CHECK(aiHealItemValue(false, 66, 66, 10, 100) == 0.0f); // super stimpak: no instant roll
	CHECK(std::abs(aiHealItemValue(true, 5, 20, 50, 100) - 0.62f) < 1e-5f);
	CHECK(std::abs(aiHealItemValue(true, 5, 20, 90, 100) - 0.98f) < 1e-5f);
	CHECK(std::abs(aiHealItemValue(true, 150, 150, 50, 100) - 0.9f) < 1e-5f);
	CHECK(ai_waypoint_door_radius_tiles == 3.0f);
	g_passed++; printf("  PASS\n"); }

// light11: retail light model (retail_light.h, BOS.exe 0x4f2e40 / 0x4f2770 / 0x59cc50)
static void testLight11RetailLightModel() {
	printf("testLight11RetailLightModel\n");
	auto open_light = [](int day, int h, int m) {
		return retailLightLevel(retailTimeOfDay(retailClockMs(day, h, m)), false, float3());
	};
	// Clock: 0 = 1 Jan 2197 06:29; campaign day 155 = 4 Jun
	CHECK(retailClockMs(1, 6, 29) == 0);
	auto date = retailClockDate(retailClockMs(155, 23, 32));
	CHECK(date.year == 2197 && date.month == 6 && date.day == 4 && date.hour == 23 &&
		  date.minute == 32);
	// January: sunrise 06:00, night from 18:00, dawn to 06:25, dusk from 17:15
	auto tod = [](int day, int h, int m) { return retailTimeOfDay(retailClockMs(day, h, m)); };
	CHECK(tod(4, 5, 59).flags & retail_tod_night);
	CHECK(tod(4, 6, 21).flags & retail_tod_dawn && tod(4, 6, 21).isDay());
	CHECK(!(tod(4, 6, 30).flags & retail_tod_dawn));
	CHECK(tod(3, 17, 21).flags & retail_tod_dusk && tod(3, 17, 21).isDay());
	CHECK(tod(3, 18, 1).flags & retail_tod_night);
	CHECK(tod(4, 0, 21).moon == 3 && tod(155, 23, 32).moon == 1);
	// FINDINGS R4.3 (3 / 4 Jan): night 0.527, dawn 0.712, dusk 0.626, day 1
	CHECK(std::abs(open_light(4, 0, 21) - 0.5266f) < 5e-4f);
	CHECK(open_light(4, 0, 21) > 0.506f && open_light(4, 0, 21) <= 0.531f);
	CHECK(std::abs(open_light(4, 6, 21) - 0.7118f) < 5e-4f);
	CHECK(std::abs(open_light(3, 17, 21) - 0.6255f) < 5e-4f);
	CHECK(open_light(3, 11, 52) == 1.0f);
	// R3.5 random encounter (4 Jun 23:32, moon 1): 0.45
	CHECK(std::abs(open_light(155, 23, 32) - 0.4513f) < 5e-4f);
	// Shadow: (C + 2 k C) / 3, k = 0.5 + 0.1 (4 - moon) at night
	auto night = tod(4, 0, 21);
	CHECK(std::abs(night.sun_factor - 0.6f) < 1e-6f);
	CHECK(std::abs(retailLightLevel(night, true, float3()) - 0.5266f * 2.2f / 3.0f) < 1e-3f);
	// Cloudy (w = month * year * day % 7 >= 5, hours divisible by 2, 3 or 5): x 0.7
	// 6 Jan: 1 * 2197 * 6 % 7 = 1; 5 Jan: 10985 % 7 = 2; 8 Jan: 17576 % 7 = 6
	CHECK(tod(8, 12, 0).flags & retail_tod_cloudy && !(tod(8, 7, 0).flags & retail_tod_cloudy));
	CHECK(std::abs(open_light(8, 12, 0) - 1.0f) < 1e-6f); // 0.7 x 2.94 / 2 still > 1
	CHECK(std::abs(tod(8, 12, 0).sun_factor - 0.65f) < 1e-6f);
	// Map start hour (0x4f2c80): forward to the hour, minutes kept, + 24 h when past it
	i64 c = retailClockMs(3, 11, 52);
	CHECK(retailClockDate(retailClockAtHour(c, 23)).hour == 23);
	CHECK(retailClockDate(retailClockAtHour(c, 23)).day == 3);
	CHECK(retailClockDate(retailClockAtHour(c, 9)).day == 4);
	CHECK(retailClockDate(retailClockAtHour(c, 9)).minute == 52);
	CHECK(retailClockAtHour(c, 11) == c);
	CHECK(retailClockDate(retailMpClock(3)).hour == 3 && retailMpClock(6) == 0);
	// Start hour < 0 (MissionZ08): no time-of-day colours
	CHECK(retailLightLevel(retailTimeOfDay(c, true), false, float3()) == 0.0f);

	// Point lights (0x59cc50): m10's fire-falloff light (Color1, radius 12) 0.75 / 5.25 tiles
	// from the target at night: 0.962 (hit 38); 18 tiles away: none
	RetailPointLight fire;
	fire.pos = float3(100.0f, 10.0f, 100.0f);
	fire.radius = 48.0f;
	fire.color1 = float3(0.638462f, 0.400757f, 0.044201f);
	float3 target = fire.pos + float3(3.0f, 0.0f, 21.0f);
	float3 lit = fire.colorAt(target, 0.0);
	CHECK(std::abs(retailLightLevel(night, false, lit) - 0.962f) < 1e-3f);
	CHECK(fire.colorAt(fire.pos + float3(0.0f, 0.0f, 49.0f), 0.0) == float3());
	// High / Low Bound
	RetailPointLight bounded = fire;
	bounded.high_bound = 8.0f;
	CHECK(bounded.colorAt(fire.pos + float3(0.0f, 9.0f, 0.0f), 0.0) == float3());
	CHECK(bounded.colorAt(fire.pos + float3(0.0f, 7.0f, 0.0f), 0.0) != float3());
	bounded.low_bound = 4.0f;
	CHECK(bounded.colorAt(fire.pos - float3(0.0f, 5.0f, 0.0f), 0.0) == float3());
	// Arc: lit only within arc / 2 of the facing
	RetailPointLight spot = fire;
	spot.use_arc = true;
	spot.arc = 90;
	spot.arc_dir = float3(1.0f, 0.0f, 0.0f);
	CHECK(spot.colorAt(fire.pos + float3(10.0f, 0.0f, 5.0f), 0.0) != float3());
	CHECK(spot.colorAt(fire.pos + float3(5.0f, 0.0f, 10.0f), 0.0) == float3());
	// Color2: lerp(Color2, Color1, f)
	RetailPointLight two = fire;
	two.use_color2 = true;
	two.color2 = float3(1.0f, 1.0f, 1.0f);
	CHECK(distance(two.colorAt(fire.pos, 0.0), fire.color1) < 1e-6f); // f = 1
	CHECK(distance(two.colorAt(fire.pos + float3(0.0f, 0.0f, 24.0f), 0.0),
				   (two.color2 + (fire.color1 - two.color2) * 0.75f) * 0.75f) < 1e-5f);
	// Intensity string: letter c scales by 1 - (c - 'a') x 0.04, one letter per rate ms
	RetailPointLight flicker = fire;
	flicker.intensity = "az";
	flicker.rate_ms = 100;
	CHECK(flicker.colorAt(fire.pos, 0.05) == fire.color1);
	CHECK(flicker.colorAt(fire.pos, 0.15) == float3());
	CHECK(flicker.colorAt(fire.pos, 0.25) == fire.color1); // repeating
	flicker.repeating = false;
	CHECK(flicker.colorAt(fire.pos, 0.25) == float3());
	// Night Only lamps burn at night, dawn and dusk
	CHECK(tod(4, 0, 21).lampsOn() && tod(4, 6, 21).lampsOn() && !tod(3, 11, 52).lampsOn());
	RetailMapLighting map;
	RetailPointLight lamp = fire;
	lamp.on = false;
	lamp.night_only = true;
	map.lights.push_back(lamp);
	CHECK(retailLightAt(nullptr, map, retailClockMs(3, 11, 52), target, 0.0) == 1.0f);
	CHECK(std::abs(retailLightAt(nullptr, map, retailClockMs(4, 0, 21), target, 0.0) - 0.962f) <
		  1e-3f);
	map.lights[0].night_only = false;
	CHECK(std::abs(retailLightAt(nullptr, map, retailClockMs(4, 0, 21), target, 0.0) - 0.5266f) <
		  5e-4f);
	// <retail_lighting> round trip
	map.has_start_hour = true;
	map.start_hour = 23;
	map.lights[0] = flicker;
	XmlDocument doc;
	map.save(doc.addChild("retail_lighting"));
	RetailMapLighting loaded;
	loaded.load(doc.child("retail_lighting"));
	CHECK(loaded.valid && loaded.has_start_hour && loaded.start_hour == 23);
	CHECK(loaded.lights.size() == 1 && loaded.lights[0].intensity == "az" &&
		  loaded.lights[0].rate_ms == 100 && !loaded.lights[0].repeating &&
		  loaded.lights[0].radius == 48.0f);
	g_passed++;
	printf("  PASS\n");
}

// light11: item "xpflag" (byte +0x189): repair XP once per item, saved with the item state
static void testLight11RepairXpFlag() {
	printf("testLight11RepairXpFlag\n");
	ItemState plain, flagged;
	flagged.xp_flag = true;
	CHECK(plain.empty() && !flagged.empty() && !(plain == flagged));
	ProtoIndex proto = mpItemProto("entities/weapons/Rifles/ak47Rifle.ent");
	if(!proto.isValid()) {
		printf("  item checks skipped: protos not loaded\n");
		g_passed++;
		printf("  PASS\n");
		return;
	}
	Item item(proto);
	item.setBroken(true);
	item.setXpFlag(true);
	auto saver = memorySaver();
	item.saveStateBin(saver);
	auto loader = memoryLoader(saver.data());
	Item copy(proto);
	copy.loadStateBin(loader);
	CHECK(copy.xpFlag() && copy.isBroken());
	CHECK(item.stateString().find('x') != string::npos);
	Item parsed(proto);
	CHECK(parsed.parseStateString(item.stateString()) && parsed.xpFlag() && parsed.isBroken());
	XmlDocument doc;
	auto node = doc.addChild("item");
	item.saveState(node);
	Item from_xml(proto);
	from_xml.loadState(node);
	CHECK(from_xml.xpFlag());
	g_passed++;
	printf("  PASS\n");
}

static void testUi10RetailAmmoVariant() {
	printf("Test: ui10 retail ammo variant suffix (r3_inv \"Ammo: 30/30 [Ball]\")\n");
	CHECK(game::retailAmmoVariant("9mm_ball") && string(game::retailAmmoVariant("9mm_ball")) == "Ball");
	CHECK(string(game::retailAmmoVariant("44_mag_ap")) == "Armour Piercing");
	CHECK(string(game::retailAmmoVariant("12ga_rubber")) == "Non-Lethal");
	CHECK(string(game::retailAmmoVariant("12ga_flechette")) == "Jacketed Hollow Point");
	// ammo with no "Ammo Variant" in its .ent: no suffix
	CHECK(game::retailAmmoVariant("762mm") == nullptr);
	CHECK(game::retailAmmoVariant("12ga_shells") == nullptr);
	CHECK(game::retailAmmoVariant("fusion_cell") == nullptr);
	g_passed++; printf("  PASS\n"); }

static void testVeh12RetailDamageRamPlacement() {
	printf("Test: veh12 retail per-round damage, critical failure, ram and bunker placement\n");
	using namespace game;
	// R5.3 9mm Ball (10-20, dmg mult 0.9f): r0 10..19, x 0.9f truncated -> 8..17 unarmoured
	CHECK(retailDamageRoll(10, 20, 0.0f) == 10);
	CHECK(retailDamageRoll(10, 20, 0.99999f) == 19);
	CHECK(retailDamageScale(10, 0.9f) == 8); // 10 * 0.89999998 = 8.9999998
	CHECK(retailDamageScale(19, 0.9f) == 17);
	int lo = 1000, hi = -1;
	for(int r0 = 10; r0 <= 19; r0++) {
		lo = std::min(lo, retailDamageScale(r0, 0.9f));
		hi = std::max(hi, retailDamageScale(r0, 0.9f));
	}
	CHECK(lo == 8 && hi == 17);
	// bosLeather (T 2, R 25 %) with Ball's armour mult 1.2f: 3..9, r0 18 and 19 both give 9
	int spike = 0;
	lo = 1000, hi = -1;
	for(int r0 = 10; r0 <= 19; r0++) {
		int d = retailArmourRound(retailDamageScale(r0, 0.9f), 2.0f, 25, 1.2f);
		lo = std::min(lo, d);
		hi = std::max(hi, d);
		spike += d == 9;
	}
	CHECK(lo == 3 && hi == 9 && spike == 2);
	CHECK(retailArmourRound(8, 2.0f, 25, 1.2f) == 3);
	CHECK(retailArmourRound(15, 2.0f, 25, 1.2f) == 8);
	CHECK(retailArmourRound(1, 2.0f, 25, 1.2f) == 0); // below the threshold: nothing
	// Critical failure 0x611730: clamp(trunc(6 - LK / 2), 1, 4) %; Jinxed / Fear the Reaper
	// double it into 5..25; a robot without Beta Software never fails
	CHECK(retailCriticalFailureChance(1, false, false, false) == 4);
	CHECK(retailCriticalFailureChance(6, false, false, false) == 3);
	CHECK(retailCriticalFailureChance(10, false, false, false) == 1);
	CHECK(retailCriticalFailureChance(1, true, false, false) == 8);
	CHECK(retailCriticalFailureChance(10, false, true, false) == 5);
	CHECK(retailCriticalFailureChance(1, true, false, true) == 0);
	// Ram 0x589460 / 0x589510: p = 0.5 + 0.005 Pilot (x87), k = 2 running; retail bug C14
	// fixed: the second bound is trunc(10 k p) (retail trunc(p) 10 k: 0 below Pilot 100)
	int from = 0, to = 0;
	retailVehicleRamRange(0, false, true, from, to);
	CHECK(from == 2 && to == 5);
	retailVehicleRamRange(30, false, true, from, to);
	CHECK(from == 3 && to == 6);
	retailVehicleRamRange(100, false, true, from, to);
	CHECK(from == 4 && to == 9); // 0.99999999
	retailVehicleRamRange(101, false, true, from, to);
	CHECK(from == 5 && to == 10);
	retailVehicleRamRange(150, false, true, from, to);
	CHECK(from == 6 && to == 12);
	retailVehicleRamRange(0, true, true, from, to);
	CHECK(from == 5 && to == 10);
	CHECK(retailRamDamage(0, false, 0.0f) == 2 && retailRamDamage(0, false, 0.99999f) == 4);
	retailVehicleRamRange(0, false, false, from, to);
	CHECK(from == 5 && to == 10);
	// Bunker arrival (R5.1): APC spawn + (-1.75, -0.25), Buggy (-2.0, +0.5) retail (x, z)
	// -> FreeFT (-z * 4, -x * 4)
	float ox = 0, oz = 0;
	retailBunkerArrivalOffset(false, ox, oz);
	CHECK_NEAR(ox, 1.0f, 1e-5f);
	CHECK_NEAR(oz, 7.0f, 1e-5f);
	retailBunkerArrivalOffset(true, ox, oz);
	CHECK_NEAR(ox, -2.0f, 1e-5f);
	CHECK_NEAR(oz, 8.0f, 1e-5f);
	// Free-spot search 0x506820: ring r, step 2, sides z=-r, x=-r, z=+r, x=+r
	std::vector<std::pair<int, int>> cells;
	retailPlacementRing(1, cells);
	CHECK(cells.size() == 8);
	CHECK(cells[0] == std::make_pair(-1, -1) && cells[1] == std::make_pair(1, -1));
	CHECK(cells[2] == std::make_pair(-1, -1) && cells[3] == std::make_pair(-1, 1));
	CHECK(cells[7] == std::make_pair(1, 1));
	retailPlacementRing(20, cells);
	CHECK(cells.size() == 4 * 21);
	CHECK(cells[20] == std::make_pair(20, -20)); // B01 Buggy push (+5, -5) = last of side 1
	g_passed++; printf("  PASS\n"); }

// polish12: mission clock (0x4fc10b / 0x5074ee / 0x6adb60), light fade (0x4f24e0), Light
// entity end of a one-shot intensity string (0x59cb40 -> 0x59c7c0), IntensityPos, tags
static void testPolish12ClockAndLights() {
	printf("Test: polish12 mission clock, light fade, one-shot intensity, light tags\n");
	using namespace game;
	// Turn-based: trunc(7 / groups x 1000) raw per turn pass, x3 on the calendar
	CHECK(retailTurnPassClockRaw(1) == 7000);
	CHECK(retailTurnPassClockRaw(2) == 3500);
	CHECK(retailTurnPassClockRaw(3) == 2333);
	CHECK(retailTurnPassClockRaw(0) == 0);
	CHECK(retail_clock_calendar_scale * retailTurnPassClockRaw(1) == 21000); // 21 game s a round
	// Campaign clock carry: ms -> minutes -> hours -> days
	CampaignState cs;
	cs.campaign_days = 1;
	cs.campaign_hours = 23;
	cs.campaign_minutes = 59;
	cs.campaign_ms = 59000;
	i64 before = retailClockMs(cs.campaign_days, cs.campaign_hours, cs.campaign_minutes) +
				 cs.campaign_ms;
	addCampaignClockMs(cs, 3 * 1000); // one world second of real time
	CHECK(cs.campaign_days == 2 && cs.campaign_hours == 0 && cs.campaign_minutes == 0 &&
		  cs.campaign_ms == 2000);
	CHECK(retailClockMs(cs.campaign_days, cs.campaign_hours, cs.campaign_minutes) +
			  cs.campaign_ms - before ==
		  3000);
	addCampaignClockMs(cs, i64(25) * 3600000);
	CHECK(cs.campaign_days == 3 && cs.campaign_hours == 1 && cs.campaign_minutes == 0);

	// Fade (0x4f24e0): day -> dusk, steps of max(0.8, 1.5 x sum) x 0.01 along the difference
	RetailTimeOfDay day = retailTimeOfDay(retailClockMs(3, 12, 0));
	RetailTimeOfDay dusk;
	dusk.flags = retail_tod_dusk;
	dusk.ambient = float3(134, 115, 70) * (1.0f / 255.0f);
	dusk.sun_factor = 0.45f;
	RetailLightState st;
	retailLightFadeStep(st, day); // first call: set at once
	CHECK(st.valid && st.ambient == day.ambient && st.flags == day.flags);
	float3 a0 = st.ambient;
	retailLightFadeStep(st, dusk);
	float step0 = max(0.8f, (a0.x + a0.y + a0.z) * 1.5f) * 0.01f;
	CHECK(std::abs(distance(st.ambient, a0) - step0) < 1e-5f);
	CHECK(st.flags == retail_tod_dusk); // the flags follow at once
	CHECK(dot(st.ambient - a0, dusk.ambient - a0) > 0.0f);
	int steps = 1;
	while(st.ambient != dusk.ambient && steps < 1000) {
		retailLightFadeStep(st, dusk);
		steps++;
	}
	CHECK(steps > 10 && steps < 60 && st.ambient == dusk.ambient); // snaps when close
	CHECK(distance(st.sun, dusk.ambient * 0.45f) < 1e-5f);
	CHECK(std::abs(retail_light_update_seconds - 8.4) < 1e-9);

	// One-shot intensity string: each letter for rate ms, then the light is removed
	RetailPointLight l;
	l.pos = float3(0, 0, 0);
	l.radius = 40.0f;
	l.color1 = float3(1, 1, 1);
	l.intensity = "abc";
	l.rate_ms = 100;
	l.repeating = false;
	CHECK(l.intensityIndex(0.05) == 0 && l.intensityIndex(0.25) == 2);
	CHECK(!l.intensityIndex(0.35) && l.colorAt(float3(0, 0, 0), 0.35) == float3());
	l.repeating = true;
	CHECK(l.intensityIndex(0.35) == 0);
	l.intensity_pos = 2; // "IntensityPos": first letter
	CHECK(l.intensityIndex(0.05) == 2 && l.intensityIndex(0.15) == 0);
	l.repeating = false;
	CHECK(l.intensityIndex(0.05) == 2 && !l.intensityIndex(0.15));
	// Tag and IntensityPos survive <retail_lighting>
	l.tag = "light_generator_1";
	RetailMapLighting map;
	map.lights.push_back(l);
	XmlDocument doc;
	map.save(doc.addChild("retail_lighting"));
	RetailMapLighting loaded;
	loaded.load(doc.child("retail_lighting"));
	CHECK(loaded.lights.size() == 1 && loaded.lights[0].tag == "light_generator_1" &&
		  loaded.lights[0].intensity_pos == 2 && !loaded.lights[0].repeating);
	g_passed++; printf("  PASS\n"); }

// polish12: retail text-box tags (BOS.exe 0x720360) and their colours
static void testPolish12MarkupColors() {
	printf("Test: polish12 text-box colour tags (0x720360, 0x7087a0..)\n");
	IColor box(60, 248, 0);
	CHECK(retail_markup::tagColor("Cy", box) == IColor(255, 255, 0)); // r4_tut5
	CHECK(retail_markup::tagColor("Cw", box) == IColor(255, 255, 255));
	CHECK(retail_markup::tagColor("Cr", box) == IColor(255, 0, 0));
	CHECK(retail_markup::tagColor("Cg", box) == IColor(0, 255, 0));
	CHECK(retail_markup::tagColor("Cb", box) == IColor(0, 0, 255));
	CHECK(retail_markup::tagColor("Cc", box) == IColor(0, 255, 255));
	CHECK(retail_markup::tagColor("Cm", box) == IColor(255, 0, 255));
	CHECK(retail_markup::tagColor("Ck", box) == IColor(0, 0, 0));
	CHECK(retail_markup::tagColor("Co", box) == IColor(255, 127, 0));
	CHECK(retail_markup::tagColor("Fg", box) == IColor(60, 248, 0));
	CHECK(retail_markup::tagColor("Fy", box) == IColor(252, 252, 124));
	CHECK(retail_markup::tagColor("C-", box) == box);
	CHECK(!retail_markup::tagColor("Jc", box) && !retail_markup::tagColor("Cx", box));
	string t = "a<Cy>b<Jc>c<img:x.zar>d<Cq>e";
	CHECK(retail_markup::tagLength(t, 1) == 4 && retail_markup::tagLength(t, 6) == 4);
	CHECK(retail_markup::tagLength(t, 11) == 11);
	CHECK(retail_markup::tagLength(t, 23) == 0); // unknown tag: drawn as text
	// Recruit VIEW points (r4_recruit3): Trevor, human, 1000 XP, bosLeather (ValueBase 450)
	CHECK(retailActorPoints("human", 1000, 450) == 245);
	CHECK(retailActorPoints("human", 0, 0) == 100);
	// Rank insignia files (gui/rank/<id>.zar; ids 0x8a8f30 are the names without spaces)
	CHECK(string(retail::rankName(game::retail::recruitRankIndex(1, 0, 0))) == "Initiate");
	g_passed++; printf("  PASS\n"); }

// mp11 (retail5 R5.6): with Custom Characters off a recruit keeps its own kit
static void testMp11RecruitKit() {
	printf("testMp11RecruitKit\n");
	CustomSoldierDef custom;
	custom.name = "NotInThePool";
	custom.special[0] = 9;
	CHECK(!mpStoreChanged(custom)); // not a pool soldier: the creator rules apply instead
	if(!mpPremadePool().empty()) {
		CustomSoldierDef recruit = mpPremadePool()[0];
		CHECK(!mpStoreChanged(recruit));
		recruit.items.push_back("entities/items/Enhancers/firstAidKit.ent");
		CHECK(mpStoreChanged(recruit));
		recruit = mpPremadePool()[0];
		if(!recruit.items.empty()) {
			recruit.items.pop_back();
			CHECK(mpStoreChanged(recruit));
		}
	} else {
		printf("  premade checks skipped: pool not loaded\n");
	}
	g_passed++; printf("  PASS\n"); }

static void testMp12ClockScreensSteal() {
	printf("testMp12ClockScreensSteal\n");
	// MP world clock (polish12 rule): 3 game ms per world ms in real time, 7 s / groups per TB
	// turn pass, whole raw ms only (fractions carried)
	RetailMpClock clock;
	clock.start(12);
	CHECK(clock.clock_ms == retailMpClock(12));
	CHECK(clock.hour() == 12);
	i64 base = clock.clock_ms;
	clock.realTime(1.0);
	CHECK(clock.clock_ms == base + 3000);
	clock.realTime(0.0004);
	CHECK(clock.clock_ms == base + 3000); // 0.4 raw ms carried
	clock.realTime(0.0006);
	CHECK(clock.clock_ms == base + 3003);
	clock.realTime(-1.0);
	CHECK(clock.clock_ms == base + 3003);
	i64 before = clock.clock_ms;
	clock.turnPass(2);
	CHECK(clock.clock_ms == before + retailTurnPassClockRaw(2) * 3);
	CHECK(retailTurnPassClockRaw(2) == 3500);
	clock.start(12);
	clock.realTime(1200.0); // 1 game hour
	CHECK(clock.hour() == 13);

	// Retail colour codes (polish12 table) for speech and the MP setup lines
	CHECK(retail_markup::strip("<Fy>Name:<C-> Bob") == "Name: Bob");
	CHECK(retail_markup::labelColor() == IColor(252, 252, 124));
	auto rs = retail_markup::runs("<Fy>Game Type:<C-> Assault", IColor(60, 248, 0));
	CHECK(rs.size() == 2 && rs[0].color == IColor(252, 252, 124) && rs[0].text == "Game Type:" &&
		  rs[1].color == IColor(60, 248, 0) && rs[1].text == " Assault");

	// Lobby player colours: CharCreate OTHER table by slot (r5_mpB2 host red, client orange)
	CHECK(mpPlayerColor(0) == IColor(255, 0, 0));
	CHECK(mpPlayerColor(1) == IColor(255, 135, 0));
	CHECK(mpPlayerColor(16) == mpPlayerColor(0));
	vector<string> nicks = {"Bob", "Bobby"};
	string name, text;
	CHECK(mpSplitChatLine("Bobby: hi there", nicks, name, text) && name == "Bobby" &&
		  text == "hi there");
	CHECK(mpSplitChatLine("Bob: x", nicks, name, text) && name == "Bob" && text == "x");
	CHECK(!mpSplitChatLine("Bob joined the match.", nicks, name, text));

	// RECRUITS: Game Points cap each recruit; countdown m:ss
	CHECK(mpRecruitOverCap(15468, 10000) && !mpRecruitOverCap(4065, 10000) &&
		  !mpRecruitOverCap(10000, 10000) && !mpRecruitOverCap(99999, 0));
	CHECK(mpRecruitsTimer(120, 10.2) == "1:50" && mpRecruitsTimer(120, 11.0) == "1:49");
	CHECK(mpRecruitsTimer(120, 500.0) == "0:00");
	CHECK(mpRecruitsTimer(0, 5.0).empty());
	if(!mpPremadePool().empty()) {
		auto order = mpRecruitOrder(mpPremadePool());
		CHECK(order.size() == mpPremadePool().size());
		for(int i = 1; i < (int)order.size(); i++)
			CHECK(mpSoldierCost(mpPremadePool()[order[i - 1]]) >=
				  mpSoldierCost(mpPremadePool()[order[i]]));
	}
	CustomSoldierDef same_a, same_b;
	same_a.name = "a", same_b.name = "b";
	vector<CustomSoldierDef> two = {same_a, same_b};
	auto two_order = mpRecruitOrder(two);
	CHECK(two_order.size() == 2 && two_order[0] == 0 && two_order[1] == 1); // stable

	// SCORES: a bar per team then its players; no teams: players only
	vector<MpScoreEntry> entries(3);
	entries[0].name = "A", entries[0].team = 1;
	entries[1].name = "B", entries[1].team = 0;
	entries[2].name = "C", entries[2].team = 1;
	auto lines = mpScoreLines(entries, 2);
	CHECK(lines.size() == 5);
	CHECK(lines[0].team_bar && lines[0].team == 0);
	CHECK(!lines[1].team_bar && lines[1].entry == &entries[1]);
	CHECK(lines[2].team_bar && lines[2].team == 1);
	CHECK(lines[3].entry == &entries[0] && lines[4].entry == &entries[2]);
	CHECK(mpScoreLines(entries, 0).size() == 3);

	// Lobby list flags replicate (Auto-Select team, host row); older data loads the defaults
	DeathMatchServer::ClientInfo info;
	info.team_auto = false;
	info.is_host = true;
	info.is_ready = true;
	auto saver = memorySaver();
	info.save(saver);
	auto data = saver.data();
	auto loader = memoryLoader(data);
	DeathMatchServer::ClientInfo back;
	back.load(loader);
	CHECK(!back.team_auto && back.is_host && back.is_ready);
	auto old_data = vector<char>(data.begin(), data.end() - 2);
	auto old_loader = memoryLoader(old_data);
	DeathMatchServer::ClientInfo old_back;
	old_back.load(old_loader);
	CHECK(old_back.team_auto && !old_back.is_host && old_back.is_ready);

	// Steal (decoded 0x4d9a60 / 0x494760 / 0x557500): +15 XP
	CHECK(retail_steal_xp == 15); // bug S11: for a completed steal (retail: a failed take)
	g_passed++; printf("  PASS\n"); }

// ai13: AI weapon evaluation / Working Zone / alignment drift (catalogue §5f.2, §5g)
static void testAi13WeaponsZoneDrift() {
	printf("testAi13WeaponsZoneDrift\n");
	using game::AiFireChance;
	// 0x520ac0 E: Radius -> 0x615e80 for every unit; Spray -> 0x619610; Burst at the target ->
	// 0x615e80; any other unit (and Cone / Radial for the target too) -> 0x617b90
	CHECK(game::aiFireChanceKind(false, false, true, false) == AiFireChance::full);
	CHECK(game::aiFireChanceKind(true, false, true, false) == AiFireChance::full);
	CHECK(game::aiFireChanceKind(true, false, false, true) == AiFireChance::spray);
	CHECK(game::aiFireChanceKind(false, true, false, true) == AiFireChance::full);
	CHECK(game::aiFireChanceKind(false, true, false, false) == AiFireChance::bystander);
	CHECK(game::aiFireChanceKind(false, false, false, true) == AiFireChance::bystander);
	// 0x5224c0: ground items within (sx + sz) / 16 + 2 tiles of the unit (cells / 4)
	CHECK_NEAR(game::aiGroundWeaponRadiusTiles(3, 3), 2.375f, 1e-5f);
	CHECK_NEAR(game::aiGroundWeaponRadiusTiles(8, 8), 3.0f, 1e-5f);
	// 0x52b920: Never Leave Zone keeps the destination inside the zone box (half-open)
	float zmin[3] = {10, 0, 10}, zmax[3] = {20, 5, 20};
	float in[3] = {10, 0, 19.5f}, out[3] = {20, 0, 15}, high[3] = {15, 5, 15};
	CHECK(game::aiZoneAllowsMove(true, false, true, zmin, zmax, in));
	CHECK(!game::aiZoneAllowsMove(true, false, true, zmin, zmax, out));
	CHECK(!game::aiZoneAllowsMove(true, false, true, zmin, zmax, high));
	CHECK(game::aiZoneAllowsMove(true, true, true, zmin, zmax, out));	// flee ignores it
	CHECK(game::aiZoneAllowsMove(false, false, true, zmin, zmax, out)); // may leave
	CHECK(game::aiZoneAllowsMove(true, false, false, zmin, zmax, out)); // "Anywhere"
	// Controller retail_ai: "... move_tag|working zone|never leave"
	{
		bool group = true, rand = true, never = true;
		string tag, zone;
		string ai = "0 1 2 3 Patrol 1 0 Route A|Bridge_Zone|1";
		game::Actor::parseRetailAIMove(ai, group, rand, tag);
		game::Actor::parseRetailAIWorkingZone(ai, zone, never);
		CHECK(group && !rand && tag == "Route A" && zone == "Bridge_Zone" && never);
		game::Actor::parseRetailAIWorkingZone("0 1 2 3 Patrol 1 0 Route A", zone, never);
		CHECK(zone == "Anywhere" && !never);
		game::Actor::parseRetailAIWorkingZone("0 1 2 3 Patrol 0 0 ||0", zone, never);
		CHECK(zone == "Anywhere" && !never);
	}
	// 0x502320: the current matrix steps by 1 towards the base one; base 0 entries stay put;
	// 0x6833b0 ("Set Team Alignment Matrix") writes both matrices
	{
		game::FactionRelations rel;
		rel.setTeams({"No Team", "BOS", "Raiders", "Tribals"},
					 {{0, 0, 0, 0}, {0, 10, -10, 0}, {0, -10, 10, 0}, {0, 5, 3, 10}}, 1);
		rel.setCurrentAlignment(3, 1, -2); // caught stealing
		rel.setCurrentAlignment(3, 2, -4);
		rel.setCurrentAlignment(1, 3, 4); // base 0: never drifts
		CHECK(rel.alignmentTowards(3, 1) == -2 && rel.baseAlignment(3, 1) == 5);
		CHECK(rel.driftTowardsBase());
		CHECK(rel.alignmentTowards(3, 1) == -1 && rel.alignmentTowards(3, 2) == -3);
		CHECK(rel.alignmentTowards(1, 3) == 4);
		for(int n = 0; n < 10; n++)
			rel.driftTowardsBase();
		CHECK(rel.alignmentTowards(3, 1) == 5 && rel.alignmentTowards(3, 2) == 3);
		CHECK(!rel.driftTowardsBase() && rel.alignmentTowards(1, 3) == 4);
		rel.setAlignment(3, 1, -6);
		CHECK(rel.baseAlignment(3, 1) == -6 && !rel.driftTowardsBase());
		CHECK(game::FactionRelations::retail_alignment_drift_interval == 30.0);
	}
	g_passed++; printf("  PASS\n"); }

// ai14: 0x502200 callers (damage 1, kill 4 / 2, attack 5 while > 0), CanUseItem (vfunc 0x570),
// the saved drift timer, and the fewest-rounds mode (0x6f0 = Mode[0] for every weapon)
static void testAi14AlignmentCanUse() {
	printf("testAi14AlignmentCanUse\n");
	using game::retailAlignmentChange;
	// x > 3 halves (signed, truncated), then - amount, clamped to -10..10
	CHECK(retailAlignmentChange(10, game::retail_alignment_damage) == 4);
	CHECK(retailAlignmentChange(3, game::retail_alignment_damage) == 2);
	CHECK(retailAlignmentChange(0, game::retail_alignment_damage) == -1);
	CHECK(retailAlignmentChange(-10, game::retail_alignment_damage) == -10);
	CHECK(retailAlignmentChange(10, game::retail_alignment_kill_target) == 1);
	CHECK(retailAlignmentChange(10, game::retail_alignment_kill_other) == 3);
	CHECK(retailAlignmentChange(5, game::retail_alignment_attack) == -3);
	CHECK(retailAlignmentChange(-4, game::retail_alignment_attack) == -9);
	CHECK(game::retailStealCaughtAlignment(10) == retailAlignmentChange(10, 5));
	// CanUseItem
	{
		using game::RetailUseParams;
		using game::RetailUseReason;
		RetailUseParams p;
		p.weapon = true;
		p.strength = 5;
		p.min_strength = 6;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::bad_requirements);
		p.weapon_handling = 1; // +3
		CHECK(game::retailCanUseItem(p) == RetailUseReason::ok);
		p.weapon_handling = 0;
		p.bracing = true;
		p.big_guns_skill = true;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::bad_requirements); // not standing
		p.standing = true;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::ok);
		p.big_guns_skill = false; // retail bug C16 fixed: no Bracing for energy weapons
		CHECK(game::retailCanUseItem(p) == RetailUseReason::bad_requirements);
		p.big_guns_skill = true;
		p.weapon = false; // the perk bonuses are weapon-only
		CHECK(game::retailCanUseItem(p) == RetailUseReason::bad_requirements);
		p.weapon = true;
		p.strength = -1; // unknown ST: no requirement check
		p.min_strength = 10;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::ok);
		p.allowed = false;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::item_not_allowed);
		p.allowed = true;
		p.left_arm_crippled = true;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::ok); // not held
		p.slot = RetailUseParams::hand1;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::left_arm_broken);
		p.slot = RetailUseParams::hand2;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::ok);
		p.right_arm_crippled = true;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::right_arm_broken);
		p.broken = true; // checked before the limbs
		CHECK(game::retailCanUseItem(p) == RetailUseReason::broken_item);
		p.broken = false;
		p.slot = RetailUseParams::punch;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::left_arm_broken);
		p.slot = RetailUseParams::kick;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::ok);
		p.leg_crippled = true;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::leg_broken);
		CHECK(string(game::retailUseReasonKey(RetailUseReason::leg_broken)) == "log_legBroken");
		CHECK(string(game::retailUseReasonText(RetailUseReason::bad_requirements)) ==
			  "Cannot use that item.");
	}
	// The drift timer is saved with the matrices
	{
		game::FactionRelations rel;
		rel.setTeams({"No Team", "BOS", "Raiders"}, {{0, 0, 0}, {0, 10, -10}, {0, 5, 10}}, 1);
		rel.setCurrentAlignment(2, 1, 1);
		rel.setDriftTime(12.5);
		XmlDocument doc;
		rel.save(doc.addChild("entity_map"));
		game::FactionRelations loaded;
		loaded.load(doc.child("entity_map"));
		CHECK(loaded.isValid() && loaded.driftTime() == 12.5);
		CHECK(loaded.alignmentTowards(2, 1) == 1 && loaded.baseAlignment(2, 1) == 5);
		game::FactionRelations fresh;
		rel.setDriftTime(0.0);
		XmlDocument doc2;
		rel.save(doc2.addChild("entity_map"));
		fresh.load(doc2.child("entity_map"));
		CHECK(fresh.driftTime() == 0.0 && !doc2.child("entity_map").hasAttrib("alignment_drift_time"));
	}
	// 0x6f0 picks the mode with the fewest Ammo Usage (first wins ties); FreeFT's default attack
	// mode is Mode[0], which is that mode for every retail weapon (ai14 checked all 176 .ent / tables.fods rows)
	{
		auto modes = parseWeaponModes("single|single|short_range|35|1|ranged_single|1|1|0|straight|"
									  "smallGuns|1|0;burst|burst|short_range|28|5|ranged_burst|0|"
									  "0.9|0|burst|smallGuns|1|0");
		CHECK(modes.size() == 2 && modes[0].ammo_usage <= modes[1].ammo_usage);
	}
	g_passed++; printf("  PASS\n"); }
static void testMisc13TraceRamPlacementScience() {
	printf("Test: misc13 trace behind the origin, ram damage, free-cell test, broken switch\n");
	using namespace game;
	// Grid::trace: a box entirely behind the ray origin is no hit (the mission23 breakable
	// explosion trace started just above the floor tile under the breakable)
	{
		TestGrid grid(int2(96, 96));
		int floor_obj = 1, wall_obj = 2;
		int id1 = grid.findFreeObject();
		grid.add(id1, Grid::ObjectDef(&floor_obj, FBox(0.0f, 0.0f, 0.0f, 12.0f, 1.0f, 12.0f),
									  IRect(0, 0, 10, 10), 1));
		Segment3F up(float3(6.0f, 3.0f, 6.0f), float3(10.0f, 5.5f, 8.0f));
		CHECK(grid.trace(up, -1, 1).first == -1);
		Segment3F down(float3(6.0f, 3.0f, 6.0f), float3(6.0f, -1.0f, 6.0f));
		auto hit = grid.trace(down, -1, 1);
		CHECK(hit.first == id1 && std::abs(hit.second - 2.0f) < 1e-4f);
		int id2 = grid.findFreeObject();
		grid.add(id2, Grid::ObjectDef(&wall_obj, FBox(8.0f, 0.0f, 0.0f, 9.0f, 10.0f, 12.0f),
									  IRect(0, 0, 10, 10), 1));
		auto wall = grid.trace(up, -1, 1); // the wall in front is still found
		CHECK(wall.first == id2 && wall.second > 0.0f);
		// origin inside a box: still a (negative) hit
		Segment3F inside(float3(8.5f, 3.0f, 6.0f), float3(20.0f, 3.0f, 6.0f));
		CHECK(grid.trace(inside, -1, 1).first == id2);
	}

	// Ram 0x613bb0 / 0x612170: one round, crit x1, FMJ x1.0 (armour: Actor::onRetailRam, C13)
	{
		// Pilot 40 walking: p = 0.7, roll from trunc(3.5) = 3 to trunc(7) = 7 (retail bug C14
		// fixed; retail rolled 3 down to 0)
		CHECK(retailRamDamage(40, false, 0.0f) == 3);
		CHECK(retailRamDamage(40, false, 0.5f) == 4);
	}

	// 0x4f6720 slots: hexagon of 1.5; slot 3 = (-1.5, 0) retail = FreeFT (0, 6); the first
	// ring-1 cell (-1, -1) of the ring search gives the measured APC spot (-1.75, -0.25)
	{
		float x = 0, z = 0;
		retailSpawnSlotOffset(3, x, z);
		CHECK(std::abs(x) < 1e-5f && std::abs(z - 6.0f) < 1e-5f);
		retailSpawnSlotOffset(2, x, z); // (-0.75, -1.299) retail
		CHECK(std::abs(x - 5.19615f) < 1e-3f && std::abs(z - 3.0f) < 1e-4f);
		std::vector<std::pair<int, int>> cells;
		retailPlacementRing(1, cells);
		float ax = 0, az = 0;
		retailBunkerArrivalOffset(false, ax, az);
		retailSpawnSlotOffset(3, x, z);
		CHECK(std::abs(x - float(cells[0].second) - ax) < 1e-5f &&
			  std::abs(z - float(cells[0].first) - az) < 1e-5f);
		// boxes 0x505c20 tests: the sprite bbox (veh17), not the .ent hull
		CHECK(retailVehicleSpriteBox("Buggy") == int3(16, 6, 16));
		CHECK(retailVehicleSpriteBox("APC") == int3(22, 11, 22));
	}

	// 0x505c20: empty box + something within 0.25 below; heights y, y-1, y-2, y+1, y+2, y+3
	{
		FBox floor_box(0.0f, 0.0f, 0.0f, 100.0f, 2.0f, 100.0f);
		FBox wall(40.0f, 0.0f, 0.0f, 41.0f, 20.0f, 100.0f);
		auto occupied = [&](const FBox &b) {
			return areOverlapping(b, floor_box) || areOverlapping(b, wall);
		};
		float3 out;
		CHECK(retailFreeCellTest(float3(20.0f, 2.0f, 20.0f), float3(6.0f, 6.0f, 13.0f), occupied,
								 out) &&
			  out == float3(20.0f, 2.0f, 20.0f));
		// standing 1 unit too low (inside the floor): lifted onto it
		CHECK(retailFreeCellTest(float3(20.0f, 1.0f, 20.0f), float3(6.0f, 6.0f, 13.0f), occupied,
								 out) &&
			  out.y == 2.0f);
		// floating: dropped by up to 2
		CHECK(retailFreeCellTest(float3(20.0f, 4.0f, 20.0f), float3(6.0f, 6.0f, 13.0f), occupied,
								 out) &&
			  out.y == 2.0f);
		CHECK(!retailFreeCellTest(float3(20.0f, 6.0f, 20.0f), float3(6.0f, 6.0f, 13.0f), occupied,
								  out));
		// box crossing the wall: never free
		CHECK(!retailFreeCellTest(float3(40.0f, 2.0f, 20.0f), float3(6.0f, 6.0f, 13.0f), occupied,
								  out));
	}

	// ScienceSwitch 0x5bb040: broken state saved with the trigger VM
	{
		TriggerVM vm;
		CHECK(!vm.isSwitchBroken("Node1"));
		vm.breakSwitch("Node1");
		string state = vm.serializeState();
		TriggerVM vm2;
		vm2.deserializeState(state);
		CHECK(vm2.isSwitchBroken("Node1") && !vm2.isSwitchBroken("Node2"));
	}
	g_passed++;
	printf("  PASS\n");
}

static void testItems14RetailUseChecks() {
	printf("testItems14RetailUseChecks\n");
	using game::RetailUseParams;
	using game::RetailUseReason;
	// Armour (0x5546b0 slot 2 -> CanUseItem): plain ST against Requirements, no weapon perks
	{
		RetailUseParams p; // weapon = false
		p.strength = 10;
		p.min_strength = 75; // diablo_plate
		p.weapon_handling = 3;
		p.bracing = p.standing = p.big_guns_skill = true;
		CHECK(game::retailCanUseItem(p) == RetailUseReason::bad_requirements);
		p.min_strength = 0; // every other retail armour
		CHECK(game::retailCanUseItem(p) == RetailUseReason::ok);
		p.broken = true; // a broken armour is refused too
		CHECK(game::retailCanUseItem(p) == RetailUseReason::broken_item);
		p.broken = false;
		p.left_arm_crippled = p.right_arm_crippled = p.leg_crippled = true; // not held: no limbs
		CHECK(game::retailCanUseItem(p) == RetailUseReason::ok);
	}
	// WIIHand bay colour (0x492ea5): unusable (1.5 r, 0, 0), broken x 0.3
	{
		auto t = game::retailHandBayTint(true, false);
		CHECK(t.r == 1.0f && t.g == 1.0f && t.b == 1.0f);
		t = game::retailHandBayTint(false, false);
		CHECK(t.r == 1.5f && t.g == 0.0f && t.b == 0.0f);
		t = game::retailHandBayTint(false, true);
		CHECK(fabs(t.r - 0.45f) < 1e-6f && t.g == 0.0f && t.b == 0.0f);
		t = game::retailHandBayTint(true, true);
		CHECK(fabs(t.r - 0.3f) < 1e-6f && fabs(t.g - 0.3f) < 1e-6f && fabs(t.b - 0.3f) < 1e-6f);
	}
	g_passed++; printf("  PASS\n"); }
static void testMp13RecruitPrices() {
	printf("testMp13RecruitPrices\n");
	// RECRUITS DONE check: any member over Game Points refuses the squad (0x4d8230)
	CustomSoldierDef cheap;
	cheap.name = "NotInThePool";
	CHECK(!mpSquadOverCap({cheap}, 10000) && !mpSquadOverCap({}, 10000));
	CHECK(mpSquadPointsMessage("You must choose a squad with less than <num> points.", 10000) ==
		  "You must choose a squad with less than 10000 points.");

	// Kit stack counts / values stay aligned with items
	CustomSoldierDef kit;
	kit.items = {"a.ent", "b.ent", "c.ent"};
	kit.item_counts = {1, 50, 7};
	kit.item_values = {100, 15, 0};
	mpEraseSoldierItem(kit, 1);
	CHECK(kit.items.size() == 2 && kit.item_counts == vector<int>({1, 7}) &&
		  kit.item_values == vector<int>({100, 0}));
	mpInsertSoldierItem(kit, 0, "d.ent", 3, 900);
	CHECK(kit.items[0] == "d.ent" && kit.item_counts == vector<int>({3, 1, 7}) &&
		  kit.item_values == vector<int>({900, 100, 0}));
	mpInsertSoldierItem(kit, 3, "e.ent"); // default entry at the end: nothing stored
	CHECK(kit.items.size() == 4 && kit.item_counts.size() == 3 && mpItemCount(kit, 3) == 1);
	{ // network round trip keeps them
		auto saver = memorySaver();
		saveSoldier(saver, kit);
		auto loader = memoryLoader(saver.data());
		CustomSoldierDef back;
		loadSoldier(loader, back);
		CHECK(back.items == kit.items && back.item_counts == kit.item_counts &&
			  back.item_values == kit.item_values);
	}

	if(mpPremadePool().empty()) {
		printf("  pool checks skipped: pool not loaded\n");
		g_passed++; printf("  PASS\n"); return;
	}
	auto find = [](Str name) -> const CustomSoldierDef * {
		for(const auto &def : mpPremadePool())
			if(def.name == name)
				return &def;
		return nullptr;
	};
	// r5_mpA_s1 / r5_mpA2_three / r5_mpA2_view: every price visible in the retail grid, in grid
	// order. trunc((character value 0x607e20 + slot items ValueBase + inventory ValueBase x Count)
	// / 10); e.g. HR2999 (mp_robby2): robot 20000 + trunc(sqrt(810) * 1000) = 28460, Gauss
	// minigun 60000 (kit instance value; the store .ent says 150000), heavy flamer 2600, 4 tool
	// kits x 750, 800 2mm EC x 50, 25 flamer fuel x 25 -> 154685 / 10 = 15468
	const pair<const char *, int> retail[] = {
		{"mp_robby2", 15468}, {"mp_robby1", 11214}, {"mp_hm13", 10946}, {"mp_hf09", 10846},
		{"mp_hm16", 9049},	  {"mp_hf14", 7008},	{"mp_hf08", 6376},	{"mp_hm07", 5404},
		{"mp_hm05", 5244},	  {"CORE_rec_tr01", 4613}, {"mp_sm03", 4174}, {"mp_ra04", 4065}};
	auto order = mpRecruitOrder();
	CHECK(order.size() >= arraySize(retail));
	for(int i = 0; i < arraySize(retail) && i < (int)order.size(); i++) {
		const auto &def = mpPremadePool()[order[i]];
		if(def.name != retail[i].first || mpSoldierCost(def) != retail[i].second)
			printf("  grid %d: %s %d, retail %s %d\n", i, def.name.c_str(), mpSoldierCost(def),
				   retail[i].first, retail[i].second);
		CHECK(def.name == retail[i].first && mpSoldierCost(def) == retail[i].second);
	}
	// Malice (mp_ra04): L11, 60000 XP, 4065 Pts. on the VIEW sheet (r5_mpA2_view)
	if(const auto *malice = find("mp_ra04"))
		CHECK(malice->xp == 60000 && mpSoldierCost(*malice) == 4065);
	// The three hired in r5_mpA2_three: 4065 + 4174 + 5244 = 13483, each under 10000
	if(const auto *a = find("mp_ra04"), *b = find("mp_sm03"), *c = find("mp_hm05"); a && b && c) {
		CHECK(mpSoldierCost(*a) + mpSoldierCost(*b) + mpSoldierCost(*c) == 13483);
		CHECK(!mpSquadOverCap({*a, *b, *c}, 10000));
	}
	if(const auto *robot = find("mp_robby2")) {
		CHECK(mpSquadOverCap({cheap, *robot}, 10000) && !mpSquadOverCap({*robot}, 0));
		// Kit stacks: 800 2mm EC rounds, not one box; a tampered count is reset from the pool
		CustomSoldierDef sent = *robot;
		for(int n = 0; n < (int)sent.items.size(); n++)
			if(sent.items[n].find("ammo2mmEC") != string::npos)
				CHECK(mpItemCount(sent, n) == 800 && mpItemUnitValue(sent, n) == 50);
		sent.item_counts.assign(sent.items.size(), 1);
		sent.item_values.clear();
		sent.items.push_back("entities/items/Enhancers/firstAidKit.ent");
		mpApplyKitStacks(sent);
		CustomSoldierDef plain = sent;
		plain.items.pop_back();
		plain.item_counts.pop_back();
		plain.item_values.pop_back();
		CHECK(mpSoldierCost(plain) == 15468);
		CHECK(sent.item_counts.back() == 0 && sent.item_values.back() == 0);
	}
	// Pool soldiers with no retail kit cost their character value only (Deathclaw 4000 +
	// trunc(sqrt(80) * 1000) = 12944; dog 250 + trunc(sqrt(7) * 1000) / 2 = 1572)
	if(const auto *dc = find("mp_dc04"))
		CHECK(mpSoldierCost(*dc) == 1294);
	if(const auto *dog = find("mp_dg01"))
		CHECK(mpSoldierCost(*dog) == 157);
	g_passed++; printf("  PASS\n"); }

static void testAi15AttackCheckHandSwap() {
	printf("testAi15AttackCheckHandSwap\n");
	using M = AIAttackMove;
	// 0x610d20 flag 0x04: not a weapon, mode not enabled, or CanUseItem fails
	CHECK(!retailAttackBadWeapon(true, true, true));
	CHECK(retailAttackBadWeapon(false, true, true) && retailAttackBadWeapon(true, false, true) &&
		  retailAttackBadWeapon(true, true, false));
	// weapon vfunc 0x68c (flag 0x08): one round is enough even for a burst
	CHECK(retailWeaponHasAmmo(true, 5, 1) && !retailWeaponHasAmmo(true, 1, 0));
	CHECK(retailWeaponHasAmmo(true, 0, 0) && !retailWeaponHasAmmo(false, 0, 5));
	// CombatResultMessage 0x624cf0: the lowest flag wins
	CHECK(retailAttackFlagKey(0) == nullptr);
	// retail bug U2 fixed: the keys combat.txt has (retail asked for CombatBadWeapon etc.)
	CHECK(string(retailAttackFlagKey(attack_bad_weapon | attack_bad_range)) == "CombatFailBadWeapon");
	CHECK(string(retailAttackFlagKey(attack_too_close)) == "CombatFailTooClose");
	CHECK(string(retailAttackFlagKey(attack_bad_stats)) == "CombatFailBadStats");
	CHECK(string(retailAttackFlagKey(attack_too_injured)) == "CombatFailTooInjured");
	CHECK(string(retailAttackFlagKey(attack_blocked | attack_bad_ap)) == "CombatFailIsBlocked");

	// SentryAI 0x53fed0: CanUse first; 0x40 not ready; 0x08 ready only with a reload; others
	CHECK(!retailSentryWeaponReady(false, 0, true));
	CHECK(!retailSentryWeaponReady(true, attack_bad_sequence, true));
	CHECK(!retailSentryWeaponReady(true, attack_bad_ammo, false));
	CHECK(retailSentryWeaponReady(true, attack_bad_ammo, true));
	CHECK(retailSentryWeaponReady(true, attack_bad_range | attack_bad_weapon | attack_blocked, false));
	// 0x53fc80: only a Hand1 weapon that is not ready swaps; back when Hand2 is not ready either
	using S = RetailHandSwap;
	CHECK(retailSentryHandSwap(true, true, 0, true, false) == S::keep);
	CHECK(retailSentryHandSwap(false, true, 0, true, true) == S::swap);
	CHECK(retailSentryHandSwap(false, true, 0, true, false) == S::swap_back);
	CHECK(retailSentryHandSwap(false, true, 1, true, true) == S::keep);  // Hand2 active
	CHECK(retailSentryHandSwap(false, true, 0, false, true) == S::keep); // not a weapon
	CHECK(retailSentryHandSwap(false, false, 0, true, true) == S::keep); // not its turn

	// 0x519d50 with flags: any flag but AP stops "fire" (retail bug A13 fixed: the AP flag no
	// longer hides the others; testBugfixAiAttackFlags)
	CHECK(aiAttackMoveFlags(AITactic::hold, 20, 12, 0, true, 60, false, 0.5f) == M::fire);
	CHECK(aiAttackMoveFlags(AITactic::hold, 3, 2, 0, true, 60, false, 0.5f) == M::fire);
	CHECK(aiAttackMoveFlags(AITactic::hold, 3, 2, attack_bad_weapon, true, 60, false, 0.5f) ==
		  M::approach);
	CHECK(aiAttackMoveFlags(AITactic::hold, 3, 2, attack_bad_weapon | attack_bad_ap, true, 60,
							false, 0.5f) == M::approach);
	// too close (0x400) backs off like the reposition back-off
	CHECK(aiAttackMoveFlags(AITactic::retreat, 20, 3, attack_too_close, true, 60, false, 0.5f) ==
		  M::back_off);
	// in_range form = only flag 0x10
	CHECK(aiAttackMoveFlags(AITactic::hold, 20, 30, attack_bad_range, false, 60, false, 0.5f) ==
		  aiAttackMove(AITactic::hold, 20, 30, false, false, 60, false, 0.5f));

	// BaseAI reaction fire: armed with AP kept at the turn end (0x513490), disarmed below 1 AP
	// (0x518ec0), fires only with no flag at all
	CHECK(aiReactionFireArms(true, 10.0f) && aiReactionFireArms(true, 1.5f)); // A1 fixed
	CHECK(!aiReactionFireArms(true, 1.0f) && !aiReactionFireArms(false, 11.0f));
	using R = AiReactionFire;
	CHECK(aiReactionFireStep(0.5f, true, true, true, true, 0) == R::disarm);
	CHECK(aiReactionFireStep(9.0f, true, true, true, true, 0) == R::fire);
	CHECK(aiReactionFireStep(10.0f, true, true, true, true, attack_bad_ap) == R::hold);
	CHECK(aiReactionFireStep(10.0f, true, true, false, true, 0) == R::hold);
	CHECK(aiReactionFireStep(10.0f, false, true, true, true, 0) == R::hold);

	// barnaky_gun keeps its 6 retail modes; the extra "single" entries are never selected
	auto modes = parseWeaponModes(
		"single|single|long_range|50|1|ranged_single|1|1|0|straight|smallGuns|1|0;"
		"single|powerKick|short_range|2|1|ranged_single|0|0.5|0|straight|unarmed|1|0;"
		"single|single|short_range|25|1|ranged_single|0|1.33|0|straight|bigGuns|4|0");
	CHECK(modes.size() == 3 && modes[1].name == "powerKick" && modes[2].max_range == 25.0f);
	g_passed++; printf("  PASS\n"); }

static void testMp14ConnectingGate() {
	printf("testMp14ConnectingGate\n");
	// CONNECTING row status (0x641900): record+5 / +2 / +3 and the local load flag
	CHECK(mpConnectStatus(false, true, true, false) == MpConnectStatus::lobby);
	CHECK(mpConnectStatus(true, false, false, true) == MpConnectStatus::select);
	CHECK(mpConnectStatus(true, true, false, false) == MpConnectStatus::wait);
	CHECK(mpConnectStatus(true, true, false, true) == MpConnectStatus::spawning);
	CHECK(mpConnectStatus(true, true, true, true) == MpConnectStatus::ready);
	CHECK(mpConnectStatusText(MpConnectStatus::select) == "Selecting Squad");
	CHECK(mpConnectStatusText(MpConnectStatus::wait) == "Waiting to Spawn");
	CHECK(mpConnectStatusText(MpConnectStatus::spawning) == "Spawning");
	CHECK(mpConnectStatusText(MpConnectStatus::ready) == "Ready");
	CHECK(mpConnectStatusText(MpConnectStatus::lobby) == "Waiting in Lobby");

	// All-squads-ready gate (0x63e090 / 0x63e0d0)
	MpStartGate open_gate;
	CHECK(open_gate.released && open_gate.started); // no held players: nothing waits
	MpStartGate held{false, false};
	vector<MpGatePlayer> players(2);
	players[0].has_squad = true; // r5_mpA_store2: host Waiting to Spawn, Bravo Selecting Squad
	MpStartGate g = mpStartGateStep(held, players);
	CHECK(!g.released && !g.started);
	players[1].has_squad = true; // every held player picked: 0xcc, the squads spawn together
	g = mpStartGateStep(g, players);
	CHECK(g.released && !g.started);
	players[0].spawned = true;
	g = mpStartGateStep(g, players);
	CHECK(g.released && !g.started); // 0xce waits for every squad
	players[1].spawned = true;
	g = mpStartGateStep(g, players);
	CHECK(g.released && g.started);
	// Retail bug P2 fixed: a held player whose RECRUITS ran out (back in the lobby, no squad)
	// no longer holds the release (retail: until he left or was kicked)
	vector<MpGatePlayer> timed_out(2);
	timed_out[0].has_squad = true;
	timed_out[1].in_lobby = true;
	g = mpStartGateStep(held, timed_out);
	CHECK(g.released && !g.started);
	timed_out.pop_back(); // he leaves (or is kicked): nothing changes (0x63da00)
	g = mpStartGateStep(g, timed_out);
	CHECK(g.released && !g.started);
	timed_out[0].spawned = true;
	CHECK(mpStartGateStep(g, timed_out).started);
	// ui27: the fallback is retail's gui_text entry, so the text is the same with the retail
	// locale loaded (locale::get returns a const char *: compare the text, not the pointer)
	CHECK(string(locale::get("squad_outOfTime", "You have run out of time.")) == "You have run out of time.");

	// mp_dc04 / mp_dg01: no retail kit, so they spawn with nothing (not FreeFT's class kit)
	auto find = [](Str name) -> const CustomSoldierDef * {
		for(const auto &def : mpPremadePool())
			if(def.name == name)
				return &def;
		return nullptr;
	};
	int kitless = 0;
	for(const char *name : {"mp_dc04", "mp_dg01"})
		if(const auto *def = find(name)) {
			kitless++;
			// mpSpawnInventory uses the sheet (not the class kit) whenever one was sent
			CHECK(def->items.empty() && def->item_counts.empty());
		}
	CHECK(kitless == 2 || mpPremadePool().empty());
	g_passed++; printf("  PASS\n"); }

static void testAi16SentryKickFlags() {
	printf("testAi16SentryKickFlags\n");
	// 0x610d20: every flag from the state, in one place
	RetailAttackState st;
	CHECK(retailAttackCheckFlags(st) == 0);
	st.line_blocked = true;
	CHECK(retailAttackCheckFlags(st) == attack_blocked);
	st = RetailAttackState();
	st.target_is_self = true;
	CHECK(retailAttackCheckFlags(st) == attack_bad_target);
	st = RetailAttackState();
	st.ap_short = true;
	CHECK(retailAttackCheckFlags(st) == attack_bad_ap);
	st.mode_enabled = false; // AP / ammo / range / too close need an enabled mode
	st.has_ammo = false;
	CHECK(retailAttackCheckFlags(st) == attack_bad_weapon);
	// 0x40: climbing always; not ready only when param_7 is 0 (0x6115f0 passes 1)
	st = RetailAttackState();
	st.ready = false;
	CHECK(retailAttackCheckFlags(st) == 0);
	st.skip_ready = false;
	CHECK(retailAttackCheckFlags(st) == attack_bad_sequence);
	st = RetailAttackState();
	st.climbing = true;
	CHECK(retailAttackCheckFlags(st) == attack_bad_sequence);
	// 0x200: both arms (Rabid hides them) or knocked out
	st = RetailAttackState();
	st.arms_crippled = true;
	CHECK(retailAttackCheckFlags(st) == attack_too_injured);
	st = RetailAttackState();
	st.knocked_out = true;
	st.target_alive = false;
	st.out_of_range = true;
	CHECK(retailAttackCheckFlags(st) == (attack_too_injured | attack_target_dead | attack_bad_range));

	// SentryAI target search 0x53f480
	auto unit = [](int id, float dist_sq, float gap, bool visible = true, bool alive = true) {
		RetailSentryUnit u;
		u.id = id;
		u.dist_sq = dist_sq;
		u.gap = gap;
		u.visible = visible;
		u.alive = alive;
		return u;
	};
	std::vector<RetailSentryUnit> attackers = {unit(7, 0, 9.0f), unit(8, 0, 4.0f, false),
											   unit(9, 0, 6.0f)};
	std::vector<RetailSentryUnit> enemies = {unit(1, 400.0f, 0), unit(2, 100.0f, 0, false),
											 unit(3, 225.0f, 0)};
	// the commanded target first, in every mode
	auto r = retailSentrySearch(0, false, 5, true, attackers, enemies);
	CHECK(r.found && r.target == 5);
	// Off: nothing (unless reaction-armed)
	r = retailSentrySearch(0, false, 5, false, attackers, enemies);
	CHECK(!r.found && r.target == -1);
	r = retailSentrySearch(0, true, -1, false, attackers, enemies);
	CHECK(r.found && r.target == 3);
	// Aggressive: nearest seen enemy (2 is unseen)
	r = retailSentrySearch(2, false, -1, false, attackers, enemies);
	CHECK(r.found && r.target == 3 && !r.alert);
	enemies[2].hidden_turret = true;
	CHECK(retailSentrySearch(2, false, -1, false, attackers, enemies).target == 1);
	// Defensive: nearest (gap) seen living attacker; none -> alert only, no target
	r = retailSentrySearch(1, false, -1, false, attackers, enemies);
	CHECK(r.found && r.target == 9 && !r.alert);
	r = retailSentrySearch(1, false, -1, false, {}, enemies);
	CHECK(r.found && r.target == -1 && r.alert);
	r = retailSentrySearch(1, false, -1, false, {}, {});
	CHECK(!r.found && !r.alert);
	// attackers kept within min(range, 40)
	CHECK(fabs(retailSentryAttackerKeepRange(25.0f) - 25.0f) < 1e-4f);
	CHECK(fabs(retailSentryAttackerKeepRange(80.0f) - 40.0f) < 1e-4f);

	// think 0x53df00
	using SS = RetailSentryShot;
	CHECK(retailSentryShot(0, 40, 33, false, false, 20, 10) == SS::fire);
	CHECK(retailSentryShot(0, 20, 33, false, false, 20, 10) == SS::none);
	CHECK(retailSentryShot(attack_bad_range, 90, 33, false, false, 20, 30) == SS::none);
	// a living commanded target lifts the threshold check (the shot still needs it)
	CHECK(retailSentryShot(0, 20, 33, false, true, 20, 10) == SS::face);
	CHECK(retailSentryShot(0, 20, 33, true, true, 20, 10) == SS::fire);
	CHECK(retailSentryShot(attack_bad_range, 20, 33, true, true, 20, 30) == SS::face);
	CHECK(retailSentryShot(attack_bad_range, 20, 33, true, true, 1.5f, 3) == SS::pursue);
	CHECK(retailSentryShot(attack_bad_range, 50, 33, false, false, 1.5f, 3) == SS::none);
	CHECK(retailSentryShot(attack_blocked, 90, 33, false, false, 20, 10) == SS::face);

	// item vfunc 0x684 and the sentry aim location +0x1b5
	CHECK(retailWeaponAimedShot(false, true, true));
	CHECK(!retailWeaponAimedShot(true, true, true) && !retailWeaponAimedShot(false, false, true) &&
		  !retailWeaponAimedShot(false, true, false));
	CHECK(retailSentryAimLocation(true, 0) == 1 && retailSentryAimLocation(true, 3) == 3 &&
		  retailSentryAimLocation(false, 3) == 0);
	CHECK(retail_sentry_default_threshold == sentryThresholdPercent(2));
	// BaseAI +0x201: the picked demeanour's weight, > 0.5 for reaction fire (0x514b00)
	CHECK(!aiReactionFireReady(0.5f) && aiReactionFireReady(0.51f));
	CHECK(!aiReactionFireArms(aiReactionFireReady(0.4f), 11.0f));
	g_passed++; printf("  PASS\n"); }

// sp16: retail6 measurements. Ram (FINDINGS R6.5, n 95) = the raw Pilot roll (retail bugs C13 /
// C14: no armour, and a collapsed upper bound; both fixed); hand moves 2 AP.
void testSp16RamHandsPlacement() {
	printf("testSp16RamHandsPlacement\n");
	auto support = [](int pilot) {
		std::set<int> out;
		for(int i = 0; i < 32768; i++)
			out.insert(retailRamDamage(pilot, false, float(i) * 3.0518e-5f));
		return out;
	};
	auto mean = [](int pilot) {
		double sum = 0.0;
		for(int i = 0; i < 32768; i++)
			sum += retailRamDamage(pilot, false, float(i) * 3.0518e-5f);
		return sum / 32768.0;
	};
	// Retail bug C14 fixed: draw(trunc(5 p), trunc(10 p)), p = 0.5 + 0.005 Pilot. Retail
	// (R6.5) measured the collapsed roll: Pilot 0 0-1, 30 0-2, 90 0-3, 150 6-9.
	auto s0 = support(0); // 2 .. 5 (the upper bound is (almost) never rolled)
	CHECK(*s0.begin() == 2 && *s0.rbegin() <= 5 && s0.count(4));
	CHECK(std::abs(mean(0) - 3.0) < 0.01);
	auto s30 = support(30); // 3 .. 6
	CHECK(*s30.begin() == 3 && s30.count(5) && *s30.rbegin() <= 6);
	CHECK(std::abs(mean(30) - 4.0) < 0.01);
	auto s90 = support(90); // 4 .. 9
	CHECK(*s90.begin() == 4 && s90.count(8) && *s90.rbegin() <= 9);
	auto s150 = support(150); // 6 .. 12
	CHECK(*s150.begin() == 6 && s150.count(11) && *s150.rbegin() <= 12);
	CHECK(std::abs(mean(150) - 8.5) < 0.01);
	// Damage grows with Pilot at every level (retail: flat until Pilot 100)
	CHECK(mean(30) > mean(0) && mean(90) > mean(30) && mean(150) > mean(90));
	// Running doubles both bounds: Pilot 0 running rolls 5 .. 10
	CHECK(retailRamDamage(0, true, 0.0f) == 5 && retailRamDamage(0, true, 0.99999f) == 9);

	// Hand <-> backpack moves: 2 AP both ways (R6.1), Quick Pockets halves it
	SoldierRPG rpg;
	CHECK(SinglePlayerMode::handMoveAPCost(&rpg) == 2.0f);
	g_passed++; printf("  PASS\n"); }
static void testMp15NetConfigSayRaces() {
	printf("testMp15NetConfigSayRaces\n");
	// Network Configuration rows (R6.3): the game type line is the mission folder
	CHECK(mpServerTypeLine("Assault/Uphill Battle.xml") == "Assault");
	CHECK(mpServerTypeLine("CTF/All your flag are belong to us.xml") == "CTF");
	CHECK(mpServerTypeLine("Skirmish/Junkyard.xml") == "Skirmish");
	CHECK(mpServerTypeLine("").empty());
	// The list refreshes by itself and drops servers that stop answering
	CHECK(!mpServerExpired(10.0, 10.0 + mp_server_probe_time * 2));
	CHECK(mpServerExpired(10.0, 10.0 + mp_server_expire_time + 0.1));
	CHECK(mp_server_expire_time > mp_server_probe_time * 3);
	// Join refusals: the retail errors/network.txt lines
	CHECK(mpRefusedText(net::RefuseReason::wrong_password) == "Password was not correct");
	CHECK(mpRefusedText(net::RefuseReason::server_full) ==
		  "The game is not accepting any new players");
	CHECK(mpRefusedText(net::RefuseReason::banned) == "Could not be added to the game");
	CHECK(mpConnectFailedText() == "A connection to the game failed");
	// Server passwords end to end: the config keeps it, a status chunk flags it
	{
		net::ServerStatusChunk chunk;
		chunk.game_mode = GameModeId::death_match;
		chunk.server_name = "aAlpha";
		chunk.map_name = "Assault/Uphill Battle.xml";
		chunk.is_passworded = true;
		chunk.num_players = 1;
		chunk.max_players = 16;
		auto saver = memorySaver();
		chunk.save(saver);
		auto loader = memoryLoader(saver.data());
		net::ServerStatusChunk got;
		got.load(loader);
		CHECK(got.is_passworded && got.server_name == "aAlpha" && got.max_players == 16 &&
			  mpServerTypeLine(got.map_name) == "Assault");
	}
	// Say: (0x12e): a unit the view shows gets the label, a hidden unit nothing, an unknown
	// unit a chat line
	CHECK(mpSayShow(true, true) == MpSayShow::label);
	CHECK(mpSayShow(true, false) == MpSayShow::nothing);
	CHECK(mpSayShow(false, false) == MpSayShow::chat_line);
	// MP CharCreate per race = FINDINGS round 1 item 15 (start, min, max, pool = start + 5,
	// value, perk rate)
	struct Row {
		const char *race;
		int start[7], min[7], max[7], pool, value, perk_rate;
	};
	const Row rows[] = {
		{"human", {5, 5, 5, 5, 5, 5, 5}, {1, 1, 1, 1, 1, 1, 1}, {10, 10, 10, 10, 10, 10, 10}, 40, 100, 3},
		{"mutant", {8, 5, 6, 5, 3, 3, 5}, {5, 1, 4, 1, 1, 1, 1}, {13, 10, 12, 8, 8, 8, 10}, 40, 500, 4},
		{"deathclaw", {8, 7, 5, 1, 1, 9, 4}, {6, 5, 1, 1, 1, 6, 1}, {14, 12, 13, 3, 4, 16, 10}, 40, 400, 4},
		{"ghoul", {3, 8, 5, 4, 6, 4, 7}, {1, 4, 1, 1, 2, 1, 5}, {6, 14, 10, 9, 13, 8, 13}, 42, 100, 4},
		{"robot", {7, 7, 7, 1, 5, 5, 5}, {7, 7, 7, 1, 1, 1, 5}, {12, 12, 12, 1, 12, 12, 5}, 42, 2000, 99},
		{"dog", {3, 7, 3, 3, 2, 7, 5}, {1, 4, 1, 1, 1, 1, 1}, {7, 14, 6, 5, 3, 15, 10}, 35, 25, 2},
	};
	for(const auto &row : rows) {
		const auto &mp = mpRaceRules(row.race);
		const auto &rr = retail::raceRules(row.race);
		int start_sum = 0;
		for(int i = 0; i < 7; i++) {
			CHECK(mp.start[i] == row.start[i] && mp.min[i] == row.min[i] && mp.max[i] == row.max[i]);
			CHECK(rr.stat_median[i] == row.start[i] && rr.stat_min[i] == row.min[i] &&
				  rr.stat_max[i] == row.max[i]);
			start_sum += row.start[i];
		}
		CHECK(mp.pool == row.pool && start_sum + 5 == row.pool);
		CHECK(mp.value == row.value && rr.perk_rate == row.perk_rate);
		CustomSoldierDef def;
		def.race = row.race;
		CHECK(mpCharacterValue(def) / 10 == row.value); // the portrait's "N Pts."
	}
	g_passed++;
	printf("  PASS\n");
}

static void testVeh17RetailArrivalPlacement() {
	printf("testVeh17RetailArrivalPlacement\n");
	// Sprite boxes of the vehicles (.spr headers): what 0x505c20 tests, heading-independent
	CHECK(retailVehicleSpriteBox("Buggy") == int3(16, 6, 16));
	CHECK(retailVehicleSpriteBox("Scouter") == int3(18, 8, 18));
	CHECK(retailVehicleSpriteBox("Scout") == int3(18, 8, 18));
	CHECK(retailVehicleSpriteBox("Hummer") == int3(21, 8, 21));
	CHECK(retailVehicleSpriteBox("Tank") == int3(22, 6, 22));
	CHECK(retailVehicleSpriteBox("APC") == int3(22, 11, 22));
	CHECK(retailVehicleSpriteBox("NukeAPC") == int3(22, 11, 22));

	// Entity box: retail min = trunc(4 pos - size / 2); mirrored into FreeFT: max = ceil(p + s/2)
	{
		FBox b = retailCentredBox(float3(157.0f, 2.0f, 181.0f), float3(22, 11, 22));
		CHECK(b.min() == float3(146, 2, 170) && b.max() == float3(168, 13, 192));
		b = retailCentredBox(float3(157.0f, 2.0f, 181.0f), float3(21, 8, 21));
		CHECK(b.min() == float3(147, 2, 171) && b.max() == float3(168, 10, 192));
		// walker 3 x 9 x 3 at retail (356.25, 343.0): [1423, 1426) x [1370, 1373) quarter units
		// = FreeFT [163, 166) x [184, 187) with the B01 offsets (-1536, -1610)
		b = retailCentredBox(float3(164.0f, 2.0f, 185.0f), float3(3, 9, 3));
		CHECK(b.min() == float3(163, 2, 184) && b.max() == float3(166, 11, 187));
		b = retailCentredBox(float3(162.2f, 2.5f, 184.0f), float3(3, 9, 3));
		CHECK(b.min() == float3(161, 2, 183) && b.max() == float3(164, 11, 186));
	}

	// Ring search on a flat floor (B01 spawn (157, 2, 181) FreeFT, floor top at y 2)
	{
		FBox floor_box(0.0f, 0.0f, 0.0f, 400.0f, 2.0f, 400.0f);
		vector<FBox> boxes = {floor_box};
		auto occupied = [&](const FBox &b) {
			for(auto &o : boxes)
				if(areOverlapping(b, o))
					return true;
			return false;
		};
		float3 spawn(157.0f, 2.0f, 181.0f);
		auto slot = [&](int s) {
			float x = 0, z = 0;
			retailSpawnSlotOffset(s, x, z);
			return spawn + float3(x, 0.0f, z);
		};
		auto rel = [&](const float3 &p) { return float2(-(p.z - spawn.z) / 4.0f, -(p.x - spawn.x) / 4.0f); };
		float3 out;
		// nobody on foot: slot 3 + first ring-1 cell = retail (-1.75, -0.25) for every vehicle
		for(const char *t : {"APC", "Hummer", "Tank", "Buggy", "Scout"}) {
			CHECK(retailRingSearch(slot(3), float3(retailVehicleSpriteBox(t)), 128, occupied, out));
			CHECK(rel(out) == float2(-1.75f, -0.25f) && out.y == 2.0f);
		}
		// the member on foot: slot 2 + first ring-1 cell = retail (-1, -1.75) (R5.1 / R6.4)
		CHECK(retailRingSearch(slot(2), float3(3, 9, 3), 128, occupied, out));
		CHECK(rel(out) == float2(-1.0f, -1.75f));
		boxes.push_back(retailCentredBox(out, float3(3, 9, 3)));
		// ... pushes the Buggy to (-2, +0.5) and the Scout to (-2.25, +0.75)
		CHECK(retailRingSearch(slot(3), float3(retailVehicleSpriteBox("Buggy")), 128, occupied, out));
		CHECK(rel(out) == float2(-2.0f, 0.5f));
		CHECK(retailRingSearch(slot(3), float3(retailVehicleSpriteBox("Scout")), 128, occupied, out));
		CHECK(rel(out) == float2(-2.25f, 0.75f));
		// the APC parked 6.25 units east of the spawn: the Buggy keeps (-2, +0.5); 2.25 east:
		// (-2.5, +0.5) (R6.4)
		boxes.push_back(retailCentredBox(spawn + float3(1.0f, 0.0f, -25.0f), float3(22, 11, 22)));
		CHECK(retailRingSearch(slot(3), float3(retailVehicleSpriteBox("Buggy")), 128, occupied, out));
		CHECK(rel(out) == float2(-2.0f, 0.5f));
		boxes.back() = retailCentredBox(spawn + float3(1.0f, 0.0f, -9.0f), float3(22, 11, 22));
		CHECK(retailRingSearch(slot(3), float3(retailVehicleSpriteBox("Buggy")), 128, occupied, out));
		CHECK(rel(out) == float2(-2.5f, 0.5f));
		// retail bug E4 fixed: with test_start (the vehicle's arrival) a free slot is used
		// itself; a blocked one falls back to the rings as before
		float3 ring_out;
		CHECK(retailRingSearch(slot(3), float3(retailVehicleSpriteBox("Buggy")), 128, occupied,
							   ring_out));
		CHECK(retailRingSearch(slot(3), float3(retailVehicleSpriteBox("Buggy")), 128, occupied, out,
							   true));
		CHECK(out == ring_out); // the slot is blocked here (the member on foot)
		boxes = {floor_box};
		CHECK(retailRingSearch(slot(3), float3(retailVehicleSpriteBox("APC")), 128, occupied, out,
							   true));
		CHECK(rel(out) == float2(-1.5f, 0.0f) && out.y == 2.0f);
		// no free cell within the rings: false (0x4f6720 then keeps the slot itself)
		boxes = {floor_box, FBox(0.0f, 2.0f, 0.0f, 400.0f, 40.0f, 400.0f)};
		CHECK(!retailRingSearch(slot(3), float3(16, 6, 16), 8, occupied, out));
	}
	g_passed++; printf("  PASS\n"); }
// camp16 (retail7 R7.1 / R7.2): fired specials keep a marker at the squad's position; the encounter
// flash; CONNECTING status dots
static void testCamp16SpecialMarkersConnectDots() {
	printf("Testing camp16 special markers, encounter flash and CONNECTING dots...\n");
	using namespace game;
	// campaign.txt `specials` order: Z01-Z12, Z14-Z27, T01-T04 (bos.cam weight vector index)
	vector<const retail::Location *> specials;
	for(int i = 0; i < retail::g_location_count; i++)
		if(retail::g_locations[i].kind != retail::LocationKind::core)
			specials.push_back(&retail::g_locations[i]);
	CHECK(specials.size() == 30);
	if(specials.size() == 30) {
		CHECK(string(specials[0]->map_file) == "missionz01.xml");
		CHECK(string(specials[11]->map_file) == "missionz12.xml");
		CHECK(string(specials[12]->map_file) == "missionz14.xml");
		CHECK(string(specials[25]->map_file) == "missionz27.xml");
		CHECK(string(specials[26]->map_file) == "missiont01.xml");
		CHECK(specials[0]->radius == 20 && specials[26]->radius == 25);
	}
	// One cell each: Z weight 40, T weight 80. On foot (S = 1.75) the roll fires for
	// r = rand % 40 < 40 / 10 * 0.4 * 1.75 = 2.8 (Z) and r % 80 < 5.6 (T): 7.5 % a frame
	float s = retailWorldMapSpeedFactor(1.0f, false, 1.0f);
	vector<Pair<int>> z = {{2, 40}}, t = {{26, 80}};
	CHECK(retailSpecialRoll(z, 2, s, false) == 2);
	CHECK(retailSpecialRoll(z, 3, s, false) == -1);
	CHECK(retailSpecialRoll(t, 5, s, false) == 26);
	CHECK(retailSpecialRoll(t, 6, s, false) == -1);
	// "Fires within a few pixels" (R7.1): mean frames to fire 40 / 3, each 30 * S / 168 px
	float px_per_frame = 30.0f * s / retail_wm_nominal_fps;
	CHECK(px_per_frame * 40.0f / 3.0f < 5.0f);
	// Encounter flash: counter 1 at once, +1 per 180 ms, runs once it passes 7 (1.26 s)
	CHECK(retailEncounterFlashCount(0.0f) == 1);
	CHECK(retailEncounterFlashCount(0.17f) == 1);
	CHECK(retailEncounterFlashCount(0.19f) == 2);
	CHECK(!retailEncounterFlashDone(1.2f));
	CHECK(retailEncounterFlashDone(1.27f));
	// Markers: a fired special is placed where it fired (truncated); the squad stands there
	auto &state = SinglePlayerMode::campaignState();
	auto saved = state;
	state.special_markers.clear();
	state.world_map_return_x = state.world_map_return_y = -1.0f;
	CHECK(!SinglePlayerMode::worldMapLocationPx("MissionZ03.xml"));
	auto m01 = SinglePlayerMode::worldMapLocationPx("mission01.xml");
	CHECK(m01 && *m01 == float2(4326.0f, 868.0f));
	state.special_markers["missionz03.xml"] = int2(3232, 1612);
	auto z03 = SinglePlayerMode::worldMapLocationPx("MissionZ03.xml");
	CHECK(z03 && *z03 == float2(3232.0f, 1612.0f));
	auto squad = SinglePlayerMode::worldMapSquadPx("MissionZ03.xml");
	CHECK(squad && *squad == float2(3232.0f, 1612.0f));
	CHECK(!SinglePlayerMode::worldMapSquadPx("missionY01.xml"));
	state.world_map_return_x = 2000.5f;
	state.world_map_return_y = 1500.25f;
	squad = SinglePlayerMode::worldMapSquadPx("missionY01.xml");
	CHECK(squad && *squad == float2(2000.5f, 1500.25f));
	state = saved;
	// CONNECTING row (0x6420f0): status-code many dots, 10 px apart from the first dot
	CHECK(mpConnectStatusDots(MpConnectStatus::lobby) == 0);
	CHECK(mpConnectStatusDots(MpConnectStatus::select) == 1);
	CHECK(mpConnectStatusDots(MpConnectStatus::wait) == 2);
	CHECK(mpConnectStatusDots(MpConnectStatus::spawning) == 3);
	CHECK(mpConnectStatusDots(MpConnectStatus::ready) == 4);
	CHECK(mpConnectStatus(false, false, false, false) == MpConnectStatus::lobby);
	CHECK(mpConnectStatus(true, true, false, false) == MpConnectStatus::wait);
	CHECK(mpConnectDotX(0) == 331.0f && mpConnectDotX(3) == 361.0f);
	g_passed++; printf("  PASS\n"); }

static void testAi17SentryLeftovers() {
	printf("testAi17SentryLeftovers\n");
	// Flag 0x20: the vehicle the attacker rides (attacker+0x193) counts as the attacker
	RetailAttackState st;
	st.target_is_own_vehicle = true;
	CHECK(retailAttackCheckFlags(st) == attack_bad_target);
	// Timers 0x53df00: 0.15 s think, 0.075 s engaged, 0.5 s search, 1 s walk-up
	CHECK(retail_sentry_think_seconds == 0.15 && retail_sentry_engaged_think_seconds == 0.075);
	CHECK(retail_sentry_search_seconds == 0.5 && retail_sentry_pursue_seconds == 1.0);
	// Popup turrets: hidden while down or going down; rising / up counts as up; others never
	CHECK(retailSentryTurretHidden(true, false));
	CHECK(!retailSentryTurretHidden(true, true));
	CHECK(!retailSentryTurretHidden(false, false));
	// A hidden turret is skipped by the general search, an up one is a candidate
	{
		std::vector<RetailSentryUnit> enemies(2);
		enemies[0].id = 7;
		enemies[0].hidden_turret = true;
		enemies[0].dist_sq = 1.0f;
		enemies[1].id = 9;
		enemies[1].dist_sq = 4.0f;
		auto r = retailSentrySearch(2, false, -1, false, {}, enemies);
		CHECK(r.found && r.target == 9);
		enemies[0].hidden_turret = false;
		CHECK(retailSentrySearch(2, false, -1, false, {}, enemies).target == 7);
		// Off: only the commanded target
		CHECK(!retailSentrySearch(0, false, -1, false, {}, enemies).found);
		CHECK(retailSentrySearch(0, false, 5, true, {}, enemies).target == 5);
	}
	// Think outcomes: face (flags, threshold met), pursue (commanded melee out of reach)
	CHECK(retailSentryShot(attack_blocked, 80, 33, false, false, 20.0f, 5.0f) ==
		  RetailSentryShot::face);
	CHECK(retailSentryShot(attack_bad_range, 80, 33, true, true, 1.0f, 4.0f) ==
		  RetailSentryShot::pursue);
	CHECK(retailSentryShot(0, 80, 33, false, false, 20.0f, 5.0f) == RetailSentryShot::fire);
	// Aimed Torso (zone 6): penalty 0, location Torso (crit bonus 3); unaimed: location none
	CHECK(retailAimPenalty(aim_zone_aimed_torso) == 0 && retailAimPenalty(0) == 0);
	CHECK(retailLocationFromAimZone(aim_zone_aimed_torso, 0.9f) == RetailLoc::torso);
	CHECK(retailLocationFromAimZone(0, 0.9f) == RetailLoc::none);
	CHECK(retailLocationCritBonus(RetailLoc::torso) == 3 &&
		  retailLocationCritBonus(RetailLoc::none) == 0);
	CHECK(retailSentryAimLocation(true, aim_zone_aimed_torso) == aim_zone_aimed_torso);
	CHECK(retailSentryAimLocation(false, aim_zone_aimed_torso) == 0);
	// 0x520ac0 step B: the other hand's natural weapon is evaluated (empty Hand1: punch,
	// empty Hand2: kick, e.g. the deathclaw gore); no kick proto: skipped
	CHECK(aiOtherHandHasAttackItem(false, 1, true));
	CHECK(aiOtherHandHasAttackItem(false, 0, false));
	CHECK(!aiOtherHandHasAttackItem(false, 1, false));
	CHECK(aiOtherHandHasAttackItem(true, 1, false));
	// a melee active attack (< 5 tiles) and a usable natural other attack: 30 % swap
	CHECK(aiSwapsHands(true, true, 1.0f, 1.0f, 0.1f));
	CHECK(!aiSwapsHands(true, true, 1.0f, 1.0f, 0.5f));
	g_passed++;
	printf("  PASS\n");
}

// blk1: MP timed effects (the live sheet rebuilt from a changed soldier sheet keeps the running
// effects' deltas) and the MP disarm parameters (0x5d0750 / 0x5e6ac0)
void testBlk1MpEffectsTraps() {
	printf("[TEST] blk1: MP live sheet re-applies timed effects; MP trap disarm sides...\n");
	struct Host : RetailEffectHost {
		void adjustHP(int) override {}
		float random() override { return 0.5f; }
	} host;
	SoldierRPG base;
	base.str = 5;
	base.agi = 6;
	base.skills[(int)SkillId::small_guns] = 40;
	TimedEffect buff;
	buff.item = "buffout";
	buff.stage = 0;
	buff.remaining = 3600.0;
	buff.applied = true;
	buff.mods = {{"strength", 2}, {"smallGuns", 5}, {"maxHitPoints", 3}};
	// A rebuilt sheet (level-up: small guns bought +10) with the same effect
	SoldierRPG fresh = base;
	fresh.skills[(int)SkillId::small_guns] += 10;
	fresh.timed_effects = {buff};
	reapplyTimedEffects(fresh, host);
	CHECK(fresh.str == base.str + 2);
	CHECK(fresh.skills[(int)SkillId::small_guns] == base.skills[(int)SkillId::small_guns] + 15);
	CHECK(fresh.timed_effects[0].applied && fresh.timed_effects[0].mods.size() == 3);
	CHECK(timedEffectMod(fresh, "maxHitPoints") == 3);
	// The effect ends: the deltas come off the rebuilt sheet
	advanceTimedEffects(fresh, 3600.0 + 1.0, host);
	CHECK(fresh.timed_effects.empty() && fresh.str == base.str);
	CHECK(fresh.skills[(int)SkillId::small_guns] == base.skills[(int)SkillId::small_guns] + 10);
	// Not applied (withdrawal waiting): nothing re-applied
	SoldierRPG idle = base;
	TimedEffect waiting = buff;
	waiting.applied = false;
	idle.timed_effects = {waiting};
	reapplyTimedEffects(idle, host);
	CHECK(idle.str == base.str);

	// Disarming a trap another player set: its Skill Roll is added (not the setter's side);
	// Traps 60 vs Difficulty 20 + Skill Roll 40 -> chance 0 < 100 - 50: boggled. The owner is
	// never boggled; the owner's ally (same team) does not add the Skill Roll.
	RetailDisarmParams enemy;
	enemy.traps_skill = 60;
	enemy.difficulty = 20;
	enemy.skill_roll = 40;
	int d = 0;
	CHECK(retailDisarmTrap(enemy, 50, 50, &d) == RetailDisarmOutcome::boggled && d == 60);
	RetailDisarmParams ally = enemy;
	ally.own_side = ally.same_team = true;
	ally.traps_skill = 80; // chance 60: not boggled (an ally is, below 50)
	CHECK(retailDisarmTrap(ally, 10, 50, &d) == RetailDisarmOutcome::disarmed && d == 20);
	RetailDisarmParams owner = ally;
	owner.owner = true;
	owner.traps_skill = 10; // chance -10: a plain failure, still disarmed on the own side
	CHECK(retailDisarmTrap(owner, 30, 99, &d) == RetailDisarmOutcome::disarmed);
	// Disarm XP: retail needed an xpflag no trap has (bug S10); fixed: player-set traps give it
	CHECK(retailDisarmXP(true, 60, 20, false) == 60);
	g_passed++; printf("  PASS\n"); }

// blk2: ladder landings (mission06 Nuka truck / mission12 pump house) and the retail
// demeanour decay scale 0x51f360 (Move State priority)
static void testBlk2LadderLandings() {
	printf("testBlk2LadderLandings\n");
	// mission06 fire escape: ground -> truck top (y 140) -> roof; the truck is 10 x 12 x 32
	IBox truck(int3(895, 128, 665), int3(905, 140, 697));
	IBox up_to_truck(int3(905, 128, 666), int3(906, 140, 668));
	IBox truck_to_roof(int3(895, 140, 679), int3(896, 157, 681));
	CHECK(isLadderLanding(up_to_truck, truck));   // top end
	CHECK(isLadderLanding(truck_to_roof, truck)); // foot stands on it
	// mission12: the pump house roof (y 32) at the top of a 21..33 ladder
	IBox pump(int3(11, 21, 448), int3(20, 32, 462));
	CHECK(isLadderLanding(IBox(int3(17, 21, 462), int3(20, 33, 465)), pump));
	// Not a landing: a box away from the column, a top far from both ends, a thin object
	CHECK(!isLadderLanding(IBox(int3(930, 128, 666), int3(931, 140, 668)), truck));
	CHECK(!isLadderLanding(IBox(int3(905, 100, 666), int3(906, 120, 668)), truck));
	CHECK(!isLadderLanding(up_to_truck, IBox(int3(902, 128, 666), int3(905, 140, 668))));
	// 0x51f360 decay scale clamp((P - 5) * 0.2 + 1, 0.2, 1.4) (ai9)
	CHECK(std::abs(aiDecayFactor(0) - 0.2f) < 1e-5f);
	CHECK(std::abs(aiDecayFactor(5) - 1.0f) < 1e-5f);
	CHECK(std::abs(aiDecayFactor(10) - 1.4f) < 1e-5f);
	// NPC radiation: Glowing One aura dose 2 rads x (1 - resist / 100) (0x57cb90; retail bug
	// C15 fixed, retail used trunc(resist / 100))
	CHECK(retailGlowingAuraRads(0) == 2 && retailGlowingAuraRads(60) == 0);
	CHECK(retailGlowingAuraRads(100) == 0);
	g_passed++; printf("  PASS\n"); }

static void testBlk3SaveListPictures() {
	printf("testBlk3SaveListPictures\n");
	namespace fs = std::filesystem;
	using namespace std::chrono;
	auto solid = [](int2 size, IColor col) {
		PodVector<IColor> pixels(size.x * size.y);
		for(auto &p : pixels)
			p = col;
		return Image(std::move(pixels), size, VColorFormat::rgba8_unorm);
	};
	auto at = [](const Image &img, int x, int y) { return img.row<IColor>(y)[x]; };

	// List order (0x4bebb0 / 0x4c7800): time_write in whole seconds, newest first; saves of the
	// same second in directory order (case-insensitive file name, QuickSave by its name)
	{
		auto t0 = fs::file_time_type(seconds(1000000));
		auto entry = [&](string slot, fs::file_time_type t) {
			SaveFileEntry e;
			e.slot = slot;
			e.mtime = t;
			return e;
		};
		vector<SaveFileEntry> files = {
			entry("R4x", t0 + seconds(5)),
			entry("quicksave", t0 + seconds(10) + milliseconds(100)),
			entry("R6 save test", t0 + seconds(10) + milliseconds(900)),
			entry("lab", t0 + seconds(2)),
			entry("Edit Test", t0 + seconds(2) + milliseconds(500)),
			entry("New Save Game", t0 + seconds(20)),
		};
		sortSaveFiles(files);
		vector<string> order;
		for(auto &f : files)
			order.push_back(f.slot);
		// r6_save_list2: R6 save test before QuickSave (written in the same second here: the
		// name decides), then R4x; equal seconds ignore the sub-second part
		vector<string> expected = {"New Save Game", "quicksave", "R6 save test", "R4x", "Edit Test", "lab"};
		CHECK(order == expected);
		CHECK(saveFileListName(files[1]) == "QuickSave");
	}

	// Triangle filter: a flat image stays flat, a 2:1 shrink averages pixel pairs, sizes match
	{
		auto flat = resampleSaveImage(solid(int2(800, 472), IColor(10, 200, 30, 255)),
									  IRect(0, 0, 800, 472), save_preview_size);
		CHECK(flat.size() == save_preview_size);
		bool same = true;
		for(int y = 0; y < flat.height(); y++)
			for(auto c : flat.row<IColor>(y))
				same &= c.r == 10 && c.g == 200 && c.b == 30;
		CHECK(same);
		PodVector<IColor> stripes(8 * 2);
		for(int i = 0; i < 16; i++)
			stripes[i] = (i % 8) < 4 ? IColor(0, 0, 0, 255) : IColor(240, 240, 240, 255);
		Image src(std::move(stripes), int2(8, 2), VColorFormat::rgba8_unorm);
		auto half = resampleSaveImage(src, IRect(0, 0, 8, 2), int2(4, 1));
		CHECK(at(half, 0, 0).r == 0 && at(half, 3, 0).r == 240);
		CHECK(at(half, 1, 0).r > 0 && at(half, 1, 0).r < 120);   // tent reaches the edge
		CHECK(at(half, 2, 0).r > 120 && at(half, 2, 0).r < 240);
		// Thumbnail = the preview filtered to 128x76 (not a second capture)
		CHECK(makeSaveThumbnail(flat).size() == save_thumbnail_size);
		CHECK(at(makeSaveThumbnail(flat), 64, 38).g == 200);
	}

	// Shot rectangle: 800x472 above the HUD at 800x600; centred and zoomed on bigger views
	CHECK(retailSaveShotRect(int2(800, 600), 128, 1.0f) == IRect(0, 0, 800, 472));
	CHECK(retailSaveShotRect(int2(1024, 768), 128, 1.0f) == IRect(112, 84, 912, 556));
	{ // zoom 2: 1600x944 shrunk to the 1024x640 view at the same aspect (1px rounding)
		auto r = retailSaveShotRect(int2(1024, 768), 128, 2.0f);
		CHECK(r.width() == 1024 && std::abs(r.height() - 604) <= 1 && r.y() >= 0 && r.ey() <= 640);
	}
	// World map: content outside the map widget is black
	{
		auto frame = solid(int2(100, 100), IColor(250, 250, 250, 255));
		auto pic = makeSavePicture(frame, IRect(0, 0, 100, 60), int2(100, 60), IRect(0, 0, 50, 100));
		CHECK(at(pic, 10, 30).r == 250 && at(pic, 90, 30).r == 0);
	}

	// Grey (Rec. 709) and face tint
	{
		auto grey = saveGreyscale(solid(int2(2, 2), IColor(255, 0, 0, 255)));
		CHECK(at(grey, 0, 0).r == 54 && at(grey, 0, 0).g == 54); // 0.212671 * 255
		auto face = makeSaveFace(solid(int2(75, 100), IColor(0, 255, 0, 255)));
		CHECK(face.size() == save_face_size && at(face, 12, 16).r == 182); // 0.71516 * 255
		SaveHeader h;
		h.faces = {"a", "b"};
		h.face_hp = {37.0f, 0.0f};
		auto alive = saveFaceTint(h, 0), dead = saveFaceTint(h, 1);
		CHECK(std::abs(alive.r - (0.25f + 0.75f * 60 / 255.0f)) < 0.01f);
		CHECK(std::abs(alive.g - (0.25f + 0.75f * 248 / 255.0f)) < 0.01f);
		CHECK(std::abs(alive.b - 0.25f) < 0.01f);
		CHECK(std::abs(dead.r - 0.4f) < 0.01f && dead.r == dead.g && dead.g == dead.b);
		// No stored HP (older saves): alive; world-map saves follow the HP (bug W5 fixed)
		SaveHeader old_h;
		old_h.faces = {"a"};
		CHECK(saveFaceTint(old_h, 0).g > 0.9f);
		h.on_world_map = true;
		CHECK(saveFaceTint(h, 0).g > 0.9f && std::abs(saveFaceTint(h, 1).g - 0.4f) < 0.01f);
	}

	// Header round trip with the face pictures and HP; old headers without them still parse
	{
		SaveHeader header;
		header.description = "blk3";
		header.faces = {"CORE_prefab1", "mp_hf01"};
		header.face_hp = {37.0f, -2.5f};
		header.face_pictures = {solid(save_face_size, IColor(90, 90, 90, 255)),
								solid(save_face_size, IColor(30, 30, 30, 255))};
		header.preview = solid(save_preview_size, IColor(1, 2, 3, 255));
		header.thumbnail = makeSaveThumbnail(header.preview);
		string text = "<campaign>\n" + formatSaveHeader(header) + "</campaign>\n";
		auto parsed = parseSaveHeader(text, true);
		CHECK(parsed.faces == header.faces);
		CHECK(parsed.face_hp.size() == 2 && parsed.face_hp[0] == 37.0f && parsed.face_hp[1] == -2.5f);
		CHECK(parsed.face_pictures.size() == 2 && parsed.face_pictures[1].size() == save_face_size);
		CHECK(parsed.face_pictures.size() == 2 && at(parsed.face_pictures[1], 3, 3).r == 30);
		CHECK(at(parsed.preview, 5, 5).b == 3 && parsed.thumbnail.size() == save_thumbnail_size);
		auto no_images = parseSaveHeader(text, false);
		CHECK(no_images.face_pictures.empty() && no_images.face_hp.size() == 2);
		// A v3 header written before blk3: faces by name, no HP / pictures
		string old_text = "<campaign>\n  <save_version>3</save_version>\n  <save_header>\n"
						  "    <save_description>old</save_description>\n"
						  "    <save_face>CORE_rex</save_face>\n  </save_header>\n"
						  "  <current_map>mission01.xml</current_map>\n</campaign>\n";
		auto old = parseSaveHeader(old_text, true);
		CHECK(old.version == 3 && old.faces.size() == 1 && old.face_pictures.empty() &&
			  old.face_hp.empty());
		CHECK(saveFaceTint(old, 0).g > 0.9f);
	}

	// Saves without the new fields (and v1 saves without any header) still load and list
	{
		fs::create_directories("data/saves");
		string slot = "blk3 old save";
		{
			std::ofstream f(saveFilePath(slot));
			f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<campaign>\n"
				 "  <save_version>3</save_version>\n  <save_header>\n"
				 "    <save_description>blk3 old save</save_description>\n"
				 "    <save_face>CORE_rex</save_face>\n  </save_header>\n"
				 "  <current_map>mission01.xml</current_map>\n</campaign>\n";
		}
		auto hdr = loadSaveHeader(saveFilePath(slot), true);
		CHECK(hdr && hdr->faces.size() == 1 && hdr->face_pictures.empty());
		string map;
		CHECK(SinglePlayerMode::loadCampaignSlot(slot, map) && map == "mission01.xml");
		bool listed = false;
		for(auto &f : listSaveFiles())
			listed |= f.slot == slot;
		CHECK(listed);
		std::error_code ec;
		fs::remove(saveFilePath(slot), ec);
	}
	g_passed++; printf("  PASS\n"); }

static void testCamp17KeptMapsUnknownLocations() {
	printf("Testing camp17 kept location maps and Unknown locations...\n");
	using namespace game;
	// 0x6a0020: core missions, bunkers and specials / traders are saved as
	// user/$$current$$/<map>.sav; random encounters go to random.sav and are never re-entered
	CHECK(mapKeepsState("mission01.xml") && mapKeepsState("Mission01.xml"));
	CHECK(mapKeepsState("bunker05.xml") && mapKeepsState("MissionZ03.xml"));
	CHECK(mapKeepsState("MissionT04.xml"));
	CHECK(!mapKeepsState("missionY01.xml") && !mapKeepsState("tut1.xml") && !mapKeepsState(""));
	CHECK(mapStateKey("MissionZ03.xml") == "missionz03.xml");

	auto &state = SinglePlayerMode::campaignState();
	auto saved = state;
	state = CampaignState();
	WorldDeltaState kept;
	kept.map_name = "MissionZ03.xml";
	kept.open_door_positions.push_back(int3(10, 0, 20));
	kept.trigger_vm_state = "M:3,0;V:x=1";
	WorldDeltaState::ActorState a;
	a.idx = 42;
	a.proto = "Raider_male";
	a.pos = float3(12.5f, 1.0f, 30.25f);
	a.angle = 1.5f;
	a.hp = -3;
	a.dead = true;
	a.active_hand = 1;
	a.hands[0] = "pistol_10mm";
	a.hand_counts[0] = 1;
	a.items.emplace_back("stimpak", 2);
	kept.actor_states.push_back(a);
	kept.ground_items_saved = true;
	state.map_states[mapStateKey(kept.map_name)] = kept;
	WorldDeltaState kept2;
	kept2.map_name = "mission01.xml";
	state.map_states[mapStateKey(kept2.map_name)] = kept2;
	state.uncovered_missions.insert("bunker02.xml");
	string slot = "camp17 unit test";
	CHECK(SinglePlayerMode::saveCampaignSlot(slot, "bunker01.xml"));
	state = CampaignState();
	string map;
	CHECK(SinglePlayerMode::loadCampaignSlot(slot, map) && map == "bunker01.xml");
	CHECK(state.map_states.size() == 2 && state.world_delta.map_name.empty());
	auto it = state.map_states.find("missionz03.xml");
	CHECK(it != state.map_states.end());
	if(it != state.map_states.end()) {
		const auto &d = it->second;
		CHECK(d.map_name == "MissionZ03.xml" && d.open_door_positions.size() == 1);
		CHECK(d.trigger_vm_state == kept.trigger_vm_state);
		CHECK(d.actor_states.size() == 1);
		if(d.actor_states.size() == 1) {
			const auto &b = d.actor_states[0];
			CHECK(b.idx == 42 && b.proto == "Raider_male" && b.dead && b.hp == -3);
			CHECK(distance(b.pos, a.pos) < 0.001f && std::abs(b.angle - 1.5f) < 0.001f);
			CHECK(b.active_hand == 1 && b.hands[0] == "pistol_10mm" && b.hand_counts[0] == 1);
			CHECK(b.hands[1].empty() && b.armour.empty() && b.items == a.items);
		}
	}
	CHECK(state.uncovered_missions.count("bunker02.xml") == 1);
	// A mid-mission save of a kept map writes its delta once, not a second copy
	state.world_delta = kept2;
	CHECK(SinglePlayerMode::saveCampaignSlot(slot, "mission01.xml"));
	state = CampaignState();
	CHECK(SinglePlayerMode::loadCampaignSlot(slot, map) && map == "mission01.xml");
	CHECK(state.world_delta.map_name == "mission01.xml" && state.map_states.size() == 1 &&
		  state.map_states.count("missionz03.xml"));
	std::error_code ec;
	std::filesystem::remove(saveFilePath(slot), ec);
	state = saved;
	g_passed++; printf("  PASS\n"); }

static void testFin18SayVisibility() {
	printf("[TEST] fin18: retail sense term 0x5e3210 and +0xb2 0x20 for Say:...\n");
	float3 origin(0, 0, 0);
	CHECK(retailSightPoint(FBox(origin, float3(4, 10, 6))) == float3(2, 9, 3));
	CHECK(retailSightInRange(origin, float3(200, 0, 0)));
	CHECK(!retailSightInRange(origin, float3(200, 1, 0)));
	CHECK(!retailSightInRange(origin, float3(201, 0, 0)));
	auto scan = retailSightSphere(origin, float2(1, 0), 8, false);
	CHECK(scan.radius == 88 && scan.contains(float3(120, 0, 0)));
	CHECK(!scan.contains(float3(-60, 0, 0)));
	auto asleep = retailSightSphere(origin, float2(1, 0), 8, true);
	CHECK(asleep.contains(float3(12, 0, 0)) && !asleep.contains(float3(12, 1, 0)));
	CHECK(retailSightInRange(origin, float3(160, 0, 0)));
	CHECK(!retailSenses(origin, float3(160, 0, 0), 8));
	// 1.2 x PE retail tiles (4 FreeFT units each), 3-D, height difference in (-1, 2.5) tiles
	float3 me(100, 0, 100);
	CHECK(retailSenses(me, float3(100 + 4 * 5.9f, 0, 100), 5));	// 5.9 < 6
	CHECK(!retailSenses(me, float3(100 + 4 * 6.0f, 0, 100), 5));	// strict
	CHECK(retailSenses(me, float3(100 + 4 * 4, 0, 100 + 4 * 4), 5)); // 5.66 tiles
	CHECK(!retailSenses(me, float3(100, 4 * 2.5f, 100), 8));		 // 2.5 up: no
	CHECK(retailSenses(me, float3(100, 4 * 2.4f, 100), 8));
	CHECK(!retailSenses(me, float3(100, -4.0f, 100), 8)); // 1 tile down: no
	CHECK(retailSenses(me, float3(100, -3.9f, 100), 8));
	CHECK(!retailSenses(me, float3(101, 0, 100), 0));	// no Perception
	CHECK(retailSenses(me, float3(100 + 4 * 11.9f, 0, 100), 10));
	// bit 0x20: sense sets it, sight clears it, neither keeps it while still drawn
	CHECK(retailSensedOnly(false, RetailSight::sensed, true));
	CHECK(!retailSensedOnly(true, RetailSight::seen, true));
	CHECK(retailSensedOnly(true, RetailSight::none, true));
	CHECK(!retailSensedOnly(true, RetailSight::none, false));
	CHECK(!retailSensedOnly(false, RetailSight::none, true));
	// Say: label needs 0x10 (shown) and not 0x20 (isEntitySeen)
	CHECK(mpSayShow(true, false) == MpSayShow::nothing);
	g_passed++; printf("  PASS\n"); }

static void testFin19aListSpawnedArrival() {
	printf("Testing fin19a location list, spawned units, arrival slots...\n");
	using namespace game;
	auto &state = SinglePlayerMode::campaignState();
	auto saved = state;
	state = CampaignState();
	// 0x6a87d0: append once, in order; keys resolve to the map; specials / traders are not
	// location records of the list
	noteLocationVisited(state, "mission01.xml");
	noteLocationVisited(state, "mission_name_B01");
	noteLocationVisited(state, "Mission01.xml");
	noteLocationVisited(state, "MissionZ03.xml");
	noteLocationVisited(state, "MissionT01.xml");
	noteLocationVisited(state, "mission_name_08"); // Springfield = mission09.xml
	CHECK((state.visited_locations ==
		   vector<string>{"mission01.xml", "bunker01.xml", "mission09.xml"}));

	// A unit spawned after the map load is saved with its proto and state (<spawned_actor>)
	WorldDeltaState kept;
	kept.map_name = "mission03.xml";
	WorldDeltaState::ActorState a;
	a.idx = 900;
	a.proto = "raider_male:raider_armour";
	a.pos = float3(40.0f, 8.0f, 50.0f);
	a.hp = 7;
	a.items.emplace_back("stimpak", 1);
	a.spawned = true;
	a.faction = 3;
	a.ai = true;
	a.max_hp = 31;
	a.xp_reward = 120;
	a.tag = "Raider_Leader";
	a.retail_unarmed = "450";
	kept.actor_states.push_back(a);
	WorldDeltaState::ActorState m = a;
	m.spawned = false;
	m.idx = 12;
	kept.actor_states.push_back(m);
	state.map_states[mapStateKey(kept.map_name)] = kept;
	string slot = "fin19a unit test";
	CHECK(SinglePlayerMode::saveCampaignSlot(slot, "bunker01.xml"));
	auto list = state.visited_locations;
	state = CampaignState();
	string map;
	CHECK(SinglePlayerMode::loadCampaignSlot(slot, map));
	CHECK(state.visited_locations == list);
	auto it = state.map_states.find("mission03.xml");
	CHECK(it != state.map_states.end() && it->second.actor_states.size() == 2);
	if(it != state.map_states.end() && it->second.actor_states.size() == 2) {
		const auto &b = it->second.actor_states[0], &c = it->second.actor_states[1];
		CHECK(b.spawned && b.proto == a.proto && b.faction == 3 && b.ai && b.max_hp == 31);
		CHECK(b.xp_reward == 120 && b.tag == "Raider_Leader" && b.retail_unarmed == "450");
		CHECK(b.hp == 7 && b.items == a.items && distance(b.pos, a.pos) < 0.001f);
		CHECK(!c.spawned && c.idx == 12 && c.proto == a.proto);
	}
	std::error_code ec;
	std::filesystem::remove(saveFilePath(slot), ec);
	state = saved;

	// A version 5 save has no list: the known locations in bos.cam record order
	{
		string old_slot = "fin19a old save";
		{
			std::ofstream f(saveFilePath(old_slot));
			f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<campaign>\n"
				 "  <save_version>5</save_version>\n"
				 "  <current_map>bunker01.xml</current_map>\n"
				 "  <unlocked_mission>mission03.xml</unlocked_mission>\n"
				 "  <completed_mission>mission01.xml</completed_mission>\n"
				 "  <unlocked_mission>bunker01.xml</unlocked_mission>\n"
				 "</campaign>\n";
		}
		state = CampaignState();
		string lm;
		CHECK(SinglePlayerMode::loadCampaignSlot(old_slot, lm) && lm == "bunker01.xml");
		CHECK((state.visited_locations ==
			   vector<string>{"mission01.xml", "mission03.xml", "bunker01.xml"}));
		std::filesystem::remove(saveFilePath(old_slot), ec);
		state = saved;
	}

	// 0x4f6720 slots by list index (FreeFT = (-4 rz, -4 rx) of the retail offset): a 3-man
	// squad on foot takes slots 0, 1, 2; with a vehicle it takes slot 3 (veh17)
	float sx = 0, sz = 0;
	retailSpawnSlotOffset(0, sx, sz);
	CHECK(std::abs(sx) < 1e-4f && std::abs(sz + 6.0f) < 1e-4f);
	retailSpawnSlotOffset(3, sx, sz);
	CHECK(std::abs(sx) < 1e-4f && std::abs(sz - 6.0f) < 1e-4f);
	retailSpawnSlotOffset(1, sx, sz);
	CHECK(std::abs(sx - 1.299038f * 4.0f) < 1e-3f && std::abs(sz + 3.0f) < 1e-3f);
	g_passed++; printf("  PASS\n"); }

static void testFin19bSentrySave() {
	printf("Testing fin19b SentryAI save (0x5402e0)...\n");
	using namespace game;
	namespace fs = std::filesystem;
	fs::create_directories("data/saves");
	auto &state = SinglePlayerMode::campaignState();
	auto saved = state;
	state = CampaignState();
	state.squad_roster = {"Tester"};
	SoldierRPG &rpg = state.soldiers["Tester"];
	// mode +0x1ad, accuracy +0x1b1, location +0x1b5, repathTime +0x1a5, currentTarget +0x1b9,
	// userTarget +0x1bd (the commanded CTB attack: its mode, kick and AP too)
	rpg.sentry_mode = 1;
	rpg.sentry_threshold = 3;
	rpg.sentry_aim_zone = 2;
	rpg.sentry_next_think = 5.0; // not saved (+0x171)
	rpg.sentry_saved.valid = true;
	rpg.sentry_saved.repath = 0.5;
	rpg.sentry_saved.target = 42;
	rpg.sentry_saved.user_target = 17;
	rpg.sentry_saved.user_mode = (int)AttackMode::punch;
	rpg.sentry_saved.user_kick = true;
	rpg.sentry_saved.user_ap = 4.5f;
	string slot = "fin19b sentry save";
	CHECK(SinglePlayerMode::saveCampaignSlot(slot, "mission01.xml"));
	state = CampaignState();
	string map;
	CHECK(SinglePlayerMode::loadCampaignSlot(slot, map) && map == "mission01.xml");
	{
		auto it = state.soldiers.find("Tester");
		CHECK(it != state.soldiers.end());
		const auto &r = it->second;
		CHECK(r.sentry_mode == 1 && r.sentry_threshold == 3 && r.sentry_aim_zone == 2);
		CHECK(r.sentry_next_think == 0.0 && r.sentry_next_search == 0.0);
		const auto &sv = r.sentry_saved;
		CHECK(sv.valid && sv.target == 42 && sv.user_target == 17);
		CHECK(sv.user_mode == (int)AttackMode::punch && sv.user_kick && sv.user_ap == 4.5f);
		CHECK(std::abs(sv.repath - 0.5) < 1e-6);
	}
	auto loaded = loadSaveHeader(saveFilePath(slot), false);
	CHECK(loaded && loaded->version == current_save_version);
	std::error_code ec;
	fs::remove(saveFilePath(slot), ec);

	// A version 4 save (no <sentry>) keeps the 0x53de60 defaults: 33 %, Torso
	{
		string old_slot = "fin19b old save";
		{
			std::ofstream f(saveFilePath(old_slot));
			f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<campaign>\n"
				 "  <save_version>4</save_version>\n"
				 "  <current_map>mission01.xml</current_map>\n"
				 "  <soldiers>\n    <soldier>\n      <name>Old</name>\n"
				 "    </soldier>\n  </soldiers>\n</campaign>\n";
		}
		state = CampaignState();
		CHECK(SinglePlayerMode::loadCampaignSlot(old_slot, map) && map == "mission01.xml");
		auto it = state.soldiers.find("Old");
		CHECK(it != state.soldiers.end());
		if(it != state.soldiers.end()) {
			CHECK(it->second.sentry_mode == -1 && it->second.sentry_threshold == 2);
			CHECK(it->second.sentry_aim_zone == aim_zone_aimed_torso);
			CHECK(!it->second.sentry_saved.valid);
			CHECK(sentryThresholdPercent(it->second.sentry_threshold) ==
				  retail_sentry_default_threshold);
		}
		fs::remove(saveFilePath(old_slot), ec);
	}
	state = saved;
	g_passed++; printf("  PASS\n"); }

static void testFin20AttackCommandOpenMission() {
	printf("Testing fin20 attack command approach (0x546760) and Open Mission queue (0x6a7c30)...\n");
	using namespace game;
	namespace fs = std::filesystem;
	// 0x546760: only a mode "Maximum Range" strictly inside (0.5, 3.0) tiles approaches
	CHECK(retailCommandApproaches(1.0f) && retailCommandApproaches(2.9f));
	CHECK(!retailCommandApproaches(0.5f) && !retailCommandApproaches(3.0f) &&
		  !retailCommandApproaches(25.0f));
	// The command and its run bit (+0x17 bit 0) survive the order stream (flags bit 128)
	{
		AttackOrder order(AttackMode::punch, float3(1, 2, 3));
		order.m_player_command = true;
		order.m_command_run = true;
		order.m_hand = 1;
		auto saver = memorySaver();
		order.save(saver);
		auto loader = memoryLoader(saver.data());
		AttackOrder loaded(loader);
		CHECK(loaded.m_player_command && loaded.m_command_run && loaded.m_hand == 1);
		AttackOrder walk(none, float3(0, 0, 0));
		walk.m_player_command = true;
		auto saver2 = memorySaver();
		walk.save(saver2);
		auto loader2 = memoryLoader(saver2.data());
		AttackOrder loaded2(loader2);
		CHECK(loaded2.m_player_command && !loaded2.m_command_run);
		AttackOrder ai(none, float3(0, 0, 0));
		auto saver3 = memorySaver();
		ai.save(saver3);
		auto loader3 = memoryLoader(saver3.data());
		AttackOrder loaded3(loader3);
		CHECK(!loaded3.m_player_command && !loaded3.m_command_run);
	}
	// Open Mission only queues (campaign +0x101); the queue is saved with the campaign
	fs::create_directories("data/saves");
	auto &state = SinglePlayerMode::campaignState();
	auto saved = state;
	state = CampaignState();
	state.pending_open_missions = {"mission_name_03", "mission_name_02"};
	string slot = "fin20 open mission queue";
	CHECK(SinglePlayerMode::saveCampaignSlot(slot, "bunker01.xml"));
	state = CampaignState();
	string map;
	CHECK(SinglePlayerMode::loadCampaignSlot(slot, map) && map == "bunker01.xml");
	CHECK((state.pending_open_missions == vector<string>{"mission_name_03", "mission_name_02"}));
	// An unknown name opens nothing, and the queue empties either way (0x477510 pops it all)
	state.pending_open_missions = {"no_such_mission_name"};
	auto opened = applyPendingOpenMissions(state);
	CHECK(opened.empty() && state.pending_open_missions.empty() && state.unlocked_missions.empty());
	std::error_code ec;
	fs::remove(saveFilePath(slot), ec);
	state = saved;
	g_passed++; printf("  PASS\n"); }

static void testBin5WheelAndMpHeal() {
	printf("testBin5WheelAndMpHeal\n");
	using namespace game;
	// List wheel 0x6ce1d0 / 0x6c84a0: 30 px per notch, clamped by 0x6ce000 to
	// [0, content - max(1, min(content, page))]
	CHECK(retail_list::wheel_px == 30);
	CHECK(retail_list::wheelScroll(0, -1, 468, 360) == 30);
	CHECK(retail_list::wheelScroll(0, -2, 468, 360) == 60); // two notches in one event
	CHECK(retail_list::wheelScroll(30, -3, 468, 360) == 108);
	CHECK(retail_list::wheelScroll(108, 1, 468, 360) == 78);
	CHECK(retail_list::wheelScroll(10, 1, 468, 360) == 0);
	CHECK(retail_list::wheelScroll(0, -1, 72, 360) == 0); // fits: no scrolling
	CHECK(retail_list::wheelScroll(0, -1, 0, 360) == 0);
	CHECK(retail_list::clampScroll(500, 7 * 102, 481) == 7 * 102 - 481); // save list, 7 saves
	// MP natural healing (0x57c770): radiation level EN and healRate deltas (table 0x8a9110)
	SoldierRPG rpg;
	rpg.str = 5, rpg.per = 5, rpg.end = 5, rpg.cha = 5, rpg.intel = 5, rpg.agi = 5, rpg.lck = 5;
	int base = retailDerivedStats(rpg).heal_rate;
	CHECK(base == 1);
	CHECK(mpNaturalHealRate(rpg, 0) == base && mpNaturalHealRate(rpg, 150) == base);
	CHECK(mpNaturalHealRate(rpg, 250) == base - 3);  // level 2
	CHECK(mpNaturalHealRate(rpg, 700) == 1 - 10);    // level 4: EN 2 -> 1 + 0, -10
	rpg.end = 9;
	CHECK(retailDerivedStats(rpg).heal_rate == 3);
	CHECK(mpNaturalHealRate(rpg, 450) == 2 - 5);     // level 3: EN 8 -> 1 + 1, -5
	// A negative rate takes HP: 20 HP at -3 for one period -> trunc(17.5) = 17
	CHECK(retail::naturalHealLoss(20, mpNaturalHealRate(rpg, 450), 1.0) == 3);
	CHECK(retail::naturalHealBandages(3, 1.0) == 2 && retail::naturalHealBandages(0, 1.0) == 0);
	g_passed++; printf("  PASS\n"); }


static void testWf22TauntsEncounterPlayers() {
	printf("Testing wf22 racial taunts (0x61f550 / 0x8a6db0) and encounter players (0x4f7690)...\n");
	using namespace game;
	// Race table taunt column; the default race (index 0, empty Race Type) is BOS
	CHECK(string(retailRacialTaunt("")) == "Generic");
	CHECK(string(retailRacialTaunt("BOS")) == "Generic");
	CHECK(string(retailRacialTaunt("Raider")) == "Generic");
	CHECK(string(retailRacialTaunt("UniqueHumanoid")) == "Generic");
	CHECK(string(retailRacialTaunt("TribalLarge")) == "Tribal");
	CHECK(string(retailRacialTaunt("ReaverHuge")) == "Reaver");
	CHECK(string(retailRacialTaunt("CitizenAlpha")) == "Wimpy");
	CHECK(string(retailRacialTaunt("VaultZero")) == "Wimpy");
	CHECK(string(retailRacialTaunt("Ghoul")) == "Ghoul");
	CHECK(string(retailRacialTaunt("Mutant")) == "Mutant");
	CHECK(string(retailRacialTaunt("Deathclaw")) == "Deathclaw");
	CHECK(string(retailRacialTaunt("RobotHumanoid")) == "Robot");
	// no taunts: baby deathclaws, other robots, critters, UniqueOther
	CHECK(string(retailRacialTaunt("DeathclawBaby")) == "None");
	CHECK(string(retailRacialTaunt("RobotSecurity")) == "None");
	CHECK(string(retailRacialTaunt("Radscorpion")) == "None");
	CHECK(string(retailRacialTaunt("UniqueOther")) == "None");
	// BaseAI "Taunts": default / "Racial" use the race, anything else is the prefix itself
	CHECK(string(retailUnitTaunt("", "Mutant")) == "Mutant");
	CHECK(string(retailUnitTaunt("Racial", "CitizenThin")) == "Wimpy");
	CHECK(string(retailUnitTaunt("None", "Raider")) == "None");
	CHECK(string(retailUnitTaunt("Ghoul", "Raider")) == "Ghoul");
	// Random encounter forces carry the taunt of their .ent
	auto memberTaunt = [](const char *entity) -> string {
		for(int f = 0; f < retail::g_force_count; f++) {
			const auto &force = retail::g_forces[f];
			for(int m = 0; m < force.member_count; m++) {
				const auto &fm = retail::g_force_members[force.first_member + m];
				if(string(fm.entity) == entity)
					return fm.taunt;
			}
		}
		return "?";
	};
	CHECK(memberTaunt("raider_01_noncom") == "Generic");
	CHECK(memberTaunt("radscorp_01") == "None");
	CHECK(memberTaunt("citizen_01_noncom") == "Wimpy");
	// Force i of an encounter is AI player i + 2 with the default controller (Communicate 10)
	CHECK(retailEncounterPlayer(0) == 2 && retailEncounterPlayer(2) == 4);
	CHECK(ai_default_communicate == 10);
	g_passed++;
	printf("  PASS\n");
}
static void testFin21AttackCommandRunApMessage() {
	printf("Testing fin21 attack command run bit (0x49ca56), approach AP (0x55ba20)...\n");
	using namespace game;
	// Run bit: Shift (click flag 1 -> 0x800), inverted by Always Run (2); Smart Run (1) runs a
	// standing unit that is not sneaking, or sneaks with Silent Running, when Shift is up
	CHECK(!retailCommandRun(0, false, true, false, false));
	CHECK(retailCommandRun(0, true, true, false, false));
	CHECK(retailCommandRun(2, false, false, true, false));
	CHECK(!retailCommandRun(2, true, true, false, false));
	CHECK(retailCommandRun(1, false, true, false, false));
	CHECK(!retailCommandRun(1, false, false, false, false)); // crouched / prone
	CHECK(!retailCommandRun(1, false, true, true, false));	// sneaking
	CHECK(retailCommandRun(1, false, true, true, true));	// sneaking, Silent Running
	CHECK(retailCommandRun(1, true, false, true, false));	// Shift always runs under Smart Run
	CHECK(retailCommandRun(1, true, true, false, false));
	// The approach walk stops when the AP run out (no reserve)
	CHECK(retailMoveWalkFraction(10.0f, 4.0f, 0.0f) == 1.0f);
	CHECK(fabsf(retailMoveWalkFraction(2.0f, 8.0f, 0.0f) - 0.25f) < 1e-6f);
	CHECK(retailMoveWalkFraction(0.0f, 8.0f, 0.0f) == 0.0f);
	// The deferred AP charge (bit 4 of the command byte) survives the order stream
	{
		AttackOrder order(AttackMode::punch, float3(1, 2, 3));
		order.m_player_command = true;
		order.m_command_ap = true;
		auto saver = memorySaver();
		order.save(saver);
		auto loader = memoryLoader(saver.data());
		AttackOrder loaded(loader);
		CHECK(loaded.m_player_command && loaded.m_command_ap && !loaded.m_command_run);
	}
	// The refusal message is retail's combat.txt line
	CHECK(string(retailAttackFlagKey(attack_bad_range | attack_bad_ap)) == "CombatFailBadRange");
	CHECK(string(retailAttackFlagKey(attack_bad_ap)) == "CombatFailBadAP");
	g_passed++; printf("  PASS\n"); }

static void testFin22EncounterTeams() {
	printf("Testing fin22 random encounter teams (0x4f7690)...\n");
	using namespace game;
	int next = 3;
	CHECK(retailEncounterTeam("good", next) == 1 && retailEncounterTeam("Bad", next) == 2);
	CHECK(retailEncounterTeam("critter", next) == 3 && retailEncounterTeam("critter", next) == 4);
	CHECK(retailEncounterTeam("bad", next) == 2 && next == 5); // bad forces share team 2
	CHECK(retailEncounterTeam("neutral", next) == 0);
	next = 8;
	CHECK(retailEncounterTeam("critter", next) == 8 && retailEncounterTeam("critter", next) == 8);
	// The matrix: 1 on the diagonal, -10 elsewhere, [0][0] -10 (base and current); a map with
	// only 2 teams grows to 9
	FactionRelations rel;
	rel.setTeams({"No Team", "BOS"}, {{0, 0}, {0, 10}}, 1);
	rel.setRetailEncounterAlignment();
	CHECK(rel.teamCount() == 9 && rel.squadTeam() == 1 && rel.teamName(1) == "BOS");
	CHECK(rel.baseAlignment(0, 0) == -10 && rel.baseAlignment(4, 4) == 1 && rel.baseAlignment(2, 3) == -10);
	CHECK(rel.alignmentTowards(3, 2) == -10 && rel.alignmentTowards(1, 2) == -10);
	// Factions: a bad (team 2) and a critter (team 3) force are hostile to the squad and to each
	// other; a good force (team 1) is the squad's side
	int bad = rel.factionOf(2), critter = rel.factionOf(3), good = rel.factionOf(1);
	CHECK(good == 0 && bad > 0 && critter > 0 && bad != critter);
	CHECK(rel.hostile(bad, critter) && rel.hostile(critter, bad) && rel.hostile(0, bad) &&
		  rel.hostile(critter, 0) && !rel.hostile(bad, bad));
	rel.setPlayerTeam(5, 4);
	CHECK(rel.teamOfPlayer(5) == 4 && rel.teamOfPlayer(1) == 1);
	g_passed++; printf("  PASS\n"); }

static void testFin22AltMoveReserve() {
	printf("Testing fin22 Alt-click move reserve (0x546100, 0x55ba20)...\n");
	using namespace game;
	// The move stops before AP - step < reserve; without a reserve at 0 AP
	CHECK(retailMoveWalkFraction(10.0f, 4.0f, 4.0f) == 1.0f);
	CHECK(fabsf(retailMoveWalkFraction(6.0f, 4.0f, 4.0f) - 0.5f) < 1e-6f);
	CHECK(retailMoveWalkFraction(4.0f, 4.0f, 4.0f) == 0.0f);
	CHECK(retailMoveWalkFraction(3.0f, 4.0f, 4.0f) == 0.0f);
	CHECK(fabsf(retailMoveWalkFraction(2.0f, 8.0f, 0.0f) - 0.25f) < 1e-6f);
	CHECK(retailMoveWalkFraction(1.0f, 0.0f, 5.0f) == 1.0f);
	g_passed++; printf("  PASS\n"); }

static void testFin22MpReviewSheet() {
	printf("Testing fin22 MP review sheet (WCharacter flags 0x60, 0x460970, 0x4639e0)...\n");
	using namespace game;
	CustomSoldierDef def;
	def.name = "Sheet";
	def.race = "human";
	int special[7] = {6, 6, 6, 5, 7, 5, 5};
	soldierSetBaseSpecial(def, special);
	def.tag_skills = {0};
	CHECK(mpSpecialError(def).empty());
	MpCharSheet sheet(def);
	CHECK(sheet.level() == 1 && sheet.skillPoints() == 0 && sheet.canLevelUp());
	CHECK(!sheet.raiseSkill(0) && !sheet.lowerSkill(0)); // no points, the open values are the floor
	// Level +: the XP of level 2 and its level-up (HP, skill points)
	CHECK(sheet.levelUp() && sheet.level() == 2 && sheet.def().xp == retail::xpForLevel(2));
	SoldierRPG rpg = mpSheetSoldier(def, 1);
	int rate = retailDerivedStats(rpg).skill_rate;
	CHECK(sheet.skillPoints() == rate && rate > 0);
	CHECK(sheet.def().hp_bonus == retail::hpPerLevel(6, false, 0));
	CHECK(mpCharacterValue(sheet.def()) > mpCharacterValue(def)); // Pts. grow with the XP
	// Spin: a tagged skill moves by 2; down gives the points back, never under the open value
	int s0 = def.skills[0], s1 = def.skills[1];
	CHECK(sheet.raiseSkill(0) && sheet.def().skills[0] == s0 + 2);
	CHECK(sheet.skillPoints() == rate - retail::skillPointCost(s0));
	CHECK(sheet.lowerSkill(0) && sheet.def().skills[0] == s0 && sheet.skillPoints() == rate);
	CHECK(!sheet.lowerSkill(0));
	CHECK(sheet.raiseSkill(1) && sheet.def().skills[1] == s1 + 1);
	// Level + takes a new snapshot: what was bought before stays
	CHECK(sheet.levelUp() && sheet.level() == 3);
	CHECK(!sheet.lowerSkill(1) && sheet.skillFloor(1) == s1 + 1);
	// Perk points come with the perk rate; the chooser is due, until closed without a perk
	while(sheet.perkPoints() == 0 && sheet.level() < 10)
		sheet.levelUp();
	CHECK(sheet.perkPoints() == 1 && sheet.perkChooserDue());
	auto perks = sheet.eligiblePerks();
	CHECK(!perks.empty());
	CHECK(sheet.choosePerk(perks[0]) && sheet.perkPoints() == 0 && !sheet.perkChooserDue());
	CHECK(sheet.def().perks.size() == 1);
	// A Gain perk raises the SPECIAL over the creator's pool; the server check takes it off
	{
		CustomSoldierDef gained = def;
		gained.base_special[0]++; // ui27: Gain perks raise the base, the current follows
		gained.special[0]++;
		CHECK(!mpSpecialError(gained).empty());
		gained.perks = {"Gain Strength"};
		CHECK(mpSpecialError(gained).empty());
	}
	// The points and the perk counter go with the character (.chr and the net sheet)
	CustomSoldierDef out = sheet.def();
	out.skill_points = 7;
	out.perk_points = 1;
	out.levels_since_perk = 2;
	auto saver = memorySaver();
	saveSoldier(saver, out);
	auto loader = memoryLoader(saver.data());
	CustomSoldierDef got;
	loadSoldier(loader, got);
	CHECK(got.xp == out.xp && got.hp_bonus == out.hp_bonus && got.skill_points == 7 &&
		  got.perk_points == 1 && got.levels_since_perk == 2);
	string path = "/tmp/freeft_fin22_sheet_test.chr";
	CHECK(saveChrFile(path, out));
	CustomSoldierDef file;
	CHECK(loadChrFile(path, file));
	CHECK(file.xp == out.xp && file.hp_bonus == out.hp_bonus && file.skill_points == 7 &&
		  file.perk_points == 1 && file.levels_since_perk == 2);
	std::remove(path.c_str());
	// The server starts the game with them
	auto st = DeathMatchServer::newMpXpState(out);
	CHECK(st.level == sheet.level() && st.skill_points == 7 && st.perk_points == 1 &&
		  st.levels_since_perk == 2);
	// The server's bound on the level HP
	CHECK(mpMaxLevelHP(def, 1) == 0 && mpMaxLevelHP(def, 3) == 2 * retail::hpPerLevel(6, false, 0));
	CHECK(mpLevelForXP(retail::xpForLevel(4)) == 4 && mpLevelForXP(retail::xpForLevel(4) - 1) == 3);
	g_passed++; printf("  PASS\n"); }

static void testFin23MoveStepAP() {
	printf("Testing fin23 TB move AP per step (0x55ba20, 0x56fcf0)...\n");
	using namespace game;
	// 0x56fcf0: min(AP + delta, max), below 0.05 -> 0
	CHECK(fabsf(retailAddAP(5.0f, -1.0f, 10.0f) - 4.0f) < 1e-6f);
	CHECK(retailAddAP(9.0f, 3.0f, 10.0f) == 10.0f);
	CHECK(retailAddAP(0.5f, -0.46f, 10.0f) == 0.0f); // 0.04 < 0.05
	CHECK(retailAddAP(0.5f, -2.0f, 10.0f) == 0.0f);
	CHECK(fabsf(retailAddAP(0.5f, -0.44f, 10.0f) - 0.06f) < 1e-5f);
	// A step: paid as it is taken; the reserve stops it first; at 0 AP the move stops
	auto st = retailMoveStep(5.0f, 10.0f, 1.0f, 0.0f);
	CHECK(st.walk && fabsf(st.ap - 4.0f) < 1e-6f);
	st = retailMoveStep(5.0f, 10.0f, 1.0f, 4.0f); // 5 - 1 = 4, not below the reserve
	CHECK(st.walk && fabsf(st.ap - 4.0f) < 1e-6f);
	st = retailMoveStep(4.5f, 10.0f, 1.0f, 4.0f); // 3.5 < 4: stop, nothing paid
	CHECK(!st.walk && st.ap == 4.5f);
	st = retailMoveStep(0.5f, 10.0f, 1.0f, 0.0f); // paid down to 0, the step not taken
	CHECK(!st.walk && st.ap == 0.0f);
	st = retailMoveStep(0.0f, 10.0f, 0.1f, 0.0f);
	CHECK(!st.walk && st.ap == 0.0f);
	// A walk of many small steps comes to the same share as the up-front rule (to a step)
	for(float reserve : {0.0f, 4.0f}) {
		float ap = 6.0f, cost = 8.0f, step = 0.01f;
		int steps = 0;
		for(int n = 0; n < 800; n++) {
			auto s2 = retailMoveStep(ap, 10.0f, step, reserve);
			ap = s2.ap;
			if(!s2.walk)
				break;
			steps++;
		}
		float share = steps * step / cost;
		CHECK(fabsf(share - retailMoveWalkFraction(6.0f, cost, reserve)) < 0.01f);
		CHECK(reserve == 0.0f ? ap == 0.0f : fabsf(ap - reserve) < step + 1e-4f);
	}
	// The move order carries its Alt reserve (+0x102f) through the order stream
	{
		MoveOrder order(int3(3, 0, 4), true);
		order.m_ap_reserve = 5.0f;
		auto saver = memorySaver();
		order.save(saver);
		auto loader = memoryLoader(saver.data());
		MoveOrder loaded(loader);
		CHECK(loaded.m_ap_reserve == 5.0f && loaded.m_please_run && loaded.m_target_pos == int3(3, 0, 4));
	}
	g_passed++; printf("  PASS\n"); }

static void testFin23SkillCap() {
	printf("Testing fin23 skill cap 300 (0x60a490 attribute 0xe, 0x4639e0, 0x60faa0)...\n");
	using namespace game;
	CHECK(CustomSoldierDef::kMaxSkill == retail::skill_cap && retail::skill_cap == 300);
	// 0x60faa0: 6 points from 200 up, 1000 at 300
	CHECK(retail::skillPointCost(199) == 5 && retail::skillPointCost(200) == 6 &&
		  retail::skillPointCost(299) == 6);
	CustomSoldierDef def;
	def.tag_skills = {0};
	int points = 100000, perks = 0;
	// past FreeFT's old 200; an untagged skill stops at 300 exactly
	def.skills[1] = 199;
	CHECK(DeathMatchServer::applyMpLevelUp(def, points, perks, 30, 0, 1, "") && def.skills[1] == 200);
	CHECK(DeathMatchServer::applyMpLevelUp(def, points, perks, 30, 0, 1, "") && def.skills[1] == 201);
	def.skills[1] = 299;
	CHECK(DeathMatchServer::applyMpLevelUp(def, points, perks, 30, 0, 1, "") && def.skills[1] == 300);
	CHECK(!DeathMatchServer::applyMpLevelUp(def, points, perks, 30, 0, 1, ""));
	// a tagged skill moves by 2 and is refused at 299 (299 + 2 > 300)
	def.skills[0] = 297;
	CHECK(DeathMatchServer::applyMpLevelUp(def, points, perks, 30, 0, 0, "") && def.skills[0] == 299);
	int before = points;
	CHECK(!DeathMatchServer::applyMpLevelUp(def, points, perks, 30, 0, 0, "") && points == before);
	// the sheet's values survive the .chr / net stream up to 300
	def.skills[2] = 250;
	auto saver = memorySaver();
	saveSoldier(saver, def);
	auto loader = memoryLoader(saver.data());
	CustomSoldierDef got;
	loadSoldier(loader, got);
	CHECK(got.skills[2] == 250 && got.skills[1] == 300 && got.skills[0] == 299);
	g_passed++; printf("  PASS\n"); }

static void testFin23ReviewSheetLayout() {
	printf("Testing fin23 MP review sheet layout (WCharacter 0x458b40 flags 0x60 builders)...\n");
	using namespace game;
	namespace L = mp_sheet_layout;
	// 0x458b40: DONE (0x140, 0x1ba), CANCEL + 0x82, PERKS (300 + 0x154, 0x1a3), info panel
	// 0x4ba380 (0x131, 0x105) 0x120 x 0xb4; backgrounds
	CHECK(L::donePos() == int2(0x140, 0x1ba) && L::cancelPos() == int2(0x140 + 0x82, 0x1ba));
	CHECK(L::perksPos() == int2(300 + 0x154, 0x1a3));
	CHECK(L::infoPanel() == IRect(0x131, 0x105, 0x131 + 0x120, 0x105 + 0xb4));
	CHECK(L::fillerPos() == int2(0, 0x1d8) && L::rightFillPos() == int2(600, 0));
	// 0x45ba70: plates, portrait 0x4bbb30 (75 x 100), Pts. in its bottom 14 px, sprite, arrows
	CHECK(L::platePos(0) == int2(0, 0) && L::platePos(1) == int2(135, 0) && L::platePos(2) == int2(215, 0) &&
		  L::platePos(3) == int2(296, 0));
	CHECK(L::portrait() == IRect(0x296, 0x23, 0x296 + 0x4b, 0x23 + 100));
	CHECK(L::pointsLine().ey() == L::portrait().ey() && L::pointsLine().height() == 14);
	CHECK(L::sprite() == IRect(0x296, 0xa5, 0x2e1, 0x109));
	CHECK(L::arrowLPos() == int2(0x26c, 0xe1) && L::arrowRPos() == int2(0x2f0, 0xe1));
	// 0x45f1e0: SPECIAL rows d = 0x3b + 0x20 i
	for(int i = 0; i < 7; i++) {
		int d = 0x3b + 0x20 * i;
		CHECK(L::specialLabel(i) == IRect(7, d - 22, 36, d));
		CHECK(L::specialDrumPos(i) == int2(39, d - 19));
		CHECK(L::specialRating(i) == IRect(78, d - 18, 132, d + 4));
	}
	CHECK(L::specialLabel(6).ey() < L::levelLine(0).y()); // the rows end above the level box
	CHECK(L::levelLine(0) == IRect(22, 275, 142, 285) && L::levelLine(2) == IRect(22, 297, 142, 307));
	CHECK(L::levelPlusPos() == int2(0x7f, 0x113));
	// 0x460e90: 9 status lines then 12 derived rows, value at x + 0x57
	CHECK(L::statusLine(0) == IRect(0xaa, 0x2f, 0x120, 0x3a));
	CHECK(L::statusLine(L::num_status_lines - 1).ey() <= L::derivedRow(0).y());
	CHECK(L::derivedRow(0) == IRect(0xaa, 0xae, 0xaa + 0x76, 0xb9) && L::derived_value_dx == 0x57);
	CHECK(L::derivedRow(L::num_derived - 1).ey() <= L::tabStrip().y());
	// 0x4624c0: skills column at base 300, rows y = 0x44 + 10 i; the slider follows the row
	CHECK(L::skillsTitle() == IRect(300 + 0x19, 0x24, 300 + 0x99, 0x3f));
	CHECK(L::skillPointsDrumPos() == int2(300 + 0xbf, 0x28));
	CHECK(L::skillPointsLabel() == IRect(300 + 0xe6, 0x24, 300 + 0x119, 0x3f));
	for(int i = 0; i < 18; i++) {
		CHECK(L::skillTagPos(i) == int2(308, 0x44 + 10 * i));
		CHECK(L::skillRow(i) == IRect(300 + 0x28, 0x44 + 10 * i, 300 + 0x113, 0x4e + 10 * i));
		// 0x463d90: slider y = row * 10 + 0x3a, the row in its middle
		CHECK(L::sliderPos(i) == int2(300 + 0xfe, 10 * i + 0x3a));
		CHECK(L::sliderPos(i).y < L::skillRow(i).y() && L::sliderPos(i).y + 29 > L::skillRow(i).ey());
		CHECK(L::sliderPlusPos(i) == L::sliderPos(i) + int2(0x18, 4));
		CHECK(L::sliderMinusPos(i) == L::sliderPos(i) + int2(0x18, 0xf));
	}
	CHECK(L::skillRow(17).ey() <= L::infoPanel().y()); // 18 rows above the info panel
	CHECK(L::skill_value_dx == 200);
	// 0x464b30: tabs and the list under them
	CHECK(L::tabStrip() == IRect(2, 0x13e, 0x126, 0x162));
	CHECK(L::tab(0) == IRect(2 + 6, 0x13e, 2 + 0x66, 0x162) && L::tab(2).ex() == 2 + 0x11f);
	CHECK(L::tabList() == IRect(0xe, 0x168, 0x120, 0x1cd));
	// Perk chooser: back/Perks (613 x 227) centred on the 800 x 600 sheet
	CHECK(L::perkChooser() == IRect(93, 186, 93 + 613, 186 + 227));
	CHECK(L::perkDonePos() == int2(93 + 0x1e, 186 + 0xbe) && L::perkCancelPos() == L::perkDonePos() + int2(0x82, 0));
	CHECK(L::perkList() == IRect(93 + 0x24, 186 + 0x2f, 93 + 0x114, 186 + 0xb5));
	// Everything on the sheet
	IRect sheet(0, 0, L::width, L::height);
	for(IRect r : {L::infoPanel(), L::portrait(), L::sprite(), L::tabList(), L::perkChooser(), L::skillRow(17)})
		CHECK(sheet.contains(r));
	// The PERKS button (0x45d9d0): perk points left and the chooser closed without a perk
	CustomSoldierDef def;
	def.name = "Layout";
	MpCharSheet ms(def);
	CHECK(!ms.perksButtonShown());
	while(ms.perkPoints() == 0 && ms.level() < 10)
		ms.levelUp();
	CHECK(ms.perkPoints() > 0 && ms.perkChooserDue() && !ms.perksButtonShown());
	ms.perkChooserClosed(false);
	CHECK(!ms.perkChooserDue() && ms.perksButtonShown());
	auto perks = ms.eligiblePerks();
	CHECK(!perks.empty() && ms.choosePerk(perks[0]) && !ms.perksButtonShown());
	g_passed++; printf("  PASS\n"); }

static void testUi24MpSkillsPortrait() {
	printf("Testing ui24 MP sheets: 18 skills and the portrait (0x4624c0, 0x45b650, 0x45ba70)...\n");
	using namespace game;
	CHECK(CustomSoldierDef::kNumSkills == 18 && CustomSoldierDef::kNumSkills == SoldierRPG::skill_count);
	CHECK(string(skillName(15)) == "Barter" && string(skillName(16)) == "Gambling" &&
		  string(skillName(17)) == "Outdoorsman");
	// The creator's portrait tables (retail tables/*.txt, 0x45b650)
	CHECK(retailPortraitList("human", false).size() == 25 && retailPortraitList("human", true).size() == 19);
	CHECK(string(retailPortraitList("human", false)[0]) == "CORE_prefab1" &&
		  string(retailPortraitList("human", true)[0]) == "CORE_prefab4");
	CHECK(retailPortraitList("ghoul", false).size() == 6 && retailPortraitList("mutant", false).size() == 5 &&
		  retailPortraitList("super_mutant", true).size() == 5 &&
		  retailPortraitList("deathclaw", false).size() == 4 && retailPortraitList("robot", false).size() == 1 &&
		  retailPortraitList("dog", false).size() == 1 && retailPortraitList("brahmin", false).empty());
	CHECK(string(retailPortraitList("dog", false)[0]) == "mp_dg01" &&
		  string(retailPortraitList("robot", false)[0]) == "CORE_rec_robby");
	CustomSoldierDef def;
	def.name = "Ui24";
	def.special[3] = 6; // CH
	def.special[6] = 7; // LK
	def.special[4] = 4; // IN
	def.special[2] = 3; // EN
	CHECK(soldierPortrait(def) == "CORE_prefab1"); // no portrait: the creator's first entry
	def.actor_proto = "female";
	CHECK(soldierPortrait(def) == "CORE_prefab4");
	def.portrait = "CORE_rec_hf10";
	CHECK(isRetailPortraitChoice(def, def.portrait) && mpValidPortrait(def) == "CORE_rec_hf10");
	def.portrait = "CORE_rec_hm10"; // a male portrait on a female sheet
	CHECK(!isRetailPortraitChoice(def, def.portrait) && mpValidPortrait(def) == "CORE_prefab4");
	// The pool: 18 skills and the .chr Display Name as the portrait
	const auto &pool = mpPremadePool();
	CHECK(pool.size() == 39);
	int hf13 = 0;
	for(const auto &premade : pool) {
		CHECK(!premade.portrait.empty() && mpValidPortrait(premade) == premade.portrait);
		// Barter 4 CH, Gambling 3 LK + 2 IN, Outdoorsman 2 (EN + IN) plus bought points (ui25:
		// the formula with the premade's traits and tags; Gifted takes 10 off)
		CHECK(premade.skills[15] >= mpSkillBaseline(premade, 15) &&
			  premade.skills[16] >= mpSkillBaseline(premade, 16) &&
			  premade.skills[17] >= mpSkillBaseline(premade, 17));
		if(premade.name == "CORE_rec_tr01")
			hf13 += premade.portrait == "CORE_rec_tr01";
	}
	CHECK(hf13 == 1); // mp_hf13's Display Name is a recruit's
	CHECK(pool[0].name == "mp_br01" && pool[0].skills[15] == 4 && pool[0].portrait == "mp_br01");

	// .chr and net round trips keep the 18 skills and the portrait
	def.portrait = "CORE_rec_hf10";
	def.skills[15] = 61;
	def.skills[16] = 72;
	def.skills[17] = 83;
	string path = (std::filesystem::temp_directory_path() / "freeft_ui24_test.chr").string();
	CHECK(saveChrFile(path, def));
	CustomSoldierDef got;
	CHECK(loadChrFile(path, got));
	CHECK(got.skills[15] == 61 && got.skills[16] == 72 && got.skills[17] == 83 &&
		  got.portrait == "CORE_rec_hf10" && got.skills[0] == def.skills[0]);
	auto saver = memorySaver();
	saveSoldier(saver, def);
	auto loader = memoryLoader(saver.data());
	CustomSoldierDef net;
	loadSoldier(loader, net);
	CHECK(net.skills[15] == 61 && net.skills[16] == 72 && net.skills[17] == 83 &&
		  net.portrait == "CORE_rec_hf10");
	// A .chr from before ui24 (15 skills, no portrait) still loads: Barter / Gambling /
	// Outdoorsman are the SPECIAL formula values, the portrait the creator's default
	{
		XmlDocument doc;
		XmlNode root = doc.addChild("character");
		root.addAttrib("name", "Old");
		root.addAttrib("race", "human");
		root.addAttrib("actor_proto", "male");
		XmlNode sp = root.addChild("special");
		const char *abbr[7] = {"ST", "PE", "EN", "CH", "IN", "AG", "LK"};
		int vals[7] = {5, 5, 3, 6, 4, 5, 7};
		for(int i = 0; i < 7; i++)
			sp.addAttrib(abbr[i], vals[i]);
		XmlNode sk = root.addChild("skills");
		for(int i = 0; i < 15; i++) {
			XmlNode n = sk.addChild("skill");
			n.addAttrib("index", i);
			n.addAttrib("value", 40 + i);
		}
		CHECK(doc.save(path));
		CustomSoldierDef old;
		CHECK(loadChrFile(path, old));
		CHECK(old.skills[14] == 54 && old.skills[15] == 4 * 6 && old.skills[16] == 3 * 7 + 2 * 4 &&
			  old.skills[17] == 2 * (3 + 4) && old.portrait.empty() && soldierPortrait(old) == "CORE_prefab1");
	}
	std::filesystem::remove(path);

	// The review sheet raises Barter like any skill (0x4639e0) and the server takes it
	CustomSoldierDef mp;
	mp.name = "Ui24b";
	MpCharSheet sheet(mp);
	for(int l = 0; l < 3; l++)
		sheet.levelUp();
	int barter = sheet.def().skills[15];
	CHECK(sheet.raiseSkill(15) && sheet.def().skills[15] == barter + 1);
	CHECK(sheet.lowerSkill(15) && sheet.def().skills[15] == barter && !sheet.lowerSkill(15));
	int points = 10, perks = 0;
	CustomSoldierDef srv = mp;
	CHECK(DeathMatchServer::applyMpLevelUp(srv, points, perks, 4, 0, 17, "") &&
		  srv.skills[17] == mp.skills[17] + 1);
	// A perk's flat bonus reaches Gambling (Gambler +20; 15 MP skills lost it before)
	srv.special[6] = 10;
	srv.special[4] = 10; // Gambler needs nothing more than the level here
	int pp = 1;
	int gambling = srv.skills[16];
	if(DeathMatchServer::applyMpLevelUp(srv, points, pp, 30, 1, -1, "Gambler"))
		CHECK(srv.skills[16] == gambling + 20);
	g_passed++; printf("  PASS\n"); }

static void testUi24CharCreateLayout() {
	printf("Testing ui24 creator layout (WCharacter 0x458b40 create mode, flags 0x11 / 0x51)...\n");
	using namespace game;
	namespace L = char_create_layout;
	// 0x458b40: DONE (0x140, 0x1ba) and CANCEL 0x82 right of it (fin23 had DONE at y 441)
	CHECK(L::donePos() == int2(0x140, 0x1ba) && L::cancelPos() == int2(0x140 + 0x82, 0x1ba));
	CHECK(L::infoPanel() == IRect(0x131, 0x105, 0x131 + 0x120, 0x105 + 0xb4));
	CHECK(L::infoTitle() == IRect(0x131 + 12, 0x105 + 9, 0x131 + 287, 0x105 + 39));
	CHECK(L::infoText() == IRect(0x131 + 10, 0x105 + 47, 0x131 + 158, 0x105 + 172));
	// 0x45ba70: plates, portrait 0x4bbb30 (0x296, 0x23) 75 x 100, sprite, both arrow pairs
	CHECK(L::platePos(0) == int2(0, 0) && L::platePos(1) == int2(0x87, 0) &&
		  L::platePos(2) == int2(0x87 + 0x50, 0) && L::platePos(3) == int2(0x87 + 0x50 + 0x51, 0));
	CHECK(L::portrait() == IRect(0x296, 0x23, 0x296 + 0x4b, 0x23 + 100));
	CHECK(L::portraitArrowLPos() == int2(0x26c, 100) && L::portraitArrowRPos() == int2(0x2f0, 100));
	CHECK(L::sprite() == IRect(0x296, 0xa5, 0x2e1, 0x109));
	CHECK(L::spriteArrowLPos() == int2(0x26c, 0xe1) && L::spriteArrowRPos() == int2(0x2f0, 0xe1));
	for(int i = 0; i < 3; i++) {
		CHECK(L::colorPicker(i) == IRect(0x28a, 0x11d + 0x1f * i, 0x2a0, 0x137 + 0x1f * i));
		CHECK(L::colorLabel(i) == IRect(0x2a9, 0x11d + 0x1f * i, 0x30d, 0x133 + 0x1f * i));
	}
	CHECK(L::toughGuyPos() == int2(0x280, 400));
	CHECK(L::toughGuyLabel(int2(18, 17), 60).min() == int2(0x280 + 18 + 10, 400) &&
		  L::toughGuyLabel(int2(18, 17), 60).height() == 17);
	// 0x45f1e0 create: d = 0x3b + 0x20 i, splus (0x87, d - 0x14), sminus (0x87, d - 8)
	for(int i = 0; i < 7; i++) {
		int d = 0x3b + 0x20 * i;
		CHECK(L::specialLabel(i) == IRect(7, d - 22, 36, d));
		CHECK(L::specialDrumPos(i) == int2(0x27, d - 0x13));
		CHECK(L::specialRating(i) == IRect(0x4e, d - 0x12, 0x84, d + 4));
		CHECK(L::specialPlusPos(i) == int2(0x87, d - 0x14) && L::specialMinusPos(i) == int2(0x87, d - 8));
	}
	CHECK(L::charPointsLabel() == IRect(5, 0x114, 0x6b, 0x12d) && L::charPointsDrumPos() == int2(0x70, 0x116));
	CHECK(L::specialMinusPos(6).y + 11 <= L::charPointsLabel().y()); // above Char Pts
	// 0x460e90: status / derived lines as on the review sheet
	CHECK(L::statusLine(0) == IRect(0xaa, 0x2f, 0x120, 0x3a) &&
		  L::derivedRow(0) == IRect(0xaa, 0xae, 0x120, 0xb9) && L::derived_value_dx == 0x57);
	// 0x4624c0 create: tag counter drum (base + 0xbf, 0x28), short_tagSkills, rows 0x44 + 10 i
	CHECK(L::skillsTitle() == IRect(300 + 0x19, 0x24, 300 + 0x99, 0x3f));
	CHECK(L::tagsDrumPos() == int2(300 + 0xbf, 0x28) && L::tagsLabel() == IRect(300 + 0xe6, 0x24, 300 + 0x119, 0x3f));
	for(int i = 0; i < 18; i++) {
		CHECK(L::skillTagPos(i) == int2(300 + 8, 0x44 + 10 * i)); // fin23 had 69 + 10 i
		CHECK(L::skillRow(i) == IRect(300 + 0x28, 0x44 + 10 * i, 300 + 0x113, 0x4e + 10 * i));
	}
	CHECK(L::skill_value_dx == 200 && L::skillRow(17).ey() <= L::infoPanel().y());
	// 0x463e40: traits title and 2 x 8 rows of 13 px
	CHECK(L::traitsTitle() == IRect(0x2d, 0x13d, 0x109, 0x158));
	for(int i = 0; i < 16; i++) {
		int y = 0x15a + 13 * (i % 8), x0 = i < 8 ? 0x23 : 0xa0;
		CHECK(L::traitRow(i) == IRect(x0, y, x0 + 0x6e, y + 12));
		CHECK(L::traitLampPos(i) == int2(i < 8 ? 6 : 0x117, y + 1));
	}
	CHECK(L::traitRow(7).ey() <= 472); // on back/CharCreate (800 x 472)
	CHECK(L::traitsTitle().ey() <= L::traitRow(0).y() + 2);
	// Everything on the screen, nothing under the plates
	IRect screen(0, 0, 800, 600);
	for(IRect r : {L::portrait(), L::sprite(), L::infoPanel(), L::traitRow(15), L::skillRow(17),
				   L::colorLabel(2), L::charPointsLabel()})
		CHECK(screen.contains(r) && r.y() >= 33);
	g_passed++; printf("  PASS\n"); }

static void testUi24EffectiveSkillNoCap() {
	printf("Testing ui24 effective skills: no clamp past 300 (0x6088d0, 0x60f320, 0x60fd60)...\n");
	using namespace game;
	// Bought points stay capped (0x60a490 attribute 0xe)
	CHECK(retail::skill_cap == 300 && CustomSoldierDef::kMaxSkill == 300);
	// The skill formula has no clamp: a SPECIAL rise rebases a 299 % skill past 300
	SoldierRPG rpg;
	rpg.agi = 5;
	rpg.skills[(int)SkillId::small_guns] = 299;
	int old_special[7];
	retailSpecial(rpg, old_special);
	rpg.agi = 6;
	retailRebaseSkills(rpg, old_special);
	CHECK(rpg.skills[(int)SkillId::small_guns] == 303);
	// ... and none at the bottom either (Gifted -10 on a 2 % skill)
	SoldierRPG low;
	low.agi = 1;
	low.traits = {"Gifted"};
	int sp[7];
	retailSpecial(low, sp);
	CHECK(retailSkillBaseline(low, (int)SkillId::big_guns) == retail::skillBase((int)SkillId::big_guns, sp) - 10);
	// NPC skills: formula + tag + bought (0x60f320), e.g. 290 bought Small Guns
	int value = 0;
	CHECK(Actor::parseRetailSkills("5 5 5 5 5 8 5 1 290 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0", 0, value, nullptr));
	CHECK(value == 5 + 4 * 8 + 20 + 290);
	// The roll caps the chance at 95, not the skill (0x60fd60)
	CHECK(retail::skillRollSucceeds(330, 95) && !retail::skillRollSucceeds(330, 96));
	g_passed++; printf("  PASS\n"); }

static void testUi25SheetTextAndChrTags() {
	printf("Testing ui25 sheet text alignment (0x731bc0), info panel (0x4bab00), .chr tags, name plate, SAVE...\n");
	using namespace game;
	namespace R = mp_sheet_layout;
	namespace L = char_create_layout;
	// 0x731bc0 styles 0..2: x left / left + (w - tw) / left + (w - tw) / 2, y top + (h - fh) / 2
	IRect row = R::skillRow(0); // (340, 68, 575, 78)
	CHECK(retailTextPos(row, 50, 14, RetailTextAlign::left) == int2(340, 66));
	CHECK(retailTextPos(row, 50, 14, RetailTextAlign::right) == int2(525, 66));
	CHECK(retailTextPos(row, 50, 14, RetailTextAlign::center) == int2(432, 66));
	// C division truncates towards zero: a text wider than its box moves 2, not 3, left
	CHECK(retailTextPos(IRect(0, 0, 10, 10), 15, 13, RetailTextAlign::center) == int2(-2, -1));
	CHECK(retailWrapLineAdvance(13) == 16 && retailWrapLineAdvance(16) == 20);
	// The value of a skill row from x + 200 and of a derived line from x + 87 (0x65e380)
	CHECK(R::valueBox(row, R::skill_value_dx) == IRect(540, 68, 575, 78));
	CHECK(R::valueBox(R::derivedRow(0), R::derived_value_dx) == IRect(257, 174, 288, 185));
	// Decoded styles: plates (button 0x6d0d60 default 2), short_ labels and tabs 2, Char Pts 2,
	// Tough Guy 2, the info panel's mod_ label 1, everything else 0 (titles, rows, traits)
	CHECK(R::plate_align == RetailTextAlign::center && R::special_label_align == RetailTextAlign::center &&
		  R::tab_align == RetailTextAlign::center && R::points_line_align == RetailTextAlign::center);
	CHECK(R::info_label_align == RetailTextAlign::right && R::text_align == RetailTextAlign::left);
	CHECK(L::char_points_align == RetailTextAlign::center && L::traits_title_align == RetailTextAlign::left &&
		  L::tough_guy_align == RetailTextAlign::center);
	// Tough Guy: the label box (box w + 10, 0, box w + 20 + text w, box h) centres the text 15
	// px right of the box (0x65c780)
	IRect tg = L::toughGuyLabel(int2(18, 17), 60);
	CHECK(tg == IRect(640 + 28, 400, 640 + 98, 417));
	CHECK(retailTextPos(tg, 60, 13, L::tough_guy_align) == int2(640 + 18 + 15, 402));

	// Info panel 0x4ba380 at (305, 261), 288 x 180: mod_ label (8, 25, 283, 35); 0x4bab00:
	// picture box W = clamp(image w + 10, 120, 170) (50 without a picture) at the right edge,
	// text box 293 - W wide from x 10
	CHECK(R::infoLabel() == IRect(0x131 + 8, 0x105 + 0x19, 0x131 + 0x11b, 0x105 + 0x23));
	CHECK(R::infoPictureBoxWidth(0) == 50 && R::infoPictureBoxWidth(60) == 120 &&
		  R::infoPictureBoxWidth(128) == 138 && R::infoPictureBoxWidth(200) == 170);
	CHECK(R::infoPictureBox(128) == IRect(305 + 150, 261 + 47, 305 + 288, 261 + 172));
	CHECK(R::infoTextBox(128) == IRect(305 + 10, 261 + 47, 305 + 10 + 155, 261 + 172));
	CHECK(R::infoTextBox(0) == IRect(305 + 10, 261 + 47, 305 + 10 + 243, 261 + 172));
	CHECK(R::infoPicturePos(int2(100, 80)) == int2(305 + 168 + 10, 261 + 47 + 22));
	CHECK(L::infoLabel() == R::infoLabel());

	// Tags in .chr files (retail: a flag byte per skill at attribute 62, 0x60f320 + 0x4c)
	CustomSoldierDef def;
	def.name = "Ui25";
	def.tag_skills = {0, 8, 15};
	string path = (std::filesystem::temp_directory_path() / "freeft_ui25_test.chr").string();
	CHECK(saveChrFile(path, def));
	CustomSoldierDef got;
	CHECK(loadChrFile(path, got) && got.tag_skills == def.tag_skills && got.display_name.empty());
	{ // an old file (no <tags>) still loads, without tags; bad / repeated indices are dropped
		XmlDocument doc;
		XmlNode root = doc.addChild("character");
		root.addAttrib("name", "Old");
		XmlNode tags = root.addChild("tags");
		for(int idx : {3, 3, 40, -1, 5})
			tags.addChild("tag").addAttrib("index", idx);
		CHECK(doc.save(path));
		CustomSoldierDef t;
		CHECK(loadChrFile(path, t) && t.tag_skills == vector<int>({3, 5}));
		XmlDocument old_doc;
		old_doc.addChild("character").addAttrib("name", "Older");
		CHECK(old_doc.save(path));
		CustomSoldierDef o;
		o.tag_skills = {1};
		CHECK(loadChrFile(path, o) && o.tag_skills.empty());
	}
	// The retail premades: their tags, traits and the skill formula over the bought points
	const CustomSoldierDef *hm04 = nullptr, *br01 = nullptr, *robby1 = nullptr;
	for(const auto &premade : mpPremadePool()) {
		CHECK(!premade.display_name.empty() && premade.tag_skills.size() >= 3);
		if(premade.display_name == "mp_hm04")
			hm04 = &premade;
		if(premade.display_name == "mp_br01")
			br01 = &premade;
		if(premade.display_name == "mp_robby1")
			robby1 = &premade;
	}
	CHECK(hm04 && br01 && robby1);
	if(hm04 && br01 && robby1) {
		CHECK(hm04->tag_skills == vector<int>({0, 1, 6}));
		// mp_hm04 bought 50 Small Guns points: the formula with the tag (+20) + 50
		CHECK(hm04->skills[0] == mpSkillBaseline(*hm04, 0) + 50);
		CustomSoldierDef untagged = *hm04;
		untagged.tag_skills.clear();
		CHECK(mpSkillBaseline(*hm04, 0) == mpSkillBaseline(untagged, 0) + 20);
		CHECK(br01->traits == vector<string>({"bruiser", "heavy_handed"}));
		CHECK(robby1->tag_skills.size() == 4); // retail quirk: 4 tags without Beta Software
		// Name plate (0x64f5d0): no Name -> locale name_<Display Name>
		string stein = locale::get("name_mp_hm04", "mp_hm04");
		CHECK(soldierSheetName(*hm04) == stein);
		if(locale::loadedCount() > 0)
			CHECK(stein == "Stein");
		CustomSoldierDef renamed = *hm04;
		renamed.name = "Rex";
		CHECK(soldierSheetName(renamed) == "Rex");
		// A premade's tags survive a .chr file
		CHECK(saveChrFile(path, *hm04) && loadChrFile(path, got) && got.tag_skills == hm04->tag_skills &&
			  got.display_name == "mp_hm04" && sameSoldierSheet(got, *hm04));
	}

	// SAVE on the SP sheet (0x4c4d80): a creator-built character to a .chr file
	SoldierRPG rpg;
	rpg.race = "human";
	rpg.actor_proto = "female";
	rpg.traits = {"Gifted"};
	rpg.tag_skills = {2, 9, 12};
	rpg.portrait_icon = "CORE_prefab4";
	rpg.xp = 1200;
	rpg.creator_built = true;
	CustomSoldierDef chr = soldierChrDef("Max Stone", rpg);
	CHECK(chr.name == "Max Stone" && chr.traits == vector<string>({"gifted"}) && chr.tag_skills == rpg.tag_skills &&
		  chr.portrait == "CORE_prefab4" && chr.xp == 1200 && chr.special[5] == rpg.agi &&
		  chr.skills[12] == rpg.skills[12] && chr.items.empty());
	CHECK(saveChrFile(path, chr) && loadChrFile(path, got) && got.tag_skills == rpg.tag_skills &&
		  got.traits == chr.traits && got.skills[2] == rpg.skills[2]);
	std::filesystem::remove(path);
	g_passed++; printf("  PASS\n"); }

static void testFin24AITurnAndClimb() {
	printf("Testing fin24 AI turn end (0x5128f0) and climb step AP (0x55ba20)...\n");
	using namespace game;
	// 0x55ba20 factors: climbing 1.0 (taken before the stance), walk / run 1.5, crouch 0.85,
	// prone 0.65: a climbed tile costs 1.5 times a standing one
	CHECK(fabsf(retailMoveAPPerTile(retail_move_climb) - 1.0f) < 1e-6f);
	CHECK(fabsf(retailMoveAPPerTile(retail_move_climb) / retailMoveAPPerTile(0) - 1.5f) < 1e-5f);
	CHECK(fabsf(retailMoveAPPerTile(1) / retailMoveAPPerTile(0) - 1.5f / 0.85f) < 1e-3f);
	CHECK(fabsf(retailMoveAPPerTile(2) / retailMoveAPPerTile(0) - 1.5f / 0.65f) < 1e-3f);
	// A climb step at 0.4 AP left: paid down to 0, the move stops (no ladder exemption)
	auto st = retailMoveStep(0.4f, 10.0f, 0.5f, 0.0f);
	CHECK(!st.walk && st.ap == 0.0f);

	// BaseAI think on the unit's turn: AP < 1 ends the turn
	AITurnProgress p;
	CHECK(!aiTurnContinues(p, 0.99f, true));
	// first think; AP changing (a move paid step by step) keeps it going
	p = AITurnProgress();
	CHECK(aiTurnContinues(p, 10.0f, false));
	CHECK(aiTurnContinues(p, 9.5f, true));
	CHECK(aiTurnContinues(p, 9.0f, true));
	// idle and no AP change since the last think: the turn ends
	CHECK(!aiTurnContinues(p, 9.0f, false));
	// busy (an attack animation) with no AP change: 10 more thinks, then the turn ends
	p = AITurnProgress();
	CHECK(aiTurnContinues(p, 8.0f, false));
	for(int i = 0; i < 10; i++)
		CHECK(aiTurnContinues(p, 8.0f, true));
	CHECK(!aiTurnContinues(p, 8.0f, true));
	// an AP change resets the count
	p = AITurnProgress();
	CHECK(aiTurnContinues(p, 8.0f, false));
	for(int i = 0; i < 10; i++)
		CHECK(aiTurnContinues(p, 8.0f, true));
	CHECK(aiTurnContinues(p, 7.0f, true));
	CHECK(p.still == 0);
	for(int i = 0; i < 10; i++)
		CHECK(aiTurnContinues(p, 7.0f, true));
	CHECK(!aiTurnContinues(p, 7.0f, true));
	CHECK(fabsf(ai_tb_busy_think_seconds - 0.33f) < 1e-6f);
	g_passed++;
	printf("  PASS\n");
}

static void testUi26ChrDialogAndPremadeSpecial() {
	printf("Testing ui26 .chr save dialog (0x4c4170 / 0x4c4d80) and premade SPECIAL (0x6080c0 / 0x6088d0)...\n");
	using namespace game;
	namespace fs = std::filesystem;
	string dir = (fs::temp_directory_path() / "freeft_ui26_chr").generic_string();
	std::error_code ec;
	fs::remove_all(dir, ec);
	fs::create_directories(dir, ec);
	// The character first (its sheet name), then each .chr by file name; the info line is the
	// name of the character in the file
	CustomSoldierDef def;
	def.name = "Max Stone";
	CHECK(saveChrFile(dir + "/Alpha.chr", def));
	def.name = "Betty";
	CHECK(saveChrFile(dir + "/bravo.chr", def));
	auto entries = chrDialogEntries("Rex", dir);
	CHECK(entries.size() == 3 && entries[0].label == "Rex" && entries[0].file.empty() &&
		  entries[0].info_name == "Rex");
	CHECK(entries[1].label == "Alpha" && entries[1].file == "Alpha" && entries[1].info_name == "Max Stone");
	CHECK(entries[2].label == "bravo" && entries[2].info_name == "Betty");
	// 0x4c4d80's checks: invalid characters first, then empty (no trimming), then overwrite
	CHECK(chrDialogPath("Rex Two", dir) == dir + "/Rex Two.chr");
	CHECK(chrDialogCheck("Rex", dir) == ChrSaveCheck::ok);
	CHECK(chrDialogCheck("Rex Two", dir) == ChrSaveCheck::ok);
	CHECK(chrDialogCheck(" ", dir) == ChrSaveCheck::ok);
	CHECK(chrDialogCheck("", dir) == ChrSaveCheck::no_name);
	CHECK(chrDialogCheck("a/b", dir) == ChrSaveCheck::invalid_chars);
	CHECK(chrDialogCheck("what?", dir) == ChrSaveCheck::invalid_chars);
	CHECK(chrDialogCheck("Alpha", dir) == ChrSaveCheck::exists);
	fs::remove_all(dir, ec);

	// Premade SPECIAL: the retail base (attributes 0..6) + trait modifiers (0x6080c0: Bruiser
	// ST +2, Small Frame AG +1, Gifted +1 each), clamped to [1, racial max + 2] (0x6088d0)
	int out[7];
	const int dc04[7] = {11, 5, 8, 1, 1, 10, 4};
	retailPremadeSpecial(dc04, "deathclaw", {"bruiser", "heavy_handed"}, out);
	CHECK(out[0] == 13 && out[5] == 10);
	const int go04[7] = {5, 8, 5, 0, 12, 5, 7};
	retailPremadeSpecial(go04, "ghoul", {"bloody_mess", "gifted"}, out);
	CHECK(out[3] == 1 && out[4] == 13 && out[0] == 6);
	const int go02[7] = {5, 15, 5, 1, 5, 6, 5};
	retailPremadeSpecial(go02, "ghoul", {}, out);
	CHECK(out[1] == 15); // above the ghoul's PE 14, within 14 + 2
	const int high[7] = {20, 0, 5, 5, 5, 5, 5};
	retailPremadeSpecial(high, "human", {}, out);
	CHECK(out[0] == 12 && out[1] == 1);
	retailPremadeSpecial(high, "human", {"Gifted"}, out); // names work as well as ids
	CHECK(out[0] == 12 && out[1] == 1 && out[2] == 6);
	// data/mp_pool.xml keeps the base unclamped (base="1") and the loader applies the rule
	const auto &pool = mpPremadePool();
	const CustomSoldierDef *pd04 = nullptr, *pgo04 = nullptr;
	for(const auto &p : pool) {
		if(p.name == "mp_dc04")
			pd04 = &p;
		if(p.name == "mp_go04")
			pgo04 = &p;
	}
	CHECK(pd04 && pd04->special[0] == 13 && pd04->special[5] == 10);
	// retail bug E7 fixed: mp_go04's base CH 0 is clamped to the ghoul's 1, + Gifted = 2
	// (retail: 0 + 1 = 1)
	CHECK(pgo04 && pgo04->special[3] == 2 && pgo04->special[4] == 13);
	// A leveled premade keeps retail's SPECIAL (outside the creator's limits): the server
	// accepts it by its premade origin (premadeSpecialOrigin), a custom one is checked
	if(pd04) {
		CustomSoldierDef leveled = *pd04;
		leveled.name = "Claw";
		leveled.perks.push_back("gain_strength");
		leveled.special[0]++;
		CHECK(!mpSpecialError(leveled).empty() && premadeSpecialOrigin(leveled) == pd04);
		leveled.special[1]++;
		CHECK(premadeSpecialOrigin(leveled) == nullptr);
	}
	g_passed++; printf("  PASS\n"); }

static void testUi26RetailFontMetrics() {
	printf("Testing ui26 retail font metrics (0x77f0e0, 0x77f2d0, 0x77fcb0)...\n");
	// Markers at 0, 3, 7, 9 (width 10): bounds 0, 4, 8, 10; row 0 ink kept, markers cleared
	auto make = [](int spacing) {
		Image img(int2(10, 4), IColor(255, 255, 255, 0));
		auto px = img.pixels<IColor>();
		for(int x : {0, 3, 7, 9})
			px(int2(x, 0)) = IColor(255, 0, 255, 0);
		px(int2(5, 0)) = IColor(255, 255, 255, 255); // ink in row 0 of '!'
		return makeRetailBitmapFont(std::move(img), spacing);
	};
	auto font = make(0);
	CHECK(font.hasValue());
	if(font) {
		const auto &core = font->core;
		CHECK(font->image.pixels<IColor>()(int2(5, 0)).a == 255);
		CHECK(font->image.pixels<IColor>()(int2(3, 0)).a == 0);
		auto space = core.glyphs().find(32), bang = core.glyphs().find(33);
		CHECK(space && space->value.tex_pos == short2(0, 0) && space->value.size == short2(4, 4));
		CHECK(bang && bang->value.tex_pos == short2(4, 0) && bang->value.size == short2(4, 4));
		CHECK(core.lineHeight() == 4);
		// width = sum of glyph widths; no glyph ('#', a tab, 255): nothing (0x77fad0)
		CHECK(retailBitmapTextWidth(core, " !\"") == 10);
		CHECK(retailBitmapTextWidth(core, "!#\t!") == 8);
		CHECK(core.evalExtents(U"!#\t!").width() == 8 && core.evalExtents(U" !\"").width() == 10);
	}
	// fnt_lite (-1): advance and quad width - 1; fnt_monitor_outline (-2): advance - 2, quad
	// width - 1 (keeps the ink), so only its last character's extent is 1 px wider
	CHECK(retailFontSpacing("fnt_lite") == -1 && retailFontSpacing("fnt_monitor_outline") == -2 &&
		  retailFontSpacing("fnt_monitor") == 0 && retailFontSpacing("fnt_medium") == 0);
	if(auto lite = make(-1)) {
		auto bang = lite->core.glyphs().find(33);
		CHECK(bang && bang->value.x_advance == 3 && bang->value.size == short2(3, 4));
		CHECK(retailBitmapTextWidth(lite->core, " !\"") == 7);
		CHECK(lite->core.evalExtents(U" !\"").width() == 7);
	}
	if(auto outline = make(-2)) {
		auto bang = outline->core.glyphs().find(33);
		CHECK(bang && bang->value.x_advance == 2 && bang->value.size == short2(3, 4));
		CHECK(retailBitmapTextWidth(outline->core, "!!") == 4);
		CHECK(outline->core.evalExtents(U"!!").width() == 5);
	}
	// The retail strips (when the converted data is in data/gui/font): sample widths computed
	// from retail's rules (bounds 0 and marker + 1, + spacing per character) outside FreeFT
	struct Sample {
		const char *file;
		int height, widths[6];
	};
	const Sample samples[] = {
		{"fnt_monitor", 10, {33, 107, 133, 102, 110, 173}},
		{"fnt_medium", 18, {43, 157, 193, 141, 147, 252}},
		{"fnt_large", 28, {44, 179, 212, 175, 174, 296}},
		{"fnt_lite", 11, {27, 99, 120, 91, 92, 158}},
		{"fnt_tallthin", 31, {31, 128, 157, 119, 127, 210}},
		{"fnt_monitor_outline", 12, {33, 105, 131, 100, 108, 169}},
	};
	const char *texts[6] = {"SAVE",			   "Name: Max Stone",  "Basic Ranged Combat",
							"Small Guns 105%", "Hit Points 45/45", "The quick brown fox jumps"};
	int checked = 0;
	for(auto &sample : samples) {
		string path = format("data/gui/font/%.png", sample.file);
		if(!access(path))
			continue;
		auto img = Image::load(path);
		CHECK(img.hasValue());
		if(!img)
			continue;
		auto data = makeRetailBitmapFont(std::move(*img), retailFontSpacing(sample.file));
		CHECK(data.hasValue());
		if(!data)
			continue;
		CHECK(data->core.lineHeight() == sample.height);
		bool outline = Str(sample.file) == "fnt_monitor_outline";
		for(int i = 0; i < 6; i++) {
			CHECK(retailBitmapTextWidth(data->core, texts[i]) == sample.widths[i]);
			auto text32 = toUTF32(texts[i]);
			CHECK(data->core.evalExtents(*text32).width() == sample.widths[i] + (outline ? 1 : 0));
		}
		checked++;
	}
	printf("  retail font strips checked: %d of 6 (data/gui/font)\n", checked);
	g_passed++; printf("  PASS\n"); }

static void testFin25ClimbCommandsCursor() {
	printf("Testing fin25 climb commands (0x5747e0), hanging test (0x541cf0), move cursor AP "
		   "(0x55aff0)...\n");
	using namespace game;
	// Stop (IdleOrder), a move and the moves that start orders end a climb at once; a plain
	// cancel too
	CHECK(climbCancelledBy(none));
	CHECK(climbCancelledBy(OrderTypeId::idle));
	CHECK(climbCancelledBy(OrderTypeId::move));
	CHECK(climbCancelledBy(OrderTypeId::track));
	CHECK(climbCancelledBy(OrderTypeId::interact));
	CHECK(!climbCancelledBy(OrderTypeId::attack));
	CHECK(!climbCancelledBy(OrderTypeId::change_stance));
	// 0x546760 / 0x5464d0: attack and stance commands are refused while climbing
	CHECK(climbRefusesOrder(OrderTypeId::attack));
	CHECK(climbRefusesOrder(OrderTypeId::change_stance));
	CHECK(!climbRefusesOrder(OrderTypeId::move));
	CHECK(!climbRefusesOrder(OrderTypeId::idle));
	CHECK(!climbRefusesOrder(OrderTypeId::interact));

	// Hanging: retail tests the animation, so a climber 1 or 2 above the foot hangs; a unit not
	// in a climb animation only more than 2 above it (fixPosition's lift at the foot)
	LadderMap::Link l{0, int3(10, 0, 20), int3(12, 15, 20)};
	CHECK(LadderMap::isHangingPos(l, int3(10, 1, 20), true));
	CHECK(LadderMap::isHangingPos(l, int3(10, 2, 20), true));
	CHECK(!LadderMap::isHangingPos(l, int3(10, 1, 20), false));
	CHECK(!LadderMap::isHangingPos(l, int3(10, 2, 20), false));
	CHECK(LadderMap::isHangingPos(l, int3(10, 3, 20), false));
	CHECK(!LadderMap::isHangingPos(l, int3(10, 0, 20), true)); // at the foot: standing
	CHECK(LadderMap::isHangingPos(l, int3(10, 15, 20), true)); // top of the climb line
	CHECK(!LadderMap::isHangingPos(l, int3(12, 15, 20), true)); // stepped off at the top
	CHECK(!LadderMap::isHangingPos(l, int3(11, 5, 20), true));	// off the line

	// Move cursor number: int(AP) - int(AP - cost - 0.01); -1 past the AP
	CHECK(retailMoveCursorAP(10.0f, 3.0f) == 4);  // 10 - int(6.99)
	CHECK(retailMoveCursorAP(10.5f, 3.0f) == 3);  // 10 - int(7.49)
	CHECK(retailMoveCursorAP(10.0f, 0.2f) == 1);  // 10 - int(9.79)
	CHECK(retailMoveCursorAP(10.5f, 0.2f) == 0);  // no number, still reachable
	CHECK(retailMoveCursorAP(10.0f, 9.99f) == 10);
	CHECK(retailMoveCursorAP(10.0f, 10.0f) == -1); // 10.01 > 10
	CHECK(retailMoveCursorAP(4.0f, 5.0f) == -1);
	// one factor for the whole path, from the unit's state: a hanging unit prices it at the climb
	// rate (1 AP per tile), a standing one at the walking rate (2/3)
	CHECK(retailMoveCursorAP(10.0f, 6.0f * retailMoveAPPerTile(retail_move_climb)) == 7);
	CHECK(retailMoveCursorAP(10.0f, 6.0f * retailMoveAPPerTile(0)) == 5);
	g_passed++;
	printf("  PASS\n");
}

static void testFin26CommandQueueDelay() {
	printf("Testing fin26 command queue, use / inventory commands while climbing, reaction delay "
		   "(0x57669f), no-path move cursor...\n");
	using namespace game;
	// Retail LCG (0x7084b0), MSVC rand() from seed 1: 41, 18467, 6334
	unsigned state = 1;
	CHECK(retailRand15(state) == 41);
	CHECK(retailRand15(state) == 18467);
	CHECK(retailRand15(state) == 6334);
	// draw(0, (15 - maxAP) * 0.04 + 0.1); run at once unless r > 0.07 (world+0x2c1)
	CHECK(fabsf(retailCommandDelayMax(10) - 0.3f) < 1e-6f);
	CHECK(fabsf(retailCommandDelayMax(5) - 0.5f) < 1e-6f);
	CHECK(fabsf(retailCommandDelayMax(15) - 0.1f) < 1e-6f);
	CHECK(retailCommandDelay(10, 0) == 0.0f);
	CHECK(retailCommandDelay(10, 7000) == 0.0f);					 // 0.064: at once
	CHECK(fabsf(retailCommandDelay(10, 8000) - 0.07324f) < 1e-4f); // delayed
	CHECK(fabsf(retailCommandDelay(10, 32767) - 0.29999f) < 1e-4f);
	CHECK(fabsf(retailCommandDelay(5, 32767) - 0.49998f) < 1e-4f);
	CHECK(retailCommandDelay(13, 32767) > 0.0f);  // max 0.18
	CHECK(retailCommandDelay(14, 32767) > 0.13f);  // max 0.14
	CHECK(retailCommandDelay(14, 16000) == 0.0f);  // 0.068: at once
	CHECK(retailCommandDelay(17, 32767) == 0.0f); // max 0.02: never
	CHECK(retailCommandDelay(20, 32767) == 0.0f); // negative range
	// queued commands with the delay: move 0, attack 2, pick up 3 / use 4, stances 8 / 9 / 10
	CHECK(retailCommandDelayed(OrderTypeId::move));
	CHECK(retailCommandDelayed(OrderTypeId::track));
	CHECK(retailCommandDelayed(OrderTypeId::attack));
	CHECK(retailCommandDelayed(OrderTypeId::interact));
	CHECK(retailCommandDelayed(OrderTypeId::change_stance));
	CHECK(!retailCommandDelayed(OrderTypeId::idle)); // Stop runs at once
	CHECK(!retailCommandDelayed(OrderTypeId::drop_item));
	CHECK(!retailCommandDelayed(OrderTypeId::equip_item));
	CHECK(!retailCommandDelayed(OrderTypeId::unequip_item));
	// command 4 (use, 0x548c40) is refused while climbing; command 3 (pick up) is not
	CHECK(climbRefusesInteract(false));
	CHECK(!climbRefusesInteract(true));
	// commands 5 / 6 / 7 (drop / equip / unequip) run at once, the climb goes on
	CHECK(climbRunsAtOnce(OrderTypeId::drop_item));
	CHECK(climbRunsAtOnce(OrderTypeId::equip_item));
	CHECK(climbRunsAtOnce(OrderTypeId::unequip_item));
	CHECK(!climbRunsAtOnce(OrderTypeId::transfer_item));
	CHECK(!climbRunsAtOnce(OrderTypeId::move));
	// no path to the cursor point: no number, unreachable (0x55aff0 returns -1)
	CHECK(retailMoveCursorAP(10.0f, 3.0f, false) == -1);
	CHECK(retailMoveCursorAP(10.0f, 0.0f, false) == -1);
	CHECK(retailMoveCursorAP(10.0f, 3.0f, true) == 4);
	g_passed++;
	printf("  PASS\n");
}

static void testFin27ArmourSentryCommands() {
	printf("Testing fin27 armour swap / inventory commands at once, SentryAI target clearing "
		   "(0x576c8a), re-attack outside the queue...\n");
	using namespace game;
	// The dispatcher's [esp+0x13] flag: commands 0 (move), 3 (pick up), 4 (use), 0x16, 0x17
	// clear the SentryAI's current and commanded targets (0x2c4 = 0x53edb0); attack (2) sets a
	// new commanded target (0x2e0); Stop (1), stances, inventory commands keep them
	CHECK(commandClearsSentryTargets(OrderTypeId::move));
	CHECK(commandClearsSentryTargets(OrderTypeId::track));
	CHECK(commandClearsSentryTargets(OrderTypeId::interact));
	CHECK(!commandClearsSentryTargets(OrderTypeId::idle));
	CHECK(!commandClearsSentryTargets(OrderTypeId::attack));
	CHECK(!commandClearsSentryTargets(OrderTypeId::change_stance));
	CHECK(!commandClearsSentryTargets(OrderTypeId::drop_item));
	CHECK(!commandClearsSentryTargets(OrderTypeId::equip_item));
	CHECK(!commandClearsSentryTargets(OrderTypeId::unequip_item));
	// drop / equip / unequip (armour included) run at once, never queued nor delayed
	CHECK(climbRunsAtOnce(OrderTypeId::equip_item) && climbRunsAtOnce(OrderTypeId::unequip_item));
	CHECK(!retailCommandDelayed(OrderTypeId::equip_item));
	// the unit's own orders (the SentryAI re-attack 0x53df00 -> 0x54a980) are marked, runtime
	// only: a clone keeps the mark, the network / save stream does not carry it
	MoveOrder move(int3(1, 2, 3), false);
	CHECK(!move.m_unit_order);
	move.m_unit_order = true;
	move.m_ap_reserve = 2.5f;
	POrder copy(move.clone());
	CHECK(copy->m_unit_order);
	auto saver = memorySaver();
	move.save(saver);
	vector<char> bytes(saver.data().begin(), saver.data().end());
	auto loader = memoryLoader(bytes);
	MoveOrder loaded(loader);
	CHECK(!loaded.m_unit_order && loaded.m_ap_reserve == 2.5f && loaded.m_target_pos == int3(1, 2, 3));
	g_passed++;
	printf("  PASS\n");
}
static void testUi27CreatorTraitSpecial() {
	printf("Testing ui27 creator trait SPECIAL (0x60ba20, 0x60a960, 0x6080c0 / 0x6088d0)...\n");
	using namespace game;
	namespace fs = std::filesystem;
	// Spins (0x60ba20): + while points are left and base + trait modifier < racial max
	int base[7] = {5, 5, 5, 5, 5, 5, 5};
	vector<string> bruiser = {"Bruiser"};
	CHECK(creatorSpecialPool("human") == 40 && creatorSpecialPool("super_mutant") == 40);
	base[0] = 7;
	CHECK(creatorCanRaise(base, "human", bruiser, 0, 3)); // 7 + 2 < 10
	base[0] = 8;
	CHECK(!creatorCanRaise(base, "human", bruiser, 0, 2)); // 8 + 2 = 10: the max
	CHECK(creatorCanRaise(base, "human", {}, 0, 2) && !creatorCanRaise(base, "human", {}, 0, 0));
	CHECK(creatorCanLower(base, "human", 0));
	int low[7] = {1, 1, 1, 1, 1, 1, 1};
	CHECK(!creatorCanLower(low, "human", 3)); // - stops at the racial min
	int mut[7] = {5, 5, 6, 5, 3, 3, 5};
	CHECK(!creatorCanLower(mut, "super_mutant", 0) && creatorCanRaise(mut, "mutant", {}, 0, 1));
	// Rating red / DONE (0x460360, 0x60a960): the current value within min .. max, the base sum
	// within the pool. Bruiser taken after ST 10: current 12 (racial max + 2), red, refused
	int hi[7] = {10, 5, 5, 5, 5, 5, 5};
	CHECK(creatorStatInRange(hi, "human", {}, 0) && creatorSpecialInRange(hi, "human", {}));
	CHECK(!creatorStatInRange(hi, "human", bruiser, 0) && !creatorSpecialInRange(hi, "human", bruiser));
	int over[7] = {6, 5, 5, 5, 5, 5, 10}; // 41 > 40
	CHECK(creatorStatInRange(over, "human", {}, 6) && !creatorSpecialInRange(over, "human", {}));
	// EMP Shielding (AG -2) on a robot with base AG 1: current clamps to 1, within 1 .. 12
	int robot[7] = {7, 7, 7, 1, 9, 1, 5};
	CHECK(creatorStatInRange(robot, "robot", {"EMP Shielding"}, 5));

	// The soldier keeps base and current: Small Frame AG +1, Gifted +1 each
	CustomSoldierDef def;
	def.name = "Ui27";
	def.traits = {"small_frame", "gifted"};
	int b[7] = {6, 5, 5, 4, 5, 9, 6};
	soldierSetBaseSpecial(def, b);
	CHECK(def.special[5] == 10 + 1 && def.special[0] == 7 && def.special[3] == 5);
	CHECK(!mpSpecialError(def).empty()); // AG 11 > 10: red, DONE refuses
	def.base_special[5] = 8;
	def.base_special[0] = 7;
	soldierSetBaseSpecial(def, def.base_special);
	CHECK(def.special[5] == 10 && mpSpecialError(def).empty());
	CustomSoldierDef tampered = def;
	tampered.special[0]++;
	CHECK(!mpSpecialError(tampered).empty()); // the current must follow from the base
	tampered = def;
	tampered.base_special[0]--;
	tampered.base_special[1]++;
	soldierSetBaseSpecial(tampered, tampered.base_special);
	CHECK(mpSpecialError(tampered).empty());
	tampered.base_special[2] = 0;
	tampered.base_special[1] += 5;
	soldierSetBaseSpecial(tampered, tampered.base_special);
	CHECK(!mpSpecialError(tampered).empty()); // base under the min (the - spin stops there)

	// .chr format 3 keeps the base (as retail's attributes 0..6); the wire form too
	string dir = (fs::temp_directory_path() / "freeft_ui27_chr").generic_string();
	std::error_code ec;
	fs::remove_all(dir, ec);
	fs::create_directories(dir, ec);
	CustomSoldierDef got;
	CHECK(saveChrFile(dir + "/a.chr", def) && loadChrFile(dir + "/a.chr", got));
	CHECK(std::equal(got.special, got.special + 7, def.special) &&
		  std::equal(got.base_special, got.base_special + 7, def.base_special));
	auto saver = memorySaver();
	saveSoldier(saver, def);
	auto loader = memoryLoader(saver.data());
	CustomSoldierDef net;
	loadSoldier(loader, net);
	CHECK(std::equal(net.base_special, net.base_special + 7, def.base_special) &&
		  std::equal(net.special, net.special + 7, def.special));
	// Old files (format 2, no base="1") keep loading: their values are the current SPECIAL as
	// before, the base is current - traits
	{
		std::ofstream f(dir + "/old.chr");
		f << "<character format_version=\"2\" name=\"Old\" race=\"human\" actor_proto=\"male\">"
			 "<special ST=\"8\" PE=\"6\" EN=\"5\" CH=\"5\" IN=\"5\" AG=\"6\" LK=\"5\"/>"
			 "<traits><trait id=\"bruiser\"/></traits></character>";
	}
	CHECK(loadChrFile(dir + "/old.chr", got) && got.special[0] == 8 && got.base_special[0] == 6 &&
		  got.base_special[1] == 6 && mpSpecialError(got).empty());
	fs::remove_all(dir, ec);

	// Gain perks raise the base; the current follows (clamped to racial max + 2)
	{
		CustomSoldierDef g = def;
		int sp = 0, pp = 1;
		int st0 = g.special[0], base0 = g.base_special[0];
		CHECK(DeathMatchServer::applyMpLevelUp(g, sp, pp, 12, 1, -1, "Gain Strength"));
		CHECK(g.base_special[0] == base0 + 1 && g.special[0] == st0 + 1 && pp == 0);
		CHECK(mpSpecialError(g).empty()); // the creator's base is without the Gain perk
	}
	// Premades: base from the pool, current with their traits; Deathclaw AG may reach 18
	for(const auto &p : mpPremadePool()) {
		int cur[7];
		soldierCurrentSpecial(p, cur);
		CHECK(std::equal(cur, cur + 7, p.special));
	}
	CHECK(CustomSoldierDef::kMaxSpecial == 18);
	g_passed++; printf("  PASS\n"); }

static void testUi27ChrListAndTextCentring() {
	printf("Testing ui27 .chr list rows (0x6cd7c0 / 0x6cd9d0 / 0x6cd4a0), NTFS order, retail text centring (0x731bc0)...\n");
	using namespace game;
	namespace fs = std::filesystem;
	namespace L = chr_dialog_layout;
	// Rows: 0 x 20 entries (auto width) in the (64,72)-(372,552) box with its 12 px bar
	CHECK(L::row_height == 20 && L::row_width == 294 && L::scroll_bar_width == 12);
	CHECK(L::list == IRect(64, 72, 372, 552) && L::picture == IRect(457, 58, 737, 225));
	CHECK(L::iconPos({16, 16}) == int2(2, 1) && L::iconPos({16, 17}) == int2(2, 0));
	CHECK(L::iconPos({10, 25}) == int2(2, -3)); // C division truncates towards zero
	CHECK(L::textX(16) == 22 && L::textY(10) == 5 && L::textY(11) == 5 && L::textY(12) == 4);
	CHECK(L::text_color == IColor(60, 248, 0) && L::selected_text_color == IColor(252, 252, 124));
	// The selected icon: halfway to (252, 252, 124), truncated, alpha kept
	CHECK(L::selectedIconPixel(IColor(255, 255, 255, 200)) == IColor(253, 253, 189, 200));
	IColor black = L::selectedIconPixel(IColor(0, 0, 0, 255));
	CHECK(black.r >= 125 && black.r <= 126 && black.b == 62 && black.a == 255);

	// _findfirst order on NTFS: upper-cased UTF-16 names
	CHECK(ntfsNameLess("alpha.chr", "Beta.chr") && ntfsNameLess("Beta.chr", "charlie.chr"));
	CHECK(ntfsNameLess("a b.chr", "a.chr"));		  // ' ' (0x20) before '.' (0x2e)
	CHECK(ntfsNameLess("zed.chr", "_x.chr"));		  // 'Z' (0x5a) before '_' (0x5f)
	CHECK(ntfsNameLess("a.chr", "a1.chr"));			  // '.' before '1'
	CHECK(ntfsNameLess("f.chr", "\xc3\xa9t\xc3\xa9.chr")); // E9 -> C9, after 'F'
	CHECK(ntfsNameLess("Bob.chr", "bob.chr") && !ntfsNameLess("bob.chr", "Bob.chr"));
	string dir = (fs::temp_directory_path() / "freeft_ui27_order").generic_string();
	std::error_code ec;
	fs::remove_all(dir, ec);
	fs::create_directories(dir, ec);
	for(const char *n : {"zed", "Alpha", "_x", "beta", "a b", "a"})
		std::ofstream(dir + "/" + n + ".chr") << "<character/>";
	vector<string> names;
	for(auto &path : listChrFiles(dir))
		names.push_back(fs::path(path).stem().generic_string());
	CHECK(names == vector<string>({"a b", "a", "Alpha", "beta", "zed", "_x"}));
	fs::remove_all(dir, ec);

	// Text placement: centred on the advance, truncated (fwk rounded half up)
	IRect ext(0, 0, 10, 11);
	CHECK(res::retailTextOrigin(FRect(10, 20, 31, 40), 10, ext, HAlign::center, VAlign::center) ==
		  float2(15, 24));
	CHECK(res::retailTextOrigin(FRect(10, 20, 31, 40), 10, ext, HAlign::right, VAlign::bottom) ==
		  float2(21, 29));
	CHECK(res::retailTextOrigin(FRect(10, 20, 20, 40), 15, ext, HAlign::center, VAlign::top) ==
		  float2(8, 20)); // wider than the box: -2.5 -> -2
	CHECK(res::retailCentre(100, 0, 7) == 97 && res::retailCentre(0, 21, 10) == 5);
	// The advance: fnt_monitor_outline's last glyph is 1 px wider than its advance (2 px
	// overlap); the advance is retail's width
	Image img(int2(10, 4), IColor(255, 255, 255, 0));
	for(int x : {0, 3, 7, 9})
		img.pixels<IColor>()(int2(x, 0)) = IColor(255, 0, 255, 0);
	if(auto outline = makeRetailBitmapFont(std::move(img), -2)) {
		CHECK(res::textAdvance(outline->core, "!!") == retailBitmapTextWidth(outline->core, "!!"));
		CHECK(res::textAdvance(outline->core, "!!") == 4 && outline->core.evalExtents(U"!!").width() == 5);
		CHECK(res::textAdvance(outline->core, "") == 0);
	}
	int fonts = 0;
	for(const char *file : {"fnt_monitor", "fnt_medium", "fnt_large", "fnt_lite", "fnt_tallthin",
							"fnt_monitor_outline"}) {
		string path = format("data/gui/font/%.png", file);
		if(!access(path))
			continue;
		if(auto image = Image::load(path))
			if(auto data = makeRetailBitmapFont(std::move(*image), retailFontSpacing(file))) {
				for(const char *t : {"SAVE", "Name: Max Stone", "Hit Points 45/45"})
					CHECK(res::textAdvance(data->core, t) == retailBitmapTextWidth(data->core, t));
				fonts++;
			}
	}
	printf("  retail font advances checked: %d of 6\n", fonts);
	g_passed++; printf("  PASS\n"); }

static void testFin28CommandedTargetOverwatch() {
	printf("Testing fin28 commanded target outside CTB, overwatch through the SentryAI "
		   "(0x546760, 0x53df00, 0x53f480, 0x54dc40)...\n");
	using namespace game;
	// Twitch Gamer (0x54dc40): rand15 * 3.0518e-5 < 0.02 keeps overwatch armed, the attack free
	CHECK(retailTwitchGamerKeeps(0.0f));
	CHECK(retailTwitchGamerKeeps(655.0f));	// 0.019989
	CHECK(!retailTwitchGamerKeeps(656.0f)); // 0.020020
	CHECK(!retailTwitchGamerKeeps(32767.0f));
	// 0x53f480 while armed (+0xfe8): the commanded target first in every mode; then the Off /
	// Defensive tests (0x53edd0 / 0x53ee40) fail and the search is Aggressive's
	std::vector<RetailSentryUnit> none_att, enemies(2);
	enemies[0].id = 7;
	enemies[0].dist_sq = 9.0f;
	enemies[1].id = 8;
	enemies[1].dist_sq = 4.0f;
	for(int mode = 0; mode < 3; mode++) {
		auto cmd = retailSentrySearch(mode, true, 3, true, none_att, enemies);
		CHECK(cmd.found && cmd.target == 3);
		auto armed = retailSentrySearch(mode, true, -1, false, none_att, enemies);
		CHECK(armed.found && armed.target == 8 && !armed.alert);
	}
	// unarmed: Off finds nothing, Defensive only raises the alert
	CHECK(!retailSentrySearch(0, false, -1, false, none_att, enemies).found);
	auto def = retailSentrySearch(1, false, -1, false, none_att, enemies);
	CHECK(def.found && def.alert && def.target == -1);
	// an unseen commanded target: armed still shoots the nearest seen enemy
	CHECK(retailSentrySearch(0, true, 3, false, none_att, enemies).target == 8);
	// the commanded target counts as chance 100 and fires with no flag; the AP flag (0x80)
	// leaves only the facing (overwatch: nothing, it is not the unit's turn)
	CHECK(retailSentryShot(0, 100, 33, true, true, 20.0f, 2.0f) == RetailSentryShot::fire);
	CHECK(retailSentryShot(attack_bad_ap, 100, 33, true, true, 20.0f, 2.0f) ==
		  RetailSentryShot::face);
	// an attack command neither sets (outside CTB) nor clears the target: not a clearing command
	CHECK(!commandClearsSentryTargets(OrderTypeId::attack));
	g_passed++;
	printf("  PASS\n");
}

static void testMp29SentryOverwatchMp() {
	printf("Testing mp29 MP sentry / overwatch rules (0x49eb60, 0x576819, 0x55ba20, 0x572a20)...\n");
	using namespace game;
	// overwatch arms only with full AP (dispatcher 0x576819: AP / max AP >= 1.0)
	CHECK(retailOverwatchArms(8.0f, 8.0f));
	CHECK(retailOverwatchArms(7.995f, 8.0f));
	CHECK(!retailOverwatchArms(7.0f, 8.0f));
	CHECK(!retailOverwatchArms(0.0f, 0.0f));
	// a step's AP, the same in SP and MP TB (0x55ba20): stance rate, climbing first, Tunnel Rat
	// prone at the standing rate, Bonus Move 20 % per rank
	CHECK(std::abs(retailMoveStepCost(3.0f, 0, false, false, 0) - 2.0f) < 1e-4f);
	CHECK(std::abs(retailMoveStepCost(3.0f, 1, false, false, 0) - 3.0f * 20.0f / 17.0f) < 1e-3f);
	CHECK(std::abs(retailMoveStepCost(2.0f, 2, false, true, 0) - retailMoveStepCost(2.0f, 0, false, false, 0)) < 1e-5f);
	CHECK(std::abs(retailMoveStepCost(2.0f, 2, true, false, 0) - 2.0f * retailMoveAPPerTile(retail_move_climb)) < 1e-5f);
	CHECK(std::abs(retailMoveStepCost(3.0f, 0, false, false, 2) - 2.0f / 1.4f) < 1e-4f);
	CHECK(retailMoveStepCost(-1.0f, 0, false, false, 0) == 0.0f);
	// MP TB pays steps from the unit's own AP and stops the walk without enough (no auto-advance)
	auto step = retailMoveStep(1.0f, 8.0f, 2.0f, 0.0f);
	CHECK(!step.walk);
	// the MP state the server sends per soldier compares by value (changes only are sent)
	DeathMatch::SentryView a, b;
	CHECK(a == b && a.mode == 0 && a.threshold == 2 && !a.armed && a.ap == -1);
	b.armed = true;
	CHECK(!(a == b));
	// the overwatch flag is saved (actor stream 0x572a20, +0xfe8): save version 7
	CHECK(current_save_version == 7);
	// 0x6088d0 clamps only the sum (base + modifiers) to [1, racial max + 2], not the stored
	// base: a stored base above races.txt statbase max (an ST 11 premade) is kept, and a chem's
	// +2 / -2 comes back to it (it lost a point per stage before)
	{
		SoldierRPG rpg;
		rpg.race = "human";
		int cap = retail::raceRules("human").stat_max[0];
		rpg.str = cap + 1;
		SinglePlayerMode::clampRacialStats(rpg);
		CHECK(rpg.str == cap + 1);
		rpg.str = cap + 4;
		SinglePlayerMode::clampRacialStats(rpg);
		CHECK(rpg.str == cap + 2);
		rpg.str = 0;
		SinglePlayerMode::clampRacialStats(rpg);
		CHECK(rpg.str == 1);
	}
	g_passed++;
	printf("  PASS\n");
}

static void testMp30IndividualTurnGroups() {
	printf("Testing mp30 MP Individual / Squad turn groups (0x50b160, 0x510a90, 0x57d910)...\n");
	using namespace game;
	// a unit's key share: current PE x AP / max AP (0x50b160 with 0x5a4)
	CHECK_NEAR(retailTurnGroupUnitKey(7, 10.0f, 10.0f), 7.0f, 1e-5f);
	CHECK_NEAR(retailTurnGroupUnitKey(8, 5.0f, 10.0f), 4.0f, 1e-5f);
	CHECK_NEAR(retailTurnGroupUnitKey(8, 3.0f, 0.0f), 0.0f, 1e-5f);
	// highest key first; equal keys keep their order (the insertion sort 0x510a90 / 0x510310)
	{
		float keys[] = {5.0f, 7.0f, 5.0f, 9.0f, 7.0f};
		auto order = retailTurnGroupOrder(keys, 5);
		CHECK(order.size() == 5);
		CHECK(order[0] == 3 && order[1] == 1 && order[2] == 4 && order[3] == 0 && order[4] == 2);
		float many[20];
		for(int i = 0; i < 20; i++)
			many[i] = float(i % 3);
		auto o2 = retailTurnGroupOrder(many, 20);
		for(int i = 0; i + 1 < 20; i++) {
			CHECK(many[o2[i]] >= many[o2[i + 1]]);
			if(many[o2[i]] == many[o2[i + 1]])
				CHECK(o2[i] < o2[i + 1]);
		}
		CHECK(retailTurnGroupOrder(keys, 0).empty());
	}
	// the leftover AP as AC (0x814 = 0x57d910: ftol of the AP, truncated)
	CHECK(retailLeftoverApAC(7.9f) == 7);
	CHECK(retailLeftoverApAC(0.4f) == 0);
	CHECK(retailLeftoverApAC(0.0f) == 0);
	CHECK(retailLeftoverApAC(-2.0f) == 0);
	// game.turnBasedMulti 0 / 1 / 2 goes through the game setup (0x485f20 shows Off (CTB) /
	// Individual / Squad); out of range values are clamped
	{
		MpGameSetup setup;
		CHECK(setup.turn_based == 0);
		setup.turn_based = 1;
		auto mem = memorySaver();
		setup.save(mem);
		auto loader = memoryLoader(mem.data());
		MpGameSetup back;
		back.load(loader);
		CHECK(back.turn_based == 1);
		back.turn_based = 7;
		back.sanitize();
		CHECK(back.turn_based == 2);
		net::ServerConfig cfg;
		cfg.applyGameSetup(setup);
		CHECK(cfg.m_turn_based == 1);
		CHECK(cfg.gameSetup().turn_based == 1);
	}
	CHECK(string(locale::get("optionsGame_turnBased_on", "Individual")) == "Individual");
	CHECK(string(locale::get("log_outOfTime", "<user> run out of time.")) == "<user> run out of time.");
	g_passed++;
	printf("  PASS\n");
}

// ---- retail-bugfix line, bfu: UI / text (U1-U8) ------------------------------------------------

static void testBugfixUiText() {
	printf("Testing bugfix UI / text (U2 CombatFail keys, U4 ladder path cursor AP)...\n");
	using namespace game;
	// U2: every attack-check flag shows a key combat.txt has
	for(int bit = 0; bit < 11; bit++)
		CHECK(string(retailAttackFlagKey(1 << bit)).rfind("CombatFail", 0) == 0);
	// U4: a path of 6 tiles on the ground plus a 9-unit ladder climb (1.5 tiles): the climb part
	// is priced at the climb rate, the walk part at the walking rate (retail priced it all at
	// the walking rate from the ground)
	{
		float t = world_units_per_retail_tile;
		int ti = int(t);
		Path path({int3(0, 0, 0), int3(6 * ti, 0, 0), int3(6 * ti, 9, 0)});
		CHECK(std::abs(path.climbLength() - 9.0f) < 0.001f);
		CHECK(std::abs(path.length() - (6.0f * t + 9.0f)) < 0.001f);
		float walk = path.length() - path.climbLength();
		float cost = retailMoveStepCost(walk / t, 0, false, false, 0) +
					 retailMoveStepCost(path.climbLength() / t, 0, true, false, 0);
		float expect = 6.0f * retailMoveAPPerTile(0) + 9.0f / t * retailMoveAPPerTile(retail_move_climb);
		CHECK(std::abs(cost - expect) < 0.001f);
		CHECK(cost > retailMoveStepCost(path.length() / t, 0, false, false, 0));
		Path flat({int3(0, 0, 0), int3(4 * ti, 0, 0)});
		CHECK(flat.climbLength() == 0.0f);
	}
	// U7: Jax (recruits/hm05.ent) has the tags his description names (retail: Babs's)
	{
		const retail::Recruit *jax = nullptr;
		for(int i = 0; i < retail::g_recruit_count; i++)
			if(string(retail::g_recruits[i].ent) == "hm05.ent")
				jax = &retail::g_recruits[i];
		CHECK(jax && string(jax->name) == "Jax");
		CHECK(jax->tags[0] == int(SkillId::small_guns) && jax->tags[1] == int(SkillId::big_guns) &&
			  jax->tags[2] == int(SkillId::energy_weapons) && jax->tags[3] == -1);
	}
	// U5: on open, an unpicked list takes the entry it shows; a real pick stays
	{
		int picks[3] = {-1, 3, -1}, shown[3] = {0, 3, 2};
		creatorShownColorPicks(picks, shown);
		CHECK(picks[0] == 0 && picks[1] == 3 && picks[2] == 2);
		CustomSoldierDef def;
		int shown0[3] = {0, 0, 0};
		creatorShownColorPicks(def.color_picks, shown0);
		SpriteColors applied = soldierColors(def);
		auto same = [](const SegmentColor &a, const SegmentColor &b) {
			return a.rgb == b.rgb && a.amount == b.amount && a.desat == b.desat;
		};
		CHECK(same(applied[SpriteSegment::hair], retailHairColors()[0]));
		CHECK(same(applied[SpriteSegment::skin], retailSkinColors()[0]));
		CHECK(same(applied[SpriteSegment::team], retailOtherColors()[0]));
	}
	g_passed++;
	printf("  PASS\n");
}

// Retail-bugfix line, character rules (bugs S2, S5, S14)
static void testBugfixCharacterRules() {
	printf("testBugfixCharacterRules\n");
	// S2: the medic roll's critical bit is the roll's real critical (retail: always set).
	// LK 10 -> Critical Chance 10; skill 50, d100 30: margin 20 -> critical iff d100_b <= 12
	SoldierRPG medic;
	medic.lck = 10;
	int crit = retailDerivedStats(medic).crit_chance;
	auto r = retailMedicRoll(medic, 50, 30, 2 + crit);
	CHECK(r.success && r.critical);
	r = retailMedicRoll(medic, 50, 30, 3 + crit);
	CHECK(r.success && !r.critical);
	// failure: critical only when d100_b <= 1 - margin / 10 - crit / 5 (margin -40: 3)
	r = retailMedicRoll(medic, 20, 60, 3);
	CHECK(!r.success && r.critical);
	r = retailMedicRoll(medic, 20, 60, 50);
	CHECK(!r.success && !r.critical);
	// First Aid range doubled only on a critical
	int lo, hi;
	retail::firstAidHealRange(100, 0, false, lo, hi);
	CHECK(lo == 26 && hi == 43);
	// Doctor without a critical: the lowest injured slot only (slot order 1..8)
	using A = Actor;
	CHECK(A::firstInjurySlot(A::injury_left_leg | A::injury_right_leg) == 7);
	CHECK(A::firstInjurySlot(A::injury_right_arm | A::injury_blinded) == 3);
	CHECK(A::injurySlotBit(8) == A::injury_right_leg && A::injurySlotBit(6) == A::injury_winded2);
	CHECK(A::firstInjurySlot(0) == 0 && A::injurySlotBit(0) == 0);
	// S14: Night Person by day stays within [1, racial max + 2] (retail: past it)
	CHECK(retail::nightPersonDayValue(6, 10) == 4);
	CHECK(retail::nightPersonDayValue(2, 10) == 1);
	CHECK(retail::nightPersonDayValue(1, 10) == 1);
	g_passed++; printf("  PASS\n"); }

// Retail-bugfix line, AI rows A13-A24 (docs/retail-bugfixes.md)
static void testBugfixAiAttackAndSentry() {
	printf("testBugfixAiAttackAndSentry\n");
	using M = AIAttackMove;
	// A13: the AP flag no longer hides the others; a long weapon with a flag set moves up
	CHECK(aiAttackMoveFlags(AITactic::hold, 20, 12, attack_bad_ap, true, 60, false, 0.5f) == M::fire);
	CHECK(aiAttackMoveFlags(AITactic::hold, 20, 12, attack_bad_ammo | attack_bad_ap, true, 60, false,
							0.5f) == M::approach);
	CHECK(aiAttackMoveFlags(AITactic::hold, 20, 25, attack_bad_range, true, 60, false, 0.5f) ==
		  M::approach);
	CHECK(aiAttackMoveFlags(AITactic::hold, 20, 12, attack_blocked, true, 60, false, 0.5f) ==
		  M::approach);
	CHECK(aiAttackMoveFlags(AITactic::retreat, 20, 12, attack_bad_ammo, true, 60, false, 0.5f) ==
		  M::approach);
	// (unchanged: too close still backs off, Retreat without a line of fire retreats)
	CHECK(aiAttackMoveFlags(AITactic::retreat, 20, 3, attack_too_close, true, 60, false, 0.5f) ==
		  M::back_off);
	CHECK(aiAttackMoveFlags(AITactic::retreat, 20, 8, attack_bad_ammo, false, 60, false, 0.5f) ==
		  M::retreat);

	// A15: the nearest unit the think can shoot wins over a nearer one it cannot
	std::vector<RetailSentryUnit> enemies(3);
	enemies[0].id = 1, enemies[0].dist_sq = 4.0f, enemies[0].ready = false;
	enemies[1].id = 2, enemies[1].dist_sq = 25.0f;
	enemies[2].id = 3, enemies[2].dist_sq = 16.0f;
	CHECK(retailSentrySearch(2, false, -1, false, {}, enemies).target == 3);
	enemies[1].ready = enemies[2].ready = false;
	CHECK(retailSentrySearch(2, false, -1, false, {}, enemies).target == 1); // none: the nearest
	std::vector<RetailSentryUnit> attackers(2);
	attackers[0].id = 7, attackers[0].gap = 1.0f, attackers[0].ready = false;
	attackers[1].id = 8, attackers[1].gap = 6.0f;
	CHECK(retailSentrySearch(1, false, -1, false, attackers, {}).target == 8);
	// A19: an unseen commanded target is walked up to, whatever the weapon
	CHECK(retailSentryShot(0, 90, 33, true, true, 20.0f, 10.0f, false) == RetailSentryShot::pursue);
	CHECK(retailSentryShot(0, 90, 33, true, true, 20.0f, 10.0f, true) == RetailSentryShot::fire);
	CHECK(retailSentryShot(0, 90, 33, false, true, 20.0f, 10.0f, false) == RetailSentryShot::fire);
	g_passed++;
	printf("  PASS\n");
}

// ---- retail-bugfix line, bfu: engine / data (E1-E7) --------------------------------------------

static void testBugfixEngineData() {
	printf("Testing bugfix engine / data (E2 climb speed, E3 env music pick, E7 premade SPECIAL)...\n");
	using namespace game;
	// E2: RaiderMaleHuge climbs like the other humans (retail .spr: a tenth of that)
	CHECK(std::abs(climbSpeedFactor("characters/RaiderMaleHuge", true) -
				   climbSpeedFactor("characters/RaiderMaleLarge", true)) < 1e-4f);
	CHECK(std::abs(climbSpeedFactor("characters/RaiderMaleHuge", false) - 0.5714f) < 1e-4f);
	// E3: a missing "2" (an _SP1 base) plays "1"; both present: the pick stands
	CHECK(retail_media::envMusicVariant(2, true, false) == 1);
	CHECK(retail_media::envMusicVariant(1, true, false) == 1);
	CHECK(retail_media::envMusicVariant(2, true, true) == 2);
	CHECK(retail_media::envMusicVariant(1, false, true) == 2);
	CHECK(retail_media::envMusicVariant(1, false, false) == 0);
	// E7: a premade base outside the creator rules is clamped to the race's [min, max]
	{
		int go02[7] = {5, 15, 5, 1, 5, 6, 5};
		premadeBaseSpecialInRange(go02, "ghoul");
		CHECK(go02[1] == retail::raceRules("ghoul").stat_max[1]);
		int ra04[7] = {11, 5, 5, 0, 5, 5, 5};
		premadeBaseSpecialInRange(ra04, "human");
		CHECK(ra04[0] == 10 && ra04[3] == retail::raceRules("human").stat_min[3]);
		for(const auto &p : mpPremadePool()) {
			const auto &rules = retail::raceRules(p.race);
			for(int i = 0; i < 7; i++)
				CHECK(p.base_special[i] >= rules.stat_min[i] && p.base_special[i] <= rules.stat_max[i]);
		}
	}
	g_passed++;
	printf("  PASS\n");
}
static void testBugfixAiKickTauntsWaypoints() {
	printf("testBugfixAiKickTauntsWaypoints\n");
	// A17: a unit holding a weapon does not swap to the empty other hand's natural attack;
	// natural against natural (both hands empty) and a weapon in the other hand still do
	CHECK(!aiOtherHandHasAttackItem(false, 1, true, true));
	CHECK(!aiOtherHandHasAttackItem(false, 0, false, true));
	CHECK(aiOtherHandHasAttackItem(false, 1, true, false));
	CHECK(aiOtherHandHasAttackItem(true, 0, false, true));

	// A20: damaged targets raise their hit location, else Damage (0x52ac10 chances)
	using T = RetailTaunt;
	CHECK(retailTauntBaseChance(T::damage) == 0.5f);
	CHECK(retailTauntBaseChance(T::torso) == 1.0f && retailTauntBaseChance(T::head) == 1.0f &&
		  retailTauntBaseChance(T::groin) == 1.0f);
	CHECK(retailTauntBaseChance(T::eyes) == 0.0f && retailTauntBaseChance(T::arm) == 0.0f &&
		  retailTauntBaseChance(T::leg) == 0.0f);
	CHECK(retailTauntChance(retailTauntBaseChance(T::head), 0.0, true) == 1.0f);
	CHECK(combat_text::damageTaunt(0).second == T::damage &&
		  string(combat_text::damageTaunt(0).first) == "Damage");
	CHECK(combat_text::damageTaunt(1).second == T::torso);
	CHECK(combat_text::damageTaunt(2).second == T::head);
	CHECK(combat_text::damageTaunt(3).second == T::eyes);
	CHECK(combat_text::damageTaunt(5).second == T::arm &&
		  string(combat_text::damageTaunt(5).first) == "Arm");
	CHECK(combat_text::damageTaunt(6).second == T::groin);
	CHECK(combat_text::damageTaunt(8).second == T::leg);

	// A21: Z02 "WP Morte" (map order): the second index-0 record becomes the missing 5
	auto wp = [](int index, vector<int> next) {
		MapWaypoint w;
		w.tag = "WP Morte";
		w.index = index;
		w.next = std::move(next);
		return w;
	};
	vector<MapWaypoint> morte = {wp(1, {4}), wp(4, {5, 1, 2, 3}), wp(0, {1}),
								 wp(3, {1, 2}), wp(2, {2, 4, 3}), wp(0, {0})};
	vector<const MapWaypoint *> refs;
	for(auto &w : morte)
		refs.push_back(&w);
	CHECK(routeIndices(refs) == vector<int>({1, 4, 0, 3, 2, 5}));
	// a route without missing indices keeps its duplicates (mission01 longfrontpatrol_wp)
	vector<MapWaypoint> same = {wp(0, {0}), wp(0, {0}), wp(0, {0})};
	vector<const MapWaypoint *> same_refs = {&same[0], &same[1], &same[2]};
	CHECK(routeIndices(same_refs) == vector<int>({0, 0, 0}));
	// only index-0 records are renumbered (mission11: a duplicate 3 stays)
	vector<MapWaypoint> m11 = {wp(0, {1, 2, 3}), wp(3, {6}), wp(3, {7}), wp(2, {5})};
	vector<const MapWaypoint *> m11_refs = {&m11[0], &m11[1], &m11[2], &m11[3]};
	CHECK(routeIndices(m11_refs) == vector<int>({0, 3, 3, 2}));

	// A22: the door Action picks a door it can use
	CHECK(aiWaypointDoorUsable(false, false, false) && !aiWaypointDoorUsable(false, false, true) &&
		  !aiWaypointDoorUsable(false, true, false));
	CHECK(aiWaypointDoorUsable(true, true, true) && !aiWaypointDoorUsable(true, false, false));
	g_passed++;
	printf("  PASS\n");
}
// Retail bug C2 (bugfix line): the attacker's crippled-arm hit term of 0x615e80 counts either
// arm (retail tested the left arm twice)
static void testBugfixCombatStatusPenalty() {
	printf("testBugfixCombatStatusPenalty\n");
	CHECK(retailAttackerStatusHitPenalty(false, false, false, false) == 0);
	CHECK(retailAttackerStatusHitPenalty(true, false, false, false) == 20);
	CHECK(retailAttackerStatusHitPenalty(false, true, false, false) == 20);
	CHECK(retailAttackerStatusHitPenalty(true, true, false, false) == 20);
	CHECK(retailAttackerStatusHitPenalty(false, false, true, false) == 50);
	CHECK(retailAttackerStatusHitPenalty(false, false, false, true) == 30);
	CHECK(retailAttackerStatusHitPenalty(true, false, true, true) == 100);
	g_passed++; printf("  PASS\n"); }

// Retail bugfix line, bfw: items (I3 value, I6) and world map (W1..W5)
static void testBugfixBfwItemsWorldMap() {
	printf("testBugfixBfwItemsWorldMap\n");
	// I3: a timed-stage heal (super stimpak +75) passed as the roll scores like an instant one
	CHECK(std::abs(aiHealItemValue(true, 75, 75, 10, 100) - 0.85f) < 1e-5f);
	// I6: the DU ammo shows the locale's "Depleted Uranium"
	CHECK(game::retailAmmoVariant("50_du") &&
		  string(game::retailAmmoVariant("50_du")) == "Depleted Uranium");
	// W1: L + clamp(P - L, -3, 6), at least 1
	CHECK(retailForceMemberLevel(10, 8) == 8 && retailForceMemberLevel(10, 2) == 7);
	CHECK(retailForceMemberLevel(10, 13) == 13 && retailForceMemberLevel(10, 30) == 16);
	CHECK(retailForceMemberLevel(2, 1) == 1);
	// W2: every count of min..max is reached, evenly
	int seen[5] = {};
	for(int r = 0; r < 32768; r++)
		seen[retailForceMemberCount(2, 4, r)]++;
	CHECK(seen[2] > 10000 && seen[3] > 10000 && seen[4] > 10000);
	CHECK(retailForceMemberCount(0, 0, 32767) == 0);
	// W3: a zero-weight landscape is never picked; an all-zero list picks none
	vector<Pair<int>> lands = {{0, 0}, {5, 3}, {9, 0}, {6, 1}};
	for(int r = 0; r < 64; r++) {
		int li = retailLandscapePick(lands, 42, r);
		CHECK(li == (r % 4 < 3 ? 5 : 6));
	}
	CHECK(retailLandscapePick(vector<Pair<int>>{{3, 0}}, 42, 0) == -1);
	// W4: December shows months/12 (DEC); every month its own picture
	for(int m = 1; m <= 12; m++)
		CHECK(retailMonthImageIndex(m) == m);
	// W5: a world-map save's faces follow the stored HP
	SaveHeader h;
	h.on_world_map = true;
	h.faces = {"a", "b"};
	h.face_hp = {20.0f, 0.0f};
	CHECK(saveFaceTint(h, 0).g > 0.9f && saveFaceTint(h, 1).g < 0.5f);
	g_passed++; printf("  PASS\n"); }

static void testBugfixAiRetailBugsA1toA12() {
	printf("Testing bugfix AI A1-A12 (reaction fire, cover picker, flee bumps, targets, weapons)...\n");
	using namespace game;
	using M = AIAttackMove;
	auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
	// A1: reaction fire arms with AP left at the turn end (retail: AP / max AP > 1, never)
	CHECK(aiReactionFireArms(true, 4.0f) && !aiReactionFireArms(true, 0.5f));
	CHECK(aiReactionFireStep(4.0f, true, true, true, true, 0) == AiReactionFire::fire);
	CHECK(aiReactionFireStep(0.9f, true, true, true, true, 0) == AiReactionFire::disarm);
	// A3: x-centring when the target lies along z (retail never centred x)
	{
		float unit[3] = {0, 0, 0}, target[3] = {0, 0, 30}, out[3];
		AICoverBox box = {{-2, 0, 9}, {2, 2, 11}};
		CHECK(aiPickCoverSpot(unit, 1.0f, target, M::approach, &box, 1, out));
		CHECK(near(out[0], 0.0f) && near(out[2], 9.0f - 0.25f));
	}
	// A3: back-off cover near the unit but away from the target qualifies (retail: it had to be
	// at least as far from the unit as the target)
	{
		float unit[3] = {0, 0, 0}, target[3] = {30, 0, 0}, out[3];
		AICoverBox box = {{-6, 0, -1}, {-4, 2, 1}};
		CHECK(aiPickCoverSpot(unit, 1.0f, target, M::back_off, &box, 1, out));
		CHECK(near(out[0], -6.0f - 0.25f));
		// mode 7 (cornered) needs cover 20 above the feet
		CHECK(!aiPickCoverSpot(unit, 1.0f, target, M::cornered_cover, &box, 1, out));
		AICoverBox tall = {{-6, 0, -1}, {-4, 25, 1}};
		CHECK(aiPickCoverSpot(unit, 1.0f, target, M::cornered_cover, &tall, 1, out));
	}
	// A4: the "Flee" bumps reach MoveFlee: bump(1.0) = cur + (1 - cur) * pref (Default 0.5)
	{
		AIDemeanourWeights w;
		w.init(AINature::def);
		w.bump(AIDemeanour::move_flee, 1.0f);
		w.sort();
		CHECK(near(w.weight(AIDemeanour::move_flee), 0.6f));
		CHECK(w.top() == AIDemeanour::move_flee);
		// 0x5192e0 gates: 3 repeated moves, no reposition, hurt within 30 s, range / too close
		CHECK(aiCorneredStarts(3, false, 0.2f, 5.0, attack_bad_range));
		CHECK(aiCorneredStarts(4, false, 0.2f, 0.0, attack_too_close));
		CHECK(!aiCorneredStarts(2, false, 0.2f, 5.0, attack_bad_range));
		CHECK(!aiCorneredStarts(3, true, 0.2f, 5.0, attack_bad_range));
		CHECK(!aiCorneredStarts(3, false, 0.0f, 5.0, attack_bad_range));
		CHECK(!aiCorneredStarts(3, false, 0.2f, -1.0, attack_bad_range));
		CHECK(!aiCorneredStarts(3, false, 0.2f, 31.0, attack_bad_range));
		CHECK(!aiCorneredStarts(3, false, 0.2f, 5.0, attack_bad_ap));
		CHECK(aiCorneredStep(false, 1.0) == AICornered::flee);
		CHECK(aiCorneredStep(false, -1.0) == AICornered::flee);
		CHECK(aiCorneredStep(false, 5.0) == AICornered::go_on);
		CHECK(aiCorneredStep(true, 31.0) == AICornered::calm);
		CHECK(aiCorneredStep(true, -1.0) == AICornered::go_on);
	}
	// A5: overrideFlee (MoveFlee 20) puts MoveFlee on top
	{
		AIDemeanourWeights w;
		w.init(AINature::def);
		w.onEvent(AIEvent::override_flee);
		CHECK(w.top() == AIDemeanour::move_flee && near(w.weight(AIDemeanour::move_flee), 1.0f));
	}
	// A7 / A8: a Kill Unit / Kill Player target scores whatever its alignment
	CHECK(aiTargetScore(5.0f, 0, 0.0f, false, true) == 0.0f);
	CHECK(aiTargetScore(5.0f, 0, 0.0f, true, true) > 10.0f);
	CHECK(aiTargetScore(5.0f, 10, 0.0f, true, true) > 9.0f);
	// A9 / A10: no controller event, no Attack floor (so no target drop either)
	CHECK(!aiAttackFloorActive(false, 0.0, 10, 0));
	CHECK(!aiTargetUpdateDropsTarget(false, 0.9f, false));
	// A11: the best backpack weapon is equipped when its hit chance beats the active one
	CHECK(aiEquipsBackpackWeapon(80.0f, 60.0f) && !aiEquipsBackpackWeapon(50.0f, 80.0f));
	CHECK(aiEquipsBackpackWeapon(30.0f, 0.0f)); // empty active hand (natural attack)
	// A12: the full hit chance ranks (no byte rounding)
	CHECK(aiEquipsBackpackWeapon(60.4f, 60.2f));
	g_passed++;
	printf("  PASS\n");
}

int main() {
	printf("Running FreeFT unit tests...\n");
	testGridOutOfBounds();
	testEntityMapDegenerateBBox();
	testProjectileAndImpactMath();
	testNaviMapPathfinding();
	testCritAndFumbleTables();
	testPerksVehiclesAndWorldMap();
	testRetailCombatRules();
	testRetailCampaignGraph();
	testRetailKeys();
	testCombatText();
	testRetailCharacterRules();
	testRetailWeaponModes();
	testRetailConversionMapping();
	testRetailMedia();
	testMpServerOptions();
	testRetailTimedEffects();
	testCombat3Rules();
	testMpStoreTeamsAndKits();
	testRetailBattleMusic();
	testRetailTrapsOverdoseBooks();
	testRetailTeamActions();
	testStandaloneTutorials();
	testStatusMessageFlow();
	testMissionMinimaps();
	testRetailUiLabels();
	testRetailMeasuredHitChance();
	testRetailBreakables();
	testRetailKillXP();
	testCombat5RetailRound2();
	testRetailPrefabs();
	testRetailMessageGate();
	testRetailBarterRules();
	testRetailSpriteColors();
	testRetailEntColors();
	testRules6RetailRound3();
	testFinalVehicleRepair();
	testFinalMpCharCreateRules();
	testAi7NpcRetailSkills();
	testAi7NaturalHealingOverdose();
	testAi7AggressionFleeGate();
	testAi7BeaconTrapKind();
	testAi7NpcRetailTraits();
	testWorld7WorldMapAndVehicles();
	testCombat7RetailTerms();
	testUi8RetailBitmapFont();
	testRules8NaturalHealInjuries();
	testUi9LeaderDeathFailure();
	testMp9RetailMpRules();
	testSave9SaveHeader();
	testLast10RetailTerms();
	testArt9RetailActorSprites();
	testAi9DemeanourWeights();
	testAi10DemeanourBodies();
	testBurst9RetailBurstRules();
	testWorld9BloodFx();
	testWorld9Ladders();
	testRules9BinaryAnswers();
	testWorld10RetailWorld();
	testCombat10Rules();
	testAi11ControllerMoves();
	testMp10SneakSkillsXp();
	testItems9ItemStateAndHands();
	testMp11StealRepairLevelUp();
	testCombat10HandAttackOrder();
	testAi12TargetWeaponsHealing();
	testLight11RetailLightModel();
	testLight11RepairXpFlag();
	testUi10RetailAmmoVariant();
	testVeh12RetailDamageRamPlacement();
	testPolish12ClockAndLights();
	testPolish12MarkupColors();
	testMp11RecruitKit();
	testMp12ClockScreensSteal();
	testAi13WeaponsZoneDrift();
	testAi14AlignmentCanUse();
	testMisc13TraceRamPlacementScience();
	testItems14RetailUseChecks();
	testMp13RecruitPrices();
	testAi15AttackCheckHandSwap();
	testMp14ConnectingGate();
	testAi16SentryKickFlags();
	testSp16RamHandsPlacement();
	testMp15NetConfigSayRaces();
	testVeh17RetailArrivalPlacement();
	testCamp16SpecialMarkersConnectDots();
	testCamp17KeptMapsUnknownLocations();
	testAi17SentryLeftovers();
	testBlk2LadderLandings();
	testBlk3SaveListPictures();
	testBlk1MpEffectsTraps();
	testFin18SayVisibility();
	testFin19aListSpawnedArrival();
	testFin19bSentrySave();
	testFin20AttackCommandOpenMission();
	testBin5WheelAndMpHeal();
	testWf22TauntsEncounterPlayers();
	testFin21AttackCommandRunApMessage();
	testFin22EncounterTeams();
	testFin22AltMoveReserve();
	testFin22MpReviewSheet();
	testFin23MoveStepAP();
	testFin23SkillCap();
	testFin23ReviewSheetLayout();
	testUi24MpSkillsPortrait();
	testUi24CharCreateLayout();
	testUi24EffectiveSkillNoCap();
	testUi25SheetTextAndChrTags();
	testFin24AITurnAndClimb();
	testUi26ChrDialogAndPremadeSpecial();
	testUi26RetailFontMetrics();
	testFin25ClimbCommandsCursor();
	testFin26CommandQueueDelay();
	testFin27ArmourSentryCommands();
	testUi27CreatorTraitSpecial();
	testUi27ChrListAndTextCentring();
	testFin28CommandedTargetOverwatch();
	testMp29SentryOverwatchMp();
	testMp30IndividualTurnGroups();
	testBugfixCharacterRules();
	testBugfixAiAttackAndSentry();
	testBugfixAiKickTauntsWaypoints();
	testBugfixCombatStatusPenalty();
	testBugfixBfwItemsWorldMap();
	testBugfixAiRetailBugsA1toA12();

	testBugfixUiText();
	testBugfixEngineData();
	printf("FreeFT unit tests finished: %d passed, %d failed.\n", g_passed, g_failed);
	return g_failed == 0 ? 0 : 1;
}

