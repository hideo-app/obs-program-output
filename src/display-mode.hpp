// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

#include <cstdint>
#include <string>

/*
 * Temporarily switches a monitor to the mode that best fits the OBS canvas:
 * the canvas resolution (for 1:1 output) and a refresh rate that is an
 * integer multiple of the canvas FPS (e.g. 59.94 fps -> 59.94/119.88 Hz,
 * 25 fps -> 50/100 Hz), so every frame is held for the same number of
 * refreshes. The change uses CDS_FULLSCREEN: it is never written to the
 * registry and Windows reverts it when OBS exits or crashes.
 */
struct DisplayModeChange {
	bool changed = false;
	std::wstring device;     /* \\.\DISPLAYn */
	std::string description; /* for the log / dialog */
};

/* `monitor` is an HMONITOR */
DisplayModeChange MatchDisplayMode(void *monitor, uint32_t width, uint32_t height, uint32_t fpsNum,
				   uint32_t fpsDen, bool matchResolution, bool matchRefresh);

void RestoreDisplayMode(const DisplayModeChange &change);

/* integer Hz of the current mode of the monitor (0 if unknown) */
uint32_t CurrentRefreshHz(void *monitor);
