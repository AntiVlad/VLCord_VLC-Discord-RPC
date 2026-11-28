# VLCord

[![CI](https://github.com/AntiVlad/VLCord_VLC-Discord-RPC/actions/workflows/ci.yml/badge.svg)](https://github.com/AntiVlad/VLCord_VLC-Discord-RPC/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/AntiVlad/VLCord_VLC-Discord-RPC)](https://github.com/AntiVlad/VLCord_VLC-Discord-RPC/releases/latest)
[![License: GPL-2.0-or-later](https://img.shields.io/badge/License-GPL--2.0--or--later-blue.svg)](#license)

A lightweight **VLC Media Player (3.x)** plugin written in C that displays your current playback status and cover art on Discord via Rich Presence.

## Features

- **Dynamic Activity Status**: Automatically detects media type to show **Listening to** (audio/music) or **Watching** (movies, TV shows, and anime).
- **Cover Art Lookup & Caching**: Fetches album art, anime covers, and TV/movie posters with positive and negative response caching to avoid repeated network requests.
- **Synchronized Playback Tracking**: Displays media title, artist/album or show/episode details, pause state, and elapsed/remaining timestamps (including live streams).
- **Interactive Button**: Includes a clickable **Get VLCord** button linking directly to this repository.
- **Native & Lightweight**: Built in C using VLC's plugin API, WinHTTP, and Discord IPC named pipes.
- **Multi-Architecture**: Pre-built binaries for Windows **x64**, **x86**, and **ARM64**.

## Requirements

- **Windows** with **VLC Media Player 3.x** (x64, x86, or ARM64 matching the downloaded plugin binary).
- **Discord desktop client** running locally with Activity Privacy enabled.

## Installation

1. Download the archive matching your VLC architecture (`vlcord-x64.zip`, `vlcord-x86.zip`, or `vlcord-arm64.zip`) from the [Releases](https://github.com/AntiVlad/VLCord_VLC-Discord-RPC/releases) page and extract `libvlcord_plugin.dll`.
2. Copy `libvlcord_plugin.dll` into VLC's `plugins\control\` directory:
   - **64-bit VLC**: `C:\Program Files\VideoLAN\VLC\plugins\control\`
   - **32-bit VLC**: `C:\Program Files (x86)\VideoLAN\VLC\plugins\control\`
   - **Upgrading from v1.1.2 or earlier**: Delete any old `libdiscord_rpc_plugin.dll` from your VLC `plugins\` folders (e.g. `plugins\gui\` or `plugins\control\`) so VLC does not load duplicate modules.
3. Enable the interface module in VLC:
   - Open **Tools → Preferences** (or press `Ctrl+P`).
   - Under **Show settings** (bottom-left), select **All**.
   - Navigate to **Interface → Control interfaces**.
   - Check **Discord Rich Presence Integration with Dynamic Cover Art** (or launch VLC from the command line with `--extraintf=vlcord`).
   - Click **Save** and restart VLC.

## Configuration (Optional Settings)

You can customize these options under **Tools → Preferences → All → Interface → Control interfaces → VLCord** (or pass them on the CLI):

| Option | CLI Flag | Default | Description |
| --- | --- | --- | --- |
| **Discord App ID** | `--discord-rpc-appid` | Built-in VLCord App ID | Override the Discord Application ID from the Discord Developer Portal. |
| **TVDB API Key** | `--discord-rpc-tvdb-key` | *(empty)* | Optional TheTVDB v4 API key for TV show and movie poster lookup. |
| **OMDb API Key** | `--discord-rpc-omdb-key` | *(empty)* | Optional OMDb API key for movie and TV poster lookup. |

## Cover Art & Media Detection

| Media Type | Discord Status | Detection Signals | Artwork Providers |
| --- | --- | --- | --- |
| **Music / Audio** | **Listening to** | Audio extensions (`.mp3`, `.flac`, `.ogg`, `.opus`, `.m4a`, `.wav`, etc.), ID3 artist/album tags, audio-only streams, or radio `NowPlaying` | MusicBrainz + Cover Art Archive (`HEAD`-verified), iTunes |
| **Anime** | **Watching** | Known anime release tags (`[SubsPlease]`, `[Erai-raws]`, etc.) or `Show - 01` episode patterns | AniList, TVmaze, iTunes |
| **TV Shows** | **Watching** | VLC `ShowName`/`Season`/`Episode` metadata or `SxxExx` / `1x02` patterns | OMDb *(if key set)*, TVmaze, TVDB *(if key set)*, iTunes |
| **Movies / Videos** | **Watching** | Video filename/title metadata (stripping quality tags and extracting release year) | OMDb *(if key set)*, TVDB *(if key set)*, iTunes |

## Building from Source

### Prerequisites

- **CMake** 3.16 or higher
- **MinGW-w64 GCC** (for Windows x64/x86) or **llvm-mingw** (for Windows ARM64)

### Windows (MinGW)

```bash
git clone https://github.com/AntiVlad/VLCord_VLC-Discord-RPC.git
cd VLCord_VLC-Discord-RPC
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

This outputs `libvlcord_plugin.dll` and the unit test binary `vlcord_tests.exe` in `build/`.

### Cross-Compiling from Linux

```bash
# Windows x64 plugin
cmake -S . -B build-x64 -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
  -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-x64

# Native Linux unit tests
cmake -S . -B build-test -DBUILD_PLUGIN=OFF -DBUILD_TESTING=ON
cmake --build build-test
ctest --test-dir build-test --output-on-failure
```

## Troubleshooting

- **Plugin does not appear or fails to load**: Verify the DLL architecture (`x64`, `x86`, or `ARM64`) matches your installed VLC architecture (not just your Windows OS architecture), ensure **Discord Rich Presence Integration with Dynamic Cover Art** is checked and saved in Advanced Preferences, and remove any leftover `libdiscord_rpc_plugin.dll`.
- **Presence does not show up in Discord**: Make sure the **Discord desktop app** (not just the web browser) is running on the same user session and **Settings → Activity Privacy → Share your detected activity with others** is enabled.
- **Inspecting logs**: Open **Tools → Messages** (`Ctrl+M`) in VLC and set **Verbosity** to `2` before starting playback.

## License

This project is open source and distributed under the terms of the GNU General Public License v2 (or later) in accordance with VLC plugin licensing.
