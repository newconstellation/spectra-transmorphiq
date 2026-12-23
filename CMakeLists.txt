cmake_minimum_required(VERSION 3.22)

# Must come before project(), which otherwise fixes it to the build Mac's own version.
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")

project(SPECTRA_TRANSMORPHIQ VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Option names keep the SH_ prefix shared by the SPECTRA plugins, so the same
# build commands work in both repositories.
option(SH_BUILD_TESTS "Build the unit tests" ON)
option(SH_BUILD_PLUGIN "Build the JUCE plugin (needs JUCE)" ON)
option(SH_COPY_PLUGIN "Copy the built plugin into the user plug-in folders" OFF)

# ---------------------------------------------------------------------------
# DSP core: plain C++, no JUCE, unit tested on its own. Mostly headers
# (Crossover, BandEngine, TransientShaper, BandSaturator, BypassSwitch,
# LatencyDelay); the saturator's curves are compiled once here.
# ---------------------------------------------------------------------------
add_library(tm_dsp STATIC source/dsp/AnalogSaturator.cpp)
target_include_directories(tm_dsp PUBLIC source)
target_compile_features(tm_dsp PUBLIC cxx_std_20)
set_target_properties(tm_dsp PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(TM_WARNINGS -Wall -Wextra -Wpedantic -Wshadow)
if(MSVC)
    set(TM_WARNINGS /W4)
endif()
target_compile_options(tm_dsp PRIVATE ${TM_WARNINGS})

include(FetchContent)

# ---------------------------------------------------------------------------
# Plugin
# ---------------------------------------------------------------------------
if(SH_BUILD_PLUGIN)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.18-security
        GIT_SHALLOW ON)
    FetchContent_MakeAvailable(JUCE)

    if(APPLE)
        set(SH_FORMATS AU VST3 Standalone)
    else()
        set(SH_FORMATS VST3 Standalone)
    endif()

    juce_add_plugin(SpectraTransmorphiq
        COMPANY_NAME "SPECTRA"
        BUNDLE_ID "com.spectra.transmorphiq"
        PLUGIN_MANUFACTURER_CODE Sptr
        PLUGIN_CODE Tmq1
        PRODUCT_NAME "SPECTRA TRANSMORPHIQ"
        PLUGIN_NAME "SPECTRA TRANSMORPHIQ"
        DESCRIPTION "Multiband Transient Shaper and Saturator"
        FORMATS ${SH_FORMATS}
        IS_SYNTH FALSE
        NEEDS_MIDI_INPUT FALSE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        AU_MAIN_TYPE kAudioUnitType_Effect
        VST3_CATEGORIES Fx Dynamics Distortion
        COPY_PLUGIN_AFTER_BUILD ${SH_COPY_PLUGIN})

    target_sources(SpectraTransmorphiq PRIVATE
        source/PluginProcessor.cpp
        source/PluginEditor.cpp
        source/Parameters.cpp
        source/PresetManager.cpp
        source/ui/Theme.cpp
        source/ui/Controls.cpp
        source/ui/Displays.cpp)

    # Fonts from the SPECTRA mockups, under the SIL Open Font License (resources/fonts/OFL-*.txt).
    juce_add_binary_data(tm_assets SOURCES
        resources/fonts/Michroma-Regular.ttf
        resources/fonts/BarlowSemiCondensed-SemiBold.ttf
        resources/fonts/BarlowSemiCondensed-Bold.ttf
        resources/fonts/IBMPlexMono-Regular.ttf
        resources/fonts/IBMPlexMono-Medium.ttf)
    set_target_properties(tm_assets PROPERTIES POSITION_INDEPENDENT_CODE ON)

    target_compile_definitions(SpectraTransmorphiq PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_DISPLAY_SPLASH_SCREEN=0)

    target_link_libraries(SpectraTransmorphiq
        PRIVATE
            tm_dsp
            tm_assets
            juce::juce_audio_utils
            juce::juce_dsp
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags
            juce::juce_recommended_warning_flags)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(SH_BUILD_TESTS)
    FetchContent_Declare(googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.15.2
        GIT_SHALLOW ON)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    enable_testing()
    add_executable(tm_dsp_tests
        tests/BypassSwitchTests.cpp
        tests/LatencyDelayTests.cpp
        tests/CrossoverTests.cpp
        tests/TransientShaperTests.cpp
        tests/AnalogSaturatorTests.cpp
        tests/BandSaturatorTests.cpp)
    target_link_libraries(tm_dsp_tests PRIVATE tm_dsp GTest::gtest_main)

    # Aliasing / CPU report for the saturators' anti-alias modes (not run by ctest).
    add_executable(tm_alias tests/AliasMeasure.cpp)
    target_link_libraries(tm_alias PRIVATE tm_dsp)
    target_compile_options(tm_alias PRIVATE ${TM_WARNINGS})
    target_compile_options(tm_dsp_tests PRIVATE ${TM_WARNINGS})
    include(GoogleTest)
    # PRE_TEST: list the tests when ctest runs, not at link time. Xcode signs
    # the test programs after linking, and macOS kills unsigned arm64 binaries.
    gtest_discover_tests(tm_dsp_tests DISCOVERY_MODE PRE_TEST)

    if(SH_BUILD_PLUGIN)
        # Runs the whole processor (Mid/Side, oversampling, latency, bypass, state, presets) without a host.
        add_executable(tm_plugin_tests tests/ProcessorTests.cpp)
        target_link_libraries(tm_plugin_tests PRIVATE SpectraTransmorphiq tm_dsp juce::juce_audio_utils juce::juce_dsp GTest::gtest_main)
        target_include_directories(tm_plugin_tests PRIVATE source)
        gtest_discover_tests(tm_plugin_tests DISCOVERY_TIMEOUT 60 DISCOVERY_MODE PRE_TEST)

        # CPU benchmark and render-for-comparison tool (not run by ctest).
        add_executable(tm_bench tests/ProcessorBench.cpp)
        target_link_libraries(tm_bench PRIVATE SpectraTransmorphiq tm_dsp juce::juce_audio_utils juce::juce_dsp)
    endif()
endif()
