// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#include "resampler.hpp"

#include <cmath>
#include <cstring>

static double BesselI0(double x)
{
	double sum = 1.0, term = 1.0;
	const double q = x * x / 4.0;
	for (int k = 1; k < 64; k++) {
		term *= q / ((double)k * k);
		sum += term;
		if (term < sum * 1e-17)
			break;
	}
	return sum;
}

void AdaptiveResampler::Init(uint32_t ch)
{
	channels = ch ? ch : 2;

	/* cutoff as a fraction of Nyquist: flat to ~0.42 fs, the transition
	 * band ends at Nyquist so nothing audible is filtered or aliased */
	const double fc = 0.92;
	const double beta = 8.0;
	const double i0b = BesselI0(beta);
	const double pi = 3.14159265358979323846;

	table.assign((size_t)(PHASES + 1) * TAPS, 0.0f);
	for (int p = 0; p <= PHASES; p++) {
		const double frac = (double)p / PHASES;
		double row[TAPS];
		double sum = 0.0;
		for (int m = 0; m < TAPS; m++) {
			/* tap m multiplies x[k - (HALF-1) + m]; distance from the
			 * interpolation point k + frac */
			const double d = (double)(m - (HALF - 1)) - frac;
			const double x = d / HALF;
			double w = 0.0;
			if (std::fabs(x) < 1.0)
				w = BesselI0(beta * std::sqrt(1.0 - x * x)) / i0b;
			const double a = pi * fc * d;
			const double s = std::fabs(a) < 1e-12 ? 1.0 : std::sin(a) / a;
			row[m] = fc * s * w;
			sum += row[m];
		}
		/* unity DC gain on every phase */
		for (int m = 0; m < TAPS; m++)
			table[(size_t)p * TAPS + m] = (float)(row[m] / sum);
	}

	Reset();
}

void AdaptiveResampler::Reset()
{
	/* HALF-1 frames of silent history so the first output is valid */
	bufFrames = HALF - 1;
	buf.assign(bufFrames * channels, 0.0f);
	pos = (double)(HALF - 1);
}

size_t AdaptiveResampler::InputNeeded(size_t outFrames, double ratio) const
{
	if (!outFrames)
		return 0;
	const double last = pos + (double)(outFrames - 1) * ratio;
	const size_t needed = (size_t)std::floor(last) + HALF + 1;
	return needed > bufFrames ? needed - bufFrames : 0;
}

float *AdaptiveResampler::AppendInput(size_t frames)
{
	buf.resize((bufFrames + frames) * channels);
	float *p = buf.data() + bufFrames * channels;
	bufFrames += frames;
	return p;
}

void AdaptiveResampler::Process(float *out, size_t outFrames, double ratio)
{
	const float *in = buf.data();
	const uint32_t ch = channels;

	for (size_t i = 0; i < outFrames; i++) {
		const double p = pos + (double)i * ratio;
		const size_t k = (size_t)p;
		const double phase = (p - (double)k) * PHASES;
		const int ph = (int)phase;
		const float t = (float)(phase - ph);

		const float *c0 = &table[(size_t)ph * TAPS];
		const float *c1 = c0 + TAPS;
		for (int m = 0; m < TAPS; m++)
			coef[m] = c0[m] + (c1[m] - c0[m]) * t;

		const float *x = in + (k - (HALF - 1)) * ch;
		float *o = out + i * ch;
		for (uint32_t c = 0; c < ch; c++) {
			float acc = 0.0f;
			const float *xc = x + c;
			for (int m = 0; m < TAPS; m++)
				acc += coef[m] * xc[(size_t)m * ch];
			o[c] = acc;
		}
	}

	/* advance and discard what is no longer needed as history */
	pos += (double)outFrames * ratio;
	const size_t k = (size_t)pos;
	const size_t discard = k - (HALF - 1);
	if (discard > 0) {
		const size_t keep = bufFrames - discard;
		memmove(buf.data(), buf.data() + discard * ch, keep * ch * sizeof(float));
		bufFrames = keep;
		buf.resize(keep * ch);
		pos -= (double)discard;
	}
}
