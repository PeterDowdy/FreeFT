// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail NPC clicks and the speech window (BOS.exe WSpeech 0x4cf4b0, gui/back/speech.zar).
// Clicking a friendly unit (single player): its Click Speech node first (_W nodes open the
// speech window, others float over his head), else a General opens the Pip-Boy, a
// RecruitMaster the recruit screen, a trader barter or gamble. The window shows the NPC's
// portrait (gui/char/<Display Name>), the line, and GAMBLE / BARTER or RECRUIT / DONE.

#include "io/controller.h"
#include "io/retail_widgets.h"

#include "game/actor.h"
#include "game/combat_text.h"
#include "game/retail_media.h"
#include "game/single_player_mode.h"
#include "game/trigger_vm.h"
#include "res_manager.h"
#include "sys/gfx_device.h"
#include "sys/retail_markup.h"
#include <fwk/vulkan/vulkan_window.h>

#include <filesystem>
#include <map>

using namespace game;

namespace io {

FRect retailMessageDoneRect(float2 vp_size); // controller.cpp
bool retailMessageScrollInput(const InputEvent &, float2 vp_size); // controller.cpp
vector<string> msgWrapLines(const Font &, const string &text, float max_width); // controller.cpp
Color msgDrawLine(Canvas2D &, const Font &, float2 pos, const string &line, Color col, Color box);

namespace {
	using namespace retail_ui;

	// speech.zar is 1024x128; at 800 wide BOS.exe crops 112 px off each side
	const float2 s_speech_size(1024.0f, 128.0f);
	const FRect s_speech_portrait(138.0f, 12.0f, 224.0f, 116.0f);
	const FRect s_speech_text(282.0f, 38.0f, 740.0f, 112.0f); // r3_qm4: text from y 40
	const float s_speech_btn_x = 779.0f, s_speech_btn_w = 125.0f, s_speech_btn_h = 22.0f;
	const float s_speech_btn_y[3] = {25.0f, 53.0f, 80.0f}; // GAMBLE, BARTER / RECRUIT, DONE

	float2 speechOrigin(float2 vp) {
		return float2(std::floor((vp.x - s_speech_size.x) * 0.5f), vp.y - s_speech_size.y);
	}

	FRect speechButton(float2 vp, int idx) {
		float2 o = speechOrigin(vp);
		return FRect(o.x + s_speech_btn_x, o.y + s_speech_btn_y[idx],
					 o.x + s_speech_btn_x + s_speech_btn_w, o.y + s_speech_btn_y[idx] + s_speech_btn_h);
	}

	// gui/char/<Display Name>.zar, matched case-insensitively (CORE_mechSmith -> CORE_MechSmith)
	string portraitName(const string &display_name) {
		static std::map<string, string> s_files;
		static bool s_scanned = false;
		if(!s_scanned) {
			s_scanned = true;
			namespace fs = std::filesystem;
			std::error_code ec;
			fs::path dir = fs::path(ResManager::instance().dataPath()) / "gui" / "char";
			for(auto &entry : fs::directory_iterator(dir, ec)) {
				string fname = entry.path().filename().string();
				if(fname.size() > 4 && fname.ends_with(".zar")) {
					string stem = fname.substr(0, fname.size() - 4), low = stem;
					for(char &c : low)
						c = (char)std::tolower((unsigned char)c);
					s_files[low] = "char/" + stem;
				}
			}
		}
		string low = display_name;
		for(char &c : low)
			c = (char)std::tolower((unsigned char)c);
		auto it = s_files.find(low);
		return it == s_files.end() ? string() : it->second;
	}

	// Text-box tags (BOS.exe 0x720360, sys/retail_markup.h) where no text box draws them
	string stripColorCodes(const string &text) { return retail_markup::strip(text); }
}

bool Controller::handleRetailNpcClick(Actor &npc) {
	auto *sp = singlePlayerMode();
	if(!sp)
		return false;
	const string &tag = npc.tag();
	int roles = npc.retailNpc();

	// "Set Click Speech" overrides the unit's own Click Speech
	string speech = tag.empty() ? string() : sp->triggerVM().speechForActor(tag);
	if(speech.empty())
		speech = npc.clickSpeech();
	if(!speech.empty()) {
		sp->triggerVM().noteSpeechOccurred(speech);
		sayRetailSpeech(npc, speech);
		return true;
	}
	if(roles & Actor::npc_general) {
		// 0x5472d0 -> world handler slot 0x38 (WGameMain 0x477510): the queued Open Mission
		// actions take effect now, then the briefings show
		applyPendingOpenMissions(SinglePlayerMode::campaignState());
		openGeneralPipboy();
		return true;
	}
	if(roles & Actor::npc_recruit_master) {
		openHubModal(HubModal::recruit);
		return true;
	}
	if(roles & (Actor::npc_can_barter | Actor::npc_quarter_master)) {
		openBarter(npc.ref(), false);
		return true;
	}
	if(roles & Actor::npc_can_gamble) {
		openBarter(npc.ref(), true);
		return true;
	}
	return false;
}

void Controller::sayRetailSpeech(Actor &npc, const string &speech) {
	const auto *node = retail_media::findSpeechNode(string(ResManager::instance().dataPath()), m_world->mapName(), speech);
	string key = resolveSpeechNodeKey(speech);
	string text = lookupLocale(key, "");
	if(text.empty()) {
		// Bunker speech keys carry the bunker prefix (B01_Octavius_A00_W)
		string stem = string(m_world->mapName());
		if(auto slash = stem.find_last_of('/'); slash != string::npos)
			stem = stem.substr(slash + 1);
		stem = stem.substr(0, stem.find('.'));
		for(char &c : stem)
			c = (char)std::tolower((unsigned char)c);
		if(stem.starts_with("bunker") && stem.size() >= 8)
			text = lookupLocale("B" + stem.substr(6, 2) + "_" + key, "");
	}
	bool window = (node && node->talk) || Str(speech).endsWith("_W") || Str(key).endsWith("_W");
	playKeyVoiceover(key);
	if(window)
		openSpeechWindow(npc, text); // the window's text box draws the colour tags
	else if(!text.empty())
		combat_text::popup(npc.ref(), stripColorCodes(text), true);
}

void Controller::openSpeechWindow(Actor &npc, string text) {
	int roles = npc.retailNpc();
	m_speech = {};
	m_speech.open = true;
	m_speech.npc = npc.ref();
	// Locale text starts and ends with line breaks ("= {\n...\n}")
	size_t b = text.find_first_not_of(" \t\r\n"), e = text.find_last_not_of(" \t\r\n");
	text = b == string::npos ? string() : text.substr(b, e - b + 1);
	// Indented source lines; paragraphs keep one blank line between them (r3_qm4)
	string out;
	int newlines = 0;
	for(size_t i = 0; i < text.size(); i++) {
		char c = text[i];
		if(c == '\r')
			continue;
		if(c == '\n') {
			newlines++;
			continue;
		}
		if(newlines > 0 && (c == ' ' || c == '\t'))
			continue;
		if(newlines > 0)
			out += newlines > 1 ? "\n\n" : " ";
		newlines = 0;
		out.push_back(c);
	}
	m_speech.text = std::move(out);
	m_speech.portrait = portraitName(npc.retailDisplayName());
	m_speech.gamble = roles & Actor::npc_can_gamble;
	m_speech.recruit = roles & Actor::npc_recruit_master;
	m_speech.barter = !m_speech.recruit && (roles & (Actor::npc_can_barter | Actor::npc_quarter_master));
	m_drag_selecting = false;
}

void Controller::closeSpeechWindow() {
	m_speech = {};
	stopVoiceover();
}

bool Controller::handleSpeechWindowInput(const InputEvent &event) {
	if(!m_speech.open)
		return false;
	if(!event.mouseButtonDown(InputButton::left))
		return true; // modal: no hotkeys (BOS.exe WSpeech has none)
	float2 vp = float2(m_gfx_device.window_ref->size());
	float2 mpos = float2(event.mousePos());
	EntityRef npc = m_speech.npc;
	if(m_speech.gamble && inRect(mpos, speechButton(vp, 0))) {
		closeSpeechWindow();
		openBarter(npc, true);
	} else if((m_speech.barter || m_speech.recruit) && inRect(mpos, speechButton(vp, 1))) {
		bool recruit = m_speech.recruit;
		closeSpeechWindow();
		if(recruit)
			openHubModal(HubModal::recruit);
		else
			openBarter(npc, false);
	} else if(inRect(mpos, speechButton(vp, 2))) {
		closeSpeechWindow();
	}
	return true;
}

void Controller::drawSpeechWindow(Canvas2D &canvas) const {
	if(!m_speech.open)
		return;
	float2 vp = float2(canvas.viewport().size());
	float2 o = speechOrigin(vp);
	float2 mpos = float2(m_last_mouse_pos);
	drawGui(canvas, "back/speech", FRect(o, o + s_speech_size));

	if(!m_speech.portrait.empty())
		if(PVImageView tex = res::getGuiTexture(m_speech.portrait)) {
			FRect well(s_speech_portrait.min() + o, s_speech_portrait.max() + o);
			float2 sz(tex->size2D());
			float scale = min(1.0f, min(well.width() / max(1.0f, sz.x), well.height() / max(1.0f, sz.y)));
			sz *= scale;
			float2 pos = (float2)(int2)(well.center() - sz * 0.5f);
			// Grey portrait art shown on the green screen (r3_qm4)
			canvas.setMaterial({tex, IColor(FColor(0.45f, 1.0f, 0.45f, 1.0f)), SimpleBlendingMode::normal});
			canvas.addFilledRect(FRect(pos, pos + sz));
			canvas.setMaterial({});
		}

	auto &font = res::getFont("liberation_16");
	FRect text_rect(s_speech_text.min() + o, s_speech_text.max() + o);
	// Retail's speech font is ~10 px: liberation_16 scaled down to fit 5-6 lines
	const float scale = res::textScale(0.78f);
	canvas.pushViewMatrix();
	canvas.mulViewMatrix(translation(text_rect.x(), text_rect.y(), 0.0f));
	canvas.mulViewMatrix(scaling(scale));
	// 11 px a line as in retail (r3_m1): the glyph height + 1. Colour tags as the retail text box
	// (0x720360): <C-> goes back to the window's own green.
	const Color box(110, 235, 110);
	Color col = box;
	float line_y = 0.0f;
	for(const string &line : msgWrapLines(font, m_speech.text, text_rect.width() / scale)) {
		col = msgDrawLine(canvas, font, float2(0.0f, line_y), line, col, box);
		line_y += float(font.lineHeight()) + 1.0f;
	}
	canvas.popViewMatrix();

	auto button = [&](int idx, const char *key, const char *fallback) {
		// r3_qm4: btn/small plate, red lamp, yellow stencil label
		FRect r = speechButton(vp, idx);
		bool hover = inRect(mpos, r);
		drawGui(canvas, "btn/small/0", r);
		float led_w = 27.0f * r.height() / 24.0f;
		drawGui(canvas, hover ? "btn/small/dn" : "btn/small/up",
				FRect(r.x(), r.y(), r.x() + led_w, r.y() + r.height() * 22.0f / 24.0f));
		res::getFont("transformers_20")
			.draw(canvas, FRect(r.x() + led_w + 4.0f, r.y(), r.ex(), r.ey()),
				  {hover ? Color(255, 220, 80) : Color(225, 190, 75), ColorId::black, HAlign::left,
				   VAlign::center},
				  locale::get(key, fallback));
	};
	if(m_speech.gamble)
		button(0, "barterGUI_gamble", "GAMBLE");
	if(m_speech.recruit)
		button(1, "speechGUI_recruit", "RECRUIT");
	else if(m_speech.barter)
		button(1, "equipMenu_barter", "BARTER");
	button(2, "genericGui_done", "DONE");
}


// Trigger windows (see TriggerVM::UiRequest). Display World Text opens the WTutor message
// window; Force Speech has the tagged unit(s) say the node (the first one that opens the
// speech window stops the loop, as 0x684f57).
void Controller::takeTriggerUiRequests() {
	auto *sp = singlePlayerMode();
	if(!sp)
		return;
	for(auto &req : sp->triggerVM().consumeUiRequests()) {
		if(req.kind == TriggerVM::UiRequest::world_text) {
			string key = resolveSpeechNodeKey(req.text);
			m_world_text.open = true;
			m_world_text.title = req.title;
			// title_<key> usually lives in the mission's own locale file (tutorial1.txt:
			// title_TUTO1_TUTOR_1_B = Basic Ranged Combat, r4_tutor_long_text)
			if(string t = lookupLocale("title_" + key, ""); !t.empty())
				m_world_text.title = stripColorCodes(t);
			m_world_text.text = lookupLocale(key, ""); // colour codes drawn by the window
			// Locale text starts and ends with line breaks
			auto &t = m_world_text.text;
			size_t b = t.find_first_not_of(" \t\r\n"), e = t.find_last_not_of(" \t\r\n");
			t = b == string::npos ? string() : t.substr(b, e - b + 1);
			playKeyVoiceover(key);
			m_drag_selecting = false;
			continue;
		}
		for(int n = 0; n < m_world->entityCount(); n++) {
			Actor *actor = m_world->refEntity<Actor>(n);
			if(!actor || actor->isDead() || req.unit.empty() || !equalIgnoreCase(actor->tag(), req.unit))
				continue;
			sayRetailSpeech(*actor, req.node);
			if(m_speech.open)
				break;
		}
	}
}

bool Controller::handleWorldTextInput(const InputEvent &event) {
	if(!m_world_text.open)
		return false;
	if(retailMessageScrollInput(event, float2(m_gfx_device.window_ref->size())))
		return true;
	bool done = event.keyDown(InputKey::enter) || event.keyDown(InputKey::kp_enter) ||
				event.keyDown(InputKey::esc);
	if(event.mouseButtonDown(InputButton::left)) {
		float2 vp = float2(m_gfx_device.window_ref->size());
		done |= inRect(float2(event.mousePos()), retailMessageDoneRect(vp));
	}
	if(done) {
		m_world_text = {};
		stopVoiceover();
	}
	return true; // modal
}

}
