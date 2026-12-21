// Copyright (C) 2026 Peter Dowdy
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
	// The PERKS button (0x45d9d0): shown while perk points are left once the chooser was
	// closed without a perk (+0x1585)
	bool perksButtonShown() const { return m_chooser_off && m_def.perk_points > 0; }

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

// ui25: text alignment of the retail widgets. A WText (0x6c7e10 style argument, +0xfa; the
// WCharacter labels are 0x65e070 / 0x468cd0, which pass it on) and a button label (0x6d0d60,
// +0x107, default 2) are drawn by the gui style's text routine 0x731bc0:
// - 0 left, 1 right, 2 centre: one line, x = left / left + (w - text w) / left + (w - text w)
//   / 2 (C division), y = top + (h - font height) / 2: every line of a font sits on the same
//   baseline, whatever its glyphs;
// - 3 / 4 / 5: word-wrapped from the top, each line left / right / centred, line advance font
//   height + font height / 4.
enum class RetailTextAlign { left = 0, right = 1, center = 2, wrap_left = 3, wrap_right = 4, wrap_center = 5 };
// Pen position (left, top of the font's line) of a one-line text (align 0..2) in `box`
int2 retailTextPos(const IRect &box, int text_w, int font_h, RetailTextAlign);
// The wrapped modes' line advance (0x731bc0: font height + (font height >> 2))
inline int retailWrapLineAdvance(int font_h) { return font_h + (font_h >> 2); }

// Widget positions of the review sheet (window pixels; the sheet is 800 x 600), from the
// WCharacter builders with flags 0x60 (bit 6: MP, not create, not view). Skill column base
// +0x1592 = 300, derived column base +0x1596 = 0.
namespace mp_sheet_layout {
	static constexpr int width = 800, height = 600;
	// 0x458b40: CharReview (800 x 472) at (0, 0), char_filler at (0, 472), CharRightFill at
	// (600, 0) (bit 6)
	inline int2 fillerPos() { return {0, 472}; }
	inline int2 rightFillPos() { return {600, 0}; }
	// 0x458b40: DONE at (0x140, 0x1ba), CANCEL 0x82 to its right (not view), no SAVE (bit 6),
	// PERKS at (base + 0x154, 0x1a3); all btn/small text buttons (0x65bcb0 style 2)
	inline int2 donePos() { return {320, 442}; }
	inline int2 cancelPos() { return {450, 442}; }
	inline int2 perksPos() { return {640, 419}; }
	// 0x4ba380 at (0x131, 0x105), 0x120 x 0xb4: the info panel (title label (12, 9, 287, 39),
	// text (10, 47, 158, 172), picture (146, 47, 284, 172))
	inline IRect infoPanel() { return {305, 261, 593, 441}; }
	inline IRect infoTitle() { return {317, 270, 592, 300}; }
	inline IRect infoText() { return {315, 308, 463, 433}; }
	// ui25: 0x4ba750(key): title locale name_<key> (align 0), second label locale mod_<key> at
	// (8, 0x19, 0x11b, 0x23) right-aligned (align 1; the skills' formula, "5% + (4 x AG)"),
	// picture gui/pip/<key>, text desc_<key>. 0x4bab00 sizes the picture box when the picture
	// changes: W = clamp(image w + 10, 120, 170) (no picture: 50, the box hidden), at the
	// panel's right edge (x = 288 - W, y 47 .. 172), the image centred in it at its own size
	// (0x718b80); the text box (0x6c8020, its scroll bar the right 11 px) is 293 - W wide from
	// x 10
	inline IRect infoLabel() { return {313, 286, 588, 296}; }
	static constexpr int info_scrollbar_w = 11;
	int infoPictureBoxWidth(int image_w);
	IRect infoPictureBox(int image_w);
	IRect infoTextBox(int image_w);
	// The image's top-left in its box (0x718b80: ((w - image w) / 2, (h - image h) / 2))
	int2 infoPicturePos(int2 image_size);

	// ui25: alignment of each text (RetailTextAlign): the plates are buttons (0x6d0d60
	// default 2, centred); the SPECIAL short_ labels and the PERKS / STATUS / KILLS tab labels
	// are centred (0x45f1e0 / 0x464b30: 2); the info panel's mod_ label is right-aligned (1);
	// everything else is left-aligned (0): the rating words, the Level / Exp / Next lines, the
	// status and derived lines (value: the same box from x + 87, 0x65e380 +0x102), SKILLS and
	// Pts. titles, the skill rows (value from x + 200), the info title, CharCreate's traits
	// title and trait rows and the HAIR / SKIN / OTHER labels. CharCreate's Char Pts label is
	// centred (2); the portrait's Pts. line is centred in its bottom 14 px (0x4bc7d0: 2)
	static constexpr RetailTextAlign plate_align = RetailTextAlign::center;
	static constexpr RetailTextAlign special_label_align = RetailTextAlign::center;
	static constexpr RetailTextAlign tab_align = RetailTextAlign::center;
	static constexpr RetailTextAlign info_label_align = RetailTextAlign::right;
	static constexpr RetailTextAlign points_line_align = RetailTextAlign::center;
	static constexpr RetailTextAlign text_align = RetailTextAlign::left;
	// The value part of a status / derived line or a skill row (0x65e380: second text from x
	// + 0x102 in the same box, same alignment)
	inline IRect valueBox(const IRect &row, int dx) { return {row.x() + dx, row.y(), row.ex(), row.ey()}; }

	// 0x45ba70: header plates btn/CName (0, 0), CAge (135, 0), CSex (215, 0), CRace (296, 0)
	inline int2 platePos(int i) {
		const int x[4] = {0, 135, 215, 296};
		return {x[i], 0};
	}
	// 0x45ba70: portrait widget 0x4bbb30 at (0x296, 0x23), 75 x 100, with the "%d Pts."
	// line (0x4bcd10(1), drawn by 0x4bc7d0 in its bottom 14 px); sprite viewer 0x46bae0
	// (0x296, 0xa5, 0x2e1, 0x109); ArrowL / ArrowR at (0x26c, 0xe1) / (0x2f0, 0xe1)
	inline IRect portrait() { return {662, 35, 737, 135}; }
	inline IRect pointsLine() { return {662, 121, 737, 135}; }
	inline IRect sprite() { return {662, 165, 737, 265}; }
	inline int2 arrowLPos() { return {620, 225}; }
	inline int2 arrowRPos() { return {752, 225}; }

	// 0x45f1e0: SPECIAL rows d = 0x3b + 0x20 i: short_ label (7, d - 22, 36, d), 2 digit
	// spin_large drum at (39, d - 19), rating (78, d - 18, 132, d + 4)
	inline IRect specialLabel(int i) { return {7, 37 + 32 * i, 36, 59 + 32 * i}; }
	inline int2 specialDrumPos(int i) { return {39, 40 + 32 * i}; }
	inline IRect specialRating(int i) { return {78, 41 + 32 * i, 132, 63 + 32 * i}; }
	// 0x45f1e0 (not create): Level / Experience / Next level lines, Level + (splus) at
	// (0x7f, 0x113) (+0x120: bit 5)
	inline IRect levelLine(int n) { return {22, 275 + 11 * n, 142, 285 + 11 * n}; }
	inline int2 levelPlusPos() { return {127, 275}; }

	// 0x460e90: 9 status lines (Hit Points first) at (0xaa, 0x2f + 11 i, 0x120, ...), then the
	// derived statistics (armorClass .. levelsPerPerk) at (0xaa, 0xae + 11 i, 0xaa + 0x76, ...)
	// with the value at x + 0x57
	static constexpr int num_status_lines = 9, num_derived = 12, derived_value_dx = 87;
	inline IRect statusLine(int i) { return {170, 47 + 11 * i, 288, 58 + 11 * i}; }
	inline IRect derivedRow(int i) { return {170, 174 + 11 * i, 288, 185 + 11 * i}; }

	// 0x4624c0: SKILLS title (base + 0x19, 0x24, base + 0x99, 0x3f); skill points drum (2
	// digits) at (base + 0xbf, 0x28) with short_skillPoints (base + 0xe6, 0x24, base + 0x119,
	// 0x3f); rows y = 0x44 + 10 i: tag lamp at (base + 8, y), name (base + 0x28, y, base +
	// 0x113, y + 10) with the value at x + 200
	static constexpr int skill_value_dx = 200;
	inline IRect skillsTitle() { return {325, 36, 453, 63}; }
	inline int2 skillPointsDrumPos() { return {491, 40}; }
	inline IRect skillPointsLabel() { return {530, 36, 581, 63}; }
	inline int2 skillTagPos(int i) { return {308, 68 + 10 * i}; }
	inline IRect skillRow(int i) { return {340, 68 + 10 * i, 575, 78 + 10 * i}; }
	// btn/sk_slider at (base + 0xfe, 0x3a + 10 selected) (0x463d90), its splus at (0x18, 4) and
	// sminus at (0x18, 0xf) inside it (not create, not view)
	inline int2 sliderPos(int selected) { return {554, 58 + 10 * selected}; }
	inline int2 sliderPlusPos(int selected) { return sliderPos(selected) + int2(24, 4); }
	inline int2 sliderMinusPos(int selected) { return sliderPos(selected) + int2(24, 15); }

	// 0x464b30: tab strip (2, 0x13e, 0x126, 0x162) with PERKS / STATUS / KILLS (images
	// btn/statustab1..3, 292 x 36, at the strip's corner) and the list (0xe, 0x168, 0x120, 0x1cd)
	inline IRect tabStrip() { return {2, 318, 294, 354}; }
	inline IRect tab(int i) {
		const int x0[3] = {6, 100, 194}, x1[3] = {102, 194, 287};
		return {2 + x0[i], 318, 2 + x1[i], 354};
	}
	inline IRect tabList() { return {14, 360, 288, 461}; }

	// Perk chooser 0x4b5d60 -> 0x4b5fd0: back/Perks (613 x 227) centred on the sheet; title
	// (0x28, 0x10, 0xf0, 0x26), DONE at (0x1e, 0xbe), CANCEL 0x82 to its right, info panel
	// 0x4ba380 at (0x136, 0x14), list (0x24, 0x2f, 0x114, 0xb5)
	static constexpr int perk_back_w = 613, perk_back_h = 227;
	inline int2 perkChooserPos() { return {(width - perk_back_w) / 2, (height - perk_back_h) / 2}; }
	inline IRect perkChooser() { return IRect(perkChooserPos(), perkChooserPos() + int2(perk_back_w, perk_back_h)); }
	inline IRect perkTitle() { return IRect(40, 16, 240, 38) + perkChooserPos(); }
	inline IRect perkList() { return IRect(36, 47, 276, 181) + perkChooserPos(); }
	inline int2 perkDonePos() { return perkChooserPos() + int2(30, 190); }
	inline int2 perkCancelPos() { return perkChooserPos() + int2(160, 190); }
	inline IRect perkInfo() { return IRect(310, 20, 598, 200) + perkChooserPos(); }
}

// ui24: widget positions of the creator (CharCreate: WCharacter 0x458b40 create mode, SP flags
// 0x11 = bit 0 + bit 4, MP flags 0x51 = + bit 6), window pixels (800 x 600, back/CharCreate
// 800 x 472 at (0, 0)). Skill column base +0x1592 = 300, derived base +0x1596 = 0 as on the
// review sheet; the builders share the review sheet's positions where they do not branch on
// create mode (plates, SPECIAL labels / drums / ratings, status and derived lines, skill rows,
// info panel, portrait, sprite, DONE / CANCEL).
namespace char_create_layout {
	namespace R = mp_sheet_layout;
	using R::cancelPos;
	using R::derived_value_dx;
	using R::derivedRow;
	using R::donePos;
	using R::infoPanel;
	using R::infoText;
	using R::infoTitle;
	using R::platePos;
	using R::pointsLine;
	using R::portrait;
	using R::skill_value_dx;
	using R::skillRow;
	using R::skillsTitle;
	using R::skillTagPos;
	using R::specialDrumPos;
	using R::specialLabel;
	using R::specialRating;
	using R::sprite;
	using R::statusLine;

	// 0x45f1e0 (create, +0x11d): splus at (0x87, d - 0x14), sminus at (0x87, d - 8), d = 0x3b +
	// 0x20 i
	inline int2 specialPlusPos(int i) { return {135, 39 + 32 * i}; }
	inline int2 specialMinusPos(int i) { return {135, 51 + 32 * i}; }
	// name_charPoints (5, 0x114, 0x6b, 0x12d) and its 2 digit spin_large drum at (0x70, 0x116)
	inline IRect charPointsLabel() { return {5, 276, 107, 301}; }
	// ui25: name_charPoints is centred in its box (0x45f1e0: 0x65e070 style 2)
	static constexpr RetailTextAlign char_points_align = RetailTextAlign::center;
	// ui25: the traits title and trait rows are left-aligned (0x463e40: style 0)
	static constexpr RetailTextAlign traits_title_align = RetailTextAlign::left;
	using R::info_label_align;
	using R::infoLabel;
	using R::infoPictureBox;
	using R::infoTextBox;
	using R::infoPicturePos;
	using R::plate_align;
	using R::points_line_align;
	using R::special_label_align;
	using R::text_align;
	using R::valueBox;
	inline int2 charPointsDrumPos() { return {112, 278}; }

	// 0x4624c0 (create): short_tagSkills (base + 0xe6, 0x24, base + 0x119, 0x3f) and the tag
	// counter drum at (base + 0xbf, 0x28), where the review sheet has the skill points
	inline IRect tagsLabel() { return R::skillPointsLabel(); }
	inline int2 tagsDrumPos() { return R::skillPointsDrumPos(); }

	// 0x463e40 (create mode instead of the 0x464b30 tabs): name_otraits (0x2d, 0x13d, 0x109,
	// 0x158); 16 trait rows, 8 per column, y = 0x15a + 13 r: text (x0, y, x0 + 0x6e, y + 12) with
	// x0 0x23 / 0xa0, tag lamp at (6 / 0x117, y + 1)
	inline IRect traitsTitle() { return {45, 317, 265, 344}; }
	inline IRect traitRow(int i) {
		int x0 = i < 8 ? 35 : 160, y = 346 + 13 * (i % 8);
		return {x0, y, x0 + 110, y + 12};
	}
	inline int2 traitLampPos(int i) { return {i < 8 ? 6 : 279, 347 + 13 * (i % 8)}; }

	// 0x45ba70 (create): portrait ArrowL / ArrowR at (0x26c, 100) / (0x2f0, 100) (0x45ecb0 /
	// 0x45ed80), the sprite's at (0x26c, 0xe1) / (0x2f0, 0xe1)
	inline int2 portraitArrowLPos() { return {620, 100}; }
	inline int2 portraitArrowRPos() { return {752, 100}; }
	inline int2 spriteArrowLPos() { return R::arrowLPos(); }
	inline int2 spriteArrowRPos() { return R::arrowRPos(); }
	// HAIR / SKIN / OTHER: WPullDownColorList (0x28a, 0x11d + 0x1f i, 0x2a0, 0x137 + 0x1f i)
	// and its charCreate_color* label (0x2a9, 0x11d + 0x1f i, 0x30d, 0x133 + 0x1f i)
	inline IRect colorPicker(int i) { return {650, 285 + 31 * i, 672, 311 + 31 * i}; }
	inline IRect colorLabel(int i) { return {681, 285 + 31 * i, 781, 307 + 31 * i}; }
	// Tough Guy check box (bit 4, not MP): btn/check at (0x280, 400) (0x65c780); its
	// option_toughGuy label 10 px right of the box, as high as the box
	inline int2 toughGuyPos() { return {640, 400}; }
	// ui25: 0x65c780 sizes the check box widget to box w + 20 + text w and puts the label in
	// (box w + 10, 0, box w + 20 + text w, box h), centred (0x468cd0 style 2): the text starts
	// 15 px right of the box
	inline IRect toughGuyLabel(int2 box_size, int text_w) {
		int x = toughGuyPos().x + box_size.x + 10;
		return {x, toughGuyPos().y, x + text_w + 10, toughGuyPos().y + box_size.y};
	}
	static constexpr RetailTextAlign tough_guy_align = RetailTextAlign::center;
}

}
