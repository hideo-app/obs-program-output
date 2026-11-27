// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <obs.h>

#include "resampler.hpp"

/*
 * Sends one OBS output track (the real program mix: per-source volume,
 * filters, mute, transition audio fades, "fade to black"...) to a WASAPI
 * render device.
 *
 * This is NOT the audio monitor: OBS monitoring taps every source before
 * the mixer, so it ignores transition fades. Here we register a raw audio
 * callback on the mixer track itself, exactly what a recording/stream on
 * that track receives.
 */
class ProgramAudioOutput {
public:
	struct Stats {
		bool running = false;
		bool deviceOpen = false;
		double obsLagMs = 0.0;     /* OBS audio buffering (mixer -> us) */
		double bufferedMs = 0.0;   /* our jitter buffer */
		double deviceMs = 0.0;     /* queued in the device + its latency */
		double ratioPpm = 0.0;     /* adaptive resampler correction */
		uint64_t underruns = 0;
		uint64_t resyncs = 0;      /* hard jumps (delay change, big gap) */
		std::string error;
	};

	ProgramAudioOutput() = default;
	~ProgramAudioOutput();

	bool Start(const std::string &deviceId, int track, int bufferMs, int delayMs);
	void Stop();
	bool Active() const { return running; }

	/* live-adjustable without restarting the device */
	void SetDelayMs(int ms) { delayMs = ms; }
	void SetBufferMs(int ms) { bufferMs = ms; }

	Stats GetStats();

private:
	static void AudioCallback(void *param, size_t mix_idx, struct audio_data *data);
	void OnAudio(const struct audio_data *data);
	void ThreadMain();
	bool RunDevice(); /* returns false on fatal error, true to retry */

	size_t RingSize() const { return ringCount; }
	void RingWrite(const float *src, size_t frames);
	size_t RingRead(float *dst, size_t frames);
	void RingDrop(size_t frames);

	std::atomic<bool> running{false};
	std::thread thread;
	void *stopEvent = nullptr; /* HANDLE */

	std::string deviceId;
	int track = 0;
	uint32_t sampleRate = 48000;
	uint32_t channels = 2;
	enum speaker_layout speakers = SPEAKERS_STEREO;
	std::atomic<int> bufferMs{40};
	std::atomic<int> delayMs{0};

	/* interleaved float ring buffer, in frames */
	std::mutex ringMutex;
	std::vector<float> ring;
	size_t ringCap = 0;
	size_t ringHead = 0; /* read position (frames) */
	size_t ringCount = 0;

	AdaptiveResampler resampler; /* render thread only */

	std::mutex statsMutex;
	Stats stats;
	std::atomic<int64_t> obsLagNs{0};
};
