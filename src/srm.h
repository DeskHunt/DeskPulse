#pragma once
// DeskPulse — Smart Resource Manager (SRM) core.
// Pure policy + scheduling logic, free of Win32 dependencies so it can be
// unit-tested. The island owns one SRM thread with one waitable timer; every
// periodic background task is described here with its target interval and
// demand rules. Modules no longer keep independent polling timers.
//
// Resource demand is driven by visible consumers, not only the selected scene:
// e.g. Bluetooth stays active while low-battery alerts or an open transfer
// list need it; the timer stays scheduled while a session is running even if
// the island is hidden.

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace DeskPulse::Srm {

enum class Task : int {
    Cpu = 0,
    Ram,
    Gpu,
    Disks,
    Network,
    Temperatures,
    Weather,
    Calendar,
    BluetoothState,
    BluetoothBattery,
    BatteryStatus,
    PrivacyDots,
    Brightness,
    TimerDeadline,
    MediaProgress,
    Count
};
inline constexpr int kTaskCount = static_cast<int>(Task::Count);

// Target intervals from the specification. All periodic intervals live here.
inline constexpr int kTargetIntervalMs[kTaskCount] = {
    3 * 1000,       // Cpu
    5 * 1000,       // Ram
    5 * 1000,       // Gpu
    10 * 1000,      // Disks
    3 * 1000,       // Network
    10 * 1000,      // Temperatures (reserved; no sensor source in V.1)
    60 * 60 * 1000, // Weather
    20 * 60 * 1000, // Calendar (only when events exist; day boundary wake is event-based)
    20 * 1000,      // Bluetooth state fallback / resync (watchers are primary)
    90 * 1000,      // Bluetooth battery for connected devices
    15 * 1000,      // System battery / AC status
    2 * 1000,       // Privacy indicator registry scan while visible
    1000,           // Panel brightness probe while enabled
    1000,           // DeskTimer completion check while a timer runs
    1000            // Media progress tick while playing
};

inline constexpr int kMinIntervalMs = 250;
inline constexpr int kMaxIntervalMs = 60 * 60 * 1000;

inline int ClampInterval(int ms) {
    if (ms < kMinIntervalMs) return kMinIntervalMs;
    if (ms > kMaxIntervalMs) return kMaxIntervalMs;
    return ms;
}

// Legacy Modules.HardwareRefreshMs was a single 250..5000 ms knob that forced
// all hardware metrics onto the same cadence. It is migrated as a lower bound:
// per-metric target intervals apply, but a user who explicitly asked for a
// slower cadence keeps it. Default (1000 ms) is below all targets and changes
// nothing. Non-positive/invalid values fall back to the defaults.
inline int MigrateLegacyHardwareRefreshMs(int legacyMs) {
    if (legacyMs <= 0) return 0;  // not configured
    return ClampInterval(legacyMs > 5000 ? 5000 : legacyMs);
}

inline int HardwareIntervalMs(Task task, int legacyRefreshMs) {
    int target = kTargetIntervalMs[static_cast<int>(task)];
    const int legacy = MigrateLegacyHardwareRefreshMs(legacyRefreshMs);
    if (legacy > target && task != Task::Temperatures) target = legacy;
    return target;
}

inline bool IsHardwareMetric(Task task) {
    switch (task) {
        case Task::Cpu:
        case Task::Ram:
        case Task::Gpu:
        case Task::Disks:
        case Task::Network:
        case Task::Temperatures:
            return true;
        default:
            return false;
    }
}

// What the application currently needs. Filled by the island from its state.
struct Demand {
    bool hardwareVisible = false;   // System Monitor scene currently on screen
    bool weatherEnabled = true;
    bool calendarEventsExist = false;
    bool bluetoothFallbackNeeded = false;  // watcher unavailable/resync required
    bool bluetoothBatteryNeeded = false;   // scene visible or alert enabled
    bool batteryStatusNeeded = true;
    bool privacyDotsVisible = false;
    bool brightnessEnabled = false;
    bool timerRunning = false;
    bool mediaPlaying = false;
    bool locked = false;            // workstation locked: pause non-essential work
    bool suspended = false;         // app parked/hidden with no consumer
};

struct TaskPlan {
    bool active = false;
    int intervalMs = 0;
};

inline TaskPlan PlanFor(Task task, const Demand& d, int legacyRefreshMs) {
    TaskPlan p;
    if (d.locked && task != Task::TimerDeadline) return p;  // only the timer deadline bridges a lock
    if (IsHardwareMetric(task)) {
        if (task == Task::Temperatures) return p;  // no temperature source in V.1
        if (!d.hardwareVisible || d.suspended) return p;
        p.active = true;
        p.intervalMs = HardwareIntervalMs(task, legacyRefreshMs);
        return p;
    }
    switch (task) {
        case Task::Weather:
            p.active = d.weatherEnabled && !d.suspended;
            p.intervalMs = kTargetIntervalMs[static_cast<int>(Task::Weather)];
            return p;
        case Task::Calendar:
            p.active = d.calendarEventsExist && !d.suspended;
            p.intervalMs = kTargetIntervalMs[static_cast<int>(Task::Calendar)];
            return p;
        case Task::BluetoothState:
            p.active = d.bluetoothFallbackNeeded && !d.suspended;
            p.intervalMs = kTargetIntervalMs[static_cast<int>(Task::BluetoothState)];
            return p;
        case Task::BluetoothBattery:
            p.active = d.bluetoothBatteryNeeded && !d.suspended;
            p.intervalMs = kTargetIntervalMs[static_cast<int>(Task::BluetoothBattery)];
            return p;
        case Task::BatteryStatus:
            p.active = d.batteryStatusNeeded && !d.suspended;
            p.intervalMs = kTargetIntervalMs[static_cast<int>(Task::BatteryStatus)];
            return p;
        case Task::PrivacyDots:
            p.active = d.privacyDotsVisible && !d.suspended;
            p.intervalMs = kTargetIntervalMs[static_cast<int>(Task::PrivacyDots)];
            return p;
        case Task::Brightness:
            p.active = d.brightnessEnabled && !d.suspended;
            p.intervalMs = kTargetIntervalMs[static_cast<int>(Task::Brightness)];
            return p;
        case Task::TimerDeadline:
            p.active = d.timerRunning;
            p.intervalMs = kTargetIntervalMs[static_cast<int>(Task::TimerDeadline)];
            return p;
        case Task::MediaProgress:
            p.active = d.mediaPlaying && !d.suspended;
            p.intervalMs = kTargetIntervalMs[static_cast<int>(Task::MediaProgress)];
            return p;
        default:
            return p;
    }
}

// Exponentially increasing retry delay with a cap. `failureIndex` is
// zero-based (0 for the first failure).
inline int BackoffDelayMs(int failureIndex, int baseMs, int maxMs) {
    if (baseMs < 1) baseMs = 1;
    if (maxMs < baseMs) maxMs = baseMs;
    if (failureIndex < 0) failureIndex = 0;
    int64_t delay = baseMs;
    for (int i = 0; i < failureIndex && delay < maxMs; ++i) {
        delay *= 2;
        if (delay > maxMs) delay = maxMs;
    }
    return static_cast<int>(delay > maxMs ? maxMs : delay);
}

// Monthly auto-check: at most once per calendar month; a missed month is
// caught up at the next launch because currentYm > lastYm.
inline int YearMonth(int year, int month) { return year * 100 + month; }
inline bool ShouldRunMonthlyCheck(bool enabled, int lastAutoYearMonth, int currentYearMonth) {
    if (!enabled) return false;
    if (lastAutoYearMonth <= 0) return true;
    return currentYearMonth > lastAutoYearMonth;
}

// ── Single-scheduler core ────────────────────────────────────────────────────
// A task can have at most one run in flight. Triggers arriving while a task is
// in flight are coalesced into a single pending rerun (no backlog). After a
// wake from sleep, missed periods collapse into one immediate run and in-flight
// markers from before the sleep are cleared, so no unprompted parallel burst
// happens.
struct TaskSlot {
    bool active = false;
    bool inFlight = false;
    bool pendingTrigger = false;
    bool hasRun = false;
    int intervalMs = 0;
    int consecutiveFailures = 0;
    int64_t nextDueMs = 0;
    int64_t lastStartMs = 0;
    int64_t lastFinishMs = 0;
    uint64_t runCount = 0;
    uint64_t coalescedTriggers = 0;
};
inline constexpr int64_t kNoDeadline = (std::numeric_limits<int64_t>::max)();

class SchedulerCore {
public:
    SchedulerCore() { slots_.resize(static_cast<size_t>(kTaskCount)); }

    void SetPlan(Task task, const TaskPlan& plan, int64_t nowMs) {
        TaskSlot& s = Slot(task);
        if (!plan.active) {
            const bool wasActive = s.active;
            s.active = false;
            s.inFlight = false;
            s.pendingTrigger = false;
            s.hasRun = false;
            if (wasActive) s.nextDueMs = 0;
            return;
        }
        s.active = true;
        if (plan.intervalMs > 0) s.intervalMs = ClampInterval(plan.intervalMs);
        if (s.intervalMs <= 0) s.intervalMs = 1000;
        if (!s.hasRun) {
            // First activation (or re-activation after being paused) runs on the
            // next pump rather than after a full interval, so returning to a
            // scene refreshes stale data promptly. The job itself is throttled
            // by its minimum interval via TriggerSpacing.
            s.nextDueMs = nowMs;
            s.hasRun = true;
        } else if (nowMs > s.nextDueMs && (nowMs - s.nextDueMs) > static_cast<int64_t>(s.intervalMs) * 4) {
            // Long pause (e.g. slept while inactive/task paused): run once now.
            s.nextDueMs = nowMs;
        }
    }

    // Event or manual refresh request. Coalesces while a run is in flight.
    void Trigger(Task task, int64_t nowMs, int minSpacingMs = 0) {
        TaskSlot& s = Slot(task);
        if (!s.active) return;
        if (s.inFlight) {
            if (!s.pendingTrigger) ++s.coalescedTriggers;
            s.pendingTrigger = true;
            return;
        }
        int64_t due = nowMs;
        if (minSpacingMs > 0 && s.hasRun && nowMs - s.lastStartMs < minSpacingMs) {
            due = s.lastStartMs + minSpacingMs;
        }
        if (due < s.nextDueMs) s.nextDueMs = due;
    }

    // Returns the task that should run now, if any. The caller runs Begin().
    int PickDue(int64_t nowMs) const {
        int best = -1;
        int64_t bestDue = kNoDeadline;
        for (int i = 0; i < kTaskCount; ++i) {
            const TaskSlot& s = slots_[static_cast<size_t>(i)];
            if (!s.active || s.inFlight) continue;
            if (s.nextDueMs <= nowMs && s.nextDueMs < bestDue) {
                bestDue = s.nextDueMs;
                best = i;
            }
        }
        return best;
    }

    bool Begin(Task task, int64_t nowMs) {
        TaskSlot& s = Slot(task);
        if (!s.active || s.inFlight) return false;
        s.inFlight = true;
        s.pendingTrigger = false;
        s.lastStartMs = nowMs;
        ++s.runCount;
        return true;
    }

    // Completes a run. Success schedules at the regular interval; failure uses
    // exponential backoff. A trigger that arrived while in flight overrides the
    // regular wait with a single immediate rerun (still respecting minSpacing).
    void End(Task task, int64_t nowMs, bool ok, int backoffBaseMs = 0, int backoffMaxMs = 0, int minRerunSpacingMs = 0) {
        TaskSlot& s = Slot(task);
        s.inFlight = false;
        s.lastFinishMs = nowMs;
        const bool hadPending = s.pendingTrigger;
        s.pendingTrigger = false;
        if (!s.active) { s.nextDueMs = 0; return; }
        if (ok) {
            s.consecutiveFailures = 0;
            s.nextDueMs = nowMs + (s.intervalMs > 0 ? s.intervalMs : 1000);
        } else {
            const int base = backoffBaseMs > 0 ? backoffBaseMs : (s.intervalMs > 0 ? s.intervalMs : 1000);
            const int cap = backoffMaxMs > 0 ? backoffMaxMs : (60 * 60 * 1000);
            const int delay = BackoffDelayMs(s.consecutiveFailures, base, cap);
            ++s.consecutiveFailures;
            s.nextDueMs = nowMs + delay;
        }
        if (hadPending) {
            int64_t due = nowMs + (minRerunSpacingMs > 0 ? minRerunSpacingMs : 0);
            // A pending trigger is an explicit request (event/manual refresh) and
            // overrides failure backoff, but never runs twice in the same instant.
            s.nextDueMs = due;
        }
    }

    // Milliseconds until the next due task, capped for callers that also need
    // to poll cheap flags. Returns -1 when no task is active.
    int64_t MsUntilNextDue(int64_t nowMs) const {
        int64_t best = kNoDeadline;
        for (const TaskSlot& s : slots_) {
            if (!s.active || s.inFlight) continue;
            if (s.nextDueMs < best) best = s.nextDueMs;
        }
        if (best == kNoDeadline) return -1;
        return best <= nowMs ? 0 : best - nowMs;
    }

    // Called after resuming from sleep/suspend. In-flight markers are dropped
    // (their threads were frozen), pending triggers collapse into a single run,
    // and missed periods collapse to one immediate run (no backlog).
    void OnResume(int64_t nowMs) {
        for (TaskSlot& s : slots_) {
            if (!s.active) continue;
            s.inFlight = false;
            s.pendingTrigger = false;
            s.nextDueMs = nowMs;  // one catch-up run per active task, scheduled one at a time
        }
    }

    // Pause everything that is not essential (called on lock). Plans are
    // re-evaluated by the owner; this just clears in-flight state for tasks the
    // policy will deactivate.
    void PauseAll(int64_t) {
        for (TaskSlot& s : slots_) {
            if (!s.active) continue;
            s.inFlight = false;
            s.pendingTrigger = false;
        }
    }

    void SetInterval(Task task, int intervalMs) {
        TaskSlot& s = Slot(task);
        s.intervalMs = ClampInterval(intervalMs);
    }

    const TaskSlot& Info(Task task) const { return Slot(task); }
    TaskSlot& MutableInfo(Task task) { return Slot(task); }

private:
    TaskSlot& Slot(Task task) {
        int i = static_cast<int>(task);
        if (i < 0 || i >= kTaskCount) i = 0;
        return slots_[static_cast<size_t>(i)];
    }
    const TaskSlot& Slot(Task task) const {
        int i = static_cast<int>(task);
        if (i < 0 || i >= kTaskCount) i = 0;
        return slots_[static_cast<size_t>(i)];
    }

    std::vector<TaskSlot> slots_;
};

}  // namespace DeskPulse::Srm
