# Retail parity: how close this port is to Fallout Tactics 1.27

This port aims to play exactly like retail Fallout Tactics: Brotherhood of Steel 1.27. This page
says what that means, where the rules come from, and which known differences are left.

## Rules of the port

* **Retail behaviour wins.** Where FreeFT and 1.27 differ, the port does what 1.27 does.
* **Retail quirks and bugs are parity.** Odd retail behaviour is kept on purpose. Examples: the
  critical-table column-walk bug, the completed-missions count raised twice, XP for squadmate kills, no
  XP carried over between multiplayer games, the left-arm-only cripple term, the Chauchat's 0-0
  damage, the once-per-object `xpflag` rule, the empty mission 1 failure text, "repaired for 0
  points", and the uninitialised HP drawn for faces in world-map saves. Fixes for retail bugs go
  to `main`, never to `retail-parity`.
* **FreeFT-only features are removed.** Examples: FreeFT's mechanic screen and vehicle fuel,
  free roaming / camping / terrain on the world map, the ending-choice dialog, the synthetic
  mission debrief, FreeFT's toolbar, hotkeys, key hints and overlay labels, options retail does
  not have, FreeFT-only items, explosion breaching, the force-based knockdown roll, the fumble
  table, the Shift-click burst, the 60-unit hearing radius and the race choice in the
  single-player character creator.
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
| Lighting | The light shadow trace uses FreeFT's tile boxes and skips floor tiles. Retail traces through its world collision grid (0x6e73e0; LineSearch, callback 0x707110) using each object's collision shape and flags. | The converter does not have retail's per-object collision shapes. The results match the measured retail lighting. |
| AI / navigation | A unit that does not fit its own navigation map at its spawn point uses the next smaller map (`World::naviMapAt`). Retail tests the unit's full box on its cell grid (0x55d660 -> 0x5346d0 / 0x5355c0 / 0x511370) and gives a unit with no free cell next to it no path at all. | FreeFT's navigation maps are a conversion, not retail's cell grid, so dropping the fallback would not match retail exactly. |

### Won't fix (no retail source)

| Area | Difference | Why |
|---|---|---|
| Random encounters | The EnergizerBunny ("Evereddy Bunny") actors of the missionZ27 special are dropped. | Their sprite is in none of the retail archives, and retail never loads Z27 (it has no world-map cell). A stand-in would be content retail does not have. |

### Open at the time of writing

| Area | Difference | Retail source |
|---|---|---|
| Combat | Alt-click move: retail keeps the active weapon mode's AP in reserve, so in turn-based modes the move stops before the AP drop below what a shot costs. The port has no Alt-click move. | 0x49c730 (click flag 0x40), 0x631610, 0x546100 (+0x102f reserve), 0x55ba20 |
| Combat | A turn-based move is charged in full when it starts. Retail charges each step, so an interrupted retail move keeps the AP of the steps not taken. (The approach move of an attack command already pays per step.) | 0x55ba20 |
| Random encounters | Retail makes the forces of one encounter hostile to each other (team alignment matrix, one team per force), so for example raiders and wolves fight. The port puts every hostile force on one side. | 0x4f7690 (world +0x520) |
| Multiplayer UI | MP "Edit Char." should open the retail character review sheet (not editable, DONE / CANCEL). The port reopens the character creation dialog. | 0x4a9fd0 (WCharacter flags 0x60) |

### FreeFT's own formats and tools

These are not gameplay differences, but they are not retail either:

* Converted data is in FreeFT's formats (`.sprite`, `.tile`, map `.xml`), made by `convert`.
* Saves are FreeFT XML files in `data/saves/` (save format version 6), with retail's save header
  data (description, leader, location, date, faces, pictures). Retail `.sav` files cannot be
  loaded.
* Movies are decoded by an external `ffmpeg`. Retail uses the Bink player.
* `editor` (map / tile editor) and `lobby_server` are FreeFT programs, not retail ones.
