// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "audio/device.h"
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
		return (m_tactical_pause || m_dialogue_open || m_hub_modal != HubModal::none) ?
				   0.0 :
				   m_time_multiplier;
	}
	void setTimeMultiplier(double mul) { m_time_multiplier = mul; }
	void centerCameraOnPC();
	static void setProfilerStats(string);

  protected:
	enum class HubModal {
		none,
		world_map,
		recruit,
		merchant,
		mechanic,
		char_sheet,
		encounter_prompt,
		ending_choice,
	};

	void updatePC();
	void onInput(const InputEvent &);
	void drawDebugInfo(Canvas2D &) const;
	void drawCursorIndicator(Canvas2D &) const;
	void drawSquadBar(Canvas2D &) const;
	void drawTacticalStatusStrip(Canvas2D &) const;
	void drawObjectiveHud(Canvas2D &) const;
	void drawHudNotification(Canvas2D &) const;
	void drawTacticalPauseBadge(Canvas2D &) const;
	void drawDialogueOverlay(Canvas2D &) const;
	void drawBunkerTopBar(Canvas2D &) const;
	void drawHubModal(Canvas2D &) const;
	void drawRecruitModal(Canvas2D &) const;
	void drawMerchantModal(Canvas2D &) const;
	void drawMechanicModal(Canvas2D &) const;
	void drawWorldMapModal(Canvas2D &) const;
	void drawCharSheetModal(Canvas2D &) const;
	void drawEncounterPromptModal(Canvas2D &) const;
	void drawEndingChoiceModal(Canvas2D &) const;

	void sendOrder(game::POrder &&);

	game::SinglePlayerMode *singlePlayerMode() const;
	bool isBunkerMap() const;
	game::Actor *getActor();
	void healActor(game::Actor *);
	void cycleMap(int delta);
	void cycleHudLayer();
	void loadLocaleStrings();
	string lookupLocale(const string &key, const string &fallback) const;
	string lookupLocaleContaining(const string &needle, const string &fallback) const;
	void showDialogue(string title, string text);
	void dismissDialogue();
	void handleSpeechTag(const string &tag);
	void showHudNotification(string text, float duration = 3.5f);
	void tryPlayBriefingVoiceover(Str map_name);
	void stopVoiceover();
	void quickSaveCampaign();
	void quickLoadCampaign();

	void openHubModal(HubModal modal);
	void closeHubModal();
	void triggerBunkerMedic();
	void triggerBunkerBriefing();
	bool handleBunkerTopBarClick(float2 pos);
	void handleHubModalInput(const InputEvent &);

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

	HubModal m_hub_modal = HubModal::none;
	bool m_merchant_sell_mode = false;
	int m_world_map_page = 0;
	string m_modal_status;
	bool m_travel_active = false;
	bool m_travel_encounter_checked = false;
	float m_travel_progress = 0.0f;
	int m_travel_from_idx = 0;
	int m_travel_to_idx = 0;
	string m_travel_target_map;
	string m_encounter_map;
	string m_hud_toast;
	float m_hud_toast_timer = 0.0f;
	int m_aim_zone = 0; // 0=torso, 1=head, 2=eyes, 3=arms, 4=legs
	audio::PPlayback m_voiceover;
};

}
