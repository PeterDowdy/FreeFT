// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "editor/lighting_editor.h"

#include "ui/window.h"
#include <algorithm>
#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <map>

namespace ui {

namespace {

constexpr int kLtPanelWidth = 360;
constexpr int kLtPanelHeight = 360;
constexpr int kLtPanelMargin = 12;
constexpr int kLtHeaderHeight = 26;
constexpr int kLtToolbarHeight = 26;
constexpr int kLtRowHeight = 20;
constexpr int kLtMaxItemsShown = 9;
constexpr float kTwoPi = 6.28318530718f;

std::map<const LightingEditor *, pair<int, int>> s_item_scroll;

int getLightScroll(const LightingEditor *editor, int total_lights) {
	int max_scroll = max(0, total_lights - kLtMaxItemsShown);
	auto it = s_item_scroll.find(editor);
	if(it == s_item_scroll.end())
		return 0;
	return clamp(it->second.first, 0, max_scroll);
}

int getAmbientScroll(const LightingEditor *editor, int total_ambients) {
	int max_scroll = max(0, total_ambients - kLtMaxItemsShown);
	auto it = s_item_scroll.find(editor);
	if(it == s_item_scroll.end())
		return 0;
	return clamp(it->second.second, 0, max_scroll);
}

void ensureLightVisible(const LightingEditor *editor, int selected, int total_lights) {
	int max_scroll = max(0, total_lights - kLtMaxItemsShown);
	int scroll = getLightScroll(editor, total_lights);
	if(selected >= 0) {
		if(selected < scroll)
			scroll = selected;
		else if(selected >= scroll + kLtMaxItemsShown)
			scroll = selected - kLtMaxItemsShown + 1;
	}
	s_item_scroll[editor].first = clamp(scroll, 0, max_scroll);
}

void ensureAmbientVisible(const LightingEditor *editor, int selected, int total_ambients) {
	int max_scroll = max(0, total_ambients - kLtMaxItemsShown);
	int scroll = getAmbientScroll(editor, total_ambients);
	if(selected >= 0) {
		if(selected < scroll)
			scroll = selected;
		else if(selected >= scroll + kLtMaxItemsShown)
			scroll = selected - kLtMaxItemsShown + 1;
	}
	s_item_scroll[editor].second = clamp(scroll, 0, max_scroll);
}

static const FColor s_light_presets[] = {
	FColor(1.0f, 0.88f, 0.65f, 1.0f), // Warm torch
	FColor(0.55f, 0.80f, 1.0f, 1.0f), // Cool fluorescent
	FColor(1.0f, 0.30f, 0.25f, 1.0f), // Alarm red
	FColor(0.35f, 1.0f, 0.45f, 1.0f), // Rad green
	FColor(1.0f, 1.0f, 1.0f, 1.0f),   // Pure white
};

static const char *s_ambient_presets[] = {
	"wind_loop",
	"machinery_hum",
	"fire_crackle",
	"water_drip",
	"rad_geiger",
	"generator_loop",
};

bool pointInRect(const int2 &pt, const IRect &r) {
	return pt.x >= r.x() && pt.x < r.ex() && pt.y >= r.y() && pt.y < r.ey();
}

void drawLtButton(Canvas2D &canvas, const Font &font, const IRect &r, const char *label,
				  bool enabled = true, bool active = false) {
	Color bg = !enabled ? Color(32, 34, 38, 200) :
						  active ? Color(128, 92, 32, 235) : Color(46, 44, 38, 230);
	Color border = enabled ? Color(225, 185, 100, 220) : Color(70, 74, 80, 180);
	Color fg = enabled ? ColorId::white : Color(140, 140, 145, 200);

	canvas.addFilledRect(FRect(r), bg);
	canvas.addRect(FRect(r), border);
	IRect ext = font.evalExtents(label);
	float tx = (float)r.x() + max(4.0f, ((float)r.width() - (float)ext.width()) * 0.5f);
	float ty = (float)r.y() + max(2.0f, ((float)r.height() - (float)ext.height()) * 0.5f);
	res::drawText(font, canvas, float2(tx, ty), {fg, ColorId::black}, label);
}

float2 worldToViewport(const float3 &wpos, const int2 &view_pos, const IRect &viewport_rect) {
	return worldToScreen(wpos) - float2(view_pos) + float2(viewport_rect.min());
}

float3 viewportToWorld(const int2 &screen_pos, const int2 &view_pos, int grid_height,
					   const IRect &viewport_rect) {
	float2 height_off = worldToScreen(float3(0.0f, (float)grid_height, 0.0f));
	float2 rel = float2(screen_pos - viewport_rect.min() + view_pos) - height_off;
	float2 xz = screenToWorld(rel);
	return float3(xz.x, (float)grid_height, xz.y);
}

void drawWorldRing(Canvas2D &canvas, const float3 &center, float radius, const int2 &view_pos,
				   const IRect &viewport_rect, FColor color, int segments = 32) {
	if(radius <= 0.05f || segments < 8)
		return;
	float2 prev;
	for(int i = 0; i <= segments; i++) {
		float angle = (float)i * (kTwoPi / (float)segments);
		float3 wp(center.x + std::cos(angle) * radius, center.y,
				  center.z + std::sin(angle) * radius);
		float2 sp = worldToViewport(wp, view_pos, viewport_rect);
		if(i > 0)
			canvas.addSegment(prev, sp, color);
		prev = sp;
	}
}

void drawSpeakerIcon(Canvas2D &canvas, float2 center, bool selected) {
	Color body = selected ? Color(255, 235, 90, 245) : Color(110, 235, 190, 235);
	Color dark = Color(12, 24, 22, 235);

	// Speaker box
	FRect box(center.x - 7.0f, center.y - 4.0f, center.x - 2.0f, center.y + 4.0f);
	canvas.addFilledRect(box, body);
	canvas.addRect(box, dark);

	// Speaker cone (triangle outline + fill)
	float2 c0(center.x - 2.0f, center.y - 4.0f);
	float2 c1(center.x + 4.0f, center.y - 8.0f);
	float2 c2(center.x + 4.0f, center.y + 8.0f);
	float2 c3(center.x - 2.0f, center.y + 4.0f);
	canvas.setSegmentWidth(2.0f);
	canvas.addSegment(c0, c1, body);
	canvas.addSegment(c1, c2, body);
	canvas.addSegment(c2, c3, body);
	canvas.addSegment(c3, c0, body);

	// Sound wave arcs
	Color wave = selected ? Color(255, 245, 130, 230) : Color(130, 250, 210, 200);
	canvas.setSegmentWidth(1.5f);
	canvas.addSegment(center + float2(7.0f, -4.0f), center + float2(9.0f, 0.0f), wave);
	canvas.addSegment(center + float2(9.0f, 0.0f), center + float2(7.0f, 4.0f), wave);
	canvas.addSegment(center + float2(10.0f, -7.0f), center + float2(13.0f, 0.0f), wave);
	canvas.addSegment(center + float2(13.0f, 0.0f), center + float2(10.0f, 7.0f), wave);
	canvas.setSegmentWidth(1.0f);
}

}

int LightingEditor::addLight(const float3 &pos, FColor color, float radius) {
	EditorLight light;
	light.pos = pos;
	light.color = color;
	light.radius = max(1.0f, radius);
	m_lights.push_back(light);
	m_selected_light = (int)m_lights.size() - 1;
	ensureLightVisible(this, m_selected_light, (int)m_lights.size());
	return m_selected_light;
}

bool LightingEditor::removeLight(int index) {
	if(index < 0 || index >= (int)m_lights.size())
		return false;
	m_lights.erase(m_lights.begin() + index);
	if(m_lights.empty())
		m_selected_light = -1;
	else
		m_selected_light = clamp(m_selected_light, 0, (int)m_lights.size() - 1);
	ensureLightVisible(this, m_selected_light, (int)m_lights.size());
	return true;
}

bool LightingEditor::adjustLightRadius(int index, float delta) {
	if(index < 0 || index >= (int)m_lights.size())
		return false;
	m_lights[index].radius = clamp(m_lights[index].radius + delta, 2.0f, 128.0f);
	return true;
}

bool LightingEditor::cycleLightColor(int index) {
	if(index < 0 || index >= (int)m_lights.size())
		return false;
	FColor cur = m_lights[index].color;
	int cur_idx = -1;
	for(int i = 0; i < arraySize(s_light_presets); i++) {
		float dr = std::fabs(cur.r - s_light_presets[i].r);
		float dg = std::fabs(cur.g - s_light_presets[i].g);
		float db = std::fabs(cur.b - s_light_presets[i].b);
		if(dr < 0.05f && dg < 0.05f && db < 0.05f) {
			cur_idx = i;
			break;
		}
	}
	int next_idx = (cur_idx + 1) % arraySize(s_light_presets);
	m_lights[index].color = s_light_presets[next_idx];
	return true;
}

void LightingEditor::selectLight(int index) {
	if(m_lights.empty()) {
		m_selected_light = -1;
		s_item_scroll[this].first = 0;
		return;
	}
	m_selected_light = clamp(index, 0, (int)m_lights.size() - 1);
	ensureLightVisible(this, m_selected_light, (int)m_lights.size());
}

int LightingEditor::addAmbient(const float3 &pos, float radius, float volume, string sound) {
	EditorAmbient amb;
	amb.pos = pos;
	amb.radius = max(1.0f, radius);
	amb.volume = clamp(volume, 0.0f, 1.0f);
	amb.sound = sound.empty() ? string("wind_loop") : std::move(sound);
	m_ambients.push_back(std::move(amb));
	m_selected_ambient = (int)m_ambients.size() - 1;
	ensureAmbientVisible(this, m_selected_ambient, (int)m_ambients.size());
	return m_selected_ambient;
}

bool LightingEditor::removeAmbient(int index) {
	if(index < 0 || index >= (int)m_ambients.size())
		return false;
	m_ambients.erase(m_ambients.begin() + index);
	if(m_ambients.empty())
		m_selected_ambient = -1;
	else
		m_selected_ambient = clamp(m_selected_ambient, 0, (int)m_ambients.size() - 1);
	ensureAmbientVisible(this, m_selected_ambient, (int)m_ambients.size());
	return true;
}

bool LightingEditor::adjustAmbientRadius(int index, float delta) {
	if(index < 0 || index >= (int)m_ambients.size())
		return false;
	m_ambients[index].radius = clamp(m_ambients[index].radius + delta, 2.0f, 256.0f);
	return true;
}

bool LightingEditor::adjustAmbientVolume(int index, float delta) {
	if(index < 0 || index >= (int)m_ambients.size())
		return false;
	m_ambients[index].volume = clamp(m_ambients[index].volume + delta, 0.0f, 1.0f);
	return true;
}

bool LightingEditor::cycleAmbientSound(int index) {
	if(index < 0 || index >= (int)m_ambients.size())
		return false;
	const string &cur = m_ambients[index].sound;
	int cur_idx = -1;
	for(int i = 0; i < arraySize(s_ambient_presets); i++) {
		if(cur == s_ambient_presets[i]) {
			cur_idx = i;
			break;
		}
	}
	int next_idx = (cur_idx + 1) % arraySize(s_ambient_presets);
	m_ambients[index].sound = s_ambient_presets[next_idx];
	return true;
}

void LightingEditor::selectAmbient(int index) {
	if(m_ambients.empty()) {
		m_selected_ambient = -1;
		s_item_scroll[this].second = 0;
		return;
	}
	m_selected_ambient = clamp(index, 0, (int)m_ambients.size() - 1);
	ensureAmbientVisible(this, m_selected_ambient, (int)m_ambients.size());
}

void LightingEditor::clear() {
	m_lights.clear();
	m_ambients.clear();
	m_selected_light = -1;
	m_selected_ambient = -1;
	s_item_scroll.erase(this);
}

void LightingEditor::loadFromXML(CXmlNode root) {
	clear();
	if(!root)
		return;

	CXmlNode lights_node = (string(root.name()) == "lights") ? root : root.child("lights");
	if(lights_node) {
		for(auto lnode = lights_node.child("light"); lnode; lnode = lnode.sibling("light")) {
			EditorLight light;
			if(auto maybe_pos = lnode.maybeAttrib<float3>("pos"))
				light.pos = *maybe_pos;
			if(auto maybe_col = lnode.maybeAttrib<float4>("color"))
				light.color = FColor(maybe_col->x, maybe_col->y, maybe_col->z, maybe_col->w);
			else if(auto maybe_rgb = lnode.maybeAttrib<float3>("color"))
				light.color = FColor(maybe_rgb->x, maybe_rgb->y, maybe_rgb->z, 1.0f);
			light.radius = max(1.0f, lnode.tryAttrib<float>("radius", 12.0f));
			m_lights.push_back(light);
		}
	}

	CXmlNode amb_node =
		(string(root.name()) == "ambient_emitters") ? root : root.child("ambient_emitters");
	if(amb_node) {
		for(CXmlNode anode : amb_node.children()) {
			string cname(anode.name());
			if(cname != "ambient_emitter" && cname != "emitter")
				continue;
			EditorAmbient amb;
			if(auto maybe_pos = anode.maybeAttrib<float3>("pos"))
				amb.pos = *maybe_pos;
			amb.radius = max(1.0f, anode.tryAttrib<float>("radius", 20.0f));
			amb.volume = clamp(anode.tryAttrib<float>("volume", 0.8f), 0.0f, 1.0f);
			amb.sound = string(anode.tryAttrib("sound", "wind_loop"));
			m_ambients.push_back(std::move(amb));
		}
	}

	if(!m_lights.empty())
		m_selected_light = 0;
	if(!m_ambients.empty())
		m_selected_ambient = 0;
}

void LightingEditor::loadFromXML(const XmlDocument &doc) {
	clear();
	if(auto lnode = doc.child("lights")) {
		for(auto child = lnode.child("light"); child; child = child.sibling("light")) {
			EditorLight light;
			if(auto maybe_pos = child.maybeAttrib<float3>("pos"))
				light.pos = *maybe_pos;
			if(auto maybe_col = child.maybeAttrib<float4>("color"))
				light.color = FColor(maybe_col->x, maybe_col->y, maybe_col->z, maybe_col->w);
			else if(auto maybe_rgb = child.maybeAttrib<float3>("color"))
				light.color = FColor(maybe_rgb->x, maybe_rgb->y, maybe_rgb->z, 1.0f);
			light.radius = max(1.0f, child.tryAttrib<float>("radius", 12.0f));
			m_lights.push_back(light);
		}
	}
	if(auto anode = doc.child("ambient_emitters")) {
		for(CXmlNode child : anode.children()) {
			string cname(child.name());
			if(cname != "ambient_emitter" && cname != "emitter")
				continue;
			EditorAmbient amb;
			if(auto maybe_pos = child.maybeAttrib<float3>("pos"))
				amb.pos = *maybe_pos;
			amb.radius = max(1.0f, child.tryAttrib<float>("radius", 20.0f));
			amb.volume = clamp(child.tryAttrib<float>("volume", 0.8f), 0.0f, 1.0f);
			amb.sound = string(child.tryAttrib("sound", "wind_loop"));
			m_ambients.push_back(std::move(amb));
		}
	}
	if(!m_lights.empty())
		m_selected_light = 0;
	if(!m_ambients.empty())
		m_selected_ambient = 0;
}

void LightingEditor::saveToXML(XmlNode parent) const {
	if(!parent)
		return;
	auto lights_node = parent.addChild("lights");
	for(const auto &l : m_lights) {
		auto lnode = lights_node.addChild("light");
		lnode.addAttrib("pos", l.pos);
		lnode.addAttrib("color", float4(l.color.r, l.color.g, l.color.b, l.color.a));
		lnode.addAttrib("radius", l.radius);
	}

	auto amb_node = parent.addChild("ambient_emitters");
	for(const auto &a : m_ambients) {
		auto anode = amb_node.addChild("ambient_emitter");
		anode.addAttrib("pos", a.pos);
		anode.addAttrib("radius", a.radius);
		anode.addAttrib("volume", a.volume);
		anode.addAttrib("sound", anode.own(a.sound));
	}
}

void LightingEditor::saveToXML(XmlDocument &doc) const {
	auto lights_node = doc.addChild("lights");
	for(const auto &l : m_lights) {
		auto lnode = lights_node.addChild("light");
		lnode.addAttrib("pos", l.pos);
		lnode.addAttrib("color", float4(l.color.r, l.color.g, l.color.b, l.color.a));
		lnode.addAttrib("radius", l.radius);
	}

	auto amb_node = doc.addChild("ambient_emitters");
	for(const auto &a : m_ambients) {
		auto anode = amb_node.addChild("ambient_emitter");
		anode.addAttrib("pos", a.pos);
		anode.addAttrib("radius", a.radius);
		anode.addAttrib("volume", a.volume);
		anode.addAttrib("sound", anode.own(a.sound));
	}
}

int LightingEditor::pickLight(const int2 &screen_pos, const int2 &view_pos,
							  const IRect &viewport_rect, float max_dist_px) const {
	float best_sq = max_dist_px * max_dist_px;
	int best = -1;
	float2 sp(screen_pos);
	for(int i = 0; i < (int)m_lights.size(); i++) {
		float2 lp = worldToViewport(m_lights[i].pos, view_pos, viewport_rect);
		float2 d = lp - sp;
		float dsq = d.x * d.x + d.y * d.y;
		if(dsq <= best_sq) {
			best_sq = dsq;
			best = i;
		}
	}
	return best;
}

int LightingEditor::pickAmbient(const int2 &screen_pos, const int2 &view_pos,
								const IRect &viewport_rect, float max_dist_px) const {
	float best_sq = max_dist_px * max_dist_px;
	int best = -1;
	float2 sp(screen_pos);
	for(int i = 0; i < (int)m_ambients.size(); i++) {
		float2 ap = worldToViewport(m_ambients[i].pos, view_pos, viewport_rect);
		float2 d = ap - sp;
		float dsq = d.x * d.x + d.y * d.y;
		if(dsq <= best_sq) {
			best_sq = dsq;
			best = i;
		}
	}
	return best;
}

IRect LightingEditor::panelRect(const IRect &viewport_rect) const {
	int w = min(kLtPanelWidth, max(240, viewport_rect.width() - kLtPanelMargin * 2));
	int h = min(kLtPanelHeight, max(220, viewport_rect.height() - 60));
	int x1 = viewport_rect.ex() - kLtPanelMargin;
	int x0 = x1 - w;
	int y0 = viewport_rect.y() + 42;
	return IRect(x0, y0, x1, y0 + h);
}

bool LightingEditor::processInput(const InputState &state, const int2 &view_pos, int grid_height,
								  const IRect &viewport_rect) {
	if(!m_visible)
		return false;

	if(state.isKeyDown(InputKey::esc)) {
		m_visible = false;
		return true;
	}
	if(state.isKeyDown(InputKey::del)) {
		if(m_tool == EditTool::lights && m_selected_light >= 0) {
			removeLight(m_selected_light);
			return true;
		}
		if(m_tool == EditTool::ambients && m_selected_ambient >= 0) {
			removeAmbient(m_selected_ambient);
			return true;
		}
	}
	if(state.isKeyDown(InputKey::pageup)) {
		if(m_tool == EditTool::lights && (int)m_lights.size() > kLtMaxItemsShown) {
			int max_scroll = (int)m_lights.size() - kLtMaxItemsShown;
			int scroll =
				clamp(getLightScroll(this, (int)m_lights.size()) - kLtMaxItemsShown, 0, max_scroll);
			s_item_scroll[this].first = scroll;
			if(m_selected_light >= 0)
				m_selected_light = clamp(m_selected_light, scroll,
										 min((int)m_lights.size() - 1, scroll + kLtMaxItemsShown - 1));
			return true;
		}
		if(m_tool == EditTool::ambients && (int)m_ambients.size() > kLtMaxItemsShown) {
			int max_scroll = (int)m_ambients.size() - kLtMaxItemsShown;
			int scroll = clamp(getAmbientScroll(this, (int)m_ambients.size()) - kLtMaxItemsShown, 0,
							   max_scroll);
			s_item_scroll[this].second = scroll;
			if(m_selected_ambient >= 0)
				m_selected_ambient =
					clamp(m_selected_ambient, scroll,
						  min((int)m_ambients.size() - 1, scroll + kLtMaxItemsShown - 1));
			return true;
		}
	}
	if(state.isKeyDown(InputKey::pagedown)) {
		if(m_tool == EditTool::lights && (int)m_lights.size() > kLtMaxItemsShown) {
			int max_scroll = (int)m_lights.size() - kLtMaxItemsShown;
			int scroll =
				clamp(getLightScroll(this, (int)m_lights.size()) + kLtMaxItemsShown, 0, max_scroll);
			s_item_scroll[this].first = scroll;
			if(m_selected_light >= 0)
				m_selected_light = clamp(m_selected_light, scroll,
										 min((int)m_lights.size() - 1, scroll + kLtMaxItemsShown - 1));
			return true;
		}
		if(m_tool == EditTool::ambients && (int)m_ambients.size() > kLtMaxItemsShown) {
			int max_scroll = (int)m_ambients.size() - kLtMaxItemsShown;
			int scroll = clamp(getAmbientScroll(this, (int)m_ambients.size()) + kLtMaxItemsShown, 0,
							   max_scroll);
			s_item_scroll[this].second = scroll;
			if(m_selected_ambient >= 0)
				m_selected_ambient =
					clamp(m_selected_ambient, scroll,
						  min((int)m_ambients.size() - 1, scroll + kLtMaxItemsShown - 1));
			return true;
		}
	}

	IRect pr = panelRect(viewport_rect);
	int2 mp = state.mousePos();

	if(pointInRect(mp, pr)) {
		if(state.isMouseButtonDown(InputButton::left)) {
			IRect btn_close(pr.ex() - 28, pr.y() + 4, pr.ex() - 6, pr.y() + kLtHeaderHeight - 4);
			if(pointInRect(mp, btn_close)) {
				m_visible = false;
				return true;
			}

			int y1 = pr.y() + kLtHeaderHeight + 6;
			int half = (pr.width() - 20) / 2;
			IRect tab_lights(pr.x() + 8, y1, pr.x() + 8 + half, y1 + kLtToolbarHeight - 4);
			IRect tab_amb(pr.x() + 12 + half, y1, pr.ex() - 8, y1 + kLtToolbarHeight - 4);
			if(pointInRect(mp, tab_lights)) {
				m_tool = EditTool::lights;
				return true;
			}
			if(pointInRect(mp, tab_amb)) {
				m_tool = EditTool::ambients;
				return true;
			}

			int y2 = y1 + kLtToolbarHeight + 4;
			int x = pr.x() + 8;
			int gap = 4;

			if(m_tool == EditTool::lights) {
				IRect btn_rm(x, y2, x + 56, y2 + kLtToolbarHeight - 4);
				x += 56 + gap;
				IRect btn_rp(x, y2, x + 56, y2 + kLtToolbarHeight - 4);
				x += 56 + gap;
				IRect btn_col(x, y2, x + 76, y2 + kLtToolbarHeight - 4);
				x += 76 + gap;
				IRect btn_del(x, y2, x + 64, y2 + kLtToolbarHeight - 4);

				if(pointInRect(mp, btn_rm) && m_selected_light >= 0) {
					adjustLightRadius(m_selected_light, -2.0f);
					return true;
				}
				if(pointInRect(mp, btn_rp) && m_selected_light >= 0) {
					adjustLightRadius(m_selected_light, 2.0f);
					return true;
				}
				if(pointInRect(mp, btn_col) && m_selected_light >= 0) {
					cycleLightColor(m_selected_light);
					return true;
				}
				if(pointInRect(mp, btn_del) && m_selected_light >= 0) {
					removeLight(m_selected_light);
					return true;
				}
			} else {
				IRect btn_rm(x, y2, x + 50, y2 + kLtToolbarHeight - 4);
				x += 50 + gap;
				IRect btn_rp(x, y2, x + 50, y2 + kLtToolbarHeight - 4);
				x += 50 + gap;
				IRect btn_vm(x, y2, x + 50, y2 + kLtToolbarHeight - 4);
				x += 50 + gap;
				IRect btn_vp(x, y2, x + 50, y2 + kLtToolbarHeight - 4);
				x += 50 + gap;
				IRect btn_snd(x, y2, x + 64, y2 + kLtToolbarHeight - 4);
				x += 64 + gap;
				IRect btn_del(x, y2, x + 48, y2 + kLtToolbarHeight - 4);

				if(pointInRect(mp, btn_rm) && m_selected_ambient >= 0) {
					adjustAmbientRadius(m_selected_ambient, -4.0f);
					return true;
				}
				if(pointInRect(mp, btn_rp) && m_selected_ambient >= 0) {
					adjustAmbientRadius(m_selected_ambient, 4.0f);
					return true;
				}
				if(pointInRect(mp, btn_vm) && m_selected_ambient >= 0) {
					adjustAmbientVolume(m_selected_ambient, -0.1f);
					return true;
				}
				if(pointInRect(mp, btn_vp) && m_selected_ambient >= 0) {
					adjustAmbientVolume(m_selected_ambient, 0.1f);
					return true;
				}
				if(pointInRect(mp, btn_snd) && m_selected_ambient >= 0) {
					cycleAmbientSound(m_selected_ambient);
					return true;
				}
				if(pointInRect(mp, btn_del) && m_selected_ambient >= 0) {
					removeAmbient(m_selected_ambient);
					return true;
				}
			}

			int list_y0 = y2 + kLtToolbarHeight + 8;
			int max_shown = kLtMaxItemsShown;
			int count = (m_tool == EditTool::lights) ? (int)m_lights.size() : (int)m_ambients.size();
			int scroll = (m_tool == EditTool::lights) ? getLightScroll(this, count) :
														getAmbientScroll(this, count);
			int visible_count = min(max_shown, max(0, count - scroll));
			for(int row = 0; row < visible_count; row++) {
				int idx = scroll + row;
				IRect row_r(pr.x() + 8, list_y0 + row * kLtRowHeight, pr.ex() - 8,
							list_y0 + (row + 1) * kLtRowHeight - 2);
				if(pointInRect(mp, row_r)) {
					if(m_tool == EditTool::lights)
						selectLight(idx);
					else
						selectAmbient(idx);
					return true;
				}
			}
		}
		return true;
	}

	// Viewport placement & picking
	bool ctrl = state.isKeyPressed(InputKey::lctrl) || state.isKeyPressed(InputKey::rctrl);
	if(pointInRect(mp, viewport_rect) && !ctrl) {
		if(state.isMouseButtonDown(InputButton::left)) {
			if(m_tool == EditTool::lights) {
				int hit = pickLight(mp, view_pos, viewport_rect);
				if(hit >= 0)
					selectLight(hit);
				else
					addLight(viewportToWorld(mp, view_pos, grid_height, viewport_rect));
			} else {
				int hit = pickAmbient(mp, view_pos, viewport_rect);
				if(hit >= 0)
					selectAmbient(hit);
				else
					addAmbient(viewportToWorld(mp, view_pos, grid_height, viewport_rect));
			}
			return true;
		}
		if(state.isMouseButtonDown(InputButton::right)) {
			if(m_tool == EditTool::lights) {
				int hit = pickLight(mp, view_pos, viewport_rect);
				if(hit >= 0) {
					removeLight(hit);
					return true;
				}
			} else {
				int hit = pickAmbient(mp, view_pos, viewport_rect);
				if(hit >= 0) {
					removeAmbient(hit);
					return true;
				}
			}
		}
	}

	return false;
}

void LightingEditor::drawViewport(Canvas2D &canvas, const int2 &view_pos,
								  const IRect &viewport_rect) const {
	if(m_lights.empty() && m_ambients.empty())
		return;

	auto &font = res::getFont(WindowStyle::fonts[1]);
	canvas.setScissorRect(viewport_rect);
	canvas.setViewPos(float2(0, 0));

	// Draw glowing light-radius rings
	for(int i = 0; i < (int)m_lights.size(); i++) {
		const auto &l = m_lights[i];
		bool sel = (m_tool == EditTool::lights && i == m_selected_light);
		float2 cp = worldToViewport(l.pos, view_pos, viewport_rect);

		FColor outer_col(l.color.r, l.color.g, l.color.b, sel ? 0.90f : 0.55f);
		FColor mid_col(l.color.r, l.color.g, l.color.b, sel ? 0.50f : 0.28f);
		FColor inner_col(l.color.r, l.color.g, l.color.b, sel ? 0.30f : 0.16f);

		canvas.setSegmentWidth(sel ? 2.5f : 1.5f);
		drawWorldRing(canvas, l.pos, l.radius, view_pos, viewport_rect, outer_col, 36);
		canvas.setSegmentWidth(1.0f);
		drawWorldRing(canvas, l.pos, l.radius * 0.65f, view_pos, viewport_rect, mid_col, 28);
		drawWorldRing(canvas, l.pos, l.radius * 0.30f, view_pos, viewport_rect, inner_col, 20);

		// Glowing center bulb
		canvas.addFilledEllipse(cp, float2(11.0f, 11.0f),
								FColor(l.color.r, l.color.g, l.color.b, 0.28f), 16);
		canvas.addFilledEllipse(cp, float2(5.5f, 5.5f),
								FColor(l.color.r, l.color.g, l.color.b, 0.95f), 16);
		if(sel)
			canvas.addEllipse(cp, float2(13.0f, 13.0f), ColorId::yellow, 16);

		res::drawText(font, canvas, cp + float2(10.0f, -8.0f),
				  {sel ? ColorId::yellow : Color(255, 230, 170), ColorId::black},
				  format("L% r=%", i + 1, (int)std::round(l.radius)));
	}

	// Draw ambient audio emitters (radius ring + speaker icon)
	for(int i = 0; i < (int)m_ambients.size(); i++) {
		const auto &a = m_ambients[i];
		bool sel = (m_tool == EditTool::ambients && i == m_selected_ambient);
		float2 cp = worldToViewport(a.pos, view_pos, viewport_rect);

		FColor ring_col = sel ? FColor(0.95f, 0.90f, 0.30f, 0.85f) :
								FColor(0.35f, 0.90f, 0.72f, 0.55f);
		canvas.setSegmentWidth(sel ? 2.0f : 1.2f);
		drawWorldRing(canvas, a.pos, a.radius, view_pos, viewport_rect, ring_col, 32);
		canvas.setSegmentWidth(1.0f);

		drawSpeakerIcon(canvas, cp, sel);
		res::drawText(font, canvas, cp + float2(16.0f, -8.0f),
				  {sel ? ColorId::yellow : Color(150, 245, 210), ColorId::black},
				  format("% (%)", a.sound, (int)std::round(a.volume * 100.0f)));
	}

	canvas.setScissorRect(none);
}

void LightingEditor::drawPanel(Canvas2D &canvas, const IRect &viewport_rect) const {
	if(!m_visible)
		return;

	auto &font = res::getFont(WindowStyle::fonts[1]);
	IRect pr = panelRect(viewport_rect);

	canvas.setScissorRect(none);
	canvas.setViewPos(float2(0, 0));

	canvas.addFilledRect(FRect(pr), Color(24, 20, 16, 232));
	canvas.addRect(FRect(pr), Color(225, 185, 100, 240));

	int active_count =
		(m_tool == EditTool::lights) ? (int)m_lights.size() : (int)m_ambients.size();
	int active_scroll = (m_tool == EditTool::lights) ? getLightScroll(this, active_count) :
													   getAmbientScroll(this, active_count);
	int active_visible = min(kLtMaxItemsShown, max(0, active_count - active_scroll));
	IRect header(pr.x(), pr.y(), pr.ex(), pr.y() + kLtHeaderHeight);
	canvas.addFilledRect(FRect(header), Color(68, 52, 24, 245));
	string title = (active_count > kLtMaxItemsShown) ?
					   format("Lighting [F6] (%-%/% %)", active_scroll + 1,
							  active_scroll + active_visible, active_count,
							  m_tool == EditTool::lights ? "L" : "A") :
					   format("Lighting & Ambient [F6]  (%L / %A)", (int)m_lights.size(),
							  (int)m_ambients.size());
	res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)(pr.y() + 6)),
			  {ColorId::white, ColorId::black}, title);

	IRect btn_close(pr.ex() - 28, pr.y() + 4, pr.ex() - 6, pr.y() + kLtHeaderHeight - 4);
	drawLtButton(canvas, font, btn_close, "X", true);

	int y1 = pr.y() + kLtHeaderHeight + 6;
	int half = (pr.width() - 20) / 2;
	drawLtButton(canvas, font, IRect(pr.x() + 8, y1, pr.x() + 8 + half, y1 + kLtToolbarHeight - 4),
				 format("Lights (%)", (int)m_lights.size()).c_str(), true,
				 m_tool == EditTool::lights);
	drawLtButton(canvas, font,
				 IRect(pr.x() + 12 + half, y1, pr.ex() - 8, y1 + kLtToolbarHeight - 4),
				 format("Ambients (%)", (int)m_ambients.size()).c_str(), true,
				 m_tool == EditTool::ambients);

	int y2 = y1 + kLtToolbarHeight + 4;
	int x = pr.x() + 8;
	int gap = 4;

	if(m_tool == EditTool::lights) {
		bool has_sel = (m_selected_light >= 0 && m_selected_light < (int)m_lights.size());
		drawLtButton(canvas, font, IRect(x, y2, x + 56, y2 + kLtToolbarHeight - 4), "Rad -",
					 has_sel);
		x += 56 + gap;
		drawLtButton(canvas, font, IRect(x, y2, x + 56, y2 + kLtToolbarHeight - 4), "Rad +",
					 has_sel);
		x += 56 + gap;
		drawLtButton(canvas, font, IRect(x, y2, x + 76, y2 + kLtToolbarHeight - 4), "Color",
					 has_sel);
		x += 76 + gap;
		drawLtButton(canvas, font, IRect(x, y2, x + 64, y2 + kLtToolbarHeight - 4), "Delete",
					 has_sel);
	} else {
		bool has_sel = (m_selected_ambient >= 0 && m_selected_ambient < (int)m_ambients.size());
		drawLtButton(canvas, font, IRect(x, y2, x + 50, y2 + kLtToolbarHeight - 4), "Rad-",
					 has_sel);
		x += 50 + gap;
		drawLtButton(canvas, font, IRect(x, y2, x + 50, y2 + kLtToolbarHeight - 4), "Rad+",
					 has_sel);
		x += 50 + gap;
		drawLtButton(canvas, font, IRect(x, y2, x + 50, y2 + kLtToolbarHeight - 4), "Vol-",
					 has_sel);
		x += 50 + gap;
		drawLtButton(canvas, font, IRect(x, y2, x + 50, y2 + kLtToolbarHeight - 4), "Vol+",
					 has_sel);
		x += 50 + gap;
		drawLtButton(canvas, font, IRect(x, y2, x + 64, y2 + kLtToolbarHeight - 4), "Sound",
					 has_sel);
		x += 64 + gap;
		drawLtButton(canvas, font, IRect(x, y2, x + 48, y2 + kLtToolbarHeight - 4), "Del", has_sel);
	}

	int list_y0 = y2 + kLtToolbarHeight + 8;
	int max_shown = kLtMaxItemsShown;
	IRect list_box(pr.x() + 6, list_y0 - 2, pr.ex() - 6, list_y0 + max_shown * kLtRowHeight + 2);
	canvas.addFilledRect(FRect(list_box), Color(14, 12, 10, 210));
	canvas.addRect(FRect(list_box), Color(125, 100, 60, 200));

	if(m_tool == EditTool::lights) {
		if(m_lights.empty()) {
			res::drawText(font, canvas, float2((float)(pr.x() + 14), (float)(list_y0 + 6)),
					  {Color(180, 170, 150), ColorId::black},
					  "Click on map to place a point light.");
		} else {
			int scroll = getLightScroll(this, (int)m_lights.size());
			int visible_count = min(max_shown, max(0, (int)m_lights.size() - scroll));
			for(int row = 0; row < visible_count; row++) {
				int i = scroll + row;
				const auto &l = m_lights[i];
				IRect row_r(pr.x() + 8, list_y0 + row * kLtRowHeight, pr.ex() - 8,
							list_y0 + (row + 1) * kLtRowHeight - 2);
				if(i == m_selected_light)
					canvas.addFilledRect(FRect(row_r), Color(108, 78, 28, 220));
				// Swatch
				canvas.addFilledRect(FRect((float)(row_r.x() + 4), (float)(row_r.y() + 3),
										   (float)(row_r.x() + 16), (float)(row_r.ey() - 3)),
									 l.color);
				string line = format("Light #%  r=%  (%, %, %)", i + 1, (int)std::round(l.radius),
									 (int)std::round(l.pos.x), (int)std::round(l.pos.y),
									 (int)std::round(l.pos.z));
				res::drawText(font, canvas, float2((float)(row_r.x() + 22), (float)(row_r.y() + 2)),
						  {i == m_selected_light ? ColorId::yellow : ColorId::white,
						   ColorId::black},
						  line);
			}
		}
	} else {
		if(m_ambients.empty()) {
			res::drawText(font, canvas, float2((float)(pr.x() + 14), (float)(list_y0 + 6)),
					  {Color(160, 195, 180), ColorId::black},
					  "Click on map to place an ambient emitter.");
		} else {
			int scroll = getAmbientScroll(this, (int)m_ambients.size());
			int visible_count = min(max_shown, max(0, (int)m_ambients.size() - scroll));
			for(int row = 0; row < visible_count; row++) {
				int i = scroll + row;
				const auto &a = m_ambients[i];
				IRect row_r(pr.x() + 8, list_y0 + row * kLtRowHeight, pr.ex() - 8,
							list_y0 + (row + 1) * kLtRowHeight - 2);
				if(i == m_selected_ambient)
					canvas.addFilledRect(FRect(row_r), Color(28, 86, 68, 220));
				string line = format("#% %  r=%  vol=%%", i + 1, a.sound,
									 (int)std::round(a.radius),
									 (int)std::round(a.volume * 100.0f), "%");
				res::drawText(font, canvas, float2((float)(row_r.x() + 6), (float)(row_r.y() + 2)),
						  {i == m_selected_ambient ? ColorId::yellow : Color(190, 250, 225),
						   ColorId::black},
						  line);
			}
		}
	}

	res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)(pr.ey() - 34)),
			  {Color(215, 190, 140), ColorId::black},
			  "LMB map: Place / Select   RMB item: Delete");
	res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)(pr.ey() - 18)),
			  {Color(215, 190, 140), ColorId::black},
			  "[Del] Delete  [PgUp/Dn] Scroll  [Esc] Close");
}

}
