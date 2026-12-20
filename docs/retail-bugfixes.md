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

## AI

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## Campaign, missions, scripts

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## World map, random encounters

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## UI and text

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|
| U2 | The attack check asks for "CombatBadWeapon" (flag 0x04), "CombatBadStats", "CombatTooInjured" and "CombatTooClose", which combat.txt does not have (0x624cf0) | The refusal shows the key combat.txt has for it: CombatFailBadWeapon "Not a weapon, or valid weapon mode.", CombatFailBadStats, CombatFailTooInjured, CombatFailTooClose. Evidence: the other seven flags already use the CombatFail* keys, and combat.txt defines exactly these four with the Fail prefix | `testAi15AttackCheckHandSwap`, `testBugfixUiText` (every flag maps to a CombatFail* key); `sp_test --items` (stimpak in the hand refused) |
| U3 | A repaired item's log says "repaired for 0 points of damage" from the second repair on: `<amount>` is the XP given (0x62e0e0, 0x5c2730) | `<amount>` is the repair amount, 15 (the value 0x5c2730 feeds to the XP clamp), on every repair; the XP is still given once per item (`xpflag`) | `sp_test --items mission01.xml` (second repair: no XP, "repaired for 15 points") |
| U4 | The TB move cursor prices the whole path with one factor from the unit's state now, so a ladder path from the ground shows the walking cost (0x4a2840 -> 0x55aff0) | The cursor prices the path the way the move pays it (0x55ba20, per step): its ladder climbs (`Path::climbLength`) at the climb rate, the rest at the stance rate | `testBugfixUiText` (6 tiles + a 9-unit climb); `testFin25ClimbCommandsCursor` |
| U5 | The creator's HAIR / SKIN / OTHER lists show an entry, but nothing applies it until one is picked (0x662be0(0) fires no change, 0x45e163), so the character keeps its own colours | On open, each list's shown entry is applied as if picked (`creatorShownColorPicks`); a real pick stays | `testBugfixUiText` |
| U6 | Edit fields ignore the first input: typing in the save Description field does nothing until it is clicked, and retail ignored the first OK after typing (R6.3) | The Description field opens with the focus and its text selected, as after that click: the first key replaces the text, and Enter / OK accept at once. The other retail edit wells (MP password, name boxes) already had the focus at once; FreeFT never had the first-OK loss | Code review: `SaveLoadScreen::openPopup` (`popupEditFocused()`); the save screen is not linked into the headless tests |
| U7 | Jax's description says "He's good with small guns, big guns and energy weapons", but recruits/hm05.ent tags Small Guns / Melee / Steal | The description is taken as the intent: Jax is tagged Small Guns, Big Guns and Energy Weapons. Evidence: his tags are byte for byte those of Babs (go01.ent, a thief whose text says so), and every other recruit's tags match its description. Fixed in `tools/gen_retail_campaign.py` and the generated table | `testBugfixUiText` |
| U8 | The battle track pick takes the best of tracks 1..8 starting at 7, so track 0 (MX_BA_RAI, the raiders') never plays (0x4f4ab0) | All 9 tracks compete; GEN still wins ties and fights with no foes, mission26 still plays FIN. Raider fights now play MX_BA_RAI, which ships with the game | `testRetailBattleMusic` |

## Multiplayer

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|
| P1 | Out of sync is never detected: the local checksum frames are built only when the debug byte 0x8bdd90 is set, which nothing writes | Already covered by the port: FreeFT's server is authoritative, so the game state cannot drift between clients; what can differ is the loaded data. Level info carries the server's `World::levelChecksum()` (tiles and boxes), and a client whose map differs sends the out-of-sync message (retail 0xcf): it sees my_out_of_sync, the others out_of_sync with its name. No code change on this line | `mp_stress --desync` (exactly one out_of_sync report, map checksums match on every client) |
| P2 | A player whose RECRUITS time ran out (back in the lobby with no squad) still holds the all-squads-ready gate, so nobody can start until he leaves or is kicked (0x63e090 / 0x63e0d0, record +5) | Such a player holds neither the release nor the start (`mpStartGateStep`); the others' squads spawn | `testMp14ConnectingGate` (timed-out player: the gate releases) |
| P3 | Random time of day uses rand % 23, so 23:00 never comes up (0x48edf0) | rand15 % 24: any hour 0..23 | `testMp9RetailMpRules` |

## Engine and data

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|
| E1 | Two mission 19 ladders, (648,60,327) and (656,64,294), end 45 units above the ground with no tile top under them, so they can't be used | A ladder column with no tile top within the foot drop under or next to its foot (`Column::foot_in_air`) reaches down to the floor under it (up to 64 units): the climb starts on that floor. Only those two ladders in the game qualify | `sp_test --ladders mission19.xml` / `all` (23 of 23 mission19 ladders climbed; both reach the floor at y 15) |
| E2 | RaiderMaleHuge's climb sequences move 0.0571 of its walk speed, the others 0.4 - 0.9 | 0.5714, the value of RaiderMaleLarge and most human sprites: 0.0571 is exactly a tenth of it (a decimal slip in the .spr data) | `testBugfixEngineData`, `testWorld10RetailWorld` |
| E3 | The environment music picks `<base>` + (rand % 2 + 1); for an _SP1 base there is no "2" file, so half the picks play nothing (0x4f4626..0x4f4851) | A picked variant whose file is missing plays the other one (`envMusicVariant`); nothing changes where both exist | `testBugfixEngineData` |
| E4 | The arriving vehicle is placed at formation slot 3, but the ring search always starts at ring 1, so slot 3 itself is never used (0x4f6720 -> 0x506660 / 0x506820) | The vehicle's slot is tested first (ring 0), then the rings as before; units on foot are unchanged. In an empty bunker the APC / Hummer / Tank now land on slot 3, (-1.5, 0), instead of retail's (-1.75, -0.25) | `testVeh17RetailArrivalPlacement` (`test_start`), `sp_test --bunker-vehicles` (new expectations), `--arrivals all` |
| E5 | A big unit that does not fit at its start gets no path: retail's A* never tests the start node and needs the full footprint free next to it (0x5355c0 / 0x511370) | Already covered by the port: the path search (`World::naviMapAt`) starts from any quad of the unit's own size within 4 cells, and when there is none falls back to the biggest smaller navi map (the port concession kept from retail-parity, ai12 / ai13 / bin5), so a wedged unit still moves. No code change on this line | `sp_test --navi all` |
| E7 | Several MP premades have base SPECIAL outside the creator rules (mp_go02 PE 15 over the ghoul max 14, mp_ra04 human ST 11, five Gifted premades with CH 0); only the current-value clamp hid it | A loaded base SPECIAL (`<special base="1">`) is clamped to the race's statbase [min, max] (races.txt), the range the creator allows (`premadeBaseSpecialInRange`); the current value is base + traits as before. mp_go04: CH 1 + Gifted = 2 (retail 1) | `testBugfixEngineData` (every pool premade in range), `testUi26ChrDialogAndPremadeSpecial` |

## Not fixed

Bugs from the list that this line leaves as retail has them, and why.

| # | Retail bug | Why it is not fixed |
|---|---|---|
| U1 | The cursor_wait line (`AnimatedCursor("gui/cursor/normal", Point(1,1), 2, 500)`) does not parse, so there is no wait cursor | The line's intent is the normal arrow animated over 2 frames at 500 ms, but gui/cursor/normal.zar is one 30x30 frame and no wait art ships (the old `Cursor("gui/cursor/wait")` line is commented out and its file does not exist). A parsed cursor_wait would show the same arrow retail shows; a visible wait cursor would need art that does not exist |
| E6 | alarmTrap.ent's Effect / Requirements hold pointer-like garbage (uninitialised memory saved by the editor) | Nothing visible: the converter ignores those fields, and retail's effect of them is unknown, so there is nothing to correct |
