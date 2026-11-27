// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

/*
 * Frame pacing logic of the vsync presenter, kept free of D3D / OBS so it
 * can be unit tested.
 *
 * Every OBS frame carries its ideal timestamp (obs_get_video_frame_time(),
 * a perfectly regular timeline). Every vblank has a predicted time taken
 * from DXGI frame statistics (also perfectly regular). For the vblank at
 * time V we show the newest frame whose timestamp is <= V - D. Because both
 * sequences are regular, the choice never jitters: a frame is repeated or
 * skipped only when the two clocks truly drift apart, once, evenly spaced.
 * D (about one frame + margin) guarantees the chosen frame has finished
 * rendering, whatever the render time of that particular frame was.
 */

#include <cstddef>
#include <cstdint>

namespace pacing {

struct Slot {
	bool valid = false;
	uint64_t ts = 0;  /* ideal frame time, ns */
	uint64_t seq = 0; /* frame counter */
	uint64_t pub = 0; /* when it was handed over (ns), for lateness */
};

/* returns the slot index to show, or -1 */
inline int SelectFrame(const Slot *frameSlots, size_t n, uint64_t vblank, uint64_t delay, bool smooth)
{
	int best = -1, newest = -1, oldest = -1;
	for (size_t i = 0; i < n; i++) {
		if (!frameSlots[i].valid)
			continue;
		if (newest < 0 || frameSlots[i].seq > frameSlots[newest].seq)
			newest = (int)i;
		if (oldest < 0 || frameSlots[i].seq < frameSlots[oldest].seq)
			oldest = (int)i;
		if (smooth && frameSlots[i].ts + delay <= vblank && (best < 0 || frameSlots[i].seq > frameSlots[best].seq))
			best = (int)i;
	}
	if (!smooth)
		return newest;
	/* nothing old enough (start-up / OBS ran ahead): oldest we have */
	return best >= 0 ? best : oldest;
}

/*
 * Adaptive pacing margin.
 *
 * The frame for vblank V is picked about one refresh P earlier, so it must
 * already be published then: D = P + margin, margin >= worst publish
 * lateness (frame timestamp -> rendered and handed over) + wake-up slack.
 * A fixed margin of one frame is safe but costs latency; a light scene that
 * renders in 3 ms only needs ~7 ms.
 *
 * - raise immediately when a frame is later than the margin allows, or when
 *   the presenter had to wait for the GPU (keyed mutex timeout);
 * - lower only after 10 s in which the margin had at least 2 ms of unused
 *   headroom, so it does not oscillate (every change can shift the frame
 *   choice once, i.e. one repeat or skip).
 */
class DelayController {
public:
	static constexpr double kSlackNs = 3e6;   /* wake-up jitter + copy */
	static constexpr double kWindowNs = 10e9; /* hold time before lowering */

	void Reset(double frameNs)
	{
		margin = frameNs; /* safe start until measured */
		windowPeak = 0.0;
		windowStart = 0;
		changes = 0;
	}

	/* publish lateness of a newly seen frame */
	void OnLateness(double lateNs, uint64_t now, double frameNs)
	{
		if (windowStart == 0)
			windowStart = now;
		if (lateNs > windowPeak)
			windowPeak = lateNs;
		const double need = lateNs + kSlackNs;
		if (need > margin) {
			SetMargin(need + 1e6, frameNs);
			windowStart = now;
			windowPeak = lateNs;
		} else if ((double)(now - windowStart) >= kWindowNs) {
			const double want = windowPeak + kSlackNs + 1e6;
			if (want < margin - 2e6)
				SetMargin(want, frameNs);
			windowStart = now;
			windowPeak = 0.0;
		}
	}

	/* the chosen frame was not finished on the GPU yet */
	void OnGpuWait(uint64_t now, double frameNs)
	{
		SetMargin(margin + frameNs / 4.0, frameNs);
		windowStart = now;
		windowPeak = 0.0;
	}

	uint64_t Delay(double periodNs) const { return (uint64_t)(periodNs + margin); }
	double MarginNs() const { return margin; }
	uint64_t changes = 0;

private:
	void SetMargin(double m, double frameNs)
	{
		const double lo = 2e6, hi = 3.0 * frameNs;
		m = m < lo ? lo : (m > hi ? hi : m);
		if (m != margin)
			changes++;
		margin = m;
	}

	double margin = 16.7e6;
	double windowPeak = 0.0;
	uint64_t windowStart = 0;
};

/* Counts frames shown for an unexpected number of refreshes. */
class CadenceTracker {
public:
	void SetExpected(double refreshesPerFrame) { expected = refreshesPerFrame; }

	void OnVblank(uint64_t seq)
	{
		presented++;
		if (!started) {
			started = true;
			lastSeq = seq;
			hold = 1;
			return;
		}
		if (seq <= lastSeq) {
			/* repeat (or an older fallback frame: counts as glitch) */
			if (seq < lastSeq)
				irregular++;
			hold++;
			return;
		}
		if (seq > lastSeq + 1)
			dropped += seq - lastSeq - 1;
		CheckHold();
		lastSeq = seq;
		hold = 1;
	}

	uint64_t presented = 0;
	uint64_t dropped = 0;     /* frames never shown */
	uint64_t irregular = 0;   /* frames held longer/shorter than the cadence */

private:
	void CheckHold()
	{
		if (expected <= 0.0)
			return;
		/* with an integer ratio every frame must be held exactly N times;
		 * with a fractional ratio floor(N) or ceil(N) are both normal */
		const double lo = (double)(uint64_t)expected;
		const double hi = lo + ((expected - lo) > 1e-3 ? 1.0 : 0.0);
		const double nearInt = expected - lo < 1e-3 ? lo : -1.0;
		if (nearInt > 0.0) {
			if ((double)hold != nearInt)
				irregular++;
		} else if ((double)hold < lo || (double)hold > hi) {
			irregular++;
		}
	}

	double expected = 0.0;
	bool started = false;
	uint64_t lastSeq = 0;
	uint64_t hold = 0;
};

} // namespace pacing
