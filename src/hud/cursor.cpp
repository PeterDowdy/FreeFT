// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/cursor.h"

#include "res_manager.h"
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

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

void drawTacticalCursor(Canvas2D &canvas, float2 pos, TacticalCursor mode, const string &label) {
	FColor col = cursorColor(mode);
	FColor soft = mulAlpha(col, 0.58f);

	canvas.setMaterial({});
	float prev_width = canvas.segmentWidth();
	canvas.setSegmentWidth(1.6f);

	auto drawDiamond = [&](float r, FColor c) {
		float2 top = pos + float2(0.0f, -r);
		float2 right = pos + float2(r, 0.0f);
		float2 bot = pos + float2(0.0f, r);
		float2 left = pos + float2(-r, 0.0f);
		canvas.addSegment(top, right, c);
		canvas.addSegment(right, bot, c);
		canvas.addSegment(bot, left, c);
		canvas.addSegment(left, top, c);
	};

	switch(mode) {
	case TacticalCursor::move_ok:
	case TacticalCursor::move_far: {
		drawDiamond(8.5f, col);
		if(mode == TacticalCursor::move_far)
			drawDiamond(12.5f, soft);
		canvas.addFilledRect(FRect(pos - float2(1.5f, 1.5f), pos + float2(1.5f, 1.5f)), col);
		break;
	}
	case TacticalCursor::attack: {
		canvas.addSegment(pos + float2(-11.0f, 0.0f), pos + float2(-4.0f, 0.0f), col);
		canvas.addSegment(pos + float2(4.0f, 0.0f), pos + float2(11.0f, 0.0f), col);
		canvas.addSegment(pos + float2(0.0f, -11.0f), pos + float2(0.0f, -4.0f), col);
		canvas.addSegment(pos + float2(0.0f, 4.0f), pos + float2(0.0f, 11.0f), col);
		canvas.addEllipse(pos, float2(7.5f, 7.5f), soft, 20);
		break;
	}
	case TacticalCursor::aimed: {
		canvas.addSegment(pos + float2(-13.0f, 0.0f), pos + float2(-3.0f, 0.0f), col);
		canvas.addSegment(pos + float2(3.0f, 0.0f), pos + float2(13.0f, 0.0f), col);
		canvas.addSegment(pos + float2(0.0f, -13.0f), pos + float2(0.0f, -3.0f), col);
		canvas.addSegment(pos + float2(0.0f, 3.0f), pos + float2(0.0f, 13.0f), col);
		canvas.addEllipse(pos, float2(10.0f, 10.0f), col, 24);
		canvas.addEllipse(pos, float2(5.0f, 5.0f), soft, 16);
		canvas.addFilledRect(FRect(pos - float2(1.5f, 1.5f), pos + float2(1.5f, 1.5f)), col);
		break;
	}
	case TacticalCursor::burst: {
		canvas.addEllipse(pos, float2(10.0f, 10.0f), soft, 20);
		for(int i = -1; i <= 1; i++) {
			float oy = float(i) * 4.5f;
			canvas.addSegment(pos + float2(-11.0f, oy), pos + float2(-5.0f, oy), col);
			canvas.addSegment(pos + float2(5.0f, oy), pos + float2(11.0f, oy), col);
		}
		canvas.addFilledRect(FRect(pos - float2(2.0f, 2.0f), pos + float2(2.0f, 2.0f)), col);
		break;
	}
	case TacticalCursor::grenade: {
		canvas.addEllipse(pos, float2(12.0f, 12.0f), col, 24);
		canvas.addEllipse(pos, float2(6.5f, 6.5f), soft, 16);
		canvas.addSegment(pos + float2(-8.0f, -8.0f), pos + float2(-4.0f, -4.0f), col);
		canvas.addSegment(pos + float2(8.0f, -8.0f), pos + float2(4.0f, -4.0f), col);
		canvas.addSegment(pos + float2(-8.0f, 8.0f), pos + float2(-4.0f, 4.0f), col);
		canvas.addSegment(pos + float2(8.0f, 8.0f), pos + float2(4.0f, 4.0f), col);
		break;
	}
	case TacticalCursor::loot: {
		FRect box(pos - float2(7.0f, 5.5f), pos + float2(7.0f, 5.5f));
		canvas.addRect(box, col);
		canvas.addSegment(pos + float2(-7.0f, -1.0f), pos + float2(7.0f, -1.0f), soft);
		canvas.addSegment(pos + float2(0.0f, -5.5f), pos + float2(0.0f, 5.5f), soft);
		break;
	}
	case TacticalCursor::talk: {
		FRect bubble(pos - float2(8.0f, 6.0f), pos + float2(8.0f, 4.0f));
		canvas.addRect(bubble, col);
		canvas.addSegment(pos + float2(-3.0f, 4.0f), pos + float2(-6.0f, 9.0f), col);
		canvas.addSegment(pos + float2(-6.0f, 9.0f), pos + float2(1.0f, 4.0f), col);
		break;
	}
	case TacticalCursor::lockpick: {
		canvas.addEllipse(pos + float2(0.0f, -3.0f), float2(4.5f, 4.5f), col, 16);
		canvas.addSegment(pos + float2(0.0f, 1.5f), pos + float2(0.0f, 9.5f), col);
		canvas.addSegment(pos + float2(0.0f, 5.5f), pos + float2(4.0f, 5.5f), col);
		canvas.addSegment(pos + float2(0.0f, 8.5f), pos + float2(3.5f, 8.5f), col);
		break;
	}
	case TacticalCursor::traps: {
		float2 top = pos + float2(0.0f, -10.0f);
		float2 bl = pos + float2(-9.5f, 7.5f);
		float2 br = pos + float2(9.5f, 7.5f);
		canvas.addSegment(top, br, col);
		canvas.addSegment(br, bl, col);
		canvas.addSegment(bl, top, col);
		canvas.addSegment(pos + float2(0.0f, -4.5f), pos + float2(0.0f, 2.0f), col);
		canvas.addFilledRect(FRect(pos + float2(-1.2f, 4.0f), pos + float2(1.2f, 6.2f)), col);
		break;
	}
	case TacticalCursor::science: {
		canvas.addSegment(pos + float2(-9.0f, -6.0f), pos + float2(-5.0f, -6.0f), col);
		canvas.addSegment(pos + float2(-9.0f, -6.0f), pos + float2(-9.0f, 6.0f), col);
		canvas.addSegment(pos + float2(-9.0f, 6.0f), pos + float2(-5.0f, 6.0f), col);
		canvas.addSegment(pos + float2(9.0f, -6.0f), pos + float2(5.0f, -6.0f), col);
		canvas.addSegment(pos + float2(9.0f, -6.0f), pos + float2(9.0f, 6.0f), col);
		canvas.addSegment(pos + float2(9.0f, 6.0f), pos + float2(5.0f, 6.0f), col);
		canvas.addEllipse(pos, float2(3.5f, 3.5f), soft, 12);
		break;
	}
	case TacticalCursor::repair: {
		canvas.addSegment(pos + float2(-8.0f, -8.0f), pos + float2(8.0f, 8.0f), col);
		canvas.addSegment(pos + float2(-8.0f, 8.0f), pos + float2(8.0f, -8.0f), soft);
		canvas.addEllipse(pos, float2(6.0f, 6.0f), col, 16);
		break;
	}
	case TacticalCursor::heal: {
		canvas.addEllipse(pos, float2(9.5f, 9.5f), soft, 20);
		canvas.addSegment(pos + float2(-6.0f, 0.0f), pos + float2(6.0f, 0.0f), col);
		canvas.addSegment(pos + float2(0.0f, -6.0f), pos + float2(0.0f, 6.0f), col);
		break;
	}
	case TacticalCursor::steal: {
		drawDiamond(9.0f, col);
		canvas.addSegment(pos + float2(-4.0f, 0.0f), pos + float2(4.0f, 0.0f), soft);
		canvas.addSegment(pos + float2(0.0f, -4.0f), pos + float2(0.0f, 4.0f), soft);
		break;
	}
	case TacticalCursor::vehicle: {
		canvas.addEllipse(pos, float2(9.5f, 9.5f), col, 20);
		canvas.addEllipse(pos, float2(3.5f, 3.5f), soft, 12);
		canvas.addSegment(pos + float2(-9.0f, 0.0f), pos + float2(-3.5f, 0.0f), col);
		canvas.addSegment(pos + float2(3.5f, 0.0f), pos + float2(9.0f, 0.0f), col);
		canvas.addSegment(pos + float2(0.0f, 3.5f), pos + float2(0.0f, 9.0f), col);
		break;
	}
	case TacticalCursor::exit_grid: {
		canvas.addSegment(pos + float2(-8.0f, 0.0f), pos + float2(8.0f, 0.0f), col);
		canvas.addSegment(pos + float2(2.0f, -6.0f), pos + float2(8.0f, 0.0f), col);
		canvas.addSegment(pos + float2(2.0f, 6.0f), pos + float2(8.0f, 0.0f), col);
		canvas.addSegment(pos + float2(-8.0f, -7.0f), pos + float2(-8.0f, 7.0f), soft);
		break;
	}
	case TacticalCursor::blocked: {
		canvas.addEllipse(pos, float2(8.5f, 8.5f), soft, 18);
		canvas.addSegment(pos + float2(-6.0f, -6.0f), pos + float2(6.0f, 6.0f), col);
		canvas.addSegment(pos + float2(-6.0f, 6.0f), pos + float2(6.0f, -6.0f), col);
		break;
	}
	}

	canvas.setSegmentWidth(prev_width);

	if(!label.empty()) {
		auto &font = res::getFont("liberation_16");
		float2 text_size = float2(font.evalExtents(label).size());
		float2 vp_size = float2(canvas.viewport().size());
		float2 badge_pos = pos + float2(14.0f, 10.0f);
		badge_pos.x = clamp(badge_pos.x, 4.0f, max(4.0f, vp_size.x - text_size.x - 12.0f));
		badge_pos.y = clamp(badge_pos.y, 4.0f, max(4.0f, vp_size.y - text_size.y - 8.0f));

		FRect badge_rect(badge_pos - float2(4.0f, 2.0f), badge_pos + text_size + float2(4.0f, 2.0f));
		canvas.setMaterial({});
		canvas.addFilledRect(badge_rect, FColor(0.04f, 0.05f, 0.06f, 0.80f));
		canvas.addRect(badge_rect, mulAlpha(col, 0.78f));
		font.draw(canvas, badge_pos, {(IColor)col, ColorId::black}, label);
	}
}

} // namespace hud
