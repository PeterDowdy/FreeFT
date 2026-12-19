// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "editor/waypoint_editor.h"

#include "ui/window.h"
#include <algorithm>
#include <cmath>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <map>
#include <set>

namespace ui {

namespace {

constexpr int kWpPanelWidth = 340;
constexpr int kWpPanelHeight = 320;
constexpr int kWpPanelMargin = 12;
constexpr int kWpHeaderHeight = 26;
constexpr int kWpToolbarHeight = 26;
constexpr int kWpRowHeight = 20;
constexpr int kWpMaxChainsShown = 8;

std::map<const WaypointEditor *, int> s_chain_scroll;

int getChainScroll(const WaypointEditor *editor, int total_chains) {
	int max_scroll = max(0, total_chains - kWpMaxChainsShown);
	auto it = s_chain_scroll.find(editor);
	if(it == s_chain_scroll.end())
		return 0;
	return clamp(it->second, 0, max_scroll);
}

void ensureChainVisible(const WaypointEditor *editor, int selected, int total_chains) {
	int max_scroll = max(0, total_chains - kWpMaxChainsShown);
	int scroll = getChainScroll(editor, total_chains);
	if(selected >= 0) {
		if(selected < scroll)
			scroll = selected;
		else if(selected >= scroll + kWpMaxChainsShown)
			scroll = selected - kWpMaxChainsShown + 1;
	}
	s_chain_scroll[editor] = clamp(scroll, 0, max_scroll);
}

bool pointInRect(const int2 &pt, const IRect &r) {
	return pt.x >= r.x() && pt.x < r.ex() && pt.y >= r.y() && pt.y < r.ey();
}

void drawWpButton(Canvas2D &canvas, const Font &font, const IRect &r, const char *label,
				  bool enabled = true, bool active = false) {
	Color bg = !enabled ? Color(32, 34, 38, 200) :
						  active ? Color(28, 108, 128, 235) : Color(36, 48, 56, 230);
	Color border = enabled ? Color(80, 205, 230, 220) : Color(70, 74, 80, 180);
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

}

int WaypointEditor::addChain(string tag, bool loop) {
	EditorWaypointChain chain;
	chain.tag = tag.empty() ? format("patrol_%", (int)m_chains.size() + 1) : std::move(tag);
	chain.loop = loop;
	m_chains.push_back(std::move(chain));
	m_selected_chain = (int)m_chains.size() - 1;
	m_selected_node = -1;
	ensureChainVisible(this, m_selected_chain, (int)m_chains.size());
	return m_selected_chain;
}

bool WaypointEditor::removeChain(int chain_index) {
	if(chain_index < 0 || chain_index >= (int)m_chains.size())
		return false;
	m_chains.erase(m_chains.begin() + chain_index);
	if(m_chains.empty()) {
		m_selected_chain = -1;
		m_selected_node = -1;
	} else {
		m_selected_chain = clamp(m_selected_chain, 0, (int)m_chains.size() - 1);
		m_selected_node = m_chains[m_selected_chain].nodes.empty() ? -1 : 0;
	}
	ensureChainVisible(this, m_selected_chain, (int)m_chains.size());
	return true;
}

void WaypointEditor::selectChain(int chain_index) {
	if(m_chains.empty()) {
		m_selected_chain = -1;
		m_selected_node = -1;
		s_chain_scroll.erase(this);
		return;
	}
	m_selected_chain = clamp(chain_index, 0, (int)m_chains.size() - 1);
	if(m_chains[m_selected_chain].nodes.empty())
		m_selected_node = -1;
	else
		m_selected_node =
			clamp(m_selected_node, 0, (int)m_chains[m_selected_chain].nodes.size() - 1);
	ensureChainVisible(this, m_selected_chain, (int)m_chains.size());
}

int WaypointEditor::appendNode(int chain_index, const float3 &pos) {
	if(chain_index < 0 || chain_index >= (int)m_chains.size())
		return -1;
	m_chains[chain_index].nodes.push_back(pos);
	m_selected_chain = chain_index;
	m_selected_node = (int)m_chains[chain_index].nodes.size() - 1;
	return m_selected_node;
}

int WaypointEditor::appendNode(const float3 &pos) {
	if(m_selected_chain < 0 || m_selected_chain >= (int)m_chains.size())
		addChain();
	return appendNode(m_selected_chain, pos);
}

bool WaypointEditor::deleteNode(int chain_index, int node_index) {
	if(chain_index < 0 || chain_index >= (int)m_chains.size())
		return false;
	auto &nodes = m_chains[chain_index].nodes;
	if(node_index < 0 || node_index >= (int)nodes.size())
		return false;
	nodes.erase(nodes.begin() + node_index);
	if(m_selected_chain == chain_index) {
		if(nodes.empty())
			m_selected_node = -1;
		else
			m_selected_node = clamp(m_selected_node, 0, (int)nodes.size() - 1);
	}
	return true;
}

void WaypointEditor::selectNode(int node_index) {
	if(m_selected_chain < 0 || m_selected_chain >= (int)m_chains.size()) {
		m_selected_node = -1;
		return;
	}
	const auto &nodes = m_chains[m_selected_chain].nodes;
	if(nodes.empty()) {
		m_selected_node = -1;
		return;
	}
	m_selected_node = clamp(node_index, 0, (int)nodes.size() - 1);
}

bool WaypointEditor::toggleLoop(int chain_index) {
	if(chain_index < 0 || chain_index >= (int)m_chains.size())
		return false;
	m_chains[chain_index].loop = !m_chains[chain_index].loop;
	return true;
}

bool WaypointEditor::pickNode(const int2 &screen_pos, const int2 &view_pos,
							  const IRect &viewport_rect, int &out_chain, int &out_node,
							  float max_dist_px) const {
	float best_sq = max_dist_px * max_dist_px;
	bool found = false;
	float2 sp(screen_pos);

	for(int c = 0; c < (int)m_chains.size(); c++) {
		const auto &nodes = m_chains[c].nodes;
		for(int n = 0; n < (int)nodes.size(); n++) {
			float2 np = worldToViewport(nodes[n], view_pos, viewport_rect);
			float2 diff = np - sp;
			float dsq = diff.x * diff.x + diff.y * diff.y;
			if(dsq <= best_sq) {
				best_sq = dsq;
				out_chain = c;
				out_node = n;
				found = true;
			}
		}
	}
	return found;
}

void WaypointEditor::clear() {
	m_chains.clear();
	m_selected_chain = -1;
	m_selected_node = -1;
	s_chain_scroll.erase(this);
}

void WaypointEditor::loadFromXML(CXmlNode root) {
	clear();
	if(!root)
		return;

	CXmlNode wp_root = (string(root.name()) == "waypoints") ? root : root.child("waypoints");
	if(!wp_root)
		return;

	auto readPos = [](CXmlNode node) -> float3 {
		float3 pos(0.0f, 0.0f, 0.0f);
		if(auto maybe_pos = node.maybeAttrib<float3>("pos")) {
			pos = *maybe_pos;
		} else {
			pos.x = node.tryAttrib<float>("x", 0.0f);
			pos.y = node.tryAttrib<float>("y", 0.0f);
			pos.z = node.tryAttrib<float>("z", 0.0f);
		}
		return pos;
	};

	std::set<string> chain_tags;
	for(auto cnode = wp_root.child("chain"); cnode; cnode = cnode.sibling("chain")) {
		EditorWaypointChain chain;
		chain.tag = string(cnode.tryAttrib("tag", "patrol"));
		chain.loop = (cnode.tryAttrib<int>("loop", 1) != 0);

		for(auto nnode = cnode.child("node"); nnode; nnode = nnode.sibling("node"))
			chain.nodes.push_back(readPos(nnode));
		chain_tags.insert(chain.tag);
		m_chains.push_back(std::move(chain));
	}

	// Also support runtime TriggerVM / tile_map_legacy <waypoint tag="..." pos="..."/> entries
	std::map<string, int> wp_tag_to_chain;
	for(auto wnode = wp_root.child("waypoint"); wnode; wnode = wnode.sibling("waypoint")) {
		string tag = string(wnode.tryAttrib("tag", ""));
		if(tag.empty())
			tag = "waypoint";
		if(chain_tags.count(tag))
			continue;
		float3 pos = readPos(wnode);
		auto it = wp_tag_to_chain.find(tag);
		if(it == wp_tag_to_chain.end()) {
			EditorWaypointChain chain;
			chain.tag = tag;
			chain.loop = true;
			chain.nodes.push_back(pos);
			wp_tag_to_chain[tag] = (int)m_chains.size();
			m_chains.push_back(std::move(chain));
		} else {
			m_chains[it->second].nodes.push_back(pos);
		}
	}

	if(!m_chains.empty()) {
		m_selected_chain = 0;
		m_selected_node = m_chains[0].nodes.empty() ? -1 : 0;
	}
}

void WaypointEditor::loadFromXML(const XmlDocument &doc) {
	if(auto wp = doc.child("waypoints")) {
		loadFromXML(CXmlNode(wp));
	} else {
		clear();
		std::map<string, int> wp_tag_to_chain;
		for(auto wnode = doc.child("waypoint"); wnode; wnode = wnode.sibling("waypoint")) {
			string tag = string(wnode.tryAttrib("tag", ""));
			if(tag.empty())
				tag = "waypoint";
			float3 pos = wnode.tryAttrib<float3>("pos", float3(0.0f, 0.0f, 0.0f));
			auto it = wp_tag_to_chain.find(tag);
			if(it == wp_tag_to_chain.end()) {
				EditorWaypointChain chain;
				chain.tag = tag;
				chain.loop = true;
				chain.nodes.push_back(pos);
				wp_tag_to_chain[tag] = (int)m_chains.size();
				m_chains.push_back(std::move(chain));
			} else {
				m_chains[it->second].nodes.push_back(pos);
			}
		}
		if(!m_chains.empty()) {
			m_selected_chain = 0;
			m_selected_node = m_chains[0].nodes.empty() ? -1 : 0;
		}
	}
}

void WaypointEditor::saveToXML(XmlNode parent) const {
	if(!parent)
		return;
	auto wp_root = parent.addChild("waypoints");
	for(const auto &chain : m_chains) {
		auto cnode = wp_root.addChild("chain");
		cnode.addAttrib("tag", cnode.own(chain.tag));
		cnode.addAttrib("loop", chain.loop ? 1 : 0);
		for(const auto &pos : chain.nodes) {
			auto nnode = cnode.addChild("node");
			nnode.addAttrib("pos", pos);
		}
		for(const auto &pos : chain.nodes) {
			auto wnode = wp_root.addChild("waypoint");
			if(!chain.tag.empty())
				wnode.addAttrib("tag", wnode.own(chain.tag));
			wnode.addAttrib("pos", pos);
		}
	}
}

void WaypointEditor::saveToXML(XmlDocument &doc) const {
	auto wp_root = doc.addChild("waypoints");
	for(const auto &chain : m_chains) {
		auto cnode = wp_root.addChild("chain");
		cnode.addAttrib("tag", cnode.own(chain.tag));
		cnode.addAttrib("loop", chain.loop ? 1 : 0);
		for(const auto &pos : chain.nodes) {
			auto nnode = cnode.addChild("node");
			nnode.addAttrib("pos", pos);
		}
		for(const auto &pos : chain.nodes) {
			auto wnode = wp_root.addChild("waypoint");
			if(!chain.tag.empty())
				wnode.addAttrib("tag", wnode.own(chain.tag));
			wnode.addAttrib("pos", pos);
		}
	}
}

IRect WaypointEditor::panelRect(const IRect &viewport_rect) const {
	int w = min(kWpPanelWidth, max(220, viewport_rect.width() - kWpPanelMargin * 2));
	int h = min(kWpPanelHeight, max(200, viewport_rect.height() - 60));
	int x1 = viewport_rect.ex() - kWpPanelMargin;
	int x0 = x1 - w;
	int y0 = viewport_rect.y() + 42;
	return IRect(x0, y0, x1, y0 + h);
}

bool WaypointEditor::processInput(const InputState &state, const int2 &view_pos, int grid_height,
								  const IRect &viewport_rect) {
	if(!m_visible)
		return false;

	if(state.isKeyDown(InputKey::esc)) {
		m_visible = false;
		return true;
	}
	if(state.isKeyDown(InputKey::del) && m_selected_chain >= 0 && m_selected_node >= 0) {
		deleteNode(m_selected_chain, m_selected_node);
		return true;
	}
	if(state.isKeyDown('l') && m_selected_chain >= 0) {
		toggleLoop(m_selected_chain);
		return true;
	}
	if(state.isKeyDown(InputKey::pageup) && (int)m_chains.size() > kWpMaxChainsShown) {
		int max_scroll = (int)m_chains.size() - kWpMaxChainsShown;
		int scroll =
			clamp(getChainScroll(this, (int)m_chains.size()) - kWpMaxChainsShown, 0, max_scroll);
		s_chain_scroll[this] = scroll;
		if(m_selected_chain >= 0)
			selectChain(clamp(m_selected_chain, scroll,
							  min((int)m_chains.size() - 1, scroll + kWpMaxChainsShown - 1)));
		return true;
	}
	if(state.isKeyDown(InputKey::pagedown) && (int)m_chains.size() > kWpMaxChainsShown) {
		int max_scroll = (int)m_chains.size() - kWpMaxChainsShown;
		int scroll =
			clamp(getChainScroll(this, (int)m_chains.size()) + kWpMaxChainsShown, 0, max_scroll);
		s_chain_scroll[this] = scroll;
		if(m_selected_chain >= 0)
			selectChain(clamp(m_selected_chain, scroll,
							  min((int)m_chains.size() - 1, scroll + kWpMaxChainsShown - 1)));
		return true;
	}

	IRect pr = panelRect(viewport_rect);
	int2 mp = state.mousePos();

	// Panel interaction
	if(pointInRect(mp, pr)) {
		if(state.isMouseButtonDown(InputButton::left)) {
			IRect btn_close(pr.ex() - 28, pr.y() + 4, pr.ex() - 6, pr.y() + kWpHeaderHeight - 4);
			if(pointInRect(mp, btn_close)) {
				m_visible = false;
				return true;
			}

			int y = pr.y() + kWpHeaderHeight + 6;
			int x = pr.x() + 8;
			int gap = 4;

			IRect btn_add(x, y, x + 74, y + kWpToolbarHeight - 4);
			x += 74 + gap;
			IRect btn_del(x, y, x + 74, y + kWpToolbarHeight - 4);
			x += 74 + gap;
			IRect btn_loop(x, y, x + 82, y + kWpToolbarHeight - 4);
			x += 82 + gap;
			IRect btn_del_node(x, y, x + 74, y + kWpToolbarHeight - 4);

			if(pointInRect(mp, btn_add)) {
				addChain();
				return true;
			}
			if(pointInRect(mp, btn_del) && m_selected_chain >= 0) {
				removeChain(m_selected_chain);
				return true;
			}
			if(pointInRect(mp, btn_loop) && m_selected_chain >= 0) {
				toggleLoop(m_selected_chain);
				return true;
			}
			if(pointInRect(mp, btn_del_node) && m_selected_chain >= 0 && m_selected_node >= 0) {
				deleteNode(m_selected_chain, m_selected_node);
				return true;
			}

			int list_y0 = pr.y() + kWpHeaderHeight + kWpToolbarHeight + 14;
			int max_shown = kWpMaxChainsShown;
			int scroll = getChainScroll(this, (int)m_chains.size());
			int visible_count = min(max_shown, max(0, (int)m_chains.size() - scroll));
			for(int row = 0; row < visible_count; row++) {
				int idx = scroll + row;
				IRect row_r(pr.x() + 8, list_y0 + row * kWpRowHeight, pr.ex() - 8,
							list_y0 + (row + 1) * kWpRowHeight - 2);
				if(pointInRect(mp, row_r)) {
					selectChain(idx);
					return true;
				}
			}
		}
		return true;
	}

	// Viewport interaction: left-click appends/selects node, right-click deletes picked node
	bool ctrl = state.isKeyPressed(InputKey::lctrl) || state.isKeyPressed(InputKey::rctrl);
	if(pointInRect(mp, viewport_rect) && !ctrl) {
		if(state.isMouseButtonDown(InputButton::left)) {
			int hit_chain = -1, hit_node = -1;
			if(pickNode(mp, view_pos, viewport_rect, hit_chain, hit_node)) {
				m_selected_chain = hit_chain;
				m_selected_node = hit_node;
				ensureChainVisible(this, m_selected_chain, (int)m_chains.size());
			} else {
				float3 wpos = viewportToWorld(mp, view_pos, grid_height, viewport_rect);
				appendNode(wpos);
			}
			return true;
		}
		if(state.isMouseButtonDown(InputButton::right)) {
			int hit_chain = -1, hit_node = -1;
			if(pickNode(mp, view_pos, viewport_rect, hit_chain, hit_node)) {
				deleteNode(hit_chain, hit_node);
				return true;
			}
		}
	}

	return false;
}

void WaypointEditor::drawViewport(Canvas2D &canvas, const int2 &view_pos,
								  const IRect &viewport_rect) const {
	if(m_chains.empty())
		return;

	auto &font = res::getFont(WindowStyle::fonts[1]);
	canvas.setScissorRect(viewport_rect);
	canvas.setViewPos(float2(0, 0));

	for(int c = 0; c < (int)m_chains.size(); c++) {
		const auto &chain = m_chains[c];
		if(chain.nodes.empty())
			continue;

		bool chain_sel = (c == m_selected_chain);
		Color line_col = chain_sel ? Color(0, 240, 255, 235) : Color(0, 175, 205, 175);
		Color loop_col = chain_sel ? Color(0, 210, 230, 165) : Color(0, 140, 170, 120);

		canvas.setSegmentWidth(chain_sel ? 2.5f : 1.5f);
		for(int n = 0; n + 1 < (int)chain.nodes.size(); n++) {
			float2 p0 = worldToViewport(chain.nodes[n], view_pos, viewport_rect);
			float2 p1 = worldToViewport(chain.nodes[n + 1], view_pos, viewport_rect);
			canvas.addSegment(p0, p1, line_col);
		}
		if(chain.loop && chain.nodes.size() >= 3) {
			float2 p_last = worldToViewport(chain.nodes.back(), view_pos, viewport_rect);
			float2 p_first = worldToViewport(chain.nodes.front(), view_pos, viewport_rect);
			canvas.addSegment(p_last, p_first, loop_col);
		}
		canvas.setSegmentWidth(1.0f);

		for(int n = 0; n < (int)chain.nodes.size(); n++) {
			float2 p = worldToViewport(chain.nodes[n], view_pos, viewport_rect);
			bool node_sel = chain_sel && (n == m_selected_node);
			float rad = node_sel ? 8.0f : 6.0f;
			Color fill_col = node_sel ? Color(255, 230, 60, 240) : Color(0, 215, 245, 220);
			Color rim_col = Color(10, 30, 40, 240);

			canvas.addFilledEllipse(p, float2(rad, rad), fill_col, 16);
			canvas.addEllipse(p, float2(rad, rad), rim_col, 16);

			string num = toString(n);
			res::drawText(font, canvas, p + float2(rad + 3.0f, -7.0f),
					  {node_sel ? ColorId::yellow : Color(160, 250, 255), ColorId::black}, num);

			if(n == 0 && !chain.tag.empty()) {
				res::drawText(font, canvas, p + float2(-10.0f, -22.0f),
						  {chain_sel ? ColorId::white : Color(140, 225, 240), ColorId::black},
						  format("[%]", chain.tag));
			}
		}
	}

	canvas.setScissorRect(none);
}

void WaypointEditor::drawPanel(Canvas2D &canvas, const IRect &viewport_rect) const {
	if(!m_visible)
		return;

	auto &font = res::getFont(WindowStyle::fonts[1]);
	IRect pr = panelRect(viewport_rect);

	canvas.setScissorRect(none);
	canvas.setViewPos(float2(0, 0));

	canvas.addFilledRect(FRect(pr), Color(16, 22, 26, 232));
	canvas.addRect(FRect(pr), Color(60, 210, 235, 240));

	int scroll = getChainScroll(this, (int)m_chains.size());
	int visible_count = min(kWpMaxChainsShown, max(0, (int)m_chains.size() - scroll));
	IRect header(pr.x(), pr.y(), pr.ex(), pr.y() + kWpHeaderHeight);
	canvas.addFilledRect(FRect(header), Color(20, 56, 68, 245));
	string title = ((int)m_chains.size() > kWpMaxChainsShown) ?
					   format("Waypoint Chains [F5]  (%-%/%)", scroll + 1,
							  scroll + visible_count, (int)m_chains.size()) :
					   format("Waypoint Chains [F5]  (% chains)", (int)m_chains.size());
	res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)(pr.y() + 6)),
			  {ColorId::white, ColorId::black}, title);

	IRect btn_close(pr.ex() - 28, pr.y() + 4, pr.ex() - 6, pr.y() + kWpHeaderHeight - 4);
	drawWpButton(canvas, font, btn_close, "X", true);

	int y = pr.y() + kWpHeaderHeight + 6;
	int x = pr.x() + 8;
	int gap = 4;
	bool has_chain = (m_selected_chain >= 0 && m_selected_chain < (int)m_chains.size());
	bool is_loop = has_chain && m_chains[m_selected_chain].loop;
	bool has_node = has_chain && m_selected_node >= 0 &&
					m_selected_node < (int)m_chains[m_selected_chain].nodes.size();

	drawWpButton(canvas, font, IRect(x, y, x + 74, y + kWpToolbarHeight - 4), "+ Chain", true);
	x += 74 + gap;
	drawWpButton(canvas, font, IRect(x, y, x + 74, y + kWpToolbarHeight - 4), "- Chain", has_chain);
	x += 74 + gap;
	drawWpButton(canvas, font, IRect(x, y, x + 82, y + kWpToolbarHeight - 4),
				 is_loop ? "Loop: ON" : "Loop: OFF", has_chain, is_loop);
	x += 82 + gap;
	drawWpButton(canvas, font, IRect(x, y, x + 74, y + kWpToolbarHeight - 4), "- Node", has_node);

	int list_y0 = pr.y() + kWpHeaderHeight + kWpToolbarHeight + 14;
	int max_shown = kWpMaxChainsShown;
	IRect list_box(pr.x() + 6, list_y0 - 2, pr.ex() - 6, list_y0 + max_shown * kWpRowHeight + 2);
	canvas.addFilledRect(FRect(list_box), Color(10, 14, 18, 210));
	canvas.addRect(FRect(list_box), Color(55, 110, 125, 200));

	if(m_chains.empty()) {
		res::drawText(font, canvas, float2((float)(pr.x() + 14), (float)(list_y0 + 6)),
				  {Color(160, 180, 190), ColorId::black},
				  "Click on map to create a patrol chain.");
	} else {
		for(int row = 0; row < visible_count; row++) {
			int i = scroll + row;
			const auto &ch = m_chains[i];
			IRect row_r(pr.x() + 8, list_y0 + row * kWpRowHeight, pr.ex() - 8,
						list_y0 + (row + 1) * kWpRowHeight - 2);
			if(i == m_selected_chain)
				canvas.addFilledRect(FRect(row_r), Color(24, 88, 106, 225));
			string line = format("%: %  (% nodes) [%]", i + 1, ch.tag, (int)ch.nodes.size(),
								 ch.loop ? "LOOP" : "ONCE");
			res::drawText(font, canvas, float2((float)(row_r.x() + 6), (float)(row_r.y() + 2)),
					  {i == m_selected_chain ? ColorId::yellow : Color(190, 245, 255),
					   ColorId::black},
					  line);
		}
	}

	int info_y = list_y0 + max_shown * kWpRowHeight + 10;
	if(has_node) {
		const float3 &np = m_chains[m_selected_chain].nodes[m_selected_node];
		res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)info_y),
				  {Color(170, 250, 255), ColorId::black},
				  format("Selected Node #%  (%, %, %)", m_selected_node, (int)std::round(np.x),
						 (int)std::round(np.y), (int)std::round(np.z)));
	}

	res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)(pr.ey() - 34)),
			  {Color(150, 205, 215), ColorId::black},
			  "LMB map: Append / Select node");
	res::drawText(font, canvas, float2((float)(pr.x() + 10), (float)(pr.ey() - 18)),
			  {Color(150, 205, 215), ColorId::black},
			  "RMB/[Del] Del  [L] Loop  [PgUp/Dn] Scroll  [Esc]");
}

}
