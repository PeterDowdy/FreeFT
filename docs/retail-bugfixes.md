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
| S1 | Long skills (First Aid, Doctor, Repair) charge their AP twice in TB / CTB | The cost is charged once: AP − cost (with fewer AP the skill still runs and takes all AP). `retailLongSkillAPAfter`, used by SP and MP. Evidence: the pre-pay at 0x5705f4 is meant to be the charge; the second one at 0x55ec61 is the uncleared pending cost | `testRules9BinaryAnswers` |
| S2 | First Aid heal doubled by an uninitialised "critical" bit | The medic roll's critical bit is the real critical of the skill roll 0x60fdf0: success critical iff d100 ≤ margin/10 + the medic's Critical Chance (the crit mod the call passes, stats+0x71), failure critical by the usual crit-fail rule and traits (`retailMedicRoll`). So First Aid doubles only on a critical, and a non-critical failure is "failed to heal" (only a critical failure injures). The same bit drives the Doctor branches (0x57ab2b, 0x57abae, 0x57aeae), which now work as written: heal all cripples / full heal / damage on a critical; otherwise the lowest injured slot (reason.txt `healLocation`, unused in retail) / a partial heal / "failed to heal". SP and MP. Evidence: 0x60fdf0 ORs bits 1 / 2 into an uninitialised stack byte ([esp+0x18]) and never clears them | `testBugfixCharacterRules`; sp_test `--items` "bugfix S2" |
| S3 | Doctor full heal drives the bandage counter to −1 | The counter stops at 0 (also on the partial-heal path), so there is no extra First Aid use. SP and MP | sp_test `--items` "bugfix S3" |
| S4 | Doctor's −15 overdose drives the counter negative | A reduction stops at 0 (`addOverdose`), so Doctor heals no longer bank immunity against later doses. The counter only ticks while > 0 and is removed at 0, so 0 is its evident floor | `testAi7NaturalHealingOverdose` |
| S5 | Natural healing can clear two injuries in one step | One injured slot per whole heal step, trunc(t + 0.5) like the bandage counter of the same heal 0x57c770 (always 1 without Cancerous Growth) | `testRules8NaturalHealInjuries` |
| S6 | Radiation sickness never lowers Luck | The radiation table's 7th column applies: LK −5 / −15 / −20 at levels 3–5 (SP squad effect, converted NPCs' Luck for crits and Gambling). Evidence: the column sits in the SPECIAL order of the table 0x8a9110 next to ST..AG, which are applied | `testAi10DemeanourBodies` (radiation table) |
| S8 | Armour `Perks.radResistance` does nothing | The armour's rad resistance is max(`radiationResist`, `Perks.radResistance`): Tesla Armour 20 %, Reaver Armour Mk II 30 % (they set only the perk field); the others are unchanged. Evidence: the armours that set both use the same number (Power 30/30, Adv. Power 40/40, Environmental 50/50; Mk II 75/65), so the field is the armour's rad resistance %, not perk ranks (×15 % would give 300 %) | sp_test `--items` "bugfix S8" |
| S9 | xpflag: the first pick / hack gives no XP; relocking farms XP | The flag means "XP given" everywhere, as the item Repair site 0x5c2730 reads it: the first successful Lockpick (unlock or lock) or Science use of an object gives XP and sets it; later ones give none, so lock / unlock repeats give nothing. SP and MP | sp_test `--items` "bugfix S9" |
| S10 | Trap disarm never gives XP (xpflag never set) | Disarming gives clamp(D, 15, 150) XP when D exceeds the trap's Difficulty, read with the same "XP given" meaning (`retailDisarmXP(.., xp_given)`): map traps, mines and MP traps (the MP map-trap disarm had no XP at all) | `testAi7NaturalHealingOverdose`, `testBlk1MpEffectsTraps` |
| S11 | Steal XP backwards | 15 XP for a completed steal (or plant); none when the stack cannot be taken. Not for moving items from a unit of the thief's own player, which is never a theft. SP and MP. Evidence: 0x55a4f4 jumps to the XP code on the *failure* code of the remove | sp_test `--items` "bugfix S11" |
| S12 | Repair XP: xpflag read the other way round | Repair's reading (XP while the flag is clear, then set; once per item) is the intended one, and S9 / S10 now read the flag the same way; repair itself is unchanged | sp_test `--items` repair checks (light11) |
| S13 | XP for killing your own squadmates | A squad member's death gives no kill XP (Squad::OnKill 0x4e05c8 means to skip units of the squad's own team; MP already required enemies) | none automatic (no sp_test harness kills a squad member) |
| S14 | Night Person applied after the SPECIAL clamp | Night Person is a trait modifier like the others, inside the clamp [1, racial max + 2]: the night +1 was already part of the clamped trait SPECIAL, and the day value is now clamped too (`retail::nightPersonDayValue`; the change made is saved as `night_person_shift`, so night restores the night value; old saves load as before) | `testBugfixCharacterRules` |
| S15 | Sheet Barter is not the Barter prices use | The sheet and the prices use the same value, the skill (`skills[barter]`, with any equipment effect). The measured prices ($618 / $182) fit the bare skill and the retail sheet's +10 has no identified source (no item, chem or .ent modifier sets Barter), so the agreed value is the price one. No code change: FreeFT already showed the value it prices with | `testRetailBarterRules` (prices) |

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
| S7 | Fallover and Camouflage are dead stats | No intended formula exists anywhere: the recompute 0x6088d0 never sets them, no code reads them, and neither the manual nor the game text or tables describe what they should do. Giving them an effect would be inventing a feature |
