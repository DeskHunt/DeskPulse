#pragma once
// Pure Calendar / Weather scene mode identifiers shared by the renderer,
// settings UI and core tests. The stored value is a stable string; empty or
// unknown values fall back to the combined scene (the V.1 behaviour).
#include <string>

namespace DeskPulse::CalendarWeather {

enum class Mode {
    Calendar = 0,  // the separate Calendar scene
    Weather = 1,   // the separate Weather scene
    Combined = 2,  // one combined Calendar / Weather scene (default)
};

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

inline Mode Parse(const std::wstring& value) {
    if (EqualsNoCaseAscii(value, L"calendar")) return Mode::Calendar;
    if (EqualsNoCaseAscii(value, L"weather")) return Mode::Weather;
    return Mode::Combined;  // "both", empty, legacy or unknown value
}

inline const wchar_t* StableId(Mode mode) {
    switch (mode) {
        case Mode::Calendar: return L"calendar";
        case Mode::Weather: return L"weather";
        case Mode::Combined:
        default: return L"both";
    }
}

// Which independent scenes are available in the selected mode.
inline bool ShowsCalendar(Mode mode) { return mode != Mode::Weather; }
inline bool ShowsWeather(Mode mode) { return mode != Mode::Calendar; }

}  // namespace DeskPulse::CalendarWeather
