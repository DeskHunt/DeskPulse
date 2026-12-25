#pragma once
// DeskPulse — in-app updater backend (WinHTTP + Win32, no UI).
// Runs inside the tray-owner process only, in short-lived worker threads
// created on demand (manual check, monthly check, download). There is no
// persistent updater process or service. The install helper is extracted from
// an embedded resource, runs once during installation, and exits.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <string>
#include <vector>
#include <map>
#include <mutex>
#include <atomic>
#include <functional>
#include <cstdio>
#include <cstdarg>
#include <ctime>
#include "wh_compat.h"
#include "DeskPulseVersion.h"
#include "updater_core.h"
#include "updater_win.h"
#include "../resources/updater_resources.h"
#include "srm.h"

namespace DeskPulse::Updater {

using namespace UpdaterCore;

struct View {
    std::wstring installed;     // "DeskPulse V.1.1.4 (1.1.4)"
    std::wstring installedPath; // full path of the running working EXE
    std::wstring lastCheck;     // last successful check local date/time or "никогда"
    std::wstring lastAttempt;   // last attempt local date/time or "никогда"
    std::wstring status;        // one of the required status strings
    std::wstring message;       // download/install progress or warning
    std::wstring releaseLine;   // "v1.1.4 · 25.12.2026 · 2.4 МБ"
    std::wstring sourceLine;    // "github.com/DeskHunt/DeskPulse (HTTPS)"
    std::wstring hashLine;      // SHA-256 policy state shown to the user
    std::wstring notes;         // short plain-text release notes preview
    std::wstring targetVersion; // numeric "1.1.4"
    std::wstring downloadedPath;// verified file in Windows Downloads
    std::wstring downloadedLine;// path + version + size + SHA-256 summary
    std::wstring expectedSha;
    std::wstring workingExePath;// current EXE that the helper replaces
    std::wstring backupPath;    // backup created before replacing the EXE
    std::wstring installResult; // last helper result (success/failure/rollback)
    long long downloadedBytes = 0;
    long long totalBytes = 0;
    int downloadPercent = 0;
    bool autoCheck = true;
    bool checking = false;
    bool downloading = false;
    bool cancelRequested = false;
    bool installing = false;
    bool hasUpdate = false;
    bool readyToInstall = false;
    bool manualOnly = false;    // SHA-256 absent: manual browser download only
    bool canCheck = true;
    bool canDownload = false;
    bool canInstall = false;
    bool canCancelDownload = false;
    bool canOpenRelease = false;
};

struct State {
    // persisted
    long long lastCheckUtc = 0;     // last successful metadata check
    long long lastAttemptUtc = 0;   // last attempted check (success or error)
    int lastAutoYm = 0;
    int status = static_cast<int>(CheckStatus::Idle);
    std::string detail;
    std::string relTag, relName, relPublished, relBody, relHtml;
    long long relAssetSize = 0;
    std::string relAssetUrl, relDigest;
    std::string expectedSha;
    bool hashConflict = false;
    bool sumsChecked = false;
    std::wstring lastInstallResult;
    // runtime
    bool initialized = false;
    bool checking = false;
    bool downloading = false;
    bool installing = false;
    bool readyToInstall = false;
    bool downloadCancelRequested = false;
    int downloadPercent = 0;
    long long downloadBytes = 0;
    long long downloadTotal = 0;
    std::wstring downloadedPath;
    std::wstring downloadedSha;
    std::wstring message;
    std::wstring lastError;
};

inline std::mutex g_mutex;
inline State g_state;
inline HANDLE g_stopEvent = nullptr;
inline HANDLE g_downloadCancelEvent = nullptr;
inline HANDLE g_thread = nullptr;
inline std::atomic<bool> g_busy{false};
inline std::function<void()> g_notify;
inline std::function<void()> g_exitForUpdate;
inline constexpr long long kMaxExeBytes = 64LL * 1024 * 1024;
inline constexpr const wchar_t* kReleasesApiUrl =
    L"https://api.github.com/repos/DeskHunt/DeskPulse/releases?per_page=30";

inline std::wstring UpdateDir() {
    const std::wstring base = WhCompat::DataDirectory();
    return base.empty() ? std::wstring() : base + L"\\updater";
}
inline std::wstring StateFilePath() {
    const std::wstring base = WhCompat::DataDirectory();
    return base.empty() ? std::wstring() : base + L"\\updater_state.ini";
}
inline std::wstring BackupDir() { return UpdateDir() + L"\\backup"; }
inline std::wstring InstallResultPath() { return UpdateDir() + L"\\last_install_result.ini"; }

// ── bounded updater diagnostics log (no secrets) ───────────────────────────
inline void UpdateLog(const wchar_t* fmt, ...) {
    const std::wstring dir = UpdateDir();
    if (dir.empty()) return;
    UpdaterWin::EnsureDirectoryTree(dir);
    const std::wstring path = dir + L"\\updater.log";
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) {
        const ULONGLONG size = (static_cast<ULONGLONG>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
        if (size > 1024ULL * 1024ULL) {
            const std::wstring old = path + L".old";
            DeleteFileW(old.c_str());
            MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    wchar_t line[2048] = {};
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(line, _countof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t full[2200] = {};
    swprintf_s(full, L"[%04u-%02u-%02u %02u:%02u:%02u] %ls\r\n", st.wYear, st.wMonth, st.wDay,
               st.wHour, st.wMinute, st.wSecond, line);
    const std::string bytes = WideToUtf8(full);
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
        CloseHandle(h);
    }
}

inline std::wstring CurrentExePath() {
    wchar_t buf[32768] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    if (n == 0 || n >= ARRAYSIZE(buf)) return std::wstring();
    return std::wstring(buf, n);
}

inline std::wstring InstalledVersionString() { return DESKPULSE_VERSION_STRING; }

inline std::wstring BackupPathForInstalled() {
    return BackupDir() + L"\\DeskPulse-" + InstalledVersionString() + L".exe";
}

// Windows Known Folder API (FOLDERID_Downloads) — never assembled manually.
inline std::wstring DownloadsDir() {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT, nullptr, &path)) || !path) {
        return std::wstring();
    }
    std::wstring out(path);
    CoTaskMemFree(path);
    while (!out.empty() && (out.back() == L'\\' || out.back() == L'/')) out.pop_back();
    return out;
}

inline void Notify() {
    if (g_notify) {
        // Caller may be a worker thread; the hook posts a window message.
        g_notify();
    }
}

// ── small persisted state file (percent-encoded UTF-8 values) ────────────────
inline std::string EncodeValue(const std::string& raw) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}
inline std::string DecodeValue(const std::string& enc) {
    auto hexv = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    for (size_t i = 0; i < enc.size(); ++i) {
        if (enc[i] == '%' && i + 2 < enc.size()) {
            const int hi = hexv(enc[i + 1]);
            const int lo = hexv(enc[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(enc[i]);
    }
    return out;
}

inline void LoadStateFile() {
    const std::wstring path = StateFilePath();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0 || size.QuadPart > 2 * 1024 * 1024) {
        CloseHandle(f);
        return;
    }
    std::string buf(static_cast<size_t>(size.QuadPart), '\0');
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr);
    CloseHandle(f);
    if (!ok) return;
    buf.resize(got);
    std::map<std::string, std::string> kv;
    size_t pos = 0;
    while (pos < buf.size()) {
        size_t nl = buf.find('\n', pos);
        if (nl == std::string::npos) nl = buf.size();
        std::string line = buf.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq != std::string::npos) kv[line.substr(0, eq)] = DecodeValue(line.substr(eq + 1));
        pos = nl + 1;
    }
    auto get = [&](const char* key) -> std::string {
        auto it = kv.find(key);
        return it == kv.end() ? std::string() : it->second;
    };
    std::lock_guard lock(g_mutex);
    g_state.lastCheckUtc = _atoi64(get("LastCheckUtc").c_str());
    g_state.lastAttemptUtc = _atoi64(get("LastAttemptUtc").c_str());
    if (g_state.lastAttemptUtc <= 0) g_state.lastAttemptUtc = g_state.lastCheckUtc;
    g_state.lastAutoYm = atoi(get("LastAutoYm").c_str());
    g_state.status = atoi(get("Status").c_str());
    g_state.detail = get("Detail");
    g_state.relTag = get("RelTag");
    g_state.relName = get("RelName");
    g_state.relPublished = get("RelPublished");
    g_state.relBody = get("RelBody");
    g_state.relHtml = get("RelHtml");
    g_state.relAssetSize = _atoi64(get("RelAssetSize").c_str());
    g_state.relAssetUrl = get("RelAssetUrl");
    g_state.relDigest = get("RelDigest");
    g_state.expectedSha = get("ExpectedSha");
    g_state.hashConflict = get("HashConflict") == "1";
    g_state.sumsChecked = get("SumsChecked") == "1";
    g_state.lastInstallResult = Utf8ToWide(get("LastInstallResult"));
    g_state.readyToInstall = false;  // a new session requires a fresh explicit download/verify
}

inline void SaveStateFile() {
    State snap;
    {
        std::lock_guard lock(g_mutex);
        snap = g_state;
    }
    const std::wstring dir = WhCompat::DataDirectory();
    if (dir.empty()) return;
    WhCompat::EnsureDataDirectoryWritable();
    std::string out;
    auto put = [&](const char* key, const std::string& value) {
        out += key;
        out += '=';
        out += EncodeValue(value);
        out += "\r\n";
    };
    put("LastCheckUtc", std::to_string(snap.lastCheckUtc));
    put("LastAttemptUtc", std::to_string(snap.lastAttemptUtc));
    put("LastAutoYm", std::to_string(snap.lastAutoYm));
    put("Status", std::to_string(snap.status));
    put("Detail", snap.detail);
    put("RelTag", snap.relTag);
    put("RelName", snap.relName);
    put("RelPublished", snap.relPublished);
    put("RelBody", snap.relBody);
    put("RelHtml", snap.relHtml);
    put("RelAssetSize", std::to_string(snap.relAssetSize));
    put("RelAssetUrl", snap.relAssetUrl);
    put("RelDigest", snap.relDigest);
    put("ExpectedSha", snap.expectedSha);
    put("HashConflict", snap.hashConflict ? "1" : "0");
    put("SumsChecked", snap.sumsChecked ? "1" : "0");
    put("LastInstallResult", WideToUtf8(snap.lastInstallResult));
    const std::wstring path = StateFilePath();
    const std::wstring tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    CloseHandle(f);
    if (ok && written == out.size()) MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    else DeleteFileW(tmp.c_str());
}

// Reads the helper's result file (written before the helper exits). The
// message is shown once in the Updates tab and persisted for later launches.
inline void LoadInstallResult() {
    const std::wstring path = InstallResultPath();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0 || size.QuadPart > 64 * 1024) {
        CloseHandle(f);
        DeleteFileW(path.c_str());
        return;
    }
    std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
    DWORD got = 0;
    const BOOL ok = ReadFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr);
    CloseHandle(f);
    DeleteFileW(path.c_str());
    if (!ok || got == 0) return;
    bytes.resize(got);
    const std::wstring text = Utf8ToWide(bytes);
    std::map<std::wstring, std::wstring> kv;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find(L'\n', pos);
        if (nl == std::wstring::npos) nl = text.size();
        std::wstring line = text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const size_t eq = line.find(L'=');
        if (eq != std::wstring::npos && eq > 0) kv[line.substr(0, eq)] = line.substr(eq + 1);
        pos = nl + 1;
    }
    const std::wstring status = kv[L"Status"];
    const std::wstring message = kv[L"Message"];
    if (status.empty() && message.empty()) return;
    const std::wstring backup = kv[L"Backup"];
    const std::wstring version = kv[L"Version"];
    std::wstring summary = message;
    if (summary.empty()) {
        if (status == L"success") summary = L"Обновление " + (version.empty() ? std::wstring() : version + L" ") + L"установлено и запущено.";
        else if (status == L"rolled_back") summary = L"Откат: новая версия не запустилась, восстановлена предыдущая.";
        else summary = L"Установка обновления не выполнена.";
    }
    if (!backup.empty() && summary.find(backup) == std::wstring::npos) {
        summary += L" Резервная копия: " + backup;
    }
    {
        std::lock_guard lock(g_mutex);
        g_state.lastInstallResult = summary;
    }
    UpdateLog(L"Install result loaded: status=%ls message=%ls", status.c_str(), message.c_str());
}

// ── WinHTTP helpers ─────────────────────────────────────────────────────────
struct HttpResult {
    bool ok = false;
    DWORD status = 0;
    DWORD winhttpError = 0;
    std::string body;
};

inline bool IsConnectivityError(DWORD e) {
    switch (e) {
        case ERROR_WINHTTP_CANNOT_CONNECT:
        case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        case ERROR_WINHTTP_TIMEOUT:
        case ERROR_WINHTTP_CONNECTION_ERROR:
        case ERROR_WINHTTP_SECURE_FAILURE:
        case 12031:  // ERROR_INTERNET_CONNECTION_RESET
        case 12163:  // ERROR_INTERNET_DISCONNECTED
            return true;
        default:
            return false;
    }
}

inline HttpResult HttpGetUrl(const std::wstring& url, size_t maxBytes, DWORD timeoutMs = 15000) {
    HttpResult result;
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        result.winhttpError = GetLastError();
        return result;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTPS) {  // HTTPS only, ever
        result.winhttpError = ERROR_INVALID_PARAMETER;
        return result;
    }
    const std::wstring userAgent = std::wstring(L"DeskPulse/") + DESKPULSE_VERSION_STRING;
    HINTERNET session = WinHttpOpen(userAgent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        result.winhttpError = GetLastError();
        return result;
    }
    WinHttpSetTimeouts(session, 8000, 8000, 10000, timeoutMs);
    HINTERNET connect = WinHttpConnect(session, host, uc.nPort, 0);
    if (!connect) result.winhttpError = GetLastError();
    HINTERNET request = nullptr;
    if (connect) {
        request = WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!request) result.winhttpError = GetLastError();
    }
    if (request) {
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
        const wchar_t* headers =
            L"Accept: application/vnd.github+json\r\n"
            L"X-GitHub-Api-Version: 2022-11-28\r\n";
        if (WinHttpSendRequest(request, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0, statusSize = sizeof(status);
            if (WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
                result.status = status;
                bool readOk = true;
                for (;;) {
                    DWORD size = 0;
                    if (!WinHttpQueryDataAvailable(request, &size)) {
                        result.winhttpError = GetLastError();
                        readOk = false;
                        break;
                    }
                    if (size == 0) break;
                    if (result.body.size() + size > maxBytes) {
                        result.winhttpError = ERROR_MORE_DATA;
                        readOk = false;
                        break;
                    }
                    const size_t old = result.body.size();
                    result.body.resize(old + size);
                    DWORD got = 0;
                    if (!WinHttpReadData(request, result.body.data() + old, size, &got)) {
                        result.winhttpError = GetLastError();
                        readOk = false;
                        break;
                    }
                    result.body.resize(old + got);
                    if (got == 0) break;
                }
                result.ok = readOk;
            } else {
                result.winhttpError = GetLastError();
            }
        } else {
            result.winhttpError = GetLastError();
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
}

// Streams an official release asset to `dest`. Refuses non-HTTPS and HTTPS->HTTP
// redirect downgrades, enforces maxBytes and reports progress through a callback
// (throttled by the caller). Never follows a URL other than the one passed in.
inline bool DownloadAssetToFile(const std::wstring& url, const std::wstring& dest, long long expectedSize,
                                HANDLE cancel, std::function<void(long long, long long)> progress,
                                DWORD* outWinhttpError, DWORD* outStatus, std::wstring* outError) {
    auto fail = [&](DWORD we, const wchar_t* msg) {
        if (outWinhttpError) *outWinhttpError = we;
        if (outError) *outError = msg;
        return false;
    };
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) {
        return fail(ERROR_INVALID_PARAMETER, L"URL не является официальным HTTPS-адресом");
    }
    const std::wstring userAgent = std::wstring(L"DeskPulse/") + DESKPULSE_VERSION_STRING;
    HINTERNET session = WinHttpOpen(userAgent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return fail(GetLastError(), L"WinHttpOpen");
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
    HINTERNET connect = WinHttpConnect(session, host, uc.nPort, 0);
    if (!connect) {
        const DWORD e = GetLastError();
        WinHttpCloseHandle(session);
        return fail(e, L"WinHttpConnect");
    }
    HINTERNET request = WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) {
        const DWORD e = GetLastError();
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return fail(e, L"WinHttpOpenRequest");
    }
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    bool ok = false;
    HANDLE file = INVALID_HANDLE_VALUE;
    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        const DWORD e = GetLastError();
        if (outError) *outError = L"Ошибка сети при загрузке";
        if (outWinhttpError) *outWinhttpError = e;
    } else {
        DWORD status = 0, statusSize = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        if (outStatus) *outStatus = status;
        if (status != 200) {
            if (outError) *outError = L"Сервер вернул HTTP " + std::to_wstring(status);
        } else {
            long long contentLength = -1;
            wchar_t lenBuf[64] = {};
            DWORD lenSize = sizeof(lenBuf);
            if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                    lenBuf, &lenSize, WINHTTP_NO_HEADER_INDEX)) {
                contentLength = _wtoi64(lenBuf);
            }
            if (contentLength > kMaxExeBytes || (expectedSize > 0 && contentLength > 0 && contentLength != expectedSize)) {
                if (outError) *outError = L"Размер файла не совпадает с ожидаемым";
            } else if (!WhCompat::EnsureDataDirectoryWritable() ||
                       (!UpdaterWin::DirectoryOf(dest).empty() && !UpdaterWin::EnsureDirectoryTree(UpdaterWin::DirectoryOf(dest)))) {
                if (outError) *outError = L"Не удалось создать папку для загрузки";
            } else {
                file = CreateFileW(dest.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file == INVALID_HANDLE_VALUE) {
                    if (outError) *outError = L"Не удалось создать файл (нет прав или места на диске)";
                } else {
                    long long total = 0;
                    bool failed = false;
                    for (;;) {
                        if (cancel && WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0) {
                            if (outError) *outError = L"Загрузка отменена";
                            failed = true;
                            break;
                        }
                        DWORD avail = 0;
                        if (!WinHttpQueryDataAvailable(request, &avail)) {
                            const DWORD e = GetLastError();
                            if (outWinhttpError) *outWinhttpError = e;
                            if (outError) *outError = L"Ошибка сети при загрузке";
                            failed = true;
                            break;
                        }
                        if (avail == 0) break;
                        if (avail > 256 * 1024) avail = 256 * 1024;
                        std::vector<BYTE> buf(avail);
                        DWORD got = 0;
                        if (!WinHttpReadData(request, buf.data(), avail, &got)) {
                            const DWORD e = GetLastError();
                            if (outWinhttpError) *outWinhttpError = e;
                            if (outError) *outError = L"Ошибка сети при загрузке";
                            failed = true;
                            break;
                        }
                        if (got == 0) break;
                        total += got;
                        if (total > kMaxExeBytes) {
                            if (outError) *outError = L"Файл превышает допустимый размер";
                            failed = true;
                            break;
                        }
                        DWORD written = 0;
                        if (!WriteFile(file, buf.data(), got, &written, nullptr) || written != got) {
                            if (outError) *outError = L"Ошибка записи файла (диск заполнен?)";
                            failed = true;
                            break;
                        }
                        if (progress) progress(total, expectedSize > 0 ? expectedSize : contentLength);
                    }
                    FlushFileBuffers(file);
                    CloseHandle(file);
                    file = INVALID_HANDLE_VALUE;
                    ok = !failed;
                }
            }
        }
    }
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    if (!ok) DeleteFileW(dest.c_str());
    return ok;
}

// ── view / hashing helpers ──────────────────────────────────────────────────

inline std::wstring FormatLocalTime(long long utcSeconds) {
    if (utcSeconds <= 0) return L"никогда";
    const time_t t = static_cast<time_t>(utcSeconds);
    tm local{};
    if (localtime_s(&local, &t) != 0) return L"никогда";
    wchar_t buf[64];
    swprintf_s(buf, L"%02d.%02d.%04d %02d:%02d", local.tm_mday, local.tm_mon + 1, local.tm_year + 1900,
               local.tm_hour, local.tm_min);
    return buf;
}

inline std::wstring FormatIsoDate(const std::string& iso) {
    // "2026-12-20T10:00:00Z" -> "20.12.2026"
    if (iso.size() >= 10 && iso[4] == '-' && iso[7] == '-') {
        const std::wstring y = Utf8ToWide(iso.substr(0, 4));
        const std::wstring m = Utf8ToWide(iso.substr(5, 2));
        const std::wstring d = Utf8ToWide(iso.substr(8, 2));
        return d + L"." + m + L"." + y;
    }
    return iso.empty() ? std::wstring(L"дата не указана") : Utf8ToWide(iso);
}

inline std::wstring FormatSize(long long bytes) {
    if (bytes <= 0) return L"размер не указан";
    wchar_t buf[64];
    if (bytes >= 1024LL * 1024LL) swprintf_s(buf, L"%.2f МБ", static_cast<double>(bytes) / (1024.0 * 1024.0));
    else if (bytes >= 1024) swprintf_s(buf, L"%.1f КБ", static_cast<double>(bytes) / 1024.0);
    else swprintf_s(buf, L"%lld Б", bytes);
    return buf;
}

// Plain-text release notes preview: newlines/markdown collapsed, truncated to
// one short line for the settings row. The full notes stay on the release page.
inline std::wstring MakeNotesPreview(const std::string& bodyUtf8, size_t maxChars = 150) {
    std::wstring w = Utf8ToWide(bodyUtf8);
    std::wstring out;
    out.reserve(std::min<size_t>(w.size(), maxChars + 1));
    bool lastSpace = true;
    for (wchar_t c : w) {
        if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        if (c == L' ' && lastSpace) continue;
        if (out.size() >= maxChars) { out += L"…"; break; }
        if (c == L'`' || c == L'#' || c == L'*' || c == L'>') continue;  // light markdown cleanup
        out.push_back(c);
        lastSpace = (c == L' ');
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    if (out.empty()) return L"Описание изменений не опубликовано.";
    return out;
}

inline std::string OfficialSumsUrl(const std::string& tag) {
    return "https://github.com/" + std::string(kOfficialRepo) + "/releases/download/" + tag + "/" + kChecksumsAssetName;
}
inline std::wstring OfficialReleasePageUrl(const std::string& tag) {
    return L"https://github.com/DeskHunt/DeskPulse/releases/tag/" + Utf8ToWide(tag);
}
inline bool IsOfficialReleasePageUrl(const std::wstring& url) {
    const std::wstring prefix = L"https://github.com/DeskHunt/DeskPulse/releases";
    if (url.rfind(prefix, 0) != 0) return false;
    if (url.find_first_of(L" \t\r\n\\") != std::wstring::npos) return false;
    return true;
}

inline bool AutoCheckEnabled() {
    const std::string v = WideToUtf8(WhCompat::GetString(L"Updater.AutoCheck"));
    return !(v == "0" || v == "false" || v == "FALSE");
}

inline int CurrentYearMonth() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return st.wYear * 100 + st.wMonth;
}

inline View MakeView() {
    State s;
    {
        std::lock_guard lock(g_mutex);
        s = g_state;
    }
    View v;
    v.installed = std::wstring(L"DeskPulse ") + DESKPULSE_RELEASE_NAME + L" (" + DESKPULSE_VERSION_STRING + L")";
    v.installedPath = CurrentExePath();
    v.workingExePath = v.installedPath;
    v.backupPath = BackupPathForInstalled();
    v.lastCheck = FormatLocalTime(s.lastCheckUtc);
    v.lastAttempt = FormatLocalTime(s.lastAttemptUtc);
    v.status = StatusTextRu(static_cast<CheckStatus>(s.status));
    v.autoCheck = AutoCheckEnabled();
    v.checking = s.checking;
    v.downloading = s.downloading;
    v.cancelRequested = s.downloadCancelRequested;
    v.installing = s.installing;
    v.readyToInstall = s.readyToInstall;
    v.message = s.message;
    v.installResult = s.lastInstallResult;
    v.downloadedBytes = s.downloadBytes;
    v.totalBytes = s.downloadTotal > 0 ? s.downloadTotal : s.relAssetSize;
    v.downloadPercent = s.downloadPercent;
    Version installed;
    ParseVersionNumbers(WideToUtf8(InstalledVersionString()), &installed);
    Version rel;
    const bool releaseParsed = ParseStrictVersion(s.relTag, &rel);
    v.hasUpdate = releaseParsed && IsNewerVersion(rel, installed);
    if (releaseParsed) v.targetVersion = Utf8ToWide(VersionToString(rel));
    v.canCheck = !s.checking && !s.downloading && !s.installing;
    const bool exeOfficial = IsOfficialReleaseAssetUrl(s.relAssetUrl, kOfficialRepo, s.relTag, kExpectedAssetName);
    HashDecision hash;
    if (s.hashConflict) {
        hash.conflict = true;
    } else if (!s.expectedSha.empty()) {
        hash.expectedHex = s.expectedSha;
        hash.source = s.relDigest.empty() ? HashSource::ChecksumFile : HashSource::ReleaseDigest;
    }
    const bool sourceConfirmed = exeOfficial && releaseParsed && s.relAssetSize > 0 && s.relAssetSize <= kMaxExeBytes;
    const PolicyDecision dlPolicy = DecideDownloadPolicy(sourceConfirmed, hash);
    v.manualOnly = dlPolicy == PolicyDecision::ManualDownloadOnly;
    v.canDownload = v.hasUpdate && v.canCheck && dlPolicy == PolicyDecision::AllowAutoDownload;
    v.canInstall = v.readyToInstall && !s.installing && !s.downloading;
    v.canCancelDownload = s.downloading;
    v.canOpenRelease = !s.relTag.empty();
    if (v.hasUpdate) {
        v.releaseLine = Utf8ToWide(s.relTag) + L" · " + FormatIsoDate(s.relPublished) + L" · " + FormatSize(s.relAssetSize);
        v.sourceLine = L"github.com/DeskHunt/DeskPulse (HTTPS)";
        v.expectedSha = Utf8ToWide(s.expectedSha);
        if (s.hashConflict) v.hashLine = L"SHA-256: противоречивые данные релиза — загрузка и установка заблокированы";
        else if (!s.expectedSha.empty()) v.hashLine = L"SHA-256: " + Utf8ToWide(s.expectedSha);
        else if (s.sumsChecked) v.hashLine = L"SHA-256 не опубликован: автоматическая загрузка и установка недоступны, используйте отдельную кнопку страницы релиза";
        else v.hashLine = L"SHA-256: будет проверен после получения данных релиза";
        v.notes = MakeNotesPreview(s.relBody);
    }
    if (v.readyToInstall && !s.downloadedPath.empty()) {
        v.downloadedPath = s.downloadedPath;
        v.downloadedLine = L"Скачано и проверено: " + s.downloadedPath + L"\n" +
                           L"Версия " + (v.targetVersion.empty() ? Utf8ToWide(s.relTag) : v.targetVersion) +
                           L" · " + FormatSize(s.relAssetSize) + L" · SHA-256: " +
                           (s.downloadedSha.empty() ? Utf8ToWide(s.expectedSha) : s.downloadedSha);
    }
    if (v.downloading) {
        if (s.downloadCancelRequested) {
            v.message = L"Отмена загрузки…";
        } else if (s.downloadTotal > 0) {
            v.message = L"Загрузка… " + std::to_wstring(s.downloadPercent) + L"% (" +
                        FormatSize(s.downloadBytes) + L" из " + FormatSize(s.downloadTotal) + L")";
        } else {
            v.message = L"Загрузка…";
        }
    }
    return v;
}

// ── worker jobs ─────────────────────────────────────────────────────────────
inline void FinishJob(HANDLE threadHandle) {
    g_busy.store(false);
}

inline void ResolveSumsForRelease(State* work, UpdaterCore::Release* relOut) {
    // `work` holds the selected release; fetch SHA256SUMS.txt when the release
    // publishes it (official URL only) and combine with the API digest.
    const Asset* exe = FindAsset(*relOut, kExpectedAssetName);
    const Asset* sumsAsset = FindAsset(*relOut, kChecksumsAssetName);
    std::string sumsEntry;
    bool haveSumsEntry = false;
    if (sumsAsset && IsOfficialReleaseAssetUrl(sumsAsset->url, kOfficialRepo, work->relTag, kChecksumsAssetName) &&
        sumsAsset->size > 0 && sumsAsset->size <= 64 * 1024) {
        const HttpResult sumsRes = HttpGetUrl(Utf8ToWide(sumsAsset->url), 64 * 1024, 10000);
        work->sumsChecked = true;
        if (sumsRes.ok && sumsRes.status == 200) {
            std::map<std::string, std::string> parsed;
            if (ParseSha256Sums(sumsRes.body, &parsed)) {
                auto it = parsed.find(kExpectedAssetName);
                if (it != parsed.end()) {
                    sumsEntry = it->second;
                    haveSumsEntry = true;
                }
            } else {
                work->hashConflict = true;  // malformed checksum manifest
            }
        }
    }
    if (exe) {
        const HashDecision hd = ResolveExpectedSha256(*exe, haveSumsEntry ? &sumsEntry : nullptr);
        if (hd.conflict) {
            work->hashConflict = true;
            work->expectedSha.clear();
        } else if (hd.present()) {
            work->expectedSha = hd.expectedHex;
            work->hashConflict = false;
        } else {
            work->expectedSha.clear();
        }
    }
}

inline DWORD WINAPI CheckThreadProc(LPVOID param) {
    const bool autoCheck = param != nullptr;
    const std::string installedUtf8 = WideToUtf8(InstalledVersionString());
    Version installed;
    ParseVersionNumbers(installedUtf8, &installed);

    State work;
    {
        std::lock_guard lock(g_mutex);
        work = g_state;
    }
    work.checking = true;
    work.message.clear();
    work.lastError.clear();
    UpdateLog(L"Check started: auto=%d installed=%ls api=%ls", autoCheck ? 1 : 0,
              Utf8ToWide(installedUtf8).c_str(), kReleasesApiUrl);

    const HttpResult res = HttpGetUrl(kReleasesApiUrl, 4u * 1024u * 1024u);
    CheckStatus status = CheckStatus::CheckFailed;
    std::string detail;
    std::string notes;
    if (!res.ok) {
        if (res.winhttpError == ERROR_MORE_DATA) {
            status = CheckStatus::ReleaseInfoFailed;
            detail = "response too large";
        } else {
            status = CheckStatus::Offline;
            detail = "winhttp error " + std::to_string(res.winhttpError);
        }
    } else if (res.status != 200) {
        status = CheckStatus::ReleaseInfoFailed;
        detail = "http " + std::to_string(res.status);
    } else {
        std::vector<Release> releases;
        std::string err;
        if (!ParseReleasesJson(res.body, &releases, &err)) {
            status = CheckStatus::ReleaseInfoFailed;
            detail = err;
        } else {
            const Release* latest = SelectLatestStable(releases);
            if (!latest) {
                status = CheckStatus::ReleaseInfoFailed;
                detail = "no eligible stable release";
            } else {
                work.relTag = latest->tag;
                work.relName = latest->name;
                work.relPublished = latest->publishedAt;
                work.relBody = latest->body;
                work.relHtml = latest->htmlUrl;
                work.relAssetSize = 0;
                work.relAssetUrl.clear();
                work.relDigest.clear();
                work.expectedSha.clear();
                work.hashConflict = false;
                work.sumsChecked = false;
                if (const Asset* exe = FindAsset(*latest, kExpectedAssetName)) {
                    work.relAssetUrl = exe->url;
                    work.relDigest = exe->digest;
                    work.relAssetSize = exe->size;
                }
                if (IsNewerVersion(latest->version, installed)) {
                    status = CheckStatus::UpdateAvailable;
                    detail = latest->tag;
                    Release copy = *latest;
                    State sumsWork = work;
                    ResolveSumsForRelease(&sumsWork, &copy);
                    work.expectedSha = sumsWork.expectedSha;
                    work.hashConflict = sumsWork.hashConflict;
                    work.sumsChecked = sumsWork.sumsChecked;
                } else {
                    status = CheckStatus::UpToDate;
                    detail = latest->tag;
                }
            }
        }
    }
    UpdateLog(L"Check response: ok=%d http=%lu winhttpError=%lu bytes=%zu parsedStatus=%d detail=%hs tag=%hs assetSize=%lld expectedSha=%hs conflict=%d",
              res.ok ? 1 : 0, res.status, res.winhttpError, res.body.size(), static_cast<int>(status),
              detail.c_str(), work.relTag.c_str(), work.relAssetSize,
              work.expectedSha.empty() ? "" : work.expectedSha.c_str(), work.hashConflict ? 1 : 0);

    {
        std::lock_guard lock(g_mutex);
        const bool sameRelease = g_state.relTag == work.relTag;
        const long long now = static_cast<long long>(time(nullptr));
        const bool checkSucceeded = status == CheckStatus::UpdateAvailable || status == CheckStatus::UpToDate;
        g_state.relTag = work.relTag;
        g_state.relName = work.relName;
        g_state.relPublished = work.relPublished;
        g_state.relBody = work.relBody;
        g_state.relHtml = work.relHtml;
        g_state.relAssetSize = work.relAssetSize;
        g_state.relAssetUrl = work.relAssetUrl;
        g_state.relDigest = work.relDigest;
        g_state.expectedSha = work.expectedSha;
        g_state.hashConflict = work.hashConflict;
        g_state.sumsChecked = work.sumsChecked;
        g_state.status = static_cast<int>(status);
        g_state.detail = detail;
        g_state.lastAttemptUtc = now;
        if (checkSucceeded) g_state.lastCheckUtc = now;
        if (autoCheck) g_state.lastAutoYm = CurrentYearMonth();
        // A fresh check invalidates any previously downloaded file for an older tag.
        if (!sameRelease) {
            g_state.readyToInstall = false;
            g_state.downloadedPath.clear();
            g_state.downloadedSha.clear();
        }
        g_state.checking = false;
        g_state.message.clear();
        if (status == CheckStatus::UpdateAvailable) {
            const bool blockedBySource = !IsOfficialReleaseAssetUrl(g_state.relAssetUrl, kOfficialRepo, g_state.relTag, kExpectedAssetName);
            if (blockedBySource) g_state.message = L"Источник обновления не подтверждён — загрузка заблокирована.";
            else if (g_state.hashConflict) g_state.message = L"Данные SHA-256 противоречивы — загрузка и установка заблокированы.";
            else if (g_state.expectedSha.empty()) g_state.message = L"SHA-256 не опубликован: автоматическая загрузка и установка недоступны. Откройте страницу релиза отдельной кнопкой.";
            else g_state.message = L"Доступна версия " + Utf8ToWide(g_state.relTag) + L". Нажмите «Скачать обновление» — файл будет сохранён в «Загрузки» и проверен по SHA-256.";
        } else if (status == CheckStatus::UpToDate) {
            g_state.message = L"Проверка завершена: установлена последняя версия.";
        } else if (status == CheckStatus::Offline) {
            g_state.message = L"Нет подключения к интернету. Проверьте соединение и повторите проверку.";
        } else {
            g_state.message = L"Не удалось получить сведения о релизе с GitHub. Подробности в журнале обновлений.";
        }
    }
    UpdateLog(L"Check finished: status=%ls detail=%hs lastAttemptUtc=%lld",
              StatusTextRu(status), detail.c_str(), static_cast<long long>(time(nullptr)));
    SaveStateFile();
    g_busy.store(false);
    Notify();
    return 0;
}

inline bool ReverifyDownloadedFile(const std::wstring& path, const std::string& expectedSha, const std::string& relTag,
                                   long long expectedSize, std::wstring* error) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        if (error) *error = L"Загруженный файл не найден";
        return false;
    }
    const ULONGLONG size = (static_cast<ULONGLONG>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
    if (size == 0 || size > static_cast<ULONGLONG>(kMaxExeBytes) || (expectedSize > 0 && size != static_cast<ULONGLONG>(expectedSize))) {
        UpdateLog(L"Verify failed: size actual=%llu expected=%lld file=%ls", size, expectedSize, path.c_str());
        if (error) *error = L"Размер загруженного файла не совпадает с ожидаемым";
        return false;
    }
    std::string actual;
    std::wstring why;
    if (!UpdaterWin::Sha256FileHex(path, &actual, &why)) {
        UpdateLog(L"Verify failed: SHA-256 computation error=%ls file=%ls", why.c_str(), path.c_str());
        if (error) *error = L"Не удалось вычислить SHA-256 загруженного файла";
        return false;
    }
    if (actual != expectedSha) {
        UpdateLog(L"Verify failed: SHA-256 actual=%hs expected=%hs file=%ls size=%llu", actual.c_str(), expectedSha.c_str(), path.c_str(), size);
        if (error) *error = L"Хеш SHA-256 не совпадает — установка заблокирована, временный файл удалён";
        return false;
    }
    if (!UpdaterWin::VerifyPeFileX64(path, &why)) {
        UpdateLog(L"Verify failed: PE check=%ls file=%ls", why.c_str(), path.c_str());
        if (error) *error = L"Файл не является x64 PE-приложением: " + why;
        return false;
    }
    Version want;
    if (!ParseStrictVersion(relTag, &want)) {
        UpdateLog(L"Verify failed: invalid release tag=%hs", relTag.c_str());
        if (error) *error = L"Некорректная версия релиза";
        return false;
    }
    if (!UpdaterWin::VerifyProductAndVersion(path, VersionToString(want), &why)) {
        UpdateLog(L"Verify failed: product/version check=%ls file=%ls expected=%ls", why.c_str(), path.c_str(), Utf8ToWide(VersionToString(want)).c_str());
        if (error) *error = L"Проверка продукта/версии не пройдена: " + why;
        return false;
    }
    UpdateLog(L"Verify ok: file=%ls size=%llu sha256=%hs version=%ls", path.c_str(), size, actual.c_str(), Utf8ToWide(VersionToString(want)).c_str());
    return true;
}

inline DWORD WINAPI DownloadThreadProc(LPVOID) {
    State work;
    {
        std::lock_guard lock(g_mutex);
        work = g_state;
    }
    auto failDownload = [&](const std::wstring& message) {
        {
            std::lock_guard lock(g_mutex);
            g_state.downloading = false;
            g_state.downloadCancelRequested = false;
            g_state.readyToInstall = false;
            g_state.downloadedPath.clear();
            g_state.downloadedSha.clear();
            g_state.message = message;
        }
        UpdateLog(L"Download failed: %ls", message.c_str());
        SaveStateFile();
        g_busy.store(false);
        Notify();
    };

    std::wstring error;
    const Asset asset{work.relTag, work.relAssetUrl, work.relDigest, work.relAssetSize};
    const bool official = IsOfficialReleaseAssetUrl(asset.url, kOfficialRepo, work.relTag, kExpectedAssetName);
    HashDecision hash;
    if (work.hashConflict) {
        hash.conflict = true;
    } else if (!work.expectedSha.empty()) {
        hash.expectedHex = work.expectedSha;
        hash.source = work.relDigest.empty() ? HashSource::ChecksumFile : HashSource::ReleaseDigest;
    }
    const PolicyDecision policy = DecideDownloadPolicy(official, hash);
    if (policy != PolicyDecision::AllowAutoDownload) {
        failDownload(policy == PolicyDecision::ManualDownloadOnly
                         ? L"SHA-256 не опубликован: автоматическая загрузка недоступна. Откройте страницу релиза отдельной кнопкой."
                         : (policy == PolicyDecision::BlockConflict
                                ? L"Данные SHA-256 противоречивы — загрузка заблокирована."
                                : L"Источник обновления не подтверждён — загрузка заблокирована."));
        return 0;
    }
    const std::string fileNameUtf8 = UpdateDownloadFileName(work.relTag);
    if (fileNameUtf8.empty()) {
        failDownload(L"Некорректная версия релиза для имени файла.");
        return 0;
    }
    const std::wstring downloads = DownloadsDir();
    if (downloads.empty()) {
        failDownload(L"Не удалось определить папку «Загрузки» Windows.");
        return 0;
    }
    UpdaterWin::EnsureDirectoryTree(downloads);
    const std::wstring finalPath = downloads + L"\\" + Utf8ToWide(fileNameUtf8);
    const std::wstring partPath = finalPath + L".part";
    UpdateLog(L"Download begin: url=%ls target=%ls expectedSize=%lld expectedSha=%hs",
              Utf8ToWide(asset.url).c_str(), finalPath.c_str(), work.relAssetSize, hash.expectedHex.c_str());

    // Re-download safety: a matching verified file in Downloads is reused;
    // an existing invalid file with our exact name is removed (quarantined by
    // deletion) before creating the temporary partial file.
    if (UpdaterWin::PathExists(finalPath)) {
        std::wstring existingError;
        if (ReverifyDownloadedFile(finalPath, hash.expectedHex, work.relTag, work.relAssetSize, &existingError)) {
            {
                std::lock_guard lock(g_mutex);
                g_state.downloading = false;
                g_state.downloadCancelRequested = false;
                g_state.readyToInstall = true;
                g_state.downloadedPath = finalPath;
                g_state.downloadedSha = Utf8ToWide(hash.expectedHex);
                g_state.downloadPercent = 100;
                g_state.downloadBytes = work.relAssetSize;
                g_state.downloadTotal = work.relAssetSize;
                g_state.message = L"Обновление уже скачано и проверено: " + finalPath +
                                  L" · версия " + Utf8ToWide(work.relTag) + L" · " + FormatSize(work.relAssetSize) +
                                  L" · SHA-256: " + Utf8ToWide(hash.expectedHex) +
                                  L". Установка начнётся только после подтверждения.";
            }
            UpdateLog(L"Download reused existing verified file: %ls", finalPath.c_str());
            SaveStateFile();
            g_busy.store(false);
            Notify();
            return 0;
        }
        UpdateLog(L"Existing file failed verification (%ls); removing invalid file: %ls",
                  existingError.c_str(), finalPath.c_str());
        DeleteFileW(finalPath.c_str());
    }
    DeleteFileW(partPath.c_str());
    // Disk-space guard: need the file plus ~20 MB headroom for the backup.
    ULARGE_INTEGER freeBytes{};
    if (!GetDiskFreeSpaceExW(downloads.c_str(), &freeBytes, nullptr, nullptr) ||
        freeBytes.QuadPart < static_cast<ULONGLONG>(work.relAssetSize) + 20ULL * 1024ULL * 1024ULL) {
        failDownload(L"Недостаточно места на диске для загрузки и резервной копии.");
        return 0;
    }
    long long lastReported = -1;
    auto progress = [&](long long done, long long total) {
        const long long effectiveTotal = total > 0 ? total : work.relAssetSize;
        if (effectiveTotal <= 0) return;
        const int pct = static_cast<int>((done * 100) / effectiveTotal);
        const ULONGLONG now = GetTickCount64();
        static ULONGLONG lastTick = 0;
        if (pct == lastReported && now - lastTick < 120 && done != effectiveTotal) return;
        if (now - lastTick < 120 && done != effectiveTotal && pct != 100) return;
        lastReported = pct;
        lastTick = now;
        {
            std::lock_guard lock(g_mutex);
            g_state.downloadBytes = done;
            g_state.downloadTotal = effectiveTotal;
            g_state.downloadPercent = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
            g_state.message = L"Загрузка… " + std::to_wstring(g_state.downloadPercent) + L"% (" +
                              FormatSize(done) + L" из " + FormatSize(effectiveTotal) + L")";
        }
        Notify();
    };
    DWORD winhttpErr = 0, httpStatus = 0;
    const bool downloaded = DownloadAssetToFile(Utf8ToWide(asset.url), partPath, work.relAssetSize,
                                                g_downloadCancelEvent, progress, &winhttpErr, &httpStatus, &error);
    const bool cancelled = g_downloadCancelEvent && WaitForSingleObject(g_downloadCancelEvent, 0) == WAIT_OBJECT_0;
    UpdateLog(L"Download network finished: ok=%d cancelled=%d httpStatus=%lu winhttpError=%lu error=%ls",
              downloaded ? 1 : 0, cancelled ? 1 : 0, httpStatus, winhttpErr, error.c_str());
    if (!downloaded) {
        DeleteFileW(partPath.c_str());
        const bool offline = IsConnectivityError(winhttpErr);
        failDownload(cancelled ? L"Загрузка отменена. Частичный файл удалён."
                               : (offline ? L"Загрузка не удалась: нет подключения к интернету."
                                          : L"Загрузка не удалась: " + (error.empty() ? L"ошибка сети" : error)));
        return 0;
    }
    // Verify the temporary file (size, SHA-256, x64 PE, product/version) before
    // it becomes the visible final file in Downloads.
    std::wstring verifyError;
    if (!ReverifyDownloadedFile(partPath, hash.expectedHex, work.relTag, work.relAssetSize, &verifyError)) {
        DeleteFileW(partPath.c_str());
        failDownload(verifyError + L". Временный файл удалён.");
        return 0;
    }
    if (!MoveFileExW(partPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD e = GetLastError();
        DeleteFileW(partPath.c_str());
        failDownload(L"Не удалось сохранить проверенный файл в «Загрузки» (ошибка " + std::to_wstring(e) + L").");
        return 0;
    }
    std::wstring finalCheckError;
    if (!ReverifyDownloadedFile(finalPath, hash.expectedHex, work.relTag, work.relAssetSize, &finalCheckError)) {
        DeleteFileW(finalPath.c_str());
        failDownload(finalCheckError + L". Файл удалён из «Загрузок».");
        return 0;
    }
    {
        std::lock_guard lock(g_mutex);
        g_state.downloading = false;
        g_state.downloadCancelRequested = false;
        g_state.readyToInstall = true;
        g_state.downloadedPath = finalPath;
        g_state.downloadedSha = Utf8ToWide(hash.expectedHex);
        g_state.downloadPercent = 100;
        g_state.downloadBytes = work.relAssetSize;
        g_state.downloadTotal = work.relAssetSize;
        g_state.message = L"Обновление скачано и проверено: " + finalPath +
                          L" · версия " + Utf8ToWide(work.relTag) + L" · " + FormatSize(work.relAssetSize) +
                          L" · SHA-256: " + Utf8ToWide(hash.expectedHex) +
                          L". Установка начнётся только после подтверждения.";
    }
    UpdateLog(L"Download verified and saved: path=%ls size=%lld sha256=%hs version=%ls",
              finalPath.c_str(), work.relAssetSize, hash.expectedHex.c_str(), Utf8ToWide(work.relTag).c_str());
    SaveStateFile();
    g_busy.store(false);
    Notify();
    return 0;
}

inline bool JoinFinishedThread() {
    if (g_thread && WaitForSingleObject(g_thread, 0) == WAIT_OBJECT_0) {
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    return g_thread == nullptr;
}

inline bool StartWorker(LPTHREAD_START_ROUTINE proc, LPVOID param) {
    if (!JoinFinishedThread()) return false;
    g_busy.store(true);
    g_thread = CreateThread(nullptr, 0, proc, param, 0, nullptr);
    if (!g_thread) {
        g_busy.store(false);
        return false;
    }
    return true;
}

inline void Init(std::function<void()> notify, std::function<void()> exitForUpdate) {
    g_notify = std::move(notify);
    g_exitForUpdate = std::move(exitForUpdate);
    if (!g_stopEvent) g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_downloadCancelEvent) g_downloadCancelEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool load = false;
    {
        std::lock_guard lock(g_mutex);
        load = !g_state.initialized;
        g_state.initialized = true;
    }
    if (load) {
        LoadStateFile();
        LoadInstallResult();
        {
            // After installing the downloaded release, the persisted check
            // result can describe that same release as "available". Reconcile
            // it with the actual running EXE version on startup.
            std::lock_guard lock(g_mutex);
            Version installed, rel;
            ParseVersionNumbers(WideToUtf8(InstalledVersionString()), &installed);
            if (ParseStrictVersion(g_state.relTag, &rel) && !IsNewerVersion(rel, installed) &&
                g_state.status == static_cast<int>(CheckStatus::UpdateAvailable)) {
                g_state.status = static_cast<int>(CheckStatus::UpToDate);
                g_state.detail = g_state.relTag;
            }
        }
        SaveStateFile();
        // Remove stale partial downloads from an earlier session; readyToInstall
        // is always false after a restart. The verified file in Downloads stays.
        WIN32_FIND_DATAW fd{};
        HANDLE find = FindFirstFileW((UpdateDir() + L"\\*.download.exe").c_str(), &fd);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                    DeleteFileW((UpdateDir() + L"\\" + fd.cFileName).c_str());
                }
            } while (FindNextFileW(find, &fd));
            FindClose(find);
        }
        const std::wstring downloads = DownloadsDir();
        if (!downloads.empty()) {
            WIN32_FIND_DATAW dfd{};
            HANDLE df = FindFirstFileW((downloads + L"\\DeskPulse-*.exe.part").c_str(), &dfd);
            if (df != INVALID_HANDLE_VALUE) {
                do {
                    if (!(dfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                        DeleteFileW((downloads + L"\\" + dfd.cFileName).c_str());
                    }
                } while (FindNextFileW(df, &dfd));
                FindClose(df);
            }
        }
    }
}

inline void Shutdown() {
    if (g_downloadCancelEvent) SetEvent(g_downloadCancelEvent);
    if (g_stopEvent) SetEvent(g_stopEvent);
    if (g_thread) {
        WaitForSingleObject(g_thread, 5000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    if (g_stopEvent) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
    if (g_downloadCancelEvent) {
        CloseHandle(g_downloadCancelEvent);
        g_downloadCancelEvent = nullptr;
    }
}

// Manual check: guarded against repeated clicks / parallel runs.
inline bool RequestCheck(bool autoCheck) {
    if (g_busy.exchange(true)) return false;  // a check or download is already running
    if (!g_stopEvent) g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    {
        std::lock_guard lock(g_mutex);
        g_state.checking = true;
        g_state.status = static_cast<int>(CheckStatus::Checking);
        g_state.message.clear();
    }
    Notify();
    g_busy.store(false);  // StartWorker re-sets it under the single-thread guard below
    // Re-use the busy flag as the single-worker gate; this section is only
    // entered by the UI thread, never concurrently.
    if (!StartWorker(CheckThreadProc, autoCheck ? reinterpret_cast<LPVOID>(1) : nullptr)) {
        std::lock_guard lock(g_mutex);
        g_state.checking = false;
        g_state.status = static_cast<int>(CheckStatus::CheckFailed);
        g_state.message = L"Не удалось запустить проверку обновлений.";
        Notify();
        return false;
    }
    return true;
}

// Called once at startup (tray-owner process). Performs a monthly check only if
// enabled and the current calendar month has not been checked yet; a missed
// month is caught up at the next launch. Only fetches info.
inline void StartupMonthlyCheck() {
    if (!AutoCheckEnabled()) return;
    State s;
    {
        std::lock_guard lock(g_mutex);
        s = g_state;
    }
    const int ym = CurrentYearMonth();
    if (!Srm::ShouldRunMonthlyCheck(true, s.lastAutoYm, ym)) return;
    RequestCheck(true);
}

inline void OpenReleasePage() {
    State s;
    {
        std::lock_guard lock(g_mutex);
        s = g_state;
    }
    std::wstring url = Utf8ToWide(s.relHtml);
    if (!s.relTag.empty() && !IsOfficialReleasePageUrl(url)) url = OfficialReleasePageUrl(s.relTag);
    if (!IsOfficialReleasePageUrl(url)) return;
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// Explicit user action "Скачать". Saves the official release EXE into the
// Windows Downloads Known Folder, verifies it and only then allows install.
// A release without trusted SHA-256 metadata is blocked here; the separate
// "Открыть страницу релиза" button is the only place that opens GitHub.
inline bool RequestDownload() {
    State s;
    {
        std::lock_guard lock(g_mutex);
        s = g_state;
    }
    Version installed, rel;
    ParseVersionNumbers(WideToUtf8(InstalledVersionString()), &installed);
    if (!ParseStrictVersion(s.relTag, &rel) || !IsNewerVersion(rel, installed)) {
        std::lock_guard lock(g_mutex);
        g_state.message = L"Нет доступного обновления для загрузки.";
        Notify();
        return false;
    }
    if (g_busy.load()) {
        {
            std::lock_guard lock(g_mutex);
            if (!g_state.downloading) g_state.message = L"Дождитесь завершения текущей операции.";
        }
        Notify();
        return false;
    }
    const bool official = IsOfficialReleaseAssetUrl(s.relAssetUrl, kOfficialRepo, s.relTag, kExpectedAssetName) &&
                          s.relAssetSize > 0 && s.relAssetSize <= kMaxExeBytes;
    HashDecision hash;
    if (s.hashConflict) hash.conflict = true;
    else if (!s.expectedSha.empty()) {
        hash.expectedHex = s.expectedSha;
        hash.source = s.relDigest.empty() ? HashSource::ChecksumFile : HashSource::ReleaseDigest;
    }
    const PolicyDecision policy = DecideDownloadPolicy(official, hash);
    if (policy == PolicyDecision::ManualDownloadOnly) {
        {
            std::lock_guard lock(g_mutex);
            g_state.message = L"SHA-256 не опубликован: автоматическая загрузка и установка недоступны. Откройте страницу релиза отдельной кнопкой и скачайте файл вручную.";
        }
        UpdateLog(L"Download blocked: no trusted SHA-256 metadata for %hs", s.relTag.c_str());
        Notify();
        return false;
    }
    if (policy != PolicyDecision::AllowAutoDownload) {
        {
            std::lock_guard lock(g_mutex);
            g_state.message = policy == PolicyDecision::BlockConflict
                ? L"Данные SHA-256 противоречивы — загрузка заблокирована."
                : L"Источник обновления не подтверждён — загрузка заблокирована.";
        }
        UpdateLog(L"Download blocked: policy=%d tag=%hs", static_cast<int>(policy), s.relTag.c_str());
        Notify();
        return false;
    }
    {
        std::lock_guard lock(g_mutex);
        g_state.downloading = true;
        g_state.downloadCancelRequested = false;
        g_state.downloadPercent = 0;
        g_state.downloadBytes = 0;
        g_state.downloadTotal = s.relAssetSize;
        g_state.readyToInstall = false;
        g_state.downloadedPath.clear();
        g_state.downloadedSha.clear();
        g_state.message = L"Подготовка загрузки…";
    }
    if (g_downloadCancelEvent) ResetEvent(g_downloadCancelEvent);
    if (!StartWorker(DownloadThreadProc, nullptr)) {
        {
            std::lock_guard lock(g_mutex);
            g_state.downloading = false;
            g_state.message = L"Не удалось запустить загрузку.";
        }
        Notify();
        return false;
    }
    UpdateLog(L"Download requested: tag=%hs url=%ls", s.relTag.c_str(), Utf8ToWide(s.relAssetUrl).c_str());
    Notify();
    return true;
}

inline bool RequestCancelDownload() {
    bool downloading = false;
    {
        std::lock_guard lock(g_mutex);
        downloading = g_state.downloading;
        if (downloading) {
            g_state.downloadCancelRequested = true;
            g_state.message = L"Отмена загрузки…";
        }
    }
    if (!downloading) return false;
    if (g_downloadCancelEvent) SetEvent(g_downloadCancelEvent);
    UpdateLog(L"Download cancel requested");
    Notify();
    return true;
}

// Re-verifies the downloaded file and launches the temporary helper. The UI
// must already have obtained explicit confirmation from the user. The current
// process is asked to exit only after the helper has signalled that its
// arguments were validated and it is ready to wait for DeskPulse to close.
inline bool RequestInstall(std::wstring* error) {
    auto fail = [&](const std::wstring& msg) {
        UpdateLog(L"Install rejected: %ls", msg.c_str());
        if (error) *error = msg;
        {
            std::lock_guard lock(g_mutex);
            g_state.installing = false;
            g_state.message = msg;
        }
        Notify();
        return false;
    };
    State s;
    {
        std::lock_guard lock(g_mutex);
        s = g_state;
    }
    if (s.installing) return fail(L"Установка уже запущена.");
    if (!s.readyToInstall || s.downloadedPath.empty() || s.expectedSha.empty() || g_busy.load()) {
        return fail(L"Нет проверенного файла обновления для установки.");
    }
    Version rel;
    if (!ParseStrictVersion(s.relTag, &rel)) return fail(L"Некорректная версия релиза.");
    const std::string numericVersion = VersionToString(rel);
    std::wstring verifyError;
    if (!ReverifyDownloadedFile(s.downloadedPath, s.expectedSha, s.relTag, s.relAssetSize, &verifyError)) {
        DeleteFileW(s.downloadedPath.c_str());
        {
            std::lock_guard lock(g_mutex);
            g_state.readyToInstall = false;
            g_state.downloadedPath.clear();
            g_state.downloadedSha.clear();
            g_state.message = verifyError;
        }
        return fail(verifyError);
    }
    UpdateLog(L"Install pre-check passed: file=%ls version=%hs sha256=%hs size=%lld",
              s.downloadedPath.c_str(), numericVersion.c_str(), s.expectedSha.c_str(), s.relAssetSize);

    // Extract the embedded helper to %TEMP%\DeskPulseUpdate\<pid>\.
    HMODULE self = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(IDR_UPDATER_HELPER), RT_RCDATA);
    HGLOBAL loaded = res ? LoadResource(self, res) : nullptr;
    const void* bytes = loaded ? LockResource(loaded) : nullptr;
    const DWORD size = res ? SizeofResource(self, res) : 0;
    if (!bytes || size < 1024) return fail(L"Встроенный помощник установки не найден в сборке.");
    wchar_t tempBase[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tempBase) == 0) return fail(L"Не удалось определить папку TEMP.");
    const std::wstring helperDir = std::wstring(tempBase) + L"DeskPulseUpdate\\" + std::to_wstring(GetCurrentProcessId());
    UpdaterWin::EnsureDirectoryTree(helperDir);
    const std::wstring helperPath = helperDir + L"\\DeskPulseUpdater.exe";
    HANDLE hf = CreateFileW(helperPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        return fail(L"Не удалось записать помощник установки (нет прав или места на диске).");
    }
    DWORD written = 0;
    const BOOL wrote = WriteFile(hf, bytes, size, &written, nullptr);
    CloseHandle(hf);
    if (!wrote || written != size) {
        DeleteFileW(helperPath.c_str());
        return fail(L"Не удалось записать помощник установки.");
    }
    const std::wstring target = CurrentExePath();
    if (target.empty()) {
        DeleteFileW(helperPath.c_str());
        return fail(L"Не удалось определить путь к исполняемому файлу.");
    }
    const std::wstring backup = BackupPathForInstalled();
    const std::wstring logPath = UpdateDir() + L"\\install.log";
    const std::wstring resultPath = InstallResultPath();
    UpdaterWin::EnsureDirectoryTree(UpdateDir());
    UpdaterWin::EnsureDirectoryTree(BackupDir());
    const std::wstring readyName = L"Local\\DeskPulseUpdaterHelperReady-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    HANDLE readyEvent = CreateEventW(nullptr, TRUE, FALSE, readyName.c_str());
    if (!readyEvent) {
        const DWORD e = GetLastError();
        DeleteFileW(helperPath.c_str());
        return fail(L"Не удалось создать событие готовности помощника (" + std::to_wstring(e) + L").");
    }
    std::wstring cmd = L"\"" + helperPath + L"\" --pid " + std::to_wstring(GetCurrentProcessId()) +
                       L" --target \"" + target + L"\" --source \"" + s.downloadedPath + L"\" --backup \"" + backup +
                       L"\" --sha256 " + Utf8ToWide(s.expectedSha) + L" --version " + Utf8ToWide(numericVersion) +
                       L" --size " + std::to_wstring(s.relAssetSize) +
                       L" --log \"" + logPath + L"\" --result \"" + resultPath + L"\" --ready \"" + readyName + L"\"";
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(helperPath.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        helperDir.c_str(), &si, &pi)) {
        const DWORD e = GetLastError();
        CloseHandle(readyEvent);
        DeleteFileW(helperPath.c_str());
        return fail(L"Не удалось запустить помощник установки (" + std::to_wstring(e) + L").");
    }
    UpdateLog(L"Helper process created: pid=%lu helper=%ls (waiting for ready event)", pi.dwProcessId, helperPath.c_str());
    {
        std::lock_guard lock(g_mutex);
        g_state.installing = true;
        g_state.message = L"Подготовка помощника установки…";
    }
    Notify();
    HANDLE waits[2] = {pi.hProcess, readyEvent};
    const DWORD wr = WaitForMultipleObjects(2, waits, FALSE, 5000);
    const bool ready = wr == WAIT_OBJECT_0 + 1 && WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT;
    if (!ready) {
        DWORD exitCode = 0;
        if (wr == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &exitCode);
        if (wr == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 99);
            WaitForSingleObject(pi.hProcess, 2000);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(readyEvent);
        DeleteFileW(helperPath.c_str());
        std::wstring msg = wr == WAIT_OBJECT_0
            ? L"Помощник установки завершился до подтверждения готовности (код " + std::to_wstring(exitCode) + L")."
            : (wr == WAIT_TIMEOUT ? L"Помощник установки не подтвердил готовность за 5 секунд."
                                  : L"Ожидание готовности помощника установки завершилось ошибкой.");
        UpdateLog(L"Helper not ready: wait=%lu exitCode=%lu helper=%ls", wr, exitCode, helperPath.c_str());
        return fail(msg + L" Текущая версия не закрыта.");
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(readyEvent);
    {
        std::lock_guard lock(g_mutex);
        g_state.installing = true;
        g_state.message = L"Установка: помощник готов, DeskPulse закрывается, затем будет запущена новая версия…";
    }
    UpdateLog(L"Install prepared: helperPid=%lu target=%ls source=%ls backup=%ls version=%hs sha256=%hs",
              pi.dwProcessId, target.c_str(), s.downloadedPath.c_str(), backup.c_str(),
              numericVersion.c_str(), s.expectedSha.c_str());
    Notify();
    // Ask the application to exit cleanly only after the helper is ready; the
    // helper waits for every DeskPulse.exe process to end, then swaps the file.
    if (g_exitForUpdate) g_exitForUpdate();
    return true;
}

}  // namespace DeskPulse::Updater
