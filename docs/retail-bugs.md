# Bugs that shipped in retail Fallout Tactics 1.27

A list of the retail bugs that the FreeFT retail-parity passes found in BOS.exe 1.27 and its data.
A bug here is something retail implemented that does not work as it was evidently meant to:
a wrong formula, sign or index, a counter that counts twice, a check that can never pass, code that
never runs because of a broken lookup, parse or flag, data that is referenced but malformed, text or
UI that is wired wrong, an exploit, or a hang. Cut content that nothing live refers to is left out,
and so are FreeFT's own bugs. Odd behaviour that may be on purpose is in a separate section at the end.

Sources: `status/*.md` (the pass named in each row), `status/REMAINING.md`, `integration/docs/retail-parity.md`,
the parity catalogue, and the FreeFT source comments (`integration/src`). Addresses are BOS.exe 1.27 VAs.
Tests are in `integration/src/tests.cpp` (`freeft_tests`) unless the row names an `sp_test` / `mp_stress` mode.

FreeFT rule: retail bugs are parity, so `retail-parity` keeps every bug below (fixes belong on `main`).
"Kept" means FreeFT reproduces it. A few rows say "kept (cannot trigger)" or "matches": the bug cannot
happen in FreeFT, or FreeFT does nothing where retail also does nothing.

Confidence: **confirmed** = decoded from BOS.exe with the code path read, or measured in retail (or both).
**inferred** = the code is decoded, but the effect on the player is reasoned out, or a full decode is missing.

**Total: 90 bugs** (combat 18, character / stats / perks / skills 15, items / inventory / trading 5,
AI 24, campaign / missions / scripts 5, world map / encounters 5, UI / text 8, multiplayer 3,
engine / data / other 7), plus 14 debatable items in the last section.

---

## 1. Combat (18)

| # | Bug | What the player sees | Evidence | FreeFT | Conf. |
|---|---|---|---|---|---|
| C1 | Critical table column walk (HtH) | Melee and unarmed criticals roll their effect from the wrong cells: the walk steps 9 bytes per effect, so it goes down a column (row location + k, column 0) instead of across the row, and can read past the table. Melee / unarmed crit effects don't depend on the body part as the tables intend. | 0x61C6C0 (tables 0x8A6C54 / 0x8A6CA8 / 0x8A6CFC); combat3 | Kept: `game/crit_table.cpp`; `testCritAndFumbleTables` | confirmed |
| C2 | Left-arm-only cripple term | A crippled **right** arm gives no to-hit penalty; the code tests the left arm twice (−20 only for a crippled left arm). | 0x615e80 calls vfunc 0x438 twice; combat7 | Kept: `actor_combat.cpp` (hit chance) | confirmed |
| C3 | Critical failures do nothing | The game rolls a critical failure (clamp(6 − LK/2, 1, 4) %, more when Jinxed) but the outcome setter is an empty function, so it is just a miss. The combat.txt fumble lines (drop weapon, hit self, lose ammo, ...) never appear. | 0x611730, setter 0x61c850 empty, no code sets impact +0x32; measured 0 crit-miss lines in 412 shots at LK 1 (retail5 R5.2); veh12 | Kept: `rollRetailCriticalFailure`, `combat_rules.h` | confirmed |
| C4 | Burst bystander: difficulty sign reversed | For a burst's bystanders the difficulty to-hit term is subtracted, not added as in the main hit function, so difficulty works the wrong way round for stray rounds. | 0x617b90 vs 0x615e80; combat7, burst9 | Kept: `retailBystanderHitChance` (`burst_rules.h`); `testBurst9RetailBurstRules` | confirmed |
| C5 | Burst bystander: prone sign reversed | A prone bystander within 2 tiles is **harder** to hit by stray burst rounds (−20); the main hit function makes such a target easier (+20). Counted as a bug (user, 2026-12-19). | 0x617b90 vs 0x615e80; burst9 | Kept; `testBurst9RetailBurstRules` | confirmed |
| C6 | Burst bystander: shooter's injuries help | The shooter's crippled arms (+80 / +20), blindness (+50) and winded / concussed (+30) **raise** the chance to hit bystanders. In the main hit function they lower it. | 0x617b90; combat7, burst9 | Kept; `testBurst9RetailBurstRules` | confirmed |
| C7 | Burst bystander: light level discarded | The bystander hit chance computes the light at the target (0x4f2e40) and throws it away. Only Night Vision changes the darkness term, so bystanders get the full darkness penalty in daylight. | 0x617b90; combat7, burst9 | Kept | confirmed |
| C8 | Burst 70 % cap hits the primary target too | Each round's chance is capped at 70 % for every unit in the cone, the aimed target included, so bursts at an easy target lose rounds. | 0x614c80..0x614e10; burst9 | Kept: `retailBurstHits`; `testBurst9RetailBurstRules` | confirmed |
| C9 | Cone angle: cosine below −1 gives 0 | Float rounding that gives cos < −1 makes the angle 0 (dead ahead) instead of π, so a unit right behind the shooter can be treated as in the cone. | 0x617eca; burst9 | Kept: `burst_rules.cpp` | confirmed (code); rare in play |
| C10 | Partial-cover gate reads floats as ints | The cover test reads the y / z deltas as integer bit patterns, so only an x separation of 3+ tiles counts. Cover between units lined up along z gives no penalty. | 0x615e80; last10 | Kept: `combat_rules.h`; `testLast10RetailTerms` | confirmed |
| C11 | Chauchat does 0–0 damage | The Chauchat (uselessHeavy.ent) has Min / Max Damage 0, and the scaler has no floor, so it never does damage before armour. | uselessHeavy.ent; 0x5d9930; combat7 | Kept: `WeaponProto::zero_damage` | confirmed |
| C12 | Bonus HtH Attacks does the wrong thing | The perk text promises −1 AP for unarmed attacks; the code gives ×(1 + 0.15·rank) unarmed damage and no AP change. | 0x61300d; combat7 | Kept: `single_player_mode.cpp` | confirmed |
| C13 | Vehicle rams ignore all armour | A ram builds its DT / DR keys from an empty damage-type name ("Thresh" / "Resist"), which match nothing, so every target has DT 0 / DR 0, Toughness included. | 0x612170 / 0x60dd70, vehicle vfunc 0x6bc = 0x50f860 (""); measured R6.5 (n 95); sp16, misc13 | Kept: `retailRamDamage` | confirmed |
| C14 | Ram damage collapses below Pilot 100 | The ram damage roll's second bound is trunc(p)·10·k with p = 0.5 + 0.005·Pilot, which is 0 below Pilot 100, so rams do 0–3 damage until Pilot 100. | 0x589460 / 0x589510; measured R6.5 (Pilot 0: 0–1, 30: 0–2, 90: 0–3, 150: 6–9); misc13 | Kept: `retailVehicleRamRange` | confirmed |
| C15 | Radiation resistance under 100 % does nothing | Rads from radiation weapons and the Glowing One aura are reduced by amount·trunc(resist/100), so any resistance below 100 % gives no protection. | 0x57b544 (rad special), 0x57cb90 (aura); bin4, rules9, last10, ai9 | Kept: `retail_formulas.h`, `single_player_mode.cpp`; `testLast10RetailTerms` | confirmed |
| C16 | Bracing also counts for energy weapons | Bracing's +2 ST toward the weapon requirement also applies to Energy Weapons, not only Big Guns. | CanUseItem vfunc 0x570; ai14 | Kept: `retailCanUseItem`; `testItems14RetailUseChecks` | confirmed |
| C17 | Hand 1 needs the left arm | The primary hand (Hand1) and the punch need the **left** arm, Hand2 the right one, so a crippled left arm blocks the primary weapon and the punch. | CanUseItem 0x570; ai14 | Kept: `Actor::retailCanUse`; `testAi14AlignmentCanUse` | confirmed |
| C18 | Attack approach reserve from garbage | When an attack command builds its approach move, bits 1–31 of the move flags come from uninitialised stack, so whether the approach stops to keep an AP reserve is random. | 0x546c09 ([esp+0x47]); fin21 | Treated as clear (cannot be reproduced) | inferred |

## 2. Character, stats, perks, skills, XP (15)

| # | Bug | What the player sees | Evidence | FreeFT | Conf. |
|---|---|---|---|---|---|
| S1 | Long skills charge AP twice | First Aid, Doctor and Repair in TB / CTB pre-pay their AP but don't clear the pending cost, so they charge it again when they fire: AP − 2 × cost. | 0x548776, 0x5705f4..0x57067d, 0x55ec61; rules6, rules9 | Kept: `retailLongSkillAPAfter`; `testRules9BinaryAnswers` | confirmed |
| S2 | First Aid heal doubled by an uninitialised flag | The First Aid "critical" bit comes from an uninitialised stack byte; in practice it is set, so every heal is doubled (~0.6·skill). | 0x57a0aa, 0x60fdf0; every measured heal fits only the doubled range (rules6 R3.7) | Kept (bit treated as always set): `character_rules.h` | confirmed |
| S3 | Doctor full heal drives the bandage counter to −1 | A Doctor full heal decrements the bandage counter without a check, so it goes to −1 and gives an extra First Aid use before the 3-use limit. | 0x57ac0c; ai7, mp9 | Kept (SP and MP): `single_player_mode.cpp`, `death_match.cpp` | confirmed |
| S4 | Overdose counter goes negative | Doctor's partial heal lowers the overdose counter by 15 with no floor, so repeated Doctor heals bank immunity against later overdoses. | actor +0x29d, 0x57c1d0 / 0x57d440; ai7 | Kept | confirmed (code); effect inferred |
| S5 | Natural healing can clear two injuries | The injury-heal loop runs while t > 0 with t −= 1, so a heal step with t just above 1 heals two injured slots. | 0x57c8d7; rules8 | Kept: `Actor::naturalHealInjuries`; `testRules8NaturalHealInjuries` | confirmed |
| S6 | Radiation sickness never lowers Luck | The radiation-level table has a 7th column (−5 / −15 / −20 at levels 3–5) that the code never applies. | 0x57bb50, table 0x8a9110; ai10 | Kept: `combat_rules.h` | confirmed |
| S7 | Fallover and Camouflage are dead stats | Both are derived stats in the table and the .ent data, but the recompute never sets them and nothing reads them: no effect on knockdowns or sneaking. | slots 7 / 20 of 0x8a41a0; 0x6088d0; full scan, no reader; bin4, wf22 | Matches (not modelled, not shown) | inferred (strong) |
| S8 | Armour rad-resistance perk effect does nothing | An armour Effect `Perks.radResistance` adds to a perk-rank slot that no code reads. | stats+0x171, 0x6088d0; combat7 | Matches (left out) | inferred (strong) |
| S9 | xpflag: first pick / hack gives no XP | Lockpick (doors, containers) and Science give XP only when the object's xpflag is set, and it starts at 0, so the first success gives nothing and later ones do. Relocking gives 15 XP when the flag is set, so lock / unlock repeats can farm XP. | 0x5ad6e9 / 0x5ad79b, 0x5b1eeb / 0x5b1fa0, 0x5ba520, relock 0x5ad784; rules8, ai7 | Kept (SP and MP): `single_player_mode.cpp`, `death_match_skills.cpp` | confirmed (farm: inferred) |
| S10 | Trap disarm never gives XP | Disarm XP needs the trap's xpflag, which no trap and no map ever sets. | 0x5d0c22; ai7, blk1 | Kept: `retailDisarmXP`; `testAi7NaturalHealingOverdose`, `testBlk1MpEffectsTraps` | confirmed |
| S11 | Steal XP backwards | A successful steal gives no XP; a steal whose item can't be removed from the victim gives the thief 15 XP. | 0x55a4f4 -> 0x55a60b; mp11 | Kept (cannot trigger: FreeFT checks the stack first): `retail_steal_fail_xp`; `testMp12ClockScreensSteal` | confirmed |
| S12 | Repair XP only once per item, xpflag inverted | Item Repair uses the xpflag the other way round: 15 XP while the flag is clear, then never again. (See U3 for the text.) | 0x5c2730; rules8, light11 | Kept: `ItemState::xp_flag` | confirmed |
| S13 | XP for killing your own squadmates | Any kill by a squad PC gives kill XP, also of a squadmate ("Gained 1 experience points."). | Squad::OnKill / 0x4e0640, GetXPValue 0x57d940; measured R2.24; campaign4, combat5 | Kept | confirmed |
| S14 | Night Person applied after the clamp | Night Person's ±1 PE / IN is added after the [1, racial max + 2] clamp, so it can push a stat past the cap or below 1. | 0x6088d0 (+0x130 / +0x148); ui27 | Not kept (FreeFT adds it before the clamp; differs only at the edge) | inferred |
| S15 | Barter: the sheet's Barter is not the one used for prices | The character sheet shows Barter with +10 from a modifier block, but prices use the bare skill, so the shown Barter overstates the price effect. | price 0x553b40; rules6 (source of the +10 not identified) | Kept (prices from the bare skill) | inferred |

## 3. Items, inventory, trading (5)

| # | Bug | What the player sees | Evidence | FreeFT | Conf. |
|---|---|---|---|---|---|
| I2 | Steal while climbing loses the AP | Stealing from a unit while climbing charges the "steal" AP first, then refuses the climber; the AP are spent. | dispatcher 0x5747e0 -> 0x570400, then 0x559920 (0x378); fin27 | Kept: `stealItem` / `mpSteal` | confirmed |
| I3 | Super stimpaks are invisible to the AI | The AI heal picker scores items by their instant hitPoints roll; the super stimpak has only timed stages, scores 0 and is never used by AI units. | 0x56e0e0 / 0x5c5210; ai12 | Kept: `aiHealItemValue`; `testAi12TargetWeaponsHealing` | confirmed |
| I4 | Hands take unusable items | Hand slots take any item without a check; an item the unit cannot use only turns red and then fails at use. (Armour is checked.) | 0x5546b0 (CanUse only for slot 2); items14 | Kept | confirmed |
| I5 | Pulse rifle description says Min ST 3 | The prototype pulse rifle's description says "Min ST: 3" but its .ent has no requirement. | locale items.txt desc_pulseRifleA vs weapons/Rifles/prototypePulseRifle.ent; items14 | Kept (data) | confirmed |
| I6 | DU ammo variant misspelt | ammo50CalDU's "Ammo Variant" is "Depleted Uranuim", so it misses the locale key `name_Depleted Uranium` on the weapon's Ammo line. | .ent; ammo.txt | Kept (shown as spelt): `ammo.cpp` | confirmed (data); retail display inferred |

## 4. AI (24)

| # | Bug | What the player sees | Evidence | FreeFT | Conf. |
|---|---|---|---|---|---|
| A1 | AI reaction fire never fires | The AI's reaction fire in TB arms only when AP / max AP > 1.0, but each turn starts with AP = max AP, so it practically never arms. | 0x518ec0, arming 0x513490, turn start 0x570260; ai15, ai16 | Kept (dormant): `aiReactionFireArms`; `testAi15AttackCheckHandSwap` | confirmed |
| A2 | Cover-seeking demeanour can never win | MoveCover has base weight 0.3 and no nature or event weight, so it is never on top: AI units never seek cover. | 0x51bc60 / 0x51c070; ai9, ai10 | Kept (removed) | confirmed |
| A3 | Cover picker: x-centring never runs | The cover-spot picker's x-centring branch is unreachable (\|dx\| > 2\|dz\| centres z only), and back-off cover must be at least as far from the unit as the target. | 0x515990; ai10 | Kept: `combat_rules.cpp` | confirmed |
| A4 | "Flee" bumps hit no demeanour | Seven sites (and Attack's flee check) bump "Flee", but the demeanour is named "MoveFlee", so the bump does nothing and Attack just ends. | 0x51e7b0 (7 call sites); ai9, ai10 | Kept: `brain.cpp` | confirmed |
| A5 | overrideFlee misspelt | The event is created as "ovverideFlee", so its lookup fails and the forced flee never happens. | string 0x5301b8; ai9 | Kept | confirmed |
| A6 | PerimeterZone / Flee / Deactivate controllers stay put | Their walk destination is an uninitialised stack vector, so they never pick a wander destination. | 0x52bc40; ai11 | Kept (stay): `brain.cpp` | confirmed |
| A7 | "Kill Player" trigger only changes Aggression | The Kill Player action calls the Aggression setter and nothing else; it does not make units go for the player. | 0x528330; ai11 | Kept: `trigger_vm.cpp`, `brain.h` | confirmed |
| A8 | "Kill Unit" on a non-hostile unit does nothing | Kill Unit adds +10 to the tagged unit's score only if it is already hostile. | target score; ai11 | Kept | confirmed |
| A9 | Units drop their target half the time | +0x21b is 1 from the constructor, so units that have never attacked skip their current target and threat with 50 % while the controller floor is down. | 0x5203c0; ai11, ai12 | Kept: `m_dodged` starts true (`brain.cpp`) | confirmed |
| A10 | Attack floor held with no event | With no controller event record, the Attack floor is held (0x52d6b0 returns 1). | 0x52d6b0; ai10 | Kept: `brain.cpp` | confirmed |
| A11 | Best weapon picked by hit chance, equipped only if longer range | The backpack weapon with the best hit chance is equipped only if it out-ranges the current one, so a better short-range weapon is never drawn. | 0x520ac0 step C; ai12 | Kept | confirmed |
| A12 | Ground weapon ranking uses a byte hit chance | Ties are common, and later items win them. | 0x521f90; ai13 | Kept | confirmed |
| A13 | The AI fires whatever the attack check says | In the AI attack execute the AP flag (0x80) hides every other flag, so a unit short of AP is told "fire" even when out of range or without ammo; a weapon reaching 5+ tiles keeps mode "fire" with flags set. The attack is then refused. | 0x519d50 / 0x51a8bf; ai15 | Kept: `aiAttackMoveFlags`; `testAi15AttackCheckHandSwap` | confirmed |
| A14 | One 0-damage hit makes a neutral team hostile for good | Any damage event on an AI unit, even 0 after armour, lowers its team's alignment by 1, and base entries of 0 never drift back. | 0x54b720 -> 0x54bb73 -> 0x502200; drift 0x502320; ai13, ai14 | Kept: `retailAlignmentChange` | confirmed |
| A15 | Sentry shoots only its nearest target | If the nearest target is out of range (or under the threshold), the sentry does not look for another. | 0x53f480; ai16 | Kept; `testAi16SentryKickFlags` | confirmed |
| A16 | Empty Hand2 always kicks, empty Hand1 never kicks | With an empty active Hand2 the unit always kicks (no punch); with an empty Hand1 it never kicks. | 0x5581a0; ai16, ai17 | Kept; `testAi16SentryKickFlags` | confirmed |
| A17 | AI swaps to a kick | AI units with a melee active attack swap to the empty other hand's natural attack with 30 % per 2 s evaluation, and back. | 0x520ac0 step B / 0x5581a0; ai17 | Kept: `aiOtherHandHasAttackItem` | confirmed |
| A18 | Being shot cancels the CTB persistent attack | Being shot drops the persistent attack even when the shooter is the target; an Off sentry then stops attacking. | SentryAI; ai17 | Kept | confirmed |
| A19 | Unseen commanded target is not approached | A commanded target the unit cannot see is not walked up to. | 0x53f480; fin19b | Kept | confirmed |
| A20 | Damage and hit-location taunts never happen | The taunt table has chances for Damage (0.5) and Torso / Head / Groin (1.0) events, but only Advance, Flee, Attack and Missed are ever raised. | 0x52ac10; raisers 0x51abce / 0x51b787 / 0x54e101; bin4 | Kept (not raised); `testRules9BinaryAnswers` | confirmed |
| A21 | Waypoint lists: bad indices dropped | A Next Waypoint entry naming a missing index is dropped; waypoints with no index field are index 0, so Z02 "WP Morte" has two index-0 records. | route loader; ESH writer omits defaults; ai11 | Kept | confirmed |
| A22 | Waypoint actions on partial steps; first door decides | Waypoint facing and Action run whenever the unit stops, also after a partial Mobility step; for a waypoint door action the first door found decides, and a door in the wrong state blocks the action. | ai11, ai12 | Kept | confirmed |
| A23 | Unknown zone names cover the whole map | "New Zone" and other unknown zone names act as the whole map; a named zone without Never Leave Zone only changes the Follow radius and one zone test. | ai13 | Kept | confirmed |
| A24 | "Player Move State - Wander" does nothing | The trigger action only logs "Wander Zone disabled" and changes nothing. (May be a deliberate disable; see D4.) | 0x67c810; ai12 | Kept: `trigger_vm.cpp` | confirmed |

## 5. Campaign, missions, scripts (5)

| # | Bug | What the player sees | Evidence | FreeFT | Conf. |
|---|---|---|---|---|---|
| M1 | Missions completed counted twice | Each mission raises the completed-missions count twice, which speeds up rank promotions. | IncMissionsCom 0x68a4ac -> 0x56ce20; rank 0x56cae0; rules6 | Kept; `testRules6RetailRound3` | confirmed |
| M2 | Empty mission 1 failure text | Mission 1 sets its death text to M01_FAILUREA1, which is not in the locale, so the Failure window is empty. | Set Death Text 0x680870; ui9 (shot f6) | Kept; `testUi9LeaderDeathFailure` | confirmed |
| M3 | Mission 25 "PRESERVE - Reset Terminals" does nothing | The trigger sets the state of terminal_elevator / head_terminal, but they are plain Switches whose state setter is empty. | Switch vtable 0x81ac64 slot 0x7d4 = 0x50fd90; rules8 | Kept: `trigger_vm.cpp` | confirmed |
| M4 | Special encounter Z27 can never fire | Z27 (Evereddy Bunny) is in campaign.txt's specials but has no bos.cam cell, and its actors' sprite is in no archive. | bos.cam scan, all 26 other Zs measured (retail7 R7.1); blk2 | Matches (Z27 never fires; actors dropped) | confirmed |
| M5 | Empty mission 5 failure text | Mission 5's first-tick trigger sets its death text to M01_FAILUREA4, which no locale has (mission05's locale has M05_FAILUREA4), so the Failure window is empty. | Set Death Text 0x680870; mission05.mis trigger "before_first_tick"; MIS_05_Speech.txt; all locale files scanned; found during the fix pass (bfw) | Kept | confirmed |

## 6. World map, random encounters (5)

| # | Bug | What the player sees | Evidence | FreeFT | Conf. |
|---|---|---|---|---|---|
| W1 | Encounter levels never below the listed level | Member level = max(1, L + min(\|L − P\|, 6)): abs() is taken before the clamp(−3, 6), so the −3 floor is dead and enemies get **stronger** whether the squad leader is below or above them (meant: clamp(P − L, −3, 6)). | 0x6ade4d..0x6adeb9; bin4, rules9 | Kept: `retailForceMemberLevel`; `testRules9BinaryAnswers` | confirmed |
| W2 | Encounter size never reaches its maximum | Count = trunc(min + (max − min)·rand/32768), so `max` is reached only when min = max (e.g. radscorpions 2–4 give 2 or 3). | 0x6add62..0x6add88; bin4, rules9 | Kept: `retailForceMemberCount` | confirmed |
| W3 | Zero-weight landscape can be chosen | The landscape pick includes zero weights in the running sum, so a roll of 0 picks the first landscape (missionY01) even when its weight is 0. | 0x6bab20 | Kept: `retailLandscapePick` (`world_map.h`) | confirmed |
| W4 | December shows NOV | The month picture index is clamp(month, 0, 11) into months/00..11, but the archive has 01..12, so December shows NOV (and month 0 has no picture). | 0x6b58d0..0x6b59f2; bin4, rules9 | Kept: `retailMonthImageIndex`; `testRules9BinaryAnswers` | confirmed |
| W5 | Grey faces in world-map saves | Saves made on the world map store uninitialised HP (0xcfcfcfcf, negative), so the load screen draws every face grey, as if dead. | 0x4bfea0 / 0x4bf640; shots r3_ld / r3_ld4; blk3 | Kept: `save_info.h` | confirmed |

## 7. UI and text (8)

| # | Bug | What the player sees | Evidence | FreeFT | Conf. |
|---|---|---|---|---|---|
| U1 | Wait cursor line does not parse | def_style.cfg defines `cursor_wait = AnimatedCursor(...)`, but the style parser only matches a literal `Cursor(` and fails on the 'A', so there is no wait cursor. | parser 0x72f860 (fail 0x72fcbd), loader 0x72fed0; no "AnimatedCursor" in the exe; measured (retail8); bin4, bin5 | Matches (no wait cursor) | confirmed |
| U2 | "Not a weapon" message key missing | Attack-check flag 0x04 shows key "CombatBadWeapon", which is not in combat.txt (only CombatFailBadWeapon); the same holds for flags 0x100 / 0x200 / 0x400. | 0x624cf0, 0x610d20; ai15 | Shows CombatFailBadWeapon's text instead; `testAi15AttackCheckHandSwap` | confirmed (key); retail display inferred |
| U3 | "repaired for 0 points of damage" | The repair log line takes `<amount>` from the XP given, so a second repair of an item says "repaired for 0 points of damage". | log_repair 0x62e0e0; light11 | Kept | confirmed |
| U4 | Ladder path AP preview at walking rate | The TB move cursor prices the whole path with one factor taken from the unit's state now, so a ladder path from the ground shows the walking cost though climbing costs 1.5×. | 0x4a2840 -> 0x55aff0; fin25 | Kept: `retailMoveCursorAP`; `testFin25ClimbCommandsCursor` | confirmed |
| U5 | Creator colours not applied until picked | The creator's HAIR / SKIN / OTHER lists show entry 0, but selecting it fires no change, so a new character keeps its identity colours (a MODIFY'd premade its .ent colours) until an entry is actively picked. | 0x662be0(0), 0x45e163; final, polish, render | Kept: `main_menu_loop.cpp` | confirmed |
| U6 | Edit fields ignore the first input | Typing does nothing until the field is clicked, and retail ignored the first OK click after typing in the password / Description fields. | measured R6.3; sp16, mp15 | Click-to-focus kept; first-OK quirk not reproduced (cause not decoded) | inferred |
| U7 | Jax's description does not match his tags | Jax's text mentions big guns / energy weapons; his .ent tags are Small Guns / Melee / Steal. | Jax .ent; campaign | Kept (data) | confirmed |
| U8 | Battle music family 0 never chosen | The battle-track pick takes the best of 1..8 starting at 7, so race family 0 never plays. | 0x4f4ab0; ui7 | Kept: `testRetailBattleMusic` | confirmed (code); effect inferred |

## 8. Multiplayer (3)

| # | Bug | What the player sees | Evidence | FreeFT | Conf. |
|---|---|---|---|---|---|
| P1 | Out-of-sync is never detected | Local checksum frames are built only when debug byte 0x8bdd90 is set, which nothing writes, so retail never reports out of sync although the message and texts exist. | 0x635e7d, 0x8bdd90 (3 reads, no write); mp9 | FreeFT checks the map checksum instead (its server cannot drift) | confirmed |
| P2 | A timed-out player blocks everyone | A player whose RECRUITS time runs out has no squad but still holds the all-squads-ready gate, so nobody can start until he leaves or the host kicks him. | 0x63e090 / 0x63e0d0, record +5; mp14 | Kept: `mp_screens.h` | confirmed |
| P3 | Random time of day never gives 23:00 | The Random option uses rand % 23 (0..22) instead of % 24. | 0x48edf0; bin4 | Kept | confirmed |

## 9. Engine / data / other (7)

| # | Bug | What the player sees | Evidence | FreeFT | Conf. |
|---|---|---|---|---|---|
| E1 | Two mission 19 ladders can't be used | Their feet hang 45 units above the ground with no tile top under them. | mission19 (648,60,327), (656,64,294); blk2 | Kept (`sp_test --ladders` counts them as parity) | confirmed |
| E2 | Huge raider climbs at a crawl | RaiderMaleHuge's climb sequence movement floats give 0.057 of walk speed (others ~0.4–0.9). | .spr data; world10 | Kept: `ladders.h` | confirmed (data) |
| E3 | Missing second ambient track | The ambient music picks `<base>` + (rand%2 + 1); for an _SP1 base the "2" file does not exist, so half the picks play nothing. | 0x4f4626..0x4f4851; bin4 | Kept | confirmed (code); maps affected not listed |
| E4 | Vehicle arrival slot never tested | The arrival code places the vehicle at formation slot 3, then always starts the ring search at ring 1, so slot 3 itself is never used. | 0x4f6720 -> 0x506660 / 0x506820; misc13, veh17 | Kept: `retail_placement.h` | confirmed |
| E5 | Units that do not fit at their start get no path | Retail's A* never tests the start node and needs the full footprint free next to it, so a big unit wedged at its spawn never moves. | 0x5355c0 / 0x511370; ai13, bin5 | Not kept (port concession: FreeFT falls back to a smaller navi map) | confirmed |
| E6 | Alarm trap .ent holds garbage | alarmTrap's Effect / Requirements contain pointer-like data, uninitialised memory saved by the editor. | alarmTrap.ent; parity catalogue | Ignored by the converter | confirmed (data); effect unknown |
| E7 | Premade stats out of range | Several MP premades have base stats outside the creator rules (mp_go02 PE 15 over the ghoul max, mp_ra04 human ST 11, five Gifted premades with CH 0); only the clamp hides it. | premade .chr; ui26 | Kept (`retailPremadeSpecial`) | confirmed (data) |

---

## Intended, not bugs (user-confirmed)

| # | Item | Why it is intended | Source |
|---|---|---|---|
| N1 | No MP XP carry-over | MP characters are point-buy; carrying XP between maps would break that. The 1.27 readme's "propagated through multiple maps" line is wrong, not the game. | mp10; user, 2026-12-19 |
| N2 | DevilThorn Coat can't be worn | An easter egg meant to be unwearable (needs ST 75). | items14; user, 2026-12-19 |

## Debatable / possibly intentional (not counted)

| # | Item | Why it may be on purpose | Source |
|---|---|---|---|
| D2 | Fire Support Beacon does nothing | Arms for 30 s, then is only removed: no explosion, and no .mis reacts to it. Could be an unfinished feature. | ai7 0x5d2f75 / 0x5d1263 |
| D3 | Broken armour has no effect | The Broken flag is saved on armour, but protection is unchanged; nothing in retail breaks armour anyway. | retail6 R6.1, sp16 |
| D4 | Wander move state disabled | The log text "Wander Zone disabled" suggests a deliberate switch-off (listed as A24 too). | ai12 |
| D5 | Coward units at rest | At rest every unit's top demeanour is MoveWander (0.5); a single seeTarget does not make a Coward attack (0.472). | ai9 |
| D6 | Defensive sentry with no attacker only alerts | Even with an enemy in range. | ai16 |
| D7 | Dormant units wake only on a new move state | Sight, noise and damage don't wake a Deactivated unit. | bin4 0x531850 |
| D8 | Demolition Expert only in trap code | No ×1.25 on grenades / rockets; the perk text may only mean traps. | combat7 0x5ce82d / 0x5cf3b0 |
| D9 | Burst friendly-fire sum | Enemies in the cone offset allies (relation·−0.1·chance); only neutrals are skipped. | ai12 |
| D10 | mp_robby1 has 4 tag skills | Every other premade has 3. | ui25 |
| D11 | Hard Core option text | gui_text.txt has the option and help text, but the exe has no trace of it: cut. | bin5 |
| D12 | "Unknown" world-map circles | Drawn for State UnCovered, but no shipped script sets it. | camp17 |
| D13 | opponentLevelOffset | Read at actor init, but shipped as 0 with no UI to set it. | ai7 |
| D14 | Whisper | Whispers with the name box empty reached nobody, and lobby "/w name" is sent literally; whisper targeting was not found. Needs a decode. | retail5 |

