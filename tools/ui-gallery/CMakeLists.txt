# Fermata UI gallery: the real UI shell running on a synthetic session, for development,
# design review and headless screenshots. Builds standalone; it is not part of the app build.
#
#   cmake -S tools/ui-gallery -B build/ui-gallery -G Ninja
#   cmake --build build/ui-gallery
#
# Pass -DFERMATA_JUCE_DIR=/path/to/JUCE to use a local JUCE checkout instead of downloading.

cmake_minimum_required (VERSION 3.22)
project (FermataUIGallery VERSION 0.1.0 LANGUAGES C CXX)

set (CMAKE_CXX_STANDARD 20)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

set (FERMATA_JUCE_DIR "" CACHE PATH "Local JUCE checkout (optional)")

if (FERMATA_JUCE_DIR)
    add_subdirectory ("${FERMATA_JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE")
else()
    include (FetchContent)
    FetchContent_Declare (JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.6
        GIT_SHALLOW ON)
    FetchContent_MakeAvailable (JUCE)
endif()

include ("${CMAKE_CURRENT_LIST_DIR}/../../Source/UI/UISources.cmake")
fermata_ui_add_fonts_target()

juce_add_gui_app (FermataUIGallery
    PRODUCT_NAME "Fermata UI Gallery"
    COMPANY_NAME "Fermata")

target_sources (FermataUIGallery PRIVATE
    GalleryMain.cpp
    DemoModel.cpp
    DemoPractice.cpp
    DemoEdit.cpp
    UITests.cpp
    ${FERMATA_UI_SOURCES})

target_include_directories (FermataUIGallery PRIVATE "${FERMATA_UI_DIR}" "${CMAKE_CURRENT_LIST_DIR}")

target_compile_definitions (FermataUIGallery PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:FermataUIGallery,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:FermataUIGallery,JUCE_VERSION>")

target_link_libraries (FermataUIGallery
    PRIVATE
        fermata_ui_fonts
        juce::juce_gui_basics
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
