// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "gfx_device.h"

#include "sys/frame_capture.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_video.h>

#include <fwk/gfx/canvas_2d.h>
#include <fwk/vulkan/vulkan_buffer.h>
#include <fwk/vulkan/vulkan_command_queue.h>
#include <fwk/vulkan/vulkan_device.h>
#include <fwk/vulkan/vulkan_image.h>
#include <fwk/vulkan/vulkan_instance.h>
#include <fwk/vulkan/vulkan_internal.h>
#include <fwk/vulkan/vulkan_memory_manager.h>
#include <fwk/vulkan/vulkan_swap_chain.h>
#include <fwk/vulkan/vulkan_window.h>

Ex<GfxDevice> GfxDevice::create(ZStr name, const Config &config) {
	auto title = format("FreeFT::%; built " __DATE__ " " __TIME__, name);

	VInstanceSetup setup;
	auto window_flags = VWindowFlag::resizable | VWindowFlag::allow_hidpi |
						VWindowFlag::sleep_when_minimized |
						mask(!config.window_pos, VWindowFlag::centered) |
						mask(config.fullscreen_on, VWindowFlag::fullscreen);

	VSwapChainSetup swap_chain_setup;
	// TODO: UI is configured for Unorm, shouldn't we use SRGB by default?
	swap_chain_setup.preferred_formats = {VK_FORMAT_B8G8R8A8_UNORM};
	swap_chain_setup.preferred_present_mode = VPresentMode::immediate;
	swap_chain_setup.usage =
		VImageUsage::color_att | VImageUsage::storage | VImageUsage::transfer_dst;
	frame_capture::setSupported(true);
	swap_chain_setup.initial_layout = VImageLayout::general;

#ifdef NDEBUG
	bool debug_mode = false;
#else
	bool debug_mode = true;
#endif

	if(debug_mode) {
		setup.debug_levels = all<VDebugLevel>;
		setup.debug_types = all<VDebugType>;
	}

	// TODO: create instance on a thread, in the meantime load resources?
	auto instance = EX_PASS(VulkanInstance::create(setup));
	IRect window_rect(config.resolution);
	if(config.window_pos)
		window_rect += *config.window_pos;

	// TODO: better window setup
	auto window = EX_PASS(VulkanWindow::create(instance, title, window_rect, window_flags));
	{
		int win_count = 0;
		if(SDL_Window **wins = SDL_GetWindows(&win_count)) {
			for(int i = 0; i < win_count; i++)
				SDL_StartTextInput(wins[i]);
			SDL_free(wins);
		}
	}

	// TODO: prefer integrated device
	VDeviceSetup dev_setup;
	dev_setup.allow_descriptor_update_after_bind = true;
	auto pref_device = instance->preferredDevice(window->surfaceHandle(), &dev_setup.queues);
	if(!pref_device)
		return ERROR("Couldn't find a suitable Vulkan device");
	auto device = EX_PASS(instance->createDevice(*pref_device, dev_setup));
	auto phys_info = instance->info(device->physId());
	print("Selected Vulkan physical device: %\nDriver version: %\n",
		  phys_info.properties.deviceName, phys_info.properties.driverVersion);
	device->addSwapChain(EX_PASS(VulkanSwapChain::create(*device, window, swap_chain_setup)));

	Dynamic<ShaderCompiler> compiler;
	compiler.emplace();
	return GfxDevice{std::move(compiler), instance, device, window};
}

// Draws a captured canvas into an off-screen image and copies it into a host buffer
// (save-game pictures, frame_capture.h). The image has to live until the frame is finished.
static Ex<Pair<PVImage, PVBuffer>> recordFrameCapture(VulkanDevice &device, ShaderCompiler &compiler,
													   Canvas2D &canvas, VColorFormat format) {
	auto &cmds = device.cmdQueue();
	int2 size = canvas.viewport().size();
	if(size.x <= 0 || size.y <= 0)
		return ERROR("Empty capture viewport");
	auto image = EX_PASS(VulkanImage::create(
		device, VImageSetup(format, size, VImageUsage::color_att | VImageUsage::transfer_src)));
	auto view = VulkanImageView::create(image);
	auto render_pass = device.getRenderPass({{format, VSimpleSync::clear}});
	auto dc = EX_PASS(canvas.genDrawCall(compiler, device, render_pass));
	auto fb = device.getFramebuffer({view}, render_pass);
	cmds.beginRenderPass(fb, render_pass, none, {FColor(0.0, 0.0, 0.0)});
	cmds.setViewport(IRect(size));
	cmds.setScissor(none);
	dc.render(device);
	cmds.endRenderPass();

	image->transitionLayout(VImageLayout::transfer_src);
	auto buffer = EX_PASS(VulkanBuffer::create(device, u64(size.x) * size.y * 4,
											   VBufferUsage::transfer_dst, VMemoryUsage::host));
	VkBufferImageCopy region{};
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.layerCount = 1;
	region.imageExtent = {uint(size.x), uint(size.y), 1};
	vkCmdCopyImageToBuffer(cmds.bufferHandle(), image->handle(),
						   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer->handle(), 1, &region);
	VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	vkCmdPipelineBarrier(cmds.bufferHandle(), VK_PIPELINE_STAGE_TRANSFER_BIT,
						 VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
	return pair(image, buffer);
}

Ex<> GfxDevice::drawFrame(Canvas2D &canvas) {
	auto &device = *device_ref;
	auto &cmds = device.cmdQueue();
	auto swap_chain = device.swapChain();
	EXPECT(device.beginFrame());

	Maybe<Pair<PVImage, PVBuffer>> capture;
	int2 capture_size;
	if(auto capture_canvas = frame_capture::takeSubmitted()) {
		capture_size = capture_canvas->viewport().size();
		auto result = recordFrameCapture(device, *compiler, *capture_canvas, swap_chain->format());
		if(result)
			capture = *result;
		else
			print("Frame capture failed: %\n", result.error());
	}

	if(swap_chain->status() == VSwapChainStatus::image_acquired) {
		// Drawing only if swap chain is available
		auto render_pass =
			device.getRenderPass({{swap_chain->format(), VSimpleSync::clear_present}});
		auto dc = EX_PASS(canvas.genDrawCall(*compiler, device, render_pass));
		auto fb = device.getFramebuffer({swap_chain->acquiredImage()});

		cmds.beginRenderPass(fb, render_pass, none, {FColor(0.0, 0.0, 0.0)});
		cmds.setViewport(IRect(swap_chain->size()));
		cmds.setScissor(none);

		dc.render(device);
		cmds.endRenderPass();
	}
	auto result = device.finishFrame();
	if(capture) {
		// Wait for the copy; one stall per save is fine
		cmds.finish();
		auto memory = device.memory().readAccessMemory(capture->second->memoryBlock());
		bool bgra = isOneOf(swap_chain->format(), VColorFormat::bgra8_unorm, VColorFormat::bgra8_srgb);
		PodVector<IColor> pixels(capture_size.x * capture_size.y);
		auto *src = (const u8 *)memory.data();
		for(int i = 0; i < pixels.size(); i++, src += 4)
			pixels[i] = bgra ? IColor(src[2], src[1], src[0], 255) : IColor(src[0], src[1], src[2], 255);
		frame_capture::setResult(Image(std::move(pixels), capture_size, VColorFormat::rgba8_unorm));
	}
	return result;
}

void applyDisplayMode(GfxDevice &gfx) {
	Config cfg("game");
	auto &window = *gfx.window_ref;
	if(!window.isFullscreen() && cfg.resolution.x >= 640 && cfg.resolution.y >= 480 &&
	   cfg.resolution != window.size())
		window.setSize(cfg.resolution);
}
