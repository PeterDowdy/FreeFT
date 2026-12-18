// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/item.h"
#include "game/armour.h"
#include "game/weapon.h"
#include "sys/data_sheet.h"

namespace {

const char *s_seq_names[3] = {
	"default",
	"guibig",
	"guismall",
};

const char *s_weapon_modes[3] = {"single", "burst", "both"};

}

namespace game {

ProtoId toProtoId(ItemType id) { return (ProtoId)((int)id + (int)ProtoId::item + 1); }

static vector<Pair<string, int>> parseNamedValues(const char *text) {
	// Format: "name:value name:value ..."
	vector<Pair<string, int>> out;
	TextParser parser(text);
	while(!parser.empty()) {
		string token;
		parser >> token;
		auto colon = token.find(':');
		if(colon != string::npos)
			out.emplace_back(token.substr(0, colon), atoi(token.c_str() + colon + 1));
	}
	return out;
}

OtherItemProto::OtherItemProto(const TupleParser &parser) : ProtoImpl(parser) {
	if(parser.has("category"))
		category = parser("category");
	if(parser.has("instant")) {
		// Format: "attrib:min:max"
		string text = parser("instant");
		auto c1 = text.find(':');
		auto c2 = c1 == string::npos ? string::npos : text.find(':', c1 + 1);
		if(c1 != string::npos && c2 != string::npos) {
			instant_attrib = text.substr(0, c1);
			instant_min = atoi(text.c_str() + c1 + 1);
			instant_max = max(instant_min, atoi(text.c_str() + c2 + 1));
		}
	}
	if(parser.has("status_effects"))
		status_effects = parseNamedValues(parser("status_effects"));
	if(parser.has("skill_bonus"))
		skill_bonus = parseNamedValues(parser("skill_bonus"));
	if(parser.has("skill_use"))
		skill_use = parser("skill_use");
	if(parser.has("uses"))
		uses = parser.get<int>("uses");
	if(parser.has("stages"))
		stages = parseRetailStages(parser("stages"));
	if(parser.has("addiction"))
		addiction = parseRetailAddiction(parser("addiction"));
	if(parser.has("overdose"))
		overdose = parser.get<int>("overdose");
	if(parser.has("book_skill"))
		book_skill = parser("book_skill");
	if(parser.has("trap_kind")) {
		RetailTrapData td;
		td.kind = fromString<RetailTrapKind>(parser("trap_kind"));
		if(parser.has("trap_damage")) {
			string text = parser("trap_damage");
			td.min_dmg = atoi(text.c_str());
			auto colon = text.find(':');
			td.max_dmg = max(td.min_dmg, colon == string::npos ? td.min_dmg : atoi(text.c_str() + colon + 1));
		}
		if(parser.has("trap_damage_type"))
			td.damage_type = fromString<DamageType>(parser("trap_damage_type"));
		if(parser.has("trap_special"))
			td.special = fromString<SpecialDamage>(parser("trap_special"));
		if(parser.has("trap_radius"))
			td.radius = parser.get<float>("trap_radius");
		if(parser.has("trap_variant")) {
			string text = parser("trap_variant");
			td.dmg_mult = atof(text.c_str());
			auto colon = text.find(':');
			td.armour_mult = colon == string::npos ? 1.0f : atof(text.c_str() + colon + 1);
		}
		if(parser.has("trap_difficulty"))
			td.difficulty = parser.get<int>("trap_difficulty");
		if(parser.has("trap_timer"))
			td.timer_ms = parser.get<int>("trap_timer");
		trap = td;
	}
}

int OtherItemProto::skillBonus(Str skill) const {
	for(auto &[name, value] : skill_bonus)
		if(name == skill)
			return value;
	return 0;
}

int OtherItemProto::statusEffect(Str name) const {
	int sum = 0;
	for(auto &[sname, value] : status_effects)
		if(sname == name)
			sum += value;
	return sum;
}

ItemProto::ItemProto(const TupleParser &parser) : ProtoImpl(parser) {
	name = parser("name");
	description = parser("description");
	weight = parser.get<float>("weight");
	if(parser.has("value"))
		value = parser.get<int>("value");
	if(parser.has("lootable") && !string(parser("lootable")).empty())
		lootable = parser.get<int>("lootable") != 0;

	for(int n = 0; n < arraySize(seq_ids); n++) {
		if(is_dummy)
			seq_ids[n] = -1;
		else {
			DASSERT(sprite);
			seq_ids[n] = sprite->findSequence(s_seq_names[n]);
			ASSERT(seq_ids[n] != -1);
		}
	}
}

Item::Item(ProtoIndex index)
	: m_proto((ASSERT(isItem(index.type())), ASSERT(index.isValid()),
			   static_cast<const ItemProto *>(&getProto(index)))) {}

Item Item::dummy() { return Item(findProto("_dummy_item", ProtoId::item)); }

Item Item::dummyAmmo() { return Item(findProto("_dummy_ammo", ProtoId::ammo)); }

Item Item::dummyArmour() { return Item(findProto("_dummy_armour", ProtoId::armour)); }

Item Item::dummyWeapon() { return Item(findProto("_dummy_weapon", ProtoId::weapon)); }

PVImageView Item::guiImage(bool small, FRect &tex_rect) const {
	const Sprite &sprite = Sprite::get(m_proto->sprite->index());
	return sprite.getFrame(m_proto->seq_ids[small ? 2 : 1], 0, 0, tex_rect, false);
}

void Item::save(MemoryStream &sr) const { index().save(sr); }

ItemEntity::ItemEntity(const Item &item, int count)
	: EntityImpl(item.proto()), m_item(item), m_count(count) {
	DASSERT(count >= 1);
	playSequence(m_proto.seq_ids[0], false);
}

ItemEntity::ItemEntity(CXmlNode node) : EntityImpl(node), m_item(m_proto) {
	m_count = node.attrib<int>("item_count");
	playSequence(m_proto.seq_ids[0], false);
}

ItemEntity::ItemEntity(MemoryStream &sr) : EntityImpl(sr), m_item(m_proto) {
	m_count = decodeInt(sr);
	ASSERT(m_count > 0);
	playSequence(m_proto.seq_ids[0], false);
}

void ItemEntity::save(MemoryStream &sr) const {
	EntityImpl::save(sr);
	encodeInt(sr, m_count);
}

XmlNode ItemEntity::save(XmlNode parent) const {
	auto node = EntityImpl::save(parent);
	node.addAttrib("item_count", m_count);
	return node;
}

const FBox ItemEntity::boundingBox() const {
	float3 bbox_size = (float3)m_sprite.bboxSize();
	return FBox(0, 0, 0, bbox_size.x, 0.0f, bbox_size.z) + pos();
}

void ItemEntity::setCount(int count) {
	DASSERT(count > 0);
	m_count = count;
}

PVImageView ItemEntity::guiImage(bool small, FRect &tex_rect) const {
	return m_item.guiImage(small, tex_rect);
}

}
