#pragma once

#include "rest_policy.hpp"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>

enum class AudioActivityState {
    Disabled,
    Unknown,
    Quiet,
    Active,
    Unavailable,
};

enum class AudioMeterCoverage {
    Unknown,
    SharedModeOnly,
    SharedAndExclusive,
};

struct AudioActivitySnapshot {
    AudioActivityState state = AudioActivityState::Disabled;
    AudioMeterCoverage coverage = AudioMeterCoverage::Unknown;
    HRESULT error = S_OK;
    const char* stage = "disabled";
    float peak = 0.0f;
    // Only route metadata; the saved playback destination never changes.
    bool defaultOutputKnown = false;
    bool selectedIsDefault = false;
    uint64_t defaultOutputTickMs = 0;
    bool hasLastActivity = false;
    // GetTickCount64 includes time spent asleep. UTC is for human-readable logs.
    uint64_t lastActivityTickMs = 0;
    std::string lastActivityUtc;
    // Audio from other applications on this output, without this app's own
    // signal: level after the Windows volume, and when it was last heard.
    bool programKnown = false;
    double programPeak = 0.0;
    unsigned programSessions = 0;
    uint64_t lastAudibleTickMs = 0;
    uint64_t lastUsefulTickMs = 0;
    // Progress lets callers identify a blocked activation/poll independently of
    // the last audio observation. Zero means no connection attempt yet.
    uint64_t attemptStartedTickMs = 0;
    uint64_t lastProgressTickMs = 0;
    uint64_t lastPollTickMs = 0;
    std::string lastPollUtc;
    bool endpointMuteKnown = false;
    bool endpointMuted = false;
    bool endpointVolumeKnown = false;
    float endpointVolume = 0.0f;
};

// Reads the selected render endpoint's peak meter; opens no audio stream and
// records no audio content. "Quiet" means this sample had no observed peak,
// not proof of continuous silence. A 100 ms poll can miss very short sounds.
// Peaks precede endpoint volume/mute; software meters miss exclusive streams.
class AudioActivityMonitor {
public:
    AudioActivityMonitor();
    ~AudioActivityMonitor();
    AudioActivityMonitor(const AudioActivityMonitor&) = delete;
    AudioActivityMonitor& operator=(const AudioActivityMonitor&) = delete;

    // Switching endpoint clears its history. Disabling stops endpoint queries;
    // history for the same endpoint remains available until the process exits.
    // Audio from other applications is useful from `minimumLevelPercent` up.
    void Configure(const std::wstring& endpointId, bool enabled, unsigned minimumLevelPercent = 1);
    // Recreate COM endpoint interfaces after resume; retain the last observation.
    void Resume();
    // Samples older than five seconds become Unknown rather than remaining
    // Quiet/Active when a device call stalls or the machine is suspended.
    AudioActivitySnapshot Snapshot() const;
    // Shared with the playback thread, which may outlive this object.
    std::shared_ptr<const RestPolicy::ProgramAudio> Program() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
