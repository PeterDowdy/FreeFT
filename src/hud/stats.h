// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "hud/layer.h"

namespace hud {

class HudStats : public HudLayer {
  public:
	HudStats(const FRect &target_rect);
	~HudStats();

	bool canShow() const override;

  protected:
	void onUpdate(double time_diff) override;
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onDraw(Canvas2D &) const override;
	void updateData();
	void scrollBy(int delta);

	struct CachedStat {
		string nick_name;
		int kills = 0;
		int deaths = 0;

		bool operator==(const CachedStat &rhs) const {
			return nick_name == rhs.nick_name && kills == rhs.kills && deaths == rhs.deaths;
		}
	};

	PHudGrid m_grid;
	PHudButton m_button_up;
	PHudButton m_button_down;
	vector<CachedStat> m_cached_stats;
	string m_header_text;
	string m_stats;
};

}
