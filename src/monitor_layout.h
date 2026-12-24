// Pure monitor-selection policy (no Win32/UI dependencies) shared by the
// overlay manager and the core tests.
//
// Rules (DeskPulse TZ MultiMonitor 1.1.1):
//  - "all" mode: every connected monitor shows an overlay; the role-owner
//    overlay is on the Windows primary monitor, or the first available one.
//  - "single" mode: only the monitor whose stable system id matches the saved
//    Appearance.MonitorId is shown. The saved id is never rewritten, so a
//    temporarily disconnected monitor restores automatically when it returns.
//  - "single" with no saved id yet, or with an unavailable saved id: fall back
//    to the Windows primary monitor (or the first available one) and report
//    `fallback` when a saved id was present but could not be matched.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace DeskPulse::MonitorLayout {

struct Monitor {
    std::wstring stableId;
    bool primary = false;
};

struct Selection {
    std::vector<size_t> indices;   // positions in the monitor list to display on
    size_t roleIndex = static_cast<size_t>(-1);  // overlay that owns app-wide input/audio
    bool fallback = false;         // saved monitor unavailable -> safe fallback used
};

inline size_t PrimaryOrFirst(const std::vector<Monitor>& monitors) {
    if (monitors.empty()) return static_cast<size_t>(-1);
    for (size_t i = 0; i < monitors.size(); ++i) {
        if (monitors[i].primary) return i;
    }
    return 0;
}

inline Selection Select(const std::vector<Monitor>& monitors, bool singleMode, const std::wstring& savedId) {
    Selection result;
    if (monitors.empty()) return result;
    if (!singleMode) {
        result.indices.reserve(monitors.size());
        for (size_t i = 0; i < monitors.size(); ++i) result.indices.push_back(i);
        result.roleIndex = PrimaryOrFirst(monitors);
        return result;
    }
    size_t chosen = static_cast<size_t>(-1);
    if (!savedId.empty()) {
        for (size_t i = 0; i < monitors.size(); ++i) {
            if (monitors[i].stableId == savedId) {
                chosen = i;
                break;
            }
        }
    }
    if (chosen == static_cast<size_t>(-1)) {
        chosen = PrimaryOrFirst(monitors);
        result.fallback = !savedId.empty() && chosen < monitors.size() &&
                          monitors[chosen].stableId != savedId;
    }
    result.indices.push_back(chosen);
    result.roleIndex = chosen;
    return result;
}

}  // namespace DeskPulse::MonitorLayout
