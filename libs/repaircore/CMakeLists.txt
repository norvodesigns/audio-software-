# repaircore: detection and repair of noises (page turns, clicks, creaks...) in classical recordings.
# Works both as a subdirectory of the Fermata build and as a standalone project. No dependencies.
cmake_minimum_required(VERSION 3.22)
project(repaircore VERSION 0.1.0 LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
    set(_repaircore_tests_default ON)
elseif(DEFINED FERMATA_BUILD_TESTS)
    set(_repaircore_tests_default ${FERMATA_BUILD_TESTS})
else()
    set(_repaircore_tests_default OFF)
endif()
option(REPAIRCORE_BUILD_TESTS "Build repaircore unit tests" ${_repaircore_tests_default})
option(REPAIRCORE_BUILD_TOOLS "Build the repaircore evaluation tool" ${PROJECT_IS_TOP_LEVEL})

add_library(repaircore STATIC
    src/Analyzer.cpp
    src/Common.cpp
    src/Declick.cpp
    src/Fft.cpp
    src/Renderer.cpp
    src/Spectral.cpp
    src/Types.cpp
)
add_library(repaircore::repaircore ALIAS repaircore)
target_include_directories(repaircore
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(repaircore PUBLIC cxx_std_17)
set_target_properties(repaircore PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(repaircore PRIVATE /W4 /permissive- /fp:precise)
    target_compile_definitions(repaircore PRIVATE _USE_MATH_DEFINES NOMINMAX)
else()
    target_compile_options(repaircore PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
endif()

if(REPAIRCORE_BUILD_TOOLS)
    add_executable(repaircore-eval tools/repaircore_eval.cpp tools/WavFile.cpp tools/Events.cpp)
    target_link_libraries(repaircore-eval PRIVATE repaircore::repaircore)
    target_include_directories(repaircore-eval PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tools)
    target_compile_features(repaircore-eval PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_definitions(repaircore-eval PRIVATE _USE_MATH_DEFINES NOMINMAX)
    endif()
endif()

if(REPAIRCORE_BUILD_TESTS)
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
