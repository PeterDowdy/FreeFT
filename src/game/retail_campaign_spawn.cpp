// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Proto-dependent parts of the retail campaign tables (kept apart so the converter can use
// the pure tables without pulling in the actor/proto code).

#include "game/retail_campaign.h"

#include "game/actor.h"
#include "game/retail_entities.h"
#include <cctype>

namespace game::retail {

namespace {

string lowerStr(Str s) {
	string out(s.data(), s.size());
	for(char &c : out)
		c = (char)std::tolower((unsigned char)c);
	return out;
}

} // namespace

ActorSpriteMatch actorProtoForSprite(Str sprite) {
	ActorSpriteMatch out;
	string lo = lowerStr(sprite);
	if(lo.empty())
		return out;
	for(int i = 0, n = countProtos(ProtoId::actor); i < n; i++) {
		const auto &proto = static_cast<const EntityProto &>(getProto(i, ProtoId::actor));
		if(lowerStr(proto.sprite_name) == lo) {
			out.actor = ProtoIndex(i, ProtoId::actor);
			return out;
		}
	}
	for(int i = 0, n = countProtos(ProtoId::actor_armour); i < n; i++) {
		const auto &proto = static_cast<const ActorArmourProto &>(getProto(i, ProtoId::actor_armour));
		if(lowerStr(proto.sprite_name) == lo && proto.actor.isValid()) {
			out.actor = proto.actor.index();
			if(proto.armour.isValid())
				out.armour = proto.armour.index();
			return out;
		}
	}
	// The converter's retail sprite table (cockroaches BDC/SDC/MDC, MutantLizard -> komodo, ...)
	if(auto mapping = mapActorSprite(lo)) {
		if(ProtoIndex actor = findProto(mapping->proto_id, ProtoId::actor); actor.isValid()) {
			out.actor = actor;
			if(mapping->default_armour)
				if(ProtoIndex armour = findProto(mapping->default_armour, ProtoId::armour);
				   armour.isValid())
					out.armour = armour;
			return out;
		}
	}
	string stem = lo.substr(lo.find('/') == string::npos ? 0 : lo.find('/') + 1);
	bool female = stem.find("female") != string::npos;
	static const struct {
		const char *prefix;
		const char *proto;
	} families[] = {
		{"raidermalehuge", "raider_huge"}, {"raidermalelarge", "raider_huge"},
		{"raidermale", "raider_male"},	   {"raiderfemale", "raider_female"},
		{"reavermale", "reaver_male"},	   {"reaverfemale", "reaver_female"},
		{"ghoul", "ghoul"},				   {"mutantdog", "dog"},
		{"mutant", "mutant"},			   {"deathclawbaby", "deathclaw_baby"},
		{"deathclaw", "deathclaw"},		   {"twoheadedbrahmin", "brahmin"},
		{"giantrat", "rat"},			   {"wasp", "wasp"},
		{"wolf", "wolf"},				   {"radscorpion", "rad_scorpion"},
		{"scurry", "robot_scurry"},		   {"security", "robot_security"},
		{"smallhover", "robot_hover"},	   {"humanoid", "robot"},
		{"pacification", "robot_pacification"}, {"behemoth", "robot_behemoth"},
		{"citizen", nullptr},			   {"tribal", nullptr},
		{"leather", nullptr},
	};
	for(auto &fam : families) {
		if(!stem.starts_with(fam.prefix))
			continue;
		const char *id = fam.proto ? fam.proto : (female ? "female" : "male");
		if(id[0])
			out.actor = findProto(id, ProtoId::actor);
		return out;
	}
	return out;
}

bool forceSpawnable(const Force &force) {
	for(int m = 0; m < force.member_count; m++) {
		const ForceMember &fm = g_force_members[force.first_member + m];
		if(fm.kind == ForceKind::actor && !actorProtoForSprite(fm.sprite).actor.isValid())
			return false;
	}
	return true;
}

const Force *pickForce(const std::map<string, int> &overrides, int rand_value,
					   bool spawnable_only) {
	vector<const Force *> pool;
	for(int i = 0; i < g_force_count; i++)
		if(forceEnabled(g_forces[i], overrides) && (!spawnable_only || forceSpawnable(g_forces[i])))
			pool.push_back(&g_forces[i]);
	if(pool.empty())
		return nullptr;
	return pool[(unsigned)rand_value % pool.size()];
}

} // namespace game::retail
