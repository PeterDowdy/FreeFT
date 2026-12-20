// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

// Retail save / load screen (BOS.exe WSaveLoad / WSaveGameItem, back/saveload.zar, shots r3_ld,
// r3_ld2..6, r3_load): a scrolling list of named saves, each with its description, a thumbnail
// of the game view, the leader, location, date, file size and squad faces; the selected save's
// map preview on the paper at the top right and its details in the info CRT; LOAD or SAVE,
// CANCEL and DELETE (greyed on New Save Game). SAVE asks for the description in the retail
// input_single box (saveLoad_description); messages and YES / NO prompts use back/Error.
// Used by the in-game Controller (save and load) and the main menu (load).

#include "base.h"
#include "game/save_info.h"
#include <functional>

namespace io {

class SaveLoadScreen {
  public:
	// character (ui26): retail's character file dialog of the SP sheet's SAVE (BOS.exe 0x4c4170
	// with save set: saveChar_title, user/char/*.chr; FreeFT: data/characters/*.chr)
	enum class Mode { load, save, character };
	struct Request {
		enum Type { save, load } type;
		string slot; // save: the description entered; load: the slot to load
	};

	SaveLoadScreen();
	~SaveLoadScreen();

	// confirm_load: ask menu_load ("your current game will be lost") before loading (in game)
	void open(Mode, bool confirm_load);
	void close();
	bool isOpen() const { return m_open; }
	Mode mode() const { return m_mode; }

	// Character mode: the character to save (the first, gui/misc/new_file entry and its
	// "Name:" info line, 0x4c5db0 / 0x4c5720) and the folder of .chr files to list
	void setCharacter(string sheet_name, string folder = "data/characters");
	// The file a character mode name is written to: <folder>/<name>.chr (0x4c4d80)
	string chrFilePath(const string &name) const;

	// The current game, shown as the "New Save Game" entry in save mode
	void setCurrentGame(game::SaveHeader);
	void setCurrentPictures(Image preview, Image thumbnail);
	void refresh();

	// Input; positions are in viewport pixels
	void mouseDown(float2 pos, float2 vp_size);
	void mouseUp();
	void mouseMove(float2 pos, float2 vp_size);
	void wheel(int notches, float2 pos);
	void keyDown(int key);
	void textChar(int ch);
	void update(double time_diff);

	void draw(Canvas2D &, float2 mouse_pos) const;

	Maybe<Request> takeRequest();
	// Shows a message box over the screen (e.g. saveFile_fail)
	void showError(string text, string title = {});

	// For tests: the open popup (0 none, 1 message, 2 confirm, 3 edit), its text / edit text,
	// whether DELETE is greyed, and the selected entry's slot ("" = New Save Game)
	int popupKind() const { return (int)m_popup.kind; }
	bool popupEditFocused() const { return m_popup.kind == Popup::edit && m_popup.edit_focused; }
	const string &popupText() const { return m_popup.kind == Popup::edit ? m_popup.edit_text : m_popup.text; }
	bool deleteGreyed() const;
	string selectedSlot() const;
	// For tests: the listed entries' names and the selected index
	vector<string> entryNames() const;
	int selectedIndex() const { return m_selected; }
	void select(int idx) { m_selected = idx; }
	void pressSave() { pressAction(); }
	void pressDeleteButton() { pressDelete(); }
	void acceptPopupForTest() { acceptPopup(); }
	void setPopupEditText(string text) { m_popup.edit_text = std::move(text); }
	// Character mode: the info CRT text of the selected entry ("Name", the character's name)
	string selectedInfoName() const;

	// Most recently saved or loaded slot: selected first when the load screen opens (r3_ld4)
	static void setLastUsedSlot(string);

  private:
	struct Entry {
		string slot; // empty for "New Save Game"
		string name;
		string info_name; // character mode: the character's name in the file
		game::SaveHeader header;
		i64 size = -1;
		mutable PVImageView thumb_tex, thumb_grey_tex, preview_tex;
		mutable vector<PVImageView> face_tex; // greyscale; tinted when drawn
		mutable bool textures_made = false;
	};
	struct Popup {
		enum Kind { none, message, confirm, edit } kind = none;
		string title, text, edit_text;
		// Retail Description field (R6.2): a click selects the whole text and the first key
		// replaces it. Retail bug U6 (typing went nowhere until that click) is fixed: openPopup
		// opens the field focused with its text selected
		bool edit_focused = false, edit_select_all = false;
		std::function<void()> on_ok;
	};

	FRect panelRect(float2 vp_size) const;
	FRect px(float x0, float y0, float x1, float y1) const;
	// The list box and its scroll bar (panel pixels): the save list's or the character list's
	struct ListGeom {
		float x0, x1, y0, y1, bar_x0, bar_x1;
	};
	const ListGeom &geom() const;
	int entryHeight() const;
	int contentHeight() const;
	int maxScroll() const;
	void scrollTo(int);
	void ensureVisible(int idx);
	void makeTextures(const Entry &) const;
	PVImageView wallpaper() const;
	const Entry *selected() const;

	void pressAction();
	void pressDelete();
	void submitDescription(string);
	void acceptPopup();
	void openPopup(Popup::Kind, string title, string text, std::function<void()> on_ok = {});
	void popupMouseDown(float2 pos);
	void drawEntry(Canvas2D &, const Entry &, FRect row, bool is_selected) const;
	void drawChrEntry(Canvas2D &, const Entry &, FRect row, bool is_selected) const;
	void drawPopup(Canvas2D &, float2 mouse_pos) const;
	void drawButton(Canvas2D &, const FRect &, const char *label, float2 mouse_pos,
					bool greyed = false) const;
	FRect popupBoxRect() const;
	FRect popupButtonRect(int idx) const;
	FRect popupEditRect() const;

	vector<Entry> m_entries;
	game::SaveHeader m_current;
	string m_chr_name, m_chr_folder = "data/characters";
	Popup m_popup;
	Maybe<Request> m_request;
	Mode m_mode = Mode::load;
	FRect m_panel;
	int m_selected = -1;
	int m_scroll = 0;
	int m_arrow_held = 0; // -1 up, +1 down
	double m_arrow_timer = 0.0;
	bool m_dragging_thumb = false;
	float m_drag_offset = 0.0f;
	bool m_confirm_load = false;
	double m_last_click_time = -1.0;
	int m_last_click_idx = -1;
	bool m_open = false;
	mutable PVImageView m_wallpaper;
	mutable bool m_wallpaper_loaded = false;
};

}
