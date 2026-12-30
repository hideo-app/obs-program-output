// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

#include <string>
#include <obs-data.h>

enum class ScaleMode : int {
	Bilinear = 0,
	Bicubic = 1,
	Lanczos = 2,
	Area = 3,
};

struct ProgramOutputSettings {
	/* ---- video ---- */
	bool video_enabled = false;   /* restore on next OBS start (autostart) */
	std::string monitor_name;     /* QScreen::name() of the target display */
	/* EDID identity: QScreen::name() of identical monitors is "Model (1)",
	 * "Model (2)" by enumeration order, which can swap after a reboot */
	std::string monitor_serial;
	std::string monitor_model;
	int monitor_index = 0;        /* fallback when the name is not found */
	bool windowed = false;        /* normal window instead of fullscreen */
	int scale_mode = (int)ScaleMode::Lanczos;
	bool keep_aspect = true;
	int video_delay_frames = 0;   /* delay video to line up with audio */
	bool hide_cursor = true;
	/* Colour pipeline. With Windows HDR on, the output is always FP16
	 * scRGB; on a display reporting >8 bpc it is FP16 as well. These apply
	 * to plain SDR displays and to the HDR white point. */
	int sdr_depth = 1;            /* 0 = 8-bit, 1 = 10-bit swap chain */
	bool dither = true;           /* dither before 8/10-bit quantisation */
	int sdr_white_nits = 0;       /* HDR display: SDR white, 0 = OBS setting */
	/* Timing */
	bool vsync_presenter = true;  /* own vsync'd swap chain + frame pacing */
	bool smooth_pacing = true;    /* +1 frame latency, no timing jitter */
	bool match_refresh = false;   /* switch the display to a multiple of the FPS */
	bool match_resolution = false;/* switch the display to the canvas size */

	/* ---- audio ---- */
	bool audio_enabled = false;   /* restore on next OBS start (autostart) */
	std::string audio_device_id = "default";
	std::string audio_device_name;
	int audio_track = 0;          /* 0..5 -> OBS track 1..6 */
	int audio_buffer_ms = 40;     /* jitter buffer in front of the device */
	int audio_delay_ms = 0;       /* extra delay to line up with video */

	bool autostart = true;

	void Load(obs_data_t *d);
	void Save(obs_data_t *d) const;
};
