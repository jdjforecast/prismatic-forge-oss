cmake_minimum_required(VERSION 3.22)

set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "")

project(VibeForge VERSION 0.2.0 LANGUAGES C CXX OBJC OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Nothing of JUCE or ours is exported beyond the plug-in entry points: JUCE's modules build as Objective-C++ here
# (OBJCXX above), which juce_add_plugin leaves at default visibility, and a host or plug-in with the same JUCE would
# coalesce their weak symbols with ours (review 2026-10-14 I4; the null test hit it in F-02).
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_OBJC_VISIBILITY_PRESET hidden)
set(CMAKE_OBJCXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

add_subdirectory(external/JUCE)

# ---------------------------------------------------------------------------
# Shared code: everything that is not the plugin wrapper or editor.
# INTERFACE library so the plugin and the tests each compile it with their own
# JUCE module configuration (avoids duplicate JUCE symbols).
# ---------------------------------------------------------------------------
add_library(VibeForgeShared INTERFACE)

# Embedded resources (style catalog, built-in drum kits, ...).
file(GLOB VIBEFORGE_DRUMKITS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/drumkits/kit_*.json")
file(GLOB VIBEFORGE_GROOVES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/grooves/groove_*.json")
juce_add_binary_data(VibeForgeData
    HEADER_NAME VibeForgeData.h
    NAMESPACE VibeForgeData
    SOURCES Resources/styles.json Resources/notypo.txt Resources/finish.json ${VIBEFORGE_DRUMKITS} ${VIBEFORGE_GROOVES}
            # SIL OFL 1.1 fonts (google/fonts) and their licences, shipped inside the binary (SPEC 8.2)
            Resources/fonts/SpaceGrotesk-Variable.ttf Resources/fonts/Inter-Variable.ttf
            Resources/fonts/JetBrainsMono-Variable.ttf Resources/fonts/OFL-SpaceGrotesk.txt
            Resources/fonts/OFL-Inter.txt Resources/fonts/OFL-JetBrainsMono.txt)

file(GLOB_RECURSE VIBEFORGE_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/core/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/params/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/dsp/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/render/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/midi/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/ai/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/analysis/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/theory/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/motion/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/packs/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/ml/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/presets/*.cpp")

target_sources(VibeForgeShared INTERFACE ${VIBEFORGE_CORE_SOURCES})

# Core ML model host (F-03): the only Objective-C++ in the shared code, compiled with ARC.
file(GLOB VIBEFORGE_ML_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Source/ml/*.mm")
target_sources(VibeForgeShared INTERFACE ${VIBEFORGE_ML_SOURCES})
target_include_directories(VibeForgeShared INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/Source")

target_compile_definitions(VibeForgeShared INTERFACE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    VIBEFORGE_VERSION="${PROJECT_VERSION}")   # packs' minPluginVersion (F-02)

target_link_libraries(VibeForgeShared INTERFACE
    VibeForgeData
    juce::juce_audio_utils
    juce::juce_audio_formats
    juce::juce_dsp
    "-framework CoreFoundation"
    "-framework CoreML")

# ---------------------------------------------------------------------------
# Plugin
# ---------------------------------------------------------------------------
# Prismatic Forge (formerly VibeForge). The plug-in and manufacturer codes never change: hosts find
# old VibeForge sets by them (VST3 class ID and AU type / subtype / manufacturer derive from them).
juce_add_plugin(VibeForge
    COMPANY_NAME "Prismatic Forge"
    PRODUCT_NAME "Prismatic Forge"
    BUNDLE_ID "com.prismaticforge.prismaticforge"
    PLUGIN_MANUFACTURER_CODE Vbfg
    PLUGIN_CODE Vfg1
    FORMATS VST3 AU Standalone
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    VST3_CATEGORIES Instrument Synth
    COPY_PLUGIN_AFTER_BUILD TRUE)

file(GLOB_RECURSE VIBEFORGE_UI_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/ui/*.cpp")

# Warnings are errors in the project's own sources only (never in JUCE or third-party code).
# -Wswitch-enum is off: switches over the large Role / Genre enums use `default:` on purpose;
# -Wswitch still reports a missing case when there is no default.
set(VIBEFORGE_WARNING_OPTIONS -Werror -Wno-switch-enum)

target_sources(VibeForge PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    ${VIBEFORGE_UI_SOURCES})

target_link_libraries(VibeForge
    PRIVATE
        VibeForgeShared
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Unit tests (JUCE UnitTest runner)
# ---------------------------------------------------------------------------
juce_add_console_app(VibeForgeTests PRODUCT_NAME "VibeForgeTests")

file(GLOB VIBEFORGE_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/*.cpp")
# The processor (and the editor it creates) are compiled into the tests so processBlock itself is tested.
target_sources(VibeForgeTests PRIVATE
    ${VIBEFORGE_TEST_SOURCES}
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    ${VIBEFORGE_UI_SOURCES})

target_compile_definitions(VibeForgeTests PRIVATE
    VIBEFORGE_TESTS=1
    VIBEFORGE_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Tests/fixtures")

target_link_libraries(VibeForgeTests
    PRIVATE
        VibeForgeShared
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Snapshot tool: renders every editor tab to PNG (visual checks without a window)
# ---------------------------------------------------------------------------
juce_add_console_app(VibeForgeSnapshot PRODUCT_NAME "VibeForgeSnapshot")
target_sources(VibeForgeSnapshot PRIVATE
    tools/Snapshot.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    ${VIBEFORGE_UI_SOURCES})
target_link_libraries(VibeForgeSnapshot
    PRIVATE
        VibeForgeShared
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags)

# ---------------------------------------------------------------------------
# Library importer: builds VibeForge presets from a folder of audio previews or samples
# Usage: VibeForgeImporter <folder> [--seconds 3] [--limit N] [--name <folder name>] [--all]
# ---------------------------------------------------------------------------
juce_add_console_app(VibeForgeImporter PRODUCT_NAME "VibeForgeImporter")
target_sources(VibeForgeImporter PRIVATE tools/Importer.cpp)
target_link_libraries(VibeForgeImporter
    PRIVATE
        VibeForgeShared
    PUBLIC
        juce::juce_recommended_config_flags)

# ---------------------------------------------------------------------------
# Data engine for our own models (C1): streams labelled renders to tools/ml; also compiles and checks Core ML models
# Usage: VibeForgeDataset --recipe cutoff --seed S --count N | --compile src dir | --check model.mlmodelc
# ---------------------------------------------------------------------------
# Not in the public repository (tools/export_public.sh drops it with tools/ml).
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/Dataset.cpp")
    juce_add_console_app(VibeForgeDataset PRODUCT_NAME "VibeForgeDataset")
    target_sources(VibeForgeDataset PRIVATE tools/Dataset.cpp)
    target_link_libraries(VibeForgeDataset
        PRIVATE
            VibeForgeShared
        PUBLIC
            juce::juce_recommended_config_flags)
endif()

# ---------------------------------------------------------------------------
# Sound-quality harness: renders the engine offline and measures it against SOUND_ENGINE_V2 §1 (SQ-01)
# Usage: VibeForgeSQ [--out file.csv] [--only test-prefix] [--strict]   -> build-dev/sq_report.csv
# ---------------------------------------------------------------------------
juce_add_console_app(VibeForgeSQ PRODUCT_NAME "VibeForgeSQ")
target_sources(VibeForgeSQ PRIVATE tools/SQ.cpp)
target_link_libraries(VibeForgeSQ
    PRIVATE
        VibeForgeShared
    PUBLIC
        juce::juce_recommended_config_flags)

# ---------------------------------------------------------------------------
# Null test: hosts the installed VST3 and AU and checks their renders null (SPEC 3, 14.6)
# ---------------------------------------------------------------------------
juce_add_console_app(VibeForgeNullTest PRODUCT_NAME "VibeForgeNullTest")
target_sources(VibeForgeNullTest PRIVATE tools/NullTest.cpp)
target_compile_definitions(VibeForgeNullTest PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)
target_link_libraries(VibeForgeNullTest
    PRIVATE
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags)
# The host exports none of its JUCE symbols, like a real host: otherwise dyld coalesces the plug-in's weak JUCE symbols
# (same JUCE version) with the host's, and the plug-in frees strings that belong to the host (F-02 found it).
set_target_properties(VibeForgeNullTest PROPERTIES CXX_VISIBILITY_PRESET hidden OBJCXX_VISIBILITY_PRESET hidden
                                                   VISIBILITY_INLINES_HIDDEN ON)

# ---------------------------------------------------------------------------
# Project sources: warnings as errors (see VIBEFORGE_WARNING_OPTIONS)
# ---------------------------------------------------------------------------
file(GLOB VIBEFORGE_TOOL_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/*.cpp")
set_source_files_properties(
    ${VIBEFORGE_CORE_SOURCES} ${VIBEFORGE_UI_SOURCES} ${VIBEFORGE_TEST_SOURCES} ${VIBEFORGE_TOOL_SOURCES}
    Source/PluginProcessor.cpp Source/PluginEditor.cpp
    PROPERTIES COMPILE_OPTIONS "${VIBEFORGE_WARNING_OPTIONS}")
set_source_files_properties(${VIBEFORGE_ML_SOURCES} PROPERTIES COMPILE_OPTIONS "${VIBEFORGE_WARNING_OPTIONS};-fobjc-arc")
