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

add_library(stage_core STATIC
    src/engine.cpp
)

target_include_directories(stage_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_definitions(stage_core PUBLIC
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_ASIO=0
    JUCE_DIRECTSOUND=1
    JUCE_WASAPI=1
)

target_link_libraries(stage_core
    PRIVATE
        juce::juce_audio_devices
        juce::juce_audio_basics
        juce::juce_events
        juce::juce_core
        juce::juce_data_structures
)

if(MSVC)
    target_compile_options(stage_core PRIVATE /W4 /utf-8)
endif()
