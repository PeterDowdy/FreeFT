#!/usr/bin/env python3
# Copyright (C) 2026 Peter Dowdy
# This file is part of FreeFT. See license.txt for details.
"""Add the retail actor protos and actor / armour combos FreeFT lacked to data/tables.fods.

1. Actors: retail "Actor" entities whose sprite is a unique mission / encounter sprite
   (sprites/items/Mission Specific/..., Tileset Sprites/...). The sprites are converted by
   `convert all` with the other spr-*.bos sprites; src/game/retail_entities.cpp maps the
   retail sprite to these protos. hit_points is the entity's "Current Attributes" hitPoints.

2. Actor_armours: the sprite a body shows in a given armour, from BOS.exe 0x628980 (the
   sprite-name builder; race = tables/races.txt Race, armour = the armour's "Item Type"):
   - race BOS / Tribal / Raider / Reaver:
       Leather, Metal, Raider, Reaver -> sprites/characters/<type><Male|Female>.spr
       Environmental, Power           -> sprites/characters/<type>.spr (unisex)
       Brahmin                        -> sprites/critters/TwoHeadedBrahmin.spr
   - race Ghoul: Ghoul -> GhoulArmour, Environmental -> Environmental, Power -> Power,
     any other armour -> Ghoul (the body)
   - race Mutant: Mutant -> MutantArmour, any other armour -> Mutant (the body)
   Only the combos whose armour the builder names for the race get a row (plus the existing
   mutant:diablo_plate); retail's equip rules beyond the sprite builder are not traced.
   - every other race keeps its own sprite whatever it wears.
   Mk II armours have the same Item Type as Mk I; Tesla Armour is "Metal",
   DevilThorn Coat (diablo_plate) is "Metal", Brahmin Armour is "Brahmin".

The script is idempotent. Usage: gen_actor_protos.py [--fods PATH]
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fods  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))

MS = 'items/mission specific/'
HUMAN = ('3.5 6 10 25', '0', '1', '_punch_light', '_kick_light')
OBJECT = ('3.5 6 10 25', '0', '0', '_punch_light', '_kick_light')
BRAHMIN = ('8 8 10 16', '1', '1', '_nat_punch_brahmintrample', '_nat_kick_brahmingore')
# id: (sprite_name, (speeds, is_heavy, is_alive, punch, kick), hit_points, sound_prefix, description)
ACTORS = {
    # mission23 Kerr (Special/Mission23/mis23_merchant.ent)
    'wounded_merchant': (MS + 'Mission23/Wounded Merchant', HUMAN, 22, 'normalm', 'Wounded merchant'),
    # mission10 (Special/Mission10/mis10_freak.ent, race GunTurret01)
    'mutant_test_subject': (MS + 'Mission10/Super Mutant Test Subject',
                            ('3.5 6 10 25', '1', '1', '_punch_heavy', '_kick_heavy'), 45, 'mutantm',
                            'Super mutant test subject'),
    # mission16 (Special/Mission16/mis16_CrushedRobot.ent)
    'crushed_robot': (MS + 'Mission16/CrushedRobot', OBJECT, 35, 'rbtpac', 'Crushed robot'),
    # mission21 / mission22 / mission24 terminals (mis21_Terminal, mis22_Terminal, mis24_Terminal)
    'cryomed_terminal_sw': ('Tileset Sprites/Robotic/CryoMed Monitor 02 SW', OBJECT, 1200, 'normalm',
                            'Computer terminal'),
    'cryomed_terminal_se': ('Tileset Sprites/Robotic/CryoMed Monitor 02 SE', OBJECT, 1000, 'normalm',
                            'Computer terminal'),
    'terminal': (MS + 'Mission24/Terminal', OBJECT, 1200, 'normalm', 'Computer terminal'),
    # mission26 (mis26_Brain01..08, mis26_CalcConsole)
    'brain_jar': (MS + 'Mission25/BrainJarSW', OBJECT, 35, 'brain', 'Brain in a jar'),
    'calculator_console': (MS + 'Mission25/Calculator Console', OBJECT, 1000, 'normalm', 'Calculator console'),
    # random encounters
    'morte': (MS + 'Random Encounters/Morte', HUMAN, 33, 'normalm', 'Morte'),  # z02_Morte
    'brahminator': (MS + 'Random Encounters/Brahminator', BRAHMIN, 205, 'brahmin', 'B-1000'),  # z11_brahminator
    'brahmin_terminator': (MS + 'Random Encounters/BrahminTerminator', BRAHMIN, 999, 'brahmin',
                           'B-1000'),  # NEWz11_brahminator
    'phil': (MS + 'Random Encounters/Phil', HUMAN, 30, 'normalm', 'Phil'),  # z14_Phil
    'brahmin_ghost': (MS + 'Random Encounters/BrahminGhost', BRAHMIN, 40, 'brahmin', 'Brahmin ghost'),  # z20_Ghost
}

# FreeFT armour proto -> retail Item Type
ARMOUR_TYPE = {
    'leather_armour': 'Leather', 'leather_armour_mk2': 'Leather',
    'metal_armour': 'Metal', 'metal_armour_mk2': 'Metal', 'tesla_armour': 'Metal',
    'environmental_armour': 'Environmental', 'environmental_armour_mk2': 'Environmental',
    'power_armour': 'Power', 'power_armour_mk2': 'Power',
    'raider_armour': 'Raider', 'raider_armour_mk2': 'Raider',
    'reaver_armour': 'Reaver', 'reaver_armour_mk2': 'Reaver',
    'ghoul_armour': 'Ghoul', 'ghoul_armour_mk2': 'Ghoul',
    'mutant_armour': 'Mutant', 'mutant_armour_mk2': 'Mutant',
    'diablo_plate': 'Metal',
    'brahmin_armour': 'Brahmin',
}
# FreeFT body proto -> (retail race group, gender)
BODIES = {
    'male': ('human', 'Male'), 'female': ('human', 'Female'),
    'raider_male': ('human', 'Male'), 'raider_female': ('human', 'Female'),
    'reaver_male': ('human', 'Male'), 'reaver_female': ('human', 'Female'),
    'ghoul': ('ghoul', None), 'mutant': ('mutant', None),
}


def armour_sprite(body, armour):
    """Sprite of BOS.exe 0x628980 for a body in an armour, or None (body keeps its sprite)."""
    race, gender = BODIES[body]
    kind = ARMOUR_TYPE[armour]
    if race == 'human':
        if kind in ('Leather', 'Metal', 'Raider', 'Reaver'):
            return 'characters/%s%s' % (kind, gender)
        if kind in ('Environmental', 'Power'):
            return 'characters/' + kind
        if kind == 'Brahmin':
            return 'critters/TwoHeadedBrahmin'
        return None
    if race == 'ghoul':
        if kind == 'Ghoul':
            return 'characters/GhoulArmour'
        if kind in ('Environmental', 'Power'):
            return 'characters/' + kind
        return None
    if race == 'mutant':
        if kind == 'Mutant':
            return 'characters/MutantArmour'
        # Mutants "cannot wear human armour" (locale race.txt desc_Mutant); the existing
        # mutant:diablo_plate row (a "Metal" item) gets the body sprite the builder returns
        if armour == 'diablo_plate':
            return 'characters/Mutant'
        return None
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--fods', default=os.path.join(ROOT, 'data', 'tables.fods'))
    args = ap.parse_args()
    doc = fods.Document(args.fods)

    actors = doc.sheet('Actors')
    for rid, (sprite, (speeds, heavy, alive, punch, kick), hp, sound, desc) in ACTORS.items():
        actors.add_row(rid)
        for col, val in (('sprite_name', sprite), ('speeds', speeds), ('is_heavy', heavy),
                         ('is_alive', alive), ('punch_weapon', punch), ('kick_weapon', kick),
                         ('hit_points', str(hp)), ('sound_prefix', sound), ('description', desc)):
            actors.set(rid, col, val)

    combos = doc.sheet('Actor_armours')
    armours = doc.sheet('Armours')
    added = 0
    for body in BODIES:
        for armour in ARMOUR_TYPE:
            if armour not in armours.rows:
                continue
            sprite = armour_sprite(body, armour)
            rid = '%s:%s' % (body, armour)
            if sprite is None:
                continue
            if combos.add_row(rid):
                added += 1
            combos.set(rid, 'sprite_name', sprite)
            combos.set(rid, 'armour_id', armour)
            combos.set(rid, 'actor_id', body)
    doc.save()
    print('Actor_armours rows added: %d' % added)


if __name__ == '__main__':
    main()
