#!/usr/bin/env python3
# Copyright (C) 2026 Peter Dowdy
# This file is part of FreeFT. See license.txt for details.
"""Check FreeFT item protos (data/tables.fods) against the retail Fallout Tactics 1.27 entities.

For every proto of the Weapons, Ammo, Armours and Other_items sheets the retail .ent it represents
is found with gen_item_stats' mapping tables (explicit *_MAP / NEW_* tables, otherwise sprite
matching via Generator.match). Expected values are then derived from the entity JSON directly
(entities.jsonl) and the locale (items.txt) and compared field by field with what is in the sheet.
Only the retail decoding helpers / BOS.exe constant tables of the generator are reused (attribs,
modes_of, AMMO_VARIANTS, AP_COST, ...); the generator's own output functions are not.

Prints a per-sheet summary and exits with status 1 if a mapped proto mismatches (differences listed
in KNOWN below are reported, with their reason, but do not fail the check).

Usage: verify_items.py [-v] [--fods PATH] [--entities PATH] [--locale PATH]
"""

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_item_stats as G  # noqa: E402

# --------------------------------------------------------------------------------------------
# Known differences: (proto id, field) -> reason, or (reason, accepted FreeFT value) when only that
# exact stand-in value is allowed. field '*' covers every field of the proto.
# These are by design or cannot be represented by the FreeFT C++ / data format.

KNOWN = {
    ('chauchat', 'min_dmg'): 'retail Chauchat is 0-0 damage; max_dmg 0 would make FreeFT fall back to '
                             'the impact damage, so FreeFT keeps its own roll',
    ('chauchat', 'max_dmg'): 'see chauchat min_dmg',
    ('yk42b_pulse_rifle', 'min_str'): ('retail bug I5: prototypePulseRifle.ent has no Requirements '
                                       '(the only player weapon without one) but its description '
                                       'says "Min ST: 3."; FreeFT uses 3', '3'),
}
# FreeFT damage types allowed for a retail base damage type ('normal' = any physical type)
PHYSICAL = {'bullet', 'bludgeoning', 'slashing', 'piercing'}

# --------------------------------------------------------------------------------------------


def num(v):
    if v is None or v == '':
        return None
    try:
        return float(v)
    except (TypeError, ValueError):
        return None


def close(a, b, eps=1e-3):
    a, b = num(a), num(b)
    if a is None or b is None:
        return a is None and b is None
    return abs(a - b) <= eps * max(1.0, abs(a), abs(b))


class Result:
    def __init__(self, sheet):
        self.sheet = sheet
        self.checked = []          # proto ids compared
        self.diffs = {}            # rid -> [(field, freeft, retail, known reason or None)]
        self.unmapped = []         # (rid, reason)
        self.orphans = []          # retail paths with no proto

    def add(self, rid, field, freeft, retail):
        reason = KNOWN.get((rid, field)) or KNOWN.get((rid, '*'))
        if isinstance(reason, tuple):
            reason = reason[0] if str(freeft) == str(reason[1]) else None
        self.diffs.setdefault(rid, []).append((field, freeft, retail, reason))

    def failing(self):
        return {r: d for r, d in self.diffs.items() if any(x[3] is None for x in d)}


class Verifier:
    def __init__(self, args):
        gargs = argparse.Namespace(entities=args.entities, locale=args.locale, sprites=args.sprites,
                                   races=args.races, fods=args.fods)
        self.gen = G.Generator(gargs)     # loads entities, locale, the sheets; never saved here
        self.ents = self.gen.ents
        self.loc = self.gen.loc
        self.doc = self.gen.doc
        self.races = args.races
        imp = self.doc.sheet('Impacts')
        proj = self.doc.sheet('Projectiles')
        self.impact_type = {i: imp.get(i, 'damage_type') for i in imp.order}
        self.proj_impact = {p: proj.get(p, 'impact_id') for p in proj.order}
        self.used_paths = set()

    # -- mapping
    def mapping(self, sheet, explicit, new, types, extra=()):
        maps = dict(explicit)
        for rid, path in list(new.items()) + list(extra):
            maps.setdefault(rid, path)
        sh = self.doc.sheet(sheet)
        out, unmapped = {}, []
        for rid in sh.order:
            if rid.startswith('_'):
                continue
            path = self.gen.match(sheet, rid, maps, types)
            if path:
                out[rid] = path
            elif rid in maps:
                unmapped.append((rid, 'FreeFT-only (mapping table: None)'))
            else:
                unmapped.append((rid, 'no retail entity found (sprite %r)' % sh.get(rid, 'sprite_name')))
        return out, unmapped

    def natural_mapping(self):
        """_punch_vN / _kick_vN (races.txt progression) and _nat_<kind>_<entity> protos."""
        text = open(self.races, encoding='latin-1').read()

        def str_list(name):
            body = re.search(name + r'\s*=\s*\{(.*?)\}', text, re.S).group(1)
            return re.findall(r'"([^"]*)"', re.sub(r'//[^\n]*', '', body))

        lower = {p.lower(): p for p in self.ents}

        def find(name):
            for folder in ('Punches', 'Kicks'):
                p = lower.get(('weapons/%s/%s.ent' % (folder, name)).lower())
                if p:
                    return p
            return None

        names = {'punch': str_list('punch_entities'), 'kick': str_list('kick_entities')}
        out = {}
        for rid in self.doc.sheet('Weapons').order:
            m = re.match(r'_(punch|kick)_v(\d+)$', rid)
            if m:
                kind, idx = m.group(1), int(m.group(2))
                if idx < len(names[kind]):
                    p = find(names[kind][idx])
                    if p:
                        out[rid] = p
                continue
            m = re.match(r'_nat_(punch|kick)_(.+)$', rid)
            if m:
                folder = 'Punches' if m.group(1) == 'punch' else 'Kicks'
                p = lower.get(('weapons/%s/%s.ent' % (folder, m.group(2))).lower()) or find(m.group(2))
                if p:
                    out[rid] = p
        return out

    def retail_name(self, e):
        key = (e.get('Display Name') or '').lower()
        return self.loc.get(('name', key))

    def check_name(self, res, sh, rid, e):
        name = self.retail_name(e)
        if name and sh.get(rid, 'name') != name:
            res.add(rid, 'name', sh.get(rid, 'name'), name)

    def cmp(self, res, rid, field, freeft, retail):
        if retail is None:
            return
        if isinstance(retail, (int, float)) and not isinstance(retail, bool):
            if not close(freeft, retail):
                res.add(rid, field, freeft, retail)
        elif str(freeft) != str(retail):
            res.add(rid, field, freeft, retail)

    def value_weight(self, res, sh, rid, e, cost=False):
        if e.get('ValueBase') is not None:
            self.cmp(res, rid, 'value', sh.get(rid, 'value'), int(e['ValueBase']))
            if cost and sh.get(rid, 'lootable') != '0':
                self.cmp(res, rid, 'cost', sh.get(rid, 'cost'), int(e['ValueBase']))
        if e.get('Weight') is not None:
            self.cmp(res, rid, 'weight', sh.get(rid, 'weight'), float(e['Weight']))

    @staticmethod
    def check_requirements(res, rid, e):
        # CanUseItem's requirement test (0x5c1750 -> 0x6103b0 / 0x610420) compares only the 7
        # SPECIAL; FreeFT loads ST (min_str). Flag any other SPECIAL requirement in the .ent
        for i, v in G.attribs(e, 'Requirements').items():
            if 1 <= i <= 6 and v > 0:
                res.add(rid, 'requirement[%d]' % i, 'not loaded', v)

    # -- weapons
    def effective_damage_type(self, sh, rid):
        dt = sh.get(rid, 'damage_type')
        if dt:
            return dt
        proj = sh.get(rid, 'projectile_id')
        imp = self.proj_impact.get(proj) if proj else sh.get(rid, 'impact_id')
        return self.impact_type.get(imp or sh.get(rid, 'impact_id'), '')

    @staticmethod
    def retail_kind(m):
        rc = m.get('Range Class')
        if rc == 'Thrown':
            return 'throw'
        ap = m.get('Action Cost (type)') or ''
        if ap.startswith('Ranged') or (not ap and rc in ('Short', 'Long', 'Scoped', 'OnlyLong')):
            return 'ranged'
        if ap.startswith('Throw'):
            return 'throw'
        return 'melee'

    def check_weapon(self, res, rid, path):
        sh = self.doc.sheet('Weapons')
        e = self.ents[path]
        if not rid.startswith('_'):
            self.check_name(res, sh, rid, e)

        mn = e.get('Minimum Damage') or 0
        mx = e.get('MaximumDamage')
        mx = mn if mx is None else mx
        self.cmp(res, rid, 'min_dmg', sh.get(rid, 'min_dmg'), max(mn, 0))
        self.cmp(res, rid, 'max_dmg', sh.get(rid, 'max_dmg'), mx)

        modes = G.modes_of(e)
        ranged = [m for m in modes if self.retail_kind(m) == 'ranged']
        innate = rid in G.INNATE_WEAPONS
        if ranged and e.get('Type of ammo'):
            cal = G.CALIBRES.get(e['Type of ammo'], '?' + e['Type of ammo'])
            self.cmp(res, rid, 'ammo_class_id', sh.get(rid, 'ammo_class_id'), '' if innate else cal)
            if not innate and e.get('Magazine capacity'):
                self.cmp(res, rid, 'max_ammo', sh.get(rid, 'max_ammo'), int(e['Magazine capacity']))

        req = G.attribs(e, 'Requirements').get(0)
        self.check_requirements(res, rid, e)
        # A blank min_str makes weapon.cpp fall back to a per-class value (rifle 5, pistol 3..),
        # which is not the .ent's: every mapped weapon needs its retail value in the sheet
        have = num(sh.get(rid, 'min_str'))
        if req:
            self.cmp(res, rid, 'min_str', sh.get(rid, 'min_str'), req)
        elif have is None and sh.get(rid, 'class_id') != 'unarmed':
            res.add(rid, 'min_str', '', 'none (blank: weapon.cpp class fallback)')
        elif have not in (None, 0.0, 1.0):  # ST is never below 1: 0 and 1 mean no requirement
            res.add(rid, 'min_str', sh.get(rid, 'min_str'), 'none')
        if not rid.startswith('_'):
            self.value_weight(res, sh, rid, e, cost=True)

        base = e.get('Default Base Damage Type') or 'normal'
        eff = self.effective_damage_type(sh, rid)
        if base == 'normal':
            if eff not in PHYSICAL:
                res.add(rid, 'damage_type', eff, 'normal (physical)')
        elif eff != G.DAMAGE_TYPES.get(base, '?' + base):
            res.add(rid, 'damage_type', eff, G.DAMAGE_TYPES.get(base, base))
        sp = e.get('Default Special Damage Type')
        self.cmp(res, rid, 'special_damage', sh.get(rid, 'special_damage'),
                 sp if sp in G.SPECIALS else '')

        # per-mode data, matched in retail order by display name
        fmodes = [f.split('|') for f in sh.get(rid, 'modes').split(';') if f]
        for f in fmodes:
            f.extend([''] * (13 - len(f)))
        used = set()
        attack = {}
        for i, m in enumerate(modes):
            name = (m.get('Display Name') or '').replace('|', '/').replace(';', ',')
            j = next((j for j, f in enumerate(fmodes) if j not in used and f[1] == name), None)
            tag = 'mode[%d:%s]' % (i, name)
            if j is None:
                res.add(rid, tag, 'missing', 'present')
                continue
            used.add(j)
            f = fmodes[j]
            attack[f[0]] = m
            rc = m.get('Range Class')
            if rc:
                self.cmp(res, rid, tag + '.range_class', f[2], G.RANGE_CLASSES.get(rc, rc))
            if m.get('Maximum Range'):
                self.cmp(res, rid, tag + '.max_range', f[3], float(m['Maximum Range']))
            self.cmp(res, rid, tag + '.ammo_usage', f[4], int(m.get('Ammo Usage', 1)))
            ap_type = G.AP_TYPES.get(m.get('Action Cost (type)'), 'h2h_jab')
            self.cmp(res, rid, tag + '.ap', G.AP_COST.get(f[5], f[5]), G.AP_COST[ap_type])
            self.cmp(res, rid, tag + '.call_shot', f[6] or '0', '1' if m.get('Can Call Shot') else '0')
            self.cmp(res, rid, tag + '.dmg_mult', f[7] or 1, float(m.get('Damage Multiplier', 1.0)))
            self.cmp(res, rid, tag + '.crit', f[8] or 0, int(m.get('Critical Chance', 0)))
            self.cmp(res, rid, tag + '.spread', f[9] or 'straight',
                     G.SPREADS.get(m.get('Spread (Arc)'), 'straight'))
            if m.get('Weapon Skill'):
                self.cmp(res, rid, tag + '.skill', f[10], m['Weapon Skill'])
            self.cmp(res, rid, tag + '.knockover', f[11] or 1, float(m.get('KnockOver Multiplier', 1.0)))
            self.cmp(res, rid, tag + '.destroy', f[12] or '0', '1' if m.get('Destroy On Use') else '0')
        for j, f in enumerate(fmodes):
            if j not in used:
                res.add(rid, 'mode %r' % f[1], 'present', 'missing')
        amodes = set(sh.get(rid, 'attack_modes').split())
        for a in attack:
            if a not in amodes:
                res.add(rid, 'attack_modes', sh.get(rid, 'attack_modes'), 'contains ' + a)
        if 'burst' in attack:
            self.cmp(res, rid, 'burst_ammo', sh.get(rid, 'burst_ammo'),
                     int(attack['burst'].get('Ammo Usage', 1)))
        # fallback AP columns (used when an attack has no mode entry)
        for a, col in (('single', 'ap_single'), ('burst', 'ap_burst')):
            if a in attack:
                ap_type = G.AP_TYPES.get(attack[a].get('Action Cost (type)'), 'h2h_jab')
                self.cmp(res, rid, col, sh.get(rid, col), G.AP_COST[ap_type])

    # -- ammo
    def check_ammo(self, res, rid, path):
        sh = self.doc.sheet('Ammo')
        e = self.ents[path]
        self.check_name(res, sh, rid, e)
        dmg, arm = G.AMMO_VARIANTS[e.get('Ammo Variant')]
        self.cmp(res, rid, 'dmg_mult', sh.get(rid, 'dmg_mult') or sh.get(rid, 'damage_mod'), dmg)
        self.cmp(res, rid, 'damage_mod', sh.get(rid, 'damage_mod'), dmg)
        self.cmp(res, rid, 'armour_mult', sh.get(rid, 'armour_mult') or 1, arm)
        cal = e.get('Ammo Type')
        if cal:
            self.cmp(res, rid, 'class_id', sh.get(rid, 'class_id'), G.CALIBRES.get(cal, '?' + cal))
        base = e.get('Base Damage Type')
        if base and base != 'normal':
            self.cmp(res, rid, 'damage_type', sh.get(rid, 'damage_type'), G.DAMAGE_TYPES.get(base, base))
        elif sh.get(rid, 'damage_type'):
            res.add(rid, 'damage_type', sh.get(rid, 'damage_type'), '')
        sp = e.get('Special Damage Type')
        self.cmp(res, rid, 'special_damage', sh.get(rid, 'special_damage'),
                 sp if sp in G.SPECIALS else '')
        self.cmp(res, rid, 'box_count', sh.get(rid, 'box_count'), int(e.get('Count', 1)))
        self.value_weight(res, sh, rid, e, cost=True)

    # -- armour
    def check_armour(self, res, rid, path):
        sh = self.doc.sheet('Armours')
        e = self.ents[path]
        self.check_name(res, sh, rid, e)
        eff = G.attribs(e, 'Effect')
        self.cmp(res, rid, 'armor_class', sh.get(rid, 'armor_class') or 0, eff.get(23, 0))
        # FreeFT slot -> retail type (FreeFT plasma = retail fire, emp = retail electrical)
        slots = {'normal': 'normal', 'laser': 'energy', 'fire': 'fire', 'plasma': 'fire',
                 'explosive': 'explode', 'electric': 'electrical', 'emp': 'electrical', 'gas': 'gas'}
        for fslot, rtype in slots.items():
            self.cmp(res, rid, 'dt_' + fslot, sh.get(rid, 'dt_' + fslot) or 0, eff.get(G.DT_IDX[rtype], 0))
            self.cmp(res, rid, 'dr_' + fslot, sh.get(rid, 'dr_' + fslot) or 0,
                     eff.get(G.DR_IDX[rtype], 0) / 100.0)
        want = {G.ATTRIB_NAMES.get(i, 'attr%d' % i): v for i, v in eff.items()
                if i != 23 and not 26 <= i <= 37}
        have = {}
        for tok in sh.get(rid, 'effects').split():
            k, _, v = tok.partition(':')
            have[k] = int(v)
        if have != want:
            res.add(rid, 'effects', sh.get(rid, 'effects'), want)
        req = G.attribs(e, 'Requirements').get(0, 0)
        self.check_requirements(res, rid, e)
        self.cmp(res, rid, 'min_str', sh.get(rid, 'min_str') or 0, req)
        self.value_weight(res, sh, rid, e, cost=True)

    # -- other items
    @staticmethod
    def parse_attrs(text):
        out = {}
        for tok in text.split():
            k, _, v = tok.partition(':')
            out[k] = int(v)
        return out

    def retail_attrs(self, e, key):
        return {G.ATTRIB_NAMES.get(i, 'attr%d' % i): v for i, v in G.attribs(e, key).items()}

    @staticmethod
    def status(e, key):
        st = e.get(key)
        if not isinstance(st, dict):
            return {}
        return {k: int(v) for k, v in st.items()
                if k in ('hitPoints', 'radPoints', 'poisonPoints') and v}

    @staticmethod
    def duration(e, prefix):
        n = e.get(prefix + ' Duration', 1)
        unit = (e.get(prefix + ' Duration Type') or 'Minutes')[0].lower()
        return '%s%s' % (n, unit)

    def check_other(self, res, rid, path):
        sh = self.doc.sheet('Other_items')
        e = self.ents[path]
        t = e['_type']
        self.check_name(res, sh, rid, e)
        self.value_weight(res, sh, rid, e)
        if t == 'Consumable':
            mn, mx = e.get('Minimum'), e.get('Maximum')
            if mn or mx:
                want = (e.get('Effected Attribute') or 'hitPoints', mn or 0,
                        mx if mx is not None else (mn or 0))
                have = sh.get(rid, 'instant').split(':')
                if len(have) != 3 or (have[0], int(have[1]), int(have[2])) != want:
                    res.add(rid, 'instant', sh.get(rid, 'instant'), '%s:%d:%d' % want)
            elif sh.get(rid, 'instant'):
                res.add(rid, 'instant', sh.get(rid, 'instant'), '')
            stages = (sh.get(rid, 'stages').split(';') + ['', '', ''])[:3]
            for i, (eff, st) in enumerate((('Primary Effect', 'Primary Status Effect'),
                                            ('Secondary Effect', 'Secondary Status Effect'),
                                            ('Final Effect', 'Final Status Effect'))):
                tag = 'stage%d' % (i + 1)
                if e.get('Effect[%d] Enabled' % i, True) is False:
                    if stages[i]:
                        res.add(rid, tag, stages[i], 'disabled')
                    continue
                want_a, want_s = self.retail_attrs(e, eff), self.status(e, st)
                if not stages[i]:
                    if want_a or want_s:
                        res.add(rid, tag, '', 'missing')
                    continue
                f = (stages[i].split('|') + ['', ''])[:3]
                if f[0] != self.duration(e, 'Effect[%d]' % i):
                    res.add(rid, tag + '.duration', f[0], self.duration(e, 'Effect[%d]' % i))
                if self.parse_attrs(f[1]) != want_a:
                    res.add(rid, tag + '.attribs', f[1], want_a)
                if self.parse_attrs(f[2]) != want_s:
                    res.add(rid, tag + '.status', f[2], want_s)
            if e.get('Addiction Enabled', True) is not False and e.get('ChanceOfAddiction'):
                f = (sh.get(rid, 'addiction').split('|') + ['', '', ''])[:3]
                if not f[0] or int(f[0]) != e['ChanceOfAddiction']:
                    res.add(rid, 'addiction.chance', f[0], e['ChanceOfAddiction'])
                if f[1] != self.duration(e, 'Addiction'):
                    res.add(rid, 'addiction.duration', f[1], self.duration(e, 'Addiction'))
                if self.parse_attrs(f[2]) != self.retail_attrs(e, 'Addiction Effect'):
                    res.add(rid, 'addiction.attribs', f[2], self.retail_attrs(e, 'Addiction Effect'))
            elif sh.get(rid, 'addiction'):
                res.add(rid, 'addiction', sh.get(rid, 'addiction'), '')
            self.cmp(res, rid, 'overdose', sh.get(rid, 'overdose'), e.get('Overdose Points', ''))
        if t == 'Book':
            # retail gunsBook has no Skill Effected: the Small Guns default of the engine
            self.cmp(res, rid, 'book_skill', sh.get(rid, 'book_skill'), e.get('Skill Effected') or 'smallGuns')
        if t in ('Lockpick', 'SkillConsumable'):
            want = {G.ATTRIB_NAMES.get(i, 'attr%d' % i): v for i, v in G.attribs(e, 'Effect').items()}
            if self.parse_attrs(sh.get(rid, 'skill_bonus')) != want:
                res.add(rid, 'skill_bonus', sh.get(rid, 'skill_bonus'), want)
            self.cmp(res, rid, 'skill_use', sh.get(rid, 'skill_use'), e.get('skillType', ''))
            if e.get('Number of uses') is not None:
                self.cmp(res, rid, 'uses', sh.get(rid, 'uses'), int(e['Number of uses']))
        if t == 'Trap':
            self.check_trap(res, sh, rid, e)

    def check_trap(self, res, sh, rid, e):
        kind = (e.get('Trap Type') or e.get('Item Type') or '').lower()
        kinds = {'pressure mine': 'pressure', 'timer mine': 'timer', 'trigger mine': 'trigger',
                 'item trap': 'item', 'beacon': 'beacon'}
        self.cmp(res, rid, 'trap_kind', sh.get(rid, 'trap_kind'), kinds.get(kind, '?' + kind))
        mn, mx = e.get('Min Damage'), e.get('Max Damage')
        want = '%d:%d' % (mn or 0, mx if mx is not None else (mn or 0)) if (mn or mx) else ''
        self.cmp(res, rid, 'trap_damage', sh.get(rid, 'trap_damage'), want)
        base = e.get('Damage Base Type') or 'normal'
        have = sh.get(rid, 'trap_damage_type')
        if base == 'normal':
            # retail 'normal' traps (Detonator-set / item traps) explode: any physical or explosive
            if have not in PHYSICAL | {'explosive'}:
                res.add(rid, 'trap_damage_type', have, 'normal')
        else:
            self.cmp(res, rid, 'trap_damage_type', have, G.DAMAGE_TYPES.get(base, base))
        sp = e.get('Damage Special Type')
        self.cmp(res, rid, 'trap_special', sh.get(rid, 'trap_special'), sp if sp in G.SPECIALS else '')
        self.cmp(res, rid, 'trap_radius', sh.get(rid, 'trap_radius') or 0, float(e.get('Damage Radius') or 0))
        dmg, arm = G.AMMO_VARIANTS[e.get('Ammo Variant')]
        v = (sh.get(rid, 'trap_variant') or '1:1').split(':')
        if not (close(v[0], dmg) and close(v[1], arm)):
            res.add(rid, 'trap_variant', sh.get(rid, 'trap_variant'), '%g:%g' % (dmg, arm))
        if e.get('Difficulty') is not None:
            self.cmp(res, rid, 'trap_difficulty', sh.get(rid, 'trap_difficulty'), e['Difficulty'])
        lo = e.get('Detonation TimeLo')
        if lo and lo > 0:
            self.cmp(res, rid, 'trap_timer', sh.get(rid, 'trap_timer'), lo)

    # -- driver
    def run(self):
        results = []
        ex_w = [(r, p) for r, (p, _) in G.INNATE_WEAPONS.items()]
        specs = [
            ('Weapons', G.WEAPON_MAP, G.NEW_WEAPONS, ('Weapon',), ex_w, self.check_weapon,
             lambda p, t: t == 'Weapon' and p.startswith('weapons/') and
             not p.startswith(('weapons/Punches/', 'weapons/Kicks/'))),
            ('Ammo', G.AMMO_MAP, G.NEW_AMMO, ('Ammo',), (), self.check_ammo,
             lambda p, t: t == 'Ammo' and p.startswith('items/')),
            ('Armours', G.ARMOUR_MAP, {r: p for r, (p, _) in getattr(G, 'NEW_ARMOUR', {}).items()},
             ('Armour',), (), self.check_armour,
             lambda p, t: t == 'Armour' and p.startswith('items/')),
            ('Other_items', G.OTHER_MAP, G.NEW_OTHER,
             ('Consumable', 'SkillConsumable', 'Lockpick', 'Book', 'Keys', 'Holodisk',
              'GenericItem', 'Trap', 'Weapon', 'TrapTrigger'), (), self.check_other,
             lambda p, t: p.startswith(('items/', 'weapons/Traps/', 'weapons/Explosives/')) and
             t in ('Consumable', 'SkillConsumable', 'Lockpick', 'Book', 'Keys', 'Holodisk',
                   'GenericItem', 'Trap', 'TrapTrigger')),
        ]
        all_used = set()
        for sheet, explicit, new, types, extra, check, retail_filter in specs:
            res = Result(sheet)
            mapped, res.unmapped = self.mapping(sheet, explicit, new, types, extra)
            if sheet == 'Weapons':
                nat = self.natural_mapping()
                mapped.update(nat)
            for rid, path in mapped.items():
                res.checked.append(rid)
                check(res, rid, path)
            all_used |= set(mapped.values())
            res.retail_filter = retail_filter
            results.append(res)
        # retail items no proto represents (in any sheet: grenades are both weapons and others)
        for res in results:
            res.orphans = sorted(p for p, e in self.ents.items()
                                 if res.retail_filter(p, e['_type']) and p not in all_used)
        return results


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--entities', default=G.DEF_ENTITIES)
    ap.add_argument('--locale', default=G.DEF_LOCALE)
    ap.add_argument('--sprites', default=G.DEF_SPRITES)
    ap.add_argument('--races', default=G.DEF_RACES)
    ap.add_argument('--fods', default=os.path.join(G.ROOT, 'data', 'tables.fods'))
    ap.add_argument('-v', '--verbose', action='store_true', help='list unmapped protos / orphans')
    args = ap.parse_args()

    results = Verifier(args).run()
    failed = 0
    summary = []
    for res in results:
        fail = res.failing()
        known = {r: d for r, d in res.diffs.items() if r not in fail}
        ok = len(res.checked) - len(res.diffs)
        print('== %s' % res.sheet)
        for rid in sorted(res.diffs):
            for field, have, want, reason in res.diffs[rid]:
                tag = 'KNOWN' if reason else 'MISMATCH'
                print('  %-8s %-24s %-28s freeft=%r retail=%r%s' % (
                    tag, rid, field, have, want, ('  # ' + reason) if reason else ''))
        if args.verbose or True:
            for rid, why in res.unmapped:
                print('  unmapped proto %-24s %s' % (rid, why))
            for p in res.orphans:
                print('  retail item without proto: %s' % p)
        failed += len(fail)
        summary.append('%-12s checked %3d  match %3d  mismatch %3d  known-only %2d  unmapped protos %2d'
                       '  retail w/o proto %2d' % (res.sheet, len(res.checked), ok, len(fail), len(known),
                                                   len(res.unmapped), len(res.orphans)))
    print()
    print('== Summary')
    for line in summary:
        print(line)
    print('RESULT: %s' % ('FAIL (%d mismatching protos)' % failed if failed else 'OK'))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
