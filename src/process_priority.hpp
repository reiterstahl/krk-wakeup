#pragma once

#include <windows.h>
#include <avrt.h>

// Windows 11 slows down processes whose window is hidden, which is how this app
// spends its life. Ask it not to: the app uses almost no CPU, but its audio has
// to be on time precisely when nobody is using the computer.
inline void DisablePowerThrottling() {
#ifdef PROCESS_POWER_THROTTLING_CURRENT_VERSION
    PROCESS_POWER_THROTTLING_STATE state = {};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
#ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
    // Separate call: versions that do not know this flag reject the whole request.
    state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
#endif
#endif
}

// Registers the current thread as an audio thread while it is in scope.
class AudioThreadPriority {
public:
    AudioThreadPriority() { handle_ = AvSetMmThreadCharacteristicsW(L"Audio", &task_); }
    ~AudioThreadPriority() { if (handle_) AvRevertMmThreadCharacteristics(handle_); }
    AudioThreadPriority(const AudioThreadPriority&) = delete;
    AudioThreadPriority& operator=(const AudioThreadPriority&) = delete;
private:
    DWORD task_ = 0;
    HANDLE handle_ = nullptr;
};
