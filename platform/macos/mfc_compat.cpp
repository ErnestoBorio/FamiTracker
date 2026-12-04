#include "mfc_compat.h"
#include "resource.h"

#include <chrono>
#include <cstdio>
#include <pthread.h>
#include <unistd.h>

// ============================================================================
// Runtime Class definitions
// ============================================================================
const CRuntimeClass CObject::classCObject = { "CObject", nullptr, nullptr };
IMPLEMENT_DYNAMIC(CSyncObject, CObject)
IMPLEMENT_DYNAMIC(CCriticalSection, CSyncObject)
IMPLEMENT_DYNAMIC(CMutex, CCriticalSection)
IMPLEMENT_DYNAMIC(CEvent, CSyncObject)
IMPLEMENT_DYNCREATE(CWinThread, CObject)
IMPLEMENT_DYNAMIC(CWnd, CObject)
IMPLEMENT_DYNAMIC(CFrameWnd, CWnd)
IMPLEMENT_DYNAMIC(CView, CWnd)
IMPLEMENT_DYNAMIC(CDocument, CObject)
IMPLEMENT_DYNAMIC(CWinApp, CWinThread)

// ============================================================================
// CString formatting & resource loading
// ============================================================================
void CString::FormatV(const char *fmt, va_list args) {
    if (!fmt) {
        str_.clear();
        return;
    }
    va_list copy;
    va_copy(copy, args);
    int len = std::vsnprintf(nullptr, 0, fmt, copy);
    va_end(copy);
    if (len < 0) {
        str_.clear();
        return;
    }
    std::string buf(static_cast<size_t>(len), '\0');
    if (len > 0) {
        std::vsnprintf(&buf[0], static_cast<size_t>(len) + 1, fmt, args);
    }
    str_ = std::move(buf);
}

void CString::FormatRaw(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    FormatV(fmt, args);
    va_end(args);
}

void CString::AppendFormatV(const char *fmt, va_list args) {
    CString tmp;
    tmp.FormatV(fmt, args);
    str_ += tmp.str_;
}

void CString::AppendFormatRaw(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    AppendFormatV(fmt, args);
    va_end(args);
}

BOOL CString::LoadString(UINT nID) {
    *this = AfxLoadString(nID);
    return !IsEmpty() ? TRUE : FALSE;
}

// ============================================================================
// Resource string lookup table (core engine messages from FamiTracker.rc)
// ============================================================================
CString AfxLoadString(UINT nID) {
    switch (nID) {
        case IDS_FILE_LOAD_ERROR:           return "Could not load file.";
        case IDS_FILE_VALID_ERROR:          return "File is not a valid FamiTracker module.";
        case IDS_FILE_VERSION_ERROR:        return "Unsupported FamiTracker file version.";
        case IDS_FILE_VERSION_TOO_NEW:      return "This file was created with a newer version of FamiTracker.";
        case IDS_FILE_SAVED:                return "File saved.";
        case IDS_FILE_OPEN_ERROR:           return "Could not open file.";
        case IDS_DSOUND_ERROR:              return "Could not initialize audio device.";
        case IDS_DSOUND_BUFFER_ERROR:       return "Could not create audio output stream.";
        case IDS_INST_LIMIT:                return "Maximum number of instruments reached.";
        case IDS_INSTRUMENT_FILE_FAIL:      return "File is not a valid FamiTracker instrument.";
        case IDS_INST_VERSION_UNSUPPORTED:  return "Unsupported instrument file version.";
        case IDS_INST_FILE_ERROR:           return "Error reading instrument file.";
        case IDS_IMPORT_INSTRUMENT_COUNT:   return "Too many instruments to import.";
        case IDS_IMPORT_SAMPLE_SLOTS:       return "Not enough DPCM sample slots to import all samples.";
        case IDS_DPCM_SPACE_FORMAT:         return "DPCM space: %1 / %2 kB";
        case IDS_SAVE_FILE_ERROR:           return "Could not save file: %1";
        case IDS_OPEN_FILE_ERROR:           return "Could not open file: %1";
        case IDS_LOADING_FILE:              return "Loading file...";
        case IDS_LOADING_DONE:              return "File loaded.";
        case IDS_OUT_OF_SAMPLEMEM_FORMAT:   return "Out of DPCM sample memory (max %d kB).";
        case IDS_OUT_OF_SLOTS:              return "No free DPCM sample slots available.";
        default: {
            CString s;
            s.Format("Message #%u", nID);
            return s;
        }
    }
}

void AfxFormatString1(CString &rString, UINT nIDS, LPCTSTR lpsz1) {
    rString = AfxLoadString(nIDS);
    if (rString.Find("%1") != -1) {
        rString.Replace("%1", lpsz1 ? lpsz1 : "");
    } else if (lpsz1 && *lpsz1) {
        rString += " ";
        rString += lpsz1;
    }
}

void AfxFormatString2(CString &rString, UINT nIDS, LPCTSTR lpsz1, LPCTSTR lpsz2) {
    rString = AfxLoadString(nIDS);
    rString.Replace("%1", lpsz1 ? lpsz1 : "");
    rString.Replace("%2", lpsz2 ? lpsz2 : "");
}

// ============================================================================
// CFile & CStdioFile
// ============================================================================
BOOL CFile::Open(LPCTSTR lpszFileName, UINT nOpenFlags, CFileException *pError) {
    Close();
    if (!lpszFileName || !*lpszFileName) {
        if (pError) {
            pError->m_lOsError = EINVAL;
            pError->m_strFileName = "";
        }
        return FALSE;
    }

    const bool isWrite = (nOpenFlags & modeWrite) != 0;
    const bool isReadWrite = (nOpenFlags & modeReadWrite) != 0;
    const bool isCreate = (nOpenFlags & modeCreate) != 0;
    const bool isNoTrunc = (nOpenFlags & modeNoTruncate) != 0;

    const char *mode = "rb";
    if (isReadWrite) {
        if (isCreate && !isNoTrunc) mode = "w+b";
        else mode = "r+b";
    } else if (isWrite || isCreate) {
        if (isCreate && isNoTrunc) mode = "a+b";
        else mode = "wb";
    } else {
        mode = "rb";
    }

    m_hFile = std::fopen(lpszFileName, mode);
    if (!m_hFile) {
        if (pError) {
            pError->m_lOsError = errno;
            pError->m_strFileName = lpszFileName;
        }
        return FALSE;
    }

    m_strFilePath = lpszFileName;
    return TRUE;
}

void CFile::Close() {
    if (m_hFile != hFileNull) {
        std::fclose(m_hFile);
        m_hFile = hFileNull;
    }
}

UINT CFile::Read(void *lpBuf, UINT nCount) {
    if (!m_hFile || !lpBuf || nCount == 0) return 0;
    return static_cast<UINT>(std::fread(lpBuf, 1, nCount, m_hFile));
}

void CFile::Write(const void *lpBuf, UINT nCount) {
    if (!m_hFile || !lpBuf || nCount == 0) return;
    std::fwrite(lpBuf, 1, nCount, m_hFile);
}

ULONGLONG CFile::Seek(LONGLONG lOff, UINT nFrom) {
    if (!m_hFile) return 0;
    int origin = SEEK_SET;
    if (nFrom == current) origin = SEEK_CUR;
    else if (nFrom == end) origin = SEEK_END;
    fseeko(m_hFile, static_cast<off_t>(lOff), origin);
    off_t pos = ftello(m_hFile);
    return pos >= 0 ? static_cast<ULONGLONG>(pos) : 0;
}

ULONGLONG CFile::GetPosition() const {
    if (!m_hFile) return 0;
    off_t pos = ftello(m_hFile);
    return pos >= 0 ? static_cast<ULONGLONG>(pos) : 0;
}

ULONGLONG CFile::GetLength() const {
    if (!m_hFile) return 0;
    off_t cur = ftello(m_hFile);
    fseeko(m_hFile, 0, SEEK_END);
    off_t len = ftello(m_hFile);
    fseeko(m_hFile, cur, SEEK_SET);
    return len >= 0 ? static_cast<ULONGLONG>(len) : 0;
}

void CFile::Flush() {
    if (m_hFile) std::fflush(m_hFile);
}

CString CFile::GetFileName() const {
    int slash = m_strFilePath.ReverseFind('/');
    int bslash = m_strFilePath.ReverseFind('\\');
    int sep = std::max(slash, bslash);
    if (sep >= 0) return m_strFilePath.Mid(sep + 1);
    return m_strFilePath;
}

void CFile::Rename(LPCTSTR lpszOldName, LPCTSTR lpszNewName) {
    if (lpszOldName && lpszNewName) {
        std::rename(lpszOldName, lpszNewName);
    }
}

void CFile::Remove(LPCTSTR lpszFileName) {
    if (lpszFileName) {
        std::remove(lpszFileName);
    }
}

void CStdioFile::WriteString(LPCTSTR lpsz) {
    if (!m_hFile || !lpsz) return;
    std::fputs(lpsz, m_hFile);
}

BOOL CStdioFile::ReadString(CString &rString) {
    rString.Empty();
    if (!m_hFile) return FALSE;

    std::string line;
    int ch = std::fgetc(m_hFile);
    if (ch == EOF) return FALSE;

    while (ch != EOF) {
        if (ch == '\n') break;
        if (ch != '\r') line.push_back(static_cast<char>(ch));
        ch = std::fgetc(m_hFile);
    }
    rString = line;
    return TRUE;
}

// ============================================================================
// Events & Threading helpers
// ============================================================================
BOOL CEvent::Lock(DWORD dwTimeout) {
    std::unique_lock<std::mutex> lock(ev_.mtx);
    auto pred = [&]() { return ev_.signaled; };
    if (dwTimeout == INFINITE) {
        ev_.cv.wait(lock, pred);
    } else {
        if (!ev_.cv.wait_for(lock, std::chrono::milliseconds(dwTimeout), pred))
            return FALSE;
    }
    if (!ev_.manualReset)
        ev_.signaled = false;
    return TRUE;
}

HANDLE CreateEvent(void *lpEventAttributes, BOOL bManualReset, BOOL bInitialState, LPCTSTR lpName) {
    (void)lpEventAttributes;
    (void)lpName;
    auto *ev = new WinEvent();
    ev->manualReset = (bManualReset != FALSE);
    ev->signaled = (bInitialState != FALSE);
    return static_cast<HANDLE>(ev);
}

BOOL SetEvent(HANDLE hEvent) {
    if (!hEvent) return FALSE;
    auto *ev = static_cast<WinEvent *>(hEvent);
    std::lock_guard<std::mutex> lock(ev->mtx);
    ev->signaled = true;
    if (ev->manualReset) ev->cv.notify_all();
    else ev->cv.notify_one();
    return TRUE;
}

BOOL ResetEvent(HANDLE hEvent) {
    if (!hEvent) return FALSE;
    auto *ev = static_cast<WinEvent *>(hEvent);
    std::lock_guard<std::mutex> lock(ev->mtx);
    ev->signaled = false;
    return TRUE;
}

BOOL CloseHandle(HANDLE hObject) {
    if (!hObject) return FALSE;
    delete static_cast<WinEvent *>(hObject);
    return TRUE;
}

DWORD WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds) {
    if (!hHandle) return WAIT_TIMEOUT;
    auto *ev = static_cast<WinEvent *>(hHandle);
    std::unique_lock<std::mutex> lock(ev->mtx);
    auto pred = [&]() { return ev->signaled; };
    if (dwMilliseconds == INFINITE) {
        ev->cv.wait(lock, pred);
    } else {
        if (!ev->cv.wait_for(lock, std::chrono::milliseconds(dwMilliseconds), pred))
            return WAIT_TIMEOUT;
    }
    if (!ev->manualReset)
        ev->signaled = false;
    return WAIT_OBJECT_0;
}

void Sleep(DWORD dwMilliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(dwMilliseconds));
}

DWORD GetCurrentThreadId() {
    uint64_t tid = 0;
    pthread_threadid_np(nullptr, &tid);
    return static_cast<DWORD>(tid & 0xFFFFFFFFu);
}

HANDLE GetCurrentThread() {
    return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(GetCurrentThreadId()));
}

DWORD GetTickCount() {
    static const auto start = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    return static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count());
}

BOOL CopyFile(LPCTSTR lpExistingFileName, LPCTSTR lpNewFileName, BOOL bFailIfExists) {
    if (!lpExistingFileName || !lpNewFileName) return FALSE;
    if (bFailIfExists && access(lpNewFileName, F_OK) == 0) return FALSE;
    FILE *src = std::fopen(lpExistingFileName, "rb");
    if (!src) return FALSE;
    FILE *dst = std::fopen(lpNewFileName, "wb");
    if (!dst) { std::fclose(src); return FALSE; }
    char buf[8192];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), src)) > 0) {
        std::fwrite(buf, 1, n, dst);
    }
    std::fclose(dst);
    std::fclose(src);
    return TRUE;
}

BOOL DeleteFile(LPCTSTR lpFileName) {
    if (!lpFileName) return FALSE;
    return (std::remove(lpFileName) == 0) ? TRUE : FALSE;
}

DWORD GetTempPath(DWORD nBufferLength, LPTSTR lpBuffer) {
    const char *tmp = std::getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp/";
    size_t len = std::strlen(tmp);
    if (lpBuffer && nBufferLength > 0) {
        std::snprintf(lpBuffer, nBufferLength, "%s", tmp);
    }
    return static_cast<DWORD>(len);
}

UINT GetTempFileName(LPCTSTR lpPathName, LPCTSTR lpPrefixString, UINT uUnique, LPTSTR lpTempFileName) {
    static std::atomic<unsigned int> counter{1};
    unsigned int id = uUnique ? uUnique : counter.fetch_add(1);
    std::string dir = lpPathName ? lpPathName : "/tmp";
    if (!dir.empty() && dir.back() != '/') dir.push_back('/');
    std::snprintf(lpTempFileName, MAX_PATH, "%s%s_%u_%u.tmp",
                  dir.c_str(), lpPrefixString ? lpPrefixString : "ft", static_cast<unsigned>(getpid()), id);
    return id;
}

BOOL MoveFileEx(LPCTSTR lpExistingFileName, LPCTSTR lpNewFileName, DWORD dwFlags) {
    (void)dwFlags;
    if (!lpExistingFileName || !lpNewFileName) return FALSE;
    if (std::rename(lpExistingFileName, lpNewFileName) == 0)
        return TRUE;
    // Cross-device fallback
    if (CopyFile(lpExistingFileName, lpNewFileName, FALSE)) {
        std::remove(lpExistingFileName);
        return TRUE;
    }
    return FALSE;
}

HANDLE CreateFile(LPCTSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, void *lpSecurityAttributes,
                  DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    (void)lpFileName; (void)dwDesiredAccess; (void)dwShareMode; (void)lpSecurityAttributes;
    (void)dwCreationDisposition; (void)dwFlagsAndAttributes; (void)hTemplateFile;
    return INVALID_HANDLE_VALUE;
}

BOOL GetFileTime(HANDLE hFile, FILETIME *lpCreationTime, FILETIME *lpLastAccessTime, FILETIME *lpLastWriteTime) {
    (void)hFile; (void)lpCreationTime; (void)lpLastAccessTime; (void)lpLastWriteTime;
    return FALSE;
}

BOOL SetFileTime(HANDLE hFile, const FILETIME *lpCreationTime, const FILETIME *lpLastAccessTime, const FILETIME *lpLastWriteTime) {
    (void)hFile; (void)lpCreationTime; (void)lpLastAccessTime; (void)lpLastWriteTime;
    return FALSE;
}

// ============================================================================
// CWinThread
// ============================================================================
CWinThread::CWinThread() = default;

CWinThread::~CWinThread() {
    StopAndJoin();
}

BOOL CWinThread::CreateThread(DWORD dwCreateFlags, UINT nStackSize, void *lpSecurityAttrs) {
    (void)nStackSize;
    (void)lpSecurityAttrs;

    quitRequested_.store(false);
    {
        std::lock_guard<std::mutex> lock(startMtx_);
        started_ = false;
        resumed_ = ((dwCreateFlags & CREATE_SUSPENDED) == 0);
    }

    thread_ = std::thread(&CWinThread::ThreadEntry, this);

    // Wait until the thread has recorded its thread ID
    std::unique_lock<std::mutex> lock(startMtx_);
    startCv_.wait(lock, [&]() { return started_; });
    return TRUE;
}

DWORD CWinThread::ResumeThread() {
    {
        std::lock_guard<std::mutex> lock(startMtx_);
        resumed_ = true;
    }
    startCv_.notify_all();
    return 1;
}

BOOL CWinThread::PostThreadMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_QUIT) {
        quitRequested_.store(true);
    }
    {
        std::lock_guard<std::mutex> lock(msgMtx_);
        msgQueue_.push_back({ message, wParam, lParam });
    }
    msgCv_.notify_one();
    return TRUE;
}

BOOL CWinThread::SetThreadPriority(int nPriority) {
    (void)nPriority;
    return TRUE;
}

void CWinThread::StopAndJoin() {
    if (thread_.joinable()) {
        // Ensure thread isn't stuck waiting to be resumed
        ResumeThread();
        PostThreadMessage(WM_QUIT, 0, 0);
        if (std::this_thread::get_id() != thread_.get_id()) {
            thread_.join();
        } else {
            thread_.detach();
        }
    }
    m_hThread = nullptr;
    m_nThreadID = 0;
}

void CWinThread::ThreadEntry() {
    m_nThreadID = GetCurrentThreadId();
    m_hThread = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(m_nThreadID));

    {
        std::unique_lock<std::mutex> lock(startMtx_);
        started_ = true;
        startCv_.notify_all();
        startCv_.wait(lock, [&]() { return resumed_; });
    }

    if (quitRequested_.load()) {
        return;
    }

    if (!InitInstance()) {
        ExitInstance();
        return;
    }

    LONG idleCount = 0;
    while (!quitRequested_.load()) {
        ThreadMsg item{};
        bool hasMsg = false;
        {
            std::lock_guard<std::mutex> lock(msgMtx_);
            if (!msgQueue_.empty()) {
                item = msgQueue_.front();
                msgQueue_.pop_front();
                hasMsg = true;
            }
        }

        if (hasMsg) {
            idleCount = 0;
            if (item.msg == WM_QUIT) {
                break;
            }
            DispatchThreadMessage(item.msg, item.wParam, item.lParam);
            continue;
        }

        if (!OnIdle(idleCount++)) {
            std::unique_lock<std::mutex> lock(msgMtx_);
            msgCv_.wait_for(lock, std::chrono::milliseconds(5), [&]() {
                return !msgQueue_.empty() || quitRequested_.load();
            });
        }
    }

    ExitInstance();
}

CWinThread *AfxBeginThread(const CRuntimeClass *pThreadClass, int nPriority,
                           UINT nStackSize, DWORD dwCreateFlags, void *lpSecurityAttrs) {
    if (!pThreadClass || !pThreadClass->m_pfnCreateObject)
        return nullptr;
    auto *pThread = dynamic_cast<CWinThread *>(pThreadClass->m_pfnCreateObject());
    if (!pThread)
        return nullptr;
    pThread->CreateThread(dwCreateFlags, nStackSize, lpSecurityAttrs);
    pThread->SetThreadPriority(nPriority);
    return pThread;
}

// ============================================================================
// CWinApp profile storage
// ============================================================================
UINT CWinApp::GetProfileInt(LPCTSTR lpszSection, LPCTSTR lpszEntry, int nDefault) {
    std::string key = std::string(lpszSection ? lpszSection : "") + "/" + (lpszEntry ? lpszEntry : "");
    auto it = intPrefs_.find(key);
    return (it != intPrefs_.end()) ? static_cast<UINT>(it->second) : static_cast<UINT>(nDefault);
}

BOOL CWinApp::WriteProfileInt(LPCTSTR lpszSection, LPCTSTR lpszEntry, int nValue) {
    std::string key = std::string(lpszSection ? lpszSection : "") + "/" + (lpszEntry ? lpszEntry : "");
    intPrefs_[key] = nValue;
    return TRUE;
}

CString CWinApp::GetProfileString(LPCTSTR lpszSection, LPCTSTR lpszEntry, LPCTSTR lpszDefault) {
    std::string key = std::string(lpszSection ? lpszSection : "") + "/" + (lpszEntry ? lpszEntry : "");
    auto it = strPrefs_.find(key);
    if (it != strPrefs_.end()) return CString(it->second);
    return CString(lpszDefault ? lpszDefault : "");
}

BOOL CWinApp::WriteProfileString(LPCTSTR lpszSection, LPCTSTR lpszEntry, LPCTSTR lpszValue) {
    std::string key = std::string(lpszSection ? lpszSection : "") + "/" + (lpszEntry ? lpszEntry : "");
    strPrefs_[key] = lpszValue ? lpszValue : "";
    return TRUE;
}

// ============================================================================
// Message Box / Error Reporting
// ============================================================================
namespace {
std::mutex g_msgMutex;
std::string g_lastMessage;
std::function<void(const std::string &, UINT)> g_msgHandler;
}

void PlatformSetMessageHandler(std::function<void(const std::string &, UINT)> handler) {
    std::lock_guard<std::mutex> lock(g_msgMutex);
    g_msgHandler = std::move(handler);
}

std::string PlatformGetLastMessage() {
    std::lock_guard<std::mutex> lock(g_msgMutex);
    return g_lastMessage;
}

void PlatformClearLastMessage() {
    std::lock_guard<std::mutex> lock(g_msgMutex);
    g_lastMessage.clear();
}

int AfxMessageBox(LPCTSTR lpszText, UINT nType, UINT nIDHelp) {
    (void)nIDHelp;
    std::string msg = lpszText ? lpszText : "";
    std::function<void(const std::string &, UINT)> handler;
    {
        std::lock_guard<std::mutex> lock(g_msgMutex);
        g_lastMessage = msg;
        handler = g_msgHandler;
    }
    if (handler) {
        handler(msg, nType);
    } else if (!msg.empty()) {
        std::fprintf(stderr, "[FamiTracker] %s\n", msg.c_str());
    }
    return (nType & MB_YESNO) ? IDNO : IDOK;
}

int AfxMessageBox(UINT nIDPrompt, UINT nType, UINT nIDHelp) {
    CString msg = AfxLoadString(nIDPrompt);
    return AfxMessageBox(msg.GetString(), nType, nIDHelp);
}
