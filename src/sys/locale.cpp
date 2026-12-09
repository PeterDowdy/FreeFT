// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "sys/locale.h"

#include <algorithm>
#include <cctype>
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

	std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	const size_t n = text.size();
	size_t pos = 0;

	// Skip UTF-8 BOM if present
	if(n >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
	   static_cast<unsigned char>(text[1]) == 0xBB &&
	   static_cast<unsigned char>(text[2]) == 0xBF) {
		pos = 3;
	}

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

int loadedCount() {
	ensureLoaded();
	return static_cast<int>(s_entries.size());
}

}
