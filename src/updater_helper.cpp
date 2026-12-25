// DeskPulseUpdater.exe — temporary install helper.
// Extracted from DeskPulse.exe into %TEMP%\DeskPulseUpdate\<pid>\ only when
// the user confirms an update installation. It validates its arguments,
// signals readiness to the running DeskPulse, waits for every DeskPulse.exe
// process to exit, re-verifies the downloaded file (SHA-256, size, x64 PE,
// product, version), backs up the current EXE, replaces it atomically,
// launches the new version, confirms initialization (ready event from 1.1.4+,
// or a responding window for older builds), and rolls back to the backup if
// anything fails. It then exits; there is no persistent updater service.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <cstdio>
#include <string>
#include <vector>
#include "updater_core.h"
#include "updater_win.h"

namespace {

std::wstring g_logPath;
std::wstring g_resultPath;
std::wstring g_target;
std::wstring g_source;
std::wstring g_backup;
std::wstring g_version;
std::wstring g_sha;

void Log(const wchar_t* fmt, ...) {
    if (g_logPath.empty()) return;
    wchar_t line[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(line, _countof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t full[2200] = {};
    swprintf_s(full, L"[%04u-%02u-%02u %02u:%02u:%02u] %ls\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, line);
    const std::string bytes = DeskPulse::UpdaterCore::WideToUtf8(full);
    HANDLE h = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
        CloseHandle(h);
    }
}

void WriteResult(const wchar_t* status, const wchar_t* message, const std::wstring& extra = L"") {
    if (g_resultPath.empty()) return;
    std::wstring text;
    auto add = [&](const wchar_t* key, const std::wstring& value) {
        text += key;
        text += L'=';
        for (wchar_t c : value) {
            // Keep one key=value per line for the simple reader in updater.h.
            text.push_back((c == L'\r' || c == L'\n') ? L' ' : c);
        }
        text += L"\r\n";
    };
    add(L"Status", status ? status : L"failed");
    add(L"Message", message ? message : L"");
    add(L"Version", g_version);
    add(L"Path", g_target);
    add(L"Source", g_source);
    add(L"Backup", g_backup);
    if (!extra.empty()) add(L"Extra", extra);
    const std::string bytes = DeskPulse::UpdaterCore::WideToUtf8(text);
    HANDLE h = CreateFileW(g_resultPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    CloseHandle(h);
}

bool HasArg(const std::wstring& name, std::wstring* value) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    if (argv) {
        for (int i = 1; i + 1 < argc; ++i) {
            if (_wcsicmp(argv[i], name.c_str()) == 0) {
                *value = argv[i + 1];
                found = true;
                break;
            }
        }
        LocalFree(argv);
    }
    return found;
}

bool AnyOtherDeskPulseRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    const DWORD self = GetCurrentProcessId();
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID != self && _wcsicmp(pe.szExeFile, L"DeskPulse.exe") == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

bool WaitForAllDeskPulseExit(DWORD originalPid, DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    if (originalPid != 0) {
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, originalPid);
        if (p) {
            const DWORD left = static_cast<DWORD>(deadline > GetTickCount64() ? deadline - GetTickCount64() : 0);
            WaitForSingleObject(p, left);
            CloseHandle(p);
        }
    }
    for (;;) {
        if (!AnyOtherDeskPulseRunning()) return true;
        if (GetTickCount64() >= deadline) return false;
        Sleep(200);
    }
}

bool Launch(const std::wstring& exe, const std::wstring& extraArgs, PROCESS_INFORMATION* pi, std::wstring* error) {
    std::wstring cmd = L"\"" + exe + L"\"";
    if (!extraArgs.empty()) cmd += L" " + extraArgs;
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    const std::wstring dir = DeskPulse::UpdaterWin::DirectoryOf(exe);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION local{};
    const BOOL ok = CreateProcessW(exe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                   dir.empty() ? nullptr : dir.c_str(), &si, &local);
    if (!ok) {
        if (error) *error = L"CreateProcess failed (" + std::to_wstring(GetLastError()) + L")";
        return false;
    }
    if (pi) *pi = local;
    else {
        CloseHandle(local.hThread);
        CloseHandle(local.hProcess);
    }
    return true;
}

int Fail(int code, const wchar_t* message) {
    Log(L"RESULT failure code=%d: %ls", code, message);
    return code;
}

int FailWrite(int code, const wchar_t* message) {
    WriteResult(L"failed", message);
    return Fail(code, message);
}

// After the old process exited and before the installed EXE was replaced,
// failure must leave the user with a working previous version.
int FailAfterExit(int code, const wchar_t* message) {
    Log(L"Failure after old process exit: code=%d: %ls", code, message);
    WriteResult(L"failed", message);
    if (DeskPulse::UpdaterWin::PathExists(g_target)) {
        std::wstring err;
        if (Launch(g_target, L"", nullptr, &err)) Log(L"Previous version relaunched: %ls", g_target.c_str());
        else Log(L"Previous version relaunch failed: %ls", err.c_str());
    } else {
        Log(L"Previous version EXE is missing: %ls", g_target.c_str());
    }
    return Fail(code, message);
}

struct WindowSearch {
    DWORD pid = 0;
    HWND hwnd = nullptr;
};

BOOL CALLBACK EnumRespondingWindowProc(HWND hwnd, LPARAM lParam) {
    auto* search = reinterpret_cast<WindowSearch*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid) return TRUE;
    DWORD_PTR res = 0;
    if (SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 300, &res)) {
        search->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

// Compatibility readiness check for builds older than 1.1.4 (they do not
// signal the ready event): process stays alive and exposes a responding
// top-level window (tray/overlay) within the timeout.
bool WaitForLegacyWindowReady(HANDLE process, DWORD pid, DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0) return false;
        WindowSearch search;
        search.pid = pid;
        EnumWindows(EnumRespondingWindowProc, reinterpret_cast<LPARAM>(&search));
        if (search.hwnd) return true;
        if (GetTickCount64() >= deadline) return false;
        Sleep(100);
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    std::wstring target, source, backup, sha, version, logPath, resultPath, readyName, pidStr, sizeStr;
    HasArg(L"--log", &logPath);
    g_logPath = logPath;
    HasArg(L"--result", &resultPath);
    g_resultPath = resultPath;
    HasArg(L"--target", &target);
    HasArg(L"--source", &source);
    HasArg(L"--backup", &backup);
    HasArg(L"--sha256", &sha);
    HasArg(L"--version", &version);
    HasArg(L"--size", &sizeStr);
    HasArg(L"--pid", &pidStr);
    HasArg(L"--ready", &readyName);
    const DWORD originalPid = pidStr.empty() ? 0 : static_cast<DWORD>(_wtoi(pidStr.c_str()));
    const unsigned long long expectedSizeArg = sizeStr.empty() ? 0ULL : _wcstoui64(sizeStr.c_str(), nullptr, 10);

    // Normalize "v1.1.4"/"1.1.4" to the numeric version checked against VERSIONINFO.
    std::string versionNumeric = DeskPulse::UpdaterCore::WideToUtf8(version);
    if (!versionNumeric.empty() && versionNumeric[0] == 'v') versionNumeric.erase(0, 1);
    g_target = target;
    g_source = source;
    g_backup = backup;
    g_version = version.empty() ? std::wstring() : DeskPulse::UpdaterCore::Utf8ToWide(versionNumeric);
    g_sha = sha;

    Log(L"Helper started: pid=%lu target=%ls source=%ls backup=%ls version=%ls sizeArg=%llu",
        GetCurrentProcessId(), target.c_str(), source.c_str(), backup.c_str(), g_version.c_str(), expectedSizeArg);
    if (target.empty() || source.empty() || backup.empty() || sha.empty() || version.empty() ||
        g_logPath.empty() || g_resultPath.empty() || readyName.empty()) {
        return FailWrite(10, L"missing required arguments");
    }
    const std::string expectedSha = DeskPulse::UpdaterCore::LowerHex(DeskPulse::UpdaterCore::WideToUtf8(sha));
    if (!DeskPulse::UpdaterCore::IsValidSha256Hex(expectedSha)) {
        return FailWrite(11, L"invalid expected SHA-256 argument");
    }
    DeskPulse::UpdaterCore::Version want;
    if (!DeskPulse::UpdaterCore::ParseVersionNumbers(versionNumeric, &want)) {
        return FailWrite(12, L"invalid expected version argument");
    }

    HANDLE helperReady = OpenEventW(EVENT_MODIFY_STATE, FALSE, readyName.c_str());
    if (!helperReady) {
        return FailWrite(13, L"helper readiness event not found");
    }
    WIN32_FILE_ATTRIBUTE_DATA targetFa{}, sourceFa{};
    if (!GetFileAttributesExW(target.c_str(), GetFileExInfoStandard, &targetFa) ||
        (targetFa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        CloseHandle(helperReady);
        return FailWrite(14, L"target EXE not found");
    }
    if (!GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &sourceFa) ||
        (sourceFa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        CloseHandle(helperReady);
        return FailWrite(15, L"downloaded source file not found");
    }
    // Arguments are valid and the helper is ready: let DeskPulse close itself.
    SetEvent(helperReady);
    CloseHandle(helperReady);
    Log(L"Helper ready: target=%ls source=%ls version=%ls", target.c_str(), source.c_str(),
        DeskPulse::UpdaterCore::Utf8ToWide(versionNumeric).c_str());

    // 1. Wait for the requesting process and every other DeskPulse process.
    if (!WaitForAllDeskPulseExit(originalPid, 25000)) {
        return FailWrite(20, L"timed out waiting for DeskPulse processes to exit");
    }
    Log(L"All DeskPulse processes exited.");

    // 2. Re-verify the downloaded file before touching the installed EXE.
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return FailAfterExit(30, L"downloaded file is missing");
    }
    const ULONGLONG sourceSize = (static_cast<ULONGLONG>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
    Log(L"Source file size: actual=%llu expected=%llu", sourceSize, expectedSizeArg);
    if (sourceSize == 0 || sourceSize > 64ULL * 1024 * 1024 ||
        (expectedSizeArg > 0 && sourceSize != expectedSizeArg)) {
        return FailAfterExit(31, L"downloaded file size mismatch or out of range");
    }
    std::string actualSha;
    std::wstring why;
    if (!DeskPulse::UpdaterWin::Sha256FileHex(source, &actualSha, &why)) {
        return FailAfterExit(32, L"cannot hash downloaded file");
    }
    Log(L"Source SHA-256: actual=%hs expected=%hs", actualSha.c_str(), expectedSha.c_str());
    if (actualSha != expectedSha) {
        DeleteFileW(source.c_str());
        Log(L"SHA-256 mismatch; downloaded file deleted: %ls", source.c_str());
        return FailAfterExit(33, L"SHA-256 mismatch; downloaded file deleted");
    }
    if (!DeskPulse::UpdaterWin::VerifyPeFileX64(source, &why)) {
        Log(L"PE check failed: %ls", why.c_str());
        return FailAfterExit(34, L"downloaded file is not an x64 PE executable");
    }
    if (!DeskPulse::UpdaterWin::VerifyProductAndVersion(source, versionNumeric, &why)) {
        Log(L"Version check failed: %ls (expected=%hs)", why.c_str(), versionNumeric.c_str());
        return FailAfterExit(35, L"product/version check failed");
    }
    Log(L"Downloaded file verified: sha256=%hs size=%llu version=%hs", actualSha.c_str(), sourceSize, versionNumeric.c_str());

    // 3. Keep a backup of the currently installed EXE. If the backup cannot be
    //    created, abort before modifying anything.
    WIN32_FILE_ATTRIBUTE_DATA oldFa{};
    if (!GetFileAttributesExW(target.c_str(), GetFileExInfoStandard, &oldFa)) {
        return FailAfterExit(40, L"installed EXE not found");
    }
    const ULONGLONG oldSize = (static_cast<ULONGLONG>(oldFa.nFileSizeHigh) << 32) | oldFa.nFileSizeLow;
    const std::wstring backupDir = DeskPulse::UpdaterWin::DirectoryOf(backup);
    if (!backupDir.empty()) DeskPulse::UpdaterWin::EnsureDirectoryTree(backupDir);
    if (!CopyFileW(target.c_str(), backup.c_str(), FALSE)) {
        const DWORD e = GetLastError();
        Log(L"Backup copy failed: %ls (error %lu)", backup.c_str(), e);
        return FailAfterExit(41, L"cannot create backup of installed EXE");
    }
    WIN32_FILE_ATTRIBUTE_DATA bkFa{};
    if (!GetFileAttributesExW(backup.c_str(), GetFileExInfoStandard, &bkFa) ||
        ((static_cast<ULONGLONG>(bkFa.nFileSizeHigh) << 32) | bkFa.nFileSizeLow) != oldSize) {
        return FailAfterExit(42, L"backup verification failed");
    }
    Log(L"Backup created: %ls (%llu bytes)", backup.c_str(), oldSize);

    // Create the ready event for the new process before replacing anything.
    const std::wstring appReadyName = L"Local\\DeskPulseUpdateReady-" + std::to_wstring(GetCurrentProcessId()) +
                                      L"-" + std::to_wstring(GetTickCount64());
    HANDLE appReadyEvent = CreateEventW(nullptr, TRUE, FALSE, appReadyName.c_str());
    if (!appReadyEvent) {
        return FailAfterExit(45, L"cannot create new-version ready event");
    }

    // 4. Replace atomically: copy next to the target first (same volume), then
    //    rename over the installed EXE. A protected directory fails here
    //    without changing the installed EXE.
    const std::wstring tmp = target + L".update.tmp";
    DeleteFileW(tmp.c_str());
    if (!CopyFileW(source.c_str(), tmp.c_str(), FALSE)) {
        const DWORD e = GetLastError();
        CloseHandle(appReadyEvent);
        Log(L"Staging copy failed (error %lu); directory may be read-only or protected.", e);
        return FailAfterExit(50, L"cannot write next to the installed EXE (access denied or disk full); use the official Setup");
    }
    if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD e = GetLastError();
        DeleteFileW(tmp.c_str());
        Log(L"Replace failed (error %lu)", e);
        if (!DeskPulse::UpdaterWin::PathExists(target)) CopyFileW(backup.c_str(), target.c_str(), TRUE);
        CloseHandle(appReadyEvent);
        return FailAfterExit(51, L"cannot replace installed EXE; previous version left in place");
    }
    Log(L"Installed EXE replaced: target=%ls", target.c_str());

    // 5. Launch the new version and confirm it actually initialized.
    PROCESS_INFORMATION pi{};
    std::wstring launchError;
    const std::wstring extraArgs = L"--update-ready-event \"" + appReadyName + L"\"";
    if (!Launch(target, extraArgs, &pi, &launchError)) {
        CloseHandle(appReadyEvent);
        Log(L"Launch failed: %ls; rolling back", launchError.c_str());
        WriteResult(L"rolled_back", L"Не удалось запустить новую версию; выполняется откат.");
        // Roll back immediately.
        const std::wstring rollbackTmp = target + L".rollback.tmp";
        DeleteFileW(rollbackTmp.c_str());
        bool restored = CopyFileW(backup.c_str(), rollbackTmp.c_str(), FALSE) &&
                        MoveFileExW(rollbackTmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!restored) {
            DeleteFileW(rollbackTmp.c_str());
            restored = CopyFileW(backup.c_str(), target.c_str(), TRUE) != FALSE;
        }
        if (restored) {
            Log(L"Previous version restored from backup.");
            Launch(target, L"", nullptr, nullptr);
            return Fail(60, L"new version could not be started; rolled back");
        }
        Log(L"CRITICAL: rollback failed; backup is at %ls", backup.c_str());
        return Fail(62, L"new version failed to start and automatic rollback failed; backup preserved");
    }
    const DWORD newPid = pi.dwProcessId;
    Log(L"New version launched: pid=%lu path=%ls", newPid, target.c_str());
    bool initialized = false;
    std::wstring failureReason;
    if (DeskPulse::UpdaterCore::RequiresUpdateReadySignal(want)) {
        HANDLE waits[2] = {pi.hProcess, appReadyEvent};
        const DWORD wr = WaitForMultipleObjects(2, waits, FALSE, 15000);
        if (wr == WAIT_OBJECT_0 + 1 && WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
            initialized = true;
            Log(L"New version signalled ready: pid=%lu", newPid);
        } else if (wr == WAIT_OBJECT_0) {
            DWORD exitCode = 1;
            GetExitCodeProcess(pi.hProcess, &exitCode);
            failureReason = L"новая версия завершилась до подтверждения готовности (код " + std::to_wstring(exitCode) + L")";
        } else if (wr == WAIT_TIMEOUT) {
            failureReason = L"новая версия не подтвердила готовность за 15 секунд";
        } else {
            failureReason = L"ошибка ожидания готовности новой версии";
        }
    } else {
        initialized = WaitForLegacyWindowReady(pi.hProcess, newPid, 15000);
        if (!initialized) failureReason = L"новая версия не создала отвечающее окно за 15 секунд";
    }
    CloseHandle(appReadyEvent);
    if (initialized) {
        Log(L"New version confirmed running: pid=%lu path=%ls version=%hs", newPid, target.c_str(), versionNumeric.c_str());
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        const std::wstring message = L"Обновление " + DeskPulse::UpdaterCore::Utf8ToWide(versionNumeric) +
            L" установлено и запущено из " + target + L". Скачанный файл сохранён: " + source +
            L". Резервная копия: " + backup + L".";
        WriteResult(L"success", message.c_str());
        Log(L"RESULT success");
        return 0;
    }

    Log(L"New version did not confirm startup: %ls; rolling back", failureReason.c_str());
    if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 3000);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    // 6. Roll back: restore backup, relaunch previous version. Keep the
    //    downloaded verified file and the backup for diagnosis/recovery.
    const std::wstring rollbackTmp = target + L".rollback.tmp";
    DeleteFileW(rollbackTmp.c_str());
    bool restored = CopyFileW(backup.c_str(), rollbackTmp.c_str(), FALSE) &&
                    MoveFileExW(rollbackTmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!restored) {
        DeleteFileW(rollbackTmp.c_str());
        restored = CopyFileW(backup.c_str(), target.c_str(), TRUE) != FALSE;
    }
    if (restored) {
        Log(L"Previous version restored from backup: %ls", backup.c_str());
        const std::wstring message = L"Новая версия не запустилась (" + failureReason +
            L"). Предыдущая версия восстановлена; резервная копия: " + backup + L"; скачанный файл: " + source + L".";
        WriteResult(L"rolled_back", message.c_str());
        std::wstring relaunchError;
        if (Launch(target, L"", nullptr, &relaunchError)) Log(L"Previous version relaunched: %ls", target.c_str());
        else Log(L"Previous version relaunch failed: %ls", relaunchError.c_str());
        return Fail(61, L"new version failed to start; previous version restored");
    }
    Log(L"CRITICAL: rollback failed; backup is at %ls", backup.c_str());
    WriteResult(L"failed", L"Новая версия не запустилась, автоматический откат не удался; резервная копия сохранена.");
    return Fail(62, L"new version failed to start and automatic rollback failed; backup preserved");
}
