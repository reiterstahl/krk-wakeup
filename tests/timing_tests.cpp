#include "playback.hpp"
#include "pulse_schedule.hpp"
#include "rest_policy.hpp"
#include "signal.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>

void Check(bool condition, const char* description) {
    if (!condition) {
        std::cerr << description << '\n';
        std::exit(1);
    }
}

int main() {
    uint64_t time = 0;
    auto now = [&] { return time; };
    auto wait = [&] { time += 5; };
    auto stalled = [](uint32_t& padding) { padding = 64; return true; };
    Check(DrainPlayback(stalled, now, wait, 1500) == DrainResult::TimedOut,
          "A stalled device must not count as a successful pulse");
    Check(time == 1500, "A stalled drain must have a finite deadline");
    time = 0;
    auto consuming = [&](uint32_t& padding) { padding = time < 20 ? 64 : 0; return true; };
    Check(DrainPlayback(consuming, now, wait, 1500) == DrainResult::Complete,
          "A fully consumed buffer should succeed");
    Check(time == 20, "A drained buffer should finish without waiting to timeout");
    auto failed = [](uint32_t&) { return false; };
    Check(DrainPlayback(failed, now, wait, 1500) == DrainResult::AudioError,
          "A device error must survive the drain operation");

    using namespace std::chrono;
    const auto start = PulseSchedule::Time{} + seconds(100);
    Check(PulseSchedule::AfterSuccess(start, start + seconds(3), 1080) == start + seconds(1080),
          "An 18-minute interval must be measured between pulse starts");
    const auto due = start + seconds(10);
    Check(PulseSchedule::Reconfigure(due, start + seconds(5), 1080, false, false) == due,
          "Saving settings must not postpone the next pulse");
    Check(PulseSchedule::Reconfigure(start + seconds(100), start, 10, false, false) == due,
          "Shortening the interval must bring the next pulse forward");
    Check(PulseSchedule::Reconfigure(due, start, 1080, true, false) == start,
          "Reactivation must send immediately");
    Check(PulseSchedule::AfterSuccess(start, start + seconds(2000), 1080) == start + seconds(3080),
          "A long stall must not queue a burst of catch-up pulses");
    Check(PulseSchedule::EffectiveInterval(900, false) == 900,
          "Screen-on mode must preserve the configured interval");
    Check(PulseSchedule::EffectiveInterval(900, true) == 300,
          "Screen-off mode must cap the interval at five minutes");
    Check(PulseSchedule::EffectiveInterval(60, true) == 60,
          "Screen-off mode must not lengthen a shorter configured interval");
    Check(!PulseSchedule::ProtectionRequired(1, false, true, true, false),
          "Only an on-screen, unlocked session playing on the saved default output uses normal mode");
    Check(PulseSchedule::ProtectionRequired(1, false, true, true, true),
          "Resting speakers require protection even with the screen on");
    for (int screen : {-1, 0, 2})
        Check(PulseSchedule::ProtectionRequired(screen, false, true, true, false),
              "Unknown, off, and dim displays require protection");
    Check(PulseSchedule::ProtectionRequired(1, true, true, true, false) &&
          PulseSchedule::ProtectionRequired(1, false, true, false, false) &&
          PulseSchedule::ProtectionRequired(1, false, false, true, false),
          "Lock, another default output, or unknown routing must activate protection");
    Check(PulseSchedule::FreshDefaultOutput(true, 10000, 9000) &&
          !PulseSchedule::FreshDefaultOutput(true, 10000, 7999) &&
          !PulseSchedule::FreshDefaultOutput(true, 10000, 10001) &&
          !PulseSchedule::FreshDefaultOutput(false, 10000, 9999),
          "Stale, future, or unknown route samples must not disable protection");
    // Rest: who has to feed the speakers.
    {
        using namespace RestPolicy;
        ProgramAudio audio;
        PresenceDetector detector;
        uint64_t tick = 1000000;
        const auto play = [&](uint64_t milliseconds, double peak) {
            for (const uint64_t end = tick + milliseconds; tick < end; tick += 100)
                detector.Add(tick, peak, 0.01, audio);
        };
        const auto tone = [&] { return ToneWanted(tick, audio.lastAudibleTickMs, audio.lastUsefulTickMs); };
        const auto resting = [&] { return Resting(tick, audio.lastUsefulTickMs); };
        Check(resting() && tone(), "Without any observation the app must provide the signal");
        play(500, 0.5);
        Check(resting(), "A notification sound must not count as useful audio");
        Check(!tone(), "The tone must step aside for a sound");
        play(5000, 0.0);
        Check(resting() && tone(), "The tone must return shortly after a notification");
        for (int ding = 0; ding < 20; ++ding) { play(500, 0.5); play(5500, 0.0); }
        Check(resting(), "Sparse notifications must never postpone the protection");
        play(60000, 0.009);
        Check(resting() && tone(), "Audio weaker than the pulse must not replace it");
        play(60000, std::numeric_limits<double>::quiet_NaN());
        Check(resting() && tone(), "Invalid readings must not count as audio");
        play(4000, 0.2);
        Check(!resting() && !tone(), "Music must take over within seconds");
        play(119000, 0.0);
        Check(!resting() && !tone(), "A pause between songs must not start the tone");
        play(2000, 0.0);
        Check(resting() && tone(), "Two minutes of silence must start the tone");
        play(4000, 0.2);
        tick += 600000;  // The observer stalls or the computer sleeps.
        Check(resting() && tone(), "A stalled observer must not keep the signal off");
        audio.Reset();
        Check(resting() && tone(), "Changing the output must forget earlier audio");
        PresenceDetector late;
        for (int sample = 0; sample < 4; ++sample) late.Add(tick += 2000, 0.5, 0.01, audio);
        Check(resting(), "A few late readings must not count as continuous audio");
    }
    {
        // An hour of rest: how much tone, and the longest time without it.
        using namespace RestPolicy;
        constexpr uint64_t step = 50;
        ToneCycle cycle(kToneMs, kToneEveryMs);
        uint64_t tick = 1000000, sounding = 0, silent = 0, longest = 0;
        const auto run = [&](uint64_t milliseconds, bool wanted) {
            bool on = false;
            for (const uint64_t end = tick + milliseconds; tick < end; tick += step) {
                on = cycle.Update(tick, wanted);
                if (on) { sounding += step; silent = 0; }
                else { silent += step; longest = std::max(longest, silent); }
            }
            return on;
        };
        Check(cycle.Update(tick, true), "The rest must begin with a tone");
        run(3600000, true);
        Check(sounding >= 600000 && sounding <= 602000, "The tone must play 20 s out of every 2 minutes");
        Check(longest <= kToneEveryMs - kToneMs, "The pause must never exceed 100 seconds");
        // The hour ends where a tone is due. A notification cuts it short.
        Check(run(5000, true), "A new tone must start every two minutes");
        Check(!run(5000, false), "Other audio must cut the tone short");
        sounding = 0;
        Check(run(19000, true) && sounding == 19000, "A tone cut short must start over, whole");
        Check(!run(3000, true), "The repeated tone must also end");
        const uint64_t due = cycle.Next();
        run(5000, false);
        Check(cycle.Next() == due, "A sound during the pause must not move the next tone");
        run(300000, false);
        Check(run(step, true), "After music the tone must start at once");
        tick += 3600000;  // The audio call stalls or the computer sleeps.
        run(2 * step, true);
        Check(run(step, true), "A tone must follow a long stall at once");
        ToneCycle constant(kToneMs, 0);
        bool always = true;
        for (uint64_t now = 0; now < 600000; now += step) always = constant.Update(now, true) && always;
        Check(always, "Without a period the tone must not pause");
    }
    // Signal shape and volume compensation.
    using namespace Signal;
    Check(CompensatedLevel(0.02, true, true, 1.0) == 0.02, "Full volume needs no compensation");
    Check(std::abs(CompensatedLevel(0.02, true, true, 0.5) - 0.04) < 1e-12,
          "Half the volume must double the digital level");
    Check(std::abs(CompensatedLevel(0.01, true, true, 0.001) - 0.3) < 1e-12,
          "Compensation must stop at thirty times the requested level");
    for (const double decibels : {-17.0, -24.0, -27.0}) {
        const double gain = DecibelsToLinear(decibels);  // Roughly 30, 20 and 16 % in Windows.
        Check(std::abs(CompensatedLevel(0.01, true, true, gain) * gain - 0.01) < 1e-12 &&
              std::abs(CompensatedLevel(0.02, true, true, gain) * gain - 0.02) < 1e-12,
              "A Windows volume of 16 to 30 % must not weaken the pulse or the tone");
        Check(std::lround(DitherLevel(true, true, gain) * gain * 32767.0) == 1,
              "Dither must survive a low Windows volume on a 16-bit output");
    }
    Check(CompensatedLevel(0.10, true, true, 0.01) == kMaxDigitalLevel,
          "Compensation must leave digital headroom");
    Check(CompensatedLevel(0.02, false, true, 0.1) == 0.02 &&
          CompensatedLevel(0.02, true, false, 0.1) == 0.02 &&
          CompensatedLevel(0.02, true, true, 0.0) == 0.02 &&
          CompensatedLevel(0.02, true, true, 4.0) == 0.02,
          "Disabled, unknown, zero, or above-unity gain must not change the level");
    Check(!CompensationLimited(0.02, true, true, 0.5) && CompensationLimited(0.02, true, true, 0.01) &&
          !CompensationLimited(0.02, false, true, 0.01),
          "The cap must be reported only when it weakens the signal");
    Check(std::abs(DecibelsToLinear(-20.0) - 0.1) < 1e-12 && DecibelsToLinear(0.0) == 1.0,
          "Decibels must convert to a linear gain");
    const PulseShape cold = MakePulse(48000, 1000, 440);
    Check(cold.leadFrames == 72000 && cold.toneFrames == 48000 &&
          cold.Total() == 72000 + 48000 + 12000,
          "Every pulse must get a lead-in and a tail");
    double leadPeak = 0, tonePeak = 0, tailPeak = 0;
    for (uint64_t frame = 0; frame < cold.Total(); ++frame) {
        const double value = std::abs(cold.Sample(frame, 0.05));
        if (frame < cold.leadFrames) leadPeak = std::max(leadPeak, value);
        else if (frame < cold.leadFrames + cold.toneFrames) tonePeak = std::max(tonePeak, value);
        else tailPeak = std::max(tailPeak, value);
    }
    Check(leadPeak <= kDitherLevel && tailPeak <= kDitherLevel && leadPeak > 0,
          "Lead-in and tail must carry only inaudible dither");
    Check(tonePeak > 0.049 && tonePeak < 0.0502, "The tone must reach the requested level");
    Check(std::abs(cold.Sample(cold.leadFrames, 0.05)) <= kDitherLevel * 1.01 &&
          cold.Envelope(cold.leadFrames + cold.toneFrames - 1) == 0.0 &&
          cold.Envelope(cold.leadFrames + cold.toneFrames / 2) == 1.0,
          "The tone must start and end at zero");
    Check(MakePulse(48000, 100, 440).fadeFrames == 1200,
          "A short pulse must still have a full-level section");
    ContinuousTone tone;
    tone.Configure(48000, 20);
    tone.SetTarget(0.02);
    double early = 0, late = 0, previous = 0, jump = 0;
    for (int frame = 0; frame < 48000 * 3; ++frame) {
        const double value = tone.Next();
        jump = std::max(jump, std::abs(value - previous));
        previous = value;
        if (frame < 480) early = std::max(early, std::abs(value));
        if (frame >= 48000 * 2) late = std::max(late, std::abs(value));
    }
    Check(early < 0.002, "The continuous tone must fade in");
    Check(late > 0.0198 && late < 0.0202, "The continuous tone must settle at its level");
    Check(jump < 0.001, "The continuous tone must keep its phase between buffers");
    tone.SetTarget(0.0);
    for (int frame = 0; frame < 2400; ++frame) tone.Next();
    Check(tone.Level() < 0.02 * 0.001, "Lowering the level must take effect within 50 ms");
    ContinuousTone gentle;
    gentle.Configure(48000, 20, kContinuousLeadInMs);
    gentle.SetTarget(0.2);
    double lead = 0;
    for (int frame = 0; frame < 48000 * 2; ++frame) lead = std::max(lead, std::abs(gentle.Next()));
    Check(lead <= kDitherLevel, "The continuous tone must stay silent during its lead-in");
    Check(std::abs(gentle.Next()) <= kDitherLevel * 1.5, "The tone must start at the zero of its wave");
    for (int frame = 0; frame < 48000 * 3; ++frame) gentle.Next();
    Check(gentle.Level() > 0.199, "The continuous tone must reach its level after the lead-in");
    gentle.Release();
    previous = gentle.Next();
    jump = 0;
    double afterCycle = 0;
    const int releaseFrames = static_cast<int>(FramesFor(kContinuousReleaseMs, 48000));
    for (int frame = 0; frame < releaseFrames; ++frame) {
        const double value = gentle.Next();
        jump = std::max(jump, std::abs(value - previous));
        previous = value;
        if (frame == 2400) afterCycle = gentle.Level();
    }
    Check(afterCycle > 0.2 * 0.3, "The closing fade must span several cycles of a 20 Hz tone");
    Check(gentle.Level() < 0.2 * 0.004, "The closing fade must end in silence");
    Check(jump < 0.001, "The closing fade must not cut the wave");
    gentle.SetTarget(0.2);
    for (int frame = 0; frame < 4800; ++frame) gentle.Next();
    Check(gentle.Level() < 0.2 * 0.004, "A released tone must stay silent");
    ContinuousTone gated;
    gated.Configure(48000, 20);
    gated.SetTarget(0.2);
    for (int frame = 0; frame < 48000 * 4; ++frame) gated.Next();
    gated.SetGate(false);
    previous = gated.Next();
    jump = 0;
    for (int frame = 0; frame < 48000; ++frame) {
        const double value = gated.Next();
        jump = std::max(jump, std::abs(value - previous));
        previous = value;
    }
    Check(jump < 0.001 && gated.Level() < 1e-5, "Other audio must silence the tone without a click");
    gated.SetGate(true);
    for (int frame = 0; frame < 48000 * 4; ++frame) gated.Next();
    Check(gated.Level() > 0.199, "The tone must return to its level after other audio stops");
    gated.SetGate(false, false);
    previous = gated.Next();
    jump = 0;
    for (int frame = 0; frame < 48000 * 3; ++frame) {
        if (frame == 4800) Check(gated.Level() > 0.13, "A pause must fade more slowly than a sound silences the tone");
        const double value = gated.Next();
        jump = std::max(jump, std::abs(value - previous));
        previous = value;
    }
    Check(jump < 0.001 && gated.Level() < 1e-4, "A pause must end in silence without a click");
    Format pcm16{false, 16, 2, 4, 48000};
    uint8_t frameBytes[4] = {};
    WriteFrame(frameBytes, pcm16, 0.5);
    int16_t left = 0, right = 0;
    std::memcpy(&left, frameBytes, 2);
    std::memcpy(&right, frameBytes + 2, 2);
    Check(left == 16384 && right == 16384, "Every channel must receive the sample");
    std::cout << "Audio drain, screen policy, pulse timing, signal shape, and volume compensation checks passed.\n";
}
