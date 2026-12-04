#include "stdafx.h"
#include "FamiTracker.h"
#include "FamiTrackerDoc.h"
#include "FamiTrackerView.h"
#include "MainFrm.h"
#include "VisualizerWnd.h"
#include "SoundGen.h"
#include "Settings.h"
#include "ChannelMap.h"
#include "MIDI.h"
#include "Compiler.h"
#include "TextExporter.h"
#include "DirectSound.h"
#include "TrackerChannel.h"
#include "PlatformHost.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <sstream>
#include <thread>

// Global application instance expected by FamiTracker core
CFamiTrackerApp theApp;

CString MakeIntString(int val, LPCTSTR format) {
    CString str;
    str.Format(format, val);
    return str;
}

CString MakeFloatString(float val, LPCTSTR format) {
    CString str;
    str.Format(format, val);
    return str;
}

CWinApp *AfxGetApp() {
    return &theApp;
}

CWnd *AfxGetMainWnd() {
    return theApp.m_pMainWnd;
}

// ============================================================================
// CVisualizerWnd
// ============================================================================
CVisualizerWnd::CVisualizerWnd() = default;

void CVisualizerWnd::SetSampleRate(int SampleRate) {
    if (SampleRate > 0)
        m_iSampleRate.store(SampleRate);
}

void CVisualizerWnd::FlushSamples(short *Samples, int Count) {
    if (!Samples || Count <= 0)
        return;
    std::lock_guard<std::mutex> lock(m_mtx);
    for (int i = 0; i < Count; ++i) {
        m_ring[m_writePos] = Samples[i];
        m_writePos = (m_writePos + 1) % RING_CAPACITY;
    }
    m_filled = std::min(RING_CAPACITY, m_filled + static_cast<size_t>(Count));
}

void CVisualizerWnd::ReportAudioProblem() {
    m_bAudioProblem.store(true);
}

size_t CVisualizerWnd::CopyRecentSamples(short *outBuf, size_t outCount) const {
    if (!outBuf || outCount == 0)
        return 0;
    std::lock_guard<std::mutex> lock(m_mtx);
    size_t n = std::min(outCount, m_filled);
    if (n == 0)
        return 0;
    size_t start = (m_writePos + RING_CAPACITY - n) % RING_CAPACITY;
    for (size_t i = 0; i < n; ++i) {
        outBuf[i] = m_ring[(start + i) % RING_CAPACITY];
    }
    return n;
}

// ============================================================================
// CFamiTrackerView
// ============================================================================
CFamiTrackerView::CFamiTrackerView() {
    for (auto &m : m_bMuted) m.store(false);
    for (auto &n : m_iLastNote) n.store(0);
}

bool CFamiTrackerView::IsChannelMuted(int Channel) const {
    if (Channel < 0 || Channel >= MAX_CHANNELS)
        return false;
    return m_bMuted[Channel].load();
}

void CFamiTrackerView::SetChannelMuted(int Channel, bool muted) {
    if (Channel < 0 || Channel >= MAX_CHANNELS)
        return;
    m_bMuted[Channel].store(muted);
}

void CFamiTrackerView::ToggleChannelMuted(int Channel) {
    if (Channel < 0 || Channel >= MAX_CHANNELS)
        return;
    m_bMuted[Channel].store(!m_bMuted[Channel].load());
}

void CFamiTrackerView::SoloChannel(int Channel, int totalChannels) {
    if (Channel < 0 || Channel >= totalChannels)
        return;
    bool alreadySolo = !IsChannelMuted(Channel);
    if (alreadySolo) {
        for (int i = 0; i < totalChannels; ++i) {
            if (i != Channel && !IsChannelMuted(i)) {
                alreadySolo = false;
                break;
            }
        }
    }
    if (alreadySolo) {
        UnmuteAllChannels();
    } else {
        for (int i = 0; i < totalChannels; ++i) {
            SetChannelMuted(i, i != Channel);
        }
    }
}

void CFamiTrackerView::UnmuteAllChannels() {
    for (auto &m : m_bMuted) m.store(false);
}

void CFamiTrackerView::MakeSilent() {
    for (auto &n : m_iLastNote) n.store(0);
}

void CFamiTrackerView::PlayerTick() {
    // Auto-arpeggio for live MIDI input (unused in player mode)
}

bool CFamiTrackerView::PlayerGetNote(int Track, int Frame, int Channel, int Row, stChanNote &NoteData) {
    if (!m_pDoc)
        return false;

    bool ValidCommand = false;
    m_pDoc->GetNoteData(Track, Frame, Channel, Row, &NoteData);

    if (!IsChannelMuted(Channel)) {
        ValidCommand = true;
    } else {
        // Control effects still pass through even when channel is muted
        const int PASS_EFFECTS[] = { EF_HALT, EF_JUMP, EF_SPEED, EF_SKIP };
        int Columns = m_pDoc->GetEffColumns(Track, Channel) + 1;

        NoteData.Note = HALT;
        NoteData.Octave = 0;
        NoteData.Instrument = 0;

        for (int j = 0; j < Columns; ++j) {
            bool Clear = true;
            for (int k = 0; k < 4; ++k) {
                if (NoteData.EffNumber[j] == PASS_EFFECTS[k]) {
                    ValidCommand = true;
                    Clear = false;
                }
            }
            if (Clear)
                NoteData.EffNumber[j] = EF_NONE;
        }
    }

    return ValidCommand;
}

BOOL CFamiTrackerView::PostMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_USER_NOTE_EVENT) {
        int ch = static_cast<int>(wParam);
        if (ch >= 0 && ch < MAX_CHANNELS) {
            m_iLastNote[ch].store(static_cast<int>(lParam));
        }
    }
    return TRUE;
}

int CFamiTrackerView::GetLastNoteForChannel(int Channel) const {
    if (Channel < 0 || Channel >= MAX_CHANNELS)
        return 0;
    return m_iLastNote[Channel].load();
}

// ============================================================================
// CFamiTrackerApp (macOS minimal implementation)
// ============================================================================
BEGIN_MESSAGE_MAP(CFamiTrackerApp, CWinApp)
END_MESSAGE_MAP()

CFamiTrackerApp::CFamiTrackerApp()
    : m_pMIDI(nullptr),
      m_pAccel(nullptr),
      m_pSoundGenerator(nullptr),
      m_pSettings(nullptr),
      m_pChannelMap(nullptr),
      m_customExporters(nullptr),
      m_pInstanceMutex(nullptr),
      m_hWndMapFile(nullptr),
      m_bThemeActive(false)
#ifdef SUPPORT_TRANSLATIONS
      , m_hInstResDLL(nullptr)
#endif
{}

BOOL CFamiTrackerApp::InitInstance() {
    m_nThreadID = GetCurrentThreadId();
    m_hThread = GetCurrentThread();

    if (!m_pSettings) {
        m_pSettings = CSettings::GetObject();
        m_pSettings->DefaultSettings();
    }
    if (!m_pChannelMap) {
        m_pChannelMap = new CChannelMap();
    }
    if (!m_pMIDI) {
        m_pMIDI = new CMIDI();
    }
    if (!m_pSoundGenerator) {
        m_pSoundGenerator = static_cast<CSoundGen *>(
            AfxBeginThread(RUNTIME_CLASS(CSoundGen), THREAD_PRIORITY_HIGHEST, 0, CREATE_SUSPENDED));
    }
    return TRUE;
}

int CFamiTrackerApp::ExitInstance() {
    ShutDownSynth();
    SAFE_RELEASE(m_pChannelMap);
    SAFE_RELEASE(m_pMIDI);
    return 0;
}

void CFamiTrackerApp::ShutDownSynth() {
    if (!m_pSoundGenerator)
        return;

    m_pSoundGenerator->StopPlayer();
    m_pSoundGenerator->WaitForStop();
    m_pSoundGenerator->Interrupt();

    if (m_pSoundGenerator->IsRunning()) {
        CEvent closeEvent(FALSE, FALSE);
        m_pSoundGenerator->PostThreadMessage(WM_USER_CLOSE_SOUND, reinterpret_cast<WPARAM>(&closeEvent), 0);
        closeEvent.Lock(2000);
    }

    CSoundGen *sg = m_pSoundGenerator;
    sg->StopAndJoin();
    delete sg;
    m_pSoundGenerator = nullptr;
}

void CFamiTrackerApp::RemoveSoundGenerator() {
    // Called from CSoundGen::ExitInstance(); owned & deleted by ShutDownSynth()
}

void CFamiTrackerApp::LoadSoundConfig() {
    if (m_pSoundGenerator)
        m_pSoundGenerator->LoadSettings();
}

void CFamiTrackerApp::ReloadColorScheme() {}
int CFamiTrackerApp::GetCPUUsage() const { return 0; }
bool CFamiTrackerApp::IsThemeActive() const { return false; }

void CFamiTrackerApp::ThreadDisplayMessage(LPCTSTR lpszText, UINT nType, UINT nIDHelp) {
    AfxMessageBox(lpszText, nType, nIDHelp);
}

void CFamiTrackerApp::ThreadDisplayMessage(UINT nIDPrompt, UINT nType, UINT nIDHelp) {
    AfxMessageBox(nIDPrompt, nType, nIDHelp);
}

void CFamiTrackerApp::StartPlayer(play_mode_t Mode) {
    if (!m_pSoundGenerator) return;
    int track = 0;
    if (auto *mf = dynamic_cast<CMainFrame *>(m_pMainWnd)) {
        track = mf->GetSelectedTrack();
    }
    m_pSoundGenerator->StartPlayer(Mode, track);
}

void CFamiTrackerApp::StopPlayer() {
    if (m_pSoundGenerator)
        m_pSoundGenerator->StopPlayer();
}

void CFamiTrackerApp::StopPlayerAndWait() {
    if (m_pSoundGenerator) {
        m_pSoundGenerator->StopPlayer();
        m_pSoundGenerator->WaitForStop();
    }
}

void CFamiTrackerApp::TogglePlayer() {
    if (IsPlaying()) StopPlayer();
    else StartPlayer(MODE_PLAY_START);
}

bool CFamiTrackerApp::IsPlaying() const {
    return m_pSoundGenerator ? m_pSoundGenerator->IsPlaying() : false;
}

void CFamiTrackerApp::ResetPlayer() {
    if (!m_pSoundGenerator) return;
    int track = 0;
    if (auto *mf = dynamic_cast<CMainFrame *>(m_pMainWnd)) {
        track = mf->GetSelectedTrack();
    }
    m_pSoundGenerator->ResetPlayer(track);
}

void CFamiTrackerApp::SilentEverything() {
    if (m_pSoundGenerator)
        m_pSoundGenerator->SilentAll();
}

void CFamiTrackerApp::WaitUntilStopped() const {
    if (m_pSoundGenerator)
        m_pSoundGenerator->WaitForStop();
}

CCustomExporters *CFamiTrackerApp::GetCustomExporters() const {
    return m_customExporters;
}

BOOL CFamiTrackerApp::PreTranslateMessage(MSG *pMsg) {
    (void)pMsg;
    return FALSE;
}

void CFamiTrackerApp::OnAppAbout() {}
void CFamiTrackerApp::OnFileOpen() {}
void CFamiTrackerApp::OnTestExport() {}

// ============================================================================
// CCompilerLog collector
// ============================================================================
namespace {
class StringCompilerLog : public CCompilerLog {
public:
    explicit StringCompilerLog(std::string &target) : m_log(target) {}
    virtual void WriteLog(LPCTSTR text) override {
        if (text) {
            std::string s(text);
            // Strip CR for clean UNIX newlines
            s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
            m_log += s;
        }
    }
    virtual void Clear() override {
        m_log.clear();
    }

private:
    std::string &m_log;
};
} // namespace

// ============================================================================
// FamiTrackerHost
// ============================================================================
FamiTrackerHost::FamiTrackerHost() = default;

FamiTrackerHost::~FamiTrackerHost() {
    Shutdown();
}

bool FamiTrackerHost::Initialize(bool headlessAudio) {
    if (m_initialized)
        return true;

    DirectSoundSetHeadlessMode(headlessAudio);

    theApp.InitInstance();

    m_pMainFrame = new CMainFrame();
    m_pView = new CFamiTrackerView();
    m_pVisualizer = new CVisualizerWnd();
    m_pDoc = static_cast<CFamiTrackerDoc *>(CFamiTrackerDoc::CreateObject());

    theApp.m_pMainWnd = m_pMainFrame;
    m_pMainFrame->SetActiveDocument(m_pDoc);
    m_pView->SetDocument(m_pDoc);

    CSoundGen *sg = theApp.GetSoundGenerator();
    sg->AssignDocument(m_pDoc);
    sg->AssignView(m_pView);
    sg->SetVisualizerWindow(m_pVisualizer);

    if (!sg->InitializeSound(nullptr)) {
        return false;
    }

    // Wait briefly for SoundGen thread to finish InitInstance
    for (int i = 0; i < 100 && !sg->IsRunning(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Initialize an empty default document
    m_pDoc->OnNewDocument();

    m_initialized = true;
    return true;
}

void FamiTrackerHost::Shutdown() {
    if (!m_initialized)
        return;

    Stop();
    if (CSoundGen *sg = theApp.GetSoundGenerator()) {
        sg->SetVisualizerWindow(nullptr);
        sg->RemoveDocument();
    }

    theApp.ExitInstance();

    theApp.m_pMainWnd = nullptr;
    SAFE_RELEASE(m_pDoc);
    SAFE_RELEASE(m_pView);
    SAFE_RELEASE(m_pVisualizer);
    SAFE_RELEASE(m_pMainFrame);

    m_initialized = false;
}

bool FamiTrackerHost::LoadFTM(const std::string &path, std::string *outError) {
    if (!m_initialized || !m_pDoc)
        return false;

    PlatformClearLastMessage();
    Stop();

    m_pView->UnmuteAllChannels();
    m_pView->SetSelectedFrame(0);
    m_pView->SetSelectedRow(0);
    m_pView->SetSelectedChannel(0);
    m_pMainFrame->SetSelectedTrack(0);
    m_pMainFrame->SetSelectedInstrument(0);

    BOOL ok = m_pDoc->OnOpenDocument(path.c_str());
    if (!ok || m_pDoc->HasLastLoadFailed()) {
        if (outError) {
            *outError = PlatformGetLastMessage();
            if (outError->empty()) *outError = "Failed to open FTM file: " + path;
        }
        return false;
    }

    m_pDoc->SetPathName(path.c_str(), FALSE);
    m_loadedPath = path;

    // Extract title from filename
    size_t slash = path.find_last_of("/\\");
    std::string fname = (slash == std::string::npos) ? path : path.substr(slash + 1);
    m_pDoc->SetTitle(fname.c_str());

    // Give SoundGen a moment to process WM_USER_SET_CHIP
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    return true;
}

void FamiTrackerHost::UnloadDocument() {
    if (!m_initialized || !m_pDoc) return;
    Stop();
    m_pDoc->OnNewDocument();
    m_loadedPath.clear();
}

bool FamiTrackerHost::IsLoaded() const {
    return m_pDoc && m_pDoc->IsFileLoaded();
}

void FamiTrackerHost::Play(int track, bool fromStart) {
    if (!m_initialized || !IsLoaded()) return;
    if (track < 0) track = m_pMainFrame->GetSelectedTrack();
    track = std::clamp(track, 0, static_cast<int>(m_pDoc->GetTrackCount()) - 1);
    m_pMainFrame->SetSelectedTrack(track);
    theApp.GetSoundGenerator()->StartPlayer(fromStart ? MODE_PLAY_START : MODE_PLAY, track);
}

void FamiTrackerHost::PlayFromCursor(int track, int frame, int row) {
    if (!m_initialized || !IsLoaded()) return;
    track = std::clamp(track, 0, static_cast<int>(m_pDoc->GetTrackCount()) - 1);
    m_pMainFrame->SetSelectedTrack(track);
    m_pView->SetSelectedFrame(frame);
    m_pView->SetSelectedRow(row);
    theApp.GetSoundGenerator()->StartPlayer(MODE_PLAY_CURSOR, track);
}

void FamiTrackerHost::PlayRepeatPattern(int track, int frame) {
    if (!m_initialized || !IsLoaded()) return;
    track = std::clamp(track, 0, static_cast<int>(m_pDoc->GetTrackCount()) - 1);
    m_pMainFrame->SetSelectedTrack(track);
    m_pView->SetSelectedFrame(frame);
    theApp.GetSoundGenerator()->StartPlayer(MODE_PLAY_REPEAT, track);
}

void FamiTrackerHost::Stop() {
    if (!m_initialized) return;
    theApp.StopPlayerAndWait();
}

bool FamiTrackerHost::IsPlaying() const {
    return m_initialized && theApp.IsPlaying();
}

void FamiTrackerHost::SelectTrack(int track) {
    if (!m_initialized || !m_pDoc) return;
    track = std::clamp(track, 0, static_cast<int>(m_pDoc->GetTrackCount()) - 1);
    m_pMainFrame->SetSelectedTrack(track);
    m_pView->SetSelectedFrame(0);
    m_pView->SetSelectedRow(0);
    theApp.GetSoundGenerator()->ResetPlayer(track);
}

int FamiTrackerHost::GetSelectedTrack() const {
    return m_pMainFrame ? m_pMainFrame->GetSelectedTrack() : 0;
}

CSoundGen *FamiTrackerHost::GetSoundGen() const {
    return theApp.GetSoundGenerator();
}

bool FamiTrackerHost::ExportWAV(const std::string &outPath, int track, int loops, int timeLimitSeconds, std::string *outLog) {
    if (!m_initialized || !IsLoaded()) return false;
    Stop();

    bool useTime = (timeLimitSeconds > 0);
    int param = useTime ? timeLimitSeconds : std::max(1, loops);
    std::string err;
    if (!StartAsyncWAVExport(outPath, track, useTime, param, &err)) {
        if (outLog) *outLog = err;
        return false;
    }

    CSoundGen *sg = theApp.GetSoundGenerator();
    // Wait until rendering starts
    for (int i = 0; i < 200 && !sg->IsRendering(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    // Wait until rendering finishes
    while (sg->IsRendering()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    if (outLog) *outLog = "WAV export completed: " + outPath + "\n";
    return true;
}

bool FamiTrackerHost::StartAsyncWAVExport(const std::string &outPath, int track, bool useTimeLimit, int param, std::string *outError) {
    if (!m_initialized || !IsLoaded()) return false;
    Stop();
    PlatformClearLastMessage();

    CSoundGen *sg = theApp.GetSoundGenerator();
    // Ensure SoundGen isn't sleeping inside WaitForSyncEvent
    sg->Interrupt();

    std::vector<char> pathBuf(outPath.begin(), outPath.end());
    pathBuf.push_back('\0');
    bool ok = sg->RenderToFile(pathBuf.data(),
                               useTimeLimit ? SONG_TIME_LIMIT : SONG_LOOP_LIMIT,
                               param,
                               track);
    if (!ok && outError) {
        *outError = PlatformGetLastMessage();
        if (outError->empty()) *outError = "Failed to open output WAV file: " + outPath;
    }
    return ok;
}

bool FamiTrackerHost::IsRenderingWAV() const {
    CSoundGen *sg = theApp.GetSoundGenerator();
    return sg && sg->IsRendering();
}

void FamiTrackerHost::StopAsyncWAVExport() {
    if (CSoundGen *sg = theApp.GetSoundGenerator()) {
        if (sg->IsRendering()) {
            sg->PostThreadMessage(WM_USER_STOP_RENDER, 0, 0);
        }
    }
}

bool FamiTrackerHost::ExportNSF(const std::string &outPath, int machineType, std::string *outLog) {
    if (!m_initialized || !IsLoaded()) return false;
    if (machineType < 0) machineType = m_pDoc->GetMachine();
    std::string logBuf;
    {
        CCompiler compiler(m_pDoc, new StringCompilerLog(logBuf));
        compiler.ExportNSF(outPath.c_str(), machineType);
    }
    if (outLog) *outLog = logBuf;
    FILE *f = std::fopen(outPath.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool FamiTrackerHost::ExportNES(const std::string &outPath, bool enablePAL, std::string *outLog) {
    if (!m_initialized || !IsLoaded()) return false;
    std::string logBuf;
    {
        CCompiler compiler(m_pDoc, new StringCompilerLog(logBuf));
        compiler.ExportNES(outPath.c_str(), enablePAL);
    }
    if (outLog) *outLog = logBuf;
    FILE *f = std::fopen(outPath.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool FamiTrackerHost::ExportBIN(const std::string &binPath, const std::string &dpcmPath, std::string *outLog) {
    if (!m_initialized || !IsLoaded()) return false;
    std::string logBuf;
    {
        CCompiler compiler(m_pDoc, new StringCompilerLog(logBuf));
        compiler.ExportBIN(binPath.c_str(), dpcmPath.c_str());
    }
    if (outLog) *outLog = logBuf;
    FILE *f = std::fopen(binPath.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool FamiTrackerHost::ExportPRG(const std::string &outPath, bool enablePAL, std::string *outLog) {
    if (!m_initialized || !IsLoaded()) return false;
    std::string logBuf;
    {
        CCompiler compiler(m_pDoc, new StringCompilerLog(logBuf));
        compiler.ExportPRG(outPath.c_str(), enablePAL);
    }
    if (outLog) *outLog = logBuf;
    FILE *f = std::fopen(outPath.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool FamiTrackerHost::ExportASM(const std::string &outPath, std::string *outLog) {
    if (!m_initialized || !IsLoaded()) return false;
    std::string logBuf;
    {
        CCompiler compiler(m_pDoc, new StringCompilerLog(logBuf));
        compiler.ExportASM(outPath.c_str());
    }
    if (outLog) *outLog = logBuf;
    FILE *f = std::fopen(outPath.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool FamiTrackerHost::ExportTXT(const std::string &outPath, std::string *outLog) {
    if (!m_initialized || !IsLoaded()) return false;
    CTextExport exporter;
    CString err = exporter.ExportFile(outPath.c_str(), m_pDoc);
    if (!err.IsEmpty()) {
        if (outLog) *outLog = err.StdString();
        return false;
    }
    if (outLog) *outLog = "Text export completed: " + outPath + "\n";
    return true;
}
