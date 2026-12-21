// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "game/sprite.h"
#include "game/tile.h"
#include "game/tile_map.h"
#include "gfx/packed_texture.h"

#include <fwk/gfx/image.h>
#include <fwk/io/file_stream.h>
#include <fwk/io/file_system.h>
#include <fwk/io/memory_stream.h>
#include <fwk/sys/expected.h>
#include <fwk/sys/on_fail.h>

#include <algorithm>
#include <cstring>
#include <set>
#include <zip.h>
#include <zlib.h>

using game::Sprite;
using game::Tile;
using game::TileMap;

static bool verifyFTPath(string path) { return access(FilePath(path) / "core"); }

#ifdef _WIN32

#define UNICODE
#define _UNICODE

#include <shlobj.h>
#include <windows.h>
// wingdi.h defines ERROR
#undef ERROR
#define ERROR FWK_ERROR

static int toUnicode(Str src, Span<WCHAR> dst) {
	int result =
		MultiByteToWideChar(CP_UTF8, 0, src.data(), src.size() + 1, dst.data(), dst.size());
	ASSERT(result > 0);
	return result - 1;
}

static string fromUnicode(Span<WCHAR> src) {
	int dst_len = WideCharToMultiByte(CP_UTF8, 0, src.data(), -1, nullptr, 0, 0, 0);
	vector<char> out(dst_len + 1, 0);
	int result = WideCharToMultiByte(CP_UTF8, 0, src.data(), -1, out.data(), out.size() + 1, 0, 0);
	ASSERT(result > 0);
	return out.data();
}

static int CALLBACK browseFolderCB(HWND hwnd, UINT msg, LPARAM lparam, LPARAM data) {
	if(msg == BFFM_INITIALIZED) {
		LPCTSTR path = reinterpret_cast<LPCTSTR>(data);
		SendMessage(hwnd, BFFM_SETSELECTION, true, (LPARAM)path);
	}

	return 0;
}

string browseFolder(const char *message, string starting_path) {
	WCHAR wmessage[1024];
	toUnicode(message, wmessage);
	WCHAR path[MAX_PATH];

	BROWSEINFO bi;
	memset(&bi, 0, sizeof(bi));
	bi.lpszTitle = wmessage;
	bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	bi.lpfn = browseFolderCB;
	bi.lParam = (LPARAM)starting_path.c_str();

	LPITEMIDLIST pidl = SHBrowseForFolder(&bi);
	if(pidl != 0) {
		SHGetPathFromIDList(pidl, path);

		IMalloc *imalloc = 0;
		if(SUCCEEDED(SHGetMalloc(&imalloc))) {
			imalloc->Free(pidl);
			imalloc->Release();
		}

		return fromUnicode(path);
	}
	return "";
}

static const string locateFT() {
	vector<string> paths;
	HKEY key;

	if(RegOpenKeyEx(HKEY_LOCAL_MACHINE, TEXT("SOFTWARE\\WOW6432Node\\GOG.com\\Games\\1440152063\\"),
					0, KEY_READ, &key) == ERROR_SUCCESS) {
		std::byte data[1024 + 1];
		DWORD data_size = sizeof(data) - 1;
		if(RegGetValue(key, NULL, L"PATH", RRF_RT_REG_SZ, NULL, data, &data_size) ==
		   ERROR_SUCCESS) {
			Span<WCHAR> wchars((WCHAR *)data, data_size + 1);
			wchars[data_size] = 0;
			paths.emplace_back(fromUnicode(wchars));
		}
		RegCloseKey(key);
	}

	insertBack(paths, {
						  "C:\\Program Files\\14 Degrees East\\Fallout Tactics\\",
						  "C:\\Program Files (x86)\\14 Degrees East\\Fallout Tactics\\",
					  });

	for(auto path : paths)
		if(verifyFTPath(path))
			return path;

	auto current = FilePath::current().get();
	return browseFolder("Please select the folder in which Fallout Tactics is installed:", current);
}

#endif

struct SoundProxy {
	vector<char> data;

	template <class InputStream> Ex<void> legacyLoad(InputStream &sr, Str) {
		data.resize(sr.size());
		sr.loadData(data);
		return {};
	}
	void save(FileStream &sr) { sr.saveData(data); }
	void setResourceName(const char *) {}
};

static Ex<void> savePNG(const Image &img, FileStream &svr) {
	int w = img.width(), h = img.height();
	EXPECT(w > 0 && h > 0);

	auto writeBE32 = [](u8 *dst, u32 v) {
		dst[0] = u8((v >> 24) & 0xff);
		dst[1] = u8((v >> 16) & 0xff);
		dst[2] = u8((v >> 8) & 0xff);
		dst[3] = u8(v & 0xff);
	};

	auto writeChunk = [&](const char type[4], const u8 *data, u32 len) {
		u8 hdr[8];
		writeBE32(hdr, len);
		memcpy(hdr + 4, type, 4);
		svr.saveData(cspan(reinterpret_cast<const char *>(hdr), 8));
		if(len > 0)
			svr.saveData(cspan(reinterpret_cast<const char *>(data), (int)len));
		uLong crc = crc32(0L, Z_NULL, 0);
		crc = crc32(crc, reinterpret_cast<const Bytef *>(type), 4);
		if(len > 0)
			crc = crc32(crc, data, len);
		u8 crc_buf[4];
		writeBE32(crc_buf, u32(crc));
		svr.saveData(cspan(reinterpret_cast<const char *>(crc_buf), 4));
	};

	static const u8 kPngSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	svr.saveData(cspan(reinterpret_cast<const char *>(kPngSig), 8));

	u8 ihdr[13];
	writeBE32(ihdr + 0, u32(w));
	writeBE32(ihdr + 4, u32(h));
	ihdr[8] = 8;  // bit depth
	ihdr[9] = 6;  // color type: RGBA
	ihdr[10] = 0; // compression
	ihdr[11] = 0; // filter
	ihdr[12] = 0; // interlace
	writeChunk("IHDR", ihdr, 13);

	vector<u8> raw(size_t(h) * (1 + size_t(w) * 4));
	for(int y = 0; y < h; y++) {
		u8 *dst = raw.data() + size_t(y) * (1 + size_t(w) * 4);
		dst[0] = 0; // filter type None
		auto row = img.row<IColor>(y);
		for(int x = 0; x < w; x++) {
			dst[1 + x * 4 + 0] = row[x].r;
			dst[1 + x * 4 + 1] = row[x].g;
			dst[1 + x * 4 + 2] = row[x].b;
			dst[1 + x * 4 + 3] = row[x].a;
		}
	}

	uLongf comp_len = compressBound(uLong(raw.size()));
	vector<u8> comp(comp_len);
	int zret = compress2(comp.data(), &comp_len, raw.data(), uLong(raw.size()), Z_DEFAULT_COMPRESSION);
	if(zret != Z_OK)
		return ERROR("zlib compress2 failed with code %d", zret);

	writeChunk("IDAT", comp.data(), u32(comp_len));
	writeChunk("IEND", nullptr, 0);
	return {};
}

// Retail world-map data from bos.cam (BOS.exe loader 0x69d841, tile reader 0x69bcd0):
//   <campaign>\0 "19\0" + pad, i32 cols, i32 rows, i32 cell px (65 x 34 cells of 75 px);
//   then cols * rows <campaign_tile>\0 "2\0" records, column-major (x outer, y inner), each
//   with three i32 vectors (count + values): random-force weights (campaign.txt "forces"
//   order), special weights ("specials" order), landscape weights ("landscapes" order),
//   then a bool and the tile's <zar> art; then a bool and an 8-bit BMP terrain map at half
//   the world-map resolution (the travel speed factor T = pixel / 255, 0x6ba987).
// Writes data/campaign/world_cells.txt (non-zero weights per cell) and
// data/campaign/world_terrain.png (the BMP's red channel as grey).
static Ex<void> convertCampaignData(CSpan<char> raw, Str out_dir = "data/campaign") {
	auto rd32 = [&](int pos) -> i32 {
		i32 v = 0;
		if(pos >= 0 && pos + 4 <= raw.size())
			memcpy(&v, raw.data() + pos, 4);
		return v;
	};
	EXPECT(raw.size() >= 27 && memcmp(raw.data(), "<campaign>\0", 11) == 0);
	int cols = rd32(15), rows = rd32(19), cell = rd32(23);
	EXPECT(cols > 0 && cols <= 256 && rows > 0 && rows <= 256 && cell > 0);
	int pos = 27;

	auto skipZar = [&](int p) -> int {
		if(p + 17 > raw.size() || memcmp(raw.data() + p, "<zar>\0", 6) != 0)
			return -1;
		p += 6;
		int w = rd32(p + 2), h = rd32(p + 6);
		bool has_pal = raw[p + 10] != 0;
		p += 11;
		if(has_pal)
			p += 4 + rd32(p) * 4;
		p += 4;
		long long count = 0;
		while(count < (long long)w * h && p < raw.size()) {
			u8 c = u8(raw[p++]);
			int n = c >> 2, cmd = c & 3;
			p += cmd == 0 ? 0 : cmd == 2 ? 2 * n : n;
			count += n;
		}
		return p;
	};

	string cells_txt = format("# Retail bos.cam world-map cells: x y, then F|S|L index:weight ...\n"
							  "grid % % %\n",
							  cols, rows, cell);
	for(int i = 0; i < cols * rows; i++) {
		EXPECT(pos + 18 <= raw.size() && memcmp(raw.data() + pos, "<campaign_tile>\0", 16) == 0);
		pos += 18; // tag + "2\0"
		string line;
		const char *kinds[3] = {"F", "S", "L"};
		for(int k = 0; k < 3; k++) {
			int n = rd32(pos);
			pos += 4;
			EXPECT(n >= 0 && pos + n * 4 <= raw.size());
			string part;
			for(int j = 0; j < n; j++)
				if(int w = rd32(pos + j * 4))
					part += format(" %:%", j, w);
			pos += n * 4;
			if(!part.empty())
				line += format(" %%", kinds[k], part);
		}
		if(raw[pos++]) {
			pos = skipZar(pos);
			EXPECT(pos > 0);
		}
		if(!line.empty())
			cells_txt += format("% %%\n", i / rows, i % rows, line);
	}

	mkdirRecursive(out_dir).check();
	EXPECT(saveFile(format("%/world_cells.txt", out_dir), cspan(cells_txt.data(), (int)cells_txt.size())));

	// Terrain BMP (BITMAPINFOHEADER, 8 bpp, bottom-up when the height is positive)
	if(pos < raw.size() && raw[pos++]) {
		int bmp = pos;
		EXPECT(bmp + 54 <= raw.size() && raw[bmp] == 'B' && raw[bmp + 1] == 'M');
		int data_off = rd32(bmp + 10), hdr_size = rd32(bmp + 14);
		int w = rd32(bmp + 18), h = rd32(bmp + 22);
		int bpp = rd32(bmp + 28) & 0xffff;
		EXPECT(bpp == 8 && w > 0 && h != 0);
		int ncolors = rd32(bmp + 46) ? rd32(bmp + 46) : 256;
		const u8 *pal = (const u8 *)raw.data() + bmp + 14 + hdr_size;
		int stride = (w + 3) & ~3;
		bool bottom_up = h > 0;
		h = std::abs(h);
		EXPECT(bmp + data_off + (long long)stride * h <= raw.size());
		Image img(int2(w, h), IColor(0, 0, 0, 255));
		auto pix = img.pixels<IColor>();
		for(int y = 0; y < h; y++) {
			const u8 *src = (const u8 *)raw.data() + bmp + data_off +
							size_t(bottom_up ? h - 1 - y : y) * stride;
			for(int x = 0; x < w; x++) {
				int idx = src[x] < ncolors ? src[x] : 0;
				u8 r = pal[idx * 4 + 2]; // RGBQUAD byte 2 (the byte 0x6ba9bc reads)
				pix(x, y) = IColor(r, r, r, 255);
			}
		}
		auto svr = EX_PASS(fileSaver(format("%/world_terrain.png", out_dir)));
		EXPECT(savePNG(img, svr));
	}
	return {};
}

DEFINE_ENUM(ResTypeId, sprite, tile, map, sound, image, music, vo, locale, movie, campaign, archive);

static const EnumMap<ResTypeId, const char *> s_old_suffix = {
	{".spr", ".til", ".mis", ".wav", ".zar", ".mp3", ".mp3", ".txt", ".bik", ".cam", ".bos"}};

static const EnumMap<ResTypeId, const char *> s_new_suffix = {
	{".sprite", ".tile", ".xml", ".wav", ".zar", ".mp3", ".mp3", ".txt", ".bik", ".png", nullptr}};

static const EnumMap<ResTypeId, const char *> s_new_path = {
	{"data/sprites/", "data/tiles/", "data/maps/", "data/sounds/", "data/gui/", "data/music/",
	 "data/music/locale/", "data/locale/", "data/movies/", "data/gui/back/", nullptr}};

template <class InputStream>
Ex<void> convertResource(ResTypeId type, InputStream &ldr, FileStream &svr, Str name) {
	ASSERT(type != ResTypeId::archive);
	ON_FAIL("While converting '%' -> '%' (type: %)", name, svr.name(), type);

	if(type == ResTypeId::sprite) {
		Sprite res;
		EXPECT(res.legacyLoad(ldr, name));
		res.save(svr);
	} else if(type == ResTypeId::tile) {
		Tile res;
		EXPECT(res.legacyLoad(ldr, name));
		res.save(svr);
	} else if(type == ResTypeId::map) {
		EXPECT(TileMap::legacyConvert(ldr, svr, name));
	} else if(type == ResTypeId::campaign) {
		vector<char> raw(ldr.size());
		ldr.loadData(raw);
		if(auto ret = convertCampaignData(raw); !ret)
			ret.error().print();

		i32 cols = 65, rows = 34;
		if(raw.size() >= 23 && memcmp(raw.data(), "<campaign>\0", 11) == 0) {
			i32 hcols = 0, hrows = 0;
			memcpy(&hcols, raw.data() + 15, 4);
			memcpy(&hrows, raw.data() + 19, 4);
			if(hcols > 0 && hcols <= 256 && hrows > 0 && hrows <= 256) {
				cols = hcols;
				rows = hrows;
			}
		}

		int max_tiles = cols * rows;
		vector<int> offsets;
		offsets.reserve(max_tiles);
		for(int i = 0; i + 6 <= (int)raw.size() && (int)offsets.size() < max_tiles; i++) {
			if(memcmp(raw.data() + i, "<zar>\0", 6) == 0) {
				offsets.push_back(i);
				i += 5;
			}
		}

		constexpr int kTileOut = 16;
		Image out_img(int2(cols * kTileOut, rows * kTileOut), IColor(0, 0, 0, 255));
		auto dst_pix = out_img.pixels<IColor>();

		for(int idx = 0; idx < (int)offsets.size(); idx++) {
			int off = offsets[idx];
			auto tile_sr = memoryLoader(cspan(raw.data() + off, (int)raw.size() - off));
			Palette pal;
			auto packed = PackedTexture::legacyLoad(tile_sr, pal);
			if(!packed || packed->empty() || pal.empty())
				continue;

			Image tile_img;
			packed->toTexture(tile_img, pal.data(), pal.size());
			int tw = tile_img.width(), th = tile_img.height();
			if(tw <= 0 || th <= 0)
				continue;

			auto src_pix = tile_img.pixels<IColor>();
			// Retail bos.cam tiles are stored column-major (col = idx / rows, row = idx % rows)
			int col = idx / rows;
			int row = idx % rows;
			if(col >= cols || row >= rows)
				continue;
			int ox = col * kTileOut;
			int oy = row * kTileOut;

			for(int dy = 0; dy < kTileOut; dy++) {
				int sy0 = (dy * th) / kTileOut;
				int sy1 = std::max(sy0 + 1, ((dy + 1) * th) / kTileOut);
				for(int dx = 0; dx < kTileOut; dx++) {
					int sx0 = (dx * tw) / kTileOut;
					int sx1 = std::max(sx0 + 1, ((dx + 1) * tw) / kTileOut);
					int r = 0, g = 0, b = 0, cnt = 0;
					for(int sy = sy0; sy < sy1 && sy < th; sy++) {
						for(int sx = sx0; sx < sx1 && sx < tw; sx++) {
							IColor c = src_pix(sx, sy);
							r += c.r;
							g += c.g;
							b += c.b;
							cnt++;
						}
					}
					if(cnt > 0)
						dst_pix(ox + dx, oy + dy) = IColor(r / cnt, g / cnt, b / cnt, 255);
				}
			}
		}

		EXPECT(savePNG(out_img, svr));
	} else if(type == ResTypeId::image || type == ResTypeId::music || type == ResTypeId::vo ||
			  type == ResTypeId::locale || type == ResTypeId::movie) {
		vector<char> buffer;
		buffer.resize(ldr.size());
		ldr.loadData(buffer);
		svr.saveData(buffer);
	} else if(type == ResTypeId::sound) {
		SoundProxy proxy;
		EXPECT(proxy.legacyLoad(ldr, name));
		proxy.save(svr);
	}

	return {};
}

Pair<i64> convertResource(ResTypeId res_type, ZStr src_file_name, ZStr dst_file_name, Str name) {
	// TODO: errors
	auto source = fileLoader(src_file_name);
	if(!source) {
		print("Error while opening file for reading: '%'\n", src_file_name);
		return {0, 0};
	}

	auto target = fileSaver(dst_file_name);
	if(!target) {
		print("Error while opening file for writing: '%'\n", dst_file_name);
		return {source->size(), 0};
	}
	auto result = convertResource(res_type, *source, *target, name);
	if(!result) {
		print("Error while converting % '%' -> '%':\n", res_type, src_file_name, dst_file_name);
		result.error().print();
	}
	return {source->size(), target->size()};
}

template <ResTypeId res_type>
void convertDir(const char *src_dir, const char *dst_dir, const char *old_ext, const char *new_ext,
				bool detailed, const string &filter) {
	FilePath main_path = FilePath(src_dir).absolute().get();

	printf("Scanning...\n");
	auto file_names = findFiles(main_path, FindFileOpt::regular_file | FindFileOpt::recursive);
	makeSorted(file_names);
	int total_before = 0, total_after = 0;

	printf("Recreating directories...\n");
	for(auto &fname : file_names) {
		FilePath path = fname.path.relative(main_path);
		FilePath dir = FilePath(dst_dir) / path.parent();
		mkdirRecursive(dir).check();
	}

	if(!detailed) {
		printf("Converting");
		fflush(stdout);
	}

	for(int n = 0; n < file_names.size(); n++) {
		if(!detailed && n * 100 / file_names.size() > (n - 1) * 100 / file_names.size()) {
			printf(".");
			fflush(stdout);
		}
		FilePath full_path = file_names[n].path;
		if(((const string &)full_path).find(filter) == string::npos)
			continue;

		FilePath path = full_path.relative(main_path);
		string name = path.fileName();
		string lo_name = toLower(name);

		if(removeSuffix(lo_name, old_ext)) {
			name.resize(lo_name.size());

			FilePath new_path = FilePath(dst_dir) / path.parent() / (name + new_ext);
			FilePath parent = new_path.parent();

			double time = getTime();
			auto [src_size, dst_size] = convertResource(res_type, full_path, new_path, name);
			time = getTime() - time;
			if(detailed)
				printf("%40s  %6dKB -> %6dKB   %9.4f ms\n", name.c_str(), (int)(src_size / 1024),
					   (int)(dst_size / 1024), time * 1024.0);
			total_before += src_size;
			total_after += dst_size;
		}
	}

	if(!detailed)
		printf("\n");
	printf("Total: %6dKB -> %6dKB\n", total_before / 1024, total_after / 1024);
}

struct ResPath {
	const char *prefix;
	ResTypeId type;
};

static ResPath s_paths[] = {{"tiles/", ResTypeId::tile},
							{"sprites/", ResTypeId::sprite},
							{"campaigns/missions/core/", ResTypeId::map},
							{"campaigns/missions/tutorials/", ResTypeId::map},
							{"campaigns/missions/demo/", ResTypeId::map},
							{"campaigns/missions/random/", ResTypeId::map},
							{"campaigns/missions/special/", ResTypeId::map},
							{"campaigns/", ResTypeId::campaign},
							{"missions/", ResTypeId::map},
							{"sound/game/", ResTypeId::sound},
							{"gui/", ResTypeId::image},
							{"music/", ResTypeId::music},
							{"locale/", ResTypeId::vo},
							{"locale/", ResTypeId::locale},
							// Tutorial movies (tut2a-c.bik) ship under locale/missions/tutorial2/
							{"locale/", ResTypeId::movie},
							{"movie/", ResTypeId::movie},
							{"", ResTypeId::archive}};

class Archive {
  public:
	Archive(const char *file_name) {
		m_zip = zip_open(file_name, 0, 0);
		ASSERT(m_zip);
		m_file_count = zip_get_num_entries(m_zip, 0);
	}
	~Archive() { zip_close(m_zip); }
	Archive(const Archive &) = delete;
	void operator=(const Archive &) = delete;

	void readFile(int index, vector<char> &data) {
		DASSERT(index >= 0 && index < m_file_count);

		struct zip_stat stat;
		int ret = zip_stat_index(m_zip, index, 0, &stat);
		ASSERT(ret == 0);
		ASSERT(stat.size < 128 * 1024 * 1024); //TODO: safety check, increase if needed
		data.resize(stat.size);

		struct zip_file *file = zip_fopen_index(m_zip, index, 0);
		ASSERT(file);
		zip_fread(file, data.data(), data.size());
		zip_fclose(file);
	}

	int fileCount() const { return m_file_count; }

	vector<string> getNames() const {
		vector<string> out;
		for(int n = 0; n < m_file_count; n++) {
			const char *name = zip_get_name(m_zip, n, 0);
			ASSERT(name);
			out.push_back(name);
		}

		return out;
	}

  private:
	struct zip *m_zip;
	int m_file_count;
};

// gui/font/fnt_*.png, spin_*.png -> data/gui/font/ (lower case), copied as they are
static bool isRetailFontFile(Str path) {
	string lo = toLower(path);
	for(auto &c : lo)
		if(c == '\\')
			c = '/';
	return (lo.find("gui/font/fnt_") != string::npos || lo.find("gui/font/spin_") != string::npos) &&
		   lo.ends_with(".png");
}

static void saveRetailFontFile(Str path, CSpan<char> data) {
	string lo = toLower(path);
	for(auto &c : lo)
		if(c == '\\')
			c = '/';
	string dst = "data/gui/font/" + lo.substr(lo.rfind('/') + 1);
	mkdirRecursive("data/gui/font").check();
	saveFile(dst, data).check();
	printf("%s\n", dst.c_str());
}

// gui/back/{win,fail,death}screen*.jpg -> data/gui/back/ (lower case): the end screens of
// End Mission (Win / Fail / Death Screen), loaded at runtime with fwk::Image
static bool isRetailEndScreenFile(Str path) {
	string lo = toLower(path);
	for(auto &c : lo)
		if(c == '\\')
			c = '/';
	auto slash = lo.rfind('/');
	string file = slash == string::npos ? lo : lo.substr(slash + 1);
	return lo.find("gui/back/") != string::npos && lo.ends_with(".jpg") &&
		   (file.starts_with("winscreen") || file.starts_with("failscreen") ||
			file.starts_with("deathscreen"));
}

static void saveRetailEndScreenFile(Str path, CSpan<char> data) {
	string lo = toLower(path);
	for(auto &c : lo)
		if(c == '\\')
			c = '/';
	string dst = "data/gui/back/" + lo.substr(lo.rfind('/') + 1);
	mkdirRecursive("data/gui/back").check();
	saveFile(dst, data).check();
	printf("%s\n", dst.c_str());
}

// gui/misc/wallpaper.jpg -> data/gui/misc/wallpaper.jpg: def_style.cfg misc_wallpaper, shown
// darkened through the list area of the save / load screen
static bool isRetailWallpaperFile(Str path) {
	string lo = toLower(path);
	for(auto &c : lo)
		if(c == '\\')
			c = '/';
	return lo.ends_with("gui/misc/wallpaper.jpg");
}

static void saveRetailWallpaperFile(CSpan<char> data) {
	mkdirRecursive("data/gui/misc").check();
	saveFile("data/gui/misc/wallpaper.jpg", data).check();
	printf("data/gui/misc/wallpaper.jpg\n");
}

void convertAll(const char *fot_path, const string &filter) {
	FilePath core_path = (FilePath(fot_path) / "core").absolute().get();

	printf("FOT core: %s\n", core_path.c_str());

	printf("Scanning...\n");
	auto all_files = findFiles(core_path, FindFileOpt::regular_file | FindFileOpt::recursive);
	std::sort(begin(all_files), end(all_files));
	printf("Found: %d files\n", (int)all_files.size());

	// Retail hotkey table (read at runtime by sys/retail_keys.cpp)
	if(auto keys_cfg = loadFile(core_path / "keys.cfg")) {
		mkdirRecursive("data").check();
		saveFile("data/keys.cfg", *keys_cfg).check();
		printf("keys.cfg\n");
	}

	std::map<string, string> files[arraySize(s_paths)];
	bool only_archives = 0;
	unsigned long long bytes = 0;
	string lo_filter = toLower(filter);

	for(int n = 0; n < all_files.size(); n++) {
		for(int t = 0; t < arraySize(s_paths); t++) {
			if(only_archives && s_paths[t].type != ResTypeId::archive)
				continue;

			string name = all_files[n].path.relative(core_path);
			string orig_name = name;
			string lo_name = toLower(name);

			if(!lo_filter.empty() && lo_name.find(lo_filter) == string::npos)
				continue;

			if(removePrefix(lo_name, s_paths[t].prefix)) {
				name = name.substr(name.size() - lo_name.size());
				lo_name = toLower(name);
				if(removeSuffix(lo_name, s_old_suffix[s_paths[t].type])) {
					name.resize(lo_name.size());
					files[t][name] = orig_name;
					break;
				}
			}
		}
	}

	printf("Converting plain files...\n");
	for(int t = 0; t < arraySize(s_paths); t++) {
		ResTypeId type = s_paths[t].type;
		if(type == ResTypeId::archive)
			continue;

		FilePath target_dir = s_new_path[type];
		FilePath src_main_path = core_path / s_paths[t].prefix;

		for(auto it = files[t].begin(); it != files[t].end(); ++it) {
			FilePath dir = target_dir / FilePath(it->first).parent();
			mkdirRecursive(dir).check();
		}

		for(auto it = files[t].begin(); it != files[t].end(); ++it) {
			auto src_path = format("%/%", core_path, it->second);
			auto dst_path = string(s_new_path[type]) + it->first + s_new_suffix[type];
			auto [src_size, dst_size] = convertResource(type, src_path, dst_path, src_path);

			if(type != ResTypeId::tile || bytes > 1024 * 1024) {
				if(type == ResTypeId::tile) {
					printf(".");
					fflush(stdout);
				} else {
					printf("%s\n", it->first.c_str());
				}
				bytes = 0;
			} else {
				bytes += src_size;
			}
		}
	}

	printf("Converting archives...\n");
	for(int t = 0; t < arraySize(s_paths); t++) {
		ResTypeId type = s_paths[t].type;
		if(type != ResTypeId::archive)
			continue;

		FilePath src_path = core_path / s_paths[t].prefix;
		for(auto it = files[t].begin(); it != files[t].end(); ++it) {
			char archive_path[512];
			snprintf(archive_path, sizeof(archive_path), "%s/%s%s", src_path.c_str(),
					 it->first.c_str(), s_old_suffix[type]);

			Archive archive(archive_path);
			printf("Archive %s: %d\n", it->first.c_str(), archive.fileCount());

			vector<string> names = archive.getNames();
			for(int n = 0; n < (int)names.size(); n++) {
				// Retail bitmap fonts (def_style.cfg font_*), read at runtime by ResManager::getFont
				if(isRetailFontFile(names[n])) {
					vector<char> data;
					archive.readFile(n, data);
					saveRetailFontFile(names[n], data);
					continue;
				}
				if(isRetailWallpaperFile(names[n])) {
					vector<char> data;
					archive.readFile(n, data);
					saveRetailWallpaperFile(data);
					continue;
				}
				if(isRetailEndScreenFile(names[n])) {
					vector<char> data;
					archive.readFile(n, data);
					saveRetailEndScreenFile(names[n], data);
					continue;
				}
				string name;
				int tindex = -1;

				for(int t = 0; t < arraySize(s_paths); t++) {
					name = names[n];
					string lo_name = toLower(name);
					if(removePrefix(lo_name, s_paths[t].prefix)) {
						name = name.substr(name.size() - lo_name.size());
						lo_name = toLower(name);
						if(removeSuffix(lo_name, s_old_suffix[s_paths[t].type])) {
							name.resize(lo_name.size());
							tindex = t;
							break;
						}
					}
				}

				if(tindex == -1 || files[tindex].find(name) != files[tindex].end())
					continue;
				ResTypeId type = s_paths[tindex].type;

				vector<char> data;
				archive.readFile(n, data);

				char dst_path[512];
				snprintf(dst_path, sizeof(dst_path), "%s%s%s", s_new_path[type], name.c_str(),
						 s_new_suffix[type]);

				FilePath dir = FilePath(dst_path).parent();
				mkdirRecursive(dir).check();

				auto ldr = memoryLoader(data);
				auto svr = std::move(fileSaver(dst_path).get());

				if((type != ResTypeId::tile && type != ResTypeId::sound) || bytes > 1024 * 1024) {
					if(type == ResTypeId::tile || type == ResTypeId::sound) {
						printf(".");
						fflush(stdout);
					} else {
						printf("%s\n", name.c_str());
					}
					bytes = 0;
				} else
					bytes += ldr.size();
				auto result = convertResource(type, ldr, svr, name);
				if(!result)
					result.error().print();
			}

			printf("\n");
		}
	}

	// Loose retail font files (core/gui/font/fnt_Lite.PNG is patched in 1.27) override the archives
	for(auto &file : all_files) {
		string rel = file.path.relative(core_path);
		if(isRetailFontFile(rel))
			if(auto data = loadFile(file.path))
				saveRetailFontFile(rel, *data);
	}

	printf("\nDone.\n");
}

int main(int argc, char **argv) {
	string command, path, filter;
	int jobs = 0;

	for(int n = 1; n < argc; n++) {
		if(strcmp(argv[n], "-f") == 0 && n + 1 < argc) {
			ASSERT(filter.empty());
			filter = argv[++n];
		} else if(strcmp(argv[n], "-p") == 0 && n + 1 < argc) {
			ASSERT(path.empty());
			path = argv[++n];
		} else {
			ASSERT(command.empty());
			command = argv[n];
		}
	}

#ifdef _WIN32
	if(argc == 1) {
		path = locateFT();

		if(path.empty()) {
			printf("Cannot find Fallout Tactics installation. Please install FT and then rerun "
				   "this program.\n");
			return 0;
		}

		printf("Found FT installed in: %s\n", path.c_str());
		command = "all";
	}
#endif

	if(command == "tiles") {
		if(path.empty())
			path = "refs/tiles/";
		convertDir<ResTypeId::tile>(path.c_str(), "data/tiles", ".til", ".tile", 0, filter);
	} else if(command == "maps") {
		if(path.empty())
			path = "refs/maps/";
		convertDir<ResTypeId::map>(path.c_str(), "data/maps/", ".mis", ".xml", 1, filter);
	} else if(command == "campaign") {
		// World-map cells and terrain only (data/campaign/), from an unpacked bos.cam
		if(path.empty())
			path = "refs/campaigns/bos.cam";
		auto raw = loadFile(path);
		if(!raw) {
			raw.error().print();
			return 1;
		}
		if(auto ret = convertCampaignData(*raw); !ret) {
			ret.error().print();
			return 1;
		}
		printf("data/campaign/world_cells.txt, data/campaign/world_terrain.png\n");
	} else if(command == "sprites") {
		if(path.empty())
			path = "refs/sprites/";
		convertDir<ResTypeId::sprite>(path.c_str(), "data/sprites/", ".spr", ".sprite", 1, filter);
	} else if(command == "sounds") {
		if(path.empty())
			path = "refs/sound/game/";
		convertDir<ResTypeId::sound>(path.c_str(), "data/sounds/", ".wav", ".wav", 1, filter);
	} else if(command == "locale") {
		if(path.empty())
			path = "refs/locale/";
		convertDir<ResTypeId::locale>(path.c_str(), "data/locale/", ".txt", ".txt", 1, filter);
	}

	else if(command == "all") {
		if(path.empty())
			path = "refs/";
		if(!verifyFTPath(path)) {
#ifdef _WIN32
			MessageBox(0, L"Invalid path specified!", L"Error", MB_OK);
#endif
			printf("Invalid path specified\n");
			return 0;
		}
		convertAll(path.c_str(), filter);

#ifdef _WIN32
		MessageBox(0, L"All done!", L"Message", MB_OK);
#endif
	} else {
		if(!command.empty())
			printf("Unknown command: %s\n", command.c_str());

		printf(
			"Usage:\n%s [options] tiles|sprites|maps|all\n\n"
			"tiles:       converting tiles in .til format from refs/tiles/ directory\n"
			"sprites:     converting sprites in .spr format from refs/sprites/ directory\n"
			"maps:        converting maps in .mis format from refs/maps directory\n"
			"sounds:      copying    sounds in .wav format from refs/sound/game directory\n"
			"campaign:    world-map cells and terrain (data/campaign/) from an unpacked bos.cam (-p)\n"
			"all:         converting everyting (also from .bos files), path has to be specified\n\n"
			"Options:\n"
			"-f filter    Converting only those files that match given filter\n"
			"-p path      Specify different path\n"
			"\n",
			argv[0]);
		return 0;
	}

	return 0;
}
