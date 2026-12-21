// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "freeft_pch.h"

using namespace fwk;

#define FATAL FWK_FATAL

inline constexpr float big_epsilon = 0.0001f;

inline Ray3F negate(const Ray3F &rhs) { return {rhs.origin(), -rhs.dir()}; }

inline float isectDist(const Ray3F &ray, const Box<float3> &box) {
	return ray.isectParam(box).closest();
}

inline float isectDist(const Segment3<float> &segment, const Box<float3> &box) {
	return segment.isectParam(box).closest() * segment.length();
}

template <class T1, class T2> bool operator==(const shared_ptr<T1> &lhs, const T2 *rhs) {
	return lhs.get() == rhs;
}
template <class T1, class T2> bool operator==(const T1 *lhs, const shared_ptr<T2> &rhs) {
	return lhs == rhs.get();
}

template <class T, class TRange, class T1 = RangeBase<TRange>, EnableIf<!is_same<T, T1>>...>
inline bool isOneOf(const T &value, const TRange &range) {
	return anyOf(range, [&](const auto &v) { return value == v; });
}

float distance(const Box<float3> &a, const Box<float3> &b);
float distanceSq(const FRect &a, const FRect &b);
bool areAdjacent(const IRect &a, const IRect &b);
bool areOverlapping(const IBox &a, const IBox &b);
bool areOverlapping(const FBox &a, const FBox &b);
bool areOverlapping(const IRect &a, const IRect &b);
bool areOverlapping(const FRect &a, const FRect &b);

string32 toUTF32Checked(Str);
string toUTF8Checked(const string32 &);

// These can be used to look for wrong uses of min & max on vectors
//template <class T, class X = EnableIfVector<T, T>> T max(T a, T b) { static_assert(sizeof(T) == 0, ""); return a; }
//template <class T, class X = EnableIfVector<T, T>> T min(T a, T b) { static_assert(sizeof(T) == 0, ""); return b; }

// TODO: validation of data from files / net / etc.
// TODO: serialization of enum should automatically verify the enum
template <class T, EnableIfEnum<T>...> bool validEnum(T value) {
	return (int)value >= 0 && (int)value < count<T>;
}

// TODO: remove this mapping
using Color = IColor;

inline Color swapBR(Color col) {
	swap(col.b, col.r);
	return col;
}

inline int2 round(const float2 &v) { return int2(v.x + 0.5f, v.y + 0.5f); }
inline int3 round(const float3 &v) { return int3(v.x + 0.5f, v.y + 0.5f, v.z + 0.5f); }

// TODO: why epsilons? why not simply use ceil?
inline int2 ceil(const float2 &v) {
	return int2(v.x + (1.0f - big_epsilon), v.y + (1.0f - big_epsilon));
}
inline int3 ceil(const float3 &v) {
	return int3(v.x + (1.0f - big_epsilon), v.y + (1.0f - big_epsilon), v.z + (1.0f - big_epsilon));
}

const Box<float3> rotateY(const Box<float3> &box, const float3 &origin, float angle);

void encodeInt(MemoryStream &sr, int value);
int decodeInt(MemoryStream &sr);

void saveString(FileStream &, Str);
Ex<string> loadString(FileStream &);

struct MoveVector {
	MoveVector(const int2 &start, const int2 &end);
	MoveVector();

	int2 vec;
	int dx, dy, ddiag;
};

// TODO: support for overlapping boxes
template <class Type3> int drawingOrder(const Box<Type3> &a, const Box<Type3> &b) {
	// DASSERT(!areOverlapping(box, box));

	int y_ret = a.ey() <= b.y() ? -1 : b.ey() <= a.y() ? 1 : 0;
	if(y_ret)
		return y_ret;

	int x_ret = a.ex() <= b.x() ? -1 : b.ex() <= a.x() ? 1 : 0;
	if(x_ret)
		return x_ret;

	int z_ret = a.ez() <= b.z() ? -1 : b.ez() <= a.z() ? 1 : 0;
	return z_ret;
}

float2 worldToScreen(const float3 &pos);
int2 worldToScreen(const int3 &pos);

float2 screenToWorld(const float2 &pos);
int2 screenToWorld(const int2 &pos);

Ray3F screenRay(const int2 &screen_pos);
float3 project(const float3 &point, const Plane3F &plane);

template <class Type3> const Box<decltype(Type3().xy())> worldToScreen(const Box<Type3> &bbox) {
	typedef decltype(Type3().xy()) Type2;
	Type2 corners[4] = {worldToScreen(Type3(bbox.ex(), bbox.y(), bbox.z())),
						worldToScreen(Type3(bbox.x(), bbox.y(), bbox.ez())),
						worldToScreen(Type3(bbox.ex(), bbox.y(), bbox.ez())),
						worldToScreen(Type3(bbox.x(), bbox.ey(), bbox.z()))};

	return {corners[1].x, corners[3].y, corners[0].x, corners[2].y};
}

inline float2 worldToScreen(const float2 &pos) { return worldToScreen(float3(pos.x, 0.0f, pos.y)); }

// Plane3F touches the sphere which encloses the box
vector<float3> genPointsOnPlane(const FBox &box, const float3 &dir, int density, bool outside);
vector<float3> genPoints(const FBox &bbox, int density);

void findPerpendicular(const float3 &v1, float3 &v2, float3 &v3);
float3 perturbVector(const float3 &vec, float rand1, float rand2, float strength);

// TODO: use one from libfwk
struct IntervalF {
	IntervalF(float value) : min(value), max(value) {}
	IntervalF(float min, float max) : min(min), max(max) {}
	IntervalF() {}

	IntervalF operator+(const IntervalF &rhs) const {
		return IntervalF(min + rhs.min, max + rhs.max);
	}
	IntervalF operator-(const IntervalF &rhs) const {
		return IntervalF(min - rhs.max, max - rhs.min);
	}
	IntervalF operator*(const IntervalF &rhs) const;
	IntervalF operator*(float) const;
	IntervalF operator/(float val) const { return operator*(1.0f / val); }

	bool isValid() const { return min <= max; }

	float min, max;
};

IntervalF abs(const IntervalF &);
IntervalF floor(const IntervalF &);
IntervalF min(const IntervalF &, const IntervalF &);
IntervalF max(const IntervalF &, const IntervalF &);

float intersection(const IntervalF idir[3], const IntervalF origin[3], const Box<float3> &box);

bool isInsideFrustum(const float3 &eye_pos, const float3 &eye_dir, float min_dot,
					 const Box<float3> &box);

class SceneRenderer;

// TODO: replace shared_ptr with Dynamic

namespace game {
class Tile;
class Sprite;
class Entity;
class TileMap;
class EntityMap;
class World;
class Actor;
class Character;
class Inventory;
class ActorInventory;
class PlayableCharacter;
class GameMode;
class GameModeServer;
class GameModeClient;
class WorldViewer;
class EntityRef;
class PCController;
class Order;

struct Item;
struct Weapon;

using PSprite = shared_ptr<Sprite>;
using PWorld = shared_ptr<World>;
using PCharacter = shared_ptr<Character>;
using PPlayableCharacter = shared_ptr<PlayableCharacter>;
using PPCController = shared_ptr<PCController>;

using PGameMode = Dynamic<GameMode>;
using PEntity = Dynamic<Entity>;
using POrder = Dynamic<Order>;
}

namespace net {
class Client;
class Server;
class TempPacket;
using PClient = Dynamic<Client>;
using PServer = Dynamic<Server>;
}

namespace audio {
class Playback;
using PPlayback = shared_ptr<Playback>;
}

namespace io {
class Controller;
using PController = Dynamic<Controller>;
}

namespace ui {
class Window;
class Button;
class ImageButton;
class FileDialog;
class MessageBox;
class EditBox;
using PWindow = shared_ptr<Window>;
using PButton = shared_ptr<Button>;
using PImageButton = shared_ptr<ImageButton>;
using PFileDialog = shared_ptr<FileDialog>;
using PMessageBox = shared_ptr<MessageBox>;
};

// Implemented in ResManager
namespace res {
PVImageView getTexture(Str, bool fix_transparent = false);
PVImageView getGuiTexture(Str, bool fix_transparent = false);
const Font &getFont(Str);
// Retail bitmap fonts in use: text drawn at native size (callers drop their TTF down-scaling).
bool retailFonts();
// `ttf_scale` when FreeFT's TTF fallback fonts are in use, 1 with the retail bitmap fonts.
float textScale(float ttf_scale);
const game::Tile &getTile(Str);
// ui27: Font::draw with retail's placement of one line of text in a box (the style's draw-text
// 0x731bc0): centred x = box x + (box w - text w) / 2, right x = box ex - text w, centred y =
// box y + (box h - text h) / 2, bottom y = box ey - text h, C division (truncates towards zero;
// fwk rounds half up). The text width is the pen advance (retail 0x77fcb0: the glyph advances,
// not the last glyph's ink: fnt_monitor_outline's glyphs overlap, so its ink is 1 px wider),
// the height the font's glyph box. Left / top text and several lines go to Font::draw as they
// are. FreeFT draws all its text through this.
FRect drawText(const Font &, Canvas2D &, const FRect &, const FontStyle &, Str text_utf8);
FRect drawText(const Font &, Canvas2D &, const float2 &, const FontStyle &, Str text_utf8);
FRect drawText(const Font &, Canvas2D &, const FRect &, const FontStyle &, const string32 &);
FRect drawText(const Font &, Canvas2D &, const float2 &, const FontStyle &, const string32 &);
// The pen origin drawText uses (for tests): box, text advance width, glyph box (evalExtents)
float2 retailTextOrigin(const FRect &box, int advance_w, const IRect &extents, HAlign, VAlign);
// The pen advance of one line (glyph x_advance + kerning; missing glyphs as fwk: the space)
int textAdvance(const Font &, Str text_utf8);
int textAdvance(const FontCore &, Str text_utf8);
// Retail centring of a text_w wide text in (box_x, box_w): box_x + (box_w - text_w) / 2,
// truncated towards zero (box_w 0: centred on box_x)
float retailCentre(float box_x, float box_w, float text_w);
}

struct TupleParser;

struct GfxDevice;
