// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/stats.h"
#include "game/death_match.h"
#include "game/game_mode.h"
#include "game/pc_controller.h"
#include "game/world.h"
#include "hud/button.h"
#include "hud/grid.h"
#include "res_manager.h"

#include <algorithm>
#include <cstdio>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

namespace {

	class CrtScoreGrid : public HudGrid {
	  public:
		CrtScoreGrid(const FRect &rect) : HudGrid(rect) {
			HudStyle st = defaultStyle();
			st.font_name = "liberation_16";
			setStyle(st);
		}

	  protected:
		void onDraw(Canvas2D &out) const override {
			FRect r = this->rect();
			float a = alpha();
			const Font &font = m_font ? *m_font : res::getFont("liberation_16");
			float header_h = float(font.lineHeight()) + 4.0f;

			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r, FColor(0.02f, 0.06f, 0.03f, 0.92f * a));
			out.addRect(r, FColor(0.24f, 0.72f, 0.30f, 0.90f * a));

			// Header bar background & divider
			FRect hdr_bar(r.x() + 1.0f, r.y() + 1.0f, r.ex() - 1.0f, min(r.ey() - 1.0f, r.y() + header_h));
			out.addFilledRect(hdr_bar, FColor(0.04f, 0.14f, 0.06f, 0.94f * a));
			out.addFilledRect(FRect(r.x() + 1.0f, hdr_bar.ey(), r.ex() - 1.0f, hdr_bar.ey() + 1.0f),
							  FColor(0.24f, 0.72f, 0.30f, 0.85f * a));

			// Alternating row shading & hover/selection highlight
			int row_counter = 0;
			for(const auto &row_it : m_rows) {
				int view_index = row_counter++ - m_scroll_pos;
				if(view_index < 0 || view_index >= m_max_visible_rows)
					continue;
				const Row &row = row_it.second;
				if(row.rect.empty())
					continue;
				FRect rr(r.x() + 1.0f, row.rect.y(), r.ex() - 1.0f, row.rect.ey());
				if(row.highlighted_time > 0.01f) {
					out.addFilledRect(rr, FColor(0.08f, 0.26f, 0.10f, (0.45f + 0.35f * row.highlighted_time) * a));
				} else if(view_index & 1) {
					out.addFilledRect(rr, FColor(0.03f, 0.10f, 0.04f, 0.60f * a));
				}
			}

			// Subtle vertical column dividers
			for(int col = 1; col < (int)m_columns.size(); col++) {
				float vx = m_columns[col].rect.x() - 2.0f;
				out.addFilledRect(FRect(vx, r.y() + 1.0f, vx + 1.0f, r.ey() - 1.0f),
								  FColor(0.14f, 0.42f, 0.18f, 0.45f * a));
			}
			out.setMaterial({});

			Color hdr_col(160, 255, 165, (u8)(255 * a));
			Color text_col(125, 240, 135, (u8)(255 * a));
			Color hi_col(195, 255, 200, (u8)(255 * a));
			Color shadow_col(0, 0, 0, (u8)(255 * a));

			for(int col = 0; col < (int)m_columns.size(); col++) {
				const Column &column = m_columns[col];
				FRect col_rect = column.rect;
				HAlign align = (col == 0) ? HAlign::left : HAlign::center;
				FRect hdr_rect(col_rect.x() + (col == 0 ? 4.0f : 0.0f), r.y() + 1.0f, col_rect.ex(),
							   hdr_bar.ey());
				res::drawText(font, out, hdr_rect, {hdr_col, shadow_col, align, VAlign::center}, column.title);

				int counter = 0;
				for(const auto &row_it : m_rows) {
					int view_index = counter++ - m_scroll_pos;
					if(view_index < 0 || view_index >= m_max_visible_rows)
						continue;
					const Row &row = row_it.second;
					const string &cell_value =
						col >= (int)row.cells.size() ? string() : row.cells[col];

					Color col_fg = (Color)lerp((FColor)text_col, (FColor)hi_col, row.highlighted_time);
					if(col == 1) {
						if(cell_value == "RED")
							col_fg = Color(255, 120, 105, (u8)(255 * a));
						else if(cell_value == "BLU")
							col_fg = Color(115, 200, 255, (u8)(255 * a));
					}

					FRect cell_rect(col_rect.x() + (col == 0 ? 4.0f : 0.0f), row.rect.y(),
									col_rect.ex(), row.rect.ey());
					res::drawText(font, out, cell_rect, {col_fg, shadow_col, align, VAlign::center},
							  cell_value);
				}
			}
		}
	};

}

HudStats::HudStats(const FRect &target_rect) : HudLayer(target_rect) {
	setTitle("");
	setBackTexture(nullptr);

	const float2 btn_size(17.0f, 17.0f);
	FRect sub_rect(rect().size());
	float header_h = 28.0f;
	float grid_bottom = max(header_h + 72.0f, rect().height() - btn_size.y - layer_spacing * 2 - 4.0f);
	sub_rect = FRect(float2(10.0f, header_h), float2(rect().width() - 10.0f, grid_bottom));

	m_grid = make_shared<CrtScoreGrid>(sub_rect);
	m_grid->addColumn("NICK NAME", 80.0f);
	m_grid->addColumn("TEAM", 38.0f);
	m_grid->addColumn("KILLS", 36.0f);
	m_grid->addColumn("DEATHS", 44.0f);
	m_grid->addColumn("SCORE", 44.0f);
	m_grid->addColumn("STATUS", 96.0f); // retail player_list connectList_status

	attach(m_grid);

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
	struct RowEntry {
		string nick_name;
		string team;
		int kills = 0;
		int deaths = 0;
		int score = 0;
		string ping;
	};

	vector<RowEntry> rows;
	vector<CachedStat> current;
	string header_text = "SCOREBOARD";

	if(m_pc_controller) {
		const GameMode *base_mode = m_pc_controller->world().gameMode();
		const GameModeClient *game_mode = dynamic_cast<const GameModeClient *>(base_mode);
		const DeathMatch *dm = dynamic_cast<const DeathMatch *>(base_mode);

		// Scores of every team (net.numTeams up to 8)
		// Retail per-map team names (<mph> header)
		const string map_name = m_pc_controller->world().mapName();
		auto teamScores = [dm, &map_name]() {
			string out;
			for(int t = 0; t < dm->teamCount(); t++)
				out += (t ? string("  ") : string()) +
					   format("% %", game::mpTeamName(map_name, t), dm->teamScore(t));
			return out;
		};
		if(dm) {
			if(dm->isMatchOver() && !dm->winnerText().empty()) {
				if(dm->isTeamMode())
					header_text = format("% (%)", dm->winnerText(), teamScores());
				else
					header_text = dm->winnerText();
			} else {
				int rem = (int)max(0.0, dm->matchTimeRemaining());
				char time_buf[16];
				std::snprintf(time_buf, sizeof(time_buf), "%02d:%02d", rem / 60, rem % 60);
				if(dm->isTeamMode())
					header_text = format("%  [%]", teamScores(), time_buf);
				else
					header_text = format("SCOREBOARD  [%]", time_buf);
			}
		}

		if(game_mode) {
			const auto &stats = game_mode->stats();
			rows.reserve(stats.size());
			bool team_mode = dm && dm->isTeamMode();
			for(const auto &stat : stats) {
				string team_str = "FFA";
				if(team_mode)
				{
					int team = dm->clientTeam(stat.client_id);
					team_str = game::mpTeamName(map_name, team);
				}
				int score = stat.kills * 100;
				rows.push_back({stat.nick_name, std::move(team_str), stat.kills, stat.deaths, score,
								stat.status});
			}
			std::sort(rows.begin(), rows.end(), [](const RowEntry &a, const RowEntry &b) {
				if(a.score != b.score)
					return a.score > b.score;
				if(a.kills != b.kills)
					return a.kills > b.kills;
				if(a.deaths != b.deaths)
					return a.deaths < b.deaths;
				return a.nick_name < b.nick_name;
			});
		}
	}

	if(header_text != m_header_text)
		m_header_text = header_text;

	string fingerprint;
	current.reserve(rows.size());
	for(const auto &row : rows) {
		current.push_back({row.nick_name, row.kills, row.deaths});
		fingerprint +=
			format("%|%|%|%|%|%;", row.nick_name, row.team, row.kills, row.deaths, row.score, row.ping);
	}

	if(current == m_cached_stats && fingerprint == m_stats)
		return;

	int saved_scroll = m_grid->scrollPos();
	m_cached_stats = std::move(current);
	m_stats = std::move(fingerprint);
	m_grid->clearRows();

	int counter = 0;
	for(const auto &row : rows) {
		m_grid->addRow(counter);
		m_grid->setCell(counter, 0, row.nick_name);
		m_grid->setCell(counter, 1, row.team);
		m_grid->setCell(counter, 2, format("%", row.kills));
		m_grid->setCell(counter, 3, format("%", row.deaths));
		m_grid->setCell(counter, 4, format("%", row.score));
		m_grid->setCell(counter, 5, row.ping);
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
	FRect r = rect();
	float a = alpha();

	out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	out.addFilledRect(r, FColor(0.02f, 0.06f, 0.03f, 0.92f * a));
	out.addRect(r, FColor(0.26f, 0.78f, 0.32f, 0.92f * a));
	out.addRect(r.inset(float2(2.0f, 2.0f)), FColor(0.14f, 0.44f, 0.18f, 0.70f * a));
	out.setMaterial({});

	const Font &title_font = res::getFont("liberation_16");
	FRect title_rect(r.x() + 10.0f, r.y() + 5.0f, r.ex() - 10.0f, r.y() + 25.0f);
	res::drawText(title_font, out, title_rect,
					{Color(150, 255, 155, (u8)(255 * a)), Color(0, 0, 0, (u8)(255 * a)),
					 HAlign::left, VAlign::center},
					m_header_text.empty() ? "SCOREBOARD" : m_header_text);

	if(m_grid && m_grid->numRows() > 0 && m_grid->numRows() > m_grid->numVisibleRows()) {
		int total = m_grid->numRows();
		int visible = max(1, m_grid->numVisibleRows());
		int first = m_grid->scrollPos() + 1;
		int last = min(total, m_grid->scrollPos() + visible);
		FRect label_rect(rect().min() + float2(10.0f, m_button_up->targetRect().y()),
						 rect().min() + float2(m_button_up->targetRect().x() - layer_spacing,
											   m_button_up->targetRect().ey()));
		res::drawText(title_font, out, label_rect,
						{Color(125, 240, 135, (u8)(255 * a)), Color(0, 0, 0, (u8)(255 * a)),
						 HAlign::left, VAlign::center},
						format("%-% / %", first, last, total));
	}
}

}
