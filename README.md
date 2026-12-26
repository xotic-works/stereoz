<div align="center">

<!-- Replace the path below if your icon lives elsewhere -->
<img src="stereoz.svg" alt="X.Otic : StereOZ Logo" width="128" height="128">

# X.Otic : StereOZ

**A lightweight, native C++20 & Qt6 local music player built for KDE Plasma — minimal footprint, full-featured suite.**

![Version](https://img.shields.io/badge/Version-1.0.0-935cd8)
![C++](https://img.shields.io/badge/C%2B%2B-20-blue)
![Qt](https://img.shields.io/badge/Qt-6-41CD52)
![License](https://img.shields.io/badge/license-GPL--3.0-purple)

</div>

---

## Overview

**X.Otic : StereOZ** is a fast, native desktop audio player written in C++20 and Qt6. It is designed to stay light on system resources while still packing everyday power-user tools — from gapless dual-deck playback and fullscreen synced lyrics to built-in tag editing, audio cutting, and an optional `yt-dlp` music downloader.

### Main Window

<!-- Add your main window screenshot here -->
![Main Window Screenshot](docs/screenshots/main-window.png)

---

## Features

### Core Playback & Library
- **Fast Recursive Library Scanner** — Asynchronous scanning with persistent caching (`~/.cache/xotic-stereoz`) and automatic unreadable-track error logging (`error_tracks.log`).
- **Dual-Deck Gapless Playback** — Preloads the next track on a standby `QMediaPlayer` deck for seamless transitions between tracks.
- **Queue & Playlist Management** — Reorderable live queue, **Play Next in Current Queue** context menu action, multi-playlist storage, and **M3U/M3U8** import/export.
- **Smart Playlists & Auto-Mix** — Dynamically build queues based on your library and listening statistics.
- **Session Restore** — Remembers your active track, playback position, queue, and selected tab across restarts.
- **Desktop Integration** — Native **MPRIS** media controls, optional system tray icon, keyboard shortcuts, and an always-on-top **Mini Mode** (`Ctrl+M`).

### Lyrics & Visuals
- **Lyricist Mode** (`F11` / `L`) — Fullscreen synced (`.lrc`) and static (`.txt`) lyrics display with customizable background (follow album art, custom color, or custom image) and dimming control.
- **Lyrics Editor** — Edit, sync, and embed lyrics directly into your audio files or save sidecar files.
- **Online Lyrics Fetcher** — Fetch synced or plain lyrics from **LRCLIB** with one click.
- **Lyric Card Studio** — Export shareable styled lyric cards from the currently playing track.
- **Visualizer & 10-Band EQ** — Integrated visualizer and equalizer presets stored in your config.
- **StereOZ Recap** — Monthly listening stats and summary view.

### Built-In Tools (v3.0.0-beta)
- **Audio Effects (Real-Time DSP)** — Open from `Menu → Audio Effects...` or the **Effects** status pill in the main header banner:
  - **Nightcore Mode** — Adjustable speed multiplier (`1.05×` – `1.60×`, default `1.25×`) with crisp 4-point cubic Hermite pitch-coupled varispeed resampling and live semitone readout.
  - **Daycore Mode** — Adjustable speed multiplier (`0.55×` – `0.95×`, default `0.80×`) with pitch-coupled slowing. Nightcore and Daycore are mutually exclusive.
  - **Stereo Reverb** — Real-time Freeverb-style Schroeder–Moorer algorithmic reverb (8 damped parallel combs + 4 series allpass diffusers per channel, stereo spread, DC blocker, soft limiter) with controls for **Enable/Disable**, **Room Size**, **Damping**, **Wet Level**, **Dry Level**, **Decay**, and built-in presets (*Default*, *Subtle Room*, *Concert Hall*, *Dreamy / Slowed+Reverb*, *Cathedral*).
  - **Hybrid Bypass Architecture** — When all effects are disabled, StereOZ uses its original dual-deck gapless `QMediaPlayer` engine unchanged. Enabling any effect seamlessly hands off the current track and position to the dedicated FFmpeg + custom C++ DSP + `QAudioSink` pipeline with lock-free atomic parameter updates.
  - Settings persist in `StereOZ.conf` (defaulting to bypassed).
- **Mashup Songs** — Open from `Menu → Mashup Songs...` or right-click any library track to choose **Send to Mashup Track A** / **Send to Mashup Track B**:
  - Supports **up to 2 simultaneous tracks** (**Track A** in purple, **Track B** in blue-teal), selectable from your local library (searchable picker) or via file browser. Original source files are never modified.
  - Independent per-track controls: **Start/End trim** (interactive FFmpeg waveform trimmer with draggable handles), **Volume** (`0–150%`), **Mute**, **Playback Speed** (`0.50×–2.00×`), **Pitch** (`-12 to +12 st`), **Fade In** (`0–30 s`), and **Fade Out** (`0–30 s`) with visual ramp overlays.
  - **Synchronized Dual-Track PCM Mixer** — Decodes and mixes Track A + Track B into a single `QAudioSink` output stream with soft-knee master limiting, micro-fade anti-click boundaries, unified timeline seeking, **Preview A / Preview B / Preview Both**, and **Master Volume** (`0–150%`).
  - **Lossless WAV Export** — Export the mixed mashup asynchronously to **16-bit PCM**, **24-bit PCM**, or **32-bit IEEE Float** stereo WAV (`48 kHz`), with progress bar, cancellation, and strict overwrite protection against Track A/B source files.
  - *Independent time-stretching and pitch-shifting is enabled automatically when `librubberband` is installed; otherwise Mashup falls back cleanly to coupled varispeed resampling.*
- **Music Downloader** *(optional backend)* — Built-in GUI frontend for `yt-dlp` and `ffmpeg`:
  - URL verification via **Check Music** before downloading.
  - Toggleable **Fetch Thumbnail (Embed Cover)** and **Fetch Metadata** options.
  - Export to `mp3`, `flac`, `ogg`, `opus`, `m4a`, or `wav`.
  - Live console log output and one-click backend readiness checker.
- **Music Cutter** *(optional backend)* — Full-song waveform visualizer with draggable left/right crop bars, live playhead, transport controls (`-5s`, Play/Pause, Stop, `+5s`), **Save as Copy**, and **Overwrite Original** (with confirmation warning).
- **Music Tags Editor** — Edit Title, Artist, Album, Genre, Track #, Year, Comment, embed/export/remove cover art, and **Rename File on Disk** safely (with extension preservation and collision checks).
- **StereOZ Sync** — Lightweight local HTTP web remote (default port `8765`) to control playback from a phone on the same Wi-Fi network.
- **Independent Tool Windows** — Secondary dialogs and tools open as standalone windows so minimizing one does not minimize the main player.
- **Auto-Expanding About Dialog** — Scrollable and dynamically sized to prevent long text from being clipped.

---

## Screenshots

| Lyricist Mode | Music Downloader |
| :---: | :---: |
| ![Lyricist Mode](docs/screenshots/lyricist-mode.png) | ![Music Downloader](docs/screenshots/music-downloader.png) |

| Music Cutter | Music Tags Editor |
| :---: | :---: |
| ![Music Cutter](docs/screenshots/music-cutter.png) | ![Music Tags Editor](docs/screenshots/music-tags-editor.png) |

| Mini Mode | StereOZ Recap |
| :---: | :---: |
| ![Mini Mode](docs/screenshots/mini-mode.png) | ![StereOZ Recap](docs/screenshots/stereoz-recap.png) |

| Lyrics Card Studio |
| :---: |
| ![Lyrics Card Studio](docs/screenshots/card-studio.png) |

*Audio Effects & Mashup Songs screenshots: placeholder (capture from a live desktop session).*

---

## Dependencies

### Required (Build & Runtime)
| Component | Debian / Ubuntu Package | Arch Linux Package |
| :--- | :--- | :--- |
| C++20 compiler (`g++` or `clang++`) | `build-essential` | `base-devel` |
| CMake | `cmake` | `cmake` |
| Build tool (`ninja` or `make`) | `ninja-build` | `ninja` |
| pkg-config | `pkg-config` | `pkgconf` |
| Qt6 Base (Core, Gui, Widgets, Network, DBus, Concurrent) | `qt6-base-dev` | `qt6-base` |
| Qt6 Multimedia | `qt6-multimedia-dev` | `qt6-multimedia` |
| TagLib | `libtag1-dev` | `taglib` |
| FFmpeg Libraries (`libavformat`, `libavcodec`, `libavutil`, `libswresample`) | `libavformat-dev libavcodec-dev libavutil-dev libswresample-dev` | `ffmpeg` |

### Optional (Feature Backends)
You do **not** need these packages if you only want core local playback and real-time Audio Effects.

| Tool / Library | Required For | Debian / Ubuntu | Arch Linux |
| :--- | :--- | :--- | :--- |
| `librubberband` | Independent time-stretching & pitch-shifting in **Mashup Songs** (falls back to varispeed if absent) | `sudo apt install librubberband-dev` | `sudo pacman -S rubberband` |
| `yt-dlp` | **Music Downloader** | `sudo apt install yt-dlp` | `sudo pacman -S yt-dlp` |
| `ffmpeg` (CLI binary) | **Music Downloader** & **Music Cutter** | `sudo apt install ffmpeg` | `sudo pacman -S ffmpeg` |

You can verify all required and optional dependencies at any time using the bundled checker script:

```bash
chmod +x stereoz-checker.sh
./stereoz-checker.sh
```

---

## Building & Testing

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

To explicitly disable Rubber Band (build with varispeed fallback):

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSTEREOZ_ENABLE_RUBBERBAND=OFF
```

---

## Known Limitations

- **Mashup Export Format** — Initial export supports lossless stereo **WAV** (`16-bit PCM`, `24-bit PCM`, `32-bit Float`) at `48 kHz`. Compressed format exports (MP3/FLAC/OGG) are not yet included.
- **Pitch Shifting Without Rubber Band** — If `librubberband` is not present at build time, Mashup pitch adjustment falls back to coupled varispeed resampling (changing pitch also changes speed).
- **Gapless Playback with Active Effects** — Dual-deck gapless preloading is only active in bypass mode (`QMediaPlayer`). When Nightcore, Daycore, or Reverb is enabled, track transitions run cleanly through the FFmpeg DSP engine without standby preloading.
- **Audio Visualizer** — The existing spectrum visualizer remains a lightweight playback-state visualizer and is not yet driven by live FFT analysis of the DSP output.

