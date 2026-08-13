# VLCord

A lightweight VLC Media Player plugin written in C that displays your current playback status on Discord via Rich Presence.

## Features

- **Dynamic Activity Status**: Automatically detects media type to show **Listening to** (audio) or **Watching** (video).
- **Playback Tracking**: Displays media title, artist/stream details, and synchronized elapsed/remaining time.
- **Interactive Button**: Includes a clickable button linking directly to the project repository.
- **Native & Lightweight**: Built directly in C using VLC's plugin API and Discord IPC named pipes with minimal overhead.
- **Multi-Architecture**: Pre-built binaries for Windows x64, x86, and ARM64.

## Installation

1. Download the latest `libvlcord_plugin.dll` matching your VLC architecture from the [Releases](https://github.com/AntiVlad/VLCord_VLC-Discord-RPC/releases) section.
2. Place the `.dll` file into your VLC plugins folder:
   - Typically: `C:\Program Files\VideoLAN\VLC\plugins\gui\` (or `vlc/plugins/` relative to your installation).
3. Restart VLC Media Player.
4. Ensure Discord desktop is running and Discord Activity Status is enabled in Discord settings.

## Building from Source

### Prerequisites

- CMake (version 3.16 or higher)
- MinGW-w64 GCC or compatible C cross-compiler

### Build Instructions

```bash
git clone https://github.com/AntiVlad/VLCord_VLC-Discord-RPC.git
cd VLCord_VLC-Discord-RPC
mkdir build && cd build
cmake ..
cmake --build . --config Release
```

The compiled plugin `libvlcord_plugin.dll` will be generated in the build directory.

## License

This project is open source and distributed under the terms of the GNU General Public License v2 (or later) in accordance with VLC plugin licensing.
