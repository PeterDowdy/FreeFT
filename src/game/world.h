// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/entity.h"
#include "game/entity_map.h"
#include "game/level.h"
#include "game/path.h"
#include "game/tile_map.h"
#include "game/trigger.h"
#include "navi_map.h"
#include "game/blood_fx.h"
#include "game/ladders.h"

class NaviHeightmap;

namespace game {

class Replicator {
  public:
	virtual ~Replicator() = default;
	virtual void replicateEntity(int entity_id) {}
	virtual void replicateOrder(POrder &&, EntityRef) {}
	virtual void sendMessage(CSpan<char> data, int target_id) = 0;
	//TODO: inform replicator about entity priorities
	// most basic: which entity belongs to which client
};

class GameMode;
class ThinkingEntity;

class World {
  public:
	enum class Mode { //TODO: better name
		client,
		server,
		single_player,
	};

	World(string map_name, Mode mode = Mode::single_player);
	~World();

	const char *mapName() const { return m_map_name.c_str(); }
	// Retail light data of the map (retail_light.h) and the clock that drives it: SP passes the
	// campaign clock itself; MP servers / clients store theirs here (ms since 1 Jan 2197 06:29)
	const RetailMapLighting &retailLighting() const { return m_level.retail_lighting; }
	void setRetailClock(i64 clock_ms) { m_retail_clock = clock_ms; }
	Maybe<i64> retailClock() const { return m_retail_clock; }
	// Faded colours (RetailLightState): the first call sets them at once (map start 0x4f2dc0),
	// then a fade step every 120 frames (8.4 s) of the time passed in
	void updateRetailLight(i64 clock_ms, double time_diff);
	const RetailLightState &retailLightState() const { return m_retail_light; }
	// A new map start (MP rematch): the next updateRetailLight sets the colours at once
	void resetRetailLight() { m_retail_light.valid = false; }
	// "Set Object Script State" on Light entities (0x682fc0 -> 0x59d430): returns how many
	int setRetailLightsOn(Str tag, bool on);

	// Use safer versions (with EntityRef & ObjectRef)
	Entity *refEntity(int index);

	int tileCount() const { return m_tile_map.size(); }
	// Hash of the loaded tiles (names and boxes): server and clients must load the same map
	u32 levelChecksum() const { return m_level_checksum; }
	int entityCount() const { return m_entity_map.size(); }

	template <class TEntity, class... Args>
	EntityRef addNewEntity(const float3 &pos, const Args &...args) {
		PEntity entity(new TEntity(args...));
		entity->setPos(pos);
		return addEntity(std::move(entity));
	}

	// Takes ownership of entity
	EntityRef addEntity(PEntity &&, int index = -1);

	void removeEntity(EntityRef);

	void simulate(double time_diff);

	void updateNaviMap(bool full_recompute);

	// Retail CombatFX blood (local visuals, see blood_fx.h)
	BloodFx &bloodFx() const { return m_blood_fx; }
	// Server / single player: spawns the blood fx and sends the event to MP clients
	void bloodEvent(BloodFx::Event, const Actor &, float damage = 0.0f,
					const float3 &force = float3()) const;
	// Retail climbable tiles (ladders.h)
	const LadderMap &ladders() const { return m_ladders; }

	double timeDelta() const { return m_time_delta; }
	double currentTime() const { return m_current_time; }
	float random();
	// fin26: the retail world RNG (0x505b00 -> 0x7084b0 LCG) for the command reaction delay;
	// deterministic (seeded 1), used by the server / SP only
	int retailRand15();

	bool findClosestPos(int3 &out, const int3 &source, const IBox &target_box,
						EntityRef agent) const;
	bool findPath(Path &out, const int3 &start, const int3 &end, EntityRef agent) const;
	// fin24: the agent stopped on a ladder (out of AP mid-climb, LadderMap::hangingLink)
	bool isHangingOnLadder(EntityRef agent) const;

	TileMap &tileMap() { return m_level.tile_map; }
	const TileMap &tileMap() const { return m_level.tile_map; }

	//TODO: updating navi map on demand
	const NaviMap *naviMap(int agent_size) const;
	const NaviMap *naviMap(EntityRef agent) const;
	const NaviMap *naviMap(const FBox &agent_box) const;
	// The agent's map, or the biggest smaller one if the agent does not fit at `pos`
	const NaviMap *naviMapAt(const FBox &agent_box, const int3 &pos, int filter_collider) const;

	const Grid::ObjectDef *refDesc(ObjectRef) const;
	const EntityMap::ObjectDef *refEntityDesc(int index) const;
	const TileMap::ObjectDef *refTileDesc(int index) const;

	const FBox refBBox(ObjectRef) const;
	const Tile *refTile(ObjectRef) const;
	Entity *refEntity(ObjectRef);
	Entity *refEntity(EntityRef);

	EntityRef toEntityRef(ObjectRef) const;
	EntityRef toEntityRef(int index) const;

	template <class TEntity, class TRef> TEntity *refEntity(TRef ref) {
		return dynamic_cast<TEntity *>(refEntity(ref));
	}

	ObjectRef findAny(const FBox &box, const FindFilter &filter = FindFilter()) const;
	void findAll(vector<ObjectRef> &out, const FBox &box,
				 const FindFilter &filter = FindFilter()) const;
	Intersection trace(const Segment3F &, const FindFilter &filter = FindFilter()) const;
	void traceCoherent(const vector<Segment3F> &, vector<Intersection> &out,
					   const FindFilter &filter = FindFilter()) const;

	bool isInside(const FBox &) const;
	bool isVisible(const float3 &eye_pos, EntityRef target, EntityRef ignore, int density) const;

	Mode mode() const { return m_mode; }
	bool isClient() const { return m_mode == Mode::client; }
	bool isServer() const { return m_mode == Mode::server; }

	template <class TGameMode, class... Args> void assignGameMode(const Args &...args) {
		ASSERT(!m_game_mode);
		m_game_mode.reset(new TGameMode(*this, args...));
	}
	GameMode *gameMode() const { return m_game_mode.get(); }
	Maybe<GameModeId> gameModeId() const;

	void setReplicator(Replicator *);
	void replicate(int entity_id);
	void replicate(const Entity *);
	void onMessage(MemoryStream &, int source_id);

	//TODO: single function with replication as a parameter
	// in some objects we can check if sound is played in the first frame or not
	void playSound(SoundId, const float3 &pos, SoundType sound_type = SoundType::normal);
	void replicateSound(SoundId, const float3 &pos, SoundType sound_type = SoundType::normal);

	bool sendOrder(Order *, EntityRef actor_ref);
	bool sendOrder(POrder &&order, EntityRef actor_ref);
	void sendMessage(CSpan<char> data, int target_id = -1);

	int filterIgnoreIndex(const FindFilter &filter) const;

	// Pairwise faction relations (retail team alignment, catalogue §5f.2): true if actors of
	// faction `self` should attack actors of faction `other`.
	const FactionRelations &factions() const { return m_level.entity_map.factions(); }
	bool factionsHostile(int self, int other) const { return factions().hostile(self, other); }
	// Hook for retail "Set Team Alignment Matrix": sets the one-way alignment and re-signs the
	// faction ids of team actors whose relation to the squad changed.
	// current_only: an in-game change (0x502200) that leaves the base matrix alone, so it
	// drifts back over time (driftTeamAlignment)
	void setTeamAlignment(int team, int towards, int value, bool current_only = false);
	// 0x502320 driven from the game tick: steps the current alignment matrix towards the base
	// one every FactionRelations::retail_alignment_drift_interval seconds of game time
	void driftTeamAlignment(double time_diff);
	// Hook for retail "Change Team": moves an actor / turret to retail team `team` and re-signs it.
	void setRetailTeam(EntityRef ref, int team);
	// Retail random encounter teams (0x4f7690): the all-hostile 9 x 9 matrix
	// (FactionRelations::setRetailEncounterAlignment), every team actor re-signed
	void applyRetailEncounterAlignment();
	// Retail player `player` belongs to team `team` (the "Change Player" table)
	void setRetailPlayerTeam(int player, int team);
	// Recomputes the faction of a team actor / turret from its retail team (attaches an AI brain
	// to actors that became hostile / neutral, detaches it from actors that joined the squad's side).
	void resignTeamEntity(ThinkingEntity &entity);

  private:
	const Mode m_mode;
	string m_map_name;
	u32 m_level_checksum = 0;
	Maybe<i64> m_retail_clock;
	RetailLightState m_retail_light;
	double m_retail_light_time = 0.0; // world time since the last fade step

	unsigned m_retail_rng = 1;
	double m_time_delta;
	double m_current_time;
	double m_last_time;

	double m_last_anim_frame_time;
	int m_anim_frame;

	//TODO: remove level
	Level m_level;
	TileMap &m_tile_map;
	EntityMap &m_entity_map;

	// One navigation map per agent size (2, 3, 4, 7 and the sizes of the units on the map,
	// created on demand: big units such as brahmin, Phil's bike or B-1000)
	mutable vector<std::unique_ptr<NaviMap>> m_navi_maps;
	std::unique_ptr<NaviHeightmap> m_navi_heightmap;
	void addNaviColliders(NaviMap &) const;
	const NaviMap *addNaviMap(int agent_size) const;
	mutable BloodFx m_blood_fx;
	LadderMap m_ladders;

	vector<pair<Dynamic<Entity>, int>> m_replace_list;

	PGameMode m_game_mode;

	Replicator *m_replicator;
	friend class EntityWorldProxy;
};

using PWorld = shared_ptr<World>;

}
