// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/character.h"
#include "hud/button.h"

namespace hud {

void drawInterlacedPortrait(Canvas2D &, PVImageView, FRect rect, FRect uv, FColor tint,
							bool first_row_dark, float scanline_opacity);

class HudCharIcon : public HudButton {
  public:
	HudCharIcon(const FRect &target_rect);
	~HudCharIcon();

	void setHP(int current, int max) {
		m_current_hp = current;
		m_max_hp = max;
	}
	void setAC(int ac) { m_ac = ac; }
	void setCharacter(PCharacter character) { m_character = character; }

	void onDraw(Canvas2D &) const override;

  private:
	PCharacter m_character;
	int m_current_hp, m_max_hp;
	int m_ac = 0;
};

}
