// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#include "settings.hpp"

#include <algorithm>

void ProgramOutputSettings::Load(obs_data_t *d)
{
	obs_data_set_default_bool(d, "video_enabled", false);
	obs_data_set_default_int(d, "monitor_index", 0);
	obs_data_set_default_bool(d, "windowed", false);
	obs_data_set_default_int(d, "scale_mode", (int)ScaleMode::Lanczos);
	obs_data_set_default_bool(d, "keep_aspect", true);
	obs_data_set_default_int(d, "video_delay_frames", 0);
	obs_data_set_default_bool(d, "hide_cursor", true);
	obs_data_set_default_int(d, "sdr_depth", 1);
	obs_data_set_default_bool(d, "dither", true);
	obs_data_set_default_int(d, "sdr_white_nits", 0);
	obs_data_set_default_bool(d, "vsync_presenter", true);
	obs_data_set_default_bool(d, "smooth_pacing", true);
	obs_data_set_default_bool(d, "match_refresh", false);
	obs_data_set_default_bool(d, "match_resolution", false);
	obs_data_set_default_bool(d, "audio_enabled", false);
	obs_data_set_default_string(d, "audio_device_id", "default");
	obs_data_set_default_int(d, "audio_track", 0);
	obs_data_set_default_int(d, "audio_buffer_ms", 40);
	obs_data_set_default_int(d, "audio_delay_ms", 0);
	obs_data_set_default_bool(d, "autostart", true);

	video_enabled = obs_data_get_bool(d, "video_enabled");
	monitor_name = obs_data_get_string(d, "monitor_name");
	monitor_serial = obs_data_get_string(d, "monitor_serial");
	monitor_model = obs_data_get_string(d, "monitor_model");
	monitor_index = (int)obs_data_get_int(d, "monitor_index");
	windowed = obs_data_get_bool(d, "windowed");
	scale_mode = std::clamp((int)obs_data_get_int(d, "scale_mode"), 0, 3);
	keep_aspect = obs_data_get_bool(d, "keep_aspect");
	video_delay_frames = std::clamp((int)obs_data_get_int(d, "video_delay_frames"), 0, 60);
	hide_cursor = obs_data_get_bool(d, "hide_cursor");
	sdr_depth = std::clamp((int)obs_data_get_int(d, "sdr_depth"), 0, 1);
	dither = obs_data_get_bool(d, "dither");
	sdr_white_nits = (int)obs_data_get_int(d, "sdr_white_nits");
	if (sdr_white_nits != 0)
		sdr_white_nits = std::clamp(sdr_white_nits, 80, 1000);
	vsync_presenter = obs_data_get_bool(d, "vsync_presenter");
	smooth_pacing = obs_data_get_bool(d, "smooth_pacing");
	match_refresh = obs_data_get_bool(d, "match_refresh");
	match_resolution = obs_data_get_bool(d, "match_resolution");

	audio_enabled = obs_data_get_bool(d, "audio_enabled");
	audio_device_id = obs_data_get_string(d, "audio_device_id");
	if (audio_device_id.empty())
		audio_device_id = "default";
	audio_device_name = obs_data_get_string(d, "audio_device_name");
	audio_track = std::clamp((int)obs_data_get_int(d, "audio_track"), 0, 5);
	audio_buffer_ms = std::clamp((int)obs_data_get_int(d, "audio_buffer_ms"), 10, 500);
	audio_delay_ms = std::clamp((int)obs_data_get_int(d, "audio_delay_ms"), 0, 2000);

	autostart = obs_data_get_bool(d, "autostart");
}

void ProgramOutputSettings::Save(obs_data_t *d) const
{
	obs_data_set_bool(d, "video_enabled", video_enabled);
	obs_data_set_string(d, "monitor_name", monitor_name.c_str());
	obs_data_set_string(d, "monitor_serial", monitor_serial.c_str());
	obs_data_set_string(d, "monitor_model", monitor_model.c_str());
	obs_data_set_int(d, "monitor_index", monitor_index);
	obs_data_set_bool(d, "windowed", windowed);
	obs_data_set_int(d, "scale_mode", scale_mode);
	obs_data_set_bool(d, "keep_aspect", keep_aspect);
	obs_data_set_int(d, "video_delay_frames", video_delay_frames);
	obs_data_set_bool(d, "hide_cursor", hide_cursor);
	obs_data_set_int(d, "sdr_depth", sdr_depth);
	obs_data_set_bool(d, "dither", dither);
	obs_data_set_int(d, "sdr_white_nits", sdr_white_nits);
	obs_data_set_bool(d, "vsync_presenter", vsync_presenter);
	obs_data_set_bool(d, "smooth_pacing", smooth_pacing);
	obs_data_set_bool(d, "match_refresh", match_refresh);
	obs_data_set_bool(d, "match_resolution", match_resolution);

	obs_data_set_bool(d, "audio_enabled", audio_enabled);
	obs_data_set_string(d, "audio_device_id", audio_device_id.c_str());
	obs_data_set_string(d, "audio_device_name", audio_device_name.c_str());
	obs_data_set_int(d, "audio_track", audio_track);
	obs_data_set_int(d, "audio_buffer_ms", audio_buffer_ms);
	obs_data_set_int(d, "audio_delay_ms", audio_delay_ms);

	obs_data_set_bool(d, "autostart", autostart);
}
