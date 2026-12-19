// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/retail_entities.h"

#include "game/retail_item_map.h"

#include <algorithm>
#include <cstring>

namespace game::retail {

const EshField *Entity::find(Str name) const {
	for(auto &field : fields)
		if(Str(field.name) == name)
			return &field;
	return nullptr;
}

i32 EntityTable::readI32(int off) const {
	i32 v = 0;
	memcpy(&v, m_bytes.data() + off, 4);
	return v;
}

bool EntityTable::parse(int pos, int end) {
	m_classes.clear();
	m_slots.clear();
	int size = m_bytes.size();
	end = std::min(end, size);
	auto has = [&](int p, int n) { return p >= 0 && p + n <= end; };

	// "<entity_file>\0" + version string
	pos += 14;
	while(pos < end && m_bytes[pos] != 0)
		pos++;
	pos++;
	if(!has(pos, 4))
		return false;
	int num_classes = readI32(pos);
	pos += 4;
	if(num_classes <= 0 || num_classes > 1024)
		return false;
	for(int n = 0; n < num_classes; n++) {
		if(!has(pos, 4))
			return false;
		int len = readI32(pos);
		pos += 4;
		if(len < 0 || !has(pos, len))
			return false;
		string name(m_bytes.data() + pos, len);
		while(!name.empty() && name.back() == 0)
			name.pop_back();
		m_classes.emplace_back(std::move(name));
		pos += len;
	}
	pos += 8; // u16, u16, i32

	while(has(pos, 4) && pos < end - 4) {
		u16 salt, cls;
		memcpy(&salt, m_bytes.data() + pos, 2);
		memcpy(&cls, m_bytes.data() + pos + 2, 2);
		pos += 4;
		Entity ent;
		if(cls == 0xffff) {
			pos += 2;
			m_slots.emplace_back(std::move(ent));
			continue;
		}
		if(cls >= m_classes.size() || !has(pos, 8) || memcmp(m_bytes.data() + pos, "<esh>\0", 6) != 0)
			return false;
		pos += 6;
		while(pos < end && m_bytes[pos] != 0)
			pos++;
		pos++;
		if(!has(pos, 4))
			return false;
		int num_fields = readI32(pos);
		pos += 4;
		if(num_fields < 0 || num_fields > 10000)
			return false;
		ent.cls = cls;
		ent.salt = salt;
		ent.fields.reserve(num_fields);
		for(int f = 0; f < num_fields; f++) {
			if(!has(pos, 4))
				return false;
			int name_len = readI32(pos);
			pos += 4;
			if(name_len < 0 || name_len > 1024 || !has(pos, name_len + 8))
				return false;
			EshField field;
			field.name.assign(m_bytes.data() + pos, name_len);
			while(!field.name.empty() && field.name.back() == 0)
				field.name.pop_back();
			pos += name_len;
			field.type = readI32(pos);
			field.size = readI32(pos + 4);
			pos += 8;
			if(field.size < 0 || !has(pos, field.size))
				return false;
			field.offset = pos;
			pos += field.size;
			ent.fields.emplace_back(std::move(field));
		}
		pos += 2; // tail
		m_slots.emplace_back(std::move(ent));
	}
	return true;
}

Str EntityTable::className(const Entity &ent) const {
	return ent.cls >= 0 && ent.cls < m_classes.size() ? Str(m_classes[ent.cls]) : Str();
}

const Entity *EntityTable::resolve(i32 ref) const {
	if(ref == 0)
		return nullptr;
	int idx = int(u32(ref) & 0xffff) - 1;
	int salt = int(u32(ref) >> 16);
	if(idx < 0 || idx >= m_slots.size() || !m_slots[idx].valid() || m_slots[idx].salt != salt)
		return nullptr;
	return &m_slots[idx];
}

const Entity *EntityTable::ref(const Entity &ent, Str name) const {
	auto *field = ent.find(name);
	if(!field || field->type != 12 || field->size < 4)
		return nullptr;
	return resolve(readI32(field->offset));
}

string EntityTable::str(const Entity &ent, Str name) const {
	auto *field = ent.find(name);
	if(!field || !isOneOf(field->type, 4, 8, 9, 19, 21) || field->size < 4)
		return {};
	int len = readI32(field->offset);
	if(len < 0 || 4 + len > field->size)
		return {};
	string out(m_bytes.data() + field->offset + 4, len);
	while(!out.empty() && out.back() == 0)
		out.pop_back();
	return out;
}

Maybe<int> EntityTable::integer(const Entity &ent, Str name) const {
	auto *field = ent.find(name);
	if(!field || field->type != 3 || field->size < 4)
		return none;
	return readI32(field->offset);
}

Maybe<float> EntityTable::real(const Entity &ent, Str name) const {
	auto *field = ent.find(name);
	if(!field || field->type != 2 || field->size != 4)
		return none;
	float v;
	memcpy(&v, m_bytes.data() + field->offset, 4);
	return v;
}

vector<float> EntityTable::reals(const Entity &ent, Str name) const {
	auto *field = ent.find(name);
	if(!field || field->type != 6 || field->size < 4 || field->size % 4)
		return {};
	vector<float> out(field->size / 4);
	memcpy(out.data(), m_bytes.data() + field->offset, field->size);
	return out;
}

bool EntityTable::flag(const Entity &ent, Str name) const {
	auto *field = ent.find(name);
	if(!field || field->type != 1 || field->size < 1)
		return false;
	return m_bytes[field->offset] != 0;
}

vector<int> EntityTable::attribs(const Entity &ent, Str name) const {
	vector<int> out;
	auto *field = ent.find(name);
	if(!field)
		return out;
	int end = field->offset + field->size;
	static const char tag[] = "<attribs>";
	for(int pos = field->offset; pos + 10 <= end; pos++) {
		if(memcmp(m_bytes.data() + pos, tag, 10) != 0) // includes the terminating 0
			continue;
		pos += 10;
		while(pos < end && m_bytes[pos] != 0) // version string ("3")
			pos++;
		pos++;
		for(; pos + 4 <= end; pos += 4)
			out.push_back(readI32(pos));
		break;
	}
	return out;
}

Maybe<int> EntityTable::nestedInteger(const Entity &ent, Str name, Str key) const {
	auto *field = ent.find(name);
	if(!field)
		return none;
	// esh field: i32 name length, name (optionally 0-terminated), i32 type, i32 size, value
	int end = field->offset + field->size;
	int klen = key.size();
	for(int pos = field->offset; pos + 4 + klen + 12 <= end; pos++) {
		int nl = readI32(pos);
		if((nl != klen && nl != klen + 1) || pos + 4 + nl + 12 > end)
			continue;
		if(memcmp(m_bytes.data() + pos + 4, key.data(), klen) != 0)
			continue;
		if(nl == klen + 1 && m_bytes[pos + 4 + klen] != 0)
			continue;
		int vp = pos + 4 + nl;
		if(readI32(vp) == 3 && readI32(vp + 4) == 4)
			return readI32(vp + 8);
	}
	return none;
}

string EntityTable::fileName(const Entity &ent) const {
	string path = toLower(str(ent, "EntPath"));
	std::replace(path.begin(), path.end(), '\\', '/');
	if(auto slash = path.rfind('/'); slash != string::npos)
		path = path.substr(slash + 1);
	if(path.size() > 4 && path.compare(path.size() - 4, 4, ".ent") == 0)
		path.resize(path.size() - 4);
	return path;
}

bool TeamTable::parse(CSpan<char> bytes) {
	player_team.clear();
	alignment.clear();
	auto find = [&](const char *tag, int tag_len, int start) -> int {
		for(int i = max(start, 0); i + tag_len <= bytes.size(); i++)
			if(memcmp(bytes.data() + i, tag, tag_len) == 0)
				return i;
		return -1;
	};
	auto readI32 = [&](int off) {
		i32 v = 0;
		memcpy(&v, bytes.data() + off, 4);
		return v;
	};

	vector<int> starts;
	for(int p = find("<Player>\0" "8\0", 11, 0); p != -1; p = find("<Player>\0" "8\0", 11, p + 5))
		starts.push_back(p);
	int team_pos = find("<Team>\0", 7, 0);
	if(starts.empty() || team_pos == -1)
		return false;
	starts.push_back(team_pos);

	for(int n = 0; n + 1 < starts.size(); n++) {
		int info = find("<PInfoH>", 8, starts[n]);
		if(info == -1 || info + 24 >= starts[n + 1])
			return false;
		player_team.push_back((unsigned char)bytes[info + 24]);
	}

	int num_teams = 0, pos = team_pos;
	team_names.clear();
	while(pos + 13 <= bytes.size() && memcmp(bytes.data() + pos, "<Team>\0", 7) == 0) {
		int len = readI32(pos + 9);
		if(len < 0 || len > 1024 || pos + 13 + len > bytes.size())
			return false;
		string name(bytes.data() + pos + 13, len);
		while(!name.empty() && name.back() == 0)
			name.pop_back();
		team_names.push_back(std::move(name));
		pos += 9 + 4 + len + 5;
		num_teams++;
	}
	int speech_list = find("<speechList>", 12, pos);
	if(num_teams == 0 || speech_list == -1 || speech_list - num_teams * num_teams < pos)
		return false;
	int mat = speech_list - num_teams * num_teams;
	alignment.resize(num_teams, vector<int>(num_teams, 0));
	for(int i = 0; i < num_teams; i++)
		for(int j = 0; j < num_teams; j++)
			alignment[i][j] = (signed char)bytes[mat + i * num_teams + j];
	return true;
}

int TeamTable::squadTeam() const {
	// The squad is player 1. Many maps leave its team at 0 ("No Team"); the squad then belongs to
	// team 1, which is the team every such map names after the Brotherhood.
	return player_team.size() >= 2 && player_team[1] != 0 ? player_team[1] : 1;
}

Maybe<int> TeamTable::teamOf(int player_index) const {
	if(player_index < 0 || player_index >= player_team.size() || player_team.size() < 2)
		return none;
	int team = player_index == 1 ? squadTeam() : player_team[player_index];
	if(team >= alignment.size())
		return none;
	return team;
}

Maybe<int> TeamTable::alignmentToSquad(int player_index) const {
	auto team_idx = teamOf(player_index);
	int squad_team = squadTeam();
	if(!team_idx || squad_team >= alignment.size())
		return none;
	int team = *team_idx;
	if(team == squad_team)
		return 10;
	return min(alignment[team][squad_team], alignment[squad_team][team]);
}

static string normalizeSprite(Str sprite) {
	string out = toLower(sprite);
	std::replace(out.begin(), out.end(), '\\', '/');
	if(out.compare(0, 8, "sprites/") == 0)
		out = out.substr(8);
	if(out.size() > 4 && out.compare(out.size() - 4, 4, ".spr") == 0)
		out.resize(out.size() - 4);
	return out;
}

Maybe<ItemProto> mapItem(Str file_name, Str sprite) {
	for(auto &row : s_retail_item_by_file)
		if(file_name == row.retail)
			return ItemProto{row.proto_type, row.proto_id, row.box_count};
	string lo_sprite = normalizeSprite(sprite);
	if(!lo_sprite.empty())
		for(auto &row : s_retail_item_by_sprite)
			if(lo_sprite == row.retail)
				return ItemProto{row.proto_type, row.proto_id, row.box_count};
	return none;
}

// Retail actor sprite (lower case, without sprites/ and .spr) -> FreeFT actor proto (catalogue §5a).
static const struct {
	const char *sprite;
	ActorSpriteMapping mapping;
} s_actor_sprites[] = {
	{"characters/tribalmale", {"male", nullptr}},
	{"characters/tribalfemale", {"female", nullptr}},
	{"characters/tribalmalelarge", {"tribal_large", nullptr}},
	{"characters/leathermale", {"male", "leather_armour"}},
	{"characters/leatherfemale", {"female", "leather_armour"}},
	{"characters/metalmale", {"male", "metal_armour"}},
	{"characters/metalfemale", {"female", "metal_armour"}},
	{"characters/power", {"male", "power_armour"}},
	{"characters/environmental", {"male", "environmental_armour"}},
	{"characters/sarge", {"sarge", "power_armour"}},
	{"characters/mutant", {"mutant", nullptr}},
	{"characters/mutantarmour", {"mutant", "mutant_armour"}},
	{"characters/ghoul", {"ghoul", nullptr}},
	{"characters/ghoularmour", {"ghoul", "ghoul_armour"}},
	{"characters/raidermale", {"raider_male", nullptr}},
	{"characters/raiderfemale", {"raider_female", nullptr}},
	{"characters/raidermalelarge", {"raider_large", nullptr}},
	{"characters/raidermalehuge", {"raider_huge", nullptr}},
	{"characters/reavermale", {"reaver_male", nullptr}},
	{"characters/reaverfemale", {"reaver_female", nullptr}},
	{"characters/bosscribe", {"bos_scribe", nullptr}},
	{"characters/boselder", {"bos_elder", nullptr}},
	{"characters/citizenmediummale", {"citizen_male", nullptr}},
	{"characters/citizenmediumfemale", {"citizen_female", nullptr}},
	{"characters/citizenalpha", {"citizen_alpha", nullptr}},
	{"characters/citizenthinmale", {"citizen_thin_male", nullptr}},
	{"characters/citizenthinfemale", {"citizen_thin_female", nullptr}},
	{"characters/vaultmale", {"vault_male", nullptr}},
	{"characters/vaultfemale", {"vault_female", nullptr}},
	{"characters/dummy", {"dummy", nullptr}},
	{"characters/beastlord", {"beastlord", nullptr}},
	{"characters/pipboy", {"pipboy", nullptr}},
	{"characters/treadmillman", {"treadmill_man", nullptr}},
	{"items/mission specific/random encounters/treadmillman", {"treadmill_man", nullptr}},
	// mission26 General Barnaky (mis26_Cyborg.ent, tag "general"): his own character sprite
	{"items/mission specific/mission25/cyborggeneral", {"cyborg_general", nullptr}},
	// Unique mission / encounter actors with their own retail sprites (spr-missspec_*.bos,
	// spr-sprites_0.bos); protos from tools/retail_items/gen_actor_protos.py
	{"items/mission specific/mission23/wounded merchant", {"wounded_merchant", nullptr}}, // Kerr
	{"items/mission specific/mission10/super mutant test subject", {"mutant_test_subject", nullptr}},
	{"items/mission specific/mission16/crushedrobot", {"crushed_robot", nullptr}},
	{"items/mission specific/mission24/terminal", {"terminal", nullptr}},
	{"tileset sprites/robotic/cryomed monitor 02 sw", {"cryomed_terminal_sw", nullptr}},
	{"tileset sprites/robotic/cryomed monitor 02 se", {"cryomed_terminal_se", nullptr}},
	{"items/mission specific/mission25/brainjarsw", {"brain_jar", nullptr}},
	{"items/mission specific/mission25/calculator console", {"calculator_console", nullptr}},
	{"items/mission specific/random encounters/morte", {"morte", nullptr}},
	{"items/mission specific/random encounters/brahminator", {"brahminator", nullptr}},
	{"items/mission specific/random encounters/brahminterminator", {"brahmin_terminator", nullptr}},
	{"items/mission specific/random encounters/phil", {"phil", nullptr}},
	{"items/mission specific/random encounters/brahminghost", {"brahmin_ghost", nullptr}},
	{"critters/sdc", {"roach_small", nullptr}},
	{"critters/bdc", {"roach_big", nullptr}},
	{"critters/mdc", {"roach_king", nullptr}},
	{"critters/mutantlizard", {"komodo", nullptr}},
	{"critters/radscorpion", {"rad_scorpion", nullptr}},
	{"critters/deathclaw", {"deathclaw", nullptr}},
	{"critters/deathclawbaby", {"deathclaw_baby", nullptr}},
	{"critters/mutantdog", {"dog", nullptr}},
	{"critters/wolf", {"wolf", nullptr}},
	{"critters/twoheadedbrahmin", {"brahmin", nullptr}},
	{"critters/brahmintippable", {"brahmin_tippable", nullptr}},
	{"critters/giantrat", {"rat", nullptr}},
	{"critters/wasp", {"wasp", nullptr}},
	{"robots/humanoid", {"robot", nullptr}},
	{"robots/scurry", {"robot_scurry", nullptr}},
	{"robots/security", {"robot_security", nullptr}},
	{"robots/smallhover", {"robot_hover", nullptr}},
	{"robots/loadlifter", {"robot_lifter", nullptr}},
	{"robots/behemoth", {"robot_behemoth", nullptr}},
	{"robots/mtt", {"robot_tank", nullptr}},
	{"robots/pacification", {"robot_pacification", nullptr}},
};

Maybe<ActorSpriteMapping> mapActorSprite(Str sprite) {
	string lo = normalizeSprite(sprite);
	for(auto &row : s_actor_sprites)
		if(lo == row.sprite)
			return row.mapping;
	return none;
}

// Rows of the Actor_armours sheet in data/tables.fods (tests.cpp checks they match).
static const char *s_actor_armours[] = {
	"male:leather_armour", "male:metal_armour",
	"male:power_armour", "female:leather_armour",
	"female:metal_armour", "female:power_armour",
	"mutant:mutant_armour", "ghoul:ghoul_armour",
	"male:environmental_armour", "female:environmental_armour",
	"male:environmental_armour_mk2", "female:environmental_armour_mk2",
	"male:tesla_armour", "female:tesla_armour",
	"male:raider_armour", "female:raider_armour",
	"male:raider_armour_mk2", "female:raider_armour_mk2",
	"male:reaver_armour", "female:reaver_armour",
	"male:reaver_armour_mk2", "female:reaver_armour_mk2",
	"male:power_armour_mk2", "female:power_armour_mk2",
	"male:metal_armour_mk2", "female:metal_armour_mk2",
	"male:leather_armour_mk2", "female:leather_armour_mk2",
	"ghoul:ghoul_armour_mk2", "mutant:mutant_armour_mk2",
	"mutant:diablo_plate", "raider_male:raider_armour",
	"raider_male:raider_armour_mk2", "raider_female:raider_armour",
	"raider_female:raider_armour_mk2", "raider_large:raider_armour",
	"raider_large:raider_armour_mk2", "raider_huge:raider_armour",
	"raider_huge:raider_armour_mk2", "reaver_male:reaver_armour",
	"reaver_male:reaver_armour_mk2", "reaver_female:reaver_armour",
	"reaver_female:reaver_armour_mk2", "sarge:power_armour",
	"male:diablo_plate", "male:brahmin_armour",
	"female:diablo_plate", "female:brahmin_armour",
	"raider_male:leather_armour", "raider_male:leather_armour_mk2",
	"raider_male:metal_armour", "raider_male:metal_armour_mk2",
	"raider_male:tesla_armour", "raider_male:environmental_armour",
	"raider_male:environmental_armour_mk2", "raider_male:power_armour",
	"raider_male:power_armour_mk2", "raider_male:reaver_armour",
	"raider_male:reaver_armour_mk2", "raider_male:diablo_plate",
	"raider_male:brahmin_armour", "raider_female:leather_armour",
	"raider_female:leather_armour_mk2", "raider_female:metal_armour",
	"raider_female:metal_armour_mk2", "raider_female:tesla_armour",
	"raider_female:environmental_armour", "raider_female:environmental_armour_mk2",
	"raider_female:power_armour", "raider_female:power_armour_mk2",
	"raider_female:reaver_armour", "raider_female:reaver_armour_mk2",
	"raider_female:diablo_plate", "raider_female:brahmin_armour",
	"reaver_male:leather_armour", "reaver_male:leather_armour_mk2",
	"reaver_male:metal_armour", "reaver_male:metal_armour_mk2",
	"reaver_male:tesla_armour", "reaver_male:environmental_armour",
	"reaver_male:environmental_armour_mk2", "reaver_male:power_armour",
	"reaver_male:power_armour_mk2", "reaver_male:raider_armour",
	"reaver_male:raider_armour_mk2", "reaver_male:diablo_plate",
	"reaver_male:brahmin_armour", "reaver_female:leather_armour",
	"reaver_female:leather_armour_mk2", "reaver_female:metal_armour",
	"reaver_female:metal_armour_mk2", "reaver_female:tesla_armour",
	"reaver_female:environmental_armour", "reaver_female:environmental_armour_mk2",
	"reaver_female:power_armour", "reaver_female:power_armour_mk2",
	"reaver_female:raider_armour", "reaver_female:raider_armour_mk2",
	"reaver_female:diablo_plate", "reaver_female:brahmin_armour",
	"ghoul:environmental_armour", "ghoul:environmental_armour_mk2",
	"ghoul:power_armour", "ghoul:power_armour_mk2",
};

CSpan<const char *> actorArmourRows() { return s_actor_armours; }

bool hasActorArmour(Str actor_proto, Str armour_proto) {
	string key = format("%:%", actor_proto, armour_proto);
	for(auto *row : s_actor_armours)
		if(key == row)
			return true;
	return false;
}

}
