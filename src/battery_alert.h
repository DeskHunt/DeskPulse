#pragma once
// DeskPulse — pure three-level battery alert state machine for wireless
// devices (Bluetooth keyboards, mice, headphones, ...).
//
// Levels are independent and fire the first time the battery reaches or falls
// below their threshold during a discharge cycle. The check is based on
// "level <= threshold and this level was not handled in the current cycle",
// so a jump 45% -> 43% with a 44% threshold fires Warning even though 44% was
// never sampled. A jump through several thresholds fires only the most severe
// one and marks the less severe ones as handled for this cycle.
//
// The active alert is independent from the threshold state:
//  - Warning / Low stay active until the user hovers the island (acknowledged)
//    and then leaves it; they are never cleared by time or by the next poll;
//  - Critical stays active until charging is explicitly confirmed for that
//    device or the battery recovers above the threshold + hysteresis;
//  - hovering, clicking or leaving never clears Critical;
//  - charging is confirmed ONLY by an explicit source hint. Unknown never
//    infers charging from a rising percentage (growth, reconnect and low level
//    are not charging evidence); an explicit Charging clears the active alert
//    and re-arms every level for the next discharge cycle.
//
// An active alert that is no longer true (percent recovered 2+ points above
// its threshold) is cleared as stale even when no charging status exists; this
// is a battery-level recovery, not a charging claim.
//
// This header has no Win32/WinRT dependencies so it can be tested directly.

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>

namespace DeskPulse::BatteryAlert {

enum class Level : int {
    None = 0,
    Warning = 1,   // first warning, user-defined threshold (highest %)
    Low = 2,       // low battery threshold
    Critical = 3,  // critical threshold; persists until confirmed charging
};

enum class ChargingHint : int {
    Unknown = 0,      // no explicit status: never inferred from percent changes
    NotCharging = 1,  // system explicitly reports discharging / not charging
    Charging = 2,     // system explicitly reports charging
};

struct Thresholds {
    int warning = 30;
    int low = 15;
    int critical = 5;
};

// Sanitizes the user's three thresholds. Out-of-range values fall back to
// their defaults, then the three values are ordered so Warning is the highest
// (least severe) percentage, Low the middle and Critical the lowest (most
// severe). This makes conflicting settings (e.g. warning below low) behave
// deterministically instead of silently never firing.
inline Thresholds EffectiveThresholds(int warning, int low, int critical) {
    auto valid = [](int value, int fallback) {
        return (value >= 1 && value <= 100) ? value : fallback;
    };
    int values[3] = {valid(warning, 30), valid(low, 15), valid(critical, 5)};
    std::sort(values, values + 3, std::greater<int>());
    return Thresholds{values[0], values[1], values[2]};
}

inline int ThresholdFor(Level level, const Thresholds& thresholds) {
    switch (level) {
        case Level::Warning: return thresholds.warning;
        case Level::Low: return thresholds.low;
        case Level::Critical: return thresholds.critical;
        default: return 101;
    }
}

inline unsigned LevelBit(Level level) {
    switch (level) {
        case Level::Warning: return 1u << 0;
        case Level::Low: return 1u << 1;
        case Level::Critical: return 1u << 2;
        default: return 0u;
    }
}

struct DeviceState {
    int lastPercent = -1;
    bool charging = false;         // confirmed only by an explicit Charging hint
    unsigned notifiedMask = 0;     // levels already handled in this discharge cycle
    // Threshold value for which each notifiedMask bit was recorded. If the
    // user changes a threshold, that level is re-evaluated against the new
    // value instead of staying suppressed by the old cycle's bit.
    int notifiedThreshold[3] = {0, 0, 0};

    Level activeLevel = Level::None;
    int activePercent = -1;
    bool acknowledged = false;     // Warning/Low acknowledged by hovering the island
};

struct UpdateResult {
    bool alertRaised = false;      // a new alert or a higher-severity escalation
    bool activeChanged = false;    // displayed state (level/percent) changed
    bool clearedAlert = false;     // an active alert was cleared by charging
    bool clearedCritical = false;  // the cleared alert was Critical
    bool newlyCharging = false;    // charging became confirmed on this update
    Level newLevel = Level::None;  // level of the newly raised alert
    Level activeLevel = Level::None;
};

// Feeds one battery reading into the state machine.
inline UpdateResult Update(DeviceState& state, int percent, const Thresholds& thresholds,
                           ChargingHint hint = ChargingHint::Unknown) {
    UpdateResult result;
    if (percent < 0 || percent > 100) return result;  // missing/invalid reading

    const bool wasCharging = state.charging;

    // ── Charging detection ──────────────────────────────────────────────────
    // Only an explicit source can confirm charging. Unknown covers devices for
    // which Windows exposes no charging status: a rising percentage (which can
    // be a noisy report or a user charging the device) is not proof, so the
    // state stays Unknown and any old explicit charging confirmation expires.
    if (hint == ChargingHint::Charging) {
        state.charging = true;
    } else if (hint == ChargingHint::NotCharging) {
        state.charging = false;
    } else {
        state.charging = false;
    }
    result.newlyCharging = state.charging && !wasCharging;

    // Charging clears the active alert (including Critical) and re-arms every
    // level for the next discharge cycle. No threshold fires while charging.
    if (state.charging) {
        if (state.activeLevel != Level::None) {
            result.clearedAlert = true;
            result.clearedCritical = state.activeLevel == Level::Critical;
            result.activeChanged = true;
        } else if (result.newlyCharging) {
            result.activeChanged = true;
        }
        state.notifiedMask = 0;
        for (int& v : state.notifiedThreshold) v = 0;
        state.activeLevel = Level::None;
        state.activePercent = percent;
        state.acknowledged = false;
        state.lastPercent = percent;
        result.activeLevel = state.activeLevel;
        return result;
    }

    // ── Re-arm levels the battery has clearly recovered above (+2% hysteresis) ─
    const Level levels[3] = {Level::Warning, Level::Low, Level::Critical};
    for (int i = 0; i < 3; ++i) {
        const Level level = levels[i];
        const int threshold = ThresholdFor(level, thresholds);
        const unsigned bit = LevelBit(level);
        if ((state.notifiedMask & bit) && state.notifiedThreshold[i] != threshold) {
            // The user changed this threshold: re-evaluate the level against
            // the new value rather than keeping it suppressed by the old cycle.
            state.notifiedMask &= ~bit;
            state.notifiedThreshold[i] = 0;
        }
        if (percent >= threshold + 2) {
            state.notifiedMask &= ~bit;
            state.notifiedThreshold[i] = 0;
        }
    }

    // ── A recovered level invalidates a stale active alert ──────────────────
    // No charging status is invented here: if the battery is already 2+ points
    // above the active alert's threshold, that warning is simply no longer
    // true (e.g. the user swapped/charged the battery while the status is
    // unavailable) and must not stay stuck on screen.
    if (state.activeLevel != Level::None) {
        const int activeThreshold = ThresholdFor(state.activeLevel, thresholds);
        if (percent >= activeThreshold + 2) {
            result.clearedAlert = true;
            result.clearedCritical = state.activeLevel == Level::Critical;
            result.activeChanged = true;
            state.activeLevel = Level::None;
            state.activePercent = -1;
            state.acknowledged = false;
        }
    }

    // ── Thresholds: level <= threshold and not handled in this cycle ────────
    unsigned eligibleMask = 0;
    Level highestEligible = Level::None;
    for (int i = 0; i < 3; ++i) {
        const Level level = levels[i];
        const unsigned bit = LevelBit(level);
        const int threshold = ThresholdFor(level, thresholds);
        if (percent <= threshold && (state.notifiedMask & bit) == 0) {
            eligibleMask |= bit;
            highestEligible = level;  // Warning < Low < Critical
        }
    }

    // A critical alert already on screen is never re-notified or downgraded.
    const bool higherThanActive = static_cast<int>(highestEligible) > static_cast<int>(state.activeLevel);
    bool raised = false;
    if (highestEligible != Level::None) {
        state.notifiedMask |= eligibleMask;
        for (int i = 0; i < 3; ++i) {
            const Level level = levels[i];
            if (eligibleMask & LevelBit(level)) state.notifiedThreshold[i] = ThresholdFor(level, thresholds);
        }
        if (higherThanActive) {
            // Raising Warning/Low/Critical replaces a lower-severity alert for
            // the same device; less severe levels that were skipped by a jump
            // are marked handled above and will not pop up afterwards.
            state.activeLevel = highestEligible;
            state.activePercent = percent;
            state.acknowledged = false;
            result.alertRaised = true;
            result.newLevel = highestEligible;
            raised = true;
        }
    }

    bool activeChanged = false;
    if (state.activeLevel != Level::None && state.activePercent != percent) {
        state.activePercent = percent;
        activeChanged = true;
    }
    if (raised) activeChanged = true;
    state.lastPercent = percent;
    result.activeChanged = result.activeChanged || activeChanged;
    result.activeLevel = state.activeLevel;
    return result;
}

// Hover acknowledgement: only Warning/Low can be acknowledged; Critical is
// never cleared by hovering, clicking or leaving.
inline bool Acknowledge(DeviceState& state) {
    if (state.activeLevel != Level::Warning && state.activeLevel != Level::Low) return false;
    if (state.acknowledged) return false;
    state.acknowledged = true;
    return true;
}

// Called after the pointer leaves the island: acknowledged non-critical alerts
// end; unacknowledged and critical alerts stay.
inline bool ClearAcknowledged(DeviceState& state) {
    if ((state.activeLevel == Level::Warning || state.activeLevel == Level::Low) && state.acknowledged) {
        state.activeLevel = Level::None;
        state.activePercent = -1;
        state.acknowledged = false;
        return true;
    }
    return false;
}

inline bool IsAlertActive(const DeviceState& state) { return state.activeLevel != Level::None; }

// Forgets everything about a device: used when it disconnects or when the
// notification feature is switched off. The next connection/reading starts a
// fresh cycle.
inline void Reset(DeviceState& state) { state = DeviceState{}; }

}  // namespace DeskPulse::BatteryAlert
