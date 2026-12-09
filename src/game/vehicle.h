// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/entity.h"

namespace game {

struct VehicleSpec {
	string id;
	string display_name;
	int max_hp = 280;
	float max_fuel = 120.0f;
	int seat_capacity = 4;
	float max_speed = 46.0f;
	float turn_rate = 1.9f;
	float trunk_weight_limit = 350.0f;
	bool has_turret = false;
	int max_cannon_ammo = 0;
	int firing_ports = 2;
	float3 hull_size = float3(18.0f, 12.0f, 24.0f);
	string sprite_hint;
	int armor_dt = 8;
	float armor_dr = 0.40f;

	static const VehicleSpec &forType(const string &type);
	static string canonicalType(const string &name);
	static const vector<VehicleSpec> &allSpecs();
};

struct VehicleTrunkItem {
	string proto_id;
	int count = 1;
	float unit_weight = 1.0f;
};

class VehicleInstance {
  public:
	int id = 0;
	string type;
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	float angle = 0.0f;
	float turret_angle = 0.0f;
	float speed = 0.0f;
	int hp = 0;
	int max_hp = 0;
	float fuel = 0.0f;
	float max_fuel = 0.0f;
	int cannon_ammo = 0;
	int max_cannon_ammo = 0;
	int faction_id = 0;
	// Seat 0 = driver, seat 1 = gunner (for turreted vehicles) or passenger,
	// seats 2..N = firing-port passengers.
	vector<EntityRef> seats;
	vector<VehicleTrunkItem> trunk;
	bool destroyed = false;

	VehicleInstance();
	explicit VehicleInstance(const string &vehicle_type, int vehicle_id = 0,
							 const float3 &spawn_pos = float3(0.0f, 0.0f, 0.0f),
							 float spawn_angle = 0.0f, int faction = 0);
	explicit VehicleInstance(CXmlNode node);
	explicit VehicleInstance(MemoryStream &sr);

	void initFromType(const string &vehicle_type);
	const VehicleSpec &spec() const;

	// Physics & driving: smooth turning, acceleration, fuel consumption, Pilot-scaled handling & speed.
	void steerAndDrive(float dt, float3 target_pos, int pilot_skill);

	// Collision hull (oriented XZ footprint projected to world AABB).
	FBox boundingBox() const;
	bool overlaps(const FBox &box) const;

	// Seats, firing ports & turret aiming.
	bool board(EntityRef actor, int &out_seat);
	bool disembark(EntityRef actor);
	bool canFireFromPort(EntityRef actor) const;
	void aimTurretAt(float3 target_pos, float dt);

	int seatOf(EntityRef actor) const;
	int occupantCount() const;
	bool hasDriver() const;
	bool hasGunner() const;

	// Stacked & weighted trunk.
	float trunkWeight() const;
	float trunkCapacity() const;
	bool addTrunkItem(const string &proto_id, int count, float unit_weight);
	bool removeTrunkItem(int idx, int count, string &out_proto_id);

	// Hull damage & armor absorption: returns remaining damage passed to crew;
	// marks destroyed when hp reaches 0.
	int takeHullDamage(int raw_dmg, bool is_explosive);

	// Serialization.
	XmlNode save(XmlNode parent) const;
	void load(CXmlNode node);
	void save(MemoryStream &sr) const;
	void load(MemoryStream &sr);
};

}
