# Fermata UI library (owned by the UI thread; the top-level CMakeLists adds this directory
# only if it exists). Defines the static library `fermata_ui`, which links `fermata_engine`
# (that target brings the JUCE modules, so they are not linked here again).
#
# The app's entry point is Source/UI/MainComponentFactory.h. fermata_ui is only defined once
# the engine target and the Workspace adapter both exist, so Source/App/Main.cpp falls back to
# its engine test harness until then.

include ("${CMAKE_CURRENT_LIST_DIR}/UISources.cmake")

if (NOT TARGET fermata_engine)
    message (STATUS "fermata_ui: fermata_engine target not found, UI library not built")
    return()
endif()

set (FERMATA_UI_ADAPTER_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/Adapter/WorkspaceShellModel.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Adapter/WorkspaceShellModelComp.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Adapter/WorkspaceShellModelPitch.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Adapter/WorkspaceShellModelPractice.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Adapter/WorkspaceShellModelEdit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Adapter/WorkspaceShellModelRepair.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MainComponentFactory.cpp")

foreach (adapterSource IN LISTS FERMATA_UI_ADAPTER_SOURCES)
    if (NOT EXISTS "${adapterSource}")
        message (STATUS "fermata_ui: Workspace adapter not present yet, UI library not built")
        return()
    endif()
endforeach()

fermata_ui_add_fonts_target()

add_library (fermata_ui STATIC ${FERMATA_UI_SOURCES} ${FERMATA_UI_ADAPTER_SOURCES})
target_include_directories (fermata_ui PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_compile_features (fermata_ui PUBLIC cxx_std_20)
target_link_libraries (fermata_ui
    PUBLIC  fermata_engine
    PRIVATE fermata_ui_fonts)

if (TARGET fermata_warnings)
    target_link_libraries (fermata_ui PRIVATE fermata_warnings)
endif()

# Tests for the Workspace adapter (Catch2, like the engine tests).
if (FERMATA_BUILD_TESTS AND TARGET Catch2::Catch2WithMain)
    add_executable (fermata_ui_tests "${CMAKE_CURRENT_LIST_DIR}/Tests/WorkspaceShellModelTests.cpp")
    target_link_libraries (fermata_ui_tests PRIVATE fermata_ui Catch2::Catch2WithMain)

    if (TARGET fermata_warnings)
        target_link_libraries (fermata_ui_tests PRIVATE fermata_warnings)
    endif()

    include (Catch)
    catch_discover_tests (fermata_ui_tests DISCOVERY_MODE PRE_TEST)
endif()
