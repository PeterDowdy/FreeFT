// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/world.h"

#include "audio/device.h"
#include "game/single_player_mode.h"
#include "hud/multi_player_menu.h"
#include "io/game_loop.h"
#include "io/main_menu_loop.h"
#include "net/client.h"
#include "net/server.h"
#include "res_manager.h"
#include "sys/config.h"
#include "sys/gfx_device.h"
#include "sys/locale.h"
#include "ui/button.h"
#include "ui/edit_box.h"
#include "ui/file_dialog.h"
#include "ui/image_button.h"
#include "ui/message_box.h"
#include "ui/text_box.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fwk/io/file_system.h>
#include <fwk/sys/input.h>
#include <fwk/vulkan/vulkan_window.h>

using namespace ui;
using namespace game;

namespace game {
void setPendingMpSquad(int preferred_team, const vector<CustomSoldierDef> &squad);
void clearPendingMpSquad();
}

namespace io {

static const float s_transition_length = 0.7f;

static PImageButton makeButton(const int2 &pos, const char *title, int id = 0) {
	char back_name[256];
	snprintf(back_name, sizeof(back_name), "btn/big/%d", rand() % 10 + 1);

	const char *font = (title && strlen(title) >= 14) ? "transformers_20" : "transformers_30";
	ImageButtonProto proto(back_name, "btn/big/Up", "btn/big/Dn", font,
						   FRect(0.20f, 0.05f, 0.98f, 0.95f));
	proto.sound_name = "butn_bigred";
	return make_shared<ImageButton>(pos, std::move(proto), title, ImageButton::mode_normal, id);
}

namespace {

const char *difficultyName(int difficulty) {
	switch(clamp(difficulty, 0, 3)) {
	case 0:
		return "Easy";
	case 2:
		return "Hard";
	case 3:
		return "Insane";
	default:
		return "Normal";
	}
}

const char *runModeName(int mode) {
	switch(clamp(mode, 0, 2)) {
	case 0:
		return "Always Walk";
	case 2:
		return "Always Run";
	default:
		return "Smart Run";
	}
}

const char *messageFlowName(int flow) {
	switch(clamp(flow, 0, 3)) {
	case 0:
		return "Very Little";
	case 1:
		return "Few";
	case 3:
		return "All";
	default:
		return "Default";
	}
}

const char *turnBasedModeName(int mode) {
	switch(clamp(mode, 0, 2)) {
	case 1:
		return "Individual";
	case 2:
		return "Squad";
	default:
		return "Off";
	}
}

const char *violenceLevelName(int level) {
	switch(clamp(level, 0, 3)) {
	case 0:
		return "None";
	case 1:
		return "Minimal";
	case 3:
		return "Max Blood";
	default:
		return "Normal";
	}
}

void applyConfigAudio(const Config &cfg) {
	float master = clamp(cfg.master_volume, 0.0f, 1.0f);
	audio::setSfxVolume(clamp(cfg.sfx_volume * master, 0.0f, 1.0f));
	audio::setMusicVolume(clamp(cfg.music_volume * master, 0.0f, 1.0f));
	audio::setVoiceVolume(clamp(cfg.voice_volume * master, 0.0f, 1.0f));
	audio::setAmbientVolume(clamp(cfg.ambient_volume * master, 0.0f, 1.0f));
}

bool mapExistsInData(const string &map_name) {
	namespace fs = std::filesystem;
	std::error_code ec;
	return (fs::exists(fs::path("data/maps") / map_name, ec) &&
			fs::is_regular_file(fs::path("data/maps") / map_name, ec)) ||
		   (fs::exists(fs::path(ResManager::instance().dataPath()) / "maps" / map_name, ec) &&
			fs::is_regular_file(fs::path(ResManager::instance().dataPath()) / "maps" / map_name,
								ec));
}

class OptionsDialog : public ui::Window {
  public:
	static constexpr int s_resolutions[][2] = {
		{1280, 720}, {1280, 800}, {1600, 900}, {1920, 1080}, {1024, 768}};

	OptionsDialog(const IRect &rect, int2 res, bool fullscreen)
		: Window(rect), m_config("game"), m_initial_config(m_config), m_cur_res(res),
		  m_cur_fullscreen(fullscreen) {
		int w = width(), h = height();

		// Retail 3-tab header: Game | Display | Sound
		int tab_w = 104;
		m_tab_game = make_shared<Button>(IRect(14, 8, 14 + tab_w, 34), "Game", 100);
		m_tab_display =
			make_shared<Button>(IRect(14 + tab_w + 4, 8, 14 + tab_w * 2 + 4, 34), "Display", 101);
		m_tab_sound =
			make_shared<Button>(IRect(14 + (tab_w + 4) * 2, 8, 14 + tab_w * 3 + 8, 34), "Sound", 102);
		attach(m_tab_game);
		attach(m_tab_display);
		attach(m_tab_sound);

		// Footer buttons matching retail: DEFAULT | DONE | CANCEL
		attach(make_shared<Button>(IRect(18, h - 38, 134, h - 10), "DEFAULT", 90));
		attach(make_shared<Button>(IRect(w - 252, h - 38, w - 136, h - 10), "DONE", 0));
		attach(make_shared<Button>(IRect(w - 130, h - 38, w - 18, h - 10), "CANCEL", 91));

		rebuildTabControls();
	}

	const char *typeName() const override { return "OptionsDialog"; }

	bool onEvent(const Event &event) override {
		if(event.type == Event::button_clicked) {
			auto stepFloat = [](float v, float delta, float lo, float hi) {
				return clamp(std::round((v + delta) * 10.0f) / 10.0f, lo, hi);
			};

			if(event.value >= 100 && event.value <= 102) {
				m_tab = event.value - 100;
				rebuildTabControls();
				return true;
			}
			if(event.value == 90) { // DEFAULT (transactional: do NOT save until DONE)
				m_config.difficulty = 1;
				m_config.run_mode = 1;
				m_config.message_flow = 2;
				m_config.formations_on = true;
				m_config.language_filter = false;
				m_config.turn_based_mode = 0;
				m_config.violence_level = 2;
				m_config.fast_turn_based = false;
				m_config.gamma = 1.0f;
				m_config.scroll_speed = 1.0f;
				m_config.show_tooltips = true;
				m_config.master_volume = 1.0f;
				m_config.sfx_volume = 0.8f;
				m_config.music_volume = 0.55f;
				m_config.voice_volume = 1.0f;
				m_config.ambient_volume = 0.8f;
				m_config.movies_volume = 0.8f;
				applyAudio();
				refreshLabels();
				return true;
			}
			if(event.value == 91) { // CANCEL: revert without saving
				m_config = m_initial_config;
				applyAudio();
				close(0);
				return true;
			}
			if(event.value == 0) { // DONE: persist to disk
				applyAudio();
				m_config.save();
				close(1);
				return true;
			}

			// Game tab switches (8 retail switches)
			if(event.value == 200) {
				m_config.difficulty = (m_config.difficulty + 1) % 4;
			} else if(event.value == 201) {
				m_config.message_flow = (m_config.message_flow + 1) % 4;
			} else if(event.value == 202) {
				m_config.language_filter = !m_config.language_filter;
			} else if(event.value == 203) {
				m_config.violence_level = (m_config.violence_level + 1) % 4;
			} else if(event.value == 204) {
				m_config.run_mode = (m_config.run_mode + 1) % 3;
			} else if(event.value == 205) {
				m_config.formations_on = !m_config.formations_on;
			} else if(event.value == 206) {
				m_config.turn_based_mode = (m_config.turn_based_mode + 1) % 3;
			} else if(event.value == 207) {
				m_config.fast_turn_based = !m_config.fast_turn_based;
			}
			// Display tab controls
			else if(event.value == 300) {
				int next_idx = 0;
				for(int i = 0; i < arraySize(s_resolutions); i++) {
					if(m_config.resolution.x == s_resolutions[i][0] &&
					   m_config.resolution.y == s_resolutions[i][1]) {
						next_idx = (i + 1) % arraySize(s_resolutions);
						break;
					}
				}
				m_config.resolution = int2(s_resolutions[next_idx][0], s_resolutions[next_idx][1]);
			} else if(event.value == 301) {
				m_config.fullscreen_on = !m_config.fullscreen_on;
			} else if(event.value == 302) {
				m_config.gamma = stepFloat(m_config.gamma, -0.1f, 0.5f, 1.5f);
			} else if(event.value == 303) {
				m_config.gamma = stepFloat(m_config.gamma, 0.1f, 0.5f, 1.5f);
			} else if(event.value == 304) {
				m_config.scroll_speed = stepFloat(m_config.scroll_speed, -0.1f, 0.5f, 2.0f);
			} else if(event.value == 305) {
				m_config.scroll_speed = stepFloat(m_config.scroll_speed, 0.1f, 0.5f, 2.0f);
			} else if(event.value == 306) {
				m_config.show_tooltips = !m_config.show_tooltips;
			}
			// Sound tab sliders (6 retail channels)
			else if(event.value == 400) {
				m_config.master_volume = stepFloat(m_config.master_volume, -0.1f, 0.0f, 1.0f);
			} else if(event.value == 401) {
				m_config.master_volume = stepFloat(m_config.master_volume, 0.1f, 0.0f, 1.0f);
			} else if(event.value == 402) {
				m_config.sfx_volume = stepFloat(m_config.sfx_volume, -0.1f, 0.0f, 1.0f);
			} else if(event.value == 403) {
				m_config.sfx_volume = stepFloat(m_config.sfx_volume, 0.1f, 0.0f, 1.0f);
			} else if(event.value == 404) {
				m_config.voice_volume = stepFloat(m_config.voice_volume, -0.1f, 0.0f, 1.0f);
			} else if(event.value == 405) {
				m_config.voice_volume = stepFloat(m_config.voice_volume, 0.1f, 0.0f, 1.0f);
			} else if(event.value == 406) {
				m_config.music_volume = stepFloat(m_config.music_volume, -0.1f, 0.0f, 1.0f);
			} else if(event.value == 407) {
				m_config.music_volume = stepFloat(m_config.music_volume, 0.1f, 0.0f, 1.0f);
			} else if(event.value == 408) {
				m_config.movies_volume = stepFloat(m_config.movies_volume, -0.1f, 0.0f, 1.0f);
			} else if(event.value == 409) {
				m_config.movies_volume = stepFloat(m_config.movies_volume, 0.1f, 0.0f, 1.0f);
			} else if(event.value == 410) {
				m_config.ambient_volume = stepFloat(m_config.ambient_volume, -0.1f, 0.0f, 1.0f);
			} else if(event.value == 411) {
				m_config.ambient_volume = stepFloat(m_config.ambient_volume, 0.1f, 0.0f, 1.0f);
			}

			applyAudio();
			refreshLabels();
			return true;
		} else if(event.type == Event::escape) {
			m_config = m_initial_config;
			applyAudio();
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		constexpr float kHeaderH = 38.0f;
		FRect full_r(float2(0, 0), float2(rect().size()));
		FRect header_r(float2(0, 0), float2(float(width()), kHeaderH));
		FRect body_r(float2(0, kHeaderH), float2(rect().size()));
		const char *tex_name = m_tab == 1 ? "back/options_display" :
							   m_tab == 2 ? "back/options_sound" :
											"back/options_game";
		PVImageView back = res::getGuiTexture(tex_name);
		if(!back)
			back = res::getGuiTexture("back/options_game");
		if(back) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(body_r);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(body_r, FColor(0.02f, 0.03f, 0.02f, 0.25f));
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}

		// Dedicated dark metal top header strip (y = 0..38) for tabs and title
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(header_r, FColor(0.09f, 0.09f, 0.08f, 0.98f));
		out.addFilledRect(FRect(float2(0.0f, kHeaderH - 2.0f), float2(float(width()), kHeaderH)),
						  FColor(0.45f, 0.38f, 0.26f, 0.95f));
		out.addRect(full_r, FColor(0.45f, 0.38f, 0.26f, 0.95f));

		// Highlight active tab border
		const PButton &active_tab = m_tab == 1 ? m_tab_display :
									m_tab == 2 ? m_tab_sound :
												 m_tab_game;
		if(active_tab) {
			out.setMaterial({});
			out.addRect(FRect(active_tab->rect()), FColor(0.95f, 0.78f, 0.15f, 0.95f));
		}

		// Draw retail yellow stencil header title on the header bar
		const char *title = m_tab == 1 ? "DISPLAY OPTIONS" :
							m_tab == 2 ? "SOUND OPTIONS" :
										 "GAME OPTIONS";
		const auto &stencil = res::getFont("transformers_20");
		IRect ext = stencil.evalExtents(title);
		float tx = float(width() - ext.width() - 18);
		float ty = 9.0f;
		stencil.draw(out, float2(tx, ty), {Color(255, 200, 0), ColorId::black}, title);
	}

  private:
	void applyAudio() { applyConfigAudio(m_config); }

	void clearTabControls() {
		for(auto &w : m_tab_widgets)
			detach(w);
		m_tab_widgets.clear();
		m_diff_btn.reset();
		m_msg_flow_btn.reset();
		m_lang_filter_btn.reset();
		m_violence_btn.reset();
		m_run_mode_btn.reset();
		m_formations_btn.reset();
		m_turn_based_btn.reset();
		m_fast_tb_btn.reset();
		m_res_btn.reset();
		m_fullscreen_btn.reset();
		m_gamma_lbl.reset();
		m_scroll_lbl.reset();
		m_tooltips_btn.reset();
		m_master_lbl.reset();
		m_sfx_lbl.reset();
		m_voice_lbl.reset();
		m_music_lbl.reset();
		m_movies_lbl.reset();
		m_ambient_lbl.reset();
	}

	void addTabWidget(PWindow w) {
		attach(w);
		m_tab_widgets.push_back(std::move(w));
	}

	void rebuildTabControls() {
		clearTabControls();
		int w = width(), h = height();

		if(m_tab == 0) {
			// 8 retail switches arranged in 2 columns x 4 rows inside the riveted brown plates
			int col_w = min(242, (w - 136) / 2);
			int lx0 = max(36, w / 2 - col_w - 22);
			int lx1 = lx0 + col_w;
			int rx0 = w / 2 + 22;
			int rx1 = rx0 + col_w;
			int top_y = 108;
			int bh = 42;
			int step = max(48, min(72, (h - top_y - 48 - bh) / 3));

			m_diff_btn = make_shared<Button>(IRect(lx0, top_y + step * 0, lx1, top_y + step * 0 + bh), "", 200);
			m_msg_flow_btn = make_shared<Button>(IRect(lx0, top_y + step * 1, lx1, top_y + step * 1 + bh), "", 201);
			m_lang_filter_btn = make_shared<Button>(IRect(lx0, top_y + step * 2, lx1, top_y + step * 2 + bh), "", 202);
			m_violence_btn = make_shared<Button>(IRect(lx0, top_y + step * 3, lx1, top_y + step * 3 + bh), "", 203);

			m_run_mode_btn = make_shared<Button>(IRect(rx0, top_y + step * 0, rx1, top_y + step * 0 + bh), "", 204);
			m_formations_btn = make_shared<Button>(IRect(rx0, top_y + step * 1, rx1, top_y + step * 1 + bh), "", 205);
			m_turn_based_btn = make_shared<Button>(IRect(rx0, top_y + step * 2, rx1, top_y + step * 2 + bh), "", 206);
			m_fast_tb_btn = make_shared<Button>(IRect(rx0, top_y + step * 3, rx1, top_y + step * 3 + bh), "", 207);

			addTabWidget(m_diff_btn);
			addTabWidget(m_msg_flow_btn);
			addTabWidget(m_lang_filter_btn);
			addTabWidget(m_violence_btn);
			addTabWidget(m_run_mode_btn);
			addTabWidget(m_formations_btn);
			addTabWidget(m_turn_based_btn);
			addTabWidget(m_fast_tb_btn);
		} else if(m_tab == 1) {
			// Fit inside left panel (x=22..340) of back/options_display.zar without covering CRT monitors
			int dx0 = 22, dx1 = min(340, w - 22);
			auto cur = make_shared<TextBox>(
				IRect(dx0, 90, dx1, 112),
				format("Current: %x% (%)", m_cur_res.x, m_cur_res.y,
					   m_cur_fullscreen ? "Fullscreen" : "Windowed")
					.c_str());
			cur->setFont(WindowStyle::fonts[0]);
			addTabWidget(cur);

			int dy = 120;
			int row_h = 34;
			int row_step = 44;
			m_res_btn = make_shared<Button>(IRect(dx0, dy, dx1, dy + row_h), "", 300);
			addTabWidget(m_res_btn);
			dy += row_step;

			m_fullscreen_btn = make_shared<Button>(IRect(dx0, dy, dx1, dy + row_h), "", 301);
			addTabWidget(m_fullscreen_btn);
			dy += row_step;

			addTabWidget(make_shared<Button>(IRect(dx0, dy, dx0 + 36, dy + row_h), "-", 302));
			m_gamma_lbl = make_shared<Button>(IRect(dx0 + 40, dy, dx1 - 40, dy + row_h), "", 999);
			addTabWidget(m_gamma_lbl);
			addTabWidget(make_shared<Button>(IRect(dx1 - 36, dy, dx1, dy + row_h), "+", 303));
			dy += row_step;

			addTabWidget(make_shared<Button>(IRect(dx0, dy, dx0 + 36, dy + row_h), "-", 304));
			m_scroll_lbl = make_shared<Button>(IRect(dx0 + 40, dy, dx1 - 40, dy + row_h), "", 999);
			addTabWidget(m_scroll_lbl);
			addTabWidget(make_shared<Button>(IRect(dx1 - 36, dy, dx1, dy + row_h), "+", 305));
			dy += row_step;

			m_tooltips_btn = make_shared<Button>(IRect(dx0, dy, dx1, dy + row_h), "", 306);
			addTabWidget(m_tooltips_btn);
		} else {
			// Fit all 6 retail volume rows inside left slider rack (x=22..340) without covering brass speaker grille
			int sx0 = 22, sx1 = min(340, w - 22);
			int sy = 104;
			int row_h = 30;
			int step = max(36, min(44, (h - 152 - row_h) / 5));
			auto addVolRow = [&](int dec_id, int inc_id, PButton &lbl_btn) {
				addTabWidget(make_shared<Button>(IRect(sx0, sy, sx0 + 36, sy + row_h), "-", dec_id));
				lbl_btn = make_shared<Button>(IRect(sx0 + 40, sy, sx1 - 40, sy + row_h), "", 999);
				addTabWidget(lbl_btn);
				addTabWidget(make_shared<Button>(IRect(sx1 - 36, sy, sx1, sy + row_h), "+", inc_id));
				sy += step;
			};
			addVolRow(400, 401, m_master_lbl);
			addVolRow(402, 403, m_sfx_lbl);
			addVolRow(404, 405, m_voice_lbl);
			addVolRow(406, 407, m_music_lbl);
			addVolRow(408, 409, m_movies_lbl);
			addVolRow(410, 411, m_ambient_lbl);
		}
		refreshLabels();
	}

	void refreshLabels() {
		if(m_diff_btn)
			m_diff_btn->setText(
				format("DIFFICULTY: %", difficultyName(m_config.difficulty)).c_str());
		if(m_msg_flow_btn)
			m_msg_flow_btn->setText(
				format("MESSAGE FLOW: %", messageFlowName(m_config.message_flow)).c_str());
		if(m_lang_filter_btn)
			m_lang_filter_btn->setText(
				format("LANGUAGE FILTER: %", m_config.language_filter ? "On" : "Off").c_str());
		if(m_violence_btn)
			m_violence_btn->setText(
				format("VIOLENCE LEVEL: %", violenceLevelName(m_config.violence_level)).c_str());
		if(m_run_mode_btn)
			m_run_mode_btn->setText(
				format("RUN MODE: %", runModeName(m_config.run_mode)).c_str());
		if(m_formations_btn)
			m_formations_btn->setText(
				format("FORMATIONS: %", m_config.formations_on ? "On" : "Off").c_str());
		if(m_turn_based_btn)
			m_turn_based_btn->setText(
				format("TURN BASED: %", turnBasedModeName(m_config.turn_based_mode)).c_str());
		if(m_fast_tb_btn)
			m_fast_tb_btn->setText(
				format("FAST TURN BASED: %", m_config.fast_turn_based ? "On" : "Off").c_str());

		if(m_res_btn)
			m_res_btn->setText(format("RESOLUTION: %x% (restart)", m_config.resolution.x,
									  m_config.resolution.y)
								   .c_str());
		if(m_fullscreen_btn)
			m_fullscreen_btn->setText(
				format("FULLSCREEN: % (restart)", m_config.fullscreen_on ? "On" : "Off").c_str());
		if(m_gamma_lbl)
			m_gamma_lbl->setText(
				format("GAMMA: %%", (int)std::lround(m_config.gamma * 100.0f), "%").c_str());
		if(m_scroll_lbl)
			m_scroll_lbl->setText(
				format("SCROLL SPEED: %%", (int)std::lround(m_config.scroll_speed * 100.0f), "%")
					.c_str());
		if(m_tooltips_btn)
			m_tooltips_btn->setText(
				format("TOOLTIPS: %", m_config.show_tooltips ? "On" : "Off").c_str());

		if(m_master_lbl)
			m_master_lbl->setText(
				format("MASTER: %%", (int)std::lround(m_config.master_volume * 100.0f), "%")
					.c_str());
		if(m_sfx_lbl)
			m_sfx_lbl->setText(
				format("SFX: %%", (int)std::lround(m_config.sfx_volume * 100.0f), "%").c_str());
		if(m_voice_lbl)
			m_voice_lbl->setText(
				format("VOICE: %%", (int)std::lround(m_config.voice_volume * 100.0f), "%").c_str());
		if(m_music_lbl)
			m_music_lbl->setText(
				format("MUSIC: %%", (int)std::lround(m_config.music_volume * 100.0f), "%").c_str());
		if(m_movies_lbl)
			m_movies_lbl->setText(
				format("MOVIES: %%", (int)std::lround(m_config.movies_volume * 100.0f), "%")
					.c_str());
		if(m_ambient_lbl)
			m_ambient_lbl->setText(
				format("AMBIENT: %%", (int)std::lround(m_config.ambient_volume * 100.0f), "%")
					.c_str());
	}

	Config m_config;
	Config m_initial_config;
	int2 m_cur_res;
	bool m_cur_fullscreen = false;
	int m_tab = 0;
	PButton m_tab_game, m_tab_display, m_tab_sound;
	vector<PWindow> m_tab_widgets;
	PButton m_diff_btn, m_msg_flow_btn, m_lang_filter_btn, m_violence_btn;
	PButton m_run_mode_btn, m_formations_btn, m_turn_based_btn, m_fast_tb_btn;
	PButton m_res_btn, m_fullscreen_btn, m_gamma_lbl, m_scroll_lbl, m_tooltips_btn;
	PButton m_master_lbl, m_sfx_lbl, m_voice_lbl, m_music_lbl, m_movies_lbl, m_ambient_lbl;
};

class CharCreateDialog : public ui::Window {
  public:
	struct PremadeTemplate {
		const char *label;
		const char *name;
		int race_idx;
		int stats[7]; // S, P, E, C, I, A, L
	};

	static constexpr PremadeTemplate s_premades[] = {
		{"Custom", "Rex", 0, {6, 6, 6, 5, 6, 6, 5}},
		{"Rex (Soldier)", "Rex", 0, {7, 7, 7, 5, 5, 6, 3}},
		{"Farsight (Sniper)", "Farsight", 0, {5, 9, 5, 4, 6, 7, 4}},
		{"Jax (Heavy)", "Jax", 0, {9, 5, 8, 4, 4, 6, 4}},
		{"Stitch (Medic)", "Stitch", 0, {5, 6, 6, 6, 8, 5, 4}},
		{"Ice (Tech)", "Ice", 0, {5, 7, 5, 5, 8, 6, 4}},
	};

	static constexpr const char *s_race_labels[] = {
		"Human", "Super Mutant", "Ghoul", "Deathclaw", "Robot"};
	static constexpr const char *s_race_ids[] = {
		"human", "super_mutant", "ghoul", "deathclaw", "robot"};
	static constexpr const char *s_stat_names[7] = {
		"STRENGTH", "PERCEPTION", "ENDURANCE", "CHARISMA", "INTELLIGENCE", "AGILITY", "LUCK"};

	CharCreateDialog(const IRect &rect) : Window(rect) {
		Config cfg("game");
		m_difficulty = clamp(cfg.difficulty, 0, 3);
		m_tough_guy = cfg.tough_guy;

		int w = width(), h = height();
		int lx0 = 24, lx1 = min(350, w / 2 + 12);
		int rx0 = lx1 + 22, rx1 = w - 24;

		// Name editor
		m_name_edit = make_shared<EditBox>(IRect(lx0, 56, lx1, 86), 18, "NAME: ",
										   FColor(0.05f, 0.09f, 0.06f, 0.95f));
		m_name_edit->setText(toUTF32Checked("Rex"));
		attach(m_name_edit);

		// Premade & Race selectors
		m_premade_btn = make_shared<Button>(IRect(lx0, 94, lx1, 124), "", 10);
		attach(m_premade_btn);
		m_race_btn = make_shared<Button>(IRect(lx0, 132, lx1, 162), "", 11);
		attach(m_race_btn);

		// SPECIAL rows
		int sy = 200;
		int row_h = 26;
		int step = 30;
		for(int i = 0; i < 7; i++) {
			attach(make_shared<Button>(IRect(lx0, sy, lx0 + 32, sy + row_h), "-", 20 + i * 2));
			m_stat_btns[i] = make_shared<Button>(IRect(lx0 + 36, sy, lx1 - 36, sy + row_h), "", 999);
			attach(m_stat_btns[i]);
			attach(make_shared<Button>(IRect(lx1 - 32, sy, lx1, sy + row_h), "+", 21 + i * 2));
			sy += step;
		}

		// Right column: Difficulty & Tough Guy Mode
		m_diff_btn = make_shared<Button>(IRect(rx0, 94, rx1, 128), "", 50);
		attach(m_diff_btn);
		m_tough_btn = make_shared<Button>(IRect(rx0, 138, rx1, 172), "", 51);
		attach(m_tough_btn);

		// Footer: START CAMPAIGN | CANCEL
		attach(make_shared<Button>(IRect(w - 318, h - 42, w - 144, h - 12), "START CAMPAIGN", 1));
		attach(make_shared<Button>(IRect(w - 134, h - 42, w - 24, h - 12), "CANCEL", 0));

		refreshLabels();
	}

	const char *typeName() const override { return "CharCreateDialog"; }

	bool onEvent(const Event &event) override {
		if(event.type == Event::button_clicked) {
			if(event.value == 0) {
				close(0);
				return true;
			}
			if(event.value == 1) {
				commitCharacterAndConfig();
				close(1);
				return true;
			}
			if(event.value == 10) { // Cycle premade
				m_premade_idx = (m_premade_idx + 1) % arraySize(s_premades);
				const auto &p = s_premades[m_premade_idx];
				m_name_edit->setText(toUTF32Checked(p.name));
				m_race_idx = p.race_idx;
				for(int i = 0; i < 7; i++)
					m_stats[i] = p.stats[i];
				refreshLabels();
				return true;
			}
			if(event.value == 11) { // Cycle race
				m_race_idx = (m_race_idx + 1) % arraySize(s_race_labels);
				refreshLabels();
				return true;
			}
			if(event.value >= 20 && event.value < 34) {
				int idx = (event.value - 20) / 2;
				bool inc = ((event.value - 20) % 2) == 1;
				if(inc) {
					if(pointsLeft() > 0 && m_stats[idx] < 10)
						m_stats[idx]++;
				} else {
					if(m_stats[idx] > 1)
						m_stats[idx]--;
				}
				m_premade_idx = 0;
				refreshLabels();
				return true;
			}
			if(event.value == 50) {
				m_difficulty = (m_difficulty + 1) % 4;
				refreshLabels();
				return true;
			}
			if(event.value == 51) {
				m_tough_guy = !m_tough_guy;
				refreshLabels();
				return true;
			}
		} else if(event.type == Event::escape) {
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		FRect r(float2(0, 0), float2(rect().size()));
		PVImageView back = res::getGuiTexture("back/CharReview");
		if(!back)
			back = res::getGuiTexture("back/Menu");
		if(back) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r, FColor(0.03f, 0.05f, 0.03f, 0.55f));
			out.addRect(r, FColor(0.45f, 0.38f, 0.26f, 0.95f));
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}

		// Header stencil title
		const auto &stencil = res::getFont("transformers_20");
		stencil.draw(out, float2(24.0f, 12.0f), {Color(255, 200, 0), ColorId::black},
					 "CHARACTER CREATION");

		// SPECIAL header with remaining points
		const auto &font = res::getFont(WindowStyle::fonts[0]);
		int pts = pointsLeft();
		Color pts_col = pts > 0 ? Color(255, 210, 60) : Color(160, 235, 165);
		font.draw(out, float2(26.0f, 174.0f), {pts_col, ColorId::black},
				  format("SPECIAL ATTRIBUTES   (POINTS LEFT: %)", pts));

		// Right column: Campaign Settings label + Derived Stats CRT box
		int lx1 = min(350, width() / 2 + 12);
		int rx0 = lx1 + 22, rx1 = width() - 24;
		font.draw(out, float2(float(rx0), 66.0f), {Color(255, 200, 0), ColorId::black},
				  "CAMPAIGN SETTINGS");

		IRect info_box(rx0, 192, rx1, min(height() - 56, 392));
		out.setMaterial({});
		out.addFilledRect(FRect(info_box), FColor(0.02f, 0.06f, 0.03f, 0.90f));
		out.addRect(FRect(info_box), FColor(0.35f, 0.45f, 0.30f, 0.95f));

		int hp = 15 + m_stats[0] + 2 * m_stats[2];
		int ap = 6 + (m_stats[5] + 1) / 2;
		int carry = 25 + m_stats[0] * 25;
		int seq = 2 * m_stats[1];
		int crit = m_stats[6];

		float iy = float(info_box.y() + 12);
		float ix = float(info_box.x() + 12);
		font.draw(out, float2(ix, iy), {Color(255, 200, 0), ColorId::black}, "DERIVED STATS");
		iy += 24.0f;
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("Hit Points:   %", hp));
		iy += 22.0f;
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("Action Pts:   %", ap));
		iy += 22.0f;
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("Carry Weight: % lbs", carry));
		iy += 22.0f;
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("Sequence:     %", seq));
		iy += 22.0f;
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("Crit Chance:  %%", crit, "%"));
		iy += 28.0f;
		if(m_tough_guy) {
			font.draw(out, float2(ix, iy), {Color(255, 160, 80), ColorId::black},
					  "Tough Guy: Saves only in");
			iy += 18.0f;
			font.draw(out, float2(ix, iy), {Color(255, 160, 80), ColorId::black},
					  "bunkers; wiped on squad KIA.");
		} else {
			font.draw(out, float2(ix, iy), {Color(150, 190, 155), ColorId::black},
					  "First Mission: Brahmin Wood");
		}
	}

  private:
	int pointsLeft() const {
		int sum = 0;
		for(int i = 0; i < 7; i++)
			sum += m_stats[i];
		return 40 - sum;
	}

	void refreshLabels() {
		if(m_premade_btn)
			m_premade_btn->setText(
				format("PREMADE: %", s_premades[m_premade_idx].label).c_str());
		if(m_race_btn)
			m_race_btn->setText(format("RACE: %", s_race_labels[m_race_idx]).c_str());
		for(int i = 0; i < 7; i++) {
			if(m_stat_btns[i])
				m_stat_btns[i]->setText(format("%: %", s_stat_names[i], m_stats[i]).c_str());
		}
		if(m_diff_btn)
			m_diff_btn->setText(format("DIFFICULTY: %", difficultyName(m_difficulty)).c_str());
		if(m_tough_btn)
			m_tough_btn->setText(
				format("TOUGH GUY MODE: %", m_tough_guy ? "On" : "Off").c_str());
	}

	void commitCharacterAndConfig() {
		string raw_name = toUTF8Checked(m_name_edit->text());
		size_t first = raw_name.find_first_not_of(" \t\r\n");
		size_t last = raw_name.find_last_not_of(" \t\r\n");
		string char_name = (first == string::npos) ? string("Rex") :
													 raw_name.substr(first, last - first + 1);

		Config cfg("game");
		cfg.difficulty = clamp(m_difficulty, 0, 3);
		cfg.tough_guy = m_tough_guy;
		cfg.save();

		SinglePlayerMode::campaignState() = game::CampaignState();
		auto &cs = SinglePlayerMode::campaignState();
		cs.difficulty = static_cast<game::Difficulty>(clamp(m_difficulty, 0, 3));
		cs.tough_guy = m_tough_guy;
		cs.squad_roster = {char_name};

		SoldierRPG rpg;
		rpg.str = m_stats[0];
		rpg.per = m_stats[1];
		rpg.end = m_stats[2];
		rpg.cha = m_stats[3];
		rpg.intel = m_stats[4];
		rpg.agi = m_stats[5];
		rpg.lck = m_stats[6];
		rpg.race = s_race_ids[m_race_idx];
		SinglePlayerMode::clampRacialStats(rpg);
		rpg.max_ap = float(6 + (rpg.agi + 1) / 2);
		rpg.ap = rpg.max_ap;
		cs.soldiers[char_name] = rpg;
	}

	PEditBox m_name_edit;
	PButton m_premade_btn, m_race_btn, m_diff_btn, m_tough_btn;
	PButton m_stat_btns[7];
	int m_premade_idx = 0;
	int m_race_idx = 0;
	int m_stats[7] = {6, 6, 6, 5, 6, 6, 5};
	int m_difficulty = 1;
	bool m_tough_guy = false;
};

class CreditsDialog : public ui::Window {
  public:
	struct CreditLine {
		bool is_heading;
		const char *text;
	};

	static constexpr CreditLine s_lines[] = {
		{true, "FREEFT ENGINE"},
		{false, "Original Author: Krzysztof Jakubowski (nadult)"},
		{false, "Open-Source Fallout Tactics Reimplementation"},
		{false, "Built with libfwk, Vulkan, SDL3, OpenAL & FreeType"},
		{false, ""},
		{true, "FALLOUT TACTICS: BROTHERHOOD OF STEEL"},
		{false, "Developed by Micro Forte"},
		{false, "Published by 14 Degrees East / Interplay Entertainment"},
		{false, ""},
		{true, "DESIGN & DIRECTION"},
		{false, "Executive Producer: Tony Oakden"},
		{false, "Lead Designer: Ed Orman"},
		{false, "Designers: Chris Taylor, Karl Burdack, Gareth Davies"},
		{false, ""},
		{true, "PROGRAMMING"},
		{false, "Lead Programmer: Robert 'Binky' Binkley"},
		{false, "Engine & Tools: Micro Forte Engineering Team"},
		{false, ""},
		{true, "ART & ANIMATION"},
		{false, "Art Direction: Tramell Ray Isaac, Steve 'Ratz' Wang"},
		{false, "Isometric Sprites, Portraits & Cinematics"},
		{false, ""},
		{true, "AUDIO & MUSIC"},
		{false, "Original Score: Inon Zur"},
		{false, "Voice Cast featuring R. Lee Ermey as General Barnaky"},
		{false, "and Ron Perlman as the Narrator"},
		{false, ""},
		{true, "SPECIAL THANKS"},
		{false, "To the Fallout modding & preservation community"},
		{false, "War. War never changes."},
	};

	CreditsDialog(const IRect &rect)
		: Window(rect), m_last_time(std::chrono::steady_clock::now()) {
		int w = width(), h = height();
		attach(make_shared<Button>(IRect(24, h - 40, 102, h - 12), "UP", 10));
		attach(make_shared<Button>(IRect(110, h - 40, 188, h - 12), "DOWN", 11));
		m_pause_btn = make_shared<Button>(IRect(196, h - 40, 296, h - 12), "PAUSE", 12);
		attach(m_pause_btn);
		attach(make_shared<Button>(IRect(w - 134, h - 40, w - 24, h - 12), "DONE", 0));
	}

	const char *typeName() const override { return "CreditsDialog"; }

	void onInput(const InputState &state) override {
		if(state.isKeyDown(InputKey::esc)) {
			close(0);
			return;
		}
		int wheel = state.mouseWheelMove();
		if(wheel != 0)
			m_scroll_y = max(0.0f, m_scroll_y - float(wheel) * 32.0f);
		Window::onInput(state);
	}

	bool onEvent(const Event &event) override {
		if(event.type == Event::button_clicked) {
			if(event.value == 0) {
				close(0);
				return true;
			}
			if(event.value == 10) {
				m_scroll_y = max(0.0f, m_scroll_y - 64.0f);
				return true;
			}
			if(event.value == 11) {
				m_scroll_y += 64.0f;
				return true;
			}
			if(event.value == 12) {
				m_paused = !m_paused;
				m_last_time = std::chrono::steady_clock::now();
				if(m_pause_btn)
					m_pause_btn->setText(m_paused ? "RESUME" : "PAUSE");
				return true;
			}
		} else if(event.type == Event::escape) {
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		auto now = std::chrono::steady_clock::now();
		double dt = std::chrono::duration<double>(now - m_last_time).count();
		m_last_time = now;
		if(!m_paused && dt > 0.0)
			m_scroll_y += float(min(dt, 0.05) * 28.0);

		int w = width(), h = height();
		FRect r(float2(0, 0), float2(w, h));
		if(auto back = res::getGuiTexture("back/Menu")) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r, FColor(0.02f, 0.04f, 0.02f, 0.72f));
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}
		out.setMaterial({});
		out.addRect(r, FColor(0.45f, 0.38f, 0.26f, 0.95f));

		// Header stencil title
		const auto &stencil = res::getFont("transformers_20");
		const char *title = "CREDITS";
		IRect ext = stencil.evalExtents(title);
		stencil.draw(out, float2(float((w - ext.width()) / 2), 12.0f),
					 {Color(255, 200, 0), ColorId::black}, title);

		// Dark CRT viewport
		IRect vp(24, 52, w - 24, h - 52);
		out.setMaterial({});
		out.addFilledRect(FRect(vp), FColor(0.02f, 0.06f, 0.03f, 0.96f));
		for(int sy = vp.y() + 2; sy < vp.ey(); sy += 4)
			out.addFilledRect(FRect(float(vp.x()), float(sy), float(vp.ex()), float(sy + 1)),
							  FColor(0.0f, 0.0f, 0.0f, 0.22f));
		out.addRect(FRect(vp), FColor(0.32f, 0.48f, 0.30f, 0.95f));

		// Scissor-clipped scrolling text
		int2 clip_min = vmax(clippedRect().min(), clippedRect().min() + vp.min());
		int2 clip_max = vmin(clippedRect().max(), clippedRect().min() + vp.max());
		if(clip_min.x < clip_max.x && clip_min.y < clip_max.y) {
			IRect clip(clip_min, clip_max);
			out.setScissorRect(clip);
			const auto &font = res::getFont(WindowStyle::fonts[0]);
			const float line_step = 24.0f;
			const float total_h = float(arraySize(s_lines)) * line_step;
			const float loop_h = total_h + float(vp.height()) + 40.0f;
			if(m_scroll_y > loop_h)
				m_scroll_y = 0.0f;

			float base_y = float(vp.ey() - 16) - m_scroll_y;
			for(int i = 0; i < arraySize(s_lines); i++) {
				float ly = base_y + float(i) * line_step;
				if(ly < float(vp.y()) - line_step || ly > float(vp.ey()) + line_step)
					continue;
				const char *line = s_lines[i].text;
				if(!line || !*line)
					continue;
				IRect lex = font.evalExtents(line);
				float lx = float(vp.x() + (vp.width() - lex.width()) / 2);
				Color col = s_lines[i].is_heading ? Color(255, 200, 0) : Color(195, 240, 200);
				font.draw(out, float2(lx, ly), {col, ColorId::black}, line);
			}
			out.setScissorRect(clippedRect());
		}
	}

  private:
	PButton m_pause_btn;
	mutable std::chrono::steady_clock::time_point m_last_time;
	mutable float m_scroll_y = 0.0f;
	bool m_paused = false;
};

class LoadSaveDialog : public ui::Window {
  public:
	LoadSaveDialog(const IRect &rect, const vector<string> &slots)
		: Window(rect), m_slots(slots) {
		int w = width(), h = height();

		PTextBox title_box =
			make_shared<TextBox>(IRect(12, 10, w - 12, 36), "Select Saved Campaign Slot");
		title_box->setFont(WindowStyle::fonts[1]);
		attach(title_box);

		int bx0 = 36, bx1 = w - 36;
		int bh = 28;
		int step = 34;

		for(int y = 46; y + bh <= h - 44; y += step) {
			PButton btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "",
											  (int)m_slot_btns.size() + 1);
			attach(btn);
			m_slot_btns.push_back(std::move(btn));
		}
		if(m_slot_btns.empty()) {
			PButton btn = make_shared<Button>(IRect(bx0, 46, bx1, 46 + bh), "", 1);
			attach(btn);
			m_slot_btns.push_back(std::move(btn));
		}

		if(m_slots.size() > m_slot_btns.size()) {
			m_prev_btn = make_shared<Button>(IRect(36, h - 34, 116, h - 10), "< Prev", -1);
			m_next_btn = make_shared<Button>(IRect(w - 116, h - 34, w - 36, h - 10), "Next >", -2);
			attach(m_prev_btn);
			attach(m_next_btn);
			attach(make_shared<Button>(IRect(w / 2 - 55, h - 34, w / 2 + 55, h - 10), "Cancel", 0));
		} else {
			attach(make_shared<Button>(IRect(w / 2 - 60, h - 34, w / 2 + 60, h - 10), "Cancel", 0));
		}

		refreshPage();
	}

	const char *typeName() const override { return "LoadSaveDialog"; }

	bool onEvent(const Event &event) override {
		if(event.type == Event::button_clicked) {
			if(event.value == -1) {
				if(m_page > 0) {
					m_page--;
					refreshPage();
				}
				return true;
			}
			if(event.value == -2) {
				int per_page = max(1, (int)m_slot_btns.size());
				int total_pages = max(1, ((int)m_slots.size() + per_page - 1) / per_page);
				if(m_page + 1 < total_pages) {
					m_page++;
					refreshPage();
				}
				return true;
			}
			if(event.value > 0) {
				int slot_idx = m_page * (int)m_slot_btns.size() + (event.value - 1);
				if(slot_idx >= 0 && slot_idx < (int)m_slots.size())
					close(slot_idx + 1);
				return true;
			}
			close(0);
			return true;
		} else if(event.type == Event::escape) {
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		FRect r(float2(0, 0), float2(rect().size()));
		if(auto back = res::getGuiTexture("back/Menu")) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r, FColor(0.03f, 0.05f, 0.03f, 0.30f));
			out.addRect(r, FColor(0.45f, 0.38f, 0.26f, 0.95f));
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}
	}

  private:
	void refreshPage() {
		int per_page = max(1, (int)m_slot_btns.size());
		int total_pages = max(1, ((int)m_slots.size() + per_page - 1) / per_page);
		m_page = clamp(m_page, 0, total_pages - 1);
		int base = m_page * per_page;

		for(int r = 0; r < (int)m_slot_btns.size(); r++) {
			int idx = base + r;
			if(idx < (int)m_slots.size()) {
				string label = m_slots[idx] == "quicksave" ? string("QuickSave (F9)") : m_slots[idx];
				m_slot_btns[r]->setText(label.c_str());
				m_slot_btns[r]->setVisible(true);
				m_slot_btns[r]->enable(true);
			} else {
				m_slot_btns[r]->setVisible(false);
				m_slot_btns[r]->enable(false);
			}
		}
		if(m_prev_btn)
			m_prev_btn->enable(m_page > 0);
		if(m_next_btn)
			m_next_btn->enable(m_page + 1 < total_pages);
	}

	vector<string> m_slots;
	vector<PButton> m_slot_btns;
	PButton m_prev_btn;
	PButton m_next_btn;
	int m_page = 0;
};

}

MainMenuLoop::MainMenuLoop(GfxDevice &gfx_device)
	: Window(IRect(gfx_device.window_ref->size()), ColorId::transparent), m_gfx_device(gfx_device),
	  m_mode(mode_normal), m_next_mode(mode_normal) {
	m_back = res::getGuiTexture("back/flaminghelmet");

	m_blend_time = 1.0;

	IRect rect = localRect();
	m_back_rect = (IRect)FRect(float2(rect.center()) - float2(m_back->size2D()) * 0.5f,
							   float2(rect.center()) + float2(m_back->size2D()) * 0.5f);

	rebuildMenuButtons();

	Config cfg("game");
	applyConfigAudio(cfg);

	startMusic();
}

MainMenuLoop::~MainMenuLoop() { m_intro_video.close(); }

void MainMenuLoop::setMenuButtonsVisible(bool visible) {
	for(auto &b : m_menu_buttons)
		b->setVisible(visible);
}

void MainMenuLoop::rebuildMenuButtons() {
	for(auto &b : m_menu_buttons)
		detach(b);
	m_menu_buttons.clear();

	auto addBtn = [&](int y_off, const char *label, int id) {
		auto btn = makeButton(m_back_rect.min() + int2(540, y_off), label, id);
		attach(btn);
		m_menu_buttons.push_back(std::move(btn));
	};

	if(m_menu_page == MenuPage::root) {
		addBtn(50, locale::get("mainMenu_intro", "INTRO"), 1);
		addBtn(96, locale::get("mainMenu_singlePlayer", "SINGLE PLAYER"), 2);
		addBtn(142, locale::get("mainMenu_multiplayer", "MULTIPLAYER"), 3);
		addBtn(188, locale::get("mainMenu_options", "OPTIONS"), 4);
		addBtn(234, locale::get("mainMenu_credits", "CREDITS"), 5);
		addBtn(280, locale::get("mainMenu_exit", "EXIT"), 6);
	} else if(m_menu_page == MenuPage::single_player) {
		addBtn(50, locale::get("singleMenu_tutorials", "TUTORIALS"), 10);
		addBtn(96, locale::get("singleMenu_new", "NEW"), 11);
		addBtn(142, locale::get("singleMenu_load", "LOAD"), 12);
		addBtn(188, locale::get("mainMenu_back", "BACK"), 13);
		addBtn(280, locale::get("singleMenu_customCampaign", "CUSTOM CAMPAIGN"), 14);
		addBtn(326, locale::get("singleMenu_customMission", "CUSTOM MISSION"), 15);
	} else if(m_menu_page == MenuPage::tutorials) {
		addBtn(50, "BASIC", 20);
		addBtn(96, "AMBUSH", 21);
		addBtn(142, "STEALTH", 22);
		addBtn(188, "SNIPER", 23);
		addBtn(234, locale::get("mainMenu_back", "BACK"), 24);
	}
}

void MainMenuLoop::launchMap(const string &map_name, bool fresh_campaign) {
	m_intro_video.close();
	stopMusic();
	m_loaded_from_save = false;
	if(fresh_campaign) {
		Config cfg("game");
		SinglePlayerMode::campaignState() = game::CampaignState();
		auto &cs = SinglePlayerMode::campaignState();
		cs.difficulty = static_cast<game::Difficulty>(clamp(cfg.difficulty, 0, 3));
		cs.tough_guy = cfg.tough_guy;
	}
	m_future_world = std::async(std::launch::async, [map_name]() {
		return PWorld(new World(map_name, World::Mode::single_player));
	});
	m_mode = mode_loading;
}

void MainMenuLoop::launchNewCampaign() {
	m_intro_video.close();
	m_intro_starts_campaign = false;
	int2 box_size(min(rect().width() - 40, 680), min(rect().height() - 40, 480));
	int2 pos = center();
	m_char_create_dialog =
		make_shared<CharCreateDialog>(IRect(pos - box_size / 2, pos + box_size / 2));
	setMenuButtonsVisible(false);
	attach(m_char_create_dialog, true);
	m_mode = mode_dialog;
}

void MainMenuLoop::playIntroMovie(bool start_campaign_after) {
	stopMusic();
	m_intro_starts_campaign = start_campaign_after;
	string intro_path;
	std::error_code ec;
	namespace fs = std::filesystem;
	for(const fs::path &cand : {
			fs::path("data/movies/intro.bik"),
			fs::path("data/movies/Intro.bik"),
			fs::path("data/movies/INTRO.BIK"),
			fs::path(ResManager::instance().dataPath()) / "movies/intro.bik",
			fs::path(ResManager::instance().dataPath()) / "movies/Intro.bik",
			fs::path(ResManager::instance().dataPath()) / "movies/INTRO.BIK",
		}) {
		if(fs::exists(cand, ec) && fs::is_regular_file(cand, ec)) {
			intro_path = cand.generic_string();
			break;
		}
	}
	if(!intro_path.empty() && m_intro_video.open(intro_path))
		m_mode = mode_intro_video;
	else if(start_campaign_after)
		launchNewCampaign();
	else
		startMusic();
}

void MainMenuLoop::launchSavedSlot(const string &slot_name) {
	string target_map;
	if(!SinglePlayerMode::loadCampaignSlot(slot_name, target_map) || target_map.empty()) {
		string text = format("Failed to load saved slot '%'.", slot_name);
		auto &font = res::getFont(WindowStyle::fonts[1]);
		IRect extents = font.evalExtents(text);
		int2 box_size(min(rect().width() - 40, max(420, extents.width() + 40)),
					  min(rect().height() - 40, max(120, extents.height() + 60)));
		int2 pos = center();
		m_message_box = make_shared<ui::MessageBox>(
			IRect(pos - box_size / 2, pos + box_size / 2), text.c_str(), MessageBoxMode::ok);
		attach(m_message_box, true);
		m_mode = mode_dialog;
		return;
	}

	namespace fs = std::filesystem;
	std::error_code ec;
	bool found_map =
		(fs::exists(fs::path("data/maps") / target_map, ec) &&
		 fs::is_regular_file(fs::path("data/maps") / target_map, ec)) ||
		(fs::exists(fs::path(ResManager::instance().dataPath()) / "maps" / target_map, ec) &&
		 fs::is_regular_file(fs::path(ResManager::instance().dataPath()) / "maps" / target_map,
							 ec)) ||
		(fs::exists(fs::path(target_map), ec) && fs::is_regular_file(fs::path(target_map), ec));
	if(!found_map) {
		string text = format("Saved map '%' not found under data/maps/.", target_map);
		auto &font = res::getFont(WindowStyle::fonts[1]);
		IRect extents = font.evalExtents(text);
		int2 box_size(min(rect().width() - 40, max(420, extents.width() + 40)),
					  min(rect().height() - 40, max(120, extents.height() + 60)));
		int2 pos = center();
		m_message_box = make_shared<ui::MessageBox>(
			IRect(pos - box_size / 2, pos + box_size / 2), text.c_str(), MessageBoxMode::ok);
		attach(m_message_box, true);
		m_mode = mode_dialog;
	} else {
		m_intro_video.close();
		stopMusic();
		m_loaded_from_save = true;
		m_future_world = std::async(std::launch::async, [target_map]() {
			return PWorld(new World(target_map, World::Mode::single_player));
		});
		m_mode = mode_loading;
	}
}

void MainMenuLoop::stopMusic() {
	if(m_music) {
		m_music->stop(m_blend_time);
		m_music.reset();
	}
}

void MainMenuLoop::startMusic() {
	if(m_music && m_music->isPlaying())
		return;

	const char *music_files[] = {
		"data/music/gui/MX_ENV_MENU_MAIN1.mp3", "data/music/gui/MX_ENV_MENU_MAIN2.mp3",
		"data/music/gui/MX_MENU_WORLDMAP1.mp3", "data/music/gui/MX_MENU_WORLDMAP2.mp3"};

	m_music = audio::playMusic(music_files[rand() % arraySize(music_files)], 1.0f);
	m_start_music_time = -1.0;
}

bool MainMenuLoop::onEvent(const Event &ev) {
	if(m_mode == mode_normal && ev.type == Event::button_clicked && ev.source->parent() == this) {
		int id = ev.value;
		if(id == 1) { // INTRO
			playIntroMovie(false);
		} else if(id == 2) { // SINGLE PLAYER
			m_menu_page = MenuPage::single_player;
			rebuildMenuButtons();
		} else if(id == 10) { // TUTORIALS
			m_menu_page = MenuPage::tutorials;
			rebuildMenuButtons();
		} else if(id == 11) { // NEW CAMPAIGN
			playIntroMovie(true);
		} else if(id == 12) { // LOAD CAMPAIGN
			vector<string> slots = SinglePlayerMode::listSaveSlots();
			if(slots.empty()) {
				const char *text =
					"No saved campaign found.\n\n"
					"Press F9 (QuickSave) or F11 (Save Slots) during a campaign mission to save "
					"your progress.";
				auto &font = res::getFont(WindowStyle::fonts[1]);
				IRect extents = font.evalExtents(text);
				int2 box_size(min(rect().width() - 40, max(420, extents.width() + 40)),
							  min(rect().height() - 40, max(140, extents.height() + 60)));
				int2 pos = center();
				m_message_box = make_shared<ui::MessageBox>(
					IRect(pos - box_size / 2, pos + box_size / 2), text, MessageBoxMode::ok);
				attach(m_message_box, true);
				m_mode = mode_dialog;
			} else if(slots.size() == 1) {
				launchSavedSlot(slots[0]);
			} else {
				m_load_slots = std::move(slots);
				int h = clamp(96 + (int)m_load_slots.size() * 34, 180, rect().height() - 40);
				int2 box_size(min(rect().width() - 40, 420), h);
				int2 pos = center();
				m_load_dialog = make_shared<LoadSaveDialog>(
					IRect(pos - box_size / 2, pos + box_size / 2), m_load_slots);
				attach(m_load_dialog, true);
				m_mode = mode_dialog;
			}
		} else if(id == 13) { // BACK -> root
			m_menu_page = MenuPage::root;
			rebuildMenuButtons();
		} else if(id == 14) { // CUSTOM CAMPAIGN -> Bunker Alpha
			launchMap("bunker01.xml", true);
		} else if(id == 15) { // CUSTOM MISSION -> Select map
			IRect dialog_rect = IRect(-220, -160, 220, 160) + center();
			m_file_dialog =
				make_shared<FileDialog>(dialog_rect, "Select map", FileDialogMode::opening_file);
			m_file_dialog->setPath("data/maps/");
			attach(m_file_dialog, true);
			m_mode = mode_dialog;
		} else if(id == 20) {
			launchMap("tut1.xml", true);
		} else if(id == 21) {
			launchMap("tut2a.xml", true);
		} else if(id == 22) {
			launchMap("tut2b.xml", true);
		} else if(id == 23) {
			launchMap("tut2c.xml", true);
		} else if(id == 24) { // BACK -> single_player
			m_menu_page = MenuPage::single_player;
			rebuildMenuButtons();
		} else if(id == 3) { // MULTIPLAYER
			FRect rect = FRect(float2(790, 550));
			auto window_size = m_gfx_device.window_ref->size();
			rect += float2(window_size) * 0.5f - rect.size() * 0.5f;
			m_multi_menu = make_shared<hud::MultiPlayerMenu>(rect, window_size);
			m_multi_menu->lobbyState() = m_mp_lobby_state;
			m_sub_menu = m_multi_menu;
		} else if(id == 4) { // OPTIONS
			int2 res = m_gfx_device.window_ref->size();
			bool fullscreen = m_gfx_device.window_ref->isFullscreen();
			int2 box_size(min(rect().width() - 40, 640), min(rect().height() - 40, 458));
			int2 pos = center();
			m_options_dialog = make_shared<OptionsDialog>(
				IRect(pos - box_size / 2, pos + box_size / 2), res, fullscreen);
			setMenuButtonsVisible(false);
			attach(m_options_dialog, true);
			m_mode = mode_dialog;
		} else if(id == 5) { // CREDITS
			int2 box_size(min(rect().width() - 40, 620), min(rect().height() - 40, 440));
			int2 pos = center();
			m_credits_dialog =
				make_shared<CreditsDialog>(IRect(pos - box_size / 2, pos + box_size / 2));
			setMenuButtonsVisible(false);
			attach(m_credits_dialog, true);
			m_mode = mode_dialog;
		} else if(id == 6) { // EXIT
			stopMusic();
			m_mode = mode_transitioning;
			m_next_mode = mode_quitting;
			startTransition(Color(255, 255, 255, 0), Color(255, 255, 255, 255), trans_normal, 1.0f);
		}

		return true;
	} else if(ev.type == Event::window_closed && m_file_dialog.get() == ev.source) {
		string path = m_file_dialog->path();
		m_file_dialog.reset();
		m_mode = mode_normal;
		if(ev.value) {
			auto current = FilePath::current().get();
			auto abs_path = FilePath(path).absolute(current);
			string map_name = abs_path.relative(FilePath("data/maps/").absolute(current));
			if(!map_name.empty())
				launchMap(map_name, true);
		}
		return true;
	} else if(ev.type == Event::window_closed && m_message_box.get() == ev.source) {
		m_message_box.reset();
		m_mode = mode_normal;
		return true;
	} else if(ev.type == Event::window_closed && m_options_dialog.get() == ev.source) {
		m_options_dialog.reset();
		setMenuButtonsVisible(true);
		m_mode = mode_normal;
		return true;
	} else if(ev.type == Event::window_closed && m_char_create_dialog.get() == ev.source) {
		m_char_create_dialog.reset();
		setMenuButtonsVisible(true);
		m_mode = mode_normal;
		if(ev.value == 1) {
			string target_map =
				mapExistsInData("mission01.xml") ? string("mission01.xml") : string("bunker01.xml");
			launchMap(target_map, false);
		} else {
			startMusic();
		}
		return true;
	} else if(ev.type == Event::window_closed && m_credits_dialog.get() == ev.source) {
		m_credits_dialog.reset();
		setMenuButtonsVisible(true);
		m_mode = mode_normal;
		return true;
	} else if(ev.type == Event::window_closed && m_load_dialog.get() == ev.source) {
		m_load_dialog.reset();
		m_mode = mode_normal;
		if(ev.value > 0 && ev.value <= (int)m_load_slots.size())
			launchSavedSlot(m_load_slots[ev.value - 1]);
		m_load_slots.clear();
		return true;
	}

	return false;
}

void MainMenuLoop::onTransitionFinished() {
	DASSERT(m_mode == mode_transitioning);
	m_mode = m_next_mode;
}

bool MainMenuLoop::onTick(double time_diff) {
	if(m_mode == mode_transitioning && !isTransitioning())
		m_mode = mode_normal;

	if(m_mode == mode_intro_video) {
		bool skip = false;
		for(const auto &ev : m_gfx_device.window_ref->inputEvents()) {
			if(ev.keyDown(InputKey::esc) || ev.keyDown(InputKey::space) ||
			   ev.keyDown(InputKey::enter) || ev.keyDown(InputKey::kp_enter) ||
			   ev.mouseButtonDown(InputButton::left)) {
				skip = true;
				break;
			}
		}
		if(skip)
			m_intro_video.close();
		else
			m_intro_video.update(time_diff);

		if(!m_intro_video.isPlaying()) {
			if(m_intro_starts_campaign) {
				launchNewCampaign();
			} else {
				m_mode = mode_normal;
				startMusic();
			}
		}
		return true;
	}

	if(m_sub_loop && m_mode == mode_normal) {
		if(!m_sub_loop->tick(time_diff)) {
			m_sub_loop.reset(nullptr);
			m_mode = mode_transitioning;
			m_next_mode = mode_normal;
			startTransition(Color(0, 0, 0, 255), Color(0, 0, 0, 0), trans_left,
							s_transition_length);
		}
		return true;
	}

	if(m_mode == mode_loading) {
		PLoop new_loop;

		// TODO: properly handle errors here;
		// Logic has to be simplified for rollbacking to work
		{
			if(m_future_world.valid() &&
			   m_future_world.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
				if(m_client) {
					PWorld world = m_future_world.get();
					m_client->setWorld(world);
					new_loop.reset(new GameLoop(m_gfx_device, std::move(m_client), true));
				} else if(m_server) {
					PWorld world = m_future_world.get();
					m_server->setWorld(world);
					new_loop.reset(new GameLoop(&m_gfx_device, std::move(m_server), true));
				} else {
					bool loaded_from_save = m_loaded_from_save;
					m_loaded_from_save = false;
					new_loop.reset(
						new GameLoop(m_gfx_device, m_future_world.get(), true, loaded_from_save));
				}
			}
		}
		/*catch(const Exception &ex) {
				auto &font = res::getFont(WindowStyle::fonts[1]);
				IRect extents = font.evalExtents(ex.what());
				int2 pos = rect().center(), size(min(rect().width(), extents.width() + 50), 100);

				PMessageBox message_box(make_shared<ui::MessageBox>(IRect(pos - size / 2, pos + size / 2), ex.what(), MessageBoxMode::ok));
				attach(message_box);
				new_loop.reset(nullptr);
				m_mode = mode_normal;
			}*/

		if(new_loop) {
			m_sub_loop = std::move(new_loop);
			m_sub_loop->tick(time_diff);

			startTransition(Color(0, 0, 0, 0), Color(0, 0, 0, 255), trans_right,
							s_transition_length);
			m_mode = mode_transitioning;
			m_next_mode = mode_normal;
			stopMusic();
		}
	}

	if((!m_music || !m_music->isPlaying()) && m_start_music_time < 0.0)
		m_start_music_time = 5.0;

	if(m_start_music_time > 0.0) {
		m_start_music_time -= time_diff;
		if(m_start_music_time <= 0.0 && m_mode != mode_quitting && m_mode != mode_loading)
			startMusic();
	}

	bool esc_pressed = m_gfx_device.window_ref->inputState().isKeyDown(InputKey::esc);
	if(!esc_pressed) {
		for(const auto &ev : m_gfx_device.window_ref->inputEvents()) {
			if(ev.keyDown(InputKey::esc)) {
				esc_pressed = true;
				break;
			}
		}
	}

	bool closed_dialog_with_esc = false;
	if(m_mode == mode_dialog && esc_pressed) {
		if(m_message_box) {
			detach(m_message_box);
			m_message_box.reset();
		}
		if(m_options_dialog) {
			m_options_dialog->onEvent(Event(m_options_dialog.get(), Event::escape));
			detach(m_options_dialog);
			m_options_dialog.reset();
			setMenuButtonsVisible(true);
		}
		if(m_char_create_dialog) {
			detach(m_char_create_dialog);
			m_char_create_dialog.reset();
			setMenuButtonsVisible(true);
			startMusic();
		}
		if(m_credits_dialog) {
			detach(m_credits_dialog);
			m_credits_dialog.reset();
			setMenuButtonsVisible(true);
		}
		if(m_file_dialog) {
			detach(m_file_dialog);
			m_file_dialog.reset();
		}
		if(m_load_dialog) {
			detach(m_load_dialog);
			m_load_dialog.reset();
			m_load_slots.clear();
		}
		m_mode = mode_normal;
		closed_dialog_with_esc = true;
	} else if(m_mode == mode_normal && !m_sub_menu && esc_pressed) {
		if(m_menu_page == MenuPage::tutorials) {
			m_menu_page = MenuPage::single_player;
			rebuildMenuButtons();
			closed_dialog_with_esc = true;
		} else if(m_menu_page == MenuPage::single_player) {
			m_menu_page = MenuPage::root;
			rebuildMenuButtons();
			closed_dialog_with_esc = true;
		}
	}

	if(!closed_dialog_with_esc && m_mode != mode_quitting && m_mode != mode_transitioning &&
	   !m_sub_menu)
		process(m_gfx_device.window_ref->inputState());
	if(m_sub_menu) {
		if(m_mode != mode_transitioning) {
			for(auto &event : m_gfx_device.window_ref->inputEvents())
				m_sub_menu->handleInput(event);
		}

		m_sub_menu->update(time_diff);
		if(!m_sub_menu->isVisible() && !m_sub_menu->isShowing()) {
			if(m_multi_menu)
				m_mp_lobby_state = m_multi_menu->lobbyState();
			m_sub_menu.reset();
		}

		if(m_multi_menu && m_multi_menu->isClientReady()) {
			m_mp_lobby_state = m_multi_menu->lobbyState();
			if(const auto *local_player = m_mp_lobby_state.findPlayer(0);
			   local_player && !local_player->squad.empty())
				game::setPendingMpSquad(local_player->team, local_player->squad);
			else
				game::clearPendingMpSquad();
			m_multi_menu->setVisible(false);
			m_client = std::move(m_multi_menu->getClient());
			const string map_name = m_client->levelInfo().map_name;

			m_future_world = std::async(std::launch::async, [map_name]() {
				return PWorld(new World(map_name, World::Mode::client));
			});
			m_mode = mode_loading;
		}
	}

	if(m_client) {
		m_client->beginFrame();
		m_client->finishFrame();
	}

	if(m_server) {
		m_server->beginFrame();
		m_server->finishFrame();
	}

	m_loading.animate(time_diff);

	return m_mode != mode_quitting;
}

void MainMenuLoop::onDraw(Canvas2D &canvas) {
	if(m_mode == mode_intro_video && m_intro_video.isPlaying()) {
		float2 vp_size = float2(canvas.viewport().size());
		canvas.setMaterial({});
		canvas.addFilledRect(FRect(float2(0.0f, 0.0f), vp_size), FColor(0.0f, 0.0f, 0.0f, 1.0f));

		float avail_w = max(160.0f, vp_size.x - 48.0f);
		float avail_h = max(120.0f, vp_size.y - 72.0f);
		float aspect = 4.0f / 3.0f;
		float draw_w = avail_w;
		float draw_h = draw_w / aspect;
		if(draw_h > avail_h) {
			draw_h = avail_h;
			draw_w = draw_h * aspect;
		}
		float2 tl((vp_size.x - draw_w) * 0.5f, (vp_size.y - draw_h) * 0.5f - 8.0f);
		FRect dest_rect(tl, tl + float2(draw_w, draw_h));
		m_intro_video.draw(canvas, dest_rect);
		canvas.setMaterial({});
		return;
	}

	if(m_sub_loop && m_mode != mode_transitioning) {
		m_sub_loop->draw(canvas);
		return;
	}

	canvas.setMaterial(m_back);
	canvas.addFilledRect(m_back_rect);
	canvas.setMaterial({});
	if(m_menu_page == MenuPage::root && !m_sub_menu && m_mode == mode_normal) {
		const auto &vfont = res::getFont("liberation_16");
		vfont.draw(canvas, float2(float(m_back_rect.x() + 10), float(m_back_rect.ey() - 22)),
				   {ColorId::white, ColorId::black}, "Fallout: Tactics (TM).  FreeFT");
	}
	Window::draw(canvas);

	canvas.setViewPos(float2());
	if(m_sub_menu)
		m_sub_menu->draw(canvas);

	if(m_mode == mode_loading)
		m_loading.draw(canvas, canvas.viewport().size() - int2(180, 50));
}

}
