#!/usr/bin/env python3
# Copyright (C) 2026 Peter Dowdy
# This file is part of FreeFT. See license.txt for details.
"""Generate src/game/retail_item_map.h: retail Fallout Tactics item entity -> FreeFT item proto.

Matching order for every retail item .ent (entities.jsonl, classes Weapon/Ammo/Armour/...):
  1. explicit OVERRIDES below (retail file basename),
  2. FreeFT proto of the matching type whose sprite_name equals the retail Sprite,
  3. keyword fallback (port of the old mapRetailItemToSpec) restricted to protos of the matching type,
  4. otherwise the item is not converted (listed in the report).
Usage: gen_retail_item_map.py ENTITIES_JSONL TABLES_FODS OUT_H
"""
import json, sys, re, os
import xml.etree.ElementTree as ET

T = '{urn:oasis:names:tc:opendocument:xmlns:table:1.0}'
TX = '{urn:oasis:names:tc:opendocument:xmlns:text:1.0}'
O = '{urn:oasis:names:tc:opendocument:xmlns:office:1.0}'

def read_fods(path):
    sheets = {}
    for tb in ET.parse(path).iter(T + 'table'):
        rows = []
        for r in tb.iter(T + 'table-row'):
            row = []
            for c in r:
                if c.tag not in (T + 'table-cell', T + 'covered-table-cell'):
                    continue
                n = min(int(c.get(T + 'number-columns-repeated', '1')), 40)
                v = c.get(O + 'value') or '\n'.join(''.join(p.itertext()) for p in c.findall(TX + 'p'))
                row += [v] * n
            while row and row[-1] == '':
                row.pop()
            if row:
                rows.append(row)
        if rows:
            h = rows[0]
            sheets[tb.get(T + 'name')] = {r[0]: dict(zip(h, r + [''] * len(h))) for r in rows[1:]}
    return sheets

CLASS_TYPE = {'Weapon': 'weapon', 'Ammo': 'ammo', 'Armour': 'armour'}
ITEM_CLASSES = ['Weapon', 'Ammo', 'Armour', 'Consumable', 'SkillConsumable', 'Lockpick', 'Book',
                'GenericItem', 'Keys', 'Holodisk', 'Trap', 'Collectable', 'Geiger', 'RepairObject',
                'TrapTrigger']

# Retail file basename (lower case, no .ent) -> (proto_type, proto_id). Used where neither the sprite
# nor the file name identifies the FreeFT proto. Keep minimal: every entry is a retail identity fact.
OVERRIDES = {
    # BoS armours: retail names are bos<Kind>[2]; the trailing 2 is Mark II.
    'bosleather': ('armour', 'leather_armour'), 'bosleather2': ('armour', 'leather_armour_mk2'),
    'bosmetal': ('armour', 'metal_armour'), 'bosmetal2': ('armour', 'metal_armour_mk2'),
    'bospower': ('armour', 'power_armour'), 'bospower2': ('armour', 'power_armour_mk2'),
    'bosenviro': ('armour', 'environmental_armour'), 'bosenviro2': ('armour', 'environmental_armour_mk2'),
    'bostesla': ('armour', 'tesla_armour'),
    'raiderarmor': ('armour', 'raider_armour'), 'raiderarmor2': ('armour', 'raider_armour_mk2'),
    'reaverarmor': ('armour', 'reaver_armour'), 'reaverarmor2': ('armour', 'reaver_armour_mk2'),
    'mutantarmor': ('armour', 'mutant_armour'), 'mutantarmor2': ('armour', 'mutant_armour_mk2'),
    'ghoularmor': ('armour', 'ghoul_armour'), 'ghoularmor2': ('armour', 'ghoul_armour_mk2'),
    # Same retail weapon, FreeFT sprite folder differs (Rifles vs SMGs).
    'grenadelauncher': ('weapon', 'm79_grenade_launcher'),
    # Innate (non-lootable) robot guns: protos with retail stats and lootable = 0.
    'robotlaser': ('weapon', 'robot_laser'), 'mis05_robotlaser': ('weapon', 'robot_laser_m05'),
    'robotgattlinglaser': ('weapon', 'robot_gatling_laser'), 'robotsmg': ('weapon', 'robot_smg'),
    'robotrifle': ('weapon', 'robot_rifle'), 'robotheavy': ('weapon', 'robot_heavy'),
    'robotminigun': ('weapon', 'robot_minigun'), 'robotrocket': ('weapon', 'robot_rocket'),
    'robotminirocket': ('weapon', 'robot_mini_rocket'), 'robotflamer': ('weapon', 'robot_flamer'),
    'robotgrenlauncher': ('weapon', 'robot_grenade_launcher'),
    'mis26_uberweapon': ('weapon', 'barnaky_gun'),
    # Same retail trap as the generic small anti-tank mine (mission04 variant)
    'smallmine_dissarm_hard': ('other', 'landmine'),
    # Mission05 fusion batteries (generic FreeFT proto on the multiplayer copy of the sprite)
    'powercell': ('other', 'fusion_battery'), 'mis05_powercell': ('other', 'fusion_battery'),
    'mis05_elder_powercell': ('other', 'fusion_battery'),
}
# Retail sprite -> proto where several retail items share one sprite and the first entity would
# win: diabloPlate (the DevilThorn Coat) reuses the SuperMutant MkII armour sprite, whose own
# item is mutantArmor2.
SPRITE_OVERRIDES = {
    'armour/supermutant mkii armour': ('armour', 'mutant_armour_mk2'),
}
# Comments written after a file row (retail display names that differ from the file name).
ROW_COMMENTS = {
    'diabloplate': 'DevilThorn Coat',
}
# Retail holodisks (holo<N><quality>, mission holodisks) share FreeFT's single holodisk proto.
HOLODISK = ('other', 'quest_holodisk')

def keyword(norm):
    """Port of the old keyword matcher (only used when no sprite match exists)."""
    has = lambda s: s in norm
    if has('ultra') and has('stim'): return ('other', 'ultra_stimpak')
    if has('super') and has('stim'): return ('other', 'super_stimpak')
    if has('stim'): return ('other', 'stimpak')
    if has('radx') or has('rad_x') or has('rad-x'): return ('other', 'rad_x')
    if has('radaway'): return ('other', 'rad_away')
    if has('antidote'): return ('other', 'antidote')
    if has('buffout'): return ('other', 'buffout')
    if has('mentats'): return ('other', 'mentats')
    if has('psycho'): return ('other', 'psycho')
    if has('voodoo'): return ('other', 'voodoo')
    if has('healing') and has('powder'): return ('other', 'healing_powder')
    if has('afterburner'): return ('other', 'afterburner_gum')
    if has('nuka'): return ('other', 'nuka_cola')
    if has('beer'): return ('other', 'beer')
    if has('booze'): return ('other', 'booze')
    if has('scrip'): return ('other', 'brotherhood_scrip')
    if has('lockpick') and (has('elec') or has('electronic')):
        return ('other', 'electronic_lockpick_mk2' if norm.endswith('2') else 'electronic_lockpick')
    if has('lockpick'): return ('other', 'lockpick')
    if has('super') and has('tool'): return ('other', 'super_tool_kit')
    if has('toolkit') or has('tool_kit'): return ('other', 'tool_kit')
    if has('doctor'): return ('other', 'doctors_bag')
    if has('first') and has('aid'): return ('other', 'first_aid_kit')
    if has('fieldmedic') or (has('field') and has('medic')): return ('other', 'field_medic_kit')
    if has('paramedic'): return ('other', 'paramedic_bag')
    return None

def main():
    ents_path, fods_path, out_path = sys.argv[1:4]
    ents = [json.loads(l) for l in open(ents_path)]
    sh = read_fods(fods_path)
    tabs = {'weapon': sh['Weapons'], 'ammo': sh['Ammo'], 'armour': sh['Armours'], 'other': sh['Other_items']}
    spr = {}
    for t, tab in tabs.items():
        for k, r in tab.items():
            s = r.get('sprite_name', '').lower()
            if s and not k.startswith('_'):
                spr.setdefault(s, []).append((t, k))
    rows, report = {}, []
    sprite_rows = {}
    for e in ents:
        cls = e['_type']
        if cls not in ITEM_CLASSES:
            continue
        base = os.path.basename(e['_path'].replace('\\', '/')).lower()
        base = base[:-4] if base.endswith('.ent') else base
        s = e.get('Sprite', '').lower().replace('\\', '/')
        s = s[len('sprites/'):] if s.startswith('sprites/') else s
        s = s[:-4] if s.endswith('.spr') else s
        want = CLASS_TYPE.get(cls)
        res, how = None, ''
        if base in OVERRIDES:
            res, how = OVERRIDES[base], 'override'
        if not res:
            allc = spr.get(s, [])
            # Prefer the FreeFT sheet that matches the retail class; FreeFT keeps some thrown
            # weapons (molotov, flash grenade) in Other_items, so fall back to any sheet.
            cands = [c for c in allc if c[0] == (want or 'other')] or allc
            if cands:
                kw = keyword(base)
                # Several FreeFT protos share a sprite: prefer the keyword match, then the proto
                # whose id tokens occur in the retail file name (ammo50CalDU -> 50_du).
                score = lambda c: sum(1 for t in c[1].split('_') if t and t in base)
                res = kw if kw in cands else max(cands, key=score)
                how = 'sprite' if len(cands) == 1 else 'sprite*%d' % len(cands)
        if not res and (cls == 'Holodisk' or s.startswith('items/holodisks/')):
            res, how = HOLODISK, 'holodisk'
        if not res:
            kw = keyword(base)
            if kw and kw[1] in tabs[kw[0]] and (want is None or kw[0] == want):
                res, how = kw, 'keyword'
        report.append((cls, base, e.get('Display Name', ''), s, res, how))
        if res and base not in rows:
            rows[base] = res
        if res and s and s not in sprite_rows:
            sprite_rows[s] = SPRITE_OVERRIDES.get(s, res)
    def box(t, i):
        try:
            return int(float(tabs[t][i].get('box_count') or 0)) if t == 'ammo' else 0
        except ValueError:
            return 0
    with open(out_path, 'w') as f:
        f.write('// Generated by tools/gen_retail_item_map.py from retail entities and data/tables.fods.\n')
        f.write('// Retail item entity file basename (lower case, no .ent) -> FreeFT item proto.\n')
        f.write('#pragma once\n\nnamespace game::retail {\n\nstruct RetailItemMapping {\n\tconst char *retail;\n'
                '\tconst char *proto_type;\n\tconst char *proto_id;\n'
                '\tint box_count; // Ammo box_count (retail stack size) for counts the map leaves out; 0: 1\n};\n\n')
        f.write('static const RetailItemMapping s_retail_item_by_file[] = {\n')
        for k in sorted(rows):
            t, i = rows[k]
            comment = ' // %s' % ROW_COMMENTS[k] if k in ROW_COMMENTS else ''
            f.write('\t{"%s", "%s", "%s", %d},%s\n' % (k.replace('\\', '\\\\').replace('"', '\\"'), t, i, box(t, i), comment))
        f.write('};\n\n// Retail item sprite (lower case, without sprites/ and .spr) -> FreeFT item proto.\n')
        f.write('static const RetailItemMapping s_retail_item_by_sprite[] = {\n')
        for k in sorted(sprite_rows):
            t, i = sprite_rows[k]
            f.write('\t{"%s", "%s", "%s", %d},\n' % (k.replace('"', '\\"'), t, i, box(t, i)))
        f.write('};\n\n}\n')
    ok = sum(1 for r in report if r[4])
    print('items: %d, mapped: %d, unmapped: %d' % (len(report), ok, len(report) - ok), file=sys.stderr)
    for r in sorted(report, key=lambda r: (r[4] is not None, r[0], r[1])):
        print('%-15s %-28s %-26s %-50s -> %s (%s)' % (r[0], r[1], r[2], r[3], '%s:%s' % r[4] if r[4] else 'DROP', r[5]))

if __name__ == '__main__':
    main()
