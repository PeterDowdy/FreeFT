// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/base.h"
#include "game/entity.h"
#include "hud/widget.h"

//TODO: add help layer

namespace hud {

class Hud : public HudWidget {
  public:
	Hud(game::PWorld world, const int2 &window_size);
	~Hud();

	void setVisible(bool is_visible, bool animate = true) override;
	bool isVisible() const;
	void onResize(const int2 &window_size);

	void showLayer(int layer_id);
	int selectedLayer() const { return m_selected_layer; }
	void setWorld(game::PWorld);
	void setPCController(game::PPCController);
	void setPreferBurst(bool prefer_burst);
	bool preferBurst() const;
	HudMainPanel *mainPanel() { return m_main_panel.get(); }

	int exitRequested() const { return m_exit_value; }
	bool consumeCenterCameraRequest();
	bool consumeCharSheetRequest();

  protected:
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onUpdate(double time_diff) override;
	void onLayout() override;

  private:
	int2 m_window_size;
	int m_selected_layer;
	int m_exit_value;
	bool m_center_camera_requested = false;
	bool m_char_sheet_requested = false;
	bool m_is_single_player = false;
	PHudMainPanel m_main_panel;
	PHudLayer m_layers[layer_count];
};

}
