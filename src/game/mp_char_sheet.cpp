// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/mp_char_sheet.h"

#include "game/character_rules.h"
#include "game/death_match.h"
#include "game/perks.h"
#include "game/single_player_mode.h"

namespace game {

namespace {
	// The sheet as a SoldierRPG (MP sheets keep perk / trait ids: "lifegiver" -> "Lifegiver")
	SoldierRPG sheetRPG(const CustomSoldierDef &def, int level) {
		SoldierRPG rpg;
		int *stats[7] = {&rpg.str, &rpg.per, &rpg.end, &rpg.cha, &rpg.intel, &rpg.agi, &rpg.lck};
		for(int i = 0; i < 7; i++)
			*stats[i] = def.special[i];
		for(int i = 0; i < SoldierRPG::skill_count; i++)
			rpg.skills[i] = i < CustomSoldierDef::kNumSkills ? def.skills[i] : 0;
		const auto &db = PerkDatabase::instance();
		for(const auto &id : def.perks) {
			const auto *perk = db.findPerk(id);
			rpg.perks.push_back(perk ? perk->name : id);
		}
		for(const auto &id : def.traits) {
			const auto *trait = db.findTrait(id);
			rpg.traits.push_back(trait ? trait->name : id);
		}
		rpg.race = def.race;
		rpg.tag_skills = def.tag_skills;
		rpg.level = level;
		rpg.level_hp = def.hp_bonus;
		rpg.skill_points = def.skill_points;
		rpg.pending_perk_points = def.perk_points;
		rpg.levels_since_perk = def.levels_since_perk;
		return rpg;
	}
}

SoldierRPG mpSheetSoldier(const CustomSoldierDef &def, int level) {
	SoldierRPG rpg = sheetRPG(def, level);
	rpg.xp = def.xp;
	rpg.actor_proto = def.actor_proto;
	rpg.max_ap = rpg.ap = float(retailDerivedStats(rpg).max_ap);
	return rpg;
}

int mpLevelForXP(int xp) {
	int level = 1;
	while(level < retail::max_level && xp >= retail::xpForLevel(level + 1))
		level++;
	return level;
}

int mpMaxLevelHP(const CustomSoldierDef &def, int level) {
	SoldierRPG rpg = sheetRPG(def, 1);
	int per_level = retail::hpPerLevel(rpg.end, retailPerkRank(rpg, "Brutish Hulk") > 0,
									   retailPerkRank(rpg, "Lifegiver"));
	return max(0, level - 1) * per_level;
}

MpCharSheet::MpCharSheet(const CustomSoldierDef &def) : m_def(def) {
	m_level = mpLevelForXP(m_def.xp);
	m_def.skill_points = max(0, m_def.skill_points);
	m_def.perk_points = max(0, m_def.perk_points);
	snapshot();
}

void MpCharSheet::snapshot() {
	for(int i = 0; i < CustomSoldierDef::kNumSkills; i++)
		m_floor[i] = m_def.skills[i];
}

int MpCharSheet::skillFloor(int skill) const {
	return skill >= 0 && skill < CustomSoldierDef::kNumSkills ? m_floor[skill] : 0;
}

bool MpCharSheet::canLevelUp() const { return m_level < retail::max_level; }

bool MpCharSheet::levelUp() {
	if(!canLevelUp())
		return false;
	// 0x460970: the undo snapshot, then XP = xpForLevel(level + 1) - XP (0x60bce0); the
	// attribute change (0x60bd30) runs the level-up (0x607b30) for each level reached
	snapshot();
	int target = retail::xpForLevel(m_level + 1);
	m_def.xp = max(m_def.xp, target);
	while(m_level < retail::max_level && m_def.xp >= retail::xpForLevel(m_level + 1)) {
		SoldierRPG rpg = sheetRPG(m_def, ++m_level);
		retailApplyLevelUp(rpg);
		m_def.hp_bonus = rpg.level_hp;
		m_def.skill_points = rpg.skill_points;
		m_def.perk_points = rpg.pending_perk_points;
		m_def.levels_since_perk = rpg.levels_since_perk;
	}
	return true;
}

bool MpCharSheet::raiseSkill(int skill) {
	if(skill < 0 || skill >= CustomSoldierDef::kNumSkills)
		return false;
	bool tagged = isOneOf(skill, m_def.tag_skills);
	if(m_def.skills[skill] + retail::skillGainPerPoint(tagged) > retail::skill_cap)
		return false;
	// the char screen + (0x60fbc3), as the server's level-up spending
	int perk_points = 0;
	return DeathMatchServer::applyMpLevelUp(m_def, m_def.skill_points, perk_points, m_level, 0,
											skill, "");
}

bool MpCharSheet::lowerSkill(int skill) {
	if(skill < 0 || skill >= CustomSoldierDef::kNumSkills)
		return false;
	bool tagged = isOneOf(skill, m_def.tag_skills);
	int value = m_def.skills[skill] - retail::skillGainPerPoint(tagged);
	// 0x4639e0(-1): never under the snapshot; the step's points come back (0x60bc90)
	if(value < m_floor[skill] || value < 0)
		return false;
	m_def.skills[skill] = value;
	m_def.skill_points += retail::skillPointCost(value);
	return true;
}

vector<string> MpCharSheet::eligiblePerks() const {
	vector<string> out;
	if(m_def.perk_points <= 0)
		return out;
	for(const auto &name : SinglePlayerMode::availablePerks()) {
		CustomSoldierDef def = m_def;
		int skp = def.skill_points, pp = def.perk_points;
		if(DeathMatchServer::applyMpLevelUp(def, skp, pp, m_level, 1, -1, name))
			out.push_back(name);
	}
	return out;
}

bool MpCharSheet::choosePerk(const string &perk, int tag_skill) {
	if(!DeathMatchServer::applyMpLevelUp(m_def, m_def.skill_points, m_def.perk_points, m_level, 1,
										 tag_skill, perk))
		return false;
	snapshot(); // 0x45ad3f: after the perk
	return true;
}

bool MpCharSheet::perkChooserDue() const {
	return !m_chooser_off && m_def.perk_points > 0 && !eligiblePerks().empty();
}

void MpCharSheet::perkChooserClosed(bool chosen) {
	if(!chosen)
		m_chooser_off = true;
}

int2 retailTextPos(const IRect &box, int text_w, int font_h, RetailTextAlign align) {
	// 0x731bc0 for styles 0..2 (C integer division truncates towards zero)
	int x = box.x();
	if(align == RetailTextAlign::right)
		x += box.width() - text_w;
	else if(align == RetailTextAlign::center)
		x += (box.width() - text_w) / 2;
	int y = box.y() + (box.height() - font_h) / 2;
	return {x, y};
}

namespace mp_sheet_layout {
	int infoPictureBoxWidth(int image_w) {
		// 0x4bab00: min(image w + 10, 0xaa), at least 0x78 (0x32 without a picture)
		int lo = image_w >= 1 ? 120 : 50;
		return max(min(max(image_w, 0) + 10, 170), lo);
	}
	IRect infoPictureBox(int image_w) {
		IRect panel = infoPanel();
		int w = infoPictureBoxWidth(image_w);
		return {panel.x() + panel.width() - w, panel.y() + 47, panel.x() + panel.width(), panel.y() + 172};
	}
	IRect infoTextBox(int image_w) {
		IRect panel = infoPanel();
		int w = panel.width() - infoPictureBoxWidth(image_w) + 5;
		return {panel.x() + 10, panel.y() + 47, panel.x() + 10 + w, panel.y() + 172};
	}
	int2 infoPicturePos(int2 image_size) {
		IRect box = infoPictureBox(image_size.x);
		return box.min() + (box.size() - image_size) / 2;
	}
}

}
