// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail "Change Player" to player 1: map units that join the squad for a mission.

#include "game/single_player_mode.h"
#include "game/actor.h"
#include "game/character.h"
#include "game/world.h"
#include <algorithm>

namespace game {

static bool inSquadRoster(const string &name) {
	const auto &roster = SinglePlayerMode::campaignState().squad_roster;
	return std::find(roster.begin(), roster.end(), name) != roster.end();
}

bool SinglePlayerMode::isMissionPC(EntityRef ref) const {
	PCIndex idx = findPC(ref);
	if(!isValidIndex(idx) || idx.client_id != 0)
		return false;
	return !inSquadRoster(pc(idx)->character().name());
}

bool SinglePlayerMode::adoptMissionPC(EntityRef ref) {
	Actor *actor = m_world.refEntity<Actor>(ref);
	if(!actor || actor->isDead() || isValidIndex(findPC(ref)))
		return false;
	auto client_it = m_clients.find(0);
	if(client_it == m_clients.end())
		return false;
	auto &pcs = client_it->second.pcs;

	// The RPG sheet is keyed by name: keep it apart from the roster members' sheets.
	string base_name = actor->tag().empty() ? string("Unit") : actor->tag();
	if((int)base_name.size() > Character::max_name_size)
		base_name.resize(Character::max_name_size);
	string name = base_name;
	auto taken = [&](const string &n) {
		if(inSquadRoster(n))
			return true;
		for(const auto &p : pcs)
			if(p.character().name() == n)
				return true;
		return false;
	};
	for(int n = 2; taken(name) && n < 100; n++) {
		string suffix = " " + toString(n);
		name = base_name.substr(0, Character::max_name_size - suffix.size()) + suffix;
	}

	string proto_id = actor->proto().actor.isValid() ? actor->proto().actor->id : string("male");
	string icon_id = "CORE_prefab2";
	auto icons = Character::findIcons(proto_id);
	if(!icons.empty())
		icon_id = icons[0];

	pcs.emplace_back(PlayableCharacter(Character(name, icon_id, proto_id),
									   CharacterClass::defaultId()));
	pcs.back().setEntityRef(ref);
	actor->setClientId(0);
	actor->setFactionId(0);
	if(actor->AI())
		actor->detachAI();

	SoldierRPG &rpg = soldierRPG(name);
	rpg.actor_proto = proto_id;
	rpg.kia = false;
	rpg.unconscious = false;
	rpg.ap = rpg.max_ap;
	m_pc = pc(PCIndex(0, m_active_pc));
	return true;
}

bool SinglePlayerMode::releaseMissionPC(EntityRef ref) {
	if(!isMissionPC(ref))
		return false;
	auto client_it = m_clients.find(0);
	auto &pcs = client_it->second.pcs;
	int idx = findPC(ref).pc_id;
	if(idx < 0 || idx >= (int)pcs.size())
		return false;
	string name = pcs[idx].character().name();
	pcs.erase(pcs.begin() + idx);
	campaignState().soldiers.erase(name);

	auto &pax = m_vehicle.passenger_pcs;
	pax.erase(std::remove(pax.begin(), pax.end(), idx), pax.end());
	for(int &p : pax)
		if(p > idx)
			p--;

	if(Actor *actor = m_world.refEntity<Actor>(ref))
		actor->setClientId(-1);

	int count = pcCount();
	if(m_active_pc > idx || m_active_pc >= count)
		m_active_pc = max(0, m_active_pc - 1);
	m_active_pc = count > 0 ? clamp(m_active_pc, 0, count - 1) : 0;
	m_pc = count > 0 ? pc(PCIndex(0, m_active_pc)) : nullptr;
	return true;
}

}
