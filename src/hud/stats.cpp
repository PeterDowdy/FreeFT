// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/stats.h"
#include "game/death_match.h"
#include "game/game_mode.h"
#include "game/pc_controller.h"
#include "game/world.h"
#include "hud/button.h"
#include "hud/grid.h"

#include <algorithm>
#include <cstdio>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

HudStats::HudStats(const FRect &target_rect) : HudLayer(target_rect) {
	setTitle("Statistics:");
	setBackTexture("back/player_list");

	FRect sub_rect(rect().size());
	sub_rect = {{sub_rect.x(), sub_rect.y() + topOffset()}, sub_rect.max()};
	sub_rect = sub_rect.inset(float2(spacing, spacing));
	sub_rect = {sub_rect.min(), {sub_rect.ex(), sub_rect.y() + 360.0f}};

	m_grid = make_shared<HudGrid>(sub_rect);
	m_grid->addColumn("Nick name", 120.0f);
	m_grid->addColumn("Kills", 40.0f);
	m_grid->addColumn("Deaths", 40.0f);

	attach(m_grid);

	const float2 btn_size(17.0f, 17.0f);
	float btn_y = sub_rect.ey() + layer_spacing;

	FRect down_rect(sub_rect.ex() - btn_size.x, btn_y, sub_rect.ex(), btn_y + btn_size.y);
	m_button_down = make_shared<HudClickButton>(down_rect);
	m_button_down->setIcon(HudIcon::down_arrow);
	m_button_down->setAccelerator(InputKey::pagedown);
	m_button_down->setButtonStyle(HudButtonStyle::small);
	attach(m_button_down);

	FRect up_rect = down_rect - float2(btn_size.x + layer_spacing * 2, 0.0f);
	m_button_up = make_shared<HudClickButton>(up_rect);
	m_button_up->setIcon(HudIcon::up_arrow);
	m_button_up->setAccelerator(InputKey::pageup);
	m_button_up->setButtonStyle(HudButtonStyle::small);
	attach(m_button_up);
}

HudStats::~HudStats() {}

bool HudStats::canShow() const { return m_pc_controller && m_pc_controller->world().isClient(); }

void HudStats::scrollBy(int delta) {
	if(!m_grid || m_grid->numRows() <= 0)
		return;
	int visible = max(1, m_grid->numVisibleRows());
	int max_scroll = max(0, m_grid->numRows() - visible);
	int cur = m_grid->scrollPos();
	int target = clamp(cur + delta, 0, max_scroll);
	if(target != cur)
		m_grid->scroll(target - cur);
}

bool HudStats::onInput(const InputEvent &event) {
	if(event.isMouseOverEvent() && event.mouseWheel() != 0 && isMouseOver(event)) {
		scrollBy(-event.mouseWheel() * 3);
	}
	return false;
}

bool HudStats::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::button_clicked) {
		int page = max(1, m_grid->numVisibleRows());
		if(event.source == m_button_up) {
			scrollBy(-page);
			return true;
		}
		if(event.source == m_button_down) {
			scrollBy(+page);
			return true;
		}
	}
	return false;
}

void HudStats::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);
	updateData();

	int visible = max(1, m_grid->numVisibleRows());
	m_button_up->setGreyed(m_grid->scrollPos() <= 0);
	m_button_down->setGreyed(m_grid->scrollPos() + visible >= m_grid->numRows());
}

void HudStats::updateData() {
	vector<CachedStat> current;
	string header_text = "Statistics:";

	if(m_pc_controller) {
		const GameMode *base_mode = m_pc_controller->world().gameMode();
		const GameModeClient *game_mode = dynamic_cast<const GameModeClient *>(base_mode);
		const DeathMatch *dm = dynamic_cast<const DeathMatch *>(base_mode);

		if(dm) {
			if(dm->isMatchOver() && !dm->winnerText().empty()) {
				if(dm->isTeamMode())
					header_text = format("% (RED % - % BLU)", dm->winnerText(), dm->teamScore(0),
										 dm->teamScore(1));
				else
					header_text = dm->winnerText();
			} else {
				int rem = (int)max(0.0, dm->matchTimeRemaining());
				char time_buf[16];
				std::snprintf(time_buf, sizeof(time_buf), "%02d:%02d", rem / 60, rem % 60);
				if(dm->isTeamMode())
					header_text = format("RED % - % BLU  [%]", dm->teamScore(0), dm->teamScore(1),
										 time_buf);
				else
					header_text = format("Scoreboard  [%]", time_buf);
			}
		}

		if(game_mode) {
			const auto &stats = game_mode->stats();
			current.reserve(stats.size());
			bool team_mode = dm && dm->isTeamMode();
			for(const auto &stat : stats) {
				string display_name = stat.nick_name;
				if(team_mode) {
					int team = dm->clientTeam(stat.client_id);
					display_name = (team == 0 ? "[RED] " : "[BLU] ") + stat.nick_name;
				}
				current.push_back({std::move(display_name), stat.kills, stat.deaths});
			}
			std::sort(current.begin(), current.end(), [](const CachedStat &a, const CachedStat &b) {
				if(a.kills != b.kills)
					return a.kills > b.kills;
				if(a.deaths != b.deaths)
					return a.deaths < b.deaths;
				return a.nick_name < b.nick_name;
			});
		}
	}

	if(header_text != m_header_text) {
		m_header_text = header_text;
		setTitle(m_header_text);
	}

	if(current == m_cached_stats)
		return;

	int saved_scroll = m_grid->scrollPos();
	m_cached_stats = std::move(current);
	m_grid->clearRows();

	int counter = 0;
	for(const auto &stat : m_cached_stats) {
		m_grid->addRow(counter);
		m_grid->setCell(counter, 0, stat.nick_name);
		m_grid->setCell(counter, 1, format("%", stat.kills));
		m_grid->setCell(counter, 2, format("%", stat.deaths));
		counter++;
	}

	if(saved_scroll > 0 && m_grid->numRows() > 0) {
		int visible = max(1, m_grid->numVisibleRows());
		int max_scroll = max(0, m_grid->numRows() - visible);
		int restored = clamp(saved_scroll, 0, max_scroll);
		if(restored > 0)
			m_grid->scroll(restored);
	}
}

void HudStats::onDraw(Canvas2D &out) const {
	HudLayer::onDraw(out);

	if(m_grid && m_grid->numRows() > 0 && m_grid->numRows() > m_grid->numVisibleRows()) {
		int total = m_grid->numRows();
		int visible = max(1, m_grid->numVisibleRows());
		int first = m_grid->scrollPos() + 1;
		int last = min(total, m_grid->scrollPos() + visible);
		FRect label_rect(rect().min() + float2(spacing, m_button_up->targetRect().y()),
						 rect().min() + float2(m_button_up->targetRect().x() - layer_spacing,
											   m_button_up->targetRect().ey()));
		m_font->draw(out, label_rect,
					 {(IColor)mulAlpha(ColorId::white, alpha()),
					  (IColor)mulAlpha(ColorId::black, alpha()), HAlign::left, VAlign::center},
					 format("%-% / %", first, last, total));
	}
}

}
