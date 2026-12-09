// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"
#include <fwk/io/xml.h>
#include <fwk/sys/input.h>

namespace ui {

struct EditorWaypointChain {
	string tag;
	bool loop = true;
	vector<float3> nodes;
};

class WaypointEditor {
  public:
	WaypointEditor() = default;

	bool isVisible() const { return m_visible; }
	void setVisible(bool visible) { m_visible = visible; }
	void toggleVisible() { m_visible = !m_visible; }

	int addChain(string tag = {}, bool loop = true);
	bool removeChain(int chain_index);
	void selectChain(int chain_index);
	int selectedChain() const { return m_selected_chain; }

	int appendNode(int chain_index, const float3 &pos);
	int appendNode(const float3 &pos);
	bool deleteNode(int chain_index, int node_index);
	void selectNode(int node_index);
	int selectedNode() const { return m_selected_node; }
	bool toggleLoop(int chain_index);

	bool pickNode(const int2 &screen_pos, const int2 &view_pos, const IRect &viewport_rect,
				  int &out_chain, int &out_node, float max_dist_px = 14.0f) const;

	const vector<EditorWaypointChain> &chains() const { return m_chains; }
	vector<EditorWaypointChain> &chains() { return m_chains; }
	void clear();

	void loadFromXML(CXmlNode root);
	void loadFromXML(const XmlDocument &doc);
	void saveToXML(XmlNode parent) const;
	void saveToXML(XmlDocument &doc) const;

	bool processInput(const InputState &state, const int2 &view_pos, int grid_height,
					  const IRect &viewport_rect);
	void drawViewport(Canvas2D &canvas, const int2 &view_pos, const IRect &viewport_rect) const;
	void drawPanel(Canvas2D &canvas, const IRect &viewport_rect) const;

  private:
	IRect panelRect(const IRect &viewport_rect) const;

	vector<EditorWaypointChain> m_chains;
	int m_selected_chain = -1;
	int m_selected_node = -1;
	bool m_visible = false;
};

}
