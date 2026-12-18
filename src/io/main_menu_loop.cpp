// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/world.h"

#include "audio/device.h"
#include "game/actor.h"
#include "game/character_rules.h"
#include "game/perks.h"
#include "game/sprite.h"
#include "game/retail_media.h"
#include "game/single_player_mode.h"
#include "hud/cursor.h"
#include "hud/multi_player_menu.h"
#include "hud/retail_dial.h"
#include "io/game_loop.h"
#include "io/main_menu_loop.h"
#include "io/retail_dialogs.h"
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
#include <fstream>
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
	audio::setMoviesVolume(clamp(cfg.movies_volume * master, 0.0f, 1.0f));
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

class SoundSlider : public ui::Window {
  public:
	SoundSlider(const IRect &rect, const char *label, int channel_idx)
		: Window(rect, ColorId::transparent), m_label(label), m_channel_idx(channel_idx) {}

	const char *typeName() const override { return "SoundSlider"; }

	void setValue(float v) { m_value = clamp(v, 0.0f, 1.0f); }
	float value() const { return m_value; }

	bool onMouseDrag(const InputState &, int2, int2 current, int key, int is_final) override {
		if(key == 0 && is_final >= 0) {
			float pad = 8.0f;
			float span = max(1.0f, float(width()) - pad * 2.0f);
			float frac = clamp((float(current.x) - pad) / span, 0.0f, 1.0f);
			int step = clamp((int)std::lround(frac * 10.0f), 0, 10);
			m_value = float(step) * 0.1f;
			sendEvent(this, Event::progress_bar_moved, m_channel_idx * 100 + step);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		float fw = float(width()), fh = float(height());
		FRect full(float2(0.0f, 0.0f), float2(fw, fh));

		// Dark recessed slider housing over retail rack
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(full, FColor(0.03f, 0.06f, 0.04f, 0.94f));
		out.addRect(full, isMouseOver() ? FColor(0.55f, 0.85f, 0.45f, 0.95f) :
										  FColor(0.32f, 0.48f, 0.30f, 0.90f));

		// Recessed inner track
		float pad_x = 7.0f;
		float track_y0 = 5.0f;
		float track_y1 = fh - 5.0f;
		float track_w = max(4.0f, fw - pad_x * 2.0f);
		FRect track(float2(pad_x, track_y0), float2(pad_x + track_w, track_y1));
		out.addFilledRect(track, FColor(0.01f, 0.03f, 0.02f, 0.96f));

		// Retail-style horizontal green filled bar
		float fill_w = track_w * clamp(m_value, 0.0f, 1.0f);
		if(fill_w > 0.5f) {
			FRect fill(float2(pad_x, track_y0 + 1.0f), float2(pad_x + fill_w, track_y1 - 1.0f));
			out.addFilledRect(fill, FColor(0.14f, 0.58f, 0.20f, 0.92f));
			// Top phosphor highlight strip
			FRect hi(float2(pad_x, track_y0 + 1.0f),
					 float2(pad_x + fill_w, min(track_y1 - 1.0f, track_y0 + 5.0f)));
			out.addFilledRect(hi, FColor(0.38f, 0.92f, 0.42f, 0.85f));
		}

		// 11 vertical tick marks (0% .. 100%)
		for(int i = 0; i <= 10; i++) {
			float tx = pad_x + (track_w * float(i)) / 10.0f;
			bool major = (i % 5 == 0);
			float th = major ? (track_y1 - track_y0) : 6.0f;
			FColor tcol = (float(i) / 10.0f <= m_value + 0.001f) ?
							  FColor(0.65f, 1.0f, 0.65f, 0.72f) :
							  FColor(0.26f, 0.46f, 0.28f, 0.75f);
			out.addFilledRect(FRect(float2(tx - 0.5f, track_y1 - th), float2(tx + 0.5f, track_y1)),
							  tcol);
		}

		// Slider thumb cap at current volume position
		float thumb_x = pad_x + fill_w;
		FRect thumb(float2(clamp(thumb_x - 3.0f, pad_x, pad_x + track_w - 6.0f), track_y0 - 1.0f),
					float2(clamp(thumb_x + 3.0f, pad_x + 6.0f, pad_x + track_w), track_y1 + 1.0f));
		out.addFilledRect(thumb, FColor(0.72f, 0.95f, 0.62f, 0.95f));
		out.addRect(thumb, FColor(0.12f, 0.24f, 0.12f, 0.95f));

		// Centered crisp label over the bar
		const auto &font = res::getFont(WindowStyle::fonts[0]);
		string text = format("%: %%", m_label, (int)std::lround(m_value * 100.0f), "%");
		IRect ext = font.evalExtents(text);
		float tx = (fw - float(ext.width())) * 0.5f;
		float ty = (fh - float(font.lineHeight())) * 0.5f - 1.0f;
		font.draw(out, float2(tx, ty), {Color(235, 255, 230), ColorId::black}, text);
	}

  private:
	string m_label;
	int m_channel_idx = 0;
	float m_value = 1.0f;
};

using PSoundSlider = shared_ptr<SoundSlider>;

// Retail Game Options plate (back/options_game) with a btn/radio1..4 rotary dial.
// Clicking cycles the option like the other option buttons.
class DialPlateButton : public Button {
  public:
	DialPlateButton(IRect rect, int id, int plate_idx)
		: Button(rect, "", id), m_def(hud::retailGameOptionDial(plate_idx)) {}
	void setValue(int value) { m_value = value; }
	void drawContents(Canvas2D &out) const override {
		hud::drawRetailDialPlate(out, FRect(IRect(int2(0, 0), size())), m_def.title, m_def.options,
								 m_value, 1.0f, isMouseOver());
	}

  private:
	hud::RetailDialDef m_def;
	int m_value = 0;
};

// Retail options tab label: the tab plates come from btn/optionstab1..3 (drawn by the dialog),
// the button itself only draws its label.
class OptionsTabButton : public Button {
  public:
	OptionsTabButton(IRect rect, const char *text, int id) : Button(rect, text, id) {}
	void setActive(bool active) { m_active = active; }
	void drawContents(Canvas2D &out) const override {
		const auto &font = res::getFont("transformers_30");
		Color col = m_active ? Color(255, 210, 60) : isMouseOver() ? Color(240, 200, 80) :
																	   Color(196, 160, 40);
		font.draw(out, FRect(IRect(int2(0, 0), size())),
				  {col, ColorId::black, HAlign::center, VAlign::center}, m_text);
	}

  private:
	bool m_active = false;
};

// Retail big (240x40) / medium (152x24) image button with the red lamp.
static PImageButton makeRetailButton(const int2 &pos, bool big, const char *title, int id) {
	const char *font = big ? "transformers_30" : "transformers_20";
	ImageButtonProto proto(big ? "btn/big/7" : "btn/med/7", big ? "btn/big/Up" : "btn/med/up",
						   big ? "btn/big/Dn" : "btn/med/dn", font,
						   big ? FRect(0.20f, 0.05f, 0.98f, 0.95f) : FRect(0.19f, 0.0f, 0.98f, 1.0f));
	proto.sound_name = "butn_bigred";
	return make_shared<ImageButton>(pos, std::move(proto), title, ImageButton::mode_normal, id);
}

class OptionsDialog : public ui::Window {
  public:
	// Retail strips: back/options_top (800x57), options_game/display/sound (800x483),
	// options_bot (800x60)
	static constexpr int s_top_h = 57, s_bot_h = 60;

	static constexpr int s_resolutions[][2] = {
		{1280, 720}, {1280, 800}, {1600, 900}, {1920, 1080}, {1024, 768}};

	OptionsDialog(const IRect &rect, int2 res, bool fullscreen)
		: Window(rect), m_config("game"), m_initial_config(m_config), m_cur_res(res),
		  m_cur_fullscreen(fullscreen) {
		int w = width(), h = height();

		// Retail 3-tab header: Game | Display | Sound on the btn/optionstab<N> plates (332x56)
		m_tab_game = make_shared<OptionsTabButton>(IRect(22, 10, 136, 50), "Game", 100);
		m_tab_display = make_shared<OptionsTabButton>(IRect(140, 10, 242, 50), "Display", 101);
		m_tab_sound = make_shared<OptionsTabButton>(IRect(246, 10, 328, 50), "Sound", 102);
		attach(m_tab_game);
		attach(m_tab_display);
		attach(m_tab_sound);

		// Footer buttons as in retail: DEFAULT (medium, bottom-left of the body),
		// DONE | CANCEL (big lamp buttons on options_bot)
		attach(makeRetailButton(int2(30, h - s_bot_h - 38), false, "DEFAULT", 90));
		attach(makeRetailButton(int2(w - 510, h - 55), true, "DONE", 0));
		attach(makeRetailButton(int2(w - 260, h - 55), true, "CANCEL", 91));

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
		} else if(event.type == Event::progress_bar_moved) {
			int ch = event.value / 100;
			float v = clamp(float(event.value % 100) * 0.1f, 0.0f, 1.0f);
			switch(ch) {
			case 0: m_config.master_volume = v; break;
			case 1: m_config.sfx_volume = v; break;
			case 2: m_config.voice_volume = v; break;
			case 3: m_config.music_volume = v; break;
			case 4: m_config.movies_volume = v; break;
			case 5: m_config.ambient_volume = v; break;
			default: break;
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
		constexpr float kTopH = float(s_top_h);
		constexpr float kBotH = float(s_bot_h);
		float fw = float(width()), fh = float(height());
		FRect full_r(float2(0.0f, 0.0f), float2(fw, fh));
		FRect top_r(float2(0.0f, 0.0f), float2(fw, kTopH));
		FRect body_r(float2(0.0f, kTopH), float2(fw, fh - kBotH));
		FRect bot_r(float2(0.0f, fh - kBotH), float2(fw, fh));

		// Retail body backdrop (options_game / options_display / options_sound)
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
			out.addFilledRect(body_r, FColor(0.02f, 0.03f, 0.02f, 0.16f));
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}

		// Retail top header strip: back/options_top.zar (y = 0..42)
		if(auto top_tex = res::getGuiTexture("back/options_top")) {
			out.setMaterial({top_tex, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(top_r);
		} else {
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(top_r, FColor(0.09f, 0.09f, 0.08f, 0.98f));
		}

		// Retail bottom footer strip: back/options_bot.zar (y = h-42..h)
		if(auto bot_tex = res::getGuiTexture("back/options_bot")) {
			out.setMaterial({bot_tex, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(bot_r);
		} else {
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(bot_r, FColor(0.09f, 0.09f, 0.08f, 0.98f));
		}

		// Subtle brass dividers & outer frame
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(FRect(float2(0.0f, kTopH - 1.5f), float2(fw, kTopH)),
						  FColor(0.45f, 0.38f, 0.26f, 0.90f));
		out.addFilledRect(FRect(float2(0.0f, fh - kBotH), float2(fw, fh - kBotH + 1.5f)),
						  FColor(0.45f, 0.38f, 0.26f, 0.90f));
		out.addRect(full_r, FColor(0.45f, 0.38f, 0.26f, 0.95f));

		// Active tab: btn/optionstab<N> brings its plate to the front
		if(auto tab_tex = res::getGuiTexture(format("btn/optionstab%", m_tab + 1))) {
			out.setMaterial({tab_tex, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(FRect(float2(0.0f, 0.0f), float2(tab_tex->size2D())));
			out.setMaterial({});
		}
		m_tab_game->setActive(m_tab == 0);
		m_tab_display->setActive(m_tab == 1);
		m_tab_sound->setActive(m_tab == 2);

		// Draw retail yellow stencil header title on the top strip
		const char *title = m_tab == 1 ? "DISPLAY OPTIONS" :
							m_tab == 2 ? "SOUND OPTIONS" :
										 "GAME OPTIONS";
		const auto &stencil = res::getFont("transformers_30");
		// Centred on the riveted title plate of options_top (x 472..700 of 800)
		FRect title_r(fw - 328.0f, 8.0f, fw - 100.0f, 50.0f);
		stencil.draw(out, title_r, {Color(255, 200, 0), ColorId::black, HAlign::center, VAlign::center},
					 title);

		// Display tab: green CRT preview readouts on the two right-hand monitors of options_display
		if(m_tab == 1) {
			{
				const auto &font = res::getFont(WindowStyle::fonts[0]);

				auto drawCrtBay = [&](const IRect &bay) {
					out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
					out.addFilledRect(FRect(bay), FColor(0.02f, 0.07f, 0.03f, 0.90f));
					for(int sy = bay.y() + 2; sy < bay.ey(); sy += 4)
						out.addFilledRect(
							FRect(float(bay.x() + 1), float(sy), float(bay.ex() - 1), float(sy + 1)),
							FColor(0.0f, 0.0f, 0.0f, 0.22f));
					out.addRect(FRect(bay), FColor(0.30f, 0.68f, 0.34f, 0.95f));
				};

				// Upper CRT bay: 12-step gamma brightness gradient + "GAMMA: XX%"
				IRect crt_top = artRect(592, 32, 764, 168);
				drawCrtBay(crt_top);
				font.draw(out, float2(float(crt_top.x() + 10), float(crt_top.y() + 8)),
						  {Color(165, 255, 175), ColorId::black}, "GAMMA PREVIEW");

				int gx0 = crt_top.x() + 12;
				int gx1 = crt_top.ex() - 12;
				int gy0 = crt_top.y() + 36;
				int gy1 = crt_top.y() + 92;
				float step_w = float(gx1 - gx0) / 12.0f;
				float inv_gamma = 1.0f / max(0.35f, m_config.gamma);
				out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
				for(int i = 0; i < 12; i++) {
					float t = float(i + 1) / 12.0f;
					float lum = clamp(std::pow(t, inv_gamma), 0.0f, 1.0f);
					float sx0 = float(gx0) + float(i) * step_w;
					float sx1 = float(gx0) + float(i + 1) * step_w - 1.0f;
					out.addFilledRect(FRect(float2(sx0, float(gy0)), float2(sx1, float(gy1))),
									  FColor(lum * 0.22f, lum * 0.95f, lum * 0.28f, 1.0f));
				}
				out.addRect(FRect(float(gx0 - 1), float(gy0 - 1), float(gx1 + 1), float(gy1 + 1)),
							FColor(0.42f, 0.85f, 0.45f, 0.92f));

				string gamma_txt =
					format("GAMMA: %%", (int)std::lround(m_config.gamma * 100.0f), "%");
				font.draw(out, float2(float(crt_top.x() + 12), float(crt_top.ey() - 32)),
						  {Color(195, 255, 200), ColorId::black}, gamma_txt);

				// Lower CRT bay: "SCROLL: XX%" + level bar + "TOOLTIPS: ON/OFF"
				IRect crt_bot = artRect(592, 270, 764, 402);
				drawCrtBay(crt_bot);
				string scroll_txt =
					format("SCROLL: %%", (int)std::lround(m_config.scroll_speed * 100.0f), "%");
				font.draw(out, float2(float(crt_bot.x() + 12), float(crt_bot.y() + 12)),
						  {Color(165, 255, 175), ColorId::black}, scroll_txt);

				int bx0 = crt_bot.x() + 12;
				int bx1 = crt_bot.ex() - 12;
				int by0 = crt_bot.y() + 42;
				int by1 = crt_bot.y() + 66;
				float scroll_frac = clamp((m_config.scroll_speed - 0.5f) / 1.5f, 0.0f, 1.0f);
				out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
				out.addFilledRect(FRect(float(bx0), float(by0), float(bx1), float(by1)),
								  FColor(0.01f, 0.04f, 0.02f, 0.95f));
				float bw = float(bx1 - bx0 - 2) * scroll_frac;
				if(bw > 1.0f) {
					out.addFilledRect(
						FRect(float(bx0 + 1), float(by0 + 1), float(bx0 + 1) + bw, float(by1 - 1)),
						FColor(0.22f, 0.82f, 0.28f, 0.95f));
				}
				for(int t = 1; t < 10; t++) {
					float tx_tick = float(bx0) + float(bx1 - bx0) * (float(t) / 10.0f);
					out.addFilledRect(FRect(tx_tick - 0.5f, float(by0 + 1), tx_tick + 0.5f,
											float(by1 - 1)),
									  FColor(0.02f, 0.08f, 0.03f, 0.65f));
				}
				out.addRect(FRect(float(bx0), float(by0), float(bx1), float(by1)),
							FColor(0.38f, 0.78f, 0.42f, 0.92f));

				Color tt_col = m_config.show_tooltips ? Color(165, 255, 175) : Color(235, 185, 95);
				font.draw(out, float2(float(crt_bot.x() + 12), float(crt_bot.y() + 86)),
						  {tt_col, ColorId::black},
						  format("TOOLTIPS: %", m_config.show_tooltips ? "ON" : "OFF"));
				font.draw(out, float2(float(crt_bot.x() + 12), float(crt_bot.y() + 106)),
						  {Color(125, 195, 135), ColorId::black},
						  format("RES: %x%", m_config.resolution.x, m_config.resolution.y));
			}
		}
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

	// Rect in options_*.zar body art coordinates (800x483) -> dialog coordinates
	IRect artRect(int x0, int y0, int x1, int y1) const {
		float sx = float(width()) / 800.0f, sy = float(height() - s_top_h - s_bot_h) / 483.0f;
		return IRect(int(x0 * sx), s_top_h + int(y0 * sy), int(x1 * sx), s_top_h + int(y1 * sy));
	}

	void addTabWidget(PWindow w) {
		attach(w);
		m_tab_widgets.push_back(std::move(w));
	}

	void rebuildTabControls() {
		clearTabControls();
		int w = width(), h = height();

		if(m_tab == 0) {
			// 8 retail rotary dials on the riveted plates of back/options_game
			FRect body(0.0f, float(s_top_h), float(w), float(h - s_bot_h));
			auto plate = [&](int idx, int id) {
				FRect r = hud::retailOptionPlateRect(idx, body);
				return make_shared<DialPlateButton>(IRect(int2(r.min()), int2(r.max())), id, idx);
			};
			m_diff_btn = plate(0, 200);
			m_msg_flow_btn = plate(1, 201);
			m_lang_filter_btn = plate(2, 202);
			m_violence_btn = plate(3, 203);
			m_run_mode_btn = plate(4, 204);
			m_formations_btn = plate(5, 205);
			m_turn_based_btn = plate(6, 206);
			m_fast_tb_btn = plate(7, 207);

			addTabWidget(m_diff_btn);
			addTabWidget(m_msg_flow_btn);
			addTabWidget(m_lang_filter_btn);
			addTabWidget(m_violence_btn);
			addTabWidget(m_run_mode_btn);
			addTabWidget(m_formations_btn);
			addTabWidget(m_turn_based_btn);
			addTabWidget(m_fast_tb_btn);
		} else if(m_tab == 1) {
			// Controls sit on the panels of back/options_display.zar: the wide CRT (50,50)-(400,180)
			// holds the mode rows, the two plates below hold gamma / scroll / tooltips. The CRT
			// previews in the right-hand monitors are drawn in drawContents.
			auto cur = make_shared<TextBox>(
				artRect(60, 58, 390, 80),
				format("Current: %x% (%)", m_cur_res.x, m_cur_res.y,
					   m_cur_fullscreen ? "Fullscreen" : "Windowed")
					.c_str());
			cur->setFont(WindowStyle::fonts[0]);
			addTabWidget(cur);
			m_res_btn = make_shared<Button>(artRect(60, 88, 390, 120), "", 300);
			addTabWidget(m_res_btn);
			m_fullscreen_btn = make_shared<Button>(artRect(60, 128, 390, 160), "", 301);
			addTabWidget(m_fullscreen_btn);

			// left plate (50,255)-(236,326): gamma; right plate (282,258)-(481,366): scroll, tooltips
			addTabWidget(make_shared<Button>(artRect(54, 262, 84, 290), "-", 302));
			m_gamma_lbl = make_shared<Button>(artRect(86, 262, 202, 290), "", 999);
			addTabWidget(m_gamma_lbl);
			addTabWidget(make_shared<Button>(artRect(204, 262, 232, 290), "+", 303));

			addTabWidget(make_shared<Button>(artRect(290, 268, 320, 298), "-", 304));
			m_scroll_lbl = make_shared<Button>(artRect(322, 268, 440, 298), "", 999);
			addTabWidget(m_scroll_lbl);
			addTabWidget(make_shared<Button>(artRect(442, 268, 472, 298), "+", 305));

			m_tooltips_btn = make_shared<Button>(artRect(290, 314, 472, 344), "", 306);
			addTabWidget(m_tooltips_btn);
		} else {
			// back/options_sound.zar: four slider rails (x 30..430) take the four retail channels
			// (master, music, sound fx, speech); FreeFT's extra movie / ambient channels go on the CRT.
			auto addVolRow = [&](IRect row, int dec_id, int inc_id, const char *label, int ch_idx,
								 PSoundSlider &slider) {
				int bw = row.height() + 4;
				addTabWidget(make_shared<Button>(IRect(row.x(), row.y(), row.x() + bw, row.ey()),
												 "-", dec_id));
				slider = make_shared<SoundSlider>(
					IRect(row.x() + bw + 4, row.y(), row.ex() - bw - 4, row.ey()), label, ch_idx);
				addTabWidget(slider);
				addTabWidget(make_shared<Button>(IRect(row.ex() - bw, row.y(), row.ex(), row.ey()),
												 "+", inc_id));
			};
			addVolRow(artRect(36, 227, 424, 253), 400, 401, "MASTER", 0, m_master_lbl);
			addVolRow(artRect(36, 285, 424, 311), 406, 407, "MUSIC", 3, m_music_lbl);
			addVolRow(artRect(36, 343, 424, 369), 402, 403, "SFX", 1, m_sfx_lbl);
			addVolRow(artRect(36, 401, 424, 427), 404, 405, "SPEECH", 2, m_voice_lbl);
			addVolRow(artRect(60, 72, 390, 98), 408, 409, "MOVIES", 4, m_movies_lbl);
			addVolRow(artRect(60, 122, 390, 148), 410, 411, "AMBIENT", 5, m_ambient_lbl);
		}
		refreshLabels();
	}

	void refreshLabels() {
		{
			const PButton *plates[8] = {&m_diff_btn,	&m_msg_flow_btn,   &m_lang_filter_btn,
										&m_violence_btn, &m_run_mode_btn,	&m_formations_btn,
										&m_turn_based_btn, &m_fast_tb_btn};
			const int values[8] = {m_config.difficulty,	m_config.message_flow,
								   m_config.language_filter ? 1 : 0, m_config.violence_level,
								   m_config.run_mode,		m_config.formations_on ? 1 : 0,
								   m_config.turn_based_mode, m_config.fast_turn_based ? 1 : 0};
			for(int i = 0; i < 8; i++)
				if(auto *dial = dynamic_cast<DialPlateButton *>(plates[i]->get()))
					dial->setValue(values[i]);
		}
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
				format("SCROLL: %%", (int)std::lround(m_config.scroll_speed * 100.0f), "%")
					.c_str());
		if(m_tooltips_btn)
			m_tooltips_btn->setText(
				format("TOOLTIPS: %", m_config.show_tooltips ? "On" : "Off").c_str());

		if(m_master_lbl)
			m_master_lbl->setValue(m_config.master_volume);
		if(m_sfx_lbl)
			m_sfx_lbl->setValue(m_config.sfx_volume);
		if(m_voice_lbl)
			m_voice_lbl->setValue(m_config.voice_volume);
		if(m_music_lbl)
			m_music_lbl->setValue(m_config.music_volume);
		if(m_movies_lbl)
			m_movies_lbl->setValue(m_config.movies_volume);
		if(m_ambient_lbl)
			m_ambient_lbl->setValue(m_config.ambient_volume);
	}

	Config m_config;
	Config m_initial_config;
	int2 m_cur_res;
	bool m_cur_fullscreen = false;
	int m_tab = 0;
	shared_ptr<OptionsTabButton> m_tab_game, m_tab_display, m_tab_sound;
	vector<PWindow> m_tab_widgets;
	PButton m_diff_btn, m_msg_flow_btn, m_lang_filter_btn, m_violence_btn;
	PButton m_run_mode_btn, m_formations_btn, m_turn_based_btn, m_fast_tb_btn;
	PButton m_res_btn, m_fullscreen_btn, m_gamma_lbl, m_scroll_lbl, m_tooltips_btn;
	PSoundSlider m_master_lbl, m_sfx_lbl, m_voice_lbl, m_music_lbl, m_movies_lbl, m_ambient_lbl;
};

struct PremadeInitiate {
	const char *name;
	bool female;
	int age;
	int race_idx;
	int stats[7]; // S, P, E, C, I, A, L
	int tags[3];  // 3 default SkillId indices
	const char *portrait;
	const char *fallback_portrait;
	const char *role;
	const char *bio;
};

static constexpr PremadeInitiate s_premade_initiates[] = {
	{"Mick", false, 25, 0, {6, 7, 6, 5, 6, 6, 4},
	 {(int)SkillId::small_guns, (int)SkillId::first_aid, (int)SkillId::outdoorsman},
	 "char/CORE_prefab1", "char/mp_hm01", "Rifleman / Field Medic",
	 "Balanced Brotherhood initiate trained in small arms, field medicine, and wasteland survival. Reliable squad leader for any tactical assignment."},
	{"Rex", false, 26, 0, {6, 5, 7, 4, 5, 8, 5},
	 {(int)SkillId::small_guns, (int)SkillId::sneak, (int)SkillId::outdoorsman},
	 "char/CORE_rex", "char/CORE_prefab2", "Point Man / Scout",
	 "Steadfast Brotherhood scout and frontline rifleman. Excels at reconnaissance, flanking maneuvers, and holding ground under heavy fire."},
	{"Farsight", true, 23, 0, {5, 9, 5, 4, 6, 7, 4},
	 {(int)SkillId::small_guns, (int)SkillId::sneak, (int)SkillId::outdoorsman},
	 "char/mp_hf01", "char/mp_hf02", "Sharpshooter / Recon",
	 "Eagle-eyed marksman with keen perception and steady nerves. Eliminates high-priority targets from concealment before they can return fire."},
	{"Jax", false, 29, 0, {9, 5, 8, 4, 4, 6, 4},
	 {(int)SkillId::big_guns, (int)SkillId::melee, (int)SkillId::throwing},
	 "char/CORE_prefab4", "char/mp_hm03", "Heavy Weapons / Breacher",
	 "Broad-shouldered bruiser built to absorb punishment, carry heavy ordnance, and clear fortified rooms with overwhelming firepower."},
	{"Stitch", false, 27, 0, {5, 6, 6, 6, 8, 5, 4},
	 {(int)SkillId::first_aid, (int)SkillId::doctor, (int)SkillId::science},
	 "char/mp_hm04", "char/CORE_prefab2", "Combat Medic / Tech",
	 "Dedicated battlefield surgeon and technical specialist. Keeps squadmates on their feet and decodes pre-war terminals under pressure."},
	{"Ice", true, 22, 0, {5, 7, 5, 5, 8, 6, 4},
	 {(int)SkillId::energy_weapons, (int)SkillId::lockpick, (int)SkillId::science},
	 "char/mp_hf02", "char/CORE_prefab3", "Infiltrator / Energy Tech",
	 "Cool-headed security specialist adept at bypassing locks, hacking defense grids, and wielding advanced Brotherhood energy weaponry."},
};

static constexpr const char *s_race_labels[] = {
	"Human", "Super Mutant", "Ghoul", "Deathclaw", "Robot"};
static constexpr const char *s_race_ids[] = {
	"human", "super_mutant", "ghoul", "deathclaw", "robot"};
static constexpr const char *s_stat_names[7] = {
	"STR", "PER", "END", "CHR", "INT", "AGL", "LCK"};

string specialRatingWord(int val) { return game::retailStatRatingWord(val); }

Color specialRatingColor(int val) {
	if(val <= 3)
		return Color(235, 130, 110);
	if(val <= 5)
		return Color(210, 220, 185);
	if(val <= 7)
		return Color(165, 240, 175);
	if(val <= 9)
		return Color(255, 220, 100);
	return Color(120, 255, 230);
}

void drawWrappedText(Canvas2D &out, const Font &font, float x, float y, float max_w, float line_h,
					 Color col, const string &text) {
	size_t pos = 0;
	string cur;
	while(pos < text.size()) {
		size_t sp = text.find(' ', pos);
		string word = (sp == string::npos) ? text.substr(pos) : text.substr(pos, sp - pos);
		pos = (sp == string::npos) ? text.size() : sp + 1;
		string cand = cur.empty() ? word : (cur + " " + word);
		if(!cur.empty() && float(font.evalExtents(cand).width()) > max_w) {
			font.draw(out, float2(x, y), {col, ColorId::black}, cur);
			y += line_h;
			cur = word;
		} else {
			cur = cand;
		}
	}
	if(!cur.empty())
		font.draw(out, float2(x, y), {col, ColorId::black}, cur);
}

class SelectCharDialog : public ui::Window {
  public:
	SelectCharDialog(const IRect &rect) : Window(rect) {
		Config cfg("game");
		m_difficulty = clamp(cfg.difficulty, 0, 3);
		m_tough_guy = cfg.tough_guy;

		int w = width(), h = height();

		// Top-right initiate switcher: < | Name (i/N) | >
		attach(make_shared<Button>(IRect(380, 12, 418, 40), "<", 10));
		attach(make_shared<Button>(IRect(w - 54, 12, w - 16, 40), ">", 11));

		// Left-lower campaign settings
		m_diff_btn = make_shared<Button>(IRect(18, 422, 342, 450), "", 50);
		attach(m_diff_btn);
		m_tough_btn = make_shared<Button>(IRect(18, 456, 342, 484), "", 51);
		attach(m_tough_btn);

		// Footer action bar: TAKE | MODIFY | CREATE | BACK
		int fy0 = h - 42, fy1 = h - 12;
		int gap = 10;
		int bw = (w - 36 - gap * 3) / 4;
		attach(make_shared<Button>(IRect(18, fy0, 18 + bw, fy1), "TAKE", 1));
		attach(make_shared<Button>(IRect(18 + (bw + gap), fy0, 18 + bw * 2 + gap, fy1), "MODIFY", 2));
		attach(make_shared<Button>(IRect(18 + (bw + gap) * 2, fy0, 18 + bw * 3 + gap * 2, fy1), "CREATE", 3));
		attach(make_shared<Button>(IRect(18 + (bw + gap) * 3, fy0, w - 18, fy1), "BACK", 0));

		refreshLabels();
	}

	const char *typeName() const override { return "SelectCharDialog"; }

	void onInput(const InputState &state) override {
		if(state.isKeyDown(InputKey::left)) {
			m_idx = (m_idx + arraySize(s_premade_initiates) - 1) % arraySize(s_premade_initiates);
			return;
		}
		if(state.isKeyDown(InputKey::right)) {
			m_idx = (m_idx + 1) % arraySize(s_premade_initiates);
			return;
		}
		Window::onInput(state);
	}

	bool onEvent(const Event &event) override {
		if(event.type == Event::button_clicked) {
			if(event.value == 0) { // BACK
				close(0);
				return true;
			}
			if(event.value == 1) { // TAKE
				commitSelectedInitiate();
				close(1);
				return true;
			}
			if(event.value == 2) { // MODIFY chosen initiate
				saveDifficultyConfig();
				close(100 + m_idx);
				return true;
			}
			if(event.value == 3) { // CREATE blank custom initiate
				saveDifficultyConfig();
				close(2);
				return true;
			}
			if(event.value == 10) { // <
				m_idx = (m_idx + arraySize(s_premade_initiates) - 1) % arraySize(s_premade_initiates);
				return true;
			}
			if(event.value == 11) { // >
				m_idx = (m_idx + 1) % arraySize(s_premade_initiates);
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
		int w = width(), h = height();
		FRect r(float2(0, 0), float2(w, h));

		// Retail back/sel_char.zar with back/CharCreate fallback, NO heavy dark veil
		PVImageView back = res::getGuiTexture("back/sel_char");
		if(!back)
			back = res::getGuiTexture("back/CharCreate");
		if(!back)
			back = res::getGuiTexture("back/Menu");
		if(back) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addRect(r, FColor(0.45f, 0.38f, 0.26f, 0.95f));
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}

		const auto &p = s_premade_initiates[m_idx];
		const auto &font = res::getFont(WindowStyle::fonts[0]);
		const auto &stencil = res::getFont("transformers_20");

		// Retail yellow stencil header
		stencil.draw(out, float2(18.0f, 12.0f), {Color(255, 200, 0), ColorId::black},
					 "SELECT CHARACTER");

		// Initiate name & index box between < and >
		IRect name_box(422, 12, w - 58, 40);
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(FRect(name_box), FColor(0.02f, 0.06f, 0.03f, 0.86f));
		out.addRect(FRect(name_box), FColor(0.35f, 0.58f, 0.34f, 0.94f));
		string hdr = format("%  ( % / % )", p.name, m_idx + 1, (int)arraySize(s_premade_initiates));
		IRect hext = font.evalExtents(hdr);
		font.draw(out,
				  float2(float(name_box.x() + (name_box.width() - hext.width()) / 2),
						 float(name_box.y() + 5)),
				  {Color(255, 215, 70), ColorId::black}, hdr);

		auto drawCrtBox = [&](const IRect &box) {
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(FRect(box), FColor(0.02f, 0.06f, 0.03f, 0.84f));
			out.addRect(FRect(box), FColor(0.32f, 0.52f, 0.30f, 0.92f));
		};

		// Left-upper: Identity + SPECIAL with rating words
		IRect spec_box(18, 52, 342, 286);
		drawCrtBox(spec_box);
		float lx = float(spec_box.x() + 12);
		float ly = float(spec_box.y() + 10);
		font.draw(out, float2(lx, ly), {Color(255, 200, 0), ColorId::black},
				  format("NAME: %", p.name));
		ly += 22.0f;
		font.draw(out, float2(lx, ly), {Color(195, 235, 200), ColorId::black},
				  format("Age: %   Sex: %   Race: %", p.age, p.female ? "Female" : "Male",
						 s_race_labels[p.race_idx]));
		ly += 24.0f;
		out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(
			FRect(float(spec_box.x() + 8), ly, float(spec_box.ex() - 8), ly + 1.0f),
			FColor(0.30f, 0.50f, 0.30f, 0.75f));
		ly += 8.0f;
		font.draw(out, float2(lx, ly), {Color(255, 200, 0), ColorId::black}, "SPECIAL ATTRIBUTES");
		ly += 22.0f;
		for(int i = 0; i < 7; i++) {
			int val = p.stats[i];
			font.draw(out, float2(lx, ly), {Color(195, 235, 200), ColorId::black}, s_stat_names[i]);
			font.draw(out, float2(lx + 68.0f, ly), {Color(255, 220, 90), ColorId::black},
					  format("%", val));
			font.draw(out, float2(lx + 112.0f, ly), {specialRatingColor(val), ColorId::black},
					  specialRatingWord(val));
			ly += 20.0f;
		}

		// Left-middle: 3 Tagged Skills
		IRect tag_box(18, 296, 342, 412);
		drawCrtBox(tag_box);
		float tx = float(tag_box.x() + 12);
		float ty = float(tag_box.y() + 10);
		font.draw(out, float2(tx, ty), {Color(255, 200, 0), ColorId::black},
				  "TAGGED SKILLS (+20%)");
		ty += 26.0f;
		SoldierRPG base_rpg;
		base_rpg.str = p.stats[0];
		base_rpg.per = p.stats[1];
		base_rpg.end = p.stats[2];
		base_rpg.cha = p.stats[3];
		base_rpg.intel = p.stats[4];
		base_rpg.agi = p.stats[5];
		base_rpg.lck = p.stats[6];
		base_rpg.race = s_race_ids[p.race_idx];
		base_rpg.tag_skills = {p.tags[0], p.tags[1], p.tags[2]};
		SinglePlayerMode::finalizeNewSoldier(base_rpg);
		for(int i = 0; i < 3; i++) {
			int sk = p.tags[i];
			int val = base_rpg.skills[sk];
			font.draw(out, float2(tx, ty), {Color(145, 245, 155), ColorId::black},
					  stdFormat("[*] %s", SoldierRPG::skillName(sk)));
			font.draw(out, float2(float(tag_box.ex() - 56), ty),
					  {Color(255, 220, 90), ColorId::black}, stdFormat("%d%%", val));
			ty += 24.0f;
		}

		// Right-upper-left: Portrait Preview
		IRect port_box(356, 52, 488, 234);
		drawCrtBox(port_box);
		PVImageView port = res::getGuiTexture(p.portrait);
		if(!port)
			port = res::getGuiTexture(p.fallback_portrait);
		if(!port)
			port = res::getGuiTexture("char/no_char");
		if(port) {
			FRect pr(float(port_box.x() + 4), float(port_box.y() + 4), float(port_box.ex() - 4),
					 float(port_box.ey() - 4));
			out.setMaterial({port, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(pr);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addRect(pr, FColor(0.32f, 0.56f, 0.32f, 0.85f));
		}

		// Right-upper-right: Derived Stats
		IRect drv_box(498, 52, w - 18, 234);
		drawCrtBox(drv_box);
		int hp = 15 + p.stats[0] + 2 * p.stats[2];
		int ap = 6 + (p.stats[5] + 1) / 2;
		int ac = p.stats[5];
		int carry = 25 + p.stats[0] * 25;
		int crit = p.stats[6];

		float dx = float(drv_box.x() + 10);
		float dy = float(drv_box.y() + 10);
		font.draw(out, float2(dx, dy), {Color(255, 200, 0), ColorId::black}, "DERIVED STATS");
		dy += 24.0f;
		font.draw(out, float2(dx, dy), {Color(195, 235, 200), ColorId::black},
				  format("HP:       %", hp));
		dy += 20.0f;
		font.draw(out, float2(dx, dy), {Color(195, 235, 200), ColorId::black},
				  format("AP:       %", ap));
		dy += 20.0f;
		font.draw(out, float2(dx, dy), {Color(195, 235, 200), ColorId::black},
				  format("AC:       %", ac));
		dy += 20.0f;
		font.draw(out, float2(dx, dy), {Color(195, 235, 200), ColorId::black},
				  format("Carry Wt: %", carry));
		dy += 20.0f;
		// No Sequence: retail creation does not show it (retail_lab FINDINGS §17)
		font.draw(out, float2(dx, dy), {Color(195, 235, 200), ColorId::black},
				  format("Crit:     %%", crit, "%"));

		// Right-lower: Initiate Bio
		IRect bio_box(356, 246, w - 18, 484);
		drawCrtBox(bio_box);
		float bx = float(bio_box.x() + 12);
		float by = float(bio_box.y() + 10);
		font.draw(out, float2(bx, by), {Color(255, 200, 0), ColorId::black}, "INITIATE DOSSIER");
		by += 24.0f;
		font.draw(out, float2(bx, by), {Color(150, 235, 165), ColorId::black},
				  format("Specialty: %", p.role));
		by += 26.0f;
		drawWrappedText(out, font, bx, by, float(bio_box.width() - 24), 21.0f,
						Color(195, 235, 200), p.bio);
		font.draw(out, float2(bx, float(bio_box.ey() - 32)),
				  {m_tough_guy ? Color(255, 160, 80) : Color(150, 195, 155), ColorId::black},
				  m_tough_guy ? "Mission 1: Brahmin Wood (Ironman)" : "Mission 1: Brahmin Wood");
	}

  private:
	void refreshLabels() {
		if(m_diff_btn)
			m_diff_btn->setText(format("DIFFICULTY: %", difficultyName(m_difficulty)).c_str());
		if(m_tough_btn)
			m_tough_btn->setText(
				format("TOUGH GUY MODE: %", m_tough_guy ? "On" : "Off").c_str());
	}

	void saveDifficultyConfig() const {
		Config cfg("game");
		cfg.difficulty = clamp(m_difficulty, 0, 3);
		cfg.tough_guy = m_tough_guy;
		cfg.save();
	}

	void commitSelectedInitiate() const {
		const auto &p = s_premade_initiates[m_idx];
		saveDifficultyConfig();

		SinglePlayerMode::campaignState() = game::CampaignState();
		auto &cs = SinglePlayerMode::campaignState();
		cs.difficulty = static_cast<game::Difficulty>(clamp(m_difficulty, 0, 3));
		cs.tough_guy = m_tough_guy;
		cs.squad_roster = {p.name};

		SoldierRPG rpg;
		rpg.str = p.stats[0];
		rpg.per = p.stats[1];
		rpg.end = p.stats[2];
		rpg.cha = p.stats[3];
		rpg.intel = p.stats[4];
		rpg.agi = p.stats[5];
		rpg.lck = p.stats[6];
		rpg.race = s_race_ids[p.race_idx];
		rpg.actor_proto = p.female ? "female" : "male";
		{
			string port = p.portrait ? string(p.portrait) : string();
			if(port.starts_with("char/"))
				port = port.substr(5);
			rpg.portrait_icon = port;
		}
		rpg.tag_skills = {p.tags[0], p.tags[1], p.tags[2]};
		SinglePlayerMode::finalizeNewSoldier(rpg);
		cs.soldiers[p.name] = rpg;
	}

	PButton m_diff_btn, m_tough_btn;
	int m_idx = 0;
	int m_difficulty = 1;
	bool m_tough_guy = false;
};

class CharCreateDialog : public ui::Window {
  public:
	static constexpr const char *s_trait_names[16] = {
		"Fast Metabolism", "Bruiser",      "Small Frame",   "One Hander",
		"Finesse",         "Kamikaze",     "Heavy Handed",  "Fast Shot",
		"Bloody Mess",     "Jinxed",       "Good Natured",  "Chem Reliant",
		"Chem Resistant",  "Night Person", "Skilled",       "Gifted",
	};
	static constexpr int s_tag_skill_ids[18] = {
		(int)SkillId::small_guns,     (int)SkillId::big_guns,
		(int)SkillId::energy_weapons, (int)SkillId::unarmed,
		(int)SkillId::melee,          (int)SkillId::throwing,
		(int)SkillId::first_aid,      (int)SkillId::doctor,
		(int)SkillId::sneak,          (int)SkillId::lockpick,
		(int)SkillId::steal,          (int)SkillId::traps,
		(int)SkillId::science,        (int)SkillId::repair,
		(int)SkillId::pilot,          (int)SkillId::barter,
		(int)SkillId::gambling,       (int)SkillId::outdoorsman,
	};

	CharCreateDialog(const IRect &rect, int initial_premade_idx = -1) : Window(rect) {
		Config cfg("game");
		m_difficulty = clamp(cfg.difficulty, 0, 3);
		m_tough_guy = cfg.tough_guy;
		m_tag_skills = {(int)SkillId::small_guns, (int)SkillId::sneak, (int)SkillId::outdoorsman};

		int w = width(), h = height();

		// Top bar (y = 10..36): Name | Sex | Age (-/val/+) | Race | Preset
		int top_y = 10, top_h = 26;
		// CName: opens the input_single "Change Name:" popup (catalogue §4d.2)
		m_name_btn = make_shared<Button>(IRect(14, top_y, 180, top_y + top_h), "", 15);
		attach(m_name_btn);

		m_sex_btn = make_shared<Button>(IRect(184, top_y, 258, top_y + top_h), "", 12);
		attach(m_sex_btn);

		attach(make_shared<Button>(IRect(262, top_y, 284, top_y + top_h), "-", 13));
		m_age_btn = make_shared<Button>(IRect(286, top_y, 342, top_y + top_h), "", 999);
		attach(m_age_btn);
		attach(make_shared<Button>(IRect(344, top_y, 366, top_y + top_h), "+", 14));

		m_race_btn = make_shared<Button>(IRect(370, top_y, 516, top_y + top_h), "", 11);
		attach(m_race_btn);

		m_premade_btn = make_shared<Button>(IRect(520, top_y, w - 14, top_y + top_h), "", 10);
		attach(m_premade_btn);

		// Left column: 7 SPECIAL stats with -/+ buttons + rating words (x = 14..234, y = 60..232)
		int sy = 60;
		int srow_h = 22;
		int sstep = 25;
		for(int i = 0; i < 7; i++) {
			attach(make_shared<Button>(IRect(14, sy, 38, sy + srow_h), "-", 20 + i * 2));
			m_stat_btns[i] = make_shared<Button>(IRect(40, sy, 208, sy + srow_h), "", 999);
			attach(m_stat_btns[i]);
			attach(make_shared<Button>(IRect(210, sy, 234, sy + srow_h), "+", 21 + i * 2));
			sy += sstep;
		}

		// Lower-left: all 16 retail Optional Traits (compact 2x8 grid, x = 14..404, y = 260..457)
		int ty0 = 260;
		int trow_h = 22;
		int tstep = 25;
		for(int i = 0; i < 16; i++) {
			int col = i % 2;
			int row = i / 2;
			int tx0 = col == 0 ? 14 : 212;
			int tx1 = col == 0 ? 206 : 404;
			int ty = ty0 + row * tstep;
			m_trait_btns[i] = make_shared<Button>(IRect(tx0, ty, tx1, ty + trow_h), "", 100 + i);
			attach(m_trait_btns[i]);
		}

		// Right column: all 18 retail Tag Skills (compact 2x9 grid, x = 410..w-14, y = 60..344)
		int rx0 = 410, rx1 = w - 14;
		int rcol_w = (rx1 - rx0 - 4) / 2;
		int ky0 = 60;
		int krow_h = 22;
		int kstep = 25;
		for(int i = 0; i < 18; i++) {
			int col = i % 2;
			int row = i / 2;
			int kx0 = col == 0 ? rx0 : (rx0 + rcol_w + 4);
			int kx1 = col == 0 ? (rx0 + rcol_w) : rx1;
			int ky = ky0 + row * kstep;
			m_tag_btns[i] = make_shared<Button>(IRect(kx0, ky, kx1, ky + krow_h), "", 200 + i);
			attach(m_tag_btns[i]);
		}

		// Portrait and sprite preview with ArrowL/ArrowR (retail CharCreate right panel)
		{
			IRect pr = portraitRect(), sr = spriteRect();
			m_portrait_btns[0] = make_shared<Button>(IRect(pr.x() - 24, pr.y() + 38, pr.x() - 2, pr.y() + 62), "<", 16);
			m_portrait_btns[1] = make_shared<Button>(IRect(pr.ex() + 2, pr.y() + 38, pr.ex() + 24, pr.y() + 62), ">", 17);
			m_rotate_btns[0] = make_shared<Button>(IRect(sr.x() - 24, sr.y() + 38, sr.x() - 2, sr.y() + 62), "<", 18);
			m_rotate_btns[1] = make_shared<Button>(IRect(sr.ex() + 2, sr.y() + 38, sr.ex() + 24, sr.y() + 62), ">", 19);
			for(auto *b : {&m_portrait_btns[0], &m_portrait_btns[1], &m_rotate_btns[0], &m_rotate_btns[1]})
				attach(*b);
		}

		m_diff_btn = make_shared<Button>(IRect(rx0, 412, rx1, 436), "", 50);
		attach(m_diff_btn);
		m_tough_btn = make_shared<Button>(IRect(rx0, 440, rx1, 464), "", 51);
		attach(m_tough_btn);

		// Bottom bar: START CAMPAIGN | CANCEL
		attach(make_shared<Button>(IRect(w - 284, h - 40, w - 124, h - 10), "START CAMPAIGN", 1));
		attach(make_shared<Button>(IRect(w - 114, h - 40, w - 14, h - 10), "CANCEL", 0));

		if(initial_premade_idx >= 0 && initial_premade_idx < arraySize(s_premade_initiates))
			applyPremade(initial_premade_idx);
		else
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
			if(event.value == 10) { // Cycle Custom -> 6 premade initiates
				int total = arraySize(s_premade_initiates);
				m_premade_idx = (m_premade_idx + 2) % (total + 1) - 1;
				if(m_premade_idx >= 0) {
					applyPremade(m_premade_idx);
				} else {
					m_name = "Initiate";
					m_portrait_idx = 0;
					m_female = false;
					m_age = 24;
					m_race_idx = 0;
					int def_stats[7] = {6, 6, 6, 5, 6, 6, 5};
					for(int i = 0; i < 7; i++)
						m_stats[i] = def_stats[i];
					m_tag_skills = {(int)SkillId::small_guns, (int)SkillId::sneak,
									(int)SkillId::outdoorsman};
					refreshLabels();
				}
				return true;
			}
			if(event.value == 11) { // Cycle race
				m_race_idx = (m_race_idx + 1) % arraySize(s_race_labels);
				const auto &race = game::retail::raceRules(s_race_ids[m_race_idx]);
				for(int i = 0; i < 7; i++)
					m_stats[i] = clamp(m_stats[i], race.stat_min[i], race.stat_max[i]);
				// The trait list is per race (optional + racial traits, perks.xml races)
				for(int n = (int)m_selected_traits.size() - 1; n >= 0; n--)
					if(!hasTraitSlot(m_selected_traits[n]))
						m_selected_traits.erase(m_selected_traits.begin() + n);
				m_portrait_idx = 0;
				while((int)m_tag_skills.size() > maxTagSkills())
					m_tag_skills.pop_back();
				refreshLabels();
				return true;
			}
			if(event.value == 15) { // CName -> input_single
				m_name_popup = make_shared<io::InputSingleDialog>(
					size() / 2, locale::get("charCreate_nameTitle", "NAME"),
					locale::get("charCreate_nameSub", "Change Name:"), m_name, 16);
				attach(m_name_popup, true);
				return true;
			}
			if(event.value == 16 || event.value == 17) { // portrait ArrowL / ArrowR
				int count = max(1, (int)portraitList().size());
				m_portrait_idx = (m_portrait_idx + (event.value == 17 ? 1 : count - 1)) % count;
				return true;
			}
			if(event.value == 18 || event.value == 19) { // rotate the sprite preview
				m_preview_dir = (m_preview_dir + (event.value == 19 ? 1 : 7)) % 8;
				return true;
			}
			if(event.value == 12) { // Toggle sex
				m_female = !m_female;
				m_portrait_idx = 0;
				refreshLabels();
				return true;
			}
			if(event.value == 13) { // Age -
				m_age = max(16, m_age - 1);
				refreshLabels();
				return true;
			}
			if(event.value == 14) { // Age +
				m_age = min(35, m_age + 1);
				refreshLabels();
				return true;
			}
			if(event.value >= 20 && event.value < 34) {
				int idx = (event.value - 20) / 2;
				bool inc = ((event.value - 20) % 2) == 1;
				const auto &race = game::retail::raceRules(s_race_ids[m_race_idx]);
				if(inc) {
					if(pointsLeft() > 0 && m_stats[idx] < race.stat_max[idx])
						m_stats[idx]++;
				} else {
					if(m_stats[idx] > race.stat_min[idx])
						m_stats[idx]--;
				}
				m_premade_idx = -1;
				refreshLabels();
				return true;
			}
			if(event.value >= 100 && event.value < 116) { // Toggle trait (max 2)
				string tname = traitName(event.value - 100);
				auto it = std::find(m_selected_traits.begin(), m_selected_traits.end(), tname);
				if(it != m_selected_traits.end()) {
					m_selected_traits.erase(it);
				} else if(m_selected_traits.size() < 2) {
					m_selected_traits.push_back(tname);
				}
				refreshLabels();
				return true;
			}
			if(event.value >= 200 && event.value < 218) { // Toggle tag skill (max 3)
				int sk = s_tag_skill_ids[event.value - 200];
				auto it = std::find(m_tag_skills.begin(), m_tag_skills.end(), sk);
				if(it != m_tag_skills.end()) {
					m_tag_skills.erase(it);
				} else if((int)m_tag_skills.size() < maxTagSkills()) {
					m_tag_skills.push_back(sk);
				}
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
		} else if(event.type == Event::window_closed && m_name_popup &&
				  event.source == m_name_popup.get()) {
			if(event.value == 1) {
				string name = m_name_popup->text();
				size_t first = name.find_first_not_of(" \t");
				size_t last = name.find_last_not_of(" \t");
				if(first != string::npos)
					m_name = name.substr(first, last - first + 1);
			}
			m_name_popup.reset();
			refreshLabels();
			return true;
		} else if(event.type == Event::escape) {
			if(m_name_popup)
				return false;
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		int w = width(), h = height();
		FRect r(float2(0, 0), float2(w, h));
		PVImageView back = res::getGuiTexture("back/CharCreate");
		if(!back)
			back = res::getGuiTexture("back/CharReview");
		if(!back)
			back = res::getGuiTexture("back/Menu");
		if(back) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r);
			// Subtle tint only (<= 0.12) so native retail CharCreate.zar artwork shines through
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r, FColor(0.02f, 0.03f, 0.02f, 0.10f));
			out.addRect(r, FColor(0.45f, 0.38f, 0.26f, 0.95f));
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}

		const auto &font = res::getFont(WindowStyle::fonts[0]);

		// Left column header: SPECIAL + Points Left
		int pts = pointsLeft();
		Color pts_col = pts > 0 ? Color(255, 210, 60) : Color(160, 235, 165);
		font.draw(out, float2(16.0f, 42.0f), {pts_col, ColorId::black},
				  format("SPECIAL  Points Left: %", pts));

		// Middle-upper: Derived Stats CRT box (x = 240..404, y = 44..234)
		IRect info_box(240, 44, 404, 234);
		out.setMaterial({});
		out.addFilledRect(FRect(info_box), FColor(0.02f, 0.06f, 0.03f, 0.84f));
		out.addRect(FRect(info_box), FColor(0.32f, 0.50f, 0.30f, 0.92f));

		bool has_kamikaze = hasTrait("Kamikaze");
		bool has_small_frame = hasTrait("Small Frame");
		bool has_finesse = hasTrait("Finesse");
		bool has_bruiser = hasTrait("Bruiser");

		int hp = 15 + m_stats[0] + 2 * m_stats[2];
		int ap = max(1, 6 + (m_stats[5] + 1) / 2 - (has_bruiser ? 2 : 0));
		int ac = has_kamikaze ? 0 : m_stats[5];
		int carry = 25 + m_stats[0] * (has_small_frame ? 15 : 25);
		int crit = m_stats[6] + (has_finesse ? 10 : 0);

		float ix = float(info_box.x() + 10);
		float iy = float(info_box.y() + 8);
		font.draw(out, float2(ix, iy), {Color(255, 200, 0), ColorId::black}, "DERIVED STATS");
		iy += 24.0f;
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("HP:        %", hp));
		iy += 20.0f;
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("AP:        %", ap));
		iy += 20.0f;
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("AC:        %", ac));
		iy += 20.0f;
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("Carry Wt:  %", carry));
		iy += 20.0f;
		// No Sequence: retail creation does not show it (retail_lab FINDINGS §17)
		font.draw(out, float2(ix, iy), {Color(195, 235, 200), ColorId::black},
				  format("Crit:      %%", crit, "%"));
		iy += 22.0f;
		font.draw(out, float2(ix, iy), {Color(150, 195, 155), ColorId::black},
				  format("Age %, %", m_age, m_female ? "Female" : "Male"));

		// Lower-left: 16 Optional Traits header + active trait highlight borders
		font.draw(out, float2(16.0f, 240.0f), {Color(255, 200, 0), ColorId::black},
				  format("OPTIONAL TRAITS  (%/2 Selected)", (int)m_selected_traits.size()));
		for(int i = 0; i < 16; i++) {
			if(m_trait_btns[i] && hasTrait(traitName(i))) {
				IRect br = m_trait_btns[i]->rect();
				out.setMaterial({});
				out.addRect(FRect(float(br.x() - 1), float(br.y() - 1), float(br.ex() + 1),
								  float(br.ey() + 1)),
							FColor(0.95f, 0.80f, 0.18f, 0.98f));
			}
		}

		// Summary & Mission 1 strip (x = 14..404, y = 464..h-10) — plenty of room, never clips
		IRect status_strip(14, 464, 404, h - 10);
		out.setMaterial({});
		out.addFilledRect(FRect(status_strip), FColor(0.02f, 0.06f, 0.03f, 0.84f));
		out.addRect(FRect(status_strip), FColor(0.32f, 0.50f, 0.30f, 0.90f));
		string trait_summary = "Traits: ";
		if(m_selected_traits.empty()) {
			trait_summary += "None (max 2)";
		} else {
			for(size_t i = 0; i < m_selected_traits.size(); i++) {
				if(i > 0)
					trait_summary += ", ";
				trait_summary += m_selected_traits[i];
			}
		}
		font.draw(out, float2(float(status_strip.x() + 10), float(status_strip.y() + 8)),
				  {Color(195, 235, 200), ColorId::black}, trait_summary);
		if(m_tough_guy) {
			font.draw(out, float2(float(status_strip.x() + 10), float(status_strip.y() + 34)),
					  {Color(255, 160, 80), ColorId::black},
					  "Mission 1: Brahmin Wood  (Tough Guy)");
		} else {
			font.draw(out, float2(float(status_strip.x() + 10), float(status_strip.y() + 34)),
					  {Color(150, 210, 160), ColorId::black}, "Mission 1: Brahmin Wood");
		}

		// Right column: 18 Tag Skills header + tagged highlight borders + Campaign Settings header
		int tags_left = max(0, maxTagSkills() - (int)m_tag_skills.size());
		Color tag_col = tags_left > 0 ? Color(255, 210, 60) : Color(160, 235, 165);
		font.draw(out, float2(412.0f, 42.0f), {tag_col, ColorId::black},
				  format("TAG SKILLS  (Tags Left: %/%)", tags_left, maxTagSkills()));
		for(int i = 0; i < 18; i++) {
			if(m_tag_btns[i] && isSkillTagged(s_tag_skill_ids[i])) {
				IRect br = m_tag_btns[i]->rect();
				out.setMaterial({});
				out.addRect(FRect(float(br.x() - 1), float(br.y() - 1), float(br.ex() + 1),
								  float(br.ey() + 1)),
							FColor(0.38f, 0.95f, 0.45f, 0.98f));
			}
		}

		drawPortraitAndPreview(out);
	}

  private:
	void applyPremade(int idx) {
		m_premade_idx = idx;
		const auto &p = s_premade_initiates[idx];
		m_name = p.name;
		m_portrait_idx = 0;
		auto ports = portraitList();
		string want = string(p.portrait).starts_with("char/") ? string(p.portrait).substr(5) : p.portrait;
		for(int n = 0; n < (int)ports.size(); n++)
			if(ports[n] == want)
				m_portrait_idx = n;
		m_female = p.female;
		m_age = p.age;
		m_race_idx = p.race_idx;
		for(int i = 0; i < 7; i++)
			m_stats[i] = p.stats[i];
		m_tag_skills = {p.tags[0], p.tags[1], p.tags[2]};
		m_selected_traits.clear();
		refreshLabels();
	}

	int pointsLeft() const {
		int sum = 0;
		for(int i = 0; i < 7; i++)
			sum += m_stats[i];
		return 40 - sum;
	}

	// Traits offered for the current race (perks.xml races): the optional traits the race may
	// take followed by its racial traits (Glowing One, Vat Skin, Tight Nuts, Beta Software...).
	// At most 16 per race, the number of retail trait lamps.
	vector<string> raceTraits() const {
		vector<string> optional, racial;
		const auto &db = PerkDatabase::instance();
		for(const auto &t : db.allTraits())
			if(db.isRaceAllowed(t.races, s_race_ids[m_race_idx]))
				(t.racial ? racial : optional).push_back(t.name);
		optional.insert(optional.end(), racial.begin(), racial.end());
		if(optional.size() > 16)
			optional.resize(16);
		return optional;
	}
	string traitName(int i) const {
		auto list = raceTraits();
		return i >= 0 && i < (int)list.size() ? list[i] : string();
	}
	bool hasTraitSlot(const string &name) const { return isOneOf(name, raceTraits()); }
	int maxTagSkills() const { return hasTrait("Beta Software") ? 4 : 3; }
	bool hasTrait(const string &name) const {
		return !name.empty() && std::find(m_selected_traits.begin(), m_selected_traits.end(),
										  name) != m_selected_traits.end();
	}

	// Retail CharCreate right panel, scaled from back/CharCreate.zar (800x600): portrait well
	// (660,32)-(740,137) and sprite well (660,163)-(740,268); here placed in the right column
	// below the skills (FreeFT layout).
	IRect portraitRect() const {
		int x = 410 + 26, y = 290;
		return IRect(x, y, x + 75, y + 100);
	}
	IRect spriteRect() const {
		int x = width() - 14 - 24 - 90, y = 290;
		return IRect(x, y, x + 90, y + 100);
	}
	// Portrait choices: the retail MP portrait sets per race/sex (gui/char/mp_*), humans also
	// get the CORE_prefab initiates. Retail's own SP list is not documented.
	vector<string> portraitList() const {
		string race = s_race_ids[m_race_idx];
		vector<string> out;
		auto add = [&](const char *prefix, int first, int last, bool two_digits = true) {
			for(int n = first; n <= last; n++)
				out.push_back(two_digits ? stdFormat("%s%02d", prefix, n) : stdFormat("%s%d", prefix, n));
		};
		if(race == "human") {
			if(m_female) {
				add("mp_hf", 1, 16);
			} else {
				add("CORE_prefab", 1, 5, false);
				out.push_back("CORE_rex");
				add("mp_hm", 1, 16);
			}
		} else if(race == "super_mutant") {
			add("mp_sm", 1, 5);
		} else if(race == "ghoul") {
			add("mp_go", 1, 6);
		} else if(race == "deathclaw") {
			out = {"mp_dc02", "mp_dc04"};
		} else if(race == "robot") {
			add("mp_robby", 1, 2, false);
		}
		vector<string> valid;
		for(auto &name : out)
			if(res::getGuiTexture(("char/" + name).c_str()))
				valid.push_back(name);
		return valid;
	}
	string portraitName() const {
		auto list = portraitList();
		if(list.empty())
			return m_female ? "mp_hf01" : "CORE_prefab1";
		return list[clamp(m_portrait_idx, 0, (int)list.size() - 1)];
	}
	string actorProtoName() const {
		string race = s_race_ids[m_race_idx];
		const char *proto = race == "super_mutant" ? "mutant" :
							race == "ghoul"		   ? "ghoul" :
							race == "deathclaw"	   ? "deathclaw" :
							race == "robot"		   ? "robot" :
							m_female			   ? "female" :
													 "male";
		return findProto(proto, ProtoId::actor).isValid() ? string(proto) : string("male");
	}

	void drawPortraitAndPreview(Canvas2D &out) const {
		IRect pr = portraitRect(), sr = spriteRect();
		out.setMaterial({});
		out.addFilledRect(FRect(pr), FColor(0.0f, 0.06f, 0.0f, 1.0f));
		out.addFilledRect(FRect(sr), FColor(0.10f, 0.09f, 0.07f, 1.0f));
		// Retail shows the portrait as a green hologram
		if(auto tex = res::getGuiTexture(("char/" + portraitName()).c_str())) {
			out.setMaterial({tex, IColor(FColor(0.55f, 1.0f, 0.45f, 1.0f)), SimpleBlendingMode::normal});
			out.addFilledRect(FRect(pr));
		}
		out.setMaterial({});
		out.addRect(FRect(pr), FColor(0.32f, 0.50f, 0.30f, 0.92f));
		out.addRect(FRect(sr), FColor(0.45f, 0.38f, 0.26f, 0.92f));

		// Rotating sprite preview: idle (stand, unarmed) frame of the race's actor sprite
		const auto &proto = getProto(actorProtoName(), ProtoId::actor);
		const auto *aproto = dynamic_cast<const ActorArmourProto *>(&proto);
		if(!aproto || aproto->sprite_name.empty())
			return;
		const Sprite &sprite = Sprite::get(aproto->sprite_name);
		int seq = aproto->animId(Action::idle, Stance::stand, WeaponClass::unarmed);
		if(seq < 0 || seq >= sprite.size())
			seq = sprite.findSequence("StandBreathe");
		if(seq < 0 || seq >= sprite.size())
			return;
		int frame = -1;
		for(int f = 0; f < sprite.frameCount(seq); f++)
			if(sprite.frame(seq, f).id >= 0) {
				frame = f;
				break;
			}
		if(frame < 0)
			return;
		int dir = m_preview_dir * max(1, sprite.dirCount(seq)) / 8;
		FRect tex_rect;
		auto tex = sprite.getFrame(seq, frame, dir, tex_rect);
		IRect frect = sprite.getRect(seq, frame, dir);
		if(!tex)
			return;
		float2 anchor(float(sr.center().x), float(sr.ey() - 16));
		float scale = min(1.0f, min(float(sr.width() - 6) / max(1, frect.width()),
									float(sr.height() - 6) / max(1, frect.height())));
		FRect dst(anchor + float2(frect.min()) * scale, anchor + float2(frect.max()) * scale);
		float2 shift(0.0f, 0.0f);
		if(dst.y() < sr.y() + 3)
			shift.y = sr.y() + 3 - dst.y();
		out.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(dst + shift, tex_rect);
		out.setMaterial({});
	}

	bool isSkillTagged(int sk) const {
		return std::find(m_tag_skills.begin(), m_tag_skills.end(), sk) != m_tag_skills.end();
	}

	void refreshLabels() {
		if(m_name_btn)
			m_name_btn->setText(format("%: %", locale::get("charCreate_nameTitle", "NAME"), m_name).c_str());
		if(m_sex_btn)
			m_sex_btn->setText(m_female ? "Female" : "Male");
		if(m_age_btn)
			m_age_btn->setText(format("Age: %", m_age).c_str());
		if(m_race_btn)
			m_race_btn->setText(format("Race: %", s_race_labels[m_race_idx]).c_str());
		if(m_premade_btn) {
			const char *plabel = (m_premade_idx >= 0 && m_premade_idx < arraySize(s_premade_initiates)) ?
									 s_premade_initiates[m_premade_idx].name :
									 "Custom";
			m_premade_btn->setText(format("Preset: %", plabel).c_str());
		}

		for(int i = 0; i < 7; i++) {
			if(m_stat_btns[i])
				m_stat_btns[i]->setText(
					format("%: % (%)", s_stat_names[i], m_stats[i], specialRatingWord(m_stats[i]))
						.c_str());
		}

		for(int i = 0; i < 16; i++) {
			if(m_trait_btns[i]) {
				string tname = traitName(i);
				bool sel = hasTrait(tname);
				m_trait_btns[i]->setVisible(!tname.empty());
				m_trait_btns[i]->setText(format("% %", sel ? "[X]" : "[ ]", tname).c_str());
			}
		}

		SoldierRPG base_rpg;
		base_rpg.str = m_stats[0];
		base_rpg.per = m_stats[1];
		base_rpg.end = m_stats[2];
		base_rpg.cha = m_stats[3];
		base_rpg.intel = m_stats[4];
		base_rpg.agi = m_stats[5];
		base_rpg.lck = m_stats[6];
		base_rpg.race = s_race_ids[m_race_idx];
		base_rpg.tag_skills = m_tag_skills;
		base_rpg.traits = m_selected_traits;
		SinglePlayerMode::finalizeNewSoldier(base_rpg);
		for(int i = 0; i < 18; i++) {
			if(m_tag_btns[i]) {
				int sk = s_tag_skill_ids[i];
				bool tagged = isSkillTagged(sk);
				int val = base_rpg.skills[sk];
				if(tagged)
					m_tag_btns[i]->setText(
						stdFormat("*%s %d%%", SoldierRPG::skillName(sk), val).c_str());
				else
					m_tag_btns[i]->setText(
						stdFormat("%s %d%%", SoldierRPG::skillName(sk), val).c_str());
			}
		}

		if(m_diff_btn)
			m_diff_btn->setText(format("DIFFICULTY: %", difficultyName(m_difficulty)).c_str());
		if(m_tough_btn)
			m_tough_btn->setText(
				format("TOUGH GUY MODE: %", m_tough_guy ? "On" : "Off").c_str());
	}

	void commitCharacterAndConfig() {
		string raw_name = m_name;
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
		rpg.actor_proto = actorProtoName();
		rpg.portrait_icon = portraitName();
		rpg.tag_skills = m_tag_skills;
		rpg.traits = m_selected_traits;
		SinglePlayerMode::finalizeNewSoldier(rpg);
		cs.soldiers[char_name] = rpg;
	}

	PButton m_name_btn;
	PButton m_portrait_btns[2], m_rotate_btns[2];
	io::PInputSingleDialog m_name_popup;
	string m_name = "Initiate";
	int m_portrait_idx = 0;
	int m_preview_dir = 0; // sprite preview facing (0..7)
	PButton m_sex_btn, m_age_btn, m_premade_btn, m_race_btn, m_diff_btn, m_tough_btn;
	PButton m_stat_btns[7];
	PButton m_trait_btns[16];
	PButton m_tag_btns[18];
	int m_premade_idx = -1;
	int m_race_idx = 0;
	bool m_female = false;
	int m_age = 24;
	int m_stats[7] = {6, 6, 6, 5, 6, 6, 5};
	vector<int> m_tag_skills;
	vector<string> m_selected_traits;
	int m_difficulty = 1;
	bool m_tough_guy = false;
};

class CreditsDialog : public ui::Window {
  public:
	struct CreditLine {
		bool is_heading;
		string text;
	};

	// Retail credits: data/locale/gui/credits.txt. <rgb:r,g,b> starts heading text (gold),
	// <C-> returns to body text; <J*> justification tags are ignored (everything is centred).
	static vector<CreditLine> loadCredits() {
		vector<CreditLine> out = {
			{true, "FREEFT ENGINE"},
			{false, "Original Author: Krzysztof Jakubowski (nadult)"},
			{false, "Open-Source Fallout Tactics Reimplementation"},
			{false, ""},
			{false, ""},
		};
		std::ifstream file("data/locale/gui/credits.txt", std::ios::binary);
		if(!file)
			return out;
		bool heading = false, started = false;
		string line;
		while(std::getline(file, line)) {
			if(!line.empty() && line.back() == '\r')
				line.pop_back();
			string text;
			bool line_heading = heading;
			for(size_t i = 0; i < line.size(); i++) {
				if(line[i] == '<') {
					size_t close = line.find('>', i);
					if(close != string::npos) {
						string tag = line.substr(i + 1, close - i - 1);
						if(tag.starts_with("rgb:"))
							heading = true;
						else if(tag == "C-")
							heading = false;
						if(text.empty())
							line_heading = heading;
						i = close;
						continue;
					}
				}
				text += line[i];
			}
			if(!started && text.empty())
				continue; // leading blank screen of the retail scroller
			started = true;
			out.push_back({line_heading && !text.empty(), std::move(text)});
		}
		return out;
	}

	CreditsDialog(const IRect &rect)
		: Window(rect), m_lines(loadCredits()), m_last_time(std::chrono::steady_clock::now()) {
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
			const float total_h = float(m_lines.size()) * line_step;
			const float loop_h = total_h + float(vp.height()) + 40.0f;
			if(m_scroll_y > loop_h)
				m_scroll_y = 0.0f;

			float base_y = float(vp.ey() - 16) - m_scroll_y;
			for(int i = 0; i < (int)m_lines.size(); i++) {
				float ly = base_y + float(i) * line_step;
				if(ly < float(vp.y()) - line_step || ly > float(vp.ey()) + line_step)
					continue;
				const string &line = m_lines[i].text;
				if(line.empty())
					continue;
				IRect lex = font.evalExtents(line);
				float lx = float(vp.x() + (vp.width() - lex.width()) / 2);
				Color col = m_lines[i].is_heading ? Color(255, 200, 0) : Color(195, 240, 200);
				font.draw(out, float2(lx, ly), {col, ColorId::black}, line);
			}
			out.setScissorRect(clippedRect());
		}
	}

  private:
	vector<CreditLine> m_lines;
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
		if(!m_slots.empty())
			m_selected_idx = 0;

		// Left slot rack inside native back/saveload.zar (800x600 aspect, e.g. 680x510)
		int bx0 = 30;
		int bx1 = max(240, w / 2 + 16);
		int bh = 30;
		int step = 36;

		for(int y = 66; y + bh <= h - 62; y += step) {
			PButton btn = make_shared<Button>(IRect(bx0, y, bx1, y + bh), "",
											  (int)m_slot_btns.size() + 1);
			attach(btn);
			m_slot_btns.push_back(std::move(btn));
		}
		if(m_slot_btns.empty()) {
			PButton btn = make_shared<Button>(IRect(bx0, 66, bx1, 66 + bh), "", 1);
			attach(btn);
			m_slot_btns.push_back(std::move(btn));
		}

		// Footer buttons: optional pagination on left, LOAD & CANCEL on right
		int fy0 = h - 44, fy1 = h - 14;
		if(m_slots.size() > m_slot_btns.size()) {
			m_prev_btn = make_shared<Button>(IRect(30, fy0, 114, fy1), "< Prev", -1);
			m_next_btn = make_shared<Button>(IRect(122, fy0, 206, fy1), "Next >", -2);
			attach(m_prev_btn);
			attach(m_next_btn);
		}
		m_load_btn = make_shared<Button>(IRect(w - 260, fy0, w - 146, fy1), "LOAD", -10);
		attach(m_load_btn);
		attach(make_shared<Button>(IRect(w - 138, fy0, w - 28, fy1), "CANCEL", 0));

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
			if(event.value == -10) { // LOAD button
				if(m_selected_idx >= 0 && m_selected_idx < (int)m_slots.size())
					close(m_selected_idx + 1);
				return true;
			}
			if(event.value > 0) {
				int slot_idx = m_page * (int)m_slot_btns.size() + (event.value - 1);
				if(slot_idx >= 0 && slot_idx < (int)m_slots.size()) {
					if(m_selected_idx == slot_idx) {
						close(slot_idx + 1);
					} else {
						m_selected_idx = slot_idx;
						refreshPage();
					}
				}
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
		int w = width(), h = height();
		FRect r(float2(0, 0), float2(w, h));
		PVImageView back = res::getGuiTexture("back/saveload");
		if(!back)
			back = res::getGuiTexture("back/Menu");
		if(back) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r);
			out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
			out.addRect(r, FColor(0.45f, 0.38f, 0.26f, 0.95f));
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}

		// Retail yellow stencil title
		const auto &stencil = res::getFont("transformers_20");
		stencil.draw(out, float2(30.0f, 16.0f), {Color(255, 200, 0), ColorId::black}, "LOAD GAME");

		// Highlight currently selected slot button
		int per_page = max(1, (int)m_slot_btns.size());
		int base = m_page * per_page;
		if(m_selected_idx >= base && m_selected_idx < base + per_page) {
			int local = m_selected_idx - base;
			if(local >= 0 && local < (int)m_slot_btns.size() && m_slot_btns[local]->isVisible()) {
				IRect br = m_slot_btns[local]->rect();
				out.setMaterial({});
				out.addRect(FRect(float(br.x() - 1), float(br.y() - 1), float(br.ex() + 1),
								  float(br.ey() + 1)),
							FColor(0.95f, 0.80f, 0.18f, 0.98f));
			}
		}

		// Right-side CRT slot details box
		int dx0 = max(258, w / 2 + 34);
		int dx1 = w - 28;
		IRect detail_box(dx0, 66, dx1, h - 62);
		out.setMaterial({});
		out.addFilledRect(FRect(detail_box), FColor(0.02f, 0.06f, 0.03f, 0.82f));
		out.addRect(FRect(detail_box), FColor(0.32f, 0.50f, 0.30f, 0.92f));

		const auto &font = res::getFont(WindowStyle::fonts[0]);
		float tx = float(detail_box.x() + 12);
		float ty = float(detail_box.y() + 14);
		font.draw(out, float2(tx, ty), {Color(255, 200, 0), ColorId::black}, "SELECTED SLOT");
		ty += 28.0f;
		if(m_selected_idx >= 0 && m_selected_idx < (int)m_slots.size()) {
			const string &slot = m_slots[m_selected_idx];
			string label = slot == "quicksave" ? string("QuickSave (F9)") : slot;
			font.draw(out, float2(tx, ty), {Color(195, 240, 200), ColorId::black}, label);
			ty += 26.0f;
			font.draw(out, float2(tx, ty), {Color(150, 195, 155), ColorId::black},
					  format("Slot % of %", m_selected_idx + 1, (int)m_slots.size()));
			ty += 30.0f;
			font.draw(out, float2(tx, ty), {Color(150, 195, 155), ColorId::black},
					  "Click LOAD or click slot");
			ty += 20.0f;
			font.draw(out, float2(tx, ty), {Color(150, 195, 155), ColorId::black},
					  "again to resume campaign.");
		} else {
			font.draw(out, float2(tx, ty), {Color(150, 195, 155), ColorId::black},
					  "No save slot selected.");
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
				if(idx == m_selected_idx)
					label = "> " + label;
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
		if(m_load_btn)
			m_load_btn->enable(m_selected_idx >= 0 && m_selected_idx < (int)m_slots.size());
	}

	vector<string> m_slots;
	vector<PButton> m_slot_btns;
	PButton m_prev_btn;
	PButton m_next_btn;
	PButton m_load_btn;
	int m_page = 0;
	int m_selected_idx = -1;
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

	// Retail misc.playedIntro: the intro movie plays automatically on the first launch
	static bool s_startup_intro_checked = false;
	if(!s_startup_intro_checked) {
		s_startup_intro_checked = true;
		if(!cfg.played_intro) {
			cfg.played_intro = true;
			cfg.save();
			playIntroMovie(false);
		}
	}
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
	// Exact 4:3 (800x600) aspect ratio for native back/sel_char.zar: 720x540 centered in 1280x720
	int max_w = min(rect().width() - 40, 720);
	int max_h = min(rect().height() - 40, 540);
	int bw = min(max_w, (max_h * 4) / 3);
	int bh = (bw * 3) / 4;
	int2 box_size(bw, bh);
	int2 pos = center();
	m_select_char_dialog =
		make_shared<SelectCharDialog>(IRect(pos - box_size / 2, pos + box_size / 2));
	setMenuButtonsVisible(false);
	attach(m_select_char_dialog, true);
	m_mode = mode_dialog;
}

void MainMenuLoop::openCharCreate(int premade_idx) {
	m_intro_video.close();
	m_intro_starts_campaign = false;
	// Exact 4:3 (800x600) aspect ratio for native back/CharCreate.zar: 720x540 centered in 1280x720
	int max_w = min(rect().width() - 40, 720);
	int max_h = min(rect().height() - 40, 540);
	int bw = min(max_w, (max_h * 4) / 3);
	int bh = (bw * 3) / 4;
	int2 box_size(bw, bh);
	int2 pos = center();
	m_char_create_dialog = make_shared<CharCreateDialog>(
		IRect(pos - box_size / 2, pos + box_size / 2), premade_idx);
	setMenuButtonsVisible(false);
	attach(m_char_create_dialog, true);
	m_mode = mode_dialog;
}

void MainMenuLoop::launchFirstMission() {
	m_intro_starts_campaign = false;
	string target_map =
		mapExistsInData("mission01.xml") ? string("mission01.xml") : string("bunker01.xml");
	launchMap(target_map, false);
}

void MainMenuLoop::playIntroMovie(bool start_campaign_after, const char *movie) {
	stopMusic();
	m_intro_starts_campaign = start_campaign_after;
	string intro_path =
		retail_media::findMovieFile(string(ResManager::instance().dataPath()), movie);
	if(!intro_path.empty() && m_intro_video.open(intro_path))
		m_mode = mode_intro_video;
	else if(start_campaign_after)
		launchFirstMission();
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
		// Retail main menu: gui/MX_ENV_MENU_MAIN + n (the WORLDMAP tracks belong to the world map)
		"data/music/gui/MX_ENV_MENU_MAIN1.mp3", "data/music/gui/MX_ENV_MENU_MAIN2.mp3"};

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
		} else if(id == 11) { // NEW CAMPAIGN -> Select Character first (matching retail BOS.exe)
			launchNewCampaign();
		} else if(id == 12) { // LOAD CAMPAIGN — always open retail back/saveload.zar
			m_load_slots = SinglePlayerMode::listSaveSlots();
			int max_w = min(rect().width() - 40, 680);
			int max_h = min(rect().height() - 40, 510);
			int bw = min(max_w, (max_h * 4) / 3);
			int bh = (bw * 3) / 4;
			int2 box_size(bw, bh);
			int2 pos = center();
			m_load_dialog = make_shared<LoadSaveDialog>(
				IRect(pos - box_size / 2, pos + box_size / 2), m_load_slots);
			setMenuButtonsVisible(false);
			attach(m_load_dialog, true);
			m_mode = mode_dialog;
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
			// Retail native size: options_top (57) + options_game body (800x483) + options_bot (60)
			int2 box_size(min(rect().width(), 800), min(rect().height(), 600));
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
	} else if(ev.type == Event::window_closed && m_select_char_dialog.get() == ev.source) {
		m_select_char_dialog.reset();
		if(ev.value == 1) { // TAKE -> Intro Slide Show (ss00) then launch Mission 1
			setMenuButtonsVisible(true);
			m_mode = mode_normal;
			playIntroMovie(true, "ss00.bik");
		} else if(ev.value >= 100) { // MODIFY chosen initiate
			openCharCreate(ev.value - 100);
		} else if(ev.value == 2) { // CREATE blank custom initiate
			openCharCreate(-1);
		} else { // BACK
			setMenuButtonsVisible(true);
			m_mode = mode_normal;
		}
		return true;
	} else if(ev.type == Event::window_closed && m_char_create_dialog.get() == ev.source) {
		m_char_create_dialog.reset();
		if(ev.value == 1) { // START CAMPAIGN -> Intro Slide Show (ss00) then launch Mission 1
			setMenuButtonsVisible(true);
			m_mode = mode_normal;
			playIntroMovie(true, "ss00.bik");
		} else { // CANCEL -> return to SelectCharDialog
			launchNewCampaign();
		}
		return true;
	} else if(ev.type == Event::window_closed && m_credits_dialog.get() == ev.source) {
		m_credits_dialog.reset();
		setMenuButtonsVisible(true);
		m_mode = mode_normal;
		return true;
	} else if(ev.type == Event::window_closed && m_load_dialog.get() == ev.source) {
		m_load_dialog.reset();
		setMenuButtonsVisible(true);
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
				launchFirstMission();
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

	// Esc inside a popup of an open dialog (e.g. the CharCreate NAME prompt) only closes the popup;
	// the key stays blocked until released so the held key doesn't close the dialog next frame.
	auto has_popup = [](const ui::PWindow &w) {
		if(w)
			for(auto &child : w->children())
				if(child->isPopup() && child->isVisible())
					return true;
		return false;
	};
	if(esc_pressed && (has_popup(m_char_create_dialog) || has_popup(m_select_char_dialog) ||
					   has_popup(m_options_dialog) || has_popup(m_load_dialog)))
		m_esc_blocked = true;
	if(m_esc_blocked) {
		if(!m_gfx_device.window_ref->inputState().isKeyDown(InputKey::esc) &&
		   !(has_popup(m_char_create_dialog) || has_popup(m_select_char_dialog) ||
			 has_popup(m_options_dialog) || has_popup(m_load_dialog)))
			m_esc_blocked = false;
		esc_pressed = false;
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
		if(m_select_char_dialog) {
			detach(m_select_char_dialog);
			m_select_char_dialog.reset();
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
			setMenuButtonsVisible(true);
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

// Retail caret cursor (def_style.cfg cursor_caret) over a visible ui::EditBox
static bool uiTextFieldAt(const ui::Window &window, int2 pos) {
	if(!window.isVisible() || !window.clippedRect().contains(pos))
		return false;
	if(dynamic_cast<const ui::EditBox *>(&window))
		return true;
	for(const auto &child : window.children())
		if(child && uiTextFieldAt(*child, pos))
			return true;
	return false;
}

// Menus draw the retail pointer (gui/cursor/normal, caret over text fields) instead of the
// OS cursor, like the game screen does (Controller::drawRetailPointer)
void MainMenuLoop::drawMenuCursor(Canvas2D &canvas) const {
	auto &window = m_gfx_device.window_ref;
	int2 mp = window->inputState().mousePos();
	IRect vp = canvas.viewport();
	if(mp.x < 0 || mp.y < 0 || mp.x >= vp.width() || mp.y >= vp.height()) {
		window->showCursor(true);
		return;
	}
	bool caret = m_sub_menu ? m_sub_menu->textFieldAt(float2(mp)) : uiTextFieldAt(*this, mp);
	canvas.setViewPos(float2());
	bool drawn = hud::drawRetailCursor(canvas, float2(mp),
									   caret ? hud::RetailCursor::caret : hud::RetailCursor::normal);
	canvas.setMaterial({});
	window->showCursor(!drawn);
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
	drawMenuCursor(canvas);
}

}
