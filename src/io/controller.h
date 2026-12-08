// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/game_mode.h"
#include "game/visibility.h"
#include "game/world.h"
#include <fwk/sys/input.h>

namespace game {
class SinglePlayerMode;
}

namespace hud {
class Hud;
class HudConsole;
class HudTargetInfo;
}

namespace io {

vector<string> discoverMaps();
bool mapFileExists(const string &map_name);

class Controller {
  public:
	Controller(GfxDevice &, game::PWorld world, bool debug_info);
	~Controller();

	void updateView(double time_diff);
	void update(double time_diff);
	void draw(Canvas2D &) const;

	int exitRequested() const { return m_is_exiting; }
	string consumeRequestedMap();

	double timeMultiplier() const {
		return (m_tactical_pause || m_dialogue_open) ? 0.0 : m_time_multiplier;
	}
	void setTimeMultiplier(double mul) { m_time_multiplier = mul; }
	void centerCameraOnPC();
	static void setProfilerStats(string);

  protected:
	void updatePC();
	void onInput(const InputEvent &);
	void drawDebugInfo(Canvas2D &) const;
	void drawCursorIndicator(Canvas2D &) const;
	void drawSquadBar(Canvas2D &) const;
	void drawObjectiveHud(Canvas2D &) const;
	void drawTacticalPauseBadge(Canvas2D &) const;
	void drawDialogueOverlay(Canvas2D &) const;

	void sendOrder(game::POrder &&);

	game::SinglePlayerMode *singlePlayerMode() const;
	game::Actor *getActor();
	void healActor(game::Actor *);
	void cycleMap(int delta);
	void cycleHudLayer();
	void loadLocaleStrings();
	string lookupLocale(const string &key, const string &fallback) const;
	void showDialogue(string title, string text);
	void dismissDialogue();
	void handleSpeechTag(const string &tag);

	struct ShownMessage {
		ShownMessage() : anim_time(0.0f) {}
		ShownMessage(game::UserMessage msg) : message(msg), anim_time(0.0f) {}

		bool empty() const { return message.text.empty(); }
		const string text() const { return message.text; }

		game::UserMessage message;
		float anim_time;
	};

	GfxDevice &m_gfx_device;
	//TODO: m_world can be a reference, not a pointer
	game::PWorld m_world;
	game::WorldViewer m_viewer;
	game::GameMode *m_game_mode;
	game::PPlayableCharacter m_pc;
	game::EntityRef m_actor_ref;
	shared_ptr<game::PCController> m_pc_controller;

	shared_ptr<hud::HudConsole> m_console;
	shared_ptr<hud::Hud> m_hud;
	shared_ptr<hud::HudTargetInfo> m_target_info;

	int2 m_view_pos;
	int2 m_last_mouse_pos;

	enum class CursorMode {
		none,
		attack,
		interact,
	};

	double m_time_multiplier;
	bool m_debug_ai, m_debug_navi;
	bool m_show_debug_info;
	bool m_peek_occluders;

	CursorMode m_cursor_mode;
	bool m_show_cursor_hit_chance;
	float m_cursor_hit_chance;

	Ray3F m_screen_ray;
	game::Intersection m_isect, m_full_isect;
	float3 m_target_pos, m_last_look_at;
	game::Path m_last_path;

	ShownMessage m_main_message;

	int m_is_exiting;
	bool m_god_mode;
	int m_hud_cycle_step;
	string m_requested_map;

	bool m_tactical_pause = false;
	bool m_command_all_squad = false;
	bool m_dialogue_open = false;
	string m_dialogue_title;
	string m_dialogue_text;
	std::map<string, string> m_locale_strings;
};

}
