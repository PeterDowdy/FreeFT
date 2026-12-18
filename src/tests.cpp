// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "base.h"
#include "game/character_rules.h"
#include "game/crit_table.h"
#include "game/entity.h"
#include "game/entity_map.h"
#include "game/impact.h"
#include "game/perks.h"
#include "game/projectile.h"
#include "game/single_player_mode.h"
#include "game/sprite.h"
#include "game/tile_map.h"
#include "game/vehicle.h"
#include "game/world_map.h"
#include "grid.h"
#include "navi_heightmap.h"
#include "navi_map.h"
#include "sys/retail_keys.h"
#include "game/combat_text.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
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
	printf("[TEST] Fallout 1.27 6x6 Crit Table & Fumble Table (Better Criticals, Heavy Handed, "
		   "Jinxed)...\n");

	// Representative rolls for each of the 6 severity tiers (0..5)
	static constexpr int kTierRolls[kCritTierCount] = {5, 25, 45, 65, 85, 98};

	// Verify all 36 cells (6 zones x 6 tiers) via both critTableEntry and rollCritTable
	for(int zone = 0; zone < kCritZoneCount; zone++) {
		float prev_dmg = 0.0f;
		float prev_bypass = -1.0f;
		for(int tier = 0; tier < kCritTierCount; tier++) {
			const CritResult &cell = critTableEntry(zone, tier);
			CritResult rolled = rollCritTable(zone, kTierRolls[tier], 0, false);

			CHECK_NEAR(rolled.dmg_mult, cell.dmg_mult, 1e-5f);
			CHECK_NEAR(rolled.armor_bypass, cell.armor_bypass, 1e-5f);
			CHECK(rolled.knockdown == cell.knockdown);
			CHECK(rolled.knockout == cell.knockout);
			CHECK(rolled.blind == cell.blind);
			CHECK(rolled.cripple_arm == cell.cripple_arm);
			CHECK(rolled.cripple_leg == cell.cripple_leg);
			CHECK(rolled.instant_kill == cell.instant_kill);
			CHECK(cell.desc != nullptr && cell.desc[0] != '\0');

			// Monotonic escalation within each zone
			CHECK(cell.dmg_mult >= 1.5f);
			CHECK(cell.dmg_mult >= prev_dmg);
			CHECK(cell.armor_bypass >= 0.0f && cell.armor_bypass <= 1.0f);
			CHECK(cell.armor_bypass >= prev_bypass);
			prev_dmg = cell.dmg_mult;
			prev_bypass = cell.armor_bypass;
		}
	}

	// Zone-specific hallmark effects
	CHECK(critTableEntry(0, 5).instant_kill); // Torso T5
	CHECK(critTableEntry(1, 2).knockout);     // Head T2
	CHECK(critTableEntry(1, 5).instant_kill); // Head T5
	for(int tier = 0; tier < kCritTierCount; tier++)
		CHECK(critTableEntry(2, tier).blind); // Eyes T0..T5 always blind
	CHECK(critTableEntry(2, 5).instant_kill); // Eyes T5
	for(int tier = 1; tier < kCritTierCount; tier++)
		CHECK(critTableEntry(3, tier).cripple_arm); // Arms T1..T5 cripple arm
	for(int tier = 1; tier < kCritTierCount; tier++) {
		CHECK(critTableEntry(4, tier).cripple_leg); // Legs T1..T5 cripple leg
		CHECK(critTableEntry(4, tier).knockdown);   // Legs T1..T5 knockdown
	}
	CHECK(critTableEntry(5, 1).knockdown);    // Groin T1 knockdown
	CHECK(critTableEntry(5, 3).knockout);     // Groin T3 knockout
	CHECK(critTableEntry(5, 5).instant_kill); // Groin T5 instant kill

	// Better Criticals (+20/rank) shifts severity upward
	CHECK(critRollToTier(50, 0, false) == 2);
	CHECK(critRollToTier(50, 1, false) == 3);
	CHECK(critRollToTier(50, 2, false) == 4);
	CHECK(critRollToTier(75, 0, false) == 3);
	CHECK(critRollToTier(75, 1, false) == 5);
	CritResult bc_head = rollCritTable(1, 75, 1, false);
	CHECK(bc_head.instant_kill);

	// Heavy Handed (-30) shifts severity downward and caps maximum severity without Better Criticals
	CHECK(critRollToTier(50, 0, true) == 1);
	CHECK(critRollToTier(20, 0, true) == 0);
	CHECK(critRollToTier(100, 0, true) == 3);
	CritResult hh_head = rollCritTable(1, 100, 0, true);
	CHECK(!hh_head.instant_kill);
	// Better Criticals rank 2 (+40) overcomes Heavy Handed (-30)
	CHECK(critRollToTier(90, 2, true) == 5);

	// Out-of-range clamping safety
	CHECK(critTableEntry(-5, -2).desc[0] != '\0');
	CHECK(critTableEntry(99, 99).desc[0] != '\0');

	// Critical Miss (Fumble) Table: verify all 6 outcomes
	FumbleResult f0 = rollFumbleTable(5, false);
	CHECK(f0.lose_turn && !f0.lose_ammo && !f0.drop_weapon && !f0.weapon_jam && !f0.self_hit);
	CHECK(f0.desc != nullptr && f0.desc[0] != '\0');

	FumbleResult f1 = rollFumbleTable(25, false);
	CHECK(f1.lose_turn && f1.lose_ammo && !f1.drop_weapon && !f1.weapon_jam && !f1.self_hit);

	FumbleResult f2 = rollFumbleTable(45, false);
	CHECK(f2.lose_turn && f2.drop_weapon && !f2.lose_ammo && !f2.weapon_jam && !f2.self_hit);

	FumbleResult f3 = rollFumbleTable(65, false);
	CHECK(f3.lose_turn && f3.lose_ammo && f3.weapon_jam && !f3.drop_weapon && !f3.self_hit);

	FumbleResult f4 = rollFumbleTable(85, false);
	CHECK(f4.lose_turn && f4.drop_weapon && f4.lose_ammo && f4.weapon_jam && !f4.self_hit);

	FumbleResult f5 = rollFumbleTable(98, false);
	CHECK(f5.lose_turn && f5.lose_ammo && f5.self_hit);

	// Jinxed (+25) escalates fumble severity
	FumbleResult jinx_mid = rollFumbleTable(45, true); // 45 + 25 = 70 -> weapon_jam + lose_ammo
	CHECK(jinx_mid.weapon_jam && jinx_mid.lose_ammo);
	FumbleResult jinx_high = rollFumbleTable(75, true); // 75 + 25 = 100 -> self_hit
	CHECK(jinx_high.self_hit && jinx_high.lose_ammo);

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
	CHECK(retail::rankIndexForLevel(1) == 1 && retail::rankIndexForLevel(99) == 13);
	CHECK(string(retail::reputationTitle(1001)) == "Savior of the Wasteland");
	CHECK(string(retail::reputationTitle(1000)) == "Guardian of the Wastes");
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
	CHECK(apc.spec().has_turret);
	CHECK(apc.spec().seat_capacity == 6);
	CHECK(apc.spec().firing_ports == 4);
	CHECK(apc.hp == apc.max_hp && apc.hp == 450);

	// Hull DT (14) & DR (0.55) mitigation
	int hp_before = apc.hp;
	int crew_leak_small = apc.takeHullDamage(10, false); // below DT 14 -> 0 damage
	CHECK(crew_leak_small == 0);
	CHECK(apc.hp == hp_before);
	int crew_leak_med = apc.takeHullDamage(54, false); // (54-14)=40, *(1-0.55)=18 hull dmg
	CHECK(crew_leak_med == 0);
	CHECK(apc.hp < hp_before && apc.hp > hp_before - 54);
	CHECK(!apc.destroyed);

	// Seat boarding & firing ports (seat 0 = driver, seat 1 = gunner, seats 2..5 = firing ports)
	EntityRef driver = makeTestEntityRef(1, 101);
	EntityRef gunner = makeTestEntityRef(2, 102);
	EntityRef port1 = makeTestEntityRef(3, 103);
	EntityRef port2 = makeTestEntityRef(4, 104);
	int seat = -1;
	CHECK(apc.board(driver, seat) && seat == 0);
	CHECK(apc.board(gunner, seat) && seat == 1);
	CHECK(apc.board(port1, seat) && seat == 2);
	CHECK(apc.board(port2, seat) && seat == 3);
	CHECK(apc.hasDriver() && apc.hasGunner());
	CHECK(apc.occupantCount() == 4);
	CHECK(!apc.canFireFromPort(driver));
	CHECK(!apc.canFireFromPort(gunner));
	CHECK(apc.canFireFromPort(port1));
	CHECK(apc.canFireFromPort(port2));
	CHECK(apc.disembark(port2));
	CHECK(apc.occupantCount() == 3);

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

	fow.revealAround(float2(0.50f, 0.50f), 0.12f, false);
	float vis_center = fow.sampleVisibility(float2(0.50f, 0.50f));
	float vis_far = fow.sampleVisibility(float2(0.05f, 0.05f));
	CHECK(vis_center > 0.90f);
	CHECK_NEAR(vis_far, 0.0f, 1e-5f);
	CHECK(fow.exploredFraction() > 0.0f);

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

// Retail core/keys.cfg hotkeys (catalogue section 4a)
void testCombatText() {
	printf("[TEST] Retail combat.txt log formats (4g)...\n");
	using namespace game::combat_text;
	Party att{"Stitch", Sex::male}, tgt{"Farsight", Sex::female}, rat{"Rat", Sex::thing};
	CHECK(amountString(0) == "no points of damage");
	CHECK(amountString(1) == "1 point of damage");
	CHECK(amountString(7) == "7 points of damage");
	CHECK(hitVariant(2, 40) == 1 && hitVariant(12, 40) == 2 && hitVariant(30, 40) == 3);
	CHECK(hitLine(att, tgt, 7, 40, "", "") == "Stitch hit Farsight for 7 points of damage.");
	CHECK(hitLine(att, tgt, 7, 40, "head", "") ==
		  "Stitch hit Farsight in the head for 7 points of damage.");
	CHECK(hitLine(att, tgt, 30, 40, "", "") ==
		  "Stitch smacked the living shit out of Farsight doing 30 points of damage.");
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

}

int main() {
	printf("Running FreeFT unit tests...\n");
	testGridOutOfBounds();
	testEntityMapDegenerateBBox();
	testProjectileAndImpactMath();
	testNaviMapPathfinding();
	testCritAndFumbleTables();
	testPerksVehiclesAndWorldMap();
	testRetailKeys();
	testCombatText();
	testRetailCharacterRules();

	printf("FreeFT unit tests finished: %d passed, %d failed.\n", g_passed, g_failed);
	return g_failed == 0 ? 0 : 1;
}
