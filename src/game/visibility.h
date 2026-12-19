// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/actor.h"
#include "game/entity_map.h"
#include "game/world.h"
#include "occluder_map.h"

namespace gfx {
class SceneRenderer;
}

namespace game {

class WorldViewer {
  public:
	WorldViewer(PWorld, EntityRef spectator = EntityRef());
	~WorldViewer();
	WorldViewer(const WorldViewer &) = delete;
	void operator=(const WorldViewer &) = delete;

	void setSpectator(EntityRef);
	void setSpectators(const vector<EntityRef> &refs);

	struct VisEntity {
		VisEntity() : mode(invisible), occluder_id(-1) {}

		Dynamic<Entity> shadow;
		EntityRef ref;

		enum Mode {
			blending_out,
			blending_in,
			pre_blending_out,
			visible,
			invisible,
			shadowed,
		} mode;

		float blend_value;
		int occluder_id;
	};

	// WorldViewer has to be updated after each world simulation
	void update(double time_diff);
	void addToRender(SceneRenderer &) const;

	const FBox refBBox(ObjectRef) const;
	const Tile *refTile(ObjectRef) const;
	const Entity *refEntity(EntityRef) const;
	// The entity is drawn as itself (not hidden, not a last-seen shadow)
	bool isEntityShown(EntityRef) const;
	const Entity *refEntity(int index) const; //TODO: meh

	//TODO: make it impossible to reference shadows? (only getting their type & bbox)

	Intersection pixelIntersect(const int2 &screen_pos,
								const FindFilter &filter = FindFilter()) const;
	Intersection trace(const Segment3F &segment, const FindFilter &filter = FindFilter()) const;

	void setSeeAll(bool see_all) { m_see_all = see_all; }
	void setHideOccluders(bool hide);
	bool hideOccluders() const { return m_hide_occluders; }
	void setRoofCutaway(bool enabled) { m_roof_cutaway = enabled; }
	bool roofCutaway() const { return m_roof_cutaway; }
	void setRoofSliceOffset(float offset) { m_roof_slice_offset = offset; }
	float roofSliceOffset() const { return m_roof_slice_offset; }

  protected:
	bool isMovable(const Entity &entity) const;
	bool isOccluderVisible(int occluder_id) const;
	bool isRoofCutawayActive() const;
	void applyOccluderVisibility();

	vector<VisEntity> m_entities;
	OccluderConfig m_occluder_config;

	PWorld m_world;

	EntityRef m_spectator;
	vector<EntityRef> m_spectators;
	float3 m_cur_pos, m_eye_pos;
	bool m_see_all;
	bool m_hide_occluders;
	bool m_occluders_dirty;
	bool m_roof_cutaway = true;
	float m_roof_slice_offset = 0.0f;
};

}
