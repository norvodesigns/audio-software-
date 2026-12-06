# All JUCE modules the app uses are compiled exactly once, into fermata_juce.
# Engine, UI, app and tests link this target instead of linking juce:: modules directly,
# which would compile the module sources again in every target.

add_library(fermata_juce STATIC)

target_link_libraries(fermata_juce
    PRIVATE
        juce::juce_core
        juce::juce_events
        juce::juce_data_structures
        juce::juce_audio_basics
        juce::juce_audio_formats
        juce::juce_audio_devices
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_graphics
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_opengl
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags)

set(FERMATA_ASIO_ENABLED 0)
if(WIN32 AND FERMATA_ASIO_SDK_DIR)
    if(EXISTS "${FERMATA_ASIO_SDK_DIR}/common/iasiodrv.h")
        set(FERMATA_ASIO_ENABLED 1)
        target_include_directories(fermata_juce PUBLIC "${FERMATA_ASIO_SDK_DIR}/common")
        message(STATUS "Fermata: ASIO enabled using ${FERMATA_ASIO_SDK_DIR}")
    else()
        message(WARNING "FERMATA_ASIO_SDK_DIR is set but common/iasiodrv.h was not found; building without ASIO")
    endif()
endif()

target_compile_definitions(fermata_juce
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1 # lets tests pump the message loop (runDispatchLoopUntil)
        JUCE_STRICT_REFCOUNTEDPOINTER=1
        JUCE_USE_MP3AUDIOFORMAT=1
        JUCE_USE_FLAC=1
        JUCE_USE_OGGVORBIS=1
        JUCE_ASIO=${FERMATA_ASIO_ENABLED}
        JUCE_WASAPI=1
        JUCE_DIRECTSOUND=0
        JUCE_PLUGINHOST_VST3=1
        JUCE_PLUGINHOST_AU=1
        JUCE_PLUGINHOST_LADSPA=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
        JUCE_APPLICATION_NAME_STRING="Fermata"
        JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}"
    INTERFACE
        $<TARGET_PROPERTY:fermata_juce,COMPILE_DEFINITIONS>)

set_target_properties(fermata_juce PROPERTIES
    POSITION_INDEPENDENT_CODE TRUE
    VISIBILITY_INLINES_HIDDEN TRUE
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden)

target_include_directories(fermata_juce
    INTERFACE
        $<TARGET_PROPERTY:fermata_juce,INCLUDE_DIRECTORIES>)

# Warnings for our own code (not JUCE's).
add_library(fermata_warnings INTERFACE)
if(MSVC)
    target_compile_options(fermata_warnings INTERFACE /W4 /permissive- /utf-8)
else()
    target_compile_options(fermata_warnings INTERFACE -Wall -Wextra -Wshadow -Wno-unused-parameter)
endif()
