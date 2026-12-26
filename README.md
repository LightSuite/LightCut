<p align="center">
  <img src="docs/screenshots/icon.png" width="96" height="96" alt="LightCut icon">
</p>
<h1 align="center">LightCut</h1>
<p align="center">
  <strong>Cut and join MP4, MOV and M4V videos without re-encoding, including fragmented MP4 such as OBS recordings.</strong><br>
  The quality stays untouched and it takes as long as copying the file. One portable 300 KB exe.
</p>
<p align="center">
  <a href="https://github.com/LightSuite/LightCut/releases/latest"><img src="https://img.shields.io/github/v/release/LightSuite/LightCut?style=for-the-badge&logo=github&label=release&color=2ea44f" alt="Latest release"></a>
  <a href="https://github.com/LightSuite/LightCut/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/LightSuite/LightCut/ci.yml?branch=main&style=for-the-badge&label=tests" alt="Test status"></a>
  <a href="#compatibility"><img src="https://img.shields.io/badge/Windows-10%2022H2%20%7C%2011%20x64-0078D4?style=for-the-badge&logo=windows&logoColor=white" alt="Windows 10 22H2 and Windows 11 x64"></a>
  <a href="#building"><img src="https://img.shields.io/badge/C%2B%2B-17-00599C?style=for-the-badge&logo=c%2B%2B&logoColor=white" alt="C++17"></a>
  <a href="#features"><img src="https://img.shields.io/badge/Framework-Win32-24292F?style=for-the-badge&logo=windows&logoColor=white" alt="Win32"></a>
  <a href="#features"><img src="https://img.shields.io/badge/Dependencies-none-EA580C?style=for-the-badge" alt="No third-party dependencies"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/LightSuite/LightCut?style=for-the-badge&color=blue" alt="MIT License"></a>
</p>
<p align="center">
  <a href="#demo">Demo</a> ·
  <a href="#download">Download</a> ·
  <a href="#features">Features</a> ·
  <a href="#usage">Usage</a> ·
  <a href="#performance">Performance</a> ·
  <a href="#compatibility">Compatibility</a> ·
  <a href="#screenshots">Screenshots</a> ·
  <a href="#building">Building</a> ·
  <a href="README.es.md">Español</a>
</p>

Native C++17 / Win32 app with its own MP4 engine. No FFmpeg, no installer, no admin rights, no network access and no telemetry.

## Demo

<p align="center">
  <img src="docs/screenshots/demo.gif" alt="Marking a part of a video in LightCut and cutting it" width="800">
</p>

## Download

- [**LightCut.exe**](https://github.com/LightSuite/LightCut/releases/latest/download/LightCut.exe): a single file. Download it and open it.
- The ZIP and the SHA-256 checksums are in [Releases](https://github.com/LightSuite/LightCut/releases/latest).

The exe is not code-signed, so Windows SmartScreen may show a warning the first time. Every release is built by GitHub from this repository, and you can check it:

```powershell
gh attestation verify LightCut.exe --repo LightSuite/LightCut
```

## Features

- **Lossless:** the original frames and sound are copied, never compressed again.
- **Keep or remove:** keep the marked part, or remove it and join what is left.
- **Join videos:** drop several files recorded with the same settings. If they do not match, LightCut tells you what differs instead of re-encoding.
- **Your original is safe:** it is never modified or replaced. The result is written to a temporary file, read back, checked and only then given its final name.
- **No surprises:** you see where the cut will really start, and anything that cannot be kept, before exporting.
- **Keeps what matters:** rotation, color, HDR, date, location, several audio tracks, subtitles and camera data such as GoPro telemetry.
- **Privacy option:** remove location, dates, device details and other personal data from the copy.
- **Friendly to use:** light and dark themes, high contrast, screen readers, full keyboard control, per-monitor DPI, English and Spanish.
- **Scriptable:** the same engine from the command line, with JSON reports.

## Usage

1. Drop a video on the window.
2. Go to where it should start and press **Start here**, then to where it should end and press **End here**. You can also drag the handles, or drag the bar between them to move the marked part without changing its length. With **Loop** enabled, playback repeats only the marked part. **Input** raises or lowers the sound of the video, with a limiter that keeps it from clipping, and **Output** is your listening volume. Neither changes the file unless you check **Apply Input when saving**: then the cut is saved at that volume. Only the sound is re-encoded (AAC); the video is copied untouched.
3. Press **Cut**. The result is saved next to the original.

### Why a cut can start a little earlier

Without re-encoding, a video can only start at a *keyframe* (the low ticks on the timeline). LightCut uses the previous one and shows the difference as a striped area before you cut.

**Exact start** hides that extra part, with two limits: some players ignore it and show it anyway (VLC and the Windows media engine do), and the hidden part **is still inside the file**, so do not use it to delete something private.

### Shortcuts

| Key | Action |
|---|---|
| Space | Play or pause |
| I, O | Start or end at the frame you see |
| ← → | One frame (with Shift, one keyframe) |
| ↑ ↓ | Volume |
| M | Mute |
| Tab | Move between controls; the arrows move the focused control |
| Ctrl + L | Loop the marked part |
| Ctrl + A | Mark the whole video |
| Z, X | Zoom to the marked part, show everything |
| + −, Ctrl + wheel | Zoom the timeline in or out |
| Ctrl + Z, Ctrl + O | Undo, open |
| F1 | Show the shortcuts in the app (or the **Shortcuts** button) |
| Ctrl + Shift + R, Ctrl + S | Cut, cut and save as |

### Command line

```powershell
LightCut.exe video.mp4 --in 17.3 --out 41.7 --o result.mp4
```

| Option | Effect |
|---|---|
| `--in`, `--out` | Start and end in seconds. Repeat them to keep several parts |
| `--o` | Output file. An existing file is never replaced |
| `--exact` | Exact start |
| `--gain 6` | Save the sound at another volume, from -30 to 30 dB. Re-encodes only the sound |
| `--strip-metadata` | Remove location and personal data |
| `--json info.json` | Write a report |
| `--dry-run` | Only report what would happen |

Pass several files to join them. Exit codes: `0` success, `1` success with warnings, `2` error.

## Performance

Median of 7 runs on a Ryzen 9 9900X with an NVMe SSD. Method and full results in [SPEC.md](SPEC.md) (Spanish).

| What | Result |
|---|---|
| Empty window ready | 58 ms, 5.6 MB of private memory |
| Open a 2-hour video and show its timeline | 123 ms |
| Export 5.2 GB | 1.5 to 2.7 GB/s, as fast as Windows copies the file |
| Memory while exporting | 18 MB, whatever the size of the video |
| Save with another volume | About 70 times faster than real time, under 50 MB of memory |

The preview uses the video decoder built into Windows, which needs about 100 to 270 MB depending on the video.

Every change is checked by comparing each output frame with the original, measuring audio sync (under 1 ms) and feeding the engine damaged files; one million of them ran without a crash.

## Compatibility

| | |
|---|---|
| Windows | 10 22H2 and 11, 64-bit |
| Containers | MP4, MOV and M4V, including fragmented MP4 (such as OBS recordings) |
| Video and audio | Any codec can be cut. The preview needs a codec that Windows can play |
| HEVC | Cuts without extra software. To see the preview, Windows needs its HEVC extension from the Microsoft Store |
| Not supported | MKV, AVI, protected (DRM) MP4, effects and re-encoding the video |
| Saving with another volume | Mono, stereo or 5.1 sound that Windows can decode |

Tested with real GoPro recordings (HERO5 to HERO8 and MAX, H.264) and with generated files that imitate iPhone, Android and GoPro HEVC. Real iPhone and Android recordings have not been tested yet: if one fails, please [open an issue](https://github.com/LightSuite/LightCut/issues/new/choose).

## Screenshots

<p align="center">
  <img src="docs/screenshots/main-window.png" alt="LightCut with a marked part, dark theme" width="820">
</p>
<p align="center">
  <img src="docs/screenshots/light-theme.png" alt="Light theme. The striped area shows what is added before the chosen start" width="820">
</p>
<p align="center">
  <img src="docs/screenshots/join.png" alt="Joining two videos" width="820">
</p>
<p align="center">
  <img src="docs/screenshots/shortcuts.png" alt="The page with all the keyboard shortcuts" width="820">
</p>

## Building

With [MSYS2](https://www.msys2.org) and the `mingw-w64-ucrt-x86_64-gcc` package:

```powershell
.\scripts\build.bat
.\scripts\package.ps1
```

`build.bat` builds `build\LightCut.exe`, runs the tests (`TEST_OK`, `BUILD_OK`) and fails if the exe goes over 500 KB or imports a DLL that is not part of Windows. `package.ps1` creates the ZIP and the checksums. CI repeats this on every push, together with the frame-by-frame cut checks and the fuzzing; a `v*` tag publishes a release.

Design and decisions: [SPEC.md](SPEC.md) (Spanish). Security: [SECURITY.md](SECURITY.md).

## License

MIT. See [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).

## Author

[j0KZ](https://github.com/j0KZ)
