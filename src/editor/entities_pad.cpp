// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "editor/entities_pad.h"
#include "game/base.h"
#include "game/entity.h"
#include "game/sprite.h"

#include "game/actor.h"
#include "game/container.h"
#include "game/door.h"
#include "game/item.h"
#include "game/trigger.h"
#include "game/turret.h"

#include <algorithm>
#include <fwk/io/xml.h>

using namespace game;

namespace ui {

EntityPad::EntityPad(const IRect &max_rect, EntityId type_id)
	: Window(IRect(max_rect.min(), int2(max_rect.ex(), max_rect.y() + 1))), m_max_rect(max_rect),
	  m_type_id(type_id) {}

void EntityPad::addControl(PWindow window) {
	DASSERT(window);
	IRect pad_rect = rect();
	IRect crect = window->rect();
	pad_rect = {pad_rect.min(),
				{pad_rect.ex(),
				 std::min(std::max(pad_rect.ey(), pad_rect.y() + crect.ey()), m_max_rect.ey())}};
	if(pad_rect != rect())
		setRect(pad_rect);
	attach(window);
}

ActorPad::ActorPad(const IRect &max_rect) : EntityPad(max_rect, EntityId::actor) {
	m_proto_id = addControl<ComboBox>(200, "Actor: ");
	for(int n = 0; n < countProtos(ProtoId::actor); n++)
		m_proto_id->addEntry(getProto(n, ProtoId::actor).id.c_str());
	m_proto_id->selectEntry(0);
}

PEntity ActorPad::makeEntity() const {
	const Proto &proto = getProto(m_proto_id->selectedText(), ProtoId::actor);
	return (PEntity) new Actor(proto);
}

TurretPad::TurretPad(const IRect &max_rect) : EntityPad(max_rect, EntityId::turret) {
	m_proto_id = addControl<ComboBox>(200, "Turret: ");
	for(int n = 0; n < countProtos(ProtoId::turret); n++)
		m_proto_id->addEntry(getProto(n, ProtoId::turret).id.c_str());
	m_proto_id->selectEntry(0);
}

PEntity TurretPad::makeEntity() const {
	const Proto &proto = getProto(m_proto_id->selectedText(), ProtoId::turret);
	return Dynamic<Turret>(proto);
}

DoorPad::DoorPad(const IRect &max_rect) : EntityPad(max_rect, EntityId::door) {
	m_proto_id = addControl<ComboBox>(200, "Door: ");
	for(int n = 0; n < countProtos(ProtoId::door); n++)
		m_proto_id->addEntry(getProto(n, ProtoId::door).id.c_str());
	m_proto_id->selectEntry(0);
}

PEntity DoorPad::makeEntity() const {
	const DoorProto &proto =
		static_cast<const DoorProto &>(getProto(m_proto_id->selectedId(), ProtoId::door));
	return Dynamic<Door>(proto);
}

ContainerPad::ContainerPad(const IRect &max_rect) : EntityPad(max_rect, EntityId::container) {
	m_proto_id = addControl<ComboBox>(200, "Container: ");
	for(int n = 0; n < countProtos(ProtoId::container); n++)
		m_proto_id->addEntry(getProto(n, ProtoId::container).id.c_str());
	m_proto_id->selectEntry(0);
}

PEntity ContainerPad::makeEntity() const {
	const ContainerProto &proto =
		static_cast<const ContainerProto &>(getProto(m_proto_id->selectedId(), ProtoId::container));
	return Dynamic<Container>(proto);
}

ItemPad::ItemPad(const IRect &max_rect) : EntityPad(max_rect, EntityId::item) {
	m_type_id = addControl<ComboBox>(200, "Item type: ");
	for(auto item : all<ItemType>)
		m_type_id->addEntry(toString(item));
	m_type_id->selectEntry(0);
	m_proto_id = addControl<ComboBox>(200, "Item id: ");

	m_count = addControl<EditBox>(20, "Count: ");
	m_count->setText(toUTF32Checked("1"));
	m_count_val = 1;

	updateItemIds();
}

PEntity ItemPad::makeEntity() const {
	ItemType type = (ItemType)m_type_id->selectedId();
	ProtoId proto_id = toProtoId(type);
	ProtoIndex index = findProto((*m_proto_id)[m_proto_id->selectedId()].text, proto_id);
	return Dynamic<ItemEntity>(Item(index), m_count_val);
}

void ItemPad::updateItemIds() {
	ItemType type = (ItemType)m_type_id->selectedId();
	DASSERT(validEnum(type));
	ProtoId proto_id = toProtoId(type);

	m_proto_id->clear();
	for(int n = 0; n < countProtos(proto_id); n++) {
		const game::ItemProto &proto = static_cast<const game::ItemProto &>(getProto(n, proto_id));
		if(!proto.is_dummy)
			m_proto_id->addEntry(proto.id.c_str());
	}
	m_proto_id->selectEntry(0);
}

bool ItemPad::onEvent(const Event &ev) {
	if(ev.type == Event::element_selected && m_type_id.get() == ev.source) {
		updateItemIds();
	} else if(ev.type == Event::text_modified && m_count.get() == ev.source) {
		auto text = toUTF8Checked(m_count->text());
		int tcount = max(1, fromString<int>(text));
		string new_text = toString(tcount);
		if(text != new_text)
			m_count->setText(toUTF32Checked(new_text));
		m_count_val = tcount;
	}

	return false;
}

TriggerPad::TriggerPad(const IRect &max_rect) : EntityPad(max_rect, EntityId::trigger) {
	m_class_id = addControl<ComboBox>(200, "Trigger class: ");
	for(auto tcid : all<TriggerClassId>)
		m_class_id->addEntry(toString(tcid));
	m_class_id->selectEntry(0);
	m_faction_id = addControl<EditBox>(200, "Faction id: ");
	m_faction_id_val = 0;
	m_faction_id->setText(toUTF32Checked("0"));
}

bool TriggerPad::onEvent(const Event &ev) {
	if(ev.type == Event::text_modified && m_faction_id == ev.source) {
		auto text = toUTF8Checked(m_faction_id->text());
		int tcount = max(0, fromString<int>(text));
		string new_text = toString(tcount);
		if(text != new_text)
			m_faction_id->setText(toUTF32Checked(new_text));
		m_faction_id_val = tcount;
	}

	return false;
}
PEntity TriggerPad::makeEntity() const {
	Dynamic<Trigger> out;
	out.emplace<Trigger>((TriggerClassId)m_class_id->selectedId(), FBox(0, 0, 0, 1, 1, 1));
	out->setFactionId(m_faction_id_val);
	return out;
}

EntitiesPad::EntitiesPad(const IRect &rect, PEntitiesEditor editor)
	: Window(rect, ColorId::transparent), m_editor(editor) {
	int width = rect.width();

	m_editor_mode_box =
		make_shared<ComboBox>(IRect(0, 0, width, WindowStyle::line_height), 200, "Editing mode: ");
	for(auto mode : all<Mode>)
		m_editor_mode_box->addEntry(describe(mode));
	m_editor_mode_box->selectEntry((int)m_editor->mode());

	m_entity_type = make_shared<ComboBox>(
		IRect(0, WindowStyle::line_height, width, WindowStyle::line_height * 2), 200,
		"Entity type: ");

	IRect pad_rect(0, WindowStyle::line_height * 2, width, WindowStyle::line_height * 12);
	m_pads.emplace_back(make_shared<ActorPad>(pad_rect));
	m_pads.emplace_back(make_shared<TurretPad>(pad_rect));
	m_pads.emplace_back(make_shared<ContainerPad>(pad_rect));
	m_pads.emplace_back(make_shared<DoorPad>(pad_rect));
	m_pads.emplace_back(make_shared<ItemPad>(pad_rect));
	m_pads.emplace_back(make_shared<TriggerPad>(pad_rect));

	attach(m_editor_mode_box);
	attach(m_entity_type);

	for(int n = 0; n < (int)m_pads.size(); n++) {
		attach(m_pads[n]);
		m_entity_type->addEntry(toString(m_pads[n]->typeId()));
	}
	m_entity_type->selectEntry(0);

	int iy = WindowStyle::line_height * 8;
	int lh = WindowStyle::line_height;
	m_inspector_title = make_shared<TextBox>(IRect(0, iy, width, iy + lh), "Inspector: (none)",
											 false, (Color)WindowStyle::gui_dark);
	iy += lh + 2;
	int btn_w = 28;
	m_inspector_faction_label = make_shared<TextBox>(
		IRect(0, iy, max(btn_w * 2, width - btn_w * 2 - 4), iy + lh), "Faction: -", false);
	m_faction_dec_btn =
		make_shared<Button>(IRect(width - btn_w * 2 - 2, iy, width - btn_w - 2, iy + lh), "-", 1);
	m_faction_inc_btn = make_shared<Button>(IRect(width - btn_w, iy, width, iy + lh), "+", 2);
	iy += lh + 2;
	m_inspector_trigger_class =
		make_shared<ComboBox>(IRect(0, iy, width, iy + lh), 200, "Trig class: ");
	for(auto tcid : all<TriggerClassId>)
		m_inspector_trigger_class->addEntry(toString(tcid));
	m_inspector_trigger_class->selectEntry(0);
	iy += lh + 2;

	m_inspector_damage_label = make_shared<TextBox>(
		IRect(0, iy, max(btn_w * 2, width - btn_w * 2 - 4), iy + lh), "Damage: 0", false);
	m_damage_dec_btn =
		make_shared<Button>(IRect(width - btn_w * 2 - 2, iy, width - btn_w - 2, iy + lh), "-", 3);
	m_damage_inc_btn = make_shared<Button>(IRect(width - btn_w, iy, width, iy + lh), "+", 4);

	m_inspector_locked_btn =
		make_shared<Button>(IRect(0, iy, width, iy + lh), "Locked: NO", 5);
	iy += lh + 2;

	m_inspector_hp_label = make_shared<TextBox>(
		IRect(0, iy, max(btn_w * 2, width - btn_w * 2 - 4), iy + lh), "HP: 100", false);
	m_hp_dec_btn =
		make_shared<Button>(IRect(width - btn_w * 2 - 2, iy, width - btn_w - 2, iy + lh), "-", 6);
	m_hp_inc_btn = make_shared<Button>(IRect(width - btn_w, iy, width, iy + lh), "+", 7);

	attach(m_inspector_title);
	attach(m_inspector_faction_label);
	attach(m_faction_dec_btn);
	attach(m_faction_inc_btn);
	attach(m_inspector_trigger_class);
	attach(m_inspector_damage_label);
	attach(m_damage_dec_btn);
	attach(m_damage_inc_btn);
	attach(m_inspector_locked_btn);
	attach(m_inspector_hp_label);
	attach(m_hp_dec_btn);
	attach(m_hp_inc_btn);

	updateEntity();
	updateVisibility();
	refreshInspector();
}

bool EntitiesPad::onEvent(const Event &ev) {
	if(ev.type == Event::button_clicked && m_editor.get() == ev.source) {
		if(m_editor_mode_box->selectedId() != (int)m_editor->mode())
			m_editor_mode_box->selectEntry((int)m_editor->mode());
	} else if(ev.type == Event::button_clicked && m_faction_dec_btn.get() == ev.source) {
		adjustInspectedFaction(-1);
	} else if(ev.type == Event::button_clicked && m_faction_inc_btn.get() == ev.source) {
		adjustInspectedFaction(1);
	} else if(ev.type == Event::button_clicked && m_damage_dec_btn.get() == ev.source) {
		adjustInspectedDamage(-5);
	} else if(ev.type == Event::button_clicked && m_damage_inc_btn.get() == ev.source) {
		adjustInspectedDamage(5);
	} else if(ev.type == Event::button_clicked && m_inspector_locked_btn.get() == ev.source) {
		toggleInspectedLocked();
	} else if(ev.type == Event::button_clicked && m_hp_dec_btn.get() == ev.source) {
		adjustInspectedDoorHp(-10);
	} else if(ev.type == Event::button_clicked && m_hp_inc_btn.get() == ev.source) {
		adjustInspectedDoorHp(10);
	} else if(ev.type == Event::element_selected && m_inspector_trigger_class.get() == ev.source) {
		if(m_inspected_map && m_inspected_entity_id >= 0 &&
		   m_inspected_entity_id < m_inspected_map->size()) {
			Entity *ent = (*m_inspected_map)[m_inspected_entity_id].ptr;
			if(auto *trig = dynamic_cast<Trigger *>(ent)) {
				TriggerClassId new_class = (TriggerClassId)ev.value;
				if(validEnum(new_class) && new_class != trig->classId()) {
					if(m_on_before_edit)
						m_on_before_edit();
					FBox box = trig->boundingBox();
					int faction = trig->factionId();
					float spawn_delay = trig->spawnDelay();
					int spawn_limit = trig->spawnLimit();
					string target_map = trig->targetMap();
					string tag = trig->tag();
					bool active = trig->isActive();
					int dmg = trig->damage();

					Dynamic<Trigger> replacement;
					replacement.emplace<Trigger>(new_class, box);
					replacement->setFactionId(faction);
					replacement->setSpawnDelay(spawn_delay);
					replacement->setSpawnLimit(spawn_limit);
					replacement->setTargetMap(std::move(target_map));
					replacement->setTag(std::move(tag));
					replacement->setActive(active);
					replacement->setDamage(dmg);

					m_inspected_map->remove(m_inspected_entity_id);
					m_inspected_map->add(std::move(replacement), m_inspected_entity_id);
					refreshInspector();
				}
			}
		}
	} else if(ev.type == Event::element_selected && m_editor_mode_box.get() == ev.source)
		m_editor->setMode((EntitiesEditor::Mode)ev.value);
	else if(ev.type == Event::element_selected && m_entity_type.get() == ev.source) {
		updateVisibility();
		updateEntity();
	} else if(ev.source && ev.source->parent() && ev.source->parent()->parent() == this) {
		updateEntity();
	} else
		return false;

	return true;
}

int EntitiesPad::selectedEntityTypeIndex() const { return m_entity_type->selectedId(); }

void EntitiesPad::setSelectedEntityTypeIndex(int idx) {
	if(idx >= 0 && idx < (int)m_pads.size()) {
		m_entity_type->selectEntry(idx);
		updateVisibility();
		updateEntity();
	}
}

void EntitiesPad::setEditorModeSelection(EntitiesEditorMode mode) {
	m_editor_mode_box->selectEntry((int)mode);
}

void EntitiesPad::setInspectedEntity(game::EntityMap *entity_map, int entity_id) {
	m_inspected_map = entity_map;
	m_inspected_entity_id = entity_id;
	refreshInspector();
}

bool EntitiesPad::adjustInspectedFaction(int delta) {
	if(!m_inspected_map || m_inspected_entity_id < 0 ||
	   m_inspected_entity_id >= m_inspected_map->size())
		return false;
	Entity *ent = (*m_inspected_map)[m_inspected_entity_id].ptr;
	if(!ent)
		return false;

	if(auto *trig = dynamic_cast<Trigger *>(ent)) {
		int next = max(0, trig->factionId() + delta);
		if(next == trig->factionId())
			return false;
		if(m_on_before_edit)
			m_on_before_edit();
		trig->setFactionId(next);
		refreshInspector();
		return true;
	}
	if(auto *actor = dynamic_cast<Actor *>(ent)) {
		int next = max(0, actor->factionId() + delta);
		if(next == actor->factionId())
			return false;
		if(m_on_before_edit)
			m_on_before_edit();
		actor->setFactionId(next);
		refreshInspector();
		return true;
	}
	if(auto *turret = dynamic_cast<Turret *>(ent)) {
		int next = max(0, turret->factionId() + delta);
		if(next == turret->factionId())
			return false;
		if(m_on_before_edit)
			m_on_before_edit();
		turret->setFactionId(next);
		refreshInspector();
		return true;
	}
	return false;
}

bool EntitiesPad::adjustInspectedDamage(int delta) {
	if(!m_inspected_map || m_inspected_entity_id < 0 ||
	   m_inspected_entity_id >= m_inspected_map->size())
		return false;
	Entity *ent = (*m_inspected_map)[m_inspected_entity_id].ptr;
	if(auto *trig = dynamic_cast<Trigger *>(ent)) {
		int next = max(0, trig->damage() + delta);
		if(next == trig->damage())
			return false;
		if(m_on_before_edit)
			m_on_before_edit();
		trig->setDamage(next);
		refreshInspector();
		return true;
	}
	return false;
}

bool EntitiesPad::toggleInspectedLocked() {
	if(!m_inspected_map || m_inspected_entity_id < 0 ||
	   m_inspected_entity_id >= m_inspected_map->size())
		return false;
	Entity *ent = (*m_inspected_map)[m_inspected_entity_id].ptr;
	if(auto *door = dynamic_cast<Door *>(ent)) {
		if(m_on_before_edit)
			m_on_before_edit();
		door->setLocked(!door->isLocked());
		refreshInspector();
		return true;
	}
	if(auto *cont = dynamic_cast<Container *>(ent)) {
		if(m_on_before_edit)
			m_on_before_edit();
		cont->setLocked(!cont->isLocked());
		refreshInspector();
		return true;
	}
	return false;
}

bool EntitiesPad::adjustInspectedDoorHp(int delta) {
	if(!m_inspected_map || m_inspected_entity_id < 0 ||
	   m_inspected_entity_id >= m_inspected_map->size())
		return false;
	Entity *ent = (*m_inspected_map)[m_inspected_entity_id].ptr;
	auto *door = dynamic_cast<Door *>(ent);
	if(!door)
		return false;

	int next_hp = max(10, door->hitPoints() + delta);
	if(next_hp == door->hitPoints())
		return false;
	if(m_on_before_edit)
		m_on_before_edit();

	// Rebuild Door via XML with updated hp so both hit_points and max_hit_points update cleanly.
	XmlDocument src_doc;
	auto src_root = src_doc.addChild("tmp");
	auto saved = door->save(src_root);

	XmlDocument dst_doc;
	auto dst_root = dst_doc.addChild("tmp");
	auto rebuilt = dst_root.addChild(dst_doc.own(saved.name()));
	for(const auto &attr : saved.allAttribs()) {
		if(attr.first == "hp")
			continue;
		rebuilt.addAttrib(dst_doc.own(attr.first), dst_doc.own(attr.second));
	}
	rebuilt.addAttrib("hp", next_hp);

	Dynamic<Door> replacement;
	replacement.emplace<Door>(CXmlNode(rebuilt));
	m_inspected_map->remove(m_inspected_entity_id);
	m_inspected_map->add(std::move(replacement), m_inspected_entity_id);
	refreshInspector();
	return true;
}

void EntitiesPad::refreshInspector() {
	Entity *ent = nullptr;
	if(m_inspected_map && m_inspected_entity_id >= 0 &&
	   m_inspected_entity_id < m_inspected_map->size())
		ent = (*m_inspected_map)[m_inspected_entity_id].ptr;

	auto hideExtraControls = [&]() {
		m_inspector_trigger_class->setVisible(false);
		m_inspector_damage_label->setVisible(false);
		m_damage_dec_btn->setVisible(false);
		m_damage_inc_btn->setVisible(false);
		m_inspector_locked_btn->setVisible(false);
		m_inspector_hp_label->setVisible(false);
		m_hp_dec_btn->setVisible(false);
		m_hp_inc_btn->setVisible(false);
	};

	if(!ent) {
		m_inspected_entity_id = -1;
		m_inspector_title->setText("Inspector: (none)");
		m_inspector_faction_label->setText("Faction: - ([ / ])");
		m_faction_dec_btn->enable(false);
		m_faction_inc_btn->enable(false);
		hideExtraControls();
		return;
	}

	m_inspector_title->setText(
		format("Inspector: % #%", toString(ent->typeId()), m_inspected_entity_id).c_str());

	hideExtraControls();

	bool has_faction = false;
	int faction = 0;
	if(auto *trig = dynamic_cast<Trigger *>(ent)) {
		has_faction = true;
		faction = trig->factionId();
		m_inspector_trigger_class->setVisible(true);
		m_inspector_trigger_class->selectEntry((int)trig->classId());
		m_inspector_damage_label->setVisible(true);
		m_inspector_damage_label->setText(format("Damage: %", trig->damage()).c_str());
		m_damage_dec_btn->setVisible(true);
		m_damage_dec_btn->enable(trig->damage() > 0);
		m_damage_inc_btn->setVisible(true);
		m_damage_inc_btn->enable(true);
	} else if(auto *door = dynamic_cast<Door *>(ent)) {
		m_inspector_locked_btn->setVisible(true);
		m_inspector_locked_btn->setText(door->isLocked() ? "Locked: YES" : "Locked: NO");
		m_inspector_hp_label->setVisible(true);
		m_inspector_hp_label->setText(format("Door HP: %", door->hitPoints()).c_str());
		m_hp_dec_btn->setVisible(true);
		m_hp_dec_btn->enable(door->hitPoints() > 10);
		m_hp_inc_btn->setVisible(true);
		m_hp_inc_btn->enable(true);
	} else if(auto *cont = dynamic_cast<Container *>(ent)) {
		m_inspector_locked_btn->setVisible(true);
		m_inspector_locked_btn->setText(cont->isLocked() ? "Locked: YES" : "Locked: NO");
	} else if(auto *actor = dynamic_cast<Actor *>(ent)) {
		has_faction = true;
		faction = actor->factionId();
	} else if(auto *turret = dynamic_cast<Turret *>(ent)) {
		has_faction = true;
		faction = turret->factionId();
	}

	if(has_faction) {
		m_inspector_faction_label->setText(format("Faction: % ([ / ])", faction).c_str());
		m_faction_dec_btn->enable(faction > 0);
		m_faction_inc_btn->enable(true);
	} else {
		m_inspector_faction_label->setText("Faction: N/A");
		m_faction_dec_btn->enable(false);
		m_faction_inc_btn->enable(false);
	}
}

EntityId EntitiesPad::selectedTypeId() const {
	return m_pads[m_entity_type->selectedId()]->typeId();
}

PEntity EntitiesPad::makeEntity() const {
	return m_pads[m_entity_type->selectedId()]->makeEntity();
}

void EntitiesPad::updateEntity() { m_editor->setProto(makeEntity()); }

void EntitiesPad::updateVisibility() {
	int selected_id = m_entity_type->selectedId();
	for(int n = 0; n < (int)m_pads.size(); n++)
		m_pads[n]->setVisible(n == selected_id);
}

}
