add_executable(repaircore_tests
    test_analysis.cpp
    test_fft.cpp
    test_render.cpp
    ../tools/Events.cpp
)
target_link_libraries(repaircore_tests PRIVATE repaircore::repaircore Catch2::Catch2WithMain)
target_include_directories(repaircore_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src ${CMAKE_CURRENT_SOURCE_DIR}/../tools)
target_compile_features(repaircore_tests PRIVATE cxx_std_17)
if(MSVC)
    target_compile_definitions(repaircore_tests PRIVATE _USE_MATH_DEFINES NOMINMAX)
    target_compile_options(repaircore_tests PRIVATE /bigobj)
endif()

# One CTest entry per test case keeps CI output readable.
include(Catch OPTIONAL RESULT_VARIABLE _repaircore_catch_module)
if(_repaircore_catch_module)
    catch_discover_tests(repaircore_tests TEST_PREFIX "repaircore." DISCOVERY_MODE PRE_TEST)
else()
    add_test(NAME repaircore.all COMMAND repaircore_tests)
endif()
