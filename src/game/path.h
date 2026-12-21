// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/base.h"

namespace game {

struct PathPos {
	PathPos() : node_id(0), delta(0.0f) {}
	void save(MemoryStream &) const;
	void load(MemoryStream &);

	int node_id;
	float delta;
};

class Path {
  public:
	// Each node can differ from previous one only
	// by a single component (x, y, or diagonal)
	// At least two points are needed for a valid path
	Path(const vector<int3> &nodes);
	Path() = default;

	void save(MemoryStream &) const;
	void load(MemoryStream &);

	// Returns true if finished
	// TODO: take current position (actual position, not computed from PathPos) into consideration
	bool follow(PathPos &pos, float step) const;
	float3 pos(const PathPos &pos) const;

	// Ladder climbs (ladders.h): vertical segments; nearClimb also covers the steps on / off
	bool isClimb(const PathPos &) const;
	bool nearClimb(const PathPos &) const;
	int climbDir(const PathPos &) const; // 1 up, -1 down, 0 not climbing

	bool isValid(const PathPos &) const;
	bool empty() const { return m_nodes.size() <= 1; }
	void visualize(int agent_size, SceneRenderer &) const;

	float length() const;
	float length(const PathPos &) const;
	// The length of the ladder climbs (isClimb segments) in the path
	float climbLength() const;

  private:
	vector<int3> m_nodes;
};

}
