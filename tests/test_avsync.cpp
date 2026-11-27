// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.
//
// A/V alignment: after applying the suggestion picture and sound match.

#include "av-sync.hpp"
#include <cstdio>
#include <cmath>

static int fails = 0;
static void Check(const char *name, double audioTotal, int audioDelay, double video, double frame)
{
	avsync::Alignment a = avsync::Compute(audioTotal, audioDelay, video, frame);
	/* after applying: picture = video + frames*frame, sound = audioTotal - audioDelay + newAudioDelay */
	const double picture = video + a.videoFrames * frame;
	const double sound = audioTotal - audioDelay + a.audioDelayMs;
	const double err = sound - picture;
	const bool ok = std::fabs(err) <= 0.5 && a.audioDelayMs >= 0 && a.videoFrames >= 0 &&
			a.audioDelayMs < frame + 0.5 + (video > audioTotal - audioDelay ? 1e9 : 0);
	printf("%-34s -> video +%d frames, audio %d ms | picture %.1f sound %.1f err %+.1f %s\n", name,
	       a.videoFrames, a.audioDelayMs, picture, sound, err, ok ? "OK" : "FAIL");
	fails += !ok;
}

int main()
{
	const double f60 = 1000.0 / 60, f2997 = 1001.0 / 30;
	Check("audio 120ms, video 35ms, 60fps", 120, 0, 35, f60);
	Check("same, extra audio already 10ms", 130, 10, 35, f60);
	Check("audio exactly 2 frames later", 35 + 2 * f60, 0, 35, f60);
	Check("video later than audio", 30, 0, 50, f60);
	Check("29.97 fps, audio 200ms video 50ms", 200, 0, 50, f2997);
	/* stability: applying the result and recomputing must give the same */
	avsync::Alignment a = avsync::Compute(120, 0, 35, f60);
	avsync::Alignment b = avsync::Compute(120 + a.audioDelayMs, a.audioDelayMs, 35, f60);
	const bool stable = a.videoFrames == b.videoFrames && a.audioDelayMs == b.audioDelayMs;
	printf("stable after applying: %s\n", stable ? "OK" : "FAIL");
	fails += !stable;
	printf(fails ? "%d FAILED\n" : "all passed\n", fails);
	return fails;
}
