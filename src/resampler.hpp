// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

/*
 * Variable-ratio, band-limited resampler for clock-drift correction.
 *
 * 64-tap Kaiser-windowed sinc, 512 polyphase phases with linear
 * interpolation between adjacent phases. Meant for ratios very close to 1
 * (a few hundred ppm), where it is transparent: flat to ~20 kHz at 48 kHz,
 * stop band below -80 dB, 32 frames (~0.7 ms at 48 kHz) of added latency.
 *
 * ratio = input frames consumed per output frame
 *   ratio > 1 -> consume faster (buffer too full)
 *   ratio < 1 -> consume slower (buffer running low)
 */
class AdaptiveResampler {
public:
	static constexpr int HALF = 32;          /* taps on each side */
	static constexpr int TAPS = HALF * 2;
	static constexpr int PHASES = 512;

	void Init(uint32_t channels);
	void Reset();

	/* input frames that must be appended before Process(n, ratio) */
	size_t InputNeeded(size_t outFrames, double ratio) const;

	/* returns a pointer where `frames` interleaved frames can be written */
	float *AppendInput(size_t frames);

	void Process(float *out, size_t outFrames, double ratio);

	/* input frames held but not consumed yet (counts toward latency) */
	double Pending() const { return (double)bufFrames - pos; }

private:
	uint32_t channels = 2;
	std::vector<float> table; /* (PHASES + 1) * TAPS */
	std::vector<float> buf;   /* interleaved input history + lookahead */
	size_t bufFrames = 0;
	double pos = 0.0;         /* read position in buf (frames) */
	float coef[TAPS];
};
