// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/base.h"

#include "audio/device.h"
#include "sys/locale.h"
#include <cstring>

namespace game {

// Retail hover health label: locale/game/misc.txt healthStatus0..4 (Unhurt, Wounded,
// Severely Wounded, Almost Dead, Dead). barely_wounded is not a retail level.
const char *describe(HealthStatus status) {
	static const EnumMap<HealthStatus, const char *> keys = {
		{"healthStatus0", "healthStatus1", "healthStatus1", "healthStatus2", "healthStatus3",
		 "healthStatus4"}};
	static const EnumMap<HealthStatus, const char *> fallback = {
		{"Unhurt", "Wounded", "Wounded", "Severely Wounded", "Almost Dead", "Dead"}};
	return locale::get(keys[status], fallback[status]);
}

// Retail uses four living levels. The thresholds are not in data: thirds of max HP match the
// one retail observation (retail_lab FINDINGS: 10/37 HP = "Almost Dead").
HealthStatus healthStatusFromHP(float health) {
	return health > 0.99f		 ? HealthStatus::unhurt :
		   health > 2.0f / 3.0f ? HealthStatus::wounded :
		   health > 1.0f / 3.0f ? HealthStatus::seriously_wounded :
		   health > 0.0f		 ? HealthStatus::near_death :
								   HealthStatus::dead;
}

Maybe<AttackMode> getFirst(AttackModeFlags flags) {
	for(auto flag : all<AttackMode>)
		if(flags & flag)
			return flag;
	return none;
}

SoundId::SoundId(const char *sound_name, int offset) {
	audio::SoundIndex index = audio::findSound(sound_name);
	m_id = (int)index + (offset < 0 || offset > index.variation_count ? 0 : offset);
}
}
