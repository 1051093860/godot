cmake_minimum_required(VERSION 3.22)
project(stage_core VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Godot's Windows MSVC builds link the static CRT (/MT) by default
# (use_static_cpp=True). stage_core must use the same runtime, otherwise the
# final link fails with LNK2019 on UCRT imports.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

# JUCE is vendored as a shallow submodule at thirdparty/juce.
set(STAGE_JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../thirdparty/juce" CACHE PATH "Path to JUCE")
if(NOT EXISTS "${STAGE_JUCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "JUCE not found at ${STAGE_JUCE_DIR}. Clone JUCE 8.x into thirdparty/juce.")
endif()
add_subdirectory("${STAGE_JUCE_DIR}" "${CMAKE_BINARY_DIR}/juce" EXCLUDE_FROM_ALL)

# CLAP headers are vendored at thirdparty/clap (API only, no code).
set(STAGE_CLAP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../thirdparty/clap" CACHE PATH "Path to CLAP headers")

# JUCE's juce_graphics bundles its own (older) HarfBuzz, which would collide at
# link time with the HarfBuzz inside the engine. Generate a shadow copy of the
# bundled headers/sources with hb_* identifiers renamed and put it first on the
# include path of stage_core, so JUCE's HarfBuzz is compiled as private symbols.
set(STAGE_HB_SHADOW_DIR "${CMAKE_BINARY_DIR}/hb_shadow")
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        "-DSRC=${STAGE_JUCE_DIR}/modules/juce_graphics/fonts/harfbuzz"
        "-DDST=${STAGE_HB_SHADOW_DIR}/juce_graphics/fonts/harfbuzz"
        "-DMACRO_OUT=${STAGE_HB_SHADOW_DIR}/juce_hb_prefix.h"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/prefix_harfbuzz.cmake"
    RESULT_VARIABLE _stage_hb_result
)
if(NOT _stage_hb_result EQUAL 0)
    message(FATAL_ERROR "Failed to generate prefixed HarfBuzz shadow copy")
endif()

add_library(stage_core STATIC
    src/engine.cpp
    src/plugin_host.cpp
)

target_include_directories(stage_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_include_directories(stage_core BEFORE PRIVATE
    "${STAGE_HB_SHADOW_DIR}"
)
target_include_directories(stage_core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${STAGE_CLAP_DIR}/include"
)

# Plugin hosting: VST3 via JUCE, CLAP with a small native host implemented in
# src/plugin_host.cpp. Other JUCE plugin formats are disabled on purpose.
target_compile_definitions(stage_core PUBLIC
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_ASIO=0
    JUCE_DIRECTSOUND=1
    JUCE_WASAPI=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_VST=0
    JUCE_PLUGINHOST_AU=0
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_LV2=0
    JUCE_PLUGINHOST_ARA=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)

target_link_libraries(stage_core
    PRIVATE
        juce::juce_audio_devices
        juce::juce_audio_processors
        juce::juce_audio_formats
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_audio_basics
        juce::juce_events
        juce::juce_core
        juce::juce_data_structures
)

if(MSVC)
    target_compile_options(stage_core PRIVATE /W4 /utf-8 /bigobj)
    # JUCE's unity file (juce_graphics.cpp) uses hb_* identifiers directly.
    # Map them to the prefixed shadow copy through a force-included header.
    # juce_graphics_Harfbuzz.cpp compiles the textually renamed HarfBuzz
    # sources (so token pasting yields prefixed hb_* names); it only needs the
    # header for the OT namespace rename. The hb_* macros there are harmless:
    # the shadow sources no longer contain unprefixed hb_* identifiers.
    set_source_files_properties(
        "${STAGE_JUCE_DIR}/modules/juce_graphics/juce_graphics.cpp"
        "${STAGE_JUCE_DIR}/modules/juce_graphics/juce_graphics_Harfbuzz.cpp"
        PROPERTIES COMPILE_OPTIONS "/FI${STAGE_HB_SHADOW_DIR}/juce_hb_prefix.h"
    )
endif()
