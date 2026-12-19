// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

// Save-game header (retail <saveh>, BOS.exe WSaveLoad / WSaveGameItem): the save's description,
// the squad leader's name, the location, the campaign date, the squad faces and two pictures of
// the game view (the 280x165 map preview and the 128x76 list thumbnail). FreeFT writes it as a
// <save_header> block at the top of the campaign save so the save / load screen can list saves
// without parsing them.

#include "game/base.h"
#include <filesystem>
#include <fwk/gfx/image.h>

namespace game {

// Save format version: 1 = FreeFT saves without a header, 2 = <save_header> with pictures,
// 3 = retail Hand1 / Hand2 slots and per-instance item state (older saves load: weapon and
// ammo go into Hand1)
constexpr int current_save_version = 4; // 4: kept location maps (camp17)

// Retail <saveh> pictures: zar 280x165 (map preview) and 128x76 (list thumbnail); faces 25x33
inline const int2 save_preview_size(280, 165), save_thumbnail_size(128, 76), save_face_size(25, 33);
constexpr int max_save_faces = 6;

// Characters retail refuses in a save description (BOS.exe 0x89cf4c)
constexpr const char *invalid_save_chars = "\\/:*?<>|";

struct SaveHeader {
	int version = 1;
	string description; // empty: the file name is shown (retail does the same)
	string leader;
	string location;
	string date;
	vector<string> faces; // portrait icon names (gui/char/<name>)
	bool on_world_map = false; // saved on the world map: loading returns to it
	Image preview;		  // empty if the save has no picture
	Image thumbnail;
};

// The <save_version> line and the <save_header> block (one tag per line)
string formatSaveHeader(const SaveHeader &);
// Parses the header from the beginning of a save file. Saves without a header give version 1
// and no fields. Pictures are decoded only when load_images is set.
SaveHeader parseSaveHeader(Str text, bool load_images);
Maybe<SaveHeader> loadSaveHeader(const std::filesystem::path &, bool load_images);

// Pictures are stored as gzip-compressed RGB, base64 encoded
string encodeSaveImage(const Image &);
Maybe<Image> decodeSaveImage(Str encoded, int2 size);

// Crops the top of a game-view frame to the preview's aspect ratio and scales it down to size
// (retail captures the view above the HUD bar: 800x471 at 800x600 is 280:165)
Image makeSavePicture(const Image &frame, IRect view, int2 size);

// "Jan 1 2197.  06:29": BOS.exe 0x8ae724 "%s %d %d.  %02d:%02d" with month_abbrev_%d.
// Campaign day 1 is Jan 1 2197 (the r3_ld / v_r2_load saves of mission 1 start).
string retailSaveDate(int campaign_day, int hours, int minutes);
// "427K": file size in KB (BOS.exe "%dK"; 437573 bytes is shown as 427K)
string retailSaveSize(i64 bytes);

// Location line of a save: the core location's name (generic_mission.txt mission_name_*),
// saveLoad_nonCoreLocation ("Wastelands") on the world map and outside the core locations
string saveLocationName(Str map_name, bool on_world_map);

// Pictures of the game view and the world-map flag for the next save (set by the controller
// before it saves; consumed by SinglePlayerMode::saveCampaignSlot)
void setNextSaveContext(Image preview, Image thumbnail, bool on_world_map);
struct SaveContext {
	Image preview, thumbnail;
	bool on_world_map = false;
};
SaveContext takeNextSaveContext();

// Set when a save was loaded: the next map entry is a restore, not a mission start (retail
// does not replay the briefing when a save is loaded)
enum class SaveRestore { none, map, world_map };
void setSaveJustLoaded(SaveRestore);
SaveRestore takeSaveJustLoaded();

// Description checks of the SAVE button (save_noFileName / save_invalidFileName)
bool hasInvalidSaveChars(Str description);

// The save files listed by the save / load screen
struct SaveFileEntry {
	string slot; // name passed to save / loadCampaignSlot ("quicksave" for the quick save)
	std::filesystem::path path;
	i64 size = 0;
	std::filesystem::file_time_type mtime;
};
// Quick save + data/saves/*.xml, newest first (r3_ld / r3_ld4 / r3_ld5 order)
vector<SaveFileEntry> listSaveFiles();
std::filesystem::path saveFilePath(const string &slot);

}
