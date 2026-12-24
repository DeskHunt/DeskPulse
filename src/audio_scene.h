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
    std::wstring inputName;
    std::vector<DeviceInfo> outputs;
    std::vector<DeviceInfo> inputs;
    int outputIndex = -1;
    int inputIndex = -1;
    int outputFormFactor = -1;          // EndpointFormFactor of the default output (3 headphones, 1 speakers, ...)
};

inline std::mutex g_mutex;
inline State g_state;
inline std::atomic<unsigned> g_revision{0};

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

        ComPtr<IMMDevice> in;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &in)) && in) {
            s.inputName = DeviceNameOf(in.Get());
            const std::wstring id = DeviceIdOf(in.Get());
            for (size_t i = 0; i < s.inputs.size(); ++i) {
                if (_wcsicmp(s.inputs[i].id.c_str(), id.c_str()) == 0) s.inputIndex = static_cast<int>(i);
            }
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
    {
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            changed = s.masterPercent != g_state.masterPercent || s.muted != g_state.muted ||
                      s.micPercent != g_state.micPercent || s.micMuted != g_state.micMuted ||
                      s.outputName != g_state.outputName || s.inputName != g_state.inputName ||
                      s.valid != g_state.valid || s.outputs.size() != g_state.outputs.size() ||
                      s.inputs.size() != g_state.inputs.size();
            g_state = std::move(s);
        }
        g_revision.fetch_add(1, std::memory_order_relaxed);
        if (changed) {
            const State copy = Get();
            Wh_Log(L"AudioScene: valid=%d master=%d muted=%d mic=%d/%d out=\"%ls\" in=\"%ls\" outs=%zu ins=%zu",
                   copy.valid ? 1 : 0, copy.masterPercent, copy.muted ? 1 : 0, copy.micPercent,
                   copy.micMuted ? 1 : 0, copy.outputName.c_str(), copy.inputName.c_str(), copy.outputs.size(),
                   copy.inputs.size());
        }
        return changed;
    }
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

// Same fast path for the default microphone volume/mute callback, so the
// microphone row never relies on a polling loop to stay current.
inline void ApplySystemMicReading(int percent, bool muted) {
    percent = std::clamp(percent, 0, 100);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state.micPercent != percent || g_state.micMuted != muted || !g_state.micAvailable) {
        g_state.micPercent = percent;
        g_state.micMuted = muted;
        g_state.micAvailable = true;
        g_revision.fetch_add(1, std::memory_order_relaxed);
    }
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

inline bool SetMicMuted(bool mute) {
    bool ok = false;
    {
        ComScope com;
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioEndpointVolume> vol;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) && en &&
            SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev)) && dev &&
            SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(vol.GetAddressOf()))) &&
            vol) {
            ok = SUCCEEDED(vol->SetMute(mute ? TRUE : FALSE, nullptr));
        }
    }
    Wh_Log(L"AudioScene: SetMicMuted(%d) ok=%d", mute ? 1 : 0, ok ? 1 : 0);
    if (ok) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_state.micMuted = mute;
    }
    g_revision.fetch_add(1, std::memory_order_relaxed);
    return ok;
}

inline bool ToggleMicMuted() {
    bool micMuted = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        micMuted = g_state.micMuted;
    }
    return SetMicMuted(!micMuted);
}

inline bool SetDefaultEndpoint(const std::wstring& deviceId, EDataFlow flow) {
    if (deviceId.empty()) return false;
    bool ok = false;
    {
        ComScope com;
        ComPtr<IUnknown> unknown;
        if (SUCCEEDED(CoCreateInstance(__uuidof(PolicyConfigClient), nullptr, CLSCTX_ALL, IID_PolicyConfig,
                                       reinterpret_cast<void**>(unknown.GetAddressOf()))) &&
            unknown) {
            // IPolicyConfig vtable: IUnknown (0..2), then GetMixFormat (3),
            // GetDeviceFormat (4), ResetDeviceFormat (5), SetDeviceFormat (6),
            // GetProcessingPeriod (7), SetProcessingPeriod (8), GetShareMode (9),
            // SetShareMode (10), GetPropertyValue (11), SetPropertyValue (12),
            // SetDefaultEndpoint (13).
            using SetDefaultEndpointFn = HRESULT(STDMETHODCALLTYPE*)(void*, PCWSTR, ERole);
            void** vtbl = *reinterpret_cast<void***>(unknown.Get());
            const auto setDefault = reinterpret_cast<SetDefaultEndpointFn>(vtbl[13]);
            const HRESULT hr1 = setDefault(unknown.Get(), deviceId.c_str(), eConsole);
            const HRESULT hr2 = setDefault(unknown.Get(), deviceId.c_str(), eMultimedia);
            const HRESULT hr3 = setDefault(unknown.Get(), deviceId.c_str(), eCommunications);
            ok = SUCCEEDED(hr1) && SUCCEEDED(hr2) && SUCCEEDED(hr3);
        }
    }
    Wh_Log(L"AudioScene: SetDefaultEndpoint(flow=%d) ok=%d", static_cast<int>(flow), ok ? 1 : 0);
    Refresh();
    return ok;
}

// ---- FxSound workaround ------------------------------------------------
// When FxSound runs it is the default playback device and immediately grabs
// the default role back after any other endpoint is selected (measured: under
// 250 ms), which made "Сменить" look like it worked once and then stopped
// changing anything. While the user has cycled to a real device we suspend
// FxSound so the choice sticks; cycling back to the FxSound endpoint resumes
// it, and shutdown always resumes it so the user's app is never left frozen.
inline std::vector<HANDLE>& SuspendedFxSound() {
    static std::vector<HANDLE> handles;
    return handles;
}
inline std::atomic<bool> g_fxSwitchInProgress{false};
inline HANDLE g_fxPauseMutex = nullptr;
inline bool FxSwitchInProgress() { return g_fxSwitchInProgress.load(std::memory_order_relaxed); }
struct FxSwitchGuard {
    FxSwitchGuard() { g_fxSwitchInProgress.store(true, std::memory_order_relaxed); }
    ~FxSwitchGuard() { g_fxSwitchInProgress.store(false, std::memory_order_relaxed); }
};

inline bool IsFxSoundEndpoint(const DeviceInfo& d) {
    return ContainsCI(d.id, L"FxSound") || ContainsCI(d.name, L"FxSound");
}

inline bool FxSoundIsEndpoint(const State& s, int index) {
    return index >= 0 && static_cast<size_t>(index) < s.outputs.size() && IsFxSoundEndpoint(s.outputs[static_cast<size_t>(index)]);
}

inline bool SuspendFxSound() {
    typedef LONG(NTAPI* NtSuspendProcess_t)(HANDLE);
    static NtSuspendProcess_t suspend = reinterpret_cast<NtSuspendProcess_t>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSuspendProcess"));
    if (!suspend) return false;
    auto& handles = SuspendedFxSound();
    if (!handles.empty()) return true;  // already suspended by us
    // Each monitor runs its own DeskPulse process. Only the first one may
    // suspend FxSound: suspending an already-suspended process would stack
    // suspend counts and the second instance's resume would leave it frozen.
    if (!g_fxPauseMutex) {
        HANDLE m = CreateMutexW(nullptr, FALSE, L"Local\\DeskPulse.FxSoundPaused");
        if (m) {
            if (GetLastError() == ERROR_ALREADY_EXISTS) {
                CloseHandle(m);
                Wh_Log(L"AudioScene: FxSound already paused by another DeskPulse instance");
                return true;
            }
            g_fxPauseMutex = m;
        }
    }
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool any = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"FxSound.exe") != 0) continue;
            HANDLE h = OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, pe.th32ProcessID);
            if (!h) continue;
            if (suspend(h) == 0) {
                handles.push_back(h);
                any = true;
                Wh_Log(L"AudioScene: paused FxSound (pid %lu) so the chosen output stays default", pe.th32ProcessID);
            } else {
                CloseHandle(h);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    if (!any && g_fxPauseMutex) {
        ReleaseMutex(g_fxPauseMutex);
        CloseHandle(g_fxPauseMutex);
        g_fxPauseMutex = nullptr;
    }
    return any;
}

inline void ResumeFxSound() {
    typedef LONG(NTAPI* NtResumeProcess_t)(HANDLE);
    static NtResumeProcess_t resume = reinterpret_cast<NtResumeProcess_t>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtResumeProcess"));
    auto& handles = SuspendedFxSound();
    if (!handles.empty()) {
        for (HANDLE h : handles) {
            if (resume) resume(h);
            CloseHandle(h);
        }
        handles.clear();
        Wh_Log(L"AudioScene: resumed FxSound");
    }
    if (g_fxPauseMutex) {
        ReleaseMutex(g_fxPauseMutex);
        CloseHandle(g_fxPauseMutex);
        g_fxPauseMutex = nullptr;
    }
}

inline void ResumeSuspended() { ResumeFxSound(); }
inline bool HasSuspendedFxSound() { return !SuspendedFxSound().empty(); }

// Moves to the next active device of the given flow (wraps around). Returns
// the index selected, or -1 when fewer than two devices exist.
inline int CycleDefaultDevice(EDataFlow flow) {
    FxSwitchGuard switchGuard;
    State s = Get();
    Refresh();
    s = Get();
    const std::vector<DeviceInfo>* list = (flow == eRender) ? &s.outputs : &s.inputs;
    int cur = s.outputIndex;
    if (flow != eRender) cur = s.inputIndex;
    if (!list || list->size() < 2) return -1;
    const int count = static_cast<int>(list->size());
    const int next = (cur < 0) ? 0 : (cur + 1) % count;
    const std::wstring targetId = (*list)[static_cast<size_t>(next)].id;
    const std::wstring targetName = (*list)[static_cast<size_t>(next)].name;

    if (flow == eRender && IsFxSoundEndpoint((*list)[static_cast<size_t>(next)])) {
        // The mixer itself is the destination: let it run again, then select it.
        ResumeFxSound();
        SetDefaultEndpoint(targetId, flow);
        return next;
    }

    if (flow == eRender) {
        // FxSound owns the default role while it runs and reclaims it within a
        // few hundred milliseconds. Pause it first so the choice sticks on the
        // very first click; it is resumed when the mixer endpoint is selected
        // again or when DeskPulse exits.
        bool hasFxSoundEndpoint = false;
        for (const DeviceInfo& d : s.outputs) {
            if (IsFxSoundEndpoint(d)) {
                hasFxSoundEndpoint = true;
                break;
            }
        }
        if (hasFxSoundEndpoint) {
            SuspendFxSound();
        }
    }

    SetDefaultEndpoint(targetId, flow);
    if (flow != eRender) return next;

    // Verify the switch and try once more if something stole the default back.
    for (int attempt = 0; attempt < 2; ++attempt) {
        Sleep(180);
        Refresh();
        const State now = Get();
        if (now.outputIndex == next) break;
        if (FxSoundIsEndpoint(now, now.outputIndex)) {
            SuspendFxSound();
        }
        SetDefaultEndpoint(targetId, flow);
    }
    Refresh();
    const State finalState = Get();
    Wh_Log(L"AudioScene: cycle output %d -> %d '%ls' (%ls; FxSound endpoints=%d)",
           cur, next, targetName.c_str(),
           finalState.outputIndex == next ? L"applied" : L"reverted",
           finalState.outputIndex >= 0 && static_cast<size_t>(finalState.outputIndex) < finalState.outputs.size() &&
                   IsFxSoundEndpoint(finalState.outputs[static_cast<size_t>(finalState.outputIndex)]) ? 1 : 0);
    return next;
}

}  // namespace AudioScene
