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

static PImageButton makeButton(const int2 &pos, const char *title) {
	char back_name[256];
	snprintf(back_name, sizeof(back_name), "btn/big/%d", rand() % 10 + 1);

	ImageButtonProto proto(back_name, "btn/big/Up", "btn/big/Dn", "transformers_30",
						   FRect(0.25f, 0.05f, 0.95f, 0.95f));
	proto.sound_name = "butn_bigred";
	return make_shared<ImageButton>(pos, std::move(proto), title, ImageButton::mode_normal);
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
		: Window(rect), m_config("game") {
		m_config.sfx_volume = audio::sfxVolume();
		m_config.music_volume = audio::musicVolume();
		m_config.voice_volume = audio::voiceVolume();
		m_config.ambient_volume = audio::ambientVolume();

		int w = width(), h = height();

		string header = format("%   |   Current: %x% (%)",
							   locale::get("mainMenu_options", "Options"), res.x, res.y,
							   fullscreen ? "Fullscreen" : "Windowed");
		PTextBox title_box = make_shared<TextBox>(IRect(12, 10, w - 12, 34), header.c_str());
		title_box->setFont(WindowStyle::fonts[1]);
		attach(title_box);

		int bx0 = 28, bx1 = w - 28;
		int y = 42;
		int bh = 26;
		int step = 32;

		m_sfx_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 1);
		y += step;
		m_music_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 2);
		y += step;

		m_voice_dec_btn = make_shared<Button>(IRect(bx0, y, bx0 + 36, y + bh), "-", 10);
		m_voice_btn = make_shared<Button>(IRect(bx0 + 42, y, bx1 - 42, y + bh), "", 11);
		m_voice_inc_btn = make_shared<Button>(IRect(bx1 - 36, y, bx1, y + bh), "+", 12);
		y += step;

		m_ambient_dec_btn = make_shared<Button>(IRect(bx0, y, bx0 + 36, y + bh), "-", 13);
		m_ambient_btn = make_shared<Button>(IRect(bx0 + 42, y, bx1 - 42, y + bh), "", 14);
		m_ambient_inc_btn = make_shared<Button>(IRect(bx1 - 36, y, bx1, y + bh), "+", 15);
		y += step;

		m_diff_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 3);
		y += step;
		m_tough_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 4);
		y += step;
		m_res_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 5);
		y += step;
		m_fullscreen_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 6);
		y += step + 4;

		attach(m_sfx_btn);
		attach(m_music_btn);
		attach(m_voice_dec_btn);
		attach(m_voice_btn);
		attach(m_voice_inc_btn);
		attach(m_ambient_dec_btn);
		attach(m_ambient_btn);
		attach(m_ambient_inc_btn);
		attach(m_diff_btn);
		attach(m_tough_btn);
		attach(m_res_btn);
		attach(m_fullscreen_btn);

		const char *controls =
			"Controls: LMB Move/Interact | RMB Attack | MMB/Ctrl+LMB Pan\n"
			"F5 Swap | F9/F10 Save/Load | F11 Slots | H Form | T Squad Stance | Q/A/Z Posture";
		PTextBox ctrl_box = make_shared<TextBox>(IRect(12, y, w - 12, h - 38), controls);
		ctrl_box->setFont(WindowStyle::fonts[0]);
		attach(ctrl_box);

		attach(make_shared<Button>(IRect(w / 2 - 60, h - 32, w / 2 + 60, h - 8), "Close", 0));

		refreshLabels();
	}

	const char *typeName() const override { return "OptionsDialog"; }

	bool onEvent(const Event &event) override {
		if(event.type == Event::button_clicked) {
			static constexpr float s_sfx_steps[] = {0.0f, 0.2f, 0.4f, 0.6f, 0.8f, 1.0f};
			static constexpr float s_music_steps[] = {0.0f, 0.2f, 0.4f, 0.55f, 0.8f, 1.0f};
			auto stepVol = [](float v, float delta) {
				return std::round(clamp(v + delta, 0.0f, 1.0f) * 10.0f) / 10.0f;
			};

			if(event.value == 1) {
				m_config.sfx_volume =
					nextVolumeStep(m_config.sfx_volume, s_sfx_steps, arraySize(s_sfx_steps));
				audio::setSfxVolume(m_config.sfx_volume);
				audio::playSound("butn_bigred", 1.0f);
				m_config.save();
				refreshLabels();
			} else if(event.value == 2) {
				m_config.music_volume =
					nextVolumeStep(m_config.music_volume, s_music_steps, arraySize(s_music_steps));
				audio::setMusicVolume(m_config.music_volume);
				m_config.save();
				refreshLabels();
			} else if(event.value == 10 || event.value == 11 || event.value == 12) {
				if(event.value == 10)
					m_config.voice_volume = stepVol(m_config.voice_volume, -0.1f);
				else if(event.value == 12)
					m_config.voice_volume = stepVol(m_config.voice_volume, 0.1f);
				else
					m_config.voice_volume =
						nextVolumeStep(m_config.voice_volume, s_sfx_steps, arraySize(s_sfx_steps));
				audio::setVoiceVolume(m_config.voice_volume);
				m_config.save();
				refreshLabels();
			} else if(event.value == 13 || event.value == 14 || event.value == 15) {
				if(event.value == 13)
					m_config.ambient_volume = stepVol(m_config.ambient_volume, -0.1f);
				else if(event.value == 15)
					m_config.ambient_volume = stepVol(m_config.ambient_volume, 0.1f);
				else
					m_config.ambient_volume = nextVolumeStep(m_config.ambient_volume, s_sfx_steps,
															 arraySize(s_sfx_steps));
				audio::setAmbientVolume(m_config.ambient_volume);
				m_config.save();
				refreshLabels();
			} else if(event.value == 3) {
				m_config.difficulty = (m_config.difficulty + 1) % 3;
				m_config.save();
				refreshLabels();
			} else if(event.value == 4) {
				m_config.tough_guy = !m_config.tough_guy;
				m_config.save();
				refreshLabels();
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
				m_config.save();
				refreshLabels();
			} else if(event.value == 6) {
				m_config.fullscreen_on = !m_config.fullscreen_on;
				m_config.save();
				refreshLabels();
			} else {
				m_config.save();
				close(0);
			}
			return true;
		} else if(event.type == Event::escape) {
			m_config.save();
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
	}

  private:
	void refreshLabels() {
		int sfx_pct = (int)std::lround(m_config.sfx_volume * 100.0f);
		int music_pct = (int)std::lround(m_config.music_volume * 100.0f);
		int voice_pct = (int)std::lround(m_config.voice_volume * 100.0f);
		int ambient_pct = (int)std::lround(m_config.ambient_volume * 100.0f);
		m_sfx_btn->setText(format("SFX Volume: %%", sfx_pct, "%").c_str());
		m_music_btn->setText(format("Music Volume: %%", music_pct, "%").c_str());
		m_voice_btn->setText(format("Voice Volume: %%", voice_pct, "%").c_str());
		m_ambient_btn->setText(format("Ambient Volume: %%", ambient_pct, "%").c_str());
		m_diff_btn->setText(format("Difficulty: %", difficultyName(m_config.difficulty)).c_str());
		m_tough_btn->setText(
			format("Tough Guy Mode: %", m_config.tough_guy ? "On" : "Off").c_str());
		m_res_btn->setText(format("Resolution: %x% (restart to apply)", m_config.resolution.x,
								  m_config.resolution.y)
							   .c_str());
		m_fullscreen_btn->setText(
			format("Fullscreen: % (restart to apply)", m_config.fullscreen_on ? "On" : "Off")
				.c_str());
	}

	Config m_config;
	PButton m_sfx_btn;
	PButton m_music_btn;
	PButton m_voice_dec_btn;
	PButton m_voice_btn;
	PButton m_voice_inc_btn;
	PButton m_ambient_dec_btn;
	PButton m_ambient_btn;
	PButton m_ambient_inc_btn;
	PButton m_diff_btn;
	PButton m_tough_btn;
	PButton m_res_btn;
	PButton m_fullscreen_btn;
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
		drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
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

vector<string> discoverMpMaps() {
	namespace fs = std::filesystem;
	vector<string> maps;
	std::error_code ec;

	const char *mp_subdirs[] = {"Assault", "CTF", "Scavenger", "Skirmish"};
	fs::path base_dirs[] = {fs::path("data/maps"),
							fs::path(ResManager::instance().dataPath()) / "maps"};

	for(const fs::path &base : base_dirs) {
		if(!fs::exists(base, ec) || !fs::is_directory(base, ec))
			continue;
		for(const char *sub : mp_subdirs) {
			fs::path dir = base / sub;
			if(!fs::exists(dir, ec) || !fs::is_directory(dir, ec))
				continue;
			for(const auto &entry : fs::directory_iterator(dir, ec)) {
				if(ec || !entry.is_regular_file(ec))
					continue;
				string fname = entry.path().filename().generic_string();
				if(fname.size() > 4 && fname.compare(fname.size() - 4, 4, ".xml") == 0 &&
				   !(fname.size() > 7 && fname.compare(fname.size() - 7, 7, ".sp.xml") == 0)) {
					string rel = string(sub) + "/" + fname;
					if(std::find(maps.begin(), maps.end(), rel) == maps.end())
						maps.push_back(std::move(rel));
				}
			}
		}
		if(!maps.empty())
			break;
	}

	if(maps.empty()) {
		for(const fs::path &base : base_dirs) {
			if(!fs::exists(base, ec) || !fs::is_directory(base, ec))
				continue;
			for(const auto &entry : fs::directory_iterator(base, ec)) {
				if(ec || !entry.is_regular_file(ec))
					continue;
				string fname = entry.path().filename().generic_string();
				if(fname.size() > 4 && fname.compare(fname.size() - 4, 4, ".xml") == 0 &&
				   !(fname.size() > 7 && fname.compare(fname.size() - 7, 7, ".sp.xml") == 0)) {
					if(std::find(maps.begin(), maps.end(), fname) == maps.end())
						maps.push_back(std::move(fname));
				}
			}
			if(!maps.empty())
				break;
		}
	}

	std::sort(maps.begin(), maps.end());
	return maps;
}

class CreateServerDialog : public ui::Window {
  public:
	static constexpr const char *s_modes[] = {"deathmatch", "team_deathmatch", "ctf",
											  "assault",	"scavenger",	   "skirmish"};
	static constexpr const char *s_mode_labels[] = {
		"Deathmatch", "Team Deathmatch", "Capture the Flag", "Assault", "Scavenger", "Skirmish"};
	static constexpr int s_ports[] = {27150, 27152, 27153, 27155, 0};
	static constexpr int s_max_players[] = {4, 8, 12, 16};
	static constexpr int s_squad_sizes[] = {1, 2, 3, 4, 5, 6};
	static constexpr int s_time_limits_min[] = {5, 10, 15, 20};
	static constexpr int s_dm_scores[] = {10, 25, 50};
	static constexpr int s_ctf_scores[] = {3, 5};
	static constexpr int s_point_budgets[] = {2500, 5000, 10000};

	CreateServerDialog(const IRect &rect, vector<string> maps, net::ServerConfig &out_config)
		: Window(rect), m_maps(std::move(maps)), m_out_config(out_config) {
		int w = width(), h = height();

		string dialog_title = format("% (% / %)", locale::get("multiplayerTitle", "Multiplayer"),
									 locale::get("multiplayerHost", "Host"),
									 locale::get("multiplayerJoin", "Join"));
		PTextBox title_box =
			make_shared<TextBox>(IRect(12, 10, w - 12, 36), dialog_title.c_str());
		title_box->setFont(WindowStyle::fonts[1]);
		attach(title_box);

		int bx0 = 32, bx1 = w - 32;
		int y = 44;
		int bh = 28;
		int step = 34;

		m_map_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 1);
		y += step;
		m_mode_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 2);
		y += step;
		m_port_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 3);
		y += step;
		m_players_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 4);
		y += step;
		m_squad_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 10);
		y += step;
		m_time_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 5);
		y += step;
		m_score_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 6);
		y += step;
		m_ff_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 7);
		y += step;
		m_turn_based_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 8);
		y += step;
		m_budget_btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "", 9);

		attach(m_map_btn);
		attach(m_mode_btn);
		attach(m_port_btn);
		attach(m_players_btn);
		attach(m_squad_btn);
		attach(m_time_btn);
		attach(m_score_btn);
		attach(m_ff_btn);
		attach(m_turn_based_btn);
		attach(m_budget_btn);

		m_start_btn = make_shared<Button>(IRect(w / 2 - 145, h - 38, w / 2 - 10, h - 12),
										  locale::get("multiplayerHost", "Start Server"), 100);
		PButton cancel_btn =
			make_shared<Button>(IRect(w / 2 + 10, h - 38, w / 2 + 145, h - 12), "Cancel", 0);
		attach(m_start_btn);
		attach(cancel_btn);

		refreshLabels();
	}

	const char *typeName() const override { return "CreateServerDialog"; }

	bool onEvent(const Event &event) override {
		if(event.type == Event::button_clicked) {
			if(event.value == 1) {
				if(!m_maps.empty())
					m_map_idx = (m_map_idx + 1) % (int)m_maps.size();
				refreshLabels();
				return true;
			} else if(event.value == 2) {
				bool was_ctf = isCtfMode();
				m_mode_idx = (m_mode_idx + 1) % arraySize(s_modes);
				if(was_ctf != isCtfMode())
					m_score_idx = isCtfMode() ? 0 : 1;
				refreshLabels();
				return true;
			} else if(event.value == 3) {
				m_port_idx = (m_port_idx + 1) % arraySize(s_ports);
				refreshLabels();
				return true;
			} else if(event.value == 4) {
				m_players_idx = (m_players_idx + 1) % arraySize(s_max_players);
				refreshLabels();
				return true;
			} else if(event.value == 5) {
				m_time_idx = (m_time_idx + 1) % arraySize(s_time_limits_min);
				refreshLabels();
				return true;
			} else if(event.value == 6) {
				int count = isCtfMode() ? arraySize(s_ctf_scores) : arraySize(s_dm_scores);
				m_score_idx = (m_score_idx + 1) % count;
				refreshLabels();
				return true;
			} else if(event.value == 7) {
				m_friendly_fire = !m_friendly_fire;
				refreshLabels();
				return true;
			} else if(event.value == 8) {
				m_turn_based = !m_turn_based;
				refreshLabels();
				return true;
			} else if(event.value == 9) {
				m_budget_idx = (m_budget_idx + 1) % arraySize(s_point_budgets);
				refreshLabels();
				return true;
			} else if(event.value == 10) {
				m_squad_idx = (m_squad_idx + 1) % arraySize(s_squad_sizes);
				refreshLabels();
				return true;
			} else if(event.value == 100) {
				if(m_maps.empty())
					return true;
				m_out_config = net::ServerConfig();
				m_out_config.m_map_name = m_maps[m_map_idx];
				m_out_config.m_server_name = format("FreeFT Server #%", rand() % 256);
				m_out_config.m_game_mode_name = s_modes[m_mode_idx];
				m_out_config.m_port = s_ports[m_port_idx];
				m_out_config.m_max_players = s_max_players[m_players_idx];
				m_out_config.m_squad_size = s_squad_sizes[m_squad_idx];
				m_out_config.m_time_limit = float(s_time_limits_min[m_time_idx] * 60);
				m_out_config.m_score_limit =
					isCtfMode() ? s_ctf_scores[m_score_idx] : s_dm_scores[m_score_idx];
				m_out_config.m_friendly_fire = m_friendly_fire;
				m_out_config.m_turn_based = m_turn_based;
				m_out_config.m_point_budget = s_point_budgets[m_budget_idx];
				close(1);
				return true;
			} else {
				close(0);
				return true;
			}
		} else if(event.type == Event::escape) {
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
	}

  private:
	bool isCtfMode() const { return string(s_modes[m_mode_idx]) == "ctf"; }

	void refreshLabels() {
		string map_label = m_maps.empty() ? string("(No MP maps found)") : m_maps[m_map_idx];
		m_map_btn->setText(format("Map: %", map_label).c_str());
		m_mode_btn->setText(format("Game Mode: %", s_mode_labels[m_mode_idx]).c_str());
		int port = s_ports[m_port_idx];
		m_port_btn->setText(
			(port == 0 ? string("Port: Auto") : format("Port: %", port)).c_str());
		m_players_btn->setText(format("Max Players: %", s_max_players[m_players_idx]).c_str());
		m_squad_btn->setText(format("Squad Size: %", s_squad_sizes[m_squad_idx]).c_str());
		m_time_btn->setText(format("Time Limit: %m", s_time_limits_min[m_time_idx]).c_str());
		if(isCtfMode()) {
			m_score_idx = clamp(m_score_idx, 0, arraySize(s_ctf_scores) - 1);
			m_score_btn->setText(
				format("Score Limit: % Captures", s_ctf_scores[m_score_idx]).c_str());
		} else {
			m_score_idx = clamp(m_score_idx, 0, arraySize(s_dm_scores) - 1);
			m_score_btn->setText(format("Score Limit: %", s_dm_scores[m_score_idx]).c_str());
		}
		m_ff_btn->setText(format("Friendly Fire: %", m_friendly_fire ? "On" : "Off").c_str());
		m_turn_based_btn->setText(format("Turn-Based: %", m_turn_based ? "On" : "Off").c_str());
		m_budget_btn->setText(format("Point Budget: %", s_point_budgets[m_budget_idx]).c_str());
		m_start_btn->enable(!m_maps.empty());
	}

	vector<string> m_maps;
	net::ServerConfig &m_out_config;
	PButton m_map_btn;
	PButton m_mode_btn;
	PButton m_port_btn;
	PButton m_players_btn;
	PButton m_squad_btn;
	PButton m_time_btn;
	PButton m_score_btn;
	PButton m_ff_btn;
	PButton m_turn_based_btn;
	PButton m_budget_btn;
	PButton m_start_btn;

	int m_map_idx = 0;
	int m_mode_idx = 0;
	int m_port_idx = 0;
	int m_players_idx = 1; // 8 players default
	int m_squad_idx = 0;   // 1 unit default
	int m_time_idx = 1;	   // 10m default
	int m_score_idx = 1;   // 25 default (0 = 3 for CTF)
	bool m_friendly_fire = false;
	bool m_turn_based = false;
	int m_budget_idx = 1; // 5000 default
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

	m_new_campaign = makeButton(m_back_rect.min() + int2(500, 25),
								locale::get("singleMenu_newCampaign", "New campaign"));
	m_load_campaign = makeButton(m_back_rect.min() + int2(500, 70),
								 locale::get("singleMenu_loadCampaign", "Load campaign"));
	m_single_player = makeButton(m_back_rect.min() + int2(500, 115),
								 locale::get("mainMenu_singlePlayer", "Single player"));
	m_multi_player = makeButton(m_back_rect.min() + int2(500, 160),
								locale::get("mainMenu_multiplayer", "Multi player"));
	m_create_server = makeButton(m_back_rect.min() + int2(500, 205),
								 locale::get("multiplayerHost", "Create server"));
	m_options = makeButton(m_back_rect.min() + int2(500, 250),
						   locale::get("mainMenu_options", "Options"));
	m_credits = makeButton(m_back_rect.min() + int2(500, 295),
						   locale::get("mainMenu_credits", "Credits"));
	m_exit = makeButton(m_back_rect.min() + int2(500, 340),
						locale::get("mainMenu_exit", "Exit"));

	attach(m_new_campaign);
	attach(m_load_campaign);
	attach(m_single_player);
	attach(m_multi_player);
	attach(m_create_server);
	attach(m_options);
	attach(m_credits);
	attach(m_exit);

	Config cfg("game");
	audio::setSfxVolume(cfg.sfx_volume);
	audio::setMusicVolume(cfg.music_volume);
	audio::setVoiceVolume(cfg.voice_volume);
	audio::setAmbientVolume(cfg.ambient_volume);

	startMusic();
}

MainMenuLoop::~MainMenuLoop() { m_intro_video.close(); }

void MainMenuLoop::launchNewCampaign() {
	m_intro_video.close();
	stopMusic();
	m_loaded_from_save = false;
	Config cfg("game");
	SinglePlayerMode::campaignState() = game::CampaignState();
	auto &cs = SinglePlayerMode::campaignState();
	cs.difficulty = static_cast<game::Difficulty>(clamp(cfg.difficulty, 0, 2));
	cs.tough_guy = cfg.tough_guy;
	m_future_world = std::async(std::launch::async, []() {
		return PWorld(new World("tut1.xml", World::Mode::single_player));
	});
	m_mode = mode_loading;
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
		if(ev.source == m_new_campaign.get()) {
			stopMusic();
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
			else
				launchNewCampaign();
		} else if(ev.source == m_load_campaign.get()) {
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
		} else if(ev.source == m_single_player.get()) {
			m_mode = mode_starting_single;
			IRect dialog_rect = IRect(-200, -150, 200, 150) + center();
			m_file_dialog =
				make_shared<FileDialog>(dialog_rect, "Select map", FileDialogMode::opening_file);
			m_file_dialog->setPath("data/maps/");
			attach(m_file_dialog, true);
		} else if(ev.source == m_create_server.get()) {
			vector<string> maps = discoverMpMaps();
			int2 box_size(min(rect().width() - 40, 480), min(rect().height() - 40, 438));
			int2 pos = center();
			m_create_server_dialog = make_shared<CreateServerDialog>(
				IRect(pos - box_size / 2, pos + box_size / 2), std::move(maps),
				m_pending_server_config);
			attach(m_create_server_dialog, true);
			m_mode = mode_starting_server;
		} else if(ev.source == m_multi_player.get()) {
			FRect rect = FRect(float2(790, 550));
			auto window_size = m_gfx_device.window_ref->size();
			rect += float2(window_size) * 0.5f - rect.size() * 0.5f;
			m_multi_menu = make_shared<hud::MultiPlayerMenu>(rect, window_size);
			m_multi_menu->lobbyState() = m_mp_lobby_state;
			m_sub_menu = m_multi_menu;
			//	m_mode = mode_starting_multi;
		} else if(ev.source == m_options.get()) {
			int2 res = m_gfx_device.window_ref->size();
			bool fullscreen = m_gfx_device.window_ref->isFullscreen();
			int2 box_size(min(rect().width() - 40, 500), min(rect().height() - 40, 390));
			int2 pos = center();
			m_options_dialog = make_shared<OptionsDialog>(
				IRect(pos - box_size / 2, pos + box_size / 2), res, fullscreen);
			attach(m_options_dialog, true);
			m_mode = mode_dialog;
		} else if(ev.source == m_credits.get()) {
			const char *text =
				"FreeFT\n\n"
				"Author: Krzysztof Jakubowski (nadult)\n\n"
				"Inspired by Fallout Tactics: Brotherhood of Steel\n"
				"by Micro Forte & 14 Degrees East\n\n"
				"Built with libfwk, Vulkan, SDL2, OpenAL & FreeType";
			auto &font = res::getFont(WindowStyle::fonts[1]);
			IRect extents = font.evalExtents(text);
			int2 box_size(min(rect().width() - 40, max(420, extents.width() + 40)),
						  min(rect().height() - 40, max(160, extents.height() + 60)));
			int2 pos = center();
			m_message_box = make_shared<ui::MessageBox>(
				IRect(pos - box_size / 2, pos + box_size / 2), text, MessageBoxMode::ok);
			attach(m_message_box, true);
			m_mode = mode_dialog;
		} else if(ev.source == m_exit.get()) {
			stopMusic();
			m_mode = mode_transitioning;
			m_next_mode = mode_quitting;
			startTransition(Color(255, 255, 255, 0), Color(255, 255, 255, 255), trans_normal, 1.0f);
		}

		return true;
	} else if(ev.type == Event::window_closed && m_file_dialog.get() == ev.source) {
		string path = m_file_dialog->path();
		auto current = FilePath::current().get(); // TODO
		auto abs_path = FilePath(path).absolute(current);
		string map_name = abs_path.relative(FilePath("data/maps/").absolute(current));

		if(m_mode == mode_starting_single && ev.value) {
			m_loaded_from_save = false;
			m_future_world = std::async(std::launch::async, [map_name]() {
				return PWorld(new World(map_name, World::Mode::single_player));
			});
		} else if(m_mode == mode_starting_server && ev.value) {
			net::ServerConfig config;
			config.m_map_name = map_name;
			config.m_server_name = format("Test server #%", rand() % 256);
			m_server.reset(new net::Server(config));

			m_future_world = std::async(std::launch::async, [map_name]() {
				return PWorld(new World(map_name, World::Mode::server));
			});
		}

		m_mode = ev.value ? mode_loading : mode_normal;
	} else if(ev.type == Event::window_closed && m_create_server_dialog.get() == ev.source) {
		m_create_server_dialog.reset();
		if(ev.value == 1 && !m_pending_server_config.m_map_name.empty()) {
			const string map_name = m_pending_server_config.m_map_name;
			m_mp_lobby_state.setMapName(map_name);
			m_mp_lobby_state.setGameMode(m_pending_server_config.m_game_mode_name);
			m_mp_lobby_state.setMaxSquadSize(m_pending_server_config.m_squad_size);
			m_mp_lobby_state.setPointBudget(m_pending_server_config.m_point_budget);
			m_mp_lobby_state.setTurnBased(m_pending_server_config.m_turn_based);
			m_server.reset(new net::Server(m_pending_server_config));
			m_future_world = std::async(std::launch::async, [map_name]() {
				return PWorld(new World(map_name, World::Mode::server));
			});
			m_mode = mode_loading;
		} else {
			m_mode = mode_normal;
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

		if(!m_intro_video.isPlaying())
			launchNewCampaign();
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

	if(m_mode != mode_quitting && m_mode != mode_transitioning && !m_sub_menu)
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
	Window::draw(canvas);

	canvas.setViewPos(float2());
	if(m_sub_menu)
		m_sub_menu->draw(canvas);

	if(m_mode == mode_loading)
		m_loading.draw(canvas, canvas.viewport().size() - int2(180, 50));
}

}
