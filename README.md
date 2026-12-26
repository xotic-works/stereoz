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

### Optional (Feature Backends)
You do **not** need these packages if you only want to play local music.

| Tool | Required For | Debian / Ubuntu | Arch Linux |
| :--- | :--- | :--- | :--- |
| `yt-dlp` | **Music Downloader** | `sudo apt install yt-dlp` | `sudo pacman -S yt-dlp` |
| `ffmpeg` | **Music Downloader** & **Music Cutter** | `sudo apt install ffmpeg` | `sudo pacman -S ffmpeg` |

You can verify all required and optional dependencies at any time using the bundled checker script:

```bash
chmod +x stereoz-checker.sh
./stereoz-checker.sh
