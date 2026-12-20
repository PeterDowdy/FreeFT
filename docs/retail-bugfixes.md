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
| A13 | The AI attack execute (0x519d50) let the AP flag 0x80 hide every other attack-check flag, and a weapon reaching 5+ tiles kept mode "fire" with flags set: the AI fired out of range or without ammo and the attack was refused. | Only an AP shortfall alone leaves the attack clear. Any other flag makes a long weapon move up (approach), as the short-range branch of the same function already does, and the attack order is sent only when the check is clear. Evidence: the sister branch (range < 5) approaches on any flag; the flag exists to stop the attack. | `testBugfixAiAttackAndSentry`, `testAi15AttackCheckHandSwap` (`aiAttackMoveFlags`) |
| A14 | Every damage event on an AI unit, even 0 after armour, lowered its team's alignment by 1 (0x54bb73 -> 0x502200); a base entry of 0 never drifts back, so one harmless hit made a neutral team hostile for good. | Only a hit that does damage (after armour, difficulty and friendly-fire scaling) lowers the alignment. The event is the damage event (0x54b720), and FreeFT's other damage reactions (last attacker, wake-up) already need damage > 0. Real attacks keep retail's rule (a damaging hit on a neutral still turns it hostile; the base-0 no-drift is left as retail). | `--teams mission01.xml` ("0-damage hit ... alignment stays", "8-damage hit") |
| A15 | The SentryAI search (0x53f480) took the nearest target even when it was out of range or under the accuracy threshold; the think then shot nothing while another enemy was in reach. | Defensive (attackers list) and the general search take the nearest target that passes the think's own range / threshold gate (`retailSentryShot`), the nearest one only when none does. SP and MP. | `testBugfixAiAttackAndSentry` (`retailSentrySearch` with `ready`) |
| A16 | An empty active Hand2 always kicks, an empty Hand1 never kicks. | Not fixed: see the Not fixed table. | - |
| A17 | AI units with a melee active attack swapped to the empty other hand's natural attack (the kick) with 30 % per 2 s weapon evaluation (0x520ac0 step B), and back. | The empty other hand's natural attack is a swap candidate only when the active hand holds no weapon (natural against natural: the deathclaw's claw and gore, an unarmed punch / kick). A unit holding a weapon keeps it; a weapon in the other hand still swaps as before. Evidence: step B is the weapon-item evaluation; the natural attack reaches it only through the generic hand-item accessor 0x5581a0. | `testBugfixAiKickTauntsWaypoints` (`aiOtherHandHasAttackItem`) |
| A18 | Being hit by a hostile (0x53ef80 -> 0x2c4) dropped the commanded target (the CTB persistent attack), even when the shooter was that target; an Off sentry then stopped attacking. | A hit drops only the current sentry target and lists the attacker; the commanded target, a player's command, stays until a new command or its death (as for every other non-command event, fin27). The search still looks at it first. SP and MP. | `--items mission01.xml` (ai17 sentry: "hit by its target: commanded target kept", "the persistent attack goes on") |
| A19 | The search kept the commanded target only while the unit saw it (0x53f480), so an unseen commanded target was never walked up to. | A living commanded target is kept seen or not; while the unit does not see it the think walks up to it (the 1 s sentry walk-up, any weapon) and the CTB persistent attack waits instead of firing blind. An overwatch think off the unit's turn keeps retail's seen test (it never walks). SP and MP. | `testBugfixAiAttackAndSentry` (`retailSentryShot` `commanded_seen`) |
| A20 | The taunt table (0x52ac10) has Damage (0.5) and hit-location (Torso / Head / Groin 1.0; Eyes / Arm / Leg 0) chances and taunts.txt has their lines, but only Advance, Flee, Attack and Missed were ever raised. | After an attack that did damage, the (non-squad, living) target raises its hit location (aimed or critical hit with a location), else Damage, with the table's chances and the controller's cooldown. Eyes / Arm / Leg keep the table's 0. | `testBugfixAiKickTauntsWaypoints` (`retailTauntBaseChance`, `damageTaunt`) |
| A21 | A Next Waypoint List entry naming a missing index was dropped, and a WayPoint whose index was never set is index 0 (the ESH writer omits defaults): Z02 "WP Morte" has two index-0 records and record 4 names a missing 5, so one record was never walked to. | The index-0 records after the first (map order) take the indices that Next Waypoint Lists name but no record has, in ascending order. WP Morte: the record at (266, 194) becomes 5, giving the loop 1 -> 4 -> 5 -> 0 -> 1 (record 0 is by Morte's spawn). Routes without a missing index are unchanged. | `testBugfixAiKickTauntsWaypoints` (`routeIndices`), `--navi all` |
| A22 | The waypoint facing and Action ran whenever the unit stopped, also after a partial Mobility step on the way; for a door Action the first door found decided, and a door in the wrong state blocked the action. | Facing and Action run only at the record (within its arrival radius). The door Action uses the nearest door within 3 tiles that it can act on (Open Door: closed and unlocked; Close Door: open). | `testBugfixAiKickTauntsWaypoints` (`aiWaypointDoorUsable`), `--all` |
| A23 | Unknown zone names cover the whole map. | Not fixed: see the Not fixed table. | - |
| A24 | "Player Move State - Wander" does nothing. | Not fixed: see the Not fixed table. | - |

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
| A16 | An empty active Hand2 always kicks (no punch), an empty Hand1 never kicks. | The data shows this is the design, not a fault: items.txt has two separate natural weapons, the punchVersion1-7 items (punch plus jab modes) for Hand1 and the kickVersion1-7 items (kick plus side / hip / hook / piercing kick) for Hand2, and the HUD shows each hand's own natural weapon. Nothing says an empty Hand1 should kick or an empty Hand2 punch; the player picks one by picking the hand. |
| A23 | "New Zone" and other unknown zone names act as the whole map; a named zone without Never Leave Zone only changes the Follow radius and one zone test. | Nothing smaller can be derived. "New Zone" is the editor's default name for an unset zone (1981 controllers, two with Never Leave Zone, both Stationary); the only other unknown names (mission02 "ZoneB" x2, mission10 "G_Bunker") name zones that are not in the shipped maps and have Never Leave Zone off. Any other area would be invented content. The Working Zone's main use, PerimeterZone wandering, is A6. |
| A24 | "Player Move State - Wander" only logs "Wander Zone disabled" and changes nothing. | Out of scope: it is D4 in the Debatable list (the log text reads as a deliberate switch-off), and no shipped script uses the action (the maps use only Deactivate, Stationary and WayPoint), so a fix could not be checked against anything. |
