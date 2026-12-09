// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "base.h"
#include <fwk/io/xml.h>
#include <fwk/sys/input.h>

namespace ui {

struct EditorLight {
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	FColor color = FColor(1.0f, 0.88f, 0.65f, 1.0f);
	float radius = 12.0f;
};

struct EditorAmbient {
	float3 pos = float3(0.0f, 0.0f, 0.0f);
	float radius = 20.0f;
	float volume = 0.8f;
	string sound = "wind_loop";
};

class LightingEditor {
  public:
	enum class EditTool {
		lights,
		ambients,
	};

	LightingEditor() = default;

	bool isVisible() const { return m_visible; }
	void setVisible(bool visible) { m_visible = visible; }
	void toggleVisible() { m_visible = !m_visible; }

	EditTool tool() const { return m_tool; }
	void setTool(EditTool tool) { m_tool = tool; }

	int addLight(const float3 &pos, FColor color = FColor(1.0f, 0.88f, 0.65f, 1.0f),
				 float radius = 12.0f);
	bool removeLight(int index);
	bool adjustLightRadius(int index, float delta);
	bool cycleLightColor(int index);
	int selectedLight() const { return m_selected_light; }
	void selectLight(int index);
	const vector<EditorLight> &lights() const { return m_lights; }
	vector<EditorLight> &lights() { return m_lights; }

	int addAmbient(const float3 &pos, float radius = 20.0f, float volume = 0.8f,
				   string sound = "wind_loop");
	bool removeAmbient(int index);
	bool adjustAmbientRadius(int index, float delta);
	bool adjustAmbientVolume(int index, float delta);
	bool cycleAmbientSound(int index);
	int selectedAmbient() const { return m_selected_ambient; }
	void selectAmbient(int index);
	const vector<EditorAmbient> &ambients() const { return m_ambients; }
	vector<EditorAmbient> &ambients() { return m_ambients; }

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
	int pickLight(const int2 &screen_pos, const int2 &view_pos, const IRect &viewport_rect,
				  float max_dist_px = 16.0f) const;
	int pickAmbient(const int2 &screen_pos, const int2 &view_pos, const IRect &viewport_rect,
					float max_dist_px = 16.0f) const;

	vector<EditorLight> m_lights;
	vector<EditorAmbient> m_ambients;
	int m_selected_light = -1;
	int m_selected_ambient = -1;
	EditTool m_tool = EditTool::lights;
	bool m_visible = false;
};

}
