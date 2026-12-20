# Retail bug fixes (retail-bugfix line)

The `retail-bugfix` line is the retail-parity port (`retail-parity-v1.0.0`) with the bugs that
shipped in retail Fallout Tactics 1.27 fixed. Everything that is not listed here still behaves
exactly as retail does ([retail-parity.md](retail-parity.md)).

A "bug" here is something retail implemented that does not work as evidently intended: a wrong
formula or sign, a check that can never pass, a lookup that misses, a counter counted twice.
Odd but deliberate design stays as it is, for example no XP carry-over in multiplayer (MP is
point-buy) and the unwearable DevilThorn Coat (an easter egg).

Each row: the retail bug, what this line does instead, and the test that checks it.

## Combat

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## Character, stats, perks, skills, XP

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## Items, inventory, trading

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|
| I2 | Stealing while climbing charged the steal AP (dispatcher 0x5747e0 -> 0x570400), then 0x559920 refused the climber (vfunc 0x378): the AP were lost. | The climb check runs with the other thief checks, before the AP are charged (SP `stealItem`, MP `mpSteal`). Evidence: every other refusal of 0x559920 (dead thief, knocked out) costs nothing. | `freeft_sp_test --ladders` (fin26 block: "steal while climbing: refused, no AP spent") |
| I3 | The AI heal pick (0x56e0e0, value 0x5c5210) scored only the instant hitPoints roll, so the super stimpak (timed stages only) scored 0 and AI units never used it. | An item without an instant hitPoints roll is scored, and heals, by its first timed stage's hitPoints (super stimpak +75), like the roll of an instant item. NPCs have no stat sheet, so the later -3 / -6 stages do not run for them. Evidence: the picker exists to choose the best healing item; the super stimpak is one ("A very powerful healing chem"). | `freeft_sp_test --items mission01.xml` ("AI uses the super stimpak: +75 HP"); `testBugfixBfwItemsWorldMap` |
| I4 | Not fixed: see "Not fixed" (hands taking unusable items is documented in the manual). | | |
| I5 | The prototype pulse rifle's description says "Min ST: 3." but its .ent has no Requirements. | The text is right: `yk42b_pulse_rifle` needs ST 3 (data/tables.fods `min_str`). Evidence: prototypePulseRifle.ent is the only player weapon in the game without a Requirements entry (every other rifle, pistol, SMG, heavy weapon has one); the only weapons without one are natural attacks, a demo knife and mission props. `verify_items.py` lists it as a known difference. | `freeft_sp_test --items mission01.xml` ("prototype pulse rifle needs ST 3"); `tools/retail_items/verify_items.py` (KNOWN entry) |
| I6 | ammo50CalDU's "Ammo Variant" is misspelt "Depleted Uranuim", so the weapon's Ammo line missed the locale key `name_Depleted Uranium`. | The DU ammo shows "Depleted Uranium" (the ammo.txt text), `retailAmmoVariant`. | `testBugfixBfwItemsWorldMap` |

## AI

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## Campaign, missions, scripts

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|
| M1 | ActionMissionComplete (0x68a4ac) called IncMissionsCom (0x56ce20) every time it ran; the mission's trigger and the bunker's CVAR trigger both run it, so each mission counted twice towards rank. | A mission credits the squad once: `markMissionComplete` remembers it in the saved campaign variables (`freeft_mission_credited_<map>`; no save format change). | `freeft_sp_test --items mission01.xml` ("a mission completed twice counts once") |
| M2 | Mission 1 sets its death text to M01_FAILUREA1, which is not in the locale: the Failure window was empty. | Set Death Text maps M01_FAILUREA1 to M01_FAILUREA, mission01's only leader-death line (MIS_01_Speech.txt, "FAILURE NOTICES"); no new text. | `freeft_sp_test --items mission01.xml` ("mission01 death text uses M01_FAILUREA") |
| M3 | Not fixed: see "Not fixed". | | |
| M4 | Not fixed: see "Not fixed". | | |

## World map, random encounters

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|
| W1 | Encounter member level = max(1, L + min(\|L - P\|, 6)): abs() before the clamp(-3, 6) (0x6ade4d..0x6adeb9) made the -3 floor dead, so members were never below L. | max(1, L + clamp(P - L, -3, 6)): members follow the main character's level P, from L - 3 to L + 6. Evidence: the clamp's -3 floor only means anything for a signed difference. | `testRules9BinaryAnswers`, `testBugfixBfwItemsWorldMap` |
| W2 | Member count = trunc(min + (max - min) x rand15 / 32768) (0x6add62..0x6add88): max was reached only when min = max. | trunc(min + (max - min + 1) x rand15 / 32768): every count of min..max, evenly. | `testRules9BinaryAnswers`, `testBugfixBfwItemsWorldMap` |
| W3 | Landscape pick (0x6bab20): first running sum >= r, and r = 0 returned landscape 0 (missionY01) whatever the cell lists, so a landscape of weight 0 could be chosen. | First running sum > r, as the force pick (0x6bb244) does; a zero weight is never picked, an all-zero list picks none. | `testWorld7WorldMapAndVehicles`, `testBugfixBfwItemsWorldMap` |
| W4 | Month picture index clamp(month, 0, 11) into months/00..11, but the archive has months/01..12: December showed NOV. | clamp(month, 1, 12): each month shows its own picture (December DEC). | `testRules9BinaryAnswers`, `testBugfixBfwItemsWorldMap` |
| W5 | World-map saves stored uninitialised HP (0xcfcfcfcf, 0x4bfea0), so the load list drew every face grey (0x4bf640). | World-map saves store each member's HP (from the roster: killed 0, else the stored HP) and the face tint follows it on the world map too. | `testBlk3SaveListPictures` (save tint), `testBugfixBfwItemsWorldMap` |

## UI and text

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## Multiplayer

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## Engine and data

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## Not fixed

Bugs from the list that this line leaves as retail has them, and why.

| # | Retail bug | Why it is not fixed |
|---|---|---|
| I4 | Hands take items the unit cannot use; they only turn red. | Not a bug: the manual (game bar, hand slots) says "If your race, stance or strength won't let you use the item, the item will turn red.", so holding an unusable item in a hand is the designed state, and the red bay (0x4924b0) exists for it. |
| M3 | Mission 25 "PRESERVE - Reset Terminals" does nothing (plain Switch, empty state setter 0x50fd90). | A working reset breaks the mission: the trigger is repeatable "Always" and sits before "VICTORY CONDITIONS" and "Head Terminal - Has Head" in the list order, on the same 1 s tick, so it clears the terminal use before they check it. Tried: with the reset, `freeft_sp_test --endings mission25.xml` never finishes the mission. The intended reset timing is not knowable. |
| M4 | Special encounter Z27 (Evereddy Bunny) can never fire. | It has no bos.cam cell to fire from and its actors' sprite is in no archive: firing it needs new content (a cell weight and art). |
