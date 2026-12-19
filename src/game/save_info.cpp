// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/save_info.h"

#include "game/retail_campaign.h"
#include "sys/locale.h"

#include <algorithm>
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

Image makeSavePicture(const Image &frame, IRect view, int2 size) {
	if(frame.empty() || size.x <= 0 || size.y <= 0)
		return {};
	view = view.intersectionOrEmpty(IRect(frame.size()));
	if(view.empty())
		return {};
	// Same aspect ratio as the target, anchored at the top-left of the view
	int crop_w = view.width(), crop_h = view.width() * size.y / size.x;
	if(crop_h > view.height()) {
		crop_h = view.height();
		crop_w = view.height() * size.x / size.y;
	}
	Image rgba(frame, VColorFormat::rgba8_unorm);
	// Box filter: average of the source pixels covered by each target pixel
	PodVector<IColor> pixels(size.x * size.y);
	for(int y = 0; y < size.y; y++) {
		int sy0 = view.y() + y * crop_h / size.y;
		int sy1 = max(sy0 + 1, view.y() + (y + 1) * crop_h / size.y);
		for(int x = 0; x < size.x; x++) {
			int sx0 = view.x() + x * crop_w / size.x;
			int sx1 = max(sx0 + 1, view.x() + (x + 1) * crop_w / size.x);
			int r = 0, g = 0, b = 0, n = 0;
			for(int sy = sy0; sy < sy1; sy++) {
				auto row = rgba.row<IColor>(sy);
				for(int sx = sx0; sx < sx1; sx++) {
					r += row[sx].r, g += row[sx].g, b += row[sx].b;
					n++;
				}
			}
			pixels[y * size.x + x] = IColor(u8(r / n), u8(g / n), u8(b / n), 255);
		}
	}
	return Image(std::move(pixels), size, VColorFormat::rgba8_unorm);
}

string retailSaveDate(int campaign_day, int hours, int minutes) {
	static const int s_month_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	static const char *s_months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
									   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	int year = 2197, day = max(1, campaign_day), month = 0;
	auto leap = [](int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; };
	while(true) {
		int len = s_month_days[month] + (month == 1 && leap(year) ? 1 : 0);
		if(day <= len)
			break;
		day -= len;
		if(++month == 12) {
			month = 0;
			year++;
		}
	}
	string key = format("month_abbrev_%", month + 1);
	return stdFormat("%s %d %d.  %02d:%02d", locale::get(key.c_str(), s_months[month]), day, year,
					 clamp(hours, 0, 23), clamp(minutes, 0, 59));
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
	std::stable_sort(out.begin(), out.end(), [](const SaveFileEntry &a, const SaveFileEntry &b) {
		if(a.mtime != b.mtime)
			return a.mtime > b.mtime;
		return a.slot < b.slot;
	});
	return out;
}

}
