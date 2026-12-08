cmake_minimum_required(VERSION 3.22)

project(Fermata VERSION 0.1.0 LANGUAGES C CXX)

# macOS: build universal binaries (Apple Silicon + Intel) unless the caller overrides it.
if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "" FORCE)
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

option(FERMATA_BUILD_APP   "Build the desktop application" ON)
option(FERMATA_BUILD_TESTS "Build unit tests" ON)
set(FERMATA_ASIO_SDK_DIR "" CACHE PATH "Path to the Steinberg ASIO SDK (Windows only; enables the ASIO driver)")

include(cmake/Dependencies.cmake)

if(FERMATA_BUILD_TESTS)
    enable_testing()
endif()

# Shared JUCE modules, compiled once into a static library (see cmake/JuceModules.cmake).
include(cmake/JuceModules.cmake)

# Pitch-correction DSP (owned by the pitch workstream). Optional until it lands.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/pitchcore/CMakeLists.txt")
    add_subdirectory(libs/pitchcore)
endif()

# Practice view analysis (owned by the practice workstream; needs pitchcore). Optional until it lands.
if(TARGET pitchcore::pitchcore AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/practicecore/CMakeLists.txt")
    add_subdirectory(libs/practicecore)
endif()

# Noise detection and repair (page turns, clicks, creaks...). No dependencies.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/repaircore/CMakeLists.txt")
    add_subdirectory(libs/repaircore)
endif()

add_subdirectory(Source/Engine)

if(FERMATA_BUILD_APP)
    # The UI library is owned by the UI workstream; the app falls back to a bare harness without it.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Source/UI/CMakeLists.txt")
        add_subdirectory(Source/UI)
    endif()
    add_subdirectory(Source/App)
endif()

if(FERMATA_BUILD_TESTS)
    add_subdirectory(Tests/Engine)
endif()
