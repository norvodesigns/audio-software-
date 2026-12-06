file(GLOB FERMATA_ENGINE_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(fermata_engine_tests ${FERMATA_ENGINE_TEST_SOURCES} TestHelpers.h)
target_link_libraries(fermata_engine_tests PRIVATE fermata_engine fermata_warnings Catch2::Catch2WithMain)

include(Catch)
catch_discover_tests(fermata_engine_tests DISCOVERY_MODE PRE_TEST)
