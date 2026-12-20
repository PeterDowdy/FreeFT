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
| A1 | AI reaction fire never fires: the TB turn end (0x513490) arms it and 0x518ec0 disarms it with AP / max AP (vfunc 0x5a4) against 1.0, and every turn starts at full AP | The turn end arms it when the unit kept more than 1 AP; it disarms below 1 AP; a shot is paid from the AP kept. Evidence: the BaseAI think's own "AP left" test (0x512d6f) calls the neighbouring vfunc 0x5a0 (AP) against the same 1.0 constant (0x7fc564) | `testBugfixAiRetailBugsA1toA12`, `testAi15AttackCheckHandSwap` |
| A3 | Cover picker (0x515990): the x-centring branch tests \|dx\| twice and never runs; back-off cover had to be at least as far from the unit as the target | \|dz\| > 2\|dx\| centres the spot along x (mirror of the z branch); back-off / retreat cover must be farther from the target than the unit (mirror of the approach test) | `testBugfixAiRetailBugsA1toA12`, `testAi10DemeanourBodies` |
| A4 | Seven sites call 0x51e7b0 with "Flee", which names no demeanour ("MoveFlee"), so nothing happens and Attack just ends | They bump MoveFlee (bump 1.0). The sites are the attack move with a dead target (0x51520d), Attack's "Flee move state" check (0x519db0) and the cornered-unit routine 0x5192e0, now ported: a unit that dodged, whose attack fails on range / too close, that repeated the same move 3 times (0x525b00 history, +0x22d), is hurt and took damage within 30 s first crouches, then goes prone against a visible hostile, then walks to tall cover (picker mode 7, +-15 tiles), and when none is left or it was hurt less than 2 s ago with no target, flees (MoveFlee skips its Aggression gate for it, 0x51b2c9; it ignores events while cornered, 0x51e1dd) | `testBugfixAiRetailBugsA1toA12` |
| A5 | The Flee controller setup (0x530020) raises "ovverideFlee" (0x5301b8), so the event lookup fails | "Player Move State - Flee" raises overrideFlee on the player's units: MoveFlee + 20 (aitable), so they flee from their nearest threat | `testBugfixAiRetailBugsA1toA12` |
| A6 | 0x52bc40 walks the controller records only for Waypoints / RandomWaypoints / Follow; PerimeterZone reads an uninitialised vector, so its units stay | PerimeterZone units walk the 8 records 0x52f720 builds (corners and edge middles of the Working Zone box, each linked to the next; "Anywhere" = the map). Flee and Deactivate build no records and still stay (Flee units flee in MoveFlee, Deactivate ones are off). No shipped map uses it | (no retail map uses PerimeterZone with a player; code path shared with Waypoints, `--navi all`) |
| A7 | "Player Priority - Kill Player" (0x67e600) passes the urgency to the Aggression setter (controller vfunc 0x1d8) and ignores its Kill Player field | Every unit of the Kill Player player becomes a Kill Unit style target of the AI player's units (+10 score, candidate once seen) while the urgency is > 0; Aggression is no longer changed. Missing "With Urgency" is its default 5 (0x67e7ad / 0x67ebb1), e.g. MissionZ14 NukaGuy. Used by mission07, mission15, MissionZ14 | `testBugfixAiRetailBugsA1toA12` (score), sp_test `--all` / `--endings all` |
| A8 | Kill Unit (+10, 0x5206f0) counted only for an already hostile unit | A Kill Unit target scores and is a target candidate (once seen) whatever its alignment. Used by mission06 (captives) and mission07 (Beast Lord Master) | `testBugfixAiRetailBugsA1toA12` |
| A9 | BaseAI +0x21b ("dodged") is 1 from the constructor, so units that never dodged dropped their target half the time while the Attack floor was down | It starts clear: only a dodge sets it (Attack start clears it) | `testBugfixAiRetailBugsA1toA12` |
| A10 | With no controller event record the Attack floor (0x52d6b0) returns 1: held for good | No tookDamage / seeTarget / hearCombat record: no floor | `testBugfixAiRetailBugsA1toA12`, `testAi10DemeanourBodies` |
| A11 | The backpack weapon with the best hit chance (0x520ac0 C) was equipped only if it reached farther, so a better short-range weapon was never drawn | It is equipped when its hit chance beats the active weapon's (an empty active hand counts 0) | `testBugfixAiRetailBugsA1toA12` |
| A12 | Weapons were ranked by the byte hit chance (0x521f90): many ties, later items won | Ranked by the full hit chance (exact ties: the later item, as before) | `testBugfixAiRetailBugsA1toA12` |

## Campaign, missions, scripts

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

## World map, random encounters

| # | Retail bug | Fixed behaviour | Test |
|---|---|---|---|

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
| A2 | MoveCover can never be on top (base 0.3, no nature or event weight) | The aitable data give MoveCover 0 for every nature and every event, so there is no intended weight to restore, and no code bumps it by name. Making it win would mean inventing weights. Cover-seeking does run inside Attack: Use Cover attack moves (0x515990) and the cornered routine 0x5192e0 (A4) |
