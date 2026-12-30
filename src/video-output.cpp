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
#include <dxgi.h>

#include "video-output.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <QCloseEvent>
#include <QGuiApplication>
#include <QScreen>
#include <QTimer>
#include <QWindow>
#include <qscreen_platform.h>

#include <obs-module.h>

#include "settings.hpp"

VideoOutputWindow::VideoOutputWindow(bool windowed_, bool tenBit_, bool vsyncPresenter)
	: QWidget(nullptr),
	  windowed(windowed_),
	  wantPresenter(vsyncPresenter),
	  tenBit(tenBit_)
{
	Qt::WindowFlags flags = Qt::Window;
	if (!windowed)
		flags |= Qt::FramelessWindowHint;
	setWindowFlags(flags);

	setWindowTitle(QString::fromUtf8(obs_module_text("Window.Title")));

	setAttribute(Qt::WA_PaintOnScreen);
	setAttribute(Qt::WA_NativeWindow);
	setAttribute(Qt::WA_NoSystemBackground);
	setAttribute(Qt::WA_OpaquePaintEvent);
	setAttribute(Qt::WA_DontCreateNativeAncestors);
	/* do not steal the focus from the OBS main window */
	setAttribute(Qt::WA_ShowWithoutActivating);
	setAttribute(Qt::WA_DeleteOnClose, false);

	QPalette pal = palette();
	pal.setColor(QPalette::Window, Qt::black);
	setPalette(pal);

	if (windowed)
		resize(960, 540);

	/* Windows HDR can be switched on/off (or the display mode changed)
	 * while we run: re-evaluate the swap chain colour space regularly.
	 * It is a cheap check; the swap chain is only rebuilt on a change. */
	colorTimer = new QTimer(this);
	colorTimer->setInterval(1000);
	connect(colorTimer, &QTimer::timeout, this, [this]() {
		if (display)
			obs_display_update_color_space(display);
	});
}

void VideoOutputWindow::SetSmoothPacing(bool on)
{
	smoothPacing = on;
	if (presenter)
		presenter->SetSmooth(on);
}

VsyncPresenter::Stats VideoOutputWindow::GetPresenterStats()
{
	return presenter ? presenter->GetStats() : VsyncPresenter::Stats();
}

VideoOutputWindow::~VideoOutputWindow()
{
	DestroyDisplay();
}

void VideoOutputWindow::SetHideCursor(bool hide)
{
	if (hide && !windowed)
		setCursor(Qt::BlankCursor);
	else
		unsetCursor();
}

VideoOutputWindow::Status VideoOutputWindow::GetStatus() const
{
	Status s;
	const int sp = stSpace.load();
	if (sp < 0)
		return s;
	s.valid = true;
	s.space = (gs_color_space)sp;
	s.tenBit = stTenBit.load();
	s.dither = stDither.load();
	s.hdrCanvas = stHdrCanvas.load();
	s.cx = stCX.load();
	s.cy = stCY.load();
	return s;
}

void VideoOutputWindow::ShowOnScreen(QScreen *screen)
{
	/* Place the widget on the screen BEFORE its native window exists:
	 * once created (winId()) on the primary screen, QWindow::setScreen()
	 * no longer moves it and showFullScreen() stays on the primary. */
	if (screen) {
		setScreen(screen);
		if (windowed) {
			const QRect g = screen->availableGeometry();
			move(g.center() - rect().center());
		} else {
			setGeometry(screen->geometry());
		}
	}
	winId();

	if (windowed) {
		show();
		return;
	}

	if (screen) {
		/* follow display mode changes (resolution switch etc.) */
		connect(screen, &QScreen::geometryChanged, this, [this](const QRect &g) {
			if (!windowed)
				setGeometry(g);
		});
	}
	showFullScreen();

	/* belt and braces: verify where Windows actually put the window */
	if (screen) {
		if (auto *native = screen->nativeInterface<QNativeInterface::QWindowsScreen>()) {
			const HMONITOR want = native->handle();
			const HMONITOR got = MonitorFromWindow((HWND)winId(), MONITOR_DEFAULTTONULL);
			if (want && got != want) {
				blog(LOG_WARNING, "[program-output] output window landed on another monitor, moving it");
				MONITORINFO mi = {};
				mi.cbSize = sizeof(mi);
				if (GetMonitorInfoW(want, &mi))
					SetWindowPos((HWND)winId(), nullptr, mi.rcMonitor.left, mi.rcMonitor.top,
						     mi.rcMonitor.right - mi.rcMonitor.left,
						     mi.rcMonitor.bottom - mi.rcMonitor.top,
						     SWP_NOZORDER | SWP_NOACTIVATE);
			}
		}
	}
}

void VideoOutputWindow::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	CreateDisplay();
}

void VideoOutputWindow::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	ResizeDisplay();
}

void VideoOutputWindow::moveEvent(QMoveEvent *event)
{
	QWidget::moveEvent(event);
	/* moving to another screen can change the DPI scale / colour space */
	ResizeDisplay();
	if (display)
		obs_display_update_color_space(display);
	if (presenter)
		presenter->RecheckColor();
}

void VideoOutputWindow::closeEvent(QCloseEvent *event)
{
	if (!closingFromCode && onUserClosed) {
		/* the owner will stop and delete us */
		event->ignore();
		auto cb = onUserClosed;
		/* qApp as context: the callback deletes this window */
		QMetaObject::invokeMethod(
			qApp, [cb]() { cb(); }, Qt::QueuedConnection);
		return;
	}
	QWidget::closeEvent(event);
}

bool VideoOutputWindow::StartPresenter(uint32_t cx, uint32_t cy)
{
	if (gs_get_device_type() != GS_DEVICE_DIRECT3D_11)
		return false;

	/* our own device must live on the GPU that renders OBS */
	IDXGIAdapter *adapter = nullptr;
	obs_enter_graphics();
	if (auto *dev = static_cast<ID3D11Device *>(gs_get_device_obj())) {
		IDXGIDevice *dxgiDev = nullptr;
		if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgiDev))) {
			dxgiDev->GetAdapter(&adapter);
			dxgiDev->Release();
		}
	}
	obs_leave_graphics();
	if (!adapter)
		return false;

	presenter = std::make_unique<VsyncPresenter>();
	const bool ok = presenter->Start((void *)winId(), adapter, cx, cy, tenBit, smoothPacing);
	adapter->Release();
	if (!ok) {
		presenter.reset();
		return false;
	}
	obs_add_main_rendered_callback(RenderedCallback, this);
	renderedCbAdded = true;
	return true;
}

void VideoOutputWindow::CreateDisplay()
{
	if (display || presenter)
		return;

	/* the final SDR pass (sRGB encode + dither) lives in our own shader */
	char *path = obs_module_file("effects/output.effect");
	obs_enter_graphics();
	if (!outputEffect && path) {
		char *err = nullptr;
		outputEffect = gs_effect_create_from_file(path, &err);
		if (!outputEffect)
			blog(LOG_WARNING, "[program-output] cannot load %s: %s", path, err ? err : "?");
		bfree(err);
	}
	obs_leave_graphics();
	bfree(path);

	/* a 10-bit UNORM swap chain has no sRGB view: without our shader the
	 * gamma would be wrong, so fall back to 8-bit */
	if (tenBit && !outputEffect) {
		blog(LOG_WARNING, "[program-output] output shader missing, using an 8-bit swap chain");
		tenBit = false;
	}

	const qreal dpr = devicePixelRatioF();
	if (wantPresenter && outputEffect) {
		const uint32_t pcx = (uint32_t)std::max(1.0, std::round(width() * dpr));
		const uint32_t pcy = (uint32_t)std::max(1.0, std::round(height() * dpr));
		if (StartPresenter(pcx, pcy)) {
			blog(LOG_INFO, "[program-output] video output started with vsync presenter (%ux%u)", pcx, pcy);
			return;
		}
		blog(LOG_WARNING, "[program-output] vsync presenter unavailable, using an OBS display");
	}

	gs_init_data info = {};
	info.cx = (uint32_t)std::max(1.0, std::round(width() * dpr));
	info.cy = (uint32_t)std::max(1.0, std::round(height() * dpr));
	/* used for SDR displays; HDR / >8 bpc displays always get FP16 */
	info.format = tenBit ? GS_R10G10B10A2 : GS_BGRA;
	info.zsformat = GS_ZS_NONE;
	info.num_backbuffers = 0;
	info.window.hwnd = (void *)winId();

	display = obs_display_create(&info, 0xFF000000);
	if (!display) {
		blog(LOG_ERROR, "[program-output] failed to create display");
		return;
	}
	obs_display_add_draw_callback(display, DrawCallback, this);
	colorTimer->start();
	blog(LOG_INFO, "[program-output] video output started (%ux%u, SDR swap chain %s)", info.cx, info.cy,
	     tenBit ? "10-bit" : "8-bit");
}

void VideoOutputWindow::ResizeDisplay()
{
	if (!display && !presenter)
		return;
	const qreal dpr = devicePixelRatioF();
	uint32_t cx = (uint32_t)std::max(1.0, std::round(width() * dpr));
	uint32_t cy = (uint32_t)std::max(1.0, std::round(height() * dpr));
	if (presenter)
		presenter->Resize(cx, cy);
	else
		obs_display_resize(display, cx, cy);
}

void VideoOutputWindow::DestroyDisplay()
{
	closingFromCode = true;
	if (colorTimer)
		colorTimer->stop();
	if (renderedCbAdded) {
		/* takes the draw callbacks mutex: no OnRendered() after this */
		obs_remove_main_rendered_callback(RenderedCallback, this);
		renderedCbAdded = false;
	}
	if (presenter) {
		presenter->Stop();
		presenter.reset();
		blog(LOG_INFO, "[program-output] video output stopped");
	}
	if (display) {
		obs_display_remove_draw_callback(display, DrawCallback, this);
		/* obs_display_destroy takes the displays mutex held by the
		 * graphics thread while drawing, so no callback runs after it */
		obs_display_destroy(display);
		display = nullptr;
		blog(LOG_INFO, "[program-output] video output stopped");
	}
	obs_enter_graphics();
	FreeDelayRing();
	FreeSlots();
	if (scaled) {
		gs_texrender_destroy(scaled);
		scaled = nullptr;
	}
	if (outputEffect) {
		gs_effect_destroy(outputEffect);
		outputEffect = nullptr;
	}
	obs_leave_graphics();
}

void VideoOutputWindow::FreeDelayRing()
{
	for (gs_texture_t *t : ring)
		gs_texture_destroy(t);
	ring.clear();
	ringPos = 0;
	ringFilled = 0;
	ringCX = ringCY = 0;
	ringFormat = GS_UNKNOWN;
}

void VideoOutputWindow::FreeSlots()
{
	for (auto &t : slotTex) {
		if (t)
			gs_texture_destroy(t);
		t = nullptr;
	}
	slotGen = 0;
}

void VideoOutputWindow::DrawCallback(void *param, uint32_t cx, uint32_t cy)
{
	static_cast<VideoOutputWindow *>(param)->Draw(cx, cy);
}

void VideoOutputWindow::RenderedCallback(void *param)
{
	static_cast<VideoOutputWindow *>(param)->OnRendered();
}

/* OBS graphics thread, right after the canvas was rendered: draw the final
 * output picture into a shared texture for the vsync presenter. */
void VideoOutputWindow::OnRendered()
{
	if (!presenter)
		return;
	const VsyncPresenter::Target tgt = presenter->GetTarget();
	if (!tgt.valid || !tgt.cx || !tgt.cy)
		return;

	if (tgt.gen != slotGen) {
		FreeSlots();
		uint32_t handles[VsyncPresenter::SLOTS] = {};
		for (int i = 0; i < VsyncPresenter::SLOTS; i++) {
			slotTex[i] = gs_texture_create(tgt.cx, tgt.cy, tgt.format, 1, nullptr,
						       GS_RENDER_TARGET | GS_SHARED_KM_TEX);
			if (!slotTex[i]) {
				blog(LOG_ERROR, "[program-output] cannot create shared output texture");
				FreeSlots();
				return;
			}
			handles[i] = gs_texture_get_shared_handle(slotTex[i]);
			/* textures are created owned by us: hand them over */
			gs_texture_release_sync(slotTex[i], 0);
		}
		slotGen = tgt.gen;
		nextSlot = 0;
		presenter->PublishSlots(slotGen, handles);
	}

	const int s = nextSlot;
	nextSlot = (nextSlot + 1) % VsyncPresenter::SLOTS;
	gs_texture_t *dst = slotTex[s];
	if (gs_texture_acquire_sync(dst, 0, 10) != 0)
		return;

	gs_texture_t *prevRT = gs_get_render_target();
	gs_zstencil_t *prevZS = gs_get_zstencil_target();
	const gs_color_space prevSpace = gs_get_color_space();
	gs_viewport_push();
	gs_projection_push();

	gs_set_render_target_with_color_space(dst, nullptr, tgt.space);
	gs_set_viewport(0, 0, (int)tgt.cx, (int)tgt.cy);
	gs_ortho(0.0f, (float)tgt.cx, 0.0f, (float)tgt.cy, -100.0f, 100.0f);
	vec4 black;
	vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
	gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);

	DrawFrame(tgt.cx, tgt.cy, tgt.space, tgt.format == GS_R10G10B10A2);

	gs_set_render_target_with_color_space(prevRT, prevZS, prevSpace);
	gs_projection_pop();
	gs_viewport_pop();

	gs_texture_release_sync(dst, 0);
	presenter->PublishFrame(s, obs_get_video_frame_time(), ++frameSeq);
}

/* Keeps the last N program frames on the GPU and returns the oldest one. */
gs_texture_t *VideoOutputWindow::ApplyDelay(gs_texture_t *tex)
{
	const int delay = delayFrames.load();
	if (delay <= 0) {
		if (!ring.empty())
			FreeDelayRing();
		return tex;
	}

	const uint32_t cx = gs_texture_get_width(tex);
	const uint32_t cy = gs_texture_get_height(tex);
	const gs_color_format fmt = gs_texture_get_color_format(tex);
	const size_t needed = (size_t)delay + 1;

	if (ring.size() != needed || cx != ringCX || cy != ringCY || fmt != ringFormat) {
		FreeDelayRing();
		for (size_t i = 0; i < needed; i++) {
			gs_texture_t *t = gs_texture_create(cx, cy, fmt, 1, nullptr, GS_RENDER_TARGET);
			if (!t) {
				FreeDelayRing();
				return tex;
			}
			ring.push_back(t);
		}
		ringCX = cx;
		ringCY = cy;
		ringFormat = fmt;
	}

	gs_copy_texture(ring[ringPos], tex);
	ringPos = (ringPos + 1) % ring.size();
	if (ringFilled < ring.size())
		ringFilled++;

	/* not enough history yet: show black instead of a jump */
	if (ringFilled < ring.size())
		return nullptr;

	/* ringPos now points at the oldest stored frame */
	return ring[ringPos];
}

/*
 * Draws `tex` (bw x bh) scaled to dw x dh into the current render target,
 * whose projection / viewport the caller has set up. The technique handles
 * the canvas -> target colour space conversion like obs_render_main_texture:
 *  - SDR target, HDR canvas      -> tone map
 *  - scRGB (HDR) target          -> scale so that 1.0 = 80 nits
 */
void VideoOutputWindow::RenderScaled(gs_texture_t *tex, uint32_t bw, uint32_t bh, uint32_t dw, uint32_t dh,
				     gs_color_space target, bool hdrCanvas)
{
	const bool exact = (dw == bw && dh == bh);
	const bool upscale = dw > bw || dh > bh;
	const bool tinyDownscale = dw < bw / 2 && dh < bh / 2;
	const char *baseTech = "Draw";
	gs_effect_t *effect = nullptr;

	if (exact) {
		effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
	} else {
		switch ((ScaleMode)scaleMode.load()) {
		case ScaleMode::Bilinear:
			effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
			break;
		case ScaleMode::Bicubic:
			effect = obs_get_base_effect(tinyDownscale ? OBS_EFFECT_BILINEAR_LOWRES : OBS_EFFECT_BICUBIC);
			break;
		case ScaleMode::Area:
			effect = obs_get_base_effect(OBS_EFFECT_AREA);
			if (upscale)
				baseTech = "DrawUpscale";
			break;
		case ScaleMode::Lanczos:
		default:
			effect = obs_get_base_effect(tinyDownscale ? OBS_EFFECT_BILINEAR_LOWRES : OBS_EFFECT_LANCZOS);
			break;
		}
		if (!effect) {
			effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
			baseTech = "Draw";
		}
	}

	float multiplier = 1.0f;
	const char *suffix = "";
	switch (target) {
	case GS_CS_SRGB:
	case GS_CS_SRGB_16F:
		if (hdrCanvas)
			suffix = "Tonemap";
		break;
	case GS_CS_709_SCRGB: {
		suffix = "Multiply";
		/* HDR canvas: values are relative to the OBS SDR white level, keep
		 * absolute nits. SDR canvas: SDR white at the chosen level. */
		const int nits = sdrWhiteNits.load();
		const float white = (!hdrCanvas && nits > 0) ? (float)nits : obs_get_video_sdr_white_level();
		multiplier = white / 80.0f;
		break;
	}
	case GS_CS_709_EXTENDED:
		break;
	}

	char techName[64];
	snprintf(techName, sizeof(techName), "%s%s", baseTech, suffix);
	gs_technique_t *tech = gs_effect_get_technique(effect, techName);
	if (!tech)
		tech = gs_effect_get_technique(effect, "Draw");
	if (!tech)
		return;

	gs_eparam_t *p;
	if ((p = gs_effect_get_param_by_name(effect, "image")))
		gs_effect_set_texture_srgb(p, tex);
	if ((p = gs_effect_get_param_by_name(effect, "multiplier")))
		gs_effect_set_float(p, multiplier);
	if ((p = gs_effect_get_param_by_name(effect, "base_dimension"))) {
		vec2 v;
		vec2_set(&v, (float)bw, (float)bh);
		gs_effect_set_vec2(p, &v);
	}
	if ((p = gs_effect_get_param_by_name(effect, "base_dimension_i"))) {
		vec2 v;
		vec2_set(&v, 1.0f / (float)bw, 1.0f / (float)bh);
		gs_effect_set_vec2(p, &v);
	}
	if ((p = gs_effect_get_param_by_name(effect, "undistort_factor")))
		gs_effect_set_float(p, 1.0f);

	const bool prevSrgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	gs_blend_state_push();
	gs_enable_blending(false);

	const size_t passes = gs_technique_begin(tech);
	for (size_t i = 0; i < passes; i++) {
		if (gs_technique_begin_pass(tech, i)) {
			gs_draw_sprite(tex, 0, dw, dh);
			gs_technique_end_pass(tech);
		}
	}
	gs_technique_end(tech);

	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(prevSrgb);
}

/* OBS display path (fallback when the presenter cannot be used) */
void VideoOutputWindow::Draw(uint32_t cx, uint32_t cy)
{
	const gs_color_space space = gs_get_color_space();
	DrawFrame(cx, cy, space, tenBit && space == GS_CS_SRGB);
}

void VideoOutputWindow::DrawFrame(uint32_t cx, uint32_t cy, gs_color_space space, bool tenBitTarget)
{
	stSpace = (int)space;
	stTenBit = tenBitTarget;
	stCX = cx;
	stCY = cy;

	gs_texture_t *mainTex = obs_get_main_texture();
	if (!mainTex)
		return;

	gs_texture_t *tex = ApplyDelay(mainTex);
	if (!tex)
		return;

	const uint32_t bw = gs_texture_get_width(tex);
	const uint32_t bh = gs_texture_get_height(tex);
	if (!bw || !bh || !cx || !cy)
		return;

	/* the canvas is HDR only for PQ / HLG; a 10-bit Rec.709 canvas also
	 * uses an FP16 texture but is SDR and must not be tone mapped */
	bool hdrCanvas = false;
	struct obs_video_info ovi;
	if (obs_get_video_info(&ovi))
		hdrCanvas = ovi.colorspace == VIDEO_CS_2100_PQ || ovi.colorspace == VIDEO_CS_2100_HLG;
	stHdrCanvas = hdrCanvas;

	/* destination rectangle */
	int x = 0, y = 0;
	uint32_t dw = cx, dh = cy;
	if (keepAspect) {
		const double scale = std::min((double)cx / bw, (double)cy / bh);
		dw = (uint32_t)std::lround(bw * scale);
		dh = (uint32_t)std::lround(bh * scale);
		/* snap to 1:1 when within a pixel, so it is never resampled */
		if (std::abs((int)dw - (int)bw) <= 1 && std::abs((int)dh - (int)bh) <= 1) {
			dw = bw;
			dh = bh;
		}
		x = (int)(cx - dw) / 2;
		y = (int)(cy - dh) / 2;
	}

	/* FP16 swap chains (HDR, >8 bpc displays) need no quantisation help;
	 * UNORM ones get our encode (+ dither) pass. 10-bit always needs it
	 * because it has no sRGB view for the hardware to encode with. */
	const bool unormTarget = space == GS_CS_SRGB;
	const bool wantDither = dither.load();
	const bool encodePass = unormTarget && outputEffect && (tenBitTarget || wantDither);
	stDither = encodePass && wantDither;

	if (!encodePass) {
		gs_projection_push();
		gs_viewport_push();
		gs_set_viewport(x, y, (int)dw, (int)dh);
		gs_ortho(0.0f, (float)dw, 0.0f, (float)dh, -100.0f, 100.0f);
		RenderScaled(tex, bw, bh, dw, dh, space, hdrCanvas);
		gs_viewport_pop();
		gs_projection_pop();
		return;
	}

	/* pass 1: scale (and tone map) into linear FP16 */
	if (!scaled)
		scaled = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	if (!scaled)
		return;
	gs_texrender_reset(scaled);
	if (!gs_texrender_begin_with_color_space(scaled, dw, dh, GS_CS_SRGB_16F))
		return;
	vec4 clear;
	vec4_zero(&clear);
	gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
	gs_ortho(0.0f, (float)dw, 0.0f, (float)dh, -100.0f, 100.0f);
	RenderScaled(tex, bw, bh, dw, dh, GS_CS_SRGB, hdrCanvas);
	gs_texrender_end(scaled);

	/* pass 2: sRGB encode + dither, written raw to the UNORM swap chain */
	gs_texture_t *lin = gs_texrender_get_texture(scaled);
	gs_technique_t *tech = gs_effect_get_technique(outputEffect, "Draw");
	if (!lin || !tech)
		return;

	frameCounter++;
	gs_eparam_t *p;
	if ((p = gs_effect_get_param_by_name(outputEffect, "image")))
		gs_effect_set_texture(p, lin);
	if ((p = gs_effect_get_param_by_name(outputEffect, "size"))) {
		vec2 v;
		vec2_set(&v, (float)dw, (float)dh);
		gs_effect_set_vec2(p, &v);
	}
	if ((p = gs_effect_get_param_by_name(outputEffect, "levels")))
		gs_effect_set_float(p, tenBitTarget ? 1023.0f : 255.0f);
	if ((p = gs_effect_get_param_by_name(outputEffect, "dither_amount")))
		gs_effect_set_float(p, wantDither ? 1.0f : 0.0f);
	if ((p = gs_effect_get_param_by_name(outputEffect, "seed"))) {
		vec2 v;
		vec2_set(&v, (float)(frameCounter % 4096) * 7.31f, (float)(frameCounter % 3001) * 3.17f);
		gs_effect_set_vec2(p, &v);
	}

	gs_projection_push();
	gs_viewport_push();
	gs_set_viewport(x, y, (int)dw, (int)dh);
	gs_ortho(0.0f, (float)dw, 0.0f, (float)dh, -100.0f, 100.0f);

	const bool prevSrgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(false); /* we already encoded */
	gs_blend_state_push();
	gs_enable_blending(false);

	const size_t passes = gs_technique_begin(tech);
	for (size_t i = 0; i < passes; i++) {
		if (gs_technique_begin_pass(tech, i)) {
			gs_draw_sprite(lin, 0, dw, dh);
			gs_technique_end_pass(tech);
		}
	}
	gs_technique_end(tech);

	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(prevSrgb);
	gs_viewport_pop();
	gs_projection_pop();
}
