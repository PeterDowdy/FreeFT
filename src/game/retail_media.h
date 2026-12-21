// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.
//
// Retail Fallout Tactics media lookups: Bink movie paths used by "Play Bink Movie",
// per-mission environment music sets, speech nodes and voice-over files keyed by locale
// keys (catalogue §6.11-6.13).

#pragma once

#include "base.h"

namespace retail_media {

// ---- Movies -----------------------------------------------------------------------------

// Normalizes a retail movie reference ("movie\ss01.bik", "movie/nuked_brahmin.bik",
// "LOCALE\MISSIONS\TUTORIAL2\tut2a.bik") into a lowercase path relative to data/movies/
// ("ss01.bik", "missions/tutorial2/tut2a.bik"). Adds ".bik" if missing.
string normalizeMovieName(Str raw);

// "movie\end_movie.bik;movie\end_A.bik" -> {"end_movie.bik", "end_a.bik"}
vector<string> splitMoviePlaylist(Str raw);

// "ss01.bik" -> "movie_name_ss01" (locale key used by the Pip-Boy Archives list)
string movieTitleKey(Str normalized_name);

// Finds a movie file under <data_root>/movies (exact relative path, then by file name,
// case-insensitive, recursive). Returns empty string if not found.
string findMovieFile(Str data_root, Str raw);

// Retail Archive order: intro, ss00, secondary, ss01..ss05, nuked_brahmin
CSpan<const char *> archiveMovieOrder();

// ---- Music ------------------------------------------------------------------------------

struct MusicSet {
	string base;		   // e.g. "MX_ENV_DES"
	vector<string> extra; // e.g. "MX_ENV_DES_SS1", "MX_ENV_DES_SS2", "MX_ENV_DES_SP1"
};

// Lowercase stem of a map name: "maps/Mission02.xml" -> "mission02"
string mapStemLower(Str map_name);

// Environment music set declared in the retail .mis header (data/mission_media.xml)
Maybe<MusicSet> missionMusicSet(Str data_root, Str map_name);

// Track file names (relative to data/music/mission/) making up a set's play rotation:
// the base loop alternating between its variants (<base>1, <base>2), with one declared
// extra track (_SS1/_SS2/_SP1) after each base loop. The exact retail ordering is unknown.
vector<string> musicSetTracks(const MusicSet &);

// Battle-end stinger for a battle loop: "MX_BA_RAI" -> "MX_BA_RAI_END"
string battleEndStinger(Str battle_track_stem);

// Retail environment music (BOS.exe 0x4f4626..0x4f4a55). The base track <family>1|2 is the
// Miles stream (0x71be10, AIL_start_stream; "playing" = AIL_stream_status 0x71c120 == 4).
// While it plays, every uniform(10, 20) s one ambientOverlay_N is started through the sample
// player 0x71ccc0(channel -2, "music/mission/<name>.mp3", 0, 0): a separate sample channel at
// the sound-effects volume (arg 4 != 1 -> [+0x41]; speech uses 1), so overlays mix OVER the
// base track. Channel -2 holds one sample: a new overlay stops the previous one (0x71ced2).
// Index: rand() % count, rolled once more if equal to the last one (0x89e604). Once the stream
// stops: silence for uniform(240, 540) s (0x4f465f), then a new rand() % 2 + 1 base pick.
struct EnvMusicScheduler {
	enum class Action { none, start_base, play_overlay };

	double next_base = 0.0, overlay_due = 0.0;
	bool was_playing = false;
	int last_overlay = -1;

	// rand15: a rand() source (0..32767). Returns what to do now; overlay_index / base_variant
	// (1 or 2) are set for the corresponding action.
	Action update(double now, bool base_playing, int overlay_count, int (*rand15)(),
				  int &overlay_index, int &base_variant);
	// Call when the base track was started
	void onBaseStarted(double now, int (*rand15)());
};

// Retail bug E3: the environment base pick is <family> + (rand % 2 + 1), and for a family with
// only a "1" file (an _SP1 base: MX_ENV_*_SP1 has no _SP2) half the picks played nothing.
// Fixed: a picked variant whose file is missing falls back to the other one; 0 if neither
// exists.
inline int envMusicVariant(int picked, bool has_1, bool has_2) {
	bool has_picked = picked == 2 ? has_2 : has_1;
	if(has_picked)
		return picked;
	bool has_other = picked == 2 ? has_1 : has_2;
	return has_other ? 3 - picked : 0;
}

// Retail race index (tables/races.txt order, 0..45) of a FreeFT actor proto id ("raider_male",
// "robot_behemoth", "male:metal_armour", ...); -1 if unknown
int retailRaceIndex(Str actor_proto);
// Battle track stem (MX_BA_*) chosen like BOS.exe 0x476dc0 / 0x4f4ab0: every foe adds its
// race's weight (table at 0x8a82a0) to one of the 9 tracks; the heaviest track wins, GEN on
// ties and without foes; mission26 always plays FIN. Retail bug U8 (the retail loop started at
// track 1, so track 0, RAI, never played) is fixed: all 9 tracks compete.
string retailBattleTrack(Str map_name, CSpan<string> foe_protos);

// ---- Speech nodes & voice-over -----------------------------------------------------------

struct SpeechNode {
	string name;
	bool talk = false; // retail "talking head" conversation node (_W keys)
	vector<pair<string, string>> lines; // (locale/VO key, speech event)
};

const SpeechNode *findSpeechNode(Str data_root, Str map_name, Str node_name);

// Finds <key>.mp3 (or <key>clean.mp3 when the language filter is on) anywhere under
// <data_root>/music/locale/. Case-insensitive. Returns empty string if not found.
string findVoiceFile(Str data_root, Str key, bool language_filter);

// For tests: drop all cached indices
void resetCaches();

}
