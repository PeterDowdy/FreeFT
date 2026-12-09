// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "io/video_player.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif
#include <fwk/gfx/font.h>
#include <fwk/gfx/image.h>
#include <fwk/vulkan/vulkan_device.h>

namespace io {

namespace {

constexpr double kVideoFrameInterval = 1.0 / 15.0;

bool isSafeVideoPath(const string &path) {
	if(path.empty())
		return false;
	for(char c : path) {
		switch(c) {
		case '\'':
		case '"':
		case ';':
		case '&':
		case '|':
		case '$':
		case '`':
		case '\n':
		case '\r':
		case '<':
		case '>':
		case '\\':
		case '(':
		case ')':
		case '{':
		case '}':
		case '!':
		case '*':
		case '?':
			return false;
		default:
			break;
		}
	}
	return true;
}

}

VideoPlayer::VideoPlayer() = default;

VideoPlayer::~VideoPlayer() { close(); }

bool VideoPlayer::open(const string &bik_path, int target_w, int target_h) {
	close();

	if(target_w <= 0 || target_h <= 0 || target_w > 4096 || target_h > 4096)
		return false;

	if(!isSafeVideoPath(bik_path))
		return false;

	std::error_code ec;
	if(!std::filesystem::exists(bik_path, ec) || std::filesystem::is_directory(bik_path, ec))
		return false;

	// Extract optional Bink audio track to a PID-unique temporary MP3 before starting video
	{
#ifdef _WIN32
		int pid = _getpid();
#else
		int pid = (int)getpid();
#endif
		const string tmp_audio =
			(std::filesystem::temp_directory_path() / format("freeft_vid_audio_%.mp3", pid))
				.string();
#ifdef _WIN32
		string audio_cmd = format(
			"ffmpeg -y -v error -i \"%\" -vn -ac 2 -ar 44100 -f mp3 \"%\" 2>NUL",
			bik_path, tmp_audio);
#else
		string audio_cmd = format(
			"ffmpeg -y -v error -i \"%\" -vn -ac 2 -ar 44100 -f mp3 \"%\" 2>/dev/null",
			bik_path, tmp_audio);
#endif
		if(std::system(audio_cmd.c_str()) == 0) {
			std::error_code aec;
			auto fsize = std::filesystem::file_size(tmp_audio, aec);
			if(!aec && fsize > 1024) {
				m_audio_tmp_path = tmp_audio;
			} else {
				std::filesystem::remove(tmp_audio, aec);
			}
		}
	}

#ifdef _WIN32
	string cmd = format("ffmpeg -v error -i \"%\" -f rawvideo -pix_fmt rgba -vf scale=%:% -r 15 - 2>NUL",
						bik_path, target_w, target_h);
	m_pipe = _popen(cmd.c_str(), "rb");
#else
	string cmd = format(
		"ffmpeg -v error -i \"%\" -f rawvideo -pix_fmt rgba -vf scale=%:% -r 15 - 2>/dev/null",
		bik_path, target_w, target_h);
	m_pipe = popen(cmd.c_str(), "r");
#endif
	if(!m_pipe) {
		close();
		return false;
	}

	m_width = target_w;
	m_height = target_h;
	m_path = bik_path;
	m_frame_accum = 0.0;
	m_frame_buf.resize(m_width * m_height * 4);

	if(!readAndUploadFrame()) {
		close();
		return false;
	}

	if(!m_audio_tmp_path.empty()) {
		m_audio = audio::playVoice(m_audio_tmp_path, 1.0f);
		if(!m_audio)
			m_audio = audio::playMusic(m_audio_tmp_path, 1.0f);
	}

	m_playing = true;
	return true;
}

void VideoPlayer::close() {
	if(m_audio) {
		m_audio->stop(0.0f);
		m_audio.reset();
	}
	if(!m_audio_tmp_path.empty()) {
		std::error_code ec;
		std::filesystem::remove(m_audio_tmp_path, ec);
		m_audio_tmp_path.clear();
	}
	if(m_pipe) {
#ifdef _WIN32
		_pclose(m_pipe);
#else
		pclose(m_pipe);
#endif
		m_pipe = nullptr;
	}
	m_tex_view.reset();
	m_image.reset();
	m_frame_buf.clear();
	m_path.clear();
	m_width = 0;
	m_height = 0;
	m_frame_accum = 0.0;
	m_playing = false;
}

bool VideoPlayer::readAndUploadFrame() {
	if(!m_pipe || m_width <= 0 || m_height <= 0)
		return false;

	const size_t frame_bytes = (size_t)m_width * (size_t)m_height * 4;
	if((size_t)m_frame_buf.size() != frame_bytes)
		m_frame_buf.resize((int)frame_bytes);

	size_t total_read = 0;
	while(total_read < frame_bytes) {
		size_t n = fread(m_frame_buf.data() + total_read, 1, frame_bytes - total_read, m_pipe);
		if(n == 0)
			return false;
		total_read += n;
	}

	auto font_tex = res::getFont("liberation_16").texture();
	if(!font_tex)
		return false;

	VulkanDevice &device = font_tex->device();
	Image img(int2(m_width, m_height), VColorFormat::rgba8_unorm);
	memcpy(img.data().data(), m_frame_buf.data(), frame_bytes);

	if(!m_image || !m_tex_view || m_image->size().x != m_width || m_image->size().y != m_height) {
		auto vk_img =
			VulkanImage::create(device, {VColorFormat::rgba8_unorm, int2(m_width, m_height)});
		if(!vk_img)
			return false;
		m_image = *vk_img;
		m_tex_view = VulkanImageView::create(m_image);
		if(!m_tex_view)
			return false;
	}

	if(!m_image->upload(img))
		return false;

	return true;
}

void VideoPlayer::update(double time_diff) {
	if(!m_playing || !m_pipe)
		return;

	m_frame_accum += time_diff;
	if(m_frame_accum < kVideoFrameInterval)
		return;

	int steps = 0;
	while(m_frame_accum >= kVideoFrameInterval && steps < 2) {
		m_frame_accum -= kVideoFrameInterval;
		steps++;
		if(!readAndUploadFrame()) {
			close();
			return;
		}
	}
	if(m_frame_accum >= kVideoFrameInterval)
		m_frame_accum = 0.0;
}

void VideoPlayer::draw(Canvas2D &canvas, const FRect &dest_rect) const {
	if(!m_tex_view)
		return;

	canvas.setMaterial(SimpleMaterial(ColorId::white, SimpleBlendingMode::normal));
	canvas.addFilledRect(FRect(canvas.viewport()), FColor(0.0f, 0.0f, 0.0f, 0.88f));

	FRect fit_rect = dest_rect;
	if(m_width > 0 && m_height > 0 && dest_rect.width() > 0.0f && dest_rect.height() > 0.0f) {
		float video_aspect = float(m_width) / float(m_height);
		float dest_aspect = dest_rect.width() / dest_rect.height();
		float draw_w = dest_rect.width();
		float draw_h = dest_rect.height();
		if(dest_aspect > video_aspect)
			draw_w = draw_h * video_aspect;
		else
			draw_h = draw_w / video_aspect;
		float ox = dest_rect.x() + (dest_rect.width() - draw_w) * 0.5f;
		float oy = dest_rect.y() + (dest_rect.height() - draw_h) * 0.5f;
		fit_rect = FRect(float2(ox, oy), float2(ox + draw_w, oy + draw_h));
	}

	FRect frame_rect(fit_rect.min() - float2(4.0f, 4.0f), fit_rect.max() + float2(4.0f, 4.0f));
	canvas.addFilledRect(frame_rect, FColor(0.04f, 0.06f, 0.04f, 0.96f));

	canvas.setMaterial(m_tex_view);
	canvas.addFilledRect(fit_rect, ColorId::white);
	canvas.setMaterial({});

	canvas.addRect(frame_rect, FColor(0.25f, 0.45f, 0.25f, 0.90f));

	const auto &font = res::getFont("liberation_16");
	FRect footer_rect(float2(fit_rect.x(), fit_rect.ey() + 8.0f),
					  float2(fit_rect.ex(), fit_rect.ey() + 32.0f));
	font.draw(canvas, footer_rect,
			  {IColor(210, 225, 210), IColor(0, 0, 0, 220), HAlign::center, VAlign::center},
			  "[ESC / Space / Click to skip]");
}

}
