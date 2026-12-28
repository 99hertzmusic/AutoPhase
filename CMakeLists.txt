cmake_minimum_required(VERSION 3.22)

set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")   # must come before project()
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Build universal macOS binaries")
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # self-contained Windows build, no VC++ redist needed

project(AutoPhase VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(AUTOPHASE_BUILD_STANDALONE "Build the standalone app" ON)
option(AUTOPHASE_BUILD_TEST "Build the offline test + UI snapshot apps" ON)
option(AUTOPHASE_COPY_PLUGIN_AFTER_BUILD "Install the plugin into ~/Library after each build" ON)

set(AUTOPHASE_FORMATS VST3)
if(APPLE)
    list(APPEND AUTOPHASE_FORMATS AU)
endif()
if(AUTOPHASE_BUILD_STANDALONE)
    list(APPEND AUTOPHASE_FORMATS Standalone)
endif()

# JUCE: use the local sibling checkout if present (fast local builds), otherwise fetch it —
# CI runners and other machines won't have /Users/sam/projects/JUCE.
include(FetchContent)

if(EXISTS "/Users/sam/projects/JUCE/CMakeLists.txt")
    FetchContent_Declare(JUCE SOURCE_DIR "/Users/sam/projects/JUCE")
else()
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.13
    )
endif()

FetchContent_MakeAvailable(JUCE)

juce_add_plugin(AutoPhase
    COMPANY_NAME "99Hertz"
    BUNDLE_ID "com.99hertz.autophase"
    PLUGIN_MANUFACTURER_CODE AHrt
    PLUGIN_CODE APhs
    FORMATS ${AUTOPHASE_FORMATS}
    PRODUCT_NAME "AutoPhase"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    VST3_CATEGORIES Fx Tools
    AU_MAIN_TYPE kAudioUnitType_Effect
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD ${AUTOPHASE_COPY_PLUGIN_AFTER_BUILD}
)

juce_generate_juce_header(AutoPhase)

# Family upgrade panel fonts (OFL: Barlow Condensed + Share Tech Mono)
juce_add_binary_data(AutoPhaseData SOURCES
    Resources/Fonts/BarlowCondensed-Bold.ttf
    Resources/Fonts/BarlowCondensed-SemiBold.ttf
    Resources/Fonts/BarlowCondensed-Medium.ttf
    Resources/Fonts/ShareTechMono-Regular.ttf)
set_target_properties(AutoPhaseData PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Licence (free LEARN, FIX/AUTO/AMOUNT need the 7-day trial or a key). Shared with every 99Hertz plugin.
set(AUTOPHASE_LICENCE_SOURCES Source/Licence/Licence.cpp Source/Licence/tweetnacl.c)

target_sources(AutoPhase PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/DSP/Engine.cpp
    ${AUTOPHASE_LICENCE_SOURCES}
)

target_include_directories(AutoPhase PRIVATE Source)

target_compile_definitions(AutoPhase PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries(AutoPhase PRIVATE
    AutoPhaseData
    juce::juce_cryptography
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_dsp
    juce::juce_gui_basics
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

if(AUTOPHASE_BUILD_TEST)
# ============================================================================
#  Diagnostic runner — headless, no GUI
# ============================================================================
juce_add_console_app(AutoPhaseDiag PRODUCT_NAME "AutoPhaseDiag")

target_sources(AutoPhaseDiag PRIVATE
    Source/Diagnostic/DiagMain.cpp
    Source/PluginProcessor.cpp
    Source/DSP/Engine.cpp
    ${AUTOPHASE_LICENCE_SOURCES}
)

target_include_directories(AutoPhaseDiag PRIVATE Source)

target_compile_definitions(AutoPhaseDiag PRIVATE
    AUTOPHASE_DIAG=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
)

juce_generate_juce_header(AutoPhaseDiag)

target_link_libraries(AutoPhaseDiag PRIVATE
    juce::juce_cryptography
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_dsp
    juce::juce_gui_basics
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)

# ============================================================================
#  UI snapshot runner — renders the plugin editor to PNGs for visual testing
# ============================================================================
juce_add_console_app(AutoPhaseUISnapshot PRODUCT_NAME "AutoPhaseUISnapshot")

target_sources(AutoPhaseUISnapshot PRIVATE
    Source/Diagnostic/UISnapshotMain.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/DSP/Engine.cpp
    ${AUTOPHASE_LICENCE_SOURCES}
)

target_include_directories(AutoPhaseUISnapshot PRIVATE Source)

target_compile_definitions(AutoPhaseUISnapshot PRIVATE
    AUTOPHASE_UI_TEST=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
)

juce_generate_juce_header(AutoPhaseUISnapshot)

target_link_libraries(AutoPhaseUISnapshot PRIVATE
    AutoPhaseData
    juce::juce_cryptography
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_dsp
    juce::juce_gui_basics
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)
endif()
