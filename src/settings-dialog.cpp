// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#include "settings-dialog.hpp"

#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <obs-module.h>

#include "plugin.hpp"
#include "av-sync.hpp"

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

SettingsDialog::SettingsDialog(QWidget *parent) : QDialog(parent)
{
	setWindowTitle(T("Dialog.Title"));
	setAttribute(Qt::WA_DeleteOnClose, false);
	setMinimumWidth(520);

	auto *root = new QVBoxLayout(this);

	/* ---------------- video ---------------- */
	auto *videoBox = new QGroupBox(T("Video.Group"), this);
	auto *vf = new QFormLayout(videoBox);

	screenCombo = new QComboBox(videoBox);
	auto *refreshScreens = new QPushButton(T("Refresh"), videoBox);
	auto *screenRow = new QHBoxLayout();
	screenRow->addWidget(screenCombo, 1);
	screenRow->addWidget(refreshScreens);
	vf->addRow(T("Video.Monitor"), screenRow);

	windowedCheck = new QCheckBox(T("Video.Windowed"), videoBox);
	vf->addRow(QString(), windowedCheck);

	scaleCombo = new QComboBox(videoBox);
	scaleCombo->addItem(T("Scale.Bilinear"), 0);
	scaleCombo->addItem(T("Scale.Bicubic"), 1);
	scaleCombo->addItem(T("Scale.Lanczos"), 2);
	scaleCombo->addItem(T("Scale.Area"), 3);
	vf->addRow(T("Video.Scale"), scaleCombo);

	aspectCheck = new QCheckBox(T("Video.KeepAspect"), videoBox);
	vf->addRow(QString(), aspectCheck);

	cursorCheck = new QCheckBox(T("Video.HideCursor"), videoBox);
	vf->addRow(QString(), cursorCheck);

	depthCombo = new QComboBox(videoBox);
	depthCombo->addItem(T("Color.Depth8"), 0);
	depthCombo->addItem(T("Color.Depth10"), 1);
	vf->addRow(T("Color.Depth"), depthCombo);

	ditherCheck = new QCheckBox(T("Color.Dither"), videoBox);
	vf->addRow(QString(), ditherCheck);

	whiteSpin = new QSpinBox(videoBox);
	whiteSpin->setRange(79, 1000);
	whiteSpin->setSingleStep(10);
	whiteSpin->setSuffix(" nit");
	/* 79 is shown as "OBS" and stored as 0 */
	whiteSpin->setSpecialValueText(T("Color.WhiteObs"));
	vf->addRow(T("Color.White"), whiteSpin);

	colorInfo = new QLabel(videoBox);
	colorInfo->setWordWrap(true);
	vf->addRow(colorInfo);

	presenterCheck = new QCheckBox(T("Timing.Presenter"), videoBox);
	vf->addRow(T("Timing.Group"), presenterCheck);
	smoothCheck = new QCheckBox(T("Timing.Smooth"), videoBox);
	vf->addRow(QString(), smoothCheck);
	matchRefreshCheck = new QCheckBox(T("Timing.MatchRefresh"), videoBox);
	vf->addRow(QString(), matchRefreshCheck);
	matchResCheck = new QCheckBox(T("Timing.MatchResolution"), videoBox);
	vf->addRow(QString(), matchResCheck);
	timingInfo = new QLabel(videoBox);
	timingInfo->setWordWrap(true);
	vf->addRow(timingInfo);

	videoDelaySpin = new QSpinBox(videoBox);
	videoDelaySpin->setRange(0, 60);
	videoDelaySpin->setSuffix(T("Unit.Frames"));
	vf->addRow(T("Video.Delay"), videoDelaySpin);

	videoInfo = new QLabel(videoBox);
	videoInfo->setWordWrap(true);
	vf->addRow(videoInfo);

	videoButton = new QPushButton(videoBox);
	vf->addRow(videoButton);

	root->addWidget(videoBox);

	/* ---------------- audio ---------------- */
	auto *audioBox = new QGroupBox(T("Audio.Group"), this);
	auto *af = new QFormLayout(audioBox);

	deviceCombo = new QComboBox(audioBox);
	auto *refreshDevices = new QPushButton(T("Refresh"), audioBox);
	auto *devRow = new QHBoxLayout();
	devRow->addWidget(deviceCombo, 1);
	devRow->addWidget(refreshDevices);
	af->addRow(T("Audio.Device"), devRow);

	trackCombo = new QComboBox(audioBox);
	for (int i = 0; i < 6; i++)
		trackCombo->addItem(T("Audio.Track").arg(i + 1), i);
	af->addRow(T("Audio.Source"), trackCombo);

	bufferSpin = new QSpinBox(audioBox);
	bufferSpin->setRange(10, 500);
	bufferSpin->setSuffix(" ms");
	af->addRow(T("Audio.Buffer"), bufferSpin);

	audioDelaySpin = new QSpinBox(audioBox);
	audioDelaySpin->setRange(0, 2000);
	audioDelaySpin->setSuffix(" ms");
	af->addRow(T("Audio.Delay"), audioDelaySpin);

	auto *hint = new QLabel(T("Audio.Hint"), audioBox);
	hint->setWordWrap(true);
	af->addRow(hint);

	audioInfo = new QLabel(audioBox);
	audioInfo->setWordWrap(true);
	audioInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
	af->addRow(audioInfo);

	applySuggestion = new QPushButton(audioBox);
	applySuggestion->setVisible(false);
	af->addRow(applySuggestion);

	audioButton = new QPushButton(audioBox);
	af->addRow(audioButton);

	root->addWidget(audioBox);

	/* ---------------- general ---------------- */
	autostartCheck = new QCheckBox(T("Autostart"), this);
	root->addWidget(autostartCheck);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::hide);
	root->addWidget(buttons);

	/* ---------------- wiring ---------------- */
	connect(refreshScreens, &QPushButton::clicked, this, [this]() { FillScreens(); });
	connect(refreshDevices, &QPushButton::clicked, this, [this]() { FillDevices(); });

	connect(screenCombo, &QComboBox::currentIndexChanged, this, [this]() { StoreVideo(true); });
	connect(windowedCheck, &QCheckBox::toggled, this, [this]() { StoreVideo(true); });
	connect(scaleCombo, &QComboBox::currentIndexChanged, this, [this]() { StoreVideo(false); });
	connect(aspectCheck, &QCheckBox::toggled, this, [this]() { StoreVideo(false); });
	connect(cursorCheck, &QCheckBox::toggled, this, [this]() { StoreVideo(false); });
	connect(videoDelaySpin, &QSpinBox::valueChanged, this, [this]() { StoreVideo(false); });
	connect(depthCombo, &QComboBox::currentIndexChanged, this, [this]() { StoreVideo(true); });
	connect(presenterCheck, &QCheckBox::toggled, this, [this]() { StoreVideo(true); });
	connect(smoothCheck, &QCheckBox::toggled, this, [this]() { StoreVideo(false); });
	connect(matchRefreshCheck, &QCheckBox::toggled, this, [this]() { StoreVideo(true); });
	connect(matchResCheck, &QCheckBox::toggled, this, [this]() { StoreVideo(true); });
	connect(ditherCheck, &QCheckBox::toggled, this, [this]() { StoreVideo(false); });
	connect(whiteSpin, &QSpinBox::valueChanged, this, [this]() { StoreVideo(false); });

	connect(deviceCombo, &QComboBox::currentIndexChanged, this, [this]() { StoreAudio(true); });
	connect(trackCombo, &QComboBox::currentIndexChanged, this, [this]() { StoreAudio(true); });
	connect(bufferSpin, &QSpinBox::valueChanged, this, [this]() { StoreAudio(false); });
	connect(audioDelaySpin, &QSpinBox::valueChanged, this, [this]() { StoreAudio(false); });

	connect(autostartCheck, &QCheckBox::toggled, this, [this](bool on) {
		if (loading)
			return;
		po::Settings().autostart = on;
		po::SaveSettings();
	});

	connect(videoButton, &QPushButton::clicked, this, [this]() {
		if (po::VideoActive())
			po::StopVideo();
		else
			po::StartVideo();
		Refresh();
	});
	connect(audioButton, &QPushButton::clicked, this, [this]() {
		if (po::AudioActive())
			po::StopAudio();
		else
			po::StartAudio();
		Refresh();
	});
	connect(applySuggestion, &QPushButton::clicked, this, [this]() {
		videoDelaySpin->setValue(suggestedFrames);
		audioDelaySpin->setValue(suggestedAudioMs);
	});

	statsTimer = new QTimer(this);
	statsTimer->setInterval(500);
	connect(statsTimer, &QTimer::timeout, this, [this]() { UpdateStats(); });

	Refresh();
}

void SettingsDialog::FillScreens()
{
	const auto &s = po::Settings();
	const bool prev = loading;
	loading = true;
	screenCombo->clear();
	QScreen *current = po::FindScreen(s);
	const auto screens = QGuiApplication::screens();
	for (int i = 0; i < screens.size(); i++) {
		QScreen *scr = screens[i];
		const QRect g = scr->geometry();
		const qreal dpr = scr->devicePixelRatio();
		QString label = QString("%1: %2 %3 (%4x%5 @ %6,%7)")
					.arg(i + 1)
					.arg(scr->manufacturer() + " " + scr->model())
					.arg(scr->name())
					.arg((int)std::lround(g.width() * dpr))
					.arg((int)std::lround(g.height() * dpr))
					.arg(g.x())
					.arg(g.y());
		if (scr == QGuiApplication::primaryScreen())
			label += " " + T("Video.Primary");
		screenCombo->addItem(label.simplified(), scr->name());
		if (scr == current)
			screenCombo->setCurrentIndex(i);
	}
	loading = prev;
}

static bool EnumDevice(void *data, const char *name, const char *id)
{
	auto *combo = static_cast<QComboBox *>(data);
	combo->addItem(QString::fromUtf8(name), QString::fromUtf8(id));
	return true;
}

void SettingsDialog::FillDevices()
{
	const auto &s = po::Settings();
	const bool prev = loading;
	loading = true;
	deviceCombo->clear();
	deviceCombo->addItem(T("Audio.DefaultDevice"), QString("default"));
	obs_enum_audio_monitoring_devices(EnumDevice, deviceCombo);

	int idx = deviceCombo->findData(QString::fromStdString(s.audio_device_id));
	if (idx < 0) {
		/* remember a device that is currently unplugged (HDMI off) */
		QString name = s.audio_device_name.empty() ? QString::fromStdString(s.audio_device_id)
							   : QString::fromStdString(s.audio_device_name);
		deviceCombo->addItem(name + " " + T("Audio.NotConnected"), QString::fromStdString(s.audio_device_id));
		idx = deviceCombo->count() - 1;
	}
	deviceCombo->setCurrentIndex(idx);
	loading = prev;
}

void SettingsDialog::Refresh()
{
	const auto &s = po::Settings();
	loading = true;

	FillScreens();
	windowedCheck->setChecked(s.windowed);
	scaleCombo->setCurrentIndex(scaleCombo->findData(s.scale_mode));
	aspectCheck->setChecked(s.keep_aspect);
	cursorCheck->setChecked(s.hide_cursor);
	videoDelaySpin->setValue(s.video_delay_frames);
	depthCombo->setCurrentIndex(depthCombo->findData(s.sdr_depth));
	ditherCheck->setChecked(s.dither);
	presenterCheck->setChecked(s.vsync_presenter);
	smoothCheck->setChecked(s.smooth_pacing);
	smoothCheck->setEnabled(s.vsync_presenter);
	matchRefreshCheck->setChecked(s.match_refresh);
	matchResCheck->setChecked(s.match_resolution);
	whiteSpin->setValue(s.sdr_white_nits > 0 ? s.sdr_white_nits : whiteSpin->minimum());

	FillDevices();
	trackCombo->setCurrentIndex(s.audio_track);
	bufferSpin->setValue(s.audio_buffer_ms);
	audioDelaySpin->setValue(s.audio_delay_ms);

	autostartCheck->setChecked(s.autostart);

	videoButton->setText(po::VideoActive() ? T("Video.Stop") : T("Video.Start"));
	audioButton->setText(po::AudioActive() ? T("Audio.Stop") : T("Audio.Start"));

	struct obs_video_info ovi = {};
	if (obs_get_video_info(&ovi)) {
		videoInfo->setText(T("Video.Info").arg(ovi.base_width).arg(ovi.base_height));
	}

	loading = false;
	UpdateStats();
}

void SettingsDialog::StoreVideo(bool restartIfRunning)
{
	if (loading)
		return;
	auto &s = po::Settings();
	s.monitor_name = screenCombo->currentData().toString().toStdString();
	s.monitor_index = std::max(0, screenCombo->currentIndex());
	{
		const auto screens = QGuiApplication::screens();
		const int i = screenCombo->currentIndex();
		if (i >= 0 && i < screens.size()) {
			s.monitor_serial = screens[i]->serialNumber().toStdString();
			s.monitor_model = screens[i]->model().toStdString();
		}
	}
	s.windowed = windowedCheck->isChecked();
	s.scale_mode = scaleCombo->currentData().toInt();
	s.keep_aspect = aspectCheck->isChecked();
	s.hide_cursor = cursorCheck->isChecked();
	s.video_delay_frames = videoDelaySpin->value();
	s.sdr_depth = depthCombo->currentData().toInt();
	s.dither = ditherCheck->isChecked();
	s.vsync_presenter = presenterCheck->isChecked();
	s.smooth_pacing = smoothCheck->isChecked();
	smoothCheck->setEnabled(s.vsync_presenter);
	s.match_refresh = matchRefreshCheck->isChecked();
	s.match_resolution = matchResCheck->isChecked();
	s.sdr_white_nits = whiteSpin->value() == whiteSpin->minimum() ? 0 : whiteSpin->value();
	po::SaveSettings();

	if (po::VideoActive()) {
		if (restartIfRunning)
			po::StartVideo(); /* restarts on the new screen */
		else
			po::ApplyVideoLive();
	}
}

void SettingsDialog::StoreAudio(bool restartIfRunning)
{
	if (loading)
		return;
	auto &s = po::Settings();
	s.audio_device_id = deviceCombo->currentData().toString().toStdString();
	if (s.audio_device_id != "default")
		s.audio_device_name = deviceCombo->currentText().toStdString();
	else
		s.audio_device_name.clear();
	s.audio_track = trackCombo->currentData().toInt();
	s.audio_buffer_ms = bufferSpin->value();
	s.audio_delay_ms = audioDelaySpin->value();
	po::SaveSettings();

	if (po::AudioActive()) {
		if (restartIfRunning)
			po::StartAudio();
		else
			po::ApplyAudioLive();
	}
}

void SettingsDialog::UpdateStats()
{
	videoButton->setText(po::VideoActive() ? T("Video.Stop") : T("Video.Start"));
	audioButton->setText(po::AudioActive() ? T("Audio.Stop") : T("Audio.Start"));

	UpdateColorInfo();
	UpdateTimingInfo();

	auto st = po::AudioStats();
	if (!st.running || !st.deviceOpen)
		audioTotalEma = 0.0;
	if (!st.running) {
		audioInfo->setText(T("Audio.Inactive"));
		applySuggestion->setVisible(false);
		return;
	}
	if (!st.deviceOpen) {
		audioInfo->setText(T("Audio.WaitingDevice").arg(QString::fromStdString(st.error)));
		applySuggestion->setVisible(false);
		return;
	}

	const double total = st.obsLagMs + st.bufferedMs + st.deviceMs;
	audioInfo->setText(T("Audio.Stats")
				   .arg(total, 0, 'f', 0)
				   .arg(st.obsLagMs, 0, 'f', 0)
				   .arg(st.bufferedMs, 0, 'f', 0)
				   .arg(st.deviceMs, 0, 'f', 0)
				   .arg(st.ratioPpm, 0, 'f', 0)
				   .arg(st.underruns)
				   .arg(st.resyncs));

	struct obs_video_info ovi = {};
	if (!po::VideoActive() || !obs_get_video_info(&ovi) || !ovi.fps_num) {
		applySuggestion->setVisible(false);
		return;
	}
	const double frameMs = 1000.0 * ovi.fps_den / ovi.fps_num;

	/* video latency: measured by the vsync presenter; with an OBS display
	 * the frame is shown at the next refresh, about one frame */
	const po::TimingStatus ts = po::GetTimingStatus();
	const bool measured = ts.presenter && ts.latencyMs > 0.0;
	const double videoMs = measured ? ts.latencyMs : frameMs;

	audioTotalEma = audioTotalEma > 0.0 ? audioTotalEma * 0.8 + total * 0.2 : total;
	const avsync::Alignment al =
		avsync::Compute(audioTotalEma, po::Settings().audio_delay_ms, videoMs, frameMs);
	suggestedFrames = std::min(al.videoFrames, videoDelaySpin->maximum());
	suggestedAudioMs = std::min(al.audioDelayMs, audioDelaySpin->maximum());

	audioInfo->setText(audioInfo->text() + "\n" +
			   T(measured ? "Sync.VideoMeasured" : "Sync.VideoEstimated").arg(videoMs, 0, 'f', 0));
	applySuggestion->setText(T("Audio.ApplySuggestion").arg(suggestedFrames).arg(suggestedAudioMs));
	/* hide when already applied (3 ms tolerance: measurement noise) */
	const bool applied = suggestedFrames == videoDelaySpin->value() &&
			     std::abs(suggestedAudioMs - audioDelaySpin->value()) <= 3;
	applySuggestion->setVisible(!applied);
}

void SettingsDialog::UpdateColorInfo()
{
	const po::VideoStatus v = po::GetVideoStatus();
	if (!v.valid) {
		colorInfo->setText(T("Color.Inactive"));
		return;
	}
	QString mode;
	switch ((gs_color_space)v.space) {
	case GS_CS_709_SCRGB:
		mode = T("Color.ModeHdr");
		break;
	case GS_CS_SRGB_16F:
		mode = T("Color.ModeFp16");
		break;
	default:
		mode = v.tenBit ? T("Color.Mode10") : T("Color.Mode8");
		if (v.dither)
			mode += " + " + T("Color.Dithered");
		break;
	}
	const QString canvas = v.hdrCanvas ? T("Color.CanvasHdr") : T("Color.CanvasSdr");
	colorInfo->setText(T("Color.Status").arg(mode, canvas).arg(v.cx).arg(v.cy));
}

void SettingsDialog::UpdateTimingInfo()
{
	const po::TimingStatus t = po::GetTimingStatus();
	QString text;
	if (!t.modeInfo.empty())
		text = T("Timing.Mode").arg(QString::fromStdString(t.modeInfo)) + "\n";
	if (!po::VideoActive()) {
		timingInfo->setText(text + T("Timing.Inactive"));
		return;
	}
	if (!t.presenter) {
		timingInfo->setText(text + T("Timing.ObsDisplay"));
		return;
	}
	if (!t.error.empty()) {
		timingInfo->setText(text + T("Timing.Error").arg(QString::fromStdString(t.error)));
		return;
	}
	const double ratio = t.fps > 0.0 ? t.refreshHz / t.fps : 0.0;
	text += T("Timing.Stats")
			.arg(t.refreshHz, 0, 'f', 3)
			.arg(t.fps, 0, 'f', 3)
			.arg(ratio, 0, 'f', 2)
			.arg(t.irregular)
			.arg(t.dropped)
			.arg(t.latencyMs, 0, 'f', 0)
			.arg(t.marginMs, 0, 'f', 1)
			.arg(t.gpuWaits);
	if (t.crossAdapter)
		text += "\n" + T("Timing.CrossAdapter")
					.arg(QString::fromStdString(t.outputGpu), QString::fromStdString(t.renderGpu));
	if (ratio > 0.0 && std::fabs(ratio - std::round(ratio)) > 0.02)
		text += "\n" + T("Timing.NotMultiple");
	if (!t.vblankTiming)
		text += "\n" + T("Timing.NoVblank");
	timingInfo->setText(text);
}

void SettingsDialog::showEvent(QShowEvent *event)
{
	QDialog::showEvent(event);
	Refresh();
	statsTimer->start();
}

void SettingsDialog::hideEvent(QHideEvent *event)
{
	QDialog::hideEvent(event);
	statsTimer->stop();
}
