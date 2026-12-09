# pitchcore: pitch analysis and correction for classical string recording.
# Works both as a subdirectory of the Fermata build and as a standalone project.
cmake_minimum_required(VERSION 3.22)
project(pitchcore VERSION 0.1.0 LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
    set(_pitchcore_tests_default ON)
elseif(DEFINED FERMATA_BUILD_TESTS)
    set(_pitchcore_tests_default ${FERMATA_BUILD_TESTS})
else()
    set(_pitchcore_tests_default OFF)
endif()
option(PITCHCORE_BUILD_TESTS "Build pitchcore unit tests" ${_pitchcore_tests_default})
option(PITCHCORE_BUILD_TOOLS "Build the pitchcore command-line tool" ${PROJECT_IS_TOP_LEVEL})

add_library(pitchcore STATIC
    src/Analyzer.cpp
    src/Correction.cpp
    src/Fft.cpp
    src/HarmonicRefiner.cpp
    src/Intonation.cpp
    src/Json.cpp
    src/NoteTargets.cpp
    src/PitchTracker.cpp
    src/Polyphony.cpp
    src/DoubleStop.cpp
    src/Renderer.cpp
    src/Segmenter.cpp
    src/Serialization.cpp
    src/Sinc.cpp
    src/TargetModel.cpp
    src/Tuning.cpp
)
add_library(pitchcore::pitchcore ALIAS pitchcore)
target_include_directories(pitchcore
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(pitchcore PUBLIC cxx_std_17)
set_target_properties(pitchcore PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(pitchcore PRIVATE /W4 /permissive- /fp:precise)
    target_compile_definitions(pitchcore PRIVATE _USE_MATH_DEFINES NOMINMAX)
else()
    target_compile_options(pitchcore PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
endif()

if(PITCHCORE_BUILD_TOOLS)
    add_executable(pitchcore-cli tools/pitchcore_cli.cpp tools/WavFile.cpp)
    target_link_libraries(pitchcore-cli PRIVATE pitchcore::pitchcore)
    # Listening-quality bench (synthetic scenarios + optional real recordings).
    add_executable(pitchcore-bench tools/pitchcore_bench.cpp tools/Quality.cpp tools/WavFile.cpp tests/TestSignals.cpp)
    target_include_directories(pitchcore-bench PRIVATE src tests tools)
    target_link_libraries(pitchcore-bench PRIVATE pitchcore::pitchcore)
endif()

if(PITCHCORE_BUILD_TESTS)
    if(NOT TARGET Catch2::Catch2WithMain)
        include(FetchContent)
        FetchContent_Declare(Catch2
            GIT_REPOSITORY https://github.com/catchorg/Catch2.git
            GIT_TAG v3.9.1
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(Catch2)
    endif()
    enable_testing()
    add_subdirectory(tests)
endif()
