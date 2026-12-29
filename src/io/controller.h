// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "audio/ambient.h"
#include "audio/device.h"
#include "game/game_mode.h"
#include "game/item.h"
#include "game/retail_barter.h"
#include "game/retail_media.h"
#include "game/visibility.h"
#include "game/world.h"
#include "gfx/lighting.h"
#include "hud/barter.h"
#include "hud/cursor.h"
#include "io/video_player.h"
#include "sys/config.h"
#include <array>
#include <deque>
#include <functional>
#include <set>
#include <fwk/gfx/image.h>
#include <fwk/sys/input.h>

namespace game {
class SinglePlayerMode;
}

namespace hud {
class Hud;
class HudTargetInfo;
class HostSetupDialog;
}

namespace io {

class SaveLoadScreen;

vector<string> discoverMaps();
bool mapFileExists(const string &map_name);

class Controller {
  public:
	Controller(GfxDevice &, game::PWorld world);
	~Controller();

	void updateView(double time_diff);
	void update(double time_diff);
	void draw(Canvas2D &) const;

	int exitRequested() const { return m_is_exiting; }
	string consumeRequestedMap();
	bool consumeSkipSyncOnMapSwitch();

	bool isSimulationPaused() const;
	void centerCameraOnPC();

  protected:
	enum class HubModal {
		none,
		world_map,
		recruit,
		merchant,
		char_sheet,
		char_create,
		encounter_prompt,
		save_slots,
		loot_transfer,
		skilldex,
	};

	void updatePC();
	void onInput(const InputEvent &);
	void drawCursorIndicator(Canvas2D &) const;
	void drawTargetTooltip(Canvas2D &) const;
	void drawSquadBar(Canvas2D &) const;
	bool hudBarStaysLive() const;
	void drawCombatLog(Canvas2D &) const;
	void drawMpChatBar(Canvas2D &) const;
	void drawDragSelectionBox(Canvas2D &) const;
	void drawHudNotification(Canvas2D &) const;
	void drawTacticalPauseBadge(Canvas2D &) const;
	void drawEnemyTurnBanner(Canvas2D &) const;
	void drawWorldOverlays(Canvas2D &) const;
	void drawLightingOverlay(Canvas2D &) const;
	void drawFogOfWar(Canvas2D &) const;
	void drawDialogueOverlay(Canvas2D &) const;
	void drawDebriefModal(Canvas2D &) const;
	void drawMissionFailedModal(Canvas2D &) const;
	void drawWorldTextWindow(Canvas2D &) const;
	// Trigger windows (TriggerVM::UiRequest): the WTutor message window and Force Speech
	void takeTriggerUiRequests();
	bool handleWorldTextInput(const InputEvent &);
	bool handleEndScreenInput(const InputEvent &);
	struct WorldTextWindow {
		bool open = false;
		string title, text;
	};
	WorldTextWindow m_world_text;
	bool m_save_slots_load = false; // save-slot screen opened by LOAD (title LOAD GAME)
	// End screen (BOS.exe 0x63783d / WEndScreen 0x639bc0): image, "Your team has Failed!", CLOSE
	mutable PVImageView m_end_screen_tex;
	mutable string m_end_screen_name;
	void loadEndScreen(const string &name) const;
	// One team row of the MP end screen: Teams / Score / Frags, the winner's bar green
	struct EndScoreRow {
		string team;
		int score = 0, frags = 0;
		bool winner = false;
	};
	void drawEndScreen(Canvas2D &, const string &label, CSpan<EndScoreRow> scores = {},
					   bool close_button = true) const;
	// Seconds since the MP game ended: the in-world won / failed line shows first, the
	// end screen picture about 10 s later (retail5 R5.6)
	double m_mp_end_elapsed = 0.0;
	void drawHubModal(Canvas2D &) const;
	void drawRecruitModal(Canvas2D &) const;
	void drawMerchantModal(Canvas2D &) const;
	void drawWorldMapModal(Canvas2D &) const;
	void drawCharSheetModal(Canvas2D &) const;
	// MP character screen (retail panel 3 in a net game): level-up spending on the server's
	// sheet; DONE sends the steps (0x467900 -> 0x634aa0), CANCEL drops them
	void drawMpCharSheet(Canvas2D &) const;
	bool handleMpCharSheetClick(float2 mpos);
	struct MpLevelUpStep {
		int kind = 0, skill = -1;
		string perk;
	};
	vector<MpLevelUpStep> m_mp_levelup;
	// MP RECRUITS screen (controller_mp_screens.cpp, r5_mpA_s1): the premade pool by price when
	// the server's Custom Characters is off; DONE hires the squad (submitSquad)
	struct MpRecruitsState {
		bool open = false;
		bool done = false;		 // squad sent: wait for it to spawn
		int sel = 0;			 // >= 0: grid index (mpRecruitOrder), < 0: squad slot -1 - sel
		int scroll = 0;			 // first grid row
		vector<int> squad;		 // grid indices of the hired recruits
		double elapsed = 0.0;	 // countdown (net.squadSelectTime)
		bool chat_focus = false; // Chat: field
		string buf;
		bool swallow_up = false; // DONE's button-up must not reach the HUD under it
		bool timed_out = false;	 // squad_outOfTime: closed without a squad (0x10)
	} m_mp_recruits;
	int m_mp_recruit_view = -1; // VIEW: grid index shown on the char sheet
	bool m_mp_scores_held = false; // Tab held in a net game: SCORES (r5_mpA_scores)
	bool m_mp_connecting = false;  // CONNECTING list up (mp14): squad picked, game not started
	bool handleMpConnectingInput(const InputEvent &);
	void updateMpScreens(double time_diff);
	bool handleMpRecruitsInput(const InputEvent &);
	void drawMpRecruits(Canvas2D &) const;
	void drawMpScores(Canvas2D &) const;
	// Lobby / RECRUITS chat log: "Name: text" lines with the player's colour dot
	void drawMpChatLog(Canvas2D &, const FRect &, const std::deque<string> &) const;
	static void drawMpCheckMark(Canvas2D &, const FRect &, IColor);
	void drawCharCreateModal(Canvas2D &) const;
	void drawEncounterPromptModal(Canvas2D &) const;
	void drawSaveSlotsModal(Canvas2D &) const;
	void drawLootTransferModal(Canvas2D &) const;
	// The vehicle trunk as loot stacks (one entry per item id, in trunk order)
	vector<Pair<game::Item, int>> vehicleTrunkStacks() const;
	void drawSkilldexModal(Canvas2D &) const;

	void sendOrder(game::POrder &&);

	game::SinglePlayerMode *singlePlayerMode() const;
	bool isBunkerMap() const;
	game::Actor *getActor();
	void trySwapActiveWeapon(game::Actor *);
	void useHandItem(game::Actor *, int hand);
	void loadLocaleStrings();
	string lookupLocale(const string &key, const string &fallback) const;
	string lookupLocaleContaining(const string &needle, const string &fallback) const;
	void showDialogue(string title, string text);
	void dismissDialogue();
	void handleSpeechTag(const string &tag);
	void showHudNotification(string text, float duration = 3.5f, bool log_to_combat = true);
	// Length of the path the actor would walk to `target` (straight line if no path is found);
	// retail charges move AP per tile walked (catalogue §3 / combat4).
	// found (optional): false when no path leads there (the length is then the straight line)
	float walkDistance(const game::Actor *actor, const float3 &target, bool *found = nullptr,
					   float *climb = nullptr) const;
	// fin22: Alt-click move reserve (0x546100 -> item vfunc 0x698): the AP of the unit's active
	// weapon mode, as the attack click prices it (mode button, aimed-shot surcharge)
	float moveReserveAP(const game::Actor *actor) const;
	void tryPlayBriefingVoiceover(Str map_name);
	void stopVoiceover();
	void updateBackgroundMusic(double time_diff);
	string selectDesiredMusicTrack() const;
	string battleTrackForFoes() const;
	mutable string m_battle_track; // MX_BA_* stem latched for the current combat
	void stopBackgroundMusic(float blend_out = 0.8f);
	void stopMusicOverlay(float blend_out);
	void initFogOfWar();
	void updateFogOfWar();
	bool playMovie(const string &movie_name, bool scripted = false);
	void advanceMovieQueue();
	vector<string> archiveMovies() const;
	string movieArchiveTitle(const string &movie_name) const;
	bool playKeyVoiceover(const string &key, bool enqueue = false);
	string resolveSpeechNodeKey(const string &speech_id) const;
	void updateMediaQueues();
	void revealWorldFogAround(int page, float2 norm_pos);
	bool quickSaveCampaign();
	void quickLoadCampaign();
	// Retail save / load screen and the save pictures (controller_save_load.cpp)
	void openSaveScreen(bool load);
	void closeSaveScreen();
	void handleSaveScreenInput(const InputEvent &);
	bool handleChrSaveInput(const InputEvent &); // ui26: true while the .chr dialog is open
	void requestSaveShot();
	void updateSaveShot(double time_diff);
	void submitSaveShot(Canvas2D &frame) const;
	void addUnitCircles(SceneRenderer &) const;
	void drawScene(Canvas2D &) const; // map, lighting and fog of war
	void drawHudLayers(Canvas2D &, IRect viewport) const;
	bool performSave(const string &slot, string *error = nullptr);
	bool performQuickSave();
	bool loadSaveSlot(const string &slot);
	Dynamic<SaveLoadScreen> m_save_screen;
	mutable bool m_save_shot_requested = false, m_save_shot_waiting = false;
	mutable IRect m_save_shot_view, m_save_shot_content;
	double m_save_shot_wait = 0.0;
	Image m_save_shot_preview, m_save_shot_thumb;
	bool m_quicksave_pending = false;
	bool m_save_from_world_map = false;

	void openHubModal(HubModal modal);
	void closeHubModal();
	void snapshotCharSheetSkills();
	void revertCharSheetSkills();
	bool handleSquadBarClick(float2 pos, bool right_click = false, bool shift_held = false);
	bool handleMinimapClick(float2 pos);
	void handleHubModalInput(const InputEvent &);
	bool handleVehicleCtrlClick(game::Actor *);
	bool m_pending_vehicle_board = false;
	bool executeTargetedSkill(int skill_id, game::Entity *target);
	void drawIsometricRadarInCrt(Canvas2D &, const FRect &crt_rect) const;
	bool isPipBoyDialogue() const;
	bool isTutorialDialogue() const;
	int2 mouseToWorldScreen(int2 mouse_pos) const;
	float2 worldToViewport(const float3 &world_pos) const;
	hud::TacticalCursor computeTacticalCursor(string &out_label) const;
	// Ladder column (ladders.h) under the mouse, -1 if none
	int hoveredLadderColumn() const;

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

	shared_ptr<hud::Hud> m_hud;
	shared_ptr<hud::HudTargetInfo> m_target_info;

	int2 m_view_pos;
	int2 m_last_mouse_pos;
	bool m_mouse_seen_inside = false;
	int2 m_last_viewport_size = {0, 0};

	enum class CursorMode {
		move,
		attack,
		skill_target,
	};

	CursorMode m_cursor_mode;
	// Hand armed by useHand1 / useHand2 for the attack cursor (-1: the active hand)
	int m_attack_hand = -1;
	int m_active_skill_id = -1;
	game::EntityRef m_pending_skill_target_ref;
	int m_pending_skill_id = -1;
	// Repair skill aimed at the squad's vehicle (not an entity): click position / walk-then-repair
	float3 m_skill_click_pos;
	bool m_has_skill_click_pos = false;
	bool m_pending_vehicle_repair = false;
	game::EntityRef m_pending_repair_zone;
	bool m_show_cursor_hit_chance;
	float m_cursor_hit_chance;

	Ray3F m_screen_ray;
	game::Intersection m_isect, m_full_isect;
	float3 m_target_pos, m_last_look_at;

	ShownMessage m_main_message;

	int m_is_exiting;
	string m_requested_map;
	bool m_skip_sync_on_map_switch = false;

	bool m_tactical_pause = false;
	bool m_command_all_squad = false;
	bool m_dialogue_open = false;
	int m_dialogue_scroll = 0;
	string m_dialogue_title;
	string m_dialogue_text;
	string m_dialogue_launch_map;
	int m_pipboy_tab = 0; // 0=BRIEFINGS, 1=DIALOGUE, 2=MAP, 3=ARCHIVES
	bool m_pipboy_is_premission = false;
	std::deque<pair<string, string>> m_dialogue_history;
	std::map<string, string> m_locale_strings;
	mutable int3 m_walk_cache_from = int3(-1), m_walk_cache_to = int3(-1);
	mutable float m_walk_cache_len = 0.0f, m_walk_cache_climb = 0.0f;
	mutable bool m_walk_cache_found = false;

	HubModal m_hub_modal = HubModal::none;
	int m_charsheet_tab = 0; // 0=PERKS, 1=STATUS, 2=KILLS
	struct SkillAllocStep {
		int skill_idx = 0;
		int skill_delta = 0;
		int sp_cost = 0;
	};
	string m_charsheet_saved_soldier;
	int m_charsheet_saved_skills[18] = {};
	int m_charsheet_saved_sp = 0;
	bool m_charsheet_has_snapshot = false;
	vector<SkillAllocStep> m_charsheet_alloc_history;
	int m_recruit_scroll = 0;
	// Recruit screen selection: a pool index, or recruit_sel_squad + squad slot (-1: none)
	static constexpr int recruit_sel_squad = 1000;
	int m_recruit_sel = -1;
	// Recruit screen VIEW on a pool recruit (r4_recruit3): the sheet shows this recruit (read
	// only, DONE back to the recruit screen); empty: the sheet shows the active soldier
	string m_recruit_view;
	int m_perk_scroll = 0;
	int m_trait_scroll = 0;
	bool m_merchant_sell_mode = false;
	int m_merchant_buy_scroll = 0;
	int m_merchant_sell_scroll = 0;
	hud::BarterState m_barter;
	// Retail barter / gamble partner (BOS.exe WBarterTable): the NPC clicked or chosen in the
	// speech window; none = the bunker quartermaster's campaign stock (script Gui Open)
	game::EntityRef m_barter_trader;
	bool m_barter_gamble = false;
	// Retail barter drag & drop (Manual p. 24): pane 0 soldier items, 1 trader items,
	// 2 soldier table, 3 trader table; `index` is the source item / table row
	struct BarterDrag {
		bool active = false;
		int pane = -1, index = -1;
		float2 start;
	} m_barter_drag;
	// Retail "MOVE ITEMS" (BOS.exe WMoveStackInput, back/multi-take, ctor 0x4a4840): moving a
	// stack asks how many; keypad 0-9, CLEAR, ALL, DONE, CANCEL; 5-digit spinner that opens
	// on the whole stack, the first digit typed replacing it (0x4a5730)
	// The left CRT is a non-draggable item slot (0x48fd20, rect (19,44)-(158,117), set by
	// 0x490210 with the moved entity; 0x4a5288 sets its no-drag flag): the item picture and,
	// for a stack, "x N" (0x4903a0). Also used by the loot screen (Manual p. 21).
	struct MoveItemsBox {
		bool active = false;
		bool trader = false, from_table = false;
		int index = -1, max = 0, value = 0;
		bool fresh = true;
		game::Item item;
		int stack = 0;
	} m_move_items;
	void openMoveItems(bool trader, bool from_table, int index, int count, const game::Item &item);
	void drawMoveItemsBox(Canvas2D &) const;
	// -1: none, 0..9 digits, 10 CLEAR, 11 ALL, 12 DONE, 13 CANCEL
	int moveItemsButtonAt(float2 pos) const;
	// Input while the box is open: returns the amount to move on DONE (0 otherwise)
	int moveItemsInput(const InputEvent &);
	struct BarterStockItem {
		game::Item item;
		int count = 0;
		int source = -1; // trader inventory index, or -1 for quartermaster stock
	};
	vector<BarterStockItem> barterTraderStock() const;
	// The soldier's barter column: the backpack, then the hand weapon (r3_barter1)
	vector<Pair<game::Item, int>> barterPlayerItems() const;
	game::RetailBarterSide barterPlayerSide() const;
	game::RetailBarterSide barterTraderSide() const;
	bool barterTraderIsQM() const;
	string barterTraderName() const;
	void refreshBarterTable();
	void executeBarterOffer();
	void executeGamble();
	void openBarter(game::EntityRef trader, bool gamble);
	// Retail speech window (gui/back/speech, BOS.exe WSpeech 0x4cf4b0)
	struct SpeechWindow {
		bool open = false;
		game::EntityRef npc;
		string name, text, portrait;
		bool gamble = false, barter = false, recruit = false;
	};
	SpeechWindow m_speech;
	bool handleRetailNpcClick(game::Actor &npc);
	void openSpeechWindow(game::Actor &npc, string text);
	// Says a retail speech node: talking-head nodes open the speech window, others float
	void sayRetailSpeech(game::Actor &npc, const string &speech);
	void closeSpeechWindow();
	bool handleSpeechWindowInput(const InputEvent &);
	void drawSpeechWindow(Canvas2D &) const;
	void openGeneralPipboy();
	int m_world_map_page = 0;
	string m_modal_status;
	// ui26: the SP sheet SAVE's character file dialog (0x4c4170 saveChar_title) and the
	// soldier it saves
	Dynamic<SaveLoadScreen> m_chr_save_screen;
	string m_chr_save_soldier;
	bool m_travel_active = false;
	bool m_travel_encounter_checked = false;
	float m_travel_progress = 0.0f;
	float m_travel_leg_px = 0.0f; // current world-map leg in retail map pixels
	string m_encounter_label;	  // forces named in the retail encounter prompt
	int m_travel_from_idx = 0;
	int m_travel_to_idx = 0;
	// The leg in retail world-map pixels (the squad can start at an encounter spot or a fired
	// special's marker, and travel to a marker)
	float2 m_travel_from_px, m_travel_to_px;
	// Retail encounter flash (0x6bcaa0): the squad icon alternates encounter / encounterALT
	// every 180 ms, then the encounter is applied (special loaded, or prompt / load)
	bool m_wm_flash = false;
	float m_wm_flash_time = 0.0f;
	bool m_wm_flash_special = false, m_wm_flash_ask = false;
	string m_wm_flash_map, m_wm_flash_label;
	string m_travel_target_map;
	string m_encounter_map;
	string m_hud_toast;
	float m_hud_toast_timer = 0.0f;
	int m_aim_zone = 0; // 0=torso, 1=head, 2=eyes, 3=arms, 4=legs, 5=groin
	bool m_prefer_burst = false;
	audio::PPlayback m_voiceover;
	audio::PPlayback m_bgm;
	string m_bgm_track;
	string m_bgm_stinger;
	int m_bgm_rotation = 0;
	bool m_bgm_done = false;
	bool m_bgm_pending_start = false;
	// retail environment music state (controller_media.cpp)
	double m_bgm_clock = 0.0;
	retail_media::EnvMusicScheduler m_bgm_env;
	audio::PPlayback m_bgm_overlay; // ambientOverlay_N, mixed over m_bgm (sample channel -2)
	vector<string> m_movie_queue;
	vector<string> m_vo_queue;
	bool m_vo_debrief_seen = false;
	bool m_vo_failed_seen = false;
	VideoPlayer m_video_player;

	// Fog of War coarse grid (0 = unexplored, 1 = explored, 2 = visible)
	static constexpr float s_fow_cell_size = 3.0f;
	bool m_fow_enabled = false;
	int m_fow_w = 0;
	int m_fow_h = 0;
	float m_fow_ground_y = 0.0f;
	double m_fow_accum = 1.0;
	vector<uint8_t> m_fow_grid;
	PVImageView m_world_map_tex;
	PVImageView m_world_terrain_tex;

	// Character creation modal state
	string m_cc_name = "Rex";
	bool m_cc_editing_name = false;
	int m_cc_special[7] = {6, 6, 6, 5, 6, 6, 5};
	int m_cc_tags[3] = {0, 4, 8};
	int m_cc_tag_cursor = 0;

	// Drag-box multi-select state
	bool m_drag_selecting = false;
	int2 m_drag_start = {0, 0};
	int2 m_drag_end = {0, 0};
	vector<int> m_selected_pcs;

	// Two-pane container / corpse loot transfer & vehicle trunk state
	game::EntityRef m_loot_target_ref;
	game::EntityRef m_pending_loot_ref;
	bool m_loot_left_focus = false;
	// Retail loot drag & drop (Manual p. 24, as barter): side 0 soldier, 1 container / corpse
	struct LootDrag {
		bool active = false;
		bool right = false;
		int slot = -1;
		float2 start;
	} m_loot_drag;
	// The loot screen shows the squad vehicle's trunk (INV of a soldier in the vehicle)
	bool m_loot_vehicle = false;
	// The loot screen is the steal window (WSteal): a living unit's backpack, one stack per move
	bool m_loot_steal = false;
	// MP: the server's caught counter when the steal window opened (caught closes it)
	int m_steal_caught_seen = 0;
	// Opens the steal window on `victim` (SP and MP)
	void openStealWindow(game::EntityRef victim);

	// Scrollable combat / event log ticker & bottom-left CRT isometric radar toggle
	std::deque<string> m_combat_log;
	bool m_show_combat_log = true;
	int m_combat_log_scroll = 0;
	bool m_show_radar_in_crt = true;
	float m_radar_zoom = 1.0f;


	// Free-roam Midwest world map state
	bool m_world_fog_revealed[3][10][6] = {};

	// Camera zoom & combat tracer VFX
	float m_camera_zoom = 1.0f;
	struct VisualTracer {
		float3 from, to;
		FColor color;
		float ttl = 0.0f;
		float max_ttl = 0.22f;
		int proj_id = -1;
	};
	vector<VisualTracer> m_visual_tracers;
	std::map<int, float3> m_active_projectile_starts;

	// Ground blood & scorch decals (capped at 128, cleared on map load)
	struct GroundDecal {
		float3 pos;
		FColor color;
		float radius;
	};
	static constexpr size_t s_max_ground_decals = 128;
	std::deque<GroundDecal> m_ground_decals;
	std::set<int> m_known_dead_actors;
	std::set<int> m_known_impacts;

	// Remappable keybinds config
	Config m_config;
	uint32_t m_keybind_revision = 0;
	int m_applied_tb_mode = -1; // last Config::turn_based_mode pushed to SinglePlayerMode

	// Dynamic lighting & spatial ambient emitters
	LightingSystem m_lighting;
	audio::AmbientManager m_ambient;

	// Inline MP chat input bar & one-shot MP camera centering
	bool m_mp_chat_open = false;
	bool m_mp_chat_ignore_backtick = false;
	int m_mp_chat_mode = 0; // 0 Shout (all), 1 Team, 2 Say (whisper)
	string m_mp_chat_buf;
	bool m_mp_camera_centered = false;

	// Clean actor hover tooltip state
	struct TargetTooltipState {
		string name;
		float health = 1.0f;
		float hit_chance = 0.0f;
		int ac_or_kills = 0;
		int faction_or_deaths = 0;
		bool is_sp = true;
		game::PCharacter character;
	};
	TargetTooltipState m_target_tip;

	// Multi-slide epilogue state
	vector<string> m_ending_slides;
	int m_ending_slide_idx = 0;
	string m_ending_title;

	// ---- Retail UI layer (io/controller_retail_ui.cpp) ----
	// keys.cfg hotkeys (catalogue 4a), WarningBox confirmations (4d.11)
	bool handleRetailHotkey(const InputEvent &);
	void retailSelectMember(int idx, bool modify);
	void retailSelectAll();
	// mp30: the squad the player commands: SP the campaign squad, MP the client's own squad
	// (retail MP squads are commanded like SP ones: selection +0xb2 0x40 of the local player's
	// units (vfunc 0x480), multi-select, every command for each selected unit)
	int squadCount() const;
	const game::PlayableCharacter *squadPC(int idx) const;
	const game::Actor *squadActor(int idx) const; // living (not dead / dying) or null
	int squadActiveIndex() const;
	void squadSelect(int idx);
	// Individual turn-based (SP ITB, MP Individual): only the active unit may be selected
	bool squadSelectRefused(int idx) const;
	// MP: the living selected units (the active one first), the units commands go to
	vector<game::EntityRef> mpSelectedUnits() const;
	// MP Individual mode: select the unit whose turn it is when it is ours (0x509bd0 sets its
	// +0xb2 0x40 bit)
	void mpFollowTurnUnit();
	int m_mp_active_pc = 0;
	game::EntityRef m_mp_followed_turn_unit;
	void beginSkilldexSkill(int row);
	void retailEndCharacterTurn();
	void retailToggleTurnBased();
	// Per-character sentry (catalogue §3.14 / §4e): applies to the selected soldiers.
	vector<int> retailSentryTargets() const;
	void retailSetSentry(int mode); // 0 Off, 1 Defensive, 2 Aggressive
	void retailSetSentryThreshold(int level);
	// mp29: sentry commands do nothing in TB / ITB (0x49eb60); overwatch (0x49ec70); the MP
	// client's commanded unit; the active soldier's threshold (percent)
	bool retailSentryCommandsBlocked() const;
	game::EntityRef mpSentryUnit() const;
	void retailOverwatch();
	bool m_accuracy_open = false;
	// END CMBT (Manual p.18) via SinglePlayerMode::requestEndCombat()
	void retailRequestEndCombat();
	// accuracy.zar gauge: the active soldier's sentry accuracy threshold (95/66/33/1 %)
	bool accuracyGaugeVisible() const;
	FRect accuracyGaugeRect() const;
	void drawAccuracyGauge(Canvas2D &) const;
	bool handleAccuracyGaugeInput(const InputEvent &);
	bool squadTabAlertFlash(int pc_index) const;
	string squadTabTooltip(int pc_index) const;
	void openWarningBox(string text, std::function<void()> on_yes, bool ok_only = false);
	bool handleWarningBoxInput(const InputEvent &);
	void drawWarningBox(Canvas2D &) const;
	void drawRetailUiOverlays(Canvas2D &) const;
	// Retail combat log lines + POPUP_* / taunt floating text (game/combat_text)
	void updateRetailCombatText(double time_diff);
	void drawCombatPopups(Canvas2D &) const;
	void appendCombatLog(string line);
	// Retail cursors (gui/cursors.cfg): refine the tactical cursor, draw the pointer itself
	hud::TacticalCursor refineRetailCursor(hud::TacticalCursor) const;
	void drawRetailPointer(Canvas2D &) const;
	mutable bool m_tactical_cursor_drawn = false;
	// TB end_turn panel (back/end_turn + btn/endtrn): TURN and CMBT buttons
	bool endTurnPanelVisible() const;
	FRect endTurnPanelRect() const;
	void drawEndTurnPanel(Canvas2D &) const;
	bool handleEndTurnPanelInput(const InputEvent &);
	// Aimed-shot targeting window (back/Target + gui/target/<species>)
	bool maybeOpenTargetWindow(game::Entity *target, const InputEvent &attack_event);
	bool handleTargetWindowInput(const InputEvent &);
	void drawTargetWindow(Canvas2D &) const;
	struct TargetWindowState {
		bool open = false;
		game::EntityRef target;
		InputEvent attack_event;
	} m_target_window;
	bool m_target_window_replay = false;
	// Tag! perk: "PICK TAG SKILL" (gui_text char_pickTag)
	bool m_tag_picker_open = false;
	bool handleTagPickerInput(const InputEvent &);
	void drawTagPicker(Canvas2D &) const;
	// Perk selection screen (gui/back/Perks.zar, gui_text char_pickPerk), controller_retail_screens.cpp
	struct PerkWindowState {
		bool open = false;
		string selected; // perk name
		int scroll = 0;
		double last_click = -1.0;
		// Mutate! trait swap (gui_text char_loseTrait / char_pickTrait), same Perks.zar window
		enum Mode { perk, lose_trait, pick_trait } mode = perk;
		string lose; // trait chosen in the lose_trait step
	} m_perk_window;
	void openMutateWindow();
	bool mutatePending() const;
	void openPerkWindow(const string &preselect = "");
	bool handlePerkWindowInput(const InputEvent &);
	void drawPerkWindow(Canvas2D &) const;
	vector<string> perkWindowEntries() const;
	// Pip-Boy MAP tab: retail pre-rendered briefing map with numbered intel markers.
	// False when the mission has no retail briefing map (or its image was not converted).
	bool drawPipboyBriefingMap(Canvas2D &, const FRect &crt, const string &title) const;
	bool handlePipboyBriefingMapClick(const FRect &crt, float2 pos);
	void updateWorldMapScroll(double time_diff);
	// MP game setup screen (back/game_setup.zar), controller_game_setup.cpp
	struct GameSetupRow {
		int client_id = -1;
		string name, team;
		bool ready = false;
		bool team_auto = true, host = false;
		int slot = 0; // player colour (mpPlayerColor)
	};
	struct GameSetupState {
		bool open = false;
		int selected = -1; // client id
		int scroll = 0;
		int text_mode = 0; // 1 chat field
		string buf;
		int dropdown = 0; // open drop-down: 1 Team, 2 Player
		// Mission ... chooser (retail WLoadMission on back/saveload)
		bool mission_open = false;
		string mission_folder; // "" = the missions/ root
		int mission_cursor = 0, mission_scroll = 0;
		// Host ... / Options ... (hud::HostSetupDialog, one page)
		shared_ptr<hud::HostSetupDialog> dialog;
	} m_game_setup;
	// MP end screen closed with CLOSE: game_setup follows (retail 0x638000)
	bool m_mp_end_closed = false;
	vector<GameSetupRow> gameSetupRows() const;
	bool gameSetupIsHost() const;
	void openGameSetup();
	void updateGameSetup(double time_diff);
	bool handleMissionChooserInput(const InputEvent &);
	void drawMissionChooser(Canvas2D &) const;
	vector<pair<string, int>> missionChooserEntries() const; // label, mp map index / -1 folder / -2 up
	void sendGameSetupCommand(const string &);
	bool handleGameSetupInput(const InputEvent &);
	void drawGameSetup(Canvas2D &) const;
	bool gameSetupTextFieldAt(float2 pos) const;
	string m_pmap_selected; // selected briefing-map marker (locale key)

	struct WarningBoxState {
		bool open = false;
		bool ok_only = false;
		string text;
		std::function<void()> on_yes;
	};
	WarningBoxState m_warning_box;
	std::array<vector<int>, 5> m_select_groups;
	int m_default_aim_zone = 1; // retail "default target location" (Head)
	bool m_formation_key_held = false; // F inverts the Formations option while held
	int m_pending_pipboy_tab = -1;
	struct CombatPopup {
		game::EntityRef target;
		string text;
		float age = 0.0f;
		bool is_bark = false;
		bool is_say = false; // MP Say: (in the speaker's player colour)
		IColor color = IColor(ColorId::white);
	};
	vector<CombatPopup> m_combat_popups;
};

}
