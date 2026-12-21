// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#include "game/retail_media.h"

#include <cctype>
#include <filesystem>
#include <fwk/io/xml.h>
#include <map>
#include <mutex>

namespace retail_media {

namespace fs = std::filesystem;

namespace {

	string lowerAscii(Str s) {
		string out(s);
		for(char &c : out)
			c = (char)std::tolower((unsigned char)c);
		return out;
	}

	bool stripPrefix(string &s, const char *prefix) {
		size_t len = strlen(prefix);
		if(s.size() >= len && s.compare(0, len, prefix) == 0) {
			s.erase(0, len);
			return true;
		}
		return false;
	}

	string trimSpaces(Str s) {
		size_t a = 0, b = s.size();
		while(a < b && std::isspace((unsigned char)s[a]))
			a++;
		while(b > a && std::isspace((unsigned char)s[b - 1]))
			b--;
		return string(s.substr(a, b - a));
	}

	bool isFile(const fs::path &p) {
		std::error_code ec;
		return fs::exists(p, ec) && fs::is_regular_file(p, ec);
	}

	struct MissionMedia {
		Maybe<MusicSet> music;
		std::map<string, SpeechNode> speech; // key: lowercase node name
	};

	struct Caches {
		std::mutex mutex;
		string media_root;
		bool media_loaded = false;
		std::map<string, MissionMedia> missions; // key: lowercase map stem

		string voice_root;
		bool voice_loaded = false;
		std::map<string, string> voice_files; // key: lowercase stem -> path

		string movie_root;
		bool movie_loaded = false;
		std::map<string, string> movie_rel;  // lowercase relative path -> path
		std::map<string, string> movie_name; // lowercase file name -> path
	};

	Caches &caches() {
		static Caches s_caches;
		return s_caches;
	}

	vector<string> splitWords(Str s) {
		vector<string> out;
		string cur;
		for(char c : s) {
			if(std::isspace((unsigned char)c)) {
				if(!cur.empty())
					out.emplace_back(std::move(cur));
				cur.clear();
			} else {
				cur.push_back(c);
			}
		}
		if(!cur.empty())
			out.emplace_back(std::move(cur));
		return out;
	}

	void loadMedia(Caches &c, Str data_root) {
		if(c.media_loaded && c.media_root == data_root)
			return;
		c.media_loaded = true;
		c.media_root = string(data_root);
		c.missions.clear();

		vector<fs::path> candidates = {fs::path(string(data_root)) / "mission_media.xml",
									   fs::path("data/mission_media.xml")};
		for(const auto &path : candidates) {
			if(!isFile(path))
				continue;
			auto doc = XmlDocument::load(path.string());
			if(!doc)
				continue;
			CXmlNode root = doc->child("mission_media");
			for(auto mnode = root ? root.child("mission") : CXmlNode(); mnode;
				mnode = mnode.sibling("mission")) {
				string name = lowerAscii(mnode.tryAttrib("name", ""));
				if(name.empty())
					continue;
				MissionMedia &mm = c.missions[name];
				if(auto music = mnode.child("music")) {
					MusicSet set;
					set.base = music.tryAttrib("base", "");
					set.extra = splitWords(music.tryAttrib("extra", ""));
					if(!set.base.empty())
						mm.music = std::move(set);
				}
				for(auto snode = mnode.child("speech"); snode; snode = snode.sibling("speech")) {
					SpeechNode node;
					node.name = snode.tryAttrib("name", "");
					node.talk = snode.tryAttrib<int>("talk", 0) != 0;
					for(auto lnode = snode.child("line"); lnode; lnode = lnode.sibling("line")) {
						string key = lnode.tryAttrib("key", "");
						if(!key.empty())
							node.lines.emplace_back(std::move(key), lnode.tryAttrib("event", ""));
					}
					if(!node.name.empty())
						mm.speech[lowerAscii(node.name)] = std::move(node);
				}
			}
			break;
		}
	}

	void loadVoiceIndex(Caches &c, Str data_root) {
		if(c.voice_loaded && c.voice_root == data_root)
			return;
		c.voice_loaded = true;
		c.voice_root = string(data_root);
		c.voice_files.clear();
		std::error_code ec;
		for(const auto &root :
			{fs::path(string(data_root)) / "music" / "locale", fs::path("data/music/locale")}) {
			if(!fs::is_directory(root, ec))
				continue;
			for(fs::recursive_directory_iterator it(root, ec), end; it != end && !ec;
				it.increment(ec)) {
				if(!it->is_regular_file(ec))
					continue;
				string fname = lowerAscii(it->path().filename().string());
				if(!fname.ends_with(".mp3"))
					continue;
				string stem = fname.substr(0, fname.size() - 4);
				c.voice_files.emplace(stem, it->path().generic_string());
			}
			if(!c.voice_files.empty())
				break;
		}
	}

	void loadMovieIndex(Caches &c, Str data_root) {
		if(c.movie_loaded && c.movie_root == data_root)
			return;
		c.movie_loaded = true;
		c.movie_root = string(data_root);
		c.movie_rel.clear();
		c.movie_name.clear();
		std::error_code ec;
		for(const auto &root :
			{fs::path(string(data_root)) / "movies", fs::path("data/movies")}) {
			if(!fs::is_directory(root, ec))
				continue;
			for(fs::recursive_directory_iterator it(root, ec), end; it != end && !ec;
				it.increment(ec)) {
				if(!it->is_regular_file(ec))
					continue;
				string rel = lowerAscii(fs::relative(it->path(), root, ec).generic_string());
				string path = it->path().generic_string();
				c.movie_rel.emplace(rel, path);
				c.movie_name.emplace(lowerAscii(it->path().filename().string()), path);
			}
			if(!c.movie_rel.empty())
				break;
		}
	}
}

string normalizeMovieName(Str raw) {
	string s = lowerAscii(trimSpaces(raw));
	for(char &ch : s)
		if(ch == '\\')
			ch = '/';
	while(stripPrefix(s, "./") || stripPrefix(s, "/"))
		;
	stripPrefix(s, "data/");
	stripPrefix(s, "core/");
	if(!stripPrefix(s, "movies/") && !stripPrefix(s, "movie/"))
		stripPrefix(s, "locale/");
	if(s.empty())
		return s;
	if(!s.ends_with(".bik"))
		s += ".bik";
	return s;
}

vector<string> splitMoviePlaylist(Str raw) {
	vector<string> out;
	string cur;
	auto flush = [&]() {
		string n = normalizeMovieName(cur);
		if(!n.empty())
			out.emplace_back(std::move(n));
		cur.clear();
	};
	for(char c : raw) {
		if(c == ';' || c == ',')
			flush();
		else
			cur.push_back(c);
	}
	flush();
	return out;
}

string movieTitleKey(Str normalized_name) {
	string name = lowerAscii(normalized_name);
	size_t slash = name.rfind('/');
	if(slash != string::npos)
		name = name.substr(slash + 1);
	if(name.ends_with(".bik"))
		name.resize(name.size() - 4);
	return "movie_name_" + name;
}

string findMovieFile(Str data_root, Str raw) {
	string norm = normalizeMovieName(raw);
	if(norm.empty())
		return {};
	auto &c = caches();
	std::lock_guard<std::mutex> lock(c.mutex);
	loadMovieIndex(c, data_root);
	auto it = c.movie_rel.find(norm);
	if(it != c.movie_rel.end())
		return it->second;
	size_t slash = norm.rfind('/');
	string fname = slash == string::npos ? norm : norm.substr(slash + 1);
	auto it2 = c.movie_name.find(fname);
	if(it2 != c.movie_name.end())
		return it2->second;
	return {};
}

CSpan<const char *> archiveMovieOrder() {
	static const char *s_order[] = {"intro.bik", "ss00.bik", "secondary.bik", "ss01.bik",
									"ss02.bik",	 "ss03.bik", "ss04.bik",	  "ss05.bik",
									"nuked_brahmin.bik"};
	return s_order;
}

string mapStemLower(Str map_name) {
	string s = lowerAscii(map_name);
	for(char &ch : s)
		if(ch == '\\')
			ch = '/';
	size_t slash = s.rfind('/');
	if(slash != string::npos)
		s = s.substr(slash + 1);
	for(const char *suffix : {".sp.xml", ".xml", ".mis", ".mod"})
		if(s.ends_with(suffix)) {
			s.resize(s.size() - strlen(suffix));
			break;
		}
	return s;
}

Maybe<MusicSet> missionMusicSet(Str data_root, Str map_name) {
	auto &c = caches();
	std::lock_guard<std::mutex> lock(c.mutex);
	loadMedia(c, data_root);
	auto it = c.missions.find(mapStemLower(map_name));
	if(it == c.missions.end())
		return none;
	return it->second.music;
}

vector<string> musicSetTracks(const MusicSet &set) {
	vector<string> out;
	if(set.base.empty())
		return out;
	string base = set.base;
	// Retail stores the family name ("MX_ENV_DES"); files are numbered loop variants.
	// (mission11 ships a placeholder "MX_ENV_DES1" that names one variant directly.)
	if(std::isdigit((unsigned char)base.back()))
		base.pop_back();
	vector<string> extra;
	for(const auto &e : set.extra)
		if(!e.empty())
			extra.emplace_back(e + ".mp3");
	// Rotation: the base loop alternates between its two variants, with one of the
	// declared extra tracks after each base loop.
	int rounds = max(2, (int)extra.size());
	for(int i = 0; i < rounds; i++) {
		out.emplace_back(base + (i % 2 == 0 ? "1.mp3" : "2.mp3"));
		if(i < (int)extra.size())
			out.emplace_back(extra[i]);
	}
	return out;
}

static double envUniform(int (*rand15)(), double lo, double hi) {
	return lo + (hi - lo) * double(rand15() & 0x7fff) / 32768.0;
}

void EnvMusicScheduler::onBaseStarted(double now, int (*rand15)()) {
	overlay_due = now + envUniform(rand15, 10.0, 20.0);
	was_playing = true;
}

EnvMusicScheduler::Action EnvMusicScheduler::update(double now, bool base_playing,
													 int overlay_count, int (*rand15)(),
													 int &overlay_index, int &base_variant) {
	if(base_playing) {
		// 0x4f486b: the overlay is due and the mission declares overlays
		was_playing = true;
		if(overlay_due < now && overlay_count > 0) {
			int idx = (rand15() & 0x7fff) % overlay_count;
			if(idx == last_overlay)
				idx = (rand15() & 0x7fff) % overlay_count;
			last_overlay = idx;
			overlay_index = idx;
			overlay_due = now + envUniform(rand15, 10.0, 20.0);
			return Action::play_overlay;
		}
		return Action::none;
	}
	if(was_playing) {
		// 0x4f465f: the stream just stopped
		next_base = now + envUniform(rand15, 240.0, 540.0);
		was_playing = false;
		return Action::none;
	}
	if(next_base < now) {
		base_variant = (rand15() & 0x7fff) % 2 + 1;
		return Action::start_base;
	}
	return Action::none;
}

string battleEndStinger(Str battle_track_stem) {
	string s(battle_track_stem);
	size_t slash = s.rfind('/');
	if(slash != string::npos)
		s = s.substr(slash + 1);
	if(lowerAscii(s).ends_with(".mp3"))
		s.resize(s.size() - 4);
	if(!lowerAscii(s).starts_with("mx_ba_") || lowerAscii(s).ends_with("_end"))
		return {};
	return s + "_END";
}

const SpeechNode *findSpeechNode(Str data_root, Str map_name, Str node_name) {
	auto &c = caches();
	std::lock_guard<std::mutex> lock(c.mutex);
	loadMedia(c, data_root);
	string node = lowerAscii(node_name);
	auto it = c.missions.find(mapStemLower(map_name));
	if(it != c.missions.end()) {
		auto nit = it->second.speech.find(node);
		if(nit != it->second.speech.end())
			return &nit->second;
	}
	return nullptr;
}

string findVoiceFile(Str data_root, Str key, bool language_filter) {
	string stem = lowerAscii(trimSpaces(key));
	if(stem.empty())
		return {};
	if(stem.ends_with(".mp3"))
		stem.resize(stem.size() - 4);
	auto &c = caches();
	std::lock_guard<std::mutex> lock(c.mutex);
	loadVoiceIndex(c, data_root);
	if(language_filter) {
		auto it = c.voice_files.find(stem + "clean");
		if(it != c.voice_files.end())
			return it->second;
	}
	auto it = c.voice_files.find(stem);
	if(it != c.voice_files.end())
		return it->second;
	return {};
}

void resetCaches() {
	auto &c = caches();
	std::lock_guard<std::mutex> lock(c.mutex);
	c.media_loaded = c.voice_loaded = c.movie_loaded = false;
	c.missions.clear();
	c.voice_files.clear();
	c.movie_rel.clear();
	c.movie_name.clear();
}


// BOS.exe battle music table (0x8a8258): track index -> MX_BA_* stem
static const char *const s_battle_tracks[9] = {"MX_BA_RAI", "MX_BA_REA", "MX_BA_MUT",
												"MX_BA_GHO", "MX_BA_ROB", "MX_BA_CRI",
												"MX_BA_TRI", "MX_BA_GEN", "MX_BA_FIN"};
// BOS.exe 0x8a82a0: per retail race (tables/races.txt order) the track and weight a foe adds
static const struct {
	int track;
	float weight;
} s_race_battle_weights[46] = {
	{7, 1.0f}, {3, 1.0f}, {6, 1.0f}, {6, 1.1f}, {0, 1.1f}, {0, 1.5f}, {0, 1.8f}, {1, 1.3f},
	{1, 1.4f}, {2, 1.8f}, {7, 0.8f}, {7, 0.8f}, {6, 0.9f}, {6, 0.7f}, {6, 0.7f}, {7, 1.0f},
	{5, 1.4f}, {5, 0.5f}, {5, 0.2f}, {5, 0.6f}, {4, 1.4f}, {4, 1.0f}, {4, 1.3f}, {4, 1.0f},
	{4, 2.0f}, {4, 5.0f}, {4, 1.2f}, {4, 2.1f}, {5, 0.7f}, {5, 0.5f}, {5, 0.8f}, {5, 0.8f},
	{5, 0.7f}, {5, 0.8f}, {4, 1.4f}, {7, 0.0f}, {7, 0.0f}, {7, 0.0f}, {7, 0.0f}, {7, 0.0f},
	{7, 4.1f}, {5, 0.8f}, {7, 0.0f}, {7, 0.0f}, {7, 1.2f}, {7, 1.0f},
};

int retailRaceIndex(Str actor_proto) {
	string proto = toLower(actor_proto);
	bool armoured = false;
	if(auto colon = proto.find(':'); colon != string::npos) {
		armoured = true;
		proto.resize(colon);
	}
	// FreeFT actor protos (retail sprite mapping, catalogue §5a) -> tables/races.txt index.
	// Unarmoured humans are taken as tribals, armoured ones as BOS.
	static const struct {
		const char *proto;
		int race;
	} s_races[] = {
		{"ghoul", 1},			   {"tribal_large", 3},		{"beastlord", 2},
		{"raider_male", 4},		   {"raider_female", 4},	{"raider_large", 5},
		{"raider_huge", 6},		   {"reaver_male", 7},		{"reaver_female", 7},
		{"mutant", 9},			   {"super_mutant", 9},		{"bos_scribe", 10},
		{"bos_elder", 11},		   {"citizen_alpha", 12},	{"citizen_thin_male", 13},
		{"citizen_thin_female", 13}, {"citizen_male", 14},	{"citizen_female", 14},
		{"vault_male", 15},		   {"vault_female", 15},	{"deathclaw", 16},
		{"deathclaw_baby", 17},	   {"roach_small", 18},		{"roach_big", 19},
		{"roach_king", 19},		   {"robot", 20},			{"robot_pacification", 21},
		{"robot_lifter", 22},	   {"robot_hover", 23},		{"robot_tank", 24},
		{"robot_behemoth", 25},	   {"robot_security", 26},	{"robot_scurry", 27},
		{"dog", 28},			   {"wasp", 29},			{"rad_scorpion", 30},
		{"rat", 31},			   {"brahmin", 32},			{"brahmin_tippable", 32},
		{"komodo", 33},			   {"pipboy", 40},			{"wolf", 41},
		{"dummy", 42},			   {"sarge", 0},			{"treadmill_man", 44},
		// unique mission / encounter actors: retail Race Type UniqueOther (45), the
		// mission10 test subjects GunTurret01 (34)
		{"wounded_merchant", 45},  {"mutant_test_subject", 34}, {"crushed_robot", 45},
		{"terminal", 45},		   {"cryomed_terminal_sw", 45}, {"cryomed_terminal_se", 45},
		{"brain_jar", 45},		   {"calculator_console", 45}, {"morte", 45},
		{"brahminator", 45},	   {"brahmin_terminator", 45}, {"phil", 45},
		{"brahmin_ghost", 45},
	};
	for(const auto &row : s_races)
		if(proto == row.proto)
			return row.race;
	if(proto == "male" || proto == "female")
		return armoured ? 0 : 2;
	return -1;
}

string retailBattleTrack(Str map_name, CSpan<string> foe_protos) {
	if(mapStemLower(map_name) == "mission26")
		return s_battle_tracks[8];
	float weights[9] = {};
	for(const auto &proto : foe_protos) {
		int race = retailRaceIndex(proto);
		if(race >= 0 && race < (int)arraySize(s_race_battle_weights))
			weights[s_race_battle_weights[race].track] += s_race_battle_weights[race].weight;
	}
	// Retail bug U8: 0x4f4ab0 took the best of tracks 1..8 (starting at 7), so track 0
	// (MX_BA_RAI, the raiders' family) never played; fixed: tracks 0..8 compete, GEN still
	// wins ties and fights without foes
	int best = 7;
	for(int i = 0; i < 9; i++)
		if(weights[i] > weights[best])
			best = i;
	return s_battle_tracks[best];
}
}
