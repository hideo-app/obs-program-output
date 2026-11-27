// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

#include <obs.h>

#include "frame-pacing.hpp"

/*
 * Dedicated vsync presenter.
 *
 * OBS draws its displays (projectors) from the graphics thread at the canvas
 * rate and simply skips a display whose swap chain is not ready, so frames
 * get dropped / repeated irregularly whenever the render timing gets close
 * to a vblank. Here the picture is rendered by OBS into shared textures
 * (one per frame, a small ring) and a separate thread with its own D3D11
 * device and swap chain presents exactly once per refresh (Present(1)),
 * picking the frame by timestamp against the predicted vblank time.
 *
 * The OBS side (VideoOutputWindow) asks GetTarget() what size / format to
 * render, creates the shared textures, PublishSlots() them once and then
 * PublishFrame() for every rendered frame.
 */
class VsyncPresenter {
public:
	static constexpr int SLOTS = 5;

	struct Target {
		bool valid = false;
		uint64_t gen = 0;
		uint32_t cx = 0, cy = 0;
		gs_color_format format = GS_BGRA;
		gs_color_space space = GS_CS_SRGB;
	};

	struct Stats {
		bool running = false;
		bool vblankTiming = false; /* DXGI frame statistics available */
		double refreshHz = 0.0;
		double fps = 0.0;
		uint64_t presented = 0;
		uint64_t dropped = 0;
		uint64_t irregular = 0;
		double latencyMs = 0.0; /* frame timestamp -> scan-out (avg) */
		double marginMs = 0.0;  /* adaptive pacing margin */
		uint64_t gpuWaits = 0;  /* chosen frame not finished on the GPU */
		/* the display hangs off another GPU than the one OBS renders on
		 * (hybrid laptops): Windows copies every frame between GPUs */
		bool crossAdapter = false;
		std::string renderGpu, outputGpu;
		std::string error;
	};

	VsyncPresenter() = default;
	~VsyncPresenter();

	/* adapter: IDXGIAdapter* of the OBS device (AddRef'd internally) */
	bool Start(void *hwnd, void *adapter, uint32_t cx, uint32_t cy, bool tenBit, bool smooth);
	void Stop();
	bool Running() const { return running; }

	void Resize(uint32_t cx, uint32_t cy);
	void SetSmooth(bool on) { smooth = on; }
	void RecheckColor() { recheck = true; }

	/* OBS graphics thread */
	Target GetTarget();
	void PublishSlots(uint64_t gen, const uint32_t handles[SLOTS]);
	void PublishFrame(int slot, uint64_t ts, uint64_t seq);

	Stats GetStats();

private:
	void ThreadMain();
	bool RunDevice();

	std::thread thread;
	std::atomic<bool> running{false};
	void *stopEvent = nullptr;
	void *hwnd = nullptr;
	void *adapter = nullptr;
	bool tenBit = true;
	std::atomic<bool> smooth{true};
	std::atomic<bool> recheck{false};

	std::atomic<uint32_t> wantCX{0}, wantCY{0};

	std::mutex mutex; /* everything below */
	Target target;
	uint64_t slotsGen = 0;
	uint32_t slotHandles[SLOTS] = {};
	pacing::Slot frameSlots[SLOTS];
	Stats stats;
};
