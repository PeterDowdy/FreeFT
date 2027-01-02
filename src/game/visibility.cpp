// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/visibility.h"
#include "game/retail_visibility.h"
#include "game/tile.h"
#include "game/trigger.h"
#include "game/world.h"
#include "gfx/scene_renderer.h"
#include <algorithm>

namespace game {

WorldViewer::WorldViewer(PWorld world, EntityRef spectator)
	: m_world(world), m_spectator(spectator), m_occluder_config(world->tileMap().occluderMap()),
	  m_cur_pos(0, 0, 0), m_eye_pos(0, 0, 0), m_see_all(false), m_hide_occluders(false),
	  m_occluders_dirty(false), m_roof_cutaway(true) {
	DASSERT(m_world);
	if(spectator)
		m_spectators.push_back(spectator);
}

WorldViewer::~WorldViewer() {}

static const double blend_time = 0.5;

void WorldViewer::setSpectator(EntityRef spectator) {
	if(spectator == m_spectator &&
	   ((!spectator && m_spectators.empty()) ||
		(spectator && m_spectators.size() == 1 && m_spectators[0] == spectator)))
		return;
	m_spectator = spectator;
	m_spectators.clear();
	if(spectator)
		m_spectators.push_back(spectator);
	m_entities.clear();
}

void WorldViewer::setSpectators(const vector<EntityRef> &refs) {
	vector<EntityRef> filtered;
	filtered.reserve(refs.size());
	for(const EntityRef &ref : refs) {
		if(ref && std::find(filtered.begin(), filtered.end(), ref) == filtered.end())
			filtered.push_back(ref);
	}
	EntityRef primary = filtered.empty() ? EntityRef() : filtered[0];
	if(filtered == m_spectators && primary == m_spectator)
		return;
	bool was_empty = !m_spectator && m_spectators.empty();
	bool now_empty = filtered.empty();
	m_spectators = std::move(filtered);
	m_spectator = primary;
	if(was_empty != now_empty)
		m_entities.clear();
}

void WorldViewer::setHideOccluders(bool hide) {
	if(m_hide_occluders == hide)
		return;
	m_hide_occluders = hide;
	applyOccluderVisibility();
}

bool WorldViewer::isOccluderVisible(int occluder_id) const {
	if(m_hide_occluders && occluder_id >= 0)
		return false;
	return m_occluder_config.isVisible(occluder_id);
}

bool WorldViewer::isRoofCutawayActive() const {
	if(!m_roof_cutaway || !m_spectator)
		return false;
	if(m_hide_occluders)
		return true;

	const TileMap &tile_map = m_world->tileMap();
	float cutaway_y = m_cur_pos.y + 14.0f + m_roof_slice_offset;
	FBox overhead_box(float3(m_cur_pos.x - 64.0f, cutaway_y, m_cur_pos.z - 64.0f),
					  float3(m_cur_pos.x + 64.0f, (float)Grid::max_height, m_cur_pos.z + 64.0f));
	vector<int> overhead;
	tile_map.findAll(overhead, overhead_box, -1, Flags::all | Flags::visible);
	for(int idx : overhead) {
		if(tile_map[idx].bbox.y() > cutaway_y)
			return true;
	}
	return false;
}

bool WorldViewer::isLowCeilingHidden(int tile_index) const {
	if(!m_roof_cutaway || m_ceiling_groups.empty())
		return false;
	int group = m_ceiling_groups[tile_index];
	return group >= 0 && std::find(m_hidden_ceilings.begin(), m_hidden_ceilings.end(), group) !=
							 m_hidden_ceilings.end();
}

int WorldViewer::lowCeilingGroup(int tile_index) {
	const TileMap &tiles = m_world->tileMap();
	if(m_ceiling_groups.empty())
		m_ceiling_groups.resize(tiles.size(), -1);
	if(m_ceiling_groups[tile_index] >= 0)
		return m_ceiling_groups[tile_index];

	int group = m_ceiling_group_count++;
	m_ceiling_groups[tile_index] = group;
	vector<int> pending = {tile_index};
	vector<int> neighbors;
	while(!pending.empty()) {
		int current = pending.back();
		pending.pop_back();
		const FBox &box = tiles[current].bbox;
		neighbors.clear();
		auto around = box.enlarge(float3(0.25f, 0.0f, 0.25f), float3(0.25f, 0.0f, 0.25f));
		tiles.findAll(neighbors, around, current, Flags::floor_tile | Flags::roof_tile);
		for(int other : neighbors) {
			const FBox &next = tiles[other].bbox;
			if(m_ceiling_groups[other] >= 0 || next.y() != box.y())
				continue;
			// Corner contact alone does not join separate roofs.
			if(min(box.ex(), next.ex()) <= max(box.x(), next.x()) &&
			   min(box.ez(), next.ez()) <= max(box.z(), next.z()))
				continue;
			m_ceiling_groups[other] = group;
			pending.push_back(other);
		}
	}
	return group;
}

void WorldViewer::updateLowCeilings(CSpan<Actor *> spectators, float slice_y) {
	m_hidden_ceilings.clear();
	const TileMap &tiles = m_world->tileMap();
	if(!m_roof_cutaway || tiles.occluderMap().size() != 0)
		return;
	vector<int> overhead;
	for(const Actor *actor : spectators) {
		FBox actor_box = actor->boundingBox();
		if(actor_box.ey() > slice_y)
			continue;
		// Converted maps can use upper floor tiles as ceilings below the usual height cutaway.
		float3 center = actor_box.center();
		FBox column(center.x - 0.125f, actor_box.ey(), center.z - 0.125f, center.x + 0.125f,
					slice_y + 0.125f, center.z + 0.125f);
		overhead.clear();
		tiles.findAll(overhead, column, -1, Flags::floor_tile | Flags::roof_tile);
		int ceiling = -1;
		for(int tile_index : overhead) {
			const FBox &box = tiles[tile_index].bbox;
			if(box.y() >= actor_box.ey() && box.y() <= slice_y &&
			   (ceiling < 0 || box.y() < tiles[ceiling].bbox.y()))
				ceiling = tile_index;
		}
		if(ceiling >= 0)
			m_hidden_ceilings.push_back(lowCeilingGroup(ceiling));
	}
}

void WorldViewer::applyOccluderVisibility() {
	if(m_hide_occluders) {
		OccluderConfig hidden_config(m_world->tileMap().occluderMap());
		int count = m_world->tileMap().occluderMap().size();
		for(int n = 0; n < count; n++)
			hidden_config.setVisible(n, false);
		m_world->tileMap().updateVisibility(hidden_config);
	} else {
		m_world->tileMap().updateVisibility(m_occluder_config);
	}
	m_occluders_dirty = false;
}

bool WorldViewer::isMovable(const Entity &entity) const {
	EntityId type_id = entity.typeId();
	if(const ThinkingEntity *tentity = dynamic_cast<const ThinkingEntity *>(&entity))
		return !(tentity->isDead() && tentity->isDying());
	return type_id == EntityId::projectile || type_id == EntityId::impact;
}

void WorldViewer::update(double time_diff) {
	if((int)m_entities.size() != m_world->entityCount())
		m_entities.resize(m_world->entityCount());

	if(!m_spectator && m_spectators.empty()) {
		m_hidden_ceilings.clear();
		for(int n = 0; n < (int)m_entities.size(); n++) {
			Entity *entity = m_world->refEntity(n);
			VisEntity &vis_entity = m_entities[n];
			vis_entity.ref = entity ? entity->ref() : EntityRef();
			vis_entity.mode = entity && !(entity->flags() & Flags::inactive) ?
								  VisEntity::visible : VisEntity::invisible;
			vis_entity.sensed = false;
			vis_entity.occluder_id = -1;
		}
		if(m_occluders_dirty)
			applyOccluderVisibility();
		return;
	}

	vector<Actor *> active_spectators;
	active_spectators.reserve(max<size_t>(1, m_spectators.size()));
	if(!m_spectators.empty()) {
		for(const EntityRef &ref : m_spectators) {
			Actor *a = m_world->refEntity<Actor>(ref);
			if(a && !a->isDead())
				active_spectators.push_back(a);
		}
	}
	if(active_spectators.empty() && m_spectator) {
		if(Actor *a = m_world->refEntity<Actor>(m_spectator))
			active_spectators.push_back(a);
	}
	if(active_spectators.empty()) {
		m_hidden_ceilings.clear();
		return;
	}

	Actor *primary = m_spectator ? m_world->refEntity<Actor>(m_spectator) : nullptr;
	if(!primary || primary->isDead())
		primary = active_spectators[0];

	FBox bbox = primary->boundingBox();
	m_cur_pos = bbox.center();
	m_eye_pos = asXZY(m_cur_pos.xz(), bbox.y() + bbox.height() * 0.75f);
	updateLowCeilings(active_spectators, m_cur_pos.y + 14.0f + m_roof_slice_offset);

	for(int n = 0; n < (int)m_entities.size(); n++) {
		Entity *entity = m_world->refEntity(n);
		VisEntity &vis_entity = m_entities[n];

		if(!entity || (entity->flags() & Flags::inactive)) {
			vis_entity = VisEntity();
			continue;
		}

		const auto *desc = m_world->refEntityDesc(n);
		DASSERT(desc);

		bool is_visible = m_see_all;
		if(!is_visible) {
			bool is_static = !isMovable(*entity);
			for(Actor *spec : active_spectators) {
				if(spec == entity || spec->canSee(entity->ref(), is_static)) {
					is_visible = true;
					break;
				}
			}
		}
		// Retail 0x508ff0: no member sees it, but one senses it (1.2 x PE tiles): drawn too
		bool is_sensed = false;
		if(!is_visible) {
			for(Actor *spec : active_spectators)
				if(spec->senses(entity->ref())) {
					is_visible = is_sensed = true;
					break;
				}
		}

		if(vis_entity.ref != entity->ref()) {
			vis_entity = VisEntity();
			vis_entity.ref = entity->ref();
			vis_entity.mode = is_visible ? VisEntity::visible : VisEntity::invisible;
		}
		// 0x6e5910 bit 0x20: set by a sense, cleared by a sight; with neither it stays while
		// the entity fades out (and only matters while it is drawn)
		vis_entity.sensed = retailSensedOnly(
			vis_entity.sensed,
			is_sensed ? RetailSight::sensed : is_visible ? RetailSight::seen : RetailSight::none,
			true);

		if(is_visible) {
			vis_entity.occluder_id = desc->occluder_id;

			if(vis_entity.mode == VisEntity::visible)
				continue;

			if(vis_entity.mode == VisEntity::shadowed ||
			   vis_entity.mode == VisEntity::pre_blending_out) {
				vis_entity.shadow.reset();
				vis_entity.mode = VisEntity::visible;
			} else {
				float blend_value = 0.0;
				if(vis_entity.mode == VisEntity::blending_in)
					blend_value = vis_entity.blend_value;
				else if(vis_entity.mode == VisEntity::blending_out)
					blend_value = blend_time - vis_entity.blend_value;

				blend_value += time_diff;
				vis_entity.mode =
					blend_value > blend_time ? VisEntity::visible : VisEntity::blending_in;
				vis_entity.blend_value = blend_value;
			}
		} else {
			if(vis_entity.mode == VisEntity::shadowed || vis_entity.mode == VisEntity::invisible)
				continue;

			if(vis_entity.mode == VisEntity::visible) {
				vis_entity.blend_value = 0.0f;
				vis_entity.mode = VisEntity::pre_blending_out;
			}

			if(vis_entity.mode == VisEntity::pre_blending_out) {
				vis_entity.blend_value += time_diff;

				if(vis_entity.blend_value > blend_time) {
					if(isMovable(*entity)) {
						vis_entity.mode = VisEntity::blending_out;
						vis_entity.blend_value = vis_entity.blend_value - blend_time;
					} else {
						vis_entity.mode = VisEntity::shadowed;
						vis_entity.occluder_id = desc->occluder_id;
						vis_entity.shadow.reset(entity->clone());
					}
				}
			} else {
				float blend_value = 0.0f;

				if(vis_entity.mode == VisEntity::blending_in)
					blend_value = blend_time - vis_entity.blend_value;
				else if(vis_entity.mode == VisEntity::blending_out)
					blend_value = vis_entity.blend_value;

				vis_entity.blend_value = blend_value + time_diff;
				vis_entity.mode = VisEntity::blending_out;

				if(vis_entity.blend_value > blend_time)
					vis_entity.mode = VisEntity::invisible;
			}
		}
	}

	if(m_occluder_config.update(primary->boundingBox()) || m_occluders_dirty)
		applyOccluderVisibility();
}

const FBox WorldViewer::refBBox(ObjectRef ref) const {
	int index = ref.index();
	if(ref.isEntity() && index >= 0 && index < (int)m_entities.size()) {
		if(m_entities[index].mode == VisEntity::shadowed)
			return m_entities[index].shadow->boundingBox();
	}

	return m_world->refBBox(ref);
}

const Tile *WorldViewer::refTile(ObjectRef ref) const { return m_world->refTile(ref); }

const Entity *WorldViewer::refEntity(int index) const {
	if(index >= 0 && index < (int)m_entities.size()) {
		if(m_entities[index].mode == VisEntity::shadowed)
			return m_entities[index].shadow.get();
		if(m_entities[index].mode == VisEntity::invisible)
			return nullptr;
		return m_world->refEntity(index);
	}

	return nullptr;
}

const Entity *WorldViewer::refEntity(EntityRef ref) const {
	int index = ref.index();
	if(index >= 0 && index < (int)m_entities.size()) {
		if(m_entities[index].mode == VisEntity::shadowed)
			return m_entities[index].shadow.get();
		if(m_entities[index].mode == VisEntity::invisible)
			return nullptr;
		return m_world->refEntity(ref);
	}

	return nullptr;
}

bool WorldViewer::isEntityShown(EntityRef ref) const {
	int index = ref.index();
	if(index < 0 || index >= (int)m_entities.size() || !m_world->refEntity(ref))
		return false;
	auto mode = m_entities[index].mode;
	return mode != VisEntity::invisible && mode != VisEntity::shadowed;
}

bool WorldViewer::hasDirectSight(EntityRef ref) const {
	if(!isEntitySeen(ref))
		return false;
	const auto &vis = m_entities[ref.index()];
	return vis.ref == ref && (vis.mode == VisEntity::visible || vis.mode == VisEntity::blending_in);
}

bool WorldViewer::isEntitySeen(EntityRef ref) const {
	return isEntityShown(ref) && !m_entities[ref.index()].sensed;
}

void WorldViewer::addToRender(SceneRenderer &renderer) const {
	vector<int> inds;
	inds.reserve(8192);

	const TileMap &tile_map = m_world->tileMap();
	tile_map.findAll(inds, renderer.targetRect(), Flags::all | Flags::visible);

	bool apply_cutaway = isRoofCutawayActive();
	float cutaway_y = m_cur_pos.y + 14.0f + m_roof_slice_offset;

	// Retail exit grid (r3_m1q -> r3_m1s): the floor tiles under an active exit zone are drawn
	// with their red and blue scaled to ~0.57 (green kept), not covered by an overlay
	vector<FBox> exit_boxes;
	for(int n = 0; n < m_world->entityCount(); n++)
		if(const Trigger *trig = m_world->refEntity<Trigger>(n))
			if(trig->isActive() && trig->classId() == TriggerClassId::exit_zone)
				exit_boxes.emplace_back(trig->boundingBox());
	const Color exit_tint(146, 255, 146);
	auto inExitZone = [&](const FBox &tb) {
		float3 c = tb.center();
		for(const auto &eb : exit_boxes)
			if(c.x >= eb.x() && c.x <= eb.ex() && c.z >= eb.z() && c.z <= eb.ez() &&
			   tb.y() >= eb.y() - 2.0f && tb.y() <= eb.y() + 2.0f && tb.height() <= 2.0f)
				return true;
		return false;
	};

	for(int n = 0; n < inds.size(); n++) {
		const auto &desc = tile_map[inds[n]];
		if(isLowCeilingHidden(inds[n]) || (apply_cutaway && desc.bbox.y() > cutaway_y))
			continue;
		bool exit_tile = !exit_boxes.empty() && inExitZone(FBox(desc.bbox));
		desc.ptr->addToRender(renderer, (int3)desc.bbox.min(),
							  exit_tile ? exit_tint : Color(ColorId::white));
	}

	// Retail CombatFX blood (blood_fx.h); hidden above the roof cut-away like the tiles
	m_world->bloodFx().addToRender(renderer, apply_cutaway ? cutaway_y : 1e9f);

	for(int n = 0; n < (int)m_entities.size(); n++) {
		const VisEntity &vis_entity = m_entities[n];
		if(vis_entity.mode == VisEntity::invisible)
			continue;

		float blend_value = 1.0f;
		if(vis_entity.mode == VisEntity::blending_in)
			blend_value = vis_entity.blend_value / blend_time;
		else if(vis_entity.mode == VisEntity::blending_out)
			blend_value = 1.0f - vis_entity.blend_value / blend_time;

		const Entity *entity = vis_entity.mode == VisEntity::shadowed ?
								   vis_entity.shadow.get() :
								   m_world->refEntity(vis_entity.ref);

		if(entity && isOccluderVisible(vis_entity.occluder_id))
			entity->addToRender(renderer, (IColor)FColor(1.0f, 1.0f, 1.0f, blend_value));
	}
}

Intersection WorldViewer::pixelIntersect(const int2 &screen_pos, const FindFilter &filter) const {
	Intersection out;
	FBox out_bbox;

	if(filter.flags() & Flags::tile) {
		const TileMap &tile_map = m_world->tileMap();
		vector<int> inds;
		tile_map.findAll(inds, IRect(screen_pos, screen_pos + int2(1, 1)),
						 filter.flags() | Flags::visible);

		bool apply_cutaway = isRoofCutawayActive();
		float cutaway_y = m_cur_pos.y + 14.0f + m_roof_slice_offset;

		for(int i = 0; i < (int)inds.size(); i++) {
			const auto &desc = tile_map[inds[i]];

			FBox bbox = desc.bbox;
			if(isLowCeilingHidden(inds[i]) || (apply_cutaway && bbox.y() > cutaway_y))
				continue;

			if(out.empty() || drawingOrder(bbox, out_bbox) == 1)
				if(desc.ptr->testPixel(screen_pos - worldToScreen((int3)bbox.min()))) {
					out = ObjectRef(inds[i], false);
					out_bbox = bbox;
				}
		}
	}

	if(filter.flags() & Flags::entity) {
		int ignore_index = m_world->filterIgnoreIndex(filter);

		for(int n = 0; n < (int)m_entities.size(); n++) {
			const Entity *entity = refEntity(n);
			if(!entity || !isOccluderVisible(m_entities[n].occluder_id) ||
			   !Flags::test(entity->flags(), filter.flags()) || n == ignore_index)
				continue;
			if(!entity->testPixel(screen_pos))
				continue;
			FBox bbox = entity->boundingBox();

			//TODO: check this
			if(out.empty() || drawingOrder(bbox, out_bbox) == 1) {
				out = ObjectRef(n, true);
				out_bbox = bbox;
			}
		}
	}

	if(out.empty())
		return Intersection();
	return Intersection(out, isectDist(screenRay(screen_pos), out_bbox));
}

Intersection WorldViewer::trace(const Segment3F &segment, const FindFilter &filter) const {
	Intersection out;

	if(filter.flags() & Flags::tile)
		out = m_world->trace(segment, (filter.flags() & ~Flags::entity) | Flags::visible);

	if(filter.flags() & Flags::entity) {
		int ignore_index = m_world->filterIgnoreIndex(filter);

		for(int n = 0; n < (int)m_entities.size(); n++) {
			const Entity *entity = refEntity(n);
			if(!entity || !isOccluderVisible(m_entities[n].occluder_id) ||
			   !Flags::test(entity->flags(), filter.flags()) || n == ignore_index)
				continue;

			float distance = isectDist(segment, entity->boundingBox());
			if(distance < out.distance())
				out = Intersection(ObjectRef(n, true), distance);
		}
	}

	return out;
}

}
