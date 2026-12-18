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
		m_alignment[team][towards] = clamp(value, -10, 10);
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
	return none;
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
	m_squad_team = clamp(squad_team, 0, max(count - 1, 0));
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
}

}
