#pragma once
// DeskPulse — volume / microphone / default-device scene backend.
// Pure Windows Core Audio (IMMDeviceEnumerator, IAudioEndpointVolume,
// IPolicyConfig for changing the default endpoint). All functions are
// self-contained and safe to call from any thread with COM initialised.

#include <windows.h>
#include <wchar.h>
#include <tlhelp32.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <algorithm>

namespace AudioScene {

using Microsoft::WRL::ComPtr;

struct DeviceInfo {
    std::wstring id;
    std::wstring name;
};

struct State {
    bool valid = false;                 // a default render endpoint exists and answered
    int masterPercent = 0;
    bool muted = false;
    int micPercent = 0;
    bool micMuted = false;
    bool micAvailable = false;
    std::wstring outputName;
    std::wstring inputName;             // selected capture endpoint's friendly name
    std::vector<DeviceInfo> outputs;
    std::vector<DeviceInfo> inputs;
    int outputIndex = -1;
    int inputIndex = -1;                // selected capture endpoint's index in inputs
    std::wstring defaultInputId;        // Windows default capture endpoint
    std::wstring inputId;               // capture endpoint controlled by the Volume scene
    bool inputUserSelected = false;     // user picked a non-default capture endpoint; keep it while present
    int outputFormFactor = -1;          // EndpointFormFactor of the default output (3 headphones, 1 speakers, ...)
    bool fxSoundActive = false;         // FxSound is running and routes the render output
};

inline std::mutex g_mutex;
inline State g_state;
inline std::atomic<unsigned> g_revision{0};
// UI-requested capture-device choice, consumed by the audio worker's Refresh()
// so the COM round-trip and the visible state never race each other.
inline std::wstring g_pendingInputId;
inline bool g_hasPendingInput = false;

inline State Get() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_state;
}

inline unsigned Revision() { return g_revision.load(std::memory_order_relaxed); }

// ---- IPolicyConfig (undocumented, but the only way to change the default
// endpoint without opening the Windows sound control panel). Called through
// its vtable so the compiler never sees the unofficial interface declaration.
struct __declspec(uuid("870af99c-171d-4f9e-af0d-e63df40c2bc9")) PolicyConfigClient;

inline const IID IID_PolicyConfig = {
    0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}};

// Case-insensitive substring test, for spotting virtual device names.
inline bool ContainsCI(const std::wstring& hay, const wchar_t* needle) {
    const std::wstring n(needle);
    if (n.empty() || hay.size() < n.size()) return false;
    auto fold = [](wchar_t c) -> wchar_t {
        if (c >= L'A' && c <= L'Z') return static_cast<wchar_t>(c + ('a' - 'A'));
        return c;
    };
    for (size_t i = 0; i + n.size() <= hay.size(); ++i) {
        bool eq = true;
        for (size_t j = 0; j < n.size(); ++j) {
            if (fold(hay[i + j]) != fold(n[j])) { eq = false; break; }
        }
        if (eq) return true;
    }
    return false;
}

// Hide only unusable/null endpoints. FxSound is a legitimate virtual audio
// output and must remain selectable just like physical devices.
inline bool IsVirtualDevice(const std::wstring& id, const std::wstring& name) {
    return ContainsCI(id, L"Null") || ContainsCI(name, L"Null");
}

inline bool IsFxSoundEndpoint(const DeviceInfo& d) {
    return ContainsCI(d.id, L"FxSound") || ContainsCI(d.name, L"FxSound");
}

// ---- FxSound output switching -------------------------------------------
// FxSound is a virtual mixer: while it runs it owns the Windows default render
// endpoint and immediately takes it back if another endpoint is selected.
// Never suspend or terminate FxSound: doing that freezes the app, stops its
// global output hotkey (Ctrl+Shift+W on Ulanzi/Wanze D200X) and can leave the
// process suspended if DeskPulse exits abruptly.
// A running FxSound accepts its documented command line (--status / --output)
// through the already-running instance, so DeskPulse can move the real output
// device while FxSound stays alive and responsive.
struct FxSoundStatus {
    bool valid = false;
    std::wstring selectedOutput;
    std::vector<std::wstring> outputDevices;
};

inline std::mutex g_fxStatusMutex;
inline FxSoundStatus g_fxStatus;

inline int JsonHexDigit(wchar_t c) {
    if (c >= L'0' && c <= L'9') return static_cast<int>(c - L'0');
    if (c >= L'a' && c <= L'f') return static_cast<int>(c - L'a' + 10);
    if (c >= L'A' && c <= L'F') return static_cast<int>(c - L'A' + 10);
    return -1;
}

inline bool ParseJsonStringAt(const std::wstring& text, size_t quote, std::wstring* out, size_t* end) {
    if (quote >= text.size() || text[quote] != L'"' || !out) return false;
    std::wstring s;
    size_t i = quote + 1;
    while (i < text.size()) {
        wchar_t c = text[i++];
        if (c == L'"') {
            *out = std::move(s);
            if (end) *end = i;
            return true;
        }
        if (c != L'\\') {
            s.push_back(c);
            continue;
        }
        if (i >= text.size()) return false;
        const wchar_t esc = text[i++];
        switch (esc) {
            case L'"': s.push_back(L'"'); break;
            case L'\\': s.push_back(L'\\'); break;
            case L'/': s.push_back(L'/'); break;
            case L'b': s.push_back(L'\b'); break;
            case L'f': s.push_back(L'\f'); break;
            case L'n': s.push_back(L'\n'); break;
            case L'r': s.push_back(L'\r'); break;
            case L't': s.push_back(L'\t'); break;
            case L'u': {
                if (i + 4 > text.size()) return false;
                unsigned cp = 0;
                for (int k = 0; k < 4; ++k) {
                    const int h = JsonHexDigit(text[i++]);
                    if (h < 0) return false;
                    cp = (cp << 4) | static_cast<unsigned>(h);
                }
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= text.size() &&
                    text[i] == L'\\' && text[i + 1] == L'u') {
                    unsigned lo = 0;
                    bool ok = true;
                    for (int k = 0; k < 4; ++k) {
                        const int h = JsonHexDigit(text[i + 2 + k]);
                        if (h < 0) { ok = false; break; }
                        lo = (lo << 4) | static_cast<unsigned>(h);
                    }
                    if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                        i += 6;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                }
                if (cp <= 0x10FFFF) {
                    if (cp <= 0xFFFF) {
                        s.push_back(static_cast<wchar_t>(cp));
                    } else {
                        cp -= 0x10000;
                        s.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
                        s.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
                    }
                }
                break;
            }
            default: return false;
        }
    }
    return false;
}

inline bool FindJsonStringValue(const std::wstring& text, const wchar_t* key, std::wstring* value) {
    const std::wstring needle = std::wstring(L"\"") + key + L"\"";
    size_t pos = 0;
    while ((pos = text.find(needle, pos)) != std::wstring::npos) {
        size_t i = pos + needle.size();
        while (i < text.size() && (text[i] == L' ' || text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n')) ++i;
        if (i < text.size() && text[i] == L':') {
            ++i;
            while (i < text.size() && (text[i] == L' ' || text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n')) ++i;
            std::wstring v;
            return ParseJsonStringAt(text, i, &v, nullptr) && ((*value = std::move(v)), true);
        }
        pos += needle.size();
    }
    return false;
}

inline bool FindJsonStringArray(const std::wstring& text, const wchar_t* key, std::vector<std::wstring>* values) {
    if (!values) return false;
    values->clear();
    const std::wstring needle = std::wstring(L"\"") + key + L"\"";
    size_t pos = 0;
    while ((pos = text.find(needle, pos)) != std::wstring::npos) {
        size_t i = pos + needle.size();
        while (i < text.size() && (text[i] == L' ' || text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n')) ++i;
        if (i >= text.size() || text[i] != L':') {
            pos += needle.size();
            continue;
        }
        ++i;
        while (i < text.size() && (text[i] == L' ' || text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n')) ++i;
        if (i >= text.size() || text[i] != L'[') return false;
        ++i;
        for (;;) {
            while (i < text.size() && (text[i] == L' ' || text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n')) ++i;
            if (i >= text.size()) return false;
            if (text[i] == L']') return true;
            std::wstring item;
            size_t end = 0;
            if (!ParseJsonStringAt(text, i, &item, &end)) return false;
            values->push_back(std::move(item));
            i = end;
            while (i < text.size() && (text[i] == L' ' || text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n')) ++i;
            if (i < text.size() && text[i] == L',') {
                ++i;
                continue;
            }
            if (i < text.size() && text[i] == L']') return true;
            return false;
        }
    }
    return false;
}

inline bool ParseFxSoundStatusJson(const std::wstring& json, FxSoundStatus* out) {
    if (!out) return false;
    FxSoundStatus s;
    if (!FindJsonStringValue(json, L"selected_output", &s.selectedOutput)) return false;
    if (!FindJsonStringArray(json, L"output_devices", &s.outputDevices)) return false;
    s.valid = !s.outputDevices.empty();
    *out = std::move(s);
    return true;
}

inline std::wstring FxSoundStatusPath() {
    wchar_t appdata[1024] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, ARRAYSIZE(appdata));
    if (n == 0 || n >= ARRAYSIZE(appdata)) return std::wstring();
    return std::wstring(appdata) + L"\\FxSound\\status.json";
}

inline bool ReadFxSoundStatusFile(FxSoundStatus* out) {
    const std::wstring path = FxSoundStatusPath();
    if (path.empty()) return false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 || size.QuadPart > 512 * 1024) {
        CloseHandle(h);
        return false;
    }
    std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
    DWORD got = 0;
    const BOOL ok = ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr);
    CloseHandle(h);
    if (!ok || got == 0) return false;
    bytes.resize(got);
    int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (chars <= 0) chars = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (chars <= 0) return false;
    std::wstring text(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), text.data(), chars);
    return ParseFxSoundStatusJson(text, out);
}

// Read-only lookup of the path of an already-running process (no state change).
inline std::wstring FindRunningProcessPath(const wchar_t* exeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return std::wstring();
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    std::wstring path;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName) != 0) continue;
            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (!h) continue;
            wchar_t buf[1024] = {};
            DWORD size = ARRAYSIZE(buf);
            if (QueryFullProcessImageNameW(h, 0, buf, &size) && size > 0) path.assign(buf, size);
            CloseHandle(h);
            if (!path.empty()) break;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return path;
}

// Runs a short-lived FxSound.exe CLI helper; the running FxSound instance
// receives the command and the helper exits. Returns exit code or 0xFFFFFFFF.
inline DWORD RunFxSoundCommand(const std::wstring& exePath, const std::wstring& args, DWORD timeoutMs) {
    if (exePath.empty() || exePath.find(L'"') != std::wstring::npos) return 0xFFFFFFFFu;
    std::wstring cmd = L"\"" + exePath + L"\" " + args;
    std::vector<wchar_t> line(cmd.begin(), cmd.end());
    line.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exePath.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi)) {
        return 0xFFFFFFFFu;
    }
    const DWORD wr = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD exitCode = 0xFFFFFFFFu;
    if (wr == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi.hProcess, &exitCode);
    }
    // On timeout only close our handles: never terminate any FxSound process.
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return exitCode;
}

inline bool QueryFxSoundStatus(const std::wstring& exePath, FxSoundStatus* out, DWORD timeoutMs = 1500) {
    const ULONGLONG started = GetTickCount64();
    const DWORD code = RunFxSoundCommand(exePath, L"--status", timeoutMs);
    FxSoundStatus st;
    bool ok = false;
    for (int attempt = 0; attempt < 5 && !ok && code != 0xFFFFFFFFu; ++attempt) {
        if (ReadFxSoundStatusFile(&st)) {
            ok = true;
        } else {
            Sleep(20);
        }
    }
    Wh_Log(L"AudioScene: FxSoundCLI --status exit=0x%08lX ok=%d selected=\"%ls\" outputs=%zu durationMs=%llu tid=%lu",
           code, ok ? 1 : 0, ok ? st.selectedOutput.c_str() : L"", ok ? st.outputDevices.size() : 0,
           static_cast<unsigned long long>(GetTickCount64() - started), GetCurrentThreadId());
    if (ok && out) *out = std::move(st);
    return ok;
}

inline bool SetFxSoundOutput(const std::wstring& exePath, const std::wstring& deviceName, FxSoundStatus* verified) {
    if (deviceName.empty() || deviceName.find(L'"') != std::wstring::npos ||
        deviceName.find(L'\r') != std::wstring::npos || deviceName.find(L'\n') != std::wstring::npos) {
        return false;
    }
    const ULONGLONG started = GetTickCount64();
    const DWORD code = RunFxSoundCommand(exePath, L"--output=\"" + deviceName + L"\"", 2500);
    FxSoundStatus st;
    bool ok = false;
    // The running FxSound handles --output asynchronously, so --status right
    // after the helper exits can still report the previous device. Poll with a
    // bounded total deadline instead of claiming failure or blocking the UI.
    for (int attempt = 0; attempt < 12 && !ok; ++attempt) {
        const ULONGLONG elapsed = GetTickCount64() - started;
        if (elapsed >= 2000) break;
        if (attempt > 0) Sleep(40);
        const DWORD remaining = static_cast<DWORD>(2000 - elapsed);
        FxSoundStatus current;
        if (QueryFxSoundStatus(exePath, &current, remaining < 800 ? remaining : 800) &&
            _wcsicmp(current.selectedOutput.c_str(), deviceName.c_str()) == 0) {
            st = std::move(current);
            ok = true;
        }
    }
    Wh_Log(L"AudioScene: FxSoundCLI --output target=\"%ls\" exit=0x%08lX verified=%d durationMs=%llu tid=%lu",
           deviceName.c_str(), code, ok ? 1 : 0,
           static_cast<unsigned long long>(GetTickCount64() - started), GetCurrentThreadId());
    if (ok && verified) *verified = std::move(st);
    return ok;
}

inline bool SameDeviceList(const std::vector<DeviceInfo>& a, const std::vector<DeviceInfo>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].id != b[i].id || a[i].name != b[i].name) return false;
    }
    return true;
}

inline std::wstring DeviceIdOf(IMMDevice* dev) {
    if (!dev) return std::wstring();
    LPWSTR id = nullptr;
    std::wstring out;
    if (SUCCEEDED(dev->GetId(&id)) && id) {
        out = id;
        CoTaskMemFree(id);
    }
    return out;
}

inline std::wstring DeviceNameOf(IMMDevice* dev) {
    if (!dev) return std::wstring();
    ComPtr<IPropertyStore> store;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &store)) || !store) return std::wstring();
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::wstring name;
    if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
        name = pv.pwszVal;
    }
    PropVariantClear(&pv);
    return name;
}

// RAII COM init that only uninitialises when it actually initialised.
struct ComScope {
    HRESULT hr;
    ComScope() : hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (hr == S_OK || hr == S_FALSE) CoUninitialize();
    }
};

inline bool Refresh() {
    ComScope com;
    State s;
    std::wstring preferredInputId;
    bool preferredUserSelected = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_hasPendingInput) {
            preferredInputId = g_pendingInputId;
            preferredUserSelected = true;
            g_hasPendingInput = false;
            g_pendingInputId.clear();
        } else {
            preferredInputId = g_state.inputId;
            preferredUserSelected = g_state.inputUserSelected;
        }
    }
    bool defaultRenderIsFxSound = false;
    ComPtr<IMMDeviceEnumerator> en;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) && en) {
        auto enumerate = [&](EDataFlow flow, std::vector<DeviceInfo>& list) {
            ComPtr<IMMDeviceCollection> coll;
            if (SUCCEEDED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &coll)) && coll) {
                UINT n = 0;
                coll->GetCount(&n);
                if (n > 64) n = 64;
                for (UINT i = 0; i < n; ++i) {
                    ComPtr<IMMDevice> d;
                    if (SUCCEEDED(coll->Item(i, &d)) && d) {
                        DeviceInfo info;
                        info.id = DeviceIdOf(d.Get());
                        info.name = DeviceNameOf(d.Get());
                        if (!info.name.empty() && !IsVirtualDevice(info.id, info.name)) {
                            list.push_back(std::move(info));
                        }
                    }
                }
            }
        };
        enumerate(eRender, s.outputs);
        enumerate(eCapture, s.inputs);

        ComPtr<IMMDevice> out;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &out)) && out) {
            s.outputName = DeviceNameOf(out.Get());
            const std::wstring id = DeviceIdOf(out.Get());
            for (size_t i = 0; i < s.outputs.size(); ++i) {
                if (_wcsicmp(s.outputs[i].id.c_str(), id.c_str()) == 0) s.outputIndex = static_cast<int>(i);
            }
            if (s.outputIndex >= 0 && static_cast<size_t>(s.outputIndex) < s.outputs.size() &&
                IsFxSoundEndpoint(s.outputs[static_cast<size_t>(s.outputIndex)])) {
                defaultRenderIsFxSound = true;
            }
            {
                // PKEY_AudioEndpoint_FormFactor, defined locally so no extra import library is needed.
                static const PROPERTYKEY kFormFactor = {
                    {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};
                ComPtr<IPropertyStore> store;
                PROPVARIANT form;
                PropVariantInit(&form);
                if (SUCCEEDED(out->OpenPropertyStore(STGM_READ, &store)) && store &&
                    SUCCEEDED(store->GetValue(kFormFactor, &form)) && form.vt == VT_UI4) {
                    s.outputFormFactor = static_cast<int>(form.ulVal);
                }
                PropVariantClear(&form);
            }
            ComPtr<IAudioEndpointVolume> vol;
            if (SUCCEEDED(out->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                        reinterpret_cast<void**>(vol.GetAddressOf()))) &&
                vol) {
                float scalar = 0.0f;
                if (SUCCEEDED(vol->GetMasterVolumeLevelScalar(&scalar))) {
                    if (scalar < 0.0f) scalar = 0.0f;
                    if (scalar > 1.0f) scalar = 1.0f;
                    s.masterPercent = static_cast<int>(scalar * 100.0f + 0.5f);
                    s.valid = true;
                }
                BOOL muted = FALSE;
                if (SUCCEEDED(vol->GetMute(&muted))) s.muted = muted != FALSE;
            }
        }

        // Windows default capture endpoint: used as the initial/fallback
        // choice and remembered so the UI can tell whether the user picked a
        // different device explicitly. We never change the Windows default.
        ComPtr<IMMDevice> defaultIn;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &defaultIn)) && defaultIn) {
            s.defaultInputId = DeviceIdOf(defaultIn.Get());
        }

        // Resolve the controlled capture endpoint: an explicit still-present
        // user choice wins; otherwise follow the Windows default (or the first
        // active device if Windows has no default console capture endpoint).
        int selectedInput = -1;
        if (preferredUserSelected && !preferredInputId.empty()) {
            for (size_t i = 0; i < s.inputs.size(); ++i) {
                if (_wcsicmp(s.inputs[i].id.c_str(), preferredInputId.c_str()) == 0) {
                    selectedInput = static_cast<int>(i);
                    break;
                }
            }
        }
        if (selectedInput < 0 && !s.defaultInputId.empty()) {
            for (size_t i = 0; i < s.inputs.size(); ++i) {
                if (_wcsicmp(s.inputs[i].id.c_str(), s.defaultInputId.c_str()) == 0) {
                    selectedInput = static_cast<int>(i);
                    break;
                }
            }
        }
        if (selectedInput < 0 && !s.inputs.empty()) selectedInput = 0;
        if (selectedInput >= 0) {
            s.inputIndex = selectedInput;
            s.inputId = s.inputs[static_cast<size_t>(selectedInput)].id;
            s.inputName = s.inputs[static_cast<size_t>(selectedInput)].name;
            s.inputUserSelected = preferredUserSelected && !s.defaultInputId.empty() &&
                                  _wcsicmp(s.inputId.c_str(), s.defaultInputId.c_str()) != 0 &&
                                  !preferredInputId.empty() &&
                                  _wcsicmp(s.inputId.c_str(), preferredInputId.c_str()) == 0;
            ComPtr<IMMDevice> in;
            if (SUCCEEDED(en->GetDevice(s.inputId.c_str(), &in)) && in) {
                ComPtr<IAudioEndpointVolume> vol;
                if (SUCCEEDED(in->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                           reinterpret_cast<void**>(vol.GetAddressOf()))) &&
                    vol) {
                    float scalar = 0.0f;
                    if (SUCCEEDED(vol->GetMasterVolumeLevelScalar(&scalar))) {
                        if (scalar < 0.0f) scalar = 0.0f;
                        if (scalar > 1.0f) scalar = 1.0f;
                        s.micPercent = static_cast<int>(scalar * 100.0f + 0.5f);
                        s.micAvailable = true;
                    }
                    BOOL muted = FALSE;
                    if (SUCCEEDED(vol->GetMute(&muted))) s.micMuted = muted != FALSE;
                }
            }
        }
        bool hasFxSoundEndpoint = false;
        for (const DeviceInfo& d : s.outputs) {
            if (IsFxSoundEndpoint(d)) {
                hasFxSoundEndpoint = true;
                break;
            }
        }
        if (defaultRenderIsFxSound) {
            // Windows' default endpoint is FxSound's virtual mixer. Show the
            // physical output FxSound currently routes to, not the mixer name.
            std::lock_guard<std::mutex> fxLock(g_fxStatusMutex);
            if (g_fxStatus.valid && !g_fxStatus.selectedOutput.empty()) {
                s.outputName = g_fxStatus.selectedOutput;
            }
        }
        if (hasFxSoundEndpoint) {
            std::lock_guard<std::mutex> fxLock(g_fxStatusMutex);
            if (g_fxStatus.valid) {
                s.fxSoundActive = true;
                // While FxSound switches output it briefly makes the physical
                // endpoint default before reclaiming it; keep showing the real
                // routed output in both phases.
                if (!g_fxStatus.selectedOutput.empty()) s.outputName = g_fxStatus.selectedOutput;
            }
        }
    }
    {
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            changed = s.masterPercent != g_state.masterPercent || s.muted != g_state.muted ||
                      s.micPercent != g_state.micPercent || s.micMuted != g_state.micMuted ||
                      s.micAvailable != g_state.micAvailable ||
                      s.outputName != g_state.outputName || s.inputName != g_state.inputName ||
                      s.valid != g_state.valid || s.outputIndex != g_state.outputIndex ||
                      s.inputIndex != g_state.inputIndex || s.inputId != g_state.inputId ||
                      s.defaultInputId != g_state.defaultInputId ||
                      s.inputUserSelected != g_state.inputUserSelected ||
                      s.outputFormFactor != g_state.outputFormFactor ||
                      s.fxSoundActive != g_state.fxSoundActive ||
                      !SameDeviceList(s.outputs, g_state.outputs) || !SameDeviceList(s.inputs, g_state.inputs);
            g_state = std::move(s);
        }
        g_revision.fetch_add(1, std::memory_order_relaxed);
        if (changed) {
            const State copy = Get();
            Wh_Log(L"AudioScene: valid=%d master=%d muted=%d mic=%d/%d avail=%d out=\"%ls\" idx=%d/%d formFactor=%d in=\"%ls\" sel=%d user=%d ins=%zu",
                   copy.valid ? 1 : 0, copy.masterPercent, copy.muted ? 1 : 0, copy.micPercent,
                   copy.micMuted ? 1 : 0, copy.micAvailable ? 1 : 0, copy.outputName.c_str(), copy.outputIndex,
                   copy.inputIndex, copy.outputFormFactor, copy.inputName.c_str(),
                   copy.inputIndex, copy.inputUserSelected ? 1 : 0, copy.inputs.size());
        }
        return changed;
    }
}

// Refreshes FxSound's selected physical output from the running app (CLI
// --status) when FxSound owns the Windows default endpoint. Runs on the audio
// worker thread only; never called from the UI/render thread.
inline bool RefreshFxSoundStatusForCurrentDefault() {
    const State snapshot = Get();
    bool hasFxEndpoint = false;
    for (const DeviceInfo& d : snapshot.outputs) {
        if (IsFxSoundEndpoint(d)) {
            hasFxEndpoint = true;
            break;
        }
    }
    FxSoundStatus st;
    bool ok = false;
    if (hasFxEndpoint) {
        const std::wstring exe = FindRunningProcessPath(L"FxSound.exe");
        if (!exe.empty()) ok = QueryFxSoundStatus(exe, &st);
    }
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_fxStatusMutex);
        if (ok) {
            changed = !g_fxStatus.valid || g_fxStatus.selectedOutput != st.selectedOutput ||
                      g_fxStatus.outputDevices != st.outputDevices;
            g_fxStatus = std::move(st);
        } else if (g_fxStatus.valid) {
            g_fxStatus = FxSoundStatus{};
            changed = true;
        }
    }
    if (changed) Refresh();
    return changed;
}

inline void CommitEndpointChange() { Refresh(); }

// Called from the Windows endpoint-volume callback (not only DeskPulse's own
// slider) so the Audio Scene dashboard reads the new level without waiting for
// the periodic Refresh. Never opens endpoints or invokes COM here.
inline void ApplySystemReading(int percent, bool muted) {
    percent = std::clamp(percent, 0, 100);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_state.valid || g_state.masterPercent != percent || g_state.muted != muted) {
        g_state.masterPercent = percent;
        g_state.muted = muted;
        g_state.valid = true;
        g_revision.fetch_add(1, std::memory_order_relaxed);
    }
}

// Same fast path for the selected microphone's endpoint-volume callback, so
// the microphone row never relies on a polling loop to stay current. Ignored
// when the callback's endpoint is no longer the one shown by the Volume scene.
inline bool ApplySystemMicReading(const std::wstring& deviceId, int percent, bool muted) {
    percent = std::clamp(percent, 0, 100);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (deviceId.empty() || _wcsicmp(g_state.inputId.c_str(), deviceId.c_str()) != 0) return false;
    if (g_state.micPercent != percent || g_state.micMuted != muted || !g_state.micAvailable) {
        g_state.micPercent = percent;
        g_state.micMuted = muted;
        g_state.micAvailable = true;
        g_revision.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    return false;
}

// Updates only the in-memory state (no COM / hardware write). Used while a
// slider drag previews a new level between throttled hardware writes, so the
// knob follows the pointer smoothly without a COM round-trip per mouse move.
inline void PreviewMasterPercent(int pct) {
    pct = std::clamp(pct, 0, 100);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_state.valid || g_state.masterPercent != pct) {
        g_state.masterPercent = pct;
        g_state.valid = true;
        g_revision.fetch_add(1, std::memory_order_relaxed);
    }
}

// Same in-memory preview for the selected microphone slider. Writes to the
// capture endpoint are coalesced separately by SetSelectedMicPercent().
inline void PreviewMicPercent(int pct) {
    pct = std::clamp(pct, 0, 100);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state.micAvailable && g_state.micPercent != pct) {
        g_state.micPercent = pct;
        g_revision.fetch_add(1, std::memory_order_relaxed);
    }
}

// Queues a capture-device choice for the audio worker. Does not change the
// Windows default recording device and does not touch the output endpoint.
inline bool RequestInputByIndex(int index) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (index < 0 || index >= static_cast<int>(g_state.inputs.size())) return false;
    const std::wstring id = g_state.inputs[static_cast<size_t>(index)].id;
    if (id.empty()) return false;
    if (!g_hasPendingInput && g_state.inputId == id && g_state.inputIndex == index) return false;
    g_pendingInputId = id;
    g_hasPendingInput = true;
    return true;
}

inline bool RequestNextInput() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state.inputs.size() < 2) return false;
    const int count = static_cast<int>(g_state.inputs.size());
    int cur = g_state.inputIndex;
    const std::wstring wanted = g_hasPendingInput ? g_pendingInputId : g_state.inputId;
    for (int i = 0; i < count; ++i) {
        if (_wcsicmp(g_state.inputs[static_cast<size_t>(i)].id.c_str(), wanted.c_str()) == 0) {
            cur = i;  // current choice is the pending one
            break;
        }
    }
    const int next = (cur < 0) ? 0 : (cur + 1) % count;
    const std::wstring id = g_state.inputs[static_cast<size_t>(next)].id;
    if (id.empty() || (!g_hasPendingInput && id == g_state.inputId)) return false;
    g_pendingInputId = id;
    g_hasPendingInput = true;
    return true;
}

inline bool SetMasterPercent(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    bool ok = false;
    {
        ComScope com;
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioEndpointVolume> vol;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) && en &&
            SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev &&
            SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(vol.GetAddressOf()))) &&
            vol) {
            ok = SUCCEEDED(vol->SetMasterVolumeLevelScalar(pct / 100.0f, nullptr));
        }
    }
    Wh_Log(L"AudioScene: SetMasterPercent(%d) ok=%d", pct, ok ? 1 : 0);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_state.masterPercent = pct;
        g_state.valid = g_state.valid || ok;
    }
    g_revision.fetch_add(1, std::memory_order_relaxed);
    return ok;
}

inline bool SetMuted(bool mute) {
    bool ok = false;
    {
        ComScope com;
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioEndpointVolume> vol;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) && en &&
            SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev &&
            SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(vol.GetAddressOf()))) &&
            vol) {
            ok = SUCCEEDED(vol->SetMute(mute ? TRUE : FALSE, nullptr));
        }
    }
    Wh_Log(L"AudioScene: SetMuted(%d) ok=%d", mute ? 1 : 0, ok ? 1 : 0);
    if (ok) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_state.muted = mute;
    }
    g_revision.fetch_add(1, std::memory_order_relaxed);
    return ok;
}

inline bool ToggleMute() {
    bool muted = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        muted = g_state.muted;
    }
    return SetMuted(!muted);
}

// Opens the capture endpoint currently selected in the Volume scene. Returns
// false when no capture device is selected.
inline bool OpenSelectedCapture(ComPtr<IMMDeviceEnumerator>& en, ComPtr<IMMDevice>& dev,
                                ComPtr<IAudioEndpointVolume>& vol, std::wstring* idOut) {
    std::wstring id;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        id = g_state.inputId;
    }
    if (idOut) *idOut = id;
    if (id.empty()) return false;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) || !en) return false;
    if (FAILED(en->GetDevice(id.c_str(), &dev)) || !dev) return false;
    if (FAILED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void**>(vol.GetAddressOf()))) ||
        !vol) {
        return false;
    }
    return true;
}

inline bool SetSelectedMicPercent(int pct) {
    pct = std::clamp(pct, 0, 100);
    bool ok = false;
    std::wstring deviceId;
    {
        ComScope com;
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioEndpointVolume> vol;
        if (OpenSelectedCapture(en, dev, vol, &deviceId) && vol) {
            ok = SUCCEEDED(vol->SetMasterVolumeLevelScalar(pct / 100.0f, nullptr));
        }
    }
    Wh_Log(L"AudioScene: SetSelectedMicPercent(%d) ok=%d", pct, ok ? 1 : 0);
    if (ok) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (_wcsicmp(g_state.inputId.c_str(), deviceId.c_str()) == 0 && g_state.micAvailable) {
            g_state.micPercent = pct;
        }
    }
    g_revision.fetch_add(1, std::memory_order_relaxed);
    return ok;
}

inline bool SetSelectedMicMuted(bool mute) {
    bool ok = false;
    std::wstring deviceId;
    {
        ComScope com;
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioEndpointVolume> vol;
        if (OpenSelectedCapture(en, dev, vol, &deviceId) && vol) {
            ok = SUCCEEDED(vol->SetMute(mute ? TRUE : FALSE, nullptr));
        }
    }
    Wh_Log(L"AudioScene: SetSelectedMicMuted(%d) ok=%d", mute ? 1 : 0, ok ? 1 : 0);
    if (ok) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (_wcsicmp(g_state.inputId.c_str(), deviceId.c_str()) == 0) {
            g_state.micMuted = mute;
            g_state.micAvailable = true;
        }
    }
    g_revision.fetch_add(1, std::memory_order_relaxed);
    return ok;
}

inline bool ToggleSelectedMicMuted() {
    bool micMuted = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_state.inputId.empty()) return false;
        micMuted = g_state.micMuted;
    }
    return SetSelectedMicMuted(!micMuted);
}

inline bool SetDefaultEndpoint(const std::wstring& deviceId, EDataFlow flow) {
    if (deviceId.empty()) return false;
    const ULONGLONG started = GetTickCount64();
    const DWORD tid = GetCurrentThreadId();
    bool ok = false;
    HRESULT hrSet = E_FAIL;
    HRESULT hrCom = E_FAIL;
    HRESULT hrCreate = E_FAIL;
    {
        ComScope com;
        hrCom = com.hr;
        ComPtr<IUnknown> unknown;
        hrCreate = CoCreateInstance(__uuidof(PolicyConfigClient), nullptr, CLSCTX_ALL, IID_PolicyConfig,
                                    reinterpret_cast<void**>(unknown.GetAddressOf()));
        if (SUCCEEDED(hrCreate) && unknown) {
            // IPolicyConfig vtable: IUnknown (0..2), then GetMixFormat (3),
            // GetDeviceFormat (4), ResetDeviceFormat (5), SetDeviceFormat (6),
            // GetProcessingPeriod (7), SetProcessingPeriod (8), GetShareMode (9),
            // SetShareMode (10), GetPropertyValue (11), SetPropertyValue (12),
            // SetDefaultEndpoint (13).
            using SetDefaultEndpointFn = HRESULT(STDMETHODCALLTYPE*)(void*, PCWSTR, ERole);
            void** vtbl = *reinterpret_cast<void***>(unknown.Get());
            const auto setDefault = reinterpret_cast<SetDefaultEndpointFn>(vtbl[13]);
            // Change only the media output role. Windows keeps the Console
            // playback role in step with Multimedia, while Communications is
            // an independent voice/headset choice that a music output switch
            // must not alter.
            hrSet = setDefault(unknown.Get(), deviceId.c_str(), eMultimedia);
            ok = SUCCEEDED(hrSet);
        }
    }
    Refresh();
    Wh_Log(L"AudioScene: SetDefaultEndpoint tid=%lu flow=%d method=IPolicyConfig::SetDefaultEndpoint role=eMultimedia device=\"%ls\" comHr=0x%08lX createHr=0x%08lX hr=0x%08lX ok=%d durationMs=%llu",
           tid, static_cast<int>(flow), deviceId.c_str(), static_cast<unsigned long>(hrCom),
           static_cast<unsigned long>(hrCreate), static_cast<unsigned long>(hrSet), ok ? 1 : 0,
           static_cast<unsigned long long>(GetTickCount64() - started));
    return ok;
}

// Moves to the next active output (wraps around). Returns the index selected,
// or -1 when no switch was possible. Never blocks the caller's UI thread:
// callers queue this onto the audio worker. FxSound is never suspended; when
// it owns the Windows default endpoint its own CLI changes the physical output.
inline int CycleDefaultDevice(EDataFlow flow) {
    const ULONGLONG started = GetTickCount64();
    const DWORD tid = GetCurrentThreadId();
    Refresh();
    State s = Get();
    const bool defaultRenderIsFxSound = s.outputIndex >= 0 &&
        static_cast<size_t>(s.outputIndex) < s.outputs.size() &&
        IsFxSoundEndpoint(s.outputs[static_cast<size_t>(s.outputIndex)]);
    if (flow == eRender && (s.fxSoundActive || defaultRenderIsFxSound)) {
        const std::wstring exe = FindRunningProcessPath(L"FxSound.exe");
        if (!exe.empty()) {
            FxSoundStatus st;
            if (QueryFxSoundStatus(exe, &st) && st.outputDevices.size() >= 2) {
                {
                    std::lock_guard<std::mutex> lock(g_fxStatusMutex);
                    g_fxStatus = st;
                }
                int cur = -1;
                for (size_t i = 0; i < st.outputDevices.size(); ++i) {
                    if (_wcsicmp(st.outputDevices[i].c_str(), st.selectedOutput.c_str()) == 0) {
                        cur = static_cast<int>(i);
                        break;
                    }
                }
                const int next = (cur < 0) ? 0 : (cur + 1) % static_cast<int>(st.outputDevices.size());
                const std::wstring targetName = st.outputDevices[static_cast<size_t>(next)];
                if (!targetName.empty() && _wcsicmp(targetName.c_str(), st.selectedOutput.c_str()) != 0) {
                    Wh_Log(L"AudioScene: cycle begin tid=%lu method=FxSoundCLI current=\"%ls\" target=\"%ls\" roles=none",
                           tid, st.selectedOutput.c_str(), targetName.c_str());
                    FxSoundStatus verified;
                    if (SetFxSoundOutput(exe, targetName, &verified)) {
                        {
                            std::lock_guard<std::mutex> lock(g_fxStatusMutex);
                            g_fxStatus = std::move(verified);
                        }
                        Refresh();
                        const State now = Get();
                        int result = next;
                        for (size_t i = 0; i < now.outputs.size(); ++i) {
                            if (_wcsicmp(now.outputs[i].name.c_str(), targetName.c_str()) == 0) {
                                result = static_cast<int>(i);
                                break;
                            }
                        }
                        Wh_Log(L"AudioScene: cycle end tid=%lu method=FxSoundCLI result=%d \"%ls\" durationMs=%llu",
                               tid, result, targetName.c_str(),
                               static_cast<unsigned long long>(GetTickCount64() - started));
                        return result;
                    }
                    Wh_Log(L"AudioScene: cycle end tid=%lu method=FxSoundCLI failed (output unchanged) durationMs=%llu",
                           tid, static_cast<unsigned long long>(GetTickCount64() - started));
                    return -1;
                }
            } else {
                Wh_Log(L"AudioScene: FxSound status unavailable or has fewer than two outputs; falling back");
            }
        }
    }

    const std::vector<DeviceInfo>* list = (flow == eRender) ? &s.outputs : &s.inputs;
    int cur = s.outputIndex;
    if (flow != eRender) cur = s.inputIndex;
    if (!list || list->size() < 2) return -1;
    const int count = static_cast<int>(list->size());
    const int next = (cur < 0) ? 0 : (cur + 1) % count;
    const std::wstring targetId = (*list)[static_cast<size_t>(next)].id;
    const std::wstring targetName = (*list)[static_cast<size_t>(next)].name;
    Wh_Log(L"AudioScene: cycle begin tid=%lu method=IPolicyConfig current=%d target=%d \"%ls\" role=eMultimedia",
           tid, cur, next, targetName.c_str());
    const bool ok = SetDefaultEndpoint(targetId, flow);
    Refresh();
    const State finalState = Get();
    Wh_Log(L"AudioScene: cycle end tid=%lu method=IPolicyConfig target=%d \"%ls\" applied=%d durationMs=%llu",
           tid, next, targetName.c_str(), ok && finalState.outputIndex == next ? 1 : 0,
           static_cast<unsigned long long>(GetTickCount64() - started));
    return ok ? next : -1;
}

}  // namespace AudioScene
