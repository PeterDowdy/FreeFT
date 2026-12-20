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
| I2 | Stealing while climbing charged the steal AP (dispatcher 0x5747e0 -> 0x570400), then 0x559920 refused the climber (vfunc 0x378): the AP were lost. | The climb check runs with the other thief checks, before the AP are charged (SP `stealItem`, MP `mpSteal`). Evidence: every other refusal of 0x559920 (dead thief, knocked out) costs nothing. | `freeft_sp_test --ladders` (fin26 block: "steal while climbing: refused, no AP spent") |
| I3 | The AI heal pick (0x56e0e0, value 0x5c5210) scored only the instant hitPoints roll, so the super stimpak (timed stages only) scored 0 and AI units never used it. | An item without an instant hitPoints roll is scored, and heals, by its first timed stage's hitPoints (super stimpak +75), like the roll of an instant item. NPCs have no stat sheet, so the later -3 / -6 stages do not run for them. Evidence: the picker exists to choose the best healing item; the super stimpak is one ("A very powerful healing chem"). | `freeft_sp_test --items mission01.xml` ("AI uses the super stimpak: +75 HP"); `testBugfixBfwItemsWorldMap` |
| I4 | Not fixed: see "Not fixed" (hands taking unusable items is documented in the manual). | | |
| I5 | The prototype pulse rifle's description says "Min ST: 3." but its .ent has no Requirements. | The text is right: `yk42b_pulse_rifle` needs ST 3 (data/tables.fods `min_str`). Evidence: prototypePulseRifle.ent is the only player weapon in the game without a Requirements entry (every other rifle, pistol, SMG, heavy weapon has one); the only weapons without one are natural attacks, a demo knife and mission props. `verify_items.py` lists it as a known difference. | `freeft_sp_test --items mission01.xml` ("prototype pulse rifle needs ST 3"); `tools/retail_items/verify_items.py` (KNOWN entry) |
| I6 | ammo50CalDU's "Ammo Variant" is misspelt "Depleted Uranuim", so the weapon's Ammo line missed the locale key `name_Depleted Uranium`. | The DU ammo shows "Depleted Uranium" (the ammo.txt text), `retailAmmoVariant`. | `testBugfixBfwItemsWorldMap` |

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
| C3 | Critical failures do nothing (outcome setter 0x61c850 empty) | The fumble outcomes and their weights are not in BOS.exe: no code sets the impact +0x32 CriticalMiss bits, and the lab measured no fumble (retail5 R5.2). Only the combat.txt log lines name the outcomes (lose ammo, drop weapon, hit self, ...). A fix would invent the table and the effects. A critical failure stays a plain miss |
| C11 | Chauchat (uselessHeavy.ent) does 0–0 damage | No intended damage exists: the .ent has Min / Max Damage 0 and empty modes, the entity is named `uselessHeavy`, and its description says "It makes a a completely useless addition to any arsenal". 0–0 looks deliberate (a joke item); any other number would be invented |
| C17 | Hand1 and the punch need the left arm, Hand2 the right one | CanUseItem 0x558f60 is self-consistent: slot 0 tests vfunc 0x438 and reports `leftArmBroken` ("Left arm broken."), slot 1 tests 0x434 and reports `rightArmBroken`. Nothing in the game text or data says Hand1 is the right hand, so there is no evidence of the intended pairing |
| A2 | MoveCover can never be on top (base 0.3, no nature or event weight) | The aitable data give MoveCover 0 for every nature and every event, so there is no intended weight to restore, and no code bumps it by name. Making it win would mean inventing weights. Cover-seeking does run inside Attack: Use Cover attack moves (0x515990) and the cornered routine 0x5192e0 (A4) |
| A16 | An empty active Hand2 always kicks (no punch), an empty Hand1 never kicks. | The data shows this is the design, not a fault: items.txt has two separate natural weapons, the punchVersion1-7 items (punch plus jab modes) for Hand1 and the kickVersion1-7 items (kick plus side / hip / hook / piercing kick) for Hand2, and the HUD shows each hand's own natural weapon. Nothing says an empty Hand1 should kick or an empty Hand2 punch; the player picks one by picking the hand. |
| A23 | "New Zone" and other unknown zone names act as the whole map; a named zone without Never Leave Zone only changes the Follow radius and one zone test. | Nothing smaller can be derived. "New Zone" is the editor's default name for an unset zone (1981 controllers, two with Never Leave Zone, both Stationary); the only other unknown names (mission02 "ZoneB" x2, mission10 "G_Bunker") name zones that are not in the shipped maps and have Never Leave Zone off. Any other area would be invented content. The Working Zone's main use, PerimeterZone wandering, is A6. |
| A24 | "Player Move State - Wander" only logs "Wander Zone disabled" and changes nothing. | Out of scope: it is D4 in the Debatable list (the log text reads as a deliberate switch-off), and no shipped script uses the action (the maps use only Deactivate, Stationary and WayPoint), so a fix could not be checked against anything. |
| I4 | Hands take items the unit cannot use; they only turn red. | Not a bug: the manual (game bar, hand slots) says "If your race, stance or strength won't let you use the item, the item will turn red.", so holding an unusable item in a hand is the designed state, and the red bay (0x4924b0) exists for it. |
| M3 | Mission 25 "PRESERVE - Reset Terminals" does nothing (plain Switch, empty state setter 0x50fd90). | A working reset breaks the mission: the trigger is repeatable "Always" and sits before "VICTORY CONDITIONS" and "Head Terminal - Has Head" in the list order, on the same 1 s tick, so it clears the terminal use before they check it. Tried: with the reset, `freeft_sp_test --endings mission25.xml` never finishes the mission. The intended reset timing is not knowable. |
| M4 | Special encounter Z27 (Evereddy Bunny) can never fire. | It has no bos.cam cell to fire from and its actors' sprite is in no archive: firing it needs new content (a cell weight and art). |
