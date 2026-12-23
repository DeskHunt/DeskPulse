#pragma once
#include <windows.h>
#include <string>

namespace Autostart {
inline const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline const wchar_t* kValueName = L"DeskPulse";
inline const wchar_t* kLegacyValueName = L"DynamicIsland";  // pre-rename entry
// Explicit autostart choice (set by Setup or by the app when the user toggles
// autostart). The first-run default only applies while this choice is absent,
// so an install with autostart unchecked is not overridden by the app.
inline const wchar_t* kChoiceKey = L"Software\\DeskPulse";
inline const wchar_t* kChoiceValueName = L"AutostartChoice";

inline std::wstring ExePath() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return (n == 0 || n >= MAX_PATH) ? std::wstring() : std::wstring(buf, n);
}

inline std::wstring ValueString(HKEY h, const wchar_t* name) {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD type = 0, cb = sizeof(buf);
    if (RegQueryValueExW(h, name, nullptr, &type, (LPBYTE)buf, &cb) != ERROR_SUCCESS || type != REG_SZ) {
        return {};
    }
    buf[(sizeof(buf) / sizeof(buf[0])) - 1] = L'\0';
    return std::wstring(buf);
}

inline bool ValueExists(HKEY h, const wchar_t* name) {
    return !ValueString(h, name).empty();
}

// Path from the saved Run command (quoted or bare), or empty if none.
inline std::wstring StoredPath() {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &h) != ERROR_SUCCESS) return {};
    std::wstring cmd = ValueString(h, kValueName);
    if (cmd.empty()) cmd = ValueString(h, kLegacyValueName);
    RegCloseKey(h);
    while (!cmd.empty() && (cmd.front() == L' ' || cmd.front() == L'\t')) cmd.erase(cmd.begin());
    while (!cmd.empty() && (cmd.back() == L' ' || cmd.back() == L'\t')) cmd.pop_back();
    if (cmd.empty()) return {};
    if (cmd.front() == L'"') {
        const size_t close = cmd.find(L'"', 1);
        if (close != std::wstring::npos) return cmd.substr(1, close - 1);
    }
    // Bare path: if the whole string exists use it, otherwise cut at ".exe".
    if (GetFileAttributesW(cmd.c_str()) != INVALID_FILE_ATTRIBUTES) return cmd;
    const size_t exe = cmd.find(L".exe");
    if (exe != std::wstring::npos) return cmd.substr(0, exe + 4);
    return cmd;
}

inline bool IsEnabled() {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &h) != ERROR_SUCCESS) return false;
    const bool enabled = ValueExists(h, kValueName) || ValueExists(h, kLegacyValueName);
    RegCloseKey(h);
    return enabled;
}

inline bool IsStale() {
    if (!IsEnabled()) return false;
    const std::wstring stored = StoredPath();
    if (stored.empty()) return true;
    const std::wstring current = ExePath();
    if (!current.empty() && _wcsicmp(stored.c_str(), current.c_str()) == 0) return false;
    // The saved target no longer exists (the portable EXE was moved/renamed).
    return GetFileAttributesW(stored.c_str()) == INVALID_FILE_ATTRIBUTES;
}

inline bool HasChoice() {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kChoiceKey, 0, KEY_QUERY_VALUE, &h) != ERROR_SUCCESS) return false;
    DWORD type = 0, data = 0, cb = sizeof(data);
    const LONG r = RegQueryValueExW(h, kChoiceValueName, nullptr, &type, reinterpret_cast<LPBYTE>(&data), &cb);
    RegCloseKey(h);
    return r == ERROR_SUCCESS && type == REG_DWORD && cb == sizeof(data);
}

inline void RememberChoice(bool enable) {
    HKEY h = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kChoiceKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return;
    const DWORD value = enable ? 1u : 0u;
    RegSetValueExW(h, kChoiceValueName, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(h);
}

inline bool SetEnabled(bool enable) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &h) != ERROR_SUCCESS)
        return false;
    LONG r;
    if (enable) {
        std::wstring cmd = L"\"" + ExePath() + L"\"";
        r = RegSetValueExW(h, kValueName, 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
        if (r == ERROR_SUCCESS) RegDeleteValueW(h, kLegacyValueName);
    } else {
        r = RegDeleteValueW(h, kValueName);
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
        RegDeleteValueW(h, kLegacyValueName);
    }
    RegCloseKey(h);
    if (r == ERROR_SUCCESS) RememberChoice(enable);
    return r == ERROR_SUCCESS;
}
} // namespace Autostart
