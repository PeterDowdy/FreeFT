// This file is part of FreeFT. See license.txt for details.
//
// Controller: retail movies, music and voice-over (catalogue §6.11-6.13).

#include "io/controller.h"

#include "audio/device.h"
#include "game/actor.h"
#include "game/retail_media.h"
#include "game/single_player_mode.h"
#include "game/trigger_vm.h"
#include "res_manager.h"
#include "sys/locale.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>

namespace io {

namespace fs = std::filesystem;
using game::SinglePlayerMode;

namespace {

	string lowerCopy(const string &s) {
		string out = s;
		for(char &c : out)
			c = (char)std::tolower((unsigned char)c);
		return out;
	}

	string dataRoot() { return string(ResManager::instance().dataPath()); }

	string resolveMusicFile(const string &rel_path) {
		if(rel_path.empty())
			return {};
		std::error_code ec;
		for(const fs::path &p : {fs::path(dataRoot()) / "music" / rel_path,
								 fs::path("data/music") / rel_path}) {
			if(fs::exists(p, ec) && fs::is_regular_file(p, ec))
				return p.generic_string();
		}
		return {};
	}

	// Music keys: "<kind>:<arg>"
	//   loop:<track>[|<track>...]  rotate through the listed tracks
	//   once:<track>               play once and then stay silent
	bool musicKeyIsBattle(const string &key) { return key.starts_with("loop:battle/"); }

	vector<string> musicKeyTracks(const string &key, bool &one_shot) {
		one_shot = key.starts_with("once:");
		vector<string> out;
		size_t colon = key.find(':');
		if(colon == string::npos)
			return out;
		string rest = key.substr(colon + 1);
		size_t pos = 0;
		while(pos <= rest.size()) {
			size_t bar = rest.find('|', pos);
			if(bar == string::npos)
				bar = rest.size();
			if(bar > pos)
				out.emplace_back(rest.substr(pos, bar - pos));
			pos = bar + 1;
		}
		return out;
	}

	string fallbackEnvFamily(const string &low_map) {
		// Maps without a retail music declaration (random encounters, specials)
		auto hasAny = [&](std::initializer_list<const char *> needles) {
			for(const char *n : needles)
				if(low_map.find(n) != string::npos)
					return true;
			return false;
		};
		if(hasAny({"calc", "vault"}))
			return "MX_ENV_CAL";
		if(hasAny({"mnt", "cheyenne", "canyon"}))
			return "MX_ENV_MNT";
		if(hasAny({"fac", "coldwater", "newton", "peoria"}))
			return "MX_ENV_FAC";
		if(hasAny({"urb", "quincy", "stlouis", "kansas", "jefferson", "macomb"}))
			return "MX_ENV_URB";
		return "MX_ENV_DES";
	}
}

// ---- Movies ----------------------------------------------------------------------------------

bool Controller::playMovie(const string &movie_name, bool scripted) {
	if(movie_name.empty())
		return false;

	vector<string> playlist = retail_media::splitMoviePlaylist(movie_name);
	auto *sp = singlePlayerMode();
	vector<string> to_play;
	for(const auto &name : playlist) {
		// 1.27: scripted movies play only once per campaign (no replay on bunker revisits)
		if(scripted && sp && SinglePlayerMode::campaignState().seen_movies.count(name))
			continue;
		if(retail_media::findMovieFile(dataRoot(), name).empty())
			continue;
		to_play.emplace_back(name);
	}
	if(to_play.empty())
		return false;

	if(sp)
		for(const auto &name : to_play)
			SinglePlayerMode::campaignState().seen_movies.insert(name);

	m_movie_queue.insert(m_movie_queue.end(), to_play.begin(), to_play.end());
	if(!m_video_player.isPlaying())
		advanceMovieQueue();
	return true;
}

void Controller::advanceMovieQueue() {
	while(!m_movie_queue.empty()) {
		string name = m_movie_queue.front();
		m_movie_queue.erase(m_movie_queue.begin());
		string path = retail_media::findMovieFile(dataRoot(), name);
		if(path.empty())
			continue;
		stopVoiceover();
		m_vo_queue.clear();
		if(m_video_player.open(path))
			return;
	}
}

vector<string> Controller::archiveMovies() const {
	vector<string> out;
	const auto &seen = SinglePlayerMode::campaignState().seen_movies;
	for(const char *name : retail_media::archiveMovieOrder()) {
		// The intro and the intro slide show always play before the campaign starts
		bool always = string(name) == "intro.bik" || string(name) == "ss00.bik";
		if((always || seen.count(name)) && !retail_media::findMovieFile(dataRoot(), name).empty())
			out.emplace_back(name);
	}
	return out;
}

string Controller::movieArchiveTitle(const string &name) const {
	string key = retail_media::movieTitleKey(name);
	string title = lookupLocale(key, "");
	if(title.empty())
		title = name.substr(0, name.rfind('.'));
	return title;
}

// ---- Voice-over ------------------------------------------------------------------------------

bool Controller::playKeyVoiceover(const string &key, bool enqueue) {
	if(key.empty() || !audio::isInitialized())
		return false;
	string path = retail_media::findVoiceFile(dataRoot(), key, m_config.language_filter);
	if(path.empty())
		return false;
	if(enqueue && m_voiceover && m_voiceover->isPlaying()) {
		m_vo_queue.emplace_back(std::move(path));
		return true;
	}
	stopVoiceover();
	m_vo_queue.clear();
	m_voiceover = audio::playVoice(path, 1.0f);
	return (bool)m_voiceover;
}

string Controller::resolveSpeechNodeKey(const string &speech_id) const {
	if(speech_id.empty() || !m_world)
		return speech_id;
	const auto *node = retail_media::findSpeechNode(dataRoot(), m_world->mapName(), speech_id);
	if(!node || node->lines.empty())
		return speech_id;
	// Talking-head nodes have one conversation line; ambient nodes pick a random line
	if(node->talk || node->lines.size() == 1)
		return node->lines.front().first;
	return node->lines[std::rand() % node->lines.size()].first;
}

void Controller::updateMediaQueues() {
	if(!m_video_player.isPlaying() && !m_movie_queue.empty())
		advanceMovieQueue();

	if(!m_vo_queue.empty() && (!m_voiceover || !m_voiceover->isPlaying()) &&
	   audio::isInitialized()) {
		string next = m_vo_queue.front();
		m_vo_queue.erase(m_vo_queue.begin());
		m_voiceover = audio::playVoice(next, 1.0f);
	}

	// Debrief and failure-notice voice-over (MISSION_xx_DEBRIEF_*, Mxx_FAILUREx)
	auto *sp = singlePlayerMode();
	bool debrief = sp && sp->isDebriefPending();
	bool failed = sp && sp->isMissionFailed();
	if(debrief && !m_vo_debrief_seen) {
		bool first = true;
		for(const auto &line : sp->debriefLines())
			if(playKeyVoiceover(line, !first))
				first = false;
	}
	if(failed && !m_vo_failed_seen)
		playKeyVoiceover(sp->missionFailReason(), false);
	m_vo_debrief_seen = debrief;
	m_vo_failed_seen = failed;
}

// ---- Music -----------------------------------------------------------------------------------

// Retail battle music (WGameMain vfunc +0x60 = BOS.exe 0x476dc0, picked by 0x4f4ab0): the
// weights are cleared (0x4f4a70), then every unit whose current target (+0x181) is alive and on
// the player's team adds its race's track weight (0x8a82a0). Units attacking no squad member
// do not count. Empty = nobody is attacking the squad yet.
string Controller::battleTrackForFoes() const {
	vector<game::EntityRef> squad;
	for(int n = 0; n < m_world->entityCount(); n++)
		if(const game::Actor *a = m_world->refEntity<game::Actor>(n); a && !a->isDead() && a->factionId() == 0)
			squad.push_back(a->ref());
	vector<string> foes;
	for(int n = 0; n < m_world->entityCount(); n++) {
		const game::Actor *actor = m_world->refEntity<game::Actor>(n);
		if(!actor || actor->isDead() || actor->factionId() == 0)
			continue;
		for(auto ref : squad)
			if(actor->isAttacking(ref)) {
				foes.push_back(actor->proto().id);
				break;
			}
	}
	if(foes.empty() && retail_media::mapStemLower(m_world->mapName()) != "mission26")
		return {};
	return retail_media::retailBattleTrack(m_world->mapName(), foes);
}

string Controller::selectDesiredMusicTrack() const {
	if(m_hub_modal == HubModal::world_map)
		return "loop:gui/MX_MENU_WORLDMAP1.mp3|gui/MX_MENU_WORLDMAP2.mp3";

	const auto *sp = singlePlayerMode();
	// End screen (WEndScreen): victory / death
	if(sp && sp->isMissionFailed())
		return "once:battle/MX_END_DTH.mp3";
	if(sp && sp->isDebriefPending())
		return "once:battle/MX_END_VCT.mp3";

	string low = lowerCopy(string(m_world->mapName()));
	// Battle music starts (0x4f430d picks the track once) when a unit attacks the squad; until
	// then the mission music keeps playing
	if(sp && sp->isInCombat()) {
		if(m_battle_track.empty())
			m_battle_track = battleTrackForFoes();
		if(!m_battle_track.empty())
			return "loop:battle/" + m_battle_track + ".mp3";
	} else {
		m_battle_track.clear();
	}

	retail_media::MusicSet set;
	if(auto declared = retail_media::missionMusicSet(dataRoot(), m_world->mapName()))
		set = *declared;
	else
		set.base = isBunkerMap() ? "MX_ENV_BOS" : fallbackEnvFamily(low);

	string key = "loop:";
	for(const auto &track : retail_media::musicSetTracks(set)) {
		if(key.size() > 5)
			key += '|';
		key += "mission/" + track;
	}
	return key;
}

void Controller::updateBackgroundMusic(double /*time_diff*/) {
	if(!audio::isInitialized())
		return;
	if(m_video_player.isPlaying()) {
		if(m_bgm)
			stopBackgroundMusic(0.4f);
		return;
	}

	string desired = selectDesiredMusicTrack();
	bool bgm_playing = m_bgm && m_bgm->isPlaying();

	// Battle-end stinger: let MX_BA_*_END finish before the environment music resumes
	if(!m_bgm_stinger.empty()) {
		if(bgm_playing && !musicKeyIsBattle(desired))
			return;
		m_bgm_stinger.clear();
		if(bgm_playing) {
			m_bgm->stop(0.8f);
			m_bgm.reset();
			bgm_playing = false;
		}
	}

	auto startTrack = [&](const string &rel) {
		string path = resolveMusicFile(rel);
		if(!path.empty())
			m_bgm = audio::playMusic(path, 0.55f);
		return !path.empty();
	};

	bool one_shot = false;
	vector<string> tracks = musicKeyTracks(desired, one_shot);

	if(desired != m_bgm_track) {
		bool was_battle = musicKeyIsBattle(m_bgm_track);
		bool to_end_screen = desired.starts_with("once:");
		if(m_bgm) {
			m_bgm->stop(0.8f);
			m_bgm.reset();
		}
		if(was_battle && !musicKeyIsBattle(desired) && !to_end_screen) {
			bool dummy = false;
			auto battle = musicKeyTracks(m_bgm_track, dummy);
			if(!battle.empty()) {
				string stinger = retail_media::battleEndStinger(battle.front());
				if(!stinger.empty() && startTrack("battle/" + stinger + ".mp3")) {
					m_bgm_stinger = stinger;
					m_bgm_track = desired;
					m_bgm_rotation = 0;
					m_bgm_done = false;
					m_bgm_pending_start = true;
					return;
				}
			}
		}
		m_bgm_track = desired;
		m_bgm_rotation = 0;
		m_bgm_done = false;
		m_bgm_pending_start = false;
		if(!tracks.empty() && startTrack(tracks[0]) && one_shot)
			m_bgm_done = true;
	} else if(!bgm_playing && !m_bgm_done && !tracks.empty()) {
		if(m_bgm_pending_start)
			m_bgm_pending_start = false;
		else
			m_bgm_rotation++;
		startTrack(tracks[m_bgm_rotation % tracks.size()]);
		if(one_shot)
			m_bgm_done = true;
	}
}

}
