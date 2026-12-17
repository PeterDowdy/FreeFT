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
#include "ui/file_dialog.h"
#include "ui/image_button.h"
#include "ui/message_box.h"
#include "ui/text_box.h"

#include <algorithm>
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
	switch(clamp(difficulty, 0, 2)) {
	case 0:
		return "Easy";
	case 2:
		return "Hard";
	default:
		return "Normal";
	}
}

float nextVolumeStep(float cur, const float *steps, int count) {
	for(int i = 0; i < count; i++) {
		if(steps[i] > cur + 0.01f)
			return steps[i];
	}
	return steps[0];
}

class OptionsDialog : public ui::Window {
  public:
	static constexpr int s_resolutions[][2] = {
		{1280, 800}, {1600, 900}, {1920, 1080}, {1024, 768}};

	OptionsDialog(const IRect &rect, int2 res, bool fullscreen)
		: Window(rect), m_config("game"), m_initial_config("game"), m_cur_res(res),
		  m_cur_fullscreen(fullscreen) {
		m_config.sfx_volume = audio::sfxVolume();
		m_config.music_volume = audio::musicVolume();
		m_config.voice_volume = audio::voiceVolume();
		m_config.ambient_volume = audio::ambientVolume();
		m_initial_config = m_config;

		int w = width(), h = height();

		// Retail 3-tab header: Game | Display | Sound
		int tab_w = 112;
		m_tab_game = make_shared<Button>(IRect(14, 8, 14 + tab_w, 34), "Game", 100);
		m_tab_display =
			make_shared<Button>(IRect(14 + tab_w + 4, 8, 14 + tab_w * 2 + 4, 34), "Display", 101);
		m_tab_sound =
			make_shared<Button>(IRect(14 + (tab_w + 4) * 2, 8, 14 + tab_w * 3 + 8, 34), "Sound", 102);
		attach(m_tab_game);
		attach(m_tab_display);
		attach(m_tab_sound);

		m_title_box = make_shared<TextBox>(IRect(w - 220, 10, w - 14, 34), "GAME OPTIONS");
		m_title_box->setFont(WindowStyle::fonts[1]);
		attach(m_title_box);

		// Footer buttons matching retail: DEFAULT | DONE | CANCEL
		attach(make_shared<Button>(IRect(18, h - 38, 134, h - 10), "DEFAULT", 90));
		attach(make_shared<Button>(IRect(w - 252, h - 38, w - 136, h - 10), "DONE", 0));
		attach(make_shared<Button>(IRect(w - 130, h - 38, w - 18, h - 10), "CANCEL", 91));

		rebuildTabControls();
	}

	const char *typeName() const override { return "OptionsDialog"; }

	bool onEvent(const Event &event) override {
		if(event.type == Event::button_clicked) {
			auto stepVol = [](float v, float delta) {
				return std::round(clamp(v + delta, 0.0f, 1.0f) * 10.0f) / 10.0f;
			};
			if(event.value >= 100 && event.value <= 102) {
				m_tab = event.value - 100;
				rebuildTabControls();
				return true;
			}
			if(event.value == 90) { // DEFAULT
				m_config.difficulty = 1;
				m_config.tough_guy = false;
				m_config.sfx_volume = 0.8f;
				m_config.music_volume = 0.55f;
				m_config.voice_volume = 1.0f;
				m_config.ambient_volume = 0.8f;
				applyAudio();
				refreshLabels();
				return true;
			}
			if(event.value == 91) { // CANCEL
				m_config = m_initial_config;
				applyAudio();
				close(0);
				return true;
			}
			if(event.value == 0) { // DONE
				m_config.save();
				close(1);
				return true;
			}
			if(event.value == 3) {
				m_config.difficulty = (m_config.difficulty + 1) % 3;
			} else if(event.value == 4) {
				m_config.tough_guy = !m_config.tough_guy;
			} else if(event.value == 5) {
				int next_idx = 0;
				for(int i = 0; i < arraySize(s_resolutions); i++) {
					if(m_config.resolution.x == s_resolutions[i][0] &&
					   m_config.resolution.y == s_resolutions[i][1]) {
						next_idx = (i + 1) % arraySize(s_resolutions);
						break;
					}
				}
				m_config.resolution = int2(s_resolutions[next_idx][0], s_resolutions[next_idx][1]);
			} else if(event.value == 6) {
				m_config.fullscreen_on = !m_config.fullscreen_on;
			} else if(event.value == 10) {
				m_config.sfx_volume = stepVol(m_config.sfx_volume, -0.1f);
			} else if(event.value == 11) {
				m_config.sfx_volume = stepVol(m_config.sfx_volume, 0.1f);
			} else if(event.value == 12) {
				m_config.music_volume = stepVol(m_config.music_volume, -0.1f);
			} else if(event.value == 13) {
				m_config.music_volume = stepVol(m_config.music_volume, 0.1f);
			} else if(event.value == 14) {
				m_config.voice_volume = stepVol(m_config.voice_volume, -0.1f);
			} else if(event.value == 15) {
				m_config.voice_volume = stepVol(m_config.voice_volume, 0.1f);
			} else if(event.value == 16) {
				m_config.ambient_volume = stepVol(m_config.ambient_volume, -0.1f);
			} else if(event.value == 17) {
				m_config.ambient_volume = stepVol(m_config.ambient_volume, 0.1f);
			}
			applyAudio();
			m_config.save();
			refreshLabels();
			return true;
		} else if(event.type == Event::escape) {
			m_config.save();
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		FRect r(float2(0, 0), float2(rect().size()));
		const char *tex_name = m_tab == 1 ? "back/options_display" :
							   m_tab == 2 ? "back/options_sound" :
											"back/options_game";
		PVImageView back = res::getGuiTexture(tex_name);
		if(!back)
			back = res::getGuiTexture("back/options_game");
		if(back) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r, FColor(0.02f, 0.03f, 0.02f, 0.25f));
			out.addRect(r, FColor(0.45f, 0.38f, 0.26f, 0.95f));
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}
	}

  private:
	void applyAudio() {
		audio::setSfxVolume(m_config.sfx_volume);
		audio::setMusicVolume(m_config.music_volume);
		audio::setVoiceVolume(m_config.voice_volume);
		audio::setAmbientVolume(m_config.ambient_volume);
	}

	void clearTabControls() {
		for(auto &w : m_tab_widgets)
			detach(w);
		m_tab_widgets.clear();
		m_diff_btn.reset();
		m_tough_btn.reset();
		m_res_btn.reset();
		m_fullscreen_btn.reset();
		m_sfx_lbl.reset();
		m_music_lbl.reset();
		m_voice_lbl.reset();
		m_ambient_lbl.reset();
	}

	void addTabWidget(PWindow w) {
		attach(w);
		m_tab_widgets.push_back(std::move(w));
	}

	void rebuildTabControls() {
		clearTabControls();
		int w = width();
		int bx0 = 40, bx1 = w - 40;
		int y = 78;
		int bh = 32;
		int step = 46;

		if(m_tab == 0) {
			m_title_box->setText("GAME OPTIONS");
			// Fit inside top two brown riveted plates of back/options_game.zar
			m_diff_btn = make_shared<Button>(IRect(64, 78, 286, 120), "", 3);
			addTabWidget(m_diff_btn);
			m_tough_btn = make_shared<Button>(IRect(326, 78, 548, 120), "", 4);
			addTabWidget(m_tough_btn);
		} else if(m_tab == 1) {
			m_title_box->setText("DISPLAY OPTIONS");
			// Fit inside left panel of back/options_display.zar without covering right CRT monitors
			int dx0 = 26, dx1 = 368;
			auto cur = make_shared<TextBox>(
				IRect(dx0, 62, dx1, 86),
				format("Current: %x% (%)", m_cur_res.x, m_cur_res.y,
					   m_cur_fullscreen ? "Fullscreen" : "Windowed")
					.c_str());
			cur->setFont(WindowStyle::fonts[0]);
			addTabWidget(cur);
			m_res_btn = make_shared<Button>(IRect(dx0, 96, dx1, 130), "", 5);
			addTabWidget(m_res_btn);
			m_fullscreen_btn = make_shared<Button>(IRect(dx0, 142, dx1, 176), "", 6);
			addTabWidget(m_fullscreen_btn);
		} else {
			m_title_box->setText("SOUND OPTIONS");
			// Fit inside left slider rack of back/options_sound.zar without covering brass speaker grille
			int sx0 = 26, sx1 = 368;
			int sy = 96;
			auto addVolRow = [&](int dec_id, int inc_id, PButton &lbl_btn) {
				addTabWidget(make_shared<Button>(IRect(sx0, sy, sx0 + 36, sy + 28), "-", dec_id));
				lbl_btn = make_shared<Button>(IRect(sx0 + 42, sy, sx1 - 42, sy + 28), "", 999);
				addTabWidget(lbl_btn);
				addTabWidget(make_shared<Button>(IRect(sx1 - 36, sy, sx1, sy + 28), "+", inc_id));
				sy += 44;
			};
			addVolRow(10, 11, m_sfx_lbl);
			addVolRow(12, 13, m_music_lbl);
			addVolRow(14, 15, m_voice_lbl);
			addVolRow(16, 17, m_ambient_lbl);
		}
		refreshLabels();
	}

	void refreshLabels() {
		if(m_diff_btn)
			m_diff_btn->setText(
				format("GAME DIFFICULTY: %", difficultyName(m_config.difficulty)).c_str());
		if(m_tough_btn)
			m_tough_btn->setText(
				format("TOUGH GUY MODE: %", m_config.tough_guy ? "On" : "Off").c_str());
		if(m_res_btn)
			m_res_btn->setText(format("RESOLUTION: %x% (restart to apply)", m_config.resolution.x,
									  m_config.resolution.y)
								   .c_str());
		if(m_fullscreen_btn)
			m_fullscreen_btn->setText(
				format("FULLSCREEN: % (restart to apply)", m_config.fullscreen_on ? "On" : "Off")
					.c_str());
		if(m_sfx_lbl)
			m_sfx_lbl->setText(
				format("SFX Volume: %%", (int)std::lround(m_config.sfx_volume * 100.0f), "%")
					.c_str());
		if(m_music_lbl)
			m_music_lbl->setText(
				format("Music Volume: %%", (int)std::lround(m_config.music_volume * 100.0f), "%")
					.c_str());
		if(m_voice_lbl)
			m_voice_lbl->setText(
				format("Voice Volume: %%", (int)std::lround(m_config.voice_volume * 100.0f), "%")
					.c_str());
		if(m_ambient_lbl)
			m_ambient_lbl->setText(
				format("Ambient Volume: %%", (int)std::lround(m_config.ambient_volume * 100.0f), "%")
					.c_str());
	}

	Config m_config;
	Config m_initial_config;
	int2 m_cur_res;
	bool m_cur_fullscreen = false;
	int m_tab = 0;
	PButton m_tab_game, m_tab_display, m_tab_sound;
	PTextBox m_title_box;
	vector<PWindow> m_tab_widgets;
	PButton m_diff_btn, m_tough_btn, m_res_btn, m_fullscreen_btn;
	PButton m_sfx_lbl, m_music_lbl, m_voice_lbl, m_ambient_lbl;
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
	audio::setSfxVolume(cfg.sfx_volume);
	audio::setMusicVolume(cfg.music_volume);
	audio::setVoiceVolume(cfg.voice_volume);
	audio::setAmbientVolume(cfg.ambient_volume);

	startMusic();
}

MainMenuLoop::~MainMenuLoop() { m_intro_video.close(); }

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
		cs.difficulty = static_cast<game::Difficulty>(clamp(cfg.difficulty, 0, 2));
		cs.tough_guy = cfg.tough_guy;
	}
	m_future_world = std::async(std::launch::async, [map_name]() {
		return PWorld(new World(map_name, World::Mode::single_player));
	});
	m_mode = mode_loading;
}

void MainMenuLoop::launchNewCampaign() { launchMap("tut1.xml", true); }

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
			int2 box_size(min(rect().width() - 40, 640), min(rect().height() - 40, 420));
			int2 pos = center();
			m_options_dialog = make_shared<OptionsDialog>(
				IRect(pos - box_size / 2, pos + box_size / 2), res, fullscreen);
			attach(m_options_dialog, true);
			m_mode = mode_dialog;
		} else if(id == 5) { // CREDITS
			const char *text =
				"FreeFT\n\n"
				"Author: Krzysztof Jakubowski (nadult)\n\n"
				"Inspired by Fallout Tactics: Brotherhood of Steel\n"
				"by Micro Forte & 14 Degrees East\n\n"
				"Built with libfwk, Vulkan, SDL3, OpenAL & FreeType";
			auto &font = res::getFont(WindowStyle::fonts[1]);
			IRect extents = font.evalExtents(text);
			int2 box_size(min(rect().width() - 40, max(420, extents.width() + 40)),
						  min(rect().height() - 40, max(160, extents.height() + 60)));
			int2 pos = center();
			m_message_box = make_shared<ui::MessageBox>(
				IRect(pos - box_size / 2, pos + box_size / 2), text, MessageBoxMode::ok);
			attach(m_message_box, true);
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

	bool closed_dialog_with_esc = false;
	if(m_mode == mode_dialog && m_gfx_device.window_ref->inputState().isKeyDown(InputKey::esc)) {
		if(m_message_box) {
			detach(m_message_box);
			m_message_box.reset();
		}
		if(m_options_dialog) {
			detach(m_options_dialog);
			m_options_dialog.reset();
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
	} else if(m_mode == mode_normal && !m_sub_menu &&
			  m_gfx_device.window_ref->inputState().isKeyDown(InputKey::esc)) {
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
