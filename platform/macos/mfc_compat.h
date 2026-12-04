#pragma once

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#define __AFXWIN_H__

// ============================================================================
// Basic Win32 / MFC types
// ============================================================================
typedef unsigned char BYTE;
typedef unsigned short WORD;
typedef uint32_t DWORD;
typedef unsigned int UINT;
#ifndef OBJC_BOOL_DEFINED
#if defined(__APPLE__) && defined(__arm64__)
typedef bool BOOL;
#elif defined(__APPLE__)
typedef signed char BOOL;
#else
typedef int BOOL;
#endif
#endif
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int64_t LONGLONG;
typedef intptr_t INT_PTR;
typedef uintptr_t UINT_PTR;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
typedef uint32_t COLORREF;

typedef char TCHAR;
typedef char *LPTSTR;
typedef const char *LPCTSTR;
typedef char *LPSTR;
typedef const char *LPCSTR;
typedef void *LPVOID;
typedef const void *LPCVOID;
typedef void *HANDLE;
typedef void *HWND;
typedef void *HINSTANCE;
typedef void *HKEY;
typedef void *GUID;
typedef GUID *LPGUID;
typedef void *POSITION;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef NULL
#define NULL nullptr
#endif
#ifndef MAX_PATH
#define MAX_PATH 1024
#endif

#ifndef _T
#define _T(x) x
#endif
#ifndef TEXT
#define TEXT(x) x
#endif

#define CALLBACK
#define WINAPI
#define APIENTRY
#define AFX_API
#define afx_msg

#define LOWORD(l) ((WORD)(((uintptr_t)(l)) & 0xffff))
#define HIWORD(l) ((WORD)((((uintptr_t)(l)) >> 16) & 0xffff))
#define MAKELPARAM(l, h) ((LPARAM)(((WORD)(((uintptr_t)(l)) & 0xffff)) | ((DWORD)((WORD)(((uintptr_t)(h)) & 0xffff))) << 16))
#define RGB(r, g, b) ((COLORREF)(((BYTE)(r) | ((WORD)((BYTE)(g)) << 8)) | (((DWORD)(BYTE)(b)) << 16)))
#define GetRValue(rgb) ((BYTE)((rgb) & 0xFF))
#define GetGValue(rgb) ((BYTE)(((rgb) >> 8) & 0xFF))
#define GetBValue(rgb) ((BYTE)(((rgb) >> 16) & 0xFF))

#define WM_USER 0x0400
#define WM_QUIT 0x0012

// Message box constants
#define MB_OK 0x00000000L
#define MB_OKCANCEL 0x00000001L
#define MB_YESNOCANCEL 0x00000003L
#define MB_YESNO 0x00000004L
#define MB_ICONHAND 0x00000010L
#define MB_ICONQUESTION 0x00000020L
#define MB_ICONEXCLAMATION 0x00000030L
#define MB_ICONASTERISK 0x00000040L
#define MB_ICONWARNING MB_ICONEXCLAMATION
#define MB_ICONERROR MB_ICONHAND
#define MB_ICONINFORMATION MB_ICONASTERISK
#define IDOK 1
#define IDCANCEL 2
#define IDYES 6
#define IDNO 7

#define CREATE_SUSPENDED 0x00000004
#define THREAD_PRIORITY_NORMAL 0
#define THREAD_PRIORITY_HIGHEST 2
#define THREAD_PRIORITY_TIME_CRITICAL 15
#define INFINITE 0xFFFFFFFFu
#define WAIT_OBJECT_0 0x00000000u
#define WAIT_TIMEOUT 0x00000102u

#define OFN_HIDEREADONLY 0x00000004
#define OFN_PATHMUSTEXIST 0x00000800
#define AFX_IDS_SAVEFILE 0xF001
#define ID_FILE_SAVE 0xE103
#define ID_FILE_SAVE_AS 0xE104

// File API flags
#define FILE_READ_ATTRIBUTES 0x0080
#define FILE_WRITE_ATTRIBUTES 0x0100
#define FILE_SHARE_READ 0x00000001
#define OPEN_ALWAYS 4
#define OPEN_EXISTING 3
#define FILE_ATTRIBUTE_NORMAL 0x00000080
#define MOVEFILE_REPLACE_EXISTING 0x00000001
#define MOVEFILE_COPY_ALLOWED 0x00000002
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define FORMAT_MESSAGE_ALLOCATE_BUFFER 0x00000100
#define FORMAT_MESSAGE_FROM_SYSTEM 0x00001000
#define FORMAT_MESSAGE_IGNORE_INSERTS 0x00000200
#define LANG_NEUTRAL 0x00
#define SUBLANG_DEFAULT 0x01
#define MAKELANGID(p, s) ((((WORD)(s)) << 10) | (WORD)(p))

inline DWORD GetLastError() { return static_cast<DWORD>(errno); }
inline void LocalFree(void *p) { std::free(p); }
inline DWORD FormatMessage(DWORD dwFlags, LPCVOID lpSource, DWORD dwMessageId, DWORD dwLanguageId,
                           LPTSTR lpBuffer, DWORD nSize, va_list *Arguments) {
    (void)lpSource; (void)dwLanguageId; (void)nSize; (void)Arguments;
    const char *msg = std::strerror(static_cast<int>(dwMessageId));
    if (!msg) msg = "Unknown error";
    if (dwFlags & FORMAT_MESSAGE_ALLOCATE_BUFFER) {
        char **outPtr = reinterpret_cast<char **>(lpBuffer);
        if (outPtr) *outPtr = strdup(msg);
    } else if (lpBuffer && nSize > 0) {
        std::snprintf(lpBuffer, nSize, "%s", msg);
    }
    return static_cast<DWORD>(std::strlen(msg));
}
inline void AfxDebugBreak() {}

struct FILETIME {
    DWORD dwLowDateTime = 0;
    DWORD dwHighDateTime = 0;
};

// CRT string compatibility
#define _tcslen strlen
#define _tcscpy strcpy
#define _tcsncpy strncpy
#define _tcscmp strcmp
#define _tcsncmp strncmp
#define _tcsicmp strcasecmp
#define _tcsnicmp strncasecmp
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _tcschr strchr
#define _tcsrchr strrchr
#define _tcsstr strstr
#define _ttoi atoi
#define _tstoi atoi
#define _ttol atol
#define _stprintf sprintf
#define _sntprintf snprintf
#define _vstprintf vsprintf
#define _vsntprintf vsnprintf
#define _tprintf printf
#define _ftprintf fprintf
#define _tfopen fopen
#define _tremove remove
#define _trename rename
#define _snprintf snprintf
#define _vsnprintf vsnprintf

inline void strcpy_s(char *dst, size_t dstSize, const char *src) {
    if (!dst || dstSize == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    std::strncpy(dst, src, dstSize - 1);
    dst[dstSize - 1] = '\0';
}

template <size_t N>
inline void strcpy_s(char (&dst)[N], const char *src) {
    strcpy_s(dst, N, src);
}

inline void strncpy_s(char *dst, size_t dstSize, const char *src, size_t count) {
    if (!dst || dstSize == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = std::min(dstSize - 1, count);
    std::strncpy(dst, src, n);
    dst[n] = '\0';
}

inline int sprintf_s(char *buf, size_t size, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int r = std::vsnprintf(buf, size, fmt, args);
    va_end(args);
    return r;
}

template <size_t N>
inline int sprintf_s(char (&buf)[N], const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int r = std::vsnprintf(buf, N, fmt, args);
    va_end(args);
    return r;
}

inline int _vscprintf(const char *fmt, va_list args) {
    va_list copy;
    va_copy(copy, args);
    int r = std::vsnprintf(nullptr, 0, fmt, copy);
    va_end(copy);
    return r;
}

inline int _vsntprintf_s(char *buf, size_t size, size_t count, const char *fmt, va_list args) {
    (void)count;
    return std::vsnprintf(buf, size, fmt, args);
}

inline LONG InterlockedIncrement(volatile LONG *addend) {
    return __sync_add_and_fetch(addend, 1);
}

inline LONG InterlockedDecrement(volatile LONG *addend) {
    return __sync_sub_and_fetch(addend, 1);
}

#ifndef _TRUNCATE
#define _TRUNCATE ((size_t)-1)
#endif

// Releasing pointers
#define SAFE_RELEASE(p) \
    if ((p) != NULL) { \
        delete (p); \
        (p) = NULL; \
    }

#define SAFE_RELEASE_ARRAY(p) \
    if ((p) != NULL) { \
        delete [] (p); \
        (p) = NULL; \
    }

// Diagnostics
#ifndef ASSERT
#define ASSERT(x) assert(x)
#endif
#ifndef ASSERT_VALID
#define ASSERT_VALID(x) assert((x) != nullptr)
#endif
#ifndef VERIFY
#define VERIFY(x) ((void)(x))
#endif

#ifdef FT_VERBOSE_TRACE
#define TRACE(...) do { std::fprintf(stderr, __VA_ARGS__); } while (0)
#define TRACE0(s) do { std::fprintf(stderr, "%s", s); } while (0)
#define TRACE1(fmt, a) do { std::fprintf(stderr, fmt, a); } while (0)
#define TRACE2(fmt, a, b) do { std::fprintf(stderr, fmt, a, b); } while (0)
#define TRACE3(fmt, a, b, c) do { std::fprintf(stderr, fmt, a, b, c); } while (0)
#else
#define TRACE(...) ((void)0)
#define TRACE0(s) ((void)0)
#define TRACE1(fmt, a) ((void)0)
#define TRACE2(fmt, a, b) ((void)0)
#define TRACE3(fmt, a, b, c) ((void)0)
#endif

// ============================================================================
// Geometry helpers
// ============================================================================
struct CPoint {
    int x = 0;
    int y = 0;
    CPoint() = default;
    CPoint(int px, int py) : x(px), y(py) {}
};

struct CSize {
    int cx = 0;
    int cy = 0;
    CSize() = default;
    CSize(int w, int h) : cx(w), cy(h) {}
};

struct CRect {
    int left = 0, top = 0, right = 0, bottom = 0;
    CRect() = default;
    CRect(int l, int t, int r, int b) : left(l), top(t), right(r), bottom(b) {}
    int Width() const { return right - left; }
    int Height() const { return bottom - top; }
};

struct MSG {
    HWND hwnd = nullptr;
    UINT message = 0;
    WPARAM wParam = 0;
    LPARAM lParam = 0;
};

// ============================================================================
// CString / CStringA
// ============================================================================
class CString {
public:
    CString() = default;
    CString(const CString &other) = default;
    CString(CString &&other) noexcept = default;
    CString(const char *s) : str_(s ? s : "") {}
    CString(const char *s, int len) : str_(s ? std::string(s, len) : std::string()) {}
    CString(const std::string &s) : str_(s) {}
    CString(char ch, int count = 1) : str_(count > 0 ? count : 0, ch) {}

    CString &operator=(const CString &other) = default;
    CString &operator=(CString &&other) noexcept = default;
    CString &operator=(const char *s) { str_ = s ? s : ""; return *this; }
    CString &operator=(char ch) { str_.assign(1, ch); return *this; }

    operator LPCSTR() const { return str_.c_str(); }
    LPCSTR GetString() const { return str_.c_str(); }
    const std::string &StdString() const { return str_; }

    int GetLength() const { return static_cast<int>(str_.size()); }
    bool IsEmpty() const { return str_.empty(); }
    void Empty() { str_.clear(); }

    char GetAt(int idx) const { return (idx >= 0 && idx < GetLength()) ? str_[idx] : '\0'; }
    void SetAt(int idx, char ch) { if (idx >= 0 && idx < GetLength()) str_[idx] = ch; }
    char operator[](int idx) const { return GetAt(idx); }
    char &operator[](int idx) { return str_[idx]; }

    LPSTR GetBuffer(int minBufLength = 0) {
        if (minBufLength > static_cast<int>(str_.size())) {
            str_.resize(minBufLength, '\0');
        }
        return str_.empty() ? const_cast<char *>(str_.c_str()) : &str_[0];
    }
    LPSTR GetBufferSetLength(int newLength) {
        str_.resize(newLength, '\0');
        return str_.empty() ? const_cast<char *>(str_.c_str()) : &str_[0];
    }
    void ReleaseBuffer(int newLength = -1) {
        if (newLength >= 0) {
            str_.resize(newLength);
        } else {
            size_t nul = str_.find('\0');
            if (nul != std::string::npos)
                str_.resize(nul);
        }
    }

    void Append(const char *s) { if (s) str_.append(s); }
    void Append(const char *s, int len) { if (s && len > 0) str_.append(s, len); }
    void AppendChar(char ch) { str_.push_back(ch); }

    void FormatV(const char *fmt, va_list args);
    void AppendFormatV(const char *fmt, va_list args);

    template <typename T>
    static auto ToPrintfArg(const T &v) {
        if constexpr (std::is_same_v<std::decay_t<T>, CString>) {
            return v.GetString();
        } else {
            return v;
        }
    }

    void Format(const char *fmt) {
        str_ = fmt ? fmt : "";
    }
    template <typename... Args>
    void Format(const char *fmt, const Args &...args) {
        FormatRaw(fmt, ToPrintfArg(args)...);
    }
    template <typename... Args>
    void Format(UINT nFormatID, const Args &...args) {
        CString fmtStr;
        fmtStr.LoadString(nFormatID);
        FormatRaw(fmtStr.GetString(), ToPrintfArg(args)...);
    }
    void Format(UINT nFormatID) {
        LoadString(nFormatID);
    }

    void AppendFormat(const char *fmt) {
        if (fmt) str_ += fmt;
    }
    template <typename... Args>
    void AppendFormat(const char *fmt, const Args &...args) {
        AppendFormatRaw(fmt, ToPrintfArg(args)...);
    }

private:
    void FormatRaw(const char *fmt, ...);
    void AppendFormatRaw(const char *fmt, ...);

public:

    BOOL LoadString(UINT nID);

    CString Left(int count) const {
        if (count <= 0) return CString();
        if (count >= GetLength()) return *this;
        return CString(str_.substr(0, count));
    }
    CString Right(int count) const {
        if (count <= 0) return CString();
        if (count >= GetLength()) return *this;
        return CString(str_.substr(str_.size() - count));
    }
    CString Mid(int first) const {
        if (first < 0) first = 0;
        if (first >= GetLength()) return CString();
        return CString(str_.substr(first));
    }
    CString Mid(int first, int count) const {
        if (first < 0) first = 0;
        if (count <= 0 || first >= GetLength()) return CString();
        return CString(str_.substr(first, count));
    }

    int Find(char ch, int start = 0) const {
        if (start < 0 || start >= GetLength()) return -1;
        size_t p = str_.find(ch, start);
        return (p == std::string::npos) ? -1 : static_cast<int>(p);
    }
    int Find(const char *sub, int start = 0) const {
        if (!sub || start < 0 || start > GetLength()) return -1;
        size_t p = str_.find(sub, start);
        return (p == std::string::npos) ? -1 : static_cast<int>(p);
    }
    int ReverseFind(char ch) const {
        size_t p = str_.rfind(ch);
        return (p == std::string::npos) ? -1 : static_cast<int>(p);
    }

    int Compare(const char *s) const { return std::strcmp(str_.c_str(), s ? s : ""); }
    int CompareNoCase(const char *s) const { return strcasecmp(str_.c_str(), s ? s : ""); }

    CString &MakeUpper() {
        for (char &c : str_) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return *this;
    }
    CString &MakeLower() {
        for (char &c : str_) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return *this;
    }
    CString &TrimLeft(const char *targets = " \t\r\n") {
        size_t p = str_.find_first_not_of(targets);
        if (p == std::string::npos) str_.clear();
        else str_.erase(0, p);
        return *this;
    }
    CString &TrimRight(const char *targets = " \t\r\n") {
        size_t p = str_.find_last_not_of(targets);
        if (p == std::string::npos) str_.clear();
        else str_.erase(p + 1);
        return *this;
    }
    CString &Trim(const char *targets = " \t\r\n") {
        return TrimLeft(targets).TrimRight(targets);
    }
    int Replace(char oldCh, char newCh) {
        int count = 0;
        for (char &c : str_) {
            if (c == oldCh) { c = newCh; ++count; }
        }
        return count;
    }
    int Replace(const char *oldStr, const char *newStr) {
        if (!oldStr || !*oldStr) return 0;
        std::string oldS(oldStr);
        std::string newS(newStr ? newStr : "");
        int count = 0;
        size_t pos = 0;
        while ((pos = str_.find(oldS, pos)) != std::string::npos) {
            str_.replace(pos, oldS.size(), newS);
            pos += newS.size();
            ++count;
        }
        return count;
    }
    int Delete(int index, int count = 1) {
        if (index >= 0 && index < GetLength() && count > 0) {
            str_.erase(index, count);
        }
        return GetLength();
    }
    void Truncate(int newLength) {
        if (newLength >= 0 && newLength < GetLength())
            str_.resize(newLength);
    }

    CString &operator+=(const CString &rhs) { str_ += rhs.str_; return *this; }
    CString &operator+=(const char *rhs) { if (rhs) str_ += rhs; return *this; }
    CString &operator+=(char ch) { str_.push_back(ch); return *this; }

    friend CString operator+(const CString &a, const CString &b) { return CString(a.str_ + b.str_); }
    friend CString operator+(const CString &a, const char *b) { return CString(a.str_ + (b ? b : "")); }
    friend CString operator+(const char *a, const CString &b) { return CString(std::string(a ? a : "") + b.str_); }
    friend CString operator+(const CString &a, char b) { CString r(a); r.str_.push_back(b); return r; }

    friend bool operator==(const CString &a, const CString &b) { return a.str_ == b.str_; }
    friend bool operator==(const CString &a, const char *b) { return a.str_ == (b ? b : ""); }
    friend bool operator==(const char *a, const CString &b) { return (a ? a : "") == b.str_; }
    friend bool operator!=(const CString &a, const CString &b) { return a.str_ != b.str_; }
    friend bool operator!=(const CString &a, const char *b) { return a.str_ != (b ? b : ""); }
    friend bool operator!=(const char *a, const CString &b) { return (a ? a : "") != b.str_; }
    friend bool operator<(const CString &a, const CString &b) { return a.str_ < b.str_; }

private:
    std::string str_;
};

typedef CString CStringA;

// ============================================================================
// Runtime Class / CObject
// ============================================================================
class CObject;

struct CRuntimeClass {
    const char *m_lpszClassName;
    CObject *(*m_pfnCreateObject)();
    const CRuntimeClass *m_pBaseClass;
};

class CObject {
public:
    virtual ~CObject() = default;
    virtual const CRuntimeClass *GetRuntimeClass() const { return &classCObject; }
    virtual bool DispatchThreadMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
        (void)msg; (void)wParam; (void)lParam;
        return false;
    }
    bool IsKindOf(const CRuntimeClass *pClass) const {
        const CRuntimeClass *pThis = GetRuntimeClass();
        while (pThis != nullptr) {
            if (pThis == pClass) return true;
            pThis = pThis->m_pBaseClass;
        }
        return false;
    }
    static const CRuntimeClass classCObject;
};

#define RUNTIME_CLASS(class_name) (&class_name::class##class_name)

#define DECLARE_DYNAMIC(class_name) \
public: \
    static const CRuntimeClass class##class_name; \
    virtual const CRuntimeClass *GetRuntimeClass() const override { return &class##class_name; }

#define IMPLEMENT_DYNAMIC(class_name, base_class_name) \
    const CRuntimeClass class_name::class##class_name = { \
        #class_name, nullptr, RUNTIME_CLASS(base_class_name) \
    };

#define DECLARE_DYNCREATE(class_name) \
public: \
    static const CRuntimeClass class##class_name; \
    static CObject *CreateObject(); \
    virtual const CRuntimeClass *GetRuntimeClass() const override { return &class##class_name; }

#define IMPLEMENT_DYNCREATE(class_name, base_class_name) \
    CObject *class_name::CreateObject() { return new class_name(); } \
    const CRuntimeClass class_name::class##class_name = { \
        #class_name, &class_name::CreateObject, RUNTIME_CLASS(base_class_name) \
    };

// ============================================================================
// MFC Containers: CArray, CMap, CList
// ============================================================================
template <class TYPE, class ARG_TYPE = const TYPE &>
class CArray {
public:
    CArray() : data_(nullptr), size_(0), capacity_(0) {}
    ~CArray() { delete[] data_; }

    CArray(const CArray &) = delete;
    CArray &operator=(const CArray &) = delete;

    INT_PTR GetSize() const { return size_; }
    INT_PTR GetCount() const { return size_; }
    bool IsEmpty() const { return size_ == 0; }

    void SetSize(INT_PTR newSize, INT_PTR growBy = -1) {
        (void)growBy;
        if (newSize <= 0) {
            delete[] data_;
            data_ = nullptr;
            size_ = 0;
            capacity_ = 0;
            return;
        }
        if (newSize > capacity_) {
            INT_PTR newCap = std::max(newSize, capacity_ * 2 + 8);
            TYPE *newData = new TYPE[newCap]();
            if (data_) {
                for (INT_PTR i = 0; i < size_; ++i) {
                    if constexpr (std::is_trivially_copyable_v<TYPE>) {
                        std::memcpy(&newData[i], &data_[i], sizeof(TYPE));
                    } else {
                        newData[i] = std::move(data_[i]);
                    }
                }
                delete[] data_;
            }
            data_ = newData;
            capacity_ = newCap;
        }
        if constexpr (std::is_trivially_copyable_v<TYPE>) {
            if (newSize > size_) {
                std::memset(&data_[size_], 0, static_cast<size_t>(newSize - size_) * sizeof(TYPE));
            }
        }
        size_ = newSize;
    }

    void RemoveAll() { SetSize(0); }

    TYPE &operator[](INT_PTR idx) { return data_[idx]; }
    const TYPE &operator[](INT_PTR idx) const { return data_[idx]; }

    TYPE &GetAt(INT_PTR idx) { return data_[idx]; }
    const TYPE &GetAt(INT_PTR idx) const { return data_[idx]; }

    INT_PTR Add(ARG_TYPE elem) {
        INT_PTR idx = size_;
        SetSize(size_ + 1);
        data_[idx] = elem;
        return idx;
    }

private:
    TYPE *data_;
    INT_PTR size_;
    INT_PTR capacity_;
};

template <class KEY, class ARG_KEY, class VALUE, class ARG_VALUE>
class CMap {
public:
    CMap() = default;
    ~CMap() = default;

    VALUE &operator[](ARG_KEY key) {
        return map_[KEY(key)];
    }

    BOOL Lookup(ARG_KEY key, VALUE &rValue) const {
        auto it = map_.find(KEY(key));
        if (it == map_.end()) return FALSE;
        rValue = it->second;
        return TRUE;
    }

    void SetAt(ARG_KEY key, ARG_VALUE newValue) {
        map_[KEY(key)] = newValue;
    }

    BOOL RemoveKey(ARG_KEY key) {
        return map_.erase(KEY(key)) > 0 ? TRUE : FALSE;
    }

    void RemoveAll() { map_.clear(); }
    INT_PTR GetCount() const { return static_cast<INT_PTR>(map_.size()); }
    INT_PTR GetSize() const { return static_cast<INT_PTR>(map_.size()); }
    bool IsEmpty() const { return map_.empty(); }

private:
    std::map<KEY, VALUE> map_;
};

typedef CArray<CString, LPCTSTR> CStringArray;

class CArchive {
public:
    BOOL IsStoring() const { return FALSE; }
    BOOL IsLoading() const { return FALSE; }
};

// ============================================================================
// File I/O: CFile, CStdioFile, CFileException
// ============================================================================
class CFileException {
public:
    int m_cause = 0;
    int m_lOsError = 0;
    CString m_strFileName;

    void Delete() {}

    BOOL GetErrorMessage(LPSTR lpszError, UINT nMaxError, UINT *pnHelpContext = nullptr) const {
        (void)pnHelpContext;
        if (!lpszError || nMaxError == 0) return FALSE;
        const char *msg = (m_lOsError != 0) ? std::strerror(m_lOsError) : "File I/O error";
        std::snprintf(lpszError, nMaxError, "%s", msg ? msg : "Unknown file error");
        return TRUE;
    }
};

class CFile : public CObject {
public:
    enum OpenFlags {
        modeRead         = 0x0000,
        modeWrite        = 0x0001,
        modeReadWrite    = 0x0002,
        shareCompat      = 0x0000,
        shareExclusive   = 0x0010,
        shareDenyWrite   = 0x0020,
        shareDenyRead    = 0x0030,
        shareDenyNone    = 0x0040,
        modeNoInherit    = 0x0080,
        modeCreate       = 0x1000,
        modeNoTruncate   = 0x2000,
        typeText         = 0x4000,
        typeBinary       = 0x8000
    };

    enum SeekPosition {
        begin   = 0x0,
        current = 0x1,
        end     = 0x2
    };

    static constexpr FILE *hFileNull = nullptr;

    FILE *m_hFile = hFileNull;

    CFile() = default;
    CFile(LPCTSTR lpszFileName, UINT nOpenFlags) {
        Open(lpszFileName, nOpenFlags, nullptr);
    }
    virtual ~CFile() {
        Close();
    }

    virtual BOOL Open(LPCTSTR lpszFileName, UINT nOpenFlags, CFileException *pError = nullptr);
    virtual void Close();
    virtual UINT Read(void *lpBuf, UINT nCount);
    virtual void Write(const void *lpBuf, UINT nCount);
    virtual ULONGLONG Seek(LONGLONG lOff, UINT nFrom);
    void SeekToBegin() { Seek(0, begin); }
    ULONGLONG SeekToEnd() { return Seek(0, end); }
    virtual ULONGLONG GetPosition() const;
    virtual ULONGLONG GetLength() const;
    virtual void Flush();

    CString GetFilePath() const { return m_strFilePath; }
    CString GetFileName() const;

    static void Rename(LPCTSTR lpszOldName, LPCTSTR lpszNewName);
    static void Remove(LPCTSTR lpszFileName);

protected:
    CString m_strFilePath;
};

class CStdioFile : public CFile {
public:
    CStdioFile() = default;
    CStdioFile(LPCTSTR lpszFileName, UINT nOpenFlags) : CFile(lpszFileName, nOpenFlags) {}

    virtual void WriteString(LPCTSTR lpsz);
    virtual BOOL ReadString(CString &rString);
};

// ============================================================================
// Synchronization & Events
// ============================================================================
class CSyncObject : public CObject {
public:
    DECLARE_DYNAMIC(CSyncObject)
    virtual BOOL Lock(DWORD dwTimeout = INFINITE) = 0;
    virtual BOOL Unlock() = 0;
};

class CCriticalSection : public CSyncObject {
public:
    DECLARE_DYNAMIC(CCriticalSection)
    CCriticalSection() = default;
    virtual ~CCriticalSection() = default;

    BOOL Lock() {
        mtx_.lock();
        return TRUE;
    }
    virtual BOOL Lock(DWORD dwTimeout) override {
        if (dwTimeout == INFINITE) {
            mtx_.lock();
            return TRUE;
        }
        if (dwTimeout == 0) {
            return mtx_.try_lock() ? TRUE : FALSE;
        }
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(dwTimeout);
        while (!mtx_.try_lock()) {
            if (std::chrono::steady_clock::now() >= deadline)
                return FALSE;
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        return TRUE;
    }
    virtual BOOL Unlock() override {
        mtx_.unlock();
        return TRUE;
    }

private:
    std::recursive_mutex mtx_;
};

class CMutex : public CCriticalSection {
public:
    DECLARE_DYNAMIC(CMutex)
    CMutex(BOOL bInitiallyOwn = FALSE, LPCTSTR lpszName = nullptr) {
        (void)lpszName;
        if (bInitiallyOwn) Lock();
    }
};

class CSingleLock {
public:
    CSingleLock(CSyncObject *pObject, BOOL bInitialLock = FALSE)
        : obj_(pObject), locked_(false) {
        if (bInitialLock && obj_) {
            locked_ = (obj_->Lock(INFINITE) != FALSE);
        }
    }
    ~CSingleLock() {
        Unlock();
    }
    BOOL Lock(DWORD dwTimeout = INFINITE) {
        if (!obj_) return FALSE;
        if (locked_) return TRUE;
        locked_ = (obj_->Lock(dwTimeout) != FALSE);
        return locked_ ? TRUE : FALSE;
    }
    BOOL Unlock() {
        if (obj_ && locked_) {
            locked_ = false;
            return obj_->Unlock();
        }
        return TRUE;
    }
    BOOL IsLocked() const { return locked_ ? TRUE : FALSE; }

private:
    CSyncObject *obj_;
    bool locked_;
};

struct WinEvent {
    std::mutex mtx;
    std::condition_variable cv;
    bool signaled = false;
    bool manualReset = false;
};

class CEvent : public CSyncObject {
public:
    DECLARE_DYNAMIC(CEvent)
    CEvent(BOOL bInitiallyOwn = FALSE, BOOL bManualReset = FALSE, LPCTSTR lpszName = nullptr) {
        (void)lpszName;
        ev_.signaled = (bInitiallyOwn != FALSE);
        ev_.manualReset = (bManualReset != FALSE);
    }

    BOOL SetEvent() {
        std::lock_guard<std::mutex> lock(ev_.mtx);
        ev_.signaled = true;
        if (ev_.manualReset) ev_.cv.notify_all();
        else ev_.cv.notify_one();
        return TRUE;
    }
    BOOL ResetEvent() {
        std::lock_guard<std::mutex> lock(ev_.mtx);
        ev_.signaled = false;
        return TRUE;
    }
    virtual BOOL Lock(DWORD dwTimeout = INFINITE) override;
    virtual BOOL Unlock() override { return TRUE; }

    WinEvent *RawEvent() { return &ev_; }

private:
    WinEvent ev_;
};

// Win32 thread/event functions
HANDLE CreateEvent(void *lpEventAttributes, BOOL bManualReset, BOOL bInitialState, LPCTSTR lpName);
BOOL SetEvent(HANDLE hEvent);
BOOL ResetEvent(HANDLE hEvent);
BOOL CloseHandle(HANDLE hObject);
DWORD WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds);
void Sleep(DWORD dwMilliseconds);
DWORD GetCurrentThreadId();
HANDLE GetCurrentThread();
DWORD GetTickCount();

// Win32 file helper shims (POSIX-backed)
BOOL CopyFile(LPCTSTR lpExistingFileName, LPCTSTR lpNewFileName, BOOL bFailIfExists);
BOOL DeleteFile(LPCTSTR lpFileName);
DWORD GetTempPath(DWORD nBufferLength, LPTSTR lpBuffer);
UINT GetTempFileName(LPCTSTR lpPathName, LPCTSTR lpPrefixString, UINT uUnique, LPTSTR lpTempFileName);
BOOL MoveFileEx(LPCTSTR lpExistingFileName, LPCTSTR lpNewFileName, DWORD dwFlags);
HANDLE CreateFile(LPCTSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, void *lpSecurityAttributes,
                  DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
BOOL GetFileTime(HANDLE hFile, FILETIME *lpCreationTime, FILETIME *lpLastAccessTime, FILETIME *lpLastWriteTime);
BOOL SetFileTime(HANDLE hFile, const FILETIME *lpCreationTime, const FILETIME *lpLastAccessTime, const FILETIME *lpLastWriteTime);

// ============================================================================
// CWinThread & Message Map
// ============================================================================
#define DECLARE_MESSAGE_MAP() \
protected: \
    virtual bool DispatchThreadMessage(UINT msg, WPARAM wParam, LPARAM lParam) override;

#define BEGIN_MESSAGE_MAP(theClass, baseClass) \
    bool theClass::DispatchThreadMessage(UINT msg, WPARAM wParam, LPARAM lParam) { \
        typedef baseClass _BaseClass; \
        switch (msg) {

#define ON_THREAD_MESSAGE(message, memberFxn) \
        case (message): this->memberFxn(wParam, lParam); return true;

#define ON_COMMAND(id, memberFxn) \
        case (id): this->memberFxn(); return true;

#define END_MESSAGE_MAP() \
        default: break; \
        } \
        return _BaseClass::DispatchThreadMessage(msg, wParam, lParam); \
    }

class CWinThread : public CObject {
public:
    DECLARE_DYNCREATE(CWinThread)

    CWinThread();
    virtual ~CWinThread();

    BOOL CreateThread(DWORD dwCreateFlags = 0, UINT nStackSize = 0, void *lpSecurityAttrs = nullptr);
    DWORD ResumeThread();
    BOOL PostThreadMessage(UINT message, WPARAM wParam, LPARAM lParam);
    BOOL SetThreadPriority(int nPriority);
    void StopAndJoin();

    virtual BOOL InitInstance() { return TRUE; }
    virtual int ExitInstance() { return 0; }
    virtual BOOL OnIdle(LONG lCount) { (void)lCount; return FALSE; }
    virtual BOOL PreTranslateMessage(MSG *pMsg) { (void)pMsg; return FALSE; }
    virtual bool DispatchThreadMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
        (void)msg; (void)wParam; (void)lParam;
        return false;
    }

    HANDLE m_hThread = nullptr;
    DWORD m_nThreadID = 0;
    bool m_bAutoDelete = false;
    class CWnd *m_pMainWnd = nullptr;

private:
    void ThreadEntry();

    struct ThreadMsg {
        UINT msg;
        WPARAM wParam;
        LPARAM lParam;
    };

    std::thread thread_;
    std::mutex startMtx_;
    std::condition_variable startCv_;
    bool started_ = false;
    bool resumed_ = false;

    std::mutex msgMtx_;
    std::condition_variable msgCv_;
    std::deque<ThreadMsg> msgQueue_;
    std::atomic<bool> quitRequested_{false};
};

// ============================================================================
// Minimal MFC App / Document / View / Window base classes
// ============================================================================
class CDocument;
class CDocTemplate {};

class CWnd : public CObject {
public:
    DECLARE_DYNAMIC(CWnd)
    CWnd() = default;
    virtual ~CWnd() = default;

    HWND m_hWnd = nullptr;
    HWND GetSafeHwnd() const { return m_hWnd; }
    virtual BOOL PostMessage(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) {
        (void)message; (void)wParam; (void)lParam;
        return TRUE;
    }
    virtual LRESULT SendMessage(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) {
        (void)message; (void)wParam; (void)lParam;
        return 0;
    }
};

class CFrameWnd : public CWnd {
public:
    DECLARE_DYNAMIC(CFrameWnd)
    virtual CDocument *GetActiveDocument() { return m_pActiveDocument; }
    void SetActiveDocument(CDocument *pDoc) { m_pActiveDocument = pDoc; }
    virtual void OnUpdateFrameTitle(BOOL bAddToTitle) { (void)bAddToTitle; }
    virtual void SetMessageText(LPCTSTR lpszText) {
        if (lpszText) m_strStatusText = lpszText;
    }
    CString GetMessageText() const { return m_strStatusText; }

protected:
    CDocument *m_pActiveDocument = nullptr;
    CString m_strStatusText;
};

class CView : public CWnd {
public:
    DECLARE_DYNAMIC(CView)
};

class CDocument : public CObject {
public:
    DECLARE_DYNAMIC(CDocument)
    CDocument() = default;
    virtual ~CDocument() = default;

    virtual BOOL OnNewDocument() { DeleteContents(); m_bModified = FALSE; return TRUE; }
    virtual BOOL OnOpenDocument(LPCTSTR lpszPathName) { m_strPathName = lpszPathName ? lpszPathName : ""; return TRUE; }
    virtual BOOL OnSaveDocument(LPCTSTR lpszPathName) { m_strPathName = lpszPathName ? lpszPathName : ""; m_bModified = FALSE; return TRUE; }
    virtual void OnCloseDocument() {}
    virtual void DeleteContents() {}
    virtual BOOL DoSave(LPCTSTR lpszPathName, BOOL bReplace = TRUE) {
        (void)bReplace;
        return OnSaveDocument(lpszPathName);
    }
    virtual void OnFileSave() {
        if (!m_strPathName.IsEmpty()) OnSaveDocument(m_strPathName);
    }

    virtual void SetModifiedFlag(BOOL bModified = TRUE) { m_bModified = bModified; }
    BOOL IsModified() const { return m_bModified; }

    CString GetPathName() const { return m_strPathName; }
    void SetPathName(LPCTSTR lpszPathName, BOOL bAddToMRU = TRUE) {
        (void)bAddToMRU;
        m_strPathName = lpszPathName ? lpszPathName : "";
    }
    CString GetTitle() const { return m_strTitle; }
    void SetTitle(LPCTSTR lpszTitle) { m_strTitle = lpszTitle ? lpszTitle : ""; }
    CDocTemplate *GetDocTemplate() const { return nullptr; }

    void UpdateAllViews(CView *pSender, LPARAM lHint = 0, CObject *pHint = nullptr) {
        (void)pSender; (void)lHint; (void)pHint;
    }

protected:
    CString m_strPathName;
    CString m_strTitle;
    BOOL m_bModified = FALSE;
};

class CCommandLineInfo {
public:
    virtual ~CCommandLineInfo() = default;
    virtual void ParseParam(const TCHAR *pszParam, BOOL bFlag, BOOL bLast) {
        (void)pszParam; (void)bFlag; (void)bLast;
    }
};

class CWinApp : public CWinThread {
public:
    DECLARE_DYNAMIC(CWinApp)
    CWinApp() {
        m_nThreadID = GetCurrentThreadId();
        m_hThread = GetCurrentThread();
    }

    virtual UINT GetProfileInt(LPCTSTR lpszSection, LPCTSTR lpszEntry, int nDefault);
    virtual BOOL WriteProfileInt(LPCTSTR lpszSection, LPCTSTR lpszEntry, int nValue);
    virtual CString GetProfileString(LPCTSTR lpszSection, LPCTSTR lpszEntry, LPCTSTR lpszDefault = nullptr);
    virtual BOOL WriteProfileString(LPCTSTR lpszSection, LPCTSTR lpszEntry, LPCTSTR lpszValue);
    HKEY GetAppRegistryKey() { return nullptr; }
    void DelRegTree(HKEY, LPCTSTR) {}

    BOOL DoPromptFileName(CString &fileName, UINT nIDSTitle, DWORD lFlags, BOOL bOpenFileDialog, CDocTemplate *pTemplate) {
        (void)fileName; (void)nIDSTitle; (void)lFlags; (void)bOpenFileDialog; (void)pTemplate;
        return FALSE;
    }

private:
    std::map<std::string, int> intPrefs_;
    std::map<std::string, std::string> strPrefs_;
};

// ============================================================================
// Global AFX helpers & error reporting
// ============================================================================
CWinApp *AfxGetApp();
CWnd *AfxGetMainWnd();
CString AfxLoadString(UINT nID);
void AfxFormatString1(CString &rString, UINT nIDS, LPCTSTR lpsz1);
void AfxFormatString2(CString &rString, UINT nIDS, LPCTSTR lpsz1, LPCTSTR lpsz2);
int AfxMessageBox(LPCTSTR lpszText, UINT nType = MB_OK, UINT nIDHelp = 0);
int AfxMessageBox(UINT nIDPrompt, UINT nType = MB_OK, UINT nIDHelp = 0);

// Last message hook for GUI/CLI error display
void PlatformSetMessageHandler(std::function<void(const std::string &, UINT)> handler);
std::string PlatformGetLastMessage();
void PlatformClearLastMessage();

// Runtime thread creation helper (matches AfxBeginThread)
CWinThread *AfxBeginThread(const CRuntimeClass *pThreadClass, int nPriority = THREAD_PRIORITY_NORMAL,
                           UINT nStackSize = 0, DWORD dwCreateFlags = 0, void *lpSecurityAttrs = nullptr);
