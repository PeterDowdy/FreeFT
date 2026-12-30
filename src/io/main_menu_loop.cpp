// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/world.h"

#include "audio/device.h"
#include "game/actor.h"
#include "game/character_rules.h"
#include "game/chr_format.h"
#include "game/mp_char_sheet.h"
#include "game/perks.h"
#include "game/sprite.h"
#include "game/retail_media.h"
#include "game/retail_prefabs.h"
#include "game/single_player_mode.h"
#include "hud/cursor.h"
#include "hud/multi_player_menu.h"
#include "hud/retail_dial.h"
#include "io/game_loop.h"
#include "io/main_menu_loop.h"
#include "io/retail_dialogs.h"
#include "io/save_load_screen.h"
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

	const auto &large = res::getFont("transformers_30");
	const char *font = title && res::textAdvance(large, title) > 178 ? "transformers_20" : "transformers_30";
	ImageButtonProto proto(back_name, "btn/big/Up", "btn/big/Dn", font,
						   FRect(58.0f / 240.0f, 0.075f, 0.98f, 0.975f));
	proto.sound_name = "butn_bigred";
	proto.blend_background = true;
	if(res::retailFonts())
		proto.text_shadow = ColorId::transparent;
	return make_shared<ImageButton>(pos, std::move(proto), title ? title : "", ImageButton::mode_normal, id);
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
	// Retail has four channels (master, sound fx, music, speech): ambience plays at the sound fx
	// volume and movies at the master volume
	audio::setAmbientVolume(clamp(cfg.sfx_volume * master, 0.0f, 1.0f));
	audio::setMoviesVolume(master);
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
		float tx = res::retailCentre(0.0f, fw, float(res::textAdvance(font, text)));
		float ty = res::retailCentre(0.0f, fh, float(font.lineHeight())) - 1.0f;
		res::drawText(font, out, float2(tx, ty), {Color(235, 255, 230), ColorId::black}, text);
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
		res::drawText(font, out, FRect(IRect(int2(0, 0), size())),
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

// Retail DISPLAY MODE list (options_display CRT): one green "W x H x 32" row per mode; a click
// picks the mode. The window covers the options body art (800x483 coordinates mapped onto it).
class DisplayModeList : public ui::Window {
  public:
	DisplayModeList(IRect body, int2 *target)
		: Window(body), m_target(target), m_modes(hud::retailDisplayModes(*target)) {}
	void drawContents(Canvas2D &out) const override {
		hud::drawRetailDisplayModeList(out, FRect(IRect(int2(0, 0), size())), m_modes, *m_target);
	}
	bool onMouseClick(const InputState &, int2 pos, int key, bool up) override {
		if(key != 0 || !up)
			return false;
		int idx = hud::retailDisplayModeAt(float2(pos), FRect(IRect(int2(0, 0), size())),
										   m_modes.size());
		if(idx < 0)
			return false;
		*m_target = m_modes[idx];
		return true;
	}

  private:
	int2 *m_target;
	vector<int2> m_modes;
};

class OptionsDialog : public ui::Window {
  public:
	// Retail strips: back/options_top (800x57), options_game/display/sound (800x483),
	// options_bot (800x60)
	static constexpr int s_top_h = 57, s_bot_h = 60;

	OptionsDialog(const IRect &rect, int2 res, bool fullscreen)
		: Window(rect), m_config("game"), m_initial_config(m_config), m_cur_res(res),
		  m_cur_fullscreen(fullscreen) {
		int w = width(), h = height();
		// The DISPLAY MODE list shows the mode the game runs in
		if(!fullscreen)
			m_config.resolution = m_initial_config.resolution = res;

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
				m_config.master_volume = 1.0f;
				m_config.sfx_volume = 0.8f;
				m_config.music_volume = 0.55f;
				m_config.voice_volume = 1.0f;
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
			// Sound tab sliders (4 retail channels)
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
		res::drawText(stencil, out, title_r, {Color(255, 200, 0), ColorId::black, HAlign::center, VAlign::center},
					 title);

		// Display tab: "DISPLAY MODE" on the plate above the mode CRT (the two monitors on the
		// right stay empty, as in retail)
		if(m_tab == 1)
			res::getFont("transformers_30")
				.draw(out, FRect(artRect(45, 6, 205, 36)),
					  {Color(232, 196, 104), ColorId::black, HAlign::center, VAlign::center},
					  "DISPLAY MODE");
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
		m_master_lbl.reset();
		m_sfx_lbl.reset();
		m_voice_lbl.reset();
		m_music_lbl.reset();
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
			// Retail DISPLAY MODE list in the wide CRT of back/options_display.zar. Retail's
			// anti-aliasing check boxes and cursor mode dial have no FreeFT counterpart.
			addTabWidget(make_shared<DisplayModeList>(
				IRect(0, s_top_h, w, h - s_bot_h), &m_config.resolution));
		} else {
			// back/options_sound.zar: four slider rails (x 30..430) take the four retail channels
			// (master, sound fx, music, speech).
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
			// Retail order: MASTER, SOUND FX, MUSIC, SPEECH
			addVolRow(artRect(36, 285, 424, 311), 402, 403, "SOUND FX", 1, m_sfx_lbl);
			addVolRow(artRect(36, 343, 424, 369), 406, 407, "MUSIC", 3, m_music_lbl);
			addVolRow(artRect(36, 401, 424, 427), 404, 405, "SPEECH", 2, m_voice_lbl);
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

		if(m_master_lbl)
			m_master_lbl->setValue(m_config.master_volume);
		if(m_sfx_lbl)
			m_sfx_lbl->setValue(m_config.sfx_volume);
		if(m_voice_lbl)
			m_voice_lbl->setValue(m_config.voice_volume);
		if(m_music_lbl)
			m_music_lbl->setValue(m_config.music_volume);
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
	PSoundSlider m_master_lbl, m_sfx_lbl, m_voice_lbl, m_music_lbl;
};

static constexpr const char *s_race_labels[] = {
	"Human", "Super Mutant", "Ghoul", "Deathclaw", "Robot", "Dog"};
static constexpr const char *s_race_ids[] = {
	"human", "super_mutant", "ghoul", "deathclaw", "robot", "dog"};
// The race list is the MP creator's (tables/races.txt usable_races; dogs: portrait mp_dg01,
// race value 25 Pts.); the campaign creator keeps Human
string specialRatingWord(int val) { return game::retailStatRatingWord(val); }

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
			res::drawText(font, out, float2(x, y), {col, ColorId::black}, cur);
			y += line_h;
			cur = word;
		} else {
			cur = cand;
		}
	}
	if(!cur.empty())
		res::drawText(font, out, float2(x, y), {col, ColorId::black}, cur);
}

// Retail CRT type (shot 02_select_char) is a wide ~8 px pixel font: liberation_16 at its own
// width and 0.7 of its height. `x` is the left edge (or the right edge with HAlign::right).
// With the retail bitmap fonts (fnt_monitor) the text is drawn at its native size.
static float crtTextScale() { return res::textScale(0.95f); }
static float crtTextScaleY() { return res::textScale(0.7f); }
static void drawCrtText(Canvas2D &out, const Font &font, float x, float y, Color col,
						const string &text, HAlign align = HAlign::left) {
	const float k = crtTextScale();
	// ui27: retail alignment on the text's advance, centring truncated
	if(align == HAlign::right)
		x -= float(res::textAdvance(font, text)) * k;
	else if(align == HAlign::center)
		x = res::retailCentre(x, 0.0f, float(res::textAdvance(font, text)) * k);
	out.pushViewMatrix();
	out.mulViewMatrix(translation(float3(x, y, 0.0f)) * scaling(float3(k, crtTextScaleY(), 1.0f)));
	res::drawText(font, out, float2(0.0f, 0.0f),
				  {col, res::retailFonts() ? ColorId::transparent : ColorId::black}, text);
	out.popViewMatrix();
}

static void drawCrtWrapped(Canvas2D &out, const Font &font, float x, float y, float max_w,
						   float line_h, Color col, const string &text) {
	float limit = max_w / crtTextScale();
	size_t pos = 0;
	string cur;
	while(pos < text.size()) {
		size_t sp = text.find(' ', pos);
		string word = (sp == string::npos) ? text.substr(pos) : text.substr(pos, sp - pos);
		pos = (sp == string::npos) ? text.size() : sp + 1;
		string cand = cur.empty() ? word : (cur + " " + word);
		if(!cur.empty() && float(font.evalExtents(cand).width()) > limit) {
			drawCrtText(out, font, x, y, col, cur);
			y += line_h;
			cur = word;
		} else {
			cur = cand;
		}
	}
	if(!cur.empty())
		drawCrtText(out, font, x, y, col, cur);
}

// Retail character selection (WCharacterSelection, back/sel_char.zar 800x600): the green
// hologram of char/big/<prefab> on the CRT, name / SPECIAL with ratings / Hit Points, Armor Class,
// Action Points, Melee Damage / the three tag skills in the middle and "<NAME>'S STORY:" on the
// right; ArrowL / ArrowR cycle the five retail prefabs, TAKE / MODIFY / CREATE / BACK sit around
// the CHARACTER SELECTION plate. Difficulty lives in the options (no control here).
class SelectCharDialog : public ui::Window {
  public:
	SelectCharDialog(const IRect &rect) : Window(rect) {
		auto arrow = [&](int2 pos, bool right, int id) {
			ImageButtonProto proto("", right ? "btn/ArrowR_Up" : "btn/ArrowL_Up",
								   right ? "btn/ArrowR_Dn" : "btn/ArrowL_Dn", "", FRect());
			proto.sound_name = "butn_bigred";
			attach(make_shared<ImageButton>(pos, std::move(proto), "", ImageButton::mode_normal, id));
		};
		arrow(int2(363, 405), false, 10);
		arrow(int2(412, 405), true, 11);
		attach(makeRetailButton(int2(112, 394), false, locale::get("charSelectMenu_select", "TAKE"), 1));
		attach(makeRetailButton(int2(527, 394), false, locale::get("charSelectMenu_modify", "MODIFY"), 2));
		attach(makeRetailButton(int2(112, 522), false, locale::get("charSelectMenu_new", "CREATE"), 3));
		attach(makeRetailButton(int2(527, 522), false, locale::get("charSelectMenu_back", "BACK"), 0));
	}

	const char *typeName() const override { return "SelectCharDialog"; }

	void onInput(const InputState &state) override {
		if(state.isKeyDown(InputKey::left)) {
			cycle(-1);
			return;
		}
		if(state.isKeyDown(InputKey::right)) {
			cycle(1);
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
				commitSelectedPrefab();
				close(1);
				return true;
			}
			if(event.value == 2) { // MODIFY: the prefab in CharCreate
				close(100 + m_idx);
				return true;
			}
			if(event.value == 3) { // CREATE
				close(2);
				return true;
			}
			if(event.value == 10 || event.value == 11) {
				cycle(event.value == 11 ? 1 : -1);
				return true;
			}
		} else if(event.type == Event::escape) {
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		FRect r(float2(0, 0), float2(width(), height()));
		if(PVImageView back = res::getGuiTexture("back/sel_char")) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r);
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}

		const auto &p = game::retailPrefabs()[m_idx];
		SoldierRPG rpg = game::retailPrefabSoldier(p);
		auto derived = retailDerivedStats(rpg);
		const auto &font = res::getFont("liberation_16");
		// The hologram uses two opacities on alternate source rows. Compositing
		// each row on the CRT preserves its texture beneath the fainter rows.
		PVImageView port = res::getGuiTexture(format("char/big/%", p.key));
		if(!port)
			port = res::getGuiTexture(format("char/%", p.key));
		if(port) {
			int2 size = port->size2D();
			for(int parity = 0; parity < 2; ++parity) {
				out.setMaterial({port, Color(108, 249, 63, parity ? 255 : 104), SimpleBlendingMode::normal});
				for(int y = parity; y < size.y; y += 2) {
					float v0 = float(y) / size.y, v1 = float(y + 1) / size.y;
					out.addFilledRect(FRect(60, 40 + y, 60 + size.x, 41 + y), FRect(0, v0, 1, v1));
				}
			}
			out.setMaterial({});
		}

		const Color crt(60, 248, 0);
		string name = game::retailPrefabName(p);
		drawCrtText(out, font, 390, 51, crt, name, HAlign::center);

		// SPECIAL (current values) with stat.txt names and rating words
		static const char *stat_keys[7] = {"name_strength", "name_perception", "name_endurance",
										   "name_charisma", "name_intelligence", "name_agility",
										   "name_luck"};
		static const char *stat_names[7] = {"Strength", "Perception", "Endurance", "Charisma",
											"Intelligence", "Agility", "Luck"};
		int special[7];
		retailSpecial(rpg, special);
		float y = 88.0f, lh = 12.0f;
		for(int i = 0; i < 7; i++, y += lh) {
			drawCrtText(out, font, 430, y, crt, locale::get(stat_keys[i], stat_names[i]), HAlign::right);
			drawCrtText(out, font, 441, y, crt, stdFormat("%02d", special[i]));
			drawCrtText(out, font, 467, y, crt, specialRatingWord(special[i]));
		}

		y = 191.0f;
		auto row = [&](const char *label, const string &value) {
			drawCrtText(out, font, 473, y, crt, label, HAlign::right);
			drawCrtText(out, font, 480, y, crt, value);
			y += lh;
		};
		row(locale::get("name_maxHitPoints", "Hit Points"), format("%/%", derived.max_hp, derived.max_hp));
		row(locale::get("name_armorClass", "Armor Class"), toString(derived.armor_class));
		row(locale::get("name_maxActionPoints", "Action Points"), toString(derived.max_ap));
		row(locale::get("name_meleeDamage", "Melee Damage"), toString(derived.melee_damage));

		y = 251.0f;
		for(int t : rpg.tag_skills)
			row(SoldierRPG::skillName(t), stdFormat("%d%%", rpg.skills[t]));

		// "<NAME>'S STORY:"
		string head = toUpper(name) + locale::get("charSelect_story", "'S STORY:");
		drawCrtText(out, font, 550, 51, crt, head);
		drawCrtWrapped(out, font, 550.0f, 73.0f, 172.0f, 11.0f, crt, game::retailPrefabStory(p));

		// CHARACTER SELECTION title plate
		const auto &stencil = res::getFont("transformers_30");
		res::drawText(stencil, out, FRect(200, 452, 600, 484),
					 {Color(232, 196, 104), ColorId::black, HAlign::center, VAlign::center},
					 locale::get("charSelectMenu_title", "CHARACTER SELECTION"));
	}

  private:
	void cycle(int dir) {
		int count = (int)game::retailPrefabs().size();
		m_idx = (m_idx + dir + count) % count;
	}

	void commitSelectedPrefab() const {
		const auto &p = game::retailPrefabs()[m_idx];
		Config cfg("game");
		SinglePlayerMode::campaignState() = game::CampaignState();
		auto &cs = SinglePlayerMode::campaignState();
		// Difficulty and Tough Guy: the options / the CharCreate checkbox (config)
		cs.difficulty = static_cast<game::Difficulty>(clamp(cfg.difficulty, 0, 3));
		cs.tough_guy = cfg.tough_guy;
		string name = game::retailPrefabName(p);
		cs.squad_roster = {name};
		cs.soldiers[name] = game::retailPrefabSoldier(p);
	}

	int m_idx = 0;
};

// Invisible click area (sends button_clicked with its id); draws nothing itself
class HotArea : public Button {
  public:
	HotArea(IRect rect, int id) : Button(rect, "", id) {}
	void drawContents(Canvas2D &) const override {}
};

// Retail CharCreate top plates (btn/CName, CAge, CSex, CRace): the label is centred in gold
// stencil on the plate image.
class PlateButton : public ImageButton {
  public:
	PlateButton(int2 pos, const char *tex, int id)
		: ImageButton(pos, makeProto(tex), "", ImageButton::mode_normal, id) {}
	void setLabel(const string &label) { m_label = label; }
	void drawContents(Canvas2D &out) const override {
		ImageButton::drawContents(out);
		const auto &font = res::getFont("transformers_20");
		FRect r(float2(0, 0), float2(size()));
		if(isMouseOver())
			r += float2(1, 1);
		res::drawText(font, out, r, {Color(232, 196, 104), ColorId::black, HAlign::center, VAlign::center},
				  m_label);
	}

  private:
	static ImageButtonProto makeProto(const char *tex) {
		ImageButtonProto proto("", format("btn/%_Up", tex), format("btn/%_Dn", tex), "", FRect());
		proto.sound_name = "butn_bigred";
		return proto;
	}
	string m_label;
};

// Small retail image button (splus / sminus / tag lamp / check box / arrows) without text
static PImageButton makeArtButton(int2 pos, const char *up, const char *down, int id,
								  ImageButton::Mode mode = ImageButton::mode_normal) {
	ImageButtonProto proto("", up, down, "", FRect());
	proto.sound_name = "butn_bigred";
	return make_shared<ImageButton>(pos, std::move(proto), "", mode, id);
}

// locale key stem of a retail display name: "Melee Weapons" -> "meleeWeapons",
// "EMP Shielding" -> "empShielding"
static string retailLocaleStem(const string &name) {
	string out;
	bool first = true, upper_next = false;
	for(char c : name) {
		if(c == ' ' || c == '-') {
			if(!out.empty())
				first = false, upper_next = true;
			continue;
		}
		if(!isalnum((unsigned char)c))
			continue;
		if(first)
			out.push_back((char)tolower(c));
		else if(upper_next)
			out.push_back((char)toupper(c)), upper_next = false;
		else
			out.push_back(c);
	}
	return out;
}

static void drawScaledText(Canvas2D &out, const Font &font, float2 pos, float scale,
						   const FontStyle &style, const string &text) {
	out.pushViewMatrix();
	out.mulViewMatrix(translation(pos.x, pos.y, 0.0f));
	out.mulViewMatrix(scaling(scale));
	res::drawText(font, out, float2(0, 0), style, text);
	out.popViewMatrix();
}

// ui25: one line of text in a retail widget box, placed as the gui style's text routine
// 0x731bc0 does for styles 0..2 (game::retailTextPos: the font's line height centred, left /
// right / centred on the text's width); FreeFT's font at `scale`
static void drawRetailBoxText(Canvas2D &out, const Font &font, float scale, const IRect &box,
							  game::RetailTextAlign align, Color color, const string &text,
							  IColor shadow = ColorId::black) {
	if(text.empty())
		return;
	int text_w = (int)std::lround(float(res::textAdvance(font, text)) * scale); // ui27: advance
	int font_h = (int)std::lround(float(font.lineHeight()) * scale);
	float2 pos(game::retailTextPos(box, text_w, font_h, align));
	drawScaledText(out, font, pos, scale, {color, shadow}, text);
}

// ui25: gui/pip/<key>, the info panel's picture (0x4ba750); retail opens it case-insensitively
// (gui/pip/Medic.zar for "medic")
static PVImageView retailPipPicture(const string &key) {
	static std::map<string, string> s_names;
	static bool s_listed = false;
	if(!s_listed) {
		s_listed = true;
		std::error_code ec;
		string dir = ResManager::instance().dataPath() + "gui/pip";
		for(auto it = std::filesystem::directory_iterator(dir, ec);
			!ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
			auto path = it->path();
			if(path.extension() == ".zar")
				s_names[toLower(path.stem().string())] = path.stem().string();
		}
	}
	auto it = key.empty() ? s_names.end() : s_names.find(toLower(key));
	return it == s_names.end() ? PVImageView() : res::getGuiTexture(("pip/" + it->second).c_str());
}

// ui25: the info panel 0x4ba380 as 0x4ba750(key) / 0x4bab00 fill it (the creator's and the
// review sheet's): title (left), locale mod_<key> (right-aligned), the picture gui/pip/<key>
// centred in its box at the panel's right edge, the description wrapped in the text box left
// of it (its right 11 px are the scroll bar)
static void drawRetailInfoPanel(Canvas2D &out, const string &key, const string &title,
								const string &desc) {
	namespace L = game::mp_sheet_layout;
	const Color ink(40, 30, 16);
	const auto &font = res::getFont("liberation_16");
	drawRetailBoxText(out, res::getFont("transformers_30"), 1.0f, L::infoTitle(), L::text_align, ink,
					  toUpper(title), ColorId::transparent);
	if(!key.empty())
		drawRetailBoxText(out, font, res::textScale(0.72f), L::infoLabel(), L::info_label_align, ink,
						  locale::get(("mod_" + key).c_str(), ""), ColorId::transparent);
	PVImageView pic = retailPipPicture(key);
	int2 pic_size = pic ? pic->size().xy() : int2();
	if(pic) {
		int2 pos = L::infoPicturePos(pic_size);
		out.setMaterial({pic, ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(FRect(float2(pos), float2(pos + pic_size)));
		out.setMaterial({});
	}
	IRect t = L::infoTextBox(pic_size.x);
	drawWrappedText(out, font, float(t.x()), float(t.y()), float(t.width() - L::info_scrollbar_w), 17.0f,
					ink, desc);
}

// Retail character creation (back/CharCreate.zar, 800x600, WCharacter): NAME / AGE / SEX /
// RACE plates; SPECIAL rows with odometer counters, rating words and splus/sminus; CHAR PTS
// counter; Hit Points and derived-stat CRTs; OPTIONAL TRAITS list with tag lamps; SKILLS list
// with tag lamps and the TAGS counter; the info paper (name + description of the last clicked
// stat / skill / trait); portrait and sprite wells with ArrowL / ArrowR; HAIR / SKIN / OTHER
// swatches; the Tough Guy check box; DONE / CANCEL with the char_* validation messages.
// The portrait widget 0x4bbb30 (75 x 100): gui/char/<portrait> centred in it at its own size
// (0x4bc7d0: ((w - image w) / 2, (h - image h) / 2)); retail shows it as a green hologram
static void drawRetailPortrait(Canvas2D &out, IRect rect, const string &portrait) {
	auto tex = portrait.empty() ? PVImageView() : res::getGuiTexture(("char/" + portrait).c_str());
	if(!tex)
		tex = res::getGuiTexture("char/no_char"); // 0x4d3fa7
	if(!tex)
		return;
	int2 size = tex->size().xy();
	int2 pos = rect.min() + (rect.size() - size) / 2;
	out.setMaterial({tex, IColor(FColor(0.55f, 1.0f, 0.45f, 1.0f)), SimpleBlendingMode::normal});
	out.addFilledRect(FRect(float2(pos), float2(pos + size)));
	out.setMaterial({});
}

class CharCreateDialog : public ui::Window {
  public:
	enum {
		id_cancel = 0,
		id_done = 1,
		id_race = 11,
		id_sex = 12,
		id_age = 14,
		id_name = 15,
		id_port_prev = 16,
		id_port_next = 17,
		id_rot_prev = 18,
		id_rot_next = 19,
		id_stat = 20, // 20 + 2 * i (minus), 21 + 2 * i (plus)
		id_stat_info = 40,
		id_tough = 51,
		id_color = 52,		 // 52..54: HAIR / SKIN / OTHER WPullDownColorList
		id_color_close = 55, // click outside an open colour list
		id_color_row = 60,	 // 60..75: entries of the open list
		id_trait = 100,
		id_trait_info = 130,
		id_tag = 200,
		id_skill_info = 230,
	};

	static constexpr int s_tag_skill_ids[18] = {
		(int)SkillId::small_guns,	  (int)SkillId::big_guns,	(int)SkillId::energy_weapons,
		(int)SkillId::unarmed,		  (int)SkillId::melee,		(int)SkillId::throwing,
		(int)SkillId::first_aid,	  (int)SkillId::doctor,		(int)SkillId::sneak,
		(int)SkillId::lockpick,		  (int)SkillId::steal,		(int)SkillId::traps,
		(int)SkillId::science,		  (int)SkillId::repair,		(int)SkillId::pilot,
		(int)SkillId::barter,		  (int)SkillId::gambling,	(int)SkillId::outdoorsman,
	};

	// Layout: game::char_create_layout (ui24, decoded from the WCharacter create-mode builders)
	static IRect portraitRect() { return game::char_create_layout::portrait(); }
	static IRect spriteRect() { return game::char_create_layout::sprite(); }
	// Retail WPullDownColorList rects (0x45cd07 / 0x45cfbd / 0x45d23b): 650..672 x 285 + 31 i;
	// labels at 681..781
	static IRect colorPickerRect(int i) { return game::char_create_layout::colorPicker(i); }
	static constexpr game::SpriteSegment s_color_segs[3] = {
		game::SpriteSegment::hair, game::SpriteSegment::skin, game::SpriteSegment::team};
	static CSpan<game::SegmentColor> colorTable(int i) {
		return i == 0 ? game::retailHairColors() :
			   i == 1 ? game::retailSkinColors() :
						game::retailOtherColors();
	}
	static constexpr int color_row_height = 10;
	// Open list (r4_cc_hair / r4_cc_skin): the whole gui/misc/drop_down panel (140x300) 5 px
	// under the picker at x 650, cut by the screen bottom; the black list holds a 112x6 bar per
	// colour (x 664, first at panel top + 12, one every 10 px), no text, no highlight
	IRect colorListRect() const {
		int y = colorPickerRect(m_open_picker).ey() + 5;
		return IRect(650, y, 790, y + 300);
	}
	IRect colorRowRect(int r) const {
		IRect list = colorListRect();
		int y = list.y() + 10 + r * color_row_height;
		return IRect(list.x() + 9, y, list.ex() - 9, y + color_row_height);
	}
	void layoutColorRows() {
		int count = m_open_picker < 0 ? 0 : colorTable(m_open_picker).size();
		for(int r = 0; r < 16; r++) {
			m_color_rows[r]->setVisible(r < count);
			if(r < count)
				m_color_rows[r]->setRect(colorRowRect(r));
		}
	}

	// mp: retail MP "Create Char." / "Edit Char." (retail_lab v_hu_init): the same screen with
	// the character value in Pts. under the portrait and no Tough Guy box; DONE hands the
	// character back (mpResult) instead of starting a campaign. `edit` pre-fills it.
	CharCreateDialog(const IRect &rect, int prefab_idx = -1, bool mp = false,
					 const game::CustomSoldierDef *edit = nullptr)
		: Window(rect), m_mp(mp) {
		Config cfg("game");
		m_tough_guy = cfg.tough_guy;
		const auto &race = game::retail::raceRules(s_race_ids[m_race_idx]);
		for(int i = 0; i < 7; i++)
			m_stats[i] = race.stat_median[i];

		// Bottom-most: closes an open colour list when the click hits nothing else
		attach(make_shared<HotArea>(IRect(int2(0, 0), rect.size()), id_color_close));

		m_name_btn = make_shared<PlateButton>(int2(0, 0), "CName", id_name);
		m_age_btn = make_shared<PlateButton>(int2(135, 0), "CAge", id_age);
		m_sex_btn = make_shared<PlateButton>(int2(215, 0), "CSex", id_sex);
		m_race_btn = make_shared<PlateButton>(int2(296, 0), "CRace", id_race);
		for(auto &b : {m_name_btn, m_age_btn, m_sex_btn, m_race_btn})
			attach(b);

		namespace L = game::char_create_layout;
		for(int i = 0; i < 7; i++) {
			// the label and rating text widgets select the stat (0x45b5f0)
			attach(make_shared<HotArea>(IRect(L::specialLabel(i).x(), L::specialLabel(i).y(),
											  L::specialRating(i).ex(), L::specialRating(i).ey()),
										id_stat_info + i));
			attach(makeArtButton(L::specialPlusPos(i), "btn/splus_up", "btn/splus_dn", id_stat + 1 + i * 2));
			attach(makeArtButton(L::specialMinusPos(i), "btn/sminus_up", "btn/sminus_dn", id_stat + i * 2));
		}

		for(int i = 0; i < 16; i++) {
			m_trait_btns[i] = makeArtButton(L::traitLampPos(i), "btn/tag_up", "btn/tag_dn", id_trait + i,
											ImageButton::mode_toggle);
			attach(m_trait_btns[i]);
			m_trait_info[i] = make_shared<HotArea>(L::traitRow(i), id_trait_info + i);
			attach(m_trait_info[i]);
		}

		for(int i = 0; i < 18; i++) {
			m_tag_btns[i] = makeArtButton(L::skillTagPos(i), "btn/tag_up", "btn/tag_dn", id_tag + i,
										  ImageButton::mode_toggle);
			attach(m_tag_btns[i]);
			attach(make_shared<HotArea>(L::skillRow(i), id_skill_info + i));
		}

		attach(makeArtButton(L::portraitArrowLPos(), "btn/ArrowL_Up", "btn/ArrowL_Dn", id_port_prev));
		attach(makeArtButton(L::portraitArrowRPos(), "btn/ArrowR_Up", "btn/ArrowR_Dn", id_port_next));
		attach(makeArtButton(L::spriteArrowLPos(), "btn/ArrowL_Up", "btn/ArrowL_Dn", id_rot_prev));
		attach(makeArtButton(L::spriteArrowRPos(), "btn/ArrowR_Up", "btn/ArrowR_Dn", id_rot_next));

		m_tough_btn = makeArtButton(L::toughGuyPos(), "btn/check_up", "btn/check_dn", id_tough,
									ImageButton::mode_toggle);
		attach(m_tough_btn);

		attach(makeSmallButton(L::donePos(), locale::get("genericGui_done", "DONE"), id_done));
		attach(makeSmallButton(L::cancelPos(), locale::get("genericGui_cancel", "CANCEL"), id_cancel));

		for(int i = 0; i < 3; i++)
			attach(make_shared<HotArea>(colorPickerRect(i), id_color + i));
		for(int r = 0; r < 16; r++) {
			m_color_rows[r] = make_shared<HotArea>(IRect(0, 0, 1, 1), id_color_row + r);
			m_color_rows[r]->setVisible(false);
			attach(m_color_rows[r]);
		}

		if(m_mp)
			m_tough_btn->setVisible(false);
		if(edit)
			applySoldierDef(*edit);
		else if(prefab_idx >= 0 && prefab_idx < (int)game::retailPrefabs().size())
			applyPrefab(prefab_idx);
		else
			refreshLabels();
		applyShownColors();
	}

	// Retail bug U5: the lists showed their entry but 0x662be0(0) fired no change, so the
	// character kept its own colours until an entry was picked; fixed: on open every list's shown
	// entry is applied, as if picked (game::creatorShownColorPicks).
	void applyShownColors() {
		game::creatorShownColorPicks(m_color_pick, m_color_idx);
		for(int i = 0; i < 3; i++)
			if(m_color_pick[i] < colorTable(i).size())
				m_colors[s_color_segs[i]] = colorTable(i)[m_color_pick[i]];
	}

	const game::CustomSoldierDef &mpResult() const { return m_mp_result; }

	void applySoldierDef(const game::CustomSoldierDef &def) {
		m_mp_result = def;
		m_name = def.name;
		string race = toLower(def.race);
		if(race == "mutant" || race == "supermutant")
			race = "super_mutant";
		m_race_idx = 0;
		for(int i = 0; i < (int)arraySize(s_race_ids); i++)
			if(race == s_race_ids[i])
				m_race_idx = i;
		m_female = def.actor_proto == "female";
		for(int i = 0; i < 7; i++) // ui27: the spins hold the base
			m_stats[i] = def.base_special[i];
		m_selected_traits.clear();
		for(const auto &t : def.traits)
			if(hasTraitSlot(t) && m_selected_traits.size() < 2)
				m_selected_traits.push_back(t);
		m_tag_skills = def.tag_skills;
		// 0x45d690: the character's own portrait if the list has it, else the first entry
		m_portrait_idx = 0;
		auto ports = portraitList();
		for(int n = 0; n < (int)ports.size(); n++)
			if(ports[n] == def.portrait)
				m_portrait_idx = n;
		m_colors = game::soldierColors(def);
		for(int i = 0; i < 3; i++) {
			m_color_pick[i] = def.color_picks[i];
			m_color_idx[i] = max(0, def.color_picks[i]);
		}
		refreshLabels();
	}

	const char *typeName() const override { return "CharCreateDialog"; }

	bool onEvent(const Event &event) override {
		if(event.type == Event::button_clicked) {
			int id = event.value;
			if(id >= id_color && id < id_color + 3) {
				int picker = id - id_color;
				m_open_picker = m_open_picker == picker ? -1 : picker;
				layoutColorRows();
				return true;
			}
			if(id >= id_color_row && id < id_color_row + 16) {
				if(m_open_picker >= 0 && id - id_color_row < colorTable(m_open_picker).size()) {
					int row = id - id_color_row;
					m_color_idx[m_open_picker] = row;
					m_color_pick[m_open_picker] = row;
					m_colors[s_color_segs[m_open_picker]] = colorTable(m_open_picker)[row];
				}
				m_open_picker = -1;
				layoutColorRows();
				return true;
			}
			if(m_open_picker >= 0) {
				m_open_picker = -1;
				layoutColorRows();
			}
			if(id == id_color_close)
				return true;
			if(id == id_cancel) {
				close(0);
				return true;
			}
			if(id == id_done) {
				if(string err = validationError(); !err.empty())
					showError(err);
				else {
					commitCharacterAndConfig();
					close(1);
				}
				return true;
			}
			if(id == id_race) {
				// Retail race button 0x45dfc0 opens the race list (tables/races.txt
				// usable_races) only on the MP creator (WCharacter mode bit 6, flags 0x51) and
				// the developer 'Make' screen (bit 3); the campaign creator (sel_char New,
				// flags 0x11) keeps the BOS (human) race
				if(!m_mp)
					return true;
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
			if(id == id_name) { // CName -> input_single
				m_name_popup = make_shared<io::InputSingleDialog>(
					size() / 2, locale::get("charCreate_nameTitle", "NAME"),
					locale::get("charCreate_nameSub", "Change Name:"), m_name, 16);
				attach(m_name_popup, true);
				return true;
			}
			if(id == id_port_prev || id == id_port_next) {
				int count = max(1, (int)portraitList().size());
				m_portrait_idx = (m_portrait_idx + (id == id_port_next ? 1 : count - 1)) % count;
				return true;
			}
			if(id == id_rot_prev || id == id_rot_next) {
				m_preview_dir = (m_preview_dir + (id == id_rot_next ? 1 : 7)) % 8;
				return true;
			}
			if(id == id_sex) {
				m_female = !m_female;
				m_portrait_idx = 0;
				refreshLabels();
				return true;
			}
			if(id == id_age) { // CAge: the retail age picker is undocumented; cycles 16..35
				m_age = m_age >= 35 ? 16 : m_age + 1;
				refreshLabels();
				return true;
			}
			if(id >= id_stat && id < id_stat + 14) {
				int idx = (id - id_stat) / 2;
				bool inc = ((id - id_stat) % 2) == 1;
				// ui27: 0x60ba20 (create mode): + while points are left and base + the trait
				// modifier is below the racial max; - while the base is above the racial min
				const char *race = s_race_ids[m_race_idx];
				if(inc) {
					if(game::creatorCanRaise(m_stats, race, m_selected_traits, idx, pointsLeft()))
						m_stats[idx]++;
				} else if(game::creatorCanLower(m_stats, race, idx)) {
					m_stats[idx]--;
				}
				m_info = {Info::stat, idx};
				refreshLabels();
				return true;
			}
			if(id >= id_stat_info && id < id_stat_info + 7) {
				m_info = {Info::stat, id - id_stat_info};
				return true;
			}
			if(id >= id_trait && id < id_trait + 16) { // trait lamp (max 2: char_traitserr)
				string tname = traitName(id - id_trait);
				auto it = std::find(m_selected_traits.begin(), m_selected_traits.end(), tname);
				if(it != m_selected_traits.end())
					m_selected_traits.erase(it);
				else if(m_selected_traits.size() < 2)
					m_selected_traits.push_back(tname);
				else
					showError(locale::get("char_traitserr", "You already have the maximum of two traits!"));
				m_info = {Info::trait, id - id_trait};
				refreshLabels();
				return true;
			}
			if(id >= id_trait_info && id < id_trait_info + 16) {
				m_info = {Info::trait, id - id_trait_info};
				return true;
			}
			if(id >= id_tag && id < id_tag + 18) { // tag lamp (max 3: char_tagserr)
				int sk = s_tag_skill_ids[id - id_tag];
				auto it = std::find(m_tag_skills.begin(), m_tag_skills.end(), sk);
				if(it != m_tag_skills.end())
					m_tag_skills.erase(it);
				else if((int)m_tag_skills.size() < maxTagSkills())
					m_tag_skills.push_back(sk);
				else
					showError(locale::get("char_tagserr", "You already have the maximum of three tag skills!"));
				m_info = {Info::skill, id - id_tag};
				refreshLabels();
				return true;
			}
			if(id >= id_skill_info && id < id_skill_info + 18) {
				m_info = {Info::skill, id - id_skill_info};
				return true;
			}
			if(id == id_tough) {
				m_tough_guy = !m_tough_guy;
				m_info = {Info::tough_guy, 0};
				refreshLabels();
				return true;
			}
		} else if(event.type == Event::window_closed && m_name_popup &&
				  event.source == m_name_popup.get()) {
			if(event.value == 1) {
				string name = m_name_popup->text();
				size_t first = name.find_first_not_of(" \t");
				size_t last = name.find_last_not_of(" \t");
				m_name = first == string::npos ? string() : name.substr(first, last - first + 1);
			}
			m_name_popup.reset();
			refreshLabels();
			return true;
		} else if(event.type == Event::window_closed && m_error_box &&
				  event.source == m_error_box.get()) {
			m_error_box.reset();
			return true;
		} else if(event.type == Event::escape) {
			if(m_name_popup || m_error_box)
				return false;
			close(0);
			return true;
		}
		return false;
	}

	void drawContents(Canvas2D &out) const override {
		FRect r(float2(0, 0), float2(width(), height()));
		if(PVImageView back = res::getGuiTexture("back/CharCreate")) {
			out.setMaterial({back, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(r);
			out.setMaterial({});
		} else {
			drawWindow(out, IRect({0, 0}, rect().size()), WindowStyle::gui_dark, 3);
		}

		const auto &font = res::getFont("liberation_16");
		const auto &digits = res::getFont("bos_spin_large"); // retail odometer digits
		const auto &stencil = res::getFont("transformers_20");
		const auto &stencil30 = res::getFont("transformers_30");
		const Color green(60, 248, 0), red(255, 60, 40), gold(232, 196, 104), counter(225, 225, 215);
		FontStyle green_left{green, ColorId::black, HAlign::left, VAlign::top};
		const float small = res::textScale(0.72f);

		SoldierRPG rpg = previewSoldier();
		int special[7];
		retailSpecial(rpg, special);
		auto derived = retailDerivedStats(rpg);
		const auto &race = game::retail::raceRules(s_race_ids[m_race_idx]);

		auto drawCounter = [&](IRect well, int value) {
			res::drawText(digits, out, FRect(well),
						{res::retailFonts() ? Color(255, 255, 255) : counter, ColorId::black,
						 HAlign::center, VAlign::center},
						stdFormat("%02d", clamp(value, 0, 99)));
		};

		// SPECIAL rows: stencil label, odometer, rating word (red outside the racial range)
		namespace L = game::char_create_layout;
		auto drumRect = [](int2 pos) { return IRect(pos, pos + int2(32, 22)); };
		static const char *short_names[7] = {"ST", "PE", "EN", "CH", "IN", "AG", "LK"};
		// ui25: each text in its decoded box with the retail alignment (L::*_align)
		for(int i = 0; i < 7; i++) {
			drawRetailBoxText(out, stencil30, 1.0f, L::specialLabel(i), L::special_label_align, gold,
							  short_names[i]);
			drawCounter(drumRect(L::specialDrumPos(i)), special[i]);
			// ui27: red when the current value (base + traits) is outside the racial range
			// (0x460360, create mode)
			bool bad = !game::creatorStatInRange(m_stats, s_race_ids[m_race_idx], m_selected_traits, i);
			drawRetailBoxText(out, font, small, L::specialRating(i), L::text_align, bad ? red : green,
							  specialRatingWord(special[i]));
		}
		// retail: fnt_large like the SPECIAL labels, centred (0x45f1e0 style 2)
		drawRetailBoxText(out, res::retailFonts() ? stencil30 : stencil, 1.0f, L::charPointsLabel(),
						  L::char_points_align, gold, toUpper(locale::get("name_charPoints", "Char Pts:")));
		drawCounter(drumRect(L::charPointsDrumPos()), pointsLeft());

		// Hit Points CRT and the derived statistics CRT (0x460e90, as the review sheet)
		auto lineAt = [&](IRect r, const string &text, int dx = 0) {
			drawRetailBoxText(out, font, small, dx ? L::valueBox(r, dx) : r, L::text_align,
							  green_left.text_color, text);
		};
		lineAt(L::statusLine(0), format("% %/%", locale::get("name_maxHitPoints", "Hit Points"),
										derived.max_hp, derived.max_hp));
		int dmg_res = derived.resist[0];
		struct DerivedRow {
			const char *label;
			string value;
		} rows[] = {
			{"Armor Class", toString(derived.armor_class)},
			{"Melee Dmg.", toString(derived.melee_damage)},
			{"Bonus Dmg.", stdFormat("%d%%", derived.bonus_damage)},
			{"Damage Res.", stdFormat("%d%%", dmg_res)},
			{"Poison Res.", stdFormat("%d%%", derived.poison_resist)},
			{"Rad. Res.", stdFormat("%d%%", derived.rad_resist)},
			{"Action Pts.", toString(derived.max_ap)},
			{"Carry Wt.", toString(derived.carry_weight)},
			{"Heal Rate", toString(derived.heal_rate)},
			{"Crit. Chance", toString(derived.crit_chance)},
			{"Skill rate", toString(derived.skill_rate)},
			{"Perk rate", toString(derived.perk_rate)},
		};
		for(int n = 0; n < arraySize(rows); n++) {
			lineAt(L::derivedRow(n), rows[n].label);
			lineAt(L::derivedRow(n), rows[n].value, L::derived_value_dx);
		}

		// OPTIONAL TRAITS (0x463e40)
		drawRetailBoxText(out, stencil30, 1.0f, L::traitsTitle(), L::traits_title_align, gold,
						  toUpper(locale::get("name_otraits", "Optional Traits")));
		auto traits = raceTraits();
		for(int i = 0; i < (int)traits.size() && i < 16; i++) {
			string label = locale::get(("short_" + retailLocaleStem(traits[i])).c_str(), traits[i].c_str());
			drawRetailBoxText(out, font, small, L::traitRow(i), L::text_align,
							  hasTrait(traits[i]) ? Color(255, 255, 255) : green, label);
		}

		// SKILLS with the TAGS counter (0x4624c0)
		drawRetailBoxText(out, stencil30, 1.0f, L::skillsTitle(), L::text_align, gold,
						  toUpper(locale::get("name_skills", "Skills")));
		drawCounter(drumRect(L::tagsDrumPos()), max(0, maxTagSkills() - (int)m_tag_skills.size()));
		drawRetailBoxText(out, stencil30, 1.0f, L::tagsLabel(), L::text_align, gold,
						  toUpper(locale::get("short_tagSkills", "Tags")));
		for(int i = 0; i < 18; i++) {
			int sk = s_tag_skill_ids[i];
			Color c = isSkillTagged(sk) ? Color(255, 255, 255) : green;
			IRect row = L::skillRow(i);
			drawRetailBoxText(out, font, small, row, L::text_align, c, skillLabel(sk));
			drawRetailBoxText(out, font, small, L::valueBox(row, L::skill_value_dx), L::text_align, c,
							  stdFormat("%d%%", rpg.skills[sk]));
		}

		drawInfoPaper(out);

		// HAIR / SKIN / OTHER pull-down colour lists: gui/misc/multiplayer_color modulated by
		// the ColorVector's rgb (0x662f60); the chosen colour recolours the preview sprite
		const char *swatch_keys[3] = {"charCreate_colorHair", "charCreate_colorSkin", "charCreate_colorOther"};
		const char *swatch_defs[3] = {"HAIR", "SKIN", "OTHER"};
		for(int i = 0; i < 3; i++) {
			IRect pr = colorPickerRect(i);
			drawColorSwatch(out, pr.min(), colorTable(i)[m_color_idx[i]]);
			// retail 03_char_create: fnt_medium in a pale gold
			drawRetailBoxText(out, res::getFont(res::retailFonts() ? "bos_medium" : "transformers_30"), 1.0f,
							  L::colorLabel(i), L::text_align,
							  res::retailFonts() ? Color(225, 200, 120) : gold,
							  locale::get(swatch_keys[i], swatch_defs[i]));
		}
		if(!m_mp) { // retail: small grey label (fnt_lite), centred in the check box's label box
			const auto &lite = res::getFont(res::retailFonts() ? "bos_lite" : "liberation_16");
			string label = locale::get("option_toughGuy", "Tough Guy");
			float scale = res::textScale(0.72f);
			int text_w = (int)std::lround(float(lite.evalExtents(label).ex()) * scale);
			drawRetailBoxText(out, lite, scale, L::toughGuyLabel(m_tough_btn->size(), text_w),
							  L::tough_guy_align, Color(165, 160, 150), label);
		}

		drawPortraitAndPreview(out);
		if(m_mp) { // retail MP: the character value in the portrait's bottom 14 px (0x4bcd10(1))
			const game::CustomSoldierDef def = buildMpSoldier();
			string pts = format("% %", game::mpRaceRules(def.race).value, locale::get("name_points", "Pts."));
			drawRetailBoxText(out, font, 1.0f, L::pointsLine(), L::points_line_align, Color(170, 255, 140),
							  pts);
		}
		drawColorList(out);
	}

  private:
	struct Info {
		enum Kind { none, stat, skill, trait, tough_guy };
		Kind kind = none;
		int idx = 0;
	};

	static PImageButton makeSmallButton(int2 pos, const char *title, int id) {
		ImageButtonProto proto("btn/small/7", "btn/small/up", "btn/small/dn", "transformers_20",
							   FRect(0.25f, 0.0f, 0.98f, 1.0f));
		proto.sound_name = "butn_bigred";
		return make_shared<ImageButton>(pos, std::move(proto), title, ImageButton::mode_normal, id);
	}

	static string skillLabel(int sk) {
		string name = SoldierRPG::skillName(sk);
		return locale::get(("name_" + retailLocaleStem(name)).c_str(), name.c_str());
	}

	// Info paper: name + description (locale stat.txt / skill.txt / trait.txt desc_*); ui25:
	// with the mod_ label and the gui/pip picture of the key (0x4ba750)
	void drawInfoPaper(Canvas2D &out) const {
		string key, title, desc;
		static const char *stat_stems[7] = {"strength", "perception", "endurance", "charisma",
											"intelligence", "agility", "luck"};
		if(m_info.kind == Info::stat) {
			key = stat_stems[m_info.idx];
			title = locale::get(("name_" + key).c_str(), key.c_str());
			desc = locale::get(("desc_" + key).c_str(), "");
		} else if(m_info.kind == Info::skill) {
			int sk = s_tag_skill_ids[m_info.idx];
			title = skillLabel(sk);
			key = retailLocaleStem(SoldierRPG::skillName(sk));
			desc = locale::get(("desc_" + key).c_str(), "");
		} else if(m_info.kind == Info::trait) {
			string t = traitName(m_info.idx);
			if(t.empty())
				return;
			key = retailLocaleStem(t);
			title = locale::get(("name_" + key).c_str(), t.c_str());
			desc = locale::get(("desc_" + key).c_str(), "");
		} else if(m_info.kind == Info::tough_guy) {
			title = locale::get("option_toughGuy", "Tough Guy");
			desc = locale::get("optionHelp_toughGuy",
							   "This option is for advanced players only.  You will only be allowed to "
							   "save your game while inside Brotherhood bunkers, and you will gain 30% "
							   "more XP rewards.");
		} else {
			return;
		}
		// Info panel 0x4ba380 at (0x131, 0x105)
		drawRetailInfoPanel(out, key, title, desc);
	}

	void showError(const string &msg) {
		if(m_error_box)
			return;
		m_error_box = make_shared<io::WarningDialog>(size() / 2, msg);
		attach(m_error_box, true);
	}

	// Retail DONE checks in 0x467560's order (ui27): char_nameerror, char_tagsused,
	// char_statsused, char_statsrange (0x60bb50 -> 0x60a960: every current value within the
	// racial range, the base sum within the pool)
	string validationError() const {
		if(m_name.empty())
			return locale::get("char_nameerror",
							   "You must choose a name, click on the name button to set your name.");
		if((int)m_tag_skills.size() < maxTagSkills())
			return locale::get("char_tagsused",
							   "You must select all tag skills before starting the game!");
		if(pointsLeft() > 0)
			return locale::get("char_statsused",
							   "You must use all character points before starting the game!");
		if(!game::creatorSpecialInRange(m_stats, s_race_ids[m_race_idx], m_selected_traits))
			return locale::get("char_statsrange", "All stats must be within valid ranges (not "
												  "red) before starting the game!");
		return {};
	}

	void applyPrefab(int idx) {
		const auto &p = game::retailPrefabs()[idx];
		m_name = game::retailPrefabName(p);
		m_female = p.female;
		m_age = p.age;
		m_race_idx = 0;
		m_portrait_idx = 0;
		auto ports = portraitList();
		for(int n = 0; n < (int)ports.size(); n++)
			if(ports[n] == p.key)
				m_portrait_idx = n;
		for(int i = 0; i < 7; i++)
			m_stats[i] = p.special[i];
		m_colors = game::retailPrefabColors(p);
		m_tag_skills = {p.tags[0], p.tags[1], p.tags[2]};
		m_selected_traits.clear();
		for(auto *t : p.traits)
			if(t)
				m_selected_traits.emplace_back(t);
		refreshLabels();
	}

	// Retail pool: racial median SPECIAL + 5 (humans 35 + 5 = 40)
	int pointPool() const { return game::creatorSpecialPool(s_race_ids[m_race_idx]); }
	int pointsLeft() const {
		int sum = 0;
		for(int i = 0; i < 7; i++)
			sum += m_stats[i];
		return pointPool() - sum;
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

	// Portrait choices (ui24): the retail creator's tables for the race and sex (0x45b650:
	// tables/male.txt, female.txt, supermutants.txt, ghouls.txt, deathclaws.txt, robots.txt,
	// dog.txt), in SP (flags 0x11) and MP (0x51) alike
	vector<string> portraitList() const {
		vector<string> valid;
		for(const char *name : game::retailPortraitList(s_race_ids[m_race_idx], m_female))
			if(res::getGuiTexture(format("char/%", name).c_str()))
				valid.push_back(name);
		return valid;
	}
	string portraitName() const {
		auto list = portraitList();
		if(list.empty())
			return game::mpDefaultPortrait(s_race_ids[m_race_idx], m_female);
		return list[clamp(m_portrait_idx, 0, (int)list.size() - 1)];
	}
	string actorProtoName() const {
		string race = s_race_ids[m_race_idx];
		const char *proto = race == "super_mutant" ? "mutant" :
							race == "ghoul"		   ? "ghoul" :
							race == "deathclaw"	   ? "deathclaw" :
							race == "robot"		   ? "robot" :
							race == "dog"		   ? "dog" :
							m_female			   ? "female" :
													 "male";
		return findProto(proto, ProtoId::actor).isValid() ? string(proto) : string("male");
	}

	static void drawColorSwatch(Canvas2D &out, int2 pos, const game::SegmentColor &col) {
		if(auto tex = res::getGuiTexture("misc/multiplayer_color")) {
			out.setMaterial({tex, IColor(col.swatch()), SimpleBlendingMode::normal});
			out.addFilledRect(FRect(float2(pos), float2(pos) + float2(tex->size2D())));
		} else {
			out.setMaterial({});
			out.addFilledRect(FRect(float2(pos), float2(pos + int2(22, 26))), col.swatch());
		}
		out.setMaterial({});
	}

	void drawColorList(Canvas2D &out) const {
		if(m_open_picker < 0)
			return;
		IRect list = colorListRect();
		if(auto tex = res::getGuiTexture("misc/drop_down")) {
			out.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(FRect(float2(list.min()), float2(list.min() + tex->size2D())));
			out.setMaterial({});
		} else {
			drawWindow(out, list, WindowStyle::gui_dark, 3);
		}
		auto table = colorTable(m_open_picker);
		for(int r = 0; r < table.size(); r++) {
			float2 bar(list.x() + 14, list.y() + 12 + r * color_row_height);
			out.addFilledRect(FRect(bar, bar + float2(112, 6)), table[r].swatch());
		}
	}

	void drawPortraitAndPreview(Canvas2D &out) const {
		IRect sr = spriteRect();
		drawRetailPortrait(out, portraitRect(), portraitName());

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
		auto tex = sprite.getFrame(seq, frame, dir, tex_rect, &m_colors);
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

	SoldierRPG previewSoldier() const {
		SoldierRPG rpg;
		rpg.str = m_stats[0];
		rpg.per = m_stats[1];
		rpg.end = m_stats[2];
		rpg.cha = m_stats[3];
		rpg.intel = m_stats[4];
		rpg.agi = m_stats[5];
		rpg.lck = m_stats[6];
		rpg.race = s_race_ids[m_race_idx];
		rpg.tag_skills = m_tag_skills;
		rpg.traits = m_selected_traits;
		SinglePlayerMode::finalizeNewSoldier(rpg);
		return rpg;
	}

	void refreshLabels() {
		m_name_btn->setLabel(m_name.empty() ? string(locale::get("charCreate_nameTitle", "NAME")) :
											  toUpper(m_name));
		m_age_btn->setLabel(format("% %", toUpper(locale::get("name_age", "Age")), m_age));
		m_sex_btn->setLabel(m_female ? "FEMALE" : "MALE");
		m_race_btn->setLabel(toUpper(s_race_labels[m_race_idx]));
		auto traits = raceTraits();
		for(int i = 0; i < 16; i++) {
			bool used = i < (int)traits.size();
			m_trait_btns[i]->setVisible(used);
			m_trait_info[i]->setVisible(used);
			m_trait_btns[i]->press(used && hasTrait(traits[i]));
		}
		for(int i = 0; i < 18; i++)
			m_tag_btns[i]->press(isSkillTagged(s_tag_skill_ids[i]));
		m_tough_btn->press(m_tough_guy);
	}

	game::CustomSoldierDef buildMpSoldier() const {
		game::CustomSoldierDef def = m_mp_result;
		def.name = m_name;
		string race = s_race_ids[m_race_idx];
		def.race = race == "super_mutant" ? "mutant" : race;
		def.actor_proto = actorProtoName();
		def.traits = m_selected_traits;
		// ui27: the base and the current SPECIAL with the traits (0x6080c0 / 0x6088d0); FreeFT
		// stored the base as the current value, without the trait modifiers
		game::soldierSetBaseSpecial(def, m_stats);
		def.tag_skills = m_tag_skills;
		SoldierRPG rpg = previewSoldier();
		for(int i = 0; i < game::CustomSoldierDef::kNumSkills; i++)
			def.skills[i] = rpg.skills[i];
		for(int i = 0; i < 3; i++)
			def.color_picks[i] = m_color_pick[i];
		def.portrait = portraitName(); // the actor's portrait (0x45ecb0 / 0x45ed80 -> attribute 4)
		return def;
	}

	void commitCharacterAndConfig() {
		if(m_mp) {
			m_mp_result = buildMpSoldier();
			return;
		}
		Config cfg("game");
		cfg.tough_guy = m_tough_guy;
		cfg.save();

		SinglePlayerMode::campaignState() = game::CampaignState();
		auto &cs = SinglePlayerMode::campaignState();
		cs.difficulty = static_cast<game::Difficulty>(clamp(cfg.difficulty, 0, 3));
		cs.tough_guy = m_tough_guy;
		cs.squad_roster = {m_name};

		SoldierRPG rpg = previewSoldier();
		rpg.actor_proto = actorProtoName();
		rpg.portrait_icon = portraitName();
		rpg.colors = m_colors;
		rpg.creator_built = true; // ui25: its sheet in the game shows SAVE (0x45b0a0)
		cs.soldiers[m_name] = rpg;
	}

	shared_ptr<PlateButton> m_name_btn, m_age_btn, m_sex_btn, m_race_btn;
	PImageButton m_trait_btns[16], m_tag_btns[18], m_tough_btn;
	PButton m_trait_info[16];
	io::PInputSingleDialog m_name_popup;
	io::PWarningDialog m_error_box;
	string m_name;
	int m_portrait_idx = 0;
	int m_preview_dir = 0; // sprite preview facing (0..7)
	int m_race_idx = 0;
	bool m_female = false;
	int m_age = 19;
	int m_stats[7] = {5, 5, 5, 5, 5, 5, 5};
	vector<int> m_tag_skills;
	vector<string> m_selected_traits;
	Info m_info;
	bool m_tough_guy = false;
	// Retail bug U5 (fixed by applyShownColors): the lists show entry 0 (0x662be0(0) does not
	// fire the change callback), and the preview actor (and so the committed character,
	// 0x45e163) kept its own colours until an entry was picked.
	int m_color_idx[3] = {0, 0, 0};
	int m_open_picker = -1;
	int m_color_pick[3] = {-1, -1, -1}; // -1: not picked (set on open by applyShownColors)
	game::SpriteColors m_colors;
	bool m_mp = false;
	game::CustomSoldierDef m_mp_result;
	PButton m_color_rows[16];
};

// Retail MP review sheet (WCharacter 0x458b40 with flags 0x60: bit 5 + bit 6, not create mode):
// "Edit Char." (0x4a9fd0) opens it on the chosen character, "Create Char." (0x4a9da0) after
// CharCreate's DONE. CharReview with char_filler and CharRightFill; no SAVE button (bit 6); DONE
// and CANCEL. Name, age, sex, race, SPECIAL, traits and tags are shown only. Level + (bit 5,
// 0x460970), the selected skill's slider with its +/- (0x463b00 / 0x463ba0 -> 0x4639e0) and the
// skill points drum, the perk chooser (0x45aa90, opened by itself while perk points are left
// until it is closed without a perk; then the PERKS button) and the character value in Pts. in
// the portrait widget (0x4bcd10). The rules are game::MpCharSheet; every position is
// game::mp_sheet_layout (fin23, decoded from the WCharacter builders).
class MpCharSheetDialog : public ui::Window {
  public:
	enum {
		id_cancel = 0,
		id_done = 1,
		id_level_up = 2,
		id_spin_up = 3,
		id_spin_down = 4,
		id_perks = 5,
		id_rot_prev = 6,
		id_rot_next = 7,
		id_perk_done = 8,
		id_perk_cancel = 9,
		id_tab = 10, // + tab (PERKS / STATUS / KILLS)
		id_skill = 100, // + skill index
		id_perk_row = 200, // + row of the open chooser
	};
	// Perk chooser list rows (0x6cd7c0 list (36, 47, 276, 181) of the Perks window)
	static constexpr int perk_rows = 12, perk_row_h = 11;

	MpCharSheetDialog(const IRect &rect, const game::CustomSoldierDef &def)
		: Window(rect), m_sheet(def) {
		namespace L = game::mp_sheet_layout;
		for(int i = 0; i < game::CustomSoldierDef::kNumSkills; i++)
			attach(make_shared<HotArea>(L::skillRow(i), id_skill + i));
		for(int t = 0; t < 3; t++)
			attach(make_shared<HotArea>(L::tab(t), id_tab + t));
		m_level_btn = makeArtButton(L::levelPlusPos(), "btn/splus_up", "btn/splus_dn", id_level_up);
		attach(m_level_btn);
		m_spin_up = makeArtButton(L::sliderPlusPos(0), "btn/splus_up", "btn/splus_dn", id_spin_up);
		m_spin_down = makeArtButton(L::sliderMinusPos(0), "btn/sminus_up", "btn/sminus_dn", id_spin_down);
		attach(m_spin_up);
		attach(m_spin_down);
		attach(makeArtButton(L::arrowLPos(), "btn/ArrowL_Up", "btn/ArrowL_Dn", id_rot_prev));
		attach(makeArtButton(L::arrowRPos(), "btn/ArrowR_Up", "btn/ArrowR_Dn", id_rot_next));
		m_perks_btn = makeSmallButton(L::perksPos(), locale::get("name_perks", "Perks"), id_perks);
		attach(m_perks_btn);
		attach(makeSmallButton(L::donePos(), locale::get("genericGui_done", "DONE"), id_done));
		attach(makeSmallButton(L::cancelPos(), locale::get("genericGui_cancel", "CANCEL"), id_cancel));

		// The perk chooser is modal: a cover over the sheet, then its list and buttons
		m_perk_cover = make_shared<HotArea>(IRect(0, 0, L::width, L::height), -1);
		attach(m_perk_cover);
		for(int r = 0; r < perk_rows; r++) {
			m_perk_rows[r] = make_shared<HotArea>(perkRowRect(r), id_perk_row + r);
			attach(m_perk_rows[r]);
		}
		m_perk_done = makeSmallButton(L::perkDonePos(), locale::get("genericGui_done", "DONE"), id_perk_done);
		m_perk_cancel =
			makeSmallButton(L::perkCancelPos(), locale::get("genericGui_cancel", "CANCEL"), id_perk_cancel);
		attach(m_perk_done);
		attach(m_perk_cancel);
		// 0x458b40 runs the perk chooser on open when perk points are left
		openPerkChooserIfDue();
		refresh();
	}

	const char *typeName() const override { return "MpCharSheetDialog"; }
	const game::CustomSoldierDef &result() const { return m_sheet.def(); }

	bool onEvent(const Event &event) override {
		if(event.type == Event::escape) {
			if(m_chooser) {
				closePerkChooser(false);
				return true;
			}
			close(0);
			return true;
		}
		if(event.type != Event::button_clicked)
			return false;
		int id = event.value;
		if(m_chooser) {
			auto perks = m_sheet.eligiblePerks();
			if(id >= id_perk_row && id < id_perk_row + perk_rows) {
				int idx = m_perk_scroll + id - id_perk_row;
				if(idx < (int)perks.size())
					m_perk_pick = idx;
			} else if(id == id_perk_done) { // 0x4b64b0: the picked perk, if any
				if(m_perk_pick >= 0 && m_perk_pick < (int)perks.size() &&
				   m_sheet.choosePerk(perks[m_perk_pick], m_selected))
					closePerkChooser(true);
			} else if(id == id_perk_cancel) {
				closePerkChooser(false);
			}
			refresh();
			return true;
		}
		if(id == id_cancel) {
			close(0);
		} else if(id == id_done) {
			close(1);
		} else if(id == id_level_up) {
			if(m_sheet.levelUp())
				openPerkChooserIfDue(); // 0x460b80
		} else if(id >= id_skill && id < id_skill + game::CustomSoldierDef::kNumSkills) {
			m_selected = id - id_skill; // 0x463d90: the slider moves to the row
		} else if(id >= id_tab && id < id_tab + 3) {
			m_tab = id - id_tab;
		} else if(id == id_spin_up || id == id_spin_down) {
			// Ctrl / Shift: ten steps, or until one fails
			for(int n = 0; n < (m_many ? 10 : 1); n++)
				if(!(id == id_spin_up ? m_sheet.raiseSkill(m_selected) : m_sheet.lowerSkill(m_selected)))
					break;
		} else if(id == id_perks) { // 0x45b5e0
			openPerkChooser();
		} else if(id == id_rot_prev || id == id_rot_next) {
			m_dir = (m_dir + (id == id_rot_next ? 1 : 7)) % 8;
		}
		refresh();
		return true;
	}

	void drawContents(Canvas2D &out) const override {
		namespace L = game::mp_sheet_layout;
		auto drawTex = [&](const char *name, int2 pos) {
			if(auto tex = res::getGuiTexture(name)) {
				out.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
				out.addFilledRect(FRect(float2(pos), float2(pos + tex->size().xy())));
				out.setMaterial({});
				return true;
			}
			return false;
		};
		if(!drawTex("back/CharReview", int2(0, 0)))
			drawWindow(out, IRect(0, 0, 800, 472), WindowStyle::gui_dark, 3);
		drawTex("back/char_filler", L::fillerPos());
		drawTex("back/CharRightFill", L::rightFillPos());

		const auto &def = m_sheet.def();
		SoldierRPG rpg = game::mpSheetSoldier(def, m_sheet.level());
		rpg.skill_points = m_sheet.skillPoints();
		auto derived = retailDerivedStats(rpg);
		const auto &font = res::getFont("liberation_16");
		const auto &digits = res::getFont("bos_spin_large");
		const auto &stencil = res::getFont("transformers_20");
		const auto &stencil30 = res::getFont("transformers_30");
		const Color green(60, 248, 0), gold(232, 196, 104), white(255, 255, 255), counter(225, 225, 215);
		const float small = res::textScale(0.72f);
		auto upper = [](string t) { return toUpper(t); };
		// ui25: every text in its decoded box with the retail alignment (L::*_align)
		auto drawSmall = [&](IRect r, Color c, const string &text, int dx = 0) {
			drawRetailBoxText(out, font, small, dx ? L::valueBox(r, dx) : r, L::text_align, c, text);
		};
		auto drawDrum = [&](int2 pos, int value) { // 2 digit spin_large drum
			res::drawText(digits, out, FRect(float2(pos), float2(pos + int2(32, 22))),
						{res::retailFonts() ? white : counter, ColorId::black, HAlign::center, VAlign::center},
						stdFormat("%02d", clamp(value, 0, 99)));
		};

		// Header plates (0x45ba70): NAME | AGE | SEX | RACE, shown only
		const char *plates[4] = {"btn/CName_Up", "btn/CAge_Up", "btn/CSex_Up", "btn/CRace_Up"};
		// ui25: the name plate is the actor's Name, else locale name_<Display Name> (0x45d9d0 ->
		// 0x64f5d0): "STEIN" for the premade mp_hm04
		string plate_text[4] = {upper(game::soldierSheetName(def)), "19", def.actor_proto == "female" ? "FEMALE" : "MALE",
								upper(def.race)};
		for(int i = 0; i < 4; i++) {
			int2 pos = L::platePos(i);
			auto tex = res::getGuiTexture(plates[i]);
			int2 size = tex ? tex->size().xy() : int2(80, 33);
			if(tex)
				drawTex(plates[i], pos);
			drawRetailBoxText(out, i == 0 ? stencil30 : stencil, 1.0f, IRect(pos, pos + size), L::plate_align,
							  gold, plate_text[i]);
		}

		// SPECIAL (0x45f1e0), shown only
		static const char *abbr[7] = {"ST", "PE", "EN", "CH", "IN", "AG", "LK"};
		int special[7] = {rpg.str, rpg.per, rpg.end, rpg.cha, rpg.intel, rpg.agi, rpg.lck};
		for(int i = 0; i < 7; i++) {
			drawRetailBoxText(out, stencil30, 1.0f, L::specialLabel(i), L::special_label_align, gold, abbr[i]);
			drawDrum(L::specialDrumPos(i), special[i]);
			drawSmall(L::specialRating(i), green, game::retailStatRatingWord(special[i]));
		}

		// Level box with Level + (bit 5)
		int next = game::retail::xpForLevel(min(m_sheet.level() + 1, game::retail::max_level));
		drawSmall(L::levelLine(0), green, format("% %", locale::get("name_level", "Level:"), m_sheet.level()));
		drawSmall(L::levelLine(1), green, format("% %", locale::get("name_experience", "Exp:"), def.xp));
		drawSmall(L::levelLine(2), green, format("% %", locale::get("name_nextLevel", "Next Lv:"), next));

		// Status lines (Hit Points first) and the derived statistics (0x460e90)
		int max_hp = derived.max_hp + def.hp_bonus;
		drawSmall(L::statusLine(0), green,
				  format("% %/%", locale::get("name_maxHitPoints", "Hit Points"), max_hp, max_hp));
		const pair<const char *, string> rows[L::num_derived] = {
			{"armorClass", toString(derived.armor_class)},
			{"meleeDamage", toString(derived.melee_damage)},
			{"bonusDamage", stdFormat("%d%%", derived.bonus_damage)},
			{"normalResist", stdFormat("%d%%", derived.resist[0])},
			{"poisonResist", stdFormat("%d%%", derived.poison_resist)},
			{"radiationResist", stdFormat("%d%%", derived.rad_resist)},
			{"maxActionPoints", toString(derived.max_ap)},
			{"maxCarryWeight", toString(derived.carry_weight)},
			{"healRate", toString(derived.heal_rate)},
			{"criticalChance", toString(derived.crit_chance)},
			{"skillPerLevel", toString(derived.skill_rate)},
			{"levelsPerPerk", toString(derived.perk_rate)},
		};
		for(int n = 0; n < L::num_derived; n++) {
			string key = string("short_") + rows[n].first;
			drawSmall(L::derivedRow(n), green, locale::get(key.c_str(), rows[n].first));
			drawSmall(L::derivedRow(n), green, rows[n].second, L::derived_value_dx);
		}

		// PERKS / STATUS / KILLS tabs (0x464b30); the list shows the perks
		const char *tab_tex[3] = {"btn/statustab1", "btn/statustab2", "btn/statustab3"};
		drawTex(tab_tex[m_tab], L::tabStrip().min());
		const char *tab_keys[3] = {"name_perks", "name_status", "name_kills"};
		const char *tab_defs[3] = {"Perks", "Status", "Kills"};
		for(int t = 0; t < 3; t++)
			drawRetailBoxText(out, stencil, 1.0f, L::tab(t), L::tab_align, gold,
							  upper(locale::get(tab_keys[t], tab_defs[t])));
		if(m_tab == 0) {
			IRect list = L::tabList();
			int y = list.y();
			for(const auto &perk : rpg.perks) {
				if(y + 10 > list.ey())
					break;
				drawSmall(IRect(list.x(), y, list.ex(), y + 10), green, perk);
				y += 10;
			}
		}

		// SKILLS (0x4624c0): title, the skill points drum, tag lamps, rows; the slider marks the
		// selected skill
		drawRetailBoxText(out, stencil30, 1.0f, L::skillsTitle(), L::text_align, gold,
						  upper(locale::get("name_skills", "Skills")));
		drawDrum(L::skillPointsDrumPos(), m_sheet.skillPoints());
		drawRetailBoxText(out, stencil30, 1.0f, L::skillPointsLabel(), L::text_align, gold,
						  upper(locale::get("short_skillPoints", "Pts.")));
		for(int i = 0; i < game::CustomSoldierDef::kNumSkills; i++) {
			bool tagged = isOneOf(i, def.tag_skills);
			drawTex(tagged ? "btn/tag_dn" : "btn/tag_up", L::skillTagPos(i));
			Color c = i == m_selected ? white : green;
			drawSmall(L::skillRow(i), c, rpg.skillName(i));
			drawSmall(L::skillRow(i), c, stdFormat("%d%%", def.skills[i]), L::skill_value_dx);
		}
		drawTex("btn/sk_slider", L::sliderPos(m_selected));

		// Info panel (0x4ba380): the selected skill (ui25: with its mod_ formula and picture)
		{
			string name = rpg.skillName(m_selected);
			string stem = retailLocaleStem(name);
			drawRetailInfoPanel(out, stem, locale::get(("name_" + stem).c_str(), name.c_str()),
								locale::get(("desc_" + stem).c_str(), ""));
		}

		// Right column: the portrait (0x4bbb30, ui24), the sprite and the character value in the
		// portrait's bottom 14 px
		drawRetailPortrait(out, L::portrait(), game::soldierPortrait(def));
		drawSprite(out, L::sprite());
		drawRetailBoxText(out, font, 1.0f, L::pointsLine(), L::points_line_align, Color(170, 255, 140),
						  format("% %", game::mpCharacterValue(def) / 10, locale::get("name_points", "Pts.")));

		if(m_chooser)
			drawPerkChooser(out);
	}

	void onInput(const InputState &state) override {
		m_many = state.isKeyPressed(InputKey::lctrl) || state.isKeyPressed(InputKey::rctrl) ||
				 state.isKeyPressed(InputKey::lshift) || state.isKeyPressed(InputKey::rshift);
		if(m_chooser) {
			int wheel = state.mouseWheelMove();
			int count = (int)m_sheet.eligiblePerks().size();
			if(wheel != 0) {
				m_perk_scroll = clamp(m_perk_scroll - wheel, 0, max(0, count - perk_rows));
				refresh();
			}
		}
	}

  private:
	static IRect perkRowRect(int r) {
		IRect l = game::mp_sheet_layout::perkList();
		return IRect(l.x(), l.y() + r * perk_row_h, l.ex(), l.y() + (r + 1) * perk_row_h);
	}

	static PImageButton makeSmallButton(int2 pos, const string &title, int id) {
		ImageButtonProto proto("btn/small/7", "btn/small/up", "btn/small/dn", "transformers_20",
							   FRect(0.25f, 0.0f, 0.98f, 1.0f));
		proto.sound_name = "butn_bigred";
		return make_shared<ImageButton>(pos, std::move(proto), title, ImageButton::mode_normal, id);
	}

	void openPerkChooser() {
		if(m_sheet.eligiblePerks().empty())
			return;
		m_chooser = true;
		m_perk_pick = -1;
		m_perk_scroll = 0;
	}
	void openPerkChooserIfDue() {
		if(m_sheet.perkChooserDue())
			openPerkChooser();
	}
	void closePerkChooser(bool chosen) {
		m_sheet.perkChooserClosed(chosen);
		m_chooser = false;
		refresh();
	}

	void refresh() {
		namespace L = game::mp_sheet_layout;
		m_level_btn->setVisible(!m_chooser && m_sheet.canLevelUp());
		m_perks_btn->setVisible(!m_chooser && m_sheet.perksButtonShown());
		m_spin_up->setRect(IRect(L::sliderPlusPos(m_selected), L::sliderPlusPos(m_selected) + m_spin_up->size()));
		m_spin_down->setRect(
			IRect(L::sliderMinusPos(m_selected), L::sliderMinusPos(m_selected) + m_spin_down->size()));
		m_perk_cover->setVisible(m_chooser);
		m_perk_done->setVisible(m_chooser);
		m_perk_cancel->setVisible(m_chooser);
		int count = m_chooser ? (int)m_sheet.eligiblePerks().size() : 0;
		for(int r = 0; r < perk_rows; r++)
			m_perk_rows[r]->setVisible(m_perk_scroll + r < count);
	}

	void drawPerkChooser(Canvas2D &out) const {
		namespace L = game::mp_sheet_layout;
		IRect p = L::perkChooser();
		if(auto tex = res::getGuiTexture("back/Perks")) {
			out.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
			out.addFilledRect(FRect(p));
			out.setMaterial({});
		} else {
			drawWindow(out, p, WindowStyle::gui_dark, 3);
		}
		const auto &font = res::getFont("liberation_16");
		const float small = res::textScale(0.72f);
		res::getFont("transformers_30")
			.draw(out, FRect(L::perkTitle()), {Color(232, 196, 104), ColorId::black, HAlign::left, VAlign::center},
				  toUpper(locale::get("char_pickPerk", "Pick a Perk")));
		auto perks = m_sheet.eligiblePerks();
		for(int r = 0; r < perk_rows && m_perk_scroll + r < (int)perks.size(); r++) {
			int idx = m_perk_scroll + r;
			Color c = idx == m_perk_pick ? Color(255, 255, 255) :
					  m_perk_rows[r]->isMouseOver() ? Color(232, 196, 104) : Color(60, 248, 0);
			IRect rr = perkRowRect(r);
			drawScaledText(out, font, float2(rr.x(), rr.y()), small, {c, ColorId::black}, perks[idx]);
		}
		if(m_perk_pick >= 0 && m_perk_pick < (int)perks.size()) {
			IRect info = L::perkInfo();
			string stem = retailLocaleStem(perks[m_perk_pick]);
			const Color ink(40, 30, 16);
			res::getFont("transformers_30")
				.draw(out, FRect(info.x() + 12, info.y() + 9, info.x() + 287, info.y() + 39),
					  {ink, ColorId::transparent, HAlign::left, VAlign::center},
					  toUpper(locale::get(("name_" + stem).c_str(), perks[m_perk_pick].c_str())));
			drawWrappedText(out, font, float(info.x() + 10), float(info.y() + 47), 148.0f, 17.0f, ink,
							locale::get(("desc_" + stem).c_str(), ""));
		}
	}

	void drawSprite(Canvas2D &out, IRect sr) const {
		const auto &def = m_sheet.def();
		auto pidx = findProto(def.actor_proto, ProtoId::actor);
		if(!pidx.isValid())
			return;
		const auto *aproto = dynamic_cast<const ActorArmourProto *>(&getProto(pidx));
		if(!aproto || aproto->sprite_name.empty())
			return;
		const Sprite &sprite = Sprite::get(aproto->sprite_name);
		int seq = aproto->animId(Action::idle, Stance::stand, WeaponClass::unarmed);
		if(seq < 0 || seq >= sprite.size())
			seq = sprite.findSequence("StandBreathe");
		if(seq < 0 || seq >= sprite.size() || sprite.frameCount(seq) <= 0)
			return;
		int dir = m_dir * max(1, sprite.dirCount(seq)) / 8;
		FRect tex_rect;
		auto colors = game::soldierColors(def);
		auto tex = sprite.getFrame(seq, 0, dir, tex_rect, &colors);
		IRect frect = sprite.getRect(seq, 0, dir);
		if(!tex)
			return;
		float2 anchor(float(sr.center().x), float(sr.ey() - 16));
		float scale = min(1.0f, min(float(sr.width() - 6) / max(1, frect.width()),
									float(sr.height() - 6) / max(1, frect.height())));
		out.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		out.addFilledRect(FRect(anchor + float2(frect.min()) * scale, anchor + float2(frect.max()) * scale),
						  tex_rect);
		out.setMaterial({});
	}

	game::MpCharSheet m_sheet;
	PImageButton m_level_btn, m_spin_up, m_spin_down, m_perks_btn, m_perk_done, m_perk_cancel;
	PButton m_perk_cover, m_perk_rows[perk_rows];
	int m_selected = 0; // 0x181a: the slider's row
	int m_tab = 0;
	int m_dir = 0;
	int m_perk_pick = -1, m_perk_scroll = 0;
	bool m_chooser = false, m_many = false;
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
		res::drawText(stencil, out, float2(res::retailCentre(0.0f, float(w), float(res::textAdvance(stencil, title))), 12.0f),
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
				float lx = res::retailCentre(float(vp.x()), float(vp.width()), float(res::textAdvance(font, line)));
				Color col = m_lines[i].is_heading ? Color(255, 200, 0) : Color(195, 240, 200);
				res::drawText(font, out, float2(lx, ly), {col, ColorId::black}, line);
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

// Main menu LOAD: the retail save / load screen (io/save_load_screen.h) in load mode, full
// screen. Closes with the 1-based index of the slot to load in m_slots (0: cancelled).
class LoadSaveDialog : public ui::Window {
  public:
	LoadSaveDialog(const IRect &rect, vector<string> &slots) : Window(rect), m_slots(slots) {
		m_screen.open(SaveLoadScreen::Mode::load, false);
	}

	const char *typeName() const override { return "LoadSaveDialog"; }

	void process(const InputState &state) override {
		float2 vp = float2(size());
		float2 mpos = float2(state.mousePos() - rect().min());
		m_mouse = mpos;
		if(state.isMouseButtonDown(InputButton::left))
			m_screen.mouseDown(mpos, vp);
		if(state.isMouseButtonUp(InputButton::left))
			m_screen.mouseUp();
		m_screen.mouseMove(mpos, vp);
		if(state.mouseWheelMove())
			m_screen.wheel(state.mouseWheelMove(), mpos);
		for(int key : {(int)InputKey::esc, (int)InputKey::enter, (int)InputKey::kp_enter,
					   (int)InputKey::backspace})
			if(state.isKeyDown(key))
				m_screen.keyDown(key);
		double now = getTime();
		m_screen.update(m_last_time > 0.0 ? now - m_last_time : 0.0);
		m_last_time = now;
		if(auto req = m_screen.takeRequest()) {
			m_slots = {req->slot};
			close(1);
			return;
		}
		if(!m_screen.isOpen())
			close(0);
	}

	void drawContents(Canvas2D &out) const override { m_screen.draw(out, m_mouse); }

  private:
	SaveLoadScreen m_screen;
	vector<string> &m_slots;
	float2 m_mouse;
	double m_last_time = 0.0;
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
		auto btn = makeButton(m_back_rect.min() + int2(550, y_off), label, id);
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
	// Native 800x600 back/sel_char.zar, centred on larger windows
	int2 box_size(800, 600);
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
	// Native 800x600 back/CharCreate.zar, centred on larger windows
	int2 box_size(800, 600);
	int2 pos = center();
	m_char_create_dialog = make_shared<CharCreateDialog>(
		IRect(pos - box_size / 2, pos + box_size / 2), premade_idx);
	setMenuButtonsVisible(false);
	attach(m_char_create_dialog, true);
	m_mode = mode_dialog;
}

void MainMenuLoop::openMpCharCreate(int slot, const game::CustomSoldierDef &def) {
	int2 box_size(800, 600);
	int2 pos = center();
	m_mp_char_slot = slot;
	IRect rect(pos - box_size / 2, pos + box_size / 2);
	// Retail: "Edit Char." (0x4a9fd0) opens the review sheet (flags 0x60) on the character;
	// "Create Char." (0x4a9da0) runs CharCreate (flags 0x51) and then that sheet
	if(slot >= 0)
		m_mp_char_create = make_shared<MpCharSheetDialog>(rect, def);
	else
		m_mp_char_create = make_shared<CharCreateDialog>(rect, -1, true, nullptr);
	attach(m_mp_char_create, true);
}

void MainMenuLoop::launchFirstMission() {
	m_intro_starts_campaign = false;
	SinglePlayerMode::campaignState().starting_campaign = true;
	string target_map =
		mapExistsInData("mission01.xml") ? string("mission01.xml") : string("bunker01.xml");
	launchMap(target_map, false);
}

void MainMenuLoop::playIntroMovie(bool start_campaign_after, const char *movie) {
	stopMusic();
	m_intro_starts_campaign = start_campaign_after;
	// Retail intro sequence (startup 0x6c1890 / INTRO button 0x6c1630): movie/intro.bik, then
	// movie/ss00.bik (the Intro Slide Show); BOS.exe plays ss00 nowhere else
	m_intro_queue.clear();
	if(string(movie) == "intro.bik")
		m_intro_queue.push_back("ss00.bik");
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
		SaveLoadScreen::setLastUsedSlot(slot_name);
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
			m_load_slots.clear();
			m_load_dialog = make_shared<LoadSaveDialog>(IRect(rect().size()), m_load_slots);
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
		} else if(id == 3) { // MULTIPLAYER (retail Network Configuration: 800x600 back/Multi)
			FRect rect = FRect(float2(800, 600));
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
		} else if(id == 6) { // EXIT: retail quits at once, no confirmation, no fade (retail4)
			stopMusic();
			m_mode = mode_quitting;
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
		// Retail switches the display mode on DONE (windowed FreeFT resizes its window)
		applyDisplayMode(m_gfx_device);
		setMenuButtonsVisible(true);
		m_mode = mode_normal;
		return true;
	} else if(ev.type == Event::window_closed && m_select_char_dialog.get() == ev.source) {
		m_select_char_dialog.reset();
		if(ev.value == 1) { // TAKE -> Mission 1 (retail plays ss00 only after intro.bik)
			setMenuButtonsVisible(true);
			m_mode = mode_normal;
			launchFirstMission();
		} else if(ev.value >= 100) { // MODIFY chosen initiate
			openCharCreate(ev.value - 100);
		} else if(ev.value == 2) { // CREATE blank custom initiate
			openCharCreate(-1);
		} else { // BACK
			setMenuButtonsVisible(true);
			m_mode = mode_normal;
		}
		return true;
	} else if(ev.type == Event::window_closed && m_mp_char_create.get() == ev.source) {
		if(auto *create = dynamic_cast<CharCreateDialog *>(m_mp_char_create.get())) {
			// CharCreate DONE -> the review sheet; its CANCEL ends the whole flow (0x4a9da0)
			game::CustomSoldierDef def = create->mpResult();
			m_mp_char_create.reset();
			if(ev.value == 1) {
				int2 box_size(800, 600);
				int2 pos = center();
				m_mp_char_create = make_shared<MpCharSheetDialog>(
					IRect(pos - box_size / 2, pos + box_size / 2), def);
				attach(m_mp_char_create, true);
			}
			return true;
		}
		if(auto *sheet = dynamic_cast<MpCharSheetDialog *>(m_mp_char_create.get());
		   sheet && ev.value == 1 && m_multi_menu)
			m_multi_menu->applyCreatedChar(m_mp_char_slot, sheet->result());
		m_mp_char_create.reset();
		return true;
	} else if(ev.type == Event::window_closed && m_char_create_dialog.get() == ev.source) {
		m_char_create_dialog.reset();
		if(ev.value == 1) { // START CAMPAIGN -> Mission 1 (retail plays ss00 only after intro.bik)
			setMenuButtonsVisible(true);
			m_mode = mode_normal;
			launchFirstMission();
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

		// Esc / click skips the current movie only (each movie of the sequence plays in turn)
		if(!m_intro_video.isPlaying()) {
			while(!m_intro_queue.empty() && !m_intro_video.isPlaying()) {
				string next = m_intro_queue.front();
				m_intro_queue.erase(m_intro_queue.begin());
				string path = retail_media::findMovieFile(
					string(ResManager::instance().dataPath()), next.c_str());
				if(!path.empty())
					m_intro_video.open(path);
			}
		}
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
	if(esc_pressed && (has_popup(m_char_create_dialog) || has_popup(m_mp_char_create) || has_popup(m_select_char_dialog) ||
					   has_popup(m_options_dialog) || has_popup(m_load_dialog)))
		m_esc_blocked = true;
	if(m_esc_blocked) {
		if(!m_gfx_device.window_ref->inputState().isKeyDown(InputKey::esc) &&
		   !(has_popup(m_char_create_dialog) || has_popup(m_mp_char_create) || has_popup(m_select_char_dialog) ||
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

	if(m_multi_menu && !m_mp_char_create) {
		int slot = -1;
		game::CustomSoldierDef def;
		if(m_multi_menu->consumeCharCreateRequest(slot, def))
			openMpCharCreate(slot, def);
	}
	if(!closed_dialog_with_esc && m_mode != mode_quitting && m_mode != mode_transitioning &&
	   (!m_sub_menu || m_mp_char_create))
		process(m_gfx_device.window_ref->inputState());
	if(m_sub_menu) {
		if(m_mode != mode_transitioning && !m_mp_char_create) {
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
		// The label identifies the retail game build that FreeFT targets.
		const auto &vfont = res::getFont("liberation_16");
		res::drawText(vfont, canvas, float2(float(m_back_rect.x() + 10), float(m_back_rect.ey() - 31)),
				   {ColorId::white, res::retailFonts() ? ColorId::transparent : ColorId::black},
				   "Fallout: Tactics (TM).  v1.27, Jun  1 2001");
	}
	Window::draw(canvas);

	canvas.setViewPos(float2());
	if(m_sub_menu && !m_mp_char_create)
		m_sub_menu->draw(canvas);

	if(m_mode == mode_loading)
		m_loading.draw(canvas, canvas.viewport().size() - int2(180, 50));
	drawMenuCursor(canvas);
}

}
