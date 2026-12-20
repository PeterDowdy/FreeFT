// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "io/save_load_screen.h"

#include "game/chr_format.h"
#include "game/retail_list_scroll.h"

#include "res_manager.h"
#include "sys/locale.h"
#include "sys/retail_markup.h"

#include <filesystem>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/sys/input.h>

namespace io {

using namespace game;
namespace fs = std::filesystem;

namespace {

	// back/saveload.zar layout (800x600, r3_ld): the list (64,73)-(359,554), 102 px per entry;
	// scroll bar (361,73)-(373,554); map preview on the paper at (459,59), 280x165;
	// info CRT text from (487,301), 12 px per line; btn/small plates LOAD or SAVE (463,411),
	// CANCEL (603,411), DELETE (463,451)
	constexpr float sl_list_x0 = 64, sl_list_x1 = 359, sl_list_y0 = 73, sl_list_y1 = 554;
	constexpr int sl_entry_h = 102;
	constexpr float sl_bar_x0 = 361, sl_bar_x1 = 373;
	constexpr float sl_arrow_h = 9;
	constexpr int sl_arrow_step = 30; // r3_ld2: one arrow click moved the list by 30 px
	// Character mode (0x4c4170 save): game::chr_dialog_layout (ui27: the WListBox rows and
	// their icon / text, decoded from 0x6cd7c0 / 0x6cd9d0 / 0x6cd4a0); the info text box
	// (487,300)-(707,360) (0x6c8020)
	constexpr int chr_row_h = game::chr_dialog_layout::row_height;

	// Colours sampled from r3_ld / r3_ld6
	const Color sl_name_col(252, 252, 124), sl_name_sel_col(255, 255, 255);
	const Color sl_info_col(60, 248, 0), sl_info_sel_col(252, 252, 124);
	const FColor sl_sel_bg(Color(9, 37, 0)), sl_sep_col(Color(45, 186, 0));
	const FColor sl_bar_col(Color(36, 148, 0)), sl_track_col(Color(15, 62, 0));
	// Faces: tinted by saveFaceTint (green; grey for dead members; retail also greyed world-map
	// saves, bug W5, fixed), r3_ld / r3_ld4 / r3_ld6 / r6_save_list2, decoded from 0x4bf640
	// def_style.cfg misc_wallpaper "gui/misc/wallpaper.jpg" with misc_wallpaperTint 0.9: the
	// 512x512 wallpaper, tiled from the panel's corner at 10% brightness, shows through the dark
	// list area of back/saveload (r3_ld6 matches it with correlation 0.98, mean ratio 0.09-0.10)
	constexpr float sl_wallpaper_brightness = 1.0f - 0.9f;
	constexpr float sl_wall_x0 = 63, sl_wall_x1 = 377;

	string s_last_used_slot;

	bool slInRect(float2 p, const FRect &r) {
		return p.x >= r.x() && p.x < r.ex() && p.y >= r.y() && p.y < r.ey();
	}

	PVImageView slTexture(const Image &image) {
		if(image.empty() || !ResManager::hasInstance())
			return {};
		auto tex = ResManager::instance().createTexture(image);
		return tex ? *tex : PVImageView();
	}

	const Font &slFont() { return res::getFont(res::retailFonts() ? "bos_monitor" : "liberation_16"); }

	void slDrawTex(Canvas2D &canvas, PVImageView tex, const FRect &rect,
				   FColor color = ColorId::white) {
		if(!tex)
			return;
		canvas.setMaterial({tex, (IColor)color, SimpleBlendingMode::normal});
		canvas.addFilledRect(rect);
		canvas.setMaterial({});
	}

	void slFill(Canvas2D &canvas, const FRect &rect, FColor color) {
		canvas.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(rect, color);
		canvas.setMaterial({});
	}

}

SaveLoadScreen::SaveLoadScreen() = default;
SaveLoadScreen::~SaveLoadScreen() = default;

void SaveLoadScreen::setLastUsedSlot(string slot) { s_last_used_slot = std::move(slot); }

void SaveLoadScreen::open(Mode mode, bool confirm_load) {
	m_mode = mode;
	m_confirm_load = confirm_load;
	m_open = true;
	m_popup = {};
	m_request = none;
	m_scroll = 0;
	m_arrow_held = 0;
	m_dragging_thumb = false;
	refresh();
	m_selected = m_entries.empty() ? -1 : 0;
	if(mode == Mode::load && !s_last_used_slot.empty())
		for(int i = 0; i < (int)m_entries.size(); i++)
			if(m_entries[i].slot == s_last_used_slot)
				m_selected = i;
	if(m_selected >= 0)
		ensureVisible(m_selected);
}

void SaveLoadScreen::close() {
	m_open = false;
	m_popup = {};
	m_entries.clear();
}

void SaveLoadScreen::setCurrentGame(SaveHeader header) {
	header.description = locale::get("saveLoad_newDescription", "New Save Game");
	m_current = std::move(header);
	if(!m_entries.empty() && m_entries[0].slot.empty()) {
		m_entries[0].header = m_current;
		m_entries[0].name = m_current.description;
		m_entries[0].textures_made = false;
	}
}

void SaveLoadScreen::setCurrentPictures(Image preview, Image thumbnail) {
	m_current.preview = std::move(preview);
	m_current.thumbnail = std::move(thumbnail);
	if(!m_entries.empty() && m_entries[0].slot.empty()) {
		m_entries[0].header.preview = m_current.preview;
		m_entries[0].header.thumbnail = m_current.thumbnail;
		m_entries[0].textures_made = false;
	}
}

void SaveLoadScreen::setCharacter(string sheet_name, string folder) {
	m_chr_name = std::move(sheet_name);
	m_chr_folder = std::move(folder);
}

string SaveLoadScreen::chrFilePath(const string &name) const {
	return chrDialogPath(name, m_chr_folder);
}

vector<string> SaveLoadScreen::entryNames() const {
	vector<string> out;
	for(auto &entry : m_entries)
		out.push_back(entry.name);
	return out;
}

string SaveLoadScreen::selectedInfoName() const { return selected() ? selected()->info_name : string(); }

void SaveLoadScreen::refresh() {
	string sel_slot = selected() ? selected()->slot : string();
	m_entries.clear();
	if(m_mode == Mode::character) {
		// 0x4c5db0 (game::chrDialogEntries)
		for(auto &chr : chrDialogEntries(m_chr_name, m_chr_folder)) {
			Entry entry;
			entry.slot = chr.file;
			entry.name = chr.label;
			entry.info_name = chr.info_name;
			m_entries.emplace_back(std::move(entry));
		}
		m_selected = 0;
		for(int i = 0; i < (int)m_entries.size(); i++)
			if(!sel_slot.empty() && m_entries[i].slot == sel_slot)
				m_selected = i;
		scrollTo(m_scroll);
		return;
	}
	if(m_mode == Mode::save) {
		Entry entry;
		entry.header = m_current;
		entry.name = m_current.description;
		m_entries.emplace_back(std::move(entry));
	}
	for(auto &file : listSaveFiles()) {
		Entry entry;
		entry.slot = file.slot;
		entry.size = file.size;
		if(auto header = loadSaveHeader(file.path, true))
			entry.header = std::move(*header);
		entry.name = entry.header.description;
		if(entry.name.empty())
			entry.name = file.slot == "quicksave" ?
							 string(locale::get("mission_quickSaveFile", "QuickSave")) :
							 file.slot;
		m_entries.emplace_back(std::move(entry));
	}
	m_selected = m_entries.empty() ? -1 : 0;
	for(int i = 0; i < (int)m_entries.size(); i++)
		if(m_entries[i].slot == sel_slot)
			m_selected = i;
	scrollTo(m_scroll);
}

const SaveLoadScreen::Entry *SaveLoadScreen::selected() const {
	return m_selected >= 0 && m_selected < (int)m_entries.size() ? &m_entries[m_selected] : nullptr;
}

bool SaveLoadScreen::deleteGreyed() const { return !selected() || selected()->slot.empty(); }

string SaveLoadScreen::selectedSlot() const { return selected() ? selected()->slot : string(); }

FRect SaveLoadScreen::panelRect(float2 vp_size) const {
	float2 size(800.0f, 600.0f);
	float2 tl = vmax(float2(0.0f), vfloor((vp_size - size) * 0.5f));
	return FRect(tl, tl + size);
}

FRect SaveLoadScreen::px(float x0, float y0, float x1, float y1) const {
	return FRect(m_panel.x() + x0, m_panel.y() + y0, m_panel.x() + x1, m_panel.y() + y1);
}

const SaveLoadScreen::ListGeom &SaveLoadScreen::geom() const {
	static const ListGeom saves{sl_list_x0, sl_list_x1, sl_list_y0, sl_list_y1, sl_bar_x0, sl_bar_x1};
	// ui27: the character list box (64,72)-(372,552) (0x4c4170 -> 0x6cd7c0): its scroll bar is
	// the last 12 px, the rows (0x6cd9d0) are the rest less 2 px (294 wide) from its corner
	namespace L = game::chr_dialog_layout;
	static const ListGeom chrs{float(L::list.x()), float(L::list.x() + L::row_width),
							   float(L::list.y()), float(L::list.ey()),
							   float(L::list.ex() - L::scroll_bar_width), float(L::list.ex())};
	return m_mode == Mode::character ? chrs : saves;
}

int SaveLoadScreen::entryHeight() const { return m_mode == Mode::character ? chr_row_h : sl_entry_h; }
int SaveLoadScreen::contentHeight() const { return (int)m_entries.size() * entryHeight(); }
int SaveLoadScreen::maxScroll() const {
	return max(0, contentHeight() - int(geom().y1 - geom().y0));
}
void SaveLoadScreen::scrollTo(int value) { m_scroll = clamp(value, 0, maxScroll()); }

void SaveLoadScreen::ensureVisible(int idx) {
	int top = idx * entryHeight(), bottom = top + entryHeight();
	int view_h = int(geom().y1 - geom().y0);
	if(top < m_scroll)
		scrollTo(top);
	else if(bottom > m_scroll + view_h)
		scrollTo(bottom - view_h);
}

// ---------------------------------------------------------------------------------------------
// Actions

void SaveLoadScreen::openPopup(Popup::Kind kind, string title, string text,
							   std::function<void()> on_ok) {
	// Locale texts carry "\n" escapes (menu_load)
	for(size_t pos = 0; (pos = text.find("\\n", pos)) != string::npos;)
		text.replace(pos, 2, "\n");
	m_popup.kind = kind;
	m_popup.title = std::move(title);
	m_popup.text = std::move(text);
	m_popup.edit_text.clear();
	// Retail bug U6: typing went nowhere until the Description field was clicked (and retail
	// ignored the first OK after typing); fixed: the field has the focus with its text selected
	// when it opens, as after that click, so the first key replaces the text and OK / Enter
	// accept at once (as the other retail edit wells, e.g. the MP password, already do)
	m_popup.edit_focused = m_popup.edit_select_all = kind == Popup::edit;
	m_popup.on_ok = std::move(on_ok);
}

void SaveLoadScreen::showError(string text, string title) {
	openPopup(Popup::message, title.empty() ? string(locale::get("genericGui_error", "Error")) : title,
			  std::move(text));
}

void SaveLoadScreen::pressAction() {
	auto *entry = selected();
	if(m_mode == Mode::load) {
		if(!entry || entry->slot.empty())
			return;
		string slot = entry->slot;
		auto do_load = [this, slot]() {
			m_request = Request{Request::load, slot};
		};
		if(m_confirm_load)
			openPopup(Popup::confirm, locale::get("genericGui_warning", "Warning"),
					  locale::get("menu_load", "Warning!\n\nIf you load, your current game will be lost."),
					  do_load);
		else
			do_load();
		return;
	}
	if(m_mode == Mode::character) {
		// 0x4c4d80: nothing selected does nothing; else the input box (saveLoad_description,
		// 0x663710) prefilled with the selected entry's label (0x404a70: the character's
		// name, or the file name)
		if(!entry)
			return;
		openPopup(Popup::edit, locale::get("saveLoad_description", "Description"), "");
		m_popup.edit_text = entry->name;
		return;
	}
	// SAVE: the description popup (BOS.exe 0x4bdf56 saveLoad_description), prefilled with the
	// selected entry ("New Save Game" for the new one)
	openPopup(Popup::edit, locale::get("saveLoad_description", "Description"), "");
	m_popup.edit_text = entry ? entry->name : string(locale::get("saveLoad_newDescription", "New Save Game"));
}

void SaveLoadScreen::acceptPopup() {
	auto cb = std::move(m_popup.on_ok);
	string text = m_popup.edit_text;
	auto kind = m_popup.kind;
	m_popup = {};
	if(kind == Popup::edit)
		submitDescription(std::move(text));
	else if(cb)
		cb();
}

void SaveLoadScreen::submitDescription(string desc) {
	if(m_mode == Mode::character) {
		// 0x4c4d80 after OK: a name with a character of 0x89cf4c (0x4bde80) gets
		// save_invalidFileName + the characters; an empty one save_noFileName (the name is
		// not trimmed); an existing <folder>/<name>.chr asks saveLoad_confirmOverwrite
		// (YES / NO, 0x65f900 style 3); NO keeps the dialog open
		auto check = chrDialogCheck(desc, m_chr_folder);
		if(check == ChrSaveCheck::invalid_chars) {
			showError(string(locale::get("save_invalidFileName",
										 "A filename cannot contain any of the following characters: ")) +
					  invalid_save_chars);
			return;
		}
		if(check == ChrSaveCheck::no_name) {
			showError(locale::get("save_noFileName", "You must specify a filename."));
			return;
		}
		if(check == ChrSaveCheck::exists) {
			string text = locale::get("saveLoad_confirmOverwrite", "'<name>' exists, overwrite?");
			if(auto pos = text.find("<name>"); pos != string::npos)
				text.replace(pos, 6, desc);
			openPopup(Popup::confirm, locale::get("genericGui_warning", "Warning"), text,
					  [this, desc]() { m_request = Request{Request::save, desc}; });
			return;
		}
		m_request = Request{Request::save, desc};
		return;
	}
	while(!desc.empty() && desc.back() == ' ')
		desc.pop_back();
	while(!desc.empty() && desc.front() == ' ')
		desc.erase(desc.begin());
	if(desc.empty()) {
		showError(locale::get("save_noFileName", "You must specify a filename."));
		return;
	}
	if(hasInvalidSaveChars(desc)) {
		showError(string(locale::get("save_invalidFileName",
									 "A filename cannot contain any of the following characters: ")) +
				  invalid_save_chars);
		return;
	}
	std::error_code ec;
	if(fs::exists(saveFilePath(desc), ec)) {
		string text = locale::get("saveLoad_confirmOverwrite", "'<name>' exists, overwrite?");
		if(auto pos = text.find("<name>"); pos != string::npos)
			text.replace(pos, 6, desc);
		openPopup(Popup::confirm, locale::get("genericGui_warning", "Warning"), text,
				  [this, desc]() { m_request = Request{Request::save, desc}; });
		return;
	}
	m_request = Request{Request::save, desc};
}

void SaveLoadScreen::pressDelete() {
	auto *entry = selected();
	if(!entry || entry->slot.empty())
		return;
	string slot = entry->slot, name = entry->name;
	string text = locale::get("saveLoad_confirmDelete", "Are you sure you want to delete '<name>'?");
	if(auto pos = text.find("<name>"); pos != string::npos)
		text.replace(pos, 6, name);
	openPopup(Popup::confirm, locale::get("genericGui_warning", "Warning"), text, [this, slot]() {
		std::error_code ec;
		// Character mode: 0x4c53d0 deletes <folder>/<name>.chr
		auto path = m_mode == Mode::character ? fs::path(chrFilePath(slot)) : saveFilePath(slot);
		if(!fs::remove(path, ec) || ec) {
			showError(locale::get("saveLoad_noDelete", "Cannot Delete File!"));
			return;
		}
		int keep = m_selected;
		refresh();
		m_selected = m_entries.empty() ? -1 : clamp(keep, 0, (int)m_entries.size() - 1);
	});
}

Maybe<SaveLoadScreen::Request> SaveLoadScreen::takeRequest() {
	auto out = m_request;
	m_request = none;
	return out;
}

// ---------------------------------------------------------------------------------------------
// Input

// Retail popups over the save screen (R6.2 shots, positions relative to the 800x600 panel):
// - Description: gui/back/input_single (330x175) at (251, 253): an empty title plate, the
//   "Description" strip, the black edit well (24,96)-(304,115), OK (23,127) / CANCEL (172,127)
//   (r6_save_desc, r6_save_desc_focus);
// - messages and confirms: gui/back/Error (402x199) at (200, 214) with the text centred in
//   orange in its screen, OK alone at (153,167), YES / NO at (70,167) / (235,167)
//   (r6_save_invalid2, r6_save_overwrite; the same box as the world-map encounter prompt).
FRect SaveLoadScreen::popupBoxRect() const {
	if(m_popup.kind == Popup::edit)
		return px(251, 253, 251 + 330, 253 + 175);
	return px(200, 214, 200 + 402, 214 + 199);
}

FRect SaveLoadScreen::popupButtonRect(int idx) const {
	FRect box = popupBoxRect();
	float2 at = m_popup.kind == Popup::edit	   ? float2(idx == 0 ? 23 : 172, 127) :
				m_popup.kind == Popup::message ? float2(153, 167) :
												 float2(idx == 0 ? 70 : 235, 167);
	return FRect(box.min() + at, box.min() + at + float2(125, 24));
}

FRect SaveLoadScreen::popupEditRect() const {
	FRect box = popupBoxRect();
	return FRect(box.min() + float2(24, 96), box.min() + float2(304, 115));
}

void SaveLoadScreen::popupMouseDown(float2 pos) {
	bool single = m_popup.kind == Popup::message;
	if(m_popup.kind == Popup::edit && slInRect(pos, popupEditRect())) {
		m_popup.edit_focused = true;
		m_popup.edit_select_all = true;
	} else if(slInRect(pos, popupButtonRect(0))) {
		acceptPopup();
	} else if(!single && slInRect(pos, popupButtonRect(1))) {
		m_popup = {};
	}
}

void SaveLoadScreen::mouseDown(float2 pos, float2 vp_size) {
	if(!m_open)
		return;
	m_panel = panelRect(vp_size);
	if(m_popup.kind != Popup::none) {
		popupMouseDown(pos);
		return;
	}
	if(slInRect(pos, px(463, 411, 588, 435))) {
		pressAction();
		return;
	}
	if(slInRect(pos, px(603, 411, 728, 435))) {
		close();
		return;
	}
	if(slInRect(pos, px(463, 451, 588, 475))) {
		pressDelete();
		return;
	}
	if(maxScroll() > 0) {
		FRect bar = px(geom().bar_x0, geom().y0, geom().bar_x1, geom().y1);
		if(slInRect(pos, bar)) {
			if(pos.y < bar.y() + sl_arrow_h) {
				scrollTo(m_scroll - sl_arrow_step);
				m_arrow_held = -1;
				m_arrow_timer = 0.4;
			} else if(pos.y >= bar.ey() - sl_arrow_h) {
				scrollTo(m_scroll + sl_arrow_step);
				m_arrow_held = 1;
				m_arrow_timer = 0.4;
			} else {
				float track_y0 = bar.y() + sl_arrow_h + 1, track_h = bar.height() - 2 * sl_arrow_h - 2;
				float view_h = geom().y1 - geom().y0;
				float thumb_h = max(12.0f, track_h * view_h / contentHeight());
				float thumb_y = track_y0 + (track_h - thumb_h) * m_scroll / maxScroll();
				if(pos.y < thumb_y || pos.y >= thumb_y + thumb_h)
					scrollTo(int((pos.y - track_y0 - thumb_h * 0.5f) / (track_h - thumb_h) *
								 maxScroll()));
				thumb_y = track_y0 + (track_h - thumb_h) * m_scroll / maxScroll();
				m_dragging_thumb = true;
				m_drag_offset = pos.y - thumb_y;
			}
			return;
		}
	}
	FRect list = px(geom().x0, geom().y0, geom().x1, geom().y1);
	if(slInRect(pos, list)) {
		int idx = int(pos.y - list.y() + m_scroll) / entryHeight();
		if(idx >= 0 && idx < (int)m_entries.size()) {
			m_selected = idx;
			// Double-click an entry: save or load it (catalogue 4d.6)
			double now = getTime();
			bool dbl = idx == m_last_click_idx && now - m_last_click_time < 0.4;
			m_last_click_idx = dbl ? -1 : idx;
			m_last_click_time = now;
			if(dbl)
				pressAction();
		}
	}
}

void SaveLoadScreen::mouseUp() {
	m_arrow_held = 0;
	m_dragging_thumb = false;
}

void SaveLoadScreen::mouseMove(float2 pos, float2 vp_size) {
	m_panel = panelRect(vp_size);
	if(!m_dragging_thumb || maxScroll() <= 0)
		return;
	FRect bar = px(geom().bar_x0, geom().y0, geom().bar_x1, geom().y1);
	float track_y0 = bar.y() + sl_arrow_h + 1, track_h = bar.height() - 2 * sl_arrow_h - 2;
	float thumb_h = max(12.0f, track_h * (geom().y1 - geom().y0) / contentHeight());
	float t = (pos.y - m_drag_offset - track_y0) / max(1.0f, track_h - thumb_h);
	scrollTo(int(t * maxScroll() + 0.5f));
}

void SaveLoadScreen::wheel(int notches, float2 pos) {
	// Retail WListBox wheel (0x6ce1d0, game/retail_list_scroll.h): 30 px per notch, only with
	// the cursor over the list box (its scroll bar is part of it); WSaveLoad itself ignores it
	if(!m_open || m_popup.kind != Popup::none || !notches)
		return;
	if(!slInRect(pos, px(geom().x0, geom().y0, geom().bar_x1, geom().y1)))
		return;
	m_scroll = retail_list::wheelScroll(m_scroll, notches, contentHeight(),
										int(geom().y1 - geom().y0));
}

void SaveLoadScreen::update(double time_diff) {
	if(!m_arrow_held)
		return;
	m_arrow_timer -= time_diff;
	while(m_arrow_timer <= 0.0) {
		scrollTo(m_scroll + m_arrow_held * sl_arrow_step);
		m_arrow_timer += 0.08;
	}
}

void SaveLoadScreen::keyDown(int key) {
	if(!m_open)
		return;
	if(m_popup.kind != Popup::none) {
		if(key == InputKey::enter || key == InputKey::kp_enter) {
			acceptPopup();
		} else if(key == InputKey::esc) {
			m_popup = {};
		} else if(key == InputKey::backspace && m_popup.kind == Popup::edit &&
				  m_popup.edit_focused) {
			if(m_popup.edit_select_all)
				m_popup.edit_text.clear();
			else if(!m_popup.edit_text.empty())
				m_popup.edit_text.pop_back();
			m_popup.edit_select_all = false;
		}
		return;
	}
	if(key == InputKey::esc)
		close();
}

void SaveLoadScreen::textChar(int ch) {
	if(m_popup.kind != Popup::edit || !m_popup.edit_focused || ch < 32 || ch >= 127)
		return;
	if(m_popup.edit_select_all) {
		m_popup.edit_text.clear();
		m_popup.edit_select_all = false;
	}
	if(m_popup.edit_text.size() < 40)
		m_popup.edit_text.push_back(char(ch));
}

// ---------------------------------------------------------------------------------------------
// Drawing

void SaveLoadScreen::makeTextures(const Entry &entry) const {
	if(entry.textures_made)
		return;
	entry.textures_made = true;
	entry.thumb_tex = slTexture(entry.header.thumbnail);
	entry.thumb_grey_tex = entry.header.thumbnail.empty() ?
							   PVImageView() :
							   slTexture(saveGreyscale(entry.header.thumbnail));
	entry.preview_tex = slTexture(entry.header.preview);
	entry.face_tex.clear();
	for(int i = 0; i < (int)entry.header.faces.size(); i++) {
		const auto &face = entry.header.faces[i];
		PVImageView tex;
		// Saves since blk3 carry the 25x33 face pictures (as retail does); older ones only the
		// portrait names
		if(i < (int)entry.header.face_pictures.size() && !entry.header.face_pictures[i].empty())
			tex = slTexture(entry.header.face_pictures[i]);
		else if(ResManager::hasInstance()) {
			auto path = ResManager::instance().fullPath("gui/char/" + face + ".zar", ResType::texture);
			if(auto img = Image::load(path))
				tex = slTexture(makeSaveFace(*img));
		}
		entry.face_tex.emplace_back(tex);
	}
}

PVImageView SaveLoadScreen::wallpaper() const {
	if(!m_wallpaper_loaded) {
		m_wallpaper_loaded = true;
		if(ResManager::hasInstance())
			for(auto path : {fs::path(ResManager::instance().dataPath()) / "gui/misc/wallpaper.jpg",
							 fs::path("data/gui/misc/wallpaper.jpg")}) {
				std::error_code ec;
				if(!fs::is_regular_file(path, ec))
					continue;
				if(auto img = Image::load(path.generic_string())) {
					m_wallpaper = slTexture(*img);
					break;
				}
			}
	}
	return m_wallpaper;
}

void SaveLoadScreen::drawEntry(Canvas2D &canvas, const Entry &entry, FRect row,
							   bool is_selected) const {
	auto &font = slFont();
	if(is_selected)
		slFill(canvas, FRect(row.x(), row.y(), row.ex(), row.y() + sl_entry_h), sl_sel_bg);
	slFill(canvas, FRect(row.x(), row.y() + 98, row.ex(), row.y() + 100), sl_sep_col);

	res::drawText(font, canvas, float2(row.x() + 3, row.y() + 3),
			  {is_selected ? sl_name_sel_col : sl_name_col, ColorId::black}, entry.name);
	makeTextures(entry);
	// Thumbnail: in colour when selected, grey otherwise (r3_ld)
	slDrawTex(canvas, is_selected ? entry.thumb_tex : entry.thumb_grey_tex,
			  FRect(float2(row.x() + 4, row.y() + 13),
					float2(row.x() + 4, row.y() + 13) + float2(save_thumbnail_size)));

	Color info_col = is_selected ? sl_info_sel_col : sl_info_col;
	float x = row.x() + 136, y = row.y() + 13;
	auto line = [&](const string &text) {
		if(!text.empty())
			res::drawText(font, canvas, float2(x, y), {info_col, ColorId::black}, text);
		y += 10;
	};
	line(entry.header.leader);
	line(entry.header.location);
	line(entry.header.date);
	line(entry.size >= 0 ? retailSaveSize(entry.size) : string());

	for(int i = 0; i < (int)entry.face_tex.size(); i++) {
		FRect face(float2(x + i * 27, row.y() + 57),
				   float2(x + i * 27, row.y() + 57) + float2(save_face_size));
		slDrawTex(canvas, entry.face_tex[i], face, saveFaceTint(entry.header, i));
	}
}

namespace {
	// ui27: the selected entry's icon blended halfway to color_consoleSelect (0x709870)
	PVImageView chrSelectedIcon(const char *name) {
		static std::map<string, PVImageView> s_icons;
		auto it = s_icons.find(name);
		if(it != s_icons.end())
			return it->second;
		PVImageView tex;
		if(ResManager::hasInstance()) {
			auto &rm = ResManager::instance();
			if(auto img = Image::load(rm.fullPath(format("gui/%.zar", name), ResType::texture))) {
				for(auto &px : img->pixels<IColor>())
					px = game::chr_dialog_layout::selectedIconPixel(px);
				tex = slTexture(*img);
			}
		}
		s_icons[name] = tex;
		return tex;
	}
}

void SaveLoadScreen::drawChrEntry(Canvas2D &canvas, const Entry &entry, FRect row,
								  bool is_selected) const {
	// ui27: 0x6cd4a0 (game::chr_dialog_layout): no selection fill; the icon at (2, (h - icon h
	// - 2) / 2), the label from icon w + 6, left-aligned in (.., 1, .., h - 1); green, the
	// selected one yellow with its icon tinted
	namespace L = game::chr_dialog_layout;
	auto &font = slFont();
	const char *icon_name = entry.slot.empty() ? "misc/new_file" : "misc/file";
	int icon_w = 0;
	if(auto icon = res::getGuiTexture(icon_name)) {
		int2 size = icon->size2D();
		if(is_selected)
			if(auto tinted = chrSelectedIcon(icon_name))
				icon = tinted;
		float2 pos = row.min() + float2(L::iconPos(size));
		slDrawTex(canvas, icon, FRect(pos, pos + float2(size)));
		icon_w = size.x;
	}
	float2 text_pos = row.min() + float2(L::textX(icon_w), L::textY(font.lineHeight()));
	res::drawText(font, canvas, text_pos,
			  {is_selected ? L::selected_text_color : L::text_color, ColorId::black}, entry.name);
}

void SaveLoadScreen::drawButton(Canvas2D &canvas, const FRect &btn, const char *label,
								float2 mouse_pos, bool greyed) const {
	auto &btn_font = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
	bool hovered = !greyed && m_popup.kind == Popup::none && slInRect(mouse_pos, btn);
	// Greyed (r6_save0: DELETE while New Save Game is selected): grey plate, dark lamp, grey
	// label
	FColor tint = greyed ? FColor(0.62f, 0.66f, 0.72f, 1.0f) : FColor(1.0f, 1.0f, 1.0f, 1.0f);
	if(auto bar = res::getGuiTexture("btn/small/1"))
		slDrawTex(canvas, bar, btn, tint);
	float led_w = btn.width() * (27.0f / 125.0f);
	if(auto led = res::getGuiTexture("btn/small/up"))
		slDrawTex(canvas, led,
				  FRect(btn.x(), btn.y(), btn.x() + led_w, btn.y() + btn.height() * 22.0f / 24.0f),
				  greyed ? FColor(0.25f, 0.25f, 0.25f, 1.0f) : FColor(1.0f, 1.0f, 1.0f, 1.0f));
	Color col = greyed ? Color(150, 150, 150) : hovered ? Color(255, 220, 80) : Color(196, 160, 40);
	res::drawText(btn_font, canvas, FRect(btn.x() + led_w, btn.y(), btn.ex() - 2.0f, btn.ey()),
				  {col, ColorId::black, HAlign::center, VAlign::center}, label);
}

void SaveLoadScreen::drawPopup(Canvas2D &canvas, float2 mouse_pos) const {
	if(m_popup.kind == Popup::none)
		return;
	FRect box = popupBoxRect();
	auto &font = res::getFont("liberation_16");
	bool edit = m_popup.kind == Popup::edit;
	if(auto back = res::getGuiTexture(edit ? "back/input_single" : "back/Error"))
		slDrawTex(canvas, back, box);
	else
		slFill(canvas, box, FColor(Color(64, 64, 64)));

	if(edit) {
		// Empty title plate; "Description" on the steel strip; the edit well: green text, or
		// once clicked the whole text selected (green band, black text; r6_save_desc_focus)
		res::drawText(font, canvas, FRect(box.min() + float2(28, 66), box.min() + float2(304, 95)),
				  {Color(230, 200, 75), ColorId::black, HAlign::left, VAlign::center},
				  m_popup.title);
		FRect well = popupEditRect();
		FRect text_rect(well.x() + 4, well.y(), well.ex() - 4, well.ey());
		if(m_popup.edit_select_all && !m_popup.edit_text.empty()) {
			float w = font.evalExtents(m_popup.edit_text).width();
			slFill(canvas, FRect(text_rect.x() - 1, well.y() + 2, text_rect.x() + w + 1, well.ey() - 2),
				   FColor(Color(60, 248, 0)));
			res::drawText(font, canvas, text_rect, {Color(0, 0, 0), HAlign::left, VAlign::center},
					  m_popup.edit_text);
		} else {
			string text = m_popup.edit_text + (m_popup.edit_focused ? "_" : "");
			res::drawText(font, canvas, text_rect,
					  {Color(60, 248, 0), ColorId::black, HAlign::left, VAlign::center}, text);
		}
	} else {
		// The message centred in the box's screen, in orange (r6_save_invalid2, r6_save_overwrite)
		FRect text_rect(box.x() + 30, box.y() + 34, box.ex() - 30, box.y() + 118);
		vector<string> lines;
		string cur, word;
		auto flush_word = [&]() {
			string test = cur.empty() ? word : cur + " " + word;
			if(!cur.empty() && font.evalExtents(test).width() > text_rect.width()) {
				lines.push_back(cur);
				cur = word;
			} else {
				cur = test;
			}
			word.clear();
		};
		for(char c : m_popup.text) {
			if(c == '\n') {
				flush_word();
				lines.push_back(cur);
				cur.clear();
			} else if(c == ' ') {
				flush_word();
			} else {
				word.push_back(c);
			}
		}
		flush_word();
		lines.push_back(cur);
		float line_h = font.lineHeight() + 1.0f;
		float y = std::floor(text_rect.center().y - line_h * lines.size() * 0.5f);
		for(auto &l : lines) {
			res::drawText(font, canvas, FRect(text_rect.x(), y, text_rect.ex(), y + line_h),
					  {Color(252, 156, 72), ColorId::black, HAlign::center, VAlign::top}, l);
			y += line_h;
		}
	}

	auto button = [&](const FRect &r, const char *label) {
		bool hover = slInRect(mouse_pos, r);
		if(auto bar = res::getGuiTexture("btn/small/0"))
			slDrawTex(canvas, bar, r);
		float led_w = 27.0f * r.height() / 24.0f;
		if(auto led = res::getGuiTexture(hover ? "btn/small/dn" : "btn/small/up"))
			slDrawTex(canvas, led, FRect(r.x(), r.y(), r.x() + led_w, r.y() + r.height() * 22.0f / 24.0f));
		auto &btn_font = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
		res::drawText(btn_font, canvas, FRect(r.x() + 32.0f, r.y(), r.ex(), r.ey()),
					  {Color(230, 200, 75), ColorId::black, HAlign::left, VAlign::center}, label);
	};
	if(m_popup.kind == Popup::message) {
		button(popupButtonRect(0), locale::get("genericGui_ok", "OK"));
	} else if(m_popup.kind == Popup::confirm) {
		button(popupButtonRect(0), locale::get("genericGui_yes", "YES"));
		button(popupButtonRect(1), locale::get("genericGui_no", "NO"));
	} else {
		button(popupButtonRect(0), locale::get("genericGui_ok", "OK"));
		button(popupButtonRect(1), locale::get("genericGui_cancel", "CANCEL"));
	}
}

void SaveLoadScreen::draw(Canvas2D &canvas, float2 mouse_pos) const {
	if(!m_open)
		return;
	float2 vp_size = float2(canvas.viewport().size());
	const_cast<SaveLoadScreen *>(this)->m_panel = panelRect(vp_size);
	auto &font = slFont();

	slFill(canvas, FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 1.0f));
	if(auto back = res::getGuiTexture("back/saveload"))
		slDrawTex(canvas, back, m_panel);

	auto &title_font = res::getFont(res::retailFonts() ? "bos_medium" : "liberation_16");
	res::drawText(title_font, canvas, px(53.0f, 31.0f, 303.0f, 64.0f),
					{Color(214, 180, 60), ColorId::black, HAlign::center, VAlign::center},
					m_mode == Mode::character ?
						locale::get("saveChar_title", "Save Character") :
						locale::get(m_mode == Mode::load ? "saveLoad_loadTitle" : "saveLoad_saveTitle",
									m_mode == Mode::load ? "LOAD GAME" : "SAVE GAME"));

	// The wallpaper under the list
	if(auto wall = wallpaper()) {
		FRect area = px(sl_wall_x0, geom().y0, sl_wall_x1, geom().y1);
		canvas.setScissorRect(IRect(area));
		float2 tile(wall->size2D());
		for(float ty = m_panel.y(); ty < area.ey(); ty += tile.y)
			for(float tx = m_panel.x(); tx < area.ex(); tx += tile.x)
				if(ty + tile.y > area.y() && tx + tile.x > area.x())
					slDrawTex(canvas, wall, FRect(float2(tx, ty), float2(tx, ty) + tile),
							  FColor(sl_wallpaper_brightness, sl_wallpaper_brightness,
									 sl_wallpaper_brightness, 1.0f));
		canvas.setScissorRect(none);
	}

	// The list
	FRect list = px(geom().x0, geom().y0, geom().x1, geom().y1);
	canvas.setScissorRect(IRect(list));
	int row_h = entryHeight();
	int first = m_scroll / row_h;
	for(int i = first; i < (int)m_entries.size(); i++) {
		float y = list.y() + i * row_h - m_scroll;
		if(y >= list.ey())
			break;
		FRect row(list.x(), y, list.ex(), y + row_h);
		if(m_mode == Mode::character)
			drawChrEntry(canvas, m_entries[i], row, i == m_selected);
		else
			drawEntry(canvas, m_entries[i], row, i == m_selected);
	}
	canvas.setScissorRect(none);

	// Scroll bar: only when the list does not fit (r3_ld4 has none)
	if(maxScroll() > 0) {
		FRect bar = px(geom().bar_x0, geom().y0, geom().bar_x1, geom().y1);
		float cx = bar.center().x;
		// Green triangles, drawn as rows of pixels
		auto arrow = [&](float tip_y, float dir) {
			for(int r = 0; r < 7; r++) {
				float y = tip_y + dir * r;
				slFill(canvas, FRect(cx - r - 0.5f, min(y, y + dir), cx + r + 0.5f, max(y, y + dir)),
					   sl_bar_col);
			}
		};
		arrow(bar.y() + 1, 1.0f);
		arrow(bar.ey() - 1, -1.0f);
		float track_y0 = bar.y() + sl_arrow_h + 1, track_h = bar.height() - 2 * sl_arrow_h - 2;
		FRect track(bar.x() + 1, track_y0, bar.ex() - 1, track_y0 + track_h);
		slFill(canvas, track, sl_track_col);
		slFill(canvas, FRect(track.x() + 1, track.y() + 1, track.ex() - 1, track.ey() - 1),
			   FColor(Color(2, 2, 4)));
		float view_h = geom().y1 - geom().y0;
		float thumb_h = max(12.0f, track_h * view_h / contentHeight());
		float thumb_y = track_y0 + (track_h - thumb_h) * m_scroll / maxScroll();
		slFill(canvas, FRect(track.x() + 2, thumb_y, track.ex() - 2, thumb_y + thumb_h), sl_bar_col);
	}

	// Character mode: the info text box "<Cg>Name:<Cy> <name>" (0x4c5720, format 0x89d1dc);
	// the picture box above it stays empty
	if(auto *entry = selected(); entry && m_mode == Mode::character) {
		FRect crt = px(487.0f, 300.0f, 707.0f, 360.0f);
		canvas.setScissorRect(IRect(crt));
		const Color cg(*retail_markup::tagColor("Cg", IColor())),
			cy(*retail_markup::tagColor("Cy", IColor()));
		string label = "Name: ";
		float2 at(crt.x(), crt.y());
		res::drawText(font, canvas, at, {cg, ColorId::black}, label);
		res::drawText(font, canvas, at + float2(font.evalExtents(label).width(), 0.0f), {cy, ColorId::black},
				  entry->info_name);
		canvas.setScissorRect(none);
	} else if(auto *entry = selected()) {
		// Map preview on the paper and the info CRT: the selected save
		makeTextures(*entry);
		slDrawTex(canvas, entry->preview_tex,
				  FRect(px(459, 59, 459, 59).min(),
						px(459, 59, 459, 59).min() + float2(save_preview_size)));
		FRect crt = px(486.0f, 298.0f, 718.0f, 384.0f);
		canvas.setScissorRect(IRect(crt));
		float y = m_panel.y() + 301.0f;
		auto line = [&](const string &text) {
			if(!text.empty())
				res::drawText(font, canvas, float2(m_panel.x() + 487.0f, y), {sl_info_col, ColorId::black},
						  text);
			y += 12.0f;
		};
		line(entry->name);
		line(entry->header.leader);
		line(entry->header.location);
		line(entry->header.date);
		line(entry->size >= 0 ? retailSaveSize(entry->size) : string());
		canvas.setScissorRect(none);
	}

	drawButton(canvas, px(463, 411, 588, 435),
			   m_mode == Mode::load ? locale::get("saveLoad_load", "LOAD") :
									  locale::get("saveLoad_save", "SAVE"),
			   mouse_pos);
	drawButton(canvas, px(603, 411, 728, 435), locale::get("genericGui_cancel", "CANCEL"),
			   mouse_pos);
	// DELETE is greyed while nothing deletable is selected (r6_save0: New Save Game)
	drawButton(canvas, px(463, 451, 588, 475), locale::get("saveLoad_delete", "DELETE"), mouse_pos,
			   deleteGreyed());

	drawPopup(canvas, mouse_pos);
}

}
