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
