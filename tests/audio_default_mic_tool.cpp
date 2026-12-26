// DeskPulse test helper: changes the Windows *default* capture endpoint through
// the documented Core Audio API so a running DeskPulse instance can be checked
// for external mute/level synchronization. Development test tool only; it is
// not part of DeskPulse.exe and never records or listens to audio.

#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <cwchar>

using Microsoft::WRL::ComPtr;

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) {
        std::fwprintf(stderr, L"usage: %ls mute <0|1> | volume <0..100>\n", argv[0]);
        return 2;
    }
    const bool muteCmd = _wcsicmp(argv[1], L"mute") == 0;
    const bool volumeCmd = _wcsicmp(argv[1], L"volume") == 0;
    if (!muteCmd && !volumeCmd) return 2;
    const int value = _wtoi(argv[2]);
    if (muteCmd && value != 0 && value != 1) return 2;
    if (volumeCmd && (value < 0 || value > 100)) return 2;

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int rc = 1;
    {
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioEndpointVolume> vol;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) && en &&
            SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev)) && dev &&
            SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(vol.GetAddressOf()))) &&
            vol) {
            const HRESULT hr = muteCmd ? vol->SetMute(value ? TRUE : FALSE, nullptr)
                                       : vol->SetMasterVolumeLevelScalar(value / 100.0f, nullptr);
            std::wprintf(L"default capture %ls(%d): hr=0x%08lX\n", muteCmd ? L"mute" : L"volume", value,
                         static_cast<unsigned long>(hr));
            rc = SUCCEEDED(hr) ? 0 : 1;
        } else {
            std::fwprintf(stderr, L"default capture endpoint unavailable\n");
        }
    }
    if (SUCCEEDED(hrCom)) CoUninitialize();
    return rc;
}
