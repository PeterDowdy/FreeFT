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
| C1 | HtH critical tables walked down a column (0x61C6C0 steps 9 bytes per effect: row location + k, column 0, past the table) | The melee / unarmed tables are walked across the location's row, as the general table (0x61C550), so the effect depends on the body part. Evidence: the sister walk 0x61C550 and the 9 x 9 table layout | `testCritAndFumbleTables` (melee row `none` = {15, 0, 30, ...}) |
| C2 | Attacker's crippled-arm hit term tested the left arm twice (0x615e80 calls vfunc 0x438 twice) | Either crippled arm gives −20 (`retailAttackerStatusHitPenalty`). Evidence: the next term tests winded **or** concussed with the same two-call shape; the bystander hit 0x617b90 tests 0x434 and 0x438 | `testBugfixCombatStatusPenalty`; `testBurst9RetailBurstRules` (bystander) |
| C3 | Critical failures do nothing | Not fixed (see below) | — |
| C4 | Burst bystander: difficulty term subtracted (0x617b90) | Added, as in the main hit function 0x615e80 | `testBurst9RetailBurstRules` |
| C5 | Burst bystander: prone within 2 tiles −20 | +20, as in 0x615e80 (user decision 2026-12-19: a bug) | `testBurst9RetailBurstRules` |
| C6 | Burst bystander: the shooter's crippled arms / blindness / winded or concussed raised the chance | They lower it (both arms 80, either arm 20, blind 50, winded / concussed 30), as in 0x615e80 | `testBurst9RetailBurstRules` |
| C7 | Burst bystander: the light at the target (0x4f2e40) computed and discarded; darkness from Night Vision only, and added | Darkness trunc((1 − L) × 15) with L the light factor of 0x615e80 (light at the bystander + 0.2 per Night Vision rank, 1 with a Night Scope / Glowing One), subtracted | `testBurst9RetailBurstRules` |
| C8 | Burst 70 % per-round cap applied to the aimed target too | The cap applies to the other units only; the aimed living target keeps its full chance for its share and its rolls | `testBurst9RetailBurstRules` |
| C9 | Fire cone: a cosine below −1 (float rounding) gave angle 0 (dead ahead) | Below −1 gives 1 (π, right behind), as acos(−1) | `testBurst9RetailBurstRules` |
| C10 | Partial-cover gate read the y / z deltas as int bit patterns, so only an x separation of 3+ tiles counted | The full attacker → target distance ≥ 3 tiles (`retailCoverGate`). Evidence: 0x616dfe computes sqrt(dx² + dy² + dz²) | `testLast10RetailTerms` |
| C11 | Chauchat does 0–0 damage | Not fixed (see below) | — |
| C12 | Bonus HtH Attacks gave ×(1 + 0.15·rank) unarmed damage, no AP change (0x61300d) | As the perk text says ("your Hand-to-Hand attacks cost 1 AP less", perk.txt / gui/pip): no damage bonus; −1 AP for punches, kicks and melee weapons (not thrown weapons). SP only: FreeFT MP applies no perk AP modifiers | `freeft_sp_test` (testAi16KickAndFlags: kick AP −1, damage multiplier unchanged) |
| C13 | Vehicle rams ignored armour (empty damage-type name, DT / DR keys "Thresh" / "Resist") | A ram is Normal damage (its FMJ ammo) through the target's DT / DR, Toughness and the other derived resistances included (`Actor::onRetailRam`, SP and MP) | `freeft_sp_test` (testRetailUseChecks: a 12-point ram on leather armour does less) |
| C14 | Ram damage collapsed below Pilot 100 (upper bound trunc(p) · 10 · k) | Upper bound trunc(10 · k · p), the same scaling as the lower bound trunc(5 · k · p): Pilot 0 rolls 2–4, 30 3–5, 90 4–8, 150 6–11 | `testVeh12RetailDamageRamPlacement`, `testSp16RamHandsPlacement`, `testMisc13TraceRamPlacementScience` |
| C15 | Radiation resistance below 100 % did nothing (amount · trunc(resist / 100)) | Rads = trunc(amount · (100 − resist) / 100), resist clamped to [0, 100], for radiation weapons and the Glowing One aura | `testLast10RetailTerms`, `testRules9BinaryAnswers`, `testBlk2LadderLandings` (NPC aura) |
| C16 | Bracing's +2 ST also counted for Energy Weapons | Big Guns only ("+2 ST for the purpose of firing large guns from standing position", perk.txt) | `testAi14AlignmentCanUse` |
| C17 | Hand1 and the punch need the left arm | Not fixed (see below) | — |
| C18 | Attack approach move: flag bits 1–31 (AP reserve) from uninitialised stack ([esp+0x47] at 0x546c09) | Fixed by FreeFT's existing behaviour: the approach move starts with the flags clear (no AP reserve), the evident initialisation | — (comment in `orders/attack.cpp`) |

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
| C3 | Critical failures do nothing (outcome setter 0x61c850 empty) | The fumble outcomes and their weights are not in BOS.exe: no code sets the impact +0x32 CriticalMiss bits, and the lab measured no fumble (retail5 R5.2). Only the combat.txt log lines name the outcomes (lose ammo, drop weapon, hit self, ...). A fix would invent the table and the effects. A critical failure stays a plain miss |
| C11 | Chauchat (uselessHeavy.ent) does 0–0 damage | No intended damage exists: the .ent has Min / Max Damage 0 and empty modes, the entity is named `uselessHeavy`, and its description says "It makes a a completely useless addition to any arsenal". 0–0 looks deliberate (a joke item); any other number would be invented |
| C17 | Hand1 and the punch need the left arm, Hand2 the right one | CanUseItem 0x558f60 is self-consistent: slot 0 tests vfunc 0x438 and reports `leftArmBroken` ("Left arm broken."), slot 1 tests 0x434 and reports `rightArmBroken`. Nothing in the game text or data says Hand1 is the right hand, so there is no evidence of the intended pairing |
| A16 | An empty active Hand2 always kicks (no punch), an empty Hand1 never kicks. | The data shows this is the design, not a fault: items.txt has two separate natural weapons, the punchVersion1-7 items (punch plus jab modes) for Hand1 and the kickVersion1-7 items (kick plus side / hip / hook / piercing kick) for Hand2, and the HUD shows each hand's own natural weapon. Nothing says an empty Hand1 should kick or an empty Hand2 punch; the player picks one by picking the hand. |
| A23 | "New Zone" and other unknown zone names act as the whole map; a named zone without Never Leave Zone only changes the Follow radius and one zone test. | Nothing smaller can be derived. "New Zone" is the editor's default name for an unset zone (1981 controllers, two with Never Leave Zone, both Stationary); the only other unknown names (mission02 "ZoneB" x2, mission10 "G_Bunker") name zones that are not in the shipped maps and have Never Leave Zone off. Any other area would be invented content. The Working Zone's main use, PerimeterZone wandering, is A6. |
| A24 | "Player Move State - Wander" only logs "Wander Zone disabled" and changes nothing. | Out of scope: it is D4 in the Debatable list (the log text reads as a deliberate switch-off), and no shipped script uses the action (the maps use only Deactivate, Stationary and WayPoint), so a fix could not be checked against anything. |
