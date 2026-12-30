// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>

#include <QGuiApplication>
#include <QMainWindow>
#include <QPointer>
#include <QScreen>
#include <QTimer>
#include <qscreen_platform.h>

#include "plugin.hpp"
#include "settings-dialog.hpp"
#include "video-output.hpp"
#include "display-mode.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("program-output", "en-US")

MODULE_EXPORT const char *obs_module_name(void)
{
	return "Program Output";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return obs_module_text("Module.Description");
}

namespace {

ProgramOutputSettings g_settings;
QPointer<VideoOutputWindow> g_video;
ProgramAudioOutput *g_audio = nullptr;
QPointer<SettingsDialog> g_dialog;
QMetaObject::Connection g_screenAdded, g_screenRemoved;

obs_hotkey_id g_hkVideo = OBS_INVALID_HOTKEY_ID;
obs_hotkey_id g_hkAudio = OBS_INVALID_HOTKEY_ID;
obs_hotkey_id g_hkBoth = OBS_INVALID_HOTKEY_ID;
bool g_exiting = false;

/* display mode switched for the output (restored on stop / exit) */
DisplayModeChange g_modeChange;
std::string g_modeKey; /* screen + options the change was made for */
std::string g_modeInfo;
std::string g_modeScreen;
QTimer *g_modeTimer = nullptr;

std::string ConfigFile()
{
	char *path = obs_module_config_path("settings.json");
	std::string s = path ? path : "";
	bfree(path);
	return s;
}

void LoadSettingsFile()
{
	std::string path = ConfigFile();
	obs_data_t *d = obs_data_create_from_json_file_safe(path.c_str(), "bak");
	if (!d)
		d = obs_data_create();
	g_settings.Load(d);

	auto loadHotkey = [d](obs_hotkey_id id, const char *key) {
		obs_data_array_t *arr = obs_data_get_array(d, key);
		if (arr) {
			obs_hotkey_load(id, arr);
			obs_data_array_release(arr);
		}
	};
	loadHotkey(g_hkVideo, "hotkey_video");
	loadHotkey(g_hkAudio, "hotkey_audio");
	loadHotkey(g_hkBoth, "hotkey_both");

	obs_data_release(d);
}

void RunOnUi(std::function<void()> fn)
{
	QMetaObject::invokeMethod(qApp, std::move(fn), Qt::QueuedConnection);
}

void OnScreensChanged()
{
	/* monitor plugged / unplugged: re-place the output on the right one */
	if (g_exiting || !g_settings.video_enabled)
		return;
	QTimer::singleShot(750, qApp, []() {
		if (!g_exiting && g_settings.video_enabled)
			po::StartVideo();
		po::RefreshDialog();
	});
}

} // namespace

namespace po {

ProgramOutputSettings &Settings()
{
	return g_settings;
}

void SaveSettings()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}

	obs_data_t *d = obs_data_create();
	g_settings.Save(d);

	auto saveHotkey = [d](obs_hotkey_id id, const char *key) {
		if (id == OBS_INVALID_HOTKEY_ID)
			return;
		obs_data_array_t *arr = obs_hotkey_save(id);
		obs_data_set_array(d, key, arr);
		obs_data_array_release(arr);
	};
	saveHotkey(g_hkVideo, "hotkey_video");
	saveHotkey(g_hkAudio, "hotkey_audio");
	saveHotkey(g_hkBoth, "hotkey_both");

	std::string path = ConfigFile();
	obs_data_save_json_safe(d, path.c_str(), "tmp", "bak");
	obs_data_release(d);
}

QScreen *FindScreen(const ProgramOutputSettings &s)
{
	const auto screens = QGuiApplication::screens();
	/* 1. EDID serial (+ model): stable across reboots and port order */
	if (!s.monitor_serial.empty()) {
		QScreen *found = nullptr;
		int matches = 0;
		for (QScreen *scr : screens) {
			if (scr->serialNumber().toStdString() == s.monitor_serial &&
			    (s.monitor_model.empty() || scr->model().toStdString() == s.monitor_model)) {
				found = scr;
				matches++;
			}
		}
		if (matches == 1)
			return found;
	}
	/* 2. Qt name, 3. position in the list */
	if (!s.monitor_name.empty()) {
		for (QScreen *scr : screens)
			if (scr->name().toStdString() == s.monitor_name)
				return scr;
	}
	if (s.monitor_index >= 0 && s.monitor_index < screens.size())
		return screens[s.monitor_index];
	return QGuiApplication::primaryScreen();
}

bool VideoActive()
{
	return !g_video.isNull();
}

static void RestoreMode()
{
	RestoreDisplayMode(g_modeChange);
	g_modeChange = DisplayModeChange();
	g_modeKey.clear();
	g_modeInfo.clear();
	g_modeScreen.clear();
}

/* Switch the target display to the canvas resolution / a multiple of the
 * canvas FPS. Skipped when nothing changed since the last switch, so a
 * restart of the output (settings change) does not flicker the display. */
static void ApplyMode(QScreen *screen)
{
	const bool want = !g_settings.windowed && (g_settings.match_refresh || g_settings.match_resolution);
	struct obs_video_info ovi = {};
	obs_get_video_info(&ovi);
	char key[512];
	snprintf(key, sizeof(key), "%s|%d|%d|%ux%u|%u/%u", screen ? screen->name().toUtf8().constData() : "",
		 (int)g_settings.match_refresh, (int)g_settings.match_resolution, ovi.base_width, ovi.base_height,
		 ovi.fps_num, ovi.fps_den);
	if (want && key == g_modeKey)
		return;
	const std::string screenName = screen ? screen->name().toStdString() : std::string();
	const bool sameScreen = g_modeChange.changed && screenName == g_modeScreen;
	/* same display, only the canvas changed: switch straight to the new
	 * mode (one flicker, not two) and keep the original mode for restore */
	if (!want || !screen || !sameScreen)
		RestoreMode();
	if (!want || !screen)
		return;
	auto *native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
	if (!native)
		return;
	DisplayModeChange r = MatchDisplayMode(native->handle(), ovi.base_width, ovi.base_height, ovi.fps_num,
					       ovi.fps_den, g_settings.match_resolution, g_settings.match_refresh);
	if (r.changed || !sameScreen)
		g_modeChange = r;
	g_modeInfo = r.description;
	g_modeKey = key;
	g_modeScreen = screenName;
}

/* OBS has no event for a video reset (FPS / canvas size changed in the
 * settings): poll it and follow with the display mode. */
static void CheckModeStillMatches()
{
	if (g_exiting || !g_video || g_settings.windowed ||
	    !(g_settings.match_refresh || g_settings.match_resolution))
		return;
	ApplyMode(FindScreen(g_settings));
	RefreshDialog();
}

static void DestroyVideoWindow()
{
	if (!g_video)
		return;
	VideoOutputWindow *w = g_video.data();
	g_video = nullptr;
	w->onUserClosed = nullptr;
	w->DestroyDisplay();
	w->close();
	delete w;
}

void StartVideo()
{
	DestroyVideoWindow();

	QScreen *screen = FindScreen(g_settings);
	ApplyMode(screen);

	auto *w = new VideoOutputWindow(g_settings.windowed, g_settings.sdr_depth == 1, g_settings.vsync_presenter);
	w->SetScaleMode(g_settings.scale_mode);
	w->SetKeepAspect(g_settings.keep_aspect);
	w->SetDelayFrames(g_settings.video_delay_frames);
	w->SetDither(g_settings.dither);
	w->SetSdrWhiteNits(g_settings.sdr_white_nits);
	w->SetSmoothPacing(g_settings.smooth_pacing);
	w->SetHideCursor(g_settings.hide_cursor);
	w->onUserClosed = []() {
		DestroyVideoWindow();
		RestoreMode();
		g_settings.video_enabled = false;
		SaveSettings();
		RefreshDialog();
	};
	g_video = w;
	w->ShowOnScreen(screen);

	if (!g_settings.video_enabled) {
		g_settings.video_enabled = true;
		SaveSettings();
	}
}

void StopVideo()
{
	DestroyVideoWindow();
	RestoreMode();
	if (!g_exiting && g_settings.video_enabled) {
		g_settings.video_enabled = false;
		SaveSettings();
	}
}

void ApplyVideoLive()
{
	if (!g_video)
		return;
	g_video->SetScaleMode(g_settings.scale_mode);
	g_video->SetKeepAspect(g_settings.keep_aspect);
	g_video->SetDelayFrames(g_settings.video_delay_frames);
	g_video->SetDither(g_settings.dither);
	g_video->SetSdrWhiteNits(g_settings.sdr_white_nits);
	g_video->SetSmoothPacing(g_settings.smooth_pacing);
	g_video->SetHideCursor(g_settings.hide_cursor);
}

TimingStatus GetTimingStatus()
{
	TimingStatus t;
	t.modeInfo = g_modeInfo;
	if (!g_video || !g_video->UsingPresenter())
		return t;
	const VsyncPresenter::Stats s = g_video->GetPresenterStats();
	t.presenter = true;
	t.vblankTiming = s.vblankTiming;
	t.refreshHz = s.refreshHz;
	t.fps = s.fps;
	t.presented = s.presented;
	t.dropped = s.dropped;
	t.irregular = s.irregular;
	t.latencyMs = s.latencyMs;
	t.marginMs = s.marginMs;
	t.gpuWaits = s.gpuWaits;
	t.crossAdapter = s.crossAdapter;
	t.renderGpu = s.renderGpu;
	t.outputGpu = s.outputGpu;
	t.error = s.error;
	return t;
}

VideoStatus GetVideoStatus()
{
	VideoStatus out;
	if (!g_video)
		return out;
	const VideoOutputWindow::Status s = g_video->GetStatus();
	out.valid = s.valid;
	out.space = (int)s.space;
	out.tenBit = s.tenBit;
	out.dither = s.dither;
	out.hdrCanvas = s.hdrCanvas;
	out.cx = s.cx;
	out.cy = s.cy;
	return out;
}

bool AudioActive()
{
	return g_audio && g_audio->Active();
}

void StartAudio()
{
	if (!g_audio)
		return;
	g_audio->Start(g_settings.audio_device_id, g_settings.audio_track, g_settings.audio_buffer_ms,
		       g_settings.audio_delay_ms);
	if (!g_settings.audio_enabled) {
		g_settings.audio_enabled = true;
		SaveSettings();
	}
}

void StopAudio()
{
	if (g_audio)
		g_audio->Stop();
	if (!g_exiting && g_settings.audio_enabled) {
		g_settings.audio_enabled = false;
		SaveSettings();
	}
}

void ApplyAudioLive()
{
	if (!g_audio)
		return;
	g_audio->SetBufferMs(g_settings.audio_buffer_ms);
	g_audio->SetDelayMs(g_settings.audio_delay_ms);
}

ProgramAudioOutput::Stats AudioStats()
{
	return g_audio ? g_audio->GetStats() : ProgramAudioOutput::Stats();
}

void RefreshDialog()
{
	if (g_dialog && g_dialog->isVisible())
		g_dialog->Refresh();
}

} // namespace po

/* ------------------------------------------------------------------------ */

static void OpenDialog(void *)
{
	if (!g_dialog) {
		auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
		g_dialog = new SettingsDialog(main);
	}
	g_dialog->show();
	g_dialog->raise();
	g_dialog->activateWindow();
}

static void HotkeyVideo(void *, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	RunOnUi([]() {
		if (po::VideoActive())
			po::StopVideo();
		else
			po::StartVideo();
		po::RefreshDialog();
	});
}

static void HotkeyAudio(void *, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	RunOnUi([]() {
		if (po::AudioActive())
			po::StopAudio();
		else
			po::StartAudio();
		po::RefreshDialog();
	});
}

static void HotkeyBoth(void *, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	RunOnUi([]() {
		const bool anyOn = po::VideoActive() || po::AudioActive();
		if (anyOn) {
			po::StopVideo();
			po::StopAudio();
		} else {
			po::StartVideo();
			po::StartAudio();
		}
		po::RefreshDialog();
	});
}

static void OnFrontendEvent(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		g_screenAdded = QObject::connect(qApp, &QGuiApplication::screenAdded, qApp,
						 [](QScreen *) { OnScreensChanged(); });
		g_screenRemoved = QObject::connect(qApp, &QGuiApplication::screenRemoved, qApp,
						   [](QScreen *) { OnScreensChanged(); });
		g_modeTimer = new QTimer(qApp);
		g_modeTimer->setInterval(2000);
		QObject::connect(g_modeTimer, &QTimer::timeout, qApp, []() { po::CheckModeStillMatches(); });
		g_modeTimer->start();
		if (g_settings.autostart) {
			if (g_settings.video_enabled)
				po::StartVideo();
			if (g_settings.audio_enabled)
				po::StartAudio();
		}
		break;

	case OBS_FRONTEND_EVENT_EXIT:
		g_exiting = true;
		QObject::disconnect(g_screenAdded);
		QObject::disconnect(g_screenRemoved);
		if (g_modeTimer) {
			g_modeTimer->stop();
			delete g_modeTimer;
			g_modeTimer = nullptr;
		}
		/* keep video_enabled / audio_enabled so autostart restores them */
		po::SaveSettings();
		po::StopVideo();
		po::StopAudio();
		break;

	default:
		break;
	}
}

bool obs_module_load(void)
{
	g_audio = new ProgramAudioOutput();

	g_hkVideo = obs_hotkey_register_frontend("program_output.toggle_video", obs_module_text("Hotkey.Video"),
						 HotkeyVideo, nullptr);
	g_hkAudio = obs_hotkey_register_frontend("program_output.toggle_audio", obs_module_text("Hotkey.Audio"),
						 HotkeyAudio, nullptr);
	g_hkBoth = obs_hotkey_register_frontend("program_output.toggle_both", obs_module_text("Hotkey.Both"),
						HotkeyBoth, nullptr);

	LoadSettingsFile();

	obs_frontend_add_tools_menu_item(obs_module_text("Menu.Title"), OpenDialog, nullptr);
	obs_frontend_add_event_callback(OnFrontendEvent, nullptr);

	blog(LOG_INFO, "[program-output] loaded");
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(OnFrontendEvent, nullptr);
	if (g_audio) {
		g_audio->Stop();
		delete g_audio;
		g_audio = nullptr;
	}
	if (g_hkVideo != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hkVideo);
	if (g_hkAudio != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hkAudio);
	if (g_hkBoth != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hkBoth);
}
