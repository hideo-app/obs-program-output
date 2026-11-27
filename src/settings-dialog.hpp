// SPDX-License-Identifier: GPL-2.0-or-later
// Program Output - OBS Studio plugin
// Copyright (C) 2026 Gabriele C.

#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;
class QSpinBox;
class QLabel;
class QPushButton;
class QTimer;

class SettingsDialog : public QDialog {
public:
	explicit SettingsDialog(QWidget *parent);

	void Refresh();

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	void FillScreens();
	void FillDevices();
	void UpdateStats();
	void UpdateColorInfo();
	void UpdateTimingInfo();
	void StoreVideo(bool restartIfRunning);
	void StoreAudio(bool restartIfRunning);

	bool loading = false;

	QComboBox *screenCombo;
	QCheckBox *windowedCheck;
	QComboBox *scaleCombo;
	QCheckBox *aspectCheck;
	QSpinBox *videoDelaySpin;
	QCheckBox *cursorCheck;
	QComboBox *depthCombo;
	QCheckBox *ditherCheck;
	QSpinBox *whiteSpin;
	QLabel *colorInfo;
	QCheckBox *presenterCheck;
	QCheckBox *smoothCheck;
	QCheckBox *matchRefreshCheck;
	QCheckBox *matchResCheck;
	QLabel *timingInfo;
	QPushButton *videoButton;
	QLabel *videoInfo;

	QComboBox *deviceCombo;
	QComboBox *trackCombo;
	QSpinBox *bufferSpin;
	QSpinBox *audioDelaySpin;
	QPushButton *audioButton;
	QLabel *audioInfo;
	QPushButton *applySuggestion;

	QCheckBox *autostartCheck;

	QTimer *statsTimer;
	int suggestedFrames = 0;
	int suggestedAudioMs = 0;
	double audioTotalEma = 0.0; /* smoothed: OBS delivers 21 ms blocks */
};
