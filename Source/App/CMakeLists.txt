# The app icon is owned by the UI (Source/UI/Assets). JUCE makes the .icns and .ico from it.
set(fermata_icon "${CMAKE_CURRENT_SOURCE_DIR}/../UI/Assets/AppIcon-1024.png")
set(fermata_icon_args)
if(EXISTS "${fermata_icon}")
    set(fermata_icon_args ICON_BIG "${fermata_icon}")
endif()

juce_add_gui_app(Fermata
    PRODUCT_NAME "Fermata"
    COMPANY_NAME "Norvo Designs"
    BUNDLE_ID "com.norvodesigns.fermata"
    VERSION "${PROJECT_VERSION}"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Fermata records audio from your interface."
    DOCUMENT_EXTENSIONS fermata
    ${fermata_icon_args})

target_sources(Fermata PRIVATE
    Main.cpp
    EngineHarness.cpp
    EngineHarness.h)

target_link_libraries(Fermata PRIVATE fermata_engine fermata_warnings)

if(TARGET fermata_ui)
    target_link_libraries(Fermata PRIVATE fermata_ui)
    target_compile_definitions(Fermata PRIVATE FERMATA_HAS_UI=1)
endif()
