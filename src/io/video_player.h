// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#pragma once

#include "audio/device.h"
#include "base.h"
#include <atomic>
#include <cstdio>
#include <mutex>
#include <thread>
#include <fwk/gfx/canvas_2d.h>
#include <fwk/vulkan/vulkan_image.h>

namespace io {

class VideoPlayer {
  public:
	VideoPlayer();
	~VideoPlayer();
	VideoPlayer(const VideoPlayer &) = delete;
	void operator=(const VideoPlayer &) = delete;

	bool open(const string &bik_path, int target_w = 640, int target_h = 480);
	void close();
	bool isPlaying() const { return m_playing; }
	void update(double time_diff);
	void draw(Canvas2D &canvas, const FRect &dest_rect) const;
	const string &currentPath() const { return m_path; }

  private:
	void decodeLoop(string bik_path, int target_w, int target_h);
	bool uploadCurrentFrame();

	std::thread m_decode_thread;
	mutable std::mutex m_mutex;
	std::atomic<bool> m_stop_requested{false};
	std::atomic<bool> m_eof{false};
	std::atomic<bool> m_audio_ready{false};

	PVImage m_image;
	PVImageView m_tex_view;
	audio::PPlayback m_audio;
	string m_audio_tmp_path;
	bool m_audio_started = false;
	PodVector<u8> m_pending_frame_buf;
	bool m_has_new_frame = false;
	PodVector<u8> m_frame_buf;
	string m_path;
	int m_width = 0;
	int m_height = 0;
	double m_frame_accum = 0.0;
	bool m_playing = false;
};

}
