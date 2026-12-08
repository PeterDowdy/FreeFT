// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "game/game_mode.h"

namespace game {

class SinglePlayerMode : public GameMode {
  public:
	SinglePlayerMode(World &world, Character character);

	GameModeId typeId() const override { return GameModeId::single_player; }
	void tick(double time_diff) override;

	static string nextCampaignMap(Str current_map);
	string consumeNextMap();
	string consumeSpeechTag();

	int pcCount() const;
	int activePCIndex() const { return m_active_pc; }
	void selectPC(int index);
	PlayableCharacter *pcAt(int index);
	const PlayableCharacter *pcAt(int index) const;

	int livingEnemies() const { return m_living_enemies; }
	int initialEnemies() const { return m_initial_enemies; }
	bool isMissionComplete() const { return m_mission_complete; }

  private:
	PlayableCharacter *m_pc = nullptr;
	int m_active_pc = 0;

	string m_pending_next_map;
	bool m_mission_complete = false;
	double m_complete_timer = 0.0;
	int m_initial_enemies = 0;
	int m_living_enemies = 0;

	string m_last_speech_zone;
	string m_pending_speech_tag;
	string m_active_notification;
};

}
