// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail screens (catalogue §4c): perk selection (gui/back/Perks.zar).

#include "io/controller.h"
#include "io/retail_widgets.h"

#include "game/mission_minimap.h"
#include "game/perks.h"
#include "game/single_player_mode.h"
#include "res_manager.h"
#include "sys/gfx_device.h"

#include <filesystem>
#include <map>

using namespace game;

namespace io {

namespace {
	using namespace retail_ui;

	// Retail pip picture for a perk/trait/stat: gui/pip/<camelCaseId>.zar. FreeFT perk ids are
	// snake_case (bonus_hth_attacks), retail files camelCase (bonusHtHAttacks): match them
	// case-insensitively with the underscores removed.
	string pipImageName(const string &id) {
		static std::map<string, string> s_files;
		static bool s_scanned = false;
		auto norm = [](const string &s) {
			string out;
			for(char c : s)
				if(c != '_' && c != ' ' && c != '!' && c != '\'' && c != '.' && c != '-')
					out.push_back((char)std::tolower((unsigned char)c));
			return out;
		};
		if(!s_scanned) {
			s_scanned = true;
			namespace fs = std::filesystem;
			std::error_code ec;
			fs::path dir = fs::path(ResManager::instance().dataPath()) / "gui" / "pip";
			for(auto &entry : fs::directory_iterator(dir, ec)) {
				string fname = entry.path().filename().string();
				if(fname.size() > 4 && fname.ends_with(".zar"))
					s_files[norm(fname.substr(0, fname.size() - 4))] =
						"pip/" + fname.substr(0, fname.size() - 4);
			}
		}
		auto it = s_files.find(norm(id));
		return it == s_files.end() ? string() : it->second;
	}

	// back/Perks.zar 613x227: CRT list well (34,42)-(289,184) under a title plate
	// (32,16)-(285,37); paper (322,22)-(590,198) for the picture and description.
	// Buttons below the window (no retail layout source for them).
	const float2 s_pw_size(613.0f, 227.0f);
	const FRect s_pw_title(32.0f, 16.0f, 285.0f, 37.0f);
	const FRect s_pw_list(40.0f, 46.0f, 284.0f, 182.0f);
	const FRect s_pw_paper(322.0f, 22.0f, 590.0f, 198.0f);
	const float s_pw_row_h = 19.0f;
	const int s_pw_rows = 7;

	FRect perkWindowRect(float2 vp) {
		float2 tl = centered(vp, s_pw_size + float2(0.0f, 34.0f)).min();
		return FRect(tl, tl + s_pw_size);
	}

	// Word wrap where line n may be at most width(n) pixels wide (text flowing around a picture).
	template <class WidthFn>
	vector<string> wrapFlow(const Font &font, const string &src, WidthFn width) {
		vector<string> lines;
		string line;
		size_t p = 0;
		while(p < src.size()) {
			while(p < src.size() && (src[p] == ' ' || src[p] == '\n'))
				p++;
			size_t e = p;
			while(e < src.size() && src[e] != ' ' && src[e] != '\n')
				e++;
			if(e == p)
				break;
			string word = src.substr(p, e - p);
			p = e;
			string cand = line.empty() ? word : line + " " + word;
			if(!line.empty() && float(font.evalExtents(cand).width()) > width((int)lines.size())) {
				lines.push_back(line);
				line = word;
			} else {
				line = std::move(cand);
			}
		}
		if(!line.empty())
			lines.push_back(line);
		return lines;
	}
	FRect perkButtonRect(const FRect &r, int idx) {
		float bw = 125.0f, bh = 24.0f, gap = 24.0f;
		float x = r.center().x - bw - gap * 0.5f + idx * (bw + gap);
		return FRect(x, r.ey() + 6.0f, x + bw, r.ey() + 6.0f + bh);
	}
	FRect perkRowRect(const FRect &r, int row) {
		FRect l = s_pw_list + r.min();
		return FRect(l.x(), l.y() + row * s_pw_row_h, l.ex() - 14.0f, l.y() + (row + 1) * s_pw_row_h);
	}
}

vector<string> Controller::perkWindowEntries() const {
	vector<string> out;
	const auto *sp = singlePlayerMode();
	if(!sp)
		return out;
	// Retail lists only the perks the character qualifies for
	for(const auto &name : SinglePlayerMode::availablePerks())
		if(sp->canChoosePerk(name))
			out.push_back(name);
	return out;
}

void Controller::openPerkWindow(const string &preselect) {
	m_perk_window.open = true;
	m_perk_window.scroll = 0;
	auto entries = perkWindowEntries();
	m_perk_window.selected = isOneOf(preselect, entries) ? preselect :
							 entries.empty()			 ? string() :
														   entries[0];
	for(int n = 0; n < (int)entries.size(); n++)
		if(entries[n] == m_perk_window.selected)
			m_perk_window.scroll = clamp(n - s_pw_rows / 2, 0, max(0, (int)entries.size() - s_pw_rows));
}

bool Controller::handlePerkWindowInput(const InputEvent &event) {
	if(!m_perk_window.open)
		return false;
	auto *sp = singlePlayerMode();
	SoldierRPG *rpg = sp ? sp->activeSoldierRPG() : nullptr;
	if(!rpg || rpg->pending_perk_points <= 0 || m_tag_picker_open) {
		if(!m_tag_picker_open)
			m_perk_window.open = false;
		return false;
	}
	auto entries = perkWindowEntries();
	int max_scroll = max(0, (int)entries.size() - s_pw_rows);
	auto accept = [&]() {
		const string name = m_perk_window.selected;
		if(name.empty())
			return;
		if(name == "Tag!") {
			m_perk_window.open = false;
			m_tag_picker_open = true; // char_pickTag
			return;
		}
		if(sp->choosePerk(name)) {
			m_modal_status = stdFormat("Acquired Perk: %s! (%d perk pt left)", name.c_str(),
									   rpg->pending_perk_points);
			m_perk_window.open = false;
		}
	};
	if(event.keyDown(InputKey::esc)) {
		m_perk_window.open = false;
		return true;
	}
	if(event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter)) {
		accept();
		return true;
	}
	int sel = -1;
	for(int n = 0; n < (int)entries.size(); n++)
		if(entries[n] == m_perk_window.selected)
			sel = n;
	if((event.keyDown(InputKey::up) || event.keyDown(InputKey::down)) && !entries.empty()) {
		sel = clamp(sel + (event.keyDown(InputKey::up) ? -1 : 1), 0, (int)entries.size() - 1);
		m_perk_window.selected = entries[sel];
		if(sel < m_perk_window.scroll)
			m_perk_window.scroll = sel;
		if(sel >= m_perk_window.scroll + s_pw_rows)
			m_perk_window.scroll = sel - s_pw_rows + 1;
		return true;
	}
	if(event.isMouseOverEvent() && event.mouseWheel() != 0) {
		m_perk_window.scroll =
			clamp(m_perk_window.scroll + (event.mouseWheel() > 0 ? -1 : 1), 0, max_scroll);
		return true;
	}
	if(!event.mouseButtonDown(InputButton::left))
		return event.isMouseEvent() || event.isKeyEvent();
	FRect r = perkWindowRect(float2(m_last_viewport_size));
	float2 mp = float2(event.mousePos());
	if(inRect(mp, perkButtonRect(r, 0))) {
		accept();
		return true;
	}
	if(inRect(mp, perkButtonRect(r, 1))) {
		m_perk_window.open = false;
		return true;
	}
	FRect list = s_pw_list + r.min();
	FRect up(list.ex() - 12.0f, list.y(), list.ex(), list.y() + 14.0f);
	FRect down(list.ex() - 12.0f, list.ey() - 14.0f, list.ex(), list.ey());
	if(inRect(mp, up)) {
		m_perk_window.scroll = max(0, m_perk_window.scroll - 1);
		return true;
	}
	if(inRect(mp, down)) {
		m_perk_window.scroll = min(max_scroll, m_perk_window.scroll + 1);
		return true;
	}
	for(int row = 0; row < s_pw_rows; row++) {
		int idx = m_perk_window.scroll + row;
		if(idx < (int)entries.size() && inRect(mp, perkRowRect(r, row))) {
			if(m_perk_window.selected == entries[idx] && getTime() - m_perk_window.last_click < 0.4) {
				accept(); // double click
				return true;
			}
			m_perk_window.selected = entries[idx];
			m_perk_window.last_click = getTime();
			return true;
		}
	}
	return true;
}

void Controller::drawPerkWindow(Canvas2D &canvas) const {
	if(!m_perk_window.open || m_tag_picker_open)
		return;
	const auto *sp = singlePlayerMode();
	const SoldierRPG *rpg = sp ? sp->activeSoldierRPG() : nullptr;
	if(!rpg)
		return;
	float2 vp = float2(m_last_viewport_size);
	canvas.setMaterial({});
	canvas.addFilledRect(FRect(float2(), vp), FColor(0.0f, 0.0f, 0.0f, 0.45f));
	FRect r = perkWindowRect(vp);
	if(!drawGui(canvas, "back/Perks", r)) {
		canvas.addFilledRect(r, FColor(0.2f, 0.17f, 0.1f, 0.97f));
		canvas.addFilledRect(s_pw_list + r.min(), FColor(0.0f, 0.0f, 0.0f, 1.0f));
		canvas.addFilledRect(s_pw_paper + r.min(), FColor(0.85f, 0.78f, 0.58f, 1.0f));
	}
	auto &font = res::getFont("liberation_16");
	const Color yellow(196, 160, 40), green(60, 248, 0), ink(40, 28, 12);
	font.draw(canvas, s_pw_title + r.min(), {yellow, ColorId::black, HAlign::center, VAlign::center},
			  text("char_pickPerk", "PICK A PERK"));

	auto entries = perkWindowEntries();
	float2 mp = float2(m_last_mouse_pos);
	int scroll = clamp(m_perk_window.scroll, 0, max(0, (int)entries.size() - s_pw_rows));
	for(int row = 0; row < s_pw_rows; row++) {
		int idx = scroll + row;
		if(idx >= (int)entries.size())
			break;
		FRect rr = perkRowRect(r, row);
		bool sel = entries[idx] == m_perk_window.selected;
		bool hover = inRect(mp, rr);
		if(sel) {
			canvas.setMaterial({});
			canvas.addFilledRect(rr, FColor(0.1f, 0.35f, 0.0f, 0.6f));
		}
		int rank = (int)std::count(rpg->perks.begin(), rpg->perks.end(), entries[idx]);
		string label = entries[idx];
		if(const PerkDef *def = PerkDatabase::instance().findPerk(entries[idx]); def && def->max_ranks > 1)
			label += stdFormat(" (%d/%d)", rank + 1, def->max_ranks);
		font.draw(canvas, rr + float2(4.0f, 0.0f),
				  {sel || hover ? Color(255, 255, 255) : green, ColorId::black, HAlign::left,
				   VAlign::center},
				  label);
	}
	if(entries.empty())
		font.draw(canvas, s_pw_list + r.min(), {green, ColorId::black, HAlign::center, VAlign::center},
				  "-");
	if((int)entries.size() > s_pw_rows) {
		FRect list = s_pw_list + r.min();
		font.draw(canvas, FRect(list.ex() - 12.0f, list.y(), list.ex(), list.y() + 14.0f),
				  {scroll > 0 ? green : Color(30, 90, 0), ColorId::black, HAlign::center, VAlign::center},
				  "^");
		font.draw(canvas, FRect(list.ex() - 12.0f, list.ey() - 14.0f, list.ex(), list.ey()),
				  {scroll + s_pw_rows < (int)entries.size() ? green : Color(30, 90, 0), ColorId::black,
				   HAlign::center, VAlign::center},
				  "v");
	}

	// Paper: retail pip picture top-left, name beside it, description flowing around it
	FRect paper = s_pw_paper + r.min();
	if(const PerkDef *def = PerkDatabase::instance().findPerk(m_perk_window.selected)) {
		float img_right = paper.x() + 4.0f, img_bottom = paper.y();
		string img = pipImageName(def->id);
		if(!img.empty()) {
			float2 isz = guiSize(img.c_str());
			float scale = min(1.0f, 84.0f / max(1.0f, isz.y));
			FRect ir(paper.x() + 4.0f, paper.y() + 4.0f, paper.x() + 4.0f + isz.x * scale,
					 paper.y() + 4.0f + isz.y * scale);
			drawGui(canvas, img.c_str(), ir);
			img_right = ir.ex() + 6.0f;
			img_bottom = ir.ey();
		}
		float line_h = float(font.lineHeight());
		font.draw(canvas, float2(img_right, paper.y() + 4.0f), {ink, Color(0, 0, 0, 0)}, def->name);
		float top = paper.y() + 6.0f + line_h;
		auto width = [&](int n) {
			return top + n * line_h < img_bottom ? paper.ex() - 4.0f - img_right :
												   paper.width() - 8.0f;
		};
		auto lines = wrapFlow(font, locale::stripMarkup(def->desc), width);
		for(int n = 0; n < (int)lines.size(); n++) {
			float y = top + n * line_h;
			if(y + line_h > paper.ey())
				break;
			float x = y < img_bottom ? img_right : paper.x() + 4.0f;
			font.draw(canvas, float2(x, y), {ink, Color(0, 0, 0, 0)}, lines[n]);
		}
	}

	FRect done = perkButtonRect(r, 0), cancel = perkButtonRect(r, 1);
	drawSmallButton(canvas, done, text("genericGui_done", "DONE"), inRect(mp, done),
					m_perk_window.selected.empty());
	drawSmallButton(canvas, cancel, text("genericGui_cancel", "CANCEL"), inRect(mp, cancel));
}

// The retail .mis stores a pre-rendered map (data/maps/<mission>.pmap.zar, extracted by
// tools/extract_mission_minimaps.py) and <mnob> intel markers drawn with the white
// gui/misc/pmap circles: red = enemy activity, blue = additional information (M01_MiniMap_01),
// untinted = insertion / extraction. Hovering a marker shows its intel text (mission locale).
bool Controller::drawPipboyBriefingMap(Canvas2D &canvas, const FRect &crt,
									   const string &title) const {
	const auto *minimap = findMissionMinimap(m_world->mapName(), ResManager::instance().dataPath());
	if(!minimap)
		return false;
	string tex_name = "maps/" + minimap->mission + ".pmap.zar";
	std::error_code ec;
	if(!std::filesystem::is_regular_file(
		   std::filesystem::path(ResManager::instance().dataPath()) / tex_name, ec))
		return false;
	auto map_tex = ResManager::instance().getTexture(tex_name, false);
	if(!map_tex)
		return false;

	auto &font = res::getFont("liberation_16");
	float2 mp(m_last_mouse_pos);
	canvas.setScissorRect(IRect((int)crt.x(), (int)crt.y(), (int)crt.ex(), (int)crt.ey()));
	canvas.setMaterial({});
	canvas.addFilledRect(crt, FColor(0.01f, 0.05f, 0.02f, 0.96f));
	font.draw(canvas, float2(crt.x() + 10.0f, crt.y() + 6.0f), {Color(50, 245, 65), ColorId::black},
			  "TACTICAL MAP - " + title);

	const float text_h = 92.0f;
	FRect area(crt.x() + 12.0f, crt.y() + 28.0f, crt.ex() - 12.0f, crt.ey() - 12.0f - text_h);
	float2 img_size(minimap->image_size);
	float scale = min(area.width() / img_size.x, area.height() / img_size.y);
	float2 map_size = img_size * scale;
	float2 map_tl(area.center().x - map_size.x * 0.5f, area.y());
	FRect map_rect(map_tl, map_tl + map_size);
	canvas.setMaterial({*map_tex, ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(map_rect);
	canvas.setMaterial({});
	canvas.addRect(map_rect, FColor(0.18f, 0.65f, 0.24f, 0.85f));

	if(auto north = res::getGuiTexture("misc/pmap/north")) {
		float2 nsz(north->size2D());
		float2 ntl(map_rect.ex() - nsz.x - 6.0f, map_rect.y() + 6.0f);
		canvas.setMaterial({north, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(ntl, ntl + nsz));
		canvas.setMaterial({});
	}

	// Hovered marker: the smallest circle under the mouse
	static const char *s_sizes[3] = {"small", "medium", "large"};
	static const float s_radius[3] = {10.0f, 20.0f, 30.0f};
	const MinimapMarker *hovered = nullptr;
	for(auto &marker : minimap->markers) {
		float2 c = map_tl + float2(marker.pos) * scale;
		float r = max(s_radius[marker.size] * scale, 6.0f);
		if(distance(mp, c) <= r && (!hovered || marker.size < hovered->size))
			hovered = &marker;
	}

	for(auto &marker : minimap->markers) {
		bool is_hovered = &marker == hovered;
		IColor tint = marker.kind == MinimapMarker::enemy ? IColor(255, 50, 40) :
					  marker.kind == MinimapMarker::info  ? IColor(70, 130, 255) :
															IColor(ColorId::white);
		float2 c = map_tl + float2(marker.pos) * scale;
		string tex = format("misc/pmap/%%", s_sizes[marker.size], is_hovered ? "S" : "");
		if(auto circle = res::getGuiTexture(tex)) {
			float2 sz = float2(circle->size2D()) * scale;
			canvas.setMaterial({circle, tint, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(c - sz * 0.5f, c + sz * 0.5f));
			canvas.setMaterial({});
		}
		if(int num = marker.number()) {
			float r = s_radius[marker.size] * scale * 0.72f;
			font.draw(canvas, c + float2(r, -r - 8.0f), {tint, ColorId::black}, toString(num));
		}
	}

	// Intel text of the hovered marker (mission locale, e.g. MIS_01_Speech.txt M01_MiniMap_03)
	FRect text_rect(crt.x() + 14.0f, map_rect.ey() + 8.0f, crt.ex() - 14.0f, crt.ey() - 8.0f);
	if(hovered) {
		string intel = lookupLocale(hovered->key, "");
		for(auto &ch : intel)
			if(ch == '\n' || ch == '\r')
				ch = ' ';
		if(int num = hovered->number())
			intel = toString(num) + ". " + intel;
		string wrapped = wrap(font, intel, text_rect.width());
		float y = text_rect.y();
		for(size_t start = 0; start <= wrapped.size() && y < text_rect.ey(); y += 18.0f) {
			size_t end = wrapped.find('\n', start);
			string line = wrapped.substr(start, end == string::npos ? string::npos : end - start);
			font.draw(canvas, float2(text_rect.x(), y), {Color(60, 248, 0), ColorId::black}, line);
			if(end == string::npos)
				break;
			start = end + 1;
		}
	} else {
		font.draw(canvas, text_rect.min(), {Color(40, 170, 50), ColorId::black},
				  "Point at a marker for intelligence reports.");
	}
	canvas.setScissorRect(none);
	return true;
}

}
