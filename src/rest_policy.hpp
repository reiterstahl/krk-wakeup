#pragma once

// Decides when the speakers are resting, meaning that no other application is
// sending them enough signal, and therefore when this app has to provide it.
// Portable: nothing here touches Windows.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>

namespace RestPolicy {
// Silence from other applications before the speakers count as resting.
constexpr uint64_t kRestAfterMs = 120000;
// Audio counts as useful once it adds up to this much within the window. A
// notification sound does not, so it can never postpone the protection.
constexpr uint64_t kWindowMs = 10000;
constexpr uint64_t kUsefulMs = 2500;
// The tone steps aside this long after any audible sample, so the start of a
// song is not mixed with it.
constexpr uint64_t kYieldMs = 5000;
// While the speakers rest the tone plays for a while and then pauses: standby
// only needs to notice a signal now and then, so there is no reason to play it
// all the time. How often the GoAux need it is not published.
// TODO(calibrar): revisit with the reports from the real speakers.
constexpr uint64_t kToneMs = 20000;
constexpr uint64_t kToneEveryMs = 120000;
// A late reading must not count as a long stretch of audio.
constexpr uint64_t kMaxSampleMs = 250;

// Times of the last audio from other applications, 0 when there was none.
// The observer writes them and the playback threads read them. If the observer
// fails or stalls they simply grow old, and the signal comes back by itself.
struct ProgramAudio {
    std::atomic<uint64_t> lastAudibleTickMs{0};
    std::atomic<uint64_t> lastUsefulTickMs{0};
    void Reset() {
        lastAudibleTickMs = 0;
        lastUsefulTickMs = 0;
    }
};

inline bool Within(uint64_t now, uint64_t then, uint64_t span) {
    return then != 0 && (now < then || now - then < span);
}

inline bool Resting(uint64_t now, uint64_t lastUseful) {
    return !Within(now, lastUseful, kRestAfterMs);
}

inline bool ToneWanted(uint64_t now, uint64_t lastAudible, uint64_t lastUseful) {
    return Resting(now, lastUseful) && !Within(now, lastAudible, kYieldMs);
}

// Splits the time in which the tone is wanted into tone and pause. A tone cut
// short by other audio does not count: it starts over as soon as there is room,
// so a badly timed notification cannot lengthen the pause.
class ToneCycle {
public:
    // `everyMs` counts from one start to the next. With 0 the tone never pauses.
    ToneCycle(uint64_t toneMs, uint64_t everyMs) : tone_(toneMs), every_(everyMs) {}
    bool Update(uint64_t now, bool wanted) {
        if (!wanted) {
            if (on_) next_ = now;
            on_ = false;
        } else if (!on_) {
            if (now >= next_) {
                on_ = true;
                since_ = now;
            }
        } else if (every_ > tone_ && now - since_ >= tone_) {
            on_ = false;
            next_ = since_ + every_;
        }
        return on_;
    }
    // When the next tone is due, while there is none.
    uint64_t Next() const { return next_; }
private:
    uint64_t tone_;
    uint64_t every_;
    uint64_t since_ = 0;
    uint64_t next_ = 0;
    bool on_ = false;
};

// Turns meter readings of other applications into the two times above.
class PresenceDetector {
public:
    // `outputPeak` is the level that leaves Windows, after its volume.
    void Add(uint64_t now, double outputPeak, double threshold, ProgramAudio& out) {
        const uint64_t elapsed = previous_ && now > previous_
            ? std::min(now - previous_, kMaxSampleMs) : 0;
        previous_ = now;
        const bool audible = std::isfinite(outputPeak) && threshold > 0.0 && outputPeak >= threshold;
        if (audible) {
            out.lastAudibleTickMs = now;
            samples_.push_back({now, elapsed});
            total_ += elapsed;
        }
        while (!samples_.empty() && now - samples_.front().tick >= kWindowMs) {
            total_ -= samples_.front().span;
            samples_.pop_front();
        }
        if (audible && total_ >= kUsefulMs) out.lastUsefulTickMs = now;
    }
private:
    struct Sample { uint64_t tick; uint64_t span; };
    std::deque<Sample> samples_;
    uint64_t total_ = 0;
    uint64_t previous_ = 0;
};
}  // namespace RestPolicy
