// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/world.h"
#include "game/retail_light.h"
#include "game/combat_rules.h"
#include "game/actor.h"
#include "game/brain.h"
#include "game/turret.h"
#include "game/door.h"
#include "audio/device.h"
#include "game/game_mode.h"
#include "game/thinking_entity.h"
#include "game/tile.h"
#include "navi_heightmap.h"
#include <cmath>
#include "net/socket.h"
#include "tile_map.h"
#include <algorithm>

namespace game {

World::World(string map_name, Mode mode)
	: m_mode(mode), m_last_anim_frame_time(0.0), m_last_time(0.0), m_time_delta(0.0),
	  m_current_time(0.0), m_anim_frame(0), m_tile_map(m_level.tile_map),
	  m_entity_map(m_level.entity_map), m_replicator(nullptr) {

	ASSERT(!map_name.empty());
	m_level.load(map_name).check(); // TODO

	for(int n = 0; n < m_tile_map.size(); n++) {
		//TODO: leave them and use them
		if(m_tile_map[n].ptr->isInvisible())
			m_tile_map.remove(n);
	}

	for(int n = 0; n < m_entity_map.size(); n++) {
		auto &obj = m_entity_map[n];
		if(obj.ptr)
			obj.ptr->hook(this, n);
	}

	int agent_sizes[] = {2, 3, 4, 7};
	for(int n = 0; n < arraySize(agent_sizes); n++)
		m_navi_maps.emplace_back(std::make_unique<NaviMap>(agent_sizes[n]));

	//		m_tile_map.printInfo();
	m_map_name = map_name;
	// Ladders first: the navi map takes the surfaces their ends land on (LadderMap::isLanding)
	m_ladders.build(m_tile_map, m_level.has_climbable_tiles ? &m_level.climbable_tiles : nullptr);
	updateNaviMap(true);

	u64 hash = 14695981039346656037ull;
	auto mix = [&](const void *data, size_t size) {
		for(size_t i = 0; i < size; i++)
			hash = (hash ^ ((const unsigned char *)data)[i]) * 1099511628211ull;
	};
	for(int n = 0; n < m_tile_map.size(); n++) {
		const auto &obj = m_tile_map[n];
		if(!obj.ptr)
			continue;
		const string &name = obj.ptr->resourceName();
		mix(name.data(), name.size());
		int coords[6] = {int(obj.bbox.x()),  int(obj.bbox.y()),  int(obj.bbox.z()),
						 int(obj.bbox.ex()), int(obj.bbox.ey()), int(obj.bbox.ez())};
		mix(coords, sizeof(coords));
	}
	m_level_checksum = u32(hash ^ (hash >> 32)) | 1;
}

World::~World() {}

float World::random() { return frand(); }

int World::retailRand15() { return game::retailRand15(m_retail_rng); }

void World::updateNaviMap(bool full_recompute) {
	//TODO: what about static entities that are added during the game?

	if(full_recompute) {
		vector<IBox> bboxes, blockers;
		bboxes.reserve(m_tile_map.size() + m_entity_map.size());

		for(int n = 0; n < m_tile_map.size(); n++) {
			const Tile *tile = m_tile_map[n].ptr;
			if(!tile || !Flags::test(tile->flags(), Flags::all | Flags::colliding))
				continue;

			bool is_walkable = Flags::test(tile->flags(), Flags::walkable_tile | Flags::wall_tile);
			// Object tops that a climbable ladder ends on are floors (mission06 Nuka truck,
			// mission12 pump house): retail sends the climber to that end (0x49e840)
			if(!is_walkable && m_ladders.isLanding(encloseIntegral(m_tile_map[n].bbox)) &&
			   m_ladders.columnOfTile(n) == -1)
				is_walkable = true;
			(is_walkable ? bboxes : blockers).push_back((IBox)m_tile_map[n].bbox);
		}

		for(int n = 0; n < m_entity_map.size(); n++)
			if(m_entity_map[n].ptr &&
			   Flags::test(m_entity_map[n].flags, Flags::static_entity | Flags::colliding))
				blockers.push_back(encloseIntegral(m_entity_map[n].ptr->boundingBox()));

		m_navi_heightmap = std::make_unique<NaviHeightmap>(m_tile_map.dimensions());
		m_navi_heightmap->update(bboxes, blockers);

		for(int m = 0; m < (int)m_navi_maps.size(); m++)
			m_navi_maps[m]->update(*m_navi_heightmap);

		// Units of other sizes (brahmin, Phil's bike, B-1000, deathclaws...) get a map of their
		// own size; units added later get theirs on their first path query (naviMap(FBox))
		for(int n = 0; n < m_entity_map.size(); n++)
			if(auto *actor = dynamic_cast<const Actor *>(m_entity_map[n].ptr))
				naviMap(actor->boundingBox());
	}

	for(int m = 0; m < (int)m_navi_maps.size(); m++)
		addNaviColliders(*m_navi_maps[m]);
}

void World::addNaviColliders(NaviMap &navi_map) const {
	navi_map.removeColliders();

	for(int n = 0; n < m_entity_map.size(); n++) {
		auto &object = m_entity_map[n];
		if(!object.ptr)
			continue;

		if(Flags::test(object.flags, Flags::dynamic_entity | Flags::colliding)) {
			if(const Door *door = dynamic_cast<const Door *>(object.ptr)) {
				if(!door->isLocked() || door->isOpened() || door->isOpening())
					continue;
			}
			const IBox &box = encloseIntegral(object.ptr->boundingBox());
			navi_map.addCollider(box, n);
		}
	}
	navi_map.updateReachability();
}

const NaviMap *World::addNaviMap(int agent_size) const {
	if(agent_size < 1 || agent_size > NaviHeightmap::max_agent_size || !m_navi_heightmap)
		return nullptr;
	m_navi_maps.emplace_back(std::make_unique<NaviMap>(agent_size));
	NaviMap &navi_map = *m_navi_maps.back();
	navi_map.update(*m_navi_heightmap);
	addNaviColliders(navi_map);
	return &navi_map;
}

EntityRef World::addEntity(PEntity &&ptr, int index) {
	DASSERT(ptr);
	Entity *entity = ptr.get();
	index = m_entity_map.add(std::move(ptr), index);
	entity->hook(this, index);
	replicate(index);

	return entity->ref();
}

void World::removeEntity(EntityRef ref) {
	Entity *entity = refEntity(ref);
	if(entity) {
		m_entity_map.remove(ref.index());
		replicate(ref.index());
	}
}

void World::simulate(double time_diff) {
	//TODO: synchronizing time between client/server

	DASSERT(time_diff > 0.0);
	double max_time_diff = 1.0; //TODO: add warning?
	time_diff = min(time_diff, max_time_diff);

	double current_time =
		m_last_time + time_diff; //TODO: rozjedzie sie z getTime(), ale czy to jest problem?
	double frame_diff = current_time - m_last_anim_frame_time;
	double frame_time = 1.0 / 15.0, fps = 15.0;
	m_current_time = current_time;
	m_time_delta = time_diff;

	int frame_skip = 0;
	if(frame_diff > frame_time) {
		frame_skip = (int)(frame_diff * fps);
		m_last_anim_frame_time += (double)frame_skip * frame_time;
	}
	m_anim_frame += frame_skip;
	if(m_anim_frame < 0)
		m_anim_frame = 0;
	Tile::setFrameCounter(m_anim_frame);

	for(int n = 0; n < m_entity_map.size(); n++) {
		auto &object = m_entity_map[n];
		if(!object.ptr)
			continue;

		object.ptr->think();
		if(object.ptr->flags() & Flags::dynamic_entity)
			m_entity_map.update(n);

		for(int f = 0; f < frame_skip; f++)
			object.ptr->nextFrame();
	}

	for(int n = 0; n < (int)m_replace_list.size(); n++) {
		auto &pair = m_replace_list[n];
		int index = pair.second;
		int old_uid = -1;

		if(index != -1) {
			Entity *entity = m_entity_map[index].ptr;
			if(entity) {
				old_uid = entity->m_unique_id;
				// fin27: the replacement takes over what the old entity did meanwhile (an armour
				// swap keeps the running move, Actor::takeOverFrom)
				if(pair.first.get())
					pair.first.get()->takeOverFrom(*entity);
			}
			m_entity_map.remove(index);
		}

		if(pair.first.get()) {
			if(old_uid != -1)
				pair.first.get()->m_unique_id = old_uid;
			index = addEntity(std::move(pair.first), index).index();
		}
		replicate(index);
	}
	m_replace_list.clear();

	m_blood_fx.tick(current_time, float(time_diff));

	m_last_time = current_time;
	updateNaviMap(false);

	if(m_game_mode)
		m_game_mode->tick(time_diff);
}

const EntityMap::ObjectDef *World::refEntityDesc(int index) const {
	if(index >= 0 && index < m_entity_map.size())
		return &m_entity_map[index];
	return nullptr;
}

const TileMap::ObjectDef *World::refTileDesc(int index) const {
	if(index >= 0 && index < m_tile_map.size())
		return &m_tile_map[index];
	return nullptr;
}

const Grid::ObjectDef *World::refDesc(ObjectRef ref) const {
	return ref.isTile()	  ? (const Grid::ObjectDef *)refTileDesc(ref.m_index) :
		   ref.isEntity() ? (const Grid::ObjectDef *)refEntityDesc(ref.m_index) :
							nullptr;
}

const FBox World::refBBox(ObjectRef ref) const {
	if(ref.isTile()) {
		if(ref.m_index >= 0 && ref.m_index < m_tile_map.size())
			return m_tile_map[ref.m_index].bbox;
	} else {
		if(ref.m_index >= 0 && ref.m_index < m_entity_map.size())
			return m_entity_map[ref.m_index].bbox;
	}

	return FBox();
}

const Tile *World::refTile(ObjectRef ref) const {
	if(!ref.m_is_entity && ref.m_index >= 0 && ref.m_index < m_tile_map.size())
		return m_tile_map[ref.m_index].ptr;
	return nullptr;
}

Entity *World::refEntity(int index) {
	if(index >= 0 && index < m_entity_map.size())
		return m_entity_map[index].ptr;
	return nullptr;
}

Entity *World::refEntity(ObjectRef ref) {
	if(ref.m_is_entity && ref.m_index >= 0 && ref.m_index < m_entity_map.size())
		return m_entity_map[ref.m_index].ptr;
	return nullptr;
}

Entity *World::refEntity(EntityRef ref) {
	if(ref.m_index < 0 || ref.m_index >= m_entity_map.size())
		return nullptr;

	Entity *entity = m_entity_map[ref.m_index].ptr;
	if(entity && (entity->m_unique_id == ref.m_unique_id))
		return entity;

	return nullptr;
}

EntityRef World::toEntityRef(ObjectRef ref) const {
	Entity *entity = const_cast<World *>(this)->refEntity(ref);
	return entity ? entity->ref() : EntityRef();
}

EntityRef World::toEntityRef(int index) const {
	Entity *entity = const_cast<World *>(this)->refEntity(index);
	return entity ? entity->ref() : EntityRef();
}

int World::filterIgnoreIndex(const FindFilter &filter) const {
	if(filter.m_ignore_entity_ref.isValid()) {
		if(const_cast<World *>(this)->refEntity(filter.m_ignore_entity_ref))
			return filter.m_ignore_entity_ref.m_index;
	}

	return filter.m_ignore_object_ref.m_is_entity ? filter.m_ignore_object_ref.m_index : -1;
}

Intersection World::trace(const Segment3F &segment, const FindFilter &filter) const {
	Intersection out;

	if(filter.m_flags & Flags::tile) {
		pair<int, float> isect = m_tile_map.trace(segment, -1, filter.m_flags);
		if(isect.first != -1)
			out = Intersection(ObjectRef(isect.first, false), isect.second);
	}

	if(filter.m_flags & Flags::entity) {
		int ignore_index = filterIgnoreIndex(filter);

		pair<int, float> isect = m_entity_map.trace(segment, ignore_index, filter.m_flags);
		if(isect.first != -1 && isect.second <= out.distance())
			out = Intersection(ObjectRef(isect.first, true), isect.second);
	}

	return out;
}

void World::traceCoherent(const vector<Segment3F> &segments, vector<Intersection> &out,
						  const FindFilter &filter) const {
	out.resize(segments.size());
	vector<pair<int, float>> results;

	if(filter.m_flags & Flags::tile) {
		m_tile_map.traceCoherent(segments, results, -1, filter.m_flags);
		for(int n = 0; n < (int)out.size(); n++)
			if(results[n].first != -1)
				out[n] = Intersection(ObjectRef(results[n].first, false), results[n].second);
	}

	if(filter.m_flags & Flags::entity) {
		int ignore_index = filterIgnoreIndex(filter);

		m_entity_map.traceCoherent(segments, results, ignore_index, filter.m_flags);
		for(int n = 0; n < (int)out.size(); n++)
			if(results[n].first != -1 && results[n].second <= out[n].distance())
				out[n] = Intersection(ObjectRef(results[n].first, true), results[n].second);
	}
}

ObjectRef World::findAny(const FBox &box, const FindFilter &filter) const {
	if((filter.m_flags & Flags::tile)) {
		int index = m_tile_map.findAny(box, filter.m_flags);
		if(index != -1)
			return ObjectRef(index, false);
	}

	if(filter.m_flags & Flags::entity) {
		int ignore_index = filterIgnoreIndex(filter);
		int index = m_entity_map.findAny(box, ignore_index, filter.m_flags);
		if(index != -1)
			return ObjectRef(index, true);
	}

	return ObjectRef();
}

void World::findAll(vector<ObjectRef> &out, const FBox &box, const FindFilter &filter) const {
	vector<int> inds;
	inds.reserve(1024);

	if(filter.m_flags & Flags::tile) {
		m_tile_map.findAll(inds, box, filter.m_flags);
		for(int n = 0; n < (int)inds.size(); n++)
			out.emplace_back(ObjectRef(inds[n], false));
		inds.clear();
	}

	if(filter.m_flags & Flags::entity) {
		int ignore_index = filterIgnoreIndex(filter);
		m_entity_map.findAll(inds, box, ignore_index, filter.m_flags);
		for(int n = 0; n < (int)inds.size(); n++)
			out.emplace_back(ObjectRef(inds[n], true));
	}
}

bool World::isVisible(const float3 &eye_pos, EntityRef target_ref, EntityRef ignore,
					  int density) const {
	float step = 0.8f * (density == 1 ? 0.0f : 1.0f / float(density - 1));

	const Entity *target = const_cast<World *>(this)->refEntity(target_ref);
	if(!target || (target->flags() & Flags::inactive))
		return false;
	const FBox &box = target->boundingBox();
	// An eye at the target's centre or on one of its sample points has nothing to trace (and a
	// zero-length segment has no ray: Grid::traceCoherent would dereference an empty Maybe)
	if(distanceSq(eye_pos, box.center()) < 1e-6f)
		return true;

	// An eye at (or inside) the target, or a non-finite position, gives degenerate segments that
	// Grid::traceCoherent cannot turn into rays (fatal "Dereferencing empty Maybe")
	float3 to_eye = eye_pos - box.center();
	float eye_dist = length(to_eye);
	if(!(eye_dist > big_epsilon) || !std::isfinite(eye_dist))
		return std::isfinite(eye_dist);
	vector<float3> points = genPointsOnPlane(box, to_eye / eye_dist, density, false);
	vector<Segment3F> segments;
	segments.reserve(points.size());
	for(int n = 0; n < (int)points.size(); n++) {
		if(!(distance(eye_pos, points[n]) > big_epsilon))
			return true; // a sample point at the eye: visible
		segments.emplace_back(eye_pos, points[n]);
	}

	vector<Intersection> isects;
	traceCoherent(segments, isects, {Flags::all | Flags::occluding, ignore});

	for(int n = 0; n < (int)points.size(); n++) {
		const Intersection &isect = isects[n];
		if(isect.empty() || isect.distance() >= isectDist(segments[n], box) - big_epsilon)
			return true;
	}

	return false;
}

bool World::isInside(const FBox &box) const { return m_tile_map.isInside(box); }

const NaviMap *World::naviMap(int agent_size) const {
	for(int n = 0; n < (int)m_navi_maps.size(); n++)
		if(m_navi_maps[n]->agentSize() == agent_size)
			return m_navi_maps[n].get();

	return nullptr;
}

const NaviMap *World::naviMap(EntityRef agent) const {
	const Entity *entity = const_cast<World *>(this)->refEntity(agent);
	return entity ? naviMap(entity->boundingBox()) : nullptr;
}

const NaviMap *World::naviMap(const FBox &bbox) const {
	int agent_size = round(max(bbox.width(), bbox.depth()));
	if(const NaviMap *navi_map = naviMap(agent_size))
		return navi_map;
	return addNaviMap(agent_size);
}

// The navigation map of the agent's size; a unit placed where an agent of its size does not fit
// (big robots and roaches squeezed between walls in retail maps) uses the biggest smaller map
// it stands on, so it is never stuck at its spawn spot
const NaviMap *World::naviMapAt(const FBox &bbox, const int3 &pos, int filter_collider) const {
	auto stands_on = [&](const NaviMap &navi) {
		// NaviMap::findPath starts from a free quad within 4 cells
		// (or one step up: units placed slightly below the floor)
		for(int dy = 0; dy <= 1; dy++)
			for(int r = 0; r <= 4; r++)
				for(int dz = -r; dz <= r; dz++)
					for(int dx = -r; dx <= r; dx++)
						if((std::abs(dx) == r || std::abs(dz) == r) &&
						   navi.findQuad(pos + int3(dx, dy, dz), filter_collider) != -1)
							return true;
		return false;
	};
	const NaviMap *own = naviMap(bbox);
	if(!own || stands_on(*own))
		return own;
	const NaviMap *best = nullptr;
	for(auto &navi : m_navi_maps)
		if(navi->agentSize() < own->agentSize() &&
		   (!best || navi->agentSize() > best->agentSize()) && stands_on(*navi))
			best = navi.get();
	return best ? best : own;
}

bool World::findClosestPos(int3 &out, const int3 &source, const IBox &target_box,
						   EntityRef agent_ref) const {
	const Entity *agent = const_cast<World *>(this)->refEntity(agent_ref);
	if(agent) {
		FBox bbox = agent->boundingBox();
		const NaviMap *navi_map = naviMapAt(bbox, source, agent_ref.index());
		if(navi_map)
			return navi_map->findClosestPos(out, source, bbox.height(), target_box);
	}

	return false;
}

bool World::findPath(Path &out, const int3 &start, const int3 &end, EntityRef agent_ref) const {
	const Entity *agent = const_cast<World *>(this)->refEntity(agent_ref);
	if(agent) {
		const NaviMap *navi_map = naviMapAt(agent->boundingBox(), start, agent_ref.index());
		if(navi_map) {
			vector<int3> path;
			// fin24: a unit hanging on a ladder climbs up or down it first
			const Actor *actor = dynamic_cast<const Actor *>(agent);
			bool climbing = actor && actor->isClimbing();
			if(m_ladders.columnCount() && m_ladders.hangingPath(*navi_map, path, start, end,
																   agent_ref.index(), climbing)) {
				out = Path(path);
				return true;
			}
			// Retail: paths cross ladders (climbable tiles), for every unit; a ladder is
			// taken when there is no other way or the way round is much longer
			if(navi_map->findPath(path, start, end, agent_ref.index())) {
				out = Path(path);
				float direct = distance(float3(start), float3(end));
				vector<int3> via_ladder;
				if(m_ladders.columnCount() && out.length() > direct * 1.5f + 10.0f &&
				   m_ladders.findPath(*navi_map, via_ladder, start, end, agent_ref.index())) {
					Path ladder_path(via_ladder);
					if(ladder_path.length() < out.length() * 0.75f)
						out = ladder_path;
				}
				return true;
			}
			if(m_ladders.findPath(*navi_map, path, start, end, agent_ref.index())) {
				out = Path(path);
				return true;
			}
		}
	}

	return false;
}

bool World::isHangingOnLadder(EntityRef agent_ref) const {
	const Entity *agent = const_cast<World *>(this)->refEntity(agent_ref);
	if(!agent || !m_ladders.columnCount())
		return false;
	int3 pos = (int3)agent->pos();
	const NaviMap *navi_map = naviMapAt(agent->boundingBox(), pos, agent_ref.index());
	const Actor *actor = dynamic_cast<const Actor *>(agent);
	return navi_map && m_ladders.hangingLink(*navi_map, pos, actor && actor->isClimbing());
}

Maybe<GameModeId> World::gameModeId() const {
	return m_game_mode ? m_game_mode->typeId() : Maybe<GameModeId>();
}

void World::setReplicator(Replicator *replicator) { m_replicator = replicator; }

void World::replicate(const Entity *entity) {
	DASSERT(entity && entity->isHooked());
	DASSERT(entity->m_world == this);
	replicate(entity->index());
}

void World::replicate(int index) {
	if(isServer() && m_replicator)
		m_replicator->replicateEntity(index);
}

void World::sendMessage(CSpan<char> data, int target_id) {
	if(m_replicator)
		m_replicator->sendMessage(data, target_id);
}

void World::bloodEvent(BloodFx::Event event, const Actor &actor, float damage,
					   const float3 &force) const {
	if(isClient())
		return;
	double now = currentTime();
	switch(event) {
	case BloodFx::Event::hit:
		m_blood_fx.onActorHit(actor, damage, force, now);
		break;
	case BloodFx::Event::death:
		m_blood_fx.onActorDeath(actor, now);
		break;
	case BloodFx::Event::wounded_step:
		// the server rolls the 11 % drip; the clients spawn what it rolled
		if(!BloodFx::woundedDrips(actor))
			return;
		m_blood_fx.onWoundedStep(actor, now, true);
		break;
	}
	m_blood_fx.countEvent();
	if(isServer()) {
		auto temp = memorySaver();
		temp << MessageId::blood_fx << event;
		actor.ref().save(temp);
		temp << damage << force;
		if(m_replicator)
			m_replicator->sendMessage(temp.data(), -1);
	}
}

void World::onMessage(MemoryStream &sr, int source_id) {
	MessageId message_id;
	sr >> message_id;

	if(message_id == MessageId::blood_fx) {
		if(isClient()) {
			BloodFx::Event event;
			EntityRef ref;
			float damage;
			float3 force;
			sr >> event;
			ref.load(sr);
			sr >> damage >> force;
			if(const Actor *actor = refEntity<Actor>(ref)) {
				m_blood_fx.countEvent();
				double now = currentTime();
				if(event == BloodFx::Event::hit)
					m_blood_fx.onActorHit(*actor, damage, force, now);
				else if(event == BloodFx::Event::death)
					m_blood_fx.onActorDeath(*actor, now);
				else
					m_blood_fx.onWoundedStep(*actor, now, true);
			}
		}
		return;
	}

	if(message_id == MessageId::sound) {
		if(isClient()) {
			audio::SoundIndex sound_id;
			SoundType sound_type;
			sr >> sound_type;
			sound_id.load(sr);
			float3 pos = (float3)net::decodeInt3(sr);
			audio::playSound(sound_id, sound_type, pos);
		}
	}

	if(m_game_mode) {
		m_game_mode->onMessage(sr, message_id, source_id);
	}
}

void World::replicateSound(SoundId sound_id, const float3 &pos, SoundType sound_type) {
	if(m_mode == Mode::single_player) {
		playSound(sound_id, pos, sound_type);
		return;
	}

	if(m_mode == Mode::server) {
		auto temp = memorySaver();
		temp << MessageId::sound << sound_type;
		audio::SoundIndex((int)sound_id, 1).save(temp);
		net::encodeInt3(temp, int3(pos));
		sendMessage(temp.data());
		// TODO: send unreliable packet with short life span
		//       (if RemoteHost couldn't send it in 50ms, then drop it)
	}
}

void World::playSound(SoundId sound_id, const float3 &pos, SoundType sound_type) {
	audio::playSound(sound_id, sound_type, pos);
}

bool World::sendOrder(Order *order, EntityRef actor_ref) {
	return sendOrder(POrder(order), actor_ref);
}

bool World::sendOrder(POrder &&order_ptr, EntityRef entity_ref) {
	DASSERT(order_ptr);

	if(m_game_mode)
		return m_game_mode->sendOrder(std::move(order_ptr), entity_ref);

	if(ThinkingEntity *entity = refEntity<ThinkingEntity>(entity_ref))
		return entity->setOrder(std::move(order_ptr));
	return false;
}

void World::setTeamAlignment(int team, int towards, int value, bool current_only) {
	auto &relations = m_level.entity_map.factions();
	if(!relations.isValid())
		return;
	if(current_only)
		relations.setCurrentAlignment(team, towards, value);
	else
		relations.setAlignment(team, towards, value);
	for(int n = 0; n < m_entity_map.size(); n++)
		if(auto *entity = dynamic_cast<ThinkingEntity *>(m_entity_map[n].ptr))
			resignTeamEntity(*entity);
}

void World::driftTeamAlignment(double time_diff) {
	auto &relations = m_level.entity_map.factions();
	if(!relations.isValid() || time_diff <= 0.0)
		return;
	double time = relations.driftTime() + time_diff;
	relations.setDriftTime(time < FactionRelations::retail_alignment_drift_interval ? time : 0.0);
	if(time < FactionRelations::retail_alignment_drift_interval)
		return;
	// one step per call, like retail (the next due time is now + interval)
	if(relations.driftTowardsBase())
		for(int n = 0; n < m_entity_map.size(); n++)
			if(auto *entity = dynamic_cast<ThinkingEntity *>(m_entity_map[n].ptr))
				resignTeamEntity(*entity);
}

void World::applyRetailEncounterAlignment() {
	m_level.entity_map.factions().setRetailEncounterAlignment();
	for(int n = 0; n < m_entity_map.size(); n++)
		if(auto *entity = dynamic_cast<ThinkingEntity *>(m_entity_map[n].ptr))
			resignTeamEntity(*entity);
}

void World::setRetailPlayerTeam(int player, int team) {
	m_level.entity_map.factions().setPlayerTeam(player, team);
}

void World::setRetailTeam(EntityRef ref, int team) {
	auto *entity = refEntity<ThinkingEntity>(ref);
	if(!entity || !factions().isValid() || team < 0 || team >= factions().teamCount())
		return;
	entity->setRetailTeam(team);
	resignTeamEntity(*entity);
}

void World::resignTeamEntity(ThinkingEntity &entity) {
	const auto &relations = factions();
	if(!relations.isValid() || entity.isDead())
		return;
	int faction = entity.factionId();
	if(faction == neutral_faction_id)
		return; // set dressing
	// Converted maps store the team on every team actor (friendly ones included); older saves /
	// spawned actors only have it encoded in a non-zero faction id. Squad PCs have neither.
	Maybe<int> team = entity.retailTeam() >= 0 ? Maybe<int>(entity.retailTeam()) :
					  faction != 0			   ? relations.teamOf(faction) :
												 Maybe<int>();
	if(!team || *team >= relations.teamCount())
		return;
	int new_faction = relations.factionOf(*team);
	if(new_faction == faction)
		return;
	entity.setFactionId(new_faction);
	if(auto *actor = dynamic_cast<Actor *>(&entity)) {
		if(isAiFaction(new_faction) && !actor->AI())
			actor->attachAI<ActorBrain>(this);
		else if(new_faction == 0 && actor->AI())
			actor->detachAI();
	}
}

// Rules light model (retail_light.h); here so that the converter, which links retail_light.cpp,
// does not pull the world in
float retailLightAt(const World *world, const RetailMapLighting &lighting, i64 clock_ms,
					const float3 &pos, double time) {
	RetailTimeOfDay tod = retailTimeOfDay(clock_ms, lighting.noDaylight());
	bool shadow = false;
	if(world && length(lighting.sun_dir) > 0.0f) {
		// 0x4f2ec6..0x4f31ee: tile trace from pos - 60 x dir to pos - 0.25 x dir (retail
		// units; x 4 here). Floor tiles are left out: the unit stands on them.
		float3 from = pos - lighting.sun_dir * 240.0f, to = pos - lighting.sun_dir * 1.0f;
		auto flags = Flags::wall_tile | Flags::object_tile | Flags::roof_tile;
		shadow = !world->trace(Segment3F(from, to), FindFilter(flags)).empty();
	}
	float3 points;
	bool lamps = tod.lampsOn();
	for(const auto &light : lighting.lights)
		if(light.on || (light.night_only && lamps)) // 0x4f238f..0x4f23ae
			points += light.colorAt(pos, time);
	return retailLightLevel(tod, shadow, points);
}

float retailLightAt(const World *world, const RetailMapLighting &lighting,
					const RetailLightState &state, const float3 &pos, double time) {
	bool shadow = false;
	if(world && length(lighting.sun_dir) > 0.0f) {
		float3 from = pos - lighting.sun_dir * 240.0f, to = pos - lighting.sun_dir * 1.0f;
		auto flags = Flags::wall_tile | Flags::object_tile | Flags::roof_tile;
		shadow = !world->trace(Segment3F(from, to), FindFilter(flags)).empty();
	}
	float3 points;
	bool lamps = state.lampsOn();
	for(const auto &light : lighting.lights)
		if(light.on || (light.night_only && lamps))
			points += light.colorAt(pos, time);
	return retailLightLevel(state, shadow, points);
}

float retailLightAt(const World &world, const Entity &entity, Maybe<i64> clock_ms) {
	FBox box = entity.boundingBox();
	float3 pos(box.center().x, box.y(), box.center().z);
	// The world's faded colours once a game mode drives them (updateRetailLight)
	if(world.retailLightState().valid)
		return retailLightAt(&world, world.retailLighting(), world.retailLightState(), pos,
							 world.currentTime());
	i64 clock = clock_ms ? *clock_ms : world.retailClock().orElse(0);
	return retailLightAt(&world, world.retailLighting(), clock, pos, world.currentTime());
}

void World::updateRetailLight(i64 clock_ms, double time_diff) {
	const auto &lighting = m_level.retail_lighting;
	if(!m_retail_light.valid) {
		retailLightSet(m_retail_light, retailTimeOfDay(clock_ms, lighting.noDaylight()));
		m_retail_light_time = 0.0;
		return;
	}
	m_retail_light_time += max(0.0, time_diff);
	while(m_retail_light_time >= retail_light_update_seconds) {
		m_retail_light_time -= retail_light_update_seconds;
		retailLightFadeStep(m_retail_light, retailTimeOfDay(clock_ms, lighting.noDaylight()));
	}
}

int World::setRetailLightsOn(Str tag, bool on) {
	int count = 0;
	if(tag.empty())
		return 0;
	for(auto &light : m_level.retail_lighting.lights)
		if(!light.tag.empty() && toLower(light.tag) == toLower(string(tag))) {
			light.on = on;
			count++;
		}
	return count;
}

}
