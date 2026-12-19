// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail save / load screen in game (Ctrl+S / Ctrl+L, the game menu SAVE / LOAD buttons) and
// quick save / load (Alt+S / Alt+L), with the picture of the game view stored in each save.

#include "io/controller.h"

#include "game/chr_format.h"
#include "game/save_info.h"
#include "game/single_player_mode.h"
#include "io/save_load_screen.h"
#include "sys/frame_capture.h"
#include "sys/gfx_device.h"
#include "sys/locale.h"
#include "sys/retail_keys.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/vulkan/vulkan_window.h>

using namespace game;

namespace io {

void Controller::openSaveScreen(bool load) {
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	m_save_from_world_map = m_hub_modal == HubModal::world_map;
	if(!m_save_screen)
		m_save_screen.emplace();
	if(!load)
		requestSaveShot();
	m_save_slots_load = load;
	openHubModal(HubModal::save_slots);
	m_save_screen->setCurrentGame(SinglePlayerMode::makeSaveHeader(
		"", string(m_world->mapName()), m_save_from_world_map));
	m_save_screen->open(load ? SaveLoadScreen::Mode::load : SaveLoadScreen::Mode::save, true);
}

void Controller::closeSaveScreen() {
	if(m_save_screen)
		m_save_screen->close();
	closeHubModal();
	// Opened over the world map: back to it (without re-entering, which costs 20 minutes)
	if(m_save_from_world_map)
		m_hub_modal = HubModal::world_map;
	m_save_from_world_map = false;
}

void Controller::requestSaveShot() {
	m_save_shot_preview = {};
	m_save_shot_thumb = {};
	if(!frame_capture::supported())
		return;
	frame_capture::clear();
	m_save_shot_requested = true;
	m_save_shot_waiting = false;
	m_save_shot_wait = 0.0;
}

void Controller::updateSaveShot(double time_diff) {
	if(m_save_screen && m_save_screen->isOpen())
		m_save_screen->update(time_diff);
	if(!m_save_shot_waiting && !m_save_shot_requested)
		return;
	if(m_save_shot_waiting) {
		if(auto frame = frame_capture::takeResult()) {
			m_save_shot_waiting = false;
			m_save_shot_preview =
				makeSavePicture(*frame, m_save_shot_view, save_preview_size, m_save_shot_content);
			m_save_shot_thumb = makeSaveThumbnail(m_save_shot_preview);
			if(m_save_screen && m_save_screen->isOpen())
				m_save_screen->setCurrentPictures(m_save_shot_preview, m_save_shot_thumb);
		}
	}
	m_save_shot_wait += time_diff;
	bool ready = !m_save_shot_waiting && !m_save_shot_requested;
	// No frame drawn (minimised window): save without a picture
	if(m_quicksave_pending && (ready || m_save_shot_wait > 1.0)) {
		m_quicksave_pending = false;
		m_save_shot_requested = m_save_shot_waiting = false;
		performQuickSave();
		m_save_from_world_map = false;
	}
}

bool Controller::performSave(const string &slot, string *error) {
	auto *sp = singlePlayerMode();
	if(!sp)
		return false;
	if(const auto &cs = SinglePlayerMode::campaignState(); cs.tough_guy && !isBunkerMap()) {
		if(error)
			*error = locale::get("toughguyError",
								 "You cannot save in Tough Guy mode, unless you are at a bunker!");
		return false;
	}
	sp->syncSquadToCampaignState();
	sp->saveWorldDelta();
	setNextSaveContext(m_save_shot_preview, m_save_shot_thumb, m_save_from_world_map);
	if(!SinglePlayerMode::saveCampaignSlot(slot, string(m_world->mapName()))) {
		if(error)
			*error = locale::get("saveFile_fail", "Failed to save file!");
		return false;
	}
	SaveLoadScreen::setLastUsedSlot(slot);
	printf("Campaign saved: %s\n", saveFilePath(slot).string().c_str());
	return true;
}

bool Controller::performQuickSave() {
	string error;
	if(performSave("quicksave", &error)) {
		showHudNotification("Campaign saved to data/campaign_save.xml");
		return true;
	}
	showHudNotification(error.empty() ? string("Failed to save campaign to data/campaign_save.xml") :
										error);
	return false;
}

bool Controller::loadSaveSlot(const string &slot) {
	string target_map;
	if(!SinglePlayerMode::loadCampaignSlot(slot, target_map)) {
		if(m_save_screen)
			m_save_screen->showError(locale::get("saveFile_fail", "Failed to load file!"));
		return false;
	}
	if(!mapFileExists(target_map)) {
		if(m_save_screen)
			m_save_screen->showError(
				stdFormat("Saved map '%s' not found under data/maps/.", target_map.c_str()));
		return false;
	}
	SaveLoadScreen::setLastUsedSlot(slot);
	m_save_from_world_map = false;
	if(m_save_screen)
		m_save_screen->close();
	closeHubModal();
	m_skip_sync_on_map_switch = true;
	m_requested_map = target_map;
	return true;
}

void Controller::handleSaveScreenInput(const InputEvent &event) {
	if(!m_save_screen || !m_save_screen->isOpen()) {
		closeSaveScreen();
		return;
	}
	auto &screen = *m_save_screen;
	float2 vp_size = float2(m_gfx_device.window_ref->size());
	if(event.mouseButtonDown(InputButton::left))
		screen.mouseDown(float2(event.mousePos()), vp_size);
	else if(event.mouseButtonUp(InputButton::left))
		screen.mouseUp();
	if(event.isMouseEvent())
		screen.mouseMove(float2(event.mousePos()), vp_size);
	if(event.isMouseOverEvent() && event.mouseWheel() != 0)
		screen.wheel(event.mouseWheel(), float2(event.mousePos()));
	if(event.type() == InputEventType::key_char)
		screen.textChar((int)event.keyChar());
	else if(event.type() == InputEventType::key_down)
		screen.keyDown(event.key());

	if(auto req = screen.takeRequest()) {
		if(req->type == SaveLoadScreen::Request::save) {
			string error;
			if(performSave(req->slot, &error))
				closeSaveScreen();
			else if(SinglePlayerMode::campaignState().tough_guy && !isBunkerMap())
				screen.showError(error, locale::get("toughguyTitle", "Tough Guy"));
			else
				screen.showError(error);
		} else {
			loadSaveSlot(req->slot);
		}
		return;
	}
	if(!screen.isOpen())
		closeSaveScreen();
}

// ui26: the SP sheet SAVE's character file dialog (0x4c4170 with save set). OK on a valid,
// confirmed name writes <name>.chr (0x4c4d80: FreeFT's .chr of the soldier to
// data/characters) and closes the dialog; a failed write shows saveFile_fail in it
bool Controller::handleChrSaveInput(const InputEvent &event) {
	if(!m_chr_save_screen || !m_chr_save_screen->isOpen())
		return false;
	auto &screen = *m_chr_save_screen;
	float2 vp_size = float2(m_gfx_device.window_ref->size());
	if(event.mouseButtonDown(InputButton::left))
		screen.mouseDown(float2(event.mousePos()), vp_size);
	else if(event.mouseButtonUp(InputButton::left))
		screen.mouseUp();
	if(event.isMouseEvent())
		screen.mouseMove(float2(event.mousePos()), vp_size);
	if(event.isMouseOverEvent() && event.mouseWheel() != 0)
		screen.wheel(event.mouseWheel(), float2(event.mousePos()));
	if(event.type() == InputEventType::key_char)
		screen.textChar((int)event.keyChar());
	else if(event.type() == InputEventType::key_down)
		screen.keyDown(event.key());
	if(auto req = screen.takeRequest()) {
		auto *sp = singlePlayerMode();
		auto *rpg = sp ? sp->activeSoldierRPG() : nullptr;
		string path = screen.chrFilePath(req->slot);
		if(rpg && saveChrFile(path, soldierChrDef(m_chr_save_soldier, *rpg))) {
			printf("Character saved: %s\n", path.c_str());
			screen.close();
		} else {
			screen.showError(locale::get("saveFile_fail", "Failed to save file!"));
		}
	}
	return true;
}

void Controller::drawSaveSlotsModal(Canvas2D &canvas) const {
	if(m_save_screen && m_save_screen->isOpen())
		m_save_screen->draw(canvas, float2(m_last_mouse_pos));
}

}
