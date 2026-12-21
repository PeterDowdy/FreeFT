// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "editor/entities_editor.h"
#include "game/entity.h"
#include "game/entity_map.h"
#include "ui/button.h"
#include "ui/combo_box.h"
#include "ui/edit_box.h"
#include "ui/progress_bar.h"
#include "ui/text_box.h"
#include <functional>

namespace ui {

using EntityId = game::EntityId;
using game::PEntity;

class EntityPad : public Window {
  public:
	EntityPad(const IRect &max_rect, EntityId);
	virtual ~EntityPad() = default;

	template <class TControl, class... Args> shared_ptr<TControl> addControl(const Args &...args) {
		IRect pad_rect = rect();
		IRect crect(0, pad_rect.height(), pad_rect.width(),
					pad_rect.height() + WindowStyle::line_height);
		auto control = make_shared<TControl>(crect, args...);
		addControl((PWindow)control);
		return control;
	}

	EntityId typeId() const { return m_type_id; }

	virtual PEntity makeEntity() const = 0;

  private:
	void addControl(PWindow);

	EntityId m_type_id;
	IRect m_max_rect;
};

using PEntityPad = shared_ptr<EntityPad>;

class ActorPad : public EntityPad {
  public:
	ActorPad(const IRect &max_rect);
	PEntity makeEntity() const override;

  protected:
	PComboBox m_proto_id;
};

class TurretPad : public EntityPad {
  public:
	TurretPad(const IRect &max_rect);
	PEntity makeEntity() const override;

  protected:
	PComboBox m_proto_id;
};

class DoorPad : public EntityPad {
  public:
	DoorPad(const IRect &max_rect);
	PEntity makeEntity() const override;

  protected:
	PComboBox m_proto_id;
};

class ContainerPad : public EntityPad {
  public:
	ContainerPad(const IRect &max_rect);
	PEntity makeEntity() const override;

  protected:
	PComboBox m_proto_id;
};

class ItemPad : public EntityPad {
  public:
	ItemPad(const IRect &max_rect);
	PEntity makeEntity() const override;
	bool onEvent(const Event &ev) override;

  protected:
	void updateItemIds();

	PComboBox m_type_id;
	PComboBox m_proto_id;
	PEditBox m_count;
	int m_count_val;
};

class TriggerPad : public EntityPad {
  public:
	TriggerPad(const IRect &max_rect);
	PEntity makeEntity() const override;
	bool onEvent(const Event &ev) override;

  protected:
	PComboBox m_class_id;
	PEditBox m_faction_id;
	int m_faction_id_val;
};

class EntitiesPad : public Window {
  public:
	EntitiesPad(const IRect &rect, PEntitiesEditor editor);
	bool onEvent(const Event &ev) override;

	EntityId selectedTypeId() const;
	PEntity makeEntity() const;

	int selectedEntityTypeIndex() const;
	void setSelectedEntityTypeIndex(int idx);
	void setEditorModeSelection(EntitiesEditorMode mode);

	void setInspectedEntity(game::EntityMap *entity_map, int entity_id);
	int inspectedEntityId() const { return m_inspected_entity_id; }
	bool adjustInspectedFaction(int delta);
	bool adjustInspectedDamage(int delta);
	bool toggleInspectedLocked();
	bool adjustInspectedDoorHp(int delta);
	void setOnBeforeEdit(std::function<void()> cb) { m_on_before_edit = std::move(cb); }

  protected:
	void updateEntity();
	void updateVisibility();
	void refreshInspector();

	typedef EntitiesEditorMode Mode;

	PEntitiesEditor m_editor;
	PComboBox m_editor_mode_box;
	PComboBox m_entity_type;
	vector<PEntityPad> m_pads;

	game::EntityMap *m_inspected_map = nullptr;
	int m_inspected_entity_id = -1;
	PTextBox m_inspector_title;
	PTextBox m_inspector_faction_label;
	PButton m_faction_dec_btn;
	PButton m_faction_inc_btn;
	PComboBox m_inspector_trigger_class;
	PTextBox m_inspector_damage_label;
	PButton m_damage_dec_btn;
	PButton m_damage_inc_btn;
	PButton m_inspector_locked_btn;
	PTextBox m_inspector_hp_label;
	PButton m_hp_dec_btn;
	PButton m_hp_inc_btn;
	std::function<void()> m_on_before_edit;
};

using PEntitiesPad = shared_ptr<EntitiesPad>;

}
