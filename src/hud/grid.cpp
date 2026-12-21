// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/grid.h"

#include "gfx/drawing.h"
#include "res_manager.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

HudGrid::HudGrid(const FRect &rect) : HudWidget(rect) { m_anim_speed = 5.0f; }

void HudGrid::addColumn(const char *title, float min_size) {
	m_columns.emplace_back(Column{title, min_size, {}});
	needsLayout();
}

void HudGrid::addRow(int id) {
	DASSERT(id >= 0);
	m_rows[id] = Row();
	needsLayout();
}

void HudGrid::clearRows() {
	m_rows.clear();
	m_selected_row = -1;
	m_scroll_pos = 0;
	needsLayout();
}

void HudGrid::removeRow(int id) {
	DASSERT(id >= 0);
	m_rows.erase(id);
	if(id == m_selected_row)
		m_selected_row = -1;
	needsLayout();
}

void HudGrid::selectRow(int idx) {
	auto it = m_rows.find(idx);
	DASSERT(it != m_rows.end());
	it->second.selection_time = it->second.highlighted_time = 1.0f;
	m_selected_row = idx;
}

void HudGrid::setCell(int row_id, int col_id, const string &value) {
	auto it = m_rows.find(row_id);
	DASSERT(it != m_rows.end());
	DASSERT(col_id >= 0 && col_id < (int)m_columns.size());

	if(it->second.cells.size() < m_columns.size())
		it->second.cells.resize(m_columns.size());
	it->second.cells[col_id] = value;
	needsLayout();
}

void HudGrid::setRowExtra(int row_id, const string &sub_line, bool locked) {
	auto it = m_rows.find(row_id);
	DASSERT(it != m_rows.end());
	it->second.sub_line = sub_line;
	it->second.locked = locked;
}

int HudGrid::numVisibleRows() const { return m_max_visible_rows; }

int HudGrid::numRows() const { return (int)m_rows.size(); }

int HudGrid::scrollPos() const { return m_scroll_pos; }

void HudGrid::scroll(int offset) {
	m_scroll_pos += offset;
	m_scroll_pos = clamp(m_scroll_pos, 0, (int)m_rows.size() - 1);
	needsLayout();
}

bool HudGrid::onInput(const InputEvent &event) {
	bool mouse_key_down = event.mouseButtonDown(InputButton::left);

	if((mouse_key_down || event.isMouseOverEvent()) && isMouseOver(event)) {
		if(mouse_key_down)
			m_selected_row = -1;
		else
			m_highlighted_row = -1;

		for(const auto &row : m_rows)
			if(row.second.rect.contains((float2)event.mousePos())) {
				if(mouse_key_down) {
					m_selected_row = row.first;
					handleEvent(this, HudEvent::row_clicked, m_selected_row);
				} else {
					m_highlighted_row = row.first;
				}
			}

		return mouse_key_down;
	}

	return false;
}

// Cell text in the small retail CRT font (fnt_monitor) so the columns fit; the headers keep the
// style font
static const Font &cellFont(const Font *style_font) {
	return res::retailFonts() ? res::getFont("liberation_16") : *style_font;
}

void HudGrid::onDraw(Canvas2D &out) const {
	if(m_retail) {
		// r4_mp1 / r6_mpB1: (60,248,0) header text at the top, a 1-px rule 9 px below. Each
		// server is a 22-px row (r6_mpB_sel, 800x600 frame): the name at +23 / +2, the game
		// type indented at +33 / +10, the players at the Players column on the second line,
		// a green padlock (gui/misc/lock, 13x14) at +3 / +1 for a passworded server and a
		// dark green (15,62,0) rule at the row's foot. The selected row gets a #092500 band
		// (x -7 .. +348, 21 px) and #FCFC7C text.
		const Color green(60, 248, 0), sel_text(252, 252, 124);
		auto &font = res::getFont("liberation_16");
		FRect r = rect();
		for(const auto &column : m_columns)
			res::drawText(font, out, float2(column.rect.x() + 2.0f, r.y() + 1.0f), {green, ColorId::black},
					  column.title);
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(FRect(r.x(), r.y() + 10.0f, r.ex(), r.y() + 11.0f), FColor(green));
		out.setMaterial({});
		auto lock = res::getGuiTexture("misc/lock");
		for(auto &row_it : m_rows) {
			const Row &row = row_it.second;
			if(row.rect.empty())
				continue;
			bool selected = row_it.first == m_selected_row;
			FRect rr = row.rect;
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			if(selected)
				out.addFilledRect(FRect(rr.x(), rr.y(), rr.ex(), rr.ey() - 1.0f),
								  FColor(Color(9, 37, 0)));
			out.addFilledRect(FRect(rr.x(), rr.ey() - 1.0f, rr.ex(), rr.ey()),
							  FColor(Color(15, 62, 0)));
			out.setMaterial({});
			if(row.locked && lock) {
				out.setMaterial({lock, ColorId::white, SimpleBlendingMode::normal});
				float2 lp(r.x() + 3.0f, rr.y() + 1.0f);
				out.addFilledRect(FRect(lp, lp + float2(lock->size2D())));
				out.setMaterial({});
			}
			Color col = selected ? sel_text : green;
			for(int c = 0; c < (int)m_columns.size() && c < (int)row.cells.size(); c++) {
				float2 pos = c == 0 ? float2(r.x() + 23.0f, rr.y() + 2.0f) :
									  float2(m_columns[c].rect.x() + 2.0f, rr.y() + 10.0f);
				res::drawText(font, out, pos, {col, ColorId::black}, row.cells[c]);
			}
			if(!row.sub_line.empty())
				res::drawText(font, out, float2(r.x() + 33.0f, rr.y() + 10.0f), {col, ColorId::black},
						  row.sub_line);
		}
		return;
	}
	for(int col = 0; col < (int)m_columns.size(); col++) {
		const Column &column = m_columns[col];
		FRect rect = column.rect;

		// Translucent CRT-green column wash. The parent leaves blending disabled, which drew
		// the old 50% white/green wash as solid bright green over the Multi.zar CRT.
		FColor fcolor = col & 1 ? FColor(0.0f, 0.22f, 0.04f, 0.35f) : FColor(0.0f, 0.15f, 0.03f, 0.35f);
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(rect, fcolor);
		out.setMaterial({});
		res::drawText(*m_font, out, rect, {Color(140, 235, 145), ColorId::black, HAlign::center, VAlign::top},
					 column.title);

		int counter = 0;
		for(auto &row_it : m_rows) {
			int view_index = counter++ - m_scroll_pos;
			if(view_index < 0 || view_index >= m_max_visible_rows)
				continue;

			const Row &row = row_it.second;
			const string &cell_value = col > (int)row.cells.size() ? string() : row.cells[col];
			auto fcolor =
				lerp((FColor)Color(200, 200, 200), FColor(ColorId::white), row.highlighted_time);
			res::drawText(cellFont(m_font), out, FRect(rect.x(), row.rect.y(), rect.ex(), row.rect.ey()),
								  {Color(fcolor), ColorId::black, HAlign::center, VAlign::center},
								  cell_value);
		}
	}

	for(auto &row_it : m_rows) {
		const Row &row = row_it.second;
		bool is_selected = row_it.first == m_selected_row;

		float2 offset = float2(50.0f, 50.0f) * (is_selected ? 1.0f - row.selection_time : 0.0f);
		auto fcolor = mulAlpha((FColor)Color(200, 255, 200, 255), pow(row.selection_time, 2.0f));
		drawBorder(out, row.rect, (Color)fcolor, offset, 500.0f);
	}
}

void HudGrid::onLayout() {
	FRect rect = this->rect();
	int spacing = layer_spacing;

	float size_left = rect.width(), min_sum = 0.0f;
	for(const auto &column : m_columns) {
		size_left -= column.min_size + spacing;
		min_sum += column.min_size;
	}

	float frac = 0.0f, pos = 0.0f;
	for(int col = 0; col < (int)m_columns.size(); col++) {
		float col_size =
			m_columns[col].min_size + size_left * (m_columns[col].min_size / min_sum) + frac;
		int isize = (int)col_size;
		frac = col_size - isize;
		auto ex = col == (int)m_columns.size() - 1 ? rect.ex() : rect.x() + pos + isize;
		m_columns[col].rect = FRect(rect.x() + pos, rect.y(), ex, rect.ey());
		pos += isize + spacing;
	}

	float header_size = m_font->lineHeight();
	float row_size = cellFont(m_font).lineHeight() + (res::retailFonts() ? 4 : 0);
	if(m_retail) {
		header_size = 14.0f - spacing;
		row_size = 22.0f;
		spacing = 0;
	}
	m_max_visible_rows = (int)((rect.height() - header_size) / (row_size + spacing));

	while(m_scroll_pos >= (int)m_rows.size())
		m_scroll_pos -= m_max_visible_rows;
	m_scroll_pos = max(0, m_scroll_pos);

	pos = rect.y() + header_size + spacing;
	int counter = 0;
	for(auto &row : m_rows) {
		int view_index = counter++ - m_scroll_pos;
		if(view_index < 0 || view_index >= m_max_visible_rows) {
			row.second.rect = {};
			continue;
		}

		row.second.rect = m_retail ? FRect(rect.x() - 7.0f, pos, rect.x() + 349.0f, pos + row_size) :
									 FRect(rect.x(), pos, rect.ex(), pos + row_size);
		pos += row_size + spacing;
	}
}

void HudGrid::onUpdate(double time_diff) {
	HudWidget::onUpdate(time_diff);
	for(auto &row_it : m_rows) {
		Row &row = row_it.second;
		animateValue(row.selection_time, time_diff * m_anim_speed, m_selected_row == row_it.first);
		animateValue(row.highlighted_time, time_diff * m_anim_speed,
					 m_highlighted_row == row_it.first);
		row.highlighted_time = max(row.highlighted_time, row.selection_time);
	}
}

}
