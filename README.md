# Program Output (OBS Studio plugin, Windows)

Sends the OBS **Program** (never the studio-mode preview) to a monitor / HDMI
output at full quality, and sends the **program audio mix** of a chosen track
to any Windows sound device (e.g. the HDMI audio of the same display).

Unlike audio monitoring, the audio here is taken from the mixer track itself,
so it includes everything a recording on that track gets: source volume,
filters, mute, **transition audio fades**, fade-to-black, etc.

## Install

Requirements:
- Windows 10 or 11, 64-bit.
- **OBS Studio 33.1 or newer** (older versions refuse to load the plugin).
- [Microsoft Visual C++ Redistributable (x64)](https://aka.ms/vs/17/release/vc_redist.x64.exe),
  usually already present: OBS needs it too.

Close OBS, run `program-output-<version>-windows-x64-installer.exe` from the
Releases page, then start OBS. The installer is not signed: if SmartScreen
stops it, choose *More info > Run anyway*. To uninstall, use the Windows
*Installed apps* page.

Or by hand, with the zip:

1. Close OBS.
2. Get `program-output-<version>-windows-x64.zip` from the Releases page.
3. Extract it into `%ProgramData%\obs-studio\plugins` (paste the path in the
   Explorer address bar; create the `plugins` folder if it is missing). You
   should end up with
   `%ProgramData%\obs-studio\plugins\program-output\bin\64bit\program-output.dll`.
4. Start OBS and open `Tools > Program Output (Video + Audio)`.

To uninstall a zip install, close OBS and delete the `program-output` folder.

## Usage

`Tools > Program Output (Video + Audio)`

Video
- **Monitor**: target display (borderless fullscreen, or *Windowed*).
- If the display runs at the canvas resolution the frame is drawn 1:1 with no
  resampling. Otherwise it is scaled with Lanczos / Bicubic / Area / Bilinear.
- **Video delay** (frames): delays the picture to line it up with the audio.

Audio
- **Output device**: any WASAPI render device (list is the same as OBS monitoring).
- **Source**: OBS track 1–6. Choose which sources feed the track in
  *Edit > Advanced Audio Properties > Tracks*. Tip: use a dedicated track
  (e.g. track 6) if you want a different mix than the stream.
- **Buffer**: jitter buffer in front of the device (default 40 ms).
- **Extra audio delay**: if the audio is early compared to the picture.
- **A/V alignment**: the dialog measures both paths from the same origin
  (the OBS timestamp): audio = OBS buffering + jitter buffer + device, video =
  presenter, frame timestamp to the vblank it is scanned out on. It then
  suggests "delay video by N frames and audio by M ms": the video is delayed
  by whole frames (rounded up) and the remainder (< 1 frame) goes to the audio,
  so they match to the millisecond and the sound is never early. Applying it
  is stable (the suggestion disappears). The TV/monitor's own processing delay
  cannot be measured: fine-tune it with the extra audio delay if needed.

Hotkeys (Settings > Hotkeys): toggle video, toggle audio, toggle both.
With *Restore active outputs when OBS starts* the outputs come back on startup.
If an HDMI device is unplugged, audio retries every second; monitor
hot-plug re-places the video window automatically.

## Build

Requirements:

- Visual Studio 2026 (v18) with the C++ desktop workload, and CMake 4.2 or
  newer (the first one that supports it).
- OBS Studio 33.1.0 installed in `C:\Program Files\obs-studio`: the import
  libraries are generated from its DLLs.
- The [OBS Studio 33.1.0 source code](https://github.com/obsproject/obs-studio/archive/refs/tags/33.1.0.zip)
  (only the headers are used).
- Qt 6 from obs-deps:
  [windows-deps-qt6-2025-07-11-x64.zip](https://github.com/obsproject/obs-deps/releases/download/2025-07-11/windows-deps-qt6-2025-07-11-x64.zip).

Extract the two archives next to this repository, with these folder names:

```
<parent folder>
|-- program-output          this repository (any name)
|-- obs-src
|   `-- obs-studio-33.1.0   contains libobs, frontend, ...
`-- obs-deps-qt6            contains bin, include, lib, ...
```

To use other locations, pass `-DOBS_BIN_DIR=...`, `-DOBS_SRC_DIR=...` and
`-DQT_DEPS_DIR=...` to the first command.

```
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config RelWithDebInfo
cmake --build build --config RelWithDebInfo --target deploy
```

`deploy` copies the plugin to `%ProgramData%\obs-studio\plugins\program-output`
(no admin needed). Restart OBS after deploying.

```
ctest -C RelWithDebInfo --test-dir build
cmake --build build --config RelWithDebInfo --target package_zip
cmake --build build --config RelWithDebInfo --target package_installer
```

`package_installer` also builds the zip, and needs
[Inno Setup 6](https://jrsoftware.org/isinfo.php).

The unit tests (no OBS needed) cover the resampler accuracy, the frame pacing
(simulated OBS / display clocks: judder, drops, latency) and the A/V
alignment. `package_zip` builds `build/program-output-<version>-windows-x64.zip`,
the file to install.

GitHub Actions runs the same build and tests on every push. Pushing a tag
`v<version>` (matching the version in `CMakeLists.txt`) also creates a draft
release with the zip.

## Colour: HDR / 10-bit

The output's swap chain is picked for the target display, and re-checked
every second (so switching Windows HDR on or off while running works):

| Display                         | Swap chain          | Notes |
|---------------------------------|---------------------|-------|
| Windows HDR on                  | scRGB, FP16         | HDR canvas (PQ/HLG) is shown at absolute nits; SDR canvas at the *SDR white* level |
| SDR, reports > 8 bpc            | FP16                | DWM / driver quantises |
| SDR, 8 bpc                      | **10-bit** or 8-bit | sRGB encoding + TPDF dithering in our shader (`data/effects/output.effect`) |

- **SDR bit depth**: 10-bit (default) also helps on 8-bit links: the GPU
  dithers the 10-bit signal down. Changing it restarts the video output.
- **Dithering**: removes banding when a 10-bit or HDR canvas is shown on an
  8/10-bit SDR output. It changes every frame, so it is not visible as a pattern.
- **SDR white on HDR displays**: brightness of SDR white when the canvas is
  SDR and the display is in HDR mode (default: OBS *Settings > Advanced > SDR
  white level*). HDR canvases always keep their absolute brightness.
- A 10-bit Rec.709 canvas (P010/I010) is treated as SDR, not tone-mapped.
- The dialog shows the active mode, e.g. "HDR (scRGB, 16-bit float)" or
  "SDR 10-bit + dithering".

## Timing: vsync presenter and frame pacing

The built-in projector (and OBS displays in general) are drawn by the OBS
graphics thread at the canvas rate and skipped whenever the swap chain is not
ready, so when the render time gets close to a vblank frames are repeated or
dropped irregularly (judder), even at 60 fps on a 60 Hz display.

With *Present in sync with the display refresh* (default) the plugin:

- renders the final picture (scaled, colour converted, dithered) in OBS into
  a ring of shared GPU textures, one per frame, stamped with the frame's ideal
  time;
- presents from its own thread, with its own D3D11 device and flip-model swap
  chain, exactly once per refresh (`Present(1)`, independent flip when
  fullscreen);
- reads the vblank times from DXGI frame statistics and, for each refresh,
  shows the newest frame whose timestamp is at least one refresh + one frame
  old. Both timelines are regular, so the choice never flips back and forth.

*Smooth frame pacing* costs latency: one refresh + a margin + half a frame
on average, from the frame timestamp to scan-out. The margin adapts to the
measured render/hand-over time of the scene (raised at once when a frame is
late or the GPU is not done, lowered after 10 s with headroom): measured on
an RTX 4080 at 60/60, a light scene settles at a 7 ms margin (~32 ms latency),
a heavy one at a full frame (~44 ms), with no skipped frames in either case; turn it off to show the newest frame instead (lower
latency, judder like the projector, but still vsync'd).

Measured (simulation, 2 min, render time 1–12 ms, 50 ppm clock drift):

| canvas → display | newest frame (projector-like) | smooth pacing |
|------------------|-------------------------------|---------------|
| 60 → 60 Hz       | 1576 irregular frames         | 0             |
| 59.94 → 59.94 Hz | 1574                          | 0             |
| 30 → 60 Hz       | 1603                          | 1             |
| 25 → 50 Hz       | 1347                          | 1             |
| 60 → 120 Hz      | 3250                          | 2             |

On a real GPU (RTX 4080, 60 Hz, 12 s, jittered render times) the presenter
showed 0 irregular and 0 dropped frames.

**What cannot be removed**: OBS and the display run on independent clocks.
When they differ by e.g. 50 ppm, one frame every ~5.5 minutes (at 60 fps) has
to be repeated or skipped; only genlock would avoid it. With a refresh rate
that is not a multiple of the FPS (50 fps on 60 Hz) motion can never be even:
enable **Switch the display to a refresh rate that is a multiple of the OBS
FPS** (and optionally **... to the canvas resolution** for 1:1 output). The
mode is changed temporarily (CDS_FULLSCREEN): Windows reverts it when the
output stops, OBS exits or crashes. If the FPS or canvas size is changed in
OBS while the output runs, the display mode follows within 2 seconds.

**Hybrid GPUs (laptops)**: if the display is connected to a different GPU
than the one OBS renders on, Windows copies every frame between them (more
latency, less precise pacing). The plugin detects it, logs it and shows a
warning in the dialog with the GPU names. NTSC rates are handled (59.94 fps →
59.94/119.88 Hz).

The dialog shows refresh rate, FPS, refreshes per frame, irregular and
skipped frames. If the presenter cannot start (non-D3D11 renderer) the output
falls back to an OBS display.

## Clock drift (adaptive resampling)

The OBS audio clock and the sound card clock never run at exactly the same
speed (typically 10–300 ppm apart). A PI controller keeps the jitter buffer at
its target by continuously adjusting a band-limited resampler (64-tap Kaiser
windowed sinc, flat to ~20 kHz, error below -87 dB) by at most ±0.3 %, so
no samples are ever dropped or inserted in normal operation. The dialog shows
the current correction in ppm. A hard *resync* only happens when the buffer
jumps by more than ~60 ms (e.g. the delay is changed by hand).

## Known limitations (v0.1)

- The HDR / SDR choice follows the Windows "Use HDR" switch of the target
  display; an SDR picture cannot be forced on a display that has HDR on.
- HDR to SDR tone mapping is the OBS one (same as the built-in projector).
- Windows only (WASAPI).

## License

Copyright (c) 2026 Gabriele C.

The source code is released under the [MIT License](LICENSE).

The plugin links against libobs and obs-frontend-api, which are licensed under
the GNU General Public License, version 2 or later. The MIT License is
compatible with it, but the **compiled plugin** (the DLL and the zip package)
is a combined work and is distributed under the terms of the GPL: see
[COPYING.GPL-2.0](COPYING.GPL-2.0). If you redistribute the binary, you must
also make the corresponding source code available.

The dithering noise in `data/effects/output.effect` uses the
"Hash without Sine" function by David Hoskins (MIT License).
