# Testing

Three test programs are built with the game (see the readme for building). Run them from the
repository root, where the build puts the executables. `freeft_sp_test` and `freeft_mp_stress`
need the converted retail data in `data/` (`./convert -p <Fallout Tactics folder> all`).

Every program exits with status 0 when all its checks pass and 1 otherwise.

## freeft_tests: unit tests

```
./freeft_tests
```

Rule, formula and format checks against retail values (combat, character rules, perks, items,
campaign graph, triggers, saves, multiplayer messages, the MP review sheet and character creator
layouts and their text alignment, the 18 MP skills, tag skills and portraits in `.chr` files
and on the wire, the premades' tags, traits and SPECIAL, the creator's SPECIAL limits and trait
modifiers on custom characters, the SP sheet's character file dialog and its list order,
effective skills past 300, retail font metrics and text centring, and more). Most need only the
repository's own `data/`; the output ends with a "finished" line, and a failed check prints
`FAIL`. Every check must also pass when it is run next to converted retail data (a release
package's folder, where `data/` holds the retail locale, fonts and so on). Run from a folder
whose `data/gui/font/` holds the converted retail fonts, the font tests also check sample
string widths and advances of all six `fnt_*` strips against values worked out from retail's
rules ("retail font strips checked: 6 of 6", "retail font advances checked: 6 of 6").

## freeft_sp_test: single-player checks on the converted maps

With no mode option it loads every map under `data/maps/` (`.xml` and `.mod`), simulates it and
prints a PASS / FAIL table:

| Option | Meaning |
|---|---|
| `--all` | Test every map (the default when `--map` is not given) |
| `--map <name>` | Test one map (path relative to `data/maps/`) |
| `--list` | Print the maps found and exit |
| `--ticks <N>` | Simulation ticks per map, 1/60 s each (default 60) |
| `--max-maps <N>` | Test at most N maps |
| `--tb <0\|1\|2>` | Turn-based option during the run: 0 off (continuous), 1 individual, 2 squad turns; reports combat / turn changes |
| `--force <name>` | Put a retail random-encounter force (`campaign.txt` name; several separated by `;`) into missionY maps |

The other options run one group of checks and exit. `<map>` is a map file name such as
`mission01.xml`; `all` runs every map the check applies to.

| Option | What it checks |
|---|---|
| `--items <map>` | Retail item rules (chems and books, natural punches / kicks and melee modes, traps and their disarming), the SentryAI state across a save, the CTB persistent attack's commanded target (kept by Stop and hand commands and by a hit from it (retail bug A18), dropped by a move), the attack command (out-of-reach targets, refusal message, run bit, turn-based approach AP), and the turn-based move AP paid step by step: the walk stops where the AP, or the Alt-click reserve of the weapon mode's AP, run out, and a move stopped by the player, a hit, a blocker or a save and load keeps the AP of the steps not taken. It also checks that effective skills are not clamped: Metal Armour's Sneak -25 takes 10 % to -15 % and back, and a perk takes a 295 % skill to 315 %. An AI unit's turn-based move is paid the same way from its enemy-turn AP (nothing up front, it stops where they run out), and its turn ends once it is out of AP or has nothing left to do. The commanded target outside CTB: set by a CTB attack command, kept (unused) through TB and ITB, where an attack command neither sets nor clears it and the unit does not shoot it on its own turn; overwatch needs full AP, arms and ends the unit's (squad's) turn; off its turn the armed unit shoots its commanded target first even with sentry Off, and with Defensive and no attacker shoots the nearest seen enemy; the shot is free and disarms overwatch; the next turn start disarms it; back in CTB the target is shot again; a weapon taken out of the hand mid-walk restarts the walk animation (now unarmed) from its first frame. The overwatch flag is saved: a save (version 7) with it armed loads armed, and a save without it (version 6 and older) loads disarmed |
| `--encounters <map>` | A random encounter with four forces on a missionY map (e.g. `missionY01.xml`): each force's own player and team by its alignment (good on the squad's side, bad, critter), the all-hostile team matrix, two forces fighting each other, and a mid-mission save / load keeping it all |
| `--specials <map>` | World-map specials and traders: each fires only in its own world-map cell, the marker and its save |
| `--reentry <map>` | Leave a location map and come back: it is as it was left (units, bodies, doors, containers, triggers) |
| `--teams <map>` | Trigger team actions: alignment, Change Team, saved state; a squad hit on an AI unit lowers its team's alignment only when it does damage (retail bug A14) |
| `--breakables <map>` | Breakable scenery: damage, explosions, triggers |
| `--bunker-vehicles <map>` | Bunker vehicles: no shared motor pool, arrival in a vehicle (slot, riders inside, facing away from the spawn), hits never hurt the crew, crew ejected unhurt |
| `--endings <map\|all>` | Plays each campaign mission's triggers to its success ending |
| `--navi <map\|all>` | Every actor stands on its navigation map and can reach its route |
| `--ladders <map\|all>` | Climbs every ladder of the map up and down. On the first ladder of each map, a turn-based climb pays 1 AP per tile, stops on the ladder where the AP run out (the unit hangs there), and goes on up or down with the next move. Also on that ladder: Stop mid-climb leaves the unit hanging at once, a new move mid-climb paths from where the unit is, an attack, a stance change or a use given while climbing is refused and the climb goes on, an equip or a drop while climbing (or walking) is done at once and the move goes on, and a unit stopped 1 or 2 above the foot still hangs. It also checks the command reaction delay (a move waits 0.07 - 0.5 s or starts at once, a second command waits for the same delay) and that a new command empties the unit's queue (only the last of two commands runs). Armour put on or taken off mid-climb (up and down) and mid-walk, in real time, CTB, TB and ITB, changes the unit's sprite at once while it keeps its move, its climb or walk animation and arrives; an equip during a reaction delay empties the queue and keeps the delay; a unit standing still puts armour on and off at once with no animation; armour put on mid-walk is in a save and a unit spawned from it is armoured; after an armour swap mid-walk the walk animation starts again from its first frame |
| `--arrivals <map\|all>` | Squad arrival placement: spawn slots, ring search, the vehicle |
| `--npcs <map>` | Every actor has its retail sprite (unique actors, armour combos), a Looter takes its tagged item from a corpse, a Glowing One squad member doses NPCs |
| `--help` | Usage, with every option above |

## freeft_mp_stress: multiplayer checks

Runs a server and bot clients in one process (or connects to a server with `--connect`) and
prints `RESULT: PASS` or `RESULT: FAIL`. Run `./freeft_mp_stress --help` for every option. Use a
different `--port` for runs that overlap.

| Run | Command |
|---|---|
| Basic | `./freeft_mp_stress --clients 8 --ticks 120` |
| Out-of-sync report | `./freeft_mp_stress --desync --clients 3 --ticks 1500 --churn 0 --verify` |
| Hosted game (lobby, mission change, Start Game, late joiner) | `./freeft_mp_stress --hosted --clients 4 --squad-size 2 --map Skirmish/Junkyard.xml --ticks 2400 --churn 0 --verify` |
| Chems, books and traps from a hand; armour put on and taken off mid-walk (the server's unit walks on, the client sees the armoured sprite; checked with `--verify`) | `./freeft_mp_stress --chems --clients 4 --respawn` |
| Commanded target: bot00's soldier gets one attack command on a held enemy soldier; the server sets the commanded target, attacks it again with no further command (CTB AP permitting), and a move command clears it | `./freeft_mp_stress --commanded --clients 2 --ticks 1500 --churn 0 --verify` |
| Sentry modes in MP (CTB): bot00's soldier stands next to a held enemy soldier; in Off (the MP default) it does not shoot, the Aggressive button's message makes the server's SentryAI shoot with no attack command, the client sees the mode in the server's state, and Off again takes | `./freeft_mp_stress --sentry-mp --clients 2 --ticks 1800 --churn 0 --verify` |
| Overwatch in an MP turn-based game: on bot00's turn a soldier that walked (paying its own AP per step) is refused overwatch; a soldier with full AP arms it, its turn ends, and the client sees it armed; an enemy put next to it is shot for free and the shot disarms it. The turn timer makes sure bot00's squad gets a turn (the squads play in key order, not player order) | `./freeft_mp_stress --overwatch-mp --turn-time 8 --clients 2 --ticks 2400 --churn 0 --verify` |
| MP turn-based fight in Squad mode (each squad's turn in key order, each soldier's own AP) | `./freeft_mp_stress --squads --turn-based --clients 3 --ticks 2400 --churn 0 --verify` |
| MP turn-based fight in Individual mode, checked on the server every tick: one unit per group, the groups in key order (current PE x AP / max AP, highest first, equal keys in their last order), the active unit is the current group's, the next group follows in the list or the first one after the round's end, when every unit has its full AP again and its key is its PE; only the active unit has its turn. bot00 orders its other soldier to walk (refused) and the active one (paid per step), then ends the active soldier's turn: its leftover AP become its AC and the next group starts. The client sees the active unit, and the 3 s turn timer ends groups | `./freeft_mp_stress --squads --turn-based --individual --turn-time 3 --clients 3 --ticks 2400 --churn 0 --verify` |
| Out-of-sync report in an Individual turn-based game | `./freeft_mp_stress --desync --turn-based --individual --turn-time 3 --clients 3 --ticks 2400 --churn 0 --verify` |
| MP review sheet (Edit Char.): Level +, skill and perk points reach the server, a skill stops at retail's cap of 300, and Barter (raised on the sheet), all 18 skills, the tag skills and a creator portrait survive a `.chr` file and reach the server, and a premade's name plate is its locale name (`name_<Display Name>`). A second bot brings a creator-made Bruiser + Gifted human: the creator's limits hold, its current SPECIAL has the trait modifiers, base and current survive a `.chr` file, the server accepts it and refuses a tampered sheet | `./freeft_mp_stress --review-sheet --clients 3 --ticks 600 --churn 0 --verify` |

`--hosted`, `--skills`, `--chems`, `--medic`, `--desync`, `--commanded`, `--sentry-mp`,
`--overwatch-mp` and `--review-sheet` imply `--squads`; `--overwatch-mp` implies `--turn-based`
(the server's turn-based option, Squad mode); `--individual` makes it Individual mode (with
`--turn-based` or alone), and `--turn-time <s>` sets the turn time limit;
`--review-sheet` turns Custom Characters on. The `--hosted` checks run with `--verify`, and the
late-joiner check needs more than 2 clients. `--desync`, `--commanded`, `--sentry-mp` and `--overwatch-mp` need `--churn 0`,
because a reconnect is a new player. The default map is `mission02.mod`.

## Full regression set

This is the set that each change to the retail-parity line is run against. All of it should
pass (0 failures, `RESULT: PASS`):

```
./freeft_tests
./freeft_sp_test --all
./freeft_sp_test --items mission01.xml
./freeft_sp_test --specials mission01.xml
for m in mission01.xml MissionZ03.xml bunker02.xml; do ./freeft_sp_test --reentry $m; done
./freeft_sp_test --teams mission01.xml
./freeft_sp_test --encounters missionY01.xml
for m in mission10.xml mission06.xml mission23.xml; do ./freeft_sp_test --breakables $m; done
for b in bunker01.xml bunker03.xml; do ./freeft_sp_test --bunker-vehicles $b; done
./freeft_sp_test --endings all
./freeft_sp_test --all --tb 2 --ticks 1500
./freeft_sp_test --all --tb 1 --ticks 1500
./freeft_sp_test --navi all
./freeft_sp_test --ladders all
./freeft_sp_test --arrivals all
for m in mission06.xml mission11.xml mission23.xml; do ./freeft_sp_test --npcs $m; done
./freeft_mp_stress --clients 8 --ticks 120 --port 29411
./freeft_mp_stress --desync --clients 3 --ticks 1500 --churn 0 --verify --port 29412
./freeft_mp_stress --hosted --clients 4 --squad-size 2 --map Skirmish/Junkyard.xml --ticks 2400 --churn 0 --verify --port 29413
./freeft_mp_stress --chems --clients 4 --respawn --port 29414
./freeft_mp_stress --review-sheet --clients 3 --ticks 600 --churn 0 --verify --port 29415
./freeft_mp_stress --chems --respawn --clients 4 --ticks 2400 --churn 0 --verify --port 29416
./freeft_mp_stress --commanded --clients 2 --ticks 1500 --churn 0 --verify --port 29417
./freeft_mp_stress --sentry-mp --clients 2 --ticks 1800 --churn 0 --verify --port 29418
./freeft_mp_stress --overwatch-mp --turn-time 8 --clients 2 --ticks 2400 --churn 0 --verify --port 29419
./freeft_mp_stress --squads --turn-based --clients 3 --ticks 2400 --churn 0 --verify --port 29410
./freeft_mp_stress --squads --turn-based --individual --turn-time 3 --clients 3 --ticks 2400 --churn 0 --verify --port 29420
./freeft_mp_stress --desync --turn-based --individual --turn-time 3 --clients 3 --ticks 2400 --churn 0 --verify --port 29421
```

The longest runs (`--all --tb 2 --ticks 1500`, `--endings all`) take several minutes each.

Run `./freeft_tests` twice: from the repository root (only its own `data/`) and from the folder
with the converted retail data, where the other programs run. Both runs must pass every check.

## Continuous integration

`.github/workflows/test.yml` runs on every push and pull request. It builds Release packages on
Windows (x64), Linux (x64) and macOS (arm64), runs `./freeft_tests` on each (it needs only the
repository's `data/`), and uploads the packages as artifacts of the run; see
[release.md](release.md). It also checks the formatting (`python tools/format.py -c` with
clang-format 20 for C++, black for `tools/`); that check does not fail the run, because most of
the older sources are not formatted. CI has no retail data, so it does not run the other tests
above.
