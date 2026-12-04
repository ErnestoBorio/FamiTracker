# FamiTracker v0.4.6 — macOS Port

Native macOS (Apple Silicon & Intel) port of **FamiTracker v0.4.6**, running the original C++ NES/Famicom sound emulation engine, module loader, and 6502 NSF/NES compiler with a **native Cocoa / AppKit macOS GUI** and a **CLI player/exporter**.

## Features

- **Full FamiTracker v0.4.6 Sound Engine**:
  - Standard NES **2A03** (Pulse 1/2, Triangle, Noise, DPCM)
  - Expansion chips: **Konami VRC6**, **Konami VRC7**, **Nintendo FDS**, **Nintendo MMC5**, **Namco N163**, **Sunsoft 5B**
  - Authentic `Blip_Buffer` band-limited synthesis, resampler, and mixer filters
  - Real-time macOS audio playback via SDL3 Audio (CoreAudio backend)
- **Native macOS Desktop App (`FamiTracker.app`)**:
  - Native macOS menu bar, unified `NSToolbar` with SF Symbols, `NSOpenPanel` / `NSSavePanel`, drag-and-drop `.ftm` loading, and bundled Demo Songs browser
  - Native 3-pane `NSSplitView`: Frame Order sidebar, CoreGraphics Retina Pattern Viewer with authentic color schemes (`Default`, `Monochrome`, `Renoise`), live channel VU meters, left-click Mute / right-click Solo
  - Transport controls: Play / Stop (`Space`), Play from Start (`Return`), Repeat Pattern (`Shift+Return`), Play from Cursor (double-click row/frame), multi-track selector
  - Tabbed Inspector: Instruments (CoreGraphics sequence & FDS/N163 waveform plots), DPCM Samples (with live preview), and Audio/Info (live filter/volume sliders & song comments)
  - Real-time CoreGraphics Audio Visualizer in the toolbar (click to toggle Oscilloscope / FFT Spectrum)
  - Native Export Sheet (`Cmd+E`) for **WAV** (with live progress bar), **NSF**, **NES**, **PRG**, **BIN + DMC**, **ASM**, and **TXT**
- **Command-Line Tool (`famitracker-cli`)**:
  - Inspect, play, and batch-export `.ftm` modules from the terminal

## Build Requirements

- macOS 12+ with Xcode Command Line Tools (`clang++`)
- CMake 3.20+
- `pkg-config` and `sdl3` (`brew install cmake pkg-config sdl3`)

## Building

```bash
cmake -S . -B build
cmake --build build -j8
```

## Running

### Desktop App

```bash
open build/FamiTracker.app
# or pass an .ftm file directly:
./build/FamiTracker.app/Contents/MacOS/FamiTracker "binary/Demo songs/VRC6_Anon-3DGalax.ftm"
```

### CLI Tool

```bash
# Inspect a module
./build/famitracker-cli info "binary/Demo songs/2A03_Kevvviiinnn-Superfusion.ftm"

# Play live through macOS speakers
./build/famitracker-cli play "binary/Demo songs/2A03_Kevvviiinnn-Superfusion.ftm"

# Export to WAV, NSF, NES, PRG, BIN/DMC, ASM, or TXT
./build/famitracker-cli export "binary/Demo songs/2A03_Kevvviiinnn-Superfusion.ftm" out.wav --loops 1
./build/famitracker-cli export "binary/Demo songs/2A03_Kevvviiinnn-Superfusion.ftm" out.nsf
./build/famitracker-cli export "binary/Demo songs/2A03_Kevvviiinnn-Superfusion.ftm" out.nes
./build/famitracker-cli export "binary/Demo songs/2A03_Kevvviiinnn-Superfusion.ftm" out.txt
```

## Architecture

- `Source/` — Upstream FamiTracker v0.4.6 C++ engine with minimal `#ifndef _WIN32` guards and C++17 / 64-bit LP64 portability fixes.
- `platform/macos/` — Lightweight MFC/Win32 core compatibility shim (`mfc_compat.*`), POSIX `CWaveFile`, SDL3 Audio `CDSound`/`CDSoundChannel`, and `FamiTrackerHost` engine controller.
- `app/` — `macos_app.mm` (native Cocoa / AppKit + CoreGraphics macOS app) and `cli_main.cpp` (CLI player & exporter).
