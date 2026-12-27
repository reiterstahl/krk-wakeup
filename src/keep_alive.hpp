#pragma once

#include "rest_policy.hpp"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>

// A stream that stays open on the saved output. While the speakers rest it plays,
// every couple of minutes, a few seconds of a tone far below what small monitors
// reproduce well. The rest of the time, and while another application is
// playing, the stream stays open and silent.
//
// It exists because of how the hardware behaves. With no stream open, Windows
// stops feeding a USB DAC and the DAC mutes its output; the next short pulse
// then lands on a device that is still waking up. While this stream runs the
// DAC never idles, so each tone reaches the speakers whole.
//
// Windows treats an open audio stream as a reason to keep the computer awake:
// automatic sleep does not start while this is running. Turning the display
// off is not affected.

struct KeepAliveConfig {
    std::wstring endpointId;
    bool enabled = false;
    unsigned frequencyHz = 20;
    // 0 keeps the DAC running with inaudible dither only.
    unsigned levelPercent = 2;
    bool compensateVolume = true;
    // Length of each tone and time from one start to the next; 0 never pauses.
    uint64_t toneMs = RestPolicy::kToneMs;
    uint64_t toneEveryMs = RestPolicy::kToneEveryMs;
    // Audio from other applications. Without it nothing makes the tone wait.
    std::shared_ptr<const RestPolicy::ProgramAudio> program;
};

enum class KeepAliveState {
    Off,          // disabled, paused, no output selected, or Windows suspended
    Connecting,
    Running,
    Muted,        // running, but the output or this application is muted in Windows
    Unavailable,  // the saved output is not connected
    InUse,        // another application holds the output in exclusive mode
    Error,
    Stalled,      // an audio call has not returned
};

struct KeepAliveSnapshot {
    KeepAliveState state = KeepAliveState::Off;
    HRESULT error = S_OK;
    const char* stage = "off";
    uint64_t attemptStartedTickMs = 0;
    uint64_t lastProgressTickMs = 0;
    uint64_t runningSinceTickMs = 0;
    uint64_t framesWritten = 0;
    // Position reported by the device clock: audio Windows actually consumed.
    uint64_t playedMs = 0;
    bool playedKnown = false;
    unsigned sampleRate = 0;
    unsigned underruns = 0;
    unsigned connections = 0;
    unsigned failures = 0;
    unsigned frequencyHz = 0;
    unsigned levelPercent = 0;
    bool pathGainKnown = false;
    double pathGain = 1.0;
    // False while the tone steps aside for another application's audio.
    bool toneWanted = true;
    // True while the tone plays; otherwise, when wanted, the next one is due at
    // nextToneTickMs.
    bool toneOn = false;
    uint64_t nextToneTickMs = 0;
    // Level written to Windows, 0..1, after volume compensation.
    double digitalLevel = 0.0;
    // The compensation hit its cap: the signal leaving Windows is weaker than
    // requested because the Windows volume is very low.
    bool limited = false;
};

const char* KeepAliveStateName(KeepAliveState state);

class KeepAliveStream {
public:
    KeepAliveStream();
    ~KeepAliveStream();
    KeepAliveStream(const KeepAliveStream&) = delete;
    KeepAliveStream& operator=(const KeepAliveStream&) = delete;

    // Any change closes the stream with a short fade and opens it again.
    void Configure(const KeepAliveConfig& config);
    void Suspend();
    void Resume();
    // Also replaces a playback thread that has been stuck inside an audio
    // call for a long time, so call it periodically.
    KeepAliveSnapshot Snapshot();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
