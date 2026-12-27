// Plays through a real Windows output and reads the result back from the
// output's own peak meter. It makes sound and changes the output volume, so
// it only runs when KRK_AUDIO_TEST=1 (the CI job with a virtual sound card).

#include "audio.hpp"
#include "audio_activity.hpp"
#include "keep_alive.hpp"
#include "signal.hpp"
#include "wasapi_util.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace {
void Check(bool condition, const std::string& description) {
    if (!condition) {
        std::cerr << "FAILED: " << description << '\n';
        std::exit(1);
    }
}

// Highest peak the output's meter reports while `action` runs. The meter
// reads the mix before the output volume is applied.
template<class Action>
float PeakDuring(IAudioMeterInformation* meter, Action action) {
    std::atomic<bool> done{false};
    std::atomic<float> highest{0.0f};
    std::thread sampler([&] {
        while (!done) {
            float peak = 0.0f;
            if (SUCCEEDED(meter->GetPeakValue(&peak)) && peak > highest) highest = peak;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });
    action();
    done = true;
    sampler.join();
    return highest;
}

template<class Predicate>
bool WaitFor(Predicate predicate, int milliseconds) {
    const ULONGLONG deadline = GetTickCount64() + milliseconds;
    while (!predicate()) {
        if (GetTickCount64() >= deadline) return false;
        Sleep(50);
    }
    return true;
}

std::wstring OwnPath() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path;
}

// Another application: this test under another file name, playing a tone.
class OtherApp {
public:
    OtherApp(const std::wstring& path, unsigned milliseconds, unsigned levelPercent) {
        std::wstring command = L"\"" + path + L"\" --play " + std::to_wstring(milliseconds) + L" " +
            std::to_wstring(levelPercent);
        STARTUPINFOW startup = {};
        startup.cb = sizeof(startup);
        Check(CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                             nullptr, nullptr, &startup, &process_) != FALSE, "start the other application");
    }
    ~OtherApp() {
        WaitForSingleObject(process_.hProcess, 20000);
        TerminateProcess(process_.hProcess, 1);
        CloseHandle(process_.hThread);
        CloseHandle(process_.hProcess);
    }
private:
    PROCESS_INFORMATION process_ = {};
};

int Play(unsigned milliseconds, unsigned levelPercent) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    LPWSTR id = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) ||
        FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || FAILED(device->GetId(&id))) return 1;
    return RenderPulse(id, milliseconds, 440, levelPercent, 0).success ? 0 : 1;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 4 && std::string(argv[1]) == "--play")
        return Play(static_cast<unsigned>(std::atoi(argv[2])), static_cast<unsigned>(std::atoi(argv[3])));
    char* requested = nullptr;
    size_t length = 0;
    const bool enabled = _dupenv_s(&requested, &length, "KRK_AUDIO_TEST") == 0 && requested &&
        std::string(requested) == "1";
    free(requested);
    if (!enabled) {
        std::cout << "Skipped: set KRK_AUDIO_TEST=1 to play through the default output.\n";
        return 0;
    }
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)), "COM");
    ComPtr<IMMDeviceEnumerator> enumerator;
    Check(SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                     IID_PPV_ARGS(&enumerator))), "device enumerator");
    ComPtr<IMMDevice> device;
    Check(SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)),
          "KRK_AUDIO_TEST=1 needs a default output");
    LPWSTR rawId = nullptr;
    Check(SUCCEEDED(device->GetId(&rawId)), "output id");
    const std::wstring id(rawId);
    CoTaskMemFree(rawId);
    ComPtr<IAudioMeterInformation> meter;
    Check(SUCCEEDED(device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr,
                                     reinterpret_cast<void**>(meter.GetAddressOf()))), "peak meter");
    ComPtr<IAudioEndpointVolume> volume;
    Check(SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                     reinterpret_cast<void**>(volume.GetAddressOf()))), "output volume");
    Check(SUCCEEDED(volume->SetMute(FALSE, nullptr)) &&
          SUCCEEDED(volume->SetMasterVolumeLevelScalar(1.0f, nullptr)), "set full volume");

    // 1. A pulse waits behind the lead-in and still arrives whole.
    Check(!WasapiUtil::HasActiveSession(device.Get()), "the output must start idle");
    PulseResult result;
    ULONGLONG started = GetTickCount64();
    float peak = PeakDuring(meter.Get(), [&] { result = RenderPulse(id, 400, 440, 5, 0); });
    ULONGLONG elapsed = GetTickCount64() - started;
    std::cout << "cold pulse: stage=" << result.stage << " elapsed_ms=" << elapsed << " peak=" << peak << '\n';
    Check(result.success && result.stage == "complete", "a pulse on an idle output must play");
    Check(elapsed >= Signal::kLeadInMs + 400, "the lead-in must precede the tone");
    Check(peak > 0.035f && peak < 0.065f, "a 5 % pulse must reach the output at 5 %");

    // 2. The continuous stream plays, at its level, and Windows consumes it.
    KeepAliveStream stream;
    KeepAliveConfig config;
    config.endpointId = id;
    config.enabled = true;
    config.frequencyHz = 20;
    config.levelPercent = 2;
    config.compensateVolume = true;
    config.toneEveryMs = 0;  // No pauses until the test that is about them.
    stream.Configure(config);
    Check(WaitFor([&] { return stream.Snapshot().state == KeepAliveState::Running; }, 8000),
          std::string("the continuous stream must start; state=") +
          KeepAliveStateName(stream.Snapshot().state) + " stage=" + stream.Snapshot().stage);
    peak = PeakDuring(meter.Get(), [] { Sleep(1000); });
    std::cout << "continuous lead-in: peak=" << peak << '\n';
    Check(peak < 0.002f, "the continuous tone must open the output in silence");
    Check(WaitFor([&] { return stream.Snapshot().digitalLevel > 0.0195; }, 8000),
          "the continuous tone must fade in after its lead-in");
    const KeepAliveSnapshot before = stream.Snapshot();
    peak = PeakDuring(meter.Get(), [] { Sleep(2000); });
    const KeepAliveSnapshot after = stream.Snapshot();
    std::cout << "continuous: peak=" << peak << " played_ms=" << after.playedMs
              << " underruns=" << after.underruns << " path_gain=" << after.pathGain << '\n';
    Check(peak > 0.014f && peak < 0.026f, "the continuous tone must play at 2 %");
    Check(after.framesWritten > before.framesWritten + after.sampleRate, "the stream must keep writing");
    Check(after.playedKnown && after.playedMs >= before.playedMs + 1500,
          "Windows must be consuming the stream");
    Check(WasapiUtil::HasActiveSession(device.Get()), "the stream must keep the output active");

    // 3. An open stream is not proof of an awake DAC: the pulse still waits.
    started = GetTickCount64();
    peak = PeakDuring(meter.Get(), [&] { result = RenderPulse(id, 400, 440, 5, 0); });
    elapsed = GetTickCount64() - started;
    std::cout << "pulse over the stream: stage=" << result.stage << " elapsed_ms=" << elapsed << " peak=" << peak << '\n';
    Check(result.success && elapsed >= Signal::kLeadInMs + 400, "a pulse must wait even with the stream open");
    Check(peak > 0.035f, "the pulse must be mixed over the continuous tone");

    // 4. Lowering the Windows volume raises the digital level to match.
    Check(SUCCEEDED(volume->SetMasterVolumeLevelScalar(0.5f, nullptr)), "set half volume");
    float decibels = 0.0f;
    Check(SUCCEEDED(volume->GetMasterVolumeLevel(&decibels)), "read volume");
    const double gain = Signal::DecibelsToLinear(decibels);
    const double expected = Signal::CompensatedLevel(0.02, true, true, gain);
    Sleep(1500);
    peak = PeakDuring(meter.Get(), [] { Sleep(1500); });
    std::cout << "compensated: volume_db=" << decibels << " expected=" << expected << " peak=" << peak << '\n';
    Check(expected > 0.021, "half volume must attenuate on this output");
    Check(peak > expected * 0.8 && peak < expected * 1.25,
          "the digital level must offset the Windows volume");
    // The volumes this app is really used at: neither signal may get weaker.
    for (const float scalar : {0.30f, 0.20f, 0.16f}) {
        Check(SUCCEEDED(volume->SetMasterVolumeLevelScalar(scalar, nullptr)), "set low volume");
        Check(SUCCEEDED(volume->GetMasterVolumeLevel(&decibels)), "read low volume");
        const double lowGain = Signal::DecibelsToLinear(decibels);
        Sleep(2000);
        const KeepAliveSnapshot low = stream.Snapshot();
        peak = PeakDuring(meter.Get(), [] { Sleep(1000); });
        std::cout << "volume " << scalar * 100 << " %: db=" << decibels << " tone_peak=" << peak
                  << " leaving_windows=" << peak * lowGain << " limited=" << low.limited << '\n';
        Check(!low.limited && std::abs(peak * lowGain - 0.02) < 0.004, "the tone must leave Windows at 2 %");
    }
    result = RenderPulse(id, 400, 440, 1, kPulseCompensateVolume);
    Check(result.success && !result.weak, "a 1 % pulse at 16 % volume must not be weak");
    Check(SUCCEEDED(volume->SetMasterVolumeLevelScalar(0.02f, nullptr)), "set minimal volume");
    result = RenderPulse(id, 400, 440, 1, kPulseCompensateVolume);
    Check(result.success && result.weak, "a pulse the compensation cannot restore must be reported");
    Check(SUCCEEDED(volume->SetMasterVolumeLevelScalar(1.0f, nullptr)), "restore volume");
    Check(WaitFor([&] { return stream.Snapshot().digitalLevel < 0.021; }, 2000),
          "raising the volume must lower the digital level at once");

    // 5. A muted output is reported, and the stream stops when disabled.
    Check(SUCCEEDED(volume->SetMute(TRUE, nullptr)), "mute");
    Check(WaitFor([&] { return stream.Snapshot().state == KeepAliveState::Muted; }, 2000),
          "a muted output must be reported");
    result = RenderPulse(id, 400, 440, 5, kPulseCompensateVolume);
    Check(!result.success && result.blockedByVolume, "a muted pulse must not count as sent");
    Check(SUCCEEDED(volume->SetMute(FALSE, nullptr)), "unmute");

    // 6. Other applications silence the tone; this one's own signal does not.
    AudioActivityMonitor monitor;
    monitor.Configure(id, true, 1);
    config.program = monitor.Program();
    stream.Configure(config);
    Check(WaitFor([&] { return stream.Snapshot().digitalLevel > 0.0195; }, 9000), "the resting tone must start");
    result = RenderPulse(id, 3000, 440, 5, 0);
    AudioActivitySnapshot observed = monitor.Snapshot();
    std::cout << "own signal: program_known=" << observed.programKnown << " sessions=" << observed.programSessions
              << " peak=" << observed.programPeak << '\n';
    Check(result.success && observed.programKnown && observed.lastAudibleTickMs == 0 &&
          stream.Snapshot().toneWanted, "this app must not mistake its own signal for other audio");
    const std::wstring other = OwnPath() + L".other-app.exe";
    Check(CopyFileW(OwnPath().c_str(), other.c_str(), FALSE) != FALSE, "copy the other application");
    {
        OtherApp notification(other, 500, 10);
        Check(WaitFor([&] { return !stream.Snapshot().toneWanted; }, 6000), "the tone must step aside for a sound");
        Check(WaitFor([&] { return stream.Snapshot().digitalLevel < 0.0002; }, 2000), "the tone must fade out");
        observed = monitor.Snapshot();
        std::cout << "notification: peak=" << observed.programPeak << " useful=" << observed.lastUsefulTickMs << '\n';
        Check(observed.lastUsefulTickMs == 0, "a notification must not end the rest");
        Check(WaitFor([&] { return stream.Snapshot().digitalLevel > 0.0195; }, 9000), "the tone must return");
    }
    {
        OtherApp music(other, 5000, 10);
        Check(WaitFor([&] { return monitor.Snapshot().lastUsefulTickMs != 0; }, 9000), "sustained audio must end the rest");
    }
    Sleep(6000);
    Check(!stream.Snapshot().toneWanted && stream.Snapshot().state == KeepAliveState::Running,
          "after music the stream must stay open without a tone");
    monitor.Configure(L"another-output", true, 1);
    Check(WaitFor([&] { return stream.Snapshot().toneWanted; }, 3000), "changing the output must forget the music");
    monitor.Configure(id, true, 1);
    Check(SUCCEEDED(volume->SetMasterVolumeLevelScalar(0.02f, nullptr)), "set minimal volume again");
    {
        OtherApp quiet(other, 5000, 10);
        Sleep(8000);
        Check(monitor.Snapshot().lastAudibleTickMs == 0 && stream.Snapshot().toneWanted,
              "audio that leaves Windows too weak must not replace the tone");
    }
    Check(SUCCEEDED(volume->SetMasterVolumeLevelScalar(1.0f, nullptr)), "restore volume at the end");
    DeleteFileW(other.c_str());

    // 7. At rest the tone comes and goes by itself while the stream stays open.
    // Stop first, so that nothing measured here belongs to the previous stream.
    config.enabled = false;
    stream.Configure(config);
    Check(WaitFor([&] { return stream.Snapshot().state == KeepAliveState::Off; }, 3000), "stop before the cycle");
    Check(!stream.Snapshot().toneOn && stream.Snapshot().digitalLevel == 0.0, "a stopped stream must not report a tone");
    config.enabled = true;
    config.program = nullptr;
    config.toneMs = 5000;
    config.toneEveryMs = 9000;
    stream.Configure(config);
    const auto toneReachesOutput = [&](const char* which) {
        const bool reached = WaitFor([&] { return stream.Snapshot().digitalLevel > 0.0195; }, 9000);
        peak = PeakDuring(meter.Get(), [] { Sleep(500); });
        std::cout << which << " tone: reached=" << reached << " peak=" << peak << '\n';
        Check(reached && peak > 0.014f && peak < 0.026f, "each tone must reach the output");
    };
    toneReachesOutput("first");
    Check(WaitFor([&] { return stream.Snapshot().digitalLevel < 0.0002; }, 7000), "the tone must end");
    const KeepAliveSnapshot pause = stream.Snapshot();
    const int64_t nextIn = static_cast<int64_t>(pause.nextToneTickMs - GetTickCount64());
    Sleep(200);
    peak = PeakDuring(meter.Get(), [] { Sleep(1000); });
    const KeepAliveSnapshot later = stream.Snapshot();
    std::cout << "pause: peak=" << peak << " next_in_ms=" << nextIn << '\n';
    Check(peak < 0.0005f, "the pause must be silent");
    Check(pause.toneWanted && !pause.toneOn && nextIn > 0 && nextIn < 4000, "the pause must announce the next tone");
    Check(later.state == KeepAliveState::Running && later.playedMs >= pause.playedMs + 500 &&
          later.connections == pause.connections, "the stream must go on during the pause");
    toneReachesOutput("second");
    Check(stream.Snapshot().connections == pause.connections, "the second tone must use the same stream");

    config.enabled = false;
    stream.Configure(config);
    Check(WaitFor([&] { return stream.Snapshot().state == KeepAliveState::Off; }, 3000),
          "disabling must stop the stream");
    Check(WaitFor([&] { return !WasapiUtil::HasActiveSession(device.Get()); }, 3000),
          "a stopped stream must release the output");

    // 8. An output that does not exist is reported and retried, never replaced.
    config.endpointId = L"not-a-real-output";
    config.enabled = true;
    stream.Configure(config);
    Check(WaitFor([&] { return stream.Snapshot().state == KeepAliveState::Unavailable; }, 3000),
          "a missing output must be reported as unavailable");
    Check(!WasapiUtil::HasActiveSession(device.Get()), "a missing output must not fall back to another");
    std::cout << "Real output: lead-in, continuous stream, compensation, other applications, mute, and stop checks passed.\n";
    return 0;
}
