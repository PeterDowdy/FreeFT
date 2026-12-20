// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"

namespace game {

struct SpriteColors;
struct SoldierRPG;

struct CustomSoldierDef {
	static constexpr int kNumSpecial = 7;
	// ui24: retail's 18 skills (Actor attributes 44..61, smallGuns .. outdoorsman); the MP
	// review sheet lists all 18 rows (0x4624c0). FreeFT MP sheets had 15 (no Barter /
	// Gambling / Outdoorsman); .chr files without them get the SPECIAL formula values.
	static constexpr int kNumSkills = 18;
	static constexpr int kNumOldSkills = 15;
	static constexpr int kMinSpecial = 1;
	// highest current value: racial maximum + 2 (0x6088d0; Deathclaw AG 16 + 2). ui27: was 16
	static constexpr int kMaxSpecial = 18;
	static constexpr int kMinSkill = 0;
	// fin23: retail's skill cap (retail::skill_cap): a bought point is refused when the skill
	// would pass 300 (attribute 0xe in 0x60a490: 300 < skill + 1 (2 tagged)), and the sheet's
	// spin takes values below 301 (0x4639e0), in SP and on the MP sheets alike. FreeFT had 200.
	static constexpr int kMaxSkill = 300;
	static constexpr int kMaxItems = 40;

	string name = "Recruit";
	string race = "human";
	string actor_proto = "male";
	// The current SPECIAL (what the match and the sheets use): base_special + the trait
	// modifiers (0x6080c0), clamped to [1, racial max + 2] (0x6088d0); see soldierSyncSpecial
	int special[kNumSpecial] = {5, 5, 5, 5, 5, 5, 5};
	// ui27: the retail base SPECIAL (Actor attributes 0..6): what the creator's spins change
	// (0x60ba20), what a retail .chr holds and what Gain perks raise. Premades: their .ent
	// base (mp_dc04 ST 11 -> 13 with Bruiser)
	int base_special[kNumSpecial] = {5, 5, 5, 5, 5, 5, 5};
	vector<string> traits;
	int skills[kNumSkills] = {35, 25, 25, 30, 30, 25, 20, 20, 20, 15, 15, 15, 15, 15, 15, 20, 25, 20};
	// gui/char portrait (retail Display Name / actor portrait, e.g. CORE_rec_hm01, mp_hm04);
	// empty: the retail creator's default for the race and sex (mpDefaultPortrait)
	string portrait;
	vector<string> perks;
	string weapon_id = "pistol_9mm";
	string armour_id = "leather";
	string ammo_id = "ammo_9mm";
	int ammo_count = 30;
	// Extra max HP from levels (retail attribute 18); only premade pool soldiers have it
	int hp_bonus = 0;
	// Retail item entity paths carried into the match (premade kit + MP store purchases,
	// e.g. "entities/weapons/Rifles/ak47Rifle.ent"). When set they replace weapon/armour/ammo.
	vector<string> items;
	// Per item of `items` (parallel, may be shorter; 0 or missing: the default): the stack count
	// (default 1, an ammo box for ammo) and the retail ValueBase of one unit (default the store
	// .ent value). Premade kits carry their .chr Count and instance ValueBase: a premade's
	// laserMiniGun is worth 30000, the store's 60000 (unit cost 0x4d8230, mp13).
	vector<int> item_counts, item_values;
	// Experience carried between MP maps (net.allowXP, 1.27)
	int xp = 0;
	// Unspent level-up points and the levSincePerk counter (the MP review sheet's Level +,
	// game/mp_char_sheet.h); a new character's counter starts at 1 (exe 0x607bf9)
	int skill_points = 0, perk_points = 0, levels_since_perk = 1;
	// HAND 1 / HAND 2 of the MP equip screen (retail Actor Hand1 / Hand2 hold any item stack:
	// weapon, kit, stimpaks, grenades ...): indices into `items`, -1 an empty hand. Without
	// explicit_hands the first two weapons of `items` are the hands (premade kits).
	bool explicit_hands = false;
	int hands[2] = {-1, -1};
	// Sprite colours: the premade's retail .ent Base / Skin / Hair / Team (SpriteColors string)
	// and the CharCreate HAIR / SKIN / OTHER picks (-1: not picked, the segment keeps `colors`)
	string colors;
	int color_picks[3] = {-1, -1, -1};
	// Tag skills (SkillId values): +20 in the skill formula (0x60f320), +2 per level-up point
	// (0x60fbc3). Retail keeps them in the Actor attributes as one flag byte per skill at
	// attribute 62 (attribs + 0xf8, skill section + 0x4c); ui25: saved in .chr files (<tags>)
	// and read from the retail premades (data/mp_pool.xml)
	vector<int> tag_skills;
	// ui25: the retail .chr's ESH Display Name (premades: "mp_hm04"). An actor without its own
	// Name shows locale name_<Display Name> ("Stein") on the sheet's name plate (0x64f5d0)
	string display_name;
};

// Retail MP character creator per race (measured in retail 1.27, retail_lab FINDINGS §15):
// start SPECIAL, per-stat min / max, a pool of start + 5 free points (1 point per stat step)
// and the character value in Pts.
struct MpRaceRules {
	const char *race;
	int start[CustomSoldierDef::kNumSpecial];
	int min[CustomSoldierDef::kNumSpecial];
	int max[CustomSoldierDef::kNumSpecial];
	int pool;  // total SPECIAL points (sum of start + 5 free)
	int value; // character value (Pts.)
};
// Rules for a race name (human, mutant, deathclaw, ghoul, robot, dog); human if unknown
const MpRaceRules &mpRaceRules(const string &race);
// Empty if the soldier could come out of the retail creator, else the problem (ui27): the
// base SPECIAL without the review sheet's Gain perks is at least the racial minimum (the
// creator's minus, 0x60ba20) and within the point pool, its current value (base + traits) is
// within the racial min .. max (DONE, 0x60a960), and `special` is the current value of
// `base_special` (soldierCurrentSpecial)
string mpSpecialError(const CustomSoldierDef &);
// The current SPECIAL without the Gain perks taken on the review sheet (Gain X +1, Death
// Sense PE +2)
void mpCreatorSpecial(const CustomSoldierDef &, int special[7]);
// ui27: the base SPECIAL without those Gain perks (what the creator set)
void mpCreatorBaseSpecial(const CustomSoldierDef &, int base[7]);

// ui27: the retail creator's SPECIAL rules (WCharacter create mode, SP 0x11 and MP 0x51 alike).
// `base`: the spins' values (Actor attributes 0..6); `traits`: ids or names; `race`: any
// CustomSoldierDef / creator race name.
// The pool: 5 + the race's median SPECIAL (races.txt statbase; humans 40)
int creatorSpecialPool(const string &race);
// splus 0x4608b0 -> 0x60ba20(+1): points left and base + trait modifier below the racial
// max (the unclamped sum: Bruiser human ST stops at base 8 = 10)
bool creatorCanRaise(const int base[7], const string &race, const vector<string> &traits,
					 int stat, int points_left);
// sminus 0x4608e0 -> 0x60ba20(-1): the base above the racial minimum
bool creatorCanLower(const int base[7], const string &race, int stat);
// The rating word is red (0x460360, create mode) when the current value is outside the racial
// min .. max; DONE (0x467560) then refuses with char_statsrange (0x60a960: every current value
// within min .. max and the base sum within the pool)
bool creatorStatInRange(const int base[7], const string &race, const vector<string> &traits,
						int stat);
bool creatorSpecialInRange(const int base[7], const string &race, const vector<string> &traits);
// Sets base_special and the current `special` from it (soldierCurrentSpecial)
void soldierSetBaseSpecial(CustomSoldierDef &, const int base[7]);
// The current SPECIAL of the soldier's base_special, race and traits
void soldierCurrentSpecial(const CustomSoldierDef &, int out[7]);
// Old sheets (.chr files without base="1", SP exports): base = current - trait modifiers
void soldierDeriveBaseSpecial(CustomSoldierDef &);

const char *specialStatName(int index);
const char *specialStatShortName(int index);
const char *skillName(int index);
// ui24: the retail creator's portrait choices for a race and sex (WCharacter 0x45b650, create
// mode): tables/male.txt or female.txt for BOS humans, deathclaws.txt, supermutants.txt,
// dog.txt, ghouls.txt, robots.txt; any other race has none. SP (flags 0x11) and MP (0x51)
// creators use the same lists. `race`: CustomSoldierDef / retail::raceRules names.
CSpan<const char *> retailPortraitList(const string &race, bool female);
// The portrait the creator shows for a character whose portrait is not in the list: the
// list's first entry (0x45d690: index -1 -> the actor's own if listed, else 0)
string mpDefaultPortrait(const string &race, bool female);
// The soldier's portrait: def.portrait, else mpDefaultPortrait
string soldierPortrait(const CustomSoldierDef &);
// True if `portrait` is one of the creator's choices for the soldier's race and sex
bool isRetailPortraitChoice(const CustomSoldierDef &, const string &portrait);
// Retail character value (BOS.exe 0x607e20, x10 the points): race base + level (XP) term
int mpCharacterValue(const CustomSoldierDef &s);
// Points of an actor (the "NNN Pts." under a portrait): trunc((character value 0x607e20 of the
// race and XP + ValueBase of what it carries) / 10) (0x630a90 / 0x4d8230). r4_recruit3:
// Trevor, human, 1000 XP, bosLeather (450) -> 245 Pts.
int retailActorPoints(const string &race, int xp, int items_value_base);
int evaluatePointBuyCost(const CustomSoldierDef &s);
bool saveChrFile(const string &path, const CustomSoldierDef &s);
bool loadChrFile(const string &path, CustomSoldierDef &out);
// Parses a <character> node (the .chr XML format, also used by data/mp_pool.xml)
bool loadChrNode(CXmlNode, CustomSoldierDef &out);
// A skill's SPECIAL formula value with the soldier's traits, perks and tags (the value a .chr
// file without the skill gets)
int mpSkillBaseline(const CustomSoldierDef &, int skill);
// ui27: the folder's .chr files (paths) in the order retail's _findfirst / _findnext walk
// user/char on NTFS (0x4c5db0): the directory index order, file names compared after the upcase
// table (ntfsNameLess); the same on every platform and file system
vector<string> listChrFiles(const string &dir = "data/characters");
// NTFS $I30 index order of two file names (UTF-8): UTF-16 code units compared after upper-casing
// (ASCII and Latin-1 letters, as NTFS's upcase table maps them; U+00FF -> U+0178), then byte order
// for names that only differ in case (not possible on NTFS; keeps the order deterministic)
bool ntfsNameLess(const string &a, const string &b);
// ui26: a retail premade's current SPECIAL from its .ent base (ui27: every soldier's) (attributes 0..6, not clamped):
// base + the trait modifiers, clamped to [1, racial max + 2] (0x6088d0: the race's statbase
// max row, races.txt via 0x626e10 + 0x44). Only the current value is clamped: a base above
// the racial max (mp_go02 PE 15, the ghoul's is 14; mp_ra04 human ST 11) or of 0 (the CH of
// Gifted premades) stands. mp_dc04: ST 11 + Bruiser 2 = 13. `traits`: .chr ids or names
void retailPremadeSpecial(const int base[7], const string &race, const vector<string> &traits,
						  int out[7]);
// Retail bug E7: several MP premades have a base SPECIAL outside the creator rules (mp_go02 PE
// 15 over the ghoul max 14, mp_ra04 human ST 11, five Gifted premades with CH 0), hidden only
// by the current-value clamp. Fixed: a loaded base (<special base="1">) is clamped to the
// race's [statbase min, max] (races.txt), the range the creator allows
void premadeBaseSpecialInRange(int base[7], const string &race);
// ui25: the name plate of the character sheets (0x45d9d0 -> 0x64f5d0): the actor's Name, else
// locale name_<Display Name>. Pool premades have no retail Name (their FreeFT name is the
// Display Name), so they show the locale name ("Stein" for mp_hm04)
string soldierSheetName(const CustomSoldierDef &);
// ui25: the SP character sheet's SAVE (0x45a180 -> 0x4c4170 saveChar_title -> 0x4c4d80)
// writes the actor to user/char/<name>.chr; FreeFT writes its own .chr format to
// data/characters/<name>.chr (ui26: the name typed in the dialog below), the folder MP Create
// / Edit Char. lists. The character's
// SPECIAL, skills, tags, traits, perks, portrait, XP and level-up state; no kit (the MP EQUIP
// screen picks it)
CustomSoldierDef soldierChrDef(const string &name, const SoldierRPG &);
// ui26: retail's character file dialog of that SAVE (0x4c4170 with save set, back/saveload):
// the character first (gui/misc/new_file, labelled with its sheet name), then each .chr of the
// folder by file name without the extension (gui/misc/file); the info line ("Name:") is the
// name of the character in the file (0x4c5db0 / 0x4c5720)
struct ChrDialogEntry {
	string label, file, info_name; // file: empty for the character's own entry
};
vector<ChrDialogEntry> chrDialogEntries(const string &sheet_name, const string &folder);
// The file the dialog writes for a typed name: <folder>/<name>.chr (0x4c4d80, the name as typed)
string chrDialogPath(const string &name, const string &folder);
// 0x4c4d80's checks after OK, in its order: a character of invalid_save_chars (0x4bde80,
// save_invalidFileName), an empty name (save_noFileName, no trimming), an existing file
// (saveLoad_confirmOverwrite, YES / NO)
enum class ChrSaveCheck { ok, invalid_chars, no_name, exists };
ChrSaveCheck chrDialogCheck(const string &name, const string &folder);

// ui27: the dialog's list (decoded from 0x4c4170, 0x4c5db0, WListBox 0x6cd7c0 / 0x6cd9d0 and
// its item 0x6cd2c0 / 0x6cd4a0). The list box (64,72)-(372,552) keeps its last 12 px for the
// scroll bar (0x6cd7c0); each entry is created 0 x 20 (0x4c5db0: auto width), so 0x6cd9d0
// makes it the box width less the bar less 2 (294) and stacks the rows 20 px apart from the
// box corner, no gap. An entry draws its icon (gui/misc/new_file / file) at (2, (h - 1 - icon
// h - 1) / 2) and its label from x = icon w + 6 in (x, 1, w, h - 1), left-aligned (style
// draw-text 0x731bc0 align 0: y = 1 + (19 - font h) / 2) in font_normal (fnt_monitor). The
// entries are made with the highlight flag (+0x13d = 1): no selection fill; the label is
// color_consoleGreen (60,248,0), the selected one's color_consoleSelect (252,252,124), and
// the selected entry's .zar icon is blended halfway to color_consoleSelect (0x709870(colour,
// 0.5): c + (select - c) * 0.5 per channel in the palette pass 0x708e70, truncated).
// The picture box (457,58)-(737,225) (0x7189a0 with picture name "", +0xff = 1) never gets a
// picture: 0x4c5720 only shows it (vtable +0xc), so it stays empty, as FreeFT draws it.
namespace chr_dialog_layout {
	inline const IRect list(64, 72, 372, 552);
	inline const IRect picture(457, 58, 737, 225);
	constexpr int scroll_bar_width = 12;
	constexpr int row_width = 372 - 64 - scroll_bar_width - 2; // 294
	constexpr int row_height = 20;
	// Positions inside a row (C division: truncation toward zero)
	inline int2 iconPos(int2 icon_size) { return {2, (row_height - 1 - icon_size.y - 1) / 2}; }
	inline int textX(int icon_width) { return icon_width + 6; }
	inline int textY(int font_height) { return 1 + (row_height - 1 - font_height) / 2; }
	inline const IColor text_color(60, 248, 0), selected_text_color(252, 252, 124);
	// The selected entry's icon pixel (alpha kept)
	IColor selectedIconPixel(IColor);
}

// Network form of a soldier (MP squads keep SPECIAL / skills / perks on the server).
// load() clamps every value into its legal range.
void saveSoldier(MemoryStream &, const CustomSoldierDef &);
void loadSoldier(MemoryStream &, CustomSoldierDef &);
// Retail hit points: 15 + STR + 2 x END + level bonus
int soldierMaxHitPoints(const CustomSoldierDef &);
// Same SPECIAL, skills, perks, traits and race (name and equipment may differ)
bool sameSoldierSheet(const CustomSoldierDef &, const CustomSoldierDef &);
// The soldier's sprite colours: `colors` with the HAIR / SKIN / OTHER picks applied
SpriteColors soldierColors(const CustomSoldierDef &);
// Retail bug U5 fix: the creator applies the entry each HAIR / SKIN / OTHER list shows on open,
// so a pick of -1 (not picked) becomes the shown entry
inline void creatorShownColorPicks(int picks[3], const int shown[3]) {
	for(int i = 0; i < 3; i++)
		if(picks[i] < 0)
			picks[i] = shown[i] < 0 ? 0 : shown[i];
}
// Splits "a;b;c" retail item lists
vector<string> splitItemList(Str list);

}
