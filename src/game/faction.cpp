// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/faction.h"

namespace game {

Maybe<int> FactionRelations::teamOf(int faction_id) const {
	int team = faction_id == 0 ? m_squad_team :
			   faction_id >= 2 ? faction_id - 2 :
			   faction_id <= -2 ? -2 - faction_id :
								 -1;
	if(team < 0 || team >= teamCount())
		return none;
	return team;
}

int FactionRelations::alignment(int team1, int team2) const {
	if(team1 == team2)
		return 10;
	return min(m_alignment[team1][team2], m_alignment[team2][team1]);
}

int FactionRelations::alignmentTowards(int team, int towards) const {
	if(team < 0 || towards < 0 || team >= teamCount() || towards >= teamCount())
		return 0;
	if(team == 0 || towards == 0)
		return -10;
	return m_alignment[team][towards];
}

int FactionRelations::factionOf(int team) const {
	int align = alignment(team, m_squad_team);
	return align > 0 ? 0 : align < 0 ? hostileFactionId(team) : neutralFactionId(team);
}

bool FactionRelations::hostile(int self, int other) const {
	if(self == other)
		return false;
	if(!isValid())
		return other >= 0; // legacy rule: every other non-negative faction is an enemy
	// Relation to the squad's side is the sign of the other faction id.
	if(self == 0 || other == 0)
		return (self == 0 ? other : self) > 0;
	auto team1 = teamOf(self), team2 = teamOf(other);
	if(!team1 || !team2)
		return false;
	return alignment(*team1, *team2) < 0;
}

void FactionRelations::setAlignment(int team, int towards, int value) {
	if(team >= 0 && team < teamCount() && towards >= 0 && towards < teamCount())
		m_alignment[team][towards] = m_base_alignment[team][towards] = clamp(value, -10, 10);
}

void FactionRelations::setCurrentAlignment(int team, int towards, int value) {
	if(team >= 0 && team < teamCount() && towards >= 0 && towards < teamCount())
		m_alignment[team][towards] = clamp(value, -10, 10);
}

int FactionRelations::baseAlignment(int team, int towards) const {
	if(team < 0 || towards < 0 || team >= teamCount() || towards >= teamCount())
		return 0;
	return m_base_alignment[team][towards];
}

bool FactionRelations::driftTowardsBase() {
	bool changed = false;
	for(int i = 0; i < teamCount(); i++)
		for(int j = 0; j < teamCount(); j++) {
			int base = m_base_alignment[i][j], &cur = m_alignment[i][j];
			if(base != cur && base != 0) {
				cur += cur < base ? 1 : -1;
				changed = true;
			}
		}
	return changed;
}

static string coreTeamName(Str name) {
	// "1 BOS (B)" -> "bos", "Beast Lords (T)" -> "beast lords"
	string out = toLower(name);
	int digits = 0;
	while(digits < (int)out.size() && isdigit((unsigned char)out[digits]))
		digits++;
	if(digits > 0 && digits < (int)out.size() && out[digits] == ' ')
		out = out.substr(digits + 1);
	if(auto paren = out.rfind('('); paren != string::npos && out.back() == ')')
		out.resize(paren);
	while(!out.empty() && out.back() == ' ')
		out.pop_back();
	while(!out.empty() && out.front() == ' ')
		out.erase(out.begin());
	return out;
}

Maybe<int> FactionRelations::findTeam(Str name) const {
	string lo_name = toLower(name);
	for(int n = 0; n < (int)m_team_names.size(); n++)
		if(toLower(m_team_names[n]) == lo_name)
			return n;
	// Some retail triggers name teams as "<index> <name>" (e.g. "3 Tribals (T)")
	int digits = 0;
	while(digits < (int)lo_name.size() && isdigit((unsigned char)lo_name[digits]))
		digits++;
	if(digits > 0 && digits < (int)lo_name.size() && lo_name[digits] == ' ') {
		int index = atoi(lo_name.c_str());
		if(index >= 0 && index < teamCount())
			return index;
	}
	// "Team 8"
	if(lo_name.size() > 5 && lo_name.compare(0, 5, "team ") == 0 &&
	   isdigit((unsigned char)lo_name[5])) {
		int index = atoi(lo_name.c_str() + 5);
		if(index >= 0 && index < teamCount())
			return index;
	}
	// Name without the index prefix / "(X)" suffix on either side ("BOS" -> "1 BOS (B)")
	string core = coreTeamName(name);
	if(core.empty())
		return none;
	for(int n = 0; n < (int)m_team_names.size(); n++)
		if(coreTeamName(m_team_names[n]) == core)
			return n;
	return none;
}

Maybe<int> FactionRelations::teamOfPlayer(int player) const {
	if(player == 1)
		return m_squad_team;
	if(player < 0 || player >= (int)m_player_team.size())
		return none;
	int team = m_player_team[player];
	if(team < 0 || team >= teamCount())
		return none;
	return team;
}

void FactionRelations::setTeams(vector<string> names, vector<vector<int>> alignment,
								int squad_team) {
	int count = alignment.size();
	for(auto &row : alignment)
		if((int)row.size() != count)
			return;
	names.resize(count);
	m_team_names = std::move(names);
	m_alignment = std::move(alignment);
	m_base_alignment = m_alignment;
	m_squad_team = clamp(squad_team, 0, max(count - 1, 0));
}

void FactionRelations::setRetailEncounterAlignment() {
	int count = max(teamCount(), retail_team_count);
	vector<string> names = m_team_names;
	names.resize(count);
	for(int n = 0; n < count; n++)
		if(names[n].empty())
			names[n] = n == 0 ? string("No Team") : format("Team %", n);
	vector<vector<int>> matrix(count, vector<int>(count, 0));
	for(int i = 0; i < count; i++)
		for(int j = 0; j < count; j++)
			matrix[i][j] = i == j ? 1 : -10;
	matrix[0][0] = -10;
	int squad_team = isValid() ? m_squad_team : 1;
	setTeams(std::move(names), std::move(matrix), squad_team);
}

void FactionRelations::setPlayerTeam(int player, int team) {
	if(player < 0 || player > 64)
		return;
	if((int)m_player_team.size() <= player)
		m_player_team.resize(player + 1, 0);
	m_player_team[player] = team;
}

void FactionRelations::load(CXmlNode node) {
	*this = {};
	auto values_attrib = node.tryAttrib("team_alignment");
	if(!values_attrib)
		return;
	vector<string> names;
	if(auto names_attrib = node.tryAttrib("teams"))
		for(auto name : tokenize(names_attrib, '|'))
			names.emplace_back(name);
	vector<int> values;
	for(auto token : tokenize(values_attrib, ' '))
		if(!token.empty())
			values.push_back(atoi(string(token).c_str()));
	int count = 0;
	while((count + 1) * (count + 1) <= (int)values.size())
		count++;
	if(count == 0 || count * count != (int)values.size())
		return;
	vector<vector<int>> matrix(count, vector<int>(count));
	for(int i = 0; i < count; i++)
		for(int j = 0; j < count; j++)
			matrix[i][j] = values[i * count + j];
	setTeams(std::move(names), std::move(matrix), node.tryAttrib<int>("squad_team", 1));
	// Saves made after an in-game change keep the base matrix apart from the current one
	if(auto base_attrib = node.tryAttrib("team_base_alignment")) {
		vector<int> base;
		for(auto token : tokenize(base_attrib, ' '))
			if(!token.empty())
				base.push_back(atoi(string(token).c_str()));
		if((int)base.size() == count * count)
			for(int i = 0; i < count; i++)
				for(int j = 0; j < count; j++)
					m_base_alignment[i][j] = base[i * count + j];
	}
	if(auto players_attrib = node.tryAttrib("player_teams"))
		for(auto token : tokenize(players_attrib, ' '))
			if(!token.empty())
				m_player_team.push_back(atoi(string(token).c_str()));
	m_drift_time = max(0.0f, node.tryAttrib<float>("alignment_drift_time", 0.0f));
}

void FactionRelations::save(XmlNode node) const {
	if(!isValid())
		return;
	TextFormatter names, values;
	for(int n = 0; n < teamCount(); n++)
		names("%%", n ? "|" : "", m_team_names[n]);
	for(int i = 0; i < teamCount(); i++)
		for(int j = 0; j < teamCount(); j++)
			values("%%", i || j ? " " : "", m_alignment[i][j]);
	node.addAttrib("teams", node.own(names.text()));
	node.addAttrib("squad_team", m_squad_team);
	node.addAttrib("team_alignment", node.own(values.text()));
	if(m_base_alignment != m_alignment) {
		TextFormatter base;
		for(int i = 0; i < teamCount(); i++)
			for(int j = 0; j < teamCount(); j++)
				base("%%", i || j ? " " : "", m_base_alignment[i][j]);
		node.addAttrib("team_base_alignment", node.own(base.text()));
	}
	if(!m_player_team.empty()) {
		TextFormatter players;
		for(int n = 0; n < (int)m_player_team.size(); n++)
			players("%%", n ? " " : "", m_player_team[n]);
		node.addAttrib("player_teams", node.own(players.text()));
	}
	if(m_drift_time > 0.0)
		node.addAttrib("alignment_drift_time", float(m_drift_time));
}

}
