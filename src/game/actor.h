// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/inventory.h"
#include "game/path.h"
#include "game/thinking_entity.h"
#include "game/crit_table.h"
#include "game/burst_rules.h"
#include "game/sprite_colors.h"
#include "game/retail_formulas.h"

namespace game {
struct SoldierRPG;
}

namespace game {

// Three types of actions:
// normal which have different animations for different weapon types
// simple which have same animations for different weapon types
// special handled separately by different functions
namespace Action {
	enum Type : char {
		_normal, // Normal anims: (stance x weapon)
		idle = _normal,
		walk,
		breathe,

		_simple, // Simple anims: (stance)
		fall_back = _simple,
		fallen_back,
		fall_forward,
		fallen_forward,
		getup_back,
		getup_forward,
		recoil,
		dodge1,
		dodge2,
		fidget,
		magic,
		magic_low,
		run,
		stance_up,
		stance_down,
		pickup,

		_special, // Special anims:
		attack = _special,
		climb,
		climb_up,
		climb_down,
		death,

		count
	};

	bool isNormal(int);
	bool isSimple(int);
	bool isSpecial(int);
	bool isValid(int);
}

struct ActorProto;

struct ActorArmourProto : public ProtoImpl<ActorArmourProto, EntityProto, ProtoId::actor_armour> {
	ActorArmourProto(const TupleParser &, bool is_actor = false);

	void link();

	int climbAnimId(Action::Type) const;
	int attackAnimId(AttackMode, Stance, WeaponClass) const;
	int deathAnimId(DeathId) const;
	int simpleAnimId(Action::Type, Stance) const;
	int animId(Action::Type, Stance, WeaponClass) const;

	bool canChangeStance() const;
	bool canEquipWeapon(WeaponClass) const;
	bool canUseWeapon(WeaponClass, Stance) const;

	ProtoRef<ArmourProto> armour;
	ProtoRef<ActorProto> actor;

	EnumMap<Stance, EnumMap<SurfaceId, SoundId>> step_sounds;
	SoundId fall_sound;

  private:
	void initAnims();

	u8 m_climb_idx[3];
	EnumMap<DeathId, u8> m_death_idx;
	EnumMap<Stance, u8> m_simple_idx[Action::_special - Action::_simple];
	EnumMap<Stance, EnumMap<WeaponClass, u8>> m_normal_idx[Action::_simple - Action::_normal];
	EnumMap<WeaponClass, EnumMap<AttackMode, EnumMap<Stance, u8>>> m_attack_idx;
	EnumMap<WeaponClass, bool> m_can_equip_weapon;
	EnumMap<WeaponClass, EnumMap<Stance, bool>> m_can_use_weapon;
	bool m_can_change_stance;
	bool m_is_actor;
};

struct ActorProto : public ProtoImpl<ActorProto, ActorArmourProto, ProtoId::actor> {
	ActorProto(const TupleParser &);

	void link();

	ProtoRef<WeaponProto> punch_weapon;
	ProtoRef<WeaponProto> kick_weapon;
	string ai_nature; // retail BaseAI Nature name (aitable.txt), empty = Default
	string sound_prefix;
	bool is_heavy;
	bool is_alive;

	// prone, crouch, walk, run
	float speeds[count<Stance> + 1];

	float hit_points;

	struct Sounds {
		EnumMap<DeathId, SoundId> death;
		SoundId hit;
		SoundId get_up;
	};

	// Different sound variations; At least one is always present
	vector<Sounds> sounds;
	EnumMap<DeathId, SoundId> human_death_sounds;
	SoundId run_sound, walk_sound;
};

// Options of Actor::retailAttackFlags (retail attack check 0x610d20)
struct RetailAttackCheck {
	Maybe<float> ap;		  // the unit's AP (0x5a0); none: no AP check (flag 0x80 never set)
	bool skip_ready = true;	  // 0x610d20 param_7 (1 in the 0x6115f0 / hit-chance path)
	bool line_of_fire = true; // trace for flag 0x01
};

class Actor : public EntityImpl<Actor, ActorArmourProto, EntityId::actor, ThinkingEntity> {
  public:
	Actor(MemoryStream &);
	Actor(CXmlNode);
	Actor(const Proto &proto, Stance stance = Stance::stand);
	Actor(const Actor &rhs, const Proto &new_proto);
	Actor(const Proto &proto, ActorInventory &inventory);

	FlagsType flags() const override;
	const FBox boundingBox() const override;

	using ThinkingEntity::setOrder;
	bool setOrder(POrder &&, bool force = false) override;
	// fin26: an order the unit gives itself (an approach move before its attack / use, the CTB
	// persistent attack): not a player command, so no queue emptying and no reaction delay
	bool setInternalOrder(POrder &&);
	// fin26: seconds left of the retail command reaction delay (+0x104b), 0 when none is pending
	float commandDelay() const { return m_command_delay; }
	bool holdsFollowingOrders() const override;
	void onImpact(DamageType, float damage, const float3 &force, EntityRef source) override;
	void onImpact(DamageType, float damage, const float3 &force, EntityRef source, float dr_mod,
				  float armor_bypass = 0.0f);
	// While one is alive, onImpact treats a same-faction hit as deliberate (no friendly-fire
	// scale): vehicle rams hit squadmates for the full roll (retail FINDINGS R6.5).
	struct DeliberateHitScope {
		DeliberateHitScope() { s_depth++; }
		~DeliberateHitScope() { s_depth--; }
		static int s_depth;
	};
	// A vehicle ram's damage (retailRamDamage) on this unit: a deliberate hit (full damage to
	// squadmates), Normal damage through the unit's armour. Retail bug C13: retail read DT / DR
	// under an empty damage-type name, so armour and Toughness never applied; fixed.
	void onRetailRam(int damage, const float3 &force, EntityRef driver);

	XmlNode save(XmlNode) const override;
	void save(MemoryStream &) const override;

	SurfaceId surfaceUnder() const;
	WeaponClass equippedWeaponClass() const;

	Stance stance() const { return m_stance; }
	Action::Type action() const { return m_action; }
	// fin25: retail vfunc 0x378 = 0x541cf0: the unit's animation is Climbup, Climbdown or Climb
	// (on a ladder: climbing or hanging there)
	bool isClimbing() const {
		return m_action == Action::climb || m_action == Action::climb_up ||
			   m_action == Action::climb_down;
	}

	const ActorInventory &inventory() const { return m_inventory; }
	void giveItem(const Item &item, int count = 1) { m_inventory.add(item, count); }
	void clearInventory() { m_inventory = ActorInventory(); }
	void adjustHitPoints(int delta) { m_hit_points += delta; }
	bool useStimpakFromInventory();
	// Retail 0x56e0e0 (actor vfunc 0x304): uses the item (backpack or hands) with the best
	// healing value (Consumable vfunc 0x32c = 0x5c5210) on `patient`: any consumable whose
	// instant effect is hitPoints (stimpak, healing powder, trauma kit, ultra stimpak, food).
	// Retail bug I3 (fixed): retail scored items without an instant hitPoints roll 0, so the
	// super stimpak (timed stages only) was never used; FreeFT scores and heals it by its first
	// stage's hitPoints (+75). NPCs have no stat sheet, so its later -3 / -6 stages do not run.
	bool useStimpakOn(Actor &patient);
	void applyLegCripple(float duration) { m_leg_cripple_timer = max(m_leg_cripple_timer, duration); }

	// Character sheet used by the retail combat rules: the PC's SoldierRPG in single player,
	// the soldier sheet the MP server stores for the owning client (DeathMatchServer::
	// soldierDef, converted), else nullptr (NPCs).
	const SoldierRPG *combatSheet() const;
	// Weapon skill % of a sheet for a retail mode skill name (smallGuns, ...); empty: by class.
	static int sheetWeaponSkill(const SoldierRPG &, const Weapon &, const string &mode_skill);
	// Retail damage terms of a sheet without the SP-only modifiers (MP): Bonus Damage % and
	// flat Melee Damage for HtH weapons (character_rules.h).
	static float sheetDamageMultiplier(const SoldierRPG &, const Weapon &);

	// Retail injuries (catalogue rows 141-148, 182-186): crit location injuries persist until
	// healed. PCs keep them in their SoldierRPG (saved), other actors on the actor.
	enum InjuryBits {
		injury_winded = 1,
		injury_concussed = 2,
		injury_blinded = 4,
		injury_right_arm = 8,
		injury_left_arm = 16,
		injury_right_leg = 32,
		injury_left_leg = 64,
		// Slot 6 is a second Winded slot (read by the same vfunc 0x440 as slot 1)
		injury_winded2 = 128,
		injury_winded_any = injury_winded | injury_winded2,
		injury_arms = injury_right_arm | injury_left_arm,
		injury_legs = injury_right_leg | injury_left_leg,
	};
	int injuries() const;
	void addInjuries(int bits);
	void clearInjuries();
	// Clears only the given injury bits (keeps the PC's crippled_arm / crippled_leg in step)
	void healInjuries(int bits);
	// Retail natural heal of injuries (Actor 0x57c770, at 0x57c81e..0x57ca53). Injury slots are
	// bytes actor+0xfb2+i: 1 and 6 Winded (both read by vfunc 0x440), 2 Concussed (0x448),
	// 3 Blind (0x43c), 4 right arm (0x434), 5 left arm (0x438), 7 left leg (0x430), 8 right
	// leg (0x42c). With t = elapsed / period (> 0.5): slots 1, 2 and 6 are always cleared. Then,
	// if the unit has Cancerous Growth (perk 88, stats+0x2ad), or healRate * t > 1000, or
	// u < IN * 0.01 (u = rand15 / 32768), the lowest injured slots are healed: one without
	// Cancerous Growth, else trunc(t + 0.5) (retail bug S5: retail healed while t > 0 with
	// t -= 1, so t just above 1 healed two; fixed: one per heal step). Returns the remaining bits.
	static int naturalHealInjuries(int bits, double t, bool cancerous_growth, int heal_rate,
								   int intelligence, float u);
	// Bit of injury slot 1..8 (actor+0xfb2+slot, order above); 0 for any other slot
	static int injurySlotBit(int slot);
	// Lowest injured slot 1..8 of `bits` (the Doctor slot loop 0x57aad2), 0 if none
	static int firstInjurySlot(int bits);
	void naturalHealInjuries(int intelligence, int heal_rate, bool cancerous_growth, double t);
	// "If both legs have been crippled, you cannot walk" (stat.txt desc_cripRLeg): Immobile
	bool isImmobile() const { return (injuries() & injury_legs) == injury_legs; }
	// "If both arms have been crippled, you cannot attack with weapons" (stat.txt desc_cripRArm)
	bool canUseArms() const { return (injuries() & injury_arms) != injury_arms; }
	// Winded: "cannot run" (stat.txt desc_winded)
	bool isWinded() const { return injuries() & injury_winded_any; }
	// Rabid (actor+0xd86, trait 22): the status getters 0x551a20..0x551b88 (legs, arms, blind,
	// winded, concussed) report nothing unless called with the raw flag, so a Rabid unit
	// fights and moves as if uninjured; healing still sees the injuries (injuries()).
	bool isRabid() const;
	int effectiveInjuries() const { return isRabid() ? 0 : injuries(); }
	// Retail Stunned status (special damage `stun`): "effects Perception and Agility"
	bool isStunned() const { return m_stun_timer > 0.0f; }
	// 0: not moving, 1: walking, 2: running (current move order)
	int movePace() const;
	void applyStun(float seconds);
	// Hit chance modifier from the shooter's / target's status (catalogue rows 82-83).
	int statusHitModifier(bool as_target) const;
	// Retail CanUseItem (vfunc 0x570, retailCanUseItem): `slot` is a RetailUseParams slot (a hand
	// index, punch, kick or not_held); `mode` picks the mode skill for Bracing (default: Mode[0]).
	// NPCs: ST from the converted retail stats, no perks; units without stats skip the ST check.
	RetailUseReason retailCanUse(const Item &item, int slot, Maybe<AttackMode> mode = none) const;
	// The check for an attack with the active hand item (natural weapons: punch) or a kick
	RetailUseReason retailCanAttackWith(bool kick, Maybe<AttackMode> mode = none) const;
	// Retail attack check 0x610d20 (RetailAttackFlag, combat_rules.h) for the item in `hand`
	// (-1: the active hand; empty Hand1: the natural punch, empty Hand2: the kick) against
	// `target`. Every flag is computed here, as retail does (retailAttackCheckFlags): line of
	// fire 0x01 (a world trace), target dead 0x02, bad weapon 0x04, no ammo 0x08, range 0x10,
	// bad target 0x20 (itself), sequence 0x40 (climbing; not in a ready animation unless
	// `skip_ready`), AP 0x80 (only when `ap` is given), arms 0x200, too close 0x400.
	int retailAttackFlags(Maybe<AttackMode> mode, const Entity &target, int hand = -1,
						  const RetailAttackCheck &check = RetailAttackCheck()) const;
	// SentryAI weapon check 0x53fed0 (retailSentryWeaponReady) for the item in `hand` against
	// `target`; flag 0x40 is FreeFT's "Cannot use weapon in current stance"
	bool retailSentryReady(const Entity &target, int hand) const;
	// Retail bug A15 fix: the SentryAI think's range / threshold gate (retailSentryShot) passes
	// for this target with the active weapon's current mode (in range, hit chance >= threshold %)
	bool retailSentryGateOpen(const Entity &target, int threshold);
	// Retail minimum range: an OnlyLong mode closer than 15 retail tiles (combat_rules.h)
	bool tooCloseFor(const Weapon &weapon, AttackMode mode, const float3 &target_pos) const;
	// Living target (retail vtable+0x100): not a robot, turret or vehicle
	bool isOrganic() const;
	// Retail death blood pool (blood_fx.h)
	void spawnDeathPool() const;
	// Retail critical hits (crit_table.h): rolls the general table (and the HtH table for
	// melee / unarmed attacks) against `target`. Result has any() == false when no crit.
	CritResult rollRetailCritical(const Actor &target, const Weapon &weapon, int aim_zone,
								  bool hth);
	// Retail critical failure of an attack (combat_rules.h retailCriticalFailureChance, BOS.exe
	// 0x611730): true when this attack fails outright (no hit, no fumble effect, no message).
	bool rollRetailCriticalFailure(const Actor *target);
	// Applies the non-damage effects (knock over / out, drop or damage weapon, injuries).
	void applyRetailCritical(Actor &target, const CritResult &, const float3 &dir);
	// Drops the equipped weapon to the ground (or destroys it); false if nothing to drop.
	bool dropEquippedWeapon(bool destroy = false);
	// Critical miss "damaging his weapon": the active hand's weapon gets the retail Broken flag
	bool breakEquippedWeapon();

	bool canSee(EntityRef ref, bool simple_test = false) override;
	// Retail sense term of 0x5e3210 (game/retail_visibility.h): this living unit senses the
	// living unit / turret `target` within 1.2 x its Perception tiles without a line of sight
	// (a sneaking enemy it cannot see is not sensed either)
	bool senses(EntityRef target);
	// The unit's current Perception (retail stats +0xd: SPECIAL with chems and armour, clamped
	// to [1, racial max + 2]); 0 when nothing says (MP client without the sheet)
	int currentPerception() const;
	// A sneaking enemy this unit cannot see yet (SP sneakHidden, MP mpSneaking)
	bool sneakHiddenFrom(const Entity &target) const;
	bool canEquipItem(const Item &item) const;
	bool canChangeStance() const;
	bool isDying() const override;
	bool isDead() const override;
	// Dead at once, lying in the death pose, with no death sounds or events: a unit restored
	// as a corpse from a saved map (like the "dead" units placed by the map)
	void makeCorpse();

	int hitPoints() const { return m_hit_points; }
	int maxHitPoints() const { return m_max_hit_points; }
	void setHitPoints(int hp) { m_hit_points = hp; }
	void setMaxHitPoints(int max_hp) { m_max_hit_points = max(1, max_hp); }
	void setBonusAC(int ac) { m_bonus_ac = max(0, ac); }
	int bonusAC() const { return m_bonus_ac; }
	int armorClass() const;
	void onAttackMiss(bool is_pellet = false);

	int factionId() const override { return m_faction_id; }
	int clientId() const { return m_client_id; }
	void setFactionId(int faction_id) override { m_faction_id = faction_id; }
	void setClientId(int client_id) { m_client_id = client_id; }
	// Retail segment colours (Base / Skin / Hair / Team ColorVectors; saved and replicated)
	const SpriteColors &colors() const { return m_colors; }
	void setColors(const SpriteColors &colors) { m_colors = colors; }
	const SpriteColors *spriteColors() const override {
		return m_colors.isIdentity() ? nullptr : &m_colors;
	}
	const string &tag() const { return m_tag; }
	// Retail unarmed progression inputs of converted NPCs: "xp unarmed str agi" (or empty)
	const string &retailUnarmed() const { return m_retail_unarmed; }
	// Converted NPC's retail Unarmed skill / ST from retailUnarmed() ("xp unarmed str agi")
	bool retailNpcUnarmed(int &unarmed, int &str) const;
	// Converted NPC's retail skill (SkillId order) / Luck from its Attributes ("retail_skills")
	bool retailNpcSkill(int skill, int &value) const;
	bool retailNpcLuck(int &luck) const;
	bool retailNpcPerception(int &per) const;
	// retail_skills = "S P E C I A L tagmask bought0..17 traits0 traits1": skill = 0x60f320 formula + 20 if
	// tagged + bought points, clamped to 0..300
	static bool parseRetailSkills(const string &retail_skills, int skill, int &value,
								  const int *special_delta = nullptr);
	// Retail trait bool of a converted NPC (BOS.exe trait order 0x8a42d0, stats+0x123+i)
	static constexpr int retail_trait_jinxed = 9, retail_trait_targeting_computer = 24,
						 retail_trait_fast_metabolism = 0, retail_trait_glowing_one = 16,
						 retail_trait_rabid = 22;
	bool retailNpcTrait(int trait) const;
	static bool parseRetailTrait(const string &retail_skills, int trait);
	// SkillId index used by an attack with this weapon / mode skill name
	static int weaponSkillIndex(const Weapon &weapon, const string &mode_skill);
	void setTag(string tag) { m_tag = std::move(tag); }
	// Retail "XP Reward": experience for killing this unit (converted maps; 0 if none)
	int xpReward() const { return m_xp_reward; }
	void setXpReward(int xp) { m_xp_reward = xp; }
	// Experience of a unit without retail unarmed inputs (random-encounter members): read back
	// by the kill-XP level (stored as a one-field retailUnarmed())
	void setRetailXp(int xp) {
		if(m_retail_unarmed.empty())
			m_retail_unarmed = std::to_string(xp);
	}
	void setRetailUnarmed(string value) { m_retail_unarmed = std::move(value); }
	// Retail NPC role flags of converted actors ("Can Barter", "Can Gamble", "Barter in
	// BOSScrip", "Is General", "Is RecruitMaster", "Is QuarterMaster"); BOS.exe 0x5716b0
	enum {
		npc_can_barter = 1,
		npc_can_gamble = 2,
		npc_barter_scrip = 4,
		npc_general = 8,
		npc_recruit_master = 16,
		npc_quarter_master = 32
	};
	int retailNpc() const { return m_retail_npc; }
	// Retail "Click Speech" node of converted NPCs (empty if none)
	const string &clickSpeech() const { return m_click_speech; }
	// Retail "Display Name" of converted NPCs with a role or click speech (CORE_QMOctavius)
	const string &retailDisplayName() const { return m_display_name; }
	// Retail aitable Nature of this unit (.mis AI controller), empty: the proto's
	const string &retailAINature() const { return m_ai_nature; }
	// Looter "Item Tag" (controller +0x1dc) as the tagged item's "proto_type:proto_id"
	const string &retailLootProto() const { return m_ai_loot_proto; }
	// Retail AI Controller of this unit's player (.mis "Controller" with the same Player
	// Index): Aggression, Move Type Priority (Move State priority) and Communicate. False (and
	// the Controller defaults 10 / 0 / 10) when the map has none.
	bool retailAIController(int &aggression, int &move_priority, int &communicate) const;
	// The same Controller's Mobility (+0x21f, default 10) and Controller Type (+0x1b1:
	// Stationary (default), Waypoints, Follow, Deactivate, Flee, PerimeterZone, RandomWaypoints)
	void retailAIMoveType(int &mobility, string &type) const;
	// The same Controller's Group Move (+0x1c1), Rand Move (+0x1c2) and Move Target Tag (+0x1b5)
	void retailAIMoveFields(bool &group_move, bool &rand_move, string &move_tag) const;
	static void parseRetailAIMove(const string &retail_ai, bool &group_move, bool &rand_move,
								  string &move_tag);
	// The same Controller's Working Zone (+0x1e7 name, default "Anywhere") and Never Leave Zone
	// (+0x263); written after the Move Target Tag as "|zone|0/1"
	void retailAIWorkingZone(string &zone, bool &never_leave) const;
	static void parseRetailAIWorkingZone(const string &retail_ai, string &zone, bool &never_leave);
	// Retail BaseAI of this unit (.mis BaseAI attached to it): Tactic (0 Hold, 1 Advance,
	// 2 Retreat, 3 Flank), Use Cover, Use Sneak, Sleeping. False (and Hold / true / false /
	// false) when the map has none.
	bool retailBaseAI(int &tactic, bool &use_cover, bool &use_sneak, bool &sleeping) const;
	// taunts.txt prefix from the unit's BaseAI "Taunts" and Race Type (retailUnitTaunt;
	// "None": no taunts), empty when unknown (FreeFT actors)
	const string &retailTaunt() const { return m_retail_taunt; }
	void setRetailTaunt(string taunt) { m_retail_taunt = std::move(taunt); }

	// Retail radiation level of the unit (stats radiation, every actor has one; squad members
	// keep theirs in SoldierRPG::radiation). 0..1000.
	int npcRadiation() const { return m_radiation; }
	void addNpcRadiation(int rads) { m_radiation = clamp(m_radiation + rads, 0, 1000); }
	// Retail radiationResist of a converted NPC (0x6088d0 from its Attributes: race value, or
	// 2 EN + race + Glowing One 35 unless Fast Metabolism)
	int npcRadResist() const;
	// Glows (BOS.exe vfunc 0x360 = 0x56cec0): Glowing One trait or radiation >= 400
	bool npcGlows() const;
	double m_rad_accum = 0.0, m_glow_accum = 0.0; // radiation zone ticks / Glowing One aura timer
	// Trader skills from the retail Attributes: "barter gambling lk" (empty if not a trader)
	const string &retailTradeStats() const { return m_trade_stats; }
	// Who last damaged this unit (kill experience) and whether its death was counted
	EntityRef lastAttacker() const { return m_last_attacker; }
	// Vector from this unit to its last attacker, y = 0 (actor vfunc 0x63c, +0x1092, set by the
	// damage handler 0x54c4f0); zero if never hit. Investigate walks along it (0x51dd23).
	const float3 &attackerDir() const { return m_attacker_dir; }
	bool killCounted() const { return m_kill_counted; }
	void setKillCounted() { m_kill_counted = true; }

	// Retail "deactivated" / "Start Burrowed" actors (catalogue §5f.2) are dormant: their AI
	// does nothing until they are woken. Deactivated: only by a trigger's new Player Move State
	// (BOS.exe 0x531850). Burrowed: also by damage or by seeing an enemy (ActorBrain).
	enum class Dormancy : u8 { none, deactivated, burrowed };
	// MP sneak state (the server's Skilldex Sneak; replicated). Enemy units do not see a
	// sneaking actor (canSee) until the server's detection check reveals it. Single player
	// keeps its sneak state in SoldierRPG::sneaking.
	bool mpSneaking() const { return m_mp_sneaking; }
	void setMpSneaking(bool on) { m_mp_sneaking = on; }
	Dormancy dormancy() const { return m_dormancy; }
	bool isDormant() const { return m_dormancy != Dormancy::none; }
	void wakeUp();
	// Retail "Player Move State - Deactivate"
	void deactivate() {
		if(m_dormancy == Dormancy::none)
			m_dormancy = Dormancy::deactivated;
	}

	const Path currentPath() const;
	const float3 estimateMove(float time_advance) const;
	void followPath(const Path &path, PathPos &pos);
	void fixPosition();

	float dodgeChance(DamageType, float damage) const;
	float fallChance(DamageType, float damage, const float3 &force) const;
	float interruptChance(DamageType, float damage, const float3 &force) const;
	DeathId deathType(DamageType, float damage, const float3 &force) const;

	Maybe<AttackMode> validateAttackMode(Maybe<AttackMode>) const;

	// Natural (unarmed) attacks: per-actor override of the proto's punch / kick weapon
	// (retail punchVersion / kickVersion progression, chosen by the game mode; not saved).
	void setNaturalWeapons(const WeaponProto *punch, const WeaponProto *kick);
	// Gives the inventory the punch (empty hands) and kick (empty Hand2) of punchWeapon() /
	// kickWeapon()
	void initNaturalWeapons();
	const WeaponProto *punchWeapon() const;
	const WeaponProto *kickWeapon() const;
	// Weapon used by the current attack (kick weapon for kicks, else the equipped one)
	Weapon attackWeapon() const;
	// Aim zone set on the current attack order (AttackOrder::m_aim_zone), -1 if none
	int orderAimZone() const;
	// Turns to the point at once, no animation (SentryAI "face the target", 0x53ed7c)
	void faceAt(const float3 &pos) { lookAt(pos, true); }
	// fin19b: the unit's run flag (+0x102e, vfunc 0x818 = 0x570ca0). Every move (0x55d660) sets
	// it to "can run (vfunc 0x38c) and the move runs" (0x55d808); a run asked for while
	// crouching / prone becomes a walk and clears it (0x541430); the actor reset sets 1
	// (0x56ab49); not saved. FreeFT: MoveOrder sets it to its effective run.
	bool retailRunFlag() const { return m_retail_run; }
	// target of the unit's last attack order (set when it starts)
	EntityRef lastAttackTarget() const { return m_last_attack_target; }
	void setRetailRunFlag(bool run) { m_retail_run = run; }
	// The current order is the SentryAI walk-up to a commanded melee target (0x53e58d)
	bool isSentryWalkUp() const;
	// fin20: moving to a melee target before a commanded attack (retail 0x546760 -> 0x546100
	// then the queued attack 0x54a610)
	bool isAttackApproach() const;
	// fin21: AP of an attack command as charged at the click; a refused command's message
	// (combat.txt key) and the click's AP given back
	float commandAttackAPCost(const AttackOrder &) const;
	void commandAttackRefused(AttackOrder &, const char *key, const char *text);

	const FBox shootingBox(const Weapon &weapon) const override;
	float accuracy(const Weapon &weapon) const override;
	using ThinkingEntity::estimateHitChance;
	float estimateHitChance(const Weapon &weapon, const Entity *target);
	// Mode of the current attack order, if any.
	const AttackMode *currentAttackMode() const;
	// True if `target` is the target of this actor's current (or last started) attack order:
	// a deliberate attack, as opposed to a stray hit (friendly-fire scale, combat_rules.h).
	bool isAttacking(EntityRef target) const;
	// Retail percentage to-hit roll (catalogue §3.3, combat_rules.h) in [0, 0.95].
	// aim_zone < 0: use the attacker's current aim zone (non-burst modes only).
	float retailHitChance(const Weapon &weapon, const Entity *target, bool is_burst,
						  int aim_zone = -1) const;
	// Weapon skill % of the attack (sheet, converted NPC Attributes, or a proto fallback).
	int retailAttackSkill(const Weapon &weapon, const WeaponMode *) const;

	// Resolves a Burst (0x614ac0), a shotgun Cone (0x615100) or a shot without a living target
	// (0x613a40 -> 0x614ac0) at once, as retail does. Criticals are rolled (and their effects
	// applied) once per hit entity here. `target` may be null (shot at aim_point).
	vector<RetailRound> planRetailRounds(const Weapon &, AttackMode, const Entity *target,
										 const float3 &aim_point, int rounds);
	// Bystander hit chance 0x617b90 (0..40, or -1 when the entity is skipped).
	int retailBystanderChance(const Weapon &, AttackMode, const Actor &bystander,
							  const float3 &aim_point) const;
	// Full hit chance 0x615e80 for an entity of a multi-round attack, with the result flags of
	// its validator (no line of fire, out of range, outside the fire cone): -1 when skipped.
	int retailSpreadChance(const Weapon &, AttackMode, const Actor &entity,
						   const float3 &aim_point) const;
	bool retailLineOfFire(const Entity &entity) const;
	// BaseAI 0x520ac0 friendly-fire check of the max-output mode: the chance it adds for `unit`
	// (aiFireChanceKind; aim point = the target), -1 when the result flags are set. `radius`:
	// the weapon has a blast radius (vfunc 0x6ac > 0, mode name replaced by "Radius").
	int retailAiFireChance(const Weapon &, AttackMode, const Actor &unit, const Actor &target,
						   bool radius) const;
	// 0x526a30 entity list of that check: living units in the sphere, not this actor
	vector<Actor *> retailAiFireArea(const Weapon &, AttackMode, const Actor &target,
									 float blast_radius_tiles) const;
	// Geometry inputs of the retail hit terms (cover rays, objects on the line, height, ...)
	// Sum of the 0x61bbc0 bounding radii (retail tiles) of this actor and `target`
	float retailRadiiTiles(const Entity *target) const;
	void fillRetailHitGeometry(struct HitChanceParams &, const Entity *target,
							   float max_range_tiles) const;

  private:
	void think() override;
	void onOrderStart() override;
	void nextFrame() override;

	void updateArmour();
	void copyUnitState(const Actor &);
	void takeOverFrom(Entity &old) override;

	void lookAt(const float3 &pos, bool at_once = false);

	void addToRender(SceneRenderer &out, Color color) const override;

	// miss_offset: 0 = legacy perturbation by `randomness`; otherwise the shot is a rolled miss
	// and is deflected sideways so the projectile passes beside the target (visual only).
	// forced_target: the retail roll decided this round hits that entity (see Projectile::
	// setForcedHit); forced_miss: it hits no unit. no_crit: critical already rolled.
	void fireProjectile(const FBox &target_box, const Weapon &weapon, float randomness = 0.0f,
						float extra_damage_mod = 1.0f, bool allow_aimed = true,
						bool forced_miss = false, EntityRef forced_target = EntityRef(),
						bool no_crit = false, float armor_bypass = 0.0f);
	void makeImpact(EntityRef target, const Weapon &weapon);

	bool animateDeath(DeathId);
	bool animate(Action::Type);
	bool animateBurrowed();

  public:
	// MEASURED (FINDINGS R4.1, m22 scurries, n ~ 20): a burrowed unit wakes when a hostile unit
	// is within sqrt(125) = 11.18 retail tiles (11.1 wakes, 11.25 does not; diagonal 11.0 / 11.5),
	// straight-line, whatever its PE and line of sight, within 12 s (checked every 0.5 s).
	bool burrowedWakeNearby() const;

  private:

	bool handleOrder(IdleOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(LookAtOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(MoveOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(TrackOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(AttackOrder &, EntityEvent, const EntityEventParams &) override;
	void retailAttackAlignment(EntityRef target);
	void retailAttackFired(const AttackOrder &);
	int retailAnimIdFor(Action::Type) const;
	void retailReplayAnimation();
	bool handleOrder(ChangeStanceOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(InteractOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(DropItemOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(EquipItemOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(UnequipItemOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(TransferItemOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(GetHitOrder &, EntityEvent, const EntityEventParams &) override;
	bool handleOrder(DieOrder &, EntityEvent, const EntityEventParams &) override;

  private:
	bool shrinkRenderedBBox() const override { return true; }

	enum class FollowPathResult {
		moved,
		finished,
		collided,
		out_of_ap, // fin23: a TB / ITB step the AP do not pay for (0x55ba20)
	};

	// `ap_reserve`: the move's Alt-click reserve (retail +0x102f), see payMoveStep
	FollowPathResult followPath(const Path &, PathPos &, bool run, float ap_reserve = 0.0f);

	const ActorProto &m_actor;

	float m_target_angle;
	Stance m_stance;
	Action::Type m_action;
	int m_faction_id, m_client_id;
	int m_sound_variation;
	Dormancy m_dormancy = Dormancy::none;
	bool m_mp_sneaking = false;

	ActorInventory m_inventory;

	int m_hit_points;
	int m_max_hit_points;

	float3 m_move_vec;
	string m_tag;
	string m_retail_unarmed;
	string m_retail_skills;
	int m_xp_reward = 0;
	int m_retail_npc = 0;
	string m_click_speech, m_display_name, m_trade_stats, m_ai_nature, m_ai_loot_proto, m_retail_ai,
		m_retail_baseai, m_retail_taunt;
	int m_radiation = 0;
	EntityRef m_last_attacker;
	float3 m_attacker_dir = float3(0, 0, 0);
	bool m_kill_counted = false;
	EntityRef m_last_attack_target; // not saved: only consulted while projectiles fly
	float m_leg_cripple_timer = 0.0f;
	// Active hand to give back after an attack with the other hand (AttackOrder::m_hand)
	int m_attack_hand_restore = -1;
	int m_bonus_ac = 0;
	int m_injuries = 0;
	float m_stun_timer = 0.0f;
	const WeaponProto *m_punch_override = nullptr;
	const WeaponProto *m_kick_override = nullptr;
	SpriteColors m_colors;
	bool m_retail_run = true;
	// fin26: retail command reaction delay left (+0x104b, kept as time left; replicated)
	float m_command_delay = 0.0f;
	bool m_internal_order = false;
	void emptyCommandQueue();
	void refundAttackCommand(const AttackOrder &);
	void rollCommandDelay();
	bool runInventoryCommandNow(const Order &);
};

}
