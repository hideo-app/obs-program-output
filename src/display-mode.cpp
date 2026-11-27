// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "display-mode.hpp"

#include <cmath>
#include <cstdio>
#include <set>

#include <obs-module.h>

static bool MonitorDevice(void *monitor, std::wstring &device)
{
	MONITORINFOEXW mi = {};
	mi.cbSize = sizeof(mi);
	if (!monitor || !GetMonitorInfoW((HMONITOR)monitor, &mi))
		return false;
	device = mi.szDevice;
	return true;
}

static std::string Narrow(const std::wstring &w)
{
	if (w.empty())
		return {};
	int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string s((size_t)len, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), len, nullptr, nullptr);
	return s;
}

/* Windows lists fractional NTSC rates as the integer below them:
 * 59 = 59.94 Hz, 29 = 29.97, 23 = 23.976, 119 = 119.88 ... */
static std::set<DWORD> CandidateRates(uint32_t fpsNum, uint32_t fpsDen)
{
	std::set<DWORD> rates;
	if (!fpsNum || !fpsDen)
		return rates;
	const double fps = (double)fpsNum / fpsDen;
	/* OBS stores NTSC rates as N*1000/1001 (60000/1001 = 59.94) */
	const bool ntsc = fpsDen % 1001 == 0 && fpsNum % 1000 == 0;
	for (int n = 1; n <= 10; n++) {
		const double f = fps * n;
		if (f > 500.0)
			break;
		if (ntsc) {
			rates.insert((DWORD)std::floor(f + 0.001));
		} else if (std::fabs(f - std::round(f)) < 0.01) {
			rates.insert((DWORD)std::lround(f));
		}
	}
	return rates;
}

uint32_t CurrentRefreshHz(void *monitor)
{
	std::wstring dev;
	if (!MonitorDevice(monitor, dev))
		return 0;
	DEVMODEW cur = {};
	cur.dmSize = sizeof(cur);
	if (!EnumDisplaySettingsExW(dev.c_str(), ENUM_CURRENT_SETTINGS, &cur, 0))
		return 0;
	return cur.dmDisplayFrequency;
}

DisplayModeChange MatchDisplayMode(void *monitor, uint32_t width, uint32_t height, uint32_t fpsNum,
				   uint32_t fpsDen, bool matchResolution, bool matchRefresh)
{
	DisplayModeChange result;
	if (!matchResolution && !matchRefresh)
		return result;

	std::wstring dev;
	if (!MonitorDevice(monitor, dev))
		return result;

	DEVMODEW cur = {};
	cur.dmSize = sizeof(cur);
	if (!EnumDisplaySettingsExW(dev.c_str(), ENUM_CURRENT_SETTINGS, &cur, 0))
		return result;

	const DWORD wantW = matchResolution ? width : cur.dmPelsWidth;
	const DWORD wantH = matchResolution ? height : cur.dmPelsHeight;
	const std::set<DWORD> rates = matchRefresh ? CandidateRates(fpsNum, fpsDen) : std::set<DWORD>{};

	/* best = matching resolution, highest refresh that is a multiple of the
	 * FPS; if no such refresh exists keep the one closest to the current */
	DEVMODEW best = {};
	bool haveBest = false, bestRateOk = false;
	for (DWORD i = 0;; i++) {
		DEVMODEW dm = {};
		dm.dmSize = sizeof(dm);
		if (!EnumDisplaySettingsExW(dev.c_str(), i, &dm, 0))
			break;
		if (dm.dmPelsWidth != wantW || dm.dmPelsHeight != wantH)
			continue;
		if (dm.dmBitsPerPel < 32 || (dm.dmDisplayFlags & DM_INTERLACED))
			continue;

		const bool rateOk = matchRefresh ? rates.count(dm.dmDisplayFrequency) > 0
						 : dm.dmDisplayFrequency == cur.dmDisplayFrequency;
		if (!haveBest) {
			best = dm;
			haveBest = true;
			bestRateOk = rateOk;
			continue;
		}
		if (rateOk && !bestRateOk) {
			best = dm;
			bestRateOk = true;
		} else if (rateOk == bestRateOk) {
			const bool better =
				rateOk ? dm.dmDisplayFrequency > best.dmDisplayFrequency
				       : std::labs((long)dm.dmDisplayFrequency - (long)cur.dmDisplayFrequency) <
						 std::labs((long)best.dmDisplayFrequency - (long)cur.dmDisplayFrequency);
			if (better)
				best = dm;
		}
	}

	char buf[256];
	if (!haveBest) {
		snprintf(buf, sizeof(buf), "no %lux%lu mode on %s", wantW, wantH, Narrow(dev).c_str());
		result.description = buf;
		blog(LOG_WARNING, "[program-output] display mode: %s", buf);
		return result;
	}
	if (matchRefresh && !bestRateOk) {
		snprintf(buf, sizeof(buf), "%s has no refresh rate that is a multiple of %.3f fps",
			 Narrow(dev).c_str(), (double)fpsNum / fpsDen);
		blog(LOG_WARNING, "[program-output] display mode: %s", buf);
	}

	if (best.dmPelsWidth == cur.dmPelsWidth && best.dmPelsHeight == cur.dmPelsHeight &&
	    best.dmDisplayFrequency == cur.dmDisplayFrequency) {
		snprintf(buf, sizeof(buf), "%lux%lu @ %lu Hz (already set)", cur.dmPelsWidth, cur.dmPelsHeight,
			 cur.dmDisplayFrequency);
		result.description = buf;
		return result;
	}

	DEVMODEW dm = best;
	dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
	LONG rc = ChangeDisplaySettingsExW(dev.c_str(), &dm, nullptr, CDS_FULLSCREEN, nullptr);
	if (rc != DISP_CHANGE_SUCCESSFUL) {
		snprintf(buf, sizeof(buf), "cannot switch %s to %lux%lu @ %lu Hz (error %ld)", Narrow(dev).c_str(),
			 dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency, rc);
		result.description = buf;
		blog(LOG_WARNING, "[program-output] display mode: %s", buf);
		return result;
	}

	snprintf(buf, sizeof(buf), "%lux%lu @ %lu Hz (was %lux%lu @ %lu Hz)", dm.dmPelsWidth, dm.dmPelsHeight,
		 dm.dmDisplayFrequency, cur.dmPelsWidth, cur.dmPelsHeight, cur.dmDisplayFrequency);
	result.changed = true;
	result.device = dev;
	result.description = buf;
	blog(LOG_INFO, "[program-output] display mode of %s: %s", Narrow(dev).c_str(), buf);
	return result;
}

void RestoreDisplayMode(const DisplayModeChange &change)
{
	if (!change.changed || change.device.empty())
		return;
	/* NULL mode = back to the mode stored in the registry */
	ChangeDisplaySettingsExW(change.device.c_str(), nullptr, nullptr, 0, nullptr);
	blog(LOG_INFO, "[program-output] display mode of %s restored", Narrow(change.device).c_str());
}
