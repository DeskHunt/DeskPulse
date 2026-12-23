#pragma once
// DeskPulse Automation Engine: IF <event> [subject filter] THEN <action>.
//
// This is the single extension point for future automation UI and rules.
// Existing modules dispatch events here; actions are executed through the
// handler registered by the application. Thread-safe and independent of UI.

#include <algorithm>
#include <cwctype>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace Automation {

enum class EventType {
    None = 0,
    AudioOutputConnected,
    BluetoothLowBattery,
    TimerWorkStarted,
    TimerBreakStarted,
    AppLaunched,
    MediaPlaybackStarted,
};

enum class ActionType {
    None = 0,
    Notify,
    SwitchAudioOutput,
    SetAutostart,
};

struct Event {
    EventType type = EventType::None;
    std::wstring subject;
    int value = 0;
};

struct Rule {
    std::wstring name;
    EventType event = EventType::None;
    std::wstring match;        // optional case-insensitive substring of event.subject
    ActionType action = ActionType::None;
    std::wstring argument;
    int value = 0;
    bool enabled = true;
};

class Engine {
public:
    using ActionHandler = std::function<void(const Rule&, const Event&)>;

    static Engine& Instance() {
        static Engine engine;
        return engine;
    }

    void SetActionHandler(ActionHandler handler) {
        std::lock_guard lock(mutex_);
        handler_ = std::move(handler);
    }

    void SetRules(std::vector<Rule> rules) {
        std::lock_guard lock(mutex_);
        rules_ = std::move(rules);
    }

    void AddRule(Rule rule) {
        std::lock_guard lock(mutex_);
        rules_.push_back(std::move(rule));
    }

    std::vector<Rule> Rules() const {
        std::lock_guard lock(mutex_);
        return rules_;
    }

    void Dispatch(const Event& event) {
        if (event.type == EventType::None) return;
        std::vector<Rule> matched;
        ActionHandler handler;
        {
            std::lock_guard lock(mutex_);
            handler = handler_;
            for (const Rule& rule : rules_) {
                if (rule.enabled && rule.event == event.type && Matches(rule.match, event.subject)) {
                    matched.push_back(rule);
                }
            }
        }
        if (!handler) return;
        for (const Rule& rule : matched) handler(rule, event);
    }

private:
    static bool Matches(const std::wstring& filter, const std::wstring& subject) {
        if (filter.empty()) return true;
        auto lower = [](std::wstring s) {
            for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c));
            return s;
        };
        return lower(subject).find(lower(filter)) != std::wstring::npos;
    }

    mutable std::mutex mutex_;
    std::vector<Rule> rules_;
    ActionHandler handler_;
};

}  // namespace Automation
