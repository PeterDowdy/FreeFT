// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/retail_light.h"


namespace game {

namespace {
	float3 byteColor(int r, int g, int b) {
		// BOS.exe 0x4f2985..0x4f29d3: packed bytes x 1/255 (0x7fd78c)
		return float3(float(r), float(g), float(b)) * (1.0f / 255.0f);
	}
	// Static colours set at startup (0x4f1e90..0x4f1f38)
	const float3 s_dawn_color = byteColor(124, 124, 115);  // 0x8bc4f0
	const float3 s_dusk_color = byteColor(134, 115, 70);   // 0x8bc4ec
	const float3 s_night_color = byteColor(55, 60, 96);	   // 0x8bc4f4
	const float3 s_day_color = byteColor(250, 250, 250);   // 0x8bc500

	// 0x82cbf0: 365-day years, February 28 days
	const int s_month_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

	float dayLength(const RetailClockDate &date) {
		// 0x6ad7b0: 12.5 h when the year field is <= 0 (never in a campaign), else
		// 16 - |6 - month|
		return date.year > 0 ? 16.0f - float(std::abs(6 - date.month)) : 12.5f;
	}
}

void RetailPointLight::load(CXmlNode node) {
	pos = node.tryAttrib<float3>("pos", pos);
	radius = node.tryAttrib<float>("radius", radius);
	color1 = node.tryAttrib<float3>("color1", color1);
	color2 = node.tryAttrib<float3>("color2", color2);
	use_color2 = node.tryAttrib<int>("use_color2", 0) != 0;
	intensity = string(node.tryAttrib("intensity", ""));
	intensity_pos = std::max(0, node.tryAttrib<int>("intensity_pos", 0));
	tag = string(node.tryAttrib("tag", ""));
	rate_ms = std::max(66, node.tryAttrib<int>("rate", rate_ms));
	repeating = node.tryAttrib<int>("repeating", 1) != 0;
	on = node.tryAttrib<int>("on", 1) != 0;
	night_only = node.tryAttrib<int>("night_only", 0) != 0;
	use_arc = node.tryAttrib<int>("use_arc", 0) != 0;
	arc = node.tryAttrib<int>("arc", arc);
	arc_dir = node.tryAttrib<float3>("arc_dir", arc_dir);
	high_bound = node.tryAttrib<float>("high", 0.0f);
	low_bound = node.tryAttrib<float>("low", 0.0f);
}

void RetailPointLight::save(XmlNode node) const {
	node.addAttrib("pos", pos);
	node.addAttrib("radius", radius);
	node.addAttrib("color1", color1);
	if(use_color2) {
		node.addAttrib("use_color2", 1);
		node.addAttrib("color2", color2);
	}
	if(!intensity.empty()) {
		node.addAttrib("intensity", node.own(intensity));
		node.addAttrib("rate", rate_ms);
		if(!repeating)
			node.addAttrib("repeating", 0);
		if(intensity_pos > 0)
			node.addAttrib("intensity_pos", intensity_pos);
	}
	if(!tag.empty())
		node.addAttrib("tag", node.own(tag));
	if(!on)
		node.addAttrib("on", 0);
	if(night_only)
		node.addAttrib("night_only", 1);
	if(use_arc) {
		node.addAttrib("use_arc", 1);
		node.addAttrib("arc", arc);
		node.addAttrib("arc_dir", arc_dir);
	}
	if(high_bound > 0.0f)
		node.addAttrib("high", high_bound);
	if(low_bound > 0.0f)
		node.addAttrib("low", low_bound);
}

float3 RetailPointLight::colorAt(const float3 &p, double time) const {
	// 0x59cc50 (Light vtable +0): this = the light, arguments (point, squared distance)
	float3 delta = p - pos;
	float d2 = dot(delta, delta);
	if(!(d2 <= radius * radius))
		return float3();
	// High / Low Bound (+0x202 / +0x206): the point must lie within [y - low, y + high]
	if(high_bound > 0.0f && pos.y + high_bound < p.y)
		return float3();
	if(low_bound > 0.0f && pos.y - low_bound > p.y)
		return float3();
	if(use_arc) {
		// angle between the light's facing (frame row 3) and the direction to the point
		float len = std::sqrt(d2), flen = length(arc_dir);
		float c = len > 0.0f && flen > 0.0f ? dot(delta, arc_dir) / (len * flen) : 0.0f;
		float angle = c < -1.0f || c >= 1.0f ? 0.0f : std::acos(c) * (180.0f / 3.14159265f);
		if(float(arc) * 0.5f < angle)
			return float3();
	}
	float f = 1.0f - d2 / (radius * radius);
	float3 color = use_color2 ? color2 + (color1 - color2) * f : color1;
	if(!intensity.empty()) {
		// Factor 1 - (c - 'a') * 0.04 (0x80c194)
		auto idx = intensityIndex(time);
		if(!idx)
			return float3();
		color *= 1.0f - float(int((unsigned char)intensity[*idx]) - 'a') * 0.04f;
	}
	return color * f;
}

Maybe<int> RetailPointLight::intensityIndex(double time) const {
	int len = int(intensity.size());
	if(len == 0)
		return 0;
	i64 step = i64(std::max(0.0, time) * 1000.0) / std::max(66, rate_ms);
	i64 idx = i64(intensity_pos) + step;
	if(repeating) {
		// 0x59cb6e: past the end -> 0 (a start index past the end wraps on the first think)
		if(intensity_pos >= len)
			idx = step == 0 ? 0 : (step - 1) % len;
		return int(idx % len);
	}
	if(idx >= len)
		return none;
	return int(idx);
}

void RetailMapLighting::load(CXmlNode node) {
	*this = {};
	if(!node)
		return;
	valid = true;
	if(auto hour = node.maybeAttrib<int>("start_hour")) {
		has_start_hour = true;
		start_hour = *hour;
	}
	sun_dir = node.tryAttrib<float3>("sun_dir", sun_dir);
	for(auto child = node.child("light"); child; child = child.sibling("light")) {
		lights.emplace_back();
		lights.back().load(child);
	}
}

void RetailMapLighting::save(XmlNode node) const {
	if(has_start_hour)
		node.addAttrib("start_hour", start_hour);
	node.addAttrib("sun_dir", sun_dir);
	for(auto &light : lights)
		light.save(node.addChild("light"));
}

i64 retailClockMs(int campaign_days, int hours, int minutes) {
	i64 total = i64(std::max(1, campaign_days) - 1) * 1440 + hours * 60 + minutes -
				retail_clock_start_minutes;
	return std::max<i64>(0, total) * 60000;
}

RetailClockDate retailClockDate(i64 clock_ms) {
	// 0x6ad6a0 (days / h / min / s / ms of the raw clock), 0x6ada90 (+29 min, +6 h carried
	// into the days), 0x6adbc0 (year 2197 + days / 365, month and day of month, 1-based)
	RetailClockDate out;
	clock_ms = std::max<i64>(0, clock_ms);
	out.raw_days = clock_ms / retail_ms_per_day;
	i64 minutes = clock_ms / 60000 + retail_clock_start_minutes;
	i64 days = minutes / 1440;
	minutes %= 1440;
	out.hour = int(minutes / 60);
	out.minute = int(minutes % 60);
	out.year = 2197 + int(days / 365);
	int day = int(days % 365), month = 0;
	while(month < 12 && day >= s_month_days[month])
		day -= s_month_days[month++];
	out.month = month + 1;
	out.day = day + 1;
	return out;
}

int retailMinutesSinceSunrise(const RetailClockDate &date) {
	float sunrise = (24.0f - dayLength(date)) * 0.5f - 0.5f;
	return date.minute + int(60.0f * (float(date.hour) - sunrise));
}

int retailMinutesToSunsetEnd(const RetailClockDate &date) {
	float d = dayLength(date);
	float sunset = (24.0f - d) * 0.5f + d - 0.5f;
	return 60 + int(60.0f * (sunset - float(date.hour))) - date.minute;
}

RetailTimeOfDay retailTimeOfDay(i64 clock_ms, bool no_daylight) {
	RetailTimeOfDay out;
	if(no_daylight) {
		// world+0x634 (a map start hour < 0): flags = 1, both colours 0
		out.flags = retail_tod_night;
		out.sun_factor = 0.0f;
		return out;
	}
	RetailClockDate date = retailClockDate(clock_ms);
	int flags = 0;
	// Weather: (month * year * day of month) % 7 (0x4f27d9..0x4f28a9)
	i64 w = (i64(date.month) * date.year * date.day) % 7;
	if(w == 1 && date.hour > 20)
		flags |= retail_tod_weather2;
	else if(w == 2 && date.hour < 7)
		flags |= retail_tod_weather2;
	else if(w == 3)
		flags |= retail_tod_weather1;
	else if(w > 4 && (date.hour % 3 == 0 || date.hour % 2 == 0 || date.hour % 5 == 0))
		flags |= retail_tod_cloudy;
	int since_sunrise = retailMinutesSinceSunrise(date);
	int to_sunset = retailMinutesToSunsetEnd(date);
	bool day = since_sunrise > 0 && to_sunset > 0; // 0x6ad770
	if(!day)
		flags = (flags & ~retail_tod_weather1) | retail_tod_night;
	if(since_sunrise > 0 && since_sunrise < 25) // 0x6ad8c0
		flags |= retail_tod_dawn;
	else if(to_sunset > 0 && to_sunset < 45) // 0x6ad8a0
		flags |= retail_tod_dusk;
	// Moon (0x4f28fa..0x4f2959): raw clock days, the next day after noon
	int x = int(((date.raw_days & 0xffff) + (date.hour < 12 ? 0 : 1)) % 29);
	out.moon = int(float(std::abs(x - 14)) * (2.0f / 7.0f) + 0.5f) & 0xf;
	float cloud = flags & retail_tod_cloudy ? 0.7f : 1.0f;
	if(flags & retail_tod_dawn)
		out.ambient = s_dawn_color;
	else if(flags & retail_tod_dusk)
		out.ambient = s_dusk_color;
	else if(flags & retail_tod_night)
		out.ambient = s_night_color * ((1.0f + float(out.moon) * (1.0f / 11.0f)) * cloud);
	else
		out.ambient = s_day_color * cloud;
	if(!day)
		out.sun_factor = float(4 - out.moon) * 0.1f + 0.5f;
	else
		out.sun_factor =
			flags & (retail_tod_cloudy | retail_tod_weather1 | retail_tod_weather2) ? 0.65f : 0.45f;
	out.flags = flags;
	return out;
}

i64 retailClockAtHour(i64 clock_ms, int hour) {
	// 0x4f2c80..0x4f2cfe: target clamp(hour, 0, 23); forward by (target - h) hours, + 24 when
	// the clock is already past it
	int target = std::clamp(hour, 0, 23);
	int cur = retailClockDate(clock_ms).hour;
	int delta = cur > target ? target - cur + 24 : target - cur;
	return clock_ms + i64(delta) * 3600000;
}

void retailLightSet(RetailLightState &state, const RetailTimeOfDay &tod) {
	state.valid = true;
	state.flags = tod.flags;
	state.ambient = tod.ambient;
	state.sun = tod.ambient * tod.sun_factor;
}

void retailLightFadeStep(RetailLightState &state, const RetailTimeOfDay &target) {
	if(!state.valid) {
		retailLightSet(state, target);
		return;
	}
	// 0x4f24e0: flags from 0x4f2770 at once; each colour a step of its own length
	state.flags = target.flags;
	auto step = [](float3 &cur, const float3 &to) {
		float3 d = to - cur;
		float len = std::max(0.8f, (cur.x + cur.y + cur.z) * 1.5f) * 0.01f;
		float d2 = dot(d, d);
		if(!(len * len <= d2))
			cur = to;
		else
			cur += d * (len / std::sqrt(d2));
	};
	step(state.ambient, target.ambient);
	step(state.sun, target.ambient * target.sun_factor);
}

float retailLightLevel(const RetailLightState &state, bool in_shadow, const float3 &point_lights) {
	float3 c = in_shadow ? (state.sun * 2.0f + state.ambient) * (1.0f / 3.0f) : state.ambient;
	c += point_lights;
	return std::clamp((c.x + c.y + c.z) * 0.5f, 0.0f, 1.0f);
}

float retailLightLevel(const RetailTimeOfDay &tod, bool in_shadow, const float3 &point_lights) {
	// 0x4f31f3..0x4f32e6: open ground C, shadow (2 k C + C) / 3; + point lights; 0.5 x sum
	float3 c = in_shadow ? (tod.ambient * (2.0f * tod.sun_factor) + tod.ambient) * (1.0f / 3.0f) :
						   tod.ambient;
	c += point_lights;
	return std::clamp((c.x + c.y + c.z) * 0.5f, 0.0f, 1.0f);
}

}
