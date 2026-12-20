// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/save_info.h"
#include "game/retail_formulas.h"

#include "game/retail_campaign.h"
#include "sys/locale.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <fwk/io/gzip_stream.h>

namespace game {

namespace fs = std::filesystem;

namespace {

	const char s_b64_chars[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

	string saveB64Encode(CSpan<char> data) {
		string out;
		out.reserve((data.size() + 2) / 3 * 4);
		int i = 0, n = data.size();
		for(; i + 2 < n; i += 3) {
			u32 v = (u32(u8(data[i])) << 16) | (u32(u8(data[i + 1])) << 8) | u32(u8(data[i + 2]));
			for(int s = 18; s >= 0; s -= 6)
				out.push_back(s_b64_chars[(v >> s) & 63]);
		}
		if(i < n) {
			u32 v = u32(u8(data[i])) << 16;
			if(i + 1 < n)
				v |= u32(u8(data[i + 1])) << 8;
			out.push_back(s_b64_chars[(v >> 18) & 63]);
			out.push_back(s_b64_chars[(v >> 12) & 63]);
			out.push_back(i + 1 < n ? s_b64_chars[(v >> 6) & 63] : '=');
			out.push_back('=');
		}
		return out;
	}

	vector<char> saveB64Decode(Str text) {
		auto value = [](char c) -> int {
			if(c >= 'A' && c <= 'Z')
				return c - 'A';
			if(c >= 'a' && c <= 'z')
				return c - 'a' + 26;
			if(c >= '0' && c <= '9')
				return c - '0' + 52;
			if(c == '+')
				return 62;
			if(c == '/')
				return 63;
			return -1;
		};
		vector<char> out;
		out.reserve(text.size() / 4 * 3);
		u32 acc = 0;
		int bits = 0;
		for(char c : text) {
			int v = value(c);
			if(v < 0)
				continue; // '=' padding, whitespace
			acc = (acc << 6) | u32(v);
			bits += 6;
			if(bits >= 8) {
				bits -= 8;
				out.push_back(char((acc >> bits) & 255));
			}
		}
		return out;
	}

	string saveXmlEscape(Str text) {
		string out;
		for(char c : text) {
			if(c == '&')
				out += "&amp;";
			else if(c == '<')
				out += "&lt;";
			else if(c == '>')
				out += "&gt;";
			else if(c != '\n' && c != '\r')
				out.push_back(c);
		}
		return out;
	}

	string saveXmlUnescape(Str text) {
		string out;
		for(int i = 0; i < text.size(); i++) {
			if(text[i] == '&') {
				Str rest = text.substr(i);
				if(rest.startsWith("&amp;")) {
					out.push_back('&');
					i += 4;
					continue;
				}
				if(rest.startsWith("&lt;")) {
					out.push_back('<');
					i += 3;
					continue;
				}
				if(rest.startsWith("&gt;")) {
					out.push_back('>');
					i += 3;
					continue;
				}
			}
			out.push_back(text[i]);
		}
		return out;
	}

	// Value of the first <tag>...</tag> at or after pos (pos is moved past it)
	Maybe<Str> saveTagValue(Str text, Str tag, int &pos) {
		string open = format("<%>", tag), close = format("</%>", tag);
		auto a = text.substr(pos).find(open);
		if(a == -1)
			return none;
		int begin = pos + a + open.size();
		auto b = text.substr(begin).find(close);
		if(b == -1)
			return none;
		pos = begin + b + close.size();
		return text.substr(begin, b);
	}

	Maybe<Str> saveTagValue(Str text, Str tag) {
		int pos = 0;
		return saveTagValue(text, tag, pos);
	}

}

string encodeSaveImage(const Image &image) {
	if(image.empty())
		return {};
	Image rgba(image, VColorFormat::rgba8_unorm);
	vector<char> rgb;
	rgb.reserve(rgba.width() * rgba.height() * 3);
	for(int y = 0; y < rgba.height(); y++)
		for(auto col : rgba.row<IColor>(y)) {
			rgb.push_back(char(col.r));
			rgb.push_back(char(col.g));
			rgb.push_back(char(col.b));
		}
	auto packed = gzipCompress(rgb, 9);
	if(!packed)
		return {};
	return saveB64Encode(*packed);
}

Maybe<Image> decodeSaveImage(Str encoded, int2 size) {
	if(encoded.empty() || size.x <= 0 || size.y <= 0)
		return none;
	auto packed = saveB64Decode(encoded);
	auto rgb = gzipDecompress(packed);
	if(!rgb || rgb->size() != size.x * size.y * 3)
		return none;
	PodVector<IColor> pixels(size.x * size.y);
	for(int i = 0; i < pixels.size(); i++)
		pixels[i] = IColor(u8((*rgb)[i * 3]), u8((*rgb)[i * 3 + 1]), u8((*rgb)[i * 3 + 2]), 255);
	return Image(std::move(pixels), size, VColorFormat::rgba8_unorm);
}

string formatSaveHeader(const SaveHeader &header) {
	string out;
	out += format("  <save_version>%</save_version>\n", current_save_version);
	out += "  <save_header>\n";
	out += format("    <save_description>%</save_description>\n",
				  saveXmlEscape(header.description));
	out += format("    <save_leader>%</save_leader>\n", saveXmlEscape(header.leader));
	out += format("    <save_location>%</save_location>\n", saveXmlEscape(header.location));
	out += format("    <save_date>%</save_date>\n", saveXmlEscape(header.date));
	for(auto &face : header.faces)
		out += format("    <save_face>%</save_face>\n", saveXmlEscape(face));
	for(float hp : header.face_hp)
		out += format("    <save_face_hp>%</save_face_hp>\n", hp);
	for(auto &pic : header.face_pictures)
		if(!pic.empty())
			out += format("    <save_face_picture>% % %</save_face_picture>\n", pic.width(),
						  pic.height(), encodeSaveImage(pic));
	if(header.on_world_map)
		out += "    <save_world_map>1</save_world_map>\n";
	if(!header.preview.empty())
		out += format("    <save_preview>% % %</save_preview>\n", header.preview.width(),
					  header.preview.height(), encodeSaveImage(header.preview));
	if(!header.thumbnail.empty())
		out += format("    <save_thumbnail>% % %</save_thumbnail>\n", header.thumbnail.width(),
					  header.thumbnail.height(), encodeSaveImage(header.thumbnail));
	out += "  </save_header>\n";
	return out;
}

static Maybe<Image> parseSavePicture(Str value) {
	// "<width> <height> <base64>"
	int w = 0, h = 0, consumed = 0;
	string head(value.substr(0, min(value.size(), 32)));
	if(sscanf(head.c_str(), "%d %d %n", &w, &h, &consumed) < 2 || consumed <= 0)
		return none;
	if(w <= 0 || h <= 0 || w > 2048 || h > 2048)
		return none;
	return decodeSaveImage(value.substr(consumed), int2(w, h));
}

SaveHeader parseSaveHeader(Str text, bool load_images) {
	SaveHeader out;
	if(auto ver = saveTagValue(text, "save_version"))
		out.version = max(1, atoi(string(*ver).c_str()));
	auto hdr_begin = text.find("<save_header>");
	auto hdr_end = text.find("</save_header>");
	if(hdr_begin == -1 || hdr_end == -1 || hdr_end < hdr_begin)
		return out;
	Str block = text.substr(hdr_begin, hdr_end - hdr_begin);
	if(auto v = saveTagValue(block, "save_description"))
		out.description = saveXmlUnescape(*v);
	if(auto v = saveTagValue(block, "save_leader"))
		out.leader = saveXmlUnescape(*v);
	if(auto v = saveTagValue(block, "save_location"))
		out.location = saveXmlUnescape(*v);
	if(auto v = saveTagValue(block, "save_date"))
		out.date = saveXmlUnescape(*v);
	if(auto v = saveTagValue(block, "save_world_map"))
		out.on_world_map = *v == "1";
	int pos = 0;
	while(auto face = saveTagValue(block, "save_face", pos))
		if(out.faces.size() < max_save_faces)
			out.faces.emplace_back(saveXmlUnescape(*face));
	pos = 0;
	while(auto hp = saveTagValue(block, "save_face_hp", pos))
		if(out.face_hp.size() < max_save_faces)
			out.face_hp.emplace_back(float(atof(string(*hp).c_str())));
	if(load_images) {
		pos = 0;
		while(auto pic = saveTagValue(block, "save_face_picture", pos))
			if(out.face_pictures.size() < max_save_faces) {
				auto img = parseSavePicture(*pic);
				out.face_pictures.emplace_back(img ? std::move(*img) : Image());
			}
	}
	if(load_images) {
		if(auto v = saveTagValue(block, "save_preview"))
			if(auto img = parseSavePicture(*v))
				out.preview = std::move(*img);
		if(auto v = saveTagValue(block, "save_thumbnail"))
			if(auto img = parseSavePicture(*v))
				out.thumbnail = std::move(*img);
	}
	return out;
}

Maybe<SaveHeader> loadSaveHeader(const fs::path &path, bool load_images) {
	std::ifstream file(path, std::ios::binary);
	if(!file)
		return none;
	// The header sits at the top of the file: read up to </save_header> (or the first lines)
	string text, line;
	int lines = 0;
	while(std::getline(file, line)) {
		text += line;
		text += '\n';
		if(line.find("</save_header>") != string::npos)
			break;
		if(++lines > 8 && text.find("<save_header>") == string::npos)
			break;
	}
	return parseSaveHeader(text, load_images);
}

namespace {

	// One axis of the triangle filter: for each target pixel the source indices and weights
	struct SaveFilterTap {
		int index;
		float weight;
	};
	vector<vector<SaveFilterTap>> saveFilterTaps(int src_len, int dst_len) {
		vector<vector<SaveFilterTap>> out(dst_len);
		double scale = double(dst_len) / double(src_len);
		double width = scale < 1.0 ? 1.0 / scale : 1.0; // support 1.0, widened when shrinking
		double fscale = scale < 1.0 ? scale : 1.0;
		for(int i = 0; i < dst_len; i++) {
			double center = (i + 0.5) / scale;
			int left = int(std::floor(center - width)), right = int(std::ceil(center + width));
			double sum = 0.0;
			auto &taps = out[i];
			for(int j = left; j <= right; j++) {
				double w = 1.0 - std::abs((j + 0.5 - center) * fscale);
				if(w <= 0.0)
					continue;
				taps.push_back({clamp(j, 0, src_len - 1), float(w)});
				sum += w;
			}
			if(taps.empty()) {
				taps.push_back({clamp(int(center), 0, src_len - 1), 1.0f});
				sum = 1.0;
			}
			for(auto &tap : taps)
				tap.weight = float(tap.weight / sum);
		}
		return out;
	}

}

Image resampleSaveImage(const Image &src, IRect rect, int2 size) {
	if(src.empty() || size.x <= 0 || size.y <= 0)
		return {};
	rect = rect.intersectionOrEmpty(IRect(src.size()));
	if(rect.empty())
		return {};
	Image rgba(src, VColorFormat::rgba8_unorm);
	auto xtaps = saveFilterTaps(rect.width(), size.x);
	auto ytaps = saveFilterTaps(rect.height(), size.y);
	// Horizontal pass into floats, then vertical
	vector<float3> tmp(rect.height() * size.x);
	for(int y = 0; y < rect.height(); y++) {
		auto row = rgba.row<IColor>(rect.y() + y);
		for(int x = 0; x < size.x; x++) {
			float3 acc;
			for(auto &tap : xtaps[x]) {
				auto c = row[rect.x() + tap.index];
				acc += float3(c.r, c.g, c.b) * tap.weight;
			}
			tmp[y * size.x + x] = acc;
		}
	}
	PodVector<IColor> pixels(size.x * size.y);
	for(int y = 0; y < size.y; y++)
		for(int x = 0; x < size.x; x++) {
			float3 acc;
			for(auto &tap : ytaps[y])
				acc += tmp[tap.index * size.x + x] * tap.weight;
			auto to8 = [](float v) { return u8(clamp(int(v + 0.5f), 0, 255)); };
			pixels[y * size.x + x] = IColor(to8(acc.x), to8(acc.y), to8(acc.z), 255);
		}
	return Image(std::move(pixels), size, VColorFormat::rgba8_unorm);
}

Image makeSavePicture(const Image &frame, IRect rect, int2 size, IRect content) {
	if(frame.empty())
		return {};
	rect = rect.intersectionOrEmpty(IRect(frame.size()));
	if(rect.empty())
		return {};
	if(content.empty())
		return resampleSaveImage(frame, rect, size);
	// Outside the map widget retail draws nothing (the off-screen surface starts black)
	Image masked(frame, VColorFormat::rgba8_unorm);
	for(int y = rect.y(); y < rect.ey(); y++) {
		auto row = masked.row<IColor>(y);
		for(int x = rect.x(); x < rect.ex(); x++)
			if(!content.containsCell(int2(x, y)))
				row[x] = IColor(0, 0, 0, 255);
	}
	return resampleSaveImage(masked, rect, size);
}

Image makeSaveThumbnail(const Image &preview) {
	return resampleSaveImage(preview, IRect(preview.size()), save_thumbnail_size);
}

IRect retailSaveShotRect(int2 viewport, int hud_height, float zoom) {
	int2 area(viewport.x, max(1, viewport.y - max(0, hud_height)));
	zoom = zoom > 0.0f ? zoom : 1.0f;
	float w = retail_save_shot_size.x * zoom, h = retail_save_shot_size.y * zoom;
	float fit = min(1.0f, min(area.x / w, area.y / h));
	int iw = max(1, int(w * fit + 0.5f)), ih = max(1, int(h * fit + 0.5f));
	iw = min(iw, area.x), ih = min(ih, area.y);
	int2 pos((area.x - iw) / 2, (area.y - ih) / 2);
	return IRect(pos, pos + int2(iw, ih));
}

Image saveGreyscale(const Image &src) {
	Image out(src, VColorFormat::rgba8_unorm);
	for(int y = 0; y < out.height(); y++)
		for(auto &col : out.row<IColor>(y)) {
			float l = col.r * 0.212671f + col.g * 0.71516f + col.b * 0.072169f;
			u8 v = u8(clamp(int(l + 0.5f), 0, 255));
			col = IColor(v, v, v, col.a);
		}
	return out;
}

Image makeSaveFace(const Image &portrait) {
	if(portrait.empty())
		return {};
	return saveGreyscale(resampleSaveImage(portrait, IRect(portrait.size()), save_face_size));
}

FColor saveFaceTint(const SaveHeader &header, int face_index) {
	// 0.25 * white + 0.75 * colour (0x7fd598 / 0x7fd784); colour = the item's text colour, or
	// 0.2 grey (0x3e4ccccd) when the stored HP is not above 0
	// Retail bug W5: world-map saves stored uninitialised HP (0xcfcfcfcf), so retail drew their
	// faces grey; fixed: FreeFT saves the real HP there too, and the tint follows it
	FColor col(Color(60, 248, 0));
	bool alive = true;
	if(face_index >= 0 && face_index < (int)header.face_hp.size())
		alive = header.face_hp[face_index] > 0.0f;
	if(!alive)
		col = FColor(0.2f, 0.2f, 0.2f, 1.0f);
	return FColor(0.25f + 0.75f * col.r, 0.25f + 0.75f * col.g, 0.25f + 0.75f * col.b, 1.0f);
}

string retailSaveDate(int campaign_day, int hours, int minutes) {
	// Retail calendar (0x6ad6a0 / 0x6ada90): 365-day years, no leap years
	static const char *s_months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
									   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	RetailDate date = retailDate(max(1, campaign_day) - 1);
	string key = format("month_abbrev_%", date.month);
	return stdFormat("%s %d %d.  %02d:%02d", locale::get(key.c_str(), s_months[date.month - 1]),
					 date.day, date.year, clamp(hours, 0, 23), clamp(minutes, 0, 59));
}

string retailSaveSize(i64 bytes) { return stdFormat("%dK", int(max(i64(0), bytes) / 1024)); }

string saveLocationName(Str map_name, bool on_world_map) {
	const char *wastelands = locale::get("saveLoad_nonCoreLocation", "Wastelands");
	if(on_world_map)
		return wastelands;
	auto *loc = retail::findLocationByMap(map_name);
	if(!loc || loc->kind != retail::LocationKind::core)
		return wastelands;
	// Location keys are kept in lower case; the locale has "mission_name_B01"
	string key = loc->name_key;
	if(key.starts_with("mission_name_"))
		for(size_t i = 13; i < key.size(); i++)
			key[i] = (char)std::toupper((unsigned char)key[i]);
	const char *name = locale::get(key.c_str(), "");
	if(!*name)
		name = locale::get(loc->name_key, loc->name);
	return name;
}

namespace {
	SaveContext s_next_save_context;
}

void setNextSaveContext(Image preview, Image thumbnail, bool on_world_map) {
	s_next_save_context.preview = std::move(preview);
	s_next_save_context.thumbnail = std::move(thumbnail);
	s_next_save_context.on_world_map = on_world_map;
}

SaveContext takeNextSaveContext() {
	auto out = std::move(s_next_save_context);
	s_next_save_context = {};
	return out;
}

namespace {
	SaveRestore s_save_just_loaded = SaveRestore::none;
}

void setSaveJustLoaded(SaveRestore value) { s_save_just_loaded = value; }
SaveRestore takeSaveJustLoaded() {
	auto out = s_save_just_loaded;
	s_save_just_loaded = SaveRestore::none;
	return out;
}

bool hasInvalidSaveChars(Str description) {
	for(char c : description)
		if(strchr(invalid_save_chars, c) || (unsigned char)c < 32)
			return true;
	return false;
}

fs::path saveFilePath(const string &slot) {
	string clean;
	for(char c : slot)
		if(!strchr(invalid_save_chars, c) && (unsigned char)c >= 32)
			clean.push_back(c);
	while(!clean.empty() && (clean.back() == ' ' || clean.back() == '.'))
		clean.pop_back();
	while(!clean.empty() && clean.front() == ' ')
		clean.erase(clean.begin());
	if(clean.empty() || clean == "quicksave")
		return fs::path("data/campaign_save.xml");
	return fs::path("data/saves") / (clean + ".xml");
}

vector<SaveFileEntry> listSaveFiles() {
	vector<SaveFileEntry> out;
	std::error_code ec;
	auto add = [&](const string &slot, const fs::path &path) {
		SaveFileEntry entry;
		entry.slot = slot;
		entry.path = path;
		entry.size = i64(fs::file_size(path, ec));
		if(ec)
			entry.size = 0;
		entry.mtime = fs::last_write_time(path, ec);
		out.emplace_back(std::move(entry));
	};
	if(fs::is_regular_file("data/campaign_save.xml", ec))
		add("quicksave", "data/campaign_save.xml");
	fs::path dir("data/saves");
	if(fs::is_directory(dir, ec))
		for(const auto &file : fs::directory_iterator(dir, ec)) {
			if(!file.is_regular_file(ec) || file.path().extension() != ".xml")
				continue;
			string stem = file.path().stem().string();
			if(!stem.empty() && stem != "quicksave")
				add(stem, file.path());
		}
	sortSaveFiles(out);
	return out;
}

string saveFileListName(const SaveFileEntry &entry) {
	if(entry.slot == "quicksave")
		return locale::get("mission_quickSaveFile", "QuickSave");
	return entry.slot;
}

void sortSaveFiles(vector<SaveFileEntry> &files) {
	auto seconds = [](const SaveFileEntry &e) {
		return std::chrono::duration_cast<std::chrono::seconds>(e.mtime.time_since_epoch()).count();
	};
	auto lower = [](string s) {
		for(auto &c : s)
			c = char(tolower((unsigned char)c));
		return s;
	};
	// Directory order first (NTFS lists names case-insensitively), then a stable sort by time
	std::stable_sort(files.begin(), files.end(), [&](const SaveFileEntry &a, const SaveFileEntry &b) {
		return lower(saveFileListName(a)) < lower(saveFileListName(b));
	});
	std::stable_sort(files.begin(), files.end(), [&](const SaveFileEntry &a, const SaveFileEntry &b) {
		return seconds(a) > seconds(b);
	});
}

}
