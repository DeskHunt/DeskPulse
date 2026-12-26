// DeskPulse platform probe (Windows Core Audio + power status).
// Read-only with respect to audio hardware: it refreshes the AudioScene
// snapshot, checks capture-device selection in memory, and prints the live
// power-status reading. It never changes the Windows default endpoint, never
// sets volume/mute, never records audio and never plays/listens to anything.

#include <windows.h>
#include <mmdeviceapi.h>
#include <cstdio>
#include <string>

#include "wh_compat.h"
#include "audio_scene.h"
#include "battery_core.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const char* expr, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, expr);
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

const wchar_t* StatusText(DeskPulse::BatteryCore::Status s) {
    switch (s) {
        case DeskPulse::BatteryCore::Status::Charging: return L"Charging";
        case DeskPulse::BatteryCore::Status::OnBattery: return L"OnBattery";
        case DeskPulse::BatteryCore::Status::PluggedIn: return L"PluggedIn";
        default: return L"Unknown";
    }
}

}  // namespace

int main() {
    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::printf("DeskPulse platform probe\n");
    auto Utf8 = [](const wchar_t* s) -> std::string {
        if (!s || !*s) return std::string();
        const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 1) return std::string();
        std::string out(static_cast<size_t>(n - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n - 1, nullptr, nullptr);
        return out;
    };

    // 1. Power status (works on both desktops and laptops).
    SYSTEM_POWER_STATUS ps = {};
    const BOOL powerOk = GetSystemPowerStatus(&ps);
    Check(powerOk != FALSE, "GetSystemPowerStatus", __LINE__);
    if (powerOk) {
        const int life = ps.BatteryLifeTime == BATTERY_LIFE_UNKNOWN
                             ? -1
                             : static_cast<int>(std::min<DWORD>(ps.BatteryLifeTime, 0x7fffffffu));
        const DeskPulse::BatteryCore::Reading br = DeskPulse::BatteryCore::ParsePowerStatus(
            ps.ACLineStatus, ps.BatteryFlag, ps.BatteryLifePercent, life);
        std::printf("power: present=%d ac=%d flag=0x%02X percent=%d status=%ls "
                    "secondsRemaining=%d reliableTime=%d\n",
                    br.present ? 1 : 0, ps.ACLineStatus == 1 ? 1 : 0,
                    static_cast<unsigned>(ps.BatteryFlag), br.percent, StatusText(br.status),
                    br.secondsRemaining, br.HasReliableTime() ? 1 : 0);
        // A desktop must report no battery in the same way the card logic does.
        if (ps.BatteryFlag == 128) CHECK(!br.present, "desktop/no-battery flag parses as absent");
        if (!br.present) CHECK(!br.HasReliableTime(), "absent battery has no time estimate");
    }

    // 2. Core Audio: refresh snapshot (read-only) and print devices.
    const bool changed = AudioScene::Refresh();
    const AudioScene::State st = AudioScene::Get();
    const std::string outNameU = Utf8(st.outputName.c_str());
    const std::string inNameU = Utf8(st.inputName.c_str());
    std::printf("audio: refreshed=%d outputs=%zu inputs=%zu\n", changed ? 1 : 0, st.outputs.size(),
                st.inputs.size());
    std::printf("audio: default/selected output: \"%s\" valid=%d percent=%d muted=%d\n",
                outNameU.empty() ? "(none)" : outNameU.c_str(), st.valid ? 1 : 0, st.masterPercent,
                st.muted ? 1 : 0);
    std::printf("audio: selected capture[%d] \"%s\" available=%d percent=%d muted=%d "
                "userSelected=%d defaultIdPresent=%d\n",
                st.inputIndex, inNameU.empty() ? "(none)" : inNameU.c_str(), st.micAvailable ? 1 : 0,
                st.micPercent, st.micMuted ? 1 : 0, st.inputUserSelected ? 1 : 0,
                st.defaultInputId.empty() ? 0 : 1);
    for (size_t i = 0; i < st.inputs.size(); ++i) {
        const std::string name = Utf8(st.inputs[i].name.c_str());
        std::printf("audio: capture[%zu] \"%s\"%s\n", i, name.empty() ? "(unnamed)" : name.c_str(),
                    static_cast<int>(i) == st.inputIndex ? " [selected]" : "");
    }
    for (size_t i = 0; i < st.outputs.size(); ++i) {
        const std::string name = Utf8(st.outputs[i].name.c_str());
        std::printf("audio: render[%zu] \"%s\"%s\n", i, name.empty() ? "(unnamed)" : name.c_str(),
                    static_cast<int>(i) == st.outputIndex ? " [default]" : "");
    }
    CHECK(st.inputs.size() <= 64);
    if (!st.inputs.empty()) {
        CHECK(st.inputIndex >= 0 && st.inputIndex < static_cast<int>(st.inputs.size()),
              "selected capture index is valid");
        CHECK(!st.inputId.empty() && !st.inputName.empty(),
              "selected capture has id and friendly name");
        if (st.inputs.size() >= 2) {
            const int original = st.inputIndex;
            const int wanted = (original + 1) % static_cast<int>(st.inputs.size());
            const bool requested = AudioScene::RequestInputByIndex(wanted);
            CHECK(requested, "request another capture device");
            AudioScene::Refresh();
            const AudioScene::State moved = AudioScene::Get();
            CHECK(moved.inputIndex == wanted, "selection follows requested capture index");
            CHECK(moved.inputId == st.inputs[static_cast<size_t>(wanted)].id,
                  "selection id matches chosen capture");
            CHECK(moved.micAvailable, "selected capture endpoint is controllable");
            // Restore the original in-memory selection (Windows default untouched).
            if (original >= 0 && original < static_cast<int>(moved.inputs.size())) {
                AudioScene::RequestInputByIndex(original);
                AudioScene::Refresh();
                const AudioScene::State restored = AudioScene::Get();
                CHECK(restored.inputId == st.inputId, "original capture selection restored");
            }
        }
    } else {
        std::printf("audio: no capture devices detected (UI should show 'Микрофон не найден')\n");
    }

    std::printf("platform probe: %d checks, %d failures\n", g_checks, g_failures);
    if (SUCCEEDED(hrCom)) CoUninitialize();
    return g_failures == 0 ? 0 : 1;
}
