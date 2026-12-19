// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail list scrolling (bin5, BOS.exe). The window proc turns WM_MOUSEWHEEL into notches =
// wheelDelta / 120 (0x785157, float) and sends it to the widget under the cursor; a widget that
// does not take it passes it to its parent (0x6c56d0 -> event vfunc 0xd8). WListBox, WBOSListBox
// and WInventoryListBox (the loot / trunk / barter item lists and the save list) take it with
// 0x6ce1d0, WTextList with 0x6c84a0, both the same way:
//   scroll = ftol(scroll - notches * 30.0)        (pixels, 0x80afc0 = 30.0)
// then 0x6ce000 clamps it to [0, content - max(1, min(content, page))] (scroll bar range
// +0x158 / +0x15c, page +0x160). An item icon (WIIBase / WIIList, 0x490b40) swallows the wheel
// while an item is being dragged (0x8bc3d8, set by the drag start 0x493a4d), else passes it on
// to its list. Plain windows (WLoot, WBarter, WSaveLoad: 0x401d80) do not scroll anything.
#pragma once

#include <algorithm>

namespace game::retail_list {

constexpr int wheel_px = 30;

inline int clampScroll(int scroll, int content_px, int page_px) {
	int page = std::max(1, std::min(content_px, page_px));
	return std::max(0, std::min(scroll, content_px - page));
}

// New scroll position after `notches` wheel notches (positive = away from the user = up)
inline int wheelScroll(int scroll, int notches, int content_px, int page_px) {
	return clampScroll(int(float(scroll) - float(notches) * float(wheel_px)), content_px, page_px);
}

}
