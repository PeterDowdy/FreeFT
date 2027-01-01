// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/orders/attack.h"
#include "game/actor.h"
#include "game/combat_rules.h"
#include "game/combat_text.h"
#include "game/orders/move.h"
#include "game/orders/track.h"
#include "game/single_player_mode.h"
#include "game/turret.h"
#include "game/world.h"
#include "sys/locale.h"

namespace game {

AttackOrder::AttackOrder(Maybe<AttackMode> mode, EntityRef target)
	: m_mode(mode), m_target(target), m_target_pos(0, 0, 0), m_burst_mode(0),
	  m_is_kick_weapon(false), m_is_followup(false) {}

AttackOrder::AttackOrder(Maybe<AttackMode> mode, const float3 &target_pos)
	: m_mode(mode), m_target_pos(target_pos), m_burst_mode(0), m_is_kick_weapon(false),
	  m_is_followup(false) {}

AttackOrder::AttackOrder(MemoryStream &sr) : OrderImpl(sr) {
	u8 flags;
	sr >> flags >> m_mode;
	m_burst_mode = decodeInt(sr);
	m_is_kick_weapon = flags & 1;
	m_is_followup = flags & 2;
	m_kick_special = flags & 8;
	if(flags & 4)
		m_target.load(sr);
	else
		sr >> m_target_pos;
	if(flags & 32) {
		m_hand = decodeInt(sr);
		m_restore_hand = decodeInt(sr);
	}
	if(flags & 64)
		m_aim_zone = decodeInt(sr);
	if(flags & 128) {
		u8 cmd;
		sr >> cmd;
		m_player_command = cmd & 1;
		m_command_run = cmd & 2;
		m_command_ap = cmd & 4;
	}
	if(flags & 16) {
		// Rounds of a retail burst still in flight (combat10)
		int count = decodeInt(sr);
		m_retail_rounds.resize(clamp(count, 0, 500));
		for(auto &round : m_retail_rounds) {
			round.target.load(sr);
			sr >> round.damage_mod >> round.armor_bypass;
		}
	}
}

void AttackOrder::save(MemoryStream &sr) const {
	OrderImpl::save(sr);
	u8 flags = (m_is_kick_weapon ? 1 : 0) | (m_is_followup ? 2 : 0) | (m_target ? 4 : 0) |
			   (m_kick_special ? 8 : 0) | (m_retail_rounds.empty() ? 0 : 16) |
			   (m_hand >= 0 ? 32 : 0) | (m_aim_zone >= 0 ? 64 : 0) | (m_player_command ? 128 : 0);
	sr << flags << m_mode;
	encodeInt(sr, m_burst_mode);
	if(m_target)
		m_target.save(sr);
	else
		sr << m_target_pos;
	if(m_hand >= 0) {
		encodeInt(sr, m_hand);
		encodeInt(sr, m_restore_hand);
	}
	if(m_aim_zone >= 0)
		encodeInt(sr, m_aim_zone);
	if(m_player_command)
		sr << u8((m_player_command ? 1 : 0) | (m_command_run ? 2 : 0) | (m_command_ap ? 4 : 0));
	if(!m_retail_rounds.empty()) {
		encodeInt(sr, int(m_retail_rounds.size()));
		for(auto &round : m_retail_rounds) {
			round.target.save(sr);
			sr << round.damage_mod << round.armor_bypass;
		}
	}
}

// Retail attack 0x54dc40 -> 0x502200 (0x54eba0): when a squad unit attacks an AI unit whose team
// still likes the squad's (alignment > 0, 0x5e6ac0), that alignment drops by 5
void Actor::retailAttackAlignment(EntityRef target) {
	if(isClient() || !target || !refEntity<Actor>(target))
		return;
	if(auto *sp = SinglePlayerMode::activeInstance())
		sp->retailAlignmentEvent(ref(), target, retail_alignment_attack, true);
}

// fin28: the rest of 0x54dc40 for a squad unit: overwatch is disarmed by the attack (Twitch
// Gamer aside, SinglePlayerMode::onRetailAttack)
void Actor::retailAttackFired(const AttackOrder &order) {
	if(isClient())
		return;
	if(auto *sp = SinglePlayerMode::activeInstance())
		sp->onRetailAttack(ref(), commandAttackAPCost(order));
	else if(GameMode *mode = world() ? world()->gameMode() : nullptr)
		mode->onUnitAttackFired(ref()); // mp29: the MP server (overwatch disarm)
}

// AP of an attack command as the click charged it (SinglePlayerMode::weaponAPCost)
float Actor::commandAttackAPCost(const AttackOrder &order) const {
	auto *sp = SinglePlayerMode::activeInstance();
	if(!sp || !order.m_mode)
		return 0.0f;
	int aim = order.m_aim_zone >= 0 ? order.m_aim_zone : sp->aimZone(this);
	return float(sp->weaponAPCost(this, *order.m_mode, aim, order.m_kick_special));
}

// fin21: a refused attack command (0x545a80 -> 0x54a410 -> 0x624cf0): the combat.txt key of the
// check's lowest flag goes to the message window of the unit's player (0x5e6d60 -> world+0x2b9
// vfunc 0x48 = 0x4778b0, level 1: shown from Message Flow "Few" up; no sound, no floating text).
// AP charged by the click come back: retail never spent them.
void Actor::commandAttackRefused(AttackOrder &order, const char *key, const char *text) {
	auto *sp = SinglePlayerMode::activeInstance();
	if(!sp || isClient())
		return;
	if(!order.m_command_ap)
		sp->refundCommandAttackAP(ref(), commandAttackAPCost(order));
	order.m_command_ap = false;
	combat_text::post(locale::get(key, text), combat_text::MsgClass::status);
}

bool Actor::handleOrder(AttackOrder &order, EntityEvent event, const EntityEventParams &params) {
	const Entity *target = refEntity(order.m_target);
	if(order.m_restore_hand >= 0 && m_attack_hand_restore < 0)
		m_attack_hand_restore = order.m_restore_hand; // order loaded from a save

	if(event == EntityEvent::init_order) {
		m_last_attack_target = order.m_target;
		// Attack with the other hand (retail useHand1 / useHand2): that hand fires this attack;
		// onOrderStart() gives the active hand back when the next order starts
		if(order.m_hand >= 0 && order.m_hand < ActorInventory::num_hands &&
		   order.m_hand != m_inventory.activeHand()) {
			order.m_restore_hand = m_inventory.activeHand();
			m_attack_hand_restore = order.m_restore_hand;
			m_inventory.setActiveHand(order.m_hand);
		}
		Weapon weapon = m_inventory.weapon();
		// Retail "brokenItem": "That item is broken." (a broken weapon can't attack; kicks can)
		if(weapon.isBroken() && !order.m_kick_special && order.m_mode != AttackMode::kick)
			return failOrder();
		// Retail 0x54a980 -> 0x610d20 flag 0x04 ("CombatBadWeapon"): a non-weapon item in the
		// active hand is the attack's item (0x5581a0), and it is not a weapon
		{
			const Item &held = m_inventory.handItem(m_inventory.activeHand());
			if(!held.isDummy() && held.type() != ItemType::weapon)
				return failOrder();
		}
		if(!m_proto.canUseWeapon(weapon.classId(), m_stance)) {
			printf("Can't use weapon: %s\n", weapon.proto().id.c_str());
			return failOrder();
		}

		// 0x5581a0: the kick is the attack item of an empty Hand2 (no kick with a weapon or an
		// empty Hand1); its special (side / piercing kick) is the kick proto's second mode
		bool hand_kick = m_inventory.handIsKick(m_inventory.activeHand());
		Maybe<AttackMode> special;
		if(order.m_kick_special && hand_kick)
			special = weapon.proto().alternateMeleeMode();
		if(special) {
			order.m_is_kick_weapon = true;
			order.m_mode = special;
		} else {
			order.m_kick_special = false;
			auto mode = validateAttackMode(order.m_mode);
			if(!mode)
				return failOrder();
			// Cell-powered melee weapons need the mode's retail `Ammo Usage` (cattle prod
			// overload uses 10 charges, other modes 1).
			int needed = isMelee(*mode) ? max(1, weapon.proto().ammoUsage(*mode)) : 1;
			// MEASURED (FINDINGS R4.11): an empty cattle prod still swings and does 0 damage
			// (the HUD shows SWING over RELOAD); only ranged modes refuse without ammo.
			if(*mode != AttackMode::kick && !isMelee(*mode) && weapon.needAmmo() &&
			   m_inventory.ammo().count < needed) {
				replicateSound(weapon.soundId(WeaponSoundType::out_of_ammo), pos());
				return failOrder();
			}
			order.m_is_kick_weapon = hand_kick;
			order.m_mode = mode;
		}
		// Retail attack 0x54a980 -> CanUseItem (vfunc 0x570) on the active item: ST requirement,
		// broken item, the arm of its hand (Hand1: left, Hand2: right, punch: left), the legs
		// for a kick
		if(retailCanAttackWith(order.m_is_kick_weapon, order.m_mode) != RetailUseReason::ok)
			return failOrder();
	}
	DASSERT(order.m_mode);
	auto mode = *order.m_mode;

	Weapon weapon = order.m_is_kick_weapon && kickWeapon() ? Weapon(*kickWeapon()) : m_inventory.weapon();

	FBox target_box;
	if(target) {
		target_box = target->boundingBox();

		//TODO: this is a skill, should be randomized a bit
		if(const Actor *atarget = refEntity<Actor>(order.m_target)) {
			if(const ProjectileProto *proj = weapon.projectileProto(); proj && proj->speed > 0.0f) {
				for(int n = 0; n < 4; n++) {
					float dist = distance(boundingBox(), target_box);
					float tdist = weapon.estimateProjectileTime(dist);
					target_box = target->boundingBox() + atarget->estimateMove(tdist);
				}
			}
		}
		order.m_target_pos = target_box.center();
	} else
		target_box = FBox(order.m_target_pos, order.m_target_pos);

	if(event == EntityEvent::init_order) {
		float max_range = weapon.range(mode);
		float dist = distance(boundingBox(), target_box);
		lookAt(target_box.center());

		// Retail minimum range (BOS.exe 0x611470): "Target is too close."
		if(tooCloseFor(weapon, mode, target_box.center()))
			return failOrder();

		// Converted NPCs use the same full range here as their attack validator.
		float approach_range = m_ai && retailPlayer() >= 0 ? max_range + big_epsilon : max_range * 0.9f;
		if(dist > approach_range && order.m_target) {
			if(order.m_is_followup) {
				if(order.m_player_command)
					commandAttackRefused(order, "CombatFailBadRange", "Target out of range.");
				return failOrder();
			}

			order.m_is_followup = true;
			if(order.m_player_command) {
				// Retail 0x546760: only a melee-range weapon approaches; the move goes to where
				// the target stands now (no tracking), then the queued attack (0x54a610) runs
				if(!retailCommandApproaches(weapon.proto().retailModeRangeTiles(mode))) {
					commandAttackRefused(order, "CombatFailBadRange", "Target out of range.");
					return failOrder();
				}
				int3 dest;
				if(!world()->findClosestPos(dest, int3(pos()), encloseIntegral(target_box), ref()))
					return failOrder();
				// fin21: the attack pays its AP when it runs (0x54a980), after the move. fin23:
				// the move pays each step in TB / ITB as it is taken and stops when the AP run
				// out (0x55ba20, Actor::followPath)
				if(auto *sp = SinglePlayerMode::activeInstance(); sp && !isClient()) {
					if(!order.m_command_ap)
						sp->refundCommandAttackAP(ref(), commandAttackAPCost(order));
					order.m_command_ap = true;
				}
				// Retail bug C18: 0x546760 copied only the run bit into the approach move's
				// flags; bits 1-31 (bit 2: keep the weapon's AP reserve) were uninitialised stack
				// ([esp+0x47] at 0x546c09). Fixed as the flags are evidently meant to start: clear
				// (no AP reserve), as FreeFT always did.
				POrder move_order(new MoveOrder(dest, order.m_command_run));
				move_order->setFollowup(POrder(order.clone()));
				setInternalOrder(std::move(move_order));
				return false;
			}
			POrder track_order(new TrackOrder(order.m_target, max_range * 0.9f, true));
			track_order->setFollowup(POrder(order.clone()));
			setInternalOrder(std::move(track_order));
			return false;
		}

		int anim_id = m_proto.attackAnimId(order.m_is_kick_weapon ? AttackMode::kick : mode,
										   m_stance, weapon.classId());
		if(anim_id == -1)
			return failOrder();
		// fin21: the attack after an approach pays now; short of AP it is refused (0x610d20
		// flag 0x80, combat.txt CombatFailBadAP)
		if(order.m_command_ap) {
			auto *sp = SinglePlayerMode::activeInstance();
			if(sp && !isClient() && !sp->chargeCommandAttackAP(ref(), commandAttackAPCost(order))) {
				commandAttackRefused(order, "CombatFailBadAP", "Need more action points.");
				return failOrder();
			}
			order.m_command_ap = false;
		}

		playSequence(anim_id);
		m_action = Action::attack;
	}

	if(isRanged(mode)) {
		float inaccuracy = this->inaccuracy(weapon);
		// Single player uses retail's percentage roll per projectile (catalogue §3.3 row 67):
		// the roll decides hit/miss and the projectile is only aimed accordingly.
		// Shots at a position (no target entity) and multiplayer keep the physical spread.
		// The MP server rolls too when the shooter has a stored soldier sheet (§6.5).
		const bool use_roll = (SinglePlayerMode::activeInstance() || combatSheet()) &&
							  target != nullptr && target->typeId() == EntityId::actor;
		bool crit_fail = false; // retail critical failure: rolled once per attack (0x611730)
		auto fire_one = [&](float spread, float dmg_mod, bool allow_aimed) {
			if(use_roll) {
				float chance = retailHitChance(weapon, target, mode == AttackMode::burst);
				bool hit = !crit_fail && random() < chance;
				// 0x613a40: a hit is a hit on the target, a miss hits nobody else
				fireProjectile(target_box, weapon, 0.0f, dmg_mod, allow_aimed, !hit,
							   hit ? order.m_target : EntityRef());
			} else {
				fireProjectile(target_box, weapon, spread, dmg_mod, allow_aimed);
			}
		};
		auto fire_shot = [&](float spread) {
			if(use_roll)
				crit_fail = rollRetailCriticalFailure(refEntity<Actor>(order.m_target));
			bool allow_aimed = (mode != AttackMode::burst);
			int pellets = max(1, weapon.proto().pellets);
			if(pellets > 1) {
				float per_pellet_mod = (pellets == 5) ? 0.35f : (1.75f / float(pellets));
				for(int pellet = 0; pellet < pellets; pellet++)
					fire_one(max(spread * 2.2f, 0.04f), per_pellet_mod, allow_aimed);
			} else {
				fire_one(spread, 1.0f, allow_aimed);
			}
		};

		// Retail resolves a Burst, a shotgun Cone and a shot without a living target at once
		// (burst_rules.h); the projectiles then only show the decided outcome.
		const Actor *target_actor = refEntity<Actor>(order.m_target);
		const bool target_alive =
			target_actor && !target_actor->isDead() && !target_actor->isDying();
		const WeaponMode *wmode = weapon.proto().findMode(mode);
		const bool use_plan = !isClient() &&
							  (SinglePlayerMode::activeInstance() || combatSheet()) &&
							  mode != AttackMode::throwing && (!target || target_actor) &&
							  (mode == AttackMode::burst || !target_alive ||
							   (wmode && isOneOf(wmode->spread, SpreadType::cone,
												 SpreadType::radial, SpreadType::spray)));
		auto fire_planned = [&](float spread) {
			if(order.m_retail_rounds.empty())
				return;
			RetailRound round = order.m_retail_rounds.back();
			order.m_retail_rounds.pop_back();
			if(const Entity *hit = refEntity(round.target))
				fireProjectile(hit->boundingBox(), weapon, 0.0f, round.damage_mod, false, false,
							   round.target, true, round.armor_bypass);
			else
				fireProjectile(target_box, weapon, spread, 1.0f, false, true);
		};

		if(event == EntityEvent::fire) {
			retailAttackAlignment(order.m_target);
			retailAttackFired(order);
			if(mode != AttackMode::single && mode != AttackMode::burst &&
			   mode != AttackMode::throwing)
				return true;

			if(mode == AttackMode::burst) {
				order.m_burst_mode = 1;
				order.m_retail_rounds.clear();
				if(use_plan) {
					int rounds = weapon.proto().burst_ammo;
					if(weapon.needAmmo())
						rounds = min(rounds, m_inventory.ammo().count);
					order.m_retail_rounds = planRetailRounds(weapon, mode, target,
															 target_box.center(), max(1, rounds));
				}
			} else {
				if(weapon.needAmmo() && !m_inventory.useAmmo(1))
					return false;
				if(use_plan) {
					int rounds = wmode ? max(1, wmode->ammo_usage) : 1;
					order.m_retail_rounds =
						planRetailRounds(weapon, mode, target, target_box.center(), rounds);
					while(!order.m_retail_rounds.empty())
						fire_planned(inaccuracy);
				} else {
					fire_shot(inaccuracy);
				}
				// A thrown weapon leaves the hand; the hand refills from an identical
				// backpack stack (retail hand stacks, e.g. "x3 THRUST" spears)
				if(mode == AttackMode::throwing && !order.m_is_kick_weapon &&
				   m_inventory.handItem(m_inventory.activeHand()) == weapon)
					m_inventory.consumeHand(m_inventory.activeHand(), 1);
			}
		}
		if(event == EntityEvent::next_frame && order.m_burst_mode) {
			order.m_burst_mode++;
			float spread = inaccuracy * (1.0f + 0.1f * order.m_burst_mode);
			if(!weapon.needAmmo() || m_inventory.useAmmo(1)) {
				if(use_plan)
					fire_planned(spread);
				else
					fire_shot(spread);
			}
			if(order.m_burst_mode > weapon.proto().burst_ammo) {
				order.m_burst_mode = 0;
				// A shotgun cone can hit with more rounds than it fires (each unit rolls them all)
				while(use_plan && !order.m_retail_rounds.empty())
					fire_planned(spread);
			}
		}

	} else {
		if(event == EntityEvent::hit) {
			retailAttackAlignment(order.m_target);
			retailAttackFired(order);
			// Without the cells the swing lands but does no damage (FINDINGS R4.11)
			if(weapon.needAmmo() && !m_inventory.useAmmo(max(1, weapon.proto().ammoUsage(mode))))
				return true;
			makeImpact(order.m_target, weapon);
		}
	}

	if(event == EntityEvent::anim_finished) {
		order.finish();
	}
	if(event == EntityEvent::sound) {
		SoundId sound_id = weapon.soundId(mode == AttackMode::burst ? WeaponSoundType::fire_burst :
																	  WeaponSoundType::normal);
		replicateSound(sound_id, pos(), isRanged(mode) ? SoundType::shooting : SoundType::normal);
	}

	return true;
}

bool Turret::handleOrder(AttackOrder &order, EntityEvent event, const EntityEventParams &params) {
	if(event == EntityEvent::init_order) {
		if(!isOneOf(order.m_mode, AttackMode::single, AttackMode::burst))
			return failOrder();
	}

	const Entity *target = refEntity(order.m_target);
	const Weapon weapon(findProto("_turret_gun", ProtoId::weapon));
	DASSERT(order.m_mode);
	AttackMode mode = *order.m_mode;

	FBox target_box;
	if(target) {
		target_box = target->boundingBox();

		//TODO: this is a skill, should be randomized a bit
		if(const Actor *atarget = refEntity<Actor>(order.m_target)) {
			if(const ProjectileProto *proj = weapon.projectileProto(); proj && proj->speed > 0.0f) {
				for(int n = 0; n < 4; n++) {
					float dist = distance(boundingBox(), target_box);
					float tdist = weapon.estimateProjectileTime(dist);
					target_box = target->boundingBox() + atarget->estimateMove(tdist);
				}
			}
		}
		order.m_target_pos = target_box.center();
	} else
		target_box = FBox(order.m_target_pos, order.m_target_pos);

	if(event == EntityEvent::init_order) {
		float max_range = weapon.range(mode);
		float dist = distance(boundingBox(), target_box);
		lookAt(target_box.center());

		if(dist > max_range)
			return failOrder();

		if(!animate(mode == AttackMode::single ? TurretAction::attack_single :
												 TurretAction::attack_burst))
			return failOrder();
	}

	{
		float inaccuracy = this->inaccuracy(weapon);
		//TODO: using ammo

		if(event == EntityEvent::fire) {

			if(mode != AttackMode::single && mode != AttackMode::burst)
				return true;

			if(mode == AttackMode::burst) {
				order.m_burst_mode = 1;
			} else {
				//	if(weapon.needAmmo() && !m_inventory.useAmmo(1))
				//		return false;
				fireProjectile(target_box, weapon, inaccuracy);
			}
		}
		if(event == EntityEvent::next_frame && order.m_burst_mode) {
			order.m_burst_mode++;
			//	if(weapon.needAmmo() && m_inventory.useAmmo(1))
			fireProjectile(target_box, weapon, inaccuracy * (1.0f + 0.1f * order.m_burst_mode));
			if(order.m_burst_mode > weapon.proto().burst_ammo)
				order.m_burst_mode = 0;
		}
	}

	if(event == EntityEvent::anim_finished) {
		order.finish();
	}
	if(event == EntityEvent::sound) {
		SoundId sound_id =
			m_proto.sound_idx[mode == AttackMode::single ? TurretSoundId::attack_single :
														   TurretSoundId::attack_burst];
		replicateSound(sound_id, pos(), SoundType::shooting);
	}

	return true;
}

}
