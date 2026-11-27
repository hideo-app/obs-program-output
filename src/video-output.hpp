// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <QWidget>

#include <obs.h>

#include "presenter.hpp"

class QScreen;
class QTimer;

/*
 * Borderless fullscreen (or windowed) output of the OBS Program, i.e. the
 * main canvas texture after transitions: never the studio-mode preview.
 *
 * Differences from the built-in "Fullscreen Projector (Program)":
 *  - when the display resolution matches the canvas the frame is drawn 1:1
 *    (point-exact, no resampling at all);
 *  - otherwise it is resampled with the same high quality scalers OBS uses
 *    for outputs (Lanczos / Bicubic / Area) instead of plain bilinear;
 *  - colour pipeline: HDR (scRGB FP16) when Windows HDR is on, FP16 on
 *    >8 bpc displays, otherwise a 10-bit (or 8-bit) swap chain with sRGB
 *    encoding + dithering done in a shader, so 10-bit canvases do not band;
 *  - optional video delay (in frames) to line the picture up with the
 *    program audio sent to a sound device (see ProgramAudioOutput).
 */
class VideoOutputWindow : public QWidget {
public:
	struct Status {
		bool valid = false;
		gs_color_space space = GS_CS_SRGB; /* of the swap chain */
		bool tenBit = false;               /* UNORM 10-bit swap chain */
		bool dither = false;               /* dithering pass active */
		bool hdrCanvas = false;            /* canvas is PQ / HLG */
		uint32_t cx = 0, cy = 0;
	};

	VideoOutputWindow(bool windowed, bool tenBit, bool vsyncPresenter);
	~VideoOutputWindow() override;

	void ShowOnScreen(QScreen *screen);

	void SetScaleMode(int mode) { scaleMode = mode; }
	void SetKeepAspect(bool keep) { keepAspect = keep; }
	void SetDelayFrames(int frames) { delayFrames = frames; }
	void SetDither(bool on) { dither = on; }
	void SetSdrWhiteNits(int nits) { sdrWhiteNits = nits; }
	void SetSmoothPacing(bool on);
	void SetHideCursor(bool hide);

	Status GetStatus() const;
	/* valid only when the vsync presenter is in use */
	bool UsingPresenter() const { return presenter && presenter->Running(); }
	VsyncPresenter::Stats GetPresenterStats();

	/* Called (on the UI thread) when the user closes the window itself. */
	std::function<void()> onUserClosed;

	void DestroyDisplay();

protected:
	QPaintEngine *paintEngine() const override { return nullptr; }
	void showEvent(QShowEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void closeEvent(QCloseEvent *event) override;
	void moveEvent(QMoveEvent *event) override;

private:
	static void DrawCallback(void *param, uint32_t cx, uint32_t cy);
	static void RenderedCallback(void *param);
	void Draw(uint32_t cx, uint32_t cy);
	void OnRendered();
	void DrawFrame(uint32_t cx, uint32_t cy, gs_color_space space, bool tenBitTarget);
	bool StartPresenter(uint32_t cx, uint32_t cy);
	void FreeSlots();
	void RenderScaled(gs_texture_t *tex, uint32_t bw, uint32_t bh, uint32_t dw, uint32_t dh,
			  gs_color_space target, bool hdrCanvas);
	gs_texture_t *ApplyDelay(gs_texture_t *tex);
	void FreeDelayRing();
	void CreateDisplay();
	void ResizeDisplay();

	bool windowed;
	bool wantPresenter;
	bool smoothPacing = true;
	std::unique_ptr<VsyncPresenter> presenter;
	bool renderedCbAdded = false;
	bool tenBit;        /* requested; cleared if the output shader is missing */
	bool closingFromCode = false;
	obs_display_t *display = nullptr;
	QTimer *colorTimer = nullptr;

	std::atomic<int> scaleMode{2};
	std::atomic<bool> keepAspect{true};
	std::atomic<int> delayFrames{0};
	std::atomic<bool> dither{true};
	std::atomic<int> sdrWhiteNits{0};

	/* last frame, for the settings dialog */
	std::atomic<int> stSpace{-1};
	std::atomic<bool> stTenBit{false};
	std::atomic<bool> stDither{false};
	std::atomic<bool> stHdrCanvas{false};
	std::atomic<uint32_t> stCX{0}, stCY{0};

	/* graphics thread only */
	gs_effect_t *outputEffect = nullptr;
	gs_texrender_t *scaled = nullptr;
	gs_texture_t *slotTex[VsyncPresenter::SLOTS] = {};
	uint64_t slotGen = 0;
	int nextSlot = 0;
	uint64_t frameSeq = 0;
	uint32_t frameCounter = 0;
	std::vector<gs_texture_t *> ring;
	size_t ringPos = 0;
	size_t ringFilled = 0;
	uint32_t ringCX = 0, ringCY = 0;
	gs_color_format ringFormat = GS_UNKNOWN;
};
