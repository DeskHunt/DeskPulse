#pragma once
// Compatibility layer replacing Windhawk APIs for a standalone build.
// Settings are stored in %AppData%\DeskPulse\config.ini (wide INI).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#include <string>
#include <unordered_map>
#include <mutex>
#include <vector>
#include <cstdio>
#include <cstdarg>
#include <cwctype>
#include <algorithm>
#include "DeskPulseVersion.h"

namespace WhCompat {

inline std::mutex& Mutex() { static std::mutex m; return m; }
inline std::unordered_map<std::wstring, std::wstring>& Store() {
    static std::unordered_map<std::wstring, std::wstring> s;
    return s;
}
inline std::wstring& ConfigPath() { static std::wstring p; return p; }

inline std::wstring Trim(const std::wstring& v) {
    size_t a = 0, b = v.size();
    while (a < b && iswspace(v[a])) ++a;
    while (b > a && iswspace(v[b - 1])) --b;
    return v.substr(a, b - a);
}

inline std::wstring WideFromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
inline std::string Utf8FromWide(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

inline std::wstring DefaultConfigPath() {
    wchar_t path[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, path))) {
        std::wstring base = path;
        std::wstring p = base + L"\\DeskPulse";
        CreateDirectoryW(p.c_str(), nullptr);
        p += L"\\config.ini";
        // One-time migration preserves settings created by earlier builds.
        if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) {
            const std::wstring legacy = base + L"\\DynamicIsland\\config.ini";
            if (GetFileAttributesW(legacy.c_str()) != INVALID_FILE_ATTRIBUTES) {
                CopyFileW(legacy.c_str(), p.c_str(), TRUE);
            }
        }
        return p;
    }
    return L"config.ini";
}

inline void Load() {
    std::lock_guard<std::mutex> lock(Mutex());
    if (ConfigPath().empty()) ConfigPath() = DefaultConfigPath();
    Store().clear();
    // Read as UTF-8/ANSI text; simple key=value per line, [section] ignored.
    HANDLE h = CreateFileW(ConfigPath().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD size = GetFileSize(h, nullptr);
    if (size == INVALID_FILE_SIZE || size > 4 * 1024 * 1024) { CloseHandle(h); return; }
    std::string buf(size, '\0');
    DWORD read = 0;
    if (!ReadFile(h, buf.data(), size, &read, nullptr)) { CloseHandle(h); return; }
    CloseHandle(h);
    buf.resize(read);
    // Strip UTF-8 BOM
    if (buf.size() >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        buf = buf.substr(3);
    std::wstring text = WideFromUtf8(buf);
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find_first_of(L"\r\n", start);
        std::wstring line = (end == std::wstring::npos) ? text.substr(start) : text.substr(start, end - start);
        if (!line.empty() && line[0] != L'#' && line[0] != L';' && line[0] != L'[') {
            size_t eq = line.find(L'=');
            if (eq != std::wstring::npos) {
                std::wstring key = Trim(line.substr(0, eq));
                std::wstring val = line.substr(eq + 1);
                if (!key.empty()) Store()[key] = val;
            }
        }
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
}

inline bool Save() {
    std::lock_guard<std::mutex> lock(Mutex());
    if (ConfigPath().empty()) ConfigPath() = DefaultConfigPath();
    std::string out;
    out += "# DeskPulse config\r\n";
    for (const auto& kv : Store()) {
        out += Utf8FromWide(kv.first);
        out += "=";
        out += Utf8FromWide(kv.second);
        out += "\r\n";
    }
    // Write to a sibling temp file and atomically replace the real config.
    // CREATE_ALWAYS on config.ini itself would truncate the user's settings
    // before the new data is safely on disk.
    const std::wstring tmp = ConfigPath() + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL wrote = WriteFile(h, out.data(), (DWORD)out.size(), &written, nullptr);
    FlushFileBuffers(h);
    CloseHandle(h);
    if (!wrote || written != static_cast<DWORD>(out.size()) ||
        !MoveFileExW(tmp.c_str(), ConfigPath().c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

inline std::wstring GetString(const std::wstring& key) {
    std::lock_guard<std::mutex> lock(Mutex());
    auto it = Store().find(key);
    return it == Store().end() ? std::wstring() : it->second;
}

inline void SetString(const std::wstring& key, const std::wstring& value) {
    {
        std::lock_guard<std::mutex> lock(Mutex());
        Store()[key] = value;
    }
    Save();
}

inline void RemoveValue(const std::wstring& key) {
    {
        std::lock_guard<std::mutex> lock(Mutex());
        Store().erase(key);
    }
    Save();
}

inline std::wstring FormatName(const wchar_t* fmt, va_list ap) {
    wchar_t buf[512];
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    return buf;
}

inline std::wstring DataDirectory() {
    wchar_t path[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, path))) return {};
    return std::wstring(path) + L"\\DeskPulse";
}

// Verifies at startup that the per-user data folder exists and is writable.
// A portable DeskPulse.exe must not fail silently when the profile is read-only.
inline bool EnsureDataDirectoryWritable() {
    const std::wstring dir = DataDirectory();
    if (dir.empty()) return false;
    CreateDirectoryW(dir.c_str(), nullptr);
    const DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return false;
    const std::wstring probe = dir + L"\\.write-test";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const char byte = 0;
    DWORD written = 0;
    const BOOL ok = WriteFile(h, &byte, 1, &written, nullptr);
    CloseHandle(h);
    return ok && written == 1;
}

} // namespace WhCompat

#ifndef WH_MOD_ID
#define WH_MOD_ID L"dynamic-island-for-windows"
#endif
#ifndef WH_MOD_VERSION
#define WH_MOD_VERSION DESKPULSE_VERSION_STRING
#endif

inline bool Wh_GetModStoragePath(wchar_t* buf, size_t bufSize) {
    wchar_t path[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, path))) return false;
    std::wstring p = path;
    p += L"\\DeskPulse";
    CreateDirectoryW(p.c_str(), nullptr);
    if (p.size() + 1 > bufSize) return false;
    wcscpy_s(buf, bufSize, p.c_str());
    return true;
}

// --- Windhawk API shims ---

inline int Wh_GetIntSetting(PCWSTR name) {
    std::wstring v = WhCompat::GetString(name);
    if (v.empty()) return 0;
    return _wtoi(v.c_str());
}

inline PCWSTR Wh_GetStringSetting(PCWSTR name, ...) {
    std::wstring key;
    va_list ap;
    va_start(ap, name);
    key = WhCompat::FormatName(name, ap);
    va_end(ap);
    std::wstring v = WhCompat::GetString(key);
    if (v.empty()) return nullptr;
    size_t len = v.size() + 1;
    wchar_t* mem = (wchar_t*)CoTaskMemAlloc(len * sizeof(wchar_t));
    if (!mem) return nullptr;
    wcscpy_s(mem, len, v.c_str());
    return mem;
}

inline void Wh_FreeStringSetting(PCWSTR value) {
    if (value) CoTaskMemFree((void*)value);
}

inline int Wh_GetIntValue(PCWSTR name, int def = 0) {
    std::wstring v = WhCompat::GetString(name);
    if (v.empty()) return def;
    return _wtoi(v.c_str());
}

inline void Wh_SetIntValue(PCWSTR name, int value) {
    wchar_t buf[64];
    _itow_s(value, buf, 10);
    WhCompat::SetString(name, buf);
}

inline std::wstring Wh_GetStringValue(const std::wstring& name) {
    return WhCompat::GetString(name);
}

inline void Wh_SetStringValue(PCWSTR name, PCWSTR value) {
    WhCompat::SetString(name, value ? value : L"");
}

inline void Wh_RemoveStringValue(PCWSTR name) {
    WhCompat::RemoveValue(name);
}

inline bool Wh_SetBinaryValue(PCWSTR name, const void* data, size_t size) {
    // Store as hex in INI for simplicity.
    static const wchar_t* hex = L"0123456789ABCDEF";
    const unsigned char* b = (const unsigned char*)data;
    std::wstring s;
    s.resize(size * 2);
    for (size_t i = 0; i < size; ++i) { s[i*2] = hex[(b[i]>>4)&0xF]; s[i*2+1] = hex[b[i]&0xF]; }
    WhCompat::SetString(name, s);
    return true;
}

inline std::vector<unsigned char> Wh_GetBinaryValue(PCWSTR name) {
    std::wstring s = WhCompat::GetString(name);
    std::vector<unsigned char> out;
    if (s.size() % 2 != 0) return out;
    auto hexv = [](wchar_t c)->int {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'A' && c <= L'F') return 10 + c - L'A';
        if (c >= L'a' && c <= L'f') return 10 + c - L'a';
        return -1;
    };
    out.reserve(s.size() / 2);
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        int hi = hexv(s[i]), lo = hexv(s[i+1]);
        if (hi < 0 || lo < 0) return {};
        out.push_back((unsigned char)((hi << 4) | lo));
    }
    return out;
}

// Some code may call Wh_GetBinarySetting (Windhawk API name) - map to same.
inline std::vector<unsigned char> Wh_GetBinarySetting(PCWSTR name) {
    return Wh_GetBinaryValue(name);
}

inline void Wh_Log(PCWSTR fmt, ...) {
    // Diagnostic log is opt-in: set the DESKPULSE_LOG environment variable to a
    // file path to capture weather/media/audio messages. No-op otherwise.
    wchar_t path[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"DESKPULSE_LOG", path, MAX_PATH) == 0) return;
    wchar_t line[2048];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(line, _countof(line), _TRUNCATE, fmt, args);
    va_end(args);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"a, ccs=UTF-8") == 0 && f) {
        fwprintf(f, L"%ls\n", line);
        fclose(f);
    }
}

