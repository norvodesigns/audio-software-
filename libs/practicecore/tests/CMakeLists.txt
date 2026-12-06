add_executable(practicecore_tests
    test_musicxml.cpp
    test_alignment.cpp
    test_practice.cpp
    test_report.cpp
    Synth.cpp
)
target_link_libraries(practicecore_tests PRIVATE practicecore::practicecore Catch2::Catch2WithMain)
target_include_directories(practicecore_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
if(MSVC)
    target_compile_definitions(practicecore_tests PRIVATE _USE_MATH_DEFINES NOMINMAX)
    target_compile_options(practicecore_tests PRIVATE /utf-8)
endif()
include(Catch)
catch_discover_tests(practicecore_tests)
