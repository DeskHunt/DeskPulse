#pragma once
// DeskPulse — unified scene registry.
// Single source of truth for the user scenes: stable id, display name,
// enable/disable config key, settings page id and default order. The island
// (tab order, context menu) and the settings window (scene rows, page routing)
// both read from here, so there is no second scene list to drift out of sync.
// Watch is pinned first while enabled (it can be disabled, but not reordered).
// Media Control is intentionally not in this list: it is a dynamic system
// scene inserted immediately after Watch (or first when Watch is disabled)
// only while a Windows media session is available. It never enters the saved
// scene order and never replaces Watch.
//
// Calendar and Weather are two independent registered scenes that share one
// saved order slot (always adjacent, Calendar immediately before Weather) and
// one master toggle key. Modules.CalendarWeatherMode selects which of them
// are visible:
//   calendar -> Calendar only
//   weather  -> Weather only
//   both     -> Calendar then Weather (two separate scenes, both active)
// The legacy "calendarweather" order token expands to that adjacent pair.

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
    Calendar,
    Weather,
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
    {Id::Watch,         L"watch",     L"Watch",         L"Modules.WatchTab",              SettingsPage::Watch,           true},
    {Id::Volume,        L"volume",    L"Volume",        L"Modules.Volume",                SettingsPage::Volume,          true},
    {Id::SystemMonitor, L"hardware",  L"System Monitor", L"Modules.HardwareMonitorModule", SettingsPage::SystemMonitor,   true},
    {Id::Bluetooth,     L"bluetooth", L"Bluetooth",     L"Modules.BluetoothTab",          SettingsPage::Bluetooth,       true},
    {Id::Calendar,      L"calendar",  L"Calendar",      L"Modules.CalendarWeatherTab",    SettingsPage::CalendarWeather, true},
    {Id::Weather,       L"weather",   L"Weather",       L"Modules.CalendarWeatherTab",    SettingsPage::CalendarWeather, true},
    {Id::DeskTimer,     L"timer",     L"DeskTimer",     L"Modules.TimerModule",           SettingsPage::DeskTimer,       true},
    {Id::Files,         L"files",     L"Files",         L"Modules.FileTrayModule",        SettingsPage::Files,           true},
    {Id::Clipboard,     L"clipboard", L"Clipboard",     L"Modules.ClipboardTab",          SettingsPage::Clipboard,       true},
}};

inline const SceneDef& Def(Id id) {
    const int i = static_cast<int>(id);
    return kScenes[static_cast<size_t>(i >= 0 && i < kSceneCount ? i : 0)];
}
inline const SceneDef& DefAt(int index) {
    const int i = index >= 0 && index < kSceneCount ? index : 0;
    return kScenes[static_cast<size_t>(i)];
}

inline bool IsCalendarWeather(Id id) {
    return id == Id::Calendar || id == Id::Weather;
}

inline bool EqualsNoCaseAscii(const std::wstring& value, const wchar_t* expected) {
    size_t i = 0;
    for (; i < value.size() && expected[i] != L'\0'; ++i) {
        wchar_t a = value[i];
        wchar_t b = expected[i];
        if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z') b = static_cast<wchar_t>(b - L'A' + L'a');
        if (a != b) return false;
    }
    return i == value.size() && expected[i] == L'\0';
}

// Visibility of the two Calendar / Weather scenes for Modules.CalendarWeatherMode.
inline bool ModeShowsCalendar(const std::wstring& mode) {
    return !EqualsNoCaseAscii(mode, L"weather");
}
inline bool ModeShowsWeather(const std::wstring& mode) {
    return !EqualsNoCaseAscii(mode, L"calendar");
}
inline bool ModeShowsScene(Id id, const std::wstring& mode) {
    if (id == Id::Calendar) return ModeShowsCalendar(mode);
    if (id == Id::Weather) return ModeShowsWeather(mode);
    return true;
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

// Guarantees the Calendar / Weather pair is present once and adjacent in the
// canonical order Calendar immediately before Weather.
inline void NormalizeCalendarWeatherPair(std::vector<Id>& order) {
    bool hasCalendar = false, hasWeather = false;
    size_t firstPos = order.size();
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] == Id::Calendar) { hasCalendar = true; if (firstPos == order.size()) firstPos = i; }
        if (order[i] == Id::Weather) { hasWeather = true; if (firstPos == order.size()) firstPos = i; }
    }
    std::vector<Id> out;
    out.reserve(order.size() + 2);
    bool inserted = false;
    for (Id id : order) {
        if (IsCalendarWeather(id)) {
            if (!inserted) {
                out.push_back(Id::Calendar);
                out.push_back(Id::Weather);
                inserted = true;
            }
            continue;
        }
        out.push_back(id);
    }
    if (!inserted) {
        out.push_back(Id::Calendar);
        out.push_back(Id::Weather);
    }
    (void)hasCalendar; (void)hasWeather; (void)firstPos;
    order.swap(out);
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
// normalise order tokens identically. The legacy combined token maps to the
// Calendar slot; ParseOrder/SerializeOrder expand it into the Calendar,
// Weather pair in canonical order.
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
    if (token == L"calendarweather" || token == L"calendar-weather" || token == L"calendar_weather") return IndexOf(Id::Calendar);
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

// Parses "Modules.TabOrder" into a complete order of all registered scenes.
// Unknown/removed tokens are ignored. Duplicates collapse to their first
// position. Any calendar/weather/calendarweather token marks one shared slot;
// the Calendar, Weather pair is always emitted adjacent in that order. Missing
// scenes are appended in registry order; when a legacy order (any token, no
// explicit "watch") is seen, Watch is prepended because before V.1 it was an
// implicit primary scene rather than an order token. Watch is pinned first.
inline std::vector<Id> ParseOrder(const std::wstring& raw) {
    std::vector<Id> out;
    bool explicitWatch = false;
    bool sawAny = false;
    bool groupAdded = false;
    size_t start = 0;
    while (start <= raw.size()) {
        const size_t comma = raw.find(L',', start);
        const std::wstring token = raw.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start);
        const int idx = CanonicalIndexFromToken(token);
        if (idx >= 0) {
            const Id id = static_cast<Id>(idx);
            if (id == Id::Watch) explicitWatch = true;
            sawAny = true;
            if (IsCalendarWeather(id)) {
                if (!groupAdded) {
                    groupAdded = true;
                    out.push_back(Id::Calendar);
                    out.push_back(Id::Weather);
                }
            } else if (std::find(out.begin(), out.end(), id) == out.end()) {
                out.push_back(id);
            }
        }
        if (comma == std::wstring::npos) break;
        start = comma + 1;
    }
    if (!explicitWatch && sawAny) out.insert(out.begin(), Id::Watch);
    for (Id id : DefaultOrder()) {
        if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    }
    NormalizeCalendarWeatherPair(out);
    PinWatchFirst(out);
    return out;
}

// Serializes an order. Watch is always first, the Calendar, Weather pair is
// always adjacent in canonical order, and every missing scene is appended in
// registry order.
inline std::wstring SerializeOrder(const std::vector<Id>& order) {
    std::vector<Id> out;
    bool groupAdded = false;
    auto appendToken = [&](Id id) {
        if (IsCalendarWeather(id)) {
            if (groupAdded) return;
            groupAdded = true;
            out.push_back(Id::Calendar);
            out.push_back(Id::Weather);
            return;
        }
        if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    };
    for (Id id : order) appendToken(id);
    for (Id id : DefaultOrder()) {
        if (IsCalendarWeather(id)) {
            if (!groupAdded) {
                appendToken(Id::Calendar);
            }
            continue;
        }
        if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    }
    NormalizeCalendarWeatherPair(out);
    PinWatchFirst(out);
    std::wstring text;
    for (Id id : out) {
        if (!text.empty()) text.push_back(L',');
        text += Def(id).stableId;
    }
    return text;
}

}  // namespace DeskPulse::Scenes
