// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/options.h"
#include "audio/device.h"
#include "game/single_player_mode.h"
#include "game/world.h"
#include "hud/button.h"
#include "hud/retail_dial.h"
#include "res_manager.h"
#include "sys/config.h"
#include "sys/locale.h"
#include "sys/retail_keys.h"
#include <fstream>
#include <sstream>
#include <cctype>
#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

namespace {

	// Retail Game Options plate with a btn/radio1..4 rotary dial; clicking cycles the option.
	class HudDialPlate : public HudClickButton {
	  public:
		HudDialPlate(const FRect &rect) : HudClickButton(rect) {}
		void setDial(string title, vector<string> options, int value) {
			m_title = std::move(title);
			m_options = std::move(options);
			m_value = value;
		}

	  protected:
		void onDraw(Canvas2D &out) const override {
			drawRetailDialPlate(out, rect(), m_title, m_options, m_value, alpha());
		}

		string m_title;
		vector<string> m_options;
		int m_value = 0;
	};

	void setDial(const PHudButton &btn, const char *title, vector<string> options, int value) {
		if(auto *plate = dynamic_cast<HudDialPlate *>(btn.get()))
			plate->setDial(title, std::move(options), value);
	}

	const float2 s_menu_bar_size(240.0f, 40.0f);
	const float s_menu_bar_gap = 10.0f;
	const float s_opt_header_h = 38.0f;
	const float s_opt_footer_h = 40.0f;

	struct TacticalActionDef {
		const char *action;
		const char *display_name;
		int default_key;
	};

	// Rebindable FreeFT-only actions. Everything with a retail binding follows keys.cfg
	// (data/keys.cfg, edit it to rebind retail functions).
	const TacticalActionDef s_tactical_actions[] = {
		{"steal", "Steal (nearby)", 'k'},
		{"sneak", "Sneak", 'x'},
		{"grenade", "Grenade", 'g'},
	};
	constexpr int s_tactical_action_count =
		(int)(sizeof(s_tactical_actions) / sizeof(s_tactical_actions[0]));

	uint32_t s_keybind_revision = 0;

	string formatKeyName(int key) {
		if(key >= 'a' && key <= 'z')
			return string(1, (char)std::toupper((unsigned char)key));
		if(key >= 'A' && key <= 'Z')
			return string(1, (char)key);
		if(key >= '0' && key <= '9')
			return string(1, (char)key);
		if(key >= InputKey::f1 && key <= InputKey::f12)
			return stdFormat("F%d", (key - InputKey::f1) + 1);
		if(key == InputKey::space)
			return "SPACE";
		if(key == InputKey::tab)
			return "TAB";
		if(key == InputKey::enter)
			return "ENTER";
		if(key > 32 && key < 127)
			return string(1, (char)key);
		return stdFormat("#%d", key);
	}

	class HudVolumeSlider : public HudButton {
	  public:
		HudVolumeSlider(const FRect &rect, const char *title, const float *value_ptr)
			: HudButton(rect), m_title(title), m_value_ptr(value_ptr) {
			setClickSound(HudSound::none);
		}

	  protected:
		void onDraw(Canvas2D &out) const override {
			FRect r = this->rect();
			float a = alpha();
			float val = m_value_ptr ? clamp(*m_value_ptr, 0.0f, 1.0f) : 0.0f;
			int pct = (int)std::lround(val * 100.0f);

			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r, FColor(0.02f, 0.06f, 0.02f, 0.92f * a));
			out.addRect(r, FColor(0.24f, 0.64f, 0.28f, 0.90f * a));

			// Horizontal slider track in lower half of the row
			FRect track(r.x() + 8.0f, r.y() + 17.0f, r.ex() - 8.0f, r.ey() - 4.0f);
			out.addFilledRect(track, FColor(0.01f, 0.03f, 0.01f, 0.96f * a));
			out.addRect(track, FColor(0.18f, 0.50f, 0.22f, 0.85f * a));

			// Filled green phosphor level bar
			float inner_w = max(0.0f, track.width() - 2.0f);
			float fill_w = floor(inner_w * val);
			if(fill_w >= 1.0f) {
				FRect fill(track.x() + 1.0f, track.y() + 1.0f, track.x() + 1.0f + fill_w,
						   track.ey() - 1.0f);
				out.addFilledRect(fill, FColor(0.16f, 0.78f, 0.24f, 0.95f * a));
				out.addFilledRect(FRect(fill.x(), fill.y(), fill.ex(), min(fill.ey(), fill.y() + 2.0f)),
								  FColor(0.50f, 1.0f, 0.54f, 0.85f * a));
			}

			// 10 evenly spaced tick marks along the slider track
			for(int t = 1; t < 10; t++) {
				float tx = floor(track.x() + 1.0f + inner_w * (float(t) / 10.0f));
				out.addFilledRect(FRect(tx, track.y() + 1.0f, tx + 1.0f, track.ey() - 1.0f),
								  FColor(0.02f, 0.09f, 0.03f, 0.85f * a));
			}

			// Slider thumb indicator
			float thumb_x = clamp(track.x() + 1.0f + fill_w, track.x() + 2.0f, track.ex() - 3.0f);
			out.addFilledRect(FRect(thumb_x - 1.5f, track.y() - 1.0f, thumb_x + 2.5f, track.ey() + 1.0f),
							  FColor(0.65f, 1.0f, 0.68f, 0.96f * a));
			out.setMaterial({});

			// Label + percentage readout along top half of the row
			const Font &font = res::getFont("liberation_16");
			FRect top_rect(r.x() + 8.0f, r.y() + 1.0f, r.ex() - 8.0f, r.y() + 16.0f);
			Color text_col(140, 250, 145, (u8)(255 * a));
			Color shadow_col(0, 0, 0, (u8)(255 * a));
			font.draw(out, top_rect, {text_col, shadow_col, HAlign::left, VAlign::center}, m_title);
			font.draw(out, top_rect, {text_col, shadow_col, HAlign::right, VAlign::center},
					  stdFormat("%d%%", pct));
		}

	  private:
		const char *m_title;
		const float *m_value_ptr;
	};

}

uint32_t HudOptions::keybindRevision() { return s_keybind_revision; }

HudOptions::HudOptions(const FRect &target_rect) : HudLayer(target_rect), m_menu_rect(target_rect) {
	float2 center = m_menu_rect.center();
	const float2 opt_sz(640.0f, s_opt_header_h + 386.0f + s_opt_footer_h); // 38px options_top + 640x386 options_* body + 40px options_bot
	float ox = max(16.0f, floor(center.x - opt_sz.x * 0.5f));
	float oy = max(16.0f, floor(center.y - opt_sz.y * 0.5f));
	m_options_rect = FRect(float2(ox, oy), float2(ox + opt_sz.x, oy + opt_sz.y));

	setTitle("");
	setBackTexture("back/Menu");

	// Retail 6-bar centered pause menu inside native 316x416 back/Menu.zar
	const float bar_x = (rect().width() - s_menu_bar_size.x) * 0.5f;
	float bar_y = 78.0f;
	auto makeMenuBar = [&](const char *label, int bar_idx) -> PHudButton {
		auto btn = make_shared<HudClickButton>(
			FRect(float2(bar_x, bar_y), float2(bar_x + s_menu_bar_size.x, bar_y + s_menu_bar_size.y)));
		btn->setLabel(label);
		char back_tex[32];
		snprintf(back_tex, sizeof(back_tex), "btn/big/%d", (bar_idx % 10) + 1);
		btn->setRetailTextures(back_tex, "btn/big/Up", "btn/big/Dn", true);
		attach(btn);
		bar_y += s_menu_bar_size.y + s_menu_bar_gap;
		return btn;
	};

	m_btn_quick_keys = makeMenuBar("QUICK KEYS", 1);
	m_btn_save_game = makeMenuBar("SAVE GAME", 2);
	m_btn_load_game = makeMenuBar("LOAD GAME", 3);
	m_btn_options = makeMenuBar(locale::get("genericGui_options", "OPTIONS"), 4);
	m_btn_exit_main = makeMenuBar("EXIT TO MAIN", 5);
	m_btn_done = makeMenuBar(locale::get("genericGui_done", "DONE"), 6);

	// Retail 3-tab In-Game Options (Game / Display / Sound): 36px header strip + 640x386 back/options_* body
	const float opt_w = m_options_rect.width();
	const float opt_h = m_options_rect.height();
	const float tab_w = 112.0f;
	m_tab_game = make_shared<HudClickButton>(FRect(14.0f, 5.0f, 14.0f + tab_w, 31.0f));
	m_tab_game->setLabel("Game");
	m_tab_game->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	m_tab_display =
		make_shared<HudClickButton>(FRect(14.0f + tab_w + 4.0f, 5.0f, 14.0f + tab_w * 2.0f + 4.0f, 31.0f));
	m_tab_display->setLabel("Display");
	m_tab_display->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	m_tab_sound = make_shared<HudClickButton>(
		FRect(14.0f + (tab_w + 4.0f) * 2.0f, 5.0f, 14.0f + tab_w * 3.0f + 8.0f, 31.0f));
	m_tab_sound->setLabel("Sound");
	m_tab_sound->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	attach(m_tab_game);
	attach(m_tab_display);
	attach(m_tab_sound);

	// Game tab: 8 retail rotary dials on the 8 riveted plates of back/options_game
	const FRect opt_body(0.0f, s_opt_header_h, opt_w, opt_h - s_opt_footer_h);
	auto makeGamePlate = [&](int idx) -> PHudButton {
		auto btn = make_shared<HudDialPlate>(retailOptionPlateRect(idx, opt_body));
		attach(btn);
		return btn;
	};

	m_btn_difficulty = makeGamePlate(0);
	m_btn_message_flow = makeGamePlate(1);
	m_btn_language_filter = makeGamePlate(2);
	m_btn_violence_level = makeGamePlate(3);

	m_btn_run_mode = makeGamePlate(4);
	m_btn_formations = makeGamePlate(5);
	m_btn_turn_based = makeGamePlate(6);
	m_btn_fast_turn_based = makeGamePlate(7);

	// Retail footer: DEFAULT | DONE | CANCEL inside 40px bottom strip
	m_btn_opt_default = make_shared<HudClickButton>(FRect(18.0f, opt_h - 34.0f, 134.0f, opt_h - 6.0f));
	m_btn_opt_default->setLabel("DEFAULT");
	m_btn_opt_default->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	m_btn_opt_done =
		make_shared<HudClickButton>(FRect(opt_w - 252.0f, opt_h - 34.0f, opt_w - 136.0f, opt_h - 6.0f));
	m_btn_opt_done->setLabel("DONE");
	m_btn_opt_done->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	m_btn_opt_cancel =
		make_shared<HudClickButton>(FRect(opt_w - 130.0f, opt_h - 34.0f, opt_w - 18.0f, opt_h - 6.0f));
	m_btn_opt_cancel->setLabel("CANCEL");
	m_btn_opt_cancel->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	attach(m_btn_opt_default);
	attach(m_btn_opt_done);
	attach(m_btn_opt_cancel);

	// Sound tab: all 6 retail volume slider rows inside left slider rack (x=22..340)
	const float sx0 = 22.0f, sx1 = 340.0f;
	float sy = 68.0f + s_opt_header_h;
	auto makeStepperRow = [&](float y, PHudButton &dec, PHudButton &label, PHudButton &inc) {
		dec = make_shared<HudClickButton>(FRect(sx0, y, sx0 + 36.0f, y + 28.0f));
		dec->setLabel("-");
		dec->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
		label = make_shared<HudButton>(FRect(sx0 + 42.0f, y, sx1 - 42.0f, y + 28.0f));
		inc = make_shared<HudClickButton>(FRect(sx1 - 36.0f, y, sx1, y + 28.0f));
		inc->setLabel("+");
		inc->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
		attach(dec);
		attach(label);
		attach(inc);
	};
	auto makeVolumeRow = [&](float y, const char *title, const float *value_ptr, PHudButton &dec,
							 PHudButton &label, PHudButton &inc) {
		dec = make_shared<HudClickButton>(FRect(sx0, y, sx0 + 36.0f, y + 28.0f));
		dec->setLabel("-");
		dec->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
		label = make_shared<HudVolumeSlider>(FRect(sx0 + 42.0f, y, sx1 - 42.0f, y + 28.0f), title,
											 value_ptr);
		inc = make_shared<HudClickButton>(FRect(sx1 - 36.0f, y, sx1, y + 28.0f));
		inc->setLabel("+");
		inc->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
		attach(dec);
		attach(label);
		attach(inc);
	};

	makeVolumeRow(sy, "Master", &m_pending_config.master_volume, m_master_dec, m_master_label,
				  m_master_inc);
	sy += 40.0f;
	makeVolumeRow(sy, "SFX", &m_pending_config.sfx_volume, m_sfx_dec, m_sfx_label, m_sfx_inc);
	sy += 40.0f;
	makeVolumeRow(sy, "Voice", &m_pending_config.voice_volume, m_voice_dec, m_voice_label,
				  m_voice_inc);
	sy += 40.0f;
	makeVolumeRow(sy, "Music", &m_pending_config.music_volume, m_music_dec, m_music_label,
				  m_music_inc);
	sy += 40.0f;
	makeVolumeRow(sy, "Movies", &m_pending_config.movies_volume, m_movies_dec, m_movies_label,
				  m_movies_inc);
	sy += 40.0f;
	makeVolumeRow(sy, "Ambient", &m_pending_config.ambient_volume, m_ambient_dec, m_ambient_label,
				  m_ambient_inc);

	// Display tab: Gamma, Scroll Speed, Tooltips + compact Keybind selector (x=22..340)
	makeStepperRow(68.0f + s_opt_header_h, m_gamma_dec, m_gamma_label, m_gamma_inc);
	makeStepperRow(106.0f + s_opt_header_h, m_scroll_dec, m_scroll_label, m_scroll_inc);

	m_btn_tooltips =
		make_shared<HudClickButton>(FRect(sx0, 144.0f + s_opt_header_h, sx1, 174.0f + s_opt_header_h));
	m_btn_tooltips->setRetailTextures(nullptr, "btn/gbar_std_up", "btn/gbar_std_dn", false);
	attach(m_btn_tooltips);

	m_kb_prev =
		make_shared<HudClickButton>(FRect(sx0, 194.0f + s_opt_header_h, sx0 + 36.0f, 222.0f + s_opt_header_h));
	m_kb_prev->setLabel("<");
	m_kb_label = make_shared<HudClickButton>(
		FRect(sx0 + 42.0f, 194.0f + s_opt_header_h, sx1 - 42.0f, 222.0f + s_opt_header_h));
	m_kb_next =
		make_shared<HudClickButton>(FRect(sx1 - 36.0f, 194.0f + s_opt_header_h, sx1, 222.0f + s_opt_header_h));
	m_kb_next->setLabel(">");
	attach(m_kb_prev);
	attach(m_kb_label);
	attach(m_kb_next);

	const float half_w = (sx1 - sx0 - 6.0f) * 0.5f;
	m_kb_rebind =
		make_shared<HudClickButton>(FRect(sx0, 230.0f + s_opt_header_h, sx0 + half_w, 258.0f + s_opt_header_h));
	m_kb_rebind->setLabel("Rebind Key");
	m_kb_reset = make_shared<HudClickButton>(
		FRect(sx0 + half_w + 6.0f, 230.0f + s_opt_header_h, sx1, 258.0f + s_opt_header_h));
	m_kb_reset->setLabel("Reset Keybinds");
	attach(m_kb_rebind);
	attach(m_kb_reset);

	// Shared BACK button at bottom of quick_keys sub-page
	float back_y = rect().height() - 52.0f;
	m_btn_back = make_shared<HudClickButton>(
		FRect(float2(bar_x, back_y), float2(bar_x + s_menu_bar_size.x, back_y + 36.0f)));
	m_btn_back->setLabel("BACK");
	m_btn_back->setRetailTextures("btn/big/7", "btn/big/Up", "btn/big/Dn", true);
	attach(m_btn_back);

	refreshOptionLabels();
	refreshKeybindLabel();
	rebuildQuickKeys();
	updatePageVisibility();
}

void HudOptions::setVisible(bool is_visible, bool animate) {
	if(!is_visible && m_options_session_active) {
		// Closing options without clicking DONE reverts pending changes
		m_pending_config = m_initial_config;
		applyAudioPreview(m_initial_config);
		m_options_session_active = false;
	}
	if(is_visible && !this->isVisible())
		setPage(Page::menu);
	HudLayer::setVisible(is_visible, animate);
}

void HudOptions::setPage(Page page) {
	if(page == Page::options && !m_options_session_active) {
		m_initial_config = Config("game");
		m_pending_config = m_initial_config;
		m_options_session_active = true;
		refreshOptionLabels();
		refreshKeybindLabel();
	}
	if(page == Page::quick_keys)
		rebuildQuickKeys();

	m_page = page;
	m_awaiting_keybind = false;
	setTitle("");
	setRect(page == Page::options ? m_options_rect : m_menu_rect);
	if(page == Page::options) {
		setBackTexture(nullptr);
	} else {
		setBackTexture("back/Menu");
	}
	updatePageVisibility();
}

void HudOptions::updatePageVisibility() {
	bool is_menu = (m_page == Page::menu);
	bool is_opts = (m_page == Page::options);
	bool is_game_tab = is_opts && (m_opt_tab == 0);
	bool is_disp_tab = is_opts && (m_opt_tab == 1);
	bool is_sound_tab = is_opts && (m_opt_tab == 2);
	bool is_mp = (m_world && m_world->mode() != game::World::Mode::single_player);

	for(auto &b : {m_btn_quick_keys, m_btn_save_game, m_btn_load_game, m_btn_options,
				   m_btn_exit_main, m_btn_done}) {
		if(b)
			b->setVisible(is_menu, false);
	}
	if(m_btn_save_game)
		m_btn_save_game->setGreyed(is_mp, false);
	if(m_btn_load_game)
		m_btn_load_game->setGreyed(is_mp, false);
	for(auto &b : {m_tab_game, m_tab_display, m_tab_sound, m_btn_opt_default, m_btn_opt_done,
				   m_btn_opt_cancel}) {
		if(b)
			b->setVisible(is_opts, false);
	}
	if(m_tab_game)
		m_tab_game->setEnabled(is_game_tab);
	if(m_tab_display)
		m_tab_display->setEnabled(is_disp_tab);
	if(m_tab_sound)
		m_tab_sound->setEnabled(is_sound_tab);

	for(auto &b : {m_btn_difficulty, m_btn_message_flow, m_btn_language_filter,
				   m_btn_violence_level, m_btn_run_mode, m_btn_formations, m_btn_turn_based,
				   m_btn_fast_turn_based}) {
		if(b)
			b->setVisible(is_game_tab, false);
	}

	for(auto &b : {m_gamma_dec, m_gamma_label, m_gamma_inc, m_scroll_dec, m_scroll_label,
				   m_scroll_inc, m_btn_tooltips, m_kb_prev, m_kb_label, m_kb_next, m_kb_rebind,
				   m_kb_reset}) {
		if(b)
			b->setVisible(is_disp_tab, false);
	}

	for(auto &b : {m_master_dec, m_master_label, m_master_inc, m_sfx_dec, m_sfx_label, m_sfx_inc,
				   m_voice_dec, m_voice_label, m_voice_inc, m_music_dec, m_music_label, m_music_inc,
				   m_movies_dec, m_movies_label, m_movies_inc, m_ambient_dec, m_ambient_label,
				   m_ambient_inc}) {
		if(b)
			b->setVisible(is_sound_tab, false);
	}

	if(m_btn_back)
		m_btn_back->setVisible(m_page == Page::quick_keys, false);
}

void HudOptions::applyAudioPreview(const Config &cfg) {
	float master = clamp(cfg.master_volume, 0.0f, 1.0f);
	audio::setSfxVolume(clamp(cfg.sfx_volume * master, 0.0f, 1.0f));
	audio::setMusicVolume(clamp(cfg.music_volume * master, 0.0f, 1.0f));
	audio::setVoiceVolume(clamp(cfg.voice_volume * master, 0.0f, 1.0f));
	audio::setAmbientVolume(clamp(cfg.ambient_volume * master, 0.0f, 1.0f));
	audio::setMoviesVolume(clamp(cfg.movies_volume * master, 0.0f, 1.0f));
}

// Retail QUICK KEYS page = locale/gui/help.txt (catalogue 4d.4); falls back to the keys.cfg table
void HudOptions::rebuildQuickKeys() {
	m_quick_keys_lines.clear();
	m_quick_keys_scroll = 0;

	auto addEntry = [&](string key, string desc) {
		// wrap long descriptions to fit the CRT description column
		const int wrap = 22;
		bool first = true;
		while(!desc.empty()) {
			string part = desc;
			if((int)desc.size() > wrap) {
				int cut = wrap;
				while(cut > 0 && desc[cut] != ' ')
					cut--;
				if(cut <= 0)
					cut = wrap;
				part = desc.substr(0, cut);
				desc = desc.substr(min((int)desc.size(), cut + 1));
			} else {
				desc.clear();
			}
			m_quick_keys_lines.push_back((first ? key : string()) + "\t" + part);
			first = false;
		}
	};

	std::ifstream file("data/locale/gui/help.txt", std::ios::binary);
	if(file) {
		string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		std::istringstream lines(text);
		string line;
		while(std::getline(lines, line)) {
			while(!line.empty() && (line.back() == '\r' || line.back() == ' '))
				line.pop_back();
			if(line.empty())
				continue;
			auto colon = line.find(": ");
			if(colon == string::npos) {
				if(!m_quick_keys_lines.empty())
					m_quick_keys_lines.push_back("");
				m_quick_keys_lines.push_back("#" + line);
			} else {
				addEntry(line.substr(0, colon), line.substr(colon + 2));
			}
		}
	}
	if(m_quick_keys_lines.empty()) {
		for(auto &b : retail_keys::bindings())
			addEntry(retail_keys::keyLabel(b.function), b.function);
	}
}

void HudOptions::onDraw(Canvas2D &out) const {
	FRect r = rect();
	float a = alpha();
	if(m_page != Page::options) {
		HudLayer::onDraw(out);
		// Draw title centered inside the top riveted nameplate of back/Menu.zar (316x416)
		const auto &tfont = res::getFont("transformers_20");
		const char *plate_title = m_page == Page::menu ? "MENU" : "QUICK KEYS";
		FRect plate_rect(r.x() + 72.0f, r.y() + 12.0f, r.ex() - 72.0f, r.y() + 44.0f);
		tfont.draw(out, plate_rect,
				   {Color(255, 200, 0, (int)(255 * a)), Color(0, 0, 0, (int)(255 * a)),
					HAlign::center, VAlign::center},
				   plate_title);
	} else {
		// Retail 3-part options frame:
		//   top header strip (y = 0..38): back/options_top
		//   body (y = 38..h-40): back/options_game / back/options_display / back/options_sound
		//   bottom footer strip (y = h-40..h): back/options_bot
		FRect header(r.x(), r.y(), r.ex(), r.y() + s_opt_header_h);
		FRect body(r.x(), r.y() + s_opt_header_h, r.ex(), r.ey() - s_opt_footer_h);
		FRect footer(r.x(), r.ey() - s_opt_footer_h, r.ex(), r.ey());

		const char *tex_name = m_opt_tab == 1 ? "back/options_display" :
							   m_opt_tab == 2 ? "back/options_sound" :
												"back/options_game";
		if(auto body_tex = res::getGuiTexture(tex_name)) {
			out.setMaterial({body_tex, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(body);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(body, FColor(0.03f, 0.05f, 0.03f, 0.28f * a));
		} else {
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(body, FColor(0.08f, 0.09f, 0.08f, 0.94f * a));
		}

		if(auto top_tex = res::getGuiTexture("back/options_top")) {
			out.setMaterial({top_tex, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(header);
		} else {
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(header, FColor(0.11f, 0.12f, 0.10f, 0.96f * a));
			out.addFilledRect(FRect(header.x() + 1.0f, header.y() + 1.0f, header.ex() - 1.0f,
									header.y() + 2.5f),
							  FColor(0.28f, 0.27f, 0.22f, 0.70f * a));
			out.addFilledRect(FRect(header.x(), header.ey() - 2.0f, header.ex(), header.ey()),
							  FColor(0.04f, 0.04f, 0.03f, 0.95f * a));
			out.addFilledRect(FRect(header.x(), header.ey() - 1.0f, header.ex(), header.ey()),
							  FColor(0.45f, 0.38f, 0.26f, 0.85f * a));
		}

		if(auto bot_tex = res::getGuiTexture("back/options_bot")) {
			out.setMaterial({bot_tex, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(footer);
		} else {
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(footer, FColor(0.11f, 0.12f, 0.10f, 0.96f * a));
			out.addFilledRect(FRect(footer.x(), footer.y(), footer.ex(), footer.y() + 1.5f),
							  FColor(0.45f, 0.38f, 0.26f, 0.85f * a));
		}

		// Outer frame border
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addRect(r, FColor(0.45f, 0.38f, 0.26f, 0.95f * a));
		out.setMaterial({});

		const auto &tfont = res::getFont("transformers_20");
		const char *opt_title = m_opt_tab == 1 ? "DISPLAY OPTIONS" :
								m_opt_tab == 2 ? "SOUND OPTIONS" :
												 "GAME OPTIONS";
		FRect title_rect(r.ex() - 284.0f, r.y() + 4.0f, r.ex() - 54.0f,
						 r.y() + s_opt_header_h - 2.0f);
		tfont.draw(out, title_rect,
				   {Color(255, 200, 0, (int)(255 * a)), Color(0, 0, 0, (int)(255 * a)),
					HAlign::right, VAlign::center},
				   opt_title);

		// Display tab: crisp green CRT preview readouts inside the two right-hand monitor bays (x=376..608)
		if(m_opt_tab == 1) {
			const Font &cfont = res::getFont("liberation_16");
			Color crt_hi(160, 255, 165, (u8)(255 * a));
			Color crt_fg(125, 240, 135, (u8)(255 * a));
			Color crt_sh(0, 0, 0, (u8)(255 * a));

			// Upper CRT: Gamma brightness gradient + "GAMMA: XX%"
			FRect crt_top(r.x() + 376.0f, body.y() + 38.0f, r.x() + 608.0f, body.y() + 178.0f);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(crt_top, FColor(0.02f, 0.06f, 0.02f, 0.92f * a));
			out.addRect(crt_top, FColor(0.24f, 0.72f, 0.28f, 0.90f * a));
			out.addRect(crt_top.inset(float2(2.0f, 2.0f)), FColor(0.12f, 0.36f, 0.14f, 0.65f * a));

			float gamma_val = clamp(m_pending_config.gamma, 0.5f, 2.0f);
			FRect grad_box(crt_top.x() + 12.0f, crt_top.y() + 34.0f, crt_top.ex() - 12.0f,
						   crt_top.y() + 92.0f);
			out.addFilledRect(grad_box, FColor(0.01f, 0.02f, 0.01f, 0.96f * a));
			const int steps = 12;
			float sw_w = (grad_box.width() - 4.0f) / float(steps);
			for(int i = 0; i < steps; i++) {
				float t = float(i + 1) / float(steps);
				float lum = clamp(std::pow(t, 1.0f / gamma_val), 0.04f, 1.0f);
				FRect sw(grad_box.x() + 2.0f + sw_w * float(i), grad_box.y() + 2.0f,
						 grad_box.x() + 2.0f + sw_w * float(i + 1) - 1.0f, grad_box.ey() - 2.0f);
				out.addFilledRect(sw, FColor(0.18f * lum, 0.95f * lum, 0.24f * lum, 0.96f * a));
			}
			out.addRect(grad_box, FColor(0.26f, 0.76f, 0.30f, 0.85f * a));
			out.setMaterial({});

			cfont.draw(out, FRect(crt_top.x() + 10.0f, crt_top.y() + 8.0f, crt_top.ex() - 10.0f,
								  crt_top.y() + 28.0f),
					   {crt_hi, crt_sh, HAlign::center, VAlign::center}, "GAMMA CALIBRATION");
			cfont.draw(out, FRect(crt_top.x() + 10.0f, grad_box.ey() + 10.0f, crt_top.ex() - 10.0f,
								  crt_top.ey() - 8.0f),
					   {crt_fg, crt_sh, HAlign::center, VAlign::center},
					   stdFormat("GAMMA: %d%%", (int)std::lround(gamma_val * 100.0f)));

			// Lower CRT: Scroll Speed, Tooltips & Keybinds status
			FRect crt_bot(r.x() + 376.0f, body.y() + 206.0f, r.x() + 608.0f, body.y() + 346.0f);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(crt_bot, FColor(0.02f, 0.06f, 0.02f, 0.92f * a));
			out.addRect(crt_bot, FColor(0.24f, 0.72f, 0.28f, 0.90f * a));
			out.addRect(crt_bot.inset(float2(2.0f, 2.0f)), FColor(0.12f, 0.36f, 0.14f, 0.65f * a));

			// Mini scroll-speed indicator bar
			float scroll_norm = clamp((m_pending_config.scroll_speed - 0.3f) / 2.2f, 0.0f, 1.0f);
			FRect sbar(crt_bot.x() + 14.0f, crt_bot.y() + 56.0f, crt_bot.ex() - 14.0f,
					   crt_bot.y() + 66.0f);
			out.addFilledRect(sbar, FColor(0.01f, 0.03f, 0.01f, 0.96f * a));
			out.addRect(sbar, FColor(0.20f, 0.58f, 0.24f, 0.85f * a));
			float sfill = floor((sbar.width() - 2.0f) * scroll_norm);
			if(sfill >= 1.0f)
				out.addFilledRect(FRect(sbar.x() + 1.0f, sbar.y() + 1.0f, sbar.x() + 1.0f + sfill,
										sbar.ey() - 1.0f),
								  FColor(0.22f, 0.86f, 0.28f, 0.95f * a));
			out.setMaterial({});

			cfont.draw(out, FRect(crt_bot.x() + 10.0f, crt_bot.y() + 8.0f, crt_bot.ex() - 10.0f,
								  crt_bot.y() + 28.0f),
					   {crt_hi, crt_sh, HAlign::center, VAlign::center}, "DISPLAY STATUS");
			cfont.draw(out, float2(crt_bot.x() + 14.0f, crt_bot.y() + 34.0f), {crt_fg, crt_sh},
					   stdFormat("SCROLL: %d%%",
								 (int)std::lround(m_pending_config.scroll_speed * 100.0f)));
			cfont.draw(out, float2(crt_bot.x() + 14.0f, crt_bot.y() + 78.0f), {crt_fg, crt_sh},
					   stdFormat("TOOLTIPS: %s", m_pending_config.show_tooltips ? "ON" : "OFF"));
			cfont.draw(out, float2(crt_bot.x() + 14.0f, crt_bot.y() + 104.0f), {crt_hi, crt_sh},
					   "KEYBINDS ACTIVE");
		}
	}

	if(m_page == Page::quick_keys) {
		const auto &font = res::getFont("liberation_16");
		FRect crt(r.x() + 16.0f, r.y() + 58.0f, r.ex() - 16.0f, r.ey() - 58.0f);
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(crt, FColor(0.02f, 0.06f, 0.02f, 0.90f * alpha()));
		out.addRect(crt, FColor(0.24f, 0.60f, 0.24f, 0.90f * alpha()));

		float y = crt.y() + 6.0f;
		Color green(140, 245, 140, (u8)(255 * alpha()));
		Color yellow(255, 200, 0, (u8)(255 * alpha()));
		Color shadow(0, 0, 0, (u8)(255 * alpha()));
		for(int i = max(0, m_quick_keys_scroll); i < (int)m_quick_keys_lines.size(); i++) {
			const string &line = m_quick_keys_lines[i];
			if(y + 16.0f > crt.ey() - 4.0f)
				break;
			if(!line.empty() && line[0] == '#') {
				font.draw(out, float2(crt.x() + 8.0f, y), {yellow, shadow}, line.substr(1));
			} else if(auto tab = line.find('\t'); tab != string::npos) {
				font.draw(out, float2(crt.x() + 8.0f, y), {green, shadow}, line.substr(0, tab));
				font.draw(out, float2(crt.x() + 104.0f, y), {green, shadow}, line.substr(tab + 1));
			}
			y += 18.0f;
		}
		out.setMaterial({});
	}
}

void HudOptions::refreshOptionLabels() {
	const Config &cfg = m_pending_config;

	// Game tab: 8 switches
	static const char *s_diff_names[4] = {"Easy", "Normal", "Hard", "Insane"};
	static const char *s_msg_names[4] = {"Very Little", "Few", "Default", "All"};
	static const char *s_viol_names[4] = {"None", "Minimal", "Normal", "Max Blood"};
	static const char *s_run_names[3] = {"Always Walk", "Smart Run", "Always Run"};
	static const char *s_tb_names[3] = {"Off (CTB)", "Individual", "Squad"};

	// Retail rotary dials (option i of plate idx sits at W / N / E / SE of the knob)
	const PHudButton *plates[8] = {&m_btn_difficulty, &m_btn_message_flow, &m_btn_language_filter,
								   &m_btn_violence_level, &m_btn_run_mode, &m_btn_formations,
								   &m_btn_turn_based, &m_btn_fast_turn_based};
	const int values[8] = {cfg.difficulty,		 cfg.message_flow,		 cfg.language_filter ? 1 : 0,
						   cfg.violence_level, cfg.run_mode,			 cfg.formations_on ? 1 : 0,
						   cfg.turn_based_mode, cfg.fast_turn_based ? 1 : 0};
	for(int i = 0; i < 8; i++) {
		auto def = retailGameOptionDial(i);
		setDial(*plates[i], def.title.c_str(), std::move(def.options), values[i]);
	}

	if(m_btn_difficulty)
		m_btn_difficulty->setLabel(
			stdFormat("DIFFICULTY: %s", s_diff_names[clamp(cfg.difficulty, 0, 3)]));
	if(m_btn_message_flow)
		m_btn_message_flow->setLabel(
			stdFormat("MESSAGE FLOW: %s", s_msg_names[clamp(cfg.message_flow, 0, 3)]));
	if(m_btn_language_filter)
		m_btn_language_filter->setLabel(
			stdFormat("LANGUAGE FILTER: %s", cfg.language_filter ? "On" : "Off"));
	if(m_btn_violence_level)
		m_btn_violence_level->setLabel(
			stdFormat("VIOLENCE LEVEL: %s", s_viol_names[clamp(cfg.violence_level, 0, 3)]));

	if(m_btn_run_mode)
		m_btn_run_mode->setLabel(
			stdFormat("RUN MODE: %s", s_run_names[clamp(cfg.run_mode, 0, 2)]));
	if(m_btn_formations)
		m_btn_formations->setLabel(
			stdFormat("FORMATIONS: %s", cfg.formations_on ? "On" : "Off"));
	if(m_btn_turn_based)
		m_btn_turn_based->setLabel(
			stdFormat("TURN BASED: %s", s_tb_names[clamp(cfg.turn_based_mode, 0, 2)]));
	if(m_btn_fast_turn_based)
		m_btn_fast_turn_based->setLabel(
			stdFormat("FAST TURN BASED: %s", cfg.fast_turn_based ? "On" : "Off"));

	// Display tab
	if(m_gamma_label)
		m_gamma_label->setLabel(stdFormat("Gamma: %.2f", cfg.gamma));
	if(m_scroll_label)
		m_scroll_label->setLabel(
			stdFormat("Scroll Speed: %d%%", (int)std::lround(cfg.scroll_speed * 100.0f)));
	if(m_btn_tooltips)
		m_btn_tooltips->setLabel(stdFormat("TOOLTIPS: %s", cfg.show_tooltips ? "On" : "Off"));

	// Sound tab: 6 volumes
	if(m_master_label)
		m_master_label->setLabel(
			stdFormat("Master: %d%%", (int)std::lround(cfg.master_volume * 100.0f)));
	if(m_sfx_label)
		m_sfx_label->setLabel(stdFormat("SFX: %d%%", (int)std::lround(cfg.sfx_volume * 100.0f)));
	if(m_voice_label)
		m_voice_label->setLabel(
			stdFormat("Voice: %d%%", (int)std::lround(cfg.voice_volume * 100.0f)));
	if(m_music_label)
		m_music_label->setLabel(
			stdFormat("Music: %d%%", (int)std::lround(cfg.music_volume * 100.0f)));
	if(m_movies_label)
		m_movies_label->setLabel(
			stdFormat("Movies: %d%%", (int)std::lround(cfg.movies_volume * 100.0f)));
	if(m_ambient_label)
		m_ambient_label->setLabel(
			stdFormat("Ambient: %d%%", (int)std::lround(cfg.ambient_volume * 100.0f)));
}

void HudOptions::refreshKeybindLabel() {
	int idx = clamp(m_selected_action, 0, s_tactical_action_count - 1);
	const auto &def = s_tactical_actions[idx];
	int cur_key = m_pending_config.keyForAction(def.action, def.default_key);
	if(m_kb_label) {
		if(m_awaiting_keybind)
			m_kb_label->setLabel(stdFormat("%s: [Press Key]", def.display_name));
		else
			m_kb_label->setLabel(
				stdFormat("%s: [%s]", def.display_name, formatKeyName(cur_key).c_str()));
	}
	if(m_kb_rebind)
		m_kb_rebind->setLabel(m_awaiting_keybind ?
								  stdFormat("%s [ESC]", locale::get("genericGui_cancel", "CANCEL")) :
								  "Rebind Key");
}

bool HudOptions::onInput(const InputEvent &event) {
	if(m_page == Page::quick_keys && isVisible()) {
		int page = 14, max_scroll = max(0, (int)m_quick_keys_lines.size() - page);
		int delta = 0;
		if(event.isMouseOverEvent() && event.mouseWheel() != 0)
			delta = event.mouseWheel() > 0 ? -3 : 3;
		else if(event.keyDown(InputKey::pageup) || event.keyDown(InputKey::up))
			delta = event.keyDown(InputKey::up) ? -1 : -page;
		else if(event.keyDown(InputKey::pagedown) || event.keyDown(InputKey::down))
			delta = event.keyDown(InputKey::down) ? 1 : page;
		if(delta) {
			m_quick_keys_scroll = clamp(m_quick_keys_scroll + delta, 0, max_scroll);
			return true;
		}
	}
	if(m_awaiting_keybind && isVisible() && event.type() == InputEventType::key_down) {
		int key = event.key();
		if(key == InputKey::esc) {
			m_awaiting_keybind = false;
			refreshKeybindLabel();
			return true;
		}
		if(key == InputKey::lshift || key == InputKey::rshift || key == InputKey::lctrl ||
		   key == InputKey::rctrl || key == InputKey::lalt || key == InputKey::ralt) {
			playSound(HudSound::error);
			return true;
		}
		if(key >= 'A' && key <= 'Z')
			key = key - 'A' + 'a';
		if(key > 0) {
			int idx = clamp(m_selected_action, 0, s_tactical_action_count - 1);
			const auto &target_def = s_tactical_actions[idx];
			int prev_key = m_pending_config.keyForAction(target_def.action, target_def.default_key);
			for(int i = 0; i < s_tactical_action_count; i++) {
				if(i == idx)
					continue;
				const auto &other = s_tactical_actions[i];
				if(m_pending_config.keyForAction(other.action, other.default_key) == key)
					m_pending_config.keybinds[other.action] = prev_key;
			}
			m_pending_config.keybinds[target_def.action] = key;
			m_awaiting_keybind = false;
			refreshKeybindLabel();
			playSound(HudSound::button);
			return true;
		}
	}
	return false;
}

bool HudOptions::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::button_clicked) {
		if(event.source == m_btn_quick_keys) {
			setPage(Page::quick_keys);
			return true;
		} else if(event.source == m_btn_save_game) {
			bool is_mp = (m_world && m_world->mode() != game::World::Mode::single_player);
			if(is_mp)
				return true;
			handleEvent(HudEvent::save_game, 0);
			handleEvent(HudEvent::layer_changed, layer_none);
			return true;
		} else if(event.source == m_btn_load_game) {
			bool is_mp = (m_world && m_world->mode() != game::World::Mode::single_player);
			if(is_mp)
				return true;
			handleEvent(HudEvent::load_game, 0);
			handleEvent(HudEvent::layer_changed, layer_none);
			return true;
		} else if(event.source == m_btn_options) {
			setPage(Page::options);
			return true;
		} else if(event.source == m_btn_exit_main) {
			handleEvent(HudEvent::exit, 0);
			return true;
		} else if(event.source == m_btn_done) {
			handleEvent(HudEvent::layer_changed, layer_none);
			return true;
		} else if(event.source == m_btn_back) {
			setPage(Page::menu);
			return true;
		} else if(event.source == m_btn_opt_done) {
			m_pending_config.save();
			// Retail game.difficulty is a live game option, not fixed at campaign start
			game::SinglePlayerMode::campaignState().difficulty =
				static_cast<game::Difficulty>(clamp(m_pending_config.difficulty, 0, 3));
			applyAudioPreview(m_pending_config);
			s_keybind_revision++;
			m_options_session_active = false;
			setPage(Page::menu);
			return true;
		} else if(event.source == m_btn_opt_cancel) {
			m_pending_config = m_initial_config;
			applyAudioPreview(m_initial_config);
			m_options_session_active = false;
			setPage(Page::menu);
			return true;
		} else if(event.source == m_tab_game) {
			m_opt_tab = 0;
			setPage(Page::options);
			return true;
		} else if(event.source == m_tab_display) {
			m_opt_tab = 1;
			setPage(Page::options);
			return true;
		} else if(event.source == m_tab_sound) {
			m_opt_tab = 2;
			setPage(Page::options);
			return true;
		}

		// Game tab: 8 switches (in-memory on m_pending_config)
		if(event.source == m_btn_difficulty) {
			m_pending_config.difficulty = (m_pending_config.difficulty + 1) % 4;
			refreshOptionLabels();
			return true;
		} else if(event.source == m_btn_message_flow) {
			m_pending_config.message_flow = (m_pending_config.message_flow + 1) % 4;
			refreshOptionLabels();
			return true;
		} else if(event.source == m_btn_language_filter) {
			m_pending_config.language_filter = !m_pending_config.language_filter;
			refreshOptionLabels();
			return true;
		} else if(event.source == m_btn_violence_level) {
			m_pending_config.violence_level = (m_pending_config.violence_level + 1) % 4;
			refreshOptionLabels();
			return true;
		} else if(event.source == m_btn_run_mode) {
			m_pending_config.run_mode = (m_pending_config.run_mode + 1) % 3;
			refreshOptionLabels();
			return true;
		} else if(event.source == m_btn_formations) {
			m_pending_config.formations_on = !m_pending_config.formations_on;
			refreshOptionLabels();
			return true;
		} else if(event.source == m_btn_turn_based) {
			m_pending_config.turn_based_mode = (m_pending_config.turn_based_mode + 1) % 3;
			refreshOptionLabels();
			return true;
		} else if(event.source == m_btn_fast_turn_based) {
			m_pending_config.fast_turn_based = !m_pending_config.fast_turn_based;
			refreshOptionLabels();
			return true;
		} else if(event.source == m_btn_opt_default) {
			m_pending_config.difficulty = 1;
			m_pending_config.run_mode = 1;
			m_pending_config.message_flow = 2;
			m_pending_config.formations_on = true;
			m_pending_config.language_filter = false;
			m_pending_config.turn_based_mode = 0;
			m_pending_config.violence_level = 2;
			m_pending_config.fast_turn_based = false;
			m_pending_config.gamma = 1.0f;
			m_pending_config.scroll_speed = 1.0f;
			m_pending_config.show_tooltips = true;
			m_pending_config.master_volume = 1.0f;
			m_pending_config.sfx_volume = 0.8f;
			m_pending_config.music_volume = 0.55f;
			m_pending_config.voice_volume = 1.0f;
			m_pending_config.ambient_volume = 0.8f;
			m_pending_config.movies_volume = 0.8f;
			m_pending_config.keybinds.clear();
			applyAudioPreview(m_pending_config);
			refreshOptionLabels();
			refreshKeybindLabel();
			return true;
		}

		// Display tab controls
		if(event.source == m_gamma_dec || event.source == m_gamma_inc) {
			float delta = (event.source == m_gamma_inc) ? 0.1f : -0.1f;
			m_pending_config.gamma = clamp(m_pending_config.gamma + delta, 0.5f, 2.0f);
			refreshOptionLabels();
			return true;
		} else if(event.source == m_scroll_dec || event.source == m_scroll_inc) {
			float delta = (event.source == m_scroll_inc) ? 0.1f : -0.1f;
			m_pending_config.scroll_speed = clamp(m_pending_config.scroll_speed + delta, 0.3f, 2.5f);
			refreshOptionLabels();
			return true;
		} else if(event.source == m_btn_tooltips) {
			m_pending_config.show_tooltips = !m_pending_config.show_tooltips;
			refreshOptionLabels();
			return true;
		} else if(event.source == m_kb_prev) {
			m_awaiting_keybind = false;
			m_selected_action =
				(m_selected_action + s_tactical_action_count - 1) % s_tactical_action_count;
			refreshKeybindLabel();
			return true;
		} else if(event.source == m_kb_next) {
			m_awaiting_keybind = false;
			m_selected_action = (m_selected_action + 1) % s_tactical_action_count;
			refreshKeybindLabel();
			return true;
		} else if(event.source == m_kb_label || event.source == m_kb_rebind) {
			m_awaiting_keybind = !m_awaiting_keybind;
			refreshKeybindLabel();
			return true;
		} else if(event.source == m_kb_reset) {
			m_awaiting_keybind = false;
			m_pending_config.keybinds.clear();
			refreshKeybindLabel();
			return true;
		}

		// Sound tab: 6 volume rows (preview in memory, saved only on DONE)
		auto adjustVol = [&](float &field, float delta) {
			field = clamp(field + delta, 0.0f, 1.0f);
			applyAudioPreview(m_pending_config);
			refreshOptionLabels();
		};
		if(event.source == m_master_dec || event.source == m_master_inc) {
			adjustVol(m_pending_config.master_volume, event.source == m_master_inc ? 0.1f : -0.1f);
			return true;
		} else if(event.source == m_sfx_dec || event.source == m_sfx_inc) {
			adjustVol(m_pending_config.sfx_volume, event.source == m_sfx_inc ? 0.1f : -0.1f);
			return true;
		} else if(event.source == m_voice_dec || event.source == m_voice_inc) {
			adjustVol(m_pending_config.voice_volume, event.source == m_voice_inc ? 0.1f : -0.1f);
			return true;
		} else if(event.source == m_music_dec || event.source == m_music_inc) {
			adjustVol(m_pending_config.music_volume, event.source == m_music_inc ? 0.1f : -0.1f);
			return true;
		} else if(event.source == m_movies_dec || event.source == m_movies_inc) {
			adjustVol(m_pending_config.movies_volume, event.source == m_movies_inc ? 0.1f : -0.1f);
			return true;
		} else if(event.source == m_ambient_dec || event.source == m_ambient_inc) {
			adjustVol(m_pending_config.ambient_volume, event.source == m_ambient_inc ? 0.1f : -0.1f);
			return true;
		}
	}
	return false;
}

}
