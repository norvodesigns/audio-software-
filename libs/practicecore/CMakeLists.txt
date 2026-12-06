# practicecore: score import, audio-to-score alignment and intonation coaching for the
# Practice view. Plain C++17, no JUCE. Builds as a subdirectory of the Fermata build (after
# libs/pitchcore) or standalone (then it pulls in ../pitchcore itself).
cmake_minimum_required(VERSION 3.22)
project(practicecore VERSION 0.1.0 LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
    set(_practicecore_tests_default ON)
elseif(DEFINED FERMATA_BUILD_TESTS)
    set(_practicecore_tests_default ${FERMATA_BUILD_TESTS})
else()
    set(_practicecore_tests_default OFF)
endif()
option(PRACTICECORE_BUILD_TESTS "Build practicecore unit tests" ${_practicecore_tests_default})
option(PRACTICECORE_BUILD_TOOLS "Build the practicecore command-line tool" ${PROJECT_IS_TOP_LEVEL})

if(NOT TARGET pitchcore::pitchcore)
    set(PITCHCORE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(PITCHCORE_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../pitchcore ${CMAKE_CURRENT_BINARY_DIR}/pitchcore)
endif()

add_library(practicecore STATIC
    src/Xml.cpp
    src/Zip.cpp
    src/Score.cpp
    src/MusicXml.cpp
    src/Spectral.cpp
    src/Features.cpp
    src/Alignment.cpp
    src/ChordPitch.cpp
    src/Fingering.cpp
    src/Practice.cpp
    src/Findings.cpp
    src/Json.cpp
    src/Report.cpp
    src/Coaching.cpp
)
add_library(practicecore::practicecore ALIAS practicecore)
target_include_directories(practicecore
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(practicecore PUBLIC pitchcore::pitchcore)
target_compile_features(practicecore PUBLIC cxx_std_17)
set_target_properties(practicecore PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(practicecore PRIVATE /W4 /permissive- /fp:precise /utf-8)
    target_compile_definitions(practicecore PRIVATE _USE_MATH_DEFINES NOMINMAX)
else()
    target_compile_options(practicecore PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wno-sign-conversion)
endif()

if(PRACTICECORE_BUILD_TOOLS)
    add_executable(practicecore-cli tools/practicecore_cli.cpp tools/Wav.cpp)
    target_link_libraries(practicecore-cli PRIVATE practicecore::practicecore)
endif()

if(PRACTICECORE_BUILD_TESTS)
    if(NOT TARGET Catch2::Catch2WithMain)
        find_package(Catch2 3 QUIET)
    endif()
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
