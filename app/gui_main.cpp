#include "stdafx.h"
#include "FamiTracker.h"
#include "FamiTrackerDoc.h"
#include "SoundGen.h"
#include "Settings.h"
#include "ColorScheme.h"
#include "TrackerChannel.h"
#include "Instrument.h"
#include "Sequence.h"
#include "DSample.h"
#include "FFT/Fft.h"
#include "PlatformHost.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

// Convert potentially Latin-1 / CP1252 legacy FTM strings into valid UTF-8
std::string SanitizeToUTF8(const char *s) {
    std::string out;
    if (!s) return out;
    const unsigned char *p = reinterpret_cast<const unsigned char *>(s);
    while (*p) {
        if (*p < 0x80) {
            out.push_back(static_cast<char>(*p));
            ++p;
        } else if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
            out.push_back(static_cast<char>(p[0]));
            out.push_back(static_cast<char>(p[1]));
            p += 2;
        } else if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            out.push_back(static_cast<char>(p[0]));
            out.push_back(static_cast<char>(p[1]));
            out.push_back(static_cast<char>(p[2]));
            p += 3;
        } else {
            // Treat invalid UTF-8 byte as Latin-1 codepoint U+0080..U+00FF
            unsigned char c = *p++;
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return out;
}

// Convert Win32 COLORREF (0x00BBGGRR) to ImU32 (ABGR) / ImVec4
ImVec4 ColorRefToVec4(COLORREF c, float alpha = 1.0f) {
    float r = static_cast<float>(GetRValue(c)) / 255.0f;
    float g = static_cast<float>(GetGValue(c)) / 255.0f;
    float b = static_cast<float>(GetBValue(c)) / 255.0f;
    return ImVec4(r, g, b, alpha);
}

ImU32 ColorRefToU32(COLORREF c, unsigned char alpha = 255) {
    return IM_COL32(GetRValue(c), GetGValue(c), GetBValue(c), alpha);
}

const char *ChipDisplayName(unsigned char chip) {
    switch (chip) {
        case SNDCHIP_NONE: return "2A03";
        case SNDCHIP_VRC6: return "VRC6";
        case SNDCHIP_VRC7: return "VRC7";
        case SNDCHIP_FDS:  return "FDS";
        case SNDCHIP_MMC5: return "MMC5";
        case SNDCHIP_N163: return "N163";
        case SNDCHIP_S5B:  return "S5B";
        default:           return "EXP";
    }
}

const char *InstTypeName(int type) {
    switch (type) {
        case INST_2A03: return "2A03";
        case INST_VRC6: return "VRC6";
        case INST_VRC7: return "VRC7";
        case INST_FDS:  return "FDS";
        case INST_N163: return "N163";
        case INST_S5B:  return "S5B";
        default:        return "NONE";
    }
}

const char *NoteNameSharp(int note) {
    static const char *NAMES[] = {
        "...", "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"
    };
    if (note >= 1 && note <= 12) return NAMES[note];
    return "...";
}

void FormatNoteCell(const stChanNote &cell, bool isNoise, char out[8]) {
    if (cell.Note == NONE) {
        std::strcpy(out, "...");
    } else if (cell.Note == HALT) {
        std::strcpy(out, "---");
    } else if (cell.Note == RELEASE) {
        std::strcpy(out, "===");
    } else if (isNoise) {
        int val = (cell.Octave * 12 + (cell.Note - 1)) & 0x0F;
        std::snprintf(out, 8, "%X-#", val);
    } else {
        std::snprintf(out, 8, "%s%d", NoteNameSharp(cell.Note), cell.Octave);
    }
}

char EffectChar(unsigned char effNum) {
    if (effNum == EF_NONE || effNum >= EF_COUNT) return '.';
    char ch = EFF_CHAR[effNum - 1];
    return ch ? ch : '?';
}

struct PendingDialogResult {
    std::mutex mtx;
    std::string openPath;
    std::string savePath;
    int saveFormat = 0;
    bool hasOpen = false;
    bool hasSave = false;
};

PendingDialogResult g_dialogResult;

void SDLCALL OnOpenFileDialogDone(void *userdata, const char *const *filelist, int filter) {
    (void)userdata; (void)filter;
    if (filelist && filelist[0] && filelist[0][0]) {
        std::lock_guard<std::mutex> lock(g_dialogResult.mtx);
        g_dialogResult.openPath = filelist[0];
        g_dialogResult.hasOpen = true;
    }
}

void SDLCALL OnSaveFileDialogDone(void *userdata, const char *const *filelist, int filter) {
    (void)filter;
    int fmt = userdata ? *static_cast<int *>(userdata) : 0;
    if (filelist && filelist[0] && filelist[0][0]) {
        std::lock_guard<std::mutex> lock(g_dialogResult.mtx);
        g_dialogResult.savePath = filelist[0];
        g_dialogResult.saveFormat = fmt;
        g_dialogResult.hasSave = true;
    }
}

enum ExportFormat {
    EXP_WAV = 0,
    EXP_NSF,
    EXP_NES,
    EXP_PRG,
    EXP_BIN,
    EXP_ASM,
    EXP_TXT
};

const char *EXPORT_FORMAT_NAMES[] = {
    "WAV Audio (*.wav)",
    "Nintendo Sound Format (*.nsf)",
    "NES ROM Image (*.nes)",
    "NES PRG Image (*.prg)",
    "Raw Binary + DPCM (*.bin)",
    "6502 Assembly (*.asm)",
    "FamiTracker Text (*.txt)"
};

const char *EXPORT_FORMAT_EXTS[] = {
    "wav", "nsf", "nes", "prg", "bin", "asm", "txt"
};

struct DemoSongEntry {
    std::string name;
    std::string path;
    std::string category;
};

std::vector<DemoSongEntry> DiscoverDemoSongs() {
    std::vector<DemoSongEntry> songs;
    std::vector<fs::path> candidates;
#ifdef FT_DEFAULT_DEMO_DIR
    candidates.push_back(fs::path(FT_DEFAULT_DEMO_DIR));
#endif
    candidates.push_back(fs::current_path() / "binary" / "Demo songs");
    if (const char *base = SDL_GetBasePath()) {
        fs::path bp(base);
        candidates.push_back(bp / "Demo songs");
        candidates.push_back(bp / ".." / "Resources" / "Demo songs");
        candidates.push_back(bp / ".." / ".." / ".." / "binary" / "Demo songs");
        candidates.push_back(bp / ".." / ".." / ".." / ".." / "binary" / "Demo songs");
    }

    fs::path chosenDir;
    for (const auto &c : candidates) {
        std::error_code ec;
        if (fs::exists(c, ec) && fs::is_directory(c, ec)) {
            chosenDir = c;
            break;
        }
    }
    if (chosenDir.empty()) return songs;

    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(chosenDir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() == ".ftm") {
            std::string stem = entry.path().stem().string();
            std::string cat = "Other";
            size_t us = stem.find('_');
            if (us != std::string::npos) {
                cat = stem.substr(0, us);
            }
            songs.push_back({ stem, entry.path().string(), cat });
        }
    }
    std::sort(songs.begin(), songs.end(), [](const DemoSongEntry &a, const DemoSongEntry &b) {
        return a.name < b.name;
    });
    return songs;
}

struct AppUIState {
    FamiTrackerHost host;
    std::vector<DemoSongEntry> demoSongs;

    int colorSchemeIdx = 2; // 0 = Default, 1 = Monochrome, 2 = Renoise (modern dark default)
    bool followMode = true;
    bool hexRows = true;
    int visualizerMode = 0; // 0 = Oscilloscope, 1 = FFT Spectrum

    int viewFrame = 0;
    int viewRow = 0;
    int selectedInst = 0;
    int selectedSample = 0;

    // Popups & dialogs
    bool showExportModal = false;
    bool showAboutModal = false;
    bool showCommentsModal = false;
    int exportFormat = EXP_WAV;
    int exportWavMode = 0; // 0 = loops, 1 = seconds
    int exportWavLoops = 1;
    int exportWavSeconds = 60;
    int exportMachine = 0; // 0 = NTSC, 1 = PAL, 2 = Dual
    bool exportPAL = false;
    std::string exportLog;
    std::string exportLastOutPath;

    // Status toast / error
    std::string statusText = "Ready — open an .ftm module or choose a Demo Song.";
    std::string lastError;

    // Audio settings cache
    int bassFilter = 30;
    int trebleFilter = 12000;
    int trebleDamping = 24;
    int mixVolume = 100;

    // FFT for spectrum visualizer
    std::unique_ptr<Fft> fft;
    std::array<float, 64> spectrumPeak{};

    // Monospace font for pattern grid
    ImFont *monoFont = nullptr;

    // Persistent storage for save dialog userdata
    int pendingSaveFormat = 0;

    const COLOR_SCHEME &CurrentScheme() const {
        if (colorSchemeIdx == 0) return DEFAULT_COLOR_SCHEME;
        if (colorSchemeIdx == 1) return MONOCHROME_COLOR_SCHEME;
        return RENOISE_COLOR_SCHEME;
    }

    void OpenFile(const std::string &path) {
        std::string err;
        if (host.LoadFTM(path, &err)) {
            viewFrame = 0;
            viewRow = 0;
            selectedInst = 0;
            selectedSample = 0;
            lastError.clear();
            CFamiTrackerDoc *doc = host.GetDocument();
            // Select first valid instrument if present
            for (int i = 0; i < MAX_INSTRUMENTS; ++i) {
                if (doc->IsInstrumentUsed(i)) {
                    selectedInst = i;
                    break;
                }
            }
            for (int i = 0; i < MAX_DSAMPLES; ++i) {
                if (doc->IsSampleUsed(i)) {
                    selectedSample = i;
                    break;
                }
            }
            statusText = "Loaded: " + fs::path(path).filename().string();
        } else {
            lastError = err;
            statusText = "Failed to load file.";
        }
    }

    void ExecuteExportToPath(const std::string &path, int fmt) {
        exportLog.clear();
        exportLastOutPath = path;
        int track = host.GetSelectedTrack();
        bool ok = false;

        switch (fmt) {
            case EXP_WAV: {
                bool useTime = (exportWavMode == 1);
                int param = useTime ? std::max(1, exportWavSeconds) : std::max(1, exportWavLoops);
                std::string err;
                ok = host.StartAsyncWAVExport(path, track, useTime, param, &err);
                if (ok) {
                    exportLog = "Rendering WAV to: " + path + "\n";
                    statusText = "Rendering WAV...";
                } else {
                    exportLog = "Error: " + err + "\n";
                    statusText = "WAV export failed.";
                }
                return;
            }
            case EXP_NSF:
                ok = host.ExportNSF(path, exportMachine, &exportLog);
                break;
            case EXP_NES:
                ok = host.ExportNES(path, exportPAL, &exportLog);
                break;
            case EXP_PRG:
                ok = host.ExportPRG(path, exportPAL, &exportLog);
                break;
            case EXP_BIN: {
                std::string dpcm = path + ".dmc";
                ok = host.ExportBIN(path, dpcm, &exportLog);
                break;
            }
            case EXP_ASM:
                ok = host.ExportASM(path, &exportLog);
                break;
            case EXP_TXT:
                ok = host.ExportTXT(path, &exportLog);
                break;
        }
        statusText = ok ? ("Exported: " + fs::path(path).filename().string()) : "Export failed (see log).";
    }
};

void TriggerOpenDialog(SDL_Window *window) {
    static const SDL_DialogFileFilter filters[] = {
        { "FamiTracker Modules", "ftm" },
        { "All Files", "*" }
    };
    SDL_ShowOpenFileDialog(OnOpenFileDialogDone, nullptr, window, filters, 2, nullptr, false);
}

void TriggerSaveDialog(SDL_Window *window, AppUIState &state) {
    state.pendingSaveFormat = state.exportFormat;
    const char *ext = EXPORT_FORMAT_EXTS[state.exportFormat];
    SDL_DialogFileFilter filter{};
    filter.name = EXPORT_FORMAT_NAMES[state.exportFormat];
    filter.pattern = ext;

    std::string defaultName = "song";
    if (!state.host.GetLoadedFilePath().empty()) {
        defaultName = fs::path(state.host.GetLoadedFilePath()).stem().string();
    }
    defaultName += ".";
    defaultName += ext;

    SDL_ShowSaveFileDialog(OnSaveFileDialogDone, &state.pendingSaveFormat, window, &filter, 1, defaultName.c_str());
}

void DrawVisualizer(AppUIState &state, float width, float height) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + width, p0.y + height);
    ImDrawList *dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(p0, p1, IM_COL32(14, 16, 22, 255), 4.0f);
    dl->AddRect(p0, p1, IM_COL32(60, 68, 86, 255), 4.0f);

    if (ImGui::InvisibleButton("##VisualizerBtn", ImVec2(width, height))) {
        state.visualizerMode = (state.visualizerMode + 1) % 2;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Click to toggle Oscilloscope / FFT Spectrum");
    }

    CVisualizerWnd *vis = state.host.GetVisualizer();
    if (!vis) return;

    if (state.visualizerMode == 0) {
        // Oscilloscope
        constexpr size_t N = 512;
        short samples[N];
        size_t got = vis->CopyRecentSamples(samples, N);
        float midY = p0.y + height * 0.5f;
        dl->AddLine(ImVec2(p0.x + 2, midY), ImVec2(p1.x - 2, midY), IM_COL32(36, 44, 58, 255));

        if (got >= 2) {
            // Simple rising zero-crossing trigger for a stable waveform
            size_t start = 0;
            size_t searchEnd = got / 2;
            for (size_t i = 1; i < searchEnd; ++i) {
                if (samples[i - 1] < 0 && samples[i] >= 0) {
                    start = i;
                    break;
                }
            }
            size_t drawCount = std::min<size_t>(256, got - start);
            float dx = (width - 6.0f) / static_cast<float>(drawCount - 1);
            float scale = (height * 0.44f) / 32768.0f;

            for (size_t i = 1; i < drawCount; ++i) {
                float x0 = p0.x + 3.0f + (i - 1) * dx;
                float y0 = midY - samples[start + i - 1] * scale;
                float x1 = p0.x + 3.0f + i * dx;
                float y1 = midY - samples[start + i] * scale;
                dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(80, 240, 140, 255), 1.5f);
            }
        }
        dl->AddText(ImVec2(p0.x + 6, p0.y + 3), IM_COL32(130, 145, 170, 180), "SCOPE");
    } else {
        // FFT Spectrum using FamiTracker's Fft class
        constexpr int FFT_PTS = 512;
        if (!state.fft) {
            state.fft = std::make_unique<Fft>(FFT_PTS, vis->GetSampleRate());
        }
        short samples[FFT_PTS];
        size_t got = vis->CopyRecentSamples(samples, FFT_PTS);
        if (got == FFT_PTS) {
            // Apply Hann window
            short windowed[FFT_PTS];
            for (int i = 0; i < FFT_PTS; ++i) {
                double w = 0.5 * (1.0 - std::cos(2.0 * 3.141592653589793 * i / (FFT_PTS - 1)));
                windowed[i] = static_cast<short>(samples[i] * w);
            }
            state.fft->CopyIn(FFT_PTS, windowed);
            state.fft->Transform();

            constexpr int BARS = 32;
            float barW = (width - 8.0f) / BARS;
            for (int b = 0; b < BARS; ++b) {
                int binStart = 1 + b * 4;
                int binEnd = std::min(FFT_PTS / 2, binStart + 4);
                double mag = 0.0;
                for (int k = binStart; k < binEnd; ++k) {
                    mag = std::max(mag, state.fft->GetIntensity(k));
                }
                float norm = static_cast<float>(std::log10(1.0 + mag * 0.015) / 2.6);
                norm = std::clamp(norm, 0.0f, 1.0f);
                state.spectrumPeak[b] = std::max(norm, state.spectrumPeak[b] * 0.88f);
                float h = state.spectrumPeak[b] * (height - 8.0f);

                float bx0 = p0.x + 4.0f + b * barW;
                float bx1 = bx0 + std::max(1.0f, barW - 2.0f);
                ImU32 col = IM_COL32(
                    static_cast<int>(60 + 180 * state.spectrumPeak[b]),
                    static_cast<int>(220 - 60 * state.spectrumPeak[b]),
                    140,
                    255
                );
                dl->AddRectFilled(ImVec2(bx0, p1.y - 3.0f - h), ImVec2(bx1, p1.y - 3.0f), col);
            }
        }
        dl->AddText(ImVec2(p0.x + 6, p0.y + 3), IM_COL32(130, 145, 170, 180), "FFT");
    }
}

void DrawSequenceSparkline(const char *label, const CSequence *seq, float minVal, float maxVal) {
    if (!seq || seq->GetItemCount() == 0) return;
    int count = static_cast<int>(seq->GetItemCount());
    std::vector<float> vals(count);
    for (int i = 0; i < count; ++i) {
        vals[i] = static_cast<float>(seq->GetItem(i));
    }
    ImGui::Text("%s (%d pts, loop=%d, rel=%d)", label, count, seq->GetLoopPoint(), seq->GetReleasePoint());
    ImGui::PlotHistogram(("##" + std::string(label)).c_str(), vals.data(), count, 0, nullptr, minVal, maxVal, ImVec2(-1, 38));
}

void DrawInstrumentInspector(AppUIState &state, CFamiTrackerDoc *doc) {
    ImGui::BeginChild("InstList", ImVec2(0, 210), ImGuiChildFlags_Borders);
    for (int i = 0; i < MAX_INSTRUMENTS; ++i) {
        if (!doc->IsInstrumentUsed(i)) continue;
        CInstrument *inst = doc->GetInstrument(i);
        if (!inst) continue;

        char label[128];
        std::snprintf(label, sizeof(label), "%02X [%s] %s", i, InstTypeName(inst->GetType()), inst->GetName());
        bool sel = (state.selectedInst == i);
        if (ImGui::Selectable(label, sel)) {
            state.selectedInst = i;
            state.host.GetMainFrame()->SetSelectedInstrument(i);
        }
        inst->Release();
    }
    ImGui::EndChild();

    if (doc->IsInstrumentUsed(state.selectedInst)) {
        CInstrument *inst = doc->GetInstrument(state.selectedInst);
        if (inst) {
            ImGui::Spacing();
            ImGui::Text("Instrument %02X: %s", state.selectedInst, inst->GetName());
            ImGui::TextDisabled("Chip: %s", InstTypeName(inst->GetType()));
            ImGui::Separator();

            auto drawChipSeqs = [&](auto *typedInst, int seqChip) {
                static const char *SEQ_NAMES[] = { "Volume", "Arpeggio", "Pitch", "Hi-Pitch", "Duty/Wave" };
                static const float MIN_V[] = { 0.0f, -24.0f, -64.0f, -64.0f, 0.0f };
                static const float MAX_V[] = { 15.0f, 24.0f, 64.0f, 64.0f, 15.0f };
                bool any = false;
                for (int s = 0; s < SEQ_COUNT; ++s) {
                    if (typedInst->GetSeqEnable(s)) {
                        int idx = typedInst->GetSeqIndex(s);
                        const CSequence *seq = doc->GetSequence(seqChip, idx, s);
                        if (seq && seq->GetItemCount() > 0) {
                            DrawSequenceSparkline(SEQ_NAMES[s], seq, MIN_V[s], MAX_V[s]);
                            any = true;
                        }
                    }
                }
                if (!any) ImGui::TextDisabled("No active sequences.");
            };

            switch (inst->GetType()) {
                case INST_2A03: {
                    auto *i2 = static_cast<CInstrument2A03 *>(inst);
                    drawChipSeqs(i2, INST_2A03);
                    if (i2->AssignedSamples()) {
                        ImGui::TextColored(ImVec4(0.5f, 0.9f, 1.0f, 1.0f), "Has DPCM sample mappings");
                    }
                    break;
                }
                case INST_VRC6:
                    drawChipSeqs(static_cast<CInstrumentVRC6 *>(inst), INST_VRC6);
                    break;
                case INST_VRC7: {
                    auto *iv = static_cast<CInstrumentVRC7 *>(inst);
                    ImGui::Text("VRC7 FM Patch: #%u", iv->GetPatch());
                    if (iv->GetPatch() == 0) {
                        ImGui::Text("Custom Regs: %02X %02X %02X %02X %02X %02X %02X %02X",
                                    iv->GetCustomReg(0), iv->GetCustomReg(1), iv->GetCustomReg(2), iv->GetCustomReg(3),
                                    iv->GetCustomReg(4), iv->GetCustomReg(5), iv->GetCustomReg(6), iv->GetCustomReg(7));
                    }
                    break;
                }
                case INST_FDS: {
                    auto *ifds = static_cast<CInstrumentFDS *>(inst);
                    float wave[64];
                    for (int k = 0; k < 64; ++k) wave[k] = static_cast<float>(ifds->GetSample(k));
                    ImGui::Text("FDS 64-step Waveform:");
                    ImGui::PlotLines("##FDSWave", wave, 64, 0, nullptr, 0.0f, 63.0f, ImVec2(-1, 52));
                    ImGui::Text("Mod: depth=%d speed=%d delay=%d",
                                ifds->GetModulationDepth(), ifds->GetModulationSpeed(), ifds->GetModulationDelay());
                    DrawSequenceSparkline("Volume", ifds->GetVolumeSeq(), 0.0f, 32.0f);
                    DrawSequenceSparkline("Arpeggio", ifds->GetArpSeq(), -24.0f, 24.0f);
                    DrawSequenceSparkline("Pitch", ifds->GetPitchSeq(), -64.0f, 64.0f);
                    break;
                }
                case INST_N163: {
                    auto *in163 = static_cast<CInstrumentN163 *>(inst);
                    int wsize = std::clamp(in163->GetWaveSize(), 4, 32);
                    float wave[32];
                    for (int k = 0; k < wsize; ++k) wave[k] = static_cast<float>(in163->GetSample(0, k));
                    ImGui::Text("N163 Wave 0 (%d samples, %d waves, pos %d):",
                                wsize, in163->GetWaveCount(), in163->GetWavePos());
                    ImGui::PlotHistogram("##N163Wave", wave, wsize, 0, nullptr, 0.0f, 15.0f, ImVec2(-1, 48));
                    drawChipSeqs(in163, INST_N163);
                    break;
                }
                case INST_S5B:
                    drawChipSeqs(static_cast<CInstrumentS5B *>(inst), INST_S5B);
                    break;
                default:
                    break;
            }
            inst->Release();
        }
    }
}

void DrawSamplesInspector(AppUIState &state, CFamiTrackerDoc *doc) {
    ImGui::Text("Total DPCM Size: %.1f kB (%u samples)",
                doc->GetTotalSampleSize() / 1024.0f, doc->GetSampleCount());
    ImGui::Separator();

    ImGui::BeginChild("SampleList", ImVec2(0, 260), ImGuiChildFlags_Borders);
    for (int i = 0; i < MAX_DSAMPLES; ++i) {
        if (!doc->IsSampleUsed(i)) continue;
        const CDSample *smp = doc->GetSample(i);
        if (!smp) continue;
        char label[128];
        std::snprintf(label, sizeof(label), "%02X: %s (%u B)", i, smp->GetName(), smp->GetSize());
        if (ImGui::Selectable(label, state.selectedSample == i)) {
            state.selectedSample = i;
        }
    }
    ImGui::EndChild();

    if (doc->IsSampleUsed(state.selectedSample)) {
        CDSample *smp = doc->GetSample(state.selectedSample);
        if (smp && smp->GetSize() > 0) {
            if (ImGui::Button("Preview Sample (Pitch 15)", ImVec2(-1, 0))) {
                state.host.GetSoundGen()->PreviewSample(smp, 0, 15);
            }
        }
    }
}

void DrawAudioAndInfoTab(AppUIState &state, CFamiTrackerDoc *doc) {
    ImGui::Text("Module Properties");
    ImGui::Separator();
    ImGui::Text("Title:     %s", doc->GetSongName());
    ImGui::Text("Author:    %s", doc->GetSongArtist());
    ImGui::Text("Copyright: %s", doc->GetSongCopyright());
    ImGui::Text("Expansion: %s", ChipDisplayName(doc->GetExpansionChip()));
    ImGui::Text("Machine:   %s (%d Hz)", doc->GetMachine() == NTSC ? "NTSC" : "PAL", doc->GetFrameRate());
    ImGui::Text("Channels:  %d", doc->GetChannelCount());
    ImGui::Text("Vibrato:   %s", doc->GetVibratoStyle() == VIBRATO_NEW ? "New (Up/Down)" : "Old (Up)");
    if (doc->GetExpansionChip() == SNDCHIP_N163) {
        ImGui::Text("N163 Chs:  %u", doc->GetNamcoChannels());
    }

    CString comment = doc->GetComment();
    if (!comment.IsEmpty()) {
        ImGui::Spacing();
        ImGui::Text("Comments:");
        ImGui::BeginChild("CommentsBox", ImVec2(0, 110), ImGuiChildFlags_Borders);
        ImGui::TextWrapped("%s", comment.GetString());
        ImGui::EndChild();
    }

    ImGui::Spacing();
    ImGui::Text("Audio & Mixer Settings");
    ImGui::Separator();
    bool changed = false;
    changed |= ImGui::SliderInt("Volume %", &state.mixVolume, 0, 100);
    changed |= ImGui::SliderInt("Bass HP (Hz)", &state.bassFilter, 16, 4000);
    changed |= ImGui::SliderInt("Treble LP (Hz)", &state.trebleFilter, 1000, 20000);
    changed |= ImGui::SliderInt("Treble Damp", &state.trebleDamping, 0, 50);
    if (changed) {
        CSettings *s = theApp.GetSettings();
        s->Sound.iMixVolume = state.mixVolume;
        s->Sound.iBassFilter = state.bassFilter;
        s->Sound.iTrebleFilter = state.trebleFilter;
        s->Sound.iTrebleDamping = state.trebleDamping;
    }
    if (ImGui::Button("Apply Audio Settings", ImVec2(-1, 0))) {
        theApp.GetSoundGenerator()->LoadSettings();
        state.statusText = "Applied audio settings.";
    }
}

void DrawPatternEditorView(AppUIState &state, CFamiTrackerDoc *doc) {
    CSoundGen *sg = state.host.GetSoundGen();
    CFamiTrackerView *view = state.host.GetView();
    const COLOR_SCHEME &scheme = state.CurrentScheme();

    const int track = state.host.GetSelectedTrack();
    const int numChannels = doc->GetChannelCount();
    const int numFrames = static_cast<int>(doc->GetFrameCount(track));
    const int patternLen = static_cast<int>(doc->GetPatternLength(track));
    const int hi1 = std::max(1, doc->GetFirstHighlight());
    const int hi2 = std::max(1, doc->GetSecondHighlight());
    const bool playing = state.host.IsPlaying();

    int activeFrame = state.viewFrame;
    int activeRow = state.viewRow;
    if (playing && state.followMode) {
        activeFrame = std::clamp(sg->GetPlayerFrame(), 0, std::max(0, numFrames - 1));
        activeRow = std::clamp(sg->GetPlayerRow(), 0, std::max(0, patternLen - 1));
        state.viewFrame = activeFrame;
        state.viewRow = activeRow;
    }
    activeFrame = std::clamp(activeFrame, 0, std::max(0, numFrames - 1));

    // Channel header bar with live volume meters + Mute / Solo controls
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ColorRefToVec4(scheme.BACKGROUND));
    ImGui::BeginChild("PatternArea", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);

    if (state.monoFont) ImGui::PushFont(state.monoFont);

    ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("PatternTable", numChannels + 1, tableFlags)) {
        ImGui::TableSetupScrollFreeze(1, 1);
        ImGui::TableSetupColumn("Row", ImGuiTableColumnFlags_WidthFixed, 34.0f);

        for (int c = 0; c < numChannels; ++c) {
            CTrackerChannel *ch = doc->GetChannel(c);
            int effCols = doc->GetEffColumns(track, c) + 1;
            float colW = 100.0f + (effCols - 1) * 34.0f;
            char colId[64];
            std::snprintf(colId, sizeof(colId), "%s##ch%d", ch ? ch->GetChannelName() : "Ch", c);
            ImGui::TableSetupColumn(colId, ImGuiTableColumnFlags_WidthFixed, colW);
        }

        // Custom sticky header row with VU meters and Mute/Solo
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers, 44.0f);
        ImGui::TableSetColumnIndex(0);
        ImGui::TextDisabled("F%02X", activeFrame);

        for (int c = 0; c < numChannels; ++c) {
            ImGui::TableSetColumnIndex(c + 1);
            CTrackerChannel *ch = doc->GetChannel(c);
            bool muted = view->IsChannelMuted(c);
            int patIdx = doc->GetPatternAtFrame(track, activeFrame, c);

            ImGui::PushID(c);
            if (muted) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.35f, 0.35f, 1.0f));
            else ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.90f, 0.94f, 1.0f, 1.0f));

            char hdr[64];
            std::snprintf(hdr, sizeof(hdr), "%s [%02X]", ch ? ch->GetChannelName() : "Ch", patIdx);
            if (ImGui::Selectable(hdr, false, ImGuiSelectableFlags_None, ImVec2(0, 16))) {
                view->ToggleChannelMuted(c);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                view->SoloChannel(c, numChannels);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Left-click: Mute/Unmute | Right-click: Solo");
            }
            ImGui::PopStyleColor();

            // Live VU Meter bar
            float vol = (playing && ch && !muted) ? std::clamp(ch->GetVolumeMeter() / 15.0f, 0.0f, 1.0f) : 0.0f;
            ImVec2 barP0 = ImGui::GetCursorScreenPos();
            float barW = ImGui::GetContentRegionAvail().x - 2.0f;
            ImVec2 barP1(barP0.x + barW, barP0.y + 6.0f);
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(barP0, barP1, IM_COL32(28, 32, 42, 255), 2.0f);
            if (vol > 0.01f) {
                ImU32 meterCol = (vol > 0.8f) ? IM_COL32(240, 190, 60, 255) : IM_COL32(70, 225, 130, 255);
                dl->AddRectFilled(barP0, ImVec2(barP0.x + barW * vol, barP1.y), meterCol, 2.0f);
            }
            ImGui::Dummy(ImVec2(barW, 8.0f));
            ImGui::PopID();
        }

        // Pattern rows (using clipper for 60fps performance even on 256-row 13-channel N163 songs!)
        ImVec4 colNoteNormal = ColorRefToVec4(scheme.TEXT_NORMAL);
        ImVec4 colNoteHi1 = ColorRefToVec4(scheme.TEXT_HILITE);
        ImVec4 colNoteHi2 = ColorRefToVec4(scheme.TEXT_HILITE2);
        ImVec4 colInst = ColorRefToVec4(scheme.TEXT_INSTRUMENT);
        ImVec4 colVol = ColorRefToVec4(scheme.TEXT_VOLUME);
        ImVec4 colEff = ColorRefToVec4(scheme.TEXT_EFFECT);
        ImVec4 colDim(0.40f, 0.43f, 0.48f, 0.70f);

        float rowHeight = ImGui::GetTextLineHeightWithSpacing();
        if (playing && state.followMode) {
            float targetY = activeRow * rowHeight - ImGui::GetWindowHeight() * 0.40f;
            ImGui::SetScrollY(std::max(0.0f, targetY));
        }

        ImGuiListClipper clipper;
        clipper.Begin(patternLen, rowHeight);
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                ImGui::TableNextRow(ImGuiTableRowFlags_None, rowHeight);

                bool isPlayRow = playing && (r == sg->GetPlayerRow()) && (activeFrame == sg->GetPlayerFrame());
                bool isSelRow = (!playing) && (r == state.viewRow);
                bool isHi2 = (r % hi2 == 0);
                bool isHi1 = (r % hi1 == 0);

                if (isPlayRow) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(58, 92, 148, 210));
                } else if (isSelRow) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(55, 65, 85, 180));
                } else if (isHi2) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ColorRefToU32(scheme.BACKGROUND_HILITE2));
                } else if (isHi1) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ColorRefToU32(scheme.BACKGROUND_HILITE));
                }

                // Row number column
                ImGui::TableSetColumnIndex(0);
                char rowBuf[16];
                if (state.hexRows) std::snprintf(rowBuf, sizeof(rowBuf), "%02X", r);
                else std::snprintf(rowBuf, sizeof(rowBuf), "%03d", r);

                ImGui::PushStyleColor(ImGuiCol_Text, isHi2 ? colNoteHi2 : (isHi1 ? colNoteHi1 : colDim));
                char rowSelId[32];
                std::snprintf(rowSelId, sizeof(rowSelId), "%s##row%d", rowBuf, r);
                if (ImGui::Selectable(rowSelId, false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    state.viewRow = r;
                    view->SetSelectedFrame(activeFrame);
                    view->SetSelectedRow(r);
                    if (ImGui::IsMouseDoubleClicked(0)) {
                        state.host.PlayFromCursor(track, activeFrame, r);
                    }
                }
                ImGui::PopStyleColor();

                // Channel columns
                for (int c = 0; c < numChannels; ++c) {
                    ImGui::TableSetColumnIndex(c + 1);
                    stChanNote cell{};
                    doc->GetNoteData(track, activeFrame, c, r, &cell);
                    bool muted = view->IsChannelMuted(c);
                    bool isNoise = (doc->GetChannelType(c) == CHANID_NOISE);
                    int effCols = doc->GetEffColumns(track, c) + 1;

                    char noteStr[8];
                    FormatNoteCell(cell, isNoise, noteStr);

                    ImVec4 noteCol = (cell.Note == NONE) ? colDim : (isHi2 ? colNoteHi2 : (isHi1 ? colNoteHi1 : colNoteNormal));
                    if (muted) noteCol.w *= 0.35f;
                    ImGui::TextColored(noteCol, "%s", noteStr);
                    ImGui::SameLine(0, 4);

                    // Instrument
                    if (cell.Instrument < MAX_INSTRUMENTS) {
                        ImVec4 ic = colInst;
                        if (muted) ic.w *= 0.35f;
                        ImGui::TextColored(ic, "%02X", cell.Instrument);
                    } else {
                        ImGui::TextColored(colDim, "..");
                    }
                    ImGui::SameLine(0, 4);

                    // Volume
                    if (cell.Vol < MAX_VOLUME) {
                        ImVec4 vc = colVol;
                        if (muted) vc.w *= 0.35f;
                        ImGui::TextColored(vc, "%X", cell.Vol);
                    } else {
                        ImGui::TextColored(colDim, ".");
                    }

                    // Effects
                    for (int e = 0; e < effCols; ++e) {
                        ImGui::SameLine(0, 4);
                        if (cell.EffNumber[e] != EF_NONE) {
                            ImVec4 ec = colEff;
                            if (muted) ec.w *= 0.35f;
                            ImGui::TextColored(ec, "%c%02X", EffectChar(cell.EffNumber[e]), cell.EffParam[e]);
                        } else {
                            ImGui::TextColored(colDim, "...");
                        }
                    }
                }
            }
        }
        ImGui::EndTable();
    }

    if (state.monoFont) ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void DrawExportModal(AppUIState &state, SDL_Window *window) {
    if (state.showExportModal) {
        ImGui::OpenPopup("Export FamiTracker Module");
    }

    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(540, 410), ImGuiCond_FirstUseEver);

    if (ImGui::BeginPopupModal("Export FamiTracker Module", &state.showExportModal, ImGuiWindowFlags_NoCollapse)) {
        CFamiTrackerDoc *doc = state.host.GetDocument();
        const bool rendering = state.host.IsRenderingWAV();

        ImGui::BeginDisabled(rendering);
        ImGui::Combo("Format", &state.exportFormat, EXPORT_FORMAT_NAMES, IM_ARRAYSIZE(EXPORT_FORMAT_NAMES));
        ImGui::Separator();

        if (state.exportFormat == EXP_WAV) {
            ImGui::RadioButton("Play loops", &state.exportWavMode, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Fixed duration (seconds)", &state.exportWavMode, 1);

            if (state.exportWavMode == 0) {
                ImGui::InputInt("Loop count", &state.exportWavLoops);
                state.exportWavLoops = std::clamp(state.exportWavLoops, 1, 20);
            } else {
                ImGui::InputInt("Seconds", &state.exportWavSeconds);
                state.exportWavSeconds = std::clamp(state.exportWavSeconds, 1, 3600);
            }
            CSettings *s = theApp.GetSettings();
            ImGui::TextDisabled("Output: %d Hz, %d-bit Mono PCM WAV (Track %d: %s)",
                                s->Sound.iSampleRate, s->Sound.iSampleSize,
                                state.host.GetSelectedTrack(),
                                doc->GetTrackTitle(state.host.GetSelectedTrack()).GetString());
        } else if (state.exportFormat == EXP_NSF) {
            const char *machines[] = { "NTSC", "PAL", "Dual (NTSC + PAL)" };
            ImGui::Combo("Machine", &state.exportMachine, machines, 3);
        } else if (state.exportFormat == EXP_NES || state.exportFormat == EXP_PRG) {
            ImGui::Checkbox("PAL timing", &state.exportPAL);
        } else if (state.exportFormat == EXP_BIN) {
            ImGui::TextDisabled("Writes raw music binary (.bin) and DPCM samples (.bin.dmc).");
        } else if (state.exportFormat == EXP_ASM) {
            ImGui::TextDisabled("Exports 6502 assembly source for the FamiTracker NSF driver.");
        } else if (state.exportFormat == EXP_TXT) {
            ImGui::TextDisabled("Exports complete module in human-readable FamiTracker text format.");
        }

        ImGui::Spacing();
        if (ImGui::Button("Choose File & Export...", ImVec2(200, 0))) {
            TriggerSaveDialog(window, state);
        }
        ImGui::EndDisabled();

        if (rendering) {
            int frame = 0, timeSec = 0, totalFrames = 1, row = 0, rowCount = 1;
            bool active = false;
            state.host.GetSoundGen()->GetRenderStat(frame, timeSec, active, totalFrames, row, rowCount);
            float progress = 0.0f;
            if (state.exportWavMode == 1 && totalFrames > 0) {
                progress = std::clamp(static_cast<float>(state.host.GetSoundGen()->GetPlayerTicks()) / static_cast<float>(totalFrames), 0.0f, 1.0f);
            } else if (rowCount > 0) {
                progress = std::clamp(static_cast<float>(row) / static_cast<float>(rowCount), 0.0f, 1.0f);
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel Render")) {
                state.host.StopAsyncWAVExport();
                state.exportLog += "WAV render cancelled.\n";
            }
            char ov[64];
            std::snprintf(ov, sizeof(ov), "Rendering... %d%% (%ds)", static_cast<int>(progress * 100.0f), timeSec);
            ImGui::ProgressBar(progress, ImVec2(-1, 0), ov);
        }

        ImGui::Spacing();
        ImGui::Text("Export Log:");
        ImGui::BeginChild("ExportLogBox", ImVec2(0, -34), ImGuiChildFlags_Borders);
        ImGui::TextUnformatted(state.exportLog.empty() ? "(No export run yet)" : state.exportLog.c_str());
        ImGui::EndChild();

        ImGui::BeginDisabled(rendering);
        if (ImGui::Button("Close", ImVec2(100, 0))) {
            state.showExportModal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();

        ImGui::EndPopup();
    }
}

void ApplyModernDarkTheme() {
    ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.WindowRounding = 5.0f;
    style.FrameRounding = 4.0f;
    style.ChildRounding = 4.0f;
    style.GrabRounding = 3.0f;
    style.TabRounding = 4.0f;
    style.WindowPadding = ImVec2(8, 8);
    style.FramePadding = ImVec2(7, 4);
    style.ItemSpacing = ImVec2(6, 5);

    ImVec4 *colors = style.Colors;
    colors[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.10f, 0.13f, 1.00f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.11f, 0.12f, 0.16f, 1.00f);
    colors[ImGuiCol_MenuBarBg] = ImVec4(0.13f, 0.14f, 0.18f, 1.00f);
    colors[ImGuiCol_Header] = ImVec4(0.22f, 0.34f, 0.54f, 0.70f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(0.28f, 0.44f, 0.70f, 0.85f);
    colors[ImGuiCol_HeaderActive] = ImVec4(0.32f, 0.50f, 0.78f, 1.00f);
    colors[ImGuiCol_Button] = ImVec4(0.20f, 0.24f, 0.32f, 1.00f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.28f, 0.36f, 0.50f, 1.00f);
    colors[ImGuiCol_ButtonActive] = ImVec4(0.34f, 0.46f, 0.66f, 1.00f);
    colors[ImGuiCol_Tab] = ImVec4(0.15f, 0.17f, 0.22f, 1.00f);
    colors[ImGuiCol_TabHovered] = ImVec4(0.26f, 0.38f, 0.58f, 1.00f);
    colors[ImGuiCol_TabSelected] = ImVec4(0.22f, 0.34f, 0.54f, 1.00f);
}

} // namespace

int main(int argc, char **argv) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    float mainScale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (mainScale <= 0.0f) mainScale = 1.0f;

    SDL_WindowFlags winFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    SDL_Window *window = SDL_CreateWindow("FamiTracker v0.4.6 — macOS", 1360, 840, winFlags);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_Renderer *renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
        std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ApplyModernDarkTheme();

    // Load crisp macOS system fonts if available
    const char *uiFontCandidates[] = {
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf"
    };
    const char *monoFontCandidates[] = {
        "/System/Library/Fonts/Menlo.ttc",
        "/System/Library/Fonts/SFNSMono.ttf",
        "/System/Library/Fonts/Monaco.ttf"
    };

    bool loadedUI = false;
    for (const char *fp : uiFontCandidates) {
        if (fs::exists(fp)) {
            if (io.Fonts->AddFontFromFileTTF(fp, 15.0f)) {
                loadedUI = true;
                break;
            }
        }
    }
    if (!loadedUI) io.Fonts->AddFontDefault();

    ImFont *monoFont = nullptr;
    for (const char *fp : monoFontCandidates) {
        if (fs::exists(fp)) {
            monoFont = io.Fonts->AddFontFromFileTTF(fp, 13.5f);
            if (monoFont) break;
        }
    }

    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    AppUIState state;
    state.monoFont = monoFont;
    state.demoSongs = DiscoverDemoSongs();

    if (!state.host.Initialize(false)) {
        std::fprintf(stderr, "Failed to initialize FamiTracker engine.\n");
        return 1;
    }

    // Load initial file from CLI argument if given (ignore macOS -psn_* LaunchServices args)
    if (argc >= 2 && argv[1] && argv[1][0] && argv[1][0] != '-' && fs::exists(argv[1])) {
        state.OpenFile(argv[1]);
    }

    std::string lastWindowTitle;
    bool wasRendering = false;
    bool running = true;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && ev.window.windowID == SDL_GetWindowID(window)) {
                running = false;
            } else if (ev.type == SDL_EVENT_DROP_FILE && ev.drop.data) {
                state.OpenFile(ev.drop.data);
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !io.WantTextInput) {
                const bool cmd = (ev.key.mod & SDL_KMOD_GUI) != 0 || (ev.key.mod & SDL_KMOD_CTRL) != 0;
                const bool shift = (ev.key.mod & SDL_KMOD_SHIFT) != 0;
                if (cmd && ev.key.key == SDLK_O) {
                    TriggerOpenDialog(window);
                } else if (cmd && ev.key.key == SDLK_E && state.host.IsLoaded()) {
                    state.showExportModal = true;
                } else if (cmd && ev.key.key == SDLK_Q) {
                    running = false;
                } else if (ev.key.key == SDLK_SPACE && state.host.IsLoaded() && !state.showExportModal) {
                    if (state.host.IsPlaying()) state.host.Stop();
                    else state.host.Play(state.host.GetSelectedTrack(), false);
                } else if (ev.key.key == SDLK_RETURN && state.host.IsLoaded() && !state.showExportModal) {
                    if (shift) state.host.PlayRepeatPattern(state.host.GetSelectedTrack(), state.viewFrame);
                    else state.host.Play(state.host.GetSelectedTrack(), true);
                } else if (ev.key.key == SDLK_ESCAPE && !state.showExportModal) {
                    state.host.Stop();
                }
            }
        }

        // Process async native file dialog callbacks
        {
            std::string openPath, savePath;
            int saveFmt = 0;
            bool doOpen = false, doSave = false;
            {
                std::lock_guard<std::mutex> lock(g_dialogResult.mtx);
                if (g_dialogResult.hasOpen) {
                    openPath = std::move(g_dialogResult.openPath);
                    g_dialogResult.hasOpen = false;
                    doOpen = true;
                }
                if (g_dialogResult.hasSave) {
                    savePath = std::move(g_dialogResult.savePath);
                    saveFmt = g_dialogResult.saveFormat;
                    g_dialogResult.hasSave = false;
                    doSave = true;
                }
            }
            if (doOpen) state.OpenFile(openPath);
            if (doSave) state.ExecuteExportToPath(savePath, saveFmt);
        }

        // Track async WAV render completion
        bool nowRendering = state.host.IsRenderingWAV();
        if (wasRendering && !nowRendering) {
            state.exportLog += "WAV export finished successfully!\n";
            state.statusText = "Exported WAV: " + fs::path(state.exportLastOutPath).filename().string();
        }
        wasRendering = nowRendering;

        // Update window title (only when changed, always valid UTF-8 for macOS AppKit)
        std::string newWindowTitle;
        if (state.host.IsLoaded() && !state.host.GetLoadedFilePath().empty()) {
            CFamiTrackerDoc *doc = state.host.GetDocument();
            std::string rawName = doc->GetSongName()[0] ? doc->GetSongName() : doc->GetTitle().GetString();
            std::string safeName = SanitizeToUTF8(rawName.c_str());
            newWindowTitle = "FamiTracker v0.4.6 — " + safeName + " [" + ChipDisplayName(doc->GetExpansionChip()) + "]";
            if (state.host.IsPlaying()) newWindowTitle += " (Playing)";
        } else {
            newWindowTitle = "FamiTracker v0.4.6 — macOS";
        }
        if (newWindowTitle != lastWindowTitle) {
            SDL_SetWindowTitle(window, newWindowTitle.c_str());
            lastWindowTitle = newWindowTitle;
        }

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        // Main Menu Bar
        if (ImGui::BeginMainMenuBar()) {
            if (ImGui::BeginMenu("File")) {
                if (ImGui::MenuItem("Open .ftm...", "Cmd+O")) {
                    TriggerOpenDialog(window);
                }
                if (!state.demoSongs.empty() && ImGui::BeginMenu("Open Demo Song")) {
                    for (const auto &d : state.demoSongs) {
                        if (ImGui::MenuItem(d.name.c_str())) {
                            state.OpenFile(d.path);
                        }
                    }
                    ImGui::EndMenu();
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Export (WAV / NSF / NES / BIN / ASM / TXT)...", "Cmd+E", false, state.host.IsLoaded())) {
                    state.showExportModal = true;
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Close Module", nullptr, false, state.host.IsLoaded())) {
                    state.host.UnloadDocument();
                    state.statusText = "Closed module.";
                }
                if (ImGui::MenuItem("Quit", "Cmd+Q")) {
                    running = false;
                }
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("Tracker")) {
                bool loaded = state.host.IsLoaded();
                if (ImGui::MenuItem("Play / Pause", "Space", false, loaded)) {
                    if (state.host.IsPlaying()) state.host.Stop();
                    else state.host.Play(state.host.GetSelectedTrack(), false);
                }
                if (ImGui::MenuItem("Play from Start", "Return", false, loaded)) {
                    state.host.Play(state.host.GetSelectedTrack(), true);
                }
                if (ImGui::MenuItem("Repeat Pattern", "Shift+Return", false, loaded)) {
                    state.host.PlayRepeatPattern(state.host.GetSelectedTrack(), state.viewFrame);
                }
                if (ImGui::MenuItem("Stop", "Esc", false, loaded)) {
                    state.host.Stop();
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Unmute All Channels", nullptr, false, loaded)) {
                    state.host.GetView()->UnmuteAllChannels();
                }
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("View")) {
                ImGui::MenuItem("Follow Playback", nullptr, &state.followMode);
                ImGui::MenuItem("Hex Row Numbers", nullptr, &state.hexRows);
                ImGui::Separator();
                if (ImGui::BeginMenu("Pattern Color Scheme")) {
                    if (ImGui::MenuItem("Default (Classic Green)", nullptr, state.colorSchemeIdx == 0)) state.colorSchemeIdx = 0;
                    if (ImGui::MenuItem("Monochrome", nullptr, state.colorSchemeIdx == 1)) state.colorSchemeIdx = 1;
                    if (ImGui::MenuItem("Renoise (Warm Dark)", nullptr, state.colorSchemeIdx == 2)) state.colorSchemeIdx = 2;
                    ImGui::EndMenu();
                }
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("Help")) {
                if (ImGui::MenuItem("About FamiTracker macOS Port")) {
                    state.showAboutModal = true;
                }
                ImGui::EndMenu();
            }
            ImGui::EndMainMenuBar();
        }

        // Full-viewport workspace window
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGuiWindowFlags rootFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoBringToFrontOnFocus;
        ImGui::Begin("##Workspace", nullptr, rootFlags);

        CFamiTrackerDoc *doc = state.host.GetDocument();
        CSoundGen *sg = state.host.GetSoundGen();
        const bool loaded = state.host.IsLoaded() && !state.host.GetLoadedFilePath().empty();

        // Top Transport & Visualizer Bar
        ImGui::BeginChild("TopBar", ImVec2(0, 62), ImGuiChildFlags_Borders);
        {
            const bool playing = state.host.IsPlaying();
            ImGui::BeginDisabled(!loaded);
            if (!playing) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.48f, 0.28f, 1.0f));
                if (ImGui::Button("Play", ImVec2(64, 42))) {
                    state.host.Play(state.host.GetSelectedTrack(), true);
                }
                ImGui::PopStyleColor();
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.22f, 0.22f, 1.0f));
                if (ImGui::Button("Stop", ImVec2(64, 42))) {
                    state.host.Stop();
                }
                ImGui::PopStyleColor();
            }
            ImGui::SameLine();
            if (ImGui::Button("From\nCursor", ImVec2(60, 42))) {
                state.host.PlayFromCursor(state.host.GetSelectedTrack(), state.viewFrame, state.viewRow);
            }
            ImGui::SameLine();
            if (ImGui::Button("Loop\nPat", ImVec2(52, 42))) {
                state.host.PlayRepeatPattern(state.host.GetSelectedTrack(), state.viewFrame);
            }
            ImGui::SameLine();
            if (ImGui::Button("Export...", ImVec2(72, 42))) {
                state.showExportModal = true;
            }
            ImGui::EndDisabled();

            ImGui::SameLine(0, 14);
            ImGui::BeginGroup();
            if (loaded) {
                int track = state.host.GetSelectedTrack();
                int trackCount = static_cast<int>(doc->GetTrackCount());
                ImGui::SetNextItemWidth(210);
                CString curTrackTitle = doc->GetTrackTitle(track);
                char trackPreview[128];
                std::snprintf(trackPreview, sizeof(trackPreview), "#%d: %s", track + 1, curTrackTitle.GetString());
                if (ImGui::BeginCombo("##TrackSel", trackPreview)) {
                    for (int t = 0; t < trackCount; ++t) {
                        char tbuf[128];
                        std::snprintf(tbuf, sizeof(tbuf), "#%d: %s", t + 1, doc->GetTrackTitle(t).GetString());
                        if (ImGui::Selectable(tbuf, t == track)) {
                            state.host.SelectTrack(t);
                            state.viewFrame = 0;
                            state.viewRow = 0;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                ImGui::Checkbox("Follow", &state.followMode);

                // Second line of telemetry
                int curF = playing ? sg->GetPlayerFrame() : state.viewFrame;
                int curR = playing ? sg->GetPlayerRow() : state.viewRow;
                ImGui::TextColored(ImVec4(0.68f, 0.85f, 1.0f, 1.0f),
                                   "%s | %s %dHz | Frame %02X/%02X | Row %02X | Spd %u Tmp %u (%.1f BPM)",
                                   ChipDisplayName(doc->GetExpansionChip()),
                                   doc->GetMachine() == NTSC ? "NTSC" : "PAL",
                                   doc->GetFrameRate(),
                                   curF, doc->GetFrameCount(track),
                                   curR,
                                   doc->GetSongSpeed(track),
                                   doc->GetSongTempo(track),
                                   playing ? sg->GetTempo() : static_cast<float>(doc->GetSongTempo(track)));
            } else {
                if (ImGui::Button("Open .ftm File...", ImVec2(140, 22))) {
                    TriggerOpenDialog(window);
                }
                ImGui::TextDisabled("Drag & drop an .ftm file anywhere on this window, or pick a Demo Song below.");
            }
            ImGui::EndGroup();

            // Right-aligned live Audio Visualizer
            float visW = 240.0f;
            float availX = ImGui::GetWindowContentRegionMax().x;
            if (availX > visW + 460.0f) {
                ImGui::SameLine(availX - visW);
                DrawVisualizer(state, visW, 44.0f);
            }
        }
        ImGui::EndChild();

        // Main Body
        float statusBarH = 26.0f;
        float bodyH = ImGui::GetContentRegionAvail().y - statusBarH - 4.0f;

        if (!loaded) {
            // Welcome & Demo Song Browser
            ImGui::BeginChild("WelcomePane", ImVec2(0, bodyH), ImGuiChildFlags_Borders);
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "FamiTracker v0.4.6 — Native macOS Port (SDL3 + Dear ImGui)");
            ImGui::TextDisabled("Full NES 2A03 + VRC6 + VRC7 + FDS + MMC5 + N163 + S5B sound engine & NSF/NES/WAV/ASM/TXT exporter.");
            ImGui::Spacing();
            if (ImGui::Button("Open .ftm File...", ImVec2(180, 32))) {
                TriggerOpenDialog(window);
            }
            ImGui::Separator();
            ImGui::Spacing();

            if (!state.demoSongs.empty()) {
                ImGui::Text("Included Demo Songs (%zu) — click to load & play:", state.demoSongs.size());
                ImGui::Spacing();
                if (ImGui::BeginTable("DemoGrid", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
                    ImGui::TableSetupColumn("Chip", ImGuiTableColumnFlags_WidthFixed, 70.0f);
                    ImGui::TableSetupColumn("Demo Module", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 130.0f);
                    ImGui::TableHeadersRow();

                    for (size_t i = 0; i < state.demoSongs.size(); ++i) {
                        const auto &d = state.demoSongs[i];
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextColored(ImVec4(0.55f, 0.90f, 0.65f, 1.0f), "%s", d.category.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::TextUnformatted(d.name.c_str());
                        ImGui::TableSetColumnIndex(2);
                        ImGui::PushID(static_cast<int>(i));
                        if (ImGui::SmallButton("Load")) {
                            state.OpenFile(d.path);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Load & Play")) {
                            state.OpenFile(d.path);
                            state.host.Play(0, true);
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndChild();
        } else {
            // 3-column Tracker Layout: Left (Frames) | Center (Pattern Viewer) | Right (Inspector)
            float leftW = 240.0f;
            float rightW = 285.0f;
            float centerW = std::max(300.0f, ImGui::GetContentRegionAvail().x - leftW - rightW - 12.0f);

            // Left: Frame Order List
            ImGui::BeginChild("LeftPane", ImVec2(leftW, bodyH), ImGuiChildFlags_Borders);
            {
                const int track = state.host.GetSelectedTrack();
                const int numFrames = static_cast<int>(doc->GetFrameCount(track));
                const int numChannels = doc->GetChannelCount();
                const bool playing = state.host.IsPlaying();

                ImGui::Text("Frame Order (%d)", numFrames);
                ImGui::Separator();

                if (state.monoFont) ImGui::PushFont(state.monoFont);
                ImGui::BeginChild("FrameTableWrap", ImVec2(0, -76), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
                for (int f = 0; f < numFrames; ++f) {
                    bool isCurPlay = playing && (f == sg->GetPlayerFrame());
                    bool isSel = (f == state.viewFrame);

                    std::string rowStr;
                    char head[16];
                    std::snprintf(head, sizeof(head), "%02X: ", f);
                    rowStr += head;
                    for (int c = 0; c < numChannels; ++c) {
                        char pbuf[8];
                        std::snprintf(pbuf, sizeof(pbuf), "%02X ", doc->GetPatternAtFrame(track, f, c));
                        rowStr += pbuf;
                    }

                    if (isCurPlay) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.24f, 0.52f, 0.36f, 0.90f));
                    if (ImGui::Selectable(rowStr.c_str(), isSel || isCurPlay, ImGuiSelectableFlags_AllowDoubleClick)) {
                        state.viewFrame = f;
                        state.viewRow = 0;
                        state.host.GetView()->SetSelectedFrame(f);
                        state.host.GetView()->SetSelectedRow(0);
                        if (ImGui::IsMouseDoubleClicked(0)) {
                            state.host.PlayFromCursor(track, f, 0);
                        } else if (playing) {
                            sg->MoveToFrame(f);
                        }
                    }
                    if (isCurPlay) ImGui::PopStyleColor();
                }
                ImGui::EndChild();
                if (state.monoFont) ImGui::PopFont();

                ImGui::Separator();
                ImGui::TextWrapped("%s", doc->GetSongName());
                ImGui::TextDisabled("By: %s", doc->GetSongArtist()[0] ? doc->GetSongArtist() : "(Unknown)");
                if (doc->GetSongCopyright()[0]) {
                    ImGui::TextDisabled("(c) %s", doc->GetSongCopyright());
                }
            }
            ImGui::EndChild();

            ImGui::SameLine();

            // Center: Live Pattern Viewer
            ImGui::BeginChild("CenterPane", ImVec2(centerW, bodyH), ImGuiChildFlags_None);
            DrawPatternEditorView(state, doc);
            ImGui::EndChild();

            ImGui::SameLine();

            // Right: Instruments / DPCM Samples / Audio & Module Info
            ImGui::BeginChild("RightPane", ImVec2(rightW, bodyH), ImGuiChildFlags_Borders);
            if (ImGui::BeginTabBar("InspectorTabs")) {
                if (ImGui::BeginTabItem("Instruments")) {
                    DrawInstrumentInspector(state, doc);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Samples")) {
                    DrawSamplesInspector(state, doc);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Audio / Info")) {
                    DrawAudioAndInfoTab(state, doc);
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            ImGui::EndChild();
        }

        // Bottom Status Bar
        ImGui::BeginChild("StatusBar", ImVec2(0, statusBarH), ImGuiChildFlags_Borders);
        if (!state.lastError.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Error: %s", state.lastError.c_str());
        } else {
            ImGui::TextUnformatted(state.statusText.c_str());
        }
        ImGui::EndChild();

        // Modals
        DrawExportModal(state, window);

        if (state.showAboutModal) {
            ImGui::OpenPopup("About FamiTracker macOS");
        }
        if (ImGui::BeginPopupModal("About FamiTracker macOS", &state.showAboutModal, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("FamiTracker v0.4.6 — macOS Port");
            ImGui::Separator();
            ImGui::Text("Original FamiTracker (C) 2005-2015 Jonathan Liss (GPLv2)");
            ImGui::Text("macOS Port: SDL3 + Dear ImGui + Core FamiTracker C++ Engine");
            ImGui::Spacing();
            ImGui::Text("Supported Chips: 2A03, VRC6, VRC7, FDS, MMC5, N163, S5B");
            ImGui::Text("Supported Exports: WAV, NSF, NES, PRG, BIN/DMC, ASM, TXT");
            ImGui::Spacing();
            if (ImGui::Button("OK", ImVec2(90, 0))) {
                state.showAboutModal = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        ImGui::End(); // ##Workspace

        // Render
        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 18, 20, 26, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
    }

    state.host.Shutdown();

    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
