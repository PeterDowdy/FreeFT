// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/cursor.h"

#include "res_manager.h"
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>
#include <fwk/vulkan/vulkan_image.h>

namespace hud {

const char *tacticalCursorName(TacticalCursor mode) {
	switch(mode) {
	case TacticalCursor::move_ok:
		return "MOVE";
	case TacticalCursor::move_far:
		return "FAR";
	case TacticalCursor::attack:
		return "ATTACK";
	case TacticalCursor::aimed:
		return "AIMED";
	case TacticalCursor::burst:
		return "BURST";
	case TacticalCursor::grenade:
		return "THROW";
	case TacticalCursor::loot:
		return "LOOT";
	case TacticalCursor::talk:
		return "TALK";
	case TacticalCursor::lockpick:
		return "LOCKPICK";
	case TacticalCursor::traps:
		return "TRAPS";
	case TacticalCursor::science:
		return "SCIENCE";
	case TacticalCursor::repair:
		return "REPAIR";
	case TacticalCursor::heal:
		return "HEAL";
	case TacticalCursor::steal:
		return "STEAL";
	case TacticalCursor::vehicle:
		return "VEHICLE";
	case TacticalCursor::exit_grid:
		return "EXIT";
	case TacticalCursor::blocked:
		return "BLOCKED";
	}
	return "";
}

static FColor cursorColor(TacticalCursor mode) {
	switch(mode) {
	case TacticalCursor::move_ok:
		return FColor(0.32f, 0.96f, 0.45f, 0.92f);
	case TacticalCursor::move_far:
		return FColor(1.0f, 0.80f, 0.24f, 0.92f);
	case TacticalCursor::attack:
		return FColor(1.0f, 0.25f, 0.20f, 0.94f);
	case TacticalCursor::aimed:
		return FColor(1.0f, 0.14f, 0.36f, 0.96f);
	case TacticalCursor::burst:
		return FColor(1.0f, 0.48f, 0.14f, 0.95f);
	case TacticalCursor::grenade:
		return FColor(1.0f, 0.62f, 0.12f, 0.95f);
	case TacticalCursor::loot:
		return FColor(1.0f, 0.84f, 0.28f, 0.94f);
	case TacticalCursor::talk:
		return FColor(0.28f, 0.90f, 1.0f, 0.94f);
	case TacticalCursor::lockpick:
		return FColor(0.86f, 0.82f, 0.46f, 0.94f);
	case TacticalCursor::traps:
		return FColor(1.0f, 0.68f, 0.18f, 0.95f);
	case TacticalCursor::science:
		return FColor(0.32f, 0.78f, 1.0f, 0.94f);
	case TacticalCursor::repair:
		return FColor(0.62f, 0.82f, 0.98f, 0.94f);
	case TacticalCursor::heal:
		return FColor(0.38f, 1.0f, 0.52f, 0.96f);
	case TacticalCursor::steal:
		return FColor(0.88f, 0.40f, 1.0f, 0.94f);
	case TacticalCursor::vehicle:
		return FColor(0.76f, 0.88f, 0.42f, 0.94f);
	case TacticalCursor::exit_grid:
		return FColor(0.36f, 1.0f, 0.64f, 0.96f);
	case TacticalCursor::blocked:
		return FColor(0.88f, 0.26f, 0.26f, 0.88f);
	}
	return FColor(1.0f, 1.0f, 1.0f, 0.9f);
}

static const char *retailCursorName(TacticalCursor mode) {
	switch(mode) {
	case TacticalCursor::move_ok:
		return "cursor/Move";
	case TacticalCursor::move_far:
		return "cursor/Run";
	case TacticalCursor::attack:
	case TacticalCursor::aimed:
	case TacticalCursor::burst:
	case TacticalCursor::grenade:
		return "cursor/attack";
	case TacticalCursor::loot:
		return "cursor/loot";
	case TacticalCursor::talk:
		return "cursor/speech";
	case TacticalCursor::lockpick:
	case TacticalCursor::traps:
	case TacticalCursor::science:
	case TacticalCursor::repair:
	case TacticalCursor::heal:
		return "cursor/skill";
	case TacticalCursor::steal:
		return "cursor/hand";
	case TacticalCursor::vehicle:
		return "cursor/vehicleIn";
	case TacticalCursor::exit_grid:
		return "cursor/use";
	case TacticalCursor::blocked:
		return "cursor/MoveBad";
	}
	return "cursor/normal";
}

void drawTacticalCursor(Canvas2D &canvas, float2 pos, TacticalCursor mode, const string &label) {
	FColor col = cursorColor(mode);
	PVImageView tex = res::getGuiTexture(retailCursorName(mode));
	if(tex) {
		float2 sz(tex->size2D());
		float2 tl = pos - sz * 0.5f;
		canvas.setMaterial({tex, ColorId::white, SimpleBlendingMode::normal});
		canvas.addFilledRect(FRect(tl, tl + sz));
	} else {
		canvas.setMaterial({});
		canvas.addEllipse(pos, float2(7.0f, 7.0f), col, 16);
	}

	if(!label.empty()) {
		auto &font = res::getFont("liberation_16");
		float2 text_size = float2(font.evalExtents(label).size());
		float2 vp_size = float2(canvas.viewport().size());
		float2 badge_pos = pos + float2(18.0f, 12.0f);
		badge_pos.x = clamp(badge_pos.x, 4.0f, max(4.0f, vp_size.x - text_size.x - 12.0f));
		badge_pos.y = clamp(badge_pos.y, 4.0f, max(4.0f, vp_size.y - text_size.y - 8.0f));

		FRect badge_rect(badge_pos - float2(4.0f, 2.0f), badge_pos + text_size + float2(4.0f, 2.0f));
		canvas.setMaterial({});
		canvas.addFilledRect(badge_rect, FColor(0.06f, 0.06f, 0.05f, 0.84f));
		canvas.addRect(badge_rect, FColor(0.36f, 0.31f, 0.22f, 0.85f));
		font.draw(canvas, badge_pos, {(IColor)col, ColorId::black}, label);
	}
}

} // namespace hud
