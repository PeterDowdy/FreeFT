// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/entity.h"
#include "hud/layer.h"

namespace hud {

// AP shown under "USE ON" for a non-weapon hand item, -1 for none
int handItemUseAP(const Item &);

class HudMainPanel : public HudLayer {
  public:
	HudMainPanel(const FRect &rect);
	// Screen rect of the hand 1 / hand 2 weapon bay
	FRect weaponBayRect(int hand) const;
	~HudMainPanel();

	void setRadarVisible(bool visible);
	void setSquadSelection(const vector<int> &selection) { m_selection = selection; }
	void setCurrentLayer(int layer_id);
	void setCanShowLayer(int layer_id, bool can_show);
	void applyCompactButtonStyle();
	void setPreferBurst(bool prefer_burst) { m_prefer_burst = prefer_burst; }
	bool preferBurst() const { return m_prefer_burst; }
	void setTooltipsSuppressed(bool suppressed);
	const Actor *activeActor() const;

  private:
	bool onEvent(const HudEvent &) override;
	void onUpdate(double time_diff) override;
	void onDraw(Canvas2D &out) const override;

	vector<int> m_selection;
	vector<PVImageView> m_group_icons;
	PVImageView m_bar_tex, m_panel_tex;
	PVImageView m_ap_front, m_ap_back;
	PHudWeapon m_hud_weapon;
	PHudWeapon m_hud_weapon2;
	PHudCharIcon m_hud_char_icon;
	PHudButton m_btn_radar;
	PHudButton m_btn_log;
	PHudButton m_ap_zone;
	vector<PHudButton> m_hud_stances;
	vector<PHudButton> m_hud_ai_stances;
	PHudButton m_hud_overwatch; // mp29: replaces the sentry buttons in TB / ITB
	vector<PHudButton> m_hud_buttons;
	PHudWidget m_tooltip_overlay;
	bool m_tooltips_suppressed = false;
	bool m_prefer_burst = false;
	bool m_reload_mode = false;
	bool m_has_living_actor = false;
	EntityRef m_last_actor_ref;
	string m_last_weapon_id;
	int m_cur_ap = 0;
	int m_max_ap = 0;
};

}
