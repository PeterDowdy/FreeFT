// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Multiplayer Skilldex skills, sneak detection and experience on the DeathMatch server
// (BOS.exe 1.27; retail runs the same unit code in MP, gated by world+0x7c9 / +0x7b9).

#include "game/actor.h"
#include "game/brain.h"
#include "game/impact.h"
#include "game/perks.h"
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


	int rollD100() { return std::rand() % 100 + 1; }
}

DeathMatchServer::MpXpState &DeathMatchServer::mpXp(const PCIndex &idx) {
	auto key = std::make_pair(idx.client_id, idx.pc_id);
	auto it = m_pc_xp.find(key);
	if(it == m_pc_xp.end()) {
		CustomSoldierDef sheet;
		sheet.xp = 0;
		sheet.levels_since_perk = SoldierRPG().levels_since_perk;
		if(auto dit = m_soldier_defs.find(idx.client_id);
		   dit != m_soldier_defs.end() && idx.pc_id >= 0 && idx.pc_id < (int)dit->second.size())
			sheet = dit->second[idx.pc_id];
		it = m_pc_xp.emplace(key, newMpXpState(sheet)).first;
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

DeathMatchServer::MpXpState DeathMatchServer::newMpXpState(const CustomSoldierDef &sheet) {
	MpXpState st = newMpXpState(sheet.xp);
	st.skill_points = max(0, sheet.skill_points);
	st.perk_points = max(0, sheet.perk_points);
	st.levels_since_perk = max(0, sheet.levels_since_perk);
	return st;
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
	sendPcState(idx.client_id);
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
	if(amount <= 0)
		return;
	// 0x4e0605..0x4e0626: the XP goes into the squad's pool (+0x3f); only outside TB
	// (world+0x427 == 0) is it handed out at once. There is no MP check here, so MP holds kill
	// XP in TB as the campaign does; the pool is paid when the squad's turn starts (0x50a10d).
	if(m_turn_based) {
		m_kill_xp_pool[kidx.client_id] += amount;
		return;
	}
	awardSquadKillXP(kidx.client_id, amount);
}

void DeathMatchServer::awardSquadKillXP(int client_id, int amount) {
	// 0x4e0640: every living member of the squad gets the pool; one "Gained N" line
	auto cit = m_clients.find(client_id);
	if(cit == m_clients.end() || amount <= 0)
		return;
	bool any = false;
	for(const auto &pc : cit->second.pcs)
		any |= addMpXP(pc.entityRef(), amount);
	if(any)
		sendSystemMessage(client_id, reasonLine("gainExperience",
												"Gained <amount> experience points.", "", "",
												amount));
}

void DeathMatchServer::flushKillXPPool(int client_id) {
	auto it = m_kill_xp_pool.find(client_id);
	if(it == m_kill_xp_pool.end())
		return;
	int amount = it->second;
	m_kill_xp_pool.erase(it);
	awardSquadKillXP(client_id, amount);
}

int DeathMatchServer::killXPPool(int client_id) const {
	auto it = m_kill_xp_pool.find(client_id);
	return it == m_kill_xp_pool.end() ? 0 : it->second;
}

bool DeathMatchServer::chargeMpAP(int client_id, Actor &actor, float cost, bool long_action) {
	float *left = nullptr;
	if(m_turn_based && ((m_active_turn_client >= 0 && client_id != m_active_turn_client) ||
						!unitOwnTurn(actor.ref())))
		return false;
	// mp29: the soldier's own AP in TB too (retail TB uses the characters' real AP)
	left = &unitAPSlot(actor);
	if(long_action) {
		// 0x5705f4: a long skill the AP do not cover takes them all and, in TB, ends the
		// unit's turn (0x5072c0)
		bool short_ap = *left + 0.001f < cost;
		*left = retailLongSkillAPAfter(*left, cost);
		if(m_turn_based && short_ap)
			endUnitTurn(actor.ref());
		return true;
	}
	if(*left + 0.001f < cost) {
		sendSystemMessage(client_id, "Not enough AP!");
		return false;
	}
	*left -= cost;
	return true;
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
	return chargeMpAP(client_id, actor, float(cost), long_skill);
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
		float light = retailLightAt(m_world, actor); // 0x5a2120 -> 0x5e0ce0, the sneaker
		for(int n = 0; n < m_world.entityCount(); n++) {
			const Actor *other = m_world.refEntity<Actor>(n);
			if(!other || other->isDead() || !mpEnemies(m_world, *other, actor))
				continue;
			if(SinglePlayerMode::sneakSpotted(*other, actor, *rpg, other->combatSheet(), light,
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
			float light = retailLightAt(m_world, *actor);
			for(int n = 0; n < m_world.entityCount() && !spotted; n++) {
				const Actor *other = m_world.refEntity<Actor>(n);
				if(!other || other->isDead() || !mpEnemies(m_world, *other, *actor))
					continue;
				spotted = SinglePlayerMode::sneakSpotted(*other, *actor, *rpg,
														 other->combatSheet(), light, true) &&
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
		// Retail bug S9: XP only from the second success on an object; fixed: the first only
		if(xp_value > 0 && m_xpflag_objects.insert(target_ref.index()).second)
			addMpXP(user_ref, retailSkillXP(xp_value));
		return msg;
	}

	if(skill_id == int(SkillId::traps)) {
		// Disarm a map trap (0x5d0750) as the campaign does
		Trigger *trap = dynamic_cast<Trigger *>(target);
		if(!trap || trap->classId() != TriggerClassId::trap_zone || !trap->isActive()) {
			// A trap a player set (blk1): the nearest one this player knows in reach, as the
			// campaign's Traps skill (disarmNearbyTrap)
			bool found = false;
			string msg = disarmMpTrap(client_id, *user, *rpg, found);
			return found ? msg : string("No detectable trap in range.");
		}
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
		int diff = 0;
		auto outcome = retailDisarmTrap(params, rollD100(), rollD100(), &diff);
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
			// Retail bug S10: no XP in retail (xpflag never set); fixed as the campaign
			if(int xp = retailDisarmXP(true, diff, params.difficulty, /*xp_given*/ false); xp > 0)
				addMpXP(user_ref, xp);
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
		// roll; XP clamp(max(difficulty, 25)) for the first success (retail bug S9 fixed:
		// retail gave it only from the second). The MP server has no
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
		if(m_xpflag_objects.insert(target_ref.index()).second)
			addMpXP(user_ref, retailSkillXP(max(difficulty, 25)));
		return reasonLine("usedScience", "Console activated.", name);
	}

	// Steal runs through the steal window (kClientMsgSteal -> mpSteal), one roll per move
	return "";
}

namespace {
	SoldierRPG sheetFromDef(const CustomSoldierDef &def, int level) {
		SoldierRPG rpg;
		int *stats[7] = {&rpg.str, &rpg.per, &rpg.end, &rpg.cha, &rpg.intel, &rpg.agi, &rpg.lck};
		for(int i = 0; i < 7; i++)
			*stats[i] = def.special[i];
		for(int i = 0; i < SoldierRPG::skill_count; i++)
			rpg.skills[i] = i < CustomSoldierDef::kNumSkills ? def.skills[i] : 0;
		rpg.perks = def.perks;
		rpg.traits = def.traits;
		rpg.race = def.race;
		rpg.tag_skills = def.tag_skills;
		rpg.level = level;
		return rpg;
	}

	void defFromSheet(const SoldierRPG &rpg, CustomSoldierDef &def) {
		const int *stats[7] = {&rpg.str, &rpg.per, &rpg.end, &rpg.cha, &rpg.intel, &rpg.agi, &rpg.lck};
		for(int i = 0; i < 7; i++)
			def.special[i] = *stats[i];
		for(int i = 0; i < CustomSoldierDef::kNumSkills; i++)
			def.skills[i] = rpg.skills[i];
		def.perks = rpg.perks;
		def.tag_skills = rpg.tag_skills;
	}

	bool isTrapTargetOpen(const Entity *ent) {
		if(!ent)
			return false;
		if(const Door *door = dynamic_cast<const Door *>(ent))
			return door->isOpened() || door->isOpening();
		if(const Container *cont = dynamic_cast<const Container *>(ent))
			return cont->isOpened();
		return false;
	}

	EntityRef findMpTrapTarget(World &world, const float3 &pos, float max_dist) {
		EntityRef best;
		float best_dist = max_dist;
		for(int n = 0; n < world.entityCount(); n++) {
			const Entity *ent = world.refEntity<Entity>(n);
			if(!ent || !isOneOf(ent->typeId(), EntityId::door, EntityId::container))
				continue;
			if(ent->typeId() == EntityId::container &&
			   static_cast<const Container *>(ent)->isAlwaysOpened())
				continue;
			float d = distance(ent->boundingBox(), FBox(pos, pos));
			if(d <= best_dist) {
				best_dist = d;
				best = ent->ref();
			}
		}
		return best;
	}

	const OtherItemProto *trapProto(const string &id) {
		ProtoIndex pidx = findProto(id, ProtoId::other);
		if(!pidx.isValid())
			return nullptr;
		return &static_cast<const OtherItemProto &>(getProto(pidx));
	}
}

bool DeathMatchServer::applyMpLevelUp(CustomSoldierDef &def, int &skill_points, int &perk_points,
									  int level, int kind, int skill, const string &perk) {
	SoldierRPG rpg = sheetFromDef(def, level);
	if(kind == 0) {
		// Skill raise (char screen +, 0x60fbc3): skillPointCost points, +1 (+2 tagged)
		if(skill < 0 || skill >= CustomSoldierDef::kNumSkills)
			return false;
		// fin23: 0x60a490 attribute 0xe refuses the point when the skill would pass 300
		// (a tagged skill stops at 299 or 300)
		int cur = rpg.skills[skill];
		bool tagged = isOneOf(skill, rpg.tag_skills);
		int gain = retail::skillGainPerPoint(tagged);
		if(cur + gain > retail::skill_cap)
			return false;
		int cost = retail::skillPointCost(cur);
		if(skill_points < cost)
			return false;
		skill_points -= cost;
		def.skills[skill] = cur + gain;
		return true;
	}
	if(kind != 1 || perk_points <= 0)
		return false;
	// Perk (0x60ec70 eligibility, as SinglePlayerMode::canChoosePerk / choosePerk)
	const auto &db = PerkDatabase::instance();
	const PerkDef *pdef = db.findPerk(perk);
	if(!pdef || pdef->disabled || perk == "Here and Now")
		return false;
	int special[7], base_special[7], racial_max[7];
	retailSpecial(rpg, special);
	retailBaseSpecial(rpg, base_special);
	const auto &race = retail::raceRules(rpg.race);
	for(int i = 0; i < 7; i++) {
		racial_max[i] = race.stat_max[i];
		if(pdef->special_req[i] == PerkDef::below_racial_max)
			special[i] = base_special[i];
	}
	if(!db.meetsRequirements(*pdef, level, special, racial_max, rpg.skills, rpg.race,
							 retailPerkRank(rpg, perk.c_str())))
		return false;
	perk_points--;
	int old_special[7];
	retailSpecial(rpg, old_special);
	rpg.perks.push_back(perk);
	int kd[retail::num_skills] = {};
	retailPerkSkillBonus(perk, kd);
	for(int k = 0; k < retail::num_skills; k++)
		if(kd[k])
			rpg.skills[k] += kd[k]; // ui24: 0x60f320 does not clamp
	static const char *gain_perks[7] = {"Gain Strength", "Gain Perception",	"Gain Endurance",
										"Gain Charisma", "Gain Intelligence", "Gain Agility",
										"Gain Luck"};
	int gain_idx = perk == "Death Sense" ? 1 : -1;
	for(int i = 0; i < 7; i++)
		if(perk == gain_perks[i])
			gain_idx = i;
	if(gain_idx >= 0) {
		// ui27: the perk raises the base; the current value follows (+ traits, clamped to
		// racial max + 2, 0x6088d0)
		int *stats[7] = {&rpg.str, &rpg.per, &rpg.end, &rpg.cha, &rpg.intel, &rpg.agi, &rpg.lck};
		def.base_special[gain_idx] += perk == "Death Sense" ? 2 : 1;
		int cur[7];
		soldierCurrentSpecial(def, cur);
		*stats[gain_idx] = cur[gain_idx];
		retailRebaseSkills(rpg, old_special);
	}
	if(perk == "Tag!") {
		int best = -1;
		if(skill >= 0 && skill < CustomSoldierDef::kNumSkills && !isOneOf(skill, rpg.tag_skills))
			best = skill;
		for(int k = 0; best == -1 && k < CustomSoldierDef::kNumSkills; k++)
			if(!isOneOf(k, rpg.tag_skills))
				best = k;
		if(best != -1) {
			rpg.skills[best] += retail::tag_bonus;
			rpg.tag_skills.push_back(best);
		}
	}
	defFromSheet(rpg, def);
	for(int &v : def.skills)
		v = clamp(v, CustomSoldierDef::kMinSkill, CustomSoldierDef::kMaxSkill);
	return true;
}

string DeathMatchServer::mpLevelUp(int client_id, EntityRef pc_ref, MemoryStream &sr) {
	// Retail char screen DONE in MP (0x467900, world+0x7c9): the stats delta (0x60c630) goes
	// to the server (0x634aa0); there is no MP gate on spending level-up points mid-game
	PCIndex idx = findPC(pc_ref);
	int count = clamp(decodeInt(sr), 0, 256);
	if(idx.client_id != client_id || m_lobby)
		return "";
	const CustomSoldierDef *cur = soldierDef(pc_ref);
	if(!cur)
		return "";
	MpXpState &st = mpXp(idx);
	CustomSoldierDef def = *cur;
	int skill_points = st.skill_points, perk_points = st.perk_points;
	bool changed = false;
	for(int n = 0; n < count && !sr.atEnd(); n++) {
		int kind = decodeInt(sr), skill = decodeInt(sr);
		string perk;
		sr >> perk;
		if(perk.size() > 64)
			perk.resize(64);
		changed |= applyMpLevelUp(def, skill_points, perk_points, st.level, kind, skill, perk);
	}
	if(changed) {
		st.game_def = std::move(def);
		st.has_game_def = true;
		st.skill_points = skill_points;
		st.perk_points = perk_points;
		if(mpLiveSheet(pc_ref))
			mpLiveSheetFor(pc_ref); // running chems on the new sheet (blk1)
		applySoldierDef(idx, true); // Gain Strength / Endurance: max HP
		if(Actor *actor = m_world.refEntity<Actor>(pc_ref))
			actor->replicate();
	}
	sendPcState(client_id);
	return "";
}

string DeathMatchServer::mpSteal(int client_id, EntityRef thief_ref, EntityRef victim_ref,
								 int inv_idx, int count, bool plant) {
	if(m_match_over || m_lobby)
		return "";
	if(auto ci = m_client_infos.find(client_id);
	   ci != m_client_infos.end() && (ci->second.is_spectator || ci->second.is_waiting))
		return "";
	PCIndex tidx = findPC(thief_ref);
	Actor *thief = m_world.refEntity<Actor>(thief_ref);
	Actor *victim = m_world.refEntity<Actor>(victim_ref);
	// 0x55998c: the thief alive (0x55999f climbing: after the AP, below); a living victim
	if(tidx.client_id != client_id || !thief || !victim || thief == victim || thief->isDead() ||
	   thief->isDying() || victim->isDead() || victim->isDying())
		return "";
	const SoldierRPG *trpg = thief->combatSheet();
	if(!trpg)
		return "";
	string name = combat_text::actorName(thief);
	if(const CustomSoldierDef *def = soldierDef(thief_ref))
		name = def->name;
	// 0x5747e0 -> vfunc 0x574: the command is refused out of reach
	if(distance(thief->boundingBox(), victim->boundingBox()) > 24.0f)
		return reasonLine("skillOutOfReach", "<thing> moved away", name,
						  combat_text::actorName(victim));
	auto &src = const_cast<ActorInventory &>((plant ? thief : victim)->inventory());
	auto &dst = const_cast<ActorInventory &>((plant ? victim : thief)->inventory());
	// The stack is gone (another player moved it after the window was filled): retail still
	// pays the AP and rolls (0x559920 has no stack check before the remove), and the failed
	// remove (0x55a4f4 -> 0x55a60b) gives the thief 15 XP (quirk)
	bool stale = inv_idx < 0 || !src.isValidId(inv_idx) || src[inv_idx].item.isDummy() ||
				 src[inv_idx].count <= 0;
	if(stale && inv_idx < 0)
		return "";
	// 0x5753c5: the "steal" AP, paid for every move
	if(!chargeMpSkillAP(client_id, *thief, int(SkillId::steal)))
		return "";
	// fin27: 0x559920 refuses a climbing thief (0x378) after the AP were paid
	if(thief->isClimbing())
		return "";
	Item item = stale ? Item() : src[inv_idx].item;
	count = stale ? 0 : clamp(count, 1, src[inv_idx].count);
	int difficulty = SinglePlayerMode::stealDifficulty(
		*thief, *trpg, thief->mpSneaking(), *victim, victim->combatSheet(),
		SinglePlayerMode::stealVictimOut(*victim, nullptr), item, stale ? 0 : src[inv_idx].count);
	// 0x559e18: only a unit of another player (+0x163) can catch the thief
	bool same_player = victim->clientId() == thief->clientId();
	int roll = (std::rand() & 0x7fff) % 100;
	if(!same_player && !retailStealSucceeds(trpg->skills[(int)SkillId::steal], difficulty, roll)) {
		m_steal_caught[client_id]++;
		// 0x559e90: a sneaking thief is revealed
		if(thief->mpSneaking()) {
			thief->setMpSneaking(false);
			thief->replicate();
			sendSystemMessage(client_id,
							  reasonLine("sneakRevealed", "<user> has been detected.", name));
		}
		// 0x559f1f: Bluff Master's charisma roll skips the caughtThief event
		bool bluffed = retailPerkRank(*trpg, "Bluff Master") > 0 &&
					   retailBluffMasterRoll(trpg->cha, std::rand() & 0x7fff);
		if(!bluffed)
			if(auto *brain = dynamic_cast<ActorBrain *>(victim->AI()))
				brain->raiseEvent(AIEvent::caught_thief, thief_ref);
		string line = reasonLine("stealCaught", "<user> was caught stealing.", name);
		if(victim->clientId() >= 0 && victim->clientId() != client_id)
			sendSystemMessage(victim->clientId(), line);
		sendPcState(client_id); // the caught counter closes the steal window
		return line;
	}
	if(stale) // retail bug S11: retail gave 15 XP here; fixed: no XP
		return "";
	// 0x55a442..0x55a5eb: move the stack; back to the source if the target cannot take it
	src.remove(inv_idx, count);
	if(dst.add(item, count) == -1) {
		src.add(item, count);
		return "Inventory full.";
	}
	if(!same_player) // retail bug S11: retail gave no XP for a successful steal; fixed
		addMpXP(thief_ref, retail_steal_xp);
	thief->replicate();
	victim->replicate();
	return "";
}

string DeathMatchServer::useMpHandItem(int client_id, EntityRef user_ref, int hand) {
	if(m_match_over || m_lobby || hand < 0 || hand >= ActorInventory::num_hands)
		return "";
	if(auto ci = m_client_infos.find(client_id);
	   ci != m_client_infos.end() && (ci->second.is_spectator || ci->second.is_waiting))
		return "";
	PCIndex idx = findPC(user_ref);
	Actor *actor = m_world.refEntity<Actor>(user_ref);
	if(idx.client_id != client_id || !actor || actor->isDead() || actor->isDying())
		return "";
	const SoldierRPG *rpg = actor->combatSheet();
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	if(inv.handEmpty(hand) || inv.handItem(hand).type() != ItemType::other)
		return "";
	Item item = inv.handItem(hand);
	// Retail use-item command 0x548c40: CanUseItem (vfunc 0x570) first (hand's arm, broken)
	if(auto why = actor->retailCanUse(item, hand); why != RetailUseReason::ok)
		return locale::get(retailUseReasonKey(why), retailUseReasonText(why));
	const auto &proto = static_cast<const OtherItemProto &>(item.proto());
	string name = combat_text::actorName(actor);
	if(const CustomSoldierDef *def = soldierDef(user_ref))
		name = def->name;

	if(proto.category == "detonator") {
		// Retail TrapTrigger: sets off the user's side's Trigger traps
		int count = 0;
		for(auto &trap : m_mp_traps) {
			const OtherItemProto *tp = trapProto(trap.proto_id);
			if(trap.owner_client != client_id || !tp || !tp->trap ||
			   tp->trap->kind != RetailTrapKind::trigger)
				continue;
			trap.timed = trap.armed = true;
			trap.arm_timer = 0.0f;
			count++;
		}
		return count ? "" : "No traps to set off.";
	}

	if(proto.trap && rpg) {
		// Set a trap (useHand -> Trap placement, the campaign's placeRetailTrap rules)
		const auto &td = *proto.trap;
		EntityRef target;
		if(td.kind == RetailTrapKind::item) {
			target = findMpTrapTarget(m_world, actor->boundingBox().center(), 12.0f);
			const Entity *tent = m_world.refEntity<Entity>(target);
			if(!tent || isTrapTargetOpen(tent))
				return locale::get("log_trapCannot", "Cannot trap that.");
		}
		// "Set Trap" ActionTypes cost
		if(!chargeMpAP(client_id, *actor, float(retailApCost(ApCostType::set_trap)), false))
			return "";
		inv.consumeHand(hand, 1);
		actor->replicate();
		auto cf = retailCritFailTraits(*rpg);
		auto set = retailSetTrap(rpg->skills[(int)SkillId::traps], td.difficulty,
								 retailPerkRank(*rpg, "Demolition Expert") > 0,
								 retailPerkRank(*rpg, "Crazy Bomber") > 0, rollD100(), rollD100(),
								 cf.doubled, cf.can_crit_fail);
		MpTrap trap;
		trap.pos = actor->pos();
		trap.proto_id = proto.id;
		trap.owner_client = client_id;
		trap.owner = user_ref;
		trap.skill_roll = set.skill_roll;
		trap.radius = max(1.0f, td.radius) * retail_tile_units;
		bool beacon = td.kind == RetailTrapKind::beacon;
		trap.timed = td.kind == RetailTrapKind::timer || beacon;
		if(const Entity *tent = m_world.refEntity<Entity>(target)) {
			trap.target = target;
			trap.pos = tent->boundingBox().center();
		}
		trap.arm_timer = trap.timed ? float(td.timer_ms > 0 ? td.timer_ms : 5000) * 0.001f : 1.5f;
		if(beacon)
			trap.arm_timer = 30.0f; // 0x5d2f75: beacon time = now + 30000 ms
		if(set.set_off && !beacon) {
			trap.timed = trap.armed = true;
			trap.arm_timer = 0.0f;
			m_mp_traps.push_back(trap);
			return reasonLine("trapCriticalFail",
							  "<user> fumbles carelessly and sets off the <thing>.", name,
							  proto.name);
		}
		m_mp_traps.push_back(trap);
		return reasonLine("trapSet", "<user> set the <thing>.", name, proto.name);
	}

	if(proto.id == "stimpak") {
		// stimPack.ent: 5..20 HP on the user, the use-item AP
		if(!chargeMpAP(client_id, *actor, float(ap_cost::useConsumable()), false))
			return "";
		int missing = max(0, actor->maxHitPoints() - actor->hitPoints());
		if(missing <= 0)
			return "";
		inv.consumeHand(hand, 1);
		actor->adjustHitPoints(min(missing, retailStimpakHeal(m_world.random())));
		actor->replicate();
		return "";
	}
	// Chems, drinks, food and books (blk1): the campaign's rules on the unit's live sheet
	return useMpConsumable(client_id, *actor, hand);
}

string DeathMatchServer::useMpBackpackItem(int client_id, EntityRef user_ref, int inv_idx,
										  const string &proto_id) {
	if(m_match_over || m_lobby || inv_idx < 0)
		return "";
	if(auto ci = m_client_infos.find(client_id);
	   ci != m_client_infos.end() && (ci->second.is_spectator || ci->second.is_waiting))
		return "";
	PCIndex idx = findPC(user_ref);
	Actor *actor = m_world.refEntity<Actor>(user_ref);
	if(idx.client_id != client_id || !actor || actor->isDead() || actor->isDying())
		return "";
	auto &inv = const_cast<ActorInventory &>(actor->inventory());
	if(inv_idx >= inv.size() || inv[inv_idx].item.type() != ItemType::other ||
	   inv[inv_idx].item.proto().id != proto_id)
		return "";
	Item item = inv[inv_idx].item;
	// Retail use-item command 0x548c40: CanUseItem (vfunc 0x570) on a carried item
	if(auto why = actor->retailCanUse(item, RetailUseParams::not_held); why != RetailUseReason::ok)
		return locale::get(retailUseReasonKey(why), retailUseReasonText(why));
	const auto &proto = static_cast<const OtherItemProto &>(item.proto());
	if(proto.id == "stimpak") {
		// As the hand use: stimPack.ent 5..20 HP on the user, the use-item AP
		if(!chargeMpAP(client_id, *actor, float(ap_cost::useConsumable()), false))
			return "";
		int missing = max(0, actor->maxHitPoints() - actor->hitPoints());
		if(missing <= 0)
			return "";
		inv.remove(inv_idx, 1);
		actor->adjustHitPoints(min(missing, retailStimpakHeal(m_world.random())));
		actor->replicate();
		return "";
	}
	// Chems, drinks, food and books (SP's useRetailItem from the backpack)
	return useMpConsumable(client_id, *actor, 0, inv_idx);
}

void DeathMatchServer::tickMpTraps(double time_diff) {
	// The campaign's placed-trap update (Trap::Think 0x5cdf80): pressure traps go off under
	// any unit (no side check), timers on expiry, item traps when another side opens the
	// trapped object, trigger traps by the detonator; beacons only vanish
	for(size_t i = 0; i < m_mp_traps.size();) {
		MpTrap &trap = m_mp_traps[i];
		if(!trap.armed) {
			trap.arm_timer -= float(time_diff);
			if(trap.arm_timer <= 0.0f) {
				trap.arm_timer = 0.0f;
				trap.armed = true;
			}
			if(!(trap.timed && trap.armed)) {
				i++;
				continue;
			}
		}
		const OtherItemProto *tp = trapProto(trap.proto_id);
		if(!tp || !tp->trap) {
			m_mp_traps.erase(m_mp_traps.begin() + i);
			continue;
		}
		const auto &td = *tp->trap;
		bool triggered = trap.timed;
		bool is_item = td.kind == RetailTrapKind::item, is_remote = td.kind == RetailTrapKind::trigger;
		if(!triggered && is_item) {
			const Entity *tent = m_world.refEntity<Entity>(trap.target);
			if(!tent) {
				i++;
				continue;
			}
			bool open = isTrapTargetOpen(tent);
			if(open && !trap.target_open) {
				const Actor *opener = nullptr;
				float best = 24.0f;
				for(int n = 0; n < m_world.entityCount(); n++) {
					const Actor *a = m_world.refEntity<Actor>(n);
					if(!a || a->isDead())
						continue;
					if(float d = distance(a->boundingBox(), tent->boundingBox()); d < best) {
						best = d;
						opener = a;
					}
				}
				triggered = opener && opener->clientId() != trap.owner_client;
			}
			trap.target_open = open;
		}
		for(int n = 0; n < m_world.entityCount() && !triggered && !is_item && !is_remote; n++) {
			const Actor *a = m_world.refEntity<Actor>(n);
			if(!a || a->isDead())
				continue;
			float d = min(distance(a->pos(), trap.pos), distance(a->boundingBox().center(), trap.pos));
			if(d <= 2.5f) {
				const SoldierRPG *arpg = a->combatSheet();
				if(arpg && retailPerkRank(*arpg, "Light Step") > 0 && m_world.random() < 0.5f)
					continue;
				triggered = true;
			}
		}
		if(!triggered) {
			i++;
			continue;
		}
		MpTrap fired = trap;
		m_mp_traps.erase(m_mp_traps.begin() + i);
		if(td.kind == RetailTrapKind::beacon || td.max_dmg <= 0)
			continue;
		for(int n = 0; n < m_world.entityCount(); n++) {
			Actor *other = m_world.refEntity<Actor>(n);
			if(!other || other->isDead())
				continue;
			float d = min(distance(other->pos(), fired.pos),
						  distance(other->boundingBox().center(), fired.pos));
			if(d > fired.radius)
				continue;
			float falloff = clamp(1.0f - d / (fired.radius * 1.25f), 0.35f, 1.0f);
			float3 dir = other->pos() - fired.pos;
			float len = length(dir);
			float3 force = len > 0.001f ? dir / len * 22.0f : float3(0.0f, 10.0f, 0.0f);
			float dmg = (float(td.min_dmg) + float(td.max_dmg - td.min_dmg) * m_world.random()) *
						td.dmg_mult * falloff;
			other->onImpact(td.damage_type, dmg, force, fired.owner, 0.0f, 1.0f - td.armour_mult);
			if(td.special != SpecialDamage::none)
				Impact::applySpecialDamage(other, td.special, dmg, force);
		}
	}
}

}
