#pragma once

#include "stdafx.h"
#include "FamiTrackerTypes.h"
#include "PatternData.h"

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

class CFamiTrackerDoc;
class CSoundGen;
class CSettings;
class CChannelMap;
class CMIDI;
class CVisualizerWnd;

// Custom view messages (matching Source/FamiTrackerView.h)
enum {
    WM_USER_PLAYER = WM_USER,
    WM_USER_MIDI_EVENT,
    WM_USER_NOTE_EVENT
};

class CMIDI {
public:
    CMIDI() = default;
    ~CMIDI() = default;
    void WriteNote(unsigned char Channel, unsigned char Note, unsigned char Octave, unsigned char Velocity) {
        (void)Channel; (void)Note; (void)Octave; (void)Velocity;
    }
};

class CVisualizerWnd {
public:
    static constexpr size_t RING_CAPACITY = 4096;

    CVisualizerWnd();
    ~CVisualizerWnd() = default;

    void SetSampleRate(int SampleRate);
    void FlushSamples(short *Samples, int Count);
    void ReportAudioProblem();

    int GetSampleRate() const { return m_iSampleRate.load(); }
    bool HasAudioProblem() const { return m_bAudioProblem.load(); }
    void ClearAudioProblem() { m_bAudioProblem.store(false); }

    // Copies the most recent `outCount` samples in chronological order into `outBuf`
    size_t CopyRecentSamples(short *outBuf, size_t outCount) const;

private:
    mutable std::mutex m_mtx;
    std::array<short, RING_CAPACITY> m_ring{};
    size_t m_writePos = 0;
    size_t m_filled = 0;
    std::atomic<int> m_iSampleRate{44100};
    std::atomic<bool> m_bAudioProblem{false};
};

class CFamiTrackerView : public CView {
public:
    CFamiTrackerView();
    virtual ~CFamiTrackerView() = default;

    void SetDocument(CFamiTrackerDoc *pDoc) { m_pDoc = pDoc; }
    CFamiTrackerDoc *GetDocument() const { return m_pDoc; }

    int GetSelectedFrame() const { return m_iSelectedFrame.load(); }
    int GetSelectedRow() const { return m_iSelectedRow.load(); }
    int GetSelectedChannel() const { return m_iSelectedChannel.load(); }

    void SetSelectedFrame(int frame) { m_iSelectedFrame.store(frame); }
    void SetSelectedRow(int row) { m_iSelectedRow.store(row); }
    void SetSelectedChannel(int chan) { m_iSelectedChannel.store(chan); }

    bool IsChannelMuted(int Channel) const;
    void SetChannelMuted(int Channel, bool muted);
    void ToggleChannelMuted(int Channel);
    void SoloChannel(int Channel, int totalChannels);
    void UnmuteAllChannels();

    void MakeSilent();
    void PlayerTick();
    bool PlayerGetNote(int Track, int Frame, int Channel, int Row, stChanNote &NoteData);
    int GetAutoArpeggio(int Channel) const { (void)Channel; return 0; }

    virtual BOOL PostMessage(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) override;

    int GetLastNoteForChannel(int Channel) const;

private:
    CFamiTrackerDoc *m_pDoc = nullptr;
    std::atomic<int> m_iSelectedFrame{0};
    std::atomic<int> m_iSelectedRow{0};
    std::atomic<int> m_iSelectedChannel{0};
    std::array<std::atomic<bool>, MAX_CHANNELS> m_bMuted{};
    std::array<std::atomic<int>, MAX_CHANNELS> m_iLastNote{};
};

class CMainFrame : public CFrameWnd {
public:
    CMainFrame() = default;
    virtual ~CMainFrame() = default;

    int GetSelectedInstrument() const { return m_iSelectedInstrument; }
    void SetSelectedInstrument(int inst) { m_iSelectedInstrument = inst; }

    int GetSelectedTrack() const { return m_iSelectedTrack; }
    void SetSelectedTrack(int track) { m_iSelectedTrack = track; }

private:
    int m_iSelectedInstrument = 0;
    int m_iSelectedTrack = 0;
};

// High-level macOS engine host controller for CLI & GUI
class FamiTrackerHost {
public:
    FamiTrackerHost();
    ~FamiTrackerHost();

    bool Initialize(bool headlessAudio = false);
    void Shutdown();

    bool LoadFTM(const std::string &path, std::string *outError = nullptr);
    void UnloadDocument();
    bool IsLoaded() const;

    void Play(int track = -1, bool fromStart = true);
    void PlayFromCursor(int track, int frame, int row);
    void PlayRepeatPattern(int track, int frame);
    void Stop();
    bool IsPlaying() const;

    void SelectTrack(int track);
    int GetSelectedTrack() const;

    // Export functions (return true on success; compiler/export logs written to outLog)
    bool ExportWAV(const std::string &outPath, int track, int loops, int timeLimitSeconds, std::string *outLog = nullptr);
    bool ExportNSF(const std::string &outPath, int machineType = -1, std::string *outLog = nullptr);
    bool ExportNES(const std::string &outPath, bool enablePAL = false, std::string *outLog = nullptr);
    bool ExportBIN(const std::string &binPath, const std::string &dpcmPath, std::string *outLog = nullptr);
    bool ExportPRG(const std::string &outPath, bool enablePAL = false, std::string *outLog = nullptr);
    bool ExportASM(const std::string &outPath, std::string *outLog = nullptr);
    bool ExportTXT(const std::string &outPath, std::string *outLog = nullptr);

    // Async WAV render for GUI progress bar
    bool StartAsyncWAVExport(const std::string &outPath, int track, bool useTimeLimit, int param, std::string *outError = nullptr);
    bool IsRenderingWAV() const;
    void StopAsyncWAVExport();

    CFamiTrackerDoc *GetDocument() const { return m_pDoc; }
    CSoundGen *GetSoundGen() const;
    CFamiTrackerView *GetView() const { return m_pView; }
    CMainFrame *GetMainFrame() const { return m_pMainFrame; }
    CVisualizerWnd *GetVisualizer() const { return m_pVisualizer; }

    std::string GetLoadedFilePath() const { return m_loadedPath; }

private:
    bool m_initialized = false;
    CFamiTrackerDoc *m_pDoc = nullptr;
    CFamiTrackerView *m_pView = nullptr;
    CMainFrame *m_pMainFrame = nullptr;
    CVisualizerWnd *m_pVisualizer = nullptr;
    std::string m_loadedPath;
};
