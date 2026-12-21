// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/level.h"
#include "res_manager.h"
#include <algorithm>
#include <filesystem>
#include <fwk/io/file_system.h>
#include <zlib.h>

namespace game {

static vector<char> applyPatch(vector<char> &orig, vector<char> &patch) {
	auto patch_lines = splitLines({patch.data(), patch.size()});
	vector<Str> out_lines;

	Str checksum_line = patch_lines.front();
	patch_lines.erase(patch_lines.begin());

	{
		char func_name[64] = "";
		unsigned int target_checksum = ~0u;
		sscanf(checksum_line.data(), "%32s %x", func_name, &target_checksum);

		ASSERT(strcmp(func_name, "CRC32") == 0);
		unsigned int checksum = crc32(0, (const unsigned char *)orig.data(), orig.size());

		if(checksum != target_checksum)
			printf("Warning: Checksum test failed (expected: %08x got: %08x). "
				   "Make sure that map version is correct.\n",
				   target_checksum, checksum);
	}

	vector<Str> orig_lines = splitLines({orig.data(), orig.size()});
	if(orig_lines.empty())
		orig_lines.push_back("");

	int optr = orig_lines.size() - 1;
	for(int n = 0; n < patch_lines.size(); n++) {
		int line = -1, end_line = -1;
		char command = 0;

		sscanf(patch_lines[n].data(), "%d%c", &line, &command);
		if(command == ',')
			sscanf(strchr(patch_lines[n].data(), ',') + 1, "%d%c", &end_line, &command);

		if(end_line == -1)
			end_line = line;
		if(line != 0)
			line--;
		if(end_line != 0)
			end_line--;

		ASSERT(line >= 0 && end_line >= line);
		ASSERT(command == 'c' || command == 'a' || command == 'd');

		while(optr > end_line)
			out_lines.push_back(orig_lines[optr--]);

		if(command == 'c' || command == 'a') {
			int first_line = ++n;
			while(n < patch_lines.size() && patch_lines[n] != ".")
				n++;
			for(int i = n - 1; i >= first_line; i--)
				out_lines.push_back(patch_lines[i]);
		}

		if(command == 'a')
			while(optr >= line)
				out_lines.push_back(orig_lines[optr--]);
		else
			optr = line - 1;
	}

	while(optr >= 0)
		out_lines.push_back(orig_lines[optr--]);

	vector<char> out;
	std::reverse(out_lines.begin(), out_lines.end());
	for(int n = 0; n < (int)out_lines.size(); n++) {
		out.insert(out.end(), out_lines[n].begin(), out_lines[n].end());
		out.push_back('\n');
	}

	return out;
}

Level::Level() : entity_map(tile_map) {}

Ex<void> Level::load(ZStr map_name) {
	XmlDocument doc;

	auto &res_mgr = ResManager::instance();

	auto file_name = format("maps/%", map_name);
	if(file_name.ends_with(".mod")) {
		string orig_file_name = file_name.substr(0, file_name.size() - 4);
		orig_file_name += ".xml";

		auto orig = res_mgr.getOther(orig_file_name);
		auto mod = res_mgr.getOther(file_name);
		vector<char> patched = applyPatch(orig, mod);
		doc = EX_PASS(XmlDocument::make(patched));
	} else {
		auto xml_data = res_mgr.getOther(file_name);
		doc = EX_PASS(XmlDocument::make(xml_data));
	}

	EXPECT(tile_map.loadFromXML(doc));
	retail_lighting.load(doc.child("retail_lighting"));
	// .mod bases and maps without entities keep the retail layer in <map>.sp.xml
	if(!retail_lighting.valid) {
		string base = file_name.ends_with(".mod") ? file_name.substr(0, file_name.size() - 4) :
					  file_name.ends_with(".xml") ? file_name.substr(0, file_name.size() - 4) :
													string();
		string sp_rel = base + ".sp.xml";
		std::error_code ec;
		if(!base.empty() &&
		   std::filesystem::exists(format("%%", res_mgr.dataPath(), sp_rel), ec))
			if(auto sp_data = res_mgr.getOther(sp_rel); !sp_data.empty())
				if(auto sp_doc = XmlDocument::make(sp_data))
					retail_lighting.load(sp_doc->child("retail_lighting"));
	}
	climbable_tiles.clear();
	has_climbable_tiles = false;
	auto loadClimbable = [&](const XmlDocument &src) {
		if(auto cnode = src.child("climbable_tiles")) {
			has_climbable_tiles = true;
			for(auto inode = cnode.child("i"); inode; inode = inode.sibling("i"))
				climbable_tiles.emplace_back(inode.attrib<int3>("pos"));
		}
	};
	loadClimbable(doc);
	if(!file_name.ends_with(".mod") && !doc.child("entity_map") && file_name.ends_with(".xml")) {
		string sp_rel = file_name.substr(0, file_name.size() - 4) + ".sp.xml";
		string sp_full = format("%%", res_mgr.dataPath(), sp_rel);
		std::error_code ec;
		if(std::filesystem::exists(sp_full, ec)) {
			auto sp_data = res_mgr.getOther(sp_rel);
			if(!sp_data.empty()) {
				auto sp_doc = EX_PASS(XmlDocument::make(sp_data));
				loadClimbable(sp_doc);
				return entity_map.loadFromXML(sp_doc);
			}
		}
	}
	EXPECT(entity_map.loadFromXML(doc));
	if(file_name.ends_with(".mod")) {
		// .mod campaign maps keep their own entities; the converted retail layer (.sp.xml) adds
		// the retail Breakable scenery (mission02 still, mission06 generators)
		string sp_rel = file_name.substr(0, file_name.size() - 4) + ".sp.xml";
		string sp_full = format("%%", res_mgr.dataPath(), sp_rel);
		std::error_code ec;
		if(std::filesystem::exists(sp_full, ec)) {
			auto sp_data = res_mgr.getOther(sp_rel);
			if(!sp_data.empty()) {
				auto sp_doc = EX_PASS(XmlDocument::make(sp_data));
				loadClimbable(sp_doc);
				for(auto node = sp_doc.child("entity_map").child(); node; node = node.sibling())
					if(Str(node.name()) == "breakable")
						entity_map.add(Dynamic<Entity>(Entity::construct(node)));
			}
		}
	}
	return {};
}

Ex<void> Level::save(ZStr file_name) const {
	XmlDocument doc;
	tile_map.saveToXML(doc);
	entity_map.saveToXML(doc);
	return doc.save(format("data/maps/%", file_name));
}

}
