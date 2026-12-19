// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"

namespace game {

// Pairwise faction relations of converted retail maps (catalogue §5f.2).
//
// Retail gives every actor a Player, every Player a Team and every pair of teams an alignment
// (+10 friend .. -10 enemy, an n x n matrix that triggers may change at run time). Two teams are
// hostile when either direction is negative. Converted maps encode the team in the faction id,
// keeping the sign convention the rest of the game relies on (sign = relation to the squad):
//
//   0          the squad's side (the squad's team and teams friendly to it)
//   2 + t      team t, hostile to the squad
//   -2 - t     team t, neutral to the squad (fights only the teams it is hostile to, and
//              defends itself)
//   -1         neutral_faction_id: set dressing (corpses), never part of a fight
//
// Maps without a team table (legacy / multiplayer maps) keep the old rule: every faction >= 0 is
// hostile to every other faction.
class FactionRelations {
  public:
	static int hostileFactionId(int team) { return 2 + team; }
	static int neutralFactionId(int team) { return -2 - team; }

	bool isValid() const { return !m_alignment.empty(); }
	int teamCount() const { return m_alignment.size(); }
	int squadTeam() const { return m_squad_team; }

	// Retail team of a faction id (faction 0 is the squad's team). None for -1 / 1 / unknown teams.
	Maybe<int> teamOf(int faction_id) const;
	// Faction id that team `team` should have given its alignment towards the squad.
	int factionOf(int team) const;
	// Lower of the two alignment directions (retail: hostile if either side is negative).
	int alignment(int team1, int team2) const;
	// Retail 0x505880 as the AI target score uses it (0x5206f0 -> 0x5e6790): the one-way value of
	// `team` towards `towards` (matrix row `team`); "No Team" (team 0) on either side is -10
	int alignmentTowards(int team, int towards) const;

	// True if actors of faction `self` should attack actors of faction `other`.
	bool hostile(int self, int other) const;

	// Run-time hook for retail "Set Team Alignment Matrix" (catalogue §5f.2 / §5g.2): sets the
	// one-way alignment of `team` towards `towards`. The caller re-signs the faction ids of
	// actors whose team relation to the squad changed (see World::setTeamAlignment).
	void setAlignment(int team, int towards, int value);
	// Retail keeps two matrices: the base one (world+0x520) and the current one (+0x571).
	// "Set Team Alignment Matrix" (0x6833b0) writes both; in-game events (0x502200: caught
	// stealing, attacks) write only the current one through this call.
	void setCurrentAlignment(int team, int towards, int value);
	int baseAlignment(int team, int towards) const;
	// 0x502320, called from the world tick (0x4fc266): every retail_alignment_drift_interval
	// of game time each current entry steps by 1 towards its base entry (base entries of 0 are
	// left alone). Returns true if anything changed.
	bool driftTowardsBase();
	// world+0x2c9 = 0x7530 ms (set in the world ctor 0x504715); the first step is one interval
	// after the map starts (0x5054b3)
	static constexpr double retail_alignment_drift_interval = 30.0;
	// Game time since the last drift step (world+0x518 holds the next due time; saved as
	// alignment_drift_time so a loaded game steps on schedule)
	double driftTime() const { return m_drift_time; }
	void setDriftTime(double time) { m_drift_time = time; }
	// Team by retail name: exact (case-insensitive), "<index> <name>" ("3 Tribals (T)"),
	// "Team <index>", or the name without its index / "(X)" suffix ("BOS" for "1 BOS (B)").
	Maybe<int> findTeam(Str name) const;
	// Retail Player -> Team table (player 1 is the squad); used by "Change Player".
	Maybe<int> teamOfPlayer(int player) const;
	void setPlayerTeams(vector<int> player_team) { m_player_team = std::move(player_team); }
	const string &teamName(int team) const { return m_team_names[team]; }

	void setTeams(vector<string> names, vector<vector<int>> alignment, int squad_team);
	// Retail random encounter setup (0x4f7690, after the forces are placed, 0x4f8567): the 9 x 9
	// team matrix gets 1 on the diagonal and -10 everywhere else, then [0][0] = -10, in both the
	// base and the current matrix. Every team is the enemy of every other one; the squad's
	// team keeps its index. Maps with fewer teams get "Team n" rows up to 9.
	void setRetailEncounterAlignment();
	static constexpr int retail_team_count = 9;
	// The team of retail player `player` (0x4f7690 writes player i + 2's +0x39)
	void setPlayerTeam(int player, int team);

	// <entity_map teams="A|B|..." squad_team="1" team_alignment="a00 a01 ..." player_teams="...">
	void load(CXmlNode entity_map_node);
	void save(XmlNode entity_map_node) const;

  private:
	vector<string> m_team_names;
	vector<vector<int>> m_alignment;
	vector<vector<int>> m_base_alignment;
	vector<int> m_player_team;
	double m_drift_time = 0.0;
	int m_squad_team = 1;
};

// Factions which get an AI brain: everything except the squad's side and set dressing.
inline bool isAiFaction(int faction_id) { return faction_id != 0 && faction_id != neutral_faction_id; }

}
