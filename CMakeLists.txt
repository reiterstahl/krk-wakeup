cmake_minimum_required(VERSION 3.21)
project(KRKWakeup VERSION 0.5.0 LANGUAGES CXX RC)

if(NOT WIN32)
    message(FATAL_ERROR "KRK Wakeup requires Windows")
endif()

add_executable(krk-wakeup WIN32
    src/app.cpp
    src/audio.cpp
    src/audio.hpp
    src/audio_process.cpp
    src/audio_process.hpp
    src/audio_activity.cpp
    src/audio_activity.hpp
    src/diagnostics.cpp
    src/diagnostics.hpp
    src/keep_alive.cpp
    src/keep_alive.hpp
    src/playback.hpp
    src/process_priority.hpp
    src/pulse_schedule.hpp
    src/pulse_worker.hpp
    src/rest_policy.hpp
    src/signal.hpp
    src/wasapi_util.hpp
    app.rc
)
target_compile_features(krk-wakeup PRIVATE cxx_std_17)
target_compile_definitions(krk-wakeup PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 KRK_WAKEUP_VERSION="${PROJECT_VERSION}")
target_link_libraries(krk-wakeup PRIVATE ole32 uuid shell32 advapi32 dwmapi gdi32 comctl32 wtsapi32 avrt)
if(MSVC)
    set_property(TARGET krk-wakeup PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(krk-wakeup PRIVATE /W4 /permissive- /EHsc /utf-8)
    target_link_options(krk-wakeup PRIVATE "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/app.manifest")
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(timing-tests tests/timing_tests.cpp)
    target_compile_features(timing-tests PRIVATE cxx_std_17)
    target_include_directories(timing-tests PRIVATE src)
    add_test(NAME audio-drain-and-timing COMMAND timing-tests)
    add_executable(audio-process-tests tests/audio_process_tests.cpp src/audio_process.cpp)
    target_link_libraries(audio-process-tests PRIVATE shell32)
    add_executable(worker-tests tests/worker_tests.cpp)
    add_executable(diagnostics-tests tests/diagnostics_tests.cpp src/diagnostics.cpp)
    # Plays through a real output. It does nothing unless KRK_AUDIO_TEST=1.
    add_executable(real-audio-tests tests/real_audio_tests.cpp src/audio.cpp src/keep_alive.cpp
                   src/audio_activity.cpp src/diagnostics.cpp)
    target_link_libraries(real-audio-tests PRIVATE ole32 uuid avrt)
    foreach(test_target IN ITEMS audio-process-tests diagnostics-tests worker-tests real-audio-tests)
        target_compile_features(${test_target} PRIVATE cxx_std_17)
        target_include_directories(${test_target} PRIVATE src)
        target_compile_definitions(${test_target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
                                   _WIN32_WINNT=0x0A00 KRK_WAKEUP_VERSION="${PROJECT_VERSION}")
        if(MSVC)
            target_compile_options(${test_target} PRIVATE /W4 /permissive- /EHsc /utf-8)
        endif()
    endforeach()
    add_test(NAME isolated-audio-recovery COMMAND audio-process-tests)
    set_tests_properties(isolated-audio-recovery PROPERTIES TIMEOUT 35)
    add_test(NAME worker-routing-and-protection COMMAND worker-tests)
    set_tests_properties(worker-routing-and-protection PROPERTIES TIMEOUT 35)
    add_test(NAME real-output-stream COMMAND real-audio-tests)
    set_tests_properties(real-output-stream PROPERTIES TIMEOUT 150)
    add_test(NAME optional-instance-diagnostics COMMAND diagnostics-tests)
    set_tests_properties(optional-instance-diagnostics PROPERTIES TIMEOUT 20)
endif()
