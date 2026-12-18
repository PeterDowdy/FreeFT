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

// Retail race index (tables/races.txt order, 0..45) of a FreeFT actor proto id ("raider_male",
// "robot_behemoth", "male:metal_armour", ...); -1 if unknown
int retailRaceIndex(Str actor_proto);
// Battle track stem (MX_BA_*) chosen like BOS.exe 0x476dc0 / 0x4f4ab0: every foe adds its
// race's weight (table at 0x8a82a0) to one of the 9 tracks; the heaviest of tracks 1..8 wins,
// GEN on ties and without foes (track 0, RAI, is never picked by the retail loop);
// mission26 always plays FIN.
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
