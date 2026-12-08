add_library(fermata_engine STATIC
    AudioEngine.cpp
    AudioEngine.h
    AudioFileIO.cpp
    AudioFileIO.h
    EditOps.cpp
    EditOps.h
    Fades.h
    Identifiers.h
    JobQueue.cpp
    JobQueue.h
    Meters.cpp
    Meters.h
    MonoDecode.h
    PitchService.cpp
    PitchService.h
    PracticeService.cpp
    PracticeService.h
    RenderGraph.cpp
    RenderGraph.h
    RepairService.cpp
    RepairService.h
    Session.cpp
    Session.h
    SourceManager.cpp
    SourceManager.h
    WaveformCache.cpp
    WaveformCache.h
    Workspace.cpp
    Workspace.h)

# Consumers include engine headers as "Engine/Workspace.h".
target_include_directories(fermata_engine PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")

target_link_libraries(fermata_engine
    PUBLIC  fermata_juce
    PRIVATE r8brain fermata_warnings)

if(TARGET pitchcore::pitchcore)
    target_link_libraries(fermata_engine PUBLIC pitchcore::pitchcore)
    target_compile_definitions(fermata_engine PUBLIC FERMATA_HAS_PITCHCORE=1)
endif()

if(TARGET repaircore::repaircore)
    target_link_libraries(fermata_engine PUBLIC repaircore::repaircore)
    target_compile_definitions(fermata_engine PUBLIC FERMATA_HAS_REPAIRCORE=1)
endif()

if(TARGET practicecore::practicecore)
    target_link_libraries(fermata_engine PUBLIC practicecore::practicecore)
    target_compile_definitions(fermata_engine PUBLIC FERMATA_HAS_PRACTICECORE=1)
endif()
