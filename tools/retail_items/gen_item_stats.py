#!/usr/bin/env python3
# Copyright (C) 2026 Peter Dowdy
# This file is part of FreeFT. See license.txt for details.
"""Fill data/tables.fods item sheets with retail Fallout Tactics 1.27 item data.

Reads the decoded retail entities (entities.jsonl, produced by an external .ent decoder that is
not part of this repository) and the retail English locale
(locale/game/items.txt) and writes, for every FreeFT proto that represents a
retail item:

  Weapons : name, description, min_dmg, max_dmg, max_ammo, burst_ammo,
            ammo_class_id, attack_modes, ap_single, ap_burst, min_str, cost,
            value, weight, damage_type, special_damage, weapon_perk, pellets,
            modes (per-mode retail data, see parseWeaponModes in weapon.h)
  Ammo    : name, description, damage_mod, dmg_mult, armour_mult, dr_mod,
            damage_type, special_damage, cost, value, weight, box_count
  Armours : name, description, armor_class, dt_*/dr_* (8 slots), min_str,
            effects, cost, value, weight

and adds protos for retail weapons / ammo that FreeFT lacks but whose sprites
were converted. The script is idempotent: run it again after changing the
mapping tables below.

Usage: gen_item_stats.py [--entities PATH] [--locale PATH] [--sprites DIR] [--fods PATH]
The defaults of --entities / --locale / --sprites are a maintainer's local paths: pass your own.
"""

import argparse
import ast
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fods  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
# Extracted retail game files (see docs/tools.md); override with --entities/--locale etc. or FT_RETAIL_EXTRACTED
EXTRACTED = os.environ.get('FT_RETAIL_EXTRACTED', os.path.join(ROOT, 'extracted'))
DEF_ENTITIES = EXTRACTED + '/entities.jsonl'
DEF_LOCALE = EXTRACTED + '/bos_unpacked/locale/game/items.txt'
DEF_SPRITES = os.environ.get('FREEFT_SPRITES', os.path.join(ROOT, 'data', 'sprites'))

# --------------------------------------------------------------------------------------------
# Hard-coded retail tables (BOS.exe)

# Ammo variants: {name: (damage multiplier, armour multiplier)} - BOS.exe .rdata @0x8a8e60
AMMO_VARIANTS = {
    None: (1.0, 1.0),
    'Ball': (0.9, 1.2),
    'Armour Piercing': (0.75, 0.5),
    'Jacketed Hollow Point': (1.6, 1.2),
    'Full Metal Jacket': (1.0, 0.85),
    'Explosive': (1.6, 0.9),
    'Large Explosive': (2.8, 0.8),
    'Composite': (0.9, 0.7),
    'Non-Lethal': (0.0, 1.5),
    'Flame': (1.0, 0.8),
    'Refined': (1.5, 0.6),
    'Depleted Uranuim': (1.0, 0.5),
}

# Retail "Action Cost (type)" -> ApCostType (weapon.h); costs in BOS.exe table @0x8a8a34
AP_TYPES = {
    'H2H (Jab)': 'h2h_jab', 'H2H (Kick)': 'kick', 'H2H (Punch)': 'punch',
    'H2H (Side Kick)': 'side_kick', 'H2H Expensive (Jab)': 'h2h_exp_jab',
    'H2H Expensive (Punch)': 'h2h_exp_punch', 'H2H Expensive (Side Kick)': 'h2h_exp_side_kick',
    'Melee Cheap': 'melee_cheap', 'Melee': 'melee', 'Melee Expensive': 'melee_exp',
    'Ranged Burst': 'ranged_burst', 'Ranged Spray': 'ranged_spray',
    'Ranged Single Cheap': 'ranged_single_cheap', 'Ranged Single': 'ranged_single',
    'Ranged Single Expensive': 'ranged_single_exp', 'Set Trap': 'set_trap',
    'Throw': 'throw_cheap', 'Throw Expensive': 'throw_exp',
}
AP_COST = {
    'h2h_jab': 6, 'kick': 4, 'punch': 3, 'side_kick': 4, 'h2h_exp_jab': 8, 'h2h_exp_punch': 4,
    'h2h_exp_side_kick': 6, 'melee_cheap': 3, 'melee': 4, 'melee_exp': 5, 'ranged_burst': 5,
    'ranged_spray': 6, 'ranged_single_cheap': 3, 'ranged_single': 4, 'ranged_single_exp': 6,
    'set_trap': 4, 'throw_cheap': 3, 'throw_exp': 6,
}
RANGE_CLASSES = {
    'Hand2Hand': 'hand2hand', 'Melee': 'melee', 'Thrown': 'thrown', 'Short': 'short_range',
    'Long': 'long_range', 'Scoped': 'scoped', 'OnlyLong': 'only_long',
}
SPREADS = {'Straight': 'straight', 'Burst': 'burst', 'Cone': 'cone', 'Radial': 'radial'}

# Retail base damage type -> FreeFT DamageType ('normal' keeps the impact's physical type)
DAMAGE_TYPES = {
    'energy': 'laser', 'fire': 'fire', 'gas': 'gas', 'explode': 'explosive',
    'electrical': 'electric',
}
PHYSICAL_TYPES = {'bullet', 'bludgeoning', 'slashing', 'piercing'}
SPECIALS = {'knockover', 'stun', 'poison', 'radiation'}

# Retail calibre -> FreeFT ammo class_id
CALIBRES = {
    '9mm': '9mm', '.45': '45_cal', '.44 Mag': '44_mag', '7.62mm': '762mm', '5.56mm': '556mm',
    '12 gauge': '12ga', 'Small Energy Cell': 'sec_cell', 'Micro Fusion Cell': 'fusion_cell',
    '2mm EC': '2mm_ec', 'Rocket': 'rocket', '40mm Grenade': '40mm_grenade',
    'Flamer Fuel': 'flamer_fuel', '50 cal': '50_bmg', '.303': '303_cal', '30.06': '30_06',
    'Needle': 'needles', 'Bolt': 'harpoon', 'HCL Acid': 'hcl_acid',
    '75mm Tank Shell': '75mm_shell',
}

# attribs indices (see catalogue §2.0)
ATTRIB_NAMES = {
    0: 'strength', 1: 'perception', 2: 'endurance', 3: 'charisma', 4: 'intelligence',
    5: 'agility', 6: 'luck', 15: 'bonusAC', 18: 'maxHitPoints', 19: 'maxCarryWeight',
    20: 'maxActionPoints', 21: 'radiationResist', 22: 'poisonResist', 23: 'armorClass',
    24: 'criticalChance', 39: 'healRate', 40: 'meleeDamage', 41: 'bonusDamage',
    44: 'smallGuns', 45: 'bigGuns', 46: 'energyWeapons', 47: 'unarmed', 48: 'meleeWeapons',
    49: 'throwing', 50: 'firstAid', 51: 'doctor', 52: 'sneak', 53: 'lockpick', 54: 'steal',
    55: 'traps', 56: 'science', 57: 'repair', 58: 'pilot', 59: 'barter', 60: 'gambling',
    61: 'outdoorsman', 85: 'radResistancePerk',
    26: 'normalThresh', 27: 'energyThresh', 28: 'fireThresh', 29: 'gasThresh',
    30: 'explodeThresh', 31: 'electricalThresh', 32: 'normalResist', 33: 'energyResist',
    34: 'fireResist', 35: 'gasResist', 36: 'explodeResist', 37: 'electricalResist',
    187: 'buffoutAddiction', 188: 'afterburnerAddiction', 189: 'mentatsAddiction',
    190: 'psychoAddiction', 191: 'radAwayAddiction', 192: 'voodooAddiction',
    193: 'nukaColaAddiction', 194: 'boozeAddiction', 195: 'withdrawal', 196: 'drunk',
}
DT_IDX = {'normal': 26, 'energy': 27, 'fire': 28, 'gas': 29, 'explode': 30, 'electrical': 31}
DR_IDX = {k: v + 6 for k, v in DT_IDX.items()}

# --------------------------------------------------------------------------------------------
# FreeFT proto <-> retail entity mapping

# Explicit retail entity for FreeFT protos (overrides sprite matching). None: not a retail item,
# leave the proto's stats alone.
WEAPON_MAP = {
    'minigun': 'weapons/Minigun/heavyMiniGun.ent',   # converter routes Vindicator here
    'light_minigun': 'weapons/Minigun/lightMiniGun.ent',
    'combat_knife': 'weapons/Blades/combatKnife.ent',
    'm79_grenade_launcher': 'weapons/SMG/grenadeLauncher.ent',
    'frag_grenade_item': 'weapons/Grenades/fragGrenade.ent',
    'plasma_grenade_item': 'weapons/Grenades/plasmaGrenade.ent',
}
AMMO_MAP = {
    '50_bmg': 'items/Ammo/ammo50Cal.ent',
    '50_du': 'items/Ammo/ammo50CalDU.ent',
}
# Non-retail ammo variants: only the variant multipliers are set. The FreeFT-only variants
# (10mm/.223/4.7mm/MFC, 7.62/5.56 AP/JHP) were deleted from tables.fods; none are left.
AMMO_EXTRA_VARIANT = {}
ARMOUR_MAP = {
    'power_armour': 'items/Armor/bosPower.ent',
    'mutant_armour_mk2': 'items/Armor/mutantArmor2.ent',
}
# Retail armours FreeFT lacks: new proto id -> (retail entity, FreeFT proto sharing its sprite whose
# non-stat columns are copied)
NEW_ARMOUR = {
    'diablo_plate': ('items/Armor/diabloPlate.ent', 'mutant_armour_mk2'),
    # Item Type "Brahmin": only a Brahmin can wear it (Actor_armours brahmin:brahmin_armour)
    'brahmin_armour': ('Special/Random/Z19/z19_brahminArmor.ent', 'leather_armour'),
}
# Sprite of a new armour when it is not the donor's (the retail item's own Sprite)
NEW_ARMOUR_SPRITE = {
    'brahmin_armour': 'items/mission specific/Random Encounters/Brahman Armour',
}

# Retail weapons FreeFT lacks: new proto id -> retail entity (sprites exist in the converted data).
# Ids already used by Other_items (thrown via the grenade hotkey) get an '_item' suffix, like
# frag_grenade_item.
NEW_WEAPONS = {
    'zip_gun': 'weapons/Pistols/zipGunPistol.ent',
    'calico_liberty': 'weapons/SMG/calicoLibertySub.ent',
    'spasm_disruptor': 'weapons/SMG/spasmSub.ent',
    'super_soaker': 'weapons/SMG/superSoakerSub.ent',
    'boom_bugs': 'weapons/Grenades/boomBug.ent',
    'flash_grenade_item': 'weapons/Grenades/flashGrenade.ent',
    'boomerang': 'weapons/Thrown/boomerang.ent',
    'chakram': 'weapons/Thrown/chakram.ent',
    'dart': 'weapons/Thrown/dart.ent',
    'molotov_item': 'weapons/Thrown/molotov.ent',
    'phantasm_ball': 'weapons/Thrown/phantasmBall.ent',
    'powder_bag': 'weapons/Thrown/powderBag.ent',
    'rock': 'weapons/Thrown/rock.ent',
    # melee / unarmed weapons (converter2)
    'cleaver': 'weapons/Blades/cleaver.ent',
    'klingon_knife': 'weapons/Blades/klingonKnife.ent',
    'scalpel': 'weapons/Blades/scalpel.ent',
    'shiv': 'weapons/Blades/shiv.ent',
    'wasp_stinger': 'weapons/Blades/waspSting.ent',
    'plunger': 'weapons/Melee/plunger.ent',
    'diamond_spear': 'weapons/Spear/diamondSpear.ent',
    'dynamite_spear': 'weapons/Spear/dynamiteSpear.ent',
    'piston_spear': 'weapons/Spear/pistonSpear.ent',
    'serrated_spear': 'weapons/Spear/serratedSpear.ent',
    'sharpened_pole': 'weapons/Spear/sharpenedPole.ent',
    'snake_spear': 'weapons/Spear/snakeSpear.ent',
    'adamantium_claws': 'weapons/Unarmed/adamClaw.ent',
    'brass_knuckles': 'weapons/Unarmed/brassKnuckles.ent',
    'mace_glove': 'weapons/Unarmed/maceGlove.ent',
    'push_dagger': 'weapons/Unarmed/punchDagger.ent',
    'punch_gun': 'weapons/Unarmed/punchGun.ent',
    'razor_glove': 'weapons/Unarmed/razorGlove.ent',
    'sap_glove': 'weapons/Unarmed/sapGlove.ent',
    'tiger_claws': 'weapons/Unarmed/tigerClaws.ent',
    'sten': 'weapons/SMG/stenGunSub.ent',
}
ATTACK_TEMPLATE = {
    'diamond_spear': 'sharpened_spear', 'dynamite_spear': 'sharpened_spear',
    'piston_spear': 'sharpened_spear', 'serrated_spear': 'sharpened_spear',
    'sharpened_pole': 'sharpened_spear', 'snake_spear': 'sharpened_spear',
    'adamantium_claws': 'power_fist', 'brass_knuckles': 'power_fist', 'mace_glove': 'power_fist',
    'push_dagger': 'power_fist', 'punch_gun': 'power_fist', 'razor_glove': 'power_fist',
    'sap_glove': 'power_fist', 'tiger_claws': 'power_fist',
}
# Retail innate (Lootable = false) ranged robot weapons: no item sprite of their own, so the proto
# copies the FreeFT weapon used for the same kind of attack (sprite, class, projectile, sound) and
# takes damage / calibre / magazine / modes from the retail entity. lootable = 0.
INNATE_WEAPONS = {
    'robot_laser': ('weapons/Kicks/robotLaser.ent', 'laser_rifle'),
    'robot_laser_m05': ('Special/Mission05/mis05_robotLaser.ent', 'laser_rifle'),
    'robot_gatling_laser': ('weapons/Kicks/robotGattlingLaser.ent', 'gatling_laser'),
    'robot_smg': ('weapons/Kicks/robotSMG.ent', 'uzi'),
    'robot_rifle': ('weapons/Kicks/robotRifle.ent', 'm16'),
    'robot_heavy': ('weapons/Kicks/robotHeavy.ent', 'm60'),
    'robot_minigun': ('weapons/Kicks/robotMiniGun.ent', 'minigun'),
    'robot_rocket': ('weapons/Kicks/robotRocket.ent', 'rocket_launcher'),
    'robot_mini_rocket': ('weapons/Kicks/robotMiniRocket.ent', 'rocket_launcher'),
    'robot_flamer': ('weapons/Kicks/robotFlamer.ent', 'flamer'),
    'robot_grenade_launcher': ('weapons/Kicks/robotGrenLauncher.ent', 'm79_grenade_launcher'),
    # General Barnaky's cyborg gun (CORE_BarnakyGun, mission26): 50 cal, Weapon Perk "Night Scope"
    'barnaky_gun': ('Special/Mission26/mis26_UberWeapon.ent', 'browning_m2'),
}
NEW_AMMO = {
    'hcl_acid': 'items/Ammo/ammoAcid.ent',
    '75mm_shell': 'items/Ammo/ammoTankShell.ent',
}

OTHER_MAP = {
    'nuka_cola': 'items/Drinks/nukaNormal.ent',
    'gamma_gulp': 'items/Drinks/gammaGulpBeer.ent',
    'repair_kit': 'items/Enhancers/toolKit.ent',
    'tool_kit': 'items/Enhancers/toolKit.ent',
    'super_tool_kit': 'items/Enhancers/superToolKit.ent',
    'prison_key': 'items/Keys/keyPrison.ent',
    'vault_key': 'items/Keys/keyPassRed.ent',
    'access_card': 'items/Keys/keyPassYellow.ent',
    'quest_holodisk': 'items/Holodisk/holo1Good.ent',
    'landmine': 'weapons/Explosives/smallMine.ent',
    'sensor_mine': 'weapons/Traps/remoteTrap.ent',
    'mine_frag': 'weapons/Explosives/antiPersonnelMine.ent',
    'frag_grenade': 'weapons/Grenades/fragGrenade.ent',
    'plasma_grenade': 'weapons/Grenades/plasmaGrenade.ent',
    'pulse_grenade': 'weapons/Grenades/pulseGrenade.ent',
    'flash_grenade': 'weapons/Grenades/flashGrenade.ent',
    'molotov': 'weapons/Thrown/molotov.ent',
    'healing_powder': 'items/Drugs/healingPowder.ent',
    'rad_x': 'items/Drugs/radxChem.ent',
    'buffout': 'items/Drugs/buffoutChem.ent',
    'mentats': 'items/Drugs/mentatsChem.ent',
    'afterburner_gum': 'items/Drugs/afterBurner.ent',
}
# Retail consumables FreeFT lacks (sprites exist in the converted data)
NEW_OTHER = {
    'ol_flakey': 'items/Drinks/olFlakey.ent',
    'xxxxx_beer': 'items/Drinks/xxxxxBeer.ent',
    'nuka_cola_cherry': 'items/Drinks/nukaCherry.ent',
    'nuka_cola_classic': 'items/Drinks/nukaClassic.ent',
    'nuka_cola_yellow': 'items/Drinks/nukaUrine.ent',
    'elixir_of_life': 'items/Drugs/elixirOfLife.ent',
    'fusion_cola': 'items/Drugs/fusionCola.ent',
    'poison': 'items/Drugs/poisonChem.ent',
    'bug_on_the_shell': 'items/Food/bugFood.ent',
    'chitlins': 'items/Food/chitlinsFood.ent',
    'cookie': 'items/Food/cookieFood.ent',
    'prewar_donut': 'items/Food/donutFood.ent',
    'pie_floater': 'items/Food/floaterPie.ent',
    'fruit': 'items/Food/fruitFood.ent',
    'happy_pie': 'items/Food/happyPie.ent',
    'meat_pie': 'items/Food/meat.ent',
    'stinky_meat_platter': 'items/Food/stinkyFood.ent',
    # retail timer mines
    'dynamite_charge': 'weapons/Explosives/dynamite.ent',
    'plastique': 'weapons/Explosives/plastique.ent',
    # books / magazines / papers
    'zen_and_piloting': 'items/Books/pilotBook.ent',
    'tricks_and_traps': 'items/Books/trapsBook.ent',
    'cats_paw_magazine': 'items/Books/catsPawMag.ent',
    'naked_moose_magazine': 'items/Books/nakedMooseMag.ent',
    'notebook': 'items/Books/noteBook.ent',
    'strange_papers': 'items/Books/mouseDebacle.ent',
    'clipboard_1': 'items/Papers/clipBoard01.ent',
    'clipboard_2': 'items/Papers/clipBoard02.ent',
    'clipboard_3': 'items/Papers/clipBoard03.ent',
    'pamphlet_1': 'items/Papers/pamphlet01.ent',
    'pamphlet_2': 'items/Papers/pamphlet02.ent',
    'papers': 'items/Papers/papers.ent',
    'passport': 'items/Papers/passport.ent',
    # keys / pass keys / holodisks
    'house_key': 'items/Keys/keyHouse1.ent',
    'house_key_rusty': 'items/Keys/keyHouse2.ent',
    'house_key_really_rusty': 'items/Keys/keyHouse3.ent',
    'special_key': 'items/Keys/keySpecial.ent',
    'jet_bike_key': 'items/Keys/keyJetBike.ent',
    'bos_bracelet_blue': 'items/Keys/keyBOSBlue.ent',
    'bos_bracelet_green': 'items/Keys/keyBOSGreen.ent',
    'bos_bracelet_red': 'items/Keys/keyBOSRed.ent',
    'bos_bracelet_white': 'items/Keys/keyBOSWhite.ent',
    'bos_bracelet_yellow': 'items/Keys/keyBOSYellow.ent',
    'holodisk_2': 'items/Holodisk/holo2Good.ent',
    'holodisk_3': 'items/Holodisk/holo3Good.ent',
    'holodisk_4': 'items/Holodisk/holo4Average.ent',
    'holodisk_5': 'items/Holodisk/holo5Average.ent',
    'holodisk_6': 'items/Holodisk/holo6Average.ent',
    'holodisk_7': 'items/Holodisk/holo7Average.ent',
    'holodisk_8': 'items/Holodisk/holo8Poor.ent',
    'holodisk_9': 'items/Holodisk/holo9Poor.ent',
    'holodisk_10': 'items/Holodisk/holo10Poor.ent',
    # unique mission items
    'mechanical_arm': 'Special/Mission03/mis03_robotarm.ent',
    'spectacles': 'Special/Mission04/mis04_glasses.ent',
    'briefcase_detonator': 'Special/Mission12/briefcase.ent',
    'robot_actuator': 'Special/Mission15/mis15_robotactuator.ent',
    'robot_arm': 'Special/Mission15/mis15_robotarm.ent',
    'robot_part_fake': 'Special/Mission15/mis15_robotfake.ent',
    'robot_head': 'Special/Mission15/mis15_robothead.ent',
    'robot_torso': 'Special/Mission15/mis15_robottorso.ent',
    'broken_power_armour': 'Special/Mission17/mis17_PowerArmour.ent',
    'severed_head': 'Special/Mission25/mis25_head.ent',
    'titanic_gem': 'Special/Random/Z23/z23_titanicGem.ent',
    'titanic_sketch': 'Special/Random/Z23/z23_titanicSketch.ent',
    'fusion_battery': 'Special/Mission05/powercell.ent',
    'fire_support_beacon': 'Special/Mission24/mis24_beacon.ent',
    # traps carried as items: Item Traps are set on doors / containers, Trigger Mines are
    # set off with the Detonator (TrapTrigger)
    'detonator': 'weapons/Traps/detonator.ent',
    'alarm_trap': 'weapons/Traps/alarmTrap.ent',
    'grenade_trap': 'weapons/Traps/grenadeTrap.ent',
    'puffer_mine': 'weapons/Explosives/pufferMine.ent',
}
STATUS_NAMES = ('hitPoints', 'radPoints', 'poisonPoints')

# Natural attacks (tables/races.txt punch_table / kick_table). Humanoid races (BOS ... BOSElder,
# incl. Ghoul and Mutant) use the punchVersion0-7 / kickVersion1-7 progression; other races have
# one fixed punch and kick entity. FreeFT actor id -> retail RaceIndex for the fixed ones.
DEF_RACES = EXTRACTED + '/bos_unpacked/tables/races.txt'
PROGRESSION_RACE = 0   # BOS row of the (identical) humanoid progression tables
ACTOR_RACE = {
    'deathclaw': 16, 'deathclaw_baby': 17, 'roach_small': 18, 'roach_big': 19, 'roach_king': 19,
    'robot': 20, 'robot_pacification': 21, 'robot_lifter': 22, 'robot_hover': 23,
    'robot_tank': 24, 'robot_behemoth': 25, 'robot_security': 26, 'robot_scurry': 27,
    'dog': 28, 'wasp': 29, 'rad_scorpion': 30, 'rat': 31, 'brahmin': 32, 'brahmin_tippable': 32,
    'komodo': 33, 'wolf': 41,
}

# FreeFT class for retail "Weapon Item Type" (new protos only)
ITEM_TYPE_CLASS = {
    'Pistol': 'pistol', 'SMG': 'smg', 'Rifle': 'rifle', 'BigGun': 'heavy', 'Heavy': 'heavy',
    'Minigun': 'minigun', 'Rocket': 'rocket', 'Melee': 'club', 'Knife': 'knife', 'Blade': 'knife',
    'Spear': 'spear', 'Unarmed': 'unarmed', 'Grenade': 'unarmed', 'Thrown': 'unarmed',
}
DEFAULT_SOUND = {
    'pistol': 'pistollight', 'smg': 'smgheavy', 'rifle': 'rifle', 'heavy': 'heavy',
    'minigun': 'minigun', 'rocket': 'rocketlauncher', 'club': 'club', 'knife': 'knifestab',
    'spear': 'spearstab', 'unarmed': 'knifestab',
}
# projectile / melee impact for new protos by retail base damage type
PROJECTILE_BY_TYPE = {
    'normal': 'bullet', 'energy': 'laser', 'fire': 'flame', 'explode': 'rocket',
    'electrical': 'electric', 'gas': 'plasma',
}


# --------------------------------------------------------------------------------------------

def norm_sprite(s):
    s = s.lower().replace('\\', '/')
    if s.startswith('sprites/'):
        s = s[len('sprites/'):]
    if s.endswith('.spr'):
        s = s[:-4]
    return re.sub(r'[^a-z0-9/]', '', s)


def load_entities(path):
    ents = {}
    for line in open(path):
        e = json.loads(line)
        ents[e['_path']] = e
    return ents


def load_locale(path):
    out = {}
    rx = re.compile(r'^\s*(name|desc)_(\S+)\s*=\s*\{(.*)\}\s*$')
    for line in open(path, encoding='latin-1'):
        if line.lstrip().startswith('//'):
            continue
        m = rx.match(line)
        if m:
            out[(m.group(1), m.group(2).lower())] = m.group(3).strip()
    return out


NAMED_ATTRIBS = {
    'strength': 0, 'perception': 1, 'endurance': 2, 'charisma': 3, 'intelligence': 4,
    'agility': 5, 'luck': 6, 'bonusAC': 15, 'maxHitPoints': 18, 'maxCarryWeight': 19,
    'maxActionPoints': 20, 'radiationResist': 21, 'poisonResist': 22, 'armorClass': 23,
    'criticalChance': 24, 'fallover': 25,
    'normalThresh': 26, 'energyThresh': 27, 'fireThresh': 28, 'gasThresh': 29,
    'explodeThresh': 30, 'electricalThresh': 31,
    'normalResist': 32, 'energyResist': 33, 'fireResist': 34, 'gasResist': 35,
    'explodeResist': 36, 'electricalResist': 37,
    'camoflage': 38, 'healRate': 39, 'meleeDamage': 40, 'bonusDamage': 41,
    'radResistance': 85,
}
for _idx, _name in ATTRIB_NAMES.items():
    NAMED_ATTRIBS.setdefault(_name, _idx)


def attribs(e, key):
    """Retail attribs blob (binary or named ESH form) as {index: value}."""
    a = e.get(key)
    if isinstance(a, str):
        try:
            a = ast.literal_eval(a)
        except (ValueError, SyntaxError):
            return {}
    if not isinstance(a, dict):
        return {}
    if a.get('Binary'):
        d = a.get('esbin', {}).get('_attribs_nonzero_i32_by_index', {})
        return {int(k): v for k, v in d.items()}
    out = {}
    for group, vals in a.items():
        if group == 'esbin' or not isinstance(vals, dict):
            continue
        for name, v in vals.items():
            if name == 'esbin' or not isinstance(v, (int, float)):
                continue
            if name in NAMED_ATTRIBS:
                out[NAMED_ATTRIBS[name]] = int(v)
            else:
                print('warning: unknown named attrib %s.%s in %s' % (group, name, e['_path']),
                      file=sys.stderr)
    return out


def modes_of(e):
    out = []
    for i in range(6):
        m = e.get('Mode[%d]' % i)
        if isinstance(m, str):
            m = ast.literal_eval(m)
        if isinstance(m, dict) and m.get('Enable this mode'):
            out.append(m)
    return out


def fmt(v):
    if v is None:
        return ''
    if isinstance(v, bool):
        return '1' if v else '0'
    if isinstance(v, float):
        s = ('%.4f' % v).rstrip('0').rstrip('.')
        return s if s else '0'
    return str(v)


def mode_kind(m):
    if m.get('Range Class') == 'Thrown':
        return 'throw'
    ap = AP_TYPES.get(m.get('Action Cost (type)'), '')
    if ap.startswith('ranged'):
        return 'ranged'
    if ap.startswith('throw'):
        return 'throw'
    if ap.startswith('melee'):
        return 'melee'
    if ap:
        return 'h2h'
    rc = m.get('Range Class')
    if rc in ('Short', 'Long', 'Scoped', 'OnlyLong'):
        return 'ranged'
    if rc == 'Thrown':
        return 'throw'
    return 'melee'


def is_burst_mode(m):
    return m.get('Spread (Arc)') == 'Burst' or int(m.get('Ammo Usage', 1)) > 1


def default_ap(kind):
    return {'ranged': 'ranged_single', 'throw': 'throw_cheap', 'melee': 'melee',
            'h2h': 'punch'}[kind]


MELEE_MODES = ['thrust', 'slash', 'swing', 'punch', 'kick']
ALT_MELEE_MODES = ['thrust', 'slash', 'swing']
MELEE_FALLBACK = ['slash', 'swing', 'thrust', 'punch', 'kick']


def map_modes(retail_modes, freeft_modes, report, wid):
    """Assigns every retail mode to a FreeFT AttackMode. Returns [(attack_mode, retail_mode)]."""
    out = []
    used = set()
    # thrust last: extra modes added by an earlier run (unanimated thrust) must not change the
    # assignment on the next run (idempotence)
    free_melee = [m for m in MELEE_FALLBACK if m in freeft_modes]
    # first pass: melee modes whose retail name is a FreeFT attack mode of the weapon
    named = {}
    for i, m in enumerate(retail_modes):
        name = (m.get('Display Name') or '').lower()
        if mode_kind(m) not in ('ranged', 'throw') and name in free_melee and name not in used:
            named[i] = name
            used.add(name)
    used = set()
    for i, m in enumerate(retail_modes):
        kind = mode_kind(m)
        name = (m.get('Display Name') or '').lower()
        target = None
        if i in named:
            target = named[i]
        elif kind == 'ranged':
            target = 'burst' if is_burst_mode(m) else 'single'
            if target in used:
                target = 'burst' if target == 'single' else None
        elif kind == 'throw':
            target = 'throwing'
        else:
            cands = [x for x in free_melee if x not in used and x not in named.values()]
            for c in cands:
                if c == name:
                    target = c
                    break
            if target is None and cands:
                target = cands[0]
            if target is None:
                # Further retail melee modes (thrust + swing, cattle prod overload, jab, ...):
                # use a melee attack mode the weapon class has no animation for; the actor
                # plays the class's melee animation for it (ActorArmourProto::attackAnimId).
                alts = [x for x in ALT_MELEE_MODES if x not in used and x not in freeft_modes]
                if alts:
                    target = alts[0]
        if target is None or target in used:
            # Every FreeFT attack mode of its kind is taken (barnaky_gun: 6 retail modes, two
            # of them "single"). The mode is still written, in retail order, as a second entry
            # of the kind's attack mode, so the modes column holds all retail modes. It is
            # never selected (WeaponProto::findMode returns the first entry of an attack mode).
            dup = {'ranged': 'burst' if is_burst_mode(m) else 'single',
                   'throw': 'throwing'}.get(kind) or next(iter(free_melee), 'thrust')
            report.append('%s: retail mode %r has no free FreeFT attack mode, kept as an '
                          'unselectable %s entry' % (wid, m.get('Display Name'), dup))
            out.append((dup, m))
            continue
        used.add(target)
        out.append((target, m))
    return out


def mode_string(attack_mode, m):
    kind = mode_kind(m)
    # a missing field is the enum's default value 0 = 'H2H (Jab)' (only the punch jab modes)
    ap = AP_TYPES.get(m.get('Action Cost (type)')) or 'h2h_jab'
    rc = RANGE_CLASSES.get(m.get('Range Class'))
    if rc is None:
        rc = {'ranged': 'short_range', 'throw': 'thrown', 'melee': 'melee', 'h2h': 'hand2hand'}[kind]
    fields = [
        attack_mode,
        (m.get('Display Name') or '').replace('|', '/').replace(';', ','),
        rc,
        fmt(float(m['Maximum Range'])) if m.get('Maximum Range') else '',
        fmt(int(m.get('Ammo Usage', 1))),
        ap,
        '1' if m.get('Can Call Shot') else '0',
        fmt(float(m.get('Damage Multiplier', 1.0))),
        fmt(int(m.get('Critical Chance', 0))),
        SPREADS.get(m.get('Spread (Arc)'), 'straight'),
        m.get('Weapon Skill') or ('throwing' if kind == 'throw' else 'smallGuns'),
        fmt(float(m.get('KnockOver Multiplier', 1.0))),
        '1' if m.get('Destroy On Use') else '0',
    ]
    return '|'.join(fields)


class Generator:
    def __init__(self, args):
        self.ents = load_entities(args.entities)
        self.loc = load_locale(args.locale)
        self.sprites_dir = args.sprites
        self.races = args.races
        self.doc = fods.Document(args.fods)
        self.report = []
        self.by_sprite = {}
        for path, e in sorted(self.ents.items()):
            if 'Sprite' in e:
                self.by_sprite.setdefault(norm_sprite(e['Sprite']), []).append(path)
        impacts = self.doc.sheet('Impacts')
        projs = self.doc.sheet('Projectiles')
        self.impact_type = {i: impacts.get(i, 'damage_type') for i in impacts.order}
        self.proj_impact = {p: projs.get(p, 'impact_id') for p in projs.order}

    # -- helpers
    def match(self, sheet, rid, overrides, types):
        if rid in overrides:
            return overrides[rid]
        spr = norm_sprite(self.doc.sheet(sheet).get(rid, 'sprite_name'))
        if not spr:
            return None
        cands = [p for p in self.by_sprite.get(spr, []) if self.ents[p]['_type'] in types]
        canon = [p for p in cands if p.startswith(('weapons/', 'items/'))]
        cands = canon or cands
        if len(cands) > 1:
            self.report.append('%s: ambiguous sprite match %s, using %s' % (rid, cands, cands[0]))
        return cands[0] if cands else None

    def display_name(self, e):
        key = (e.get('Display Name') or '').lower()
        return self.loc.get(('name', key)), self.loc.get(('desc', key))

    def sprite_name(self, retail_sprite):
        """FreeFT sprite_name for a retail sprite path (resolved case-insensitively)."""
        rel = retail_sprite.replace('\\', '/')
        if rel.lower().startswith('sprites/'):
            rel = rel[len('sprites/'):]
        if rel.lower().endswith('.spr'):
            rel = rel[:-4]
        if self.sprites_dir and os.path.isdir(self.sprites_dir):
            cur = self.sprites_dir
            parts = rel.split('/')
            out = []
            for i, part in enumerate(parts):
                want = part + ('.sprite' if i == len(parts) - 1 else '')
                found = None
                if os.path.isdir(cur):
                    for f in os.listdir(cur):
                        if f.lower() == want.lower():
                            found = f
                            break
                if found is None:
                    return None
                out.append(found[:-7] if i == len(parts) - 1 else found)
                cur = os.path.join(cur, found)
            return '/'.join(out)
        return rel

    def set_name(self, sheet, rid, e):
        name, desc = self.display_name(e)
        if not name and not sheet.get(rid, 'name') and e.get('Sprite'):
            # No locale entry (some mission items): use the retail sprite file name
            name = os.path.splitext(os.path.basename(e['Sprite']))[0]
        if name:
            sheet.set(rid, 'name', name)
        if desc:
            sheet.set(rid, 'description', desc)

    # -- weapons
    def fill_weapon(self, rid, path):
        sh = self.doc.sheet('Weapons')
        e = self.ents[path]
        self.set_name(sh, rid, e)

        modes = modes_of(e)
        cur = set(sh.get(rid, 'attack_modes').split())
        retail_ranged = {('burst' if is_burst_mode(m) else 'single')
                         for m in modes if mode_kind(m) == 'ranged'}
        if retail_ranged:
            new_modes = retail_ranged | (cur - {'single', 'burst'})
        else:
            new_modes = cur
        order = ['single', 'burst', 'thrust', 'slash', 'swing', 'throwing', 'punch', 'kick']
        new_modes = [m for m in order if m in new_modes]
        sh.set(rid, 'attack_modes', ' '.join(new_modes))

        mapped = map_modes(modes, new_modes, self.report, rid)
        sh.set(rid, 'modes', ';'.join(mode_string(a, m) for a, m in mapped))
        extra = [a for a, _ in mapped if a not in new_modes]
        if extra:
            new_modes = [m for m in order if m in set(new_modes) | set(extra)]
            sh.set(rid, 'attack_modes', ' '.join(new_modes))

        mn, mx = e.get('Minimum Damage'), e.get('MaximumDamage')
        if mn is None:
            mn = 0
        if mx is None:
            mx = mn
        if mx > 0:
            sh.set(rid, 'min_dmg', fmt(max(mn, 0)))
            sh.set(rid, 'max_dmg', fmt(mx))
        else:
            self.report.append('%s: retail damage %s-%s, left FreeFT default' % (rid, mn, mx))

        # Melee weapons powered by cells (cattle prod, power fist, ripper) load them too
        # (retail `Magazine capacity` / `Type of ammo`; modes use `Ammo Usage`).
        cal = e.get('Type of ammo') if (retail_ranged or e.get('Magazine capacity')) else None
        if cal:
            cls = CALIBRES.get(cal)
            if cls:
                sh.set(rid, 'ammo_class_id', cls)
            else:
                self.report.append('%s: unknown calibre %r' % (rid, cal))
        if e.get('Magazine capacity') and sh.get(rid, 'ammo_class_id'):
            sh.set(rid, 'max_ammo', fmt(int(e['Magazine capacity'])))

        by_mode = dict(mapped)
        burst = by_mode.get('burst')
        sh.set(rid, 'burst_ammo', fmt(int(burst.get('Ammo Usage', 1))) if burst else
               (sh.get(rid, 'burst_ammo') and '1'))
        # primary: the first retail mode that is not a burst (retail Mode[0] order)
        primary = next((m for a, m in mapped if a != 'burst'), None)
        if primary:
            ap = AP_TYPES.get(primary.get('Action Cost (type)')) or default_ap(mode_kind(primary))
            sh.set(rid, 'ap_single', fmt(AP_COST[ap]))
        if burst:
            ap = AP_TYPES.get(burst.get('Action Cost (type)')) or 'ranged_burst'
            sh.set(rid, 'ap_burst', fmt(AP_COST[ap]))
        elif primary:
            sh.set(rid, 'ap_burst', sh.get(rid, 'ap_single'))

        req = attribs(e, 'Requirements')
        sh.set(rid, 'min_str', fmt(req.get(0, 1)))
        if e.get('ValueBase') is not None:
            sh.set(rid, 'cost', fmt(int(e['ValueBase'])))
            sh.set(rid, 'value', fmt(int(e['ValueBase'])))
        if e.get('Weight') is not None:
            sh.set(rid, 'weight', fmt(float(e['Weight'])))

        # damage type: retail base type, 'normal' maps to the impact's physical type
        imp = sh.get(rid, 'impact_id')
        proj = sh.get(rid, 'projectile_id')
        if proj:
            imp = self.proj_impact.get(proj, imp)
        ftype = self.impact_type.get(imp, '')
        base = e.get('Default Base Damage Type') or 'normal'
        if base == 'normal':
            dtype = '' if ftype in PHYSICAL_TYPES else ('bullet' if proj else 'bludgeoning')
        else:
            dtype = DAMAGE_TYPES[base]
            if dtype == ftype:
                dtype = ''
        sh.set(rid, 'damage_type', dtype)
        sp = e.get('Default Special Damage Type')
        sh.set(rid, 'special_damage', sp if sp in SPECIALS else '')
        sh.set(rid, 'weapon_perk', e.get('Weapon Perk') or 'none')
        sh.set(rid, 'pellets', '1')

    def add_weapon(self, rid, path):
        sh = self.doc.sheet('Weapons')
        e = self.ents[path]
        spr = self.sprite_name(e['Sprite'])
        if spr is None:
            self.report.append('%s: sprite %s not converted, proto not added' % (rid, e['Sprite']))
            return False
        sh.add_row(rid)
        modes = modes_of(e)
        kinds = [mode_kind(m) for m in modes]
        itype = e.get('Weapon Item Type') or e.get('Item Type')
        if 'throw' in kinds:
            cls = 'unarmed' if 'melee' not in kinds else 'knife'
        else:
            cls = ITEM_TYPE_CLASS.get(itype, 'pistol')
        base = e.get('Default Base Damage Type') or 'normal'
        sh.set(rid, 'sprite_name', spr)
        sh.set(rid, 'class_id', cls)
        amodes = []
        if 'ranged' in kinds or 'throw' in kinds:
            sh.set(rid, 'projectile_id', 'spear' if 'throw' in kinds and base == 'normal'
                   else PROJECTILE_BY_TYPE.get(base, 'bullet'))
        if 'ranged' in kinds:
            amodes.append('single')
        if 'throw' in kinds:
            amodes.append('throwing')
        if 'melee' in kinds:
            sh.set(rid, 'impact_id', 'knife_attack')
            amodes.append('slash')
        sh.set(rid, 'attack_modes', ' '.join(amodes))
        sh.set(rid, 'damage_mod', '1')
        sh.set(rid, 'accuracy', '50')
        snd = (e.get('Sound Type') or '').lower()
        sounds = os.path.join(os.path.dirname(self.sprites_dir), 'sounds') if self.sprites_dir else ''
        has_snd = snd and os.path.isdir(sounds) and any(
            f.lower().startswith(snd) for f in os.listdir(sounds))
        sh.set(rid, 'sound_prefix', snd if has_snd else DEFAULT_SOUND.get(cls, 'pistollight'))
        return True

    def weapons(self):
        sh = self.doc.sheet('Weapons')
        for rid, path in NEW_WEAPONS.items():
            if rid not in sh.rows and not self.add_weapon(rid, path):
                continue
            WEAPON_MAP.setdefault(rid, path)
        # attack setup FreeFT can animate, copied from an existing proto of the same kind
        for rid, donor in ATTACK_TEMPLATE.items():
            if rid in sh.rows:
                for col in ('class_id', 'attack_modes', 'impact_id', 'projectile_id', 'sound_prefix'):
                    sh.set(rid, col, sh.get(donor, col))
        for rid, (path, donor) in INNATE_WEAPONS.items():
            if rid not in sh.rows:
                sh.add_row(rid)
                for col in sh.columns:
                    if col not in ('id', 'name', 'description'):
                        sh.set(rid, col, sh.get(donor, col))
            sh.set(rid, 'lootable', '0')
            sh.set(rid, 'cost', '0')
            WEAPON_MAP.setdefault(rid, path)
        filled = 0
        for rid in list(sh.order):
            if rid.startswith('_'):
                continue
            path = self.match('Weapons', rid, WEAPON_MAP, ('Weapon',))
            if not path:
                if rid not in WEAPON_MAP:
                    self.report.append('weapon %s: no retail entity' % rid)
                continue
            self.fill_weapon(rid, path)
            filled += 1
        # Retail robots carry no ammo for their innate guns (Hand1 has no Ammo, inventories rarely
        # hold any): innate weapons fire without ammo (calibre kept in the description only).
        for rid in INNATE_WEAPONS:
            if rid in sh.rows:
                sh.set(rid, 'ammo_class_id', '')
                # retail hand-to-hand modes (Barnaky's hammer punch / shred) need a melee impact
                modes = (sh.get(rid, 'attack_modes') or '').split()
                if not sh.get(rid, 'impact_id') and ('thrust' in modes or 'slash' in modes):
                    sh.set(rid, 'impact_id', 'punch_attack')
        self.report.append('weapons filled from retail: %d' % filled)

    # -- ammo
    def fill_ammo(self, rid, path):
        sh = self.doc.sheet('Ammo')
        e = self.ents[path]
        self.set_name(sh, rid, e)
        variant = e.get('Ammo Variant')
        dmg, arm = AMMO_VARIANTS[variant]
        sh.set(rid, 'damage_mod', fmt(dmg))
        sh.set(rid, 'dmg_mult', fmt(dmg))
        sh.set(rid, 'armour_mult', fmt(arm))
        sh.set(rid, 'dr_mod', '0')
        cal = e.get('Ammo Type') or ('2mm EC' if 'ammo2mmEC' in path else None)
        if cal in CALIBRES:
            sh.set(rid, 'class_id', CALIBRES[cal])
        base = e.get('Base Damage Type')
        sh.set(rid, 'damage_type', DAMAGE_TYPES.get(base, '') if base else '')
        sp = e.get('Special Damage Type')
        sh.set(rid, 'special_damage', sp if sp in SPECIALS else '')
        if e.get('ValueBase') is not None:
            sh.set(rid, 'cost', fmt(int(e['ValueBase'])))
            sh.set(rid, 'value', fmt(int(e['ValueBase'])))
        if e.get('Weight') is not None:
            sh.set(rid, 'weight', fmt(float(e['Weight'])))
        sh.set(rid, 'box_count', fmt(int(e.get('Count', 1))))

    def ammo(self):
        sh = self.doc.sheet('Ammo')
        for rid, path in NEW_AMMO.items():
            if rid not in sh.rows:
                e = self.ents[path]
                spr = self.sprite_name(e['Sprite'])
                if spr is None:
                    self.report.append('%s: sprite not converted' % rid)
                    continue
                sh.add_row(rid)
                sh.set(rid, 'sprite_name', spr)
            AMMO_MAP.setdefault(rid, path)
        for rid in list(sh.order):
            if rid.startswith('_'):
                continue
            path = self.match('Ammo', rid, AMMO_MAP, ('Ammo',))
            if path:
                self.fill_ammo(rid, path)
            elif rid in AMMO_EXTRA_VARIANT:
                dmg, arm = AMMO_VARIANTS[AMMO_EXTRA_VARIANT[rid]]
                sh.set(rid, 'damage_mod', fmt(dmg))
                sh.set(rid, 'dmg_mult', fmt(dmg))
                sh.set(rid, 'armour_mult', fmt(arm))
                sh.set(rid, 'dr_mod', '0')
            else:
                self.report.append('ammo %s: no retail entity' % rid)

    # -- armour
    def fill_armour(self, rid, path):
        sh = self.doc.sheet('Armours')
        e = self.ents[path]
        self.set_name(sh, rid, e)
        eff = attribs(e, 'Effect')
        sh.set(rid, 'armor_class', fmt(eff.get(23, 0)))
        # FreeFT-only knobs: retail armour has no melee damage multiplier (Power armour gives
        # STR instead); damage_resistance is only shown in the item description
        sh.set(rid, 'melee_mod', '1')
        sh.set(rid, 'damage_resistance', fmt(eff.get(DR_IDX['normal'], 0) / 100.0))
        # FreeFT slots: normal, laser(=energy), fire, plasma(=fire: retail plasma is fire),
        # explosive, electric, emp(=electrical), gas
        slots = [('normal', 'normal'), ('laser', 'energy'), ('fire', 'fire'), ('plasma', 'fire'),
                 ('explosive', 'explode'), ('electric', 'electrical'), ('emp', 'electrical'),
                 ('gas', 'gas')]
        for fslot, rtype in slots:
            sh.set(rid, 'dt_' + fslot, fmt(eff.get(DT_IDX[rtype], 0)))
            sh.set(rid, 'dr_' + fslot, fmt(eff.get(DR_IDX[rtype], 0) / 100.0))
        effects = []
        for idx in sorted(eff):
            if idx in (23,) or 26 <= idx <= 37:
                continue
            name = ATTRIB_NAMES.get(idx)
            if name is None:
                self.report.append('%s: unknown armour effect attrib %d=%d' % (rid, idx, eff[idx]))
                continue
            effects.append('%s:%d' % (name, eff[idx]))
        sh.set(rid, 'effects', ' '.join(effects))
        req = attribs(e, 'Requirements')
        sh.set(rid, 'min_str', fmt(req.get(0, 0)) if req.get(0) else '')
        if e.get('ValueBase') is not None:
            sh.set(rid, 'cost', fmt(int(e['ValueBase'])))
            sh.set(rid, 'value', fmt(int(e['ValueBase'])))
        if e.get('Weight') is not None:
            sh.set(rid, 'weight', fmt(float(e['Weight'])))

    def armours(self):
        sh = self.doc.sheet('Armours')
        for rid, (path, donor) in NEW_ARMOUR.items():
            if rid not in sh.rows:
                sh.add_row(rid)
                for col in sh.columns:
                    if col not in ('id', 'name', 'description'):
                        sh.set(rid, col, sh.get(donor, col))
                if rid in NEW_ARMOUR_SPRITE:
                    sh.set(rid, 'sprite_name', NEW_ARMOUR_SPRITE[rid])
            ARMOUR_MAP.setdefault(rid, path)
        for rid in list(sh.order):
            if rid.startswith('_'):
                continue
            path = self.match('Armours', rid, ARMOUR_MAP, ('Armour',))
            if path:
                self.fill_armour(rid, path)
            else:
                self.report.append('armour %s: no retail entity' % rid)

    # -- other items (consumables, tools, books, keys, explosives)
    def stage_status(self, e, key):
        st = e.get(key)
        if isinstance(st, str):
            try:
                st = ast.literal_eval(st)
            except (ValueError, SyntaxError):
                st = {}
        if not isinstance(st, dict):
            return {}
        return {k: int(v) for k, v in st.items() if k in STATUS_NAMES and v}

    def fill_other(self, rid, path):
        sh = self.doc.sheet('Other_items')
        e = self.ents[path]
        self.set_name(sh, rid, e)
        if e.get('ValueBase') is not None:
            sh.set(rid, 'value', fmt(int(e['ValueBase'])))
        if e.get('Weight') is not None:
            sh.set(rid, 'weight', fmt(float(e['Weight'])))
        t = e['_type']
        cat = {'Consumable': e.get('Category') or ('drink' if '/Drinks/' in path else 'drug'),
               'SkillConsumable': 'skill_tool', 'Lockpick': 'lockpick', 'Book': 'book',
               'Keys': 'key', 'Holodisk': 'holodisk', 'Trap': 'trap', 'Weapon': 'thrown',
               'TrapTrigger': 'detonator'}.get(t, 'misc')
        if t == 'GenericItem':
            cat = ('key' if '/Keys/' in path else 'holodisk' if '/Holodisk/' in path else
                   'money' if '/Money/' in path else 'quest' if path.startswith('Special/') else 'misc')
        sh.set(rid, 'category', cat)

        if t == 'Consumable':
            mn, mx = e.get('Minimum'), e.get('Maximum')
            attr = e.get('Effected Attribute') or 'hitPoints'
            sh.set(rid, 'instant', '%s:%d:%d' % (attr, mn or 0, mx if mx is not None else (mn or 0))
                   if (mn or mx) else '')
            total = {}
            stages = []
            for i, (eff, status) in enumerate((('Primary Effect', 'Primary Status Effect'),
                                                ('Secondary Effect', 'Secondary Status Effect'),
                                                ('Final Effect', 'Final Status Effect'))):
                if e.get('Effect[%d] Enabled' % i, True) is False:
                    stages.append('')
                    continue
                stat = self.stage_status(e, status)
                for k, v in stat.items():
                    total[k] = total.get(k, 0) + v
                atr = attribs(e, eff)
                dur = '%s%s' % (e.get('Effect[%d] Duration' % i, 1),
                                (e.get('Effect[%d] Duration Type' % i) or 'Minutes')[0].lower())
                stages.append('%s|%s|%s' % (
                    dur, ' '.join('%s:%d' % (ATTRIB_NAMES.get(k, 'attr%d' % k), v)
                                  for k, v in sorted(atr.items())),
                    ' '.join('%s:%d' % kv for kv in sorted(stat.items()))))
            sh.set(rid, 'status_effects', ' '.join('%s:%d' % kv for kv in sorted(total.items())))
            sh.set(rid, 'stages', ';'.join(stages) if any(stages) else '')
            if e.get('Addiction Enabled', True) is not False and e.get('ChanceOfAddiction'):
                add = attribs(e, 'Addiction Effect')
                sh.set(rid, 'addiction', '%d|%s%s|%s' % (
                    e['ChanceOfAddiction'], e.get('Addiction Duration', 1),
                    (e.get('Addiction Duration Type') or 'Minutes')[0].lower(),
                    ' '.join('%s:%d' % (ATTRIB_NAMES.get(k, 'attr%d' % k), v)
                             for k, v in sorted(add.items()))))
            else:
                sh.set(rid, 'addiction', '')
            sh.set(rid, 'overdose', fmt(e.get('Overdose Points', '')))
        if t == 'Book':
            sh.set(rid, 'book_skill', e.get('Skill Effected') or 'smallGuns')
        if t == 'Trap':
            self.fill_trap(sh, rid, e)
        if t in ('Lockpick', 'SkillConsumable'):
            eff = attribs(e, 'Effect')
            sh.set(rid, 'skill_bonus', ' '.join('%s:%d' % (ATTRIB_NAMES[k], v)
                                                for k, v in sorted(eff.items()) if k in ATTRIB_NAMES))
            sh.set(rid, 'skill_use', e.get('skillType', ''))
            sh.set(rid, 'uses', fmt(e.get('Number of uses', '')))

    def fill_trap(self, sh, rid, e):
        """Retail Trap entity: kind, damage, radius (tiles), ammo variant, disarm difficulty,
        timer (ms; retail timer mines are set by the player, Detonation TimeLo when given)."""
        kind = (e.get('Trap Type') or e.get('Item Type') or '').lower()
        kind = {'pressure mine': 'pressure', 'timer mine': 'timer', 'trigger mine': 'trigger',
                'item trap': 'item',
                # retail Beacon (mission 24 fire-support strike, RetailTrapKind::beacon)
                'beacon': 'beacon'}.get(kind, 'pressure')
        sh.set(rid, 'trap_kind', kind)
        mn, mx = e.get('Min Damage'), e.get('Max Damage')
        sh.set(rid, 'trap_damage', '%d:%d' % (mn or 0, mx if mx is not None else (mn or 0))
               if (mn or mx) else '')
        base = e.get('Damage Base Type') or 'normal'
        sh.set(rid, 'trap_damage_type', DAMAGE_TYPES.get(base, 'explosive' if base == 'normal'
                                                          else ''))
        sp = e.get('Damage Special Type')
        sh.set(rid, 'trap_special', sp if sp in SPECIALS else '')
        sh.set(rid, 'trap_radius', fmt(float(e.get('Damage Radius') or 0)))
        dmg, arm = AMMO_VARIANTS[e.get('Ammo Variant')]
        sh.set(rid, 'trap_variant', '%s:%s' % (fmt(dmg), fmt(arm)))
        sh.set(rid, 'trap_difficulty', fmt(e.get('Difficulty', '')))
        lo = e.get('Detonation TimeLo')
        sh.set(rid, 'trap_timer', fmt(lo) if lo and lo > 0 else '')

    def others(self):
        sh = self.doc.sheet('Other_items')
        for rid, path in NEW_OTHER.items():
            if rid not in sh.rows:
                spr = self.sprite_name(self.ents[path]['Sprite'])
                if spr is None:
                    self.report.append('%s: sprite not converted' % rid)
                    continue
                sh.add_row(rid)
                sh.set(rid, 'sprite_name', spr)
                sh.set(rid, 'weight', '0.1')
            OTHER_MAP.setdefault(rid, path)
        types = ('Consumable', 'SkillConsumable', 'Lockpick', 'Book', 'Keys', 'Holodisk',
                 'GenericItem', 'Trap', 'Weapon', 'TrapTrigger')
        for rid in list(sh.order):
            if rid.startswith('_'):
                continue
            path = self.match('Other_items', rid, OTHER_MAP, types)
            if path:
                self.fill_other(rid, path)
            elif rid not in OTHER_MAP:
                self.report.append('other %s: no retail entity' % rid)

    # -- natural attacks
    def natural_proto(self, rid, template, path, req=None):
        sh = self.doc.sheet('Weapons')
        if rid not in sh.rows:
            sh.add_row(rid)
        for col in ('class_id', 'impact_id', 'attack_modes', 'sound_prefix', 'damage_mod'):
            sh.set(rid, col, sh.get(template, col))
        sh.set(rid, 'attack_modes', sh.get(template, 'attack_modes'))
        self.fill_weapon(rid, path)
        sh.set(rid, 'unarmed_req', '|'.join(str(v) for v in req) if req else '')

    def natural(self, races_path):
        text = open(races_path, encoding='latin-1').read()

        def str_list(name):
            body = re.search(name + r'\s*=\s*\{(.*?)\}', text, re.S).group(1)
            body = re.sub(r'//[^\n]*', '', body)
            return re.findall(r'"([^"]*)"', body)   # commas are optional separators

        def table(name):
            body = re.search(name + r'\s*=\s*\{(.*?)\n\}', text, re.S).group(1)
            rows = []
            for line in body.splitlines():
                line = line.split('//')[0]
                m = re.match(r'\s*\{([^}]*)\}', line)
                if m:
                    rows.append([int(v) for v in re.split(r'[,\s]+', m.group(1)) if v])
            return rows

        ents = {'punch': str_list('punch_entities'), 'kick': str_list('kick_entities')}
        tables = {'punch': table('punch_table'), 'kick': table('kick_table')}
        folder = {'punch': 'Punches', 'kick': 'Kicks'}
        sh = self.doc.sheet('Weapons')

        def ent_path(kind, idx):
            name = ents[kind][idx]
            for k in (kind, 'kick' if kind == 'punch' else 'punch'):
                for p in self.ents:
                    if p.lower() == ('weapons/%s/%s.ent' % (folder[k], name)).lower():
                        return p
            return None

        count = 0
        # humanoid progression: _punch_v0.._punch_v7, _kick_v1.._kick_v7
        for kind, template in (('punch', '_punch_light'), ('kick', '_kick_light')):
            for race, idx, level, unarmed, st, ag in tables[kind]:
                if race != PROGRESSION_RACE:
                    continue
                path = ent_path(kind, idx)
                self.natural_proto('_%s_v%d' % (kind, idx), template, path, (level, unarmed, st, ag))
                count += 1

        # fixed natural attacks of creatures and robots
        actors = self.doc.sheet('Actors')
        for aid, race in ACTOR_RACE.items():
            if aid not in actors.rows:
                self.report.append('natural: actor %s not in Actors sheet' % aid)
                continue
            for kind in ('punch', 'kick'):
                rows = [r for r in tables[kind] if r[0] == race]
                path = ent_path(kind, rows[0][1]) if rows else None
                if not path:
                    continue
                kinds = {mode_kind(m) for m in modes_of(self.ents[path])}
                if kinds & {'ranged', 'throw'}:
                    self.report.append('natural: %s %s %s is a ranged innate weapon, kept FreeFT %s'
                                       % (aid, kind, path, actors.get(aid, kind + '_weapon')))
                    continue
                col = kind + '_weapon'
                cur = actors.get(aid, col)
                template = cur if not cur.startswith('_nat_') else sh.get(cur, 'template')
                rid = '_nat_%s_%s' % (kind, os.path.splitext(os.path.basename(path))[0].lower())
                if rid not in sh.rows or not sh.get(rid, 'template'):
                    self.natural_proto(rid, template, path)
                    sh.set(rid, 'template', template)
                    count += 1
                actors.set(aid, col, rid)
        self.report.append('natural attack protos: %d' % count)

    def run(self):
        self.weapons()
        self.natural(self.races)
        self.ammo()
        self.armours()
        self.others()
        self.doc.save()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--entities', default=DEF_ENTITIES)
    ap.add_argument('--locale', default=DEF_LOCALE)
    ap.add_argument('--sprites', default=DEF_SPRITES)
    ap.add_argument('--races', default=DEF_RACES)
    ap.add_argument('--fods', default=os.path.join(ROOT, 'data', 'tables.fods'))
    ap.add_argument('-q', '--quiet', action='store_true')
    args = ap.parse_args()
    gen = Generator(args)
    gen.run()
    if not args.quiet:
        for line in gen.report:
            print(line)


if __name__ == '__main__':
    main()
