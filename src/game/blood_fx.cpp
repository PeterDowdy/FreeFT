// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#include "game/blood_fx.h"

#include "game/actor.h"
#include "game/combat_text.h"
#include "game/sprite.h"
#include "gfx/scene_renderer.h"
#include "res_manager.h"
#include <cmath>
#include <filesystem>

namespace game {

namespace {
	constexpr int max_drops = 400; // oldest drops go first (FreeFT memory cap)
	constexpr float frame_time = 1.0f / 15.0f;

	string lowerId(const Actor &actor) { return toLower(actor.proto().id); }

	// Retail races Dummy / UniqueOther (terminals, brains, props) bleed nothing
	bool noBlood(const Actor &actor) {
		string id = lowerId(actor);
		for(const char *s : {"dummy", "brain", "terminal", "calc"})
			if(id.find(s) != string::npos)
				return true;
		return false;
	}

	// Retail race size (pools grow to frame 3 / 6 / last): small critters, normal humanoids
	enum class RaceSize { small, normal, large };
	RaceSize raceSize(const Actor &actor) {
		string race = combat_text::combatRace(&actor);
		if(race == "GiantRat" || race == "Dog" || race == "Cockroach" || race == "Wasp" ||
		   race == "DeathclawEgg")
			return RaceSize::small;
		if(race == "Deathclaw" || race == "Brahmin" || race == "RobotBehemoth")
			return RaceSize::large;
		return RaceSize::normal;
	}

	bool spriteExists(const string &name) {
		std::error_code ec;
		return std::filesystem::exists("data/sprites/" + name + ".sprite", ec) ||
			   std::filesystem::exists(ResManager::instance().dataPath() + "sprites/" + name +
										   ".sprite",
									   ec);
	}

	int randInt(int n) { return n <= 0 ? 0 : min(n - 1, int(frand() * n)); }
}

int BloodFx::dropCount(float damage, int violence) {
	// 0x54cb34: fild damage, * 0.5, ln, ftol; then min 10, max 1; x2 at Maximum Blood
	double v = double(int(damage)) * 0.5;
	int n = v > 0.0 ? int(std::log(v)) : 1;
	n = clamp(n, 1, 10);
	if(violence > 2)
		n *= 2;
	return n;
}

const char *BloodFx::hitSprite(float damage, bool mechanical) {
	if(mechanical)
		return "impactfx/RobotSparks";
	int dmg = int(damage);
	return dmg > 30 ? "impactfx/BloodGushing" :
		   dmg > 14 ? "impactfx/BloodSpraying" : "impactfx/BloodSpurting";
}

SegmentColor BloodFx::bloodColor(const Actor &actor) {
	if(!actor.isOrganic())
		return SegmentColor(float3(0.176f, 0.176f, 0.176f), 1.0f, 1.0f);
	string id = lowerId(actor);
	string race = combat_text::combatRace(&actor);
	if(id.find("bdc") != string::npos || race == "Wasp" || race == "Komodo" ||
	   race == "Radscorpion")
		return SegmentColor(float3(0.941f, 1.059f, 0.314f), 1.0f, 1.0f);
	return SegmentColor(float3(0.745f, 0.0f, 0.0f), 1.0f, 1.0f);
}

bool BloodFx::spawn(Kind kind, const string &sprite_name, const float3 &pos,
					const SpriteColors &colors, double now, int fixed_frame, int last_frame,
					float dir_angle) {
	if(!spriteExists(sprite_name))
		return false;
	int idx = Sprite::find(sprite_name);
	if(!Sprite::isValidIndex(idx))
		return false;
	const Sprite &spr = Sprite::get(idx);
	if(spr.size() <= 0)
		return false;

	Item item;
	item.kind = kind;
	item.pos = pos;
	item.sprite_id = idx;
	item.colors = colors;
	// 0x596a18 / 0x595cab: the sequence is rand() % sequence count
	for(int tries = 0; tries < spr.size() && item.frames.empty(); tries++) {
		item.seq = (randInt(spr.size()) + tries) % spr.size();
		for(int f = 0; f < spr.frameCount(item.seq); f++)
			if(spr.frame(item.seq, f).id >= 0)
				item.frames.push_back(f);
	}
	if(item.frames.empty())
		return false;
	int count = (int)item.frames.size();
	item.dir = spr.dirCount(item.seq) > 1 ? spr.findDir(item.seq, dir_angle) : 0;
	if(fixed_frame >= 0) {
		item.frame = item.last_frame = min(fixed_frame, count - 1);
	} else {
		item.frame = 0;
		item.last_frame = last_frame >= 0 ? min(last_frame, count - 1) : count - 1;
	}
	if(kind == Kind::drop) {
		// 0x5967d4: the drop's next think is now + rand(10, 20) s; it is removed then
		item.expire = now + 10.0 + 10.0 * frand();
		int drops = 0;
		for(auto &it : m_items)
			drops += it.kind == Kind::drop;
		if(drops >= max_drops)
			for(int n = 0; n < (int)m_items.size(); n++)
				if(m_items[n].kind == Kind::drop) {
					m_items.erase(m_items.begin() + n);
					break;
				}
	}
	m_items.emplace_back(std::move(item));
	m_spawned_total++;
	return true;
}

void BloodFx::onActorHit(const Actor &actor, float damage, const float3 &force, double now) {
	int violence = combat_text::violenceLevel();
	if(violence < 1 || int(damage) < 3 || noBlood(actor))
		return;

	FBox box = actor.boundingBox();
	bool mechanical = !actor.isOrganic();
	SpriteColors colors;
	colors[SpriteSegment::base] = bloodColor(actor);
	float3 dir(force.x, 0.0f, force.z);
	float angle = length(dir) > 0.01f ? std::atan2(dir.z, dir.x) : frand() * 6.2831853f;

	// Hit spurt at the hit point (chest height on the side the shot came from)
	float3 hit_pos(box.center().x, box.y() + box.height() * 0.6f, box.center().z);
	SpriteColors spurt_colors = mechanical ? SpriteColors() : colors;
	spawn(Kind::spurt, hitSprite(damage, mechanical), hit_pos, spurt_colors, now, -1, -1, angle);

	if(mechanical)
		return;
	int n = dropCount(damage, violence);
	bool small = raceSize(actor) == RaceSize::small;
	for(int i = 0; i < n; i++) {
		// 0x596786: the drop frame is rand in [4, 6) (small) / [2, 5) (others)
		float lo = small ? 4.0f : 2.0f, hi = small ? 6.0f : 5.0f;
		int frame = int(lo + (hi - lo) * frand());
		// Drops fly off along the hit and land around the target ((rand - 0.5) * 1.5 spread)
		float3 dpos(box.center().x + (frand() - 0.5f) * 1.5f * 2.0f,
					box.y(), box.center().z + (frand() - 0.5f) * 1.5f * 2.0f);
		if(length(dir) > 0.01f)
			dpos += normalize(dir) * (1.0f + 2.0f * frand());
		spawn(Kind::drop, "impactfx/BloodTrails", dpos, colors, now, frame);
	}
}

bool BloodFx::woundedDrips(const Actor &actor) {
	int hp = actor.hitPoints(), max_hp = max(1, actor.maxHitPoints());
	if(!(hp < max_hp / 10 || (hp < max_hp && hp <= 1)))
		return false;
	return randInt(100) <= 10;
}

void BloodFx::onWoundedStep(const Actor &actor, double now, bool rolled) {
	if(combat_text::violenceLevel() < 1 || noBlood(actor) || !actor.isOrganic())
		return;
	if(!rolled && !woundedDrips(actor))
		return;
	FBox box = actor.boundingBox();
	SpriteColors colors;
	colors[SpriteSegment::base] = bloodColor(actor);
	bool small = raceSize(actor) == RaceSize::small;
	float lo = small ? 2.0f : 0.0f, hi = small ? 4.0f : 3.0f;
	int frame = int(lo + (hi - lo) * frand());
	spawn(Kind::drop, "impactfx/BloodTrails", float3(box.center().x, box.y(), box.center().z),
		  colors, now, frame);
}

void BloodFx::onActorDeath(const Actor &actor, double now) {
	if(combat_text::violenceLevel() < 1 || noBlood(actor))
		return;
	FBox box = actor.boundingBox();
	SpriteColors colors;
	colors[SpriteSegment::base] = bloodColor(actor);
	RaceSize size = raceSize(actor);
	int last = size == RaceSize::small ? 3 : size == RaceSize::normal ? 6 : -1;
	spawn(Kind::pool, "impactfx/BloodPools", float3(box.center().x, box.y(), box.center().z),
		  colors, now, -1, last);
}

void BloodFx::tick(double now, float dt) {
	for(int n = 0; n < (int)m_items.size(); n++) {
		Item &item = m_items[n];
		if(item.expire >= 0.0 && now >= item.expire) {
			m_items.erase(m_items.begin() + n--);
			continue;
		}
		if(item.frame >= item.last_frame) {
			if(item.kind == Kind::spurt)
				m_items.erase(m_items.begin() + n--);
			continue;
		}
		item.frame_time += dt;
		while(item.frame_time >= frame_time && item.frame < item.last_frame) {
			item.frame_time -= frame_time;
			item.frame++;
		}
	}
}

FBox BloodFx::renderBox(Kind kind, const IRect &rect) {
	if(kind == Kind::spurt)
		return FBox(float3(-1.0f, 0.0f, -1.0f), float3(1.0f, 2.0f, 1.0f));
	// Floor decals (drops, pools) lie on the floor: a zero-height box at the floor level, so
	// SceneRenderer's drawingOrder puts them after the floor tile under them (its top == the
	// decal's y) and before every wall, unit or object standing on that floor (their bottom
	// == the decal's y): a wall behind the pool covers the pixels that reach up its face, a
	// wall in front hides it. The xz footprint is the floor area the sprite rect covers
	// (screen x = 6 (x - z), y = 3 (x + z) at a fixed height), so nearby walls get the strong
	// (non-droppable) ordering edge.
	float2 c[4] = {float2(rect.min()), float2(rect.ex(), rect.y()), float2(rect.x(), rect.ey()),
				   float2(rect.max())};
	float3 lo(inf, 0.0f, inf), hi(-inf, 0.0f, -inf);
	for(auto &p : c) {
		float d = p.x / 6.0f, s = p.y / 3.0f; // x - z, x + z
		float x = (s + d) * 0.5f, z = (s - d) * 0.5f;
		lo = float3(min(lo.x, x), 0.0f, min(lo.z, z));
		hi = float3(max(hi.x, x), 0.0f, max(hi.z, z));
	}
	return FBox(lo, hi);
}

void BloodFx::addToRender(SceneRenderer &out, float max_y) const {
	for(const auto &item : m_items) {
		if(item.pos.y > max_y)
			continue;
		const Sprite &spr = Sprite::get(item.sprite_id);
		if(item.seq >= spr.size() || item.frames.empty())
			continue;
		int frame = item.frames[clamp(item.frame, 0, (int)item.frames.size() - 1)];
		int dir = clamp(item.dir, 0, max(0, spr.dirCount(item.seq) - 1));
		IRect rect = spr.getRect(item.seq, frame, dir);
		if(rect.empty())
			continue;
		FRect tex_rect;
		auto tex = spr.getFrame(item.seq, frame, dir, tex_rect,
								item.colors.isIdentity() ? nullptr : &item.colors);
		if(!tex)
			continue;
		out.add(tex, rect, item.pos, renderBox(item.kind, rect), ColorId::white, tex_rect, false);
	}
}

}
