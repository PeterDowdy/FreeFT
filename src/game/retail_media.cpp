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

}
