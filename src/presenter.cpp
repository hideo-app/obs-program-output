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
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include "presenter.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include <obs-module.h>
#include <util/platform.h>

using Microsoft::WRL::ComPtr;

#define LOG_PREFIX "[program-output] presenter: "

namespace {

struct ColorMode {
	DXGI_FORMAT dxgi = DXGI_FORMAT_B8G8R8A8_UNORM;
	DXGI_COLOR_SPACE_TYPE dxgiSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
	gs_color_format gs = GS_BGRA;
	gs_color_space space = GS_CS_SRGB;
	double refreshHz = 60.0; /* from the display mode, a fallback only */
	bool outputFound = false;
	LUID outputLuid = {};
	std::wstring outputGpu;

	bool SameSurface(const ColorMode &o) const { return dxgi == o.dxgi && dxgiSpace == o.dxgiSpace; }
};

double RefreshFromMode(const wchar_t *device)
{
	DEVMODEW dm = {};
	dm.dmSize = sizeof(dm);
	if (!EnumDisplaySettingsExW(device, ENUM_CURRENT_SETTINGS, &dm, 0) || dm.dmDisplayFrequency <= 1)
		return 60.0;
	const DWORD f = dm.dmDisplayFrequency;
	/* 23, 29, 47, 59, 119 ... are the NTSC rates (x1000/1001) */
	if ((f + 1) % 12 == 0 || (f + 1) % 30 == 0)
		return (f + 1) * 1000.0 / 1001.0;
	return (double)f;
}

ColorMode DetectMode(HWND hwnd, IDXGIFactory2 *factory, bool tenBit)
{
	ColorMode m;
	m.dxgi = tenBit ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
	m.gs = tenBit ? GS_R10G10B10A2 : GS_BGRA;

	const HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
	ComPtr<IDXGIFactory1> f1;
	factory->QueryInterface(IID_PPV_ARGS(&f1));
	if (!f1)
		return m;

	ComPtr<IDXGIAdapter1> ad;
	for (UINT a = 0; SUCCEEDED(f1->EnumAdapters1(a, &ad)); a++) {
		ComPtr<IDXGIOutput> out;
		for (UINT o = 0; SUCCEEDED(ad->EnumOutputs(o, &out)); o++) {
			ComPtr<IDXGIOutput6> out6;
			DXGI_OUTPUT_DESC1 d = {};
			if (FAILED(out.As(&out6)) || FAILED(out6->GetDesc1(&d)) || d.Monitor != mon)
				continue;

			m.refreshHz = RefreshFromMode(d.DeviceName);
			DXGI_ADAPTER_DESC1 adesc = {};
			if (SUCCEEDED(ad->GetDesc1(&adesc))) {
				m.outputFound = true;
				m.outputLuid = adesc.AdapterLuid;
				m.outputGpu = adesc.Description;
			}
			if (d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) {
				m.dxgi = DXGI_FORMAT_R16G16B16A16_FLOAT;
				m.dxgiSpace = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
				m.gs = GS_RGBA16F;
				m.space = GS_CS_709_SCRGB;
			} else if (d.BitsPerColor > 8) {
				m.dxgi = DXGI_FORMAT_R16G16B16A16_FLOAT;
				m.dxgiSpace = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
				m.gs = GS_RGBA16F;
				m.space = GS_CS_SRGB_16F;
			}
			return m;
		}
	}
	return m;
}

std::string Utf8(const std::wstring &w)
{
	if (w.empty())
		return {};
	int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string s((size_t)len, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), len, nullptr, nullptr);
	return s;
}

uint64_t QpcToNs(int64_t qpc, int64_t freq)
{
	/* same result as os_gettime_ns() (exact 128-bit mul/div) */
	const uint64_t q = (uint64_t)qpc, f = (uint64_t)freq;
	return (q / f) * 1000000000ULL + (q % f) * 1000000000ULL / f;
}

} // namespace

VsyncPresenter::~VsyncPresenter()
{
	Stop();
}

bool VsyncPresenter::Start(void *hwnd_, void *adapter_, uint32_t cx, uint32_t cy, bool tenBit_, bool smooth_)
{
	Stop();
	if (!hwnd_ || !adapter_)
		return false;

	hwnd = hwnd_;
	adapter = adapter_;
	static_cast<IDXGIAdapter *>(adapter)->AddRef();
	tenBit = tenBit_;
	smooth = smooth_;
	wantCX = std::max(1u, cx);
	wantCY = std::max(1u, cy);

	{
		std::lock_guard<std::mutex> lk(mutex);
		target = Target();
		slotsGen = 0;
		for (auto &s : frameSlots)
			s = pacing::Slot();
		stats = Stats();
		stats.running = true;
	}

	stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	running = true;
	thread = std::thread(&VsyncPresenter::ThreadMain, this);
	return true;
}

void VsyncPresenter::Stop()
{
	if (!thread.joinable())
		return;
	running = false;
	SetEvent((HANDLE)stopEvent);
	thread.join();
	CloseHandle((HANDLE)stopEvent);
	stopEvent = nullptr;
	if (adapter) {
		static_cast<IDXGIAdapter *>(adapter)->Release();
		adapter = nullptr;
	}
	std::lock_guard<std::mutex> lk(mutex);
	target.valid = false;
	stats.running = false;
}

void VsyncPresenter::Resize(uint32_t cx, uint32_t cy)
{
	wantCX = std::max(1u, cx);
	wantCY = std::max(1u, cy);
}

VsyncPresenter::Target VsyncPresenter::GetTarget()
{
	std::lock_guard<std::mutex> lk(mutex);
	return target;
}

void VsyncPresenter::PublishSlots(uint64_t gen, const uint32_t handles[SLOTS])
{
	std::lock_guard<std::mutex> lk(mutex);
	slotsGen = gen;
	for (int i = 0; i < SLOTS; i++) {
		slotHandles[i] = handles[i];
		frameSlots[i] = pacing::Slot();
	}
}

void VsyncPresenter::PublishFrame(int slot, uint64_t ts, uint64_t seq)
{
	if (slot < 0 || slot >= SLOTS)
		return;
	std::lock_guard<std::mutex> lk(mutex);
	frameSlots[slot].valid = true;
	frameSlots[slot].ts = ts;
	frameSlots[slot].seq = seq;
	frameSlots[slot].pub = os_gettime_ns();
}

VsyncPresenter::Stats VsyncPresenter::GetStats()
{
	std::lock_guard<std::mutex> lk(mutex);
	return stats;
}

void VsyncPresenter::ThreadMain()
{
	SetThreadDescription(GetCurrentThread(), L"program-output: vsync presenter");
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

	while (running) {
		RunDevice();
		if (!running)
			break;
		{
			std::lock_guard<std::mutex> lk(mutex);
			target.valid = false;
		}
		WaitForSingleObject((HANDLE)stopEvent, 1000);
	}
}

bool VsyncPresenter::RunDevice()
{
	auto fail = [this](const char *what, HRESULT hr) {
		char buf[256];
		snprintf(buf, sizeof(buf), "%s (0x%08lX)", what, (unsigned long)hr);
		std::lock_guard<std::mutex> lk(mutex);
		if (stats.error != buf)
			blog(LOG_WARNING, LOG_PREFIX "%s", buf);
		stats.error = buf;
		return true;
	};

	IDXGIAdapter *ad = static_cast<IDXGIAdapter *>(adapter);
	const HWND wnd = (HWND)hwnd;

	ComPtr<ID3D11Device> dev;
	ComPtr<ID3D11DeviceContext> ctx;
	const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
					    D3D_FEATURE_LEVEL_10_0};
	HRESULT hr = D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
				       (UINT)(sizeof(levels) / sizeof(levels[0])), D3D11_SDK_VERSION, &dev, nullptr,
				       &ctx);
	if (FAILED(hr))
		hr = D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
				       levels + 1, 3, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
	if (FAILED(hr))
		return fail("cannot create D3D11 device", hr);

	ComPtr<IDXGIFactory2> factory;
	hr = ad->GetParent(IID_PPV_ARGS(&factory));
	if (FAILED(hr))
		return fail("cannot get DXGI factory", hr);

	ColorMode mode = DetectMode(wnd, factory.Get(), tenBit);
	uint32_t curCX = wantCX, curCY = wantCY;

	DXGI_ADAPTER_DESC renderDesc = {};
	ad->GetDesc(&renderDesc);
	bool lastCross = false;
	auto updateAdapterInfo = [&]() {
		const bool cross = mode.outputFound && (mode.outputLuid.LowPart != renderDesc.AdapterLuid.LowPart ||
							 mode.outputLuid.HighPart != renderDesc.AdapterLuid.HighPart);
		const std::string render = Utf8(renderDesc.Description), output = Utf8(mode.outputGpu);
		if (cross && !lastCross)
			blog(LOG_WARNING, LOG_PREFIX "the display is connected to '%s' but OBS renders on '%s': "
			     "every frame is copied between GPUs (more latency, less precise pacing)",
			     output.c_str(), render.c_str());
		lastCross = cross;
		std::lock_guard<std::mutex> lk(mutex);
		stats.crossAdapter = cross;
		stats.renderGpu = render;
		stats.outputGpu = output;
	};
	updateAdapterInfo();

	const UINT scFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
	DXGI_SWAP_CHAIN_DESC1 desc = {};
	desc.Width = curCX;
	desc.Height = curCY;
	desc.Format = mode.dxgi;
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 3;
	desc.Scaling = DXGI_SCALING_STRETCH;
	desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
	desc.Flags = scFlags;

	ComPtr<IDXGISwapChain1> sc1;
	hr = factory->CreateSwapChainForHwnd(dev.Get(), wnd, &desc, nullptr, nullptr, &sc1);
	if (FAILED(hr) && mode.dxgi == DXGI_FORMAT_R10G10B10A2_UNORM) {
		/* some drivers refuse 10-bit windowed swap chains */
		tenBit = false;
		mode = DetectMode(wnd, factory.Get(), false);
		desc.Format = mode.dxgi;
		hr = factory->CreateSwapChainForHwnd(dev.Get(), wnd, &desc, nullptr, nullptr, &sc1);
	}
	if (FAILED(hr))
		return fail("cannot create swap chain", hr);
	factory->MakeWindowAssociation(wnd, DXGI_MWA_NO_ALT_ENTER);

	ComPtr<IDXGISwapChain3> sc;
	hr = sc1.As(&sc);
	if (FAILED(hr))
		return fail("IDXGISwapChain3 not available", hr);
	sc->SetMaximumFrameLatency(1);
	HANDLE waitable = sc->GetFrameLatencyWaitableObject();
	struct Closer {
		HANDLE h;
		~Closer()
		{
			if (h)
				CloseHandle(h);
		}
	} waitCloser{waitable};
	sc->SetColorSpace1(mode.dxgiSpace);

	auto publishTarget = [&]() {
		std::lock_guard<std::mutex> lk(mutex);
		target.valid = true;
		target.gen++;
		target.cx = curCX;
		target.cy = curCY;
		target.format = mode.gs;
		target.space = mode.space;
		stats.error.clear();
	};
	publishTarget();
	blog(LOG_INFO, LOG_PREFIX "started %ux%u, format %d, colour space %d, display ~%.3f Hz", curCX, curCY,
	     (int)mode.dxgi, (int)mode.space, mode.refreshHz);

	ComPtr<ID3D11Texture2D> slotTex[SLOTS];
	ComPtr<IDXGIKeyedMutex> slotKm[SLOTS];
	uint64_t openedGen = 0;

	LARGE_INTEGER qpf;
	QueryPerformanceFrequency(&qpf);

	double periodNs = 1e9 / mode.refreshHz;
	bool havePeriodEstimate = false;
	uint64_t anchorNs = 0;
	UINT anchorCount = 0;
	uint64_t lastSyncNs = 0;
	bool vblankTiming = false;
	uint64_t lastModeCheck = os_gettime_ns();

	pacing::CadenceTracker cadence;
	double latencyEma = 0.0;
	pacing::DelayController pacer;
	bool pacerReady = false;
	uint64_t lastSeenSeq = 0, gpuWaits = 0;
	HANDLE waits[2] = {(HANDLE)stopEvent, waitable};

	while (running) {
		DWORD w = WaitForMultipleObjects(2, waits, FALSE, 100);
		if (w == WAIT_OBJECT_0)
			break;

		/* ---- size / colour space changes ---- */
		const uint64_t nowCheck = os_gettime_ns();
		bool rebuild = wantCX != curCX || wantCY != curCY;
		if (recheck.exchange(false) || nowCheck - lastModeCheck > 1000000000ULL) {
			lastModeCheck = nowCheck;
			ColorMode m = DetectMode(wnd, factory.Get(), tenBit);
			if (!m.SameSurface(mode))
				rebuild = true;
			if (std::fabs(m.refreshHz - mode.refreshHz) > 0.5) {
				/* display mode changed: forget the measured period */
				havePeriodEstimate = false;
				anchorNs = 0;
				periodNs = 1e9 / m.refreshHz;
			}
			const bool sameSurface = m.SameSurface(mode);
			mode = m;
			updateAdapterInfo();
			if (!sameSurface)
				rebuild = true;
		}
		if (rebuild) {
			for (int i = 0; i < SLOTS; i++) {
				slotTex[i].Reset();
				slotKm[i].Reset();
			}
			openedGen = 0;
			ctx->ClearState();
			ctx->Flush();
			curCX = wantCX;
			curCY = wantCY;
			hr = sc->ResizeBuffers(0, curCX, curCY, mode.dxgi, scFlags);
			if (FAILED(hr))
				return fail("ResizeBuffers failed", hr);
			sc->SetColorSpace1(mode.dxgiSpace);
			publishTarget();
			blog(LOG_INFO, LOG_PREFIX "reconfigured %ux%u, format %d, colour space %d", curCX, curCY,
			     (int)mode.dxgi, (int)mode.space);
		}

		/* ---- open the shared textures rendered by OBS ---- */
		uint64_t gen = 0, sGen = 0;
		uint32_t handles[SLOTS];
		pacing::Slot snap[SLOTS];
		{
			std::lock_guard<std::mutex> lk(mutex);
			gen = target.gen;
			sGen = slotsGen;
			for (int i = 0; i < SLOTS; i++) {
				handles[i] = slotHandles[i];
				snap[i] = frameSlots[i];
			}
		}
		if (sGen == gen && openedGen != gen) {
			bool ok = true;
			for (int i = 0; i < SLOTS && ok; i++) {
				slotTex[i].Reset();
				slotKm[i].Reset();
				hr = dev->OpenSharedResource((HANDLE)(uintptr_t)handles[i], IID_PPV_ARGS(&slotTex[i]));
				ok = SUCCEEDED(hr) && SUCCEEDED(slotTex[i].As(&slotKm[i]));
			}
			if (ok) {
				openedGen = gen;
			} else {
				fail("cannot open shared texture", hr);
				for (int i = 0; i < SLOTS; i++) {
					slotTex[i].Reset();
					slotKm[i].Reset();
				}
			}
		}

		/* ---- predicted time of the vblank this present lands on ---- */
		DXGI_FRAME_STATISTICS fs = {};
		if (SUCCEEDED(sc->GetFrameStatistics(&fs)) && fs.SyncQPCTime.QuadPart) {
			const uint64_t syncNs = QpcToNs(fs.SyncQPCTime.QuadPart, qpf.QuadPart);
			const UINT count = fs.SyncRefreshCount;
			if (!anchorNs) {
				anchorNs = syncNs;
				anchorCount = count;
			} else if (count - anchorCount >= 120 && syncNs > anchorNs) {
				const double est = (double)(syncNs - anchorNs) / (double)(count - anchorCount);
				if (est > 1e9 / 1000.0 && est < 1e9 / 10.0) {
					periodNs = havePeriodEstimate ? periodNs * 0.8 + est * 0.2 : est;
					havePeriodEstimate = true;
				}
				anchorNs = syncNs;
				anchorCount = count;
			}
			lastSyncNs = syncNs;
			vblankTiming = true;
		} else {
			vblankTiming = false;
		}

		const uint64_t now = os_gettime_ns();
		uint64_t vblank = now;
		if (vblankTiming && lastSyncNs && periodNs > 0.0) {
			/* We wake close to a vblank, sometimes just before it (DWM
			 * releases the buffer at composition time), sometimes just
			 * after. Snap to the nearest vblank; this present is scanned
			 * out on the following one. Stable for jitter < P/2. */
			const double ahead = now > lastSyncNs ? (double)(now - lastSyncNs) : 0.0;
			const double k = std::round(ahead / periodNs) + 1.0;
			vblank = lastSyncNs + (uint64_t)(k * periodNs);
		}

		double fps = 0.0;
		struct obs_video_info ovi;
		if (obs_get_video_info(&ovi) && ovi.fps_den)
			fps = (double)ovi.fps_num / ovi.fps_den;
		const uint64_t frameNs = fps > 0.0 ? (uint64_t)(1e9 / fps) : 16666667ULL;
		/* The frame is picked now, about one refresh before it is scanned
		 * out, and must already be rendered: D = one refresh + a margin that
		 * follows the measured render/publish lateness (see DelayController). */
		if (!pacerReady) {
			pacer.Reset((double)frameNs);
			pacerReady = true;
		}
		for (const pacing::Slot &sl : snap) {
			if (sl.valid && sl.seq > lastSeenSeq && sl.pub >= sl.ts) {
				pacer.OnLateness((double)(sl.pub - sl.ts), now, (double)frameNs);
				lastSeenSeq = sl.seq;
			}
		}
		const uint64_t delay = pacer.Delay(periodNs);

		/* ---- pick and copy the frame ---- */
		ComPtr<ID3D11Texture2D> bb;
		hr = sc->GetBuffer(0, IID_PPV_ARGS(&bb));
		if (FAILED(hr))
			return fail("GetBuffer failed", hr);

		bool copied = false;
		if (openedGen == gen && openedGen) {
			int order[SLOTS];
			int n = 0;
			const int first = pacing::SelectFrame(snap, SLOTS, vblank, delay, smooth.load());
			if (first >= 0)
				order[n++] = first;
			/* fallbacks if OBS is writing that slot right now: older frames */
			for (int pass = 0; pass < SLOTS; pass++) {
				int bestOther = -1;
				for (int i = 0; i < SLOTS; i++) {
					bool used = false;
					for (int j = 0; j < n; j++)
						used |= order[j] == i;
					if (used || !snap[i].valid)
						continue;
					if (first >= 0 && snap[i].seq > snap[first].seq)
						continue;
					if (bestOther < 0 || snap[i].seq > snap[bestOther].seq)
						bestOther = i;
				}
				if (bestOther < 0)
					break;
				order[n++] = bestOther;
			}
			for (int j = 0; j < n && !copied; j++) {
				const int i = order[j];
				if (!slotKm[i] || slotKm[i]->AcquireSync(0, 4) != S_OK) {
					if (j == 0 && smooth.load()) {
						/* still being rendered on the GPU: more margin */
						pacer.OnGpuWait(now, (double)frameNs);
						gpuWaits++;
					}
					continue;
				}
				ctx->CopyResource(bb.Get(), slotTex[i].Get());
				slotKm[i]->ReleaseSync(0);
				cadence.OnVblank(snap[i].seq);
				if (vblank > snap[i].ts) {
					const double lat = (double)(vblank - snap[i].ts);
					latencyEma = latencyEma > 0.0 ? latencyEma * 0.98 + lat * 0.02 : lat;
				}
				copied = true;
			}
		}
		if (!copied) {
			ComPtr<ID3D11RenderTargetView> rtv;
			if (SUCCEEDED(dev->CreateRenderTargetView(bb.Get(), nullptr, &rtv))) {
				const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
				ctx->ClearRenderTargetView(rtv.Get(), black);
			}
		}
		bb.Reset();

		hr = sc->Present(1, 0);
		if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
			return fail("device lost", hr);

		const double refreshHz = 1e9 / periodNs;
		cadence.SetExpected(fps > 0.0 ? refreshHz / fps : 0.0);
		std::lock_guard<std::mutex> lk(mutex);
		stats.vblankTiming = vblankTiming;
		stats.refreshHz = refreshHz;
		stats.fps = fps;
		stats.presented = cadence.presented;
		stats.dropped = cadence.dropped;
		stats.irregular = cadence.irregular;
		stats.latencyMs = latencyEma / 1e6;
		stats.marginMs = pacer.MarginNs() / 1e6;
		stats.gpuWaits = gpuWaits;
	}

	for (int i = 0; i < SLOTS; i++) {
		slotTex[i].Reset();
		slotKm[i].Reset();
	}
	ctx->ClearState();
	ctx->Flush();
	return true;
}
