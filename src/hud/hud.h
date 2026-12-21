// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#pragma once

#include "game/base.h"
#include "game/entity.h"
#include "game/item.h"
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
	void setTooltipsSuppressed(bool suppressed);
	HudMainPanel *mainPanel() { return m_main_panel.get(); }
	bool isDraggingItem() const; // inventory item drag in progress (retail drag cursor)

	int exitRequested() const { return m_exit_value; }
	void clearExitRequest() { m_exit_value = 0; }
	void requestPipboy() { m_pipboy_requested = true; }
	void showQuickKeys();
	bool consumeCenterCameraRequest();
	bool consumeCharSheetRequest();
	bool consumeSaveGameRequest();
	bool consumeLoadGameRequest();
	bool consumePipboyRequest();
	bool consumeSkilldexRequest();
	bool consumeSwapHandsRequest();
	// Hand whose item the soldier uses (active bay clicked holding a non-weapon), -1 if none
	int consumeUseHandRequest();
	bool consumeAiStanceRequest(int &out_stance);
	bool consumeSentryThresholdRequest();
	bool consumeToggleRadarRequest();
	bool consumeUseItemRequest(game::Item &out_item);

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
	bool m_save_game_requested = false;
	bool m_load_game_requested = false;
	bool m_pipboy_requested = false;
	bool m_skilldex_requested = false;
	bool m_swap_hands_requested = false;
	int m_use_hand_request = -1;
	int m_ai_stance_request = -1;
	bool m_sentry_threshold_request = false;
	bool m_toggle_radar_requested = false;
	game::Item m_requested_use_item;
	bool m_is_single_player = false;
	bool m_is_net_client = false;
	PHudMainPanel m_main_panel;
	PHudLayer m_layers[layer_count];
};

}
