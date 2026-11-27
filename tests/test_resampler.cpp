// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.
//
// Resampler accuracy: sines through a continuously varying ratio (worst
// case +-0.3 %), compared with the ideal signal at the exact positions.

#include "resampler.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

int main()
{
	const double fs = 48000.0, pi = 3.14159265358979323846;
	struct Case {
		double freq, maxRmsDb;
	} cases[] = {{100, -100}, {1000, -95}, {10000, -90}, {18000, -90}, {20000, -84}};
	int failures = 0;

	for (const Case &c : cases) {
		AdaptiveResampler rs;
		rs.Init(2);
		size_t inIdx = 0;
		double gpos = 0.0, errSq = 0.0;
		size_t nErr = 0;
		std::vector<float> out;
		for (int blk = 0; blk < 2000; blk++) {
			const size_t n = 400 + (size_t)(blk * 37) % 160;
			const double ratio = 1.0 + 0.003 * std::sin(blk * 0.01);
			const size_t need = rs.InputNeeded(n, ratio);
			float *dst = rs.AppendInput(need);
			for (size_t i = 0; i < need; i++, inIdx++) {
				const float v = (float)(0.9 * std::sin(2 * pi * c.freq * inIdx / fs));
				dst[i * 2] = v;
				dst[i * 2 + 1] = -v;
			}
			out.resize(n * 2);
			rs.Process(out.data(), n, ratio);
			for (size_t i = 0; i < n && blk > 2; i++) {
				const double ideal = 0.9 * std::sin(2 * pi * c.freq * (gpos + i * ratio) / fs);
				const double e1 = out[i * 2] - ideal, e2 = out[i * 2 + 1] + ideal;
				errSq += e1 * e1 + e2 * e2;
				nErr += 2;
			}
			gpos += n * ratio;
		}
		const double rmsDb = 20.0 * std::log10(std::sqrt(errSq / nErr) + 1e-20);
		const bool ok = rmsDb <= c.maxRmsDb;
		printf("  [%s] %6.0f Hz: error %.1f dB (limit %.0f dB)\n", ok ? " OK " : "FAIL", c.freq, rmsDb,
		       c.maxRmsDb);
		failures += !ok;
	}

	/* ratio exactly 1: the latency must be exactly HALF-1 frames and the
	 * signal otherwise untouched (DC gain 1) */
	{
		AdaptiveResampler rs;
		rs.Init(1);
		float *dst = rs.AppendInput(rs.InputNeeded(256, 1.0));
		const size_t need = rs.InputNeeded(256, 1.0);
		(void)need;
		for (int i = 0; i < AdaptiveResampler::HALF + 256; i++)
			dst[i] = 0.5f;
		float out[256];
		rs.Process(out, 256, 1.0);
		const bool ok = std::fabs(out[255] - 0.5f) < 1e-4f;
		printf("  [%s] DC gain at ratio 1: %.6f\n", ok ? " OK " : "FAIL", out[255]);
		failures += !ok;
	}

	printf(failures ? "%d FAILED\n" : "all passed\n", failures);
	return failures ? 1 : 0;
}
