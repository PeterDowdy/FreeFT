// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "sys/frame_capture.h"

namespace frame_capture {

namespace {
	bool s_capture_supported = false;
	Maybe<Canvas2D> s_capture_canvas;
	Maybe<Image> s_capture_result;
}

bool supported() { return s_capture_supported; }
void setSupported(bool value) { s_capture_supported = value; }

void submit(Canvas2D canvas) {
	s_capture_canvas = std::move(canvas);
	s_capture_result = none;
}
bool pending() { return !!s_capture_canvas; }
Maybe<Canvas2D> takeSubmitted() {
	auto out = std::move(s_capture_canvas);
	s_capture_canvas = none;
	return out;
}

void setResult(Image image) { s_capture_result = std::move(image); }
bool hasResult() { return !!s_capture_result; }
Maybe<Image> takeResult() {
	auto out = std::move(s_capture_result);
	s_capture_result = none;
	return out;
}
void clear() {
	s_capture_canvas = none;
	s_capture_result = none;
}

}
