# Retail parity: how close this port is to Fallout Tactics 1.27

This port aims to play exactly like retail Fallout Tactics: Brotherhood of Steel 1.27. This page
says what that means, where the rules come from, and which known differences are left.

On the `retail-bugfix-1.0.0` branch the bugs that shipped in retail are fixed; that branch's
changes from this page are listed in [retail-bugfixes.md](retail-bugfixes.md). Everything else
here applies to both lines.

## Rules of the port

* **Retail behaviour wins.** Where FreeFT and 1.27 differ, the port does what 1.27 does.
* **Retail quirks and bugs are parity.** Odd retail behaviour is kept on purpose. Examples: the
  critical-table column-walk bug, the completed-missions count raised twice, no
  XP carried over between multiplayer games, the left-arm-only cripple term, the Chauchat's 0-0
  damage, the empty mission 1 failure text, and the
  uninitialised HP drawn for faces in world-map saves. On `retail-parity` all of these
  are kept; fixes for retail bugs go to `retail-bugfix-1.0.0` and `main`, never to
  `retail-parity`.
* **FreeFT-only features are removed.** Examples: FreeFT's mechanic screen and vehicle fuel,
  free roaming / camping / terrain on the world map, the ending-choice dialog, the synthetic
  mission debrief, FreeFT's toolbar, hotkeys, key hints and overlay labels, options retail does
  not have, FreeFT-only items, explosion breaching, the force-based knockdown roll, the fumble
  table, the Shift-click burst, the 60-unit hearing radius, FreeFT's own overwatch (nearest moving
  enemy, AP charged, switched off again by the button; retail's overwatch is the SentryAI
  shooting off the unit's turn) and the race choice in the single-player character creator.
* **No invented content.** Where retail has no data (for example missing art), the port does not
  make something up.

## Where the rules come from

* The retail data: `.ent`, `.mis`, `.cam` and the `tables/` and `locale/` text, read by `convert`
  and by the scripts in `tools/` (see [tools.md](tools.md)).
* The retail manual.
* Measurements in the retail game (saves, screenshots, lab runs).
* The retail executable, BOS.exe 1.27. Rules taken from it carry the function or table address in
  a code comment, for example `0x54b720` (Actor::ApplyImpact) or `0x615e80` (hit chance terms).

The full catalogue of retail systems and the per-pass notes are kept outside this repository.

## Known differences from retail

### Port concessions (kept on purpose)

| Area | Difference | Why |
|---|---|---|
| Multiplayer | FreeFT uses its own server-authoritative UDP protocol. Retail uses DirectPlay peer messaging, so this port cannot play against retail clients or servers. | Matching retail on the wire would need the DirectPlay protocol. Retail's out-of-sync report (0x632c90) is modelled. |
| Multiplayer | Turn-based games: a soldier or squad that joins or respawns during the game gets its turn group at the next round's end, when the groups are re-sorted. With more than 16 groups, groups with equal keys keep their last order; retail's introsort (0x5106a0) may swap them. | How retail adds a respawned unit to its turn groups is not decoded, and the introsort's swap order depends on the memory layout of its group vector. Up to 16 groups (16 soldiers in Individual mode) the order is retail's. |
| Lighting | The light shadow trace uses FreeFT's tile boxes and skips floor tiles. Retail traces through its world collision grid (0x6e73e0; LineSearch, callback 0x707110) using each object's collision shape and flags. | The converter does not have retail's per-object collision shapes. The results match the measured retail lighting. |
| AI / navigation | A unit that does not fit its own navigation map at its spawn point uses the next smaller map (`World::naviMapAt`). Retail tests the unit's full box on its cell grid (0x55d660 -> 0x5346d0 / 0x5355c0 / 0x511370) and gives a unit with no free cell next to it no path at all. | FreeFT's navigation maps are a conversion, not retail's cell grid, so dropping the fallback would not match retail exactly. |

### Won't fix (no retail source)

| Area | Difference | Why |
|---|---|---|
| Random encounters | The EnergizerBunny ("Evereddy Bunny") actors of the missionZ27 special are dropped. | Their sprite is in none of the retail archives, and retail never loads Z27 (it has no world-map cell). A stand-in would be content retail does not have. |

### Open at the time of writing

None.

### FreeFT's own formats and tools

These are not gameplay differences, but they are not retail either:

* Converted data is in FreeFT's formats (`.sprite`, `.tile`, map `.xml`), made by `convert`.
* Saves are FreeFT XML files in `data/saves/` (save format version 7), with retail's save header
  data (description, leader, location, date, faces, pictures). Retail `.sav` files cannot be
  loaded.
* Characters are FreeFT `.chr` XML files in `data/characters/` (SPECIAL, skills, tag skills,
  traits, perks, portrait, XP, kit). Retail writes its actor `.chr` to `user/char/`. Like
  retail's, a `.chr` holds the base SPECIAL (format 3, `<special base="1">`); the game adds the
  trait modifiers (Bruiser ST +2, Small Frame AG +1, Gifted +1 each, ...) and clamps the
  current value to 1 .. racial maximum + 2, for custom characters as for premades. Files from
  before format 3 load their SPECIAL as the current values, as before. The SP
  character sheet's SAVE (shown, as in retail, only for a character made in the creator) opens
  retail's character file dialog (Save Character: the character and the `.chr` files, a file
  name box, the invalid-name, no-name and overwrite prompts, DELETE) and writes
  `data/characters/<name>.chr`; MP Create / Edit Char. read them. Both list the files in the
  order retail's directory walk gives on NTFS (names compared case-insensitively), on every
  system. The MP premades come from
  `data/mp_pool.xml`, which `tools/extract_mp_pool.py` makes from the retail premade `.chr`
  files (their tags, traits, bought skill points and base SPECIAL as stored, e.g. mp_dc04's
  ST 11; the game adds the trait modifiers and clamps the current value to 1 .. racial
  maximum + 2, as retail does).
* Fonts: the retail `gui/font/fnt_*.png` strips are built into fonts as BOS.exe builds them
  (cells start after their marker, every row kept, the space one column wider, `fnt_lite`
  spacing -1 and `fnt_monitor_outline` -2), so text widths are retail's. Centred and
  right-aligned text is placed as retail places it: on the text's advance width, with the
  half-width truncated. One difference remains in FreeFT's font code: it measures a string's
  last character by its glyph, so where FreeFT measures text (word wrap, boxes sized to their
  text) a `fnt_monitor_outline` string is 1 px wider than in retail. Its glyphs overlap by 2 px,
  and cutting the glyph would lose ink.
* Movies are decoded by an external `ffmpeg`. Retail uses the Bink player.
* `editor` (map / tile editor) and `lobby_server` are FreeFT programs, not retail ones.
