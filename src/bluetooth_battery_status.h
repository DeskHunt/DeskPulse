#pragma once
// DeskPulse — pure Bluetooth battery/charging status model.
// No WinRT/Win32 dependencies: the UI label and state transitions are exactly
// the tested rules. A charge state is Charging/NotCharging/Full only when an
// explicit source reported it. Unknown never becomes charging because of a
// rising percentage, a reconnect or a low level.
//
// When no source exposes a charging flag, a strictly labelled estimate may be
// derived from sustained growth of fresh percentage readings:
//   - only fresh reads of the SAME device (cached/duplicate values are ignored);
//   - the baseline percentage must be stable for >= 60 s;
//   - one higher reading must be confirmed by another fresh reading >= 45 s
//     later at the same (or higher, held again) elevated value; a single
//     spike or a fall back to the baseline never triggers it;
//   - the estimate expires after 15 min without a new rise, on any decrease,
//     and on any failed/cached read.
// The estimate is shown as "Оценка: зарядка по росту батареи", never as the
// confirmed "Заряжается" status, and never carries to another device.

#include <cstdint>

namespace DeskPulse::BluetoothBattery {

constexpr double kEstimateMinBaselineSec = 60.0;
constexpr double kEstimateConfirmSec = 45.0;
constexpr int kEstimateMinRisePercent = 1;
constexpr double kEstimateHoldSec = 15.0 * 60.0;

enum class ChargeState : uint8_t {
    Unknown = 0,         // percent exists (or not), no reliable charging status
    Charging = 1,        // explicit source: charging
    NotCharging = 2,     // explicit source: not charging / discharging / idle
    Full = 3,            // explicit source: fully charged
    EstimatedCharging = 4,  // no direct flag; sustained fresh growth was measured
};

enum class PercentSource : uint8_t {
    None = 0,
    LastKnownCache = 1,       // in-memory value from an earlier successful read
    ClassicPnpBattery = 2,    // PKEY_Bluetooth_Battery on a classic BTHENUM devnode
    GattBatteryLevel = 3,     // GATT 0x180F / 0x2A19, fresh Uncached read
    GattBatteryLevelCached = 4,  // GATT 0x180F / 0x2A19, fallback cached read
};

inline bool IsFreshPercentSource(PercentSource source) {
    return source == PercentSource::GattBatteryLevel || source == PercentSource::ClassicPnpBattery;
}

enum class StatusSource : uint8_t {
    None = 0,
    WindowsBatteryApi = 1,    // Windows.Devices.Power.Battery report status
};

struct StatusReading {
    ChargeState state = ChargeState::Unknown;
    StatusSource source = StatusSource::None;
    int rawStatus = -1;           // Windows.System.Power.BatteryStatus value when read
    bool recognized = false;      // the raw value explicitly maps to a charge state
    uint32_t error = 0;           // HRESULT when the status API failed
};

// Single source of truth for what the Bluetooth scene shows.
inline const wchar_t* ChargeStatusLabel(bool hasPercent, ChargeState state) {
    if (!hasPercent) return L"Нет данных о батарее";
    switch (state) {
        case ChargeState::Charging: return L"Заряжается";
        case ChargeState::NotCharging: return L"Не заряжается";
        case ChargeState::Full: return L"Заряд полный";
        case ChargeState::EstimatedCharging: return L"Оценка: зарядка по росту батареи";
        case ChargeState::Unknown:
        default: return L"Статус зарядки неизвестен";
    }
}

inline bool IsConfirmedCharging(ChargeState state) { return state == ChargeState::Charging; }

// Windows.System.Power.BatteryStatus:
// 0 NotPresent, 1 Discharging, 2 Idle, 3 Charging.
// Idle means the battery is not charging or discharging; it is not proof of a
// full charge, so it maps to the explicit "not charging" state, never Full.
inline StatusReading FromWindowsBatteryStatus(int rawStatus) {
    StatusReading r;
    r.rawStatus = rawStatus;
    r.source = StatusSource::WindowsBatteryApi;
    r.recognized = false;
    switch (rawStatus) {
        case 3:  // Charging
            r.state = ChargeState::Charging;
            r.recognized = true;
            break;
        case 1:  // Discharging
        case 2:  // Idle = not charging
            r.state = ChargeState::NotCharging;
            r.recognized = true;
            break;
        default:  // NotPresent / unknown value
            r.state = ChargeState::Unknown;
            break;
    }
    return r;
}

// Pure per-device growth estimator. It never runs on cached reads or for a
// second device: the caller passes only the same device's fresh readings.
struct ChargeEstimator {
    int lastPercent = -1;
    double lastSampleAt = 0.0;
    int baselinePercent = -1;
    double baselineSince = 0.0;
    bool hasCandidate = false;
    int candidatePercent = -1;
    double candidateSince = 0.0;
    bool estimated = false;
    double lastGrowthAt = 0.0;

    void Reset() { *this = ChargeEstimator{}; }
};

// Per-device state. Kept in each BluetoothListedDevice so two devices can
// never share a percentage, a charge status or an estimate history.
struct DeviceBatteryState {
    int percent = -1;
    ChargeState charge = ChargeState::Unknown;
    PercentSource percentSource = PercentSource::None;
    StatusSource statusSource = StatusSource::None;
    int rawChargeStatus = -1;
    uint32_t chargeStatusError = 0;

    // Measurement deltas for the diagnostic log.
    double lastObservationAt = 0.0;
    int lastDeltaPercent = 0;
    double lastIntervalSec = 0.0;

    ChargeEstimator estimator;

    bool HasPercent() const { return percent >= 0 && percent <= 100; }
    const wchar_t* Label() const { return ChargeStatusLabel(HasPercent(), charge); }
};

inline void ResetOnConnect(DeviceBatteryState& state, int cachedPercent = -1) {
    state = DeviceBatteryState{};
    if (cachedPercent >= 0 && cachedPercent <= 100) {
        state.percent = cachedPercent;
        state.percentSource = PercentSource::LastKnownCache;
    }
}

// Feeds one fresh sample of this device into its growth estimator. Any
// irregularity (no usable timestamp, duplicate, cached-only, decrease or long
// flat period) resets the estimate; no other device's history is consulted.
inline void UpdateChargeEstimate(DeviceBatteryState& state, int percent, double now) {
    ChargeEstimator& e = state.estimator;
    if (percent < 0 || percent > 100 || now <= 0.0) {
        e.Reset();
        return;
    }
    if (e.lastPercent < 0 || e.lastSampleAt <= 0.0 || e.baselinePercent < 0) {
        e.lastPercent = percent;
        e.lastSampleAt = now;
        e.baselinePercent = percent;
        e.baselineSince = now;
        e.hasCandidate = false;
        e.estimated = false;
        return;
    }
    if (now - e.lastSampleAt <= 0.0) {
        // Same timestamp: repeated/cached call, never count noise.
        return;
    }

    // Any decrease invalidates both an estimate and a pending rise.
    if (percent < e.baselinePercent || (e.estimated && percent < e.lastPercent)) {
        e.estimated = false;
        e.hasCandidate = false;
        e.baselinePercent = percent;
        e.baselineSince = now;
        e.candidatePercent = -1;
        e.candidateSince = 0.0;
        e.lastPercent = percent;
        e.lastSampleAt = now;
        return;
    }

    if (!e.estimated) {
        if (percent == e.baselinePercent) {
            // Stable baseline (or fallback after a rejected spike); keep the
            // original baseline timestamp so its stable age grows.
            e.hasCandidate = false;
            e.candidatePercent = -1;
            e.candidateSince = 0.0;
            e.lastPercent = percent;
            e.lastSampleAt = now;
            return;
        }
        // A higher reading needs a baseline that has been stable long enough.
        if (now - e.baselineSince < kEstimateMinBaselineSec ||
            percent - e.baselinePercent < kEstimateMinRisePercent) {
            // Too young baseline or negligible rise: treat the higher value as
            // the new baseline instead of creating a false estimate.
            e.baselinePercent = percent;
            e.baselineSince = now;
            e.hasCandidate = false;
            e.candidatePercent = -1;
            e.candidateSince = 0.0;
            e.lastPercent = percent;
            e.lastSampleAt = now;
            return;
        }
        if (!e.hasCandidate || percent < e.candidatePercent) {
            e.hasCandidate = true;
            e.candidatePercent = percent;
            e.candidateSince = now;
        } else if (percent > e.candidatePercent) {
            // Still climbing quickly: restart the confirmation hold window at
            // the new elevated value so a burst is not accepted immediately.
            e.candidatePercent = percent;
            e.candidateSince = now;
        } else if (now - e.candidateSince >= kEstimateConfirmSec) {
            // The elevated value persisted across multiple fresh readings.
            e.estimated = true;
            e.lastGrowthAt = now;
        }
        e.lastPercent = percent;
        e.lastSampleAt = now;
        return;
    }

    // Already estimated: further growth extends the hold window.
    if (percent > e.lastPercent) {
        e.lastGrowthAt = now;
        e.baselinePercent = percent;
        e.baselineSince = now;
        e.hasCandidate = false;
        e.candidatePercent = -1;
        e.candidateSince = 0.0;
    } else if (now - e.lastGrowthAt > kEstimateHoldSec) {
        // No growth for too long: the estimate is stale and must disappear.
        e.estimated = false;
        e.baselinePercent = percent;
        e.baselineSince = now;
        e.hasCandidate = false;
        e.candidatePercent = -1;
        e.candidateSince = 0.0;
    }
    e.lastPercent = percent;
    e.lastSampleAt = now;
}

// Applies a percentage reading. Direct explicit status always wins. Without
// it, only fresh readings of this device may feed the clearly-labelled growth
// estimate; cached/fallback readings reset the estimate to Unknown.
inline void ApplyReading(DeviceBatteryState& state, int percent, PercentSource percentSource,
                         const StatusReading& status, double now = 0.0, bool allowEstimate = false) {
    if (percent < 0 || percent > 100) return;
    if (now > 0.0) {
        if (state.lastObservationAt > 0.0) {
            state.lastIntervalSec = now - state.lastObservationAt;
            state.lastDeltaPercent = state.HasPercent() ? percent - state.percent : 0;
        } else {
            state.lastIntervalSec = 0.0;
            state.lastDeltaPercent = 0;
        }
        state.lastObservationAt = now;
    }
    state.percent = percent;
    state.percentSource = percentSource;
    state.rawChargeStatus = status.rawStatus;
    state.chargeStatusError = status.error;

    if (status.recognized) {
        state.charge = status.state;
        state.statusSource = status.source;
        state.estimator.Reset();  // direct status overrides/clears the estimate
        return;
    }

    state.charge = ChargeState::Unknown;
    state.statusSource = StatusSource::None;
    if (allowEstimate && IsFreshPercentSource(percentSource)) {
        UpdateChargeEstimate(state, percent, now);
        if (state.estimator.estimated) state.charge = ChargeState::EstimatedCharging;
    } else {
        state.estimator.Reset();
    }
}

// A failed fresh percent/status read invalidates the charging status and any
// growth estimate immediately. The last known percentage is kept only as a
// cached value; if none was ever read it stays -1 → "Нет данных о батарее".
inline void ApplyReadFailure(DeviceBatteryState& state, uint32_t error = 0, double now = 0.0) {
    if (now > 0.0 && state.lastObservationAt > 0.0) {
        state.lastIntervalSec = now - state.lastObservationAt;
        state.lastDeltaPercent = 0;
        state.lastObservationAt = now;
    }
    state.charge = ChargeState::Unknown;
    state.statusSource = StatusSource::None;
    state.rawChargeStatus = -1;
    state.chargeStatusError = error;
    state.estimator.Reset();
    if (state.HasPercent()) state.percentSource = PercentSource::LastKnownCache;
}

}  // namespace DeskPulse::BluetoothBattery
