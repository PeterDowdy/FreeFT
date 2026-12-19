// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "sys/locale.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace locale {

namespace {

std::once_flag s_init_flag;
std::unordered_map<std::string, std::string> s_entries;

bool isAsciiSpace(char c) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool endsWithTxt(const std::string &name) {
	if(name.size() < 4)
		return false;
	auto eq = [](char a, char b) {
		return std::tolower(static_cast<unsigned char>(a)) ==
			   std::tolower(static_cast<unsigned char>(b));
	};
	size_t n = name.size();
	return name[n - 4] == '.' && eq(name[n - 3], 't') && eq(name[n - 2], 'x') &&
		   eq(name[n - 1], 't');
}

void parseLocaleFile(const std::filesystem::path &path) {
	std::ifstream file(path, std::ios::binary);
	if(!file)
		return;

	std::string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	std::string text;
	size_t pos = 0;

	if(raw.size() >= 2 && static_cast<unsigned char>(raw[0]) == 0xFF &&
	   static_cast<unsigned char>(raw[1]) == 0xFE) {
		// Decode UTF-16LE BOM to UTF-8
		text.reserve(raw.size() / 2);
		for(size_t i = 2; i + 1 < raw.size(); i += 2) {
			uint16_t cp = static_cast<uint16_t>(static_cast<unsigned char>(raw[i])) |
						  (static_cast<uint16_t>(static_cast<unsigned char>(raw[i + 1])) << 8);
			if(cp < 0x80) {
				text.push_back(static_cast<char>(cp));
			} else if(cp < 0x800) {
				text.push_back(static_cast<char>(0xC0 | (cp >> 6)));
				text.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
			} else {
				text.push_back(static_cast<char>(0xE0 | (cp >> 12)));
				text.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
				text.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
			}
		}
	} else {
		text = std::move(raw);
		// Skip UTF-8 BOM if present
		if(text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
		   static_cast<unsigned char>(text[1]) == 0xBB &&
		   static_cast<unsigned char>(text[2]) == 0xBF) {
			pos = 3;
		}
	}
	const size_t n = text.size();

	auto skipToEol = [&]() {
		while(pos < n && text[pos] != '\n')
			pos++;
		if(pos < n && text[pos] == '\n')
			pos++;
	};

	while(pos < n) {
		while(pos < n && isAsciiSpace(text[pos]))
			pos++;
		if(pos >= n)
			break;

		// Line comment
		if(pos + 1 < n && text[pos] == '/' && text[pos + 1] == '/') {
			skipToEol();
			continue;
		}

		// Read key up to '=' (or newline / comment / brace)
		size_t key_start = pos;
		while(pos < n && text[pos] != '=' && text[pos] != '\n' && text[pos] != '\r' &&
			  text[pos] != '{') {
			if(pos + 1 < n && text[pos] == '/' && text[pos + 1] == '/')
				break;
			pos++;
		}

		if(pos >= n || text[pos] != '=') {
			skipToEol();
			continue;
		}

		size_t key_end = pos;
		while(key_end > key_start && isAsciiSpace(text[key_end - 1]))
			key_end--;

		pos++; // consume '='
		while(pos < n && (text[pos] == ' ' || text[pos] == '\t'))
			pos++;

		if(pos >= n || text[pos] != '{') {
			skipToEol();
			continue;
		}
		pos++; // consume '{'

		std::string value;
		bool closed = false;
		while(pos < n) {
			char c = text[pos++];
			if(c == '}') {
				closed = true;
				break;
			}
			if(c == '\r')
				continue;
			value.push_back(c);
		}

		if(closed && key_end > key_start) {
			std::string key = text.substr(key_start, key_end - key_start);
			s_entries.emplace(std::move(key), std::move(value));
		}
	}
}

void ensureLoaded() {
	std::call_once(s_init_flag, []() {
		namespace fs = std::filesystem;
		std::error_code ec;
		const char *subdirs[] = {"game", "gui", "errors"};
		const fs::path base("data/locale");

		for(const char *sub : subdirs) {
			fs::path dir = base / sub;
			if(!fs::exists(dir, ec) || !fs::is_directory(dir, ec))
				continue;

			std::vector<fs::path> files;
			for(const auto &entry : fs::directory_iterator(dir, ec)) {
				if(ec || !entry.is_regular_file(ec))
					continue;
				std::string fname = entry.path().filename().generic_string();
				if(!endsWithTxt(fname))
					continue;
				if(fname.rfind("Copy of ", 0) == 0)
					continue;
				files.push_back(entry.path());
			}
			std::sort(files.begin(), files.end());
			for(const auto &file_path : files)
				parseLocaleFile(file_path);
		}
	});
}

}

const char *get(const char *key, const char *fallback) {
	const char *fb = fallback ? fallback : "";
	if(!key || !key[0])
		return fb;
	ensureLoaded();
	auto it = s_entries.find(key);
	return it != s_entries.end() ? it->second.c_str() : fb;
}

std::string stripMarkup(const std::string &text) {
	std::string out;
	out.reserve(text.size());
	for(size_t i = 0; i < text.size(); i++) {
		char c = text[i];
		if(c == '~')
			continue;
		if(c == '\\' && i + 1 < text.size() && text[i + 1] == 'n') {
			out.push_back('\n');
			i++;
			continue;
		}
		if(c == '<') {
			size_t close = text.find('>', i);
			// only strip short formatting tags such as <b+>, <b->, <Cr>, <C->
			if(close != std::string::npos && close - i <= 4) {
				std::string tag = text.substr(i + 1, close - i - 1);
				if(tag == "b+" || tag == "b-" || tag == "C-" ||
				   (tag.size() == 2 && tag[0] == 'C')) {
					i = close;
					continue;
				}
			}
		}
		out.push_back(c);
	}
	return out;
}

std::string helpText(const char *key, const char *fallback) {
	return stripMarkup(get(key, fallback));
}

int loadedCount() {
	ensureLoaded();
	return static_cast<int>(s_entries.size());
}

const std::unordered_map<std::string, std::string> &allEntries() {
	ensureLoaded();
	return s_entries;
}

}
