// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/chr_format.h"
#include "game/single_player_mode.h"

namespace game {

// The retail multiplayer review sheet: WCharacter with flags 0x60 (bit 5 + bit 6, MP, not create
// mode). "Edit Char." (0x4a9fd0) opens it on a loaded character; "Create Char." (0x4a9da0) shows
// it after CharCreate's DONE. Name, sex, race, portrait, colours, SPECIAL, traits and tags are
// read-only there. What the sheet changes:
// - Level + (0x460970): the XP to reach the next level (0x60bce0 -> 0x60bd30 attribute 0xb), with
//   the level-ups it brings (HP, skill points, perk counter); the character value (Pts.) grows
//   with the XP (0x607e20);
// - the selected skill's +/- spin (0x463b00 / 0x463ba0 -> 0x4639e0): one skill point step up, or
//   one step back (the points come back), never under the value of the last snapshot (+0x1209)
//   and never at 301 or more;
// - the perk chooser (0x45aa90 / 0x4b5d60) while perk points are left.
// The snapshot the skills cannot go under is taken when the sheet opens, by Level + and after a
// chosen perk (0x468200 at 0x4609d4 / 0x45ad3f).
class MpCharSheet {
  public:
	explicit MpCharSheet(const CustomSoldierDef &def);

	// The character with the changes (xp, skills, perks, Gain perk SPECIAL, hp_bonus = HP from
	// level-ups, unspent skill / perk points, perk counter)
	const CustomSoldierDef &def() const { return m_def; }
	int level() const { return m_level; }
	int skillPoints() const { return m_def.skill_points; }
	int perkPoints() const { return m_def.perk_points; }
	int skillFloor(int skill) const;

	bool canLevelUp() const;
	bool levelUp();
	bool raiseSkill(int skill);
	bool lowerSkill(int skill);
	// Perks the chooser lists now (none without perk points)
	vector<string> eligiblePerks() const;
	// `tag_skill`: the skill Tag! tags
	bool choosePerk(const string &perk, int tag_skill = -1);

	// The chooser opens by itself on open and after Level + while perk points and eligible
	// perks are left, until it is once closed without a perk (+0x1585, 0x460b80)
	bool perkChooserDue() const;
	void perkChooserClosed(bool chosen);

  private:
	void snapshot();

	CustomSoldierDef m_def;
	int m_level = 1;
	int m_floor[CustomSoldierDef::kNumSkills] = {};
	bool m_chooser_off = false;
};

// The sheet as a SoldierRPG for the derived statistics (perk / trait ids as names)
SoldierRPG mpSheetSoldier(const CustomSoldierDef &def, int level);
// The level of `xp` (retail xpForLevel table)
int mpLevelForXP(int xp);
// The most HP level-ups to `level` can give the sheet (END, Lifegiver and Brutish Hulk as they
// are now; they only grow), the bound a server puts on a custom character's hp_bonus
int mpMaxLevelHP(const CustomSoldierDef &def, int level);

}
