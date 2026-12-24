// DeskPulseUpdater.exe — temporary install helper.
// Extracted from DeskPulse.exe into %TEMP%\DeskPulseUpdate\<pid>\ only when
// the user confirms an update installation. It waits for every DeskPulse.exe
// process to exit, re-verifies the downloaded file (SHA-256, x64 PE, product,
// version), backs up the current EXE, replaces it atomically, launches the new
// version, confirms it stays alive for 10 seconds, and rolls back to the backup
// if anything fails. The helper then exits; the next DeskPulse start removes
// the temporary folder. There is no persistent updater service.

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

void Log(const wchar_t* fmt, ...) {
    if (g_logPath.empty()) return;
    wchar_t line[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(line, _countof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_logPath.c_str(), L"a, ccs=UTF-8") == 0 && f) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        fwprintf(f, L"[%04u-%02u-%02u %02u:%02u:%02u] %ls\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, line);
        fclose(f);
    }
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

bool Launch(const std::wstring& exe, PROCESS_INFORMATION* pi, std::wstring* error) {
    std::wstring cmd = L"\"" + exe + L"\"";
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

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    std::wstring target, source, backup, sha, version, logPath;
    std::wstring pidStr;
    HasArg(L"--log", &logPath);
    g_logPath = logPath;
    HasArg(L"--target", &target);
    HasArg(L"--source", &source);
    HasArg(L"--backup", &backup);
    HasArg(L"--sha256", &sha);
    HasArg(L"--version", &version);
    HasArg(L"--pid", &pidStr);
    const DWORD originalPid = pidStr.empty() ? 0 : static_cast<DWORD>(_wtoi(pidStr.c_str()));

    Log(L"Helper started: pid=%lu target=%ls source=%ls version=%ls", GetCurrentProcessId(),
        target.c_str(), source.c_str(), version.c_str());
    if (target.empty() || source.empty() || backup.empty() || sha.empty() || version.empty()) {
        return Fail(10, L"missing required arguments");
    }
    const std::string expectedSha = DeskPulse::UpdaterCore::LowerHex(DeskPulse::UpdaterCore::WideToUtf8(sha));
    if (!DeskPulse::UpdaterCore::IsValidSha256Hex(expectedSha)) {
        return Fail(11, L"invalid expected SHA-256 argument");
    }

    // 1. Wait for the requesting process and every other DeskPulse process.
    if (!WaitForAllDeskPulseExit(originalPid, 25000)) {
        return Fail(20, L"timed out waiting for DeskPulse processes to exit");
    }
    Log(L"All DeskPulse processes exited.");

    // 2. Re-verify the downloaded file before touching the installed EXE.
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return Fail(30, L"downloaded file is missing");
    }
    const ULONGLONG sourceSize = (static_cast<ULONGLONG>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
    if (sourceSize == 0 || sourceSize > 64ULL * 1024 * 1024) {
        return Fail(31, L"downloaded file size out of range");
    }
    std::string actualSha;
    std::wstring why;
    if (!DeskPulse::UpdaterWin::Sha256FileHex(source, &actualSha, &why)) {
        return Fail(32, L"cannot hash downloaded file");
    }
    if (actualSha != expectedSha) {
        DeleteFileW(source.c_str());
        return Fail(33, L"SHA-256 mismatch; downloaded file deleted");
    }
    if (!DeskPulse::UpdaterWin::VerifyPeFileX64(source, &why)) {
        DeleteFileW(source.c_str());
        Log(L"PE check failed: %ls", why.c_str());
        return Fail(34, L"downloaded file is not an x64 PE executable");
    }
    if (!DeskPulse::UpdaterWin::VerifyProductAndVersion(source, DeskPulse::UpdaterCore::WideToUtf8(version), &why)) {
        DeleteFileW(source.c_str());
        Log(L"Version check failed: %ls", why.c_str());
        return Fail(35, L"product/version check failed");
    }
    Log(L"Downloaded file verified: sha256=%hs size=%llu", actualSha.c_str(), sourceSize);

    // 3. Keep a backup of the currently installed EXE. If the backup cannot be
    //    created, abort before modifying anything.
    WIN32_FILE_ATTRIBUTE_DATA oldFa{};
    if (!GetFileAttributesExW(target.c_str(), GetFileExInfoStandard, &oldFa)) {
        return Fail(40, L"installed EXE not found");
    }
    const ULONGLONG oldSize = (static_cast<ULONGLONG>(oldFa.nFileSizeHigh) << 32) | oldFa.nFileSizeLow;
    const std::wstring backupDir = DeskPulse::UpdaterWin::DirectoryOf(backup);
    if (!backupDir.empty()) DeskPulse::UpdaterWin::EnsureDirectoryTree(backupDir);
    if (!CopyFileW(target.c_str(), backup.c_str(), FALSE)) {
        const DWORD e = GetLastError();
        Log(L"Backup copy failed: %ls (error %lu)", backup.c_str(), e);
        return Fail(41, L"cannot create backup of installed EXE");
    }
    WIN32_FILE_ATTRIBUTE_DATA bkFa{};
    if (!GetFileAttributesExW(backup.c_str(), GetFileExInfoStandard, &bkFa) ||
        ((static_cast<ULONGLONG>(bkFa.nFileSizeHigh) << 32) | bkFa.nFileSizeLow) != oldSize) {
        return Fail(42, L"backup verification failed");
    }
    Log(L"Backup created: %ls (%llu bytes)", backup.c_str(), oldSize);

    // 4. Replace atomically: copy next to the target first (same volume), then
    //    rename over the installed EXE. A protected directory (Program Files,
    //    read-only media) fails here without changing the installed EXE; the
    //    user is told to install via the official Setup instead.
    const std::wstring tmp = target + L".update.tmp";
    DeleteFileW(tmp.c_str());
    if (!CopyFileW(source.c_str(), tmp.c_str(), FALSE)) {
        const DWORD e = GetLastError();
        Log(L"Staging copy failed (error %lu); directory may be read-only or protected.", e);
        return Fail(50, L"cannot write next to the installed EXE (access denied or disk full); use the official Setup");
    }
    if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD e = GetLastError();
        DeleteFileW(tmp.c_str());
        Log(L"Replace failed (error %lu)", e);
        // If the target vanished for any reason, put the backup back.
        if (!DeskPulse::UpdaterWin::PathExists(target)) {
            CopyFileW(backup.c_str(), target.c_str(), TRUE);
            if (originalPid != 0) { /* original app is gone; try to restart old version */ }
            Launch(target, nullptr, nullptr);
        }
        return Fail(51, L"cannot replace installed EXE; previous version left in place");
    }
    Log(L"Installed EXE replaced.");

    // 5. Launch the new version and confirm it starts and stays alive for 10 s.
    PROCESS_INFORMATION pi{};
    std::wstring launchError;
    if (!Launch(target, &pi, &launchError)) {
        Log(L"Launch failed: %ls; rolling back", launchError.c_str());
        CopyFileW(backup.c_str(), target.c_str(), TRUE);
        Launch(target, nullptr, nullptr);
        return Fail(60, L"new version could not be started; rolled back");
    }
    WaitForInputIdle(pi.hProcess, 12000);
    const DWORD wait = WaitForSingleObject(pi.hProcess, 10000);
    if (wait == WAIT_TIMEOUT) {
        Log(L"New version is running (pid=%lu).", pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        DeleteFileW(source.c_str());  // download is no longer needed; backup stays for recovery
        Log(L"RESULT success");
        return 0;
    }
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Log(L"New version exited early (code=%lu); rolling back", exitCode);

    // 6. Roll back: restore backup, launch old version.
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
        Launch(target, nullptr, nullptr);
        return Fail(61, L"new version failed to start; previous version restored");
    }
    Log(L"CRITICAL: rollback failed; backup is at %ls", backup.c_str());
    return Fail(62, L"new version failed to start and automatic rollback failed; backup preserved");
}
