#pragma once
// DeskPulse — pure battery card / notification policy (no Win32, no UI).
// Windows power status is parsed here into a small reading; the notifier is
// deterministic so low/critical thresholds, hysteresis and re-arming can be
// unit-tested without a laptop battery.

#include <algorithm>
#include <climits>
#include <cstddef>

namespace DeskPulse::BatteryCore {

constexpr int kLowThresholdMin = 5;
constexpr int kLowThresholdMax = 50;
constexpr int kLowThresholdDefault = 20;
constexpr int kCriticalThresholdMin = 1;
constexpr int kCriticalThresholdMax = 25;
constexpr int kCriticalThresholdDefault = 10;
// A discharge-cycle warning re-arms once charging has restored the level a
// little above the threshold, so charging jitter around the boundary cannot
// cause repeated warnings. A new discharge cycle (unplugging) also re-arms.
constexpr int kRearmHysteresis = 5;
// Reject obviously bogus Windows time estimates (over a week); real laptop
// estimates are far below this. Unknown is -1.
constexpr int kMaxReliableSeconds = 7 * 24 * 60 * 60;

enum class Status {
    Unknown = 0,
    Charging,
    OnBattery,
    PluggedIn,
};

struct Reading {
    bool present = false;
    bool acOnline = false;
    bool charging = false;
    int percent = -1;              // -1 = Windows did not provide a value
    int secondsRemaining = -1;     // -1 = Windows did not provide an estimate
    Status status = Status::Unknown;

    bool HasReliableTime() const {
        return present && status == Status::OnBattery && percent >= 0 &&
               secondsRemaining > 0 && secondsRemaining <= kMaxReliableSeconds;
    }
};

// Mirrors the fields of SYSTEM_POWER_STATUS. batteryFlag uses the Win32 bits:
// 1 high, 2 low, 4 critical, 8 charging, 128 no system battery, 255 unknown.
inline Reading ParsePowerStatus(int acLineStatus, int batteryFlag, int batteryLifePercent,
                                int batteryLifeTimeSeconds) {
    Reading r;
    const bool noBattery = (batteryFlag == 128) || (batteryFlag == 255) ||
                           ((batteryFlag & 128) != 0);
    r.present = !noBattery;
    if (!r.present) return r;

    r.acOnline = acLineStatus == 1;
    r.charging = (batteryFlag & 8) != 0;
    r.percent = (batteryLifePercent >= 0 && batteryLifePercent <= 100) ? batteryLifePercent : -1;
    r.secondsRemaining = batteryLifeTimeSeconds >= 0 ? batteryLifeTimeSeconds : -1;

    if (r.charging) {
        r.status = Status::Charging;
    } else if (acLineStatus == 0) {
        r.status = Status::OnBattery;
    } else if (acLineStatus == 1) {
        r.status = Status::PluggedIn;
    } else {
        r.status = Status::Unknown;
    }
    return r;
}

inline int ClampLowThreshold(int value) {
    return std::clamp(value, kLowThresholdMin, kLowThresholdMax);
}

// Critical must stay strictly below low so the distinct critical warning can
// follow the normal low warning. The effective critical threshold is at most
// 25% and at most low-1.
inline int ClampCriticalThreshold(int lowThreshold, int criticalThreshold) {
    const int low = ClampLowThreshold(lowThreshold);
    const int upper = std::min(kCriticalThresholdMax, low - 1);
    return std::clamp(criticalThreshold, kCriticalThresholdMin, std::max(kCriticalThresholdMin, upper));
}

struct NotifySettings {
    bool lowEnabled = true;
    int lowThreshold = kLowThresholdDefault;
    bool criticalEnabled = true;
    int criticalThreshold = kCriticalThresholdDefault;
    bool notifyChargerConnected = false;
    bool notifyChargerDisconnected = false;
};

inline NotifySettings NormalizeSettings(NotifySettings s) {
    s.lowThreshold = ClampLowThreshold(s.lowThreshold);
    s.criticalThreshold = ClampCriticalThreshold(s.lowThreshold, s.criticalThreshold);
    return s;
}

struct Events {
    bool low = false;
    bool critical = false;
    bool chargerConnected = false;
    bool chargerDisconnected = false;

    bool Any() const { return low || critical || chargerConnected || chargerDisconnected; }
};

// Per-battery state machine. Update() consumes one reading (any frequency) and
// reports which notifications should be shown for it. Threshold events fire at
// most once per discharge cycle; low/critical re-arm after charging to
// threshold+hysteresis (5 percentage points) or when a new discharge cycle
// starts (unplugging). Charger connect/disconnect events fire only on an actual
// transition after the first observed reading. No events for absent batteries.
class Notifier {
   public:
    void Reset() { *this = Notifier(); }

    Events Update(const Reading& r, const NotifySettings& rawSettings) {
        Events ev;
        if (!r.present) {
            Reset();
            return ev;
        }
        const NotifySettings s = NormalizeSettings(rawSettings);
        const bool plugged = r.status == Status::Charging || r.status == Status::PluggedIn;
        const bool onBattery = r.status == Status::OnBattery;

        if (!initialized_) {
            initialized_ = true;
            lowArmed_ = true;
            criticalArmed_ = true;
        } else {
            if (plugged != prevPlugged_) {
                if (plugged && s.notifyChargerConnected) ev.chargerConnected = true;
                if (!plugged && s.notifyChargerDisconnected) ev.chargerDisconnected = true;
            }
            // A plugged -> on-battery transition starts a new discharge cycle.
            if (onBattery && !prevOnBattery_) {
                lowArmed_ = true;
                criticalArmed_ = true;
            }
        }
        prevPlugged_ = plugged;
        prevOnBattery_ = onBattery;

        if (r.percent >= 0) {
            if (plugged) {
                // Charging above the threshold + hysteresis re-arms the warning.
                if (r.percent >= s.lowThreshold + kRearmHysteresis) lowArmed_ = true;
                if (r.percent >= s.criticalThreshold + kRearmHysteresis) criticalArmed_ = true;
            } else if (onBattery) {
                if (s.criticalEnabled && criticalArmed_ && r.percent <= s.criticalThreshold) {
                    ev.critical = true;
                    criticalArmed_ = false;
                    lowArmed_ = false;  // a critical warning covers the normal one for this step
                } else if (s.lowEnabled && lowArmed_ && r.percent <= s.lowThreshold) {
                    ev.low = true;
                    lowArmed_ = false;
                }
            }
        }
        return ev;
    }

    bool LowArmed() const { return lowArmed_; }
    bool CriticalArmed() const { return criticalArmed_; }

   private:
    bool initialized_ = false;
    bool prevPlugged_ = false;
    bool prevOnBattery_ = false;
    bool lowArmed_ = true;
    bool criticalArmed_ = true;
};

// True when a deferred event is still relevant for the current reading/setting
// (used to flush notifications held back by Do Not Disturb).
inline bool EventStillRelevant(bool low, bool critical, bool chargerConnected,
                               bool chargerDisconnected, const Reading& r,
                               const NotifySettings& rawSettings) {
    if (!r.present) return false;
    const NotifySettings s = NormalizeSettings(rawSettings);
    const bool plugged = r.status == Status::Charging || r.status == Status::PluggedIn;
    const bool onBattery = r.status == Status::OnBattery;
    if (critical) {
        return s.criticalEnabled && onBattery && r.percent >= 0 && r.percent <= s.criticalThreshold;
    }
    if (low) {
        return s.lowEnabled && onBattery && r.percent >= 0 && r.percent <= s.lowThreshold &&
               !(s.criticalEnabled && r.percent <= s.criticalThreshold);
    }
    if (chargerConnected) return s.notifyChargerConnected && plugged;
    if (chargerDisconnected) return s.notifyChargerDisconnected && !plugged;
    return false;
}

}  // namespace DeskPulse::BatteryCore
