add_executable(pitchcore_tests
    TestSignals.cpp
    test_analysis.cpp
    test_correction.cpp
    test_double_stops.cpp
    test_intonation.cpp
    test_note_targets.cpp
    test_polyphony.cpp
    test_quality.cpp
    test_render.cpp
    test_segmentation.cpp
    test_target_model.cpp
    test_serialization.cpp
    test_tuning.cpp
    test_utilities.cpp
    ../tools/Quality.cpp
    ../tools/WavFile.cpp
)
target_link_libraries(pitchcore_tests PRIVATE pitchcore::pitchcore Catch2::Catch2WithMain)
target_include_directories(pitchcore_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src ${CMAKE_CURRENT_SOURCE_DIR}/../tools)
target_compile_features(pitchcore_tests PRIVATE cxx_std_17)
if(MSVC)
    target_compile_definitions(pitchcore_tests PRIVATE _USE_MATH_DEFINES NOMINMAX)
    target_compile_options(pitchcore_tests PRIVATE /bigobj)
endif()

# One CTest entry per test case keeps CI output readable.
if(COMMAND catch_discover_tests)
    catch_discover_tests(pitchcore_tests TEST_PREFIX "pitchcore." DISCOVERY_MODE PRE_TEST)
else()
    include(Catch OPTIONAL RESULT_VARIABLE _pitchcore_catch_module)
    if(_pitchcore_catch_module)
        catch_discover_tests(pitchcore_tests TEST_PREFIX "pitchcore." DISCOVERY_MODE PRE_TEST)
    else()
        add_test(NAME pitchcore.all COMMAND pitchcore_tests)
    endif()
endif()

# Optional check against real recordings: point PITCHCORE_TEST_AUDIO_DIR at a folder of WAV files.
