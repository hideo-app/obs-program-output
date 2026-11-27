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
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <ksmedia.h>
#include <wrl/client.h>

#include "audio-output.hpp"

#include <algorithm>
#include <cstring>

#include <obs-module.h>
#include <util/platform.h>

using Microsoft::WRL::ComPtr;

#define LOG_PREFIX "[program-output] "

static DWORD ChannelMaskFor(enum speaker_layout speakers)
{
	switch (speakers) {
	case SPEAKERS_MONO:
		return KSAUDIO_SPEAKER_MONO;
	case SPEAKERS_STEREO:
		return KSAUDIO_SPEAKER_STEREO;
	case SPEAKERS_2POINT1:
		return KSAUDIO_SPEAKER_2POINT1;
	case SPEAKERS_4POINT0:
		return KSAUDIO_SPEAKER_SURROUND;
	case SPEAKERS_4POINT1:
		return KSAUDIO_SPEAKER_SURROUND | SPEAKER_LOW_FREQUENCY;
	case SPEAKERS_5POINT1:
		return KSAUDIO_SPEAKER_5POINT1_SURROUND;
	case SPEAKERS_7POINT1:
		return KSAUDIO_SPEAKER_7POINT1_SURROUND;
	default:
		return 0;
	}
}

static std::wstring Utf8ToWide(const std::string &s)
{
	if (s.empty())
		return {};
	int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
	std::wstring w((size_t)len, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), len);
	return w;
}

ProgramAudioOutput::~ProgramAudioOutput()
{
	Stop();
}

bool ProgramAudioOutput::Start(const std::string &id, int trackIdx, int bufMs, int dlyMs)
{
	Stop();

	struct obs_audio_info oai = {};
	if (!obs_get_audio_info(&oai)) {
		std::lock_guard<std::mutex> lk(statsMutex);
		stats.error = "OBS audio is not initialised";
		return false;
	}

	deviceId = id.empty() ? "default" : id;
	track = std::clamp(trackIdx, 0, MAX_AUDIO_MIXES - 1);
	sampleRate = oai.samples_per_sec;
	speakers = oai.speakers;
	channels = get_audio_channels(speakers);
	if (!channels) {
		speakers = SPEAKERS_STEREO;
		channels = 2;
	}
	bufferMs = bufMs;
	delayMs = dlyMs;

	{
		std::lock_guard<std::mutex> lk(ringMutex);
		ringCap = (size_t)sampleRate * 5; /* 5 s, more than any sane delay */
		ring.assign(ringCap * channels, 0.0f);
		ringHead = 0;
		ringCount = 0;
	}
	{
		std::lock_guard<std::mutex> lk(statsMutex);
		stats = Stats();
		stats.running = true;
	}

	stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	running = true;

	struct audio_convert_info conv = {};
	conv.samples_per_sec = sampleRate;
	conv.format = AUDIO_FORMAT_FLOAT; /* interleaved float32 */
	conv.speakers = speakers;
	conv.allow_clipping = true; /* do not touch the program samples */
	obs_add_raw_audio_callback((size_t)track, &conv, AudioCallback, this);

	thread = std::thread(&ProgramAudioOutput::ThreadMain, this);

	blog(LOG_INFO, LOG_PREFIX "audio output started: track %d -> device '%s' (%u Hz, %u ch, buffer %d ms, delay %d ms)",
	     track + 1, deviceId.c_str(), sampleRate, channels, bufMs, dlyMs);
	return true;
}

void ProgramAudioOutput::Stop()
{
	if (!running && !thread.joinable())
		return;

	/* after this returns the mixer thread will not call us anymore */
	obs_remove_raw_audio_callback((size_t)track, AudioCallback, this);

	running = false;
	if (stopEvent)
		SetEvent((HANDLE)stopEvent);
	if (thread.joinable())
		thread.join();
	if (stopEvent) {
		CloseHandle((HANDLE)stopEvent);
		stopEvent = nullptr;
	}

	std::lock_guard<std::mutex> lk(statsMutex);
	stats.running = false;
	stats.deviceOpen = false;
	blog(LOG_INFO, LOG_PREFIX "audio output stopped");
}

ProgramAudioOutput::Stats ProgramAudioOutput::GetStats()
{
	std::lock_guard<std::mutex> lk(statsMutex);
	Stats s = stats;
	s.obsLagMs = (double)obsLagNs.load() / 1000000.0;
	return s;
}

/* ------------------------------------------------------------------------ */
/* ring buffer (caller holds ringMutex)                                      */

void ProgramAudioOutput::RingWrite(const float *src, size_t frames)
{
	if (!ringCap)
		return;
	if (frames > ringCap) {
		src += (frames - ringCap) * channels;
		frames = ringCap;
	}
	/* overflow: drop the oldest samples */
	if (ringCount + frames > ringCap)
		RingDrop(ringCount + frames - ringCap);

	size_t tail = (ringHead + ringCount) % ringCap;
	size_t first = std::min(frames, ringCap - tail);
	memcpy(&ring[tail * channels], src, first * channels * sizeof(float));
	if (frames > first)
		memcpy(&ring[0], src + first * channels, (frames - first) * channels * sizeof(float));
	ringCount += frames;
}

size_t ProgramAudioOutput::RingRead(float *dst, size_t frames)
{
	frames = std::min(frames, ringCount);
	size_t first = std::min(frames, ringCap - ringHead);
	memcpy(dst, &ring[ringHead * channels], first * channels * sizeof(float));
	if (frames > first)
		memcpy(dst + first * channels, &ring[0], (frames - first) * channels * sizeof(float));
	ringHead = (ringHead + frames) % ringCap;
	ringCount -= frames;
	return frames;
}

void ProgramAudioOutput::RingDrop(size_t frames)
{
	frames = std::min(frames, ringCount);
	ringHead = (ringHead + frames) % ringCap;
	ringCount -= frames;
}

/* ------------------------------------------------------------------------ */
/* OBS mixer thread                                                         */

void ProgramAudioOutput::AudioCallback(void *param, size_t, struct audio_data *data)
{
	static_cast<ProgramAudioOutput *>(param)->OnAudio(data);
}

void ProgramAudioOutput::OnAudio(const struct audio_data *data)
{
	if (!running || !data || !data->data[0] || !data->frames)
		return;

	const uint64_t now = os_gettime_ns();
	if (data->timestamp && now > data->timestamp)
		obsLagNs = (int64_t)(now - data->timestamp);

	std::lock_guard<std::mutex> lk(ringMutex);
	RingWrite(reinterpret_cast<const float *>(data->data[0]), data->frames);
}

/* ------------------------------------------------------------------------ */
/* WASAPI render thread                                                     */

void ProgramAudioOutput::ThreadMain()
{
	HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	DWORD taskIndex = 0;
	HANDLE avrt = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

	while (running) {
		RunDevice();
		if (!running)
			break;
		{
			std::lock_guard<std::mutex> lk(statsMutex);
			stats.deviceOpen = false;
		}
		/* device missing / unplugged (e.g. HDMI): retry every second */
		WaitForSingleObject((HANDLE)stopEvent, 1000);
	}

	if (avrt)
		AvRevertMmThreadCharacteristics(avrt);
	if (SUCCEEDED(hrCo))
		CoUninitialize();
}

bool ProgramAudioOutput::RunDevice()
{
	auto fail = [this](const char *what, HRESULT hr) {
		char buf[256];
		snprintf(buf, sizeof(buf), "%s (0x%08lX)", what, (unsigned long)hr);
		std::lock_guard<std::mutex> lk(statsMutex);
		if (stats.error != buf)
			blog(LOG_WARNING, LOG_PREFIX "audio: %s", buf);
		stats.error = buf;
		return true;
	};

	ComPtr<IMMDeviceEnumerator> enumerator;
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
				      IID_PPV_ARGS(&enumerator));
	if (FAILED(hr))
		return fail("cannot create device enumerator", hr);

	ComPtr<IMMDevice> device;
	if (deviceId == "default")
		hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
	else
		hr = enumerator->GetDevice(Utf8ToWide(deviceId).c_str(), &device);
	if (FAILED(hr))
		return fail("audio device not found", hr);

	ComPtr<IAudioClient> client;
	hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)client.GetAddressOf());
	if (FAILED(hr))
		return fail("cannot activate audio device", hr);

	WAVEFORMATEXTENSIBLE wfx = {};
	wfx.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
	wfx.Format.nChannels = (WORD)channels;
	wfx.Format.nSamplesPerSec = sampleRate;
	wfx.Format.wBitsPerSample = 32;
	wfx.Format.nBlockAlign = (WORD)(channels * sizeof(float));
	wfx.Format.nAvgBytesPerSec = sampleRate * wfx.Format.nBlockAlign;
	wfx.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
	wfx.Samples.wValidBitsPerSample = 32;
	wfx.dwChannelMask = ChannelMaskFor(speakers);
	wfx.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

	/* Shared mode; the Windows audio engine converts rate/channels only if
	 * the device mix format differs from OBS (float32 stays bit-exact). */
	const REFERENCE_TIME period = 100000; /* 10 ms in 100 ns units */
	const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
			    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | AUDCLNT_STREAMFLAGS_NOPERSIST;
	hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, period * 2, 0, (WAVEFORMATEX *)&wfx, nullptr);
	if (FAILED(hr))
		return fail("cannot initialise audio device", hr);

	HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	struct EventCloser {
		HANDLE h;
		~EventCloser() { CloseHandle(h); }
	} evCloser{ev};

	hr = client->SetEventHandle(ev);
	if (FAILED(hr))
		return fail("SetEventHandle failed", hr);

	UINT32 bufferFrames = 0;
	client->GetBufferSize(&bufferFrames);
	REFERENCE_TIME streamLatency = 0;
	client->GetStreamLatency(&streamLatency);

	ComPtr<IAudioRenderClient> render;
	hr = client->GetService(IID_PPV_ARGS(&render));
	if (FAILED(hr))
		return fail("cannot get render client", hr);

	BYTE *out = nullptr;
	if (SUCCEEDED(render->GetBuffer(bufferFrames, &out)))
		render->ReleaseBuffer(bufferFrames, AUDCLNT_BUFFERFLAGS_SILENT);

	hr = client->Start();
	if (FAILED(hr))
		return fail("cannot start audio device", hr);

	{
		std::lock_guard<std::mutex> lk(statsMutex);
		stats.deviceOpen = true;
		stats.error.clear();
	}
	blog(LOG_INFO, LOG_PREFIX "audio device opened (buffer %u frames, latency %.1f ms)", bufferFrames,
	     streamLatency / 10000.0);

	/* start from a clean, freshly filled buffer */
	{
		std::lock_guard<std::mutex> lk(ringMutex);
		RingDrop(ringCount);
	}
	resampler.Init(channels);

	/*
	 * Clock drift between the OBS audio clock and the sound card is absorbed
	 * by a PI controller that keeps the buffer at `target` by nudging the
	 * resampling ratio (a few ppm .. max 0.3 %, inaudible). Only large jumps
	 * (delay changed by the user, OBS stalls) fall back to a hard resync.
	 */
	const double Kp = 0.05;     /* 1/s: a 20 ms error is corrected in ~20 s */
	const double Ki = 0.002;    /* 1/s^2: learns the steady drift */
	const double maxAdj = 0.003;
	const double integLimit = 0.002 / Ki;
	double integ = 0.0;         /* kept across resyncs: drift stays learned */
	double fillEma = 0.0;
	double ratio = 1.0;

	bool primed = false;
	HANDLE waits[2] = {(HANDLE)stopEvent, ev};
	uint64_t underruns = 0, resyncs = 0;

	while (running) {
		DWORD w = WaitForMultipleObjects(2, waits, FALSE, 500);
		if (w == WAIT_OBJECT_0)
			break;

		UINT32 padding = 0;
		hr = client->GetCurrentPadding(&padding);
		if (FAILED(hr)) {
			fail("audio device lost", hr);
			break;
		}
		const UINT32 avail = bufferFrames - padding;
		if (!avail)
			continue;

		hr = render->GetBuffer(avail, &out);
		if (FAILED(hr)) {
			fail("audio device lost", hr);
			break;
		}

		float *dst = reinterpret_cast<float *>(out);
		const double target = (double)(bufferMs.load() + delayMs.load()) * sampleRate / 1000.0;
		/* OBS delivers 1024-frame blocks: anything inside this window is
		 * normal jitter and is handled by the resampler alone */
		const double slack = (double)AUDIO_OUTPUT_FRAMES * 2 + bufferFrames;
		const double dt = (double)avail / sampleRate;
		size_t buffered;
		{
			std::lock_guard<std::mutex> lk(ringMutex);

			if (!primed && (double)ringCount >= target + avail) {
				primed = true;
				resampler.Reset();
				fillEma = (double)ringCount + resampler.Pending();
			}

			if (primed) {
				const double fill = (double)ringCount + resampler.Pending();

				if (fill > target + slack) {
					/* way too much audio (delay shortened): jump */
					RingDrop((size_t)(fill - target));
					fillEma = (double)ringCount + resampler.Pending();
					resyncs++;
				} else if (fill < target - slack) {
					/* way too little (delay lengthened): refill */
					primed = false;
					resyncs++;
				} else {
					/* low-pass the fill level (tau ~2 s) to ignore the
					 * 1024-frame sawtooth of OBS blocks */
					fillEma += (fill - fillEma) * std::min(1.0, dt / 2.0);
				}
			}

			if (primed) {
				const double err = (fillEma - target) / sampleRate; /* seconds */
				integ = std::clamp(integ + err * dt, -integLimit, integLimit);
				ratio = std::clamp(1.0 + Kp * err + Ki * integ, 1.0 - maxAdj, 1.0 + maxAdj);

				const size_t need = resampler.InputNeeded(avail, ratio);
				if (ringCount >= need) {
					if (need)
						RingRead(resampler.AppendInput(need), need);
					resampler.Process(dst, avail, ratio);
				} else {
					/* genuine underrun: OBS stopped delivering */
					memset(dst, 0, (size_t)avail * channels * sizeof(float));
					primed = false;
					underruns++;
				}
			} else {
				memset(dst, 0, (size_t)avail * channels * sizeof(float));
			}
			buffered = ringCount;
		}

		render->ReleaseBuffer(avail, 0);

		std::lock_guard<std::mutex> lk(statsMutex);
		stats.bufferedMs = (buffered + resampler.Pending()) * 1000.0 / sampleRate;
		stats.deviceMs = (double)bufferFrames * 1000.0 / sampleRate + streamLatency / 10000.0;
		stats.ratioPpm = (ratio - 1.0) * 1e6;
		stats.underruns = underruns;
		stats.resyncs = resyncs;
	}

	client->Stop();
	return true;
}
