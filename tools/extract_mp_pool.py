#!/usr/bin/env python3
# Copyright (C) 2026 Peter Dowdy
# This file is part of FreeFT. See license.txt for details.
"""Extract the retail multiplayer premade character pool and item store.

Reads tables/mplayer.txt (39 premade .chr files) and tables/multiplayer items.txt
(the MP store) and writes data/mp_pool.xml in the FreeFT CustomSoldierDef format:

  <mp_pool>
    <character file="mp_hm04" name="mp_hm04" race="human" actor_proto="male" sex="0" xp="7000"
               hp_bonus="24" sprite="MetalMale" retail_items="entities/...;..."
               retail_counts="1;50;..." retail_values="1600;15;...">
      (kit: Hand1, Hand2, Armour, then the Inventory stacks, with each stack's Count and
       ValueBase; store items carry their .ent ValueBase)
      (portrait: the .chr Display Name, the actor's gui/char portrait, e.g. CORE_rec_tr01 for
       mp_hf13)
      <special base="1" ST=".." PE=".." .../>  the retail base SPECIAL (attributes 0-6) as
                stored, not clamped (mp_dc04 ST 11, Gifted premades CH 0); the loader applies the
                trait modifiers and retail's [1, racial max + 2] clamp (0x6088d0)
      <skills>  bought points (attributes 44-61); the loader adds the retail formula with the
                traits, perks and tags (0x60f320)  </skills>
      <tags><tag index=".."/></tags>      (attribute 62: one flag byte per skill)
      <traits><trait id=".."/></traits>   (flag bytes 18-44: traits in locale trait.txt order)
      <perks><perk id="..." ranks=".."/></perks>
      <equipment weapon_id=".." armour_id=".." ammo_id=".." ammo_count=".."/>
    </character>
    <store><item path="entities/items/..."/>...</store>
  </mp_pool>

Attribute layout (from the external .ent decoder): 0-6 SPECIAL, 7 XP, 16 sex, 17 race,
18 maxHP bonus (added to 15 + ST + 2 x EN), 44-61 bought skill points, 62-75 flag bytes (0-17
tags, 18-44 the 27 traits in locale/game/trait.txt order, 45-50 race), 76+ perk ranks in
perk-table order. The perk-table order is taken from locale/game/perk.txt (perk.c message
order). Name plate: the premades have no Name, only a Display Name (display_name).

Usage: extract_mp_pool.py <extracted_root> <tools_dir> > data/mp_pool.xml
<tools_dir> is the directory of the external .ent / .chr decoder (esh_dump.py), which is not
part of this repository.
"""
import os
import re
import sys
from xml.sax.saxutils import quoteattr

SPECIAL = ["ST", "PE", "EN", "CH", "IN", "AG", "LK"]

# FreeFT skill order (chr_format.cpp) = retail order (ui24: all 18, Barter / Gambling /
# Outdoorsman included; the MP review sheet lists them, 0x4624c0). ui25: the skill formula
# (game::retail::skillBase with traits, perks and the +20 per tag) is applied by the loader to
# the bought points this script writes.


def load_perk_order(root):
    path = os.path.join(root, "bos_unpacked/locale/game/perk.txt")
    order = []
    for line in open(path, encoding="latin-1"):
        m = re.match(r"\s*name_(\w+)\s*=\s*\{(.*)\}", line)
        if m:
            order.append(m.group(2).strip())
    return order


def load_trait_order(root):
    """Trait ids (FreeFT data/perks.xml) in locale trait.txt order = the flag byte order."""
    path = os.path.join(root, "bos_unpacked/locale/game/trait.txt")
    order = []
    for line in open(path, encoding="latin-1"):
        m = re.match(r"\s*name_(\w+)\s*=", line)
        if m:
            order.append(re.sub(r"([A-Z])", r"_\1", m.group(1)).lower())
    return order


def flag_byte(a, k):
    """Byte k of the packed flag block at attribute 62 (little-endian int32s)."""
    v = a(62 + k // 4) & 0xFFFFFFFF
    return (v >> (8 * (k % 4))) & 0xFF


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


def raw_esh(b, p):
    """ESH fields as {name: (type, raw bytes)}: nested entity blobs keep their trailing zeros."""
    import struct
    _v, p = E_cstr(b, p)
    n = struct.unpack_from("<i", b, p)[0]
    p += 4
    out = {}
    for _ in range(n):
        nl = struct.unpack_from("<i", b, p)[0]
        p += 4
        name = b[p:p + nl].decode("latin-1").rstrip("\0")
        p += nl
        vt, vs = struct.unpack_from("<ii", b, p)
        p += 8
        out[name] = (vt, b[p:p + vs])
        p += vs
    return out


def E_cstr(b, p):
    e = b.index(b"\0", p)
    return b[p:e].decode("latin-1"), e + 1


def raw_entity(blob):
    """(type, raw fields) of an '<entity>\\0' blob."""
    import struct
    p = blob.index(b"<entity>\0") + 9
    _v, p = E_cstr(blob, p)
    tl = struct.unpack_from("<i", blob, p)[0]
    p += 4
    et = blob[p:p + tl].decode("latin-1").rstrip("\0")
    p += tl
    if blob[p:p + 6] != b"<esh>\0":
        return et, {}
    return et, raw_esh(blob, p + 6)


def raw_str(field):
    """String / nested-entity bytes of a raw ESH field (None if not a string)."""
    import struct
    vt, v = field
    if vt in (4, 8, 9, 19) and len(v) >= 4:
        sl = struct.unpack_from("<i", v, 0)[0]
        if 0 <= sl <= len(v) - 4:
            return v[4:4 + sl]
    return None


def raw_int(field, default=0):
    import struct
    vt, v = field
    return struct.unpack_from("<i", v, 0)[0] if vt == 3 and len(v) == 4 else default


def kit_items(blob):
    """Carried items of an actor .chr: (EntPath, count, ValueBase) for Hand1, Hand2, Armour, then
    each Inventory stack. Slot items have no Count (1); stacks carry their Count."""
    _et, fields = raw_entity(blob)
    out = []

    def item(ent):
        _t, f = raw_entity(ent)
        path = raw_str(f["EntPath"]).decode("latin-1").rstrip("\0") if "EntPath" in f else ""
        count = raw_int(f["Count"], 1) if "Count" in f else 1
        value = raw_int(f["ValueBase"], 0) if "ValueBase" in f else 0
        return path, max(1, count), value

    for key in ("Hand1", "Hand2", "Armour"):
        ent = raw_str(fields[key]) if key in fields else None
        if ent and ent.startswith(b"<entity>"):
            out.append(item(ent))
    inv = raw_str(fields["Inventory"]) if "Inventory" in fields else None
    if inv and inv.startswith(b"<entity>"):
        _t, f = raw_entity(inv)
        for n in range(raw_int(f.get("IListSz", (3, b"")), 0)):
            ent = raw_str(f["ILink%d" % n]) if "ILink%d" % n in f else None
            if ent and ent.startswith(b"<entity>"):
                out.append(item(ent))
    return [x for x in out if x[0]]


def ent_value_base(root, path):
    """ValueBase of a retail item .ent (0 if missing)."""
    full = os.path.join(root, "bos_unpacked", path)
    if not os.path.exists(full):
        return 0
    _t, f = raw_entity(open(full, "rb").read())
    return raw_int(f["ValueBase"], 0) if "ValueBase" in f else 0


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
    trait_order = load_trait_order(root)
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
        special = [a(i) for i in range(7)]
        bought = [a(44 + i) for i in range(18)]
        tags = [k for k in range(18) if flag_byte(a, k)]
        traits = [trait_order[k] for k in range(len(trait_order)) if flag_byte(a, 18 + k)]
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

        # Kit with stack counts and the instance ValueBase (unit cost 0x4d8230 / 0x57d9d0)
        kit = kit_items(b)
        items = [k[0] for k in kit]
        weapon, ammo = map_weapon(items)
        armour = map_armour(items)
        sprite = os.path.splitext(os.path.basename(str(d.get("Sprite", ""))))[0]
        name = str(d.get("Display Name", stem))

        print("\t<character file=%s name=%s race=%s actor_proto=%s sex=\"%d\" xp=\"%d\""
              " hp_bonus=\"%d\" sprite=%s portrait=%s retail_items=%s retail_counts=%s"
              " retail_values=%s display_name=%s%s>" % (
                  quoteattr(stem), quoteattr(name), quoteattr(race), quoteattr(proto), sex,
                  a(7), a(18), quoteattr(sprite), quoteattr(name), quoteattr(";".join(items)),
                  quoteattr(";".join(str(k[1]) for k in kit)),
                  quoteattr(";".join(str(k[2]) for k in kit)), quoteattr(name),
                  " colors=" + quoteattr(colors_str(d)) if colors_str(d) else ""))
        print("\t\t<special base=\"1\" %s/>" % " ".join('%s="%d"' % (SPECIAL[i], special[i])
                                             for i in range(7)))
        print("\t\t<skills>")
        for i, v in enumerate(bought):
            print('\t\t\t<skill index="%d" bought="%d"/>' % (i, v))
        print("\t\t</skills>")
        print("\t\t<tags>")
        for k in tags:
            print('\t\t\t<tag index="%d"/>' % k)
        print("\t\t</tags>")
        if traits:
            print("\t\t<traits>")
            for t in traits:
                print('\t\t\t<trait id=%s/>' % quoteattr(t))
            print("\t\t</traits>")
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
            print("\t\t<item path=%s value=\"%d\"/>" % (quoteattr(m.group(1)),
                                                     ent_value_base(root, m.group(1))))
    print("\t</store>")
    print("</mp_pool>")


if __name__ == "__main__":
    main()
