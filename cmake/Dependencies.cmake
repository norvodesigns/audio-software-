# Third-party dependencies, pinned to exact versions.
include(FetchContent)

set(FETCHCONTENT_QUIET ON)

FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        9.0.6
    GIT_SHALLOW    TRUE)

# r8brain-free-src: MIT-licensed, high-quality sample-rate conversion (import + export).
FetchContent_Declare(r8brain
    GIT_REPOSITORY https://github.com/avaneev/r8brain-free-src.git
    GIT_TAG        version-6.5
    GIT_SHALLOW    TRUE)

FetchContent_MakeAvailable(JUCE)

FetchContent_GetProperties(r8brain)
if(NOT r8brain_POPULATED)
    FetchContent_Populate(r8brain)
endif()
add_library(r8brain STATIC "${r8brain_SOURCE_DIR}/r8bbase.cpp")
target_include_directories(r8brain SYSTEM PUBLIC "${r8brain_SOURCE_DIR}")
target_compile_definitions(r8brain PUBLIC R8B_PFFFT=0 $<$<PLATFORM_ID:Windows>:NOMINMAX>)

if(FERMATA_BUILD_TESTS)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        v3.9.1
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
endif()
