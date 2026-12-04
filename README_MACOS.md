# FamiTracker v0.4.6 — macOS Port

Native macOS (Apple Silicon & Intel) port of **FamiTracker v0.4.6**, running the original C++ NES/Famicom sound emulation engine, module loader, and 6502 NSF/NES compiler on macOS with an **SDL3 + Dear ImGui** desktop app and a **CLI player/exporter**.

## Features

- **Full FamiTracker v0.4.6 Sound Engine**:
  - Standard NES **2A03** (Pulse 1/2, Triangle, Noise, DPCM)
  - Expansion chips: **Konami VRC6**, **Konami VRC7**, **Nintendo FDS**, **Nintendo MMC5**, **Namco N163**, **Sunsoft 5B**
  - Authentic `Blip_Buffer` band-limited synthesis, resampler, and mixer filters
  - Real-time macOS audio playback via SDL3 Audio (CoreAudio backend)
- **Desktop App (`FamiTracker.app`)**:
  - Open `.ftm` modules via native macOS file picker (`Cmd+O`), drag-and-drop, or the bundled Demo Songs browser
  - Transport controls: Play / Stop (`Space`), Play from Start (`Return`), Repeat Pattern (`Shift+Return`), Play from Cursor (double-click row/frame), multi-track selector
  - Live synced Pattern Viewer with authentic color schemes (`Default`, `Monochrome`, `Renoise`), row highlights, per-channel live VU meters, and one-click Mute (left-click) / Solo (right-click)
  - Frame Order list, Instrument inspector (sequences, FDS/N163 waveforms, VRC7 patches), and DPCM Sample preview
  - Real-time Audio Visualizer (click to toggle Oscilloscope / FFT Spectrum)
  - Live audio filter & volume controls (Bass HP, Treble LP, Treble damping, Mix volume)
  - Export modal (`Cmd+E`) for **WAV**, **NSF**, **NES**, **PRG**, **BIN + DMC**, **ASM**, and **TXT**
- **Command-Line Tool (`famitracker-cli`)**:
  - Inspect, play, and batch-export `.ftm` modules from the terminal

## Build Requirements

- macOS with Xcode Command Line Tools (`clang++`)
- CMake 3.20+
- `pkg-config` and `sdl3` (e.g. `brew install cmake pkg-config sdl3`)
- Dear ImGui (`v1.92.9b`) is fetched automatically by CMake `FetchContent`.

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
- `app/` — `gui_main.cpp` (SDL3 + Dear ImGui desktop app) and `cli_main.cpp` (CLI player & exporter).
