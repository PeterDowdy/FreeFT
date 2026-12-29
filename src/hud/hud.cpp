// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/hud.h"
#include "hud/character.h"
#include "hud/class.h"
#include "hud/inventory.h"
#include "hud/main_panel.h"
#include "hud/options.h"
#include "hud/stats.h"

#include "game/actor.h"
#include "game/game_mode.h"
#include "game/pc_controller.h"
#include "game/world.h"

namespace hud {

namespace {

	const float2 s_hud_main_panel_size(1024, 128);
	const float2 s_hud_inventory_size(401, 472);
	const float2 s_hud_class_size(365, 300);
	const float2 s_hud_character_size(365, 300);
	const float2 s_hud_options_size(316, 416);
	const float2 s_hud_stats_size(365, 200);

}

Hud::Hud(PWorld world, const int2 &window_size)
	: HudWidget({}), m_window_size(window_size), m_selected_layer(layer_none), m_exit_value(0) {
	DASSERT(world);

	float bar_x = floor((float(window_size.x) - s_hud_main_panel_size.x) * 0.5f);
	FRect main_rect =
		FRect(s_hud_main_panel_size) +
		float2(bar_x, float(window_size.y) - s_hud_main_panel_size.y);
	m_main_panel = make_shared<HudMainPanel>(main_rect);

	float popup_x = max(float(layer_spacing), bar_x + 381.0f);
	auto makePopupRect = [&](const float2 &sz) {
		float top = main_rect.y() - float(layer_spacing) - sz.y;
		return FRect(float2(popup_x, top), float2(popup_x + sz.x, top + sz.y));
	};
	FRect inv_rect = FRect(s_hud_inventory_size) +
					 float2(max(12.0f, bar_x), main_rect.y() - float(layer_spacing) - s_hud_inventory_size.y);
	FRect cls_rect = makePopupRect(s_hud_class_size);
	float opt_x = floor((float(window_size.x) - s_hud_options_size.x) * 0.5f);
	float opt_y = floor((float(window_size.y) - s_hud_main_panel_size.y - s_hud_options_size.y) * 0.5f);
	FRect opt_rect = FRect(s_hud_options_size) + float2(opt_x, max(16.0f, opt_y));
	FRect cha_rect = makePopupRect(s_hud_character_size);
	FRect sta_rect = makePopupRect(s_hud_stats_size);

	m_layers[layer_inventory] = make_shared<HudInventory>(inv_rect);
	m_layers[layer_class] = make_shared<HudClass>(cls_rect);
	m_layers[layer_character] = make_shared<HudCharacter>(cha_rect);
	m_layers[layer_stats] = make_shared<HudStats>(sta_rect);
	m_layers[layer_options] = make_shared<HudOptions>(opt_rect);

	attach(m_main_panel);
	for(auto layer : m_layers) {
		attach(layer);
		layer->setVisible(false, false);
	}

	HudStyle compact_style = defaultStyle();
	compact_style.font_name = "liberation_16";
	m_layers[layer_options]->setStyle(compact_style);
	m_main_panel->applyCompactButtonStyle();

	setWorld(world);
	setPCController(PPCController());
}

Hud::~Hud() {}

bool Hud::onInput(const InputEvent &event) { return false; }

bool Hud::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::layer_changed) {
		DASSERT(event.value >= layer_none && event.value < layer_count);
		// CHR opens the retail char screen in a net game too (panel 3, no MP gate: 0x471aa0(3));
		// FreeFT's class panel (HudCharacter) is not shown there any more (mp12)
		if(event.value == layer_character && (m_is_single_player || m_is_net_client)) {
			m_selected_layer = layer_none;
			m_char_sheet_requested = true;
			return true;
		}
		m_selected_layer = event.value == m_selected_layer ? layer_none : event.value;
		if(m_selected_layer != layer_none && !m_layers[m_selected_layer]->canShow())
			m_selected_layer = layer_none;

		if(m_selected_layer != layer_none)
			setVisible(true, true);
		return true;
	} else if(event.type == HudEvent::center_camera) {
		m_center_camera_requested = true;
		return true;
	} else if(event.type == HudEvent::save_game) {
		m_save_game_requested = true;
		return true;
	} else if(event.type == HudEvent::load_game) {
		m_load_game_requested = true;
		return true;
	} else if(event.type == HudEvent::pipboy_requested) {
		m_selected_layer = layer_none;
		m_pipboy_requested = true;
		return true;
	} else if(event.type == HudEvent::skilldex_requested) {
		m_selected_layer = layer_none;
		m_skilldex_requested = true;
		return true;
	} else if(event.type == HudEvent::swap_hands) {
		m_swap_hands_requested = true;
		return true;
	} else if(event.type == HudEvent::use_hand) {
		m_use_hand_request = event.value;
		return true;
	} else if(event.type == HudEvent::ai_stance_changed) {
		m_ai_stance_request = event.value;
		return true;
	} else if(event.type == HudEvent::sentry_threshold) {
		m_sentry_threshold_request = true;
		return true;
	} else if(event.type == HudEvent::toggle_radar) {
		m_toggle_radar_requested = true;
		return true;
	} else if(event.type == HudEvent::use_item) {
		if(auto *btn = dynamic_cast<HudItemButton *>(event.source)) {
			if(!btn->entry().item.isDummy())
				m_requested_use_item = btn->entry().item;
		}
		return true;
	} else if(event.type == HudEvent::exit) {
		m_exit_value = 1 + event.value;
	}

	return false;
}

bool Hud::consumeCenterCameraRequest() {
	bool requested = m_center_camera_requested;
	m_center_camera_requested = false;
	return requested;
}

bool Hud::consumeCharSheetRequest() {
	bool requested = m_char_sheet_requested;
	m_char_sheet_requested = false;
	return requested;
}

bool Hud::consumeSaveGameRequest() {
	bool requested = m_save_game_requested;
	m_save_game_requested = false;
	return requested;
}

bool Hud::consumeLoadGameRequest() {
	bool requested = m_load_game_requested;
	m_load_game_requested = false;
	return requested;
}

bool Hud::consumePipboyRequest() {
	bool requested = m_pipboy_requested;
	m_pipboy_requested = false;
	return requested;
}

bool Hud::consumeSkilldexRequest() {
	bool requested = m_skilldex_requested;
	m_skilldex_requested = false;
	return requested;
}

bool Hud::consumeSwapHandsRequest() {
	bool requested = m_swap_hands_requested;
	m_swap_hands_requested = false;
	return requested;
}

int Hud::consumeUseHandRequest() {
	int out = m_use_hand_request;
	m_use_hand_request = -1;
	return out;
}

bool Hud::consumeAiStanceRequest(int &out_stance) {
	if(m_ai_stance_request < 0)
		return false;
	out_stance = m_ai_stance_request;
	m_ai_stance_request = -1;
	return true;
}

bool Hud::consumeSentryThresholdRequest() {
	bool requested = m_sentry_threshold_request;
	m_sentry_threshold_request = false;
	return requested;
}

bool Hud::consumeToggleRadarRequest() {
	bool requested = m_toggle_radar_requested;
	m_toggle_radar_requested = false;
	return requested;
}

bool Hud::consumeUseItemRequest(game::Item &out_item) {
	if(m_requested_use_item.isDummy())
		return false;
	out_item = m_requested_use_item;
	m_requested_use_item = game::Item();
	return true;
}

bool Hud::isDraggingItem() const {
	auto *inv = dynamic_cast<const HudInventory *>(m_layers[layer_inventory].get());
	return inv && inv->isVisible() && inv->isDraggingItem();
}

void Hud::showLayer(int layer_id) { handleEvent(HudEvent::layer_changed, layer_id); }

// Retail H = {help}: shows the Quick Keys page (help.txt)
void Hud::showQuickKeys() {
	if(m_selected_layer != layer_options)
		showLayer(layer_options);
	if(auto *opts = dynamic_cast<HudOptions *>(m_layers[layer_options].get()))
		opts->setPage(HudOptions::Page::quick_keys);
}

void Hud::onResize(const int2 &window_size) {
	if(window_size.x <= 0 || window_size.y <= 0)
		return;
	m_window_size = window_size;
	if(m_main_panel) {
		float bar_x = floor((float(window_size.x) - s_hud_main_panel_size.x) * 0.5f);
		float2 main_pos(bar_x, float(window_size.y) - s_hud_main_panel_size.y);
		m_main_panel->setPos(main_pos);
		FRect main_rect = m_main_panel->targetRect();
		float popup_x = max(float(layer_spacing), bar_x + 381.0f);
		for(int l = 0; l < layer_count; l++) {
			auto &layer = m_layers[l];
			if(!layer)
				continue;
			FRect layer_rect = layer->targetRect();
			if(l == layer_options) {
				float ox = floor((float(window_size.x) - layer_rect.width()) * 0.5f);
				float oy = floor((main_rect.y() - layer_rect.height()) * 0.5f);
				layer->setPos(float2(ox, max(16.0f, oy)));
			} else if(l == layer_inventory) {
				layer->setPos(float2(max(0.0f, bar_x + 112.0f),
									 max(0.0f, main_rect.y() - layer_rect.height())));
			} else {
				layer->setPos(
					float2(popup_x, main_rect.y() - layer_rect.height() - layer_spacing));
			}
		}
		needsLayout();
	}
}

void Hud::onLayout() {
	//TODO: canShow for layers
	float2 main_panel_pos = m_main_panel->targetRect().min();

	for(int l = 0; l < layer_count; l++) {
		auto &layer = m_layers[l];
		if(l == layer_options) {
			FRect layer_rect = layer->targetRect();
			float ox = floor((float(m_window_size.x) - layer_rect.width()) * 0.5f);
			float oy = floor((main_panel_pos.y - layer_rect.height()) * 0.5f);
			layer->setPos(float2(ox, max(16.0f, oy)));
			continue;
		}
		if(l == layer_inventory) {
			FRect layer_rect = layer->targetRect();
			float bar_x = floor((float(m_window_size.x) - s_hud_main_panel_size.x) * 0.5f);
			layer->setPos(float2(max(0.0f, bar_x + 112.0f),
								 max(0.0f, main_panel_pos.y - layer_rect.height())));
			continue;
		}
		layer->fitRectToChildren(float2(365.0f, 160.0f), true);
		FRect layer_rect = layer->targetRect();
		layer->setPos(
			float2(layer_rect.x(), main_panel_pos.y - layer_rect.height() - layer_spacing));
	}
}

void Hud::onUpdate(double time_diff) {
	bool any_other_visible = false;
	for(int l = 0; l < layer_count; l++) {
		if(m_layers[l]->isVisible() && m_selected_layer != l)
			any_other_visible = true;
	}
	if(m_selected_layer != layer_none && !m_layers[m_selected_layer]->canShow())
		m_selected_layer = layer_none;

	for(int l = 0; l < layer_count; l++) {
		m_main_panel->setCanShowLayer(l, m_layers[l]->canShow());
		m_layers[l]->setVisible(isVisible() && m_selected_layer == l && !any_other_visible);
	}

	m_main_panel->setCurrentLayer(m_selected_layer);
	if(auto *inv = dynamic_cast<HudInventory *>(m_layers[layer_inventory].get()))
		inv->setHandBays(m_main_panel->weaponBayRect(0), m_main_panel->weaponBayRect(1));
}

void Hud::setVisible(bool is_visible, bool animate) {
	if(!is_visible) {
		m_selected_layer = layer_none;
		for(int l = 0; l < layer_count; l++)
			m_layers[l]->setVisible(false, animate);
	}
	m_main_panel->setVisible(is_visible, animate);
}

bool Hud::isVisible() const { return m_main_panel->isVisible(); }

void Hud::setWorld(game::PWorld world) {
	m_is_single_player = world && world->mode() == World::Mode::single_player;
	m_is_net_client = world && world->mode() == World::Mode::client;
	m_main_panel->setWorld(world);
	for(auto &layer : m_layers)
		layer->setWorld(world);
}

void Hud::setPCController(game::PPCController pc_controller) {
	m_main_panel->setPCController(pc_controller);
	for(auto &layer : m_layers)
		layer->setPCController(pc_controller);
}

void Hud::setPreferBurst(bool prefer_burst) {
	if(m_main_panel)
		m_main_panel->setPreferBurst(prefer_burst);
}

bool Hud::preferBurst() const { return m_main_panel ? m_main_panel->preferBurst() : false; }

void Hud::setTooltipsSuppressed(bool suppressed) {
	if(m_main_panel)
		m_main_panel->setTooltipsSuppressed(suppressed);
}

}
