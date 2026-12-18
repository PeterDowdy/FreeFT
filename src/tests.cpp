// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "base.h"
#include "game/chr_format.h"
#include "game/crit_table.h"
#include "game/entity.h"
#include "game/entity_map.h"
#include "game/impact.h"
#include "game/mp_options.h"
#include "game/perks.h"
#include "game/projectile.h"
#include "game/retail_media.h"
#include "game/sprite.h"
#include "game/tile_map.h"
#include "game/vehicle.h"
#include "game/world_map.h"
#include "grid.h"
#include "navi_heightmap.h"
#include "navi_map.h"
#include "net/server.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fwk/io/file_stream.h>
#include <fwk/io/memory_stream.h>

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

void testPerksVehiclesAndWorldMap() {
	printf("[TEST] PerkDatabase (107 perks, 22 traits), VehicleInstance & WorldFogOfWar...\n");

	// 1. PerkDatabase verification
	auto &pdb = PerkDatabase::instance();
	CHECK(pdb.allPerks().size() >= 100);
	CHECK(pdb.allTraits().size() == 22);
	CHECK(pdb.findPerk("Sniper") != nullptr);
	CHECK(pdb.findPerk("Cautious Nature") != nullptr);
	CHECK(pdb.findPerk("Road Warrior") != nullptr);
	CHECK(pdb.findTrait("Fast Shot") != nullptr);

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
	CHECK(loaded.lightingHour() == 23);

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
	CHECK(hm04 && hm04->special[0] == 6 && hm04->special[1] == 8 && hm04->hp_bonus == 24);
	CHECK(hm04->weapon_id == "sniper_rifle" && hm04->armour_id == "metal");
	CHECK(!hm04->perks.empty() && hm04->perks[0] == "awareness");
	CustomSoldierDef renamed = *hm04;
	renamed.name = "Farsight";
	renamed.hp_bonus = 0;
	renamed.weapon_id = "pistol_9mm";
	CHECK(findPremade(renamed) == hm04);
	renamed.special[0]++;
	CHECK(findPremade(renamed) == nullptr);
	CHECK(soldierMaxHitPoints(*hm04) == 15 + 6 + 12 + 24);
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
	testRetailMedia();
	testMpServerOptions();

	printf("FreeFT unit tests finished: %d passed, %d failed.\n", g_passed, g_failed);
	return g_failed == 0 ? 0 : 1;
}
