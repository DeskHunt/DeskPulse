#pragma once
// DeskPulse — unified scene registry.
// Single source of truth for the eight user scenes: stable id, display name,
// enable/disable config key, settings page id and default order. The island
// (tab order, context menu) and the settings window (scene rows, page routing)
// both read from here, so there is no second scene list to drift out of sync.
// Watch is pinned first while enabled (it can be disabled, but not reordered).
// Media Control is intentionally not in this list: it is a dynamic system
// scene inserted immediately after Watch (or first when Watch is disabled)
// only while a Windows media session is available. It never enters the saved
// scene order and never replaces Watch.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cwchar>
#include <string>
#include <vector>

namespace DeskPulse::Scenes {

enum class Id : int {
    Watch = 0,
    Volume,
    SystemMonitor,
    Bluetooth,
    CalendarWeather,
    DeskTimer,
    Files,
    Clipboard,
    Count
};

inline constexpr int kSceneCount = static_cast<int>(Id::Count);

// Numeric values match SettingsUI::SettingsPage, which is generated from this
// enum, so the context menu can request a page by id without a lookup table.
enum class SettingsPage : int {
    Main = 0,
    Scenes,
    Watch,
    Volume,
    SystemMonitor,
    Bluetooth,
    CalendarWeather,
    DeskTimer,
    Files,
    Clipboard,
    Updates,
    Count
};

struct SceneDef {
    Id id;
    const wchar_t* stableId;    // Modules.TabOrder token, config value
    const wchar_t* title;       // user-visible name (menu, settings rows)
    const wchar_t* toggleKey;   // Modules.* boolean that enables the scene
    SettingsPage settingsPage;  // page opened by the scene's "Настройки…" item
    bool defaultEnabled;
};

inline constexpr std::array<SceneDef, kSceneCount> kScenes = {{
    {Id::Watch,           L"watch",           L"Watch",              L"Modules.WatchTab",               SettingsPage::Watch,           true},
    {Id::Volume,          L"volume",          L"Volume",             L"Modules.Volume",                 SettingsPage::Volume,          true},
    {Id::SystemMonitor,   L"hardware",        L"System Monitor",     L"Modules.HardwareMonitorModule",  SettingsPage::SystemMonitor,   true},
    {Id::Bluetooth,       L"bluetooth",       L"Bluetooth",          L"Modules.BluetoothTab",           SettingsPage::Bluetooth,       true},
    {Id::CalendarWeather, L"calendarweather", L"Calendar / Weather", L"Modules.CalendarWeatherTab",     SettingsPage::CalendarWeather, true},
    {Id::DeskTimer,       L"timer",           L"DeskTimer",          L"Modules.TimerModule",            SettingsPage::DeskTimer,       true},
    {Id::Files,           L"files",           L"Files",              L"Modules.FileTrayModule",         SettingsPage::Files,           true},
    {Id::Clipboard,       L"clipboard",       L"Clipboard",          L"Modules.ClipboardTab",           SettingsPage::Clipboard,       true},
}};

inline const SceneDef& Def(Id id) {
    const int i = static_cast<int>(id);
    return kScenes[static_cast<size_t>(i >= 0 && i < kSceneCount ? i : 0)];
}
inline const SceneDef& DefAt(int index) {
    const int i = index >= 0 && index < kSceneCount ? index : 0;
    return kScenes[static_cast<size_t>(i)];
}

inline int IndexOf(Id id) { return static_cast<int>(id); }

// Watch is the pinned first scene. It stays at the top of the saved order and
// can only be removed from the visible sequence by disabling it; re-enabling
// it puts it back at the top.
inline bool IsPinnedFirst(Id id) { return id == Id::Watch; }
inline bool CanMoveScene(Id id) { return !IsPinnedFirst(id); }

inline void PinWatchFirst(std::vector<Id>& order) {
    const auto it = std::find(order.begin(), order.end(), Id::Watch);
    if (it != order.end() && it != order.begin()) {
        order.erase(it);
        order.insert(order.begin(), Id::Watch);
    }
}

inline int FindIndexByStableId(const std::wstring& stableId) {
    for (int i = 0; i < kSceneCount; ++i) {
        if (stableId == kScenes[static_cast<size_t>(i)].stableId) return i;
    }
    return -1;
}

inline bool IsSceneToggleKey(const std::wstring& key) {
    for (const SceneDef& d : kScenes) {
        if (key == d.toggleKey) return true;
    }
    return false;
}

// Maps V.1 tokens and legacy config names (airquality/transfers/lyrics are
// removed tabs and return -1). Kept here so the island and settings window
// normalise order tokens identically.
inline int CanonicalIndexFromToken(std::wstring token) {
    while (!token.empty() && (token.front() == L' ' || token.front() == L'\t' ||
                               token.front() == L'\r' || token.front() == L'\n' ||
                               token.front() == L'"' || token.front() == L'\'')) token.erase(token.begin());
    while (!token.empty() && (token.back() == L' ' || token.back() == L'\t' ||
                               token.back() == L'\r' || token.back() == L'\n' ||
                               token.back() == L'"' || token.back() == L'\'')) token.pop_back();
    for (wchar_t& c : token) c = static_cast<wchar_t>(towlower(c));
    if (token.empty()) return -1;
    for (int i = 0; i < kSceneCount; ++i) {
        if (token == kScenes[static_cast<size_t>(i)].stableId) return i;
    }
    if (token == L"clock") return IndexOf(Id::Watch);
    if (token == L"audio") return IndexOf(Id::Volume);
    if (token == L"systemmonitor" || token == L"system-monitor" || token == L"system_monitor") return IndexOf(Id::SystemMonitor);
    if (token == L"calendar-weather" || token == L"calendar_weather" || token == L"calendar" || token == L"weather") return IndexOf(Id::CalendarWeather);
    if (token == L"desktimer") return IndexOf(Id::DeskTimer);
    if (token == L"filetray" || token == L"file-tray" || token == L"file_tray") return IndexOf(Id::Files);
    if (token == L"clipboardhistory" || token == L"clipboard-history" || token == L"clipboard_history") return IndexOf(Id::Clipboard);
    return -1;
}

inline std::vector<Id> DefaultOrder() {
    std::vector<Id> out;
    out.reserve(kScenes.size());
    for (const SceneDef& d : kScenes) out.push_back(d.id);
    return out;
}

// Parses "Modules.TabOrder" into a complete order of all eight scenes.
// Unknown/removed tokens are ignored. Duplicates collapse to their first
// position. Missing scenes are appended in registry order; when a legacy
// order (any token, no explicit "watch") is seen, Watch is prepended because
// before V.1 it was an implicit primary scene rather than an order token.
// Watch is pinned first: even if a saved value puts it later, the normalized
// order always starts with it (disabling Watch is a separate toggle and does
// not remove its slot).
inline std::vector<Id> ParseOrder(const std::wstring& raw) {
    std::vector<Id> out;
    bool explicitWatch = false;
    bool sawAny = false;
    size_t start = 0;
    while (start <= raw.size()) {
        const size_t comma = raw.find(L',', start);
        const std::wstring token = raw.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start);
        const int idx = CanonicalIndexFromToken(token);
        if (idx >= 0) {
            const Id id = static_cast<Id>(idx);
            if (id == Id::Watch) explicitWatch = true;
            sawAny = true;
            if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
        }
        if (comma == std::wstring::npos) break;
        start = comma + 1;
    }
    if (!explicitWatch && sawAny) out.insert(out.begin(), Id::Watch);
    for (const SceneDef& d : kScenes) {
        if (std::find(out.begin(), out.end(), d.id) == out.end()) out.push_back(d.id);
    }
    PinWatchFirst(out);
    return out;
}

inline std::wstring SerializeOrder(const std::vector<Id>& order) {
    std::wstring out;
    std::array<bool, static_cast<size_t>(kSceneCount)> seen{};
    auto append = [&](Id id) {
        const int i = IndexOf(id);
        if (i < 0 || i >= kSceneCount || seen[static_cast<size_t>(i)]) return;
        seen[static_cast<size_t>(i)] = true;
        if (!out.empty()) out.push_back(L',');
        out += kScenes[static_cast<size_t>(i)].stableId;
    };
    // Watch is always serialized first; the rest keep their relative order.
    append(Id::Watch);
    for (Id id : order) append(id);
    for (const SceneDef& d : kScenes) append(d.id);
    return out;
}

}  // namespace DeskPulse::Scenes
