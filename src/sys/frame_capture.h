// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

// Off-screen frame capture for the save-game pictures (retail stores a picture of the game view
// with every save). The game submits a canvas; GfxDevice draws it into an off-screen image along
// with the next frame and reads the pixels back.

#include "base.h"
#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/image.h>

namespace frame_capture {

// True when a GfxDevice can read frames back (false in the headless tools / tests)
bool supported();
void setSupported(bool);

void submit(Canvas2D canvas);
bool pending();
Maybe<Canvas2D> takeSubmitted();

void setResult(Image);
bool hasResult();
Maybe<Image> takeResult();
void clear();

}
