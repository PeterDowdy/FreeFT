// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/vehicle.h"

#include <algorithm>
#include <cmath>
#include <fwk/math/rotation.h>

namespace game {

namespace {

constexpr int kMaxTrunkEntries = 256;
constexpr int kMaxSeatEntries = 32;

string toLowerAscii(const string &input) {
	string out = input;
	for(char &c : out) {
		if(c >= 'A' && c <= 'Z')
			c = char(c - 'A' + 'a');
	}
	return out;
}

} // namespace

// Seats and turrets per retail entities/vehicles/*.ent (passengers; only the Tank has a gunner
// and turret, vehicletankturret.ent). Other values are FreeFT's.
const vector<VehicleSpec> &VehicleSpec::allSpecs() {
	static const vector<VehicleSpec> s_specs = {
		{
			"Buggy",
			"Dune Buggy",
			160,
			80.0f,
			1,
			58.0f,
			2.60f,
			150.0f,
			false,
			0,
			1,
			float3(14.0f, 10.0f, 18.0f),
			"vehicles/buggy",
			4,
			0.25f,
		},
		{
			"Scouter",
			"Scout Car",
			200,
			100.0f,
			1,
			52.0f,
			2.30f,
			200.0f,
			false,
			0,
			1,
			float3(16.0f, 10.0f, 20.0f),
			"vehicles/scouter",
			6,
			0.30f,
		},
		{
			"Hummer",
			"Brotherhood Hummer",
			280,
			120.0f,
			6,
			46.0f,
			1.90f,
			350.0f,
			false,
			0,
			2,
			float3(18.0f, 12.0f, 24.0f),
			"vehicles/hummer",
			8,
			0.40f,
		},
		{
			"APC",
			"Armored Personnel Carrier",
			450,
			150.0f,
			7,
			40.0f,
			1.45f,
			500.0f,
			false,
			0,
			4,
			float3(22.0f, 16.0f, 30.0f),
			"vehicles/apc",
			14,
			0.55f,
		},
		{
			"Tank",
			"Sherman Tank",
			700,
			140.0f,
			3,
			32.0f,
			1.05f,
			300.0f,
			true,
			12,
			1,
			float3(24.0f, 16.0f, 32.0f),
			"vehicles/tank",
			20,
			0.70f,
		},
		{
			"NukeAPC",
			"Nuclear APC",
			600,
			250.0f,
			2,
			42.0f,
			1.40f,
			600.0f,
			false,
			0,
			2,
			float3(22.0f, 16.0f, 30.0f),
			"vehicles/nuke_apc",
			18,
			0.65f,
		},
	};
	return s_specs;
}

string VehicleSpec::canonicalType(const string &name) {
	string lo = toLowerAscii(name);
	if(lo.find("nuke") != string::npos || lo.find("nuclear") != string::npos)
		return "NukeAPC";
	if(lo.find("tank") != string::npos || lo.find("sherman") != string::npos)
		return "Tank";
	if(lo.find("apc") != string::npos || lo.find("armored") != string::npos)
		return "APC";
	if(lo.find("buggy") != string::npos)
		return "Buggy";
	if(lo.find("scout") != string::npos)
		return "Scouter";
	if(lo.find("hummer") != string::npos || lo.find("humvee") != string::npos)
		return "Hummer";
	return "Hummer";
}

const VehicleSpec &VehicleSpec::forType(const string &type) {
	string canon = canonicalType(type);
	const auto &specs = allSpecs();
	for(const auto &sp : specs) {
		if(sp.id == canon)
			return sp;
	}
	return specs[2]; // Hummer fallback
}

VehicleInstance::VehicleInstance() { initFromType("Hummer"); }

VehicleInstance::VehicleInstance(const string &vehicle_type, int vehicle_id,
								 const float3 &spawn_pos, float spawn_angle, int faction)
	: id(vehicle_id), pos(spawn_pos), angle(normalizeAngle(spawn_angle)),
	  turret_angle(normalizeAngle(spawn_angle)), faction_id(faction) {
	initFromType(vehicle_type);
}

VehicleInstance::VehicleInstance(CXmlNode node) { load(node); }

VehicleInstance::VehicleInstance(MemoryStream &sr) { load(sr); }

void VehicleInstance::initFromType(const string &vehicle_type) {
	const auto &sp = VehicleSpec::forType(vehicle_type);
	type = sp.id;
	max_hp = sp.max_hp;
	hp = sp.max_hp;
	max_fuel = sp.max_fuel;
	fuel = sp.max_fuel;
	max_cannon_ammo = sp.max_cannon_ammo;
	cannon_ammo = sp.max_cannon_ammo;
	speed = 0.0f;
	destroyed = false;
	seats.assign(sp.seat_capacity, EntityRef());
}

const VehicleSpec &VehicleInstance::spec() const { return VehicleSpec::forType(type); }

void VehicleInstance::steerAndDrive(float dt, float3 target_pos, int pilot_skill) {
	if(dt <= 0.0f)
		return;

	const auto &sp = spec();
	if(destroyed) {
		float decel = sp.max_speed * 2.5f;
		speed = max(0.0f, speed - decel * dt);
		return;
	}

	float clamped_skill = clamp(float(pilot_skill), 0.0f, 200.0f);
	float speed_scale = 0.75f + clamped_skill * 0.0025f; // 0.75x at 0, 1.0x at 100, 1.25x at 200
	float turn_scale = 0.80f + clamped_skill * 0.0020f;  // 0.80x at 0, 1.0x at 100, 1.20x at 200

	float eff_max_speed = sp.max_speed * speed_scale;
	float eff_turn_rate = sp.turn_rate * turn_scale;

	float2 delta(target_pos.x - pos.x, target_pos.z - pos.z);
	float dist = length(delta);

	if(dist < 0.005f) {
		float decel = eff_max_speed * 2.5f;
		speed = max(0.0f, speed - decel * dt);
		return;
	}

	float desired_angle = vectorToAngle(delta / dist);
	angle = normalizeAngle(blendAngles(angle, desired_angle, eff_turn_rate * dt));

	float ang_err = angleDistance(angle, desired_angle);
	float turn_slowdown = clamp(1.0f - (ang_err / pi) * 0.70f, 0.25f, 1.0f);
	float brake_dist = max(4.0f, eff_max_speed * 0.35f);
	float approach_factor = clamp(dist / brake_dist, 0.15f, 1.0f);
	float target_speed = eff_max_speed * turn_slowdown * approach_factor;

	float accel = eff_max_speed * 1.5f;
	float decel = eff_max_speed * 2.5f;
	if(speed < target_speed)
		speed = min(target_speed, speed + accel * dt);
	else
		speed = max(target_speed, speed - decel * dt);

	float2 forward = angleToVector(angle);
	float step = min(speed * dt, dist);
	pos.x += forward.x * step;
	pos.z += forward.y * step;

	// Retail vehicles have no fuel (vehicle .ent files carry no fuel field)

	if(!sp.has_turret)
		turret_angle = angle;
}

FBox VehicleInstance::boundingBox() const {
	const float3 &sz = spec().hull_size;
	float hx = sz.x * 0.5f;
	float hz = sz.z * 0.5f;
	float c = std::abs(std::cos(angle));
	float s = std::abs(std::sin(angle));
	float ex = hx * c + hz * s;
	float ez = hx * s + hz * c;
	return FBox(float3(pos.x - ex, pos.y, pos.z - ez),
				float3(pos.x + ex, pos.y + sz.y, pos.z + ez));
}

bool VehicleInstance::overlaps(const FBox &box) const {
	return areOverlapping(boundingBox(), box);
}

int VehicleInstance::seatOf(EntityRef actor) const {
	if(!actor.isValid())
		return -1;
	for(int i = 0; i < (int)seats.size(); i++) {
		if(seats[i] == actor)
			return i;
	}
	return -1;
}

int VehicleInstance::occupantCount() const {
	int count = 0;
	for(const auto &ref : seats) {
		if(ref.isValid())
			count++;
	}
	return count;
}

bool VehicleInstance::hasDriver() const { return !seats.empty() && seats[0].isValid(); }

bool VehicleInstance::hasGunner() const {
	return spec().has_turret && seats.size() >= 2 && seats[1].isValid();
}

bool VehicleInstance::board(EntityRef actor, int &out_seat) {
	out_seat = -1;
	if(destroyed || !actor.isValid())
		return false;

	int cap = spec().seat_capacity;
	if((int)seats.size() < cap)
		seats.resize(cap, EntityRef());

	int existing = seatOf(actor);
	if(existing != -1) {
		out_seat = existing;
		return true;
	}

	for(int i = 0; i < cap; i++) {
		if(!seats[i].isValid()) {
			seats[i] = actor;
			out_seat = i;
			return true;
		}
	}
	return false;
}

bool VehicleInstance::disembark(EntityRef actor) {
	int idx = seatOf(actor);
	if(idx == -1)
		return false;
	seats[idx] = EntityRef();
	return true;
}

bool VehicleInstance::canFireFromPort(EntityRef actor) const {
	if(destroyed || !actor.isValid())
		return false;
	int idx = seatOf(actor);
	if(idx <= 0)
		return false; // Driver (seat 0) or not aboard

	const auto &sp = spec();
	if(sp.firing_ports <= 0)
		return false;

	int first_port_seat = sp.has_turret ? 2 : 1;
	return idx >= first_port_seat && (idx - first_port_seat) < sp.firing_ports;
}

void VehicleInstance::aimTurretAt(float3 target_pos, float dt) {
	if(destroyed || dt <= 0.0f)
		return;
	const auto &sp = spec();
	if(!sp.has_turret)
		return;

	float2 dir(target_pos.x - pos.x, target_pos.z - pos.z);
	float len = length(dir);
	if(len < big_epsilon)
		return;

	float desired = vectorToAngle(dir / len);
	float turret_rate = sp.turn_rate * 2.0f;
	turret_angle = normalizeAngle(blendAngles(turret_angle, desired, turret_rate * dt));
}

float VehicleInstance::trunkWeight() const {
	double total = 0.0;
	for(const auto &item : trunk) {
		if(item.count > 0 && item.unit_weight > 0.0f)
			total += double(item.count) * double(item.unit_weight);
	}
	return float(total);
}

float VehicleInstance::trunkCapacity() const { return spec().trunk_weight_limit; }

bool VehicleInstance::addTrunkItem(const string &proto_id, int count, float unit_weight) {
	if(proto_id.empty() || count <= 0 || unit_weight < 0.0f)
		return false;

	double added_weight = double(count) * double(unit_weight);
	if(double(trunkWeight()) + added_weight > double(trunkCapacity()) + 0.001)
		return false;

	for(auto &item : trunk) {
		if(item.proto_id == proto_id && std::abs(item.unit_weight - unit_weight) < 0.001f) {
			item.count += count;
			return true;
		}
	}

	if((int)trunk.size() >= kMaxTrunkEntries)
		return false;

	trunk.push_back(VehicleTrunkItem{proto_id, count, unit_weight});
	return true;
}

bool VehicleInstance::removeTrunkItem(int idx, int count, string &out_proto_id) {
	if(idx < 0 || idx >= (int)trunk.size() || count <= 0)
		return false;
	if(trunk[idx].count < count)
		return false;

	out_proto_id = trunk[idx].proto_id;
	trunk[idx].count -= count;
	if(trunk[idx].count <= 0)
		trunk.erase(trunk.begin() + idx);
	return true;
}

int VehicleInstance::takeHullDamage(int raw_dmg, bool is_explosive) {
	if(raw_dmg <= 0)
		return 0;
	if(destroyed)
		return raw_dmg;

	const auto &sp = spec();
	int eff_dt = is_explosive ? (sp.armor_dt / 2) : sp.armor_dt;
	float eff_dr = is_explosive ? (sp.armor_dr * 0.75f) : sp.armor_dr;

	int after_dt = max(0, raw_dmg - eff_dt);
	int hull_dmg = int(std::round(float(after_dt) * (1.0f - eff_dr)));
	if(after_dt > 0 && hull_dmg == 0)
		hull_dmg = 1;

	if(hull_dmg < hp) {
		hp -= hull_dmg;
		int spall_dmg = is_explosive ? int(std::round(float(hull_dmg) * 0.15f)) : 0;
		return min(raw_dmg, spall_dmg);
	}

	int overflow = hull_dmg - hp;
	hp = 0;
	destroyed = true;
	speed = 0.0f;

	int blast_dmg = is_explosive ? int(std::round(float(raw_dmg) * 0.25f)) : 0;
	return min(raw_dmg, overflow + blast_dmg);
}

XmlNode VehicleInstance::save(XmlNode parent) const {
	auto node = parent.addChild("vehicle");
	node.addAttrib("id", id);
	node.addAttrib("type", node.own(type));
	node.addAttrib("pos", pos);
	if(angle != 0.0f)
		node.addAttrib("angle", angle);
	if(turret_angle != 0.0f)
		node.addAttrib("turret_angle", turret_angle);
	if(speed != 0.0f)
		node.addAttrib("speed", speed);
	node.addAttrib("hp", hp);
	node.addAttrib("max_hp", max_hp);
	node.addAttrib("fuel", fuel);
	node.addAttrib("max_fuel", max_fuel);
	if(max_cannon_ammo > 0 || cannon_ammo > 0) {
		node.addAttrib("cannon_ammo", cannon_ammo);
		node.addAttrib("max_cannon_ammo", max_cannon_ammo);
	}
	if(faction_id != 0)
		node.addAttrib("faction_id", faction_id);
	if(destroyed)
		node.addAttrib("destroyed", 1);

	if(!trunk.empty()) {
		auto trunk_node = node.addChild("trunk");
		for(const auto &item : trunk) {
			auto item_node = trunk_node.addChild("item");
			item_node.addAttrib("proto_id", trunk_node.own(item.proto_id));
			if(item.count != 1)
				item_node.addAttrib("count", item.count);
			if(std::abs(item.unit_weight - 1.0f) > 0.0001f)
				item_node.addAttrib("unit_weight", item.unit_weight);
		}
	}

	return node;
}

void VehicleInstance::load(CXmlNode node) {
	if(!node) {
		initFromType("Hummer");
		return;
	}

	string raw_type = string(node.tryAttrib("type", "Hummer"));
	initFromType(raw_type);

	id = node.tryAttrib<int>("id", 0);
	pos = node.tryAttrib<float3>("pos", float3(0.0f, 0.0f, 0.0f));
	angle = normalizeAngle(node.tryAttrib<float>("angle", 0.0f));
	turret_angle = normalizeAngle(node.tryAttrib<float>("turret_angle", angle));
	speed = max(0.0f, node.tryAttrib<float>("speed", 0.0f));
	max_hp = max(1, node.tryAttrib<int>("max_hp", max_hp));
	hp = clamp(node.tryAttrib<int>("hp", max_hp), 0, max_hp);
	max_fuel = max(0.0f, node.tryAttrib<float>("max_fuel", max_fuel));
	fuel = clamp(node.tryAttrib<float>("fuel", max_fuel), 0.0f, max_fuel);
	max_cannon_ammo = max(0, node.tryAttrib<int>("max_cannon_ammo", max_cannon_ammo));
	cannon_ammo = clamp(node.tryAttrib<int>("cannon_ammo", max_cannon_ammo), 0, max_cannon_ammo);
	faction_id = node.tryAttrib<int>("faction_id", 0);
	destroyed = (node.tryAttrib<int>("destroyed", 0) != 0) || (hp <= 0);
	if(destroyed) {
		hp = 0;
		speed = 0.0f;
	}

	trunk.clear();
	if(auto trunk_node = node.child("trunk")) {
		auto child = trunk_node.child("item");
		while(child && (int)trunk.size() < kMaxTrunkEntries) {
			string pid = string(child.tryAttrib("proto_id", ""));
			int cnt = child.tryAttrib<int>("count", 1);
			float wt = child.tryAttrib<float>("unit_weight", 1.0f);
			if(!pid.empty() && cnt > 0 && wt >= 0.0f)
				trunk.push_back(VehicleTrunkItem{pid, cnt, wt});
			child = child.sibling("item");
		}
	}
}

void VehicleInstance::save(MemoryStream &sr) const {
	sr << id << type << pos << angle << turret_angle << speed << hp << max_hp << fuel << max_fuel
	   << cannon_ammo << max_cannon_ammo << faction_id << destroyed;

	int seat_count = (int)seats.size();
	encodeInt(sr, seat_count);
	for(const auto &ref : seats)
		ref.save(sr);

	int trunk_count = (int)trunk.size();
	encodeInt(sr, trunk_count);
	for(const auto &item : trunk) {
		sr << item.proto_id;
		encodeInt(sr, item.count);
		sr << item.unit_weight;
	}
}

void VehicleInstance::load(MemoryStream &sr) {
	sr >> id >> type >> pos >> angle >> turret_angle >> speed >> hp >> max_hp >> fuel >> max_fuel >>
		cannon_ammo >> max_cannon_ammo >> faction_id >> destroyed;

	int seat_count = decodeInt(sr);
	ASSERT(seat_count >= 0 && seat_count <= kMaxSeatEntries);
	seats.clear();
	seats.resize(seat_count);
	for(int i = 0; i < seat_count; i++)
		seats[i].load(sr);

	int trunk_count = decodeInt(sr);
	ASSERT(trunk_count >= 0 && trunk_count <= kMaxTrunkEntries);
	trunk.clear();
	trunk.reserve(trunk_count);
	for(int i = 0; i < trunk_count; i++) {
		VehicleTrunkItem item;
		sr >> item.proto_id;
		item.count = decodeInt(sr);
		sr >> item.unit_weight;
		trunk.push_back(std::move(item));
	}
}

}
