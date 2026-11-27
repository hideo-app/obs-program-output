// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

#include "settings.hpp"
#include "audio-output.hpp"

class QScreen;

namespace po {

ProgramOutputSettings &Settings();
void SaveSettings();

bool VideoActive();
void StartVideo();
void StopVideo();
void ApplyVideoLive(); /* scale / aspect / delay / cursor, no restart */

struct VideoStatus {
	bool valid = false;
	int space = 0;        /* gs_color_space of the swap chain */
	bool tenBit = false;
	bool dither = false;
	bool hdrCanvas = false;
	uint32_t cx = 0, cy = 0;
};
VideoStatus GetVideoStatus();

struct TimingStatus {
	bool presenter = false;     /* vsync presenter active */
	bool vblankTiming = false;
	double refreshHz = 0.0;
	double fps = 0.0;
	uint64_t presented = 0, dropped = 0, irregular = 0;
	double latencyMs = 0.0;
	double marginMs = 0.0;
	uint64_t gpuWaits = 0;
	bool crossAdapter = false;
	std::string renderGpu, outputGpu;
	std::string modeInfo;      /* display mode switch result */
	std::string error;
};
TimingStatus GetTimingStatus();

bool AudioActive();
void StartAudio();
void StopAudio();
void ApplyAudioLive(); /* delay / buffer, no restart */
ProgramAudioOutput::Stats AudioStats();

QScreen *FindScreen(const ProgramOutputSettings &s);
void RefreshDialog();

} // namespace po
