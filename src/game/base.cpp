// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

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

// Retail hover label thresholds, MEASURED (retail_lab FINDINGS R2.24b; max 30: 30 Unhurt,
// 29..20 Wounded, 19..10 Severely Wounded, 9..1 Almost Dead; max 38: 37 & 26 Wounded, 25 & 13
// Severely Wounded, 12 Almost Dead): Unhurt only at full HP; Wounded while 3*hp >= 2*max;
// Severely Wounded while 3*hp >= max; else Almost Dead. Boundaries inclusive.
HealthStatus healthStatusFromHP(int hp, int max_hp) {
	if(hp <= 0)
		return HealthStatus::dead;
	if(max_hp <= 0 || hp >= max_hp)
		return HealthStatus::unhurt;
	return 3 * hp >= 2 * max_hp ? HealthStatus::wounded :
		   3 * hp >= max_hp		? HealthStatus::seriously_wounded :
								  HealthStatus::near_death;
}

// Same rule on hp / max: x / x is exactly 1 and hp / max == 2/3 (or 1/3) rounds to the same
// float as 2.0f / 3.0f, so the inclusive boundaries hold for integer HP.
HealthStatus healthStatusFromHP(float health) {
	return health >= 1.0f		  ? HealthStatus::unhurt :
		   health >= 2.0f / 3.0f ? HealthStatus::wounded :
		   health >= 1.0f / 3.0f ? HealthStatus::seriously_wounded :
		   health > 0.0f		  ? HealthStatus::near_death :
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
