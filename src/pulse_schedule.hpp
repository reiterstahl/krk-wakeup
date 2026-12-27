#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace PulseSchedule {
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;

constexpr unsigned kProtectionIntervalSeconds = 300;

inline bool FreshDefaultOutput(bool known, uint64_t nowTick, uint64_t readTick) {
    return known && readTick <= nowTick && nowTick - readTick <= 2000;
}

// The configured interval applies only while another application is feeding the
// speakers in front of the user. `resting` alone is enough to protect.
inline bool ProtectionRequired(int displayState, bool sessionLocked,
                               bool defaultOutputKnown, bool selectedIsDefault, bool resting) {
    return resting || displayState != 1 || sessionLocked || !defaultOutputKnown || !selectedIsDefault;
}

inline unsigned EffectiveInterval(unsigned normalSeconds, bool protectionRequired) {
    return protectionRequired ? std::min(normalSeconds, kProtectionIntervalSeconds) : normalSeconds;
}

inline Time AfterSuccess(Time started, Time completed, unsigned intervalSeconds) {
    // Measure between starts; never send a burst to catch up missed intervals.
    const auto interval = std::chrono::seconds(intervalSeconds);
    const auto due = started + interval;
    return due > completed ? due : completed + interval;
}

inline Time Reconfigure(Time pending, Time now, unsigned intervalSeconds,
                        bool activate, bool manualTestFollows) {
    if (activate && !manualTestFollows) return now;
    if (manualTestFollows) return now + std::chrono::seconds(intervalSeconds);
    // Saving unrelated settings must not postpone an already scheduled pulse.
    return std::min(pending, now + std::chrono::seconds(intervalSeconds));
}
}  // namespace PulseSchedule
