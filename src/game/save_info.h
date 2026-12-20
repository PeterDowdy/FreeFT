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
#include <fwk/gfx/color.h>
#include <fwk/gfx/image.h>

namespace game {

// Save format version: 1 = FreeFT saves without a header, 2 = <save_header> with pictures,
// 3 = retail Hand1 / Hand2 slots and per-instance item state (older saves load: weapon and
// ammo go into Hand1)
constexpr int current_save_version = 7; // 4: kept location maps (camp17); 5: SentryAI (fin19b);
										// 6: spawned units, location list (fin19a);
										// 7: overwatch armed flag (mp29)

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
	// Retail <saveh> keeps, per squad member, the 25x33 face picture (the portrait scaled down
	// with the triangle filter, 0x4c0090) and the member's HP (6 floats after the face zars).
	// Saves without them (FreeFT v2 / v3 before blk3) fall back to the portrait names and alive.
	vector<Image> face_pictures;
	vector<float> face_hp;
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

// Retail picture filter (0x6f3ca0 with "triangle", support 1.0): separable tent resampling of
// the source rectangle to size; when shrinking, the tent is widened by the reduction (each
// target pixel averages the source pixels it covers, weighted by distance)
Image resampleSaveImage(const Image &src, IRect rect, int2 size);

// Map preview from a game-view frame: the rectangle (clamped to the frame) resampled to size;
// pixels outside content (if not empty) are black. Retail (0x4c0090) renders the game view at
// 800x472 off-screen and filters it to 280x165; the thumbnail is the 280x165 picture filtered
// to 128x76 (not a second capture). On the world map (0x4c0bc0 / 0x6bd1b0) it renders the map
// widget at 600x375, shifted by (30, 100), and stretches it to 280x165.
Image makeSavePicture(const Image &frame, IRect rect, int2 size, IRect content = {});
Image makeSaveThumbnail(const Image &preview);

// The rectangle of a game-view frame that retail's 800x472 off-screen render covers: 800x472
// world pixels (times the camera zoom) centred in the view above the HUD bar; at 800x600 it is
// exactly (0, 0) - (800, 472). Shrunk (same aspect) when the view is smaller.
IRect retailSaveShotRect(int2 viewport, int hud_height, float zoom);
inline const int2 retail_save_shot_size(800, 472), retail_world_map_shot_size(600, 375);

// A squad face for the save: the portrait in grey (Rec. 709 luminance, as the retail faces
// are stored) filtered to 25x33
Image makeSaveFace(const Image &portrait);
// Rec. 709 luminance grey (the sprite colour effect 0x708d20 with weights 0.212671 / 0.71516 /
// 0.072169): unselected thumbnails are drawn this way
Image saveGreyscale(const Image &src);
// Face tint of the list (WSaveGameItem draw 0x4bf640): colour multiply 0.25 + 0.75 * the
// item's text colour (green 60,248,0), or 0.25 + 0.75 * 0.2 grey when the member's stored HP
// is not above 0. Retail bug W5: world-map saves stored uninitialised HP (0xcfcfcfcf,
// negative), so retail drew their faces grey; fixed: world-map saves store the real HP.
FColor saveFaceTint(const SaveHeader &, int face_index);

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
// Quick save + data/saves/*.xml in retail order (WSaveLoad list fill 0x4bebb0): the _findfirst
// entries sorted by time_write (whole seconds) with the newest first (0x4c7800, key compared
// unsigned); saves written in the same second keep the directory order (case-insensitive name).
vector<SaveFileEntry> listSaveFiles();
void sortSaveFiles(vector<SaveFileEntry> &);
// File name retail would list the entry under (QuickSave for the quick save)
string saveFileListName(const SaveFileEntry &);
std::filesystem::path saveFilePath(const string &slot);

}
