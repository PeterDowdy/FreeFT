// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Multiplayer item effects on the DeathMatch server (blk1): chems, drinks, food and books used
// from a hand, their timed stages / withdrawal / overdose on the unit, and the Traps skill on
// traps that players set. Retail runs the same unit code in MP (useHand1/2 0x49efa0 -> use-item
// command 0x548c40 -> consumable 0x5c39a6 / book 0x5c08a2; disarm 0x5d0750, detection 0x5ce341);
// the server is authoritative and the owners get the result in kServerMsgPcState.

#include "game/actor.h"
#include "game/all_orders.h"
#include "game/character_rules.h"
#include "game/combat_rules.h"
#include "game/combat_text.h"
#include "game/death_match.h"
#include "game/item.h"
#include "game/retail_effects.h"
#include "game/retail_formulas.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "sys/locale.h"

namespace game {

namespace {
	string fillReason(const char *key, const char *fallback, const string &user,
					  const string &thing = {}) {
		string text = locale::get((string("log_") + key).c_str(), fallback);
		auto put = [&](const string &tag, const string &val) {
			for(size_t pos; (pos = text.find(tag)) != string::npos;)
				text.replace(pos, tag.size(), val);
		};
		put("<user>", user);
		put("<thing>", thing);
		return text;
	}

	int retailSkillIndex(Str name) {
		static const char *names[] = {"smallGuns", "bigGuns",	"energyWeapons", "unarmed",
									  "meleeWeapons", "throwing", "firstAid",	   "doctor",
									  "sneak",		"lockpick", "steal",		   "traps",
									  "science",	"repair",	"pilot",		   "barter",
									  "gambling",	"outdoorsman"};
		for(int n = 0; n < arraySize(names); n++)
			if(name == names[n])
				return n;
		return -1;
	}

	// The MP soldier sheet as a SoldierRPG (the fields Actor::combatSheet's cache fills)
	SoldierRPG baseSheet(const CustomSoldierDef &def, int level) {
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
		rpg.level = max(1, level);
		return rpg;
	}

	const OtherItemProto *otherProto(const string &id) {
		ProtoIndex pidx = findProto(id, ProtoId::other);
		if(!pidx.isValid())
			return nullptr;
		return &static_cast<const OtherItemProto &>(getProto(pidx));
	}

	bool isRobotUnit(const Actor &actor, const CustomSoldierDef *def) {
		auto has = [](string s) { return toLower(s).find("robot") != string::npos; };
		return has(actor.proto().id) || (def && (has(def->race) || has(def->actor_proto)));
	}

	int d100() { return std::rand() % 100 + 1; }
}

// RetailEffectHost of an MP unit: HP / max HP on the server's actor (replicated), messages to
// the owner's log, overdose knock-out and death as in SP
class MpEffectHost : public RetailEffectHost {
  public:
	MpEffectHost(DeathMatchServer &server, World &world, Actor *actor, int client_id,
				 string name)
		: m_server(server), m_world(world), m_actor(actor), m_client(client_id),
		  m_name(std::move(name)) {}

	void adjustHP(int delta) override {
		if(!m_actor || m_actor->isDead())
			return;
		if(delta > 0)
			delta = min(delta, max(0, m_actor->maxHitPoints() - m_actor->hitPoints()));
		if(delta != 0) {
			m_actor->adjustHitPoints(delta);
			m_actor->replicate();
		}
	}
	void message(const string &text) override {
		if(m_client >= 0)
			m_server.sendSystemMessage(m_client, (m_name.empty() ? string() : m_name + " ") + text);
	}
	float random() override { return m_world.random(); }
	void statsChanged() override { m_stats_changed = true; }
	int hitPoints() const override {
		return m_actor && !m_actor->isDead() ? m_actor->hitPoints() : 1000;
	}
	void knockDown() override {
		if(m_actor && !m_actor->isDead() && !m_actor->isDying())
			m_actor->setOrder(POrder(new GetHitOrder(float3(1.0f, 0.0f, 0.0f),
													 retail_overdose_knockout_seconds)),
							  true);
	}
	void kill() override {
		if(m_actor && !m_actor->isDead())
			m_actor->onImpact(DamageType::bludgeoning, 100000.0f, float3(0.0f, 0.0f, 0.0f),
							  EntityRef());
	}
	bool statsWereChanged() const { return m_stats_changed; }

  private:
	DeathMatchServer &m_server;
	World &m_world;
	Actor *m_actor;
	int m_client;
	string m_name;
	bool m_stats_changed = false;
};

const SoldierRPG *DeathMatchServer::mpLiveSheet(EntityRef ref) const {
	auto it = m_pc_state.find(ref);
	return it == m_pc_state.end() ? nullptr : it->second.live.get();
}

int DeathMatchServer::mpEffectMaxHPDelta(EntityRef ref) const {
	const SoldierRPG *live = mpLiveSheet(ref);
	const CustomSoldierDef *def = soldierDef(ref);
	if(!live || !def)
		return 0;
	SoldierRPG base = baseSheet(*def, live->level);
	return retailDerivedStats(*live).max_hp - retailDerivedStats(base).max_hp;
}

SoldierRPG *DeathMatchServer::mpLiveSheetFor(EntityRef ref) {
	const CustomSoldierDef *def = soldierDef(ref);
	Actor *actor = m_world.refEntity<Actor>(ref);
	if(!def || !actor)
		return nullptr;
	MpPcState &st = m_pc_state[ref];
	if(st.live && sameSoldierSheet(st.live_def, *def))
		return st.live.get();
	PCIndex idx = findPC(ref);
	int level = idx.client_id >= 0 ? mpXp(idx).level : 1;
	auto fresh = std::make_shared<SoldierRPG>(baseSheet(*def, level));
	if(st.live) {
		// The soldier sheet changed (level-up spending, a book): same effects on the new base
		fresh->timed_effects = st.live->timed_effects;
		fresh->poison = st.live->poison;
		MpEffectHost host(*this, m_world, actor, idx.client_id, def->name);
		reapplyTimedEffects(*fresh, host);
	}
	st.live = std::move(fresh);
	st.live_def = *def;
	return st.live.get();
}

void DeathMatchServer::mpStatsChanged(Actor &actor) {
	// Max HP follows the live sheet (EN / ST / maxHitPoints of the running stages); the
	// current HP stays (as SP's SoldierEffectHost::statsChanged)
	const CustomSoldierDef *def = soldierDef(actor.ref());
	if(!def)
		return;
	const MpXpState *xs = mpXpState(actor.ref());
	actor.setMaxHitPoints(soldierMaxHitPoints(*def) + (xs ? xs->level_hp : 0) +
						  mpEffectMaxHPDelta(actor.ref()));
	actor.replicate();
}

string DeathMatchServer::useMpConsumable(int client_id, Actor &actor, int hand, int inv_idx) {
	auto &inv = const_cast<ActorInventory &>(actor.inventory());
	bool from_pack = inv_idx >= 0;
	if(from_pack ? inv_idx >= inv.size() || inv[inv_idx].item.type() != ItemType::other :
				   inv.handEmpty(hand) || inv.handItem(hand).type() != ItemType::other)
		return "";
	const Item used = from_pack ? inv[inv_idx].item : inv.handItem(hand);
	const auto &proto = static_cast<const OtherItemProto &>(used.proto());
	bool is_book = !proto.book_skill.empty();
	bool is_consumable = proto.isRetailConsumable() && isOneOf(proto.category, "drug", "drink", "food");
	if(!is_book && !is_consumable)
		return format("Cannot use % right now.", proto.name);
	const CustomSoldierDef *def = soldierDef(actor.ref());
	string name = def ? def->name : combat_text::actorName(&actor);
	if(is_consumable && isRobotUnit(actor, def))
		return "Robots are immune to biological chems!";
	int skill = is_book ? retailSkillIndex(proto.book_skill) : -1;
	if(is_book && (skill < 0 || skill >= CustomSoldierDef::kNumSkills))
		return format("Cannot use % right now.", proto.name);
	SoldierRPG *live = mpLiveSheetFor(actor.ref());
	if(!live)
		return "";
	// The use-item ActionTypes cost (as SP's chems and books)
	if(!chargeMpAP(client_id, actor, float(ap_cost::useConsumable()), false))
		return "";
	if(from_pack)
		inv.remove(inv_idx, 1);
	else
		inv.consumeHand(hand, 1);
	actor.replicate();
	PCIndex idx = findPC(actor.ref());

	if(is_book) {
		// 0x5c08a2: min(15, (100 - bought) / 3), x1.5 with Comprehension, on the bought points;
		// the book is used up at +0 too. The points go into this game's sheet (as level-up
		// spending: no carry-over)
		int gain = retailBookGain(retailBoughtSkillPoints(*live, skill),
								  retailPerkRank(*live, "Comprehension") > 0);
		MpXpState &xs = mpXp(idx);
		if(!xs.has_game_def) {
			xs.game_def = *def;
			xs.has_game_def = true;
		}
		// ui24: no 300 cap on a book (0x5c06c0); the stored sheet keeps its 0..300 bound
		xs.game_def.skills[skill] = min(CustomSoldierDef::kMaxSkill, xs.game_def.skills[skill] + gain);
		mpLiveSheetFor(actor.ref()); // rebuilt on the new sheet, effects kept
		sendPcState(client_id);
		return format("Read %: +% %!", proto.name, gain, SoldierRPG::skillName(skill));
	}

	// Chem Reliant / Chem Resistant / Flower Child addiction multipliers (as SP)
	float add_mult = 1.0f;
	if(retailHasTrait(*live, "Chem Reliant"))
		add_mult *= 2.0f;
	if(retailHasTrait(*live, "Chem Resistant"))
		add_mult *= 0.35f;
	if(retailPerkRank(*live, "Flower Child") > 0)
		add_mult *= 0.50f;
	int rads_before = live->radiation = actor.npcRadiation();
	MpEffectHost host(*this, m_world, &actor, client_id, name);
	int healed = useRetailConsumable(*live, proto, host, add_mult);
	if(live->radiation != rads_before)
		actor.addNpcRadiation(live->radiation - rads_before); // RadAway / Rad-X
	if(host.statsWereChanged())
		mpStatsChanged(actor);
	sendPcState(client_id);
	return "Used " + proto.name + (healed > 0 ? format(" (+% HP)", healed) : string());
}

void DeathMatchServer::tickMpEffects() {
	// The stages run on the world clock's game time (3 game s per world second in real time,
	// 21 game s per TB round: RetailMpClock), as in SP missions
	i64 now = m_clock.clock_ms;
	if(m_effects_clock < 0 || now < m_effects_clock) {
		m_effects_clock = now;
		return;
	}
	double game_seconds = double(now - m_effects_clock) * 0.001;
	if(game_seconds <= 0.0)
		return;
	m_effects_clock = now;
	advanceMpEffects(game_seconds);
}

void DeathMatchServer::advanceMpEffects(double game_seconds) {
	for(auto it = m_pc_state.begin(); it != m_pc_state.end(); ++it) {
		if(!it->second.live)
			continue;
		Actor *actor = m_world.refEntity<Actor>(it->first);
		if(!actor || actor->isDead()) {
			// The unit is gone: its effects go with it (a respawn is a new unit)
			it->second.live.reset();
			continue;
		}
		SoldierRPG *live = mpLiveSheetFor(it->first);
		if(!live)
			continue;
		PCIndex idx = findPC(it->first);
		const CustomSoldierDef *def = soldierDef(it->first);
		MpEffectHost host(*this, m_world, actor, idx.client_id, def ? def->name : string());
		string before = serializeTimedEffects(live->timed_effects);
		int rads_before = live->radiation = actor->npcRadiation();
		advanceTimedEffects(*live, game_seconds, host);
		if(live->radiation != rads_before)
			actor->addNpcRadiation(live->radiation - rads_before);
		bool changed = before != serializeTimedEffects(live->timed_effects);
		if(host.statsWereChanged())
			mpStatsChanged(*actor);
		if(live->timed_effects.empty() && live->poison == 0) {
			it->second.live.reset(); // back to the plain sheet
			mpStatsChanged(*actor);
			changed = true;
		}
		if(changed && idx.client_id >= 0)
			sendPcState(idx.client_id);
	}
}

bool DeathMatchServer::mpTrapKnown(int trap_index, int client_id) const {
	if(trap_index < 0 || trap_index >= (int)m_mp_traps.size())
		return false;
	const MpTrap &trap = m_mp_traps[trap_index];
	if(trap.owner_client == client_id || trap.detected_by.count(client_id))
		return true;
	return isTeamMode() && trap.owner_client >= 0 && client_id >= 0 &&
		   clientTeamFaction(trap.owner_client) == clientTeamFaction(client_id);
}

void DeathMatchServer::detectMpTraps() {
	// 0x5ce341..0x5ce3e9: a unit near a hidden trap finds it when its range
	// PE + min(0, Traps - Difficulty - Skill Roll) / 5 (tiles) reaches it; no random roll
	for(int t = 0; t < (int)m_mp_traps.size(); t++) {
		MpTrap &trap = m_mp_traps[t];
		const OtherItemProto *tp = otherProto(trap.proto_id);
		if(!tp || !tp->trap)
			continue;
		for(int n = 0; n < m_world.entityCount(); n++) {
			const Actor *a = m_world.refEntity<Actor>(n);
			if(!a || a->isDead() || a->clientId() < 0 || mpTrapKnown(t, a->clientId()))
				continue;
			const SoldierRPG *rpg = a->combatSheet();
			if(!rpg)
				continue;
			int range = retailTrapDetectRange(rpg->per, rpg->skills[(int)SkillId::traps],
											  tp->trap->difficulty, trap.skill_roll);
			float d = distance(a->boundingBox().center(), trap.pos) / retail_tile_units;
			if(float(range * range) < d * d)
				continue;
			trap.detected_by.insert(a->clientId());
			const CustomSoldierDef *def = soldierDef(a->ref());
			sendSystemMessage(a->clientId(),
							  fillReason("trapFound", "<user> discovered an active <thing>.",
										 def ? def->name : combat_text::actorName(a), tp->name));
		}
	}
}

string DeathMatchServer::disarmMpTrap(int client_id, Actor &user, const SoldierRPG &rpg,
									  bool &found) {
	found = false;
	int best = -1;
	float best_dist = 24.0f; // Skilldex reach
	for(int t = 0; t < (int)m_mp_traps.size(); t++) {
		if(!mpTrapKnown(t, client_id))
			continue;
		float d = distance(user.boundingBox(), FBox(m_mp_traps[t].pos, m_mp_traps[t].pos));
		if(d <= best_dist) {
			best_dist = d;
			best = t;
		}
	}
	if(best == -1)
		return "";
	found = true;
	if(!chargeMpSkillAP(client_id, user, int(SkillId::traps)))
		return "";
	MpTrap &trap = m_mp_traps[best];
	const OtherItemProto *tp = otherProto(trap.proto_id);
	string thing = tp ? tp->name : string("trap");
	const CustomSoldierDef *def = soldierDef(user.ref());
	string name = def ? def->name : combat_text::actorName(&user);
	// 0x5d0750: the Skill Roll is not added for the setter's side (0x5e6ac0: alignment > 0,
	// the same player or an allied team); the trap's owner handle (+0x146) is never boggled
	bool friendly = trap.owner_client == client_id ||
					(isTeamMode() && trap.owner_client >= 0 &&
					 clientTeamFaction(trap.owner_client) == clientTeamFaction(client_id));
	RetailDisarmParams params;
	params.traps_skill = rpg.skills[(int)SkillId::traps];
	params.difficulty = tp && tp->trap ? tp->trap->difficulty : 25;
	params.skill_roll = trap.skill_roll;
	params.own_side = params.same_team = friendly;
	params.owner = trap.owner == user.ref();
	params.demolition_expert = retailPerkRank(rpg, "Demolition Expert") > 0;
	params.crazy_bomber = retailPerkRank(rpg, "Crazy Bomber") > 0;
	auto cf = retailCritFailTraits(rpg);
	params.jinxed = cf.doubled;
	params.can_crit_fail = cf.can_crit_fail;
	int diff = 0;
	auto outcome = retailDisarmTrap(params, d100(), d100(), &diff);
	switch(outcome) {
	case RetailDisarmOutcome::boggled:
		return fillReason("trapFailWarning", "<user> is boggled by the complexity of the <thing>.",
						  name, thing);
	case RetailDisarmOutcome::failed:
		return fillReason("trapFailDisarm", "<user> failed to disarm the <thing>.", name, thing);
	case RetailDisarmOutcome::set_off:
		trap.timed = trap.armed = true;
		trap.arm_timer = 0.0f;
		return fillReason("trapCriticalFail", "<user> fumbles carelessly and sets off the <thing>.",
						  name, thing);
	default:
		break;
	}
	// Disarmed: the trap item goes to the user (the campaign's placed traps, items3)
	if(tp) {
		Item item(findProto(tp->id, ProtoId::other));
		auto &inv = const_cast<ActorInventory &>(user.inventory());
		if(inv.add(item, 1) == -1)
			m_world.addNewEntity<ItemEntity>(user.pos(), item, 1);
		user.replicate();
	}
	// Retail bug S10: disarm XP needed an xpflag no trap has (ai7); fixed: XP as the rule says
	if(int xp = retailDisarmXP(true, diff, params.difficulty, /*xp_given*/ false); xp > 0)
		addMpXP(user.ref(), xp);
	m_mp_traps.erase(m_mp_traps.begin() + best);
	return fillReason("trapDisarm", "<user> disarmed the <thing>.", name, thing);
}

}
