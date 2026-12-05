juce_add_gui_app(Fermata
    PRODUCT_NAME "Fermata"
    COMPANY_NAME "Norvo Designs"
    BUNDLE_ID "com.norvodesigns.fermata"
    VERSION "${PROJECT_VERSION}"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Fermata records audio from your interface."
    DOCUMENT_EXTENSIONS fermata
    HARDENED_RUNTIME_ENABLED TRUE
    HARDENED_RUNTIME_OPTIONS com.apple.security.device.audio-input)

target_sources(Fermata PRIVATE
    Main.cpp
    EngineHarness.cpp
    EngineHarness.h)

target_link_libraries(Fermata PRIVATE fermata_engine fermata_warnings)

if(TARGET fermata_ui)
    target_link_libraries(Fermata PRIVATE fermata_ui)
    target_compile_definitions(Fermata PRIVATE FERMATA_HAS_UI=1)
endif()
