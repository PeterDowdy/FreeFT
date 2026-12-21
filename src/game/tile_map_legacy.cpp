// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "tile_map.h"

#include "game/retail_formulas.h"
#include "game/faction.h"
#include "game/retail_entities.h"
#include "game/retail_light.h"
#include "game/retail_campaign.h"
#include "game/sprite_colors.h"
#include "game/tile.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <fwk/io/file_stream.h>
#include <fwk/io/file_system.h>
#include <fwk/io/gzip_stream.h>
#include <fwk/io/memory_stream.h>
#include <fwk/io/xml.h>

//#define LOGGING

#ifndef LOGGING
#define printf(...)
#endif

namespace game {

// World start hour of a decompressed .mis <world> (loader 0x4e8900, version > 0x34): byte
// +0x62f ("use start hour") and int +0x630 follow the trigger manager, then the ambient sound
// count (> 0x3a) with its <ambientSound> records, then (> 0x3c) a float and the ambient music
// name ("MX_..."). None if the map does not set the hour.
static Maybe<int> retailMapStartHour(CSpan<char> bytes) {
	std::string_view all(bytes.data(), bytes.size());
	int pos = -1;
	if(auto amb = all.find(std::string_view("<ambientSound>\0", 15)); amb != all.npos)
		pos = int(amb) - 9;
	else if(auto music = all.find("MX_", size_t(max(0, bytes.size() - 4000)));
			music != all.npos)
		pos = int(music) - 17; // the name's length, the float, a zero sound count
	if(pos < 0 || pos + 5 > bytes.size() || bytes[pos] != 1)
		return none;
	i32 hour;
	memcpy(&hour, bytes.data() + pos + 1, 4);
	if(hour < -1 || hour > 23)
		return none;
	return hour;
}

Ex<void> TileMap::legacyConvert(Stream &sr, FileStream &sr_out, Str map_name) {
	ASSERT(sr.isLoading());

	EXPECT(sr.loadSignature({"<world>\0", 8}));
	u16 type;
	char dummy;

	i32 size1, size2;
	sr.unpack(type, dummy, size1, size2);
	//printf("unc size: %d type: %x\n", size1, (int)type);

	vector<char> bytes;
	{
		auto gz_stream = EX_PASS(GzipStream::decompressor(sr, sr.size() - sr.pos()));
		bytes = EX_PASS(gz_stream.decompress());
	}

	int map_manager = -1;
	for(int n = 0; n < (int)bytes.size(); n++)
		if(memcmp(bytes.data() + n, "<mapManager>", 13) == 0) {
			map_manager = n;
			break;
		}

	// Pip-Boy MAP (briefing) image: the first <zar> after the <mph> header, written next to
	// the map as <mission>.pmap.zar when the mission has <mnob> intel markers (the same rule
	// as tools/extract_mission_minimaps.py, whose marker list is data/mission_minimaps.xml)
	if(map_manager > 0) {
		Str all(bytes.data(), map_manager);
		auto zar = all.find(Str("<zar>\0", 6));
		auto mph = all.find(Str("<mph>\0", 6));
		auto mnob = Str(bytes.data(), bytes.size()).find(Str("<mnob>\0", 7));
		if(zar != -1 && zar <= 4096 && mph != -1 && mnob != -1) {
			string out_path = sr_out.name();
			string lo_path = toLower(out_path);
			if(lo_path.ends_with(".xml")) {
				auto slash = out_path.rfind('/');
				string dir = slash == string::npos ? string() : out_path.substr(0, slash + 1);
				string stem = toLower(out_path.substr(dir.size(), out_path.size() - dir.size() - 4));
				vector<char> image(bytes.begin() + zar, bytes.begin() + map_manager);
				if(auto ret = saveFile(dir + stem + ".pmap.zar", image); !ret)
					ret.error().print();
			}
		}
	}

	// <mapManager> header lighting (world7): after "50\0", three float triples - colour A,
	// colour B and a direction (unit vector). BOS.exe keeps 9 contiguous floats at the world's
	// +0x61 (sun colour, 0x4f2e40), +0x6d (ambient) and +0x79 (sun direction); the file order
	// presumably matches. The colours are the editor's initial values: the time of day (0x4f2770)
	// overwrites both at map start, so the rules use only the direction (<retail_lighting>).
	float mis_light[9] = {};
	bool has_mis_light = map_manager > 0 && map_manager + 16 + 36 <= (int)bytes.size() &&
						 memcmp(bytes.data() + map_manager + 13, "50\0", 3) == 0;
	if(has_mis_light)
		memcpy(mis_light, bytes.data() + map_manager + 16, sizeof(mis_light));

	vector<Tile> tiles;
	TileMap out;
	int3 box_min(INT_MAX, INT_MAX, INT_MAX);
	// Retail exit grid: floor tiles carrying the editor's "Exit" flag (0x100 in the instance
	// flags; BOS.exe editor command 0x41b680 sets it)
	struct ExitTile {
		int3 pos, size;
	};
	vector<ExitTile> exit_tiles;
	int3 box_max(INT_MIN, INT_MIN, INT_MIN);
	vector<int3> climbable_tiles; // retail "Climbable" instances (min corners, map space)

	{
		ASSERT(map_manager != -1);
		int offset = map_manager + 13;
		MemoryStream dsr(cspan(bytes.data() + offset, bytes.size() - offset));

		struct Header {
			u16 type;
			char temp[49];
			int something[3];
		} __attribute__((packed));
		Header header;
		dsr.loadData(asPod(header));

		int proto_count = 0, zero;
		dsr >> proto_count >> zero;
		proto_count--;

		vector<string> names;
		for(int n = 0; n < proto_count; n++) {
			int len = 0;
			char name[1024];
			dsr >> len;
			ASSERT(len < (int)sizeof(name));
			dsr.loadData(span(name, len));
			ASSERT(strncmp(name, "tiles/", 6) == 0 && strncmp(name + len - 4, ".til", 4) == 0);
			names.push_back(string(name + 6, name + len - 4));
			//	printf("name: %s\n", names.back().c_str());
		}

		struct TileParams {
			u8 bbox_z, bbox_y, bbox_x;
			int vals[5];
		} __attribute__((packed));

		vector<TileParams> tile_params;
		for(int n = 0; n < proto_count; n++) {
			dsr.saveSignature({"<tile>\00010\0", 10});
			TileParams tile;
			dsr.loadData(asPod(tile));
			tile_params.push_back(tile);
			//	printf("TileParams [%d/%d]: %d %d %d\n", (int)tile_params.size(), proto_count, (int)tile.bbox_x, (int)tile.bbox_y, (int)tile.bbox_z);
		}
		printf("Proto count: %d\n", proto_count);

		tiles.resize(names.size());
		for(int n = 0; n < (int)names.size(); n++)
			tiles[n].setResourceName(names[n].c_str());

		char temp2[28];
		dsr.loadData(temp2);

		int region_count = 0;
		dsr >> region_count;

		struct Instance {
			int3 pos, size;
			int tile_id;
			bool climbable;
		};
		vector<Instance> instances;

		for(int n = 0; n < region_count; n++) {
			dsr.saveSignature({"<region>\0008\0", 11});
			int elem_count;

			dsr >> elem_count;
			for(int n = 0; n < elem_count; n++) {
				struct TInstance {
					short tile_id;
					short temp1;
					int min_pos[3], max_pos[3];
					int rest[7];
				};
				/*   Vals:
	min: 1 max: 134743069
	min: 0 max: 1470
	min: 81 max: 166
	min: 0 max: 2148
	min: 1 max: 1476
	min: 93 max: 167
	min: 2 max: 2154
	min: -154 max: 0
	min: -236 max: -5
	min: 1 max: 153
	min: -50 max: 7
	min: 0 max: 47906816
	min: 0 max: 725
	min: 1 max: 123505 */

				static_assert(sizeof(TInstance) == 56, "Wrong instance size");

				TInstance instance;
				dsr.loadData(asPod(instance));
				int tile_id = (int)instance.tile_id - 1;
				if(tile_id < 0)
					continue;
				ASSERT(tile_id < (int)tiles.size());

				int3 pos(instance.min_pos[0], instance.min_pos[1], instance.min_pos[2]);
				int3 size =
					int3(instance.max_pos[0], instance.max_pos[1], instance.max_pos[2]) - pos;
				std::swap(pos.x, pos.z);
				std::swap(size.x, size.z);
				pos.x = -pos.x;
				pos.z = -pos.z;
				pos.x -= size.x;
				pos.z -= size.z;

				TileParams &params = tile_params[tile_id];
				int3 tile_psize = int3(params.bbox_x, params.bbox_y, params.bbox_z);
				//	int3 tile_size = tiles[tile_id]->bboxSize();
				//	if(size != tile_size || size != tile_psize)
				//		printf("%d %d %d | %d %d %d | %d %d %d\n", size.x, size.y, size.z, tile_size.x, tile_size.y, tile_size.z, tile_psize.x, tile_psize.y, tile_psize.z);
				//	ASSERT(tile_size == size && size == tile_psize);

				box_min = vmin(box_min, pos);
				box_max = vmax(box_max, pos + size);

				// Instance flag 0x10: the editor's "Climbable" (ladders.h)
				instances.push_back(Instance{pos, size, tile_id, (instance.temp1 & 0x10) != 0});
				if(instance.temp1 & 0x100)
					exit_tiles.push_back(ExitTile{pos, size});
			}

			//	printf("Region: %d  elems: %d\n", n, elem_count);
		}
		print("Regions: %\noffset: % / %\n", region_count, dsr.pos(), dsr.size());
		print("Map dimensions: (% - %)\n", box_min, box_max);
		out.resize((box_max - box_min).xz());

		vector<bool> is_black_tile(names.size(), false);
		for(int n = 0; n < (int)names.size(); n++) {
			string lo_name = toLower(names[n]);
			std::replace(lo_name.begin(), lo_name.end(), '\\', '/');
			if(lo_name.find("black/") != string::npos)
				is_black_tile[n] = true;
		}

		string base_map_name_early(map_name);
		std::replace(base_map_name_early.begin(), base_map_name_early.end(), '\\', '/');
		if(auto slash = base_map_name_early.rfind('/'); slash != string::npos)
			base_map_name_early = base_map_name_early.substr(slash + 1);
		base_map_name_early = toLower(base_map_name_early);
		removeSuffix(base_map_name_early, ".mis");
		removeSuffix(base_map_name_early, ".xml");
		bool skip_black_filter =
			(base_map_name_early == "mission02" || base_map_name_early == "mission05" ||
			 base_map_name_early == "mission06" || base_map_name_early == "lost vault");

		printf("Constructing... from: %d elements\n", (int)instances.size());
		for(int n = 0; n < (int)instances.size(); n++) {
			Instance &inst = instances[n];
			if(!skip_black_filter && is_black_tile[inst.tile_id] && (inst.pos.y - box_min.y) >= 20)
				continue;

			float3 pos = float3(inst.pos - box_min);
			TileParams &params = tile_params[inst.tile_id];
			FBox bbox(pos, pos + float3(params.bbox_x, params.bbox_y, params.bbox_z));
			if(out.findAny(bbox) == -1) {
				out.Grid::add(out.findFreeObject(), Grid::ObjectDef(&tiles[inst.tile_id], bbox,
																	IRect(0, 0, 32, 32), ~0u));
				if(inst.climbable)
					climbable_tiles.push_back(int3(pos));
			}
		}
	}

	/*int tex_id = 0;
		for(int n = 0; n < (int)bytes.size() - 6; n++) {
			if(memcmp(bytes.data() + n, "<zar>", 6))
				continue;
			data_str->seek(n);

			try {
				Loader ldr(data_str);
				PackedTexture packed;
				packed.legacyLoad(ldr);
				Image unpacked;
				packed.toTexture(unpacked);
				char name[100];
				sprintf(name, "texture%d.tga", tex_id++);
				printf("extracting texture: %d\n", tex_id - 1);
				Saver(name) & unpacked;
			}
			catch(...) { }
		}*/

	XmlDocument doc;
	out.saveToXML(doc);

	// Normalize map_name to lowercase basename without extension
	string base_map_name(map_name);
	std::replace(base_map_name.begin(), base_map_name.end(), '\\', '/');
	if(auto slash = base_map_name.rfind('/'); slash != string::npos)
		base_map_name = base_map_name.substr(slash + 1);
	base_map_name = toLower(base_map_name);
	removeSuffix(base_map_name, ".mis");
	removeSuffix(base_map_name, ".xml");

	bool is_campaign_mod_base =
		(base_map_name == "mission02" || base_map_name == "mission05" || base_map_name == "mission06");
	bool is_mp_mod_base = base_map_name == "lost vault";
	bool is_mod_base = is_campaign_mod_base || is_mp_mod_base;
	bool is_bunker = (base_map_name.size() >= 6 && base_map_name.compare(0, 6, "bunker") == 0);

	// .mod bases (FreeFT .mod files are diffs against the converted tile map): the retail
	// entities and triggers go to a sibling <map>.sp.xml (loaded by Level when the map itself
	// has no entity_map), so the base stays bit-identical.
	XmlDocument sp_doc;
	XmlDocument &ed_doc = is_mod_base ? sp_doc : doc;
	string sp_doc_path = format("data/maps/%.sp.xml", base_map_name);
	if(is_mp_mod_base) // MP Assault map: keep its directory and case ("Assault/Lost Vault")
		sp_doc_path = "data/maps/Assault/Lost Vault.sp.xml";

	if(box_min.x != INT_MAX && out.dimensions().x >= 2 &&
	   out.dimensions().y >= 2) {
		auto readI32 = [&](int off) -> i32 {
			i32 v = 0;
			memcpy(&v, bytes.data() + off, 4);
			return v;
		};
		auto readF32 = [&](int off) -> float {
			float v = 0.0f;
			memcpy(&v, bytes.data() + off, 4);
			return v;
		};
		auto findTag = [&](const char *tag, int tag_len, int start) -> int {
			int limit = (int)bytes.size() - tag_len;
			for(int i = start; i <= limit; i++)
				if(memcmp(bytes.data() + i, tag, tag_len) == 0)
					return i;
			return -1;
		};

		const float map_w = float(out.dimensions().x);
		const float map_h = float(out.dimensions().y);
		constexpr float kQuarterPi = 3.14159265358979323846f / 4.0f;

		struct ItemSpec {
			const char *proto_type;
			const char *proto_id;
			int count;
			// The retail item instance has a "Tag Name" (mission item, ItemsTagged metric)
			bool tagged = false;
		};
		struct DoorSpec {
			float3 pos;
			float angle;
			const char *proto_id;
			string tag;
			bool locked = false;
			string key_tag;
			int lock_diff = 0;
			int hp = 0;
		};
		// Retail Breakable / StateBreakable scenery -> <breakable> (game/breakable.h)
		struct BreakableSpec {
			float3 pos;
			string sprite, tag, sound, damage_type, damage_special;
			int hp = 1, max_hp = 1, min_damage = 0, max_damage = 0;
			float damage_radius = 0.0f;
			int dt[6] = {}, dr[6] = {};
			bool metal = false, ethereal = false, state = false;
		};
		struct ContainerSpec {
			float3 pos;
			float angle;
			const char *proto_id;
			string tag;
			bool locked = false;
			int lock_diff = 0;
			vector<ItemSpec> items;
			bool retail_contents = false;
		};
		struct TurretSpec {
			float3 pos;
			float angle;
			const char *proto_id;
			Maybe<int> faction_id = none;
			int retail_player = -1, retail_team = -1;
		};
		struct ActorSpec {
			float3 pos;
			float angle;
			string proto_id;
			int faction_id;
			string tag;
			vector<ItemSpec> items;
			bool is_armoured = false; // proto_id is an Actor_armours row (<actor>:<armour>)
			const char *armour = nullptr;
			const char *weapon = nullptr;
			const char *secondary_weapon = nullptr;
			Maybe<ItemSpec> loaded_ammo = none, secondary_loaded_ammo = none;
			// Retail hand stacks that are not one weapon (spears x3, grenades, kits...)
			Maybe<ItemSpec> hand_stacks[2];
			bool dead = false;
			bool deactivated = false;
			bool burrowed = false;
			const char *stance = nullptr;
			int retail_player = -1, retail_team = -1; // catalogue §5f.2 / §5g.2
			string retail_unarmed; // "xp unarmed str agi" from the retail Attributes
			string retail_skills;  // "S P E C I A L tagmask bought0..17 traits0 traits1" (retail Attributes)
			int xp_reward = -1;	   // retail "XP Reward" (kill experience), -1: not set
			int retail_npc = 0; // Actor::npc_* role flags (barter, gamble, scrip, general, ...)
			string click_speech; // retail "Click Speech" node (e.g. Octavius_A00_W)
			string display_name; // retail "Display Name" (CORE_QMOctavius: portrait, name_ key)
			string ai_nature;	 // retail AI controller "Nature" (aitable), empty: proto default
			string ai_loot_proto; // Looter "Item Tag" as "proto_type:proto_id" of the tagged item
			string retail_ai;	  // the player's AI Controller: "aggression movepriority communicate
								  // mobility controllertype"
			string retail_baseai; // the unit's BaseAI: "tactic usecover usesneak sleeping"
			string retail_taunt; // taunts.txt prefix from BaseAI "Taunts" / Race Type ("None": none)
			string trade_stats;	 // traders: "barter gambling lk" skill values from Attributes
			string colors;		 // retail Base / Skin / Hair / Team ColorVectors (SpriteColors)
		};
		struct FloorItemSpec {
			float3 pos;
			ItemSpec item;
		};
		struct TriggerSpec {
			float3 pos;
			float3 box_size;
			const char *class_name;
			string tag;
			string target_map;
			int damage = 0;
			const char *trap_proto = nullptr; // trap_zone: Other_items trap proto
			int trap_difficulty = 25, trap_skill_roll = 0; // retail trap Difficulty / Skill Roll
			// vehicle_zone: retail "Current Attributes" hitPoints, "Vehicle Attributes" max HP
			// (attribs 18) and "Requires Repair Object" (Vehicle +0x55f); -1 / false: none
			int vehicle_hp = -1, vehicle_max_hp = -1;
			bool requires_repair = false;
		};
		struct WaypointSpec {
			float3 pos;
			string tag;
			// Retail WayPoint fields (controller route records, 0x52ebf0 / 0x532b40 / 0x5243c0):
			// Waypoint Index (default 0), Next Waypoint List ("0,1,3"; "-1": none), Pause
			// Time, Action, Repeat Action, Use Direction (waypoint_dir.ent) and its facing
			int index = 0;
			string next;
			float pause = 0.0f;
			string action;
			bool repeat = false, use_dir = false;
			float angle = 0.0f;
		};
		struct LightSpec {
			float3 pos;
			float radius = 24.0f;
			float3 color = float3(1.0f, 0.92f, 0.78f);
			string tag;
		};
		struct AmbientEmitterSpec {
			float3 pos;
			float radius = 32.0f;
			string sound;
			string tag;
		};

		auto mapActorProto = [](const string &lo_path, const string &lo_sprite) -> const char * {
			string lo = lo_path + " " + lo_sprite;
			if(lo.find("raidermalehuge") != string::npos)
				return "raider_huge";
			if(lo.find("raiderfemale") != string::npos)
				return "raider_female";
			if(lo.find("raider") != string::npos)
				return "raider_male";
			if(lo.find("reaverfemale") != string::npos)
				return "reaver_female";
			if(lo.find("reaver") != string::npos)
				return "reaver_male";
			if(lo.find("mutantdog") != string::npos || lo.find("dog") != string::npos)
				return "dog";
			if(lo.find("mutant") != string::npos)
				return "mutant";
			if(lo.find("ghoul") != string::npos)
				return "ghoul";
			if(lo.find("deathclaw") != string::npos || lo.find("critters/sdc") != string::npos ||
			   lo.find("critters/bdc") != string::npos)
				return "deathclaw";
			if(lo.find("wolf") != string::npos)
				return "wolf";
			if(lo.find("brahmin") != string::npos)
				return "brahmin";
			if(lo.find("scorpion") != string::npos || lo.find("critter") != string::npos ||
			   lo.find("wasp") != string::npos || lo.find("giantrat") != string::npos)
				return "rad_scorpion";
			if(lo.find("scurry") != string::npos)
				return "robot_scurry";
			if(lo.find("security") != string::npos)
				return "robot_security";
			if(lo.find("hover") != string::npos)
				return "robot_hover";
			if(lo.find("behemoth") != string::npos || lo.find("loadlifter") != string::npos ||
			   lo.find("robots/mtt") != string::npos)
				return "robot_behemoth";
			if(lo.find("robot") != string::npos)
				return "robot";
			if(lo.find("boselder") != string::npos)
				return "bos_elder";
			if(lo.find("bosscribe") != string::npos)
				return "bos_scribe";
			if(lo.find("citizen") != string::npos)
				return (lo.find("female") != string::npos) ? "citizen_female" : "citizen_male";
			if(lo.find("bospower") != string::npos || lo.find("metalmale") != string::npos ||
			   lo.find("sarge") != string::npos || lo.find("dummy") != string::npos)
				return "male";
			if(lo.find("tribalfemale") != string::npos || lo.find("female") != string::npos)
				return "female";
			return "male";
		};

		auto mapWeaponProto = [](const string &lo_path, const char *proto_id) -> vector<ItemSpec> {
			if(lo_path.find("dummy") != string::npos)
				return {};
			if(strcmp(proto_id, "rad_scorpion") == 0 || strcmp(proto_id, "deathclaw") == 0 ||
			   strcmp(proto_id, "dog") == 0 || strcmp(proto_id, "wolf") == 0 ||
			   strcmp(proto_id, "brahmin") == 0)
				return {};

			if(lo_path.find("rocket") != string::npos || lo_path.find("bazooka") != string::npos)
				return {{"weapon", "rocket_launcher", 1}, {"ammo", "rocket_ap", 10}};
			if(lo_path.find("flamer") != string::npos)
				return {{"weapon", "flamer", 1}, {"ammo", "flamer_fuel", 40}};
			if(lo_path.find("gatling") != string::npos)
				return {{"weapon", "gatling_laser", 1}, {"ammo", "fusion_cell", 120}};
			if(lo_path.find("minigun") != string::npos || lo_path.find("heavy") != string::npos ||
			   strcmp(proto_id, "robot_behemoth") == 0)
				return {{"weapon", "minigun", 1}, {"ammo", "762mm", 150}};
			if(lo_path.find("gauss") != string::npos)
				return {{"weapon", "gauss_rifle", 1}, {"ammo", "2mm_ec", 60}};
			if(lo_path.find("plasma") != string::npos)
				return {{"weapon", "plasma_rifle", 1}, {"ammo", "fusion_cell", 60}};
			if(lo_path.find("pulse") != string::npos)
				return {{"weapon", "pulse_rifle", 1}, {"ammo", "fusion_cell", 60}};
			if(lo_path.find("laser") != string::npos || strcmp(proto_id, "robot") == 0 ||
			   strcmp(proto_id, "robot_hover") == 0 || strcmp(proto_id, "robot_scurry") == 0)
				return {{"weapon", "laser_rifle", 1}, {"ammo", "fusion_cell", 80}};
			if(lo_path.find("sniper") != string::npos)
				return {{"weapon", "sniper_rifle", 1}, {"ammo", "762mm", 60}};
			if(lo_path.find("shotgun") != string::npos)
				return {{"weapon", "shotgun", 1}, {"ammo", "12ga_shells", 60}};
			if(lo_path.find("rifle") != string::npos || lo_path.find("ak47") != string::npos ||
			   strcmp(proto_id, "mutant") == 0 || strcmp(proto_id, "reaver_male") == 0 ||
			   strcmp(proto_id, "reaver_female") == 0)
				return {{"weapon", "ak47", 1}, {"ammo", "762mm", 90}};
			if(lo_path.find("smg") != string::npos || lo_path.find("uzi") != string::npos ||
			   strcmp(proto_id, "robot_security") == 0)
				return {{"weapon", "uzi", 1}, {"ammo", "9mm_ball", 90}};
			if(lo_path.find("moron") != string::npos || lo_path.find("club") != string::npos ||
			   lo_path.find("melee") != string::npos)
				return {{"weapon", "club", 1}};
			if(lo_path.find("knife") != string::npos || lo_path.find("blade") != string::npos)
				return {{"weapon", "knife", 1}};
			if(lo_path.find("spear") != string::npos)
				return {{"weapon", "spear", 1}};

			return {{"weapon", "beretta", 1}, {"ammo", "9mm_ball", 60}};
		};

		auto mapRetailItemToSpec = [](const string &raw, ItemSpec &out_item) -> bool {
			string norm = toLower(raw);
			std::replace(norm.begin(), norm.end(), '\\', '/');
			if(auto slash = norm.rfind('/'); slash != string::npos)
				norm = norm.substr(slash + 1);
			if(norm.size() > 4 && norm.compare(norm.size() - 4, 4, ".ent") == 0)
				norm.resize(norm.size() - 4);
			if(norm.empty())
				return false;

			auto has = [&](const char *sub) { return norm.find(sub) != string::npos; };
			auto set = [&](const char *ptype, const char *pid, int cnt) {
				out_item = ItemSpec{ptype, pid, cnt};
				return true;
			};

			// Meds, chems, grenades, traps, tools, keys
			if(has("ultra") && has("stim"))
				return set("other", "ultra_stimpak", 1);
			if(has("super") && has("stim"))
				return set("other", "super_stimpak", 1);
			if(has("stimpak") || has("stimpack") || has("stim"))
				return set("other", "stimpak", 2);
			if(has("rad-x") || has("rad_x") || has("radx"))
				return set("other", "rad_x", 1);
			if(has("radaway") || has("rad-away") || has("rad_away"))
				return set("other", "rad_away", 1);
			if(has("antidote"))
				return set("other", "antidote", 1);
			if(has("trauma"))
				return set("other", "trauma_kit", 1);
			if(has("paramedic"))
				return set("other", "paramedic_bag", 1);
			if(has("field") && has("medic"))
				return set("other", "field_medic_kit", 1);
			if(has("doctor") || has("docbag"))
				return set("other", "doctors_bag", 1);
			if(has("first") && has("book"))
				return set("other", "first_aid_book", 1);
			if(has("first") && has("aid"))
				return set("other", "first_aid_kit", 1);
			if(has("buffout"))
				return set("other", "buffout", 1);
			if(has("mentats"))
				return set("other", "mentats", 1);
			if(has("psycho"))
				return set("other", "psycho", 1);
			if(has("voodoo"))
				return set("other", "voodoo", 1);
			if(has("healing_powder") || has("healing powder"))
				return set("other", "healing_powder", 1);
			if(has("mutie"))
				return set("other", "mutie", 1);
			if(has("afterburner_gum") || has("afterburner"))
				return set("other", "afterburner_gum", 1);
			if(has("nuka"))
				return set("other", "nuka_cola", 1);
			if(has("roentgen") || has("rum"))
				return set("other", "roentgen_rum", 1);
			if(has("gamma") && has("gulp"))
				return set("other", "gamma_gulp", 1);
			if(has("rot_gut") || has("rot gut") || has("rotgut"))
				return set("other", "rot_gut", 1);
			if(has("beer"))
				return set("other", "beer", 1);
			if(has("booze"))
				return set("other", "booze", 1);
			if(has("iguana"))
				return set("other", "iguana_on_a_stick", 1);
			if(has("jerky"))
				return set("other", "meat_jerky", 1);
			if(has("maria") || has("locket"))
				return set("other", "marias_locket", 1);
			if(has("scrip"))
				return set("other", "brotherhood_scrip", 50);
			if(has("ringpull") || has("ring_pull") || has("ring pull"))
				return set("other", "ringpulls", 25);
			if(has("acid") && has("grenade"))
				return set("weapon", "acid_grenade", 2);
			if(has("emp") && has("grenade"))
				return set("weapon", "emp_grenade", 2);
			if(has("incendiary") && has("grenade"))
				return set("weapon", "incendiary_grenade", 2);
			if(has("plasma") && has("grenade"))
				return set("other", "plasma_grenade", 2);
			if(has("pulse") && has("grenade"))
				return set("other", "pulse_grenade", 2);
			if(has("flash") && (has("grenade") || has("bang")))
				return set("other", "flash_grenade", 2);
			if(has("frag") && has("grenade"))
				return set("other", "frag_grenade", 2);
			if(has("grenade") && !has("launcher") && !has("pistol") && !has("40mm"))
				return set("other", "frag_grenade", 2);
			if(has("molotov"))
				return set("other", "molotov", 2);
			if(has("plasma") && has("mine"))
				return set("other", "plasma_mine", 1);
			if((has("emp") || has("pulse")) && has("mine"))
				return set("other", "emp_mine", 1);
			if(has("sensor") && has("mine"))
				return set("other", "sensor_mine", 1);
			if(has("claymore"))
				return set("other", "claymore_mine", 1);
			if(has("antitank") || has("anti-tank") || has("anti_tank") || has("anti tank"))
				return set("other", "antitank_mine", 1);
			if(has("landmine") || has("land_mine") || has("land mine"))
				return set("other", "landmine", 1);
			if(has("mine") && !has("minigun"))
				return set("other", "mine_frag", 1);
			if((has("electronic") || has("elec")) && has("lockpick") &&
			   (has("mk2") || has("mkii") || has("mk 2") || has("2")))
				return set("other", "electronic_lockpick_mk2", 1);
			if((has("electronic") || has("elec")) && has("lockpick"))
				return set("other", "electronic_lockpick", 1);
			if(has("expanded") && has("lockpick"))
				return set("other", "expanded_lockpick", 1);
			if(has("lockpick"))
				return set("other", "lockpick", 1);
			if(has("super") && has("tool"))
				return set("other", "super_tool_kit", 1);
			if(has("tool_kit") || has("toolkit") || has("tool kit"))
				return set("other", "tool_kit", 1);
			if(has("repair") || has("wrench"))
				return set("other", "repair_kit", 1);
			if(has("holodisk") || has("holotape"))
				return set("other", "quest_holodisk", 1);
			if(has("access") || has("keycard") || has("passkey"))
				return set("other", "access_card", 1);
			if(has("prison") && has("key"))
				return set("other", "prison_key", 1);
			if(has("bunker") && has("key"))
				return set("other", "bunker_key", 1);
			if(has("vault") && has("key"))
				return set("other", "vault_key", 1);
			if(has("fusion") && has("battery"))
				return set("other", "fusion_battery", 1);
			if(has("guns") && has("bullets"))
				return set("other", "guns_and_bullets", 1);
			if(has("scout") && has("handbook"))
				return set("other", "scout_handbook", 1);
			if(has("science") && has("book"))
				return set("other", "big_book_of_science", 1);
			if(has("dean") || has("electronics"))
				return set("other", "deans_electronics", 1);

			// Armour
			if(has("armour") || has("armor")) {
				if(has("power"))
					return set("armour",
							   (has("mk2") || has("advanced")) ? "power_armour_mk2" : "power_armour",
							   1);
				if(has("tesla"))
					return set("armour", "tesla_armour", 1);
				if(has("environmental") || has("env"))
					return set("armour",
							   has("mk2") ? "environmental_armour_mk2" : "environmental_armour", 1);
				if(has("metal"))
					return set("armour", has("mk2") ? "metal_armour_mk2" : "metal_armour", 1);
				if(has("leather"))
					return set("armour", has("mk2") ? "leather_armour_mk2" : "leather_armour", 1);
				if(has("reaver"))
					return set("armour", has("mk2") ? "reaver_armour_mk2" : "reaver_armour", 1);
				if(has("raider"))
					return set("armour", has("mk2") ? "raider_armour_mk2" : "raider_armour", 1);
				if(has("mutant"))
					return set("armour", has("mk2") ? "mutant_armour_mk2" : "mutant_armour", 1);
				if(has("ghoul"))
					return set("armour", has("mk2") ? "ghoul_armour_mk2" : "ghoul_armour", 1);
			}

			// Ammo (checked before weapons to avoid shotgun/gauss/rocket/energy collisions)
			bool looks_like_weapon = has("pistol") || has("smg") || has("beretta") ||
									 has("mauser") || has("colt") || has("magnum") ||
									 has("rifle") || has("deagle") || has("gun") ||
									 has("carbine") || has("revolver") || has("uzi") ||
									 has("mp5") || has("ak") || has("m16") || has("m60") ||
									 has("fn") || has("saw") || has("minigun") || has("launcher") ||
									 has("garand") || has("steyr") || has("aug") || has("g11") ||
									 has("caws") || has("neostead") || has("ithaca") ||
									 has("m79") || has("m240") || has("chauchat") ||
									 has("skorpion") || has("calico") || has("casull") ||
									 has("needler") || has("m29") || has("flamer") ||
									 has("scorcher") || has("yk32") || has("yk42");
			if(!looks_like_weapon || has("ammo")) {
				if(has("7.62") || has("762")) {
					return set("ammo", "762mm", 40);
				}
				if(has("5.56") || has("556")) {
					return set("ammo", "556mm", 40);
				}
				if(has("9mm") && has("ap"))
					return set("ammo", "9mm_ap", 40);
				if(has("9mm") && has("jhp"))
					return set("ammo", "9mm_jhp", 40);
				if(has("9mm"))
					return set("ammo", "9mm_ball", 40);
				if(has(".45") || has("45_cal") || has("45 cal"))
					return set("ammo", "45_cal", 30);
				if(has(".44") || has("44_mag") || has("44 mag")) {
					if(has("ap"))
						return set("ammo", "44_mag_ap", 30);
					if(has("jhp"))
						return set("ammo", "44_mag_jhp", 30);
					return set("ammo", "44_mag", 30);
				}
				if(has(".303") || has("303"))
					return set("ammo", "303_cal", 30);
				if(has("30-06") || has("30_06") || has("30.06") || has("3006"))
					return set("ammo", "30_06", 24);
				if(has("50") && has("du"))
					return set("ammo", "50_du", 20);
				if(has(".50") || has("50_bmg") || has("50 bmg") || has("50cal"))
					return set("ammo", "50_bmg", 20);
				if(has("40mm"))
					return set("ammo", "40mm_grenade", 6);
				if(has("needle") && !has("needler"))
					return set("ammo", "needles", 20);
				if(has("harpoon") && !has("spear"))
					return set("ammo", "harpoon", 10);
			}
			if(has("12ga") || has("12 ga") || has("shell")) {
				if(has("emp"))
					return set("ammo", "12ga_emp", 16);
				if(has("flechette"))
					return set("ammo", "12ga_flechette", 20);
				if(has("slug"))
					return set("ammo", "12ga_slug", 20);
				if(has("rubber"))
					return set("ammo", "12ga_rubber", 20);
				return set("ammo", "12ga_shells", 24);
			}
			if(has("2mm"))
				return set("ammo", "2mm_ec", 30);
			if(has("sec_cell") || has("small energy") || has("small_energy"))
				return set("ammo", "sec_cell", 40);
			if(has("energy cell") || has("fusion") || has("microfusion") ||
			   (has("cell") && !has("key") && !has("prison")))
				return set("ammo", "fusion_cell", 40);
			if(has("rocket") && !has("launcher")) {
				if(has("tesla"))
					return set("ammo", "rocket_tesla", 4);
				if(has("sabot"))
					return set("ammo", "rocket_sabot", 4);
				if(has("he"))
					return set("ammo", "rocket_he", 4);
				return set("ammo", "rocket_ap", 4);
			}
			if(has("fuel"))
				return set("ammo", "flamer_fuel", 20);
			if(has("ammo")) {
				if(has("gauss"))
					return set("ammo", "2mm_ec", 30);
				if(has("shotgun"))
					return set("ammo", "12ga_shells", 24);
				if(has("plasma") || has("laser") || has("pulse") || has("energy"))
					return set("ammo", "fusion_cell", 40);
				if(has("rocket"))
					return set("ammo", "rocket_ap", 4);
				if(has("flamer"))
					return set("ammo", "flamer_fuel", 20);
				if(has("45"))
					return set("ammo", "45_cal", 30);
				if(has("44"))
					return set("ammo", "44_mag", 30);
				return set("ammo", "9mm_ball", 40);
			}

			// Weapons
			if(has("gauss") && has("minigun"))
				return set("weapon", "gauss_minigun", 1);
			if(has("gauss") && has("pistol"))
				return set("weapon", "gauss_pistol", 1);
			if(has("gauss"))
				return set("weapon", "gauss_rifle", 1);
			if(has("yk42"))
				return set("weapon", "yk42b_pulse_rifle", 1);
			if(has("pulse") && has("pistol"))
				return set("weapon", "pulse_pistol", 1);
			if(has("pulse"))
				return set("weapon", "pulse_rifle", 1);
			if(has("plasma") && has("pistol"))
				return set("weapon", "plasma_pistol", 1);
			if(has("plasma"))
				return set("weapon", "plasma_rifle", 1);
			if(has("gatling"))
				return set("weapon", "gatling_laser", 1);
			if(has("laser") && has("pistol"))
				return set("weapon", "laser_pistol", 1);
			if(has("laser"))
				return set("weapon", "laser_rifle", 1);
			if(has("m79"))
				return set("weapon", "m79_grenade_launcher", 1);
			if(has("grenade") && has("pistol"))
				return set("weapon", "grenade_pistol", 1);
			if((has("rocket") && has("launcher")) || has("bazooka"))
				return set("weapon", "rocket_launcher", 1);
			if(has("hand") && has("flamer"))
				return set("weapon", "hand_flamer", 1);
			if(has("flamer") && !has("fuel"))
				return set("weapon", "flamer", 1);
			if(has("vindicator"))
				return set("weapon", "vindicator", 1);
			if(has("bozar"))
				return set("weapon", "bozar", 1);
			if(has("minigun"))
				return set("weapon", "minigun", 1);
			if(has("m240"))
				return set("weapon", "m240b", 1);
			if(has("chauchat"))
				return set("weapon", "chauchat", 1);
			if(has("sawed") || has("sawn"))
				return set("weapon", "sawed_off", 1);
			if(has("m249") || has("saw"))
				return set("weapon", "m249_saw", 1);
			if(has("browning") && (has("hp") || has("hi") || has("pistol") || has("9mm")))
				return set("weapon", "browning_hp", 1);
			if(has("bar_rifle") || has("browning_auto") || has("browning auto"))
				return set("weapon", "bar_rifle", 1);
			if(has("browning_m2") || has("browning m2") || has("m2_browning") ||
			   has("m2 browning") || has("browning"))
				return set("weapon", "browning_m2", 1);
			if(has("m60"))
				return set("weapon", "m60", 1);
			if(has("caws"))
				return set("weapon", "hk_caws", 1);
			if(has("ithaca"))
				return set("weapon", "ithaca_shotgun", 1);
			if(has("pancor") || has("jackhammer"))
				return set("weapon", "pancor_jackhammer", 1);
			if(has("shotgun"))
				return set("weapon", "shotgun", 1);
			if(has("sniper"))
				return set("weapon", "sniper_rifle", 1);
			if(has("garand") || has("m1_garand") || has("m1 garand"))
				return set("weapon", "m1_garand", 1);
			if(has("steyr") || has("aug"))
				return set("weapon", "steyr_aug", 1);
			if(has("g11"))
				return set("weapon", "hk_g11", 1);
			if(has("hunting"))
				return set("weapon", "hunting_rifle", 1);
			if(has("enfield"))
				return set("weapon", "enfield_xl70e", 1);
			if(has("m14_rifle"))
				return set("weapon", "m14_rifle", 1);
			if(has("m16"))
				return set("weapon", "m16", 1);
			if(has("fn_fal") || has("fn fal"))
				return set("weapon", "fn_fal", 1);
			if(has("ak47") || has("ak-47") || has("ak_47"))
				return set("weapon", "ak47", 1);
			if(has("10mm") && has("smg"))
				return set("weapon", "10mm_smg", 1);
			if(has("skorpion"))
				return set("weapon", "skorpion_smg", 1);
			if(has("mp5"))
				return set("weapon", "mp5", 1);
			if(has("p90"))
				return set("weapon", "fn_p90", 1);
			if(has("tommy") || has("thompson"))
				return set("weapon", "tommy_gun", 1);
			if(has("grease"))
				return set("weapon", "grease_gun", 1);
			if(has("uzi"))
				return set("weapon", "uzi", 1);
			if(has("mauser"))
				return set("weapon", "9mm_mauser", 1);
			if(has("casull"))
				return set("weapon", "casull_revolver", 1);
			if(has("m29") || has("model 29") || has("revolver"))
				return set("weapon", "m29_revolver", 1);
			if(has("needler"))
				return set("weapon", "needler_pistol", 1);
			if(has("calico") || has("m950"))
				return set("weapon", "calico_m950", 1);
			if(has("deagle") || has("desert"))
				return set("weapon", "deagle", 1);
			if(has("colt"))
				return set("weapon", "colt_45", 1);
			if(has("sig_sauer") || has("sig "))
				return set("weapon", "sig_sauer", 1);
			if(has("beretta"))
				return set("weapon", "beretta", 1);
			if(has("speargun") || has("spear_gun") || has("harpoon_gun"))
				return set("weapon", "speargun", 1);
			if(has("cattle") && has("prod"))
				return set("weapon", "cattle_prod", 1);
			if(has("mega") && has("fist"))
				return set("weapon", "mega_power_fist", 1);
			if(has("power") && has("fist"))
				return set("weapon", "power_fist", 1);
			if(has("sledge"))
				return set("weapon", "super_sledge", 1);
			if(has("ripper"))
				return set("weapon", "ripper", 1);
			if(has("wakizashi"))
				return set("weapon", "wakizashi", 1);
			if(has("monofilament"))
				return set("weapon", "monofilament_knife", 1);
			if(has("throwing") && has("knife"))
				return set("weapon", "throwing_knife", 3);
			if((has("throwing") && has("star")) || has("shuriken"))
				return set("weapon", "throwing_star", 3);
			if(has("combat") && has("knife"))
				return set("weapon", "combat_knife", 1);
			if(has("knife"))
				return set("weapon", "knife", 1);
			if(has("crowbar"))
				return set("weapon", "crowbar", 1);
			if(has("baseball") || has("bat"))
				return set("weapon", "baseball_bat", 1);
			if(has("sharpened") && has("spear"))
				return set("weapon", "sharpened_spear", 1);
			if(has("spear"))
				return set("weapon", "spear", 1);
			if(has("club"))
				return set("weapon", "club", 1);

			return false;
		};

		auto computeExitTargetMap = [](const string &mname) -> string {
			if(mname == "tut1")
				return "tut2a.xml";
			if(mname == "tut2a")
				return "tut2b.xml";
			if(mname == "tut2b")
				return "tut2c.xml";
			if(mname == "tut2c")
				return "bunker01.xml";
			// Retail act routing (mission_to_cd.txt) and the m24 -> m25 -> m26 chain
			return retail::exitDestination(mname);
		};

		vector<DoorSpec> doors;
		vector<ContainerSpec> containers;
		vector<BreakableSpec> breakables;
		vector<TurretSpec> turrets;
		vector<ActorSpec> actors;
		vector<FloorItemSpec> floor_items;
		// Pre-placed player-1 characters (mission01's Farsight / Stitch: their recruit .ent stem)
		vector<Pair<float3, string>> player_char_spawns;
		vector<float3> sp_spawn_positions;
		vector<TriggerSpec> triggers;
		vector<WaypointSpec> waypoints;
		vector<LightSpec> lights;
		vector<RetailPointLight> retail_lights;
		vector<AmbientEmitterSpec> ambient_emitters;

		int entity_file_pos = findTag("<entity_file>\0", 14, 0);
		int first_world_zone = findTag("<world_zone>\0", 13, entity_file_pos >= 0 ? entity_file_pos : 0);

		// Retail entity table: slots with class names, so that references (Actor.Armour/Hand1/
		// Inventory, Container.Inventory, Inventory.ILink<n>) can be resolved.
		retail::EntityTable ent_table(cspan(bytes));
		retail::TeamTable team_table;
		bool has_teams = team_table.parse(cspan(bytes));
		// Pairwise team relations written to <entity_map> (catalogue §5f.2)
		FactionRelations factions;
		if(has_teams) {
			factions.setTeams(team_table.team_names, team_table.alignment, team_table.squadTeam());
			vector<int> player_teams;
			for(int p = 0; p < (int)team_table.player_team.size(); p++)
				player_teams.push_back(team_table.teamOf(p).orElse(-1));
			factions.setPlayerTeams(std::move(player_teams));
		}

		// `count`: the map's stack size; loose ammo without one is a retail box (box_count).
		// Protos of items carrying a retail "Tag Name" (mission items such as m05_powercell,
		// mis03RobotArm): the trigger metric ItemsTagged counts them in inventories.
		std::set<std::pair<string, string>> tagged_item_protos;
		vector<std::pair<string, int>> initial_object_states;
		auto convertItem = [&](const retail::Entity &item, Maybe<int> count) -> Maybe<ItemSpec> {
			auto proto = retail::mapItem(ent_table.fileName(item), ent_table.str(item, "Sprite"));
			if(!proto)
				return none;
			bool tagged = !ent_table.str(item, "Tag Name").empty();
			if(tagged)
				tagged_item_protos.insert({proto->proto_type, proto->proto_id});
			int num = count.orElse(max(proto->box_count, 1));
			return ItemSpec{proto->proto_type, proto->proto_id, max(num, 1), tagged};
		};
		auto addItem = [](vector<ItemSpec> &items, const ItemSpec &item) {
			for(auto &ex : items)
				if(strcmp(ex.proto_type, item.proto_type) == 0 &&
				   strcmp(ex.proto_id, item.proto_id) == 0 && ex.tagged == item.tagged) {
					ex.count += item.count;
					return;
				}
			items.push_back(item);
		};
		// Contents of a retail Inventory entity: ILink<n> item refs with ILinkCnt<n> counts.
		auto inventoryItems = [&](const retail::Entity *inv) {
			vector<ItemSpec> out;
			if(!inv)
				return out;
			for(int n = 0; inv->find(format("ILink%", n)); n++) {
				auto *item = ent_table.ref(*inv, format("ILink%", n));
				if(!item)
					continue;
				Maybe<int> count = ent_table.integer(*inv, format("ILinkCnt%", n));
				if(!count)
					count = ent_table.integer(*item, "Count");
				if(auto spec = convertItem(*item, count))
					addItem(out, *spec);
			}
			return out;
		};

		if(entity_file_pos != -1) {
			int entity_end = (first_world_zone != -1 && first_world_zone > entity_file_pos) ?
								 first_world_zone :
								 (int)bytes.size();

			if(!ent_table.parse(entity_file_pos, entity_end))
				print("Warning: retail entity table parsed partially (% slots)\n", ent_table.size());

			// Retail locks: a key item unlocks the doors whose Tag Name equals its own Tag Name.
			// FreeFT doors match the key by item id (key_tag), so remember the key's proto.
			std::map<string, string> key_proto_by_tag;
			for(int slot = 0; slot < ent_table.size(); slot++) {
				const retail::Entity &ent = ent_table[slot];
				if(!ent.valid() || ent_table.className(ent) != "Keys")
					continue;
				string key_tag = ent_table.str(ent, "Tag Name");
				if(auto item = convertItem(ent, 1); item && !key_tag.empty())
					key_proto_by_tag.emplace(toLower(key_tag), item->proto_id);
			}

			// Retail AI controllers carry the unit's aitable Nature ("Looter", "Coward", ...)
			// and point at it through "Attached"
			std::map<const retail::Entity *, string> nature_by_unit, loot_tag_by_unit;
			for(int slot = 0; slot < ent_table.size(); slot++) {
				const retail::Entity &ent = ent_table[slot];
				if(!ent.valid())
					continue;
				string nature = ent_table.str(ent, "Nature");
				if(nature.empty())
					continue;
				if(const retail::Entity *unit = ent_table.ref(ent, "Attached")) {
					nature_by_unit[unit] = nature;
					loot_tag_by_unit[unit] = toLower(ent_table.str(ent, "Item Tag"));
				}
			}
			// Retail BaseAI fields (serializer 0x513730, BaseAI +0x1cd..+0x1db): Tactic (Hold /
			// Advance / Retreat / Flank = 0..3, default Hold), Use Cover (default true), Use Sneak
			// and Sleeping (default false). The ESH writer omits default values.
			std::map<const retail::Entity *, string> baseai_by_unit, taunts_by_unit;
			for(int slot = 0; slot < ent_table.size(); slot++) {
				const retail::Entity &ent = ent_table[slot];
				if(!ent.valid() || ent_table.className(ent) != "BaseAI")
					continue;
				const retail::Entity *unit = ent_table.ref(ent, "Attached");
				if(!unit)
					continue;
				string tactic = ent_table.str(ent, "Tactic");
				int tactic_id = tactic == "Advance" ? 1 : tactic == "Retreat" ? 2 : tactic == "Flank" ? 3 : 0;
				bool use_cover = ent.find("Use Cover") ? ent_table.flag(ent, "Use Cover") : true;
				// "Taunts" (BaseAI +0x1e0, default "Racial"; 0x52ac10 reads it per bark)
				taunts_by_unit[unit] = ent_table.str(ent, "Taunts");
				baseai_by_unit[unit] = format("% % % %", tactic_id, use_cover ? 1 : 0,
											  ent_table.flag(ent, "Use Sneak") ? 1 : 0,
											  ent_table.flag(ent, "Sleeping") ? 1 : 0);
			}
			// Retail AI Controllers, one per Player Index: Aggression (+0x217), Move Type Priority
			// (Move State priority +0x1bd) and Communicate (+0x21b). The ESH writer omits values
			// equal to the defaults of the Controller ctor 0x527970 (10 / 0 / 10).
			std::map<int, string> retail_ai_by_player;
			for(int slot = 0; slot < ent_table.size(); slot++) {
				const retail::Entity &ent = ent_table[slot];
				if(!ent.valid() || ent_table.className(ent) != "Controller")
					continue;
				auto player = ent_table.integer(ent, "Player Index");
				if(!player)
					continue;
				// Mobility (+0x21f, default 10), Controller Type (+0x1b1, default Stationary),
				// Group Move (+0x1c1), Rand Move (+0x1c2) and Move Target Tag (+0x1b5: the
				// waypoint tag of Waypoints routes, the leader's tag for Follow; last, it may
				// contain spaces), then "|Working Zone|Never Leave Zone" (+0x1e7, default
				// "Anywhere"; +0x263: moves must end inside the zone, controller vfunc 0x274)
				string type = ent_table.str(ent, "Controller Type");
				string zone = ent_table.str(ent, "Working Zone");
				retail_ai_by_player.emplace(
					*player, format("% % % % % % % %|%|%", ent_table.integer(ent, "Aggression").orElse(10),
									ent_table.integer(ent, "Move Type Priority").orElse(0),
									ent_table.integer(ent, "Communicate").orElse(10),
									ent_table.integer(ent, "Mobility").orElse(10),
									type.empty() ? string("Stationary") : type,
									ent_table.flag(ent, "Group Move") ? 1 : 0,
									ent_table.flag(ent, "Rand Move") ? 1 : 0,
									ent_table.str(ent, "Move Target Tag"),
									zone.empty() ? string("Anywhere") : zone,
									ent_table.flag(ent, "Never Leave Zone") ? 1 : 0));
			}
			// Item protos by retail Tag Name (lower case): a Looter only loots corpses that
			// carry an item tagged with its controller's "Item Tag"
			std::map<string, string> item_proto_by_tag;
			for(int slot = 0; slot < ent_table.size(); slot++) {
				const retail::Entity &ent = ent_table[slot];
				if(!ent.valid())
					continue;
				string tag = toLower(ent_table.str(ent, "Tag Name"));
				if(tag.empty())
					continue;
				if(auto proto = retail::mapItem(ent_table.fileName(ent), ent_table.str(ent, "Sprite")))
					item_proto_by_tag.emplace(tag, format("%:%", proto->proto_type, proto->proto_id));
			}
			for(auto &[unit, tag] : loot_tag_by_unit)
				if(!tag.empty() && !item_proto_by_tag.count(tag))
					print("Unresolved looter Item Tag: '%'\n", tag);

			for(int slot = 0; slot < ent_table.size(); slot++) {
				const retail::Entity &ent = ent_table[slot];
				if(!ent.valid())
					continue;
				Str ent_class = ent_table.className(ent);
				bool has_frame = false;
				float tx = 0.0f, ty = 0.0f, tz = 0.0f;
				string ent_path, sprite, tag_name, display_name, race_type, key_tag;
				i32 player_index = 0;
				i32 anim_rot = 0;
				bool is_locked = false;
				int lock_diff = 0;
				int entity_hp = 0;
				int trap_damage = 0;
				int trap_diff = 0;
				float light_radius = 0.0f;
				float3 light_color(1.0f, 0.92f, 0.78f);
				bool has_light_color = false;
				string sound_name;
				float emitter_radius = 0.0f;
				vector<string> item_hints;

				for(const retail::EshField &field : ent.fields) {
					const string &fname = field.name;
					i32 vtype = field.type;
					i32 vsize = field.size;
					int cur = field.offset;

					string lo_fname = toLower(fname);
					if(fname == "frame" && vsize == 48) {
						has_frame = true;
						tx = readF32(cur + 9 * 4);
						ty = readF32(cur + 10 * 4);
						tz = readF32(cur + 11 * 4);
					} else if((vtype == 4 || vtype == 8 || vtype == 9 || vtype == 19) &&
							  vsize >= 4) {
						i32 slen = readI32(cur);
						if(slen >= 0 && 4 + slen <= vsize) {
							string sval(bytes.data() + cur + 4, slen);
							while(!sval.empty() && sval.back() == '\0')
								sval.pop_back();
							if(fname == "EntPath")
								ent_path = std::move(sval);
							else if(fname == "Sprite")
								sprite = std::move(sval);
							else if(fname == "Tag Name")
								tag_name = std::move(sval);
							else if(fname == "Display Name")
								display_name = std::move(sval);
							else if(fname == "Race Type")
								race_type = std::move(sval);
							else if(lo_fname == "key tag" || lo_fname == "keyname" ||
									lo_fname == "key name")
								key_tag = std::move(sval);
							else if(lo_fname.find("sound") != string::npos ||
									lo_fname.find("wav") != string::npos ||
									lo_fname.find("audio") != string::npos ||
									lo_fname.find("ambient") != string::npos ||
									lo_fname.find("sfx") != string::npos)
								sound_name = std::move(sval);
							else if(!sval.empty()) {
								string lo_sval = toLower(sval);
								if(lo_fname.find("item") != string::npos ||
								   lo_fname.find("invent") != string::npos ||
								   lo_fname.find("content") != string::npos ||
								   lo_fname.find("loot") != string::npos ||
								   lo_sval.find("items/") != string::npos ||
								   lo_sval.find("items\\") != string::npos ||
								   lo_sval.find(".ent") != string::npos)
									item_hints.push_back(std::move(sval));
							}
						}
					} else if(vtype == 1 && vsize >= 1) {
						if(lo_fname == "locked" || lo_fname == "is locked")
							is_locked = (bytes[cur] != 0);
					} else if(vtype == 3 && vsize >= 4) {
						i32 iv = readI32(cur);
						if(fname == "Player Index")
							player_index = iv;
						else if(fname == "animationRotation")
							anim_rot = iv;
						else if(lo_fname == "locked" || lo_fname == "is locked")
							is_locked = (iv != 0);
						else if(lo_fname == "lock difficulty" || lo_fname == "lockdiff" ||
								lo_fname == "lock diff" || lo_fname == "lockpick difficulty")
							lock_diff = iv;
						else if(lo_fname == "hp" || lo_fname == "hit points" ||
								lo_fname == "hitpoints" || lo_fname == "max hp" ||
								lo_fname == "max hit points")
							entity_hp = iv;
						else if(lo_fname == "damage" || lo_fname == "trap damage" ||
								lo_fname == "min damage" || lo_fname == "max damage")
							trap_damage = std::max(trap_damage, (int)iv);
						else if(lo_fname == "skill difficulty" || lo_fname == "trap difficulty" ||
								lo_fname == "difficulty")
							trap_diff = iv;
						else if(lo_fname == "radius" || lo_fname == "light radius" ||
								lo_fname == "range" || lo_fname == "distance" ||
								lo_fname == "max distance" || lo_fname == "audible radius") {
							if(iv > 0) {
								light_radius = float(iv);
								emitter_radius = float(iv);
							}
						} else if(lo_fname == "color" || lo_fname == "colour" ||
								  lo_fname == "light color") {
							u32 cv = (u32)iv;
							float cr = float((cv >> 16) & 0xFF) / 255.0f;
							float cg = float((cv >> 8) & 0xFF) / 255.0f;
							float cb = float(cv & 0xFF) / 255.0f;
							if(cr > 0.0f || cg > 0.0f || cb > 0.0f) {
								light_color = float3(cr, cg, cb);
								has_light_color = true;
							}
						}
					} else if(vtype == 2 && vsize == 4) {
						float fv = readF32(cur);
						int iv = (int)(fv >= 0.0f ? fv + 0.5f : fv - 0.5f);
						if(lo_fname == "hp" || lo_fname == "hit points" || lo_fname == "hitpoints")
							entity_hp = iv;
						else if(lo_fname == "damage" || lo_fname == "trap damage")
							trap_damage = std::max(trap_damage, iv);
						else if(lo_fname == "radius" || lo_fname == "light radius" ||
								lo_fname == "range" || lo_fname == "distance" ||
								lo_fname == "max distance" || lo_fname == "audible radius") {
							if(fv > 0.0f) {
								light_radius = fv;
								emitter_radius = fv;
							}
						} else if(lo_fname == "red" || lo_fname == "r") {
							light_color.x = fv > 1.0f ? std::clamp(fv / 255.0f, 0.0f, 1.0f) :
														std::clamp(fv, 0.0f, 1.0f);
							has_light_color = true;
						} else if(lo_fname == "green" || lo_fname == "g") {
							light_color.y = fv > 1.0f ? std::clamp(fv / 255.0f, 0.0f, 1.0f) :
														std::clamp(fv, 0.0f, 1.0f);
							has_light_color = true;
						} else if(lo_fname == "blue" || lo_fname == "b") {
							light_color.z = fv > 1.0f ? std::clamp(fv / 255.0f, 0.0f, 1.0f) :
														std::clamp(fv, 0.0f, 1.0f);
							has_light_color = true;
						}
					} else if((vsize == 12 || vsize == 16) &&
							  (lo_fname.find("color") != string::npos ||
							   lo_fname.find("colour") != string::npos)) {
						float cr = readF32(cur);
						float cg = readF32(cur + 4);
						float cb = readF32(cur + 8);
						if(cr >= 0.0f && cg >= 0.0f && cb >= 0.0f &&
						   (cr > 0.0f || cg > 0.0f || cb > 0.0f)) {
							if(cr > 1.0f || cg > 1.0f || cb > 1.0f) {
								cr = std::clamp(cr / 255.0f, 0.0f, 1.0f);
								cg = std::clamp(cg / 255.0f, 0.0f, 1.0f);
								cb = std::clamp(cb / 255.0f, 0.0f, 1.0f);
							}
							light_color = float3(cr, cg, cb);
							has_light_color = true;
						}
					} else if(vsize >= 8) {
						// Scan embedded binary blobs (e.g. container inventory chunks) for .ent item paths
						int scan = cur;
						int blob_end = cur + vsize;
						while(scan + 4 <= blob_end) {
							if(bytes[scan] == '.' &&
							   (bytes[scan + 1] == 'e' || bytes[scan + 1] == 'E') &&
							   (bytes[scan + 2] == 'n' || bytes[scan + 2] == 'N') &&
							   (bytes[scan + 3] == 't' || bytes[scan + 3] == 'T')) {
								int sstart = scan;
								while(sstart > cur && (unsigned char)bytes[sstart - 1] >= 32 &&
									  (unsigned char)bytes[sstart - 1] < 127 &&
									  scan - sstart < 128)
									sstart--;
								string cand(bytes.data() + sstart, (scan + 4) - sstart);
								if(cand.size() > 4)
									item_hints.push_back(std::move(cand));
								scan += 4;
							} else {
								scan++;
							}
						}
					}
				}

				if(!has_frame)
					continue;

				float fx = -tz * 4.0f - float(box_min.x);
				float fy = std::max(0.0f, ty * 4.0f - float(box_min.y));
				float fz = -tx * 4.0f - float(box_min.z);
				if(fx < 0.0f || fz < 0.0f || fx >= map_w || fz >= map_h)
					continue;

				// Retail Light entities for the rules' light model (retail_light.h; ESH fields,
				// values equal to the 0x59c1c0 defaults are omitted)
				if(ent_class == "Light") {
					auto vec3 = [&](Str name) -> Maybe<float3> {
						auto *field = ent.find(name);
						if(!field || field->type != 5 || field->size != 12)
							return none;
						float v[3];
						memcpy(v, bytes.data() + field->offset, sizeof(v));
						return float3(v[0], v[1], v[2]);
					};
					auto flag = [&](Str name, bool def) {
						return ent.find(name) ? ent_table.flag(ent, name) : def;
					};
					RetailPointLight rl;
					rl.pos = float3(fx, fy, fz);
					rl.radius = ent_table.real(ent, "Radius (meters)").orElse(2.0f) * 4.0f;
					// absent: white, the global 0x8bde98 (0x59c258 / 0x59c2e1)
					rl.color1 = vec3("Color1").orElse(float3(1.0f, 1.0f, 1.0f));
					rl.color2 = vec3("Color2").orElse(float3(1.0f, 1.0f, 1.0f));
					rl.use_color2 = flag("Use Color2", false);
					rl.intensity = ent_table.str(ent, "Intensity string (a-z)");
					rl.rate_ms = std::max(66, ent_table.integer(ent, "Rate of change (ms)").orElse(0));
					rl.repeating = flag("Repeating light intenstity", true);
					rl.intensity_pos = std::max(0, ent_table.integer(ent, "IntensityPos").orElse(0));
					rl.tag = tag_name;
					rl.on = flag("On/Off switch", true);
					rl.night_only = flag("Night Only", false);
					rl.use_arc = flag("Use Arc", false);
					rl.arc = ent_table.integer(ent, "Arc (degrees)").orElse(360);
					if(auto *frame = ent.find("frame"); frame && frame->size == 48) {
						// facing = third row of the 3x3 frame (entity +0x8e..+0x96)
						float v[3];
						memcpy(v, bytes.data() + frame->offset + 6 * 4, sizeof(v));
						rl.arc_dir = float3(-v[2], v[1], -v[0]);
					}
					rl.high_bound = std::max(0.0f, ent_table.real(ent, "High Bound").orElse(0.0f)) * 4.0f;
					rl.low_bound = std::max(0.0f, ent_table.real(ent, "Low Bound").orElse(0.0f)) * 4.0f;
					retail_lights.push_back(std::move(rl));
				}

				float angle = float(((anim_rot % 8) + 8) % 8) * kQuarterPi;

				string lo_path = toLower(ent_path);
				std::replace(lo_path.begin(), lo_path.end(), '\\', '/');
				string lo_sprite = toLower(sprite);
				std::replace(lo_sprite.begin(), lo_sprite.end(), '\\', '/');
				string lo_tag = toLower(tag_name);
				string lo_combined = lo_path + " " + lo_sprite;

				// A vehicle's main weapon (class VehicleWeapon, e.g. the mission19 Tank's
				// entities/vehicles/vehicletankturret.ent, "Attached" to the vehicle) is part of
				// the vehicle: drawn on it as Vehicles/Tank Turret, not a stand-alone turret
				if(ent_class == "VehicleWeapon" || lo_path.find("vehicletankturret") != string::npos)
					continue;
				bool is_turret = (lo_path.find("turret") != string::npos ||
								  lo_sprite.find("turret") != string::npos);
				bool is_character = !is_turret && (lo_path.find("characters/") != string::npos ||
												   lo_path.find("critters/") != string::npos ||
												   lo_path.find("robots/") != string::npos ||
												   lo_sprite.find("sprites/characters/") != string::npos ||
												   lo_sprite.find("sprites/critters/") != string::npos ||
												   lo_sprite.find("sprites/robots/") != string::npos);
				// Retail state scenery (mission25 powerplants): its "On:" state is what Object
				// Script State reads for its tag; a switch with the same tag toggles it
				if(ent_class == "StateScenary" && !tag_name.empty())
					initial_object_states.emplace_back(
						tag_name, ent.find("On:") ? (ent_table.flag(ent, "On:") ? 1 : 0) : 1);
				bool is_overlay = ent_class == "Overlay";
				Maybe<retail::ActorSpriteMapping> actor_sprite = none;
				if(!is_turret && (ent_class == "Actor" || is_overlay)) {
					actor_sprite = retail::mapActorSprite(sprite);
					if(actor_sprite)
						is_character = true;
					else
						print("Unmapped actor sprite: '%' (%)\n", sprite, ent_class);
				}

				// Retail SpawnPoints (0x4f7350 walks the SpawnPoint entities): mission21 / mission26
				// place theirs without an EntPath (class SpawnPoint, Display Name SinglePlayerSpawn)
				if(lo_path.find("singleplayerspawn") != string::npos ||
				   (ent_path.empty() && ent_class == "SpawnPoint" &&
					display_name == "SinglePlayerSpawn")) {
					sp_spawn_positions.push_back(float3(fx, fy, fz));
					continue;
				}
				if(player_index == 1 && is_character && !is_overlay) {
					string stem = lo_path.substr(lo_path.rfind('/') + 1);
					if(stem.ends_with(".ent"))
						stem.resize(stem.size() - 4);
					player_char_spawns.emplace_back(float3(fx, fy, fz), stem);
					continue;
				}

				// Retail faction: Player Index -> player's team -> alignment towards the squad's
				// team (catalogue §5f.2): friendly 0, hostile 2 + team, neutral -2 - team (see
				// FactionRelations; relations between teams come from the alignment matrix).
				auto retailFaction = [&]() -> Maybe<int> {
					if(!factions.isValid())
						return none;
					auto team = team_table.teamOf(player_index);
					if(!team)
						return none;
					return factions.factionOf(*team);
				};
				// Retail team kept on every team actor (friendly ones too), so that triggers can
				// re-align or move them later (Set Team Alignment Matrix / Change Team).
				int retail_team = -1;
				if(factions.isValid())
					if(auto team = team_table.teamOf(player_index))
						retail_team = *team;

				// Items placed directly on the map (catalogue §2 Top Gap 2, §5f Ammo/Consumable/...).
				if(isOneOf(ent_class, "Weapon", "Ammo", "Armour", "Consumable", "SkillConsumable",
						   "Lockpick", "Book", "GenericItem", "Keys", "Holodisk", "TrapTrigger")) {
					if(auto item = convertItem(ent, ent_table.integer(ent, "Count")))
						floor_items.push_back(FloorItemSpec{float3(fx, fy, fz), *item});
					continue;
				}

				auto addPointTrigger = [&](float3 center, float3 size, const char *class_name,
										   string trig_tag, int damage = 0) {
					float sx = std::clamp(center.x - size.x * 0.5f, 0.0f,
										  std::max(0.0f, map_w - size.x));
					float sy = std::max(0.0f, center.y);
					float sz = std::clamp(center.z - size.z * 0.5f, 0.0f,
										  std::max(0.0f, map_h - size.z));
					float bx = std::min(size.x, map_w - sx);
					float by = size.y;
					float bz = std::min(size.z, map_h - sz);
					triggers.push_back(TriggerSpec{float3(sx, sy, sz), float3(bx, by, bz),
												   class_name, std::move(trig_tag), "", damage});
				};

				if(lo_path.find("lights/") != string::npos ||
				   (!is_character && !is_turret && lo_path.find("light") != string::npos &&
					lo_path.find("lightning") == string::npos)) {
					float rad = light_radius > 0.0f ? std::clamp(light_radius, 4.0f, 128.0f) : 24.0f;
					float3 col = light_color;
					if(!has_light_color) {
						if(lo_path.find("red") != string::npos || lo_path.find("alarm") != string::npos)
							col = float3(1.0f, 0.25f, 0.2f);
						else if(lo_path.find("green") != string::npos)
							col = float3(0.25f, 1.0f, 0.3f);
						else if(lo_path.find("blue") != string::npos)
							col = float3(0.3f, 0.55f, 1.0f);
						else if(lo_path.find("fire") != string::npos ||
								lo_path.find("torch") != string::npos ||
								lo_path.find("flame") != string::npos)
							col = float3(1.0f, 0.55f, 0.2f);
						else if(lo_path.find("yellow") != string::npos ||
								lo_path.find("amber") != string::npos)
							col = float3(1.0f, 0.85f, 0.35f);
						else if(lo_path.find("white") != string::npos ||
								lo_path.find("neon") != string::npos ||
								lo_path.find("fluo") != string::npos)
							col = float3(0.92f, 0.96f, 1.0f);
					}
					lights.push_back(LightSpec{float3(fx, fy, fz), rad, col, tag_name});
					continue;
				}

				bool is_misc_or_effect = (lo_path.find("misc/") != string::npos ||
										  lo_path.find("effects/") != string::npos);

				if(!is_character && !is_turret &&
				   (lo_path.find("waypoints/") != string::npos ||
					lo_path.find("waypoint") != string::npos ||
					lo_sprite.find("waypoint") != string::npos ||
					(is_misc_or_effect && lo_path.find("patrol") != string::npos))) {
					string wp_tag = !tag_name.empty() ?
										tag_name :
										(!display_name.empty() ? display_name : string("Waypoint"));
					WaypointSpec wp{float3(fx, fy, fz), std::move(wp_tag)};
					if(ent_class == "WayPoint") {
						wp.index = ent_table.integer(ent, "Waypoint Index").orElse(0);
						wp.next = ent_table.str(ent, "Next Waypoint List");
						wp.pause = ent_table.real(ent, "Pause Time").orElse(0.0f);
						wp.action = ent_table.str(ent, "Action");
						wp.repeat = ent_table.flag(ent, "Repeat Action");
						wp.use_dir = ent_table.flag(ent, "Use Direction");
						wp.angle = angle;
					}
					waypoints.push_back(std::move(wp));
					continue;
				}

				if(!is_character && !is_turret &&
				   (lo_path.find("sound") != string::npos ||
					lo_path.find("ambient") != string::npos ||
					lo_path.find("audio") != string::npos ||
					(is_misc_or_effect && !sound_name.empty()))) {
					string snd = sound_name;
					if(snd.empty()) {
						snd = ent_path;
						std::replace(snd.begin(), snd.end(), '\\', '/');
						if(auto slash = snd.rfind('/'); slash != string::npos)
							snd = snd.substr(slash + 1);
						if(snd.size() > 4 && toLower(snd.substr(snd.size() - 4)) == ".ent")
							snd.resize(snd.size() - 4);
					}
					if(snd.empty())
						snd = tag_name;
					if(!snd.empty()) {
						float rad = emitter_radius > 0.0f ?
										std::clamp(emitter_radius, 4.0f, 200.0f) :
										32.0f;
						ambient_emitters.push_back(
							AmbientEmitterSpec{float3(fx, fy, fz), rad, std::move(snd), tag_name});
					}
					continue;
				}

				if((ent_class == "Breakable" || ent_class == "StateBreakable") && lo_tag != "goal") {
					// Retail destructible scenery (Assault "Goal" tanks stay objective zones)
					BreakableSpec b;
					b.pos = float3(fx, fy, fz);
					string spr = sprite;
					std::replace(spr.begin(), spr.end(), '\\', '/');
					if(spr.size() > 8 && toLower(spr.substr(0, 8)) == "sprites/")
						spr = spr.substr(8);
					if(spr.size() > 4 && toLower(spr.substr(spr.size() - 4)) == ".spr")
						spr.resize(spr.size() - 4);
					b.sprite = spr;
					b.tag = tag_name;
					b.sound = ent_table.str(ent, "Sound Type");
					auto attr = ent_table.attribs(ent, "Attributes");
					if(attr.size() > 37) {
						b.max_hp = attr[18];
						for(int n = 0; n < 6; n++) {
							b.dt[n] = attr[26 + n];
							b.dr[n] = attr[32 + n];
						}
					} else if(auto mhp = ent_table.nestedInteger(ent, "Attributes", "maxHitPoints"))
						b.max_hp = *mhp;
					b.hp = ent_table.nestedInteger(ent, "Current Attributes", "hitPoints")
							   .orElse(b.max_hp);
					// Retail maxHP 0 (embryo tanks): the current hit points are the pool
					b.max_hp = std::max({b.max_hp, b.hp, 1});
					b.min_damage = ent_table.integer(ent, "Min Damage").orElse(0);
					b.max_damage = ent_table.integer(ent, "Max Damage").orElse(0);
					b.damage_radius = ent_table.real(ent, "Damage Radius").orElse(0.0f);
					b.damage_type = ent_table.str(ent, "Damage Base Type");
					b.damage_special = ent_table.str(ent, "Damage Special Type");
					b.metal = ent_table.flag(ent, "Is Metal");
					// Retail Breakable init (vt+0x8, 0x590830) sets "Ethereal On Death" (+0x503) to 1
					// and no retail .ent or .mis sets it: a destroyed breakable is flattened and
					// skipped by movement / placement queries (0x590b90: entity +0x6 bit 0)
					b.ethereal = ent.find("Ethereal On Death") ? ent_table.flag(ent, "Ethereal On Death") : true;
					b.state = ent_class == "StateBreakable";
					breakables.push_back(std::move(b));
					continue;
				}

				if(is_turret && !is_misc_or_effect) {
					const char *proto_id = (lo_combined.find("popup") != string::npos)	 ? "popup" :
										   (lo_combined.find("roboturret") != string::npos) ? "robo" :
																							  "generic";
					// Turrets default to hostile (legacy maps); converted maps with retail teams
					// give them the team's faction (friendly, hostile or neutral).
					Maybe<int> turret_faction = retailFaction();
					turrets.push_back(TurretSpec{float3(fx, fy, fz), angle, proto_id, turret_faction,
												 retail_team >= 0 ? (int)player_index : -1,
												 retail_team});
				} else if(is_character && !is_misc_or_effect && actor_sprite) {
					// Retail actor: proto from its sprite (catalogue §5a), armour / weapons /
					// inventory from its entity references, faction from the retail teams.
					string proto_id = actor_sprite->proto_id;
					if(proto_id == "male" && toLower(ent_table.str(ent, "Gender")) == "female" &&
					   actor_sprite->default_armour)
						proto_id = "female"; // unisex armour sprites (Power, Environmental)

					int faction_id = is_bunker ? 0 : retailFaction().orElse(2);

					// Hand1/Hand2/Armour: the "<slot>_" reference replaces the template's
					// "<slot>" when "<slot>_override" is set.
					auto slotRef = [&](const char *slot_name) {
						if(ent_table.flag(ent, format("%_override", slot_name)))
							return ent_table.ref(ent, format("%_", slot_name));
						return ent_table.ref(ent, slot_name);
					};

					ActorSpec spec{float3(fx, fy, fz), angle, proto_id, faction_id, tag_name, {}};
					spec.items = inventoryItems(ent_table.ref(ent, "Inventory"));

					if(auto *armour = slotRef("Armour"))
						if(auto item = convertItem(*armour, 1);
						   item && strcmp(item->proto_type, "armour") == 0)
							spec.armour = item->proto_id;
					if(!spec.armour)
						spec.armour = actor_sprite->default_armour;
					if(spec.armour && retail::hasActorArmour(proto_id, spec.armour)) {
						spec.is_armoured = true;
						spec.proto_id = proto_id + ":" + spec.armour;
					} else if(spec.armour)
						print("Armour combo missing: % + % (sprite '%')\n", proto_id, spec.armour,
							  sprite);

					bool has_retail_weapon = false;
					auto equipHand = [&](const retail::Entity *hand, bool primary) {
						if(!hand)
							return;
						auto item = convertItem(*hand, ent_table.integer(*hand, "Count"));
						if(!item) {
							// Innate (non-lootable) retail weapons such as robotLaser: FreeFT has no
							// innate ranged attacks, so arm the actor with the nearest FreeFT weapon.
							string innate = ent_table.fileName(*hand);
							if(primary && innate.find("robot") == 0 &&
							   (innate.find("laser") != string::npos ||
								innate.find("smg") != string::npos ||
								innate.find("rifle") != string::npos ||
								innate.find("minigun") != string::npos ||
								innate.find("heavy") != string::npos ||
								innate.find("rocket") != string::npos ||
								innate.find("flamer") != string::npos)) {
								for(auto &it : mapWeaponProto(innate, spec.proto_id.c_str()))
									addItem(spec.items, it);
								has_retail_weapon = true;
							}
							return;
						}
						has_retail_weapon = true;
						if(strcmp(item->proto_type, "weapon") != 0 || item->count > 1) {
							// grenades, molotovs, throwing knives, spear stacks: the hand
							// holds the stack (retail Hand slots hold any item)
							spec.hand_stacks[primary ? 0 : 1] = *item;
							return;
						}
						(primary ? spec.weapon : spec.secondary_weapon) = item->proto_id;
						if(auto *ammo = ent_table.ref(*hand, "Ammo")) {
							int rounds = ent_table.integer(*ammo, "Count").orElse(0);
							auto ammo_item = convertItem(*ammo, rounds);
							if(ammo_item && rounds > 0 && strcmp(ammo_item->proto_type, "ammo") == 0)
								(primary ? spec.loaded_ammo : spec.secondary_loaded_ammo) =
									ammo_item;
						}
					};
					equipHand(slotRef("Hand1"), true);
					equipHand(slotRef("Hand2"), false);
					if(!spec.weapon && spec.secondary_weapon && !spec.hand_stacks[0]) {
						spec.weapon = spec.secondary_weapon;
						spec.secondary_weapon = nullptr;
						spec.loaded_ammo = spec.secondary_loaded_ammo;
						spec.secondary_loaded_ammo = none;
					}
					(void)has_retail_weapon;

					// Dead / dormant set dressing (catalogue §5a.2, §5f.2): Overlay sprites and
					// Make Dead actors are placed as corpses.
					spec.dead = is_overlay || ent_table.flag(ent, "Make Dead");
					if(spec.dead) // set dressing: not an enemy, not a kill, not an ally
						spec.faction_id = neutral_faction_id;
					spec.deactivated = ent_table.flag(ent, "deactivated");
					spec.burrowed = ent_table.flag(ent, "Start Burrowed");
					if(retail_team >= 0 && !is_bunker && !spec.dead) {
						spec.retail_player = player_index;
						spec.retail_team = retail_team;
					}
					// Retail unarmed progression inputs (races.txt punch_table / kick_table:
					// level, Unarmed, ST, AG; BOS.exe re-selects the unarmed slots at runtime)
					// Attributes: attribs 0 ST, 5 AG, 7 experience, 47 Unarmed points;
					// tags are byte flags from attrib 62 (byte 3 = unarmed)
					if(auto attr = ent_table.attribs(ent, "Attributes"); attr.size() > 62) {
						int st = attr[0], ag = attr[5], xp = max(0, attr[7]);
						bool tagged = ((u32(attr[62]) >> 24) & 0xff) != 0;
						// skill formula 30 + 2 (ST + AG), +20 tagged (retail tag_bonus)
						int unarmed = 30 + 2 * (st + ag) + (tagged ? 20 : 0) + attr[47];
						spec.retail_unarmed = format("% % % %", xp, unarmed, st, ag);
						// Inputs of every retail skill (catalogue §3 NPC skills): SPECIAL
						// (attribs 0..6), tag mask (bytes of attribs 62..66), bought points
						// (attribs 44..61); Actor applies the BOS.exe 0x60f320 formulas
						if(attr.size() > 66) {
							TextFormatter fmt;
							u32 tags = 0;
							for(int k = 0; k < 18; k++)
								if((u32(attr[62 + k / 4]) >> (8 * (k % 4))) & 0xff)
									tags |= 1u << k;
							for(int i = 0; i < 7; i++)
								fmt("% ", attr[i]);
							fmt("%", tags);
							for(int k = 0; k < 18; k++)
								fmt(" %", attr[44 + k]);
							// Trait bools follow the 18 tag bytes (stats+0x123+i, BOS.exe trait
							// order 0x8a42d0: 24 targetingComputer, 27 Human, ...); two masks
							if(attr.size() > 76) {
								u32 traits[2] = {0, 0};
								for(int t = 0; t < 39; t++) {
									int b = 18 + t;
									if((u32(attr[62 + b / 4]) >> (8 * (b % 4))) & 0xff)
										traits[t / 32] |= 1u << (t % 32);
								}
								fmt(" % %", traits[0], traits[1]);
							}
							spec.retail_skills = fmt.text();
						}
					}
					// Retail kill experience: the actor's "XP Reward" field. The ESH writer omits
					// fields equal to their default, which is 10 (BOS.exe serialiser 0x570de1)
					spec.xp_reward = max(0, ent_table.integer(ent, "XP Reward").orElse(10));
					// Retail NPC roles (click: speech window, Pip-Boy, recruit, barter, gamble)
					spec.retail_npc = (ent_table.flag(ent, "Can Barter") ? 1 : 0) |
									  (ent_table.flag(ent, "Can Gamble") ? 2 : 0) |
									  (ent_table.flag(ent, "Barter in BOSScrip") ? 4 : 0) |
									  (ent_table.flag(ent, "Is General") ? 8 : 0) |
									  (ent_table.flag(ent, "Is RecruitMaster") ? 16 : 0) |
									  (ent_table.flag(ent, "Is QuarterMaster") ? 32 : 0);
					spec.click_speech = ent_table.str(ent, "Click Speech");
					// Retail "Display Name" (characters.txt name_<key>): the hover label, barter
					// and speech windows show it (r3 / v_hl_*: "Raider")
					spec.display_name = ent_table.str(ent, "Display Name");
					if(auto it = nature_by_unit.find(&ent); it != nature_by_unit.end())
						spec.ai_nature = it->second;
					if(auto it = retail_ai_by_player.find(player_index); it != retail_ai_by_player.end())
						spec.retail_ai = it->second;
					if(auto it = baseai_by_unit.find(&ent); it != baseai_by_unit.end())
						spec.retail_baseai = it->second;
					{
						auto it = taunts_by_unit.find(&ent);
						string taunts = it != taunts_by_unit.end() ? it->second : string();
						spec.retail_taunt = retailUnitTaunt(taunts.c_str(), race_type.c_str());
					}
					if(auto it = loot_tag_by_unit.find(&ent); it != loot_tag_by_unit.end())
						if(auto pit = item_proto_by_tag.find(it->second); pit != item_proto_by_tag.end())
							spec.ai_loot_proto = pit->second;
					// Trader skills for the retail barter / gamble rules: Barter = 4 CH,
					// Gambling = 3 LK + 2 IN, + bought points (attribs 59 / 60), +20 tagged
					// (tag bytes from attrib 62, 4 skills per attrib)
					if(spec.retail_npc & 3)
						if(auto attr = ent_table.attribs(ent, "Attributes"); attr.size() > 66) {
							auto tagged = [&](int skill) {
								return ((u32(attr[62 + skill / 4]) >> (8 * (skill % 4))) & 0xff) != 0;
							};
							int barter = 4 * attr[3] + attr[59] + (tagged(15) ? 20 : 0);
							int gambling = 3 * attr[6] + 2 * attr[4] + attr[60] + (tagged(16) ? 20 : 0);
							spec.trade_stats = format("% % %", barter, gambling, attr[6]);
						}
					// Retail per-actor sprite colours: the entity's Base / Skin / Hair / Team
					// ColorVectors (r, g, b, amount, desat), applied per palette segment
					{
						SpriteColors cols;
						const pair<const char *, SpriteSegment> vecs[] = {
							{"Base", SpriteSegment::base},
							{"Skin", SpriteSegment::skin},
							{"Hair", SpriteSegment::hair},
							{"Team", SpriteSegment::team}};
						for(auto &[field, seg] : vecs)
							if(auto v = ent_table.reals(ent, field); v.size() >= 5)
								cols[seg] = SegmentColor(float3(v[0], v[1], v[2]), v[3], v[4]);
						spec.colors = cols.toString();
					}
					string posture = toLower(ent_table.str(ent, "Start Posture"));
					if(posture == "crouch")
						spec.stance = "crouch";
					else if(posture == "prone")
						spec.stance = "prone";
					actors.push_back(std::move(spec));
				} else if(is_character && !is_misc_or_effect) {
					const char *proto_id = mapActorProto(lo_path, lo_sprite);

					int faction_id = 2;
					bool is_hostile_race = (lo_combined.find("raider") != string::npos ||
											lo_combined.find("reaver") != string::npos ||
											lo_combined.find("mutant") != string::npos ||
											lo_combined.find("robot") != string::npos);
					string lo_tag_path = lo_tag + " " + lo_path;
					bool is_friendly_role =
						(lo_tag_path.find("elder") != string::npos ||
						 lo_tag_path.find("prisoner") != string::npos ||
						 lo_tag_path.find("hostage") != string::npos ||
						 lo_tag_path.find("tribal") != string::npos ||
						 lo_tag_path.find("citizen") != string::npos ||
						 lo_tag_path.find("villager") != string::npos ||
						 lo_tag_path.find("shaman") != string::npos ||
						 lo_tag_path.find("mayor") != string::npos ||
						 lo_tag_path.find("bos") != string::npos);
					if(is_bunker || player_index == 5 || (is_friendly_role && !is_hostile_race))
						faction_id = 0;

					ActorSpec spec{float3(fx, fy, fz), angle, proto_id, faction_id, tag_name, {}};
					if(faction_id != 0)
						spec.items = mapWeaponProto(lo_path, proto_id);
					actors.push_back(std::move(spec));
				} else if(!is_misc_or_effect && (lo_path.find("door") != string::npos ||
												  lo_sprite.find("door") != string::npos)) {
					const char *proto_id = "bos_interior";
					if(lo_combined.find("door2") != string::npos ||
					   lo_combined.find("slide") != string::npos)
						proto_id = "vault_interior";
					else if(lo_combined.find("door3 east") != string::npos)
						proto_id = "bos_interior_big1";
					else if(lo_combined.find("door3 north") != string::npos)
						proto_id = "bos_interior_big2";
					else if(lo_combined.find("fence") != string::npos)
						proto_id = "fence";

					if(key_tag.empty() && is_locked)
						if(auto it = key_proto_by_tag.find(toLower(tag_name));
						   it != key_proto_by_tag.end())
							key_tag = it->second;
					doors.push_back(DoorSpec{float3(fx, fy, fz), angle, proto_id, tag_name,
											 is_locked, key_tag, lock_diff, entity_hp});
				} else if(ent_class == "Container" ||
						  (!is_misc_or_effect &&
						   (lo_combined.find("container") != string::npos ||
							lo_combined.find("locker") != string::npos ||
							lo_combined.find("safe") != string::npos ||
							lo_combined.find("pot") != string::npos))) {
					const char *proto_id = "locker01";
					if(lo_combined.find("locker02") != string::npos)
						proto_id = "locker02";
					else if(lo_combined.find("locker03") != string::npos)
						proto_id = "locker03";
					else if(lo_combined.find("locker04") != string::npos)
						proto_id = "locker04";
					else if(lo_combined.find("safe") != string::npos)
						proto_id = "safe";
					else if(lo_combined.find("pot") != string::npos)
						proto_id = "pot";

					ContainerSpec cspec{float3(fx, fy, fz), angle, proto_id, tag_name,
										is_locked, lock_diff, {}};
					if(ent_class == "Container") {
						// Retail contents exactly (an empty retail container stays empty).
						cspec.retail_contents = true;
						cspec.items = inventoryItems(ent_table.ref(ent, "Inventory"));
					} else
					for(const string &hint : item_hints) {
						ItemSpec mapped;
						if(mapRetailItemToSpec(hint, mapped)) {
							bool merged = false;
							for(auto &ex : cspec.items) {
								if(strcmp(ex.proto_type, mapped.proto_type) == 0 &&
								   strcmp(ex.proto_id, mapped.proto_id) == 0) {
									ex.count += mapped.count;
									merged = true;
									break;
								}
							}
							if(!merged)
								cspec.items.push_back(mapped);
						}
					}
					containers.push_back(std::move(cspec));
				} else if(lo_path.find("trap") != string::npos ||
						  lo_path.find("mine") != string::npos) {
					string trig_tag = !tag_name.empty() ?
										  tag_name :
										  (!display_name.empty() ? display_name : string("Trap"));
					int dmg = trap_damage;
					if(dmg <= 0) {
						string lo_trap =
							lo_path + " " + lo_sprite + " " + toLower(display_name) + " " + lo_tag;
						if(lo_trap.find("plasma") != string::npos ||
						   lo_trap.find("pulse") != string::npos)
							dmg = 80;
						else if(lo_trap.find("landmine") != string::npos ||
								lo_trap.find("land_mine") != string::npos ||
								lo_trap.find("frag") != string::npos ||
								lo_trap.find("mine") != string::npos)
							dmg = 55;
						else if(lo_trap.find("bear") != string::npos)
							dmg = 35;
						else if(lo_trap.find("spike") != string::npos ||
								lo_trap.find("pit") != string::npos)
							dmg = 25;
						else if(lo_trap.find("trip") != string::npos ||
								lo_trap.find("wire") != string::npos)
							dmg = 40;
						else if(trap_diff > 0)
							dmg = std::clamp(20 + trap_diff / 2, 20, 80);
						else
							dmg = 35;
					}
					addPointTrigger(float3(fx, fy, fz), float3(8.0f, 6.0f, 8.0f), "trap_zone",
									std::move(trig_tag), dmg);
					// Retail trap entity -> Other_items trap proto (damage roll, type, radius)
					if(auto item = retail::mapItem(ent_table.fileName(ent), ent_table.str(ent, "Sprite"));
					   item && strcmp(item->proto_type, "other") == 0)
						triggers.back().trap_proto = item->proto_id;
					// Retail disarm inputs: the instance's Difficulty (smallMine_dissarm_hard: 1000)
					// and Skill Roll (the setter's margin, -10..300 on the campaign maps)
					if(auto diff = ent_table.integer(ent, "Difficulty"))
						triggers.back().trap_difficulty = *diff;
					if(auto roll = ent_table.integer(ent, "Skill Roll"))
						triggers.back().trap_skill_roll = *roll;
				} else if(lo_path.find("radiation") != string::npos ||
						  lo_path.find("radzone") != string::npos) {
					addPointTrigger(float3(fx, fy, fz), float3(18.0f, 10.0f, 18.0f),
									"radiation_zone", "Radiation", 10);
				} else if(ent_class == "Switch" || ent_class == "ScienceSwitch" ||
						  ent_class == "PowerNode" || lo_path.find("switch") != string::npos ||
						  lo_path.find("console") != string::npos ||
						  lo_path.find("terminal") != string::npos ||
						  lo_path.find("alarm") != string::npos) {
					string trig_tag = !tag_name.empty() ?
										  tag_name :
										  (!display_name.empty() ? display_name : string("Switch"));
					// Retail switches start in their "On:" state (ESH default 1, 0x5a4527): the
					// trigger condition Object Script State reads it (mission25 generators 4..6
					// start off, mission06 Siren_Switch on)
					if(!tag_name.empty() && (ent_class == "Switch" || ent_class == "ScienceSwitch" ||
											 ent_class == "PowerNode"))
						initial_object_states.emplace_back(
							tag_name, ent.find("On:") ? (ent_table.flag(ent, "On:") ? 1 : 0) : 1);
					addPointTrigger(float3(fx, fy, fz), float3(8.0f, 8.0f, 8.0f), "switch_zone",
									std::move(trig_tag));
					// The retail class decides how it is used: a Switch is a plain Use, a
					// ScienceSwitch / PowerNode needs Science
					// Alarms too: AI MiscTriggerAlarm (0x51d490 -> 0x523d90) looks for them
					if(ent_class == "Switch" || ent_class == "ScienceSwitch" ||
					   ent_class == "PowerNode" || ent_class == "Alarm")
						triggers.back().target_map = string(ent_class);
					// ScienceSwitch "Science Difficulty" (+0x1ac, switch.cpp): the Science roll is
					// skill - difficulty (0x5ba2d7); carried in trap_difficulty
					if(ent_class == "ScienceSwitch" || ent_class == "PowerNode")
						if(auto diff = ent_table.integer(ent, "Science Difficulty"))
							triggers.back().trap_difficulty = *diff;
						else
							triggers.back().trap_difficulty = 0;
				} else if(lo_path.find("force") != string::npos ||
						  lo_path.find("barrier") != string::npos) {
					string trig_tag =
						!tag_name.empty() ?
							tag_name :
							(!display_name.empty() ? display_name : string("ForceBarrier"));
					addPointTrigger(float3(fx, fy, fz), float3(10.0f, 10.0f, 10.0f),
									"force_barrier", std::move(trig_tag));
				} else if(ent_class == "Breakable" && toLower(tag_name) == "goal") {
					// MP Assault objective (Uphill Battle: three fuel tanks tagged "Goal",
					// "VICTORY - Gastanks Dead" when Quantity - Unit Goal reaches 0)
					addPointTrigger(float3(fx, fy, fz), float3(10.0f, 10.0f, 10.0f),
									"objective_zone", tag_name);
				} else if(ent_class != "Breakable" &&
						  (lo_path.find("vehicles/") != string::npos ||
						   lo_path.find("hummer") != string::npos ||
						   lo_path.find("buggy") != string::npos ||
						   lo_path.find("apc") != string::npos ||
						   lo_path.find("scouter") != string::npos ||
						   lo_path.find("tank") != string::npos) &&
						  lo_path.find("robot") == string::npos) {
					string veh_tag = "Hummer";
					if(lo_path.find("nuke") != string::npos)
						veh_tag = "NukeAPC";
					else if(lo_path.find("hummer") != string::npos)
						veh_tag = "Hummer";
					else if(lo_path.find("buggy") != string::npos)
						veh_tag = "Buggy";
					else if(lo_path.find("apc") != string::npos)
						veh_tag = "APC";
					else if(lo_path.find("scouter") != string::npos)
						veh_tag = "Scouter";
					else if(lo_path.find("tank") != string::npos)
						veh_tag = "Tank";
					addPointTrigger(float3(fx, fy, fz), float3(14.0f, 10.0f, 14.0f),
									"vehicle_zone", std::move(veh_tag));
					// The retail unit tag (e.g. "Vehicle", "v_APC") for trigger conditions,
					// kept in the zone's target_map field
					triggers.back().target_map = tag_name;
					// The vehicle's own hit points (mission19's broken tank: 60 / 500)
					if(auto hp = ent_table.nestedInteger(ent, "Current Attributes", "hitPoints"))
						triggers.back().vehicle_hp = *hp;
					if(auto attr = ent_table.attribs(ent, "Vehicle Attributes"); attr.size() > 18)
						triggers.back().vehicle_max_hp = attr[18];
					triggers.back().requires_repair = ent_table.flag(ent, "Requires Repair Object");
				} else if(lo_path.find("generator") != string::npos ||
						  lo_path.find("powernode") != string::npos ||
						  lo_path.find("turbine") != string::npos ||
						  lo_path.find("jammer") != string::npos ||
						  lo_path.find("bomb") != string::npos) {
					string trig_tag =
						!tag_name.empty() ?
							tag_name :
							(!display_name.empty() ? display_name : string("Objective"));
					addPointTrigger(float3(fx, fy, fz), float3(12.0f, 10.0f, 12.0f),
									"objective_zone", std::move(trig_tag));
				}
			}
		}

		// Spawn zones: the Player Index == 1 characters first (tagged "player_char:<recruit
		// stem>": that recruit stands there), then the retail SpawnPoints (SinglePlayerSpawn,
		// tagged "SinglePlayerSpawn"), around which the arriving squad is placed (BOS.exe
		// 0x4f4fb0 -> 0x4f71f0 / 0x4f7350 -> 0x4f5a10 -> 0x4f6720)
		auto addSpawnZone = [&](const float3 &sp, string tag) {
			float sx = std::clamp(sp.x - 6.0f, 0.0f, std::max(0.0f, map_w - 12.0f));
			float sy = std::max(0.0f, sp.y);
			float sz = std::clamp(sp.z - 6.0f, 0.0f, std::max(0.0f, map_h - 12.0f));
			float bx = std::min(12.0f, map_w - sx);
			float by = 10.0f;
			float bz = std::min(12.0f, map_h - sz);
			triggers.push_back(
				TriggerSpec{float3(sx, sy, sz), float3(bx, by, bz), "spawn_zone", std::move(tag), ""});
		};
		for(const auto &[pos, stem] : player_char_spawns)
			addSpawnZone(pos, "player_char:" + stem);
		for(const auto &sp : sp_spawn_positions)
			addSpawnZone(sp, "SinglePlayerSpawn");

		// Scan all <world_zone>\0 blocks
		bool has_exit_zone = false;
		std::set<string> seen_world_zones;
		int wz_pos = findTag("<world_zone>\0", 13, 0);
		while(wz_pos != -1) {
			int cur = wz_pos + 13;
			if(cur + 2 + 12 + 4 <= (int)bytes.size() && bytes[cur] == '2' && bytes[cur + 1] == '\0') {
				cur += 2 + 12; // version + RGB floats
				i32 name_len = readI32(cur);
				cur += 4;
				if(name_len >= 0 && name_len <= 1024 && cur + name_len + 24 <= (int)bytes.size()) {
					string zname(bytes.data() + cur, name_len);
					while(!zname.empty() && zname.back() == '\0')
						zname.pop_back();
					cur += name_len;

					float x0 = readF32(cur + 0);
					float y0 = readF32(cur + 4);
					float z0 = readF32(cur + 8);
					float x1 = readF32(cur + 12);
					float y1 = readF32(cur + 16);
					float z1 = readF32(cur + 20);
					cur += 24;

					float fx0 = std::clamp(-z1 * 4.0f - float(box_min.x), 0.0f, std::max(0.0f, map_w - 1.0f));
					float fx1 = std::clamp(-z0 * 4.0f - float(box_min.x), fx0 + 1.0f, map_w);
					float fy0 = std::max(0.0f, y0 * 4.0f - float(box_min.y));
					float fy1 = std::max(fy0 + 4.0f, y1 * 4.0f - float(box_min.y));
					float fz0 = std::clamp(-x1 * 4.0f - float(box_min.z), 0.0f, std::max(0.0f, map_h - 1.0f));
					float fz1 = std::clamp(-x0 * 4.0f - float(box_min.z), fz0 + 1.0f, map_h);

					float3 zpos(fx0, fy0, fz0);
					float3 zsize(fx1 - fx0, fy1 - fy0, fz1 - fz0);

					string lo_zname = toLower(zname);
					bool is_true_exit = (lo_zname == "exit" || lo_zname == "end_zone" ||
										 lo_zname == "endzone" ||
										 lo_zname.find("exitgrid") != string::npos ||
										 lo_zname.find("exit_grid") != string::npos ||
										 lo_zname.find("exit_zone") != string::npos ||
										 lo_zname.find("exit_map") != string::npos ||
										 lo_zname.find("map_exit") != string::npos ||
										 lo_zname.find("bunker_exit") != string::npos ||
										 lo_zname.find("mission_exit") != string::npos ||
										 lo_zname.find("exit_area") != string::npos);
					if(is_true_exit) {
						has_exit_zone = true;
						if(!zname.empty())
							seen_world_zones.insert(zname);
						string target_map = is_bunker ? string("") : computeExitTargetMap(base_map_name);
						string ztag = is_bunker ? string("BunkerExit") : std::move(zname);
						triggers.push_back(TriggerSpec{zpos, zsize, "exit_zone", std::move(ztag),
													   std::move(target_map)});
					} else if(!zname.empty() && seen_world_zones.insert(zname).second) {
						triggers.push_back(TriggerSpec{zpos, zsize, "generic", std::move(zname), ""});
					}
				}
			}
			wz_pos = findTag("<world_zone>\0", 13, wz_pos + 13);
		}

		if(!exit_tiles.empty()) {
			// Merge the exit-grid tiles into rectangles: runs along x, then equal runs along z
			struct Run {
				int x0, x1, z0, z1, y;
			};
			std::map<std::pair<int, int>, int> cells; // (x, z) -> floor height
			int step = max(1, exit_tiles[0].size.x);
			for(auto &t : exit_tiles)
				cells[{t.pos.x - box_min.x, t.pos.z - box_min.z}] = t.pos.y - box_min.y;
			vector<Run> runs;
			for(auto it = cells.begin(); it != cells.end();) {
				// cells are ordered by x then z: walk z-runs at a fixed x
				int x = it->first.first, z0 = it->first.second, z1 = z0 + step, y = it->second;
				auto next = std::next(it);
				while(next != cells.end() && next->first.first == x && next->first.second == z1) {
					y = min(y, next->second);
					z1 += step;
					next = std::next(next);
				}
				runs.push_back({x, x + step, z0, z1, y});
				it = next;
			}
			vector<Run> rects;
			for(auto &r : runs) {
				bool merged = false;
				for(auto &q : rects)
					if(q.x1 == r.x0 && q.z0 == r.z0 && q.z1 == r.z1) {
						q.x1 = r.x1;
						q.y = min(q.y, r.y);
						merged = true;
						break;
					}
				if(!merged)
					rects.push_back(r);
			}
			for(auto &r : rects) {
				string target_map = is_bunker ? string("") : computeExitTargetMap(base_map_name);
				triggers.push_back(TriggerSpec{float3(r.x0, max(0, r.y), r.z0),
											   float3(r.x1 - r.x0, 12, r.z1 - r.z0), "exit_zone",
											   is_bunker ? string("BunkerExit") : string("ExitGrid"),
											   std::move(target_map)});
			}
			has_exit_zone = true;
			printf("Exit grid: %d tiles -> %d zones\n", (int)exit_tiles.size(), (int)rects.size());
		}

		if(is_bunker && !has_exit_zone) {
			float ex = 0.0f, ey = 2.0f, ez = 0.0f;
			if(base_map_name == "bunker01") {
				ex = std::clamp(70.0f, 0.0f, std::max(0.0f, map_w - 1.0f));
				ez = std::clamp(278.0f, 0.0f, std::max(0.0f, map_h - 1.0f));
			} else {
				float3 base_sp = !player_char_spawns.empty() ? player_char_spawns.front().first :
								 !sp_spawn_positions.empty() ? sp_spawn_positions.front() :
															   float3(map_w * 0.5f, 2.0f, map_h * 0.5f);
				ex = std::clamp(base_sp.x + 30.0f, 0.0f, std::max(0.0f, map_w - 20.0f));
				ey = std::max(0.0f, base_sp.y);
				ez = std::clamp(base_sp.z + 30.0f, 0.0f, std::max(0.0f, map_h - 20.0f));
			}
			float bx = std::min(20.0f, map_w - ex);
			float by = 10.0f;
			float bz = std::min(20.0f, map_h - ez);
			triggers.push_back(
				TriggerSpec{float3(ex, ey, ez), float3(bx, by, bz), "exit_zone", "BunkerExit", ""});
		}

		// Scan binary <TriggerManager>\0 section for mission timers, objectives, and script rules
		int tm_pos = findTag("<TriggerManager>\0", 17, 0);
		if(tm_pos != -1) {
			auto readI16 = [&](int off) -> i16 {
				i16 v = 0;
				memcpy(&v, bytes.data() + off, 2);
				return v;
			};

			vector<string> objective_keys;
			vector<string> world_text_keys;
			vector<std::pair<string, int>> timer_durations;
			vector<string> shown_timers;
			bool has_key_doors = false;

			auto isPrintableAscii = [](const string &s) -> bool {
				for(unsigned char ch : s)
					if(ch < 32 || ch >= 127)
						return false;
				return !s.empty();
			};

			int tm_start = tm_pos + 17;
			int pos = tm_start;
			int end = (int)bytes.size();
			while(pos <= end - 12) {
				if(memcmp(bytes.data() + pos, "<esh>\0", 6) != 0 || bytes[pos + 6] != '1' ||
				   bytes[pos + 7] != '\0') {
					pos++;
					continue;
				}

				string action_name;
				for(int back = 4; back <= 48; back++) {
					if(pos - back - 4 < tm_start)
						break;
					if(readI32(pos - back - 4) == back) {
						string candidate(bytes.data() + pos - back, back);
						if(isPrintableAscii(candidate)) {
							action_name = std::move(candidate);
							break;
						}
					}
				}

				int action_kind = 0; // 1 = Add Objective, 2 = Set Timer, 3 = Show Timer, 4 = Display World Text
				if(action_name == "Add Objective")
					action_kind = 1;
				else if(action_name == "Set Timer")
					action_kind = 2;
				else if(action_name == "Show Timer")
					action_kind = 3;
				else if(action_name == "Display World Text")
					action_kind = 4;

				if(!action_name.empty()) {
					string lo_action = toLower(action_name);
					if(lo_action.find("lock/unlock door") != string::npos ||
					   lo_action.find("lock door") != string::npos ||
					   lo_action.find("unlock door") != string::npos)
						has_key_doors = true;
				}

				if(action_kind == 0) {
					pos += 8;
					continue;
				}

				i32 nfields = readI32(pos + 8);
				if(nfields <= 0 || nfields > 128) {
					pos += 8;
					continue;
				}

				int cur = pos + 12;
				bool parsed_ok = true;
				string obj_key;
				string world_text_key;
				string timer_name;
				int timer_secs = -1;
				bool descending = true;
				bool show_flag = false;

				for(int f = 0; f < nfields; f++) {
					if(cur + 4 > end) {
						parsed_ok = false;
						break;
					}
					i32 name_len = readI32(cur);
					cur += 4;
					if(name_len < 0 || name_len > 256 || cur + name_len + 8 > end) {
						parsed_ok = false;
						break;
					}
					string fname(bytes.data() + cur, name_len);
					cur += name_len;
					i32 vtype = readI32(cur);
					cur += 4;
					i32 vsize = readI32(cur);
					cur += 4;
					if(vsize < 0 || cur + vsize > end) {
						parsed_ok = false;
						break;
					}

					if((vtype == 4 || vtype == 8 || vtype == 9) && vsize >= 4) {
						i32 slen = readI32(cur);
						if(slen >= 0 && 4 + slen <= vsize) {
							string sval(bytes.data() + cur + 4, slen);
							while(!sval.empty() && sval.back() == '\0')
								sval.pop_back();
							if(action_kind == 1 && fname == "Add Objective")
								obj_key = std::move(sval);
							else if(action_kind == 2 && fname == "to Timer")
								timer_name = std::move(sval);
							else if(action_kind == 3 && fname == "Timer")
								timer_name = std::move(sval);
							else if(action_kind == 4 &&
									(fname == "Text Label" || world_text_key.empty()))
								world_text_key = std::move(sval);
						}
					} else if(action_kind == 2 && vtype == 22 && vsize == 5) {
						i16 min_val = readI16(cur + 1);
						i16 max_val = readI16(cur + 3);
						if(min_val > 0 || max_val > 0)
							timer_secs = std::max((int)min_val, (int)max_val);
					} else if(vtype == 1 && vsize >= 1) {
						if(action_kind == 2 && (fname == "Decending" || fname == "Descending"))
							descending = (bytes[cur] != 0);
						else if(action_kind == 3 && fname == "Show")
							show_flag = (bytes[cur] != 0);
					}

					cur += vsize;
				}

				if(!parsed_ok) {
					pos += 8;
					continue;
				}
				pos = cur;

				if(action_kind == 1 && !obj_key.empty() && objective_keys.size() < 3) {
					if(isPrintableAscii(obj_key) &&
					   std::find(objective_keys.begin(), objective_keys.end(), obj_key) ==
						   objective_keys.end())
						objective_keys.push_back(std::move(obj_key));
				} else if(action_kind == 4 && !world_text_key.empty() && world_text_keys.size() < 2) {
					if(isPrintableAscii(world_text_key) &&
					   std::find(world_text_keys.begin(), world_text_keys.end(), world_text_key) ==
						   world_text_keys.end())
						world_text_keys.push_back(std::move(world_text_key));
				} else if(action_kind == 2 && descending && timer_secs > 0) {
					bool updated = false;
					for(auto &td : timer_durations) {
						if(td.first == timer_name) {
							td.second = std::max(td.second, timer_secs);
							updated = true;
							break;
						}
					}
					if(!updated)
						timer_durations.push_back({std::move(timer_name), timer_secs});
				} else if(action_kind == 3 && show_flag && !timer_name.empty()) {
					if(std::find(shown_timers.begin(), shown_timers.end(), timer_name) ==
					   shown_timers.end())
						shown_timers.push_back(std::move(timer_name));
				}
			}

			for(const auto &key : objective_keys) {
				triggers.push_back(TriggerSpec{float3(0.0f, 0.0f, 0.0f), float3(1.0f, 1.0f, 1.0f),
											   "speech_zone", "OBJECTIVE_TEXT:" + key, ""});
			}

			for(const auto &key : world_text_keys) {
				triggers.push_back(TriggerSpec{float3(0.0f, 0.0f, 0.0f), float3(1.0f, 1.0f, 1.0f),
											   "speech_zone", "SCRIPT_RULE:WORLD_TEXT:" + key, ""});
			}

			if(has_key_doors) {
				triggers.push_back(TriggerSpec{float3(0.0f, 0.0f, 0.0f), float3(1.0f, 1.0f, 1.0f),
											   "speech_zone", "SCRIPT_RULE:KEY_DOORS", ""});
			}
		}

		int entity_count = (int)(doors.size() + containers.size() + turrets.size() + actors.size() +
								 floor_items.size() + triggers.size());
		if(entity_count > 0) {
			auto emap = ed_doc.addChild("entity_map");
			emap.addAttrib("size", out.dimensions());
			emap.addAttrib("entity_count", entity_count);
			factions.save(emap);

			for(const auto &d : doors) {
				auto node = emap.addChild("door");
				node.addAttrib("pos", d.pos);
				if(d.angle != 0.0f)
					node.addAttrib("angle", d.angle);
				node.addAttrib("proto_type", "door");
				node.addAttrib("proto_id", d.proto_id);
				if(!d.tag.empty())
					node.addAttrib("tag", ed_doc.own(d.tag));
				if(d.locked)
					node.addAttrib("locked", 1);
				if(!d.key_tag.empty())
					node.addAttrib("key_tag", ed_doc.own(d.key_tag));
				if(d.lock_diff != 0)
					node.addAttrib("lock_diff", d.lock_diff);
				if(d.hp > 0)
					node.addAttrib("hp", d.hp);
			}

			for(const auto &b : breakables) {
				auto node = emap.addChild("breakable");
				node.addAttrib("pos", b.pos);
				node.addAttrib("sprite", ed_doc.own(b.sprite));
				if(!b.tag.empty())
					node.addAttrib("tag", ed_doc.own(b.tag));
				if(!b.sound.empty())
					node.addAttrib("sound", ed_doc.own(b.sound));
				node.addAttrib("max_hp", b.max_hp);
				if(b.hp != b.max_hp)
					node.addAttrib("hp", b.hp);
				auto join = [](const int *v) {
					string out;
					bool any = false;
					for(int n = 0; n < 6; n++) {
						out += (n ? " " : "") + toString(v[n]);
						any |= v[n] != 0;
					}
					return any ? out : string();
				};
				if(string dt = join(b.dt); !dt.empty())
					node.addAttrib("dt", ed_doc.own(dt));
				if(string dr = join(b.dr); !dr.empty())
					node.addAttrib("dr", ed_doc.own(dr));
				if(b.max_damage > 0 && b.damage_radius > 0.0f) {
					node.addAttrib("min_damage", b.min_damage);
					node.addAttrib("max_damage", b.max_damage);
					node.addAttrib("damage_radius", b.damage_radius);
					node.addAttrib("damage_type",
								   ed_doc.own(b.damage_type.empty() ? string("explode") :
																	   toLower(b.damage_type)));
					if(!b.damage_special.empty())
						node.addAttrib("damage_special", ed_doc.own(toLower(b.damage_special)));
				}
				if(b.metal)
					node.addAttrib("metal", 1);
				if(b.ethereal)
					node.addAttrib("ethereal", 1);
				if(b.state)
					node.addAttrib("state", 1);
			}
			if(!breakables.empty())
				print("  breakables: %\n", breakables.size());

			for(size_t ci = 0; ci < containers.size(); ci++) {
				const auto &c = containers[ci];
				auto node = emap.addChild("container");
				node.addAttrib("pos", c.pos);
				if(c.angle != 0.0f)
					node.addAttrib("angle", c.angle);
				node.addAttrib("proto_type", "container");
				node.addAttrib("proto_id", c.proto_id);
				if(!c.tag.empty())
					node.addAttrib("tag", ed_doc.own(c.tag));
				if(c.locked)
					node.addAttrib("locked", 1);
				if(c.lock_diff != 0)
					node.addAttrib("lock_diff", c.lock_diff);

				vector<ItemSpec> loot = c.items;
				if(loot.empty() && !c.retail_contents) {
					if(strcmp(c.proto_id, "pot") == 0) {
						loot = {{"other", "stimpak", 1}, {"ammo", "9mm_ball", 40}, {"weapon", "knife", 1}};
					} else if(strcmp(c.proto_id, "safe") == 0) {
						loot = {{"other", "stimpak", 3},
								{"weapon", "laser_rifle", 1},
								{"ammo", "fusion_cell", 80},
								{"armour", "metal_armour", 1}};
					} else {
						switch(ci % 4) {
						case 0:
							loot = {{"other", "stimpak", 2},
									{"weapon", "uzi", 1},
									{"ammo", "9mm_ball", 120},
									{"armour", "leather_armour", 1}};
							break;
						case 1:
							loot = {{"other", "stimpak", 2},
									{"weapon", "shotgun", 1},
									{"ammo", "762mm", 60},
									{"weapon", "knife", 1}};
							break;
						case 2:
							loot = {{"other", "stimpak", 2},
									{"weapon", "ak47", 1},
									{"ammo", "762mm", 90},
									{"armour", "metal_armour", 1}};
							break;
						default:
							loot = {{"other", "stimpak", 2},
									{"weapon", "sniper_rifle", 1},
									{"ammo", "762mm", 60},
									{"weapon", "beretta", 1},
									{"ammo", "9mm_ball", 60}};
							break;
						}
					}
				}

				auto inv = node.addChild("inventory");
				inv.addAttrib("count", (int)loot.size());
				for(const auto &it : loot) {
					auto item = inv.addChild("item");
					item.addAttrib("proto_type", it.proto_type);
					item.addAttrib("proto_id", it.proto_id);
					item.addAttrib("count", it.count);
					if(it.tagged)
						item.addAttrib("tagged", 1);
				}
			}

			for(const auto &tu : turrets) {
				auto node = emap.addChild("turret");
				node.addAttrib("pos", tu.pos);
				if(tu.angle != 0.0f)
					node.addAttrib("angle", tu.angle);
				node.addAttrib("proto_type", "turret");
				node.addAttrib("proto_id", tu.proto_id);
				if(tu.faction_id)
					node.addAttrib("faction_id", *tu.faction_id);
				if(tu.retail_player >= 0)
					node.addAttrib("retail_player", tu.retail_player);
				if(tu.retail_team >= 0)
					node.addAttrib("retail_team", tu.retail_team);
			}

			for(const auto &fi : floor_items) {
				auto node = emap.addChild("item");
				node.addAttrib("pos", fi.pos);
				node.addAttrib("proto_type", fi.item.proto_type);
				node.addAttrib("proto_id", fi.item.proto_id);
				node.addAttrib("item_count", fi.item.count);
				if(fi.item.tagged)
					node.addAttrib("tagged", 1);
			}

			for(const auto &a : actors) {
				auto node = emap.addChild("actor");
				node.addAttrib("pos", a.pos);
				if(a.angle != 0.0f)
					node.addAttrib("angle", a.angle);
				node.addAttrib("proto_type", a.is_armoured ? "actor_armour" : "actor");
				node.addAttrib("proto_id", ed_doc.own(a.proto_id));
				node.addAttrib("faction_id", a.faction_id);
				node.addAttrib("sound_variation", 0);
				if(!a.tag.empty())
					node.addAttrib("tag", ed_doc.own(a.tag));
				if(a.dead)
					node.addAttrib("dead", 1);
				if(a.stance)
					node.addAttrib("stance", a.stance);
				if(a.deactivated)
					node.addAttrib("deactivated", 1);
				if(a.burrowed)
					node.addAttrib("burrowed", 1);
				if(a.retail_player >= 0)
					node.addAttrib("retail_player", a.retail_player);
				if(a.retail_team >= 0)
					node.addAttrib("retail_team", a.retail_team);
				if(!a.retail_unarmed.empty())
					node.addAttrib("retail_unarmed", ed_doc.own(a.retail_unarmed));
				if(!a.retail_skills.empty())
					node.addAttrib("retail_skills", ed_doc.own(a.retail_skills));
				if(a.xp_reward >= 0)
					node.addAttrib("xp_reward", a.xp_reward);
				if(a.retail_npc)
					node.addAttrib("retail_npc", a.retail_npc);
				if(!a.click_speech.empty())
					node.addAttrib("click_speech", ed_doc.own(a.click_speech));
				if(!a.display_name.empty())
					node.addAttrib("display_name", ed_doc.own(a.display_name));
				if(!a.ai_nature.empty())
					node.addAttrib("ai_nature", ed_doc.own(a.ai_nature));
				if(!a.ai_loot_proto.empty())
					node.addAttrib("ai_loot_proto", ed_doc.own(a.ai_loot_proto));
				if(!a.retail_ai.empty())
					node.addAttrib("retail_ai", ed_doc.own(a.retail_ai));
				if(!a.retail_baseai.empty())
					node.addAttrib("retail_baseai", ed_doc.own(a.retail_baseai));
				if(!a.retail_taunt.empty())
					node.addAttrib("retail_taunt", ed_doc.own(a.retail_taunt));
				if(!a.trade_stats.empty())
					node.addAttrib("retail_trade_stats", ed_doc.own(a.trade_stats));
				if(!a.colors.empty())
					node.addAttrib("colors", ed_doc.own(a.colors));

				if(!a.items.empty() || a.armour || a.weapon || a.secondary_weapon ||
				   a.hand_stacks[0] || a.hand_stacks[1]) {
					auto inv = node.addChild("inventory");
					inv.addAttrib("count", (int)a.items.size());
					for(const auto &it : a.items) {
						auto item = inv.addChild("item");
						item.addAttrib("proto_type", it.proto_type);
						item.addAttrib("proto_id", it.proto_id);
						item.addAttrib("count", it.count);
						if(it.tagged)
							item.addAttrib("tagged", 1);
					}
					if(a.weapon)
						inv.addChild("weapon").addAttrib("proto_id", a.weapon);
					if(a.secondary_weapon)
						inv.addChild("secondary_weapon").addAttrib("proto_id", a.secondary_weapon);
					if(a.armour)
						inv.addChild("armour").addAttrib("proto_id", a.armour);
					if(a.weapon && a.loaded_ammo) {
						auto ammo = inv.addChild("ammo");
						ammo.addAttrib("proto_id", a.loaded_ammo->proto_id);
						ammo.addAttrib("count", a.loaded_ammo->count);
					}
					if(a.secondary_weapon && a.secondary_loaded_ammo) {
						auto ammo = inv.addChild("secondary_ammo");
						ammo.addAttrib("proto_id", a.secondary_loaded_ammo->proto_id);
						ammo.addAttrib("count", a.secondary_loaded_ammo->count);
					}
					for(int h = 0; h < 2; h++)
						if(const auto &st = a.hand_stacks[h];
						   st && !(h == 0 ? a.weapon : a.secondary_weapon)) {
							auto hn = inv.addChild(h == 0 ? "hand1" : "hand2");
							hn.addAttrib("proto_type", st->proto_type);
							hn.addAttrib("proto_id", st->proto_id);
							hn.addAttrib("count", st->count);
							if(st->tagged)
								hn.addAttrib("tagged", 1);
						}
				}
			}

			for(const auto &t : triggers) {
				auto node = emap.addChild("trigger");
				node.addAttrib("pos", t.pos);
				node.addAttrib("class", t.class_name);
				node.addAttrib("box_size", t.box_size);
				if(t.damage != 0)
					node.addAttrib("damage", t.damage);
				if(!t.tag.empty())
					node.addAttrib("tag", ed_doc.own(t.tag));
				if(!t.target_map.empty())
					node.addAttrib("target_map", ed_doc.own(t.target_map));
				if(t.trap_proto)
					node.addAttrib("trap_proto", t.trap_proto);
				if(t.trap_difficulty != 25)
					node.addAttrib("trap_difficulty", t.trap_difficulty);
				if(t.vehicle_hp >= 0)
					node.addAttrib("vehicle_hp", t.vehicle_hp);
				if(t.vehicle_max_hp > 0)
					node.addAttrib("vehicle_max_hp", t.vehicle_max_hp);
				if(t.requires_repair)
					node.addAttrib("requires_repair", 1);
				if(t.trap_skill_roll != 0)
					node.addAttrib("trap_skill_roll", t.trap_skill_roll);
			}
		}

		// Emit optional sibling metadata nodes (ignored safely by older TileMap/EntityMap loaders)
		if(!initial_object_states.empty()) {
			auto root = ed_doc.addChild("object_states");
			for(auto &[tag, state] : initial_object_states) {
				auto node = root.addChild("object");
				node.addAttrib("tag", ed_doc.own(tag));
				node.addAttrib("state", state);
			}
		}
		if(!tagged_item_protos.empty()) {
			auto root = ed_doc.addChild("tagged_items");
			// The item instances carry tagged="1" (older converted maps only list the protos)
			root.addAttrib("instances", 1);
			for(auto &[type, id] : tagged_item_protos) {
				auto node = root.addChild("item");
				node.addAttrib("proto_type", ed_doc.own(type));
				node.addAttrib("proto_id", ed_doc.own(id));
			}
		}
		if(!waypoints.empty()) {
			auto wp_root = ed_doc.addChild("waypoints");
			for(const auto &wp : waypoints) {
				auto node = wp_root.addChild("waypoint");
				if(!wp.tag.empty())
					node.addAttrib("tag", ed_doc.own(wp.tag));
				node.addAttrib("pos", wp.pos);
				if(wp.index != 0)
					node.addAttrib("index", wp.index);
				if(!wp.next.empty())
					node.addAttrib("next", ed_doc.own(wp.next));
				if(wp.pause != 0.0f)
					node.addAttrib("pause", wp.pause);
				if(!wp.action.empty() && wp.action != "None")
					node.addAttrib("action", ed_doc.own(wp.action));
				if(wp.repeat)
					node.addAttrib("repeat", 1);
				if(wp.use_dir) {
					node.addAttrib("use_dir", 1);
					node.addAttrib("angle", wp.angle);
				}
			}
		}

		if(!lights.empty()) {
			auto l_root = ed_doc.addChild("lights");
			for(const auto &l : lights) {
				auto node = l_root.addChild("light");
				node.addAttrib("pos", l.pos);
				node.addAttrib("radius", l.radius);
				node.addAttrib("color", l.color);
				if(!l.tag.empty())
					node.addAttrib("tag", ed_doc.own(l.tag));
			}
		}

		{
			// Rules light data (retail_light.h): map start hour (world+0x62f / +0x630: the byte
			// and int just before the ambient sound count, after the triggers), sun direction
			// (<mapManager> floats 6..8, world+0x79) and the Light entities
			RetailMapLighting rml;
			if(auto hour = retailMapStartHour(bytes)) {
				rml.has_start_hour = true;
				rml.start_hour = *hour;
			}
			if(has_mis_light)
				rml.sun_dir = float3(-mis_light[8], mis_light[7], -mis_light[6]);
			rml.lights = retail_lights;
			rml.save(ed_doc.addChild("retail_lighting"));
		}

		if(has_mis_light) {
			auto node = ed_doc.addChild("mis_lighting");
			node.addAttrib("colour_a", float3(mis_light[0], mis_light[1], mis_light[2]));
			node.addAttrib("colour_b", float3(mis_light[3], mis_light[4], mis_light[5]));
			node.addAttrib("direction", float3(mis_light[6], mis_light[7], mis_light[8]));
		}

		if(!ambient_emitters.empty()) {
			auto a_root = ed_doc.addChild("ambient_emitters");
			for(const auto &ae : ambient_emitters) {
				auto node = a_root.addChild("ambient_emitter");
				node.addAttrib("pos", ae.pos);
				node.addAttrib("radius", ae.radius);
				node.addAttrib("sound", ed_doc.own(ae.sound));
				if(!ae.tag.empty())
					node.addAttrib("tag", ed_doc.own(ae.tag));
			}
		}

		// Export full <Trigger>\0 bytecode from <TriggerManager>\0 into sibling <trigger_script>
		if(tm_pos != -1) {
			auto readI16Local = [&](int off) -> i16 {
				i16 v = 0;
				memcpy(&v, bytes.data() + off, 2);
				return v;
			};
			auto sanitizeAscii = [](const string &s) -> string {
				string out;
				out.reserve(s.size());
				for(unsigned char ch : s) {
					if(ch >= 32 && ch < 127)
						out.push_back((char)ch);
				}
				return out;
			};
			auto isPrintable = [](const string &s) -> bool {
				if(s.empty())
					return false;
				for(unsigned char ch : s)
					if(ch < 32 || ch >= 127)
						return false;
				return true;
			};
			auto isConditionOp = [](const string &op_name) -> bool {
				string lo = toLower(op_name);
				return lo == "variable" || lo == "speech occured" || lo == "speech occurred" ||
					   lo == "quantity - unit" || lo == "quantity - player" ||
					   lo == "quantity - player kills" ||
					   lo == "quantity - team" || lo == "quantity - vehicle" ||
					   lo == "quantity - mission" || lo == "quantity - inventory" ||
					   lo == "quantity - entity" || lo == "check object script state" ||
					   lo == "object script state" || lo == "can see" ||
					   lo == "skill use occured" || lo == "skill use occurred" ||
					   lo == "player move state" || lo == "all alive at exit grid" ||
					   lo == "unit in zone" || lo == "team in zone" || lo == "player in zone" ||
					   lo == "entity in zone" || lo == "vehicle in zone" || lo == "timer" ||
					   lo == "check timer" || lo == "timer expired" || lo == "always" ||
					   lo == "true" || lo == "never" || lo == "false" || lo == "random" ||
					   lo == "chance" || lo == "health" || lo == "unit health" ||
					   lo == "check health" || lo == "unit health percent" ||
					   lo == "check health percent" || lo == "unit stat" ||
					   lo == "check stat" || lo == "check unit stat" || lo == "actor stat" ||
					   lo == "stat check" || lo == "door state" || lo == "is door open" ||
					   lo == "switch state" || lo == "check switch" || lo == "item in inventory" ||
					   lo == "has item" || lo == "unit has item" || lo == "actor has item" ||
					   lo == "unit alive" || lo == "unit dead" ||
					   lo == "is alive" || lo == "is dead" || lo == "objective complete" ||
					   lo == "check objective" || lo == "mission variable" ||
					   lo == "campaign variable" || lo == "global variable" ||
					   lo == "team alignment" || lo == "check team alignment" ||
					   lo == "skill check" || lo == "difficulty" || lo == "time of day" ||
					   lo == "combat mode" || lo == "gui open";
			};

			struct ParsedOp {
				bool is_cond = false;
				string name;
				string p1;
				string p2;
				string p3;
				string p4;
				int v = 0;
				int v2 = 0;
				bool has_v = false;
				bool has_v2 = false;
				string cmp_op;
				bool negate = false;
				bool is_or = false;
				bool campaign = false; // "Campaign" scope flag of Variable / Set Variable
				string loc;			   // Location argument (vtype 21): a named zone
				bool outside = false;  // Zone of death "Outside location"
				bool blocking = false; // action ESH "blocking" (BOS.exe 0x68c92e, action +0x6)
			};
			struct ParsedTrigger {
				string name;
				bool repeatable = false;
				float interval = 1.0f; // Trigger +0x4: seconds between condition checks
				vector<ParsedOp> ops;
			};

			int tm_start = tm_pos + 17;
			int tm_end = (int)bytes.size();

			vector<int> trig_starts;
			int search_pos = tm_start;
			while(search_pos < tm_end) {
				int tp = findTag("<Trigger>\0", 10, search_pos);
				if(tp == -1)
					break;
				trig_starts.push_back(tp);
				search_pos = tp + 10;
			}

			vector<ParsedTrigger> parsed_triggers;
			for(size_t ti = 0; ti < trig_starts.size(); ti++) {
				int t_start = trig_starts[ti];
				int t_end = (ti + 1 < trig_starts.size()) ? trig_starts[ti + 1] : tm_end;

				ParsedTrigger ptrig;
				ptrig.name = "Trigger_" + std::to_string(ti);

				// Locate first <esh>\01\0 in this trigger block to bound header scan
				int first_esh = t_end;
				for(int scan = t_start + 10; scan <= t_end - 8; scan++) {
					if(memcmp(bytes.data() + scan, "<esh>\0", 6) == 0 && bytes[scan + 6] == '1' &&
					   bytes[scan + 7] == '\0') {
						first_esh = scan;
						break;
					}
				}

				// Skip "<Trigger>\0" + version string (e.g. "4\0")
				int hdr = t_start + 10;
				if(hdr + 2 <= first_esh && bytes[hdr] >= '0' && bytes[hdr] <= '9' &&
				   bytes[hdr + 1] == '\0')
					hdr += 2;

				// Extract length-prefixed trigger name from header before first <esh>
				for(int h = hdr; h + 4 < first_esh; h++) {
					i32 nlen = readI32(h);
					if(nlen >= 1 && nlen <= 128 && h + 4 + nlen <= first_esh) {
						string cand(bytes.data() + h + 4, nlen);
						while(!cand.empty() && cand.back() == '\0')
							cand.pop_back();
						if(isPrintable(cand)) {
							ptrig.name = std::move(cand);
							// Header after the name: f32 (1.0 / 2.0) + 6 bytes; the last byte is
							// the re-arm (repeatable) flag.
							int after_name = h + 4 + nlen;
							// Trigger stream (0x67991d): interval f32 (+0x4), next check f32
							// (+0x8), executing (+0x25), repeatable (+0xc).
							if(after_name + 10 <= first_esh) {
								ptrig.repeatable = bytes[after_name + 9] != 0;
								float iv = readF32(after_name);
								if(iv > 0.0f && iv < 3600.0f)
									ptrig.interval = iv;
							}
							break;
						}
					}
				}

				// Scan all <esh>\01\0 condition/action blocks in [t_start, t_end)
				int pos = t_start + 10;
				while(pos <= t_end - 12) {
					if(memcmp(bytes.data() + pos, "<esh>\0", 6) != 0 || bytes[pos + 6] != '1' ||
					   bytes[pos + 7] != '\0') {
						pos++;
						continue;
					}

					i32 nfields = readI32(pos + 8);
					if(nfields < 0 || nfields > 256) {
						pos += 8;
						continue;
					}

					// Look backward for length-prefixed op name immediately preceding <esh>\01\0
					string op_name;
					for(int back = 3; back <= 64; back++) {
						if(pos - back - 4 < t_start)
							break;
						if(readI32(pos - back - 4) == back) {
							string cand(bytes.data() + pos - back, back);
							while(!cand.empty() && cand.back() == '\0')
								cand.pop_back();
							if(isPrintable(cand)) {
								op_name = std::move(cand);
								break;
							}
						}
					}

					int cur = pos + 12;
					bool parsed_ok = true;
					ParsedOp pop;
					pop.name = sanitizeAscii(op_name);
					pop.is_cond = isConditionOp(pop.name);

					bool has_num_v = false;
					int num_v = 0;
					bool has_num_v2 = false;
					int num_v2 = 0;
					bool has_bool_v = false;
					int bool_v = 0;
					bool has_cmp_op = false;
					string cmp_op_str;
					string metric_s1;
					string metric_s2;

					auto pushStrArg = [&](string &&val, bool primary) {
						if(primary) {
							if(!pop.p1.empty()) {
								if(pop.p2.empty())
									pop.p2 = std::move(pop.p1);
								else if(pop.p3.empty())
									pop.p3 = std::move(pop.p1);
								else if(pop.p4.empty())
									pop.p4 = std::move(pop.p1);
							}
							pop.p1 = std::move(val);
						} else if(pop.p1.empty()) {
							pop.p1 = std::move(val);
						} else if(pop.p2.empty()) {
							pop.p2 = std::move(val);
						} else if(pop.p3.empty()) {
							pop.p3 = std::move(val);
						} else if(pop.p4.empty()) {
							pop.p4 = std::move(val);
						}
					};

					for(int f = 0; f < nfields; f++) {
						if(cur + 4 > t_end) {
							parsed_ok = false;
							break;
						}
						i32 name_len = readI32(cur);
						cur += 4;
						if(name_len < 0 || name_len > 256 || cur + name_len + 8 > t_end) {
							parsed_ok = false;
							break;
						}
						string fname(bytes.data() + cur, name_len);
						while(!fname.empty() && fname.back() == '\0')
							fname.pop_back();
						cur += name_len;
						i32 vtype = readI32(cur);
						cur += 4;
						i32 vsize = readI32(cur);
						cur += 4;
						if(vsize < 0 || cur + vsize > t_end) {
							parsed_ok = false;
							break;
						}

						string lo_fname = toLower(fname);
						if((vtype == 4 || vtype == 8 || vtype == 9 || vtype == 19) && vsize >= 4) {
							i32 slen = readI32(cur);
							if(slen >= 0 && 4 + slen <= vsize) {
								string sval(bytes.data() + cur + 4, slen);
								while(!sval.empty() && sval.back() == '\0')
									sval.pop_back();
								sval = sanitizeAscii(sval);
								if(!sval.empty()) {
									string lo_sval = toLower(sval);
									if((lo_fname == "logic" || lo_fname == "combinator" ||
										lo_fname == "boolean" || lo_fname == "operator") &&
									   lo_sval == "or") {
										pop.is_or = true;
									} else if((lo_fname == "not" || lo_fname == "negate" ||
											   lo_fname == "invert") &&
											  (lo_sval == "true" || lo_sval == "1" ||
											   lo_sval == "yes")) {
										pop.negate = true;
									} else {
										bool is_primary =
											(lo_fname == "add objective" ||
											 lo_fname == "complete objective" ||
											 lo_fname == "text label" || lo_fname == "variable" ||
											 lo_fname == "variable name" || lo_fname == "timer" ||
											 lo_fname == "to timer" || lo_fname == "unit" ||
											 lo_fname == "set unit" ||
											 lo_fname == "set click speech for unit" ||
											 lo_fname == "set random speech for unit" ||
											 lo_fname == "kill unit" || lo_fname == "on unit" ||
											 lo_fname == "bink file" || lo_fname == "entity" ||
											 lo_fname == "tag" || lo_fname == "door" ||
											 lo_fname == "speech" || lo_fname == "mission");
										pushStrArg(std::move(sval), is_primary);
									}
								}
							}
						} else if(vtype == 17 && vsize >= 2) {
							unsigned char scope = (unsigned char)bytes[cur];
							unsigned char pid = (unsigned char)bytes[cur + 1];
							string pref = (scope == 3 ? string("team_") : string("player_")) +
										  std::to_string((int)pid);
							pushStrArg(std::move(pref), false);
						} else if(vtype == 18 && vsize == 5) {
							unsigned char cmp_code = (unsigned char)bytes[cur];
							i16 min_val = readI16Local(cur + 1);
							i16 max_val = readI16Local(cur + 3);
							if(min_val != max_val) {
								num_v = std::min((int)min_val, (int)max_val);
								num_v2 = std::max((int)min_val, (int)max_val);
								has_num_v = true;
								has_num_v2 = true;
								cmp_op_str = "range";
							} else {
								num_v = (int)min_val;
								has_num_v = true;
								switch(cmp_code) {
								case 0: cmp_op_str = "<"; break;
								case 1: cmp_op_str = ">"; break;
								case 2: cmp_op_str = "=="; break; // "Exactly" (BOS.exe 0x66fe60)
								case 3: cmp_op_str = ">="; break;
								case 4: cmp_op_str = "!="; break;
								case 5: cmp_op_str = "=="; break;
								default: cmp_op_str = "=="; break;
								}
							}
							has_cmp_op = true;
						} else if(vtype == 21 && vsize >= 4) {
							// Location (named zone): Zone of death "Location", Quantity "at"
							i32 slen = readI32(cur);
							if(slen > 0 && 4 + slen <= vsize) {
								string sval(bytes.data() + cur + 4, slen);
								while(!sval.empty() && sval.back() == '\0')
									sval.pop_back();
								pop.loc = sanitizeAscii(sval);
							}
						} else if(vtype == 20 && vsize >= 4) {
							i32 len1 = readI32(cur);
							if(len1 >= 0 && 4 + len1 <= vsize) {
								string s1(bytes.data() + cur + 4, len1);
								while(!s1.empty() && s1.back() == '\0')
									s1.pop_back();
								metric_s1 = sanitizeAscii(s1);
								if(4 + len1 + 4 <= vsize) {
									i32 len2 = readI32(cur + 4 + len1);
									if(len2 >= 0 && 8 + len1 + len2 <= vsize) {
										string s2(bytes.data() + cur + 8 + len1, len2);
										while(!s2.empty() && s2.back() == '\0')
											s2.pop_back();
										metric_s2 = sanitizeAscii(s2);
									}
								}
							}
						} else if(vtype == 3 && vsize >= 4) {
							i32 iv = readI32(cur);
							if(lo_fname == "not" || lo_fname == "negate" || lo_fname == "invert" ||
							   lo_fname == "inverted") {
								pop.negate = (iv != 0);
							} else if(lo_fname == "or" || lo_fname == "is_or" ||
									  lo_fname == "logic_or") {
								pop.is_or = (iv != 0);
							} else if(!has_num_v) {
								num_v = iv;
								has_num_v = true;
							} else if(!has_num_v2) {
								num_v2 = iv;
								has_num_v2 = true;
							}
						} else if(vtype == 2 && vsize == 4) {
							if(!has_num_v) {
								float fv = readF32(cur);
								num_v = (int)(fv >= 0.0f ? fv + 0.5f : fv - 0.5f);
								has_num_v = true;
							}
						} else if(vtype == 22 && vsize == 5) {
							i16 min_val = readI16Local(cur + 1);
							i16 max_val = readI16Local(cur + 3);
							num_v = std::max((int)min_val, (int)max_val);
							has_num_v = true;
						} else if(vtype == 1 && vsize >= 1) {
							int bv = (bytes[cur] != 0) ? 1 : 0;
							if(lo_fname == "repeatable" || lo_fname == "repeat")
								ptrig.repeatable = (bv != 0);
							else if(lo_fname == "outside location")
								pop.outside = (bv != 0);
							else if(lo_fname == "blocking")
								pop.blocking = (bv != 0);
							else if(lo_fname == "campaign")
								pop.campaign = (bv != 0);
							else if(lo_fname == "not" || lo_fname == "negate" ||
									lo_fname == "invert" || lo_fname == "inverted")
								pop.negate = (bv != 0);
							else if(lo_fname == "or" || lo_fname == "is_or" ||
									lo_fname == "logic_or")
								pop.is_or = (bv != 0);
							else if(!has_bool_v) {
								bool_v = bv;
								has_bool_v = true;
							}
						}

						cur += vsize;
					}

					if(!parsed_ok) {
						pos += 8;
						continue;
					}
					pos = cur;

					if(pop.p2.empty() && (has_cmp_op || !metric_s1.empty())) {
						string metric_prefix;
						string lo_m1 = toLower(metric_s1);
						if(lo_m1 == "deaths")
							metric_prefix = "Deaths:";
						else if(lo_m1 == "attribute" && !metric_s2.empty())
							metric_prefix = metric_s2 + ":";
						else if(!lo_m1.empty() && lo_m1 != "alive")
							metric_prefix = metric_s1 + ":";
						string cmp_suffix =
							has_cmp_op ? cmp_op_str : (metric_prefix.empty() ? string("") : string("=="));
						string combined = metric_prefix + cmp_suffix;
						if(!combined.empty())
							pop.p2 = std::move(combined);
					}
					if(has_cmp_op)
						pop.cmp_op = std::move(cmp_op_str);

					if(has_num_v) {
						pop.v = num_v;
						pop.has_v = true;
					} else if(has_bool_v) {
						pop.v = bool_v;
						pop.has_v = true;
					}
					if(has_num_v2) {
						pop.v2 = num_v2;
						pop.has_v2 = true;
					}

					if(!pop.name.empty())
						ptrig.ops.push_back(std::move(pop));
				}

				if(!ptrig.ops.empty())
					parsed_triggers.push_back(std::move(ptrig));
			}

			if(!parsed_triggers.empty()) {
				auto tscript = ed_doc.addChild("trigger_script");
				for(const auto &tr : parsed_triggers) {
					auto tnode = tscript.addChild("tr");
					tnode.addAttrib("name", ed_doc.own(tr.name));
					tnode.addAttrib("rep", tr.repeatable ? 1 : 0);
					if(tr.interval != 1.0f)
						tnode.addAttrib("iv", tr.interval);
					for(const auto &op : tr.ops) {
						auto onode = tnode.addChild("op");
						onode.addAttrib("kind", op.is_cond ? "cond" : "act");
						onode.addAttrib("name", ed_doc.own(op.name));
						if(!op.p1.empty())
							onode.addAttrib("p1", ed_doc.own(op.p1));
						if(!op.p2.empty())
							onode.addAttrib("p2", ed_doc.own(op.p2));
						if(!op.p3.empty())
							onode.addAttrib("p3", ed_doc.own(op.p3));
						if(!op.p4.empty())
							onode.addAttrib("p4", ed_doc.own(op.p4));
						if(!op.cmp_op.empty())
							onode.addAttrib("op", ed_doc.own(op.cmp_op));
						if(op.has_v)
							onode.addAttrib("v", op.v);
						if(op.has_v2)
							onode.addAttrib("v2", op.v2);
						if(op.negate)
							onode.addAttrib("negate", 1);
						if(op.is_or)
							onode.addAttrib("logic", "or");
						if(op.campaign)
							onode.addAttrib("campaign", 1);
						if(!op.loc.empty())
							onode.addAttrib("loc", ed_doc.own(op.loc));
						if(op.outside)
							onode.addAttrib("outside", 1);
						if(op.blocking && !op.is_cond)
							onode.addAttrib("blk", 1);
					}
				}
			}
		}

		// Retail "Climbable" tile instances (flag 0x10): the ladders (ladders.h)
		if(!climbable_tiles.empty()) {
			auto cnode = ed_doc.addChild("climbable_tiles");
			for(auto &pos : climbable_tiles)
				cnode.addChild("i").addAttrib("pos", pos);
			printf("Climbable tiles: %d\n", (int)climbable_tiles.size());
		}

		if(is_mod_base &&
		   (sp_doc.child("entity_map") || sp_doc.child("climbable_tiles") ||
			sp_doc.child("trigger_script") ||
			sp_doc.child("waypoints") || sp_doc.child("lights") || sp_doc.child("tagged_items") || sp_doc.child("object_states") ||
			sp_doc.child("ambient_emitters")))
			sp_doc.save(sp_doc_path).check();
	}

	return doc.save(sr_out);
}

//	Saver("mission.dec") & bytes;

//	for(int n = 0; n < bytes.size(); n++)
//		printf("%c", bytes[n] < 32? '.' : bytes[n]);

}
