#pragma once
// Time-to-hand geometry for the Watch scene. Platform-neutral and separate
// from the visual profile registry so any future dial/collection consumes the
// same time mechanism.
namespace DeskPulse::WatchMechanism {

inline constexpr float kPi = 3.14159265f;

struct HandAngles {
    float hour = 0.0f;
    float minute = 0.0f;
    float second = 0.0f;
};

// Angles are measured clockwise from 12 o'clock (0 .. 2*pi).
inline HandAngles AnglesFor(int hour24, int minute, int second) {
    const float minutes = static_cast<float>(minute) + static_cast<float>(second) / 60.0f;
    HandAngles a;
    a.hour = (static_cast<float>(((hour24 % 12) + 12) % 12) + minutes / 60.0f) * kPi / 6.0f;
    a.minute = minutes * kPi / 30.0f;
    a.second = static_cast<float>(second) * kPi / 30.0f;
    return a;
}

}  // namespace DeskPulse::WatchMechanism
