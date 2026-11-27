// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

#include <cmath>

/*
 * Audio / video alignment.
 *
 * Both latencies are measured from the same origin, the OBS frame/audio
 * timestamp (OBS keeps audio and video timestamps on one clock):
 *   audio: OBS audio buffering + our buffer (incl. extra delay) + device
 *   video: vsync presenter, frame timestamp -> vblank it is scanned out on
 *          (without the video delay ring)
 * The display's own processing delay (TV input lag) is not measurable here.
 *
 * The video can only be delayed in whole frames, so it is delayed by
 * ceil(difference) frames and the remainder (< 1 frame) is added to the
 * audio: picture and sound then match to the millisecond, and the audio is
 * never early (which the eye/ear tolerates much worse than late audio).
 */
namespace avsync {

struct Alignment {
	int videoFrames = 0;
	int audioDelayMs = 0;
};

inline Alignment Compute(double audioTotalMs, int currentAudioDelayMs, double videoLatencyMs, double frameMs)
{
	Alignment a;
	if (frameMs <= 0.0)
		return a;
	const double audioBase = audioTotalMs - currentAudioDelayMs;
	const double diff = audioBase - videoLatencyMs; /* > 0: sound later than picture */
	if (diff <= 0.0) {
		a.audioDelayMs = (int)std::lround(-diff);
		return a;
	}
	a.videoFrames = (int)std::ceil(diff / frameMs - 1e-6);
	a.audioDelayMs = (int)std::lround(a.videoFrames * frameMs - diff);
	return a;
}

} // namespace avsync
