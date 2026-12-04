#include "stdafx.h"
#include "FamiTrackerDoc.h"
#include "SoundGen.h"
#include "Compiler.h"
#include "PlatformHost.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <chrono>

static_assert(sizeof(stNSFHeader) == 128, "NSF header must be exactly 128 bytes");

namespace {

volatile std::sig_atomic_t g_stopSignal = 0;

void SignalHandler(int) {
    g_stopSignal = 1;
}

std::string ChipName(unsigned char chip) {
    switch (chip) {
        case SNDCHIP_NONE: return "2A03 (Standard NES)";
        case SNDCHIP_VRC6: return "Konami VRC6";
        case SNDCHIP_VRC7: return "Konami VRC7";
        case SNDCHIP_FDS:  return "Nintendo FDS";
        case SNDCHIP_MMC5: return "Nintendo MMC5";
        case SNDCHIP_N163: return "Namco N163";
        case SNDCHIP_S5B:  return "Sunsoft 5B";
        default:           return "Expansion";
    }
}

void PrintUsage(const char *prog) {
    std::printf(
        "FamiTracker v0.4.6 (macOS Port) CLI\n"
        "Usage:\n"
        "  %s info   <file.ftm>\n"
        "  %s play   <file.ftm> [--track N] [--seconds S]\n"
        "  %s export <file.ftm> <out.wav|nsf|nes|bin|prg|asm|txt> [--track N] [--loops L] [--seconds S] [--pal] [--dpcm out.dmc]\n",
        prog, prog, prog
    );
}

std::string LowerExt(const std::string &path) {
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return "";
    std::string ext = path.substr(dot + 1);
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 3) {
        PrintUsage(argv[0]);
        return 1;
    }

    std::string cmd = argv[1];
    std::string inputPath = argv[2];

    if (cmd == "info") {
        FamiTrackerHost host;
        if (!host.Initialize(true)) {
            std::fprintf(stderr, "Failed to initialize FamiTracker engine.\n");
            return 1;
        }
        std::string err;
        if (!host.LoadFTM(inputPath, &err)) {
            std::fprintf(stderr, "Error loading %s: %s\n", inputPath.c_str(), err.c_str());
            return 1;
        }
        CFamiTrackerDoc *doc = host.GetDocument();
        std::printf("File:        %s\n", inputPath.c_str());
        std::printf("Title:       %s\n", doc->GetSongName());
        std::printf("Author:      %s\n", doc->GetSongArtist());
        std::printf("Copyright:   %s\n", doc->GetSongCopyright());
        std::printf("Chip:        %s\n", ChipName(doc->GetExpansionChip()).c_str());
        std::printf("Machine:     %s (%d Hz)\n", doc->GetMachine() == NTSC ? "NTSC" : "PAL", doc->GetFrameRate());
        std::printf("Channels:    %d\n", doc->GetChannelCount());
        std::printf("Tracks:      %u\n", doc->GetTrackCount());
        std::printf("Instruments: %u\n", doc->GetInstrumentCount());
        std::printf("Samples:     %u\n", doc->GetSampleCount());
        for (unsigned int t = 0; t < doc->GetTrackCount(); ++t) {
            std::printf("  Track %u: \"%s\" (%u frames, %u rows/frame, speed %u, tempo %u)\n",
                        t,
                        doc->GetTrackTitle(t).GetString(),
                        doc->GetFrameCount(t),
                        doc->GetPatternLength(t),
                        doc->GetSongSpeed(t),
                        doc->GetSongTempo(t));
        }
        return 0;
    }

    if (cmd == "play") {
        int track = 0;
        int seconds = 0;
        for (int i = 3; i < argc; ++i) {
            if (std::strcmp(argv[i], "--track") == 0 && i + 1 < argc) {
                track = std::atoi(argv[++i]);
            } else if (std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
                seconds = std::atoi(argv[++i]);
            }
        }

        std::signal(SIGINT, SignalHandler);
        std::signal(SIGTERM, SignalHandler);

        FamiTrackerHost host;
        if (!host.Initialize(false)) {
            std::fprintf(stderr, "Failed to initialize FamiTracker audio engine.\n");
            return 1;
        }
        std::string err;
        if (!host.LoadFTM(inputPath, &err)) {
            std::fprintf(stderr, "Error loading %s: %s\n", inputPath.c_str(), err.c_str());
            return 1;
        }

        CFamiTrackerDoc *doc = host.GetDocument();
        std::printf("Playing \"%s\" by %s (%s, track %d)... Press Ctrl+C to stop.\n",
                    doc->GetSongName(), doc->GetSongArtist(),
                    ChipName(doc->GetExpansionChip()).c_str(), track);
        host.Play(track, true);

        // Wait briefly for playback flag to come up
        for (int i = 0; i < 50 && !host.IsPlaying(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        auto startTime = std::chrono::steady_clock::now();
        CSoundGen *sg = host.GetSoundGen();
        int lastFrame = -1, lastRow = -1;
        while (!g_stopSignal && host.IsPlaying()) {
            int f = sg->GetPlayerFrame();
            int r = sg->GetPlayerRow();
            if (f != lastFrame || r != lastRow) {
                std::printf("\rFrame %02X / %02X | Row %02X | BPM %.1f   ",
                            f, doc->GetFrameCount(track), r, sg->GetTempo());
                std::fflush(stdout);
                lastFrame = f;
                lastRow = r;
            }
            if (seconds > 0) {
                auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - startTime).count();
                if (elapsed >= seconds) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        std::printf("\nStopping...\n");
        host.Stop();
        return 0;
    }

    if (cmd == "export") {
        if (argc < 4) {
            PrintUsage(argv[0]);
            return 1;
        }
        std::string outPath = argv[3];
        int track = 0;
        int loops = 1;
        int seconds = 0;
        bool enablePAL = false;
        std::string dpcmPath;

        for (int i = 4; i < argc; ++i) {
            if (std::strcmp(argv[i], "--track") == 0 && i + 1 < argc) {
                track = std::atoi(argv[++i]);
            } else if (std::strcmp(argv[i], "--loops") == 0 && i + 1 < argc) {
                loops = std::atoi(argv[++i]);
            } else if (std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
                seconds = std::atoi(argv[++i]);
            } else if (std::strcmp(argv[i], "--pal") == 0) {
                enablePAL = true;
            } else if (std::strcmp(argv[i], "--dpcm") == 0 && i + 1 < argc) {
                dpcmPath = argv[++i];
            }
        }

        FamiTrackerHost host;
        if (!host.Initialize(true)) {
            std::fprintf(stderr, "Failed to initialize FamiTracker engine.\n");
            return 1;
        }
        std::string err;
        if (!host.LoadFTM(inputPath, &err)) {
            std::fprintf(stderr, "Error loading %s: %s\n", inputPath.c_str(), err.c_str());
            return 1;
        }

        std::string ext = LowerExt(outPath);
        std::string log;
        bool ok = false;

        if (ext == "wav") {
            ok = host.ExportWAV(outPath, track, loops, seconds, &log);
        } else if (ext == "nsf") {
            ok = host.ExportNSF(outPath, enablePAL ? PAL : -1, &log);
        } else if (ext == "nes") {
            ok = host.ExportNES(outPath, enablePAL, &log);
        } else if (ext == "bin") {
            if (dpcmPath.empty()) dpcmPath = outPath + ".dmc";
            ok = host.ExportBIN(outPath, dpcmPath, &log);
        } else if (ext == "prg") {
            ok = host.ExportPRG(outPath, enablePAL, &log);
        } else if (ext == "asm") {
            ok = host.ExportASM(outPath, &log);
        } else if (ext == "txt") {
            ok = host.ExportTXT(outPath, &log);
        } else {
            std::fprintf(stderr, "Unsupported output format '.%s' (expected wav, nsf, nes, bin, prg, asm, txt)\n", ext.c_str());
            return 1;
        }

        if (!log.empty()) {
            std::printf("%s", log.c_str());
        }
        if (!ok) {
            std::fprintf(stderr, "Export failed.\n");
            return 1;
        }
        return 0;
    }

    PrintUsage(argv[0]);
    return 1;
}
