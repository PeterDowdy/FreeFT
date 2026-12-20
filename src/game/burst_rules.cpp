// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/burst_rules.h"

#include <algorithm>
#include <cmath>
#ifdef _WIN32
#include <string.h>
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

namespace game {

RetailSpread parseRetailSpread(const char *str) {
	if(!str)
		return RetailSpread::none;
	if(strcasecmp(str, "Burst") == 0)
		return RetailSpread::burst;
	if(strcasecmp(str, "Cone") == 0)
		return RetailSpread::cone;
	if(strcasecmp(str, "Spray") == 0)
		return RetailSpread::spray;
	if(strcasecmp(str, "Radial") == 0)
		return RetailSpread::radial;
	return RetailSpread::none;
}

float retailFireConeAngle(float cos_angle) {
	// 0x617eca: above 1 -> 0, else acos; then x 1/pi (0x810d60). Retail bug C9: below -1
	// gave 0 too (dead ahead); fixed: below -1 is pi (right behind), as acos(-1).
	if(cos_angle < -1.0f)
		return 1.0f;
	if(cos_angle > 1.0f)
		return 0.0f;
	return float(std::acos(double(cos_angle)) * 0.31830987334251404);
}

bool retailInFireCone(RetailSpread spread, float angle) {
	if(spread == RetailSpread::radial)
		return true;
	if(angle > 0.17f)
		return false;
	if(spread == RetailSpread::cone || spread == RetailSpread::spray)
		return true;
	return angle <= 0.12f;
}

bool retailCloseFriendSkipped(bool friendly, bool standing, float surface_tiles) {
	return friendly && !standing && surface_tiles * surface_tiles < 6.0f;
}

float retailBurstSphereRadius(float weapon_range_tiles) { return weapon_range_tiles + 3.0f; }

int retailBystanderConeTerm(float angle, float distance, float aim_distance) {
	float f = 1.0f;
	if(distance > aim_distance && aim_distance > 0.0f)
		f = (distance - aim_distance) / aim_distance;
	float t = distance > 2.0f ? (1.0f - angle * angle) * f : 1.0f - angle;
	return int(t * 100.0f);
}

bool retailBystanderExcluded(float distance, float aim_distance, bool friendly, bool standing) {
	if(std::abs(distance - aim_distance) < 3.0f && friendly && !standing)
		return true;
	return aim_distance * 2.0f < distance;
}

int retailBystanderHitChance(const BystanderHitParams &p) {
	float d = std::max(0.0f, p.distance);
	int sum = 0;

	// Close bonus (0x61952e): no range-class condition here
	if(d < 6.0f)
		sum += int((1.0f - d * (1.0f / 6.0f)) * 30.0f);
	// Retail bug C4: the difficulty term was subtracted; fixed: added, as in 0x615e80
	sum += p.difficulty_modifier;
	// Aim location: the bystander attack has none (0x62f890 on "" = 0)
	// Retail bug C5: a prone bystander within 2 tiles was -20; fixed: +20, as in 0x615e80
	if(d < 2.0f && p.prone)
		sum += 20; // tested twice in the exe (10, then 20)
	if(p.ranged && d < 3.0f)
		sum -= int(float(p.defence_skill) * (1.0f - d * (1.0f / 3.0f)) * 0.33f);
	sum -= p.target_ac;
	sum -= p.mode_accuracy;
	if(d >= 3.0f)
		sum -= std::clamp(p.cover_rays_blocked, 0, 4) * 30 / 4;
	if(p.vehicle_moving)
		sum -= 15;
	if(p.targeting_computer)
		sum += 15;
	sum -= std::clamp(5 * std::max(0, p.line_objects), 0, 20);
	sum -= std::max(0, 100 - p.skill);

	// Retail bug C6: the attacker's status terms were added; fixed: subtracted, as in 0x615e80.
	// Retail bug C2 here too: the one-arm test read the left arm twice; fixed: either arm.
	int status = 0;
	if(p.right_arm_crippled && p.left_arm_crippled)
		status = 80;
	else if(p.right_arm_crippled || p.left_arm_crippled)
		status = 20;
	if(p.blind)
		status += 50;
	if(p.winded_or_concussed)
		status += 30;
	sum -= status;

	if(p.large)
		sum += 15;
	sum += std::clamp(int(p.height_above), 0, 30);
	// Retail bug C7: 0x617b90 discarded the light at the bystander (0x4f2e40), used only Night
	// Vision and added the darkness term; fixed: the 0x615e80 light factor (light + 0.2 NV,
	// clamped to [0, 1]) and darkness lowers the chance
	float light = std::clamp(p.light, 0.0f, 1.0f);
	sum -= int((1.0f - light) * 15.0f);
	sum += retailBystanderConeTerm(p.angle, d, p.aim_distance);
	return std::clamp(sum, 0, 40);
}

int retailBurstTotal(const vector<int> &chances, int skill) {
	int total = std::max(0, 100 - skill);
	for(int c : chances)
		if(c > 0)
			total += c;
	return std::max(total, 100);
}

int retailBurstShare(int chance, int rounds, int total, int remaining, bool capped) {
	int c = capped ? std::min(chance, 70) : chance;
	int k = int(float(c) * float(rounds) / float(std::max(1, total)) + 0.5f);
	return std::max(1, std::min(k, remaining));
}

float retailConeDamageMultiplier(float distance_tiles, float range_tiles) {
	float r = range_tiles > 0.0f ? distance_tiles / range_tiles : 0.0f;
	return std::clamp(2.5f - 2.0f * r, 0.2f, 2.5f);
}

}
