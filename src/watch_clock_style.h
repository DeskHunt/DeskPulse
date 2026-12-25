#pragma once
// Extensible Watch clock-face registry.
//
// The Watch mechanism (time, repaint scheduling, scene container, interaction)
// is independent from what a dial looks like. Every visual option is a stable
// profile ID in this table, grouped into collections. Adding a future
// collection or a completely different dial means registering new rows here
// (and implementing its Style face painter) — the Watch mechanism, settings
// persistence and dropdown UI read the registry and need no per-style code.
//
// Stored value: Modules.ClockStyle = profile id. Missing/unknown ids safely
// resolve to DefaultId().
#include <cstddef>
#include <string>

namespace DeskPulse::WatchClock {

// Rendering strategies implemented by the Watch dial painter. New collections
// can introduce new face kinds without touching time/update/container logic.
enum class Style {
    None = 0,     // mechanical dial without numerals
    Arabic = 1,   // mechanical dial with upright Arabic numerals 1..12
    Roman = 2,    // mechanical dial with radially rotated Roman numerals I..XII
    Weather = 3,  // mechanical dial with Arabic numerals + current shared weather
};

struct Collection {
    const wchar_t* id;
    const wchar_t* title;
};

struct Profile {
    const wchar_t* id;            // stable persisted Modules.ClockStyle value
    const wchar_t* label;         // user-visible name in the dropdown
    const wchar_t* collectionId;  // groups profiles into collections
    Style face;                   // dial painter strategy
    bool usesWeather;             // needs the shared weather snapshot
};

inline constexpr Collection kCollections[] = {
    {L"mechanical", L"Механическая коллекция"},
};
inline constexpr size_t kCollectionCount = sizeof(kCollections) / sizeof(kCollections[0]);

inline constexpr Profile kProfiles[] = {
    {L"none",    L"Без цифр",       L"mechanical", Style::None,    false},
    {L"arabic",  L"Арабские цифры", L"mechanical", Style::Arabic,  false},
    {L"roman",   L"Римские цифры",  L"mechanical", Style::Roman,   false},
    {L"weather", L"С погодой",      L"mechanical", Style::Weather, true},
};
inline constexpr size_t kProfileCount = sizeof(kProfiles) / sizeof(kProfiles[0]);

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

inline const Profile* FindProfile(const std::wstring& id) {
    for (size_t i = 0; i < kProfileCount; ++i) {
        if (EqualsNoCaseAscii(id, kProfiles[i].id)) return &kProfiles[i];
    }
    return nullptr;
}

inline const Profile& DefaultProfile() { return kProfiles[0]; }
inline const wchar_t* DefaultId() { return DefaultProfile().id; }

// Returns the canonical stored ID: a known profile ID, or the default ID when
// the value is empty or damaged.
inline const wchar_t* NormalizeId(const std::wstring& id) {
    const Profile* p = FindProfile(id);
    return p ? p->id : DefaultProfile().id;
}

inline const Profile& Resolve(const std::wstring& id) {
    const Profile* p = FindProfile(id);
    return p ? *p : DefaultProfile();
}

// Compatibility helpers for face-kind based callers/tests.
inline Style Parse(const std::wstring& value) { return Resolve(value).face; }
inline const wchar_t* StableId(Style style) {
    for (size_t i = 0; i < kProfileCount; ++i) {
        if (kProfiles[i].face == style) return kProfiles[i].id;
    }
    return DefaultId();
}

inline bool UsesWeather(const std::wstring& id) { return Resolve(id).usesWeather; }

inline bool CollectionExists(const wchar_t* id) {
    if (!id) return false;
    for (const Collection& c : kCollections) {
        if (std::wstring(c.id) == id) return true;
    }
    return false;
}

// Number of profiles registered in a collection (grouping helper for future
// collections / grouped pickers).
inline size_t ProfilesInCollection(const wchar_t* collectionId) {
    if (!collectionId) return 0;
    size_t n = 0;
    for (size_t i = 0; i < kProfileCount; ++i) {
        if (std::wstring(kProfiles[i].collectionId) == collectionId) ++n;
    }
    return n;
}

}  // namespace DeskPulse::WatchClock
