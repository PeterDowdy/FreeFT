// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/chr_format.h"
#include "hud/layer.h"
#include "hud/mp_lobby.h"

namespace hud {

class SquadBuilderDialog : public HudLayer {
  public:
	static constexpr int kMaxSquadSize = 6;

	SquadBuilderDialog(const FRect &rect, int2 window_size, MpLobbyState *lobby_state = nullptr,
					   int local_client_id = 0);
	~SquadBuilderDialog();

	float backAlpha() const override;

	const vector<game::CustomSoldierDef> &squad() const { return m_squad; }
	int totalSquadCost() const;
	int pointBudget() const { return m_point_budget; }
	void setPointBudget(int budget);
	// The server's net.customChars: off hides the MP store (Buy / Sell / EQUIP); retail
	// recruits then come with their own kit (R5.6)
	void setCustomChars(bool on);

	bool isLocalReady() const;
	int localTeam() const;

	// EQUIP (gui_text recruitGUI_equip) opens the retail MP equip screen (hud/mp_equip.h),
	// owned by MultiPlayerMenu so it can cover the whole window
	bool consumeEquipRequest() {
		bool out = m_equip_requested;
		m_equip_requested = false;
		return out;
	}
	vector<game::CustomSoldierDef> *squadForEdit() { return &m_squad; }
	// Create Char. (slot -1, blank soldier) / Edit Char. (slot, its soldier) asked for the
	// CharCreate screen; applyCreatedChar takes the result back
	bool consumeCharCreateRequest(int &out_slot, game::CustomSoldierDef &out_def);
	void applyCreatedChar(int slot, const game::CustomSoldierDef &def);
	int activeSlot() const { return m_active_slot; }
	void onSquadEdited(int active_slot);

  protected:
	void onUpdate(double time_diff) override;
	bool onInput(const InputEvent &) override;
	bool onEvent(const HudEvent &) override;
	void onDraw(Canvas2D &) const override;

  private:
	void syncFromActiveSoldier();
	void syncToLobby();
	void refreshButtonLabels();
	void setStatus(const string &msg, Color color);
	string activeChrPath() const;

	int2 m_window_size;
	MpLobbyState m_owned_lobby;
	MpLobbyState *m_lobby = nullptr;
	int m_local_client_id = 0;
	int m_point_budget = 10000;

	vector<game::CustomSoldierDef> m_squad;
	int m_active_slot = 0;

	PHudEditBox m_name_box;
	PHudButton m_btn_close;
	PHudButton m_btn_prev_slot;
	PHudButton m_btn_next_slot;
	PHudButton m_btn_add_soldier;
	PHudButton m_btn_remove_soldier;
	PHudButton m_btn_race;
	PHudButton m_btn_weapon;
	PHudButton m_btn_armour;
	PHudButton m_btn_ammo;
	PHudButton m_btn_ammo_dec;
	PHudButton m_btn_ammo_inc;
	PHudButton m_btn_perk;
	// Retail CharCreate HAIR / SKIN / OTHER colour pickers (MP Create Char.)
	PHudButton m_btn_color[3];
	PHudButton m_btn_save_chr;
	PHudButton m_btn_load_chr;
	PHudButton m_btn_premade;
	int m_premade_index = -1;
	// MP store (retail tables/multiplayer items.txt)
	PHudButton m_btn_store_cat;
	PHudButton m_btn_store_item;
	PHudButton m_btn_buy;
	PHudButton m_btn_sell;
	PHudButton m_btn_equip;
	bool m_equip_requested = false;
	int m_char_request = -2; // -2 none, -1 create, >= 0 edit slot
	bool m_placeholder_replaced = false;
	vector<string> m_store_cats;
	int m_store_cat = 0;
	int m_store_item = 0;
	vector<string> storeItemsInCategory() const;
	string selectedStoreItem() const;
	PHudButton m_btn_team;
	PHudButton m_btn_ready;

	PHudButton m_special_dec[game::CustomSoldierDef::kNumSpecial];
	PHudButton m_special_inc[game::CustomSoldierDef::kNumSpecial];

	string m_status_message;
	Color m_status_color = ColorId::white;
	double m_status_time = -10.0;
};

using PSquadBuilderDialog = shared_ptr<SquadBuilderDialog>;

}
