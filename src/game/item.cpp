// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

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

Item::Item(MemoryStream &sr) : Item(ProtoIndex(sr)) { loadStateBin(sr); }

float Item::weight() const {
	float out = m_proto->weight;
	if(m_state.ammo.isValid() && m_state.ammo_count > 0)
		out += static_cast<const ItemProto &>(getProto(m_state.ammo)).weight *
			   float(m_state.ammo_count);
	return out;
}

int Item::maxUses() const {
	if(type() != ItemType::other)
		return 0;
	return static_cast<const OtherItemProto &>(*m_proto).uses;
}

int Item::usesLeft() const {
	int max_uses = maxUses();
	return m_state.uses_left < 0 ? max_uses : min<int>(m_state.uses_left, max_uses);
}

void Item::setUsesLeft(int uses) {
	int max_uses = maxUses();
	// Full kits keep no instance data, so that they stack with new ones
	m_state.uses_left = max_uses <= 0 || uses >= max_uses ? -1 : i16(max(0, uses));
}

Item Item::loadedAmmo() const {
	return m_state.ammo.isValid() ? Item(m_state.ammo) : dummyAmmo();
}

void Item::setLoaded(const Item &ammo, int count) {
	if(ammo.isDummy() || type() != ItemType::weapon) {
		m_state.ammo = {};
		m_state.ammo_count = 0;
	} else {
		m_state.ammo = ammo.index();
		m_state.ammo_count = max(0, count);
	}
}

void Item::save(MemoryStream &sr) const {
	index().save(sr);
	saveStateBin(sr);
}

void Item::saveStateBin(MemoryStream &sr) const {
	u8 flags = (m_state.tagged ? 1 : 0) | (m_state.uses_left >= 0 ? 2 : 0) |
			   (m_state.ammo.isValid() ? 4 : 0) | (m_state.broken ? 8 : 0) |
			   (m_state.xp_flag ? 16 : 0);
	sr << flags;
	if(flags & 2)
		encodeInt(sr, m_state.uses_left);
	if(flags & 4) {
		m_state.ammo.save(sr);
		encodeInt(sr, m_state.ammo_count);
	}
}

void Item::loadStateBin(MemoryStream &sr) {
	u8 flags;
	sr >> flags;
	m_state = {};
	m_state.tagged = flags & 1;
	m_state.broken = flags & 8;
	m_state.xp_flag = flags & 16;
	if(flags & 2)
		m_state.uses_left = i16(decodeInt(sr));
	if(flags & 4) {
		ProtoIndex ammo(sr);
		int count = decodeInt(sr);
		if(ammo.isValid() && ammo.type() == ProtoId::ammo) {
			m_state.ammo = ammo;
			m_state.ammo_count = max(0, count);
		}
	}
}

void Item::loadState(CXmlNode node) {
	if(!node)
		return;
	m_state.tagged = node.tryAttrib<int>("tagged", 0) != 0;
	m_state.broken = node.tryAttrib<int>("broken", 0) != 0;
	m_state.xp_flag = node.tryAttrib<int>("xpflag", 0) != 0;
	if(auto uses = node.tryAttrib("uses"))
		setUsesLeft(fromString<int>(uses));
	if(auto ammo_id = node.tryAttrib("ammo_id"); ammo_id && type() == ItemType::weapon) {
		ProtoIndex ammo = findProto(ammo_id, ProtoId::ammo);
		if(ammo.isValid())
			setLoaded(Item(ammo), node.tryAttrib<int>("ammo_count", 0));
	}
}

void Item::saveState(XmlNode node) const {
	if(m_state.tagged)
		node.addAttrib("tagged", 1);
	if(m_state.broken)
		node.addAttrib("broken", 1);
	if(m_state.xp_flag)
		node.addAttrib("xpflag", 1);
	if(m_state.uses_left >= 0)
		node.addAttrib("uses", int(m_state.uses_left));
	if(m_state.ammo.isValid()) {
		node.addAttrib("ammo_id", node.own(getProto(m_state.ammo).id));
		node.addAttrib("ammo_count", m_state.ammo_count);
	}
}

string Item::stateString() const {
	string out;
	auto add = [&](const string &part) {
		if(!out.empty())
			out += ',';
		out += part;
	};
	if(m_state.tagged)
		add("t");
	if(m_state.broken)
		add("b");
	if(m_state.xp_flag)
		add("x");
	if(m_state.uses_left >= 0)
		add(format("u%", int(m_state.uses_left)));
	if(m_state.ammo.isValid())
		add(format("a%*%", getProto(m_state.ammo).id, m_state.ammo_count));
	return out;
}

bool Item::parseStateString(Str text) {
	string str(text);
	size_t pos = 0;
	while(pos <= str.size()) {
		size_t end = str.find(',', pos);
		if(end == string::npos)
			end = str.size();
		string part = str.substr(pos, end - pos);
		pos = end + 1;
		if(part.empty())
			continue;
		if(part == "t")
			m_state.tagged = true;
		else if(part == "b")
			m_state.broken = true;
		else if(part == "x")
			m_state.xp_flag = true;
		else if(part[0] == 'u')
			setUsesLeft(atoi(part.c_str() + 1));
		else if(part[0] == 'a') {
			auto star = part.find('*');
			if(star == string::npos)
				return false;
			ProtoIndex ammo = findProto(part.substr(1, star - 1), ProtoId::ammo);
			if(!ammo.isValid() || type() != ItemType::weapon)
				return false;
			setLoaded(Item(ammo), atoi(part.c_str() + star + 1));
		} else
			return false;
	}
	return true;
}

ItemEntity::ItemEntity(const Item &item, int count)
	: EntityImpl(item.proto()), m_item(item), m_count(count) {
	DASSERT(count >= 1);
	playSequence(m_proto.seq_ids[0], false);
}

ItemEntity::ItemEntity(CXmlNode node) : EntityImpl(node), m_item(m_proto) {
	m_count = node.attrib<int>("item_count");
	m_item.loadState(node);
	playSequence(m_proto.seq_ids[0], false);
}

ItemEntity::ItemEntity(MemoryStream &sr) : EntityImpl(sr), m_item(m_proto) {
	m_count = decodeInt(sr);
	m_item.loadStateBin(sr);
	ASSERT(m_count > 0);
	playSequence(m_proto.seq_ids[0], false);
}

void ItemEntity::save(MemoryStream &sr) const {
	EntityImpl::save(sr);
	encodeInt(sr, m_count);
	m_item.saveStateBin(sr);
}

XmlNode ItemEntity::save(XmlNode parent) const {
	auto node = EntityImpl::save(parent);
	node.addAttrib("item_count", m_count);
	m_item.saveState(node);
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
