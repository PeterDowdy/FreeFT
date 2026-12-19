// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Multiplayer Skilldex skills, sneak detection and experience on the DeathMatch server
// (BOS.exe 1.27; retail runs the same unit code in MP, gated by world+0x7c9 / +0x7b9).

#include "game/actor.h"
#include "game/character_rules.h"
#include "game/combat_rules.h"
#include "game/combat_text.h"
#include "game/container.h"
#include "game/death_match.h"
#include "game/door.h"
#include "game/retail_effects.h"
#include "game/retail_formulas.h"
#include "game/single_player_mode.h"
#include "game/trigger.h"
#include "game/world.h"
#include "sys/locale.h"

namespace game {

bool mpEnemies(const World &world, const Actor &a, const Actor &b) {
	if(&a == &b)
		return false;
	const auto *dm = dynamic_cast<const DeathMatch *>(world.gameMode());
	if(dm && dm->isTeamMode())
		return a.factionId() != b.factionId();
	// Free for all: every player is a side; units without a player (map critters) by faction
	if(a.clientId() >= 0 && b.clientId() >= 0)
		return a.clientId() != b.clientId();
	return a.factionId() != b.factionId() || a.clientId() != b.clientId();
}

namespace {
	// Retail log line from reason.txt with <user> / <thing> / <amount> filled in
	string reasonLine(const char *key, const char *fallback, const string &user,
					  const string &thing = {}, int amount = 0) {
		string text = locale::get((string("log_") + key).c_str(), fallback);
		auto put = [&](const string &tag, const string &val) {
			for(size_t pos; (pos = text.find(tag)) != string::npos;)
				text.replace(pos, tag.size(), val);
		};
		put("<user>", user);
		put("<thing>", thing);
		put("<amount>", std::to_string(amount));
		return text;
	}

	int levelForXP(int xp) {
		int level = 1;
		while(level < retail::max_level && xp >= retail::xpForLevel(level + 1))
			level++;
		return level;
	}

	bool nightHour(int hour) { return hour >= 20 || hour < 6; } // as SinglePlayerMode::isNight

	int rollD100() { return std::rand() % 100 + 1; }
}

DeathMatchServer::MpXpState &DeathMatchServer::mpXp(const PCIndex &idx) {
	auto key = std::make_pair(idx.client_id, idx.pc_id);
	auto it = m_pc_xp.find(key);
	if(it == m_pc_xp.end()) {
		int sheet_xp = 0;
		if(auto dit = m_soldier_defs.find(idx.client_id);
		   dit != m_soldier_defs.end() && idx.pc_id >= 0 && idx.pc_id < (int)dit->second.size())
			sheet_xp = dit->second[idx.pc_id].xp;
		it = m_pc_xp.emplace(key, newMpXpState(sheet_xp)).first;
	}
	return it->second;
}

const DeathMatchServer::MpXpState *DeathMatchServer::mpXpState(EntityRef ref) const {
	PCIndex idx = findPC(ref);
	auto it = m_pc_xp.find({idx.client_id, idx.pc_id});
	return it == m_pc_xp.end() ? nullptr : &it->second;
}

int DeathMatchServer::applyMpXP(MpXpState &st, const SoldierRPG &sheet, int amount) {
	int levels = 0;
	st.xp = int(min(1000000000LL, (long long)st.xp + amount));
	st.gained += amount;
	// Level-ups (0x60bce0 -> 0x607b30): HP per level, skill points, perk counter
	while(st.level < retail::max_level && st.xp >= retail::xpForLevel(st.level + 1)) {
		SoldierRPG rpg = sheet;
		rpg.level = ++st.level;
		rpg.level_hp = st.level_hp;
		rpg.skill_points = st.skill_points;
		rpg.levels_since_perk = st.levels_since_perk;
		rpg.pending_perk_points = st.perk_points;
		retailApplyLevelUp(rpg);
		st.level_hp = rpg.level_hp;
		st.skill_points = rpg.skill_points;
		st.levels_since_perk = rpg.levels_since_perk;
		st.perk_points = rpg.pending_perk_points;
		levels++;
	}
	return levels;
}

DeathMatchServer::MpXpState DeathMatchServer::newMpXpState(int sheet_xp) {
	MpXpState st;
	st.xp = max(0, sheet_xp);
	st.level = levelForXP(st.xp);
	st.levels_since_perk = SoldierRPG().levels_since_perk;
	return st;
}

bool DeathMatchServer::addMpXP(EntityRef ref, int amount) {
	// Actor AddExperience (0x576fb0): in a multiplayer game (world+0x7c9) nothing happens
	// unless net.allowXP (world+0x7b9) is set. No modifiers (no Swift Learner, no Tough Guy).
	if(!m_options.allow_xp || amount <= 0)
		return false;
	PCIndex idx = findPC(ref);
	Actor *actor = m_world.refEntity<Actor>(ref);
	if(idx.client_id < 0 || !actor || actor->isDead())
		return false;
	MpXpState &st = mpXp(idx);
	const SoldierRPG *sheet = actor->combatSheet();
	int old_level_hp = st.level_hp;
	int levels = applyMpXP(st, sheet ? *sheet : SoldierRPG(), amount);
	if(levels > 0) {
		int hp_gain = st.level_hp - old_level_hp;
		actor->setMaxHitPoints(actor->maxHitPoints() + hp_gain);
		actor->adjustHitPoints(hp_gain);
		actor->replicate();
		const CustomSoldierDef *def = soldierDef(ref);
		string name = def ? def->name : combat_text::actorName(actor);
		sendSystemMessage(idx.client_id, format("% reached level %.", name, st.level));
	}
	return true;
}

void DeathMatchServer::mpKillXP(EntityRef target_ref, EntityRef killer_ref) {
	// Squad::OnKill (0x4e0480): no XP in MP without Allow XP (0x4e049d); none for a unit of
	// the killer squad's own team (squad+0x39, 0x4e05c8); else the victim's GetXPValue
	// int(max(XP Reward, 1) * 2^((level - 1) / 4)) goes to every living member of the killer's
	// squad (0x4e0640; Tough Guy doubling is single player only, 0x4e0681).
	if(!m_options.allow_xp || !killer_ref || killer_ref == target_ref)
		return;
	PCIndex kidx = findPC(killer_ref);
	const Actor *killer = m_world.refEntity<Actor>(killer_ref);
	const Actor *victim = m_world.refEntity<Actor>(target_ref);
	if(kidx.client_id < 0 || !killer || !victim || !mpEnemies(m_world, *killer, *victim))
		return;
	int victim_xp = 0;
	if(PCIndex vidx = findPC(target_ref); vidx.client_id >= 0)
		victim_xp = mpXp(vidx).xp;
	else
		sscanf(victim->retailUnarmed().c_str(), "%d", &victim_xp);
	int amount = SinglePlayerMode::retailKillXP(victim->xpReward(), victim_xp);
	auto cit = m_clients.find(kidx.client_id);
	if(cit == m_clients.end() || amount <= 0)
		return;
	bool any = false;
	for(const auto &pc : cit->second.pcs)
		any |= addMpXP(pc.entityRef(), amount);
	if(any)
		sendSystemMessage(kidx.client_id,
						  reasonLine("gainExperience", "Gained <amount> experience points.", "",
									 "", amount));
}

bool DeathMatchServer::chargeMpSkillAP(int client_id, Actor &actor, int skill_id) {
	int cost = ap_cost::science();
	bool long_skill = false;
	switch(SkillId(skill_id)) {
	case SkillId::sneak:
		cost = ap_cost::sneak();
		break;
	case SkillId::lockpick:
		cost = ap_cost::lockpick();
		break;
	case SkillId::steal:
		cost = ap_cost::steal();
		break;
	case SkillId::traps:
		cost = ap_cost::traps();
		break;
	case SkillId::repair:
		cost = ap_cost::repair();
		long_skill = true;
		break;
	default:
		break;
	}
	float *left = nullptr;
	if(m_turn_based) {
		if(m_active_turn_client >= 0 && client_id != m_active_turn_client)
			return false;
		auto it = m_client_turn_ap.find(client_id);
		left = it != m_client_turn_ap.end() ? &it->second :
											  &(m_client_turn_ap[client_id] = max_turn_ap);
	} else {
		auto it = m_ctb_ap.find(actor.ref());
		if(it == m_ctb_ap.end()) {
			const SoldierRPG *sheet = actor.combatSheet();
			float max_ap = sheet ? float(max(1, retailDerivedStats(*sheet).max_ap)) : 10.0f;
			it = m_ctb_ap.emplace(actor.ref(), max_ap).first;
		}
		left = &it->second;
	}
	if(long_skill) {
		*left = retailLongSkillAPAfter(*left, float(cost));
		return true;
	}
	if(*left + 0.001f < float(cost)) {
		sendSystemMessage(client_id, "Not enough AP!");
		return false;
	}
	*left -= float(cost);
	return true;
}

static bool losTo(const World &world, const Actor &observer, const Actor &target) {
	const FBox &box = observer.boundingBox();
	float3 eye_pos = asXZY(box.center().xz(), box.y() + box.height() * 0.75f);
	return world.isVisible(eye_pos, target.ref(), observer.ref(), 4);
}

string DeathMatchServer::toggleMpSneak(int client_id, Actor &actor) {
	const SoldierRPG *rpg = actor.combatSheet();
	if(!rpg)
		return "";
	string name = combat_text::actorName(&actor);
	if(const CustomSoldierDef *def = soldierDef(actor.ref()))
		name = def->name;
	if(!actor.mpSneaking()) {
		// 0x5447d5: a Sneak skill <= 0 cannot sneak
		if(rpg->skills[(int)SkillId::sneak] <= 0)
			return reasonLine("cannotSneak", "You cannot sneak.", name);
		// 0x544dcc..0x545462: refused while an enemy within 60 tiles with LOS would spot the
		// sneaker; the range is doubled in MP (0x54544f)
		bool night = nightHour(m_lighting_hour);
		for(int n = 0; n < m_world.entityCount(); n++) {
			const Actor *other = m_world.refEntity<Actor>(n);
			if(!other || other->isDead() || !mpEnemies(m_world, *other, actor))
				continue;
			if(SinglePlayerMode::sneakSpotted(*other, actor, *rpg, other->combatSheet(),
												 night ? retail_night_light : 1.0f,
											  true) &&
			   losTo(m_world, *other, actor))
				return reasonLine("failedSneak", "You cannot sneak while enemies can detect you.",
								  name);
		}
	}
	if(!chargeMpSkillAP(client_id, actor, int(SkillId::sneak)))
		return "";
	actor.setMpSneaking(!actor.mpSneaking());
	// Sneak::Update (0x5a1fe0) tests again every 5 s (world time + 5000 ms)
	m_pc_state[actor.ref()].sneak_check = m_server_clock + 5.0;
	actor.replicate();
	return "";
}

void DeathMatchServer::tickSneak() {
	// Sneak::Update (0x5a1fe0): every 5 s the sneak check 0x5a2120 runs over the observers; the
	// first enemy that spots the sneaker (R x 2 in MP > distance, LOS within 60 tiles) ends the
	// sneak: log_sneakRevealed "<user> has been detected." and the Sneak state is removed.
	bool night = nightHour(m_lighting_hour);
	for(auto &cit : m_clients)
		for(const PlayableCharacter &pc : cit.second.pcs) {
			Actor *actor = m_world.refEntity<Actor>(pc.entityRef());
			if(!actor || !actor->mpSneaking())
				continue;
			if(actor->isDead()) {
				actor->setMpSneaking(false);
				actor->replicate();
				continue;
			}
			MpPcState &st = m_pc_state[actor->ref()];
			if(m_server_clock < st.sneak_check)
				continue;
			st.sneak_check = m_server_clock + 5.0;
			const SoldierRPG *rpg = actor->combatSheet();
			bool spotted = !rpg || rpg->skills[(int)SkillId::sneak] <= 0;
			for(int n = 0; n < m_world.entityCount() && !spotted; n++) {
				const Actor *other = m_world.refEntity<Actor>(n);
				if(!other || other->isDead() || !mpEnemies(m_world, *other, *actor))
					continue;
				spotted = SinglePlayerMode::sneakSpotted(*other, *actor, *rpg,
														 other->combatSheet(),
												 night ? retail_night_light : 1.0f, true) &&
						  losTo(m_world, *other, *actor);
			}
			if(!spotted)
				continue;
			actor->setMpSneaking(false);
			actor->replicate();
			string name = combat_text::actorName(actor);
			if(const CustomSoldierDef *def = soldierDef(actor->ref()))
				name = def->name;
			sendSystemMessage(cit.first,
							  reasonLine("sneakRevealed", "<user> has been detected.", name));
		}
}

string DeathMatchServer::useMpSkill(int client_id, EntityRef user_ref, EntityRef target_ref,
									int skill_id) {
	if(m_match_over || m_lobby)
		return "";
	if(auto ci = m_client_infos.find(client_id);
	   ci != m_client_infos.end() && (ci->second.is_spectator || ci->second.is_waiting))
		return "";
	if(skill_id == int(SkillId::first_aid) || skill_id == int(SkillId::doctor))
		return useMedicalSkill(client_id, user_ref, target_ref, skill_id);
	auto cit = m_clients.find(client_id);
	if(cit == m_clients.end())
		return "";
	bool owns = false;
	for(const auto &pc : cit->second.pcs)
		owns |= pc.entityRef() == user_ref;
	Actor *user = m_world.refEntity<Actor>(user_ref);
	if(!owns || !user || user->isDead() || user->isDying())
		return "";
	const SoldierRPG *rpg = user->combatSheet();
	if(!rpg)
		return "";
	string name = combat_text::actorName(user);
	if(const CustomSoldierDef *def = soldierDef(user_ref))
		name = def->name;

	if(skill_id == int(SkillId::sneak))
		return toggleMpSneak(client_id, *user);

	Entity *target = m_world.refEntity(target_ref);
	if(!target)
		return "";
	// Skill reach (as the campaign's Skilldex targeting): out of reach -> log_skillOutOfReach
	if(distance(user->boundingBox(), target->boundingBox()) > 24.0f)
		return reasonLine("skillOutOfReach", "<thing> moved away", name,
						  target->typeId() == EntityId::actor ?
							  combat_text::actorName(static_cast<const Actor *>(target)) :
							  string("That"));

	if(skill_id == int(SkillId::repair)) {
		// Repair on a unit: robots only (useMedicalSkill's repair branch, 0x579a0b)
		if(target->typeId() == EntityId::actor)
			return useMedicalSkill(client_id, user_ref, target_ref, skill_id);
		return "";
	}

	if(skill_id == int(SkillId::lockpick)) {
		// Retail Lockpick (0x5ad3f0 doors / 0x5b1d40 containers), the campaign's rules
		if(!dynamic_cast<Door *>(target) && !dynamic_cast<Container *>(target))
			return "";
		if(!chargeMpSkillAP(client_id, *user, skill_id))
			return "";
		int xp_value = 0;
		string msg = SinglePlayerMode::applyLockpick(target, rpg->skills[(int)SkillId::lockpick],
													 name, xp_value);
		m_world.replicate(target);
		// xpflag quirk: XP only from the second success on an object
		if(xp_value > 0 && !m_xpflag_objects.insert(target_ref.index()).second)
			addMpXP(user_ref, retailSkillXP(xp_value));
		return msg;
	}

	if(skill_id == int(SkillId::traps)) {
		// Disarm a map trap (0x5d0750) as the campaign does; MP traps carry no xpflag
		Trigger *trap = dynamic_cast<Trigger *>(target);
		if(!trap || trap->classId() != TriggerClassId::trap_zone || !trap->isActive())
			return "";
		if(!chargeMpSkillAP(client_id, *user, skill_id))
			return "";
		RetailDisarmParams params;
		params.traps_skill = rpg->skills[(int)SkillId::traps];
		params.difficulty = trap->trapDifficulty();
		params.skill_roll = trap->trapSkillRoll();
		params.demolition_expert = retailPerkRank(*rpg, "Demolition Expert") > 0;
		params.crazy_bomber = retailPerkRank(*rpg, "Crazy Bomber") > 0;
		auto cf_traits = retailCritFailTraits(*rpg);
		params.jinxed = cf_traits.doubled;
		params.can_crit_fail = cf_traits.can_crit_fail;
		auto outcome = retailDisarmTrap(params, rollD100(), rollD100());
		string thing = trap->tag().empty() ? string("trap") : trap->tag();
		switch(outcome) {
		case RetailDisarmOutcome::boggled:
			return reasonLine("trapFailWarning", "<user> is boggled by the complexity of the <thing>.",
							  name, thing);
		case RetailDisarmOutcome::failed:
			return reasonLine("trapFailDisarm", "<user> failed to disarm the <thing>.", name, thing);
		case RetailDisarmOutcome::disarmed:
			trap->setActive(false);
			m_world.replicate(trap);
			return reasonLine("trapDisarm", "<user> disarmed the <thing>.", name, thing);
		default: {
			int dmg = trap->damage() > 0 ? trap->damage() : 35;
			user->onImpact(DamageType::explosive, float(dmg), float3(0.0f, 8.0f, 0.0f), trap->ref());
			trap->setActive(false);
			m_world.replicate(trap);
			return reasonLine("trapCriticalFail", "<user> fumbles carelessly and sets off the <thing>.",
							  name, thing);
		}
		}
	}

	if(skill_id == int(SkillId::science)) {
		// ScienceSwitch / PowerNode (0x5baac0 -> 0x5b9e30): Science - "Science Difficulty"
		// roll; XP clamp(max(difficulty, 25)) with the xpflag quirk. The MP server has no
		// trigger scripts, so a used console changes nothing else.
		Trigger *sw = dynamic_cast<Trigger *>(target);
		if(!sw || sw->classId() != TriggerClassId::switch_zone ||
		   (sw->targetMap() != "ScienceSwitch" && sw->targetMap() != "PowerNode"))
			return "";
		if(!chargeMpSkillAP(client_id, *user, skill_id))
			return "";
		int difficulty = sw->trapDifficulty();
		auto roll = retailSkillRoll(rpg->skills[(int)SkillId::science] - difficulty, 0,
									rollD100(), rollD100());
		if(!roll.success)
			return reasonLine("failedScience", "Failed to execute any commands through the console.",
							  name);
		if(!m_xpflag_objects.insert(target_ref.index()).second)
			addMpXP(user_ref, retailSkillXP(max(difficulty, 25)));
		return reasonLine("usedScience", "Console activated.", name);
	}

	// Steal (WSteal, 0x55991f): the retail steal window and its caught test are not decoded
	return "";
}

}
