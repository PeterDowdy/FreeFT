// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "tile_map.h"

#include "game/tile.h"

#include <algorithm>
#include <climits>
#include <cstring>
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

		printf("Constructing... from: %d elements\n", (int)instances.size());
		for(int n = 0; n < (int)instances.size(); n++) {
			Instance &inst = instances[n];
			if(is_black_tile[inst.tile_id] && (inst.pos.y - box_min.y) >= 20)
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

	bool skip_entities =
		(base_map_name == "mission02" || base_map_name == "mission05" || base_map_name == "mission06");
	bool is_bunker = (base_map_name.size() >= 6 && base_map_name.compare(0, 6, "bunker") == 0);

	if(!skip_entities && box_min.x != INT_MAX && out.dimensions().x >= 2 && out.dimensions().y >= 2) {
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
		};

		vector<DoorSpec> doors;
		vector<ContainerSpec> containers;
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

				bool is_character = (lo_path.find("characters/") != string::npos ||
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

				if(lo_path.find("lights/") != string::npos ||
				   lo_path.find("misc/") != string::npos ||
				   lo_path.find("effects/") != string::npos)
					continue;

				if(is_character) {
					const char *proto_id = "male";
					if(lo_combined.find("raidermalehuge") != string::npos)
						proto_id = "raider_huge";
					else if(lo_combined.find("raiderfemale") != string::npos)
						proto_id = "raider_female";
					else if(lo_combined.find("raider") != string::npos)
						proto_id = "raider_male";
					else if(lo_combined.find("mutant") != string::npos)
						proto_id = "mutant";
					else if(lo_combined.find("ghoul") != string::npos)
						proto_id = "ghoul";
					else if(lo_combined.find("robot") != string::npos)
						proto_id = "robot";
					else if(lo_combined.find("wolf") != string::npos ||
							lo_combined.find("scorpion") != string::npos ||
							lo_combined.find("critter") != string::npos)
						proto_id = "rad_scorpion";
					else if(lo_combined.find("bospower") != string::npos ||
							lo_combined.find("metalmale") != string::npos ||
							lo_combined.find("sarge") != string::npos)
						proto_id = "male";
					else if(lo_combined.find("bosscribe") != string::npos ||
							lo_combined.find("boselder") != string::npos ||
							lo_combined.find("tribalfemale") != string::npos ||
							lo_combined.find("female") != string::npos)
						proto_id = "female";
					else if(lo_combined.find("dummy") != string::npos)
						proto_id = "male";

					int faction_id = 2;
					if(is_bunker || player_index == 5 || tag_name == "Elder" || lo_tag == "elder" ||
					   lo_path.find("elder") != string::npos)
						faction_id = 0;

					ActorSpec spec{float3(fx, fy, fz), angle, proto_id, faction_id, tag_name, {}};
					if(faction_id != 0) {
						if(lo_combined.find("dummy") != string::npos) {
							// Unarmed target dummy
						} else if(strcmp(proto_id, "rad_scorpion") == 0) {
							// Uses _scorpion_claws
						} else if(lo_path.find("sniper") != string::npos) {
							spec.items.push_back({"weapon", "ak47", 1});
							spec.items.push_back({"ammo", "762mm", 90});
						} else if(lo_path.find("moron") != string::npos) {
							spec.items.push_back({"weapon", "club", 1});
						} else {
							spec.items.push_back({"weapon", "beretta", 1});
							spec.items.push_back({"ammo", "9mm_ball", 60});
						}
					}
					actors.push_back(std::move(spec));
				} else if(lo_path.find("door") != string::npos ||
						  lo_sprite.find("door") != string::npos) {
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
				} else if(lo_combined.find("container") != string::npos ||
						  lo_combined.find("locker") != string::npos ||
						  lo_combined.find("safe") != string::npos ||
						  lo_combined.find("pot") != string::npos) {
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
					if(lo_zname.find("exitgrid") != string::npos ||
					   lo_zname.find("exit") != string::npos) {
						string target_map;
						if(base_map_name == "tut1")
							target_map = "tut2a.xml";
						else if(base_map_name == "tut2a")
							target_map = "tut2b.xml";
						else if(base_map_name == "tut2b")
							target_map = "tut2c.xml";
						else if(base_map_name == "tut2c")
							target_map = "bunker01.xml";
						triggers.push_back(
							TriggerSpec{zpos, zsize, "exit_zone", std::move(zname), std::move(target_map)});
					} else if(base_map_name == "tut1" &&
							  (zname == "Room1Dummy2" || zname == "Room2" || zname == "Room3" ||
							   zname == "Room4" || zname == "SneakZone" || zname == "BOSElder")) {
						triggers.push_back(TriggerSpec{zpos, zsize, "speech_zone", std::move(zname), ""});
					}
				}
			}
			wz_pos = findTag("<world_zone>\0", 13, wz_pos + 13);
		}

		if(base_map_name == "bunker01") {
			float ex = std::clamp(70.0f, 0.0f, std::max(0.0f, map_w - 1.0f));
			float ey = 2.0f;
			float ez = std::clamp(278.0f, 0.0f, std::max(0.0f, map_h - 1.0f));
			float bx = std::min(20.0f, map_w - ex);
			float by = 10.0f;
			float bz = std::min(20.0f, map_h - ez);
			triggers.push_back(
				TriggerSpec{float3(ex, ey, ez), float3(bx, by, bz), "exit_zone", "BunkerExit", ""});
		}

		int entity_count =
			(int)(doors.size() + containers.size() + actors.size() + triggers.size());
		if(entity_count > 0) {
			auto emap = doc.addChild("entity_map");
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

			for(const auto &c : containers) {
				auto node = emap.addChild("container");
				node.addAttrib("pos", c.pos);
				if(c.angle != 0.0f)
					node.addAttrib("angle", c.angle);
				node.addAttrib("proto_type", "container");
				node.addAttrib("proto_id", c.proto_id);

				auto inv = node.addChild("inventory");
				inv.addAttrib("count", 4);
				auto addItem = [&](const char *ptype, const char *pid, int cnt) {
					auto item = inv.addChild("item");
					item.addAttrib("proto_type", ptype);
					item.addAttrib("proto_id", pid);
					item.addAttrib("count", cnt);
				};
				addItem("weapon", "uzi", 1);
				addItem("ammo", "9mm_ball", 120);
				addItem("weapon", "knife", 1);
				addItem("armour", "leather_armour", 1);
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
					node.addAttrib("tag", doc.own(a.tag));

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
				if(!t.tag.empty())
					node.addAttrib("tag", doc.own(t.tag));
				if(!t.target_map.empty())
					node.addAttrib("target_map", doc.own(t.target_map));
			}
		}
	}

	return doc.save(sr_out);
}

//	Saver("mission.dec") & bytes;

//	for(int n = 0; n < bytes.size(); n++)
//		printf("%c", bytes[n] < 32? '.' : bytes[n]);

}
