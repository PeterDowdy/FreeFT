// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"

// Retail Fallout Tactics 1.27 light model used by the rules (hit chance, sneak): the light
// level at a unit, BOS.exe 0x4f2e40 (cached per frame at entity+0x15f by 0x5e0ce0).
//
// 1. Time of day (0x4f2770, run by the world at map start 0x4f2c10 and every 120 frames
//    0x4f24e0 with a fade): from the clock (ms since 1 Jan 2197 06:29) it picks an ambient
//    colour C (world+0x6d) and a "sun" colour k * C (world+0x61):
//    - day length D = 16 - |6 - month| hours (month 1..12), sunrise (24 - D) / 2 - 0.5,
//      sunset (24 + D) / 2 - 0.5 (0x6ad7b0 / 0x6ad820); day while both minute counts > 0;
//      dawn = the first 25 minutes after sunrise, dusk = the last 45 before sunset + 1 h;
//    - C = dawn (124, 124, 115) / 255, dusk (134, 115, 70) / 255, night (55, 60, 96) / 255
//      x (1 + moon / 11), day (250, 250, 250) / 255; x 0.7 when "cloudy" (flag 0x80);
//    - moon = trunc(|day % 29 - 14| * 2 / 7 + 0.5) (0..4), day = clock days (+1 after noon);
//    - weather w = (month * year * day of month) % 7: w 5, 6 -> cloudy at hours divisible by
//      2, 3 or 5; w 3 -> flag 0x100; w 1 -> 0x200 after 20:00; w 2 -> 0x200 before 07:00;
//    - k = 0.5 + 0.1 (4 - moon) at night, else 0.65 with flags 0x80 / 0x300, else 0.45.
//    A map with a start hour (world+0x62f / +0x630, the .mis bytes after the triggers) moves
//    the clock forward to that hour when it loads; hour < 0 turns the colours off (C = 0).
// 2. Light at an entity (0x4f2e40): a tile trace toward the sun (world+0x79 x 60) decides
//    shadow; colour = C in the open, (C + 2 k C) / 3 in shadow; plus every enabled Light
//    entity (world list +0x627, 0x4f22c0) whose radius contains the point: Color1 x (1 - d^2 /
//    r^2) x the intensity letter (1 - (c - 'a') * 0.04), Color2 blend, arc and height bounds
//    (0x59cc50); L = clamp(0.5 * (r + g + b), 0, 1).
// MEASURED (FINDINGS R4.3 / R3.5, every cell reproduced): night 0.527 on 3 Jan 2197 (moon 3),
// R3.5's 4 Jun 23:32 0.451 (moon 1), dawn 06:21 0.712, dusk 17:21 0.625, b04's lamp 1.0, the
// m10 barrel (fire falloff light r 12) 0.962 / 0.840.
namespace game {

// One retail Light entity (class "Light", ESH fields; 0x59c1c0 serialiser defaults)
struct RetailPointLight {
	float3 pos;				  // FreeFT world units
	float radius = 8.0f;	  // "Radius (meters)" (default 2 retail units) x 4
	float3 color1;			  // "Color1"
	float3 color2;			  // "Color2", blended when "Use Color2"
	// Color1 / Color2 absent from the ESH: the white global 0x8bde98 (1, 1, 1, set at 0x6cc760),
	// copied by the constructor 0x59bf29 / 0x59bfa2 and the serialiser 0x59c258 / 0x59c2e1
	bool use_color2 = false;
	string intensity;		  // "Intensity string (a-z)"
	int rate_ms = 66;		  // "Rate of change (ms)", at least 66
	bool repeating = true;	  // "Repeating light intenstity"
	int intensity_pos = 0;	  // "IntensityPos": index of the first letter (+0x219)
	bool on = true;			  // "On/Off switch" (+0x1d5); "Set Object Script State" on the
							  // light's tag sets it (ActionObjectScriptState 0x682fc0 ->
							  // vfunc 0x7d4 = 0x59d430)
	string tag;				  // entity tag, for the trigger action
	bool night_only = false;  // "Night Only": lit at night / dawn / dusk when switched off
	bool use_arc = false;	  // "Use Arc" / "Arc (degrees)": cone around arc_dir
	int arc = 360;
	float3 arc_dir;			  // third row of the entity frame (FreeFT axes)
	float high_bound = 0.0f;  // "High Bound" / "Low Bound" (x 4), 0 = none
	float low_bound = 0.0f;

	void load(CXmlNode);
	void save(XmlNode) const;
	// Colour added at `pos` (0x59cc50), `time` in seconds animates the intensity string
	float3 colorAt(const float3 &pos, double time) const;
	// Letter index after `time` s (Think 0x59cb40: +1 every rate ms; at the end a repeating
	// string wraps, any other light is removed from the world: vfunc 0x28 = 0x59c7c0 takes it
	// off the light list (0x4f1fa0) and deletes it). none: the light is gone.
	Maybe<int> intensityIndex(double time) const;
};

// Per-map data exported by the converter as <retail_lighting>
struct RetailMapLighting {
	bool valid = false;
	bool has_start_hour = false; // world+0x62f
	int start_hour = 0;			 // world+0x630; < 0: no time-of-day colours
	float3 sun_dir = float3(-0.181237f, -0.966595f, -0.181237f); // world+0x79, FreeFT axes
	vector<RetailPointLight> lights;

	void load(CXmlNode);
	void save(XmlNode) const;
	bool noDaylight() const { return has_start_hour && start_hour < 0; }
};

// Retail clock: game time in ms since 1 Jan 2197 06:29 (BOS.exe game+0x48 x 3)
constexpr i64 retail_ms_per_day = 86400000;
constexpr i64 retail_clock_start_minutes = 6 * 60 + 29;
// campaign_days is 1-based (1 = 1 Jan 2197); hours / minutes of that day
i64 retailClockMs(int campaign_days, int hours, int minutes);

// How the clock runs in a mission. The world clock (world+0x2fb, i64) is in raw units: every
// calendar read multiplies it by 3 (0x6ad6a0 flag 1 -> 0x6adb60), and hours are added as
// h x 3600000 / 3 (0x6adba0). So game time runs 3x faster than world time.
// - Real time (world+0x427 == 0, 0x4fc10b..0x4fc15d): each 0.07 s frame (world+0x2c1) adds
//   trunc(1000 x (t - t_prev)) raw, i.e. 1000 raw per world second = 3 game s per second.
// - Turn-based (world+0x427 1 / 2): the per-frame add is skipped. Each time the turn passes to
//   the next group (0x5074ee ITB / 0x507820 squad TB, after any skipped groups) the clock gets
//   trunc(7.0 / groups x 1000) raw (world+0x2c5 = 7 s per round): 21 game s per full round.
constexpr i64 retail_clock_calendar_scale = 3;
constexpr float retail_tb_round_seconds = 7.0f; // world+0x2c5
inline i64 retailTurnPassClockRaw(int groups) {
	return groups > 0 ? i64(retail_tb_round_seconds / float(groups) * 1000.0f) : 0;
}

struct RetailClockDate {
	i64 raw_days = 0; // whole days of the raw clock (no 06:29 offset)
	int year = 2197, month = 1, day = 1; // calendar (month and day 1-based)
	int hour = 0, minute = 0;
};
RetailClockDate retailClockDate(i64 clock_ms);

// 0x4f2770 flags
enum RetailTodFlag : int {
	retail_tod_night = 0x01,
	retail_tod_dawn = 0x20,
	retail_tod_dusk = 0x40,
	retail_tod_cloudy = 0x80,
	retail_tod_weather1 = 0x100,
	retail_tod_weather2 = 0x200,
};

struct RetailTimeOfDay {
	int flags = 0;
	int moon = 0;		// 0..4
	float3 ambient;		// world+0x6d (C)
	float sun_factor = 0.45f; // world+0x61 = k * C
	bool isDay() const { return !(flags & retail_tod_night); }
	// "Night Only" lights burn at night, dawn and dusk (world+0x43f & 0x61)
	bool lampsOn() const { return flags & (retail_tod_night | retail_tod_dawn | retail_tod_dusk); }
};

// Minutes since sunrise / until sunset + 1 h (0x6ad7b0 / 0x6ad820)
int retailMinutesSinceSunrise(const RetailClockDate &);
int retailMinutesToSunsetEnd(const RetailClockDate &);
RetailTimeOfDay retailTimeOfDay(i64 clock_ms, bool no_daylight = false);

// 0x4f2c80: the clock moved forward to `hour` (+24 h if it is past it), minutes kept
i64 retailClockAtHour(i64 clock_ms, int hour);

// Multiplayer clock (0x4f2c10): it starts at 0 (1 Jan 2197 06:29) and moves to the game's hour
// (time-of-day option, world+0x7a9 -> 0x4f4ed2, or the map's start hour)
inline i64 retailMpClock(int hour) { return retailClockAtHour(0, hour); }

// The MP world clock while a game runs (mp12): the same world tick as SP (0x4fc10b), with no
// MP check. Real time adds trunc(1000 x world seconds) raw (3 game s per second); a TB turn
// pass adds trunc(7 / groups x 1000) raw (0x5074ee / 0x507820). clock_ms is calendar ms.
struct RetailMpClock {
	i64 clock_ms = 0;
	double frac = 0.0;
	void start(int hour) {
		clock_ms = retailMpClock(hour);
		frac = 0.0;
	}
	void realTime(double time_diff) {
		if(time_diff <= 0.0)
			return;
		frac += time_diff * 1000.0;
		i64 whole = i64(frac);
		frac -= double(whole);
		clock_ms += whole * retail_clock_calendar_scale;
	}
	void turnPass(int groups) {
		clock_ms += retailTurnPassClockRaw(groups) * retail_clock_calendar_scale;
	}
	int hour() const { return retailClockDate(clock_ms).hour; }
};

// L = clamp(0.5 * (r + g + b)) of the ambient (shadowed or not) plus the point lights
float retailLightLevel(const RetailTimeOfDay &, bool in_shadow, const float3 &point_lights);

// The world's current colours (world+0x43f flags, +0x6d ambient C, +0x61 sun S). The map start
// (0x4f2dc0) sets them to the time of day at once; then every 120 frames (world+0x2eb % 120,
// 0x4fc26b; 8.4 s of world time) 0x4f24e0 takes the time of day of the clock as the target:
// the flags at once, and each colour moves toward its target by at most
// max(0.8, 1.5 x (r + g + b)) x 0.01 (its own current sum; a straight step in RGB, snapping
// when the target is closer).
constexpr int retail_light_update_frames = 120;
constexpr double retail_light_update_seconds = 120 * 0.07;
struct RetailLightState {
	bool valid = false;
	int flags = 0;
	float3 ambient, sun;
	bool lampsOn() const { return flags & (retail_tod_night | retail_tod_dawn | retail_tod_dusk); }
};
void retailLightSet(RetailLightState &, const RetailTimeOfDay &);
void retailLightFadeStep(RetailLightState &, const RetailTimeOfDay &target);
float retailLightLevel(const RetailLightState &, bool in_shadow, const float3 &point_lights);

// Light level at `pos` (FreeFT units, the unit's origin) with the given clock; `world` traces
// the shadow toward the sun (tiles only; null: no shadow test). `ignore` is skipped.
class World;
class Entity;
float retailLightAt(const World *world, const RetailMapLighting &, i64 clock_ms,
					const float3 &pos, double time);
// Same with the world's faded colours instead of the time of day of a clock
float retailLightAt(const World *world, const RetailMapLighting &, const RetailLightState &,
					const float3 &pos, double time);
// At an entity's origin (feet, bounding box centre; 0x5e0ce0) on `world`'s map; the clock
// defaults to the world's (MP) or 06:29 of day 1
float retailLightAt(const World &world, const Entity &entity, Maybe<i64> clock_ms = none);

}
