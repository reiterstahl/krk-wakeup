#pragma once

#include <windows.h>
#include <string>

struct PulseResult {
    bool success = false;
    bool unavailable = false;
    HRESULT error = S_OK;
    std::string stage = "none";
    bool blockedByVolume = false;
    // Played, but below the requested level: the Windows volume is so low that
    // the compensation reached its limit.
    bool weak = false;
};

// Raise the digital level to offset the Windows volume of the output and of
// this application, within Signal::kMaxBoost.
constexpr unsigned kPulseCompensateVolume = 1;
constexpr unsigned kPulseKnownFlags = kPulseCompensateVolume;

// Plays one pulse on the saved output and waits until Windows has consumed it.
// The pulse is always preceded by an inaudible lead-in, so that a DAC which had
// muted itself is open before the tone starts.
PulseResult RenderPulse(const std::wstring& endpointId, unsigned durationMs,
                        unsigned frequencyHz, unsigned levelPercent, unsigned flags);
