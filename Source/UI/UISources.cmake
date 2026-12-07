# Fermata UI: source lists shared by the app target (Source/UI/CMakeLists.txt) and the
# standalone component gallery (tools/ui-gallery). Include this file; it defines no targets
# until fermata_ui_add_fonts_target() is called.

set (FERMATA_UI_DIR "${CMAKE_CURRENT_LIST_DIR}")

set (FERMATA_UI_SOURCES
    "${FERMATA_UI_DIR}/Theme/FermataTheme.cpp"
    "${FERMATA_UI_DIR}/Theme/FermataLookAndFeel.cpp"
    "${FERMATA_UI_DIR}/Components/Icons.cpp"
    "${FERMATA_UI_DIR}/Components/Controls.cpp"
    "${FERMATA_UI_DIR}/Components/LevelMeter.cpp"
    "${FERMATA_UI_DIR}/Components/WaveformView.cpp"
    "${FERMATA_UI_DIR}/Components/SpectrogramView.cpp"
    "${FERMATA_UI_DIR}/Components/TransportBar.cpp"
    "${FERMATA_UI_DIR}/Components/InputCard.cpp"
    "${FERMATA_UI_DIR}/Components/HeaderBar.cpp"
    "${FERMATA_UI_DIR}/Shell/RecordPage.cpp"
    "${FERMATA_UI_DIR}/Shell/MixPage.cpp"
    "${FERMATA_UI_DIR}/Shell/CompPage.cpp"
    "${FERMATA_UI_DIR}/Shell/PitchPage.cpp"
    "${FERMATA_UI_DIR}/Shell/ScoreEngraving.cpp"
    "${FERMATA_UI_DIR}/Shell/PracticePage.cpp"
    "${FERMATA_UI_DIR}/Shell/EditPage.cpp"
    "${FERMATA_UI_DIR}/Shell/ShellCommands.cpp"
    "${FERMATA_UI_DIR}/Shell/MainShell.cpp")

set (FERMATA_UI_FONT_FILES
    "${FERMATA_UI_DIR}/Theme/Fonts/Inter-Light.ttf"
    "${FERMATA_UI_DIR}/Theme/Fonts/Inter-Regular.ttf"
    "${FERMATA_UI_DIR}/Theme/Fonts/Inter-Medium.ttf"
    "${FERMATA_UI_DIR}/Theme/Fonts/Inter-SemiBold.ttf"
    "${FERMATA_UI_DIR}/Theme/Fonts/InstrumentSerif-Regular.ttf")

# Embeds the fonts as fermata_ui_fonts (header FermataFonts.h, namespace FermataFonts).
# Needs JUCE's CMake API (juce_add_binary_data) to be loaded first.
function (fermata_ui_add_fonts_target)
    if (NOT TARGET fermata_ui_fonts)
        juce_add_binary_data (fermata_ui_fonts
            HEADER_NAME FermataFonts.h
            NAMESPACE FermataFonts
            SOURCES ${FERMATA_UI_FONT_FILES})
        set_target_properties (fermata_ui_fonts PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
endfunction()
