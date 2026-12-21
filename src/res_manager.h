// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "base.h"

DEFINE_ENUM(ResType, tile, sprite, font, texture, other);

namespace fwk {
struct FontData;
class FontCore;
class Image;
}

// Builds a font from a retail gui/font/fnt_*.png strip (magenta cell markers in row 0, glyphs
// for characters 32, 33, ...) as BOS.exe does (res_manager.cpp, 0x77f0e0 / 0x77f2d0), with the
// style font's spacing added to every advance. none when the image has no markers.
Maybe<FontData> makeRetailBitmapFont(Image, int spacing = 0);
// ui26: retail's spacing of a gui/font file as def_style loads it (0x7314c7..0x731a36):
// fnt_lite -1, fnt_monitor_outline -2, others 0
int retailFontSpacing(Str file);
// ui26: retail text width (0x77fcb0): the sum of the characters' advances (glyph width +
// spacing; none for a character without a glyph). Equals FreeFT's evalExtents width for every
// retail font but fnt_monitor_outline, whose last character's glyph is 1 px wider
int retailBitmapTextWidth(const FontCore &, Str text_utf8);

// Only single instance allowed
class ResManager {
  public:
	// To access textures device_ref has to be present
	ResManager(Maybe<VDeviceRef>, bool console_mode = false);
	~ResManager();

	ResManager(const ResManager &) = delete;
	void operator=(ResManager &) = delete;

	static ResManager &instance() {
		DASSERT(g_instance);
		return *g_instance;
	}
	static bool hasInstance() { return g_instance != nullptr; }

	Ex<PVImageView> getTexture(Str, bool font_tex);
	// Uploads an image which is not a resource (save-game pictures)
	Ex<PVImageView> createTexture(const Image &);
	const Font &getFont(Str);
	// True when the converted retail bitmap fonts (data/gui/font/fnt_*.png) are present; getFont
	// then returns them for FreeFT's liberation / transformers names.
	bool retailFontsActive();
	const game::Tile &getTile(Str);
	const std::map<string, Dynamic<game::Tile>> &allTiles();

	// Other resource will only be stored in manager with loadResource.
	// Otherwise it will simply be loaded from file every time when getOther() is called.
	vector<char> getOther(Str) const;

	Ex<void> loadResource(Str name, Stream &, ResType);
	Ex<void> loadResource(Str name, CSpan<char> data, ResType);

	Maybe<ResType> classifyPath(Str, bool ignore_prefix = false) const;
	// Will return none if path doesn't match resource prefix & suffix
	Maybe<string> resourceName(Str path, ResType) const;

	string fullPath(Str res_name, ResType) const;
	const auto &dataPath() const { return m_data_path; }

	Pair<Str> prefixSuffix(ResType type) const { return m_paths[type]; }

  private:
	Ex<void> loadPackage(Str, Str);

	static ResManager *g_instance;
	struct Impl;
	Dynamic<Impl> m_impl;

	Maybe<VDeviceRef> m_device;
	EnumMap<ResType, Pair<string, string>> m_paths;
	string m_data_path;
	bool m_console_mode;
	bool m_retail_fonts = false, m_retail_fonts_checked = false;
};
