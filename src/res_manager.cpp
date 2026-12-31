// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "res_manager.h"

#include "game/tile.h"

#include <fwk/gfx/font.h>
#include <fwk/gfx/image.h>
#include <fwk/hash_map.h>
#include <fwk/io/file_stream.h>
#include <fwk/io/file_system.h>
#include <fwk/io/gzip_stream.h>
#include <fwk/io/memory_stream.h>
#include <fwk/io/package_file.h>
#include <fwk/io/url_fetch.h>
#include <map>

#ifdef FWK_PLATFORM_HTML
#include <emscripten.h>
#endif

// TODO: fix error handling in all places with Ex<>
// TODO: dynamic not needed in s_tiles; But: TileFrame depending on CachedTexture
// causes problems in copy constructors & operator=
// TODO: there is a need for data structure which doesn't move resources in memory
// after thet are created
//
// TODO: dont return references but identifiers (TileId: u16)

struct ResManager::Impl {
	HashMap<string, PVImageView> textures;
	std::map<string, Dynamic<game::Tile>> tiles;
	std::map<string, Font> fonts;
	std::map<string, vector<char>> others;
};

ResManager *ResManager::g_instance = nullptr;

static const EnumMap<ResType, Pair<const char *>> default_paths = {{
	{ResType::tile, {"tiles/", ".tile"}},
	{ResType::sprite, {"sprites/", ".sprite"}},
	{ResType::font, {"fonts/", ".fnt"}},
	{ResType::texture, {"", ""}},
	{ResType::other, {"", ""}},
}};

ResManager::ResManager(Maybe<VDeviceRef> device, bool console_mode)
	: m_device(device), m_console_mode(console_mode) {
	ASSERT(g_instance == nullptr);
	g_instance = this;

	if(platform != Platform::html) {
		m_data_path = FilePath(executablePath()).parent() / "data";
		if(!m_data_path.ends_with('/'))
			m_data_path += '/';
	} else {
		m_data_path = "data/";
	}

	for(auto rtype : all<ResType>)
		m_paths[rtype] = {m_data_path + default_paths[rtype].first, default_paths[rtype].second};

	m_impl.emplace();
}

ResManager::~ResManager() {
	ASSERT(g_instance == this);
	g_instance = nullptr;
}

void fixGrayTransTexture(Image &tex) {
	for(auto &pixel : tex.pixels<IColor>())
		pixel = IColor(u8(255), u8(255), u8(255), pixel.r);
}

Ex<PVImageView> ResManager::getTexture(Str name, bool font_tex) {
	auto &textures = m_impl->textures;
	auto it = textures.find(name);
	if(it == textures.end()) {
		auto tex = Image::load(fullPath(name, ResType::texture));
		tex.check();
		if(font_tex)
			fixGrayTransTexture(*tex);
		// Retail tints the grayscale foreground lamp before alpha blending.
		// Opaque samples map green 139 -> 208, 152 -> 228 and 163 -> 244.
		if(name == "gui/misc/ap_dot_front.zar")
			for(auto &pixel : tex->pixels<IColor>())
				pixel = IColor(0, min(255, pixel.g * 3 / 2), 0, pixel.a);

		DASSERT(m_device);
		auto vk_image = EX_PASS(VulkanImage::createAndUpload(**m_device, *tex));
		auto vk_image_view = VulkanImageView::create(vk_image);
		textures.emplace(name, vk_image_view);
		return vk_image_view;
	}
	return it->value;
}

// Retail gui/font/fnt_*.png strips (def_style.cfg font_* entries), built as BOS.exe's style
// fonts are (ui26; font manager 0x75e740 -> 0x77f2d0, marker scan 0x77f0e0, metrics vtable
// 0x83699c): row 0 marks glyph cells with magenta pixels. The scan starts at pixel 1: the cell
// bounds are 0 and x + 1 for each marker at x >= 1, so a glyph runs from the column after its
// marker up to and including the next marker column (the space, glyph 0, from column 0: one
// column wider than its cell, the retail word gap). Glyphs are copied with every row, row 0
// included (it carries ink; its marker pixels are transparent). Characters 32, 33, ... in order.
// Text width (0x77fcb0) = the sum of (glyph width + the font's spacing) over the characters; a
// character without a glyph adds nothing (0x77fad0 / 0x77fb50). Drawing (0x77fb50) puts each
// glyph's full image at the pen and advances by width + spacing. Spacing is 0 for every style
// font except font_lite (fnt_lite, -1) and font_consoleOutline (fnt_monitor_outline, -2)
// (0x7314c7..0x731a36). Glyph quads keep width + spacing columns (the dropped column is the
// transparent marker column) but at least width - 1, so fnt_monitor_outline keeps its ink and
// only the last character's extent is 1 px wider than retail (retailBitmapTextWidth has it).
Maybe<FontData> makeRetailBitmapFont(Image img, int spacing) {
	int2 size = img.size();
	if(size.x < 2 || size.y < 2)
		return none;
	auto px = img.pixels<IColor>();
	auto is_marker = [&](int x) {
		IColor c = px(int2(x, 0));
		return c.r == 255 && c.g == 0 && c.b == 255;
	};
	vector<int> bounds = {0};
	for(int x = 1; x < size.x; x++)
		if(is_marker(x))
			bounds.push_back(x + 1);
	if(bounds.size() < 2)
		return none;
	// Glyphs are white with coverage in alpha (fnt_medium / fnt_large carry grey shading);
	// clear the markers and the colour of transparent texels so filtering can't bleed.
	for(int y = 0; y < size.y; y++)
		for(int x = 0; x < size.x; x++) {
			IColor &c = px(int2(x, y));
			// Retail clips coverage below 10% and above 90%. The intermediate
			// values still blend with the plate behind each glyph.
			if((y == 0 && is_marker(x)) || c.a < 26)
				c = IColor(255, 255, 255, 0);
			else if(c.a >= 230)
				c.a = 255;
		}
	vector<FontCore::Glyph> glyphs;
	for(int n = 0; n + 1 < (int)bounds.size(); n++) {
		int w = bounds[n + 1] - bounds[n];
		if(w <= 0)
			continue;
		FontCore::Glyph g;
		g.character = 32 + n;
		g.tex_pos = short2(bounds[n], 0);
		g.size = short2(max(1, min(w, max(w + spacing, w - 1))), size.y);
		g.offset = short2(0, 0);
		g.x_advance = w + spacing;
		glyphs.push_back(g);
	}
	// Control characters and 253..255 have no glyph: no width (FreeFT's font would use the
	// space for them)
	for(int c = 1; c < 256; c++) {
		if(c == '\n' || (c >= 32 && c < 32 + (int)bounds.size() - 1))
			continue;
		FontCore::Glyph g;
		g.character = c;
		g.tex_pos = short2(0, 0);
		g.size = short2(0, 0);
		g.offset = short2(0, 0);
		g.x_advance = 0;
		glyphs.push_back(g);
	}
	FontCore core(glyphs, {}, size, size.y);
	return FontData{std::move(core), std::move(img)};
}

int retailFontSpacing(Str file) {
	return file == "fnt_lite" ? -1 : file == "fnt_monitor_outline" ? -2 : 0;
}

int retailBitmapTextWidth(const FontCore &core, Str text_utf8) {
	int width = 0;
	if(auto text = toUTF32(text_utf8))
		for(auto c : *text)
			if(auto it = core.glyphs().find((int)c))
				width += it->value.x_advance;
	return width;
}

// Retail odometer digits (gui/font/spin_large.png 182x22, spin_small.png 112x16): 14 equal
// cells, "0".."9", three roll frames and "-"; drawn untinted (the digits carry their own shading).
static Maybe<FontData> loadRetailSpinnerFont(const string &path) {
	if(!access(path))
		return none;
	auto image = Image::load(path);
	if(!image)
		return none;
	// The spinner artwork stores its color contribution separately from coverage.
	// Clear both channels where the retail alpha test discards a texel.
	for(auto &pixel : image->pixels<IColor>())
		if(pixel.a < 26)
			pixel = IColor(0, 0, 0, 0);
	int2 size = image->size();
	int cell = size.x / 14;
	if(cell < 2)
		return none;
	vector<FontCore::Glyph> glyphs;
	auto add = [&](int chr, int idx) {
		FontCore::Glyph g;
		g.character = chr;
		g.tex_pos = short2(idx * cell, 0);
		g.size = short2(cell, size.y);
		g.offset = short2(0, 0);
		g.x_advance = cell;
		glyphs.push_back(g);
	};
	for(int d = 0; d < 10; d++)
		add('0' + d, d);
	add('-', 13);
	FontCore::Glyph space = glyphs[0];
	space.character = ' ';
	space.size = short2(0, 0);
	glyphs.push_back(space);
	FontCore core(glyphs, {}, size, size.y);
	return FontData{std::move(core), std::move(*image)};
}

static Maybe<FontData> loadRetailBitmapFont(const string &path, int spacing) {
	if(!access(path))
		return none;
	auto image = Image::load(path);
	if(!image)
		return none;
	return makeRetailBitmapFont(std::move(*image), spacing);
}

// FreeFT's TTF font names -> the retail bitmap font with the same role (def_style.cfg:
// font_normal / font_console = fnt_monitor, plate labels = fnt_medium, titles = fnt_large).
static const char *retailFontFile(Str name) {
	static const Pair<const char *> map[] = {
		{"liberation_16", "fnt_monitor"},	{"liberation_24", "fnt_medium"},
		{"transformers_20", "fnt_medium"},	{"transformers_30", "fnt_large"},
		{"transformers_48", "fnt_large"},	{"bos_monitor", "fnt_monitor"},
		{"bos_monitor_outline", "fnt_monitor_outline"},
		{"bos_lite", "fnt_lite"},			{"bos_medium", "fnt_medium"},
		{"bos_large", "fnt_large"},			{"bos_tallthin", "fnt_tallthin"},
		{"bos_spin_large", "spin_large"},	{"bos_spin_small", "spin_small"},
	};
	for(auto &[from, to] : map)
		if(name == from)
			return to;
	return nullptr;
}

bool ResManager::retailFontsActive() {
	if(!m_retail_fonts_checked) {
		m_retail_fonts_checked = true;
		m_retail_fonts = m_device && access(m_data_path + "gui/font/fnt_monitor.png");
	}
	return m_retail_fonts;
}

const Font &ResManager::getFont(Str name) {
	auto &fonts = m_impl->fonts;
	auto it = fonts.find(name);
	if(it == fonts.end() && retailFontsActive()) {
		if(const char *file = retailFontFile(name)) {
			string path = format("%gui/font/%.png", m_data_path, file);
			bool spinner = Str(file).startsWith("spin_");
			if(auto data = spinner ? loadRetailSpinnerFont(path) :
									 loadRetailBitmapFont(path, retailFontSpacing(file))) {
				auto vk_image = VulkanImage::createAndUpload(**m_device, data->image);
				if(vk_image) {
					auto view = VulkanImageView::create(*vk_image);
					it = fonts.emplace(name, Font(std::move(data->core), view)).first;
				}
			}
		}
	}
	if(it == fonts.end() && name.startsWith("bos_"))
		return getFont(name == "bos_large" || name == "bos_tallthin" ? "transformers_30" :
					   name == "bos_medium"							 ? "transformers_20" :
					   name.startsWith("bos_spin")					 ? "liberation_24" :
																	   "liberation_16");
	if(it == fonts.end()) {
		auto vcore = FontCore::load(fullPath(name, ResType::font));
		vcore.check();
		FontCore core(std::move(*vcore));
		auto tex = getTexture("fonts/" + core.textureName(), true);
		tex.check(); // TODO: remove check
		it = fonts.emplace(name, Font(std::move(core), std::move(*tex))).first;
	}
	return it->second;
}

const game::Tile &ResManager::getTile(Str name) {
	auto &tiles = m_impl->tiles;
	auto it = tiles.find(name);
	if(it == tiles.end()) {
		auto ldr = fileLoader(fullPath(name, ResType::tile));
		ldr.check();
		Dynamic<game::Tile> tile;
		tile.emplace();
		auto result = tile->load(*ldr);
		tile->setResourceName(name);
		result.check();
		it = tiles.emplace(name, std::move(tile)).first;
	}
	return *it->second;
}

vector<char> ResManager::getOther(Str name) const {
	auto it = m_impl->others.find(name);
	if(it == m_impl->others.end()) {
		auto data = loadFile(format("%%", m_data_path, name));
		data.check();
		return std::move(*data);
	}
	return it->second;
}

const std::map<string, Dynamic<game::Tile>> &ResManager::allTiles() { return m_impl->tiles; }

Ex<void> ResManager::loadResource(Str name, Stream &sr, ResType type) {
	DASSERT(sr.isLoading());

	if(type == ResType::tile) {
		Dynamic<game::Tile> tile;
		tile.emplace();
		EXPECT(tile->load(sr));
		tile->setResourceName(name);
		m_impl->tiles[name] = std::move(tile);
	} else if(type == ResType::sprite) {
		FATAL("write me");
	} else if(type == ResType::font) {
		auto doc = EX_PASS(XmlDocument::load(sr));
		auto core = EX_PASS(FontCore::load(doc));
		auto tex = EX_PASS(getTexture(format("fonts/%", core.textureName()), true));
		m_impl->fonts.erase(name);
		m_impl->fonts.emplace(name, Font(std::move(core), std::move(tex)));
	} else if(type == ResType::texture) {
		auto ext = fileNameExtension(name);
		if(!ext)
			return ERROR("Image without extension: '%'", name);
		auto tex = EX_PASS(Image::load(sr, *ext));

		DASSERT(m_device);
		auto vk_image = EX_PASS(VulkanImage::createAndUpload(**m_device, tex));
		m_impl->textures[name] = VulkanImageView::create(vk_image);
	} else if(type == ResType::other) {
		vector<char> data(sr.size());
		sr.loadData(data);
		EX_CATCH();
		m_impl->others[name] = std::move(data);
	}

	return {};
}

Ex<PVImageView> ResManager::createTexture(const Image &image) {
	if(!m_device)
		return ERROR("No device");
	auto vk_image = EX_PASS(VulkanImage::createAndUpload(**m_device, image));
	return VulkanImageView::create(vk_image);
}

Ex<void> ResManager::loadResource(Str name, CSpan<char> data, ResType type) {
	auto mem_loader = memoryLoader(data);
	return loadResource(name, mem_loader, type);
}

Maybe<ResType> ResManager::classifyPath(Str path, bool ignore_prefix) const {
	if(path.endsWith(".zar") || path.endsWith(".png") || path.endsWith(".tga")) {
		if(ignore_prefix || path.startsWith(m_data_path))
			return ResType::texture;
		return none;
	}

	for(auto rtype : ~ResType::texture) {
		auto &paths = m_paths[rtype];
		if(path.endsWith(paths.second) && (ignore_prefix || path.startsWith(paths.first)))
			return rtype;
	}
	return none;
}

Maybe<string> ResManager::resourceName(Str path, ResType type) const {
	auto &paths = m_paths[type];
	string out = path;
	if(!removePrefix(out, paths.first))
		return none;
	if(!removePrefix(out, paths.second))
		return none;
	return out;
}

string ResManager::fullPath(Str res_name, ResType type) const {
	auto &paths = m_paths[type];
	return format("%%%", paths.first, res_name, paths.second);
}

Ex<void> ResManager::loadPackage(Str name, Str prefix) {
#ifdef FWK_PLATFORM_HTML
	print("Loading package: %\n", name);

	// TODO: setup timeout ?
	auto fetch = EX_PASS(UrlFetch::make(format("res/%.pack.gz", name)));

	auto fetch_func = [](void *arg) {
		auto &fetch = *(UrlFetch *)arg;
		auto [a, b] = fetch.progress();
		auto status = fetch.status();
		print("Progress: % / % status:%\n", a, b, status);
		if(status != UrlFetchStatus::downloading)
			emscripten_cancel_main_loop();
		print("here...\n");
	};

	emscripten_set_main_loop_arg(fetch_func, &fetch, 15, 1);
	print("FInished loop!\n");
	return {};

	vector<char> data;
	{
		auto gz_data = EX_PASS(UrlFetch::finish(std::move(fetch)));
		auto mem_loader = memoryLoader(std::move(gz_data));
		auto gz_loader = EX_PASS(GzipStream::loader(mem_loader));
		data = EX_PASS(gz_loader.loadData());
	}

	print("Unpacked data: %\n", data.size());
	return {};
#else
	return ERROR("Not supported yet");
#endif
}

namespace res {
PVImageView getTexture(Str name, bool fix_trans) {
	// TODO: pass EX<>?
	return ResManager::instance().getTexture(name, fix_trans).get();
}

PVImageView getGuiTexture(Str name, bool fix_trans) {
	auto tex = ResManager::instance().getTexture(format("gui/%.zar", name), fix_trans);
	return tex ? *tex : PVImageView();
}

const Font &getFont(Str name) { return ResManager::instance().getFont(name); }

template <class TFont> static int textAdvance32(const TFont &font, const string32 &text) {
	// evalExtents measures every glyph but the last by its advance (+ kerning) and a space by
	// its advance, so text + " " less " " is the advance of the text (no kerning before a
	// space in FreeFT's fonts)
	if(text.empty())
		return 0;
	string32 spaced = text;
	spaced.push_back(U' ');
	return font.evalExtents(spaced).ex() - font.evalExtents(string32(U" ")).ex();
}

int textAdvance(const FontCore &core, Str text) {
	auto text32 = toUTF32(text);
	return text32 ? textAdvance32(core, *text32) : 0;
}

int textAdvance(const Font &font, Str text) {
	auto text32 = toUTF32(text);
	return text32 ? textAdvance32(font, *text32) : 0;
}

float retailCentre(float box_x, float box_w, float text_w) {
	return box_x + std::trunc((box_w - text_w) / 2.0f);
}

float2 retailTextOrigin(const FRect &box, int advance_w, const IRect &ext, HAlign halign,
						VAlign valign) {
	float x = box.x(), y = box.y();
	if(halign == HAlign::center)
		x = retailCentre(box.x(), box.width(), float(advance_w));
	else if(halign == HAlign::right)
		x = box.ex() - float(advance_w);
	if(valign == VAlign::center)
		y += std::trunc((box.height() - float(ext.height())) / 2.0f) - float(ext.y());
	else if(valign == VAlign::bottom)
		y = box.ey() - float(ext.ey());
	return {x, y};
}

FRect drawText(const Font &font, Canvas2D &out, const FRect &box, const FontStyle &style,
			   const string32 &text) {
	if((style.halign == HAlign::left && style.valign == VAlign::top) ||
	   std::find(text.begin(), text.end(), U'\n') != text.end())
		return font.draw(out, box, style, text);
	float2 pos = retailTextOrigin(box, textAdvance32(font, text), font.evalExtents(text),
								  style.halign, style.valign);
	FontStyle left_top = style;
	left_top.halign = HAlign::left;
	left_top.valign = VAlign::top;
	return font.draw(out, FRect(pos, pos), left_top, text);
}

FRect drawText(const Font &font, Canvas2D &out, const float2 &pos, const FontStyle &style,
			   const string32 &text) {
	return drawText(font, out, FRect(pos, pos), style, text);
}

FRect drawText(const Font &font, Canvas2D &out, const FRect &box, const FontStyle &style,
			   Str text) {
	auto text32 = toUTF32(text);
	return text32 ? drawText(font, out, box, style, *text32) : FRect();
}

FRect drawText(const Font &font, Canvas2D &out, const float2 &pos, const FontStyle &style,
			   Str text) {
	return drawText(font, out, FRect(pos, pos), style, text);
}

bool retailFonts() { return ResManager::instance().retailFontsActive(); }
float textScale(float ttf_scale) { return retailFonts() ? 1.0f : ttf_scale; }
const game::Tile &getTile(Str name) { return ResManager::instance().getTile(name); }
}
