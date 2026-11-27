// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.
//
// Frame pacing simulation: OBS produces frames on its clock with a random
// render time, the display scans out on its own (drifting) clock, and the
// presenter picks a frame per vblank. Checks judder, drops and latency.

#include "frame-pacing.hpp"

#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <vector>

namespace {

enum class Mode { Newest, FixedDelay, Adaptive };

struct Result {
	uint64_t irregular = 0, dropped = 0, presented = 0, marginChanges = 0;
	double avgLatencyMs = 0.0;
};

/* renderNs(rng, t) returns the time to render+publish the frame at time t */
Result Run(double fps, double hz, Mode mode, const std::function<double(std::mt19937 &, double)> &renderNs,
	   double seconds = 120.0, double ppm = 50.0, double phaseNs = 3.3e6)
{
	std::mt19937 rng(1234);
	std::uniform_real_distribution<double> wake(0.05e6, 2e6);
	const double frameNs = 1e9 / fps;
	const double vblNs = 1e9 / hz * (1.0 + ppm * 1e-6);
	const int N = 5;
	pacing::Slot ring[N];
	struct Pending {
		uint64_t pub, ts, seq;
	};
	std::vector<Pending> pending;
	pacing::CadenceTracker cad;
	cad.SetExpected(hz / fps);
	pacing::DelayController ctl;
	ctl.Reset(frameNs);

	uint64_t seq = 0, lastSeen = 0;
	double nextFrame = 0.0, latSum = 0.0;
	uint64_t latN = 0;
	int nextSlot = 0;

	for (double v = phaseNs; v < seconds * 1e9; v += vblNs) {
		const double wakeT = v + wake(rng);
		while (nextFrame <= wakeT + 100e6) {
			pending.push_back({(uint64_t)(nextFrame + renderNs(rng, nextFrame)), (uint64_t)nextFrame, ++seq});
			nextFrame += frameNs;
		}
		for (auto it = pending.begin(); it != pending.end();) {
			if (it->pub <= wakeT) {
				ring[nextSlot] = {true, it->ts, it->seq, it->pub};
				nextSlot = (nextSlot + 1) % N;
				it = pending.erase(it);
			} else {
				++it;
			}
		}
		for (auto &s : ring)
			if (s.valid && s.seq > lastSeen) {
				ctl.OnLateness((double)(s.pub - s.ts), (uint64_t)wakeT, frameNs);
				lastSeen = s.seq;
			}

		const uint64_t vb = (uint64_t)(v + vblNs);
		int idx;
		if (mode == Mode::Newest)
			idx = pacing::SelectFrame(ring, N, (uint64_t)wakeT, 0, false);
		else if (mode == Mode::FixedDelay)
			idx = pacing::SelectFrame(ring, N, vb, (uint64_t)(vblNs + frameNs), true);
		else
			idx = pacing::SelectFrame(ring, N, vb, ctl.Delay(vblNs), true);
		if (idx < 0)
			continue;
		cad.OnVblank(ring[idx].seq);
		if (v > 5e9) { /* after warm-up */
			latSum += (double)(vb - ring[idx].ts);
			latN++;
		}
	}
	Result r;
	r.irregular = cad.irregular;
	r.dropped = cad.dropped;
	r.presented = cad.presented;
	r.marginChanges = ctl.changes;
	r.avgLatencyMs = latN ? latSum / latN / 1e6 : 0.0;
	return r;
}

int failures = 0;
void Expect(bool ok, const char *what)
{
	printf("  [%s] %s\n", ok ? " OK " : "FAIL", what);
	failures += !ok;
}

} // namespace

int main()
{
	auto uniform = [](double lo, double hi) {
		return [lo, hi](std::mt19937 &rng, double) { return std::uniform_real_distribution<double>(lo, hi)(rng); };
	};
	const auto heavy = uniform(1e6, 12e6); /* 1..12 ms */
	const auto light = uniform(1e6, 4e6);  /* 1..4 ms */
	/* light scene with a 20 ms spike every 5 s */
	const auto spiky = [](std::mt19937 &rng, double t) {
		const double phase = std::fmod(t, 5e9);
		if (phase < 1e9 / 60.0)
			return 20e6;
		return std::uniform_real_distribution<double>(1e6, 4e6)(rng);
	};

	struct Case {
		double fps, hz;
	} even[] = {{60, 60}, {60000.0 / 1001, 60000.0 / 1001}, {30, 60}, {25, 50}, {60, 120},
		    {24000.0 / 1001, 60000.0 / 1001}};

	printf("Judder with heavy render times (1-12 ms), 2 min, 50 ppm drift:\n");
	for (const Case &c : even) {
		const Result naive = Run(c.fps, c.hz, Mode::Newest, heavy);
		const Result fixed = Run(c.fps, c.hz, Mode::FixedDelay, heavy);
		const Result adapt = Run(c.fps, c.hz, Mode::Adaptive, heavy);
		printf("%7.3f fps -> %7.3f Hz: newest %5llu irregular | fixed %llu/%llu, %.1f ms | adaptive %llu/%llu, "
		       "%.1f ms (%llu margin changes)\n",
		       c.fps, c.hz, (unsigned long long)naive.irregular, (unsigned long long)fixed.irregular,
		       (unsigned long long)fixed.dropped, fixed.avgLatencyMs, (unsigned long long)adapt.irregular,
		       (unsigned long long)adapt.dropped, adapt.avgLatencyMs, (unsigned long long)adapt.marginChanges);
		char what[128];
		snprintf(what, sizeof(what), "%.3f->%.3f adaptive: <= 4 irregular, 0 dropped", c.fps, c.hz);
		Expect(adapt.irregular <= 4 && adapt.dropped == 0, what);
		snprintf(what, sizeof(what), "%.3f->%.3f adaptive latency <= fixed", c.fps, c.hz);
		Expect(adapt.avgLatencyMs <= fixed.avgLatencyMs + 0.5, what);
	}

	printf("Light scene (1-4 ms) at 60 -> 60 Hz, averaged over 8 vblank phases:\n");
	{
		/* frame times and vblanks are both regular grids, so for a given
		 * phase latency moves in whole-frame steps: average over phases */
		double fixedSum = 0.0, adaptSum = 0.0;
		bool judderOk = true;
		for (int k = 0; k < 8; k++) {
			const double phase = (k + 0.5) / 8.0 * (1e9 / 60.0);
			const Result fixed = Run(60, 60, Mode::FixedDelay, light, 60.0, 50.0, phase);
			const Result adapt = Run(60, 60, Mode::Adaptive, light, 60.0, 50.0, phase);
			fixedSum += fixed.avgLatencyMs;
			adaptSum += adapt.avgLatencyMs;
			/* each margin change may shift the choice once */
			judderOk &= adapt.irregular <= adapt.marginChanges + 2 && adapt.dropped <= adapt.marginChanges;
		}
		printf("  average latency: fixed %.1f ms, adaptive %.1f ms\n", fixedSum / 8, adaptSum / 8);
		Expect(adaptSum / 8 < fixedSum / 8 - 6.0, "adaptive saves >= 6 ms on a light scene");
		Expect(judderOk, "light scene: at most one glitch per margin change");
	}

	printf("Light scene with a 20 ms render spike every 5 s (60 -> 60 Hz):\n");
	{
		const Result fixed = Run(60, 60, Mode::FixedDelay, spiky);
		const Result adapt = Run(60, 60, Mode::Adaptive, spiky);
		printf("  fixed: irregular %llu dropped %llu | adaptive: irregular %llu dropped %llu, %.1f ms, %llu "
		       "margin changes\n",
		       (unsigned long long)fixed.irregular, (unsigned long long)fixed.dropped,
		       (unsigned long long)adapt.irregular, (unsigned long long)adapt.dropped, adapt.avgLatencyMs,
		       (unsigned long long)adapt.marginChanges);
		/* the first spike may glitch once; afterwards the margin holds */
		Expect(adapt.irregular <= 4 && adapt.dropped <= 2, "spikes: at most a glitch at the first spike");
	}

	printf("Non-multiple rate 50 fps -> 60 Hz (uneven by nature):\n");
	{
		const Result adapt = Run(50, 60, Mode::Adaptive, heavy);
		printf("  adaptive dropped %llu irregular %llu\n", (unsigned long long)adapt.dropped,
		       (unsigned long long)adapt.irregular);
		Expect(adapt.dropped == 0, "50->60: no frame lost");
	}

	printf(failures ? "%d FAILED\n" : "all passed\n", failures);
	return failures ? 1 : 0;
}
