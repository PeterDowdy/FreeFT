// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/game_mode.h"
#include <set>

namespace game {

struct CampaignState {
	int scrip = 2500;
	vector<string> squad_roster = {"Rex"};
	string vehicle = "None (On Foot)";
	bool owns_apc = false;
	std::set<string> completed_missions;
};

class SinglePlayerMode : public GameMode {
  public:
	SinglePlayerMode(World &world, Character character);

	static CampaignState &campaignState();

	GameModeId typeId() const override { return GameModeId::single_player; }
	void tick(double time_diff) override;

	static string nextCampaignMap(Str current_map);
	static bool saveCampaign(const string &current_map);
	static bool loadCampaign(string &out_map);
	string consumeNextMap();
	string consumeSpeechTag();

	int pcCount() const;
	int activePCIndex() const { return m_active_pc; }
	void selectPC(int index);
	PlayableCharacter *pcAt(int index);
	const PlayableCharacter *pcAt(int index) const;

	bool recruitMember(const string &name, int cost);
	bool dismissMember(const string &name);
	void healSquad();
	bool useStimpak(Actor *actor, int *out_healed = nullptr, string *out_item_name = nullptr);

	int livingEnemies() const { return m_living_enemies; }
	int initialEnemies() const { return m_initial_enemies; }
	bool isMissionComplete() const { return m_mission_complete; }

  private:
	static ActorInventory defaultSquadInventory();

	PlayableCharacter *m_pc = nullptr;
	int m_active_pc = 0;
	vector<EntityRef> m_pc_spawn_zones;

	string m_pending_next_map;
	bool m_mission_complete = false;
	bool m_victory_triggered = false;
	double m_complete_timer = 0.0;
	int m_initial_enemies = 0;
	int m_living_enemies = 0;

	string m_last_speech_zone;
	string m_pending_speech_tag;
	string m_active_notification;
	bool m_in_bunker_exit = false;
};

}
