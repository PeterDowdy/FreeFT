#!/usr/bin/env python3
"""Extract the retail multiplayer premade character pool and item store.

Reads tables/mplayer.txt (39 premade .chr files) and tables/multiplayer items.txt
(the MP store) and writes data/mp_pool.xml in the FreeFT CustomSoldierDef format:

  <mp_pool>
    <character file="mp_hm04" name="mp_hm04" race="human" actor_proto="male" sex="0" xp="7000"
               hp_bonus="24" sprite="MetalMale" retail_items="entities/...;...">
      <special ST=".." PE=".." .../>
      <skills>  absolute values: retail formula(SPECIAL) + bought points  </skills>
      <perks><perk id="..." ranks=".."/></perks>
      <equipment weapon_id=".." armour_id=".." ammo_id=".." ammo_count=".."/>
    </character>
    <store><item path="entities/items/..."/>...</store>
  </mp_pool>

Attribute layout (from tools/esh_dump.py): 0-6 SPECIAL, 7 XP, 16 sex, 17 race,
18 maxHP bonus (added to 15 + ST + 2 x EN), 44-61 bought skill points, 76+ perk ranks in perk-table order. The perk-table
order is taken from locale/game/perk.txt (perk.c message order).

Usage: extract_mp_pool.py <extracted_root> <tools_dir> > data/mp_pool.xml
"""
import os
import re
import sys
from xml.sax.saxutils import quoteattr

SPECIAL = ["ST", "PE", "EN", "CH", "IN", "AG", "LK"]

# FreeFT skill order (chr_format.cpp): retail order minus Barter/Gambling/Outdoorsman
# Retail: smallGuns bigGuns energy unarmed melee throwing firstAid doctor sneak lockpick
#         steal traps science repair pilot barter gambling outdoorsman
def skill_bases(s):
    ST, PE, EN, CH, IN, AG, LK = s
    return [
        5 + 4 * AG,          # small guns
        2 * AG,              # big guns
        2 * AG,              # energy weapons
        30 + 2 * (AG + ST),  # unarmed
        20 + 2 * (AG + ST),  # melee
        4 * AG,              # throwing
        2 * (PE + IN),       # first aid
        5 + PE + IN,         # doctor
        5 + 3 * AG,          # sneak
        10 + PE + AG,        # lockpick
        3 * AG,              # steal
        10 + PE + AG,        # traps
        4 * IN,              # science
        3 * IN,              # repair
        2 * (AG + PE),       # pilot
    ]


def load_perk_order(root):
    path = os.path.join(root, "bos_unpacked/locale/game/perk.txt")
    order = []
    for line in open(path, encoding="latin-1"):
        m = re.match(r"\s*name_(\w+)\s*=\s*\{(.*)\}", line)
        if m:
            order.append(m.group(2).strip())
    return order


def snake(name):
    out = re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")
    return out


def parse_entity_blob(E, blob, p=0):
    """Parse an '<entity>\\0' blob; returns (type, attrs dict)."""
    if isinstance(blob, str):
        blob = blob.encode("latin-1")
    p = blob.index(b"<entity>\0", p) + 9
    _v, p = E.cstr(blob, p)
    tl = E.i32(blob, p)
    p += 4
    et = blob[p:p + tl].decode("latin-1").rstrip("\0")
    p += tl
    if blob[p:p + 6] != b"<esh>\0":
        return et, {}
    d, _end = E.parse_esh(blob, p + 6, len(blob))
    return et, d


def nested_paths(E, blob):
    """All EntPath strings in a nested entity blob (inventory holds several)."""
    if isinstance(blob, str):
        blob = blob.encode("latin-1")
    out = []
    for m in re.finditer(rb"entities/(?:items|weapons)/[A-Za-z0-9_ /\-]+\.ent", blob):
        out.append(m.group(0).decode("latin-1"))
    return out


WEAPON_MAP = [
    # (substring of retail item path, FreeFT weapon id, ammo id)
    ("sniper", "sniper_rifle", "ammo_762"),
    ("plasma", "plasma_rifle", "ammo_micro_fusion"),
    ("laser", "plasma_rifle", "ammo_micro_fusion"),
    ("pulse", "plasma_rifle", "ammo_micro_fusion"),
    ("gauss", "sniper_rifle", "ammo_762"),
    ("rocket", "rocket_launcher", "ammo_rocket"),
    ("launcher", "rocket_launcher", "ammo_rocket"),
    ("minigun", "minigun_avenger", "ammo_556"),
    ("avenger", "minigun_avenger", "ammo_556"),
    ("vindicator", "minigun_avenger", "ammo_556"),
    ("m60", "minigun_avenger", "ammo_762"),
    ("browning", "minigun_avenger", "ammo_762"),
    ("shotgun", "shotgun_combat", "ammo_12ga"),
    ("pancor", "shotgun_combat", "ammo_12ga"),
    ("smg", "smg_mp5", "ammo_9mm"),
    ("mp5", "smg_mp5", "ammo_9mm"),
    ("uzi", "smg_mp5", "ammo_9mm"),
    ("thompson", "smg_mp5", "ammo_9mm"),
    ("rifle", "rifle_m16", "ammo_556"),
    ("m16", "rifle_m16", "ammo_556"),
    ("fnfal", "rifle_m16", "ammo_762"),
    ("ak", "rifle_m16", "ammo_762"),
]


def map_weapon(paths):
    for path in paths:
        low = path.lower()
        if "/weapons/" not in low and "weapon" not in low:
            continue
        for key, wid, aid in WEAPON_MAP:
            if key in os.path.basename(low):
                return wid, aid
    return "pistol_9mm", "ammo_9mm"


def map_armour(paths):
    for path in paths:
        low = os.path.basename(path.lower())
        if "/armor/" not in path.lower() and "/armour/" not in path.lower():
            continue
        if "power" in low:
            return "power"
        if "tesla" in low:
            return "tesla"
        if "combat" in low or "enviro" in low:
            return "combat"
        if "metal" in low:
            return "metal"
        if "leather" in low:
            return "leather"
    return "none"


RACE_BY_INDEX = {0: "human", 1: "ghoul", 9: "mutant", 16: "deathclaw", 17: "deathclaw"}


def race_for(prefix, race_idx):
    if prefix.startswith("dc"):
        return "deathclaw", "deathclaw"
    if prefix.startswith("dg"):
        return "dog", "dog"
    if prefix.startswith("go"):
        return "ghoul", "ghoul"
    if prefix.startswith("sm"):
        return "mutant", "super_mutant"
    if prefix.startswith("robby"):
        return "robot", "robot"
    race = RACE_BY_INDEX.get(race_idx, "human")
    return race, {"human": "male", "ghoul": "ghoul", "mutant": "super_mutant",
                  "deathclaw": "deathclaw"}[race]


def colors_str(d):
    """Base / Skin / Hair / Team ColorVectors (r, g, b, amount, desat) in the SpriteColors
    string form; absent or amount <= 0 vectors are identity and left out."""
    import struct
    parts = []
    for field, seg in (("Base", "base"), ("Skin", "skin"), ("Hair", "hair"), ("Team", "team")):
        v = d.get(field)
        if not isinstance(v, dict) or len(v.get("i32", [])) < 5:
            continue
        f = [struct.unpack("<f", struct.pack("<i", x))[0] for x in v["i32"][:5]]
        if f[3] <= 0:
            continue
        parts.append(seg + " " + " ".join("%.9g" % x for x in f))
    return "; ".join(parts)


def main():
    root, tools = sys.argv[1], sys.argv[2]
    sys.path.insert(0, tools)
    import esh_dump as E

    perk_order = load_perk_order(root)
    pool_list = os.path.join(root, "app/core/tables/mplayer.txt")
    chr_files = [l.strip() for l in open(pool_list, encoding="latin-1") if l.strip()]

    print('<?xml version="1.0" encoding="utf-8"?>')
    print("<!-- Generated by tools/extract_mp_pool.py from retail tables/mplayer.txt and"
          " tables/multiplayer items.txt -->")
    print("<mp_pool>")
    for rel in chr_files:
        path = os.path.join(root, "bos_unpacked", rel)
        b = open(path, "rb").read()
        et, d = parse_entity_blob(E, b)
        attrs = d.get("Attributes", {}).get("esbin", {}).get("_attribs_nonzero_i32_by_index", {})
        a = lambda i: int(attrs.get(i, attrs.get(str(i), 0)))
        special = [max(1, min(10, a(i))) for i in range(7)]
        bases = skill_bases(special)
        skills = [max(0, min(200, bases[i] + a(44 + i))) for i in range(15)]
        perks = []
        for idx in range(76, 187):
            ranks = a(idx)
            if ranks > 0 and idx - 76 < len(perk_order):
                perks.append((snake(perk_order[idx - 76]), ranks))
        stem = os.path.splitext(os.path.basename(rel))[0]
        prefix = stem[3:] if stem.startswith("mp_") else stem
        sex = a(16)
        race, proto = race_for(prefix, a(17))
        if race == "human" and (sex == 1 or prefix.startswith("hf")):
            proto = "female"

        items = []
        for key in ("Hand1", "Hand2", "Armour", "Inventory"):
            if key in d and isinstance(d[key], str):
                items += nested_paths(E, d[key])
        weapon, ammo = map_weapon(items)
        armour = map_armour(items)
        sprite = os.path.splitext(os.path.basename(str(d.get("Sprite", ""))))[0]
        name = str(d.get("Display Name", stem))

        print("\t<character file=%s name=%s race=%s actor_proto=%s sex=\"%d\" xp=\"%d\""
              " hp_bonus=\"%d\" sprite=%s retail_items=%s%s>" % (
                  quoteattr(stem), quoteattr(name), quoteattr(race), quoteattr(proto), sex,
                  a(7), a(18), quoteattr(sprite), quoteattr(";".join(items)),
                  " colors=" + quoteattr(colors_str(d)) if colors_str(d) else ""))
        print("\t\t<special %s/>" % " ".join('%s="%d"' % (SPECIAL[i], special[i])
                                             for i in range(7)))
        print("\t\t<skills>")
        for i, v in enumerate(skills):
            print('\t\t\t<skill index="%d" value="%d"/>' % (i, v))
        print("\t\t</skills>")
        print("\t\t<perks>")
        for pid, ranks in perks:
            for _ in range(ranks):
                print('\t\t\t<perk id=%s/>' % quoteattr(pid))
        print("\t\t</perks>")
        print('\t\t<equipment weapon_id="%s" armour_id="%s" ammo_id="%s" ammo_count="30"/>' % (
            weapon, armour, ammo))
        print("\t</character>")

    store = os.path.join(root, "bos_unpacked/tables/multiplayer items.txt")
    print("\t<store>")
    for line in open(store, encoding="latin-1"):
        m = re.match(r'\s*"([^"]+\.ent)"', line)
        if m:
            print("\t\t<item path=%s/>" % quoteattr(m.group(1)))
    print("\t</store>")
    print("</mp_pool>")


if __name__ == "__main__":
    main()
