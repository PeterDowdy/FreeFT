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
	if(m_perk_window.mode != PerkWindowState::perk) {
		const SoldierRPG *rpg = sp->activeSoldierRPG();
		if(!rpg)
			return out;
		if(m_perk_window.mode == PerkWindowState::lose_trait)
			return rpg->traits; // LOSE A TRAIT: the character's current traits
		// PICK NEW TRAIT: every trait the race may take that the character does not have
		// (same rule as SinglePlayerMode::mutateTrait / the character creator's trait list)
		const auto &db = PerkDatabase::instance();
		for(const auto &name : SinglePlayerMode::availableTraits()) {
			const TraitDef *td = db.findTrait(name);
			if(td && db.isRaceAllowed(td->races, rpg->race) && !isOneOf(name, rpg->traits))
				out.push_back(name);
		}
		return out;
	}
	// Retail lists only the perks the character qualifies for
	for(const auto &name : SinglePlayerMode::availablePerks())
		if(sp->canChoosePerk(name))
			out.push_back(name);
	return out;
}

bool Controller::mutatePending() const {
	const auto *sp = singlePlayerMode();
	const SoldierRPG *rpg = sp ? sp->activeSoldierRPG() : nullptr;
	return rpg && !rpg->mutate_used && isOneOf(string("Mutate!"), rpg->perks);
}

// Mutate! (perk.txt "One of your Traits has mutated into something else"): LOSE A TRAIT,
// then PICK NEW TRAIT, then SinglePlayerMode::mutateTrait does the swap.
void Controller::openMutateWindow() {
	m_perk_window.open = true;
	m_perk_window.mode = PerkWindowState::lose_trait;
	m_perk_window.lose.clear();
	m_perk_window.scroll = 0;
	auto entries = perkWindowEntries();
	m_perk_window.selected = entries.empty() ? string() : entries[0];
}

void Controller::openPerkWindow(const string &preselect) {
	m_perk_window.open = true;
	m_perk_window.mode = PerkWindowState::perk;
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
	bool trait_mode = m_perk_window.mode != PerkWindowState::perk;
	if(!rpg || (trait_mode ? !mutatePending() : rpg->pending_perk_points <= 0) ||
	   m_tag_picker_open) {
		if(!m_tag_picker_open)
			m_perk_window.open = false;
		return false;
	}
	auto entries = perkWindowEntries();
	int max_scroll = max(0, (int)entries.size() - s_pw_rows);
	auto selectFirst = [&]() {
		auto list = perkWindowEntries();
		m_perk_window.scroll = 0;
		m_perk_window.selected = list.empty() ? string() : list[0];
	};
	// CANCEL: the trait choice steps back to LOSE A TRAIT; there it closes the window and the
	// swap stays pending (it reopens with the character sheet, see mutatePending()).
	auto cancel = [&]() {
		if(m_perk_window.mode == PerkWindowState::pick_trait) {
			m_perk_window.mode = PerkWindowState::lose_trait;
			m_perk_window.selected = m_perk_window.lose;
			m_perk_window.scroll = 0;
		} else {
			m_perk_window.open = false;
		}
	};
	auto accept = [&]() {
		const string name = m_perk_window.selected;
		if(name.empty())
			return;
		if(m_perk_window.mode == PerkWindowState::lose_trait) {
			m_perk_window.lose = name;
			m_perk_window.mode = PerkWindowState::pick_trait;
			selectFirst();
			return;
		}
		if(m_perk_window.mode == PerkWindowState::pick_trait) {
			if(sp->mutateTrait(m_perk_window.lose, name)) {
				m_modal_status = stdFormat("Mutate!: %s -> %s", m_perk_window.lose.c_str(),
										   name.c_str());
				m_perk_window.open = false;
				m_perk_window.mode = PerkWindowState::perk;
			}
			return;
		}
		if(name == "Tag!") {
			m_perk_window.open = false;
			m_tag_picker_open = true; // char_pickTag
			return;
		}
		if(sp->choosePerk(name)) {
			m_modal_status = stdFormat("Acquired Perk: %s! (%d perk pt left)", name.c_str(),
									   rpg->pending_perk_points);
			m_perk_window.open = false;
			if(name == "Mutate!" && mutatePending())
				openMutateWindow();
		}
	};
	if(event.keyDown(InputKey::esc)) {
		cancel();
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
		cancel();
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
	const auto mode = m_perk_window.mode;
	float2 vp = float2(m_last_viewport_size);
	canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(FRect(float2(), vp), FColor(0.0f, 0.0f, 0.0f, 0.45f));
	canvas.setMaterial({});
	FRect r = perkWindowRect(vp);
	if(!drawGui(canvas, "back/Perks", r)) {
		canvas.addFilledRect(r, FColor(0.2f, 0.17f, 0.1f, 0.97f));
		canvas.addFilledRect(s_pw_list + r.min(), FColor(0.0f, 0.0f, 0.0f, 1.0f));
		canvas.addFilledRect(s_pw_paper + r.min(), FColor(0.85f, 0.78f, 0.58f, 1.0f));
	}
	auto &font = res::getFont("liberation_16");
	const Color yellow(196, 160, 40), green(60, 248, 0), ink(40, 28, 12);
	res::drawText(font, canvas, s_pw_title + r.min(), {yellow, ColorId::black, HAlign::center, VAlign::center},
			  mode == PerkWindowState::lose_trait ? text("char_loseTrait", "LOSE A TRAIT") :
			  mode == PerkWindowState::pick_trait ? text("char_pickTrait", "PICK NEW TRAIT") :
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
		if(const PerkDef *def = PerkDatabase::instance().findPerk(entries[idx]);
		   def && def->max_ranks > 1 && mode == PerkWindowState::perk)
			label += stdFormat(" (%d/%d)", rank + 1, def->max_ranks);
		res::drawText(font, canvas, rr + float2(4.0f, 0.0f),
				  {sel || hover ? Color(255, 255, 255) : green, ColorId::black, HAlign::left,
				   VAlign::center},
				  label);
	}
	if(entries.empty())
		res::drawText(font, canvas, s_pw_list + r.min(), {green, ColorId::black, HAlign::center, VAlign::center},
				  "-");
	if((int)entries.size() > s_pw_rows) {
		FRect list = s_pw_list + r.min();
		res::drawText(font, canvas, FRect(list.ex() - 12.0f, list.y(), list.ex(), list.y() + 14.0f),
				  {scroll > 0 ? green : Color(30, 90, 0), ColorId::black, HAlign::center, VAlign::center},
				  "^");
		res::drawText(font, canvas, FRect(list.ex() - 12.0f, list.ey() - 14.0f, list.ex(), list.ey()),
				  {scroll + s_pw_rows < (int)entries.size() ? green : Color(30, 90, 0), ColorId::black,
				   HAlign::center, VAlign::center},
				  "v");
	}

	// Paper: retail pip picture top-left, name beside it, description flowing around it
	FRect paper = s_pw_paper + r.min();
	struct PaperEntry {
		string id, name, desc;
	};
	Maybe<PaperEntry> paper_entry;
	if(mode == PerkWindowState::perk) {
		if(const PerkDef *pd = PerkDatabase::instance().findPerk(m_perk_window.selected))
			paper_entry = PaperEntry{pd->id, pd->name, pd->desc};
	} else if(const TraitDef *td = PerkDatabase::instance().findTrait(m_perk_window.selected)) {
		paper_entry = PaperEntry{td->id, td->name, td->desc};
	}
	if(const PaperEntry *def = paper_entry ? &*paper_entry : nullptr) {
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
		res::drawText(font, canvas, float2(img_right, paper.y() + 4.0f), {ink, Color(0, 0, 0, 0)}, def->name);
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
			res::drawText(font, canvas, float2(x, y), {ink, Color(0, 0, 0, 0)}, lines[n]);
		}
	}

	FRect done = perkButtonRect(r, 0), cancel = perkButtonRect(r, 1);
	drawSmallButton(canvas, done, text("genericGui_done", "DONE"), inRect(mp, done),
					m_perk_window.selected.empty());
	drawSmallButton(canvas, cancel, text("genericGui_cancel", "CANCEL"), inRect(mp, cancel));
}

// The retail .mis stores a pre-rendered map (data/maps/<mission>.pmap.zar, extracted by
// tools/extract_mission_minimaps.py) and <mnob> intel markers drawn with the white
// gui/misc/pmap circles. Retail look (campaign_duel/retail/11b_pipboy_map.png, mission01):
// every marker is shown; red enemy circles carry their briefing step number (1..7), blue
// information circles and the green insertion / extraction circle are unnumbered, and the
// selected marker is drawn white with its intel text (mission locale) under the map.
namespace {
	struct PmapLayout {
		FRect map_rect, text_rect;
		float scale = 1.0f;
	};
	const float s_pmap_radius[3] = {10.0f, 20.0f, 30.0f};

	const MissionMinimap *briefingMinimap(Str map_name) {
		const auto *minimap = findMissionMinimap(map_name, ResManager::instance().dataPath());
		if(!minimap)
			return nullptr;
		std::error_code ec;
		if(!std::filesystem::is_regular_file(std::filesystem::path(ResManager::instance().dataPath()) /
												 ("maps/" + minimap->mission + ".pmap.zar"),
											 ec))
			return nullptr;
		return minimap;
	}

	PmapLayout pmapLayout(const MissionMinimap &minimap, const FRect &crt) {
		const float text_h = 92.0f;
		FRect area(crt.x() + 12.0f, crt.y() + 28.0f, crt.ex() - 12.0f, crt.ey() - 12.0f - text_h);
		float2 img_size(minimap.image_size);
		PmapLayout out;
		out.scale = min(area.width() / img_size.x, area.height() / img_size.y);
		float2 map_size = img_size * out.scale;
		float2 map_tl(area.center().x - map_size.x * 0.5f, area.y());
		out.map_rect = FRect(map_tl, map_tl + map_size);
		out.text_rect = FRect(crt.x() + 14.0f, out.map_rect.ey() + 8.0f, crt.ex() - 14.0f, crt.ey() - 8.0f);
		return out;
	}

	// The smallest marker circle under `pos`
	const MinimapMarker *pmapMarkerAt(const MissionMinimap &minimap, const PmapLayout &layout,
									  float2 pos) {
		const MinimapMarker *hit = nullptr;
		for(auto &marker : minimap.markers) {
			float2 c = layout.map_rect.min() + float2(marker.pos) * layout.scale;
			float r = max(s_pmap_radius[marker.size] * layout.scale, 6.0f);
			if(distance(pos, c) <= r && (!hit || marker.size < hit->size))
				hit = &marker;
		}
		return hit;
	}

	// Default selection: the enemy marker numbered 1 (selected in the retail screenshot)
	const MinimapMarker *pmapDefaultMarker(const MissionMinimap &minimap) {
		const MinimapMarker *best = nullptr;
		for(auto &marker : minimap.markers)
			if(marker.kind == MinimapMarker::enemy && marker.step > 0 && (!best || marker.step < best->step))
				best = &marker;
		return best;
	}
}

bool Controller::handlePipboyBriefingMapClick(const FRect &crt, float2 pos) {
	const auto *minimap = briefingMinimap(m_world->mapName());
	if(!minimap)
		return false;
	if(const auto *marker = pmapMarkerAt(*minimap, pmapLayout(*minimap, crt), pos)) {
		m_pmap_selected = marker->key;
		return true;
	}
	return false;
}

bool Controller::drawPipboyBriefingMap(Canvas2D &canvas, const FRect &crt,
									   const string &title) const {
	const auto *minimap = briefingMinimap(m_world->mapName());
	if(!minimap)
		return false;
	auto map_tex = ResManager::instance().getTexture("maps/" + minimap->mission + ".pmap.zar", false);
	if(!map_tex)
		return false;

	auto &font = res::getFont("liberation_16");
	float2 mp(m_last_mouse_pos);
	canvas.setScissorRect(IRect((int)crt.x(), (int)crt.y(), (int)crt.ex(), (int)crt.ey()));
	canvas.setMaterial({});
	canvas.addFilledRect(crt, FColor(0.01f, 0.05f, 0.02f, 0.96f));
	res::drawText(font, canvas, float2(crt.x() + 10.0f, crt.y() + 6.0f), {Color(50, 245, 65), ColorId::black},
			  "TACTICAL MAP - " + title);

	PmapLayout layout = pmapLayout(*minimap, crt);
	const FRect &map_rect = layout.map_rect;
	float2 map_tl = map_rect.min();
	float scale = layout.scale;
	canvas.setMaterial({*map_tex, ColorId::white, SimpleBlendingMode::normal});
	canvas.addFilledRect(map_rect);
	canvas.setMaterial({});

	if(auto north = res::getGuiTexture("misc/pmap/north")) {
		float2 nsz(north->size2D());
		float2 ntl(map_rect.x() + 6.0f, map_rect.y() + 6.0f); // retail: top-left of the CRT
		canvas.setMaterial({north, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(ntl, ntl + nsz));
		canvas.setMaterial({});
	}

	const MinimapMarker *hovered = pmapMarkerAt(*minimap, layout, mp);
	const MinimapMarker *selected = hovered;
	if(!selected)
		for(auto &marker : minimap->markers)
			if(marker.key == m_pmap_selected)
				selected = &marker;
	if(!selected)
		selected = pmapDefaultMarker(*minimap);

	static const char *s_sizes[3] = {"small", "medium", "large"};
	for(auto &marker : minimap->markers) {
		bool is_sel = &marker == selected;
		// Retail colours sampled from the screenshot: red (255,0,0), green (0,255,0), blue-grey
		// (127,127,153), selected white.
		IColor tint = is_sel									 ? IColor(ColorId::white) :
					  marker.kind == MinimapMarker::enemy ? IColor(255, 0, 0) :
					  marker.kind == MinimapMarker::squad ? IColor(0, 255, 0) :
															IColor(127, 127, 153);
		float2 c = map_tl + float2(marker.pos) * scale;
		string tex = format("misc/pmap/%%", s_sizes[marker.size], is_sel ? "S" : "");
		if(auto circle = res::getGuiTexture(tex)) {
			float2 sz = float2(circle->size2D()) * scale;
			canvas.setMaterial({circle, tint, SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(c - sz * 0.5f, c + sz * 0.5f));
			canvas.setMaterial({});
		}
		if(marker.kind == MinimapMarker::enemy && marker.step > 0)
			res::drawText(font, canvas, FRect(c - float2(10.0f), c + float2(10.0f)),
					  {tint, ColorId::black, HAlign::center, VAlign::center}, toString(marker.step));
	}

	// Intel text of the selected marker (mission locale, e.g. MIS_01_Speech.txt M01_MiniMap_02)
	FRect text_rect = layout.text_rect;
	if(selected) {
		string intel = lookupLocale(selected->key, "");
		for(auto &ch : intel)
			if(ch == '\n' || ch == '\r')
				ch = ' ';
		string wrapped = wrap(font, intel, text_rect.width());
		float y = text_rect.y();
		for(size_t start = 0; start <= wrapped.size() && y < text_rect.ey(); y += 18.0f) {
			size_t end = wrapped.find('\n', start);
			string line = wrapped.substr(start, end == string::npos ? string::npos : end - start);
			res::drawText(font, canvas, float2(text_rect.x(), y), {Color(60, 248, 0), ColorId::black}, line);
			if(end == string::npos)
				break;
			start = end + 1;
		}
	}
	canvas.setScissorRect(none);
	return true;
}

}
