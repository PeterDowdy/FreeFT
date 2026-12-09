// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "tile_map.h"

#include "game/tile.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <set>
#include <fwk/io/file_stream.h>
#include <fwk/io/gzip_stream.h>
#include <fwk/io/memory_stream.h>
#include <fwk/io/xml.h>

//#define LOGGING

#ifndef LOGGING
#define printf(...)
#endif

namespace game {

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

	vector<Tile> tiles;
	TileMap out;
	int3 box_min(INT_MAX, INT_MAX, INT_MAX);
	int3 box_max(INT_MIN, INT_MIN, INT_MIN);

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

				instances.push_back(Instance{pos, size, tile_id});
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
			if(out.findAny(bbox) == -1)
				out.Grid::add(out.findFreeObject(), Grid::ObjectDef(&tiles[inst.tile_id], bbox,
																	IRect(0, 0, 32, 32), ~0u));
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
	bool is_mod_base = is_campaign_mod_base || (base_map_name == "lost vault");
	bool is_bunker = (base_map_name.size() >= 6 && base_map_name.compare(0, 6, "bunker") == 0);

	XmlDocument sp_doc;
	XmlDocument &ed_doc = is_campaign_mod_base ? sp_doc : doc;

	if((!is_mod_base || is_campaign_mod_base) && box_min.x != INT_MAX && out.dimensions().x >= 2 &&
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
		};
		struct DoorSpec {
			float3 pos;
			float angle;
			const char *proto_id;
		};
		struct ContainerSpec {
			float3 pos;
			float angle;
			const char *proto_id;
		};
		struct TurretSpec {
			float3 pos;
			float angle;
			const char *proto_id;
		};
		struct ActorSpec {
			float3 pos;
			float angle;
			const char *proto_id;
			int faction_id;
			string tag;
			vector<ItemSpec> items;
		};
		struct TriggerSpec {
			float3 pos;
			float3 box_size;
			const char *class_name;
			string tag;
			string target_map;
			int damage = 0;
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
				return {{"weapon", "flamer", 1}};
			if(lo_path.find("gatling") != string::npos)
				return {{"weapon", "gatling_laser", 1}, {"ammo", "fusion_cell", 120}};
			if(lo_path.find("minigun") != string::npos || lo_path.find("heavy") != string::npos ||
			   strcmp(proto_id, "robot_behemoth") == 0)
				return {{"weapon", "minigun", 1}, {"ammo", "762mm", 150}};
			if(lo_path.find("gauss") != string::npos)
				return {{"weapon", "gauss_rifle", 1}, {"ammo", "762mm", 60}};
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
				return {{"weapon", "shotgun", 1}, {"ammo", "762mm", 60}};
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

		auto computeExitTargetMap = [](const string &mname) -> string {
			if(mname == "tut1")
				return "tut2a.xml";
			if(mname == "tut2a")
				return "tut2b.xml";
			if(mname == "tut2b")
				return "tut2c.xml";
			if(mname == "tut2c")
				return "bunker01.xml";
			if(mname.size() == 9 && mname.compare(0, 7, "mission") == 0) {
				int num = atoi(mname.c_str() + 7);
				if(num >= 1 && num <= 4)
					return "bunker01.xml";
				if(num >= 5 && num <= 8)
					return "bunker02.xml";
				if(num >= 9 && num <= 12)
					return "bunker03.xml";
				if(num >= 15 && num <= 19)
					return "bunker04.xml";
				if(num >= 21 && num <= 25)
					return "bunker05.xml";
				if(num == 26)
					return "VICTORY";
			}
			return "";
		};

		vector<DoorSpec> doors;
		vector<ContainerSpec> containers;
		vector<TurretSpec> turrets;
		vector<ActorSpec> actors;
		vector<float3> player_char_spawns;
		vector<float3> sp_spawn_positions;
		vector<TriggerSpec> triggers;

		int entity_file_pos = findTag("<entity_file>\0", 14, 0);
		int first_world_zone = findTag("<world_zone>\0", 13, entity_file_pos >= 0 ? entity_file_pos : 0);

		if(entity_file_pos != -1) {
			int entity_end = (first_world_zone != -1 && first_world_zone > entity_file_pos) ?
								 first_world_zone :
								 (int)bytes.size();

			int pos = entity_file_pos + 14;
			while(pos <= entity_end - 12) {
				if(memcmp(bytes.data() + pos, "<esh>\0", 6) != 0) {
					pos++;
					continue;
				}
				if(bytes[pos + 6] != '1' || bytes[pos + 7] != '\0') {
					pos++;
					continue;
				}
				i32 nfields = readI32(pos + 8);
				if(nfields <= 0 || nfields > 10000) {
					pos++;
					continue;
				}

				int cur = pos + 12;
				bool parsed_ok = true;
				bool has_frame = false;
				float tx = 0.0f, ty = 0.0f, tz = 0.0f;
				string ent_path, sprite, tag_name, display_name, race_type;
				i32 player_index = 0;
				i32 anim_rot = 0;

				for(int f = 0; f < nfields; f++) {
					if(cur + 4 > entity_end) {
						parsed_ok = false;
						break;
					}
					i32 name_len = readI32(cur);
					cur += 4;
					if(name_len < 0 || name_len > 1024 || cur + name_len + 8 > entity_end) {
						parsed_ok = false;
						break;
					}
					string fname(bytes.data() + cur, name_len);
					cur += name_len;
					i32 vtype = readI32(cur);
					cur += 4;
					i32 vsize = readI32(cur);
					cur += 4;
					if(vsize < 0 || cur + vsize > entity_end) {
						parsed_ok = false;
						break;
					}

					if(fname == "frame" && vsize == 48) {
						has_frame = true;
						tx = readF32(cur + 9 * 4);
						ty = readF32(cur + 10 * 4);
						tz = readF32(cur + 11 * 4);
					} else if((vtype == 4 || vtype == 8 || vtype == 9) && vsize >= 4) {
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
						}
					} else if(vtype == 3 && vsize >= 4) {
						if(fname == "Player Index")
							player_index = readI32(cur);
						else if(fname == "animationRotation")
							anim_rot = readI32(cur);
					}

					cur += vsize;
				}

				if(!parsed_ok) {
					pos++;
					continue;
				}
				pos = cur;

				if(!has_frame)
					continue;

				float fx = -tz * 4.0f - float(box_min.x);
				float fy = std::max(0.0f, ty * 4.0f - float(box_min.y));
				float fz = -tx * 4.0f - float(box_min.z);
				if(fx < 0.0f || fz < 0.0f || fx >= map_w || fz >= map_h)
					continue;

				float angle = float(((anim_rot % 8) + 8) % 8) * kQuarterPi;

				string lo_path = toLower(ent_path);
				std::replace(lo_path.begin(), lo_path.end(), '\\', '/');
				string lo_sprite = toLower(sprite);
				std::replace(lo_sprite.begin(), lo_sprite.end(), '\\', '/');
				string lo_tag = toLower(tag_name);
				string lo_combined = lo_path + " " + lo_sprite;

				bool is_turret = (lo_path.find("turret") != string::npos ||
								  lo_sprite.find("turret") != string::npos);
				bool is_character = !is_turret && (lo_path.find("characters/") != string::npos ||
												   lo_path.find("critters/") != string::npos ||
												   lo_path.find("robots/") != string::npos ||
												   lo_sprite.find("sprites/characters/") != string::npos ||
												   lo_sprite.find("sprites/critters/") != string::npos ||
												   lo_sprite.find("sprites/robots/") != string::npos);

				if(lo_path.find("singleplayerspawn") != string::npos) {
					sp_spawn_positions.push_back(float3(fx, fy, fz));
					continue;
				}
				if(player_index == 1 && is_character) {
					player_char_spawns.push_back(float3(fx, fy, fz));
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

				if(lo_path.find("lights/") != string::npos)
					continue;

				bool is_misc_or_effect = (lo_path.find("misc/") != string::npos ||
										  lo_path.find("effects/") != string::npos);

				if(is_turret && !is_misc_or_effect) {
					const char *proto_id =
						(lo_combined.find("popup") != string::npos) ? "popup" : "generic";
					turrets.push_back(TurretSpec{float3(fx, fy, fz), angle, proto_id});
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

					doors.push_back(DoorSpec{float3(fx, fy, fz), angle, proto_id});
				} else if(!is_misc_or_effect &&
						  (lo_combined.find("container") != string::npos ||
						   lo_combined.find("locker") != string::npos ||
						   lo_combined.find("safe") != string::npos ||
						   lo_combined.find("pot") != string::npos)) {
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

					containers.push_back(ContainerSpec{float3(fx, fy, fz), angle, proto_id});
				} else if(lo_path.find("trap") != string::npos ||
						  lo_path.find("mine") != string::npos) {
					string trig_tag = !tag_name.empty() ?
										  tag_name :
										  (!display_name.empty() ? display_name : string("Trap"));
					addPointTrigger(float3(fx, fy, fz), float3(8.0f, 6.0f, 8.0f), "trap_zone",
									std::move(trig_tag), 35);
				} else if(lo_path.find("radiation") != string::npos ||
						  lo_path.find("radzone") != string::npos) {
					addPointTrigger(float3(fx, fy, fz), float3(18.0f, 10.0f, 18.0f),
									"radiation_zone", "Radiation", 10);
				} else if(lo_path.find("switch") != string::npos ||
						  lo_path.find("console") != string::npos ||
						  lo_path.find("terminal") != string::npos ||
						  lo_path.find("alarm") != string::npos) {
					string trig_tag = !tag_name.empty() ?
										  tag_name :
										  (!display_name.empty() ? display_name : string("Switch"));
					addPointTrigger(float3(fx, fy, fz), float3(8.0f, 8.0f, 8.0f), "switch_zone",
									std::move(trig_tag));
				} else if(lo_path.find("force") != string::npos ||
						  lo_path.find("barrier") != string::npos) {
					string trig_tag =
						!tag_name.empty() ?
							tag_name :
							(!display_name.empty() ? display_name : string("ForceBarrier"));
					addPointTrigger(float3(fx, fy, fz), float3(10.0f, 10.0f, 10.0f),
									"force_barrier", std::move(trig_tag));
				} else if((lo_path.find("vehicles/") != string::npos ||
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

		// Spawn zones: prefer Player Index == 1 character positions; fall back to SinglePlayerSpawn
		const auto &spawns = !player_char_spawns.empty() ? player_char_spawns : sp_spawn_positions;
		for(const auto &sp : spawns) {
			float sx = std::clamp(sp.x - 6.0f, 0.0f, std::max(0.0f, map_w - 12.0f));
			float sy = std::max(0.0f, sp.y);
			float sz = std::clamp(sp.z - 6.0f, 0.0f, std::max(0.0f, map_h - 12.0f));
			float bx = std::min(12.0f, map_w - sx);
			float by = 10.0f;
			float bz = std::min(12.0f, map_h - sz);
			triggers.push_back(TriggerSpec{float3(sx, sy, sz), float3(bx, by, bz), "spawn_zone", "", ""});
		}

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
					} else if(base_map_name == "tut1" &&
							  (zname == "Room1Dummy2" || zname == "Room2" || zname == "Room3" ||
							   zname == "Room4" || zname == "SneakZone" || zname == "BOSElder")) {
						seen_world_zones.insert(zname);
						triggers.push_back(TriggerSpec{zpos, zsize, "speech_zone", std::move(zname), ""});
					} else if(!zname.empty() && seen_world_zones.insert(zname).second) {
						triggers.push_back(TriggerSpec{zpos, zsize, "generic", std::move(zname), ""});
					}
				}
			}
			wz_pos = findTag("<world_zone>\0", 13, wz_pos + 13);
		}

		if(is_bunker && !has_exit_zone) {
			float ex = 0.0f, ey = 2.0f, ez = 0.0f;
			if(base_map_name == "bunker01") {
				ex = std::clamp(70.0f, 0.0f, std::max(0.0f, map_w - 1.0f));
				ez = std::clamp(278.0f, 0.0f, std::max(0.0f, map_h - 1.0f));
			} else {
				float3 base_sp =
					!spawns.empty() ? spawns.front() : float3(map_w * 0.5f, 2.0f, map_h * 0.5f);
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
			bool has_reinforce = false;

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
					if(lo_action.find("spawn") != string::npos ||
					   lo_action.find("reinforce") != string::npos ||
					   lo_action.find("enable") != string::npos)
						has_reinforce = true;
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

			int mission_timer_secs = 0;
			for(const auto &td : timer_durations) {
				if(std::find(shown_timers.begin(), shown_timers.end(), td.first) !=
				   shown_timers.end())
					mission_timer_secs = std::max(mission_timer_secs, td.second);
			}
			if(mission_timer_secs == 0) {
				for(const auto &td : timer_durations) {
					if(td.second >= 30)
						mission_timer_secs = std::max(mission_timer_secs, td.second);
				}
			}
			if(mission_timer_secs > 0) {
				int clamped = std::clamp(mission_timer_secs, 120, 900);
				triggers.push_back(TriggerSpec{float3(0.0f, 0.0f, 0.0f), float3(1.0f, 1.0f, 1.0f),
											   "speech_zone",
											   "MISSION_TIMER:" + std::to_string(clamped), ""});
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

			if(has_reinforce) {
				triggers.push_back(TriggerSpec{float3(0.0f, 0.0f, 0.0f), float3(1.0f, 1.0f, 1.0f),
											   "speech_zone", "SCRIPT_RULE:REINFORCE", ""});
			}
		}

		int entity_count = (int)(doors.size() + containers.size() + turrets.size() + actors.size() +
								 triggers.size());
		if(entity_count > 0) {
			auto emap = ed_doc.addChild("entity_map");
			emap.addAttrib("size", out.dimensions());
			emap.addAttrib("entity_count", entity_count);

			for(const auto &d : doors) {
				auto node = emap.addChild("door");
				node.addAttrib("pos", d.pos);
				if(d.angle != 0.0f)
					node.addAttrib("angle", d.angle);
				node.addAttrib("proto_type", "door");
				node.addAttrib("proto_id", d.proto_id);
			}

			for(size_t ci = 0; ci < containers.size(); ci++) {
				const auto &c = containers[ci];
				auto node = emap.addChild("container");
				node.addAttrib("pos", c.pos);
				if(c.angle != 0.0f)
					node.addAttrib("angle", c.angle);
				node.addAttrib("proto_type", "container");
				node.addAttrib("proto_id", c.proto_id);

				vector<ItemSpec> loot;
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

				auto inv = node.addChild("inventory");
				inv.addAttrib("count", (int)loot.size());
				for(const auto &it : loot) {
					auto item = inv.addChild("item");
					item.addAttrib("proto_type", it.proto_type);
					item.addAttrib("proto_id", it.proto_id);
					item.addAttrib("count", it.count);
				}
			}

			for(const auto &tu : turrets) {
				auto node = emap.addChild("turret");
				node.addAttrib("pos", tu.pos);
				if(tu.angle != 0.0f)
					node.addAttrib("angle", tu.angle);
				node.addAttrib("proto_type", "turret");
				node.addAttrib("proto_id", tu.proto_id);
			}

			for(const auto &a : actors) {
				auto node = emap.addChild("actor");
				node.addAttrib("pos", a.pos);
				if(a.angle != 0.0f)
					node.addAttrib("angle", a.angle);
				node.addAttrib("proto_type", "actor");
				node.addAttrib("proto_id", a.proto_id);
				node.addAttrib("faction_id", a.faction_id);
				node.addAttrib("sound_variation", 0);
				if(!a.tag.empty())
					node.addAttrib("tag", ed_doc.own(a.tag));

				if(!a.items.empty()) {
					auto inv = node.addChild("inventory");
					inv.addAttrib("count", (int)a.items.size());
					for(const auto &it : a.items) {
						auto item = inv.addChild("item");
						item.addAttrib("proto_type", it.proto_type);
						item.addAttrib("proto_id", it.proto_id);
						item.addAttrib("count", it.count);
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
					   lo == "check health" || lo == "door state" || lo == "is door open" ||
					   lo == "switch state" || lo == "check switch" || lo == "item in inventory" ||
					   lo == "has item" || lo == "unit alive" || lo == "unit dead" ||
					   lo == "is alive" || lo == "is dead" || lo == "objective complete" ||
					   lo == "check objective" || lo == "mission variable" ||
					   lo == "campaign variable" || lo == "global variable" ||
					   lo == "team alignment" || lo == "check team alignment" ||
					   lo == "skill check" || lo == "difficulty" || lo == "time of day" ||
					   lo == "combat mode";
			};

			struct ParsedOp {
				bool is_cond = false;
				string name;
				string p1;
				string p2;
				int v = 0;
				bool has_v = false;
			};
			struct ParsedTrigger {
				string name;
				bool repeatable = false;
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
							int after_name = h + 4 + nlen;
							if(after_name + 2 <= first_esh) {
								unsigned char b0 = (unsigned char)bytes[after_name];
								unsigned char b1 = (unsigned char)bytes[after_name + 1];
								if(b0 <= 1 && b1 <= 1)
									ptrig.repeatable = (b1 != 0);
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
					bool has_bool_v = false;
					int bool_v = 0;
					bool has_cmp_op = false;
					string cmp_op_str;
					string metric_s1;
					string metric_s2;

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
									if(is_primary) {
										if(!pop.p1.empty() && pop.p2.empty())
											pop.p2 = std::move(pop.p1);
										pop.p1 = std::move(sval);
									} else if(pop.p1.empty()) {
										pop.p1 = std::move(sval);
									} else if(pop.p2.empty()) {
										pop.p2 = std::move(sval);
									}
								}
							}
						} else if(vtype == 17 && vsize >= 2) {
							unsigned char scope = (unsigned char)bytes[cur];
							unsigned char pid = (unsigned char)bytes[cur + 1];
							string pref = (scope == 3 ? string("team_") : string("player_")) +
										  std::to_string((int)pid);
							if(pop.p1.empty())
								pop.p1 = std::move(pref);
							else if(pop.p2.empty())
								pop.p2 = std::move(pref);
						} else if(vtype == 18 && vsize == 5) {
							unsigned char cmp_code = (unsigned char)bytes[cur];
							i16 min_val = readI16Local(cur + 1);
							i16 max_val = readI16Local(cur + 3);
							num_v = std::max((int)min_val, (int)max_val);
							has_num_v = true;
							if(cmp_code == 0)
								cmp_op_str = "<";
							else if(cmp_code == 1)
								cmp_op_str = ">";
							else
								cmp_op_str = "==";
							has_cmp_op = true;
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
							if(!has_num_v) {
								num_v = readI32(cur);
								has_num_v = true;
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
							if(!has_bool_v) {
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

					if(has_num_v) {
						pop.v = num_v;
						pop.has_v = true;
					} else if(has_bool_v) {
						pop.v = bool_v;
						pop.has_v = true;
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
					for(const auto &op : tr.ops) {
						auto onode = tnode.addChild("op");
						onode.addAttrib("kind", op.is_cond ? "cond" : "act");
						onode.addAttrib("name", ed_doc.own(op.name));
						if(!op.p1.empty())
							onode.addAttrib("p1", ed_doc.own(op.p1));
						if(!op.p2.empty())
							onode.addAttrib("p2", ed_doc.own(op.p2));
						if(op.has_v)
							onode.addAttrib("v", op.v);
					}
				}
			}
		}

		if(is_campaign_mod_base && (sp_doc.child("entity_map") || sp_doc.child("trigger_script")))
			sp_doc.save(format("data/maps/%.sp.xml", base_map_name)).check();
	}

	return doc.save(sr_out);
}

//	Saver("mission.dec") & bytes;

//	for(int n = 0; n < bytes.size(); n++)
//		printf("%c", bytes[n] < 32? '.' : bytes[n]);

}
