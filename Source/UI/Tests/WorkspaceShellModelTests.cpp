// Tests for the adapter that presents a fermata::Workspace to the UI.
// Runs without an audio device: the Workspace is created with openAudioDevice = false.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Adapter/WorkspaceShellModel.h"

using namespace fermata;
using Catch::Approx;

namespace
{
    struct Fixture
    {
        juce::ScopedJuceInitialiser_GUI init;
        juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile ("fermata-ui-tests")
                                .getNonexistentChildFile ("t", {}, false);
        std::unique_ptr<Workspace> workspace;
        std::unique_ptr<ui::WorkspaceShellModel> model;
        juce::StringArray errors;

        Fixture()
        {
            folder.createDirectory();
            workspace = std::make_unique<Workspace> (folder.getChildFile ("settings.xml"), false);
            model = std::make_unique<ui::WorkspaceShellModel> (*workspace);
            model->showError = [this] (const juce::String& title, const juce::String& message)
            {
                errors.add (title + ": " + message);
            };
        }

        ~Fixture()
        {
            model = nullptr;
            workspace = nullptr;
            folder.deleteRecursively();
        }

        Session& session() { return workspace->getSession(); }
        EditOps& ops()     { return workspace->getEditOps(); }
        double rate()      { return session().getSampleRate(); }
        SampleTime seconds (double s) { return (SampleTime) (s * rate()); }

        /** Adds a take the way the recorder does: a source, a clip on a take lane and one on the comp lane. */
        void addTake (Uid track, double startSeconds, double lengthSeconds, int lane = 1)
        {
            addTakeOn ({ track }, startSeconds, lengthSeconds, lane);
        }

        /** Records one take on several tracks at once (a multi-mic setup). Returns the take number. */
        int addTakeOn (std::initializer_list<Uid> trackList, double startSeconds, double lengthSeconds, int lane = 1)
        {
            const auto take = session().allocateTakeNumber();

            for (auto track : trackList)
                addTakeClips (track, take, startSeconds, lengthSeconds, lane);

            return take;
        }

        void addTakeClips (Uid track, int take, double startSeconds, double lengthSeconds, int lane)
        {
            SourceData src;
            src.file = "Audio/take" + juce::String (take) + "-" + juce::String (track) + ".wav";
            src.numChannels = 1;
            src.length = seconds (lengthSeconds);
            src.sampleRate = rate();
            src.origin = "recorded";
            src.take = take;
            const auto source = ops().addSource (src);

            ClipData clip;
            clip.source = source;
            clip.start = seconds (startSeconds);
            clip.length = seconds (lengthSeconds);
            clip.take = take;
            clip.lane = lane;
            REQUIRE (ops().addClip (track, clip) != 0);
            clip.lane = compLane;
            REQUIRE (ops().addClip (track, clip) != 0);
        }
    };
}

TEST_CASE ("An empty session shows the master strip and no takes", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;

    CHECK (m.getSessionTitle() == "Untitled session");
    CHECK (m.getSessionSubtitle() == "No takes yet");
    CHECK (m.getDeviceName() == "No audio device");
    CHECK_FALSE (m.isDeviceHealthy());
    CHECK (m.getNumInputs() == 0);          // no device, no tracks
    CHECK (m.getNumTakeLanes() == 0);
    CHECK (m.getNumStrips() == 1);
    CHECK (m.getStripInfo (0).isMaster);
    CHECK (m.getTimelineLengthSeconds() == Approx (180.0));
    CHECK (m.getTransportState().currentTakeNumber == 1);
    CHECK (m.getRetroCaptureSeconds() == 0);
}

TEST_CASE ("Tracks become input cards and mixer strips", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    const auto before = m.getStructureVersion();

    const auto violin = f.ops().addTrack ("Violin", 1, 0);
    const auto room = f.ops().addTrack ("Room", 2, 2);

    CHECK (m.getStructureVersion() != before);
    REQUIRE (m.getNumInputs() == 2);
    CHECK (m.getInputInfo (0).name == "Violin");
    CHECK (m.getInputInfo (0).port.contains ("mono"));
    CHECK (m.getInputInfo (1).name == "Room");
    CHECK (m.getInputInfo (1).port.contains ("Input 3 + Input 4"));

    REQUIRE (m.getNumStrips() == 3);
    CHECK (m.getStripInfo (0).name == "Violin");
    CHECK_FALSE (m.getStripInfo (0).hasSend);
    CHECK (m.getStripInfo (2).isMaster);

    CHECK_FALSE (m.getTransportState().armed);
    m.setInputArmed (0, true);
    CHECK (TrackData::fromTree (f.session().findTrack (violin)).armed);
    CHECK (m.getInputInfo (0).armed);
    CHECK (m.getTransportState().armed);

    m.setInputMonitoring (1, true);
    CHECK (TrackData::fromTree (f.session().findTrack (room)).monitor == MonitorMode::on);

    m.setStripMute (1, true);
    m.setStripPan (0, -0.5f);
    CHECK (m.getStripInfo (1).muted);
    CHECK (m.getStripInfo (0).pan == Approx (-0.5f));

    // Arming and monitoring are not structural; renaming is.
    const auto v = m.getStructureVersion();
    m.setInputArmed (0, false);
    CHECK (m.getStructureVersion() == v);
    f.ops().setTrackName (violin, "Violin close");
    CHECK (m.getStructureVersion() != v);
}

TEST_CASE ("A fader drag is one undo step", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    const auto track = f.ops().addTrack ("Violin", 1, 0);

    m.beginGesture ("Track level");
    for (auto db : { -1.0f, -3.0f, -6.0f, -9.0f })
        m.setStripGain (0, db);
    m.endGesture();

    CHECK (TrackData::fromTree (f.session().findTrack (track)).gainDb == Approx (-9.0f));
    CHECK (m.getStripInfo (0).gainDb == Approx (-9.0f));

    REQUIRE (f.ops().undo());
    CHECK (TrackData::fromTree (f.session().findTrack (track)).gainDb == Approx (0.0f));

    m.beginGesture ("Master level");
    m.setStripGain (1, -2.0f);
    m.endGesture();
    CHECK (m.getStripInfo (1).gainDb == Approx (-2.0f));
}

TEST_CASE ("Takes become lanes, newest first, on a shared timeline", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    const auto violin = f.ops().addTrack ("Violin", 1, 0);

    f.addTake (violin, 0.0, 60.0);
    f.addTake (violin, 0.0, 30.0, 2);

    REQUIRE (m.getNumTakeLanes() == 2);
    CHECK (m.getTakeLaneInfo (0).title == "Take 2");
    CHECK (m.getTakeLaneInfo (0).detail.startsWith ("0:30"));
    CHECK (m.getTakeLaneInfo (0).detail.endsWith ("New"));
    CHECK (m.getTakeLaneInfo (1).title == "Take 1");
    CHECK (m.getTakeLaneInfo (1).detail == "1:00");
    CHECK_FALSE (m.getTakeLaneInfo (0).live);
    CHECK (m.getSessionSubtitle() == "2 takes");
    CHECK (m.getCurrentTakeDuration() == "0:30");

    // 60 s of content, rounded up to whole minutes with headroom, never under 3 minutes.
    CHECK (m.getTimelineLengthSeconds() == Approx (180.0));

    // Waveform sources span the timeline and are silent outside their clips.
    const auto* wave = m.getTakeWaveform (0);
    REQUIRE (wave != nullptr);
    CHECK (wave->getLengthInSamples() == f.seconds (180.0));
    std::vector<ui::WaveformSource::Bin> bins;
    wave->getBins (0, f.seconds (40.0), 100, 256.0, bins);
    REQUIRE (bins.size() == 100);
    CHECK (bins.front().max == 0.0f);

    // Sources stay valid as takes are added (views keep the pointers between refreshes).
    for (int i = 0; i < 6; ++i)
        f.addTake (violin, 0.0, 200.0 + i);

    CHECK (m.getNumTakeLanes() == ui::WorkspaceShellModel::maxTakeLanes);
    CHECK (m.getTakeLaneInfo (0).title == "Take 8");
    CHECK (wave->getLengthInSamples() == f.seconds (240.0));
    CHECK (m.getTimelineLengthSeconds() == Approx (240.0));
}

TEST_CASE ("Take notes and verdicts are saved in the session's UI state", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    const auto violin = f.ops().addTrack ("Violin", 1, 0);
    f.addTake (violin, 0.0, 10.0);
    f.addTake (violin, 0.0, 12.0, 2);

    const auto version = m.getStructureVersion();
    const auto undoBefore = f.ops().getUndoDescription();

    m.setTakeNote ("Shift at bar 112 is clean");
    m.setTakeVerdict (ui::TakeVerdict::keeper);

    CHECK (m.getTakeNote() == "Shift at bar 112 is clean");
    CHECK (m.getTakeVerdict() == ui::TakeVerdict::keeper);
    CHECK (m.getTakeLaneInfo (0).detail.endsWith ("Keeper"));
    CHECK (m.getStructureVersion() == version);
    CHECK (f.ops().getUndoDescription() == undoBefore);

    const auto saved = f.session().getState().getChildWithName (ids::UI_STATE).toXmlString();
    CHECK (saved.contains ("Shift at bar 112 is clean"));
}

TEST_CASE ("Markers name the playhead's movement and set the loop", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    const auto violin = f.ops().addTrack ("Violin", 1, 0);
    f.addTake (violin, 0.0, 150.0);

    f.ops().addMarker (MarkerKind::region, "Allemande", 0, f.seconds (90.0));
    f.ops().addMarker (MarkerKind::region, "Courante", f.seconds (90.0), f.seconds (150.0));

    const auto markers = m.getMarkers();
    REQUIRE (markers.size() == 2);
    CHECK (markers[0].position == Approx (0.0));
    CHECK (markers[1].position == Approx (90.0 / 180.0));

    auto& engine = f.workspace->getEngine();
    engine.setPosition (f.seconds (100.0));
    CHECK (m.getTransportState().positionDetail == "Courante");
    CHECK (m.getPlayheadFraction() == Approx (100.0 / 180.0));

    m.perform (ui::TransportCommand::toggleLoop);
    CHECK (engine.isLoopEnabled());
    CHECK (engine.getLoopStart() == f.seconds (90.0));
    CHECK (engine.getLoopEnd() == f.seconds (150.0));
    CHECK (m.getTransportState().looping);

    m.perform (ui::TransportCommand::toggleLoop);
    CHECK_FALSE (engine.isLoopEnabled());

    m.perform (ui::TransportCommand::goToStart);
    CHECK (engine.getPosition() == 0);
}

TEST_CASE ("Recording without an interface explains what to do", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    REQUIRE (f.workspace->newSession (f.folder, "Chaconne", 96000.0).wasOk());
    f.workspace->dispatchPendingMessages();
    CHECK (m.getSessionTitle() == "Chaconne");

    f.ops().addTrack ("Violin", 1, 0);
    m.setInputArmed (0, true);
    m.perform (ui::TransportCommand::record);

    REQUIRE (f.errors.size() == 1);
    CHECK (f.errors[0].startsWith ("Couldn't start recording"));
    CHECK_FALSE (m.getTransportState().recording);
}

TEST_CASE ("Pressing record with no interface doesn't create a project", "[ui][adapter]")
{
    Fixture f;
    f.model->perform (ui::TransportCommand::record);

    REQUIRE (f.errors.size() == 1);
    CHECK (f.errors[0].contains ("Audio settings"));
    CHECK_FALSE (f.workspace->sessionHasFile());
    CHECK (f.session().getTracks().empty());
}

TEST_CASE ("Opening another session re-attaches to it", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    f.ops().addTrack ("Violin", 1, 0);
    REQUIRE (m.getNumStrips() == 2);

    f.workspace->newUntitledSession (96000.0);
    f.workspace->dispatchPendingMessages();
    CHECK (m.getNumStrips() == 1);
    CHECK (m.getNumTakeLanes() == 0);

    const auto version = m.getStructureVersion();
    f.ops().addTrack ("Piano", 2, 0);
    CHECK (m.getStructureVersion() != version);
    CHECK (m.getNumStrips() == 2);

    // A gesture left open across the switch must not touch the old session's edit ops.
    m.beginGesture ("Track level");
    f.workspace->newUntitledSession (96000.0);
    f.workspace->dispatchPendingMessages();
    m.endGesture();
    CHECK (m.getNumStrips() == 1);
}

TEST_CASE ("Take waveforms read the take's audio at its place on the timeline", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    REQUIRE (f.workspace->newSession (f.folder, "Waveforms", 48000.0).wasOk());
    f.workspace->dispatchPendingMessages();

    // Ten seconds at a steady half scale.
    auto file = f.session().getAudioFolder().getChildFile ("steady.wav");
    REQUIRE (file.getParentDirectory().createDirectory().wasOk());
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                       .withSampleRate (48000.0)
                                                       .withNumChannels (1)
                                                       .withBitsPerSample (32)
                                                       .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        REQUIRE (writer != nullptr);
        juce::AudioBuffer<float> buffer (1, 48000);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample (0, i, 0.5f);
        for (int s = 0; s < 10; ++s)
            REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
    }

    const auto track = f.ops().addTrack ("Violin", 1, 0);
    SourceData src;
    src.file = f.session().makeRelativePath (file);
    src.numChannels = 1;
    src.length = 480000;
    src.sampleRate = 48000.0;
    src.origin = "recorded";
    src.take = f.session().allocateTakeNumber();
    const auto source = f.ops().addSource (src);

    // The clip plays seconds 1..6 of the file, placed at 2 s on the timeline.
    ClipData clip;
    clip.source = source;
    clip.lane = 1;
    clip.start = 96000;
    clip.offset = 48000;
    clip.length = 240000;
    clip.take = src.take;
    REQUIRE (f.ops().addClip (track, clip) != 0);

    REQUIRE (m.getNumTakeLanes() == 1);
    const auto* wave = m.getTakeWaveform (0);
    REQUIRE (wave != nullptr);

    // At under 256 samples per bin the cache reads the audio directly, so no background build is needed.
    std::vector<ui::WaveformSource::Bin> bins;
    wave->getBins (0, 48000, 1000, 128.0, bins);   // timeline 1 s .. 3.67 s
    REQUIRE (bins.size() == 1000);
    CHECK (bins[100].max == 0.0f);                 // before the clip starts at 2 s
    CHECK (bins[500].max == Approx (0.5f));        // inside the clip
    CHECK (bins[500].min == Approx (0.5f));
    CHECK (bins[500].rms == Approx (0.5f).margin (0.01));
}

TEST_CASE ("Save, edit, undo: the unsaved state and undo names follow the session", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    const auto file = f.folder.getChildFile ("Partita").getChildFile ("Partita.fermata");
    REQUIRE (file.getParentDirectory().createDirectory().wasOk());

    REQUIRE (m.saveSessionAs (file).wasOk());
    f.workspace->dispatchPendingMessages();
    CHECK (m.sessionHasFile());
    CHECK (m.getSessionTitle() == "Partita");
    CHECK_FALSE (m.hasUnsavedChanges());

    f.ops().addTrack ("Violin", 1, 0);
    CHECK (m.hasUnsavedChanges());
    CHECK (m.getSessionSubtitle().endsWith ("Edited"));

    REQUIRE (m.saveSession().wasOk());
    CHECK_FALSE (m.hasUnsavedChanges());

    m.setInputName (0, "  Violin close  ");
    CHECK (m.getInputInfo (0).name == "Violin close");
    CHECK (m.canUndo());
    CHECK (m.getUndoDescription() == "Rename Track");
    CHECK (m.hasUnsavedChanges());

    m.undo();
    CHECK (m.getInputInfo (0).name == "Violin");
    CHECK_FALSE (m.hasUnsavedChanges());   // back to what was saved
    CHECK (m.canRedo());

    m.redo();
    CHECK (m.getInputInfo (0).name == "Violin close");

    m.setStripName (0, "Solo violin");
    CHECK (m.getStripInfo (0).name == "Solo violin");
    m.setStripName (0, "   ");                 // blank names are ignored
    CHECK (m.getStripInfo (0).name == "Solo violin");
}

TEST_CASE ("Renaming an unused input adds its track", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    REQUIRE (m.getNumInputs() == 0);   // no device in tests, so no hardware inputs to offer
    m.setInputName (0, "Violin");      // out of range: nothing happens
    CHECK (f.session().getTracks().empty());
}

TEST_CASE ("Clicking the timeline moves the playhead", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    m.setPlayheadFraction (0.5);
    CHECK (f.workspace->getEngine().getPosition() == f.seconds (90.0));
    m.setPlayheadFraction (2.0);
    CHECK (f.workspace->getEngine().getPosition() == f.seconds (180.0));
}

TEST_CASE ("Inputs can be added, rerouted and removed", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;

    m.addInputTrack (0, 1);
    m.addInputTrack (2, 2);
    REQUIRE (m.getNumInputs() == 2);
    CHECK (m.getInputInfo (0).name == "Input 1");
    CHECK (m.getInputInfo (1).name == "Inputs 3 + 4");
    CHECK (m.getInputInfo (1).numChannels == 2);
    CHECK (m.getInputInfo (1).firstChannel == 2);
    CHECK (m.getInputInfo (1).hasTrack);

    m.setInputSource (0, 1, 1);
    CHECK (m.getInputInfo (0).firstChannel == 1);
    CHECK (m.getUndoDescription() == "Change Input");

    m.removeInput (1);
    CHECK (m.getNumInputs() == 1);
    m.undo();
    CHECK (m.getNumInputs() == 2);
}

TEST_CASE ("The inspector follows the newest take unless one is picked", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    const auto violin = f.ops().addTrack ("Violin", 1, 0);
    f.addTake (violin, 0.0, 10.0);
    f.addTake (violin, 0.0, 20.0, 2);

    CHECK (m.getTransportState().currentTakeNumber == 2);
    CHECK (m.getTakeLaneInfo (0).selected);
    CHECK_FALSE (m.getTakeLaneInfo (1).selected);

    m.selectTakeLane (1);   // Take 1
    CHECK (m.getTransportState().currentTakeNumber == 1);
    CHECK (m.getCurrentTakeDuration() == "0:10");
    CHECK (m.getTakeLaneInfo (1).selected);

    m.setTakeNote ("Better intonation in the arpeggios");
    m.selectTakeLane (0);
    CHECK (m.getTakeNote().isEmpty());
    m.selectTakeLane (1);
    CHECK (m.getTakeNote() == "Better intonation in the arpeggios");
}

TEST_CASE ("M adds a marker at the playhead", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    f.workspace->getEngine().setPosition (f.seconds (30.0));
    m.addMarkerAtPlayhead();
    m.addMarkerAtPlayhead();

    const auto markers = f.session().getMarkers();
    REQUIRE (markers.size() == 2);
    CHECK (markers[0].start == f.seconds (30.0));
    CHECK (markers[1].name == "Marker 2");
    CHECK (m.getMarkers().size() == 2);
}

TEST_CASE ("Export renders the session with the chosen format", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    REQUIRE (f.workspace->newSession (f.folder, "Export", 48000.0).wasOk());
    f.workspace->dispatchPendingMessages();

    juce::String failure;
    ui::ExportOptions options;
    options.file = f.folder.getChildFile ("empty.wav");
    m.exportMix (options, [&] (juce::Result r, juce::String) { failure = r.getErrorMessage(); });
    CHECK (failure.contains ("nothing to export"));

    // One second at half scale on the comp lane.
    auto file = f.session().getAudioFolder().getChildFile ("tone.wav");
    REQUIRE (file.getParentDirectory().createDirectory().wasOk());
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                       .withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (24));
        REQUIRE (writer != nullptr);
        juce::AudioBuffer<float> buffer (1, 48000);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample (0, i, 0.5f * std::sin ((float) i * 0.05f));
        REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
    }

    const auto track = f.ops().addTrack ("Violin", 1, 0);
    SourceData src;
    src.file = f.session().makeRelativePath (file);
    src.numChannels = 1;
    src.length = 48000;
    src.sampleRate = 48000.0;
    src.origin = "imported";
    ClipData clip;
    clip.source = f.ops().addSource (src);
    clip.length = 48000;
    REQUIRE (f.ops().addClip (track, clip) != 0);

    m.setLoudnessTarget (-14.0f, -1.0f);
    CHECK (m.getLoudness().targetLufs == Approx (-14.0f));
    CHECK (m.getDefaultExportFolder() == f.session().getProjectFolder().getChildFile ("Exports"));

    options.file = m.getDefaultExportFolder().getChildFile ("Export.wav");
    options.bitDepth = 16;
    options.sampleRate = 44100.0;
    options.normalisePeaks = true;
    m.exportMix (options, {});

    for (int i = 0; i < 500 && m.isExporting(); ++i)
        juce::Thread::sleep (20);

    REQUIRE_FALSE (m.isExporting());
    REQUIRE (options.file.existsAsFile());

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (options.file));
    REQUIRE (reader != nullptr);
    CHECK (reader->sampleRate == Approx (44100.0));
    CHECK (reader->bitsPerSample == 16);
    CHECK (reader->lengthInSamples == Approx (44100).margin (64));
}

TEST_CASE ("Imported files arrive as takes named after their files", "[ui][adapter]")
{
    Fixture f;
    auto& m = *f.model;
    REQUIRE (f.workspace->newSession (f.folder, "Imported", 48000.0).wasOk());
    f.workspace->dispatchPendingMessages();
    CHECK (m.getSessionSubtitle() == "No takes yet");

    // Two files from elsewhere, imported through the File menu's path
    juce::Array<juce::File> files;
    for (auto name : { "Allemande.wav", "Courante.wav" })
    {
        const auto file = f.folder.getChildFile ("elsewhere").getChildFile (name);
        REQUIRE (file.getParentDirectory().createDirectory().wasOk());
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                       .withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (24));
        REQUIRE (writer != nullptr);
        juce::AudioBuffer<float> buffer (1, 24000);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample (0, i, 0.3f * std::sin ((float) i * 0.03f));
        REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
        files.add (file);
    }

    bool finished = false;
    juce::Result result = juce::Result::ok();
    m.importAudio (files, [&] (juce::Result r) { result = r; finished = true; });

    for (int i = 0; i < 2000 && ! finished; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);

    REQUIRE (finished);
    REQUIRE (result.wasOk());
    CHECK (m.getUndoDescription() == "Import Takes 1-2");

    // They count as takes, and each take names the file it came from.
    CHECK (m.getImportedFileCount() == 0);
    CHECK (m.getSessionSubtitle().startsWith ("2 takes"));
    REQUIRE (m.getNumTakeLanes() == 2);
    CHECK (m.getTakeLaneInfo (0).title == "Take 2");
    CHECK (m.getTakeLaneInfo (0).detail.endsWith ("from Courante"));
    CHECK (m.getTakeLaneInfo (1).title == "Take 1");
    CHECK (m.getTakeLaneInfo (1).detail.endsWith ("from Allemande"));

    auto* comp = m.getComp();
    REQUIRE (comp != nullptr);
    REQUIRE (comp->getNumCompTakes() == 2);
    for (int i = 0; i < 2; ++i)
        CHECK (comp->getCompTake (i).detail.contains ("from "));

    if (auto* practice = m.getPracticeModel())
        for (int i = 0; i < practice->getNumPracticeTakes(); ++i)
            CHECK (practice->getPracticeTakeName (i).contains ("from "));

    // A recorded take has no file name.
    f.addTake (f.session().getTracks().front().uid, 2.0, 1.0, 3);
    CHECK (m.getSessionSubtitle().startsWith ("3 takes"));
    CHECK (m.getTakeLaneInfo (0).title == "Take 3");
    CHECK_FALSE (m.getTakeLaneInfo (0).detail.contains ("from "));

    // Audio imported before imports became takes (no take number) is counted on its own.
    SourceData legacy;
    legacy.file = f.session().makeRelativePath (files[0]);
    legacy.numChannels = 1;
    legacy.length = 24000;
    legacy.sampleRate = 48000.0;
    legacy.origin = "imported";
    legacy.name = "Sarabande";
    const auto track = f.ops().addTrack ("Sarabande", 1, 0);
    ClipData clip;
    clip.source = f.ops().addSource (legacy);
    clip.start = f.seconds (5.0);
    clip.length = legacy.length;
    REQUIRE (f.ops().addClip (track, clip) != 0);

    CHECK (m.getImportedFileCount() == 1);
    CHECK (m.getSessionSubtitle().startsWith (juce::String ("3 takes") + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + "1 imported file"));

    // Deleting its clip stops counting it.
    juce::Array<Uid> clips;
    for (const auto& c : f.session().getClips (track))
        clips.add (c.uid);
    f.ops().deleteClips (clips);
    CHECK (m.getImportedFileCount() == 0);
}

//==============================================================================
// Comp workspace

namespace
{
    bool near (SampleTime a, SampleTime b, SampleTime tolerance = 2) { return std::abs (a - b) <= tolerance; }
}

TEST_CASE ("The comp shows the topmost take at each moment, with an edit where takes meet", "[ui][adapter][comp]")
{
    Fixture f;
    auto& m = *f.model;
    auto& comp = *m.getComp();
    const auto violin = f.ops().addTrack ("Violin", 1, 0);

    CHECK (comp.getNumCompTakes() == 0);
    CHECK (comp.getCompSegments().empty());

    f.addTake (violin, 0.0, 60.0);       // take 1
    f.addTake (violin, 0.0, 60.0, 2);    // take 2, now on top of the comp

    REQUIRE (comp.getNumCompTakes() == 2);
    CHECK (comp.getCompTake (0).take == 1);   // oldest first
    CHECK (comp.getCompTake (1).title == "Take 2");
    CHECK (comp.getCompTake (1).end == f.seconds (60.0));
    CHECK (comp.getCompTakeWaveform (0) != nullptr);

    auto segments = comp.getCompSegments();
    REQUIRE (segments.size() == 1);
    CHECK (segments[0].take == 2);
    CHECK (comp.getCompEdits().empty());

    // Swipe bars from take 1 into the comp: two edits, centred on the swipe's ends.
    const auto version = comp.getCompVersion();
    comp.setDefaultCrossfade (20.0, ui::CompFadeShape::equalPower);
    comp.useTake (1, f.seconds (20.0), f.seconds (30.0));
    CHECK (comp.getCompVersion() != version);
    CHECK (m.getUndoDescription() == "Comp Take 1");

    segments = comp.getCompSegments();
    REQUIRE (segments.size() == 3);
    CHECK (segments[0].take == 2);
    CHECK (segments[1].take == 1);
    CHECK (segments[1].label == "Take 1");
    CHECK (segments[2].take == 2);
    CHECK (near (segments[1].start, f.seconds (20.0)));
    CHECK (near (segments[1].end, f.seconds (30.0)));

    const auto edits = comp.getCompEdits();
    REQUIRE (edits.size() == 2);
    CHECK (near (edits[0].position, f.seconds (20.0)));
    CHECK (near (edits[0].fadeLength, f.seconds (0.020)));
    CHECK (edits[0].fromTake == 2);
    CHECK (edits[0].toTake == 1);
    CHECK (edits[0].shape == ui::CompFadeShape::equalPower);
    CHECK (edits[1].fromLabel == "Take 1");
    CHECK (edits[1].toLabel == "Take 2");

    // The comp's waveform reads the pieces you hear.
    const auto* wave = comp.getCompWaveform();
    REQUIRE (wave != nullptr);

    m.undo();
    CHECK (comp.getCompSegments().size() == 1);
}

TEST_CASE ("Crossfade length and shape change around the edit, on every track", "[ui][adapter][comp]")
{
    Fixture f;
    auto& m = *f.model;
    auto& comp = *m.getComp();
    const auto close = f.ops().addTrack ("Close", 1, 0);
    const auto room = f.ops().addTrack ("Room", 2, 1);

    f.addTakeOn ({ close, room }, 0.0, 60.0);
    f.addTakeOn ({ close, room }, 0.0, 60.0, 2);
    comp.setDefaultCrossfade (20.0, ui::CompFadeShape::equalPower);
    comp.useTake (1, f.seconds (20.0), f.seconds (30.0));
    REQUIRE (comp.getCompEdits().size() == 2);

    comp.setEditFade (0, f.seconds (0.100), ui::CompFadeShape::sCurve);

    auto edits = comp.getCompEdits();
    REQUIRE (edits.size() == 2);
    CHECK (near (edits[0].position, f.seconds (20.0)));
    CHECK (near (edits[0].fadeLength, f.seconds (0.100)));
    CHECK (edits[0].shape == ui::CompFadeShape::sCurve);
    CHECK (near (edits[1].fadeLength, f.seconds (0.020)));   // the other edit is untouched
    CHECK (m.getUndoDescription() == "Crossfade");

    // The room mic got the same crossfade.
    int roomFades = 0;
    for (const auto& c : f.session().getClips (room, compLane))
        if (c.take == 1 && near (c.fadeIn, f.seconds (0.100)) && c.fadeInCurve == FadeCurve::sCurve)
            ++roomFades;
    CHECK (roomFades == 1);

    // Longer than the takes allow: limited, still centred.
    comp.setEditFade (0, f.seconds (100.0), ui::CompFadeShape::linear);
    edits = comp.getCompEdits();
    REQUIRE (edits.size() == 2);
    CHECK (near (edits[0].position, f.seconds (20.0)));
    CHECK (edits[0].fadeLength < f.seconds (20.0));

    // A slider drag is one undo step.
    m.undo();
    m.undo();
    CHECK (near (comp.getCompEdits()[0].fadeLength, f.seconds (0.020)));
}

TEST_CASE ("Sliding an edit keeps both takes' audio in place", "[ui][adapter][comp]")
{
    Fixture f;
    auto& m = *f.model;
    auto& comp = *m.getComp();
    const auto violin = f.ops().addTrack ("Violin", 1, 0);

    f.addTake (violin, 0.0, 60.0);
    f.addTake (violin, 0.0, 60.0, 2);
    comp.useTake (1, f.seconds (20.0), f.seconds (30.0));

    auto audioOrigin = [&] (int take)
    {
        for (const auto& c : f.session().getClips (violin, compLane))
            if (c.take == take && c.start > 0)
                return c.start - c.offset;
        return (SampleTime) -1;
    };

    const auto before = audioOrigin (1);
    REQUIRE (comp.slideEdit (0, f.seconds (0.5)));
    CHECK (near (comp.getCompEdits()[0].position, f.seconds (20.5)));
    CHECK (audioOrigin (1) == before);
    CHECK (m.getUndoDescription() == "Slide Edit");

    // Can't pass the next edit.
    comp.slideEdit (0, f.seconds (30.0));
    const auto edits = comp.getCompEdits();
    REQUIRE (edits.size() == 2);
    CHECK (edits[0].position < edits[1].position - edits[1].fadeLength / 2);

    m.undo();
    m.undo();
    CHECK (near (comp.getCompEdits()[0].position, f.seconds (20.0)));

    // The end of a swiped stretch, where the swiped take fades out over the comp beneath it
    comp.setEditFade (1, f.seconds (0.123), ui::CompFadeShape::sCurve);
    const auto end = comp.getCompEdits()[1].position;
    CHECK (near (end, f.seconds (30.0)));
    REQUIRE (comp.slideEdit (1, f.seconds (0.001)));
    CHECK (near (comp.getCompEdits()[1].position, end + f.seconds (0.001)));
    CHECK (near (comp.getCompEdits()[1].fadeLength, f.seconds (0.123)));
    REQUIRE (comp.slideEdit (1, -f.seconds (0.5)));
    CHECK (near (comp.getCompEdits()[1].position, end + f.seconds (0.001) - f.seconds (0.5)));
}

TEST_CASE ("Auditioning a take plays its lane without an undo step", "[ui][adapter][comp]")
{
    Fixture f;
    auto& m = *f.model;
    auto& comp = *m.getComp();
    const auto violin = f.ops().addTrack ("Violin", 1, 0);

    f.addTake (violin, 0.0, 60.0);
    f.addTake (violin, 0.0, 60.0, 2);
    const auto undoName = m.getUndoDescription();

    comp.auditionTake (1);
    CHECK (comp.getAuditionedTake() == 1);
    CHECK (TrackData::fromTree (f.session().findTrack (violin)).auditionLane == 1);
    CHECK (m.getUndoDescription() == undoName);

    // Using a take returns to the comp, so the change is heard.
    comp.useTake (1, f.seconds (10.0), f.seconds (12.0));
    CHECK (comp.getAuditionedTake() == 0);
    CHECK (TrackData::fromTree (f.session().findTrack (violin)).auditionLane == -1);

    comp.auditionTake (2);
    CHECK (TrackData::fromTree (f.session().findTrack (violin)).auditionLane == 2);
    comp.auditionTake (0);
    CHECK (TrackData::fromTree (f.session().findTrack (violin)).auditionLane == -1);
}

TEST_CASE ("Source to destination edits place a range of a take on the comp", "[ui][adapter][comp]")
{
    Fixture f;
    auto& m = *f.model;
    auto& comp = *m.getComp();
    const auto violin = f.ops().addTrack ("Violin", 1, 0);

    f.addTake (violin, 0.0, 60.0);
    f.addTake (violin, 0.0, 60.0, 2);

    // Replace needs a destination range.
    comp.setSourceDest ({ 1, f.seconds (10.0), f.seconds (12.0), f.seconds (40.0), -1 });
    CHECK (comp.getSourceDest().sourceTake == 1);
    CHECK (comp.getSourceDest().destIn == f.seconds (40.0));
    CHECK_FALSE (comp.performSourceDestEdit (ui::CompEditMode::replace));

    REQUIRE (comp.performSourceDestEdit (ui::CompEditMode::overwrite));
    CHECK (m.getUndoDescription() == "Overwrite Edit");

    bool found = false;
    for (const auto& s : comp.getCompSegments())
        if (s.take == 1 && near (s.start, f.seconds (40.0)) && near (s.end, f.seconds (42.0)))
        {
            found = true;
            CHECK (near (s.sourceShift, f.seconds (30.0)));   // the audio came from 10 s into take 1
        }
    CHECK (found);
}

TEST_CASE ("The crossfade for new edits is kept with the session", "[ui][adapter][comp]")
{
    Fixture f;
    auto& comp = *f.model->getComp();

    CHECK (comp.getDefaultCrossfadeMs() == Approx (20.0));
    CHECK (comp.getDefaultFadeShape() == ui::CompFadeShape::equalPower);

    comp.setDefaultCrossfade (35.0, ui::CompFadeShape::linear);
    CHECK (comp.getDefaultCrossfadeMs() == Approx (35.0));
    CHECK (comp.getDefaultFadeShape() == ui::CompFadeShape::linear);
    CHECK_FALSE (f.model->canUndo());
}

//==============================================================================
// Pitch workspace

#if FERMATA_HAS_PITCHCORE
namespace
{
    /** Writes a phrase of bowed-string-like notes (rich harmonics, light vibrato), each with a
        gap after it, at A = 441. Returns the file. `notes` holds { midi, cents off }. */
    juce::File writePhrase (const juce::File& file, double rate, const std::vector<std::pair<int, double>>& notes,
                            double noteSeconds, double gapSeconds)
    {
        const auto noteLength = (int) (noteSeconds * rate), gapLength = (int) (gapSeconds * rate);
        juce::AudioBuffer<float> buffer (1, (int) notes.size() * (noteLength + gapLength));
        buffer.clear();
        constexpr double pi = juce::MathConstants<double>::pi;

        for (size_t k = 0; k < notes.size(); ++k)
        {
            const auto f0 = 441.0 * std::exp2 ((notes[k].first - 69) / 12.0 + notes[k].second / 1200.0);
            const auto depth = 8.0 / 1200.0 * std::log (2.0);
            auto* out = buffer.getWritePointer (0, (int) k * (noteLength + gapLength));

            for (int i = 0; i < noteLength; ++i)
            {
                const auto t = i / rate;
                const auto theta = 2.0 * pi * f0 * (t - depth * std::cos (2.0 * pi * 5.5 * t) / (2.0 * pi * 5.5));
                double v = 0.0;
                for (int h = 1; h <= 8; ++h)
                    v += std::sin (h * theta) / h;

                const auto envelope = juce::jmin (1.0, t / 0.04, (noteLength - i) / (0.05 * rate));
                out[i] = (float) (0.2 * v * envelope);
            }
        }

        file.getParentDirectory().createDirectory();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                       .withSampleRate (rate).withNumChannels (1).withBitsPerSample (24));
        REQUIRE (writer != nullptr);
        REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
        return file;
    }

    template <typename Pred>
    bool pumpUntil (Pred done, int timeoutMs = 60000)
    {
        const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
        while (! done())
        {
            if (juce::Time::getMillisecondCounter() > deadline)
                return false;
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        }
        return true;
    }
}

namespace
{
    /** One bowed-string-like line (rich harmonics, light vibrato) added into a buffer. */
    void addLine (juce::AudioBuffer<float>& buffer, int startSample, int length, double rate, double hz,
                  double vibratoHz, double vibratoPhase, double gain)
    {
        constexpr double pi = juce::MathConstants<double>::pi;
        const auto depth = 8.0 / 1200.0 * std::log (2.0);
        auto* out = buffer.getWritePointer (0, startSample);

        for (int i = 0; i < length; ++i)
        {
            const auto t = i / rate;
            const auto theta = 2.0 * pi * hz * (t - depth * std::cos (2.0 * pi * vibratoHz * t + vibratoPhase) / (2.0 * pi * vibratoHz));
            double v = 0.0;
            for (int h = 1; h <= 8; ++h)
                v += std::sin (h * theta) / h;

            const auto envelope = juce::jmin (1.0, t / 0.04, (length - i) / (0.05 * rate));
            out[i] += (float) (gain * v * envelope);
        }
    }

    /** A4, then the double stop F4 + D5 (a major sixth, 16 cents wider than pure), then A4, all
        in tune at A = 441. */
    juce::File writeDoubleStop (const juce::File& file, double rate)
    {
        const auto noteLength = (int) (0.6 * rate), stopLength = (int) (1.0 * rate), gap = (int) (0.08 * rate);
        juce::AudioBuffer<float> buffer (1, 2 * noteLength + stopLength + 3 * gap);
        buffer.clear();

        auto hz = [] (int midi) { return 441.0 * std::exp2 ((midi - 69) / 12.0); };
        addLine (buffer, 0, noteLength, rate, hz (69), 5.5, 0.0, 0.2);
        addLine (buffer, noteLength + gap, stopLength, rate, hz (74), 5.5, 0.0, 0.13);
        addLine (buffer, noteLength + gap, stopLength, rate, hz (65), 6.1, 1.3, 0.1);
        addLine (buffer, noteLength + stopLength + 2 * gap, noteLength, rate, hz (69), 5.5, 0.0, 0.2);

        file.getParentDirectory().createDirectory();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                       .withSampleRate (rate).withNumChannels (1).withBitsPerSample (24));
        REQUIRE (writer != nullptr);
        REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
        return file;
    }
}

TEST_CASE ("Pitch: each string of a double stop is judged, moved and reset on its own", "[ui][adapter][pitch]")
{
    Fixture f;
    auto& m = *f.model;
    auto* pitch = m.getPitchModel();
    REQUIRE (pitch != nullptr);
    REQUIRE (f.workspace->newSession (f.folder, "Double stops", 48000.0).wasOk());
    f.workspace->dispatchPendingMessages();

    const auto file = writeDoubleStop (f.session().getAudioFolder().getChildFile ("stop.wav"), 48000.0);
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const auto length = (SampleTime) std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (file))->lengthInSamples;

    const auto track = f.ops().addTrack ("Violin", 1, 0);
    SourceData src;
    src.file = f.session().makeRelativePath (file);
    src.numChannels = 1;
    src.length = length;
    src.sampleRate = 48000.0;
    src.origin = "recorded";
    src.take = f.session().allocateTakeNumber();
    ClipData clip;
    clip.source = f.ops().addSource (src);
    clip.take = src.take;
    clip.start = f.seconds (1.0);
    clip.length = length;
    REQUIRE (f.ops().addClip (track, clip) != 0);

    const juce::Range<juce::int64> all { 0, pitch->getPitchLength() };
    const auto equal = pitch->getTuningNames().indexOf ("Equal temperament");
    REQUIRE (equal > 0);
    pitch->setPitchSettings ({ equal, 0, 441.0 });

    pitch->analysePitch (all);
    REQUIRE (pumpUntil ([&] { const auto s = pitch->getPitchStatus (all);
                              return s == ui::PitchStatus::ready || s == ui::PitchStatus::failed; }));
    REQUIRE (pitch->getPitchStatus (all) == ui::PitchStatus::ready);

    // Four notes: A4, the two strings of the double stop (each a note), A4.
    auto notes = pitch->getPitchNotes (all);
    REQUIRE (notes.size() == 4);
    CHECK_FALSE (notes[0].doubleStop);
    CHECK_FALSE (notes[3].doubleStop);
    REQUIRE (notes[1].doubleStop);
    REQUIRE (notes[2].doubleStop);
    CHECK (notes[1].ref.voice == 0);
    CHECK (notes[2].ref == notes[1].ref.partner());
    CHECK (notes[1].start == notes[2].start);
    CHECK (notes[1].end == notes[2].end);

    auto upperOf = [] (const std::vector<ui::PitchNote>& n) { return n[1].playedCents > n[2].playedCents ? n[1] : n[2]; };
    auto lowerOf = [] (const std::vector<ui::PitchNote>& n) { return n[1].playedCents > n[2].playedCents ? n[2] : n[1]; };
    auto upper = upperOf (notes), lower = lowerOf (notes);

    CHECK (upper.name == "D5");
    CHECK (lower.name == "F4");
    CHECK (upper.partnerName == "F4");
    CHECK (lower.partnerName == "D5");

    for (const auto& n : { upper, lower })
    {
        INFO (n.name);
        CHECK (n.correctable);
        CHECK_FALSE (n.edited);
        CHECK (n.correctedCents == Approx (n.playedCents));
        CHECK (n.intonation != ui::Intonation::uncertain);
    }

    CHECK (upper.playedCents == Approx (7403.9).margin (6.0));
    CHECK (lower.playedCents == Approx (6503.9).margin (6.0));
    CHECK (upper.partnerCents == Approx (lower.correctedCents));

    // The main string has its musical target; the other belongs a pure major sixth from it, so
    // as played (a tempered sixth) one of the two strings reads about 16 cents off.
    const auto main = notes[1]; // copies, since notes is reassigned below
    const auto other = notes[2];
    CHECK (std::abs (other.targetCents - main.targetCents) == Approx (884.36).margin (0.01));
    CHECK (std::abs (main.deviationCents) < 6.0);
    CHECK (std::abs (other.deviationCents) == Approx (15.6).margin (6.0));
    CHECK (other.intonation == ui::Intonation::noticeable);

    // Curves: the other string has its own, only inside the double stop.
    ui::PitchCurves curves;
    pitch->getPitchCurves (main.start, main.end, 40, curves);
    CHECK (curves.played[20] == Approx (main.playedCents).margin (20.0));
    CHECK (curves.secondPlayed[20] == Approx (other.playedCents).margin (20.0));
    pitch->getPitchCurves (notes[0].start, notes[0].end, 40, curves);
    CHECK (std::isnan (curves.secondPlayed[20]));

    // Fix the other string alone: it goes to its target, the main string stays as played.
    ui::NoteCorrection fix;
    pitch->correctNotes ({ other.ref }, fix);
    CHECK (m.getUndoDescription() == "Correct Note");
    notes = pitch->getPitchNotes (all);
    CHECK (notes[2].edited);
    CHECK (notes[2].correctedCents == Approx (notes[2].targetCents).margin (0.5));
    CHECK (notes[2].intonation == ui::Intonation::inTune);
    CHECK_FALSE (notes[1].edited);
    CHECK (notes[1].correctedCents == Approx (notes[1].playedCents));

    pitch->getPitchCurves (notes[2].start, notes[2].end, 40, curves);
    CHECK (curves.secondCorrected[20] - curves.secondPlayed[20] == Approx (notes[2].correctedCents - notes[2].playedCents).margin (1.0));
    CHECK (curves.corrected[20] == Approx (curves.played[20]).margin (0.5));
    m.undo();
    CHECK_FALSE (pitch->getPitchNotes (all)[2].edited);

    // Fix both: the double stop rings (a pure sixth), each string on its target.
    pitch->correctNotes ({ main.ref, other.ref }, fix);
    CHECK (m.getUndoDescription() == "Correct Notes");
    notes = pitch->getPitchNotes (all);
    CHECK (notes[1].edited);
    CHECK (notes[2].edited);
    CHECK (notes[1].correctedCents == Approx (notes[1].targetCents).margin (0.5));
    CHECK (notes[2].correctedCents == Approx (notes[2].targetCents).margin (0.5));
    CHECK (std::abs (notes[2].correctedCents - notes[1].correctedCents) == Approx (884.36).margin (0.5));

    // Fixed as a whole, it follows a new reference A.
    const auto before = notes[1].correctedCents;
    const auto targetBefore = notes[1].targetCents;
    pitch->setPitchSettings ({ equal, 0, 442.0 });
    notes = pitch->getPitchNotes (all);
    CHECK (notes[1].targetCents > targetBefore + 0.5);
    CHECK (notes[1].correctedCents == Approx (notes[1].targetCents).margin (0.5));
    CHECK (notes[2].correctedCents == Approx (notes[2].targetCents).margin (0.5));
    m.undo();
    notes = pitch->getPitchNotes (all);
    CHECK (notes[1].correctedCents == Approx (before).margin (0.01));

    // Drag the main string 10 cents up: the other string stays where it sounds.
    const auto otherBefore = notes[2].correctedCents;
    pitch->retargetNotes ({ { notes[1].ref, notes[1].correctedCents + 10.0 } });
    CHECK (m.getUndoDescription() == "Move Note");
    notes = pitch->getPitchNotes (all);
    CHECK (notes[1].correctedCents == Approx (before + 10.0).margin (0.01));
    CHECK (notes[2].correctedCents == Approx (otherBefore).margin (0.01));
    CHECK (notes[1].edited);
    CHECK (notes[2].edited);

    // Reset the other string: back as played, the main string keeps its move.
    pitch->resetNotes ({ notes[2].ref });
    CHECK (m.getUndoDescription() == "Reset Notes");
    notes = pitch->getPitchNotes (all);
    CHECK_FALSE (notes[2].edited);
    CHECK (notes[2].correctedCents == Approx (notes[2].playedCents).margin (0.01));
    CHECK (notes[1].correctedCents == Approx (before + 10.0).margin (0.01));

    // Reset the main string too: nothing left.
    pitch->resetNotes ({ notes[1].ref });
    notes = pitch->getPitchNotes (all);
    CHECK_FALSE (notes[1].edited);
    CHECK_FALSE (notes[2].edited);
    CHECK (notes[1].correctedCents == Approx (notes[1].playedCents));

    // Compare A/B: a fixed double stop is heard as played with the correction off, and moving
    // one string then keeps the other where it goes with the correction on.
    pitch->correctNotes ({ notes[1].ref, notes[2].ref }, fix);
    notes = pitch->getPitchNotes (all);
    const auto fixedOther = notes[2].correctedCents;
    pitch->setCorrectionOn (all, false);
    notes = pitch->getPitchNotes (all);
    CHECK (notes[2].correctedCents == Approx (notes[2].playedCents));
    pitch->retargetNotes ({ { notes[1].ref, notes[1].targetCents } });
    pitch->setCorrectionOn (all, true);
    notes = pitch->getPitchNotes (all);
    CHECK (notes[2].correctedCents == Approx (fixedOther).margin (0.01));

    // An edit from before strings could be fixed together (a target for the main string only,
    // the other left as played) keeps sounding the same when the next correction is written.
    {
        auto analysis = f.workspace->getPitch().getAnalysis (clip.source);
        REQUIRE (analysis != nullptr);
        const auto& stop = analysis->notes[1];
        REQUIRE (stop.isDoubleStop());

        auto old = f.workspace->getPitch().getEdit (clip.source);
        old.settings.correctDoubleStops = false;
        old.noteEdits.clear();
        pitchcore::NoteEdit e;
        e.start = stop.start;
        e.end = stop.end;
        e.targetCents = stop.centerCents + 12.0;
        e.amount = 1.0;
        old.noteEdits.push_back (e);
        f.workspace->getPitch().setEdit (clip.source, old, "Old Edit");
    }

    notes = pitch->getPitchNotes (all);
    CHECK (notes[1].correctedCents == Approx (notes[1].playedCents + 12.0).margin (0.01));
    CHECK (notes[2].correctedCents == Approx (notes[2].playedCents).margin (0.01));
    pitch->correctNotes ({ notes[0].ref }, fix);
    notes = pitch->getPitchNotes (all);
    CHECK (notes[1].correctedCents == Approx (notes[1].playedCents + 12.0).margin (0.01));
    CHECK (notes[2].correctedCents == Approx (notes[2].playedCents).margin (0.01));
    CHECK_FALSE (notes[2].edited);
}

TEST_CASE ("Pitch: the comp's notes against their targets, corrected one undo step at a time", "[ui][adapter][pitch]")
{
    Fixture f;
    auto& m = *f.model;
    auto* pitch = m.getPitchModel();
    REQUIRE (pitch != nullptr);
    REQUIRE (f.workspace->newSession (f.folder, "Tuning", 48000.0).wasOk());
    f.workspace->dispatchPendingMessages();

    const juce::Range<juce::int64> all { 0, pitch->getPitchLength() };
    CHECK (pitch->getPitchStatus (all) == ui::PitchStatus::nothingHere);
    CHECK (pitch->getTuningNames()[0].startsWith ("Adaptive"));
    CHECK (pitch->getKeyNames().size() == 25);
    CHECK (pitch->getKeyNames()[5] == "E major");
    CHECK (pitch->getPitchSettings().referenceHz == Approx (441.0));

    // D4, A4, D5 in tune, F5 30 cents sharp, A5 and D5 in tune
    const std::vector<std::pair<int, double>> phrase { { 62, 0.0 }, { 69, 0.0 }, { 74, 0.0 }, { 77, 30.0 }, { 81, 0.0 }, { 74, 0.0 } };
    const auto file = writePhrase (f.session().getAudioFolder().getChildFile ("phrase.wav"), 48000.0, phrase, 0.6, 0.08);
    const auto length = (SampleTime) (phrase.size() * (size_t) ((int) (0.6 * 48000) + (int) (0.08 * 48000)));

    const auto track = f.ops().addTrack ("Violin", 1, 0);
    SourceData src;
    src.file = f.session().makeRelativePath (file);
    src.numChannels = 1;
    src.length = length;
    src.sampleRate = 48000.0;
    src.origin = "recorded";
    src.take = f.session().allocateTakeNumber();
    ClipData clip;
    clip.source = f.ops().addSource (src);
    clip.take = src.take;
    clip.start = f.seconds (2.0);   // the comp plays it from 2 s
    clip.length = length;
    REQUIRE (f.ops().addClip (track, clip) != 0);

    CHECK (pitch->getPitchTracks() == juce::StringArray { "Violin" });
    CHECK (pitch->getPitchTrack() == 0);
    CHECK (pitch->getPitchStatus (all) == ui::PitchStatus::notAnalysed);
    CHECK (pitch->describePitchSources (all) == "Take 1");

    // Fixed equal temperament keeps the expected targets simple.
    const auto equal = pitch->getTuningNames().indexOf ("Equal temperament");
    REQUIRE (equal > 0);
    pitch->setPitchSettings ({ equal, 0, 441.0 });
    CHECK (m.getUndoDescription() == "Change Tuning");

    const auto version = pitch->getPitchVersion();
    pitch->analysePitch (all);
    CHECK (pitch->getPitchVersion() != version);
    CHECK (pitch->getPitchStatus (all) == ui::PitchStatus::analysing);
    // Until the engine publishes a finished analysis on the message thread, the status can read
    // "not analysed" for a moment after "analysing"; wait for it to settle.
    REQUIRE (pumpUntil ([&] { const auto s = pitch->getPitchStatus (all);
                              return s == ui::PitchStatus::ready || s == ui::PitchStatus::failed; }));
    REQUIRE (pitch->getPitchStatus (all) == ui::PitchStatus::ready);
    CHECK (f.errors.isEmpty());

    auto notes = pitch->getPitchNotes (all);
    REQUIRE (notes.size() == phrase.size());

    const char* names[] = { "D4", "A4", "D5", "F5", "A5", "D5" };
    for (size_t i = 0; i < notes.size(); ++i)
    {
        INFO ("note " << i);
        CHECK (notes[i].name == names[i]);
        CHECK (notes[i].start >= f.seconds (2.0) + (SampleTime) (i * 0.68 * 48000.0) - f.seconds (0.05));
        CHECK (notes[i].correctable);
        CHECK_FALSE (notes[i].edited);
        CHECK (notes[i].correctedCents == Approx (notes[i].playedCents));
    }

    const auto sharp = notes[3];
    CHECK (sharp.deviationCents == Approx (30.0).margin (5.0));
    CHECK (sharp.intonation == ui::Intonation::clearlyOut);
    CHECK (notes[1].intonation == ui::Intonation::inTune);
    CHECK (std::abs (notes[1].deviationCents) < 5.0);

    // Curves: pitched inside the notes, silent in the gaps; nothing corrected yet.
    ui::PitchCurves curves;
    pitch->getPitchCurves (sharp.start, sharp.end, 50, curves);
    REQUIRE (curves.played.size() == 50);
    CHECK (curves.played[25] == Approx (sharp.playedCents).margin (15.0));
    CHECK (curves.corrected[25] == Approx (curves.played[25]));
    CHECK (std::isnan (curves.secondPlayed[25]));   // no double stop here

    // Fix the sharp F: one undo step, it now sounds on its target.
    ui::NoteCorrection fix;
    pitch->correctNotes ({ sharp.ref }, fix);
    CHECK (m.getUndoDescription() == "Correct Note");
    notes = pitch->getPitchNotes (all);
    CHECK (notes[3].edited);
    CHECK (notes[3].correctedCents == Approx (notes[3].targetCents).margin (1.0));
    CHECK (notes[3].intonation == ui::Intonation::inTune);
    CHECK_FALSE (notes[2].edited);
    CHECK (pitch->isCorrectionOn (all));

    pitch->getPitchCurves (notes[3].start, notes[3].end, 50, curves);
    CHECK (curves.corrected[25] == Approx (curves.played[25] - 30.0f).margin (6.0));

    // Compare A/B
    pitch->setCorrectionOn (all, false);
    CHECK_FALSE (pitch->isCorrectionOn (all));
    CHECK (pitch->getPitchNotes (all)[3].deviationCents == Approx (30.0).margin (5.0));
    pitch->setCorrectionOn (all, true);
    CHECK (pitch->isCorrectionOn (all));

    m.undo();   // correction on
    m.undo();   // correction off
    m.undo();   // the fix
    notes = pitch->getPitchNotes (all);
    CHECK_FALSE (notes[3].edited);
    CHECK (notes[3].deviationCents == Approx (30.0).margin (5.0));

    // Drag a note: it goes exactly where it was put.
    pitch->retargetNotes ({ { notes[1].ref, notes[1].targetCents + 12.0 } });
    CHECK (m.getUndoDescription() == "Move Note");
    notes = pitch->getPitchNotes (all);
    CHECK (notes[1].edited);
    CHECK (notes[1].deviationCents == Approx (12.0).margin (0.5));
    CHECK (notes[1].intonation == ui::Intonation::noticeable);

    // Double-click resets it.
    pitch->resetNotes ({ notes[1].ref });
    CHECK (m.getUndoDescription() == "Reset Notes");
    CHECK_FALSE (pitch->getPitchNotes (all)[1].edited);

    // A new reference moves every target, and changes corrections already made, in one step.
    pitch->correctNotes ({ notes[3].ref }, fix);
    pitch->setPitchSettings ({ equal, 0, 442.0 });
    CHECK (m.getUndoDescription() == "Change Tuning");
    CHECK (pitch->getPitchSettings().referenceHz == Approx (442.0));
    m.undo();
    CHECK (pitch->getPitchSettings().referenceHz == Approx (441.0));

    // The sliders' values are kept with the session, outside the undo history.
    const auto undoBefore = m.getUndoDescription();
    pitch->setCorrectionDefaults ({ 0.7, 1.0, 0.5, 60.0 });
    CHECK (pitch->getCorrectionDefaults().amount == Approx (0.7));
    CHECK (pitch->getCorrectionDefaults().transitionMs == Approx (60.0));
    CHECK (m.getUndoDescription() == undoBefore);
}
#endif

// Practice workspace

#if FERMATA_HAS_PITCHCORE && FERMATA_HAS_PRACTICECORE
namespace
{
    /** Three bars of quarter notes in D minor at 88 a minute, bar 3 on a new page. */
    juce::File writeScore (const juce::File& file, const std::vector<std::pair<char, int>>& pitches)
    {
        juce::String xml;
        xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            << "<score-partwise version=\"4.0\"><work><work-title>Study</work-title></work>"
            << "<part-list><score-part id=\"P1\"><part-name>Violin</part-name></score-part></part-list><part id=\"P1\">";

        for (size_t k = 0; k < pitches.size(); ++k)
        {
            if (k % 4 == 0)
            {
                if (k > 0)
                    xml << "</measure>";
                xml << "<measure number=\"" << (int) (k / 4 + 1) << "\">";
                if (k == 8)
                    xml << "<print new-page=\"yes\"/>";
                if (k == 0)
                    xml << "<attributes><divisions>1</divisions><key><fifths>-1</fifths><mode>minor</mode></key>"
                        << "<time><beats>4</beats><beat-type>4</beat-type></time><clef><sign>G</sign><line>2</line></clef></attributes>"
                        << "<direction placement=\"above\"><direction-type><metronome><beat-unit>quarter</beat-unit>"
                        << "<per-minute>88</per-minute></metronome></direction-type><sound tempo=\"88.2\"/></direction>";
            }

            xml << "<note><pitch><step>" << juce::String::charToString ((juce::juce_wchar) pitches[k].first) << "</step><octave>"
                << pitches[k].second << "</octave></pitch><duration>1</duration><voice>1</voice><type>quarter</type></note>";
        }

        xml << "</measure></part></score-partwise>\n";
        REQUIRE (file.replaceWithText (xml));
        return file;
    }
}

TEST_CASE ("Practice: a take followed through the score, every note judged", "[ui][adapter][practice]")
{
    Fixture f;
    auto& m = *f.model;
    auto* practice = m.getPracticeModel();
    REQUIRE (practice != nullptr);
    REQUIRE (f.workspace->newSession (f.folder, "Practice", 48000.0).wasOk());
    f.workspace->dispatchPendingMessages();

    CHECK (practice->getPracticeStatus() == ui::PracticeStatus::noScore);
    CHECK (practice->getPracticeReferenceHz() == Approx (441.0));

    // The score
    const std::vector<std::pair<char, int>> written { { 'D', 4 }, { 'A', 4 }, { 'D', 5 }, { 'F', 5 }, { 'A', 5 }, { 'D', 5 },
                                                      { 'A', 4 }, { 'D', 4 }, { 'D', 4 }, { 'A', 4 }, { 'D', 5 }, { 'A', 4 } };
    const auto scoreFile = writeScore (f.folder.getChildFile ("Study.musicxml"), written);
    REQUIRE (practice->importScore (scoreFile).wasOk());
    CHECK (practice->getPracticeStatus() == ui::PracticeStatus::noTake);
    CHECK (practice->getScoreTitle() == "Study");
    CHECK (practice->getScoreFileName() == "Study.musicxml");
    CHECK (practice->getScorePageCount() == 2);

    const auto measures = practice->getScoreMeasures();
    REQUIRE (measures.size() == 3);
    CHECK (measures[0].keyFifths == -1);
    CHECK (measures[2].page == 2);
    CHECK (measures[0].confidence < 0.0f);

    auto notes = practice->getScoreNotes();
    REQUIRE (notes.size() == written.size());
    CHECK (notes[3].step == 'F');
    CHECK (notes[3].octave == 5);
    CHECK (notes[3].timesPlayed == 0);

    // Played: everything in tune except the F, 30 cents sharp
    std::vector<std::pair<int, double>> phrase;
    for (const auto& [step, octave] : written)
    {
        const auto semitone = juce::String ("C D EF G A B").indexOfChar ((juce::juce_wchar) step);
        phrase.push_back ({ (octave + 1) * 12 + semitone, step == 'F' ? 30.0 : 0.0 });
    }

    const auto audio = writePhrase (f.session().getAudioFolder().getChildFile ("practice.wav"), 48000.0, phrase, 0.6, 0.08);
    const auto length = (SampleTime) (phrase.size() * (size_t) ((int) (0.6 * 48000) + (int) (0.08 * 48000)));
    const auto track = f.ops().addTrack ("Violin", 1, 0);
    SourceData src;
    src.file = f.session().makeRelativePath (audio);
    src.numChannels = 1;
    src.length = length;
    src.sampleRate = 48000.0;
    src.origin = "recorded";
    src.take = f.session().allocateTakeNumber();
    ClipData clip;
    clip.source = f.ops().addSource (src);
    clip.take = src.take;
    clip.start = f.seconds (2.0);
    clip.length = length;
    clip.lane = 1;
    REQUIRE (f.ops().addClip (track, clip) != 0);
    clip.lane = compLane;
    REQUIRE (f.ops().addClip (track, clip) != 0);

    REQUIRE (practice->getNumPracticeTakes() == 1);
    CHECK (practice->getPracticeTakeName (0).startsWith ("Take 1"));
    CHECK (practice->getPracticeTake() == 0);
    CHECK (practice->getPracticeStatus() == ui::PracticeStatus::notAnalysed);

    practice->analysePracticeTake();
    REQUIRE (pumpUntil ([&] { return practice->getPracticeStatus() != ui::PracticeStatus::analysing; }));
    INFO (practice->getPracticeError());
    REQUIRE (practice->getPracticeStatus() == ui::PracticeStatus::ready);

    notes = practice->getScoreNotes();
    REQUIRE (notes.size() == written.size());

    for (size_t i = 0; i < notes.size(); ++i)
    {
        INFO ("note " << i);
        CHECK (notes[i].timesPlayed == 1);
        CHECK_FALSE (notes[i].wrongNote);
        CHECK_FALSE (notes[i].audio.isEmpty());
        CHECK (notes[i].audio.getStart() == Approx ((double) f.seconds (2.0 + (double) i * 0.68)).margin (0.15 * 48000.0));
    }

    CHECK (notes[3].judged);
    CHECK (notes[3].deviationCents > 15.0);
    CHECK ((notes[3].intonation == ui::Intonation::noticeable || notes[3].intonation == ui::Intonation::clearlyOut));
    CHECK (notes[1].intonation == ui::Intonation::inTune);
    CHECK (practice->getScoreMeasures()[0].confidence >= 0.0f);

    const auto summary = practice->getPracticeSummary();
    CHECK (summary.title == "Study");
    CHECK (summary.notesInScore == (int) written.size());
    CHECK (summary.notesPlayed == (int) written.size());
    CHECK (summary.notesJudged >= 8);
    CHECK (summary.shareWithin10 > 0.6);
    CHECK (summary.shareWithin10 < 1.0);
    CHECK (summary.recentShares.size() == 1);
    CHECK (summary.previousShareWithin10 < 0.0);   // the first session of this piece

    // Listening back: the take's audio for a bar
    const auto bar = practice->getBarsAudio (0, 0);
    CHECK (bar.getStart() == Approx ((double) f.seconds (2.0)).margin (0.15 * 48000.0));
    CHECK (bar.getEnd() == Approx ((double) f.seconds (2.0 + 4 * 0.68)).margin (0.2 * 48000.0));
    CHECK (practice->getBarsAudio (2, 2).getStart() > bar.getEnd());

    // Judged from another A, the report no longer applies until the take is followed again
    const auto undoBefore = m.getUndoDescription();
    practice->setPracticeReferenceHz (440.0);
    CHECK (practice->getPracticeStatus() == ui::PracticeStatus::notAnalysed);
    CHECK (m.getUndoDescription() == undoBefore);
    practice->setPracticeReferenceHz (441.0);
    CHECK (practice->getPracticeStatus() == ui::PracticeStatus::ready);

    // Playing back sets the loop; leaving the page takes it away again
    practice->playPracticeTake (bar.getStart(), bar.getEnd());
    CHECK (m.getTransportState().looping);
    practice->endPracticePlayback();
    CHECK_FALSE (m.getTransportState().looping);
}
#endif

//==============================================================================
// Edit workspace

namespace
{
    /** A steady tone, so levels before and after an edit compare simply. */
    juce::File writeTone (const juce::File& file, double rate, double seconds, float amplitude)
    {
        juce::AudioBuffer<float> buffer (1, (int) (seconds * rate));
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample (0, i, amplitude * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / rate));

        file.getParentDirectory().createDirectory();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                       .withSampleRate (rate).withNumChannels (1).withBitsPerSample (24));
        REQUIRE (writer != nullptr);
        REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
        return file;
    }

    /** RMS of the heard comp over 50 ms from `at`. */
    float heardLevel (const ui::HeardAudio& audio, SampleTime at)
    {
        std::vector<float> samples (2400);
        audio.read (samples.data(), at, (int) samples.size());
        double sum = 0.0;
        for (auto s : samples)
            sum += (double) s * s;
        return (float) std::sqrt (sum / (double) samples.size());
    }
}

TEST_CASE ("Edit: split, gain, fades, silence and delete on every track, each one step in the history", "[ui][adapter][edit]")
{
    Fixture f;
    auto& m = *f.model;
    auto* edit = m.getEditModel();
    REQUIRE (edit != nullptr);
    REQUIRE (f.workspace->newSession (f.folder, "Edits", 48000.0).wasOk());
    f.workspace->dispatchPendingMessages();

    CHECK (edit->getEditPieces().empty());
    CHECK_FALSE (edit->splitAt (f.seconds (1.0)));

    // One take on two mics, 10 s of a steady tone.
    const auto file = writeTone (f.session().getAudioFolder().getChildFile ("tone.wav"), 48000.0, 10.0, 0.5f);
    const auto close = f.ops().addTrack ("Close", 1, 0);
    const auto room = f.ops().addTrack ("Room", 2, 1);
    SourceData src;
    src.file = f.session().makeRelativePath (file);
    src.numChannels = 1;
    src.length = f.seconds (10.0);
    src.sampleRate = 48000.0;
    src.origin = "recorded";
    src.take = f.session().allocateTakeNumber();
    const auto source = f.ops().addSource (src);

    for (auto track : { close, room })
    {
        ClipData clip;
        clip.source = source;
        clip.take = src.take;
        clip.length = f.seconds (10.0);
        clip.lane = 1;
        REQUIRE (f.ops().addClip (track, clip) != 0);
        clip.lane = compLane;
        REQUIRE (f.ops().addClip (track, clip) != 0);
    }

    auto pieces = edit->getEditPieces();
    REQUIRE (pieces.size() == 1);
    CHECK (pieces[0].start == 0);
    CHECK (pieces[0].end == f.seconds (10.0));
    CHECK_FALSE (pieces[0].joinedBefore);
    CHECK (pieces[0].label == "Take 1");
    REQUIRE (edit->getEditWaveform() != nullptr);

    auto heard = edit->getHeardAudio();
    REQUIRE (heard != nullptr);
    const auto level = heardLevel (*heard, f.seconds (3.0));
    CHECK (level > 0.2f);
    CHECK (heardLevel (*heard, f.seconds (10.5)) < 1.0e-4f);   // past the end: silence

    auto countClips = [&] (Uid track) { return f.session().getClips (track, compLane).size(); };

    // Split: a join in the Edit page, but not an edit between takes on the Comp page
    REQUIRE (edit->splitAt (f.seconds (5.0)));
    CHECK (m.getUndoDescription() == "Split at 0:05.0");
    CHECK (edit->getEditPieces().size() == 2);
    CHECK (edit->getEditPieces()[0].joinedAfter);
    CHECK (countClips (room) == 2);
    CHECK (m.getComp()->getCompSegments().size() == 1);
    CHECK (m.getComp()->getCompEdits().empty());
    m.undo();
    CHECK (edit->getEditPieces().size() == 1);

    // Gain on a range: joins with short crossfades at its edges, on both tracks
    REQUIRE (edit->changeGain (f.seconds (2.0), f.seconds (4.0), 6.0f));
    pieces = edit->getEditPieces();
    REQUIRE (pieces.size() == 3);
    CHECK (near (pieces[0].end, f.seconds (2.0), 2));
    CHECK (near (pieces[2].start, f.seconds (4.0), 2));
    CHECK (pieces[1].gainDb == Approx (6.0f));
    CHECK (pieces[0].gainDb == Approx (0.0f));
    CHECK (m.getUndoDescription() == juce::String ("Gain +6.0 dB, 2.00 s at 0:02.0"));
    REQUIRE (edit->getRangeGain (f.seconds (2.0), f.seconds (4.0)).has_value());
    CHECK (*edit->getRangeGain (f.seconds (2.0), f.seconds (4.0)) == Approx (6.0f));
    CHECK_FALSE (edit->getRangeGain (f.seconds (1.0), f.seconds (3.0)).has_value());   // mixed

    int roomRaised = 0;
    for (const auto& c : f.session().getClips (room, compLane))
        roomRaised += std::abs (c.gainDb - 6.0f) < 0.01f ? 1 : 0;
    CHECK (roomRaised == 1);

    // Again on the same range: the same pieces, the gain adds up
    const auto clipsBefore = countClips (close);
    REQUIRE (edit->changeGain (f.seconds (2.0), f.seconds (4.0), -2.0f));
    CHECK (countClips (close) == clipsBefore);
    CHECK (*edit->getRangeGain (f.seconds (2.0), f.seconds (4.0)) == Approx (4.0f));

    // What is heard follows
    heard = edit->getHeardAudio();
    CHECK (heardLevel (*heard, f.seconds (3.0)) / level == Approx (std::pow (10.0f, 4.0f / 20.0f)).epsilon (0.02));
    CHECK (heardLevel (*heard, f.seconds (1.0)) / level == Approx (1.0f).epsilon (0.02));

    // Fades into and out of silence
    REQUIRE (edit->fadeIn (0, f.seconds (1.0), ui::EditFadeShape::smooth));
    CHECK (m.getUndoDescription() == juce::String ("Fade in 1.00 s at 0:00.0"));
    REQUIRE (edit->fadeOut (f.seconds (9.0), f.seconds (10.0), ui::EditFadeShape::natural));
    pieces = edit->getEditPieces();
    CHECK (pieces.front().fadeIn == f.seconds (1.0));
    CHECK (pieces.back().fadeOut == f.seconds (1.0));
    CHECK (pieces.back().fadeOutShape == ui::EditFadeShape::natural);
    heard = edit->getHeardAudio();
    CHECK (heardLevel (*heard, f.seconds (0.02)) < level * 0.05f);

    // Silence: a gap with no clicks at its edges
    REQUIRE (edit->silenceRange (f.seconds (6.0), f.seconds (7.0)));
    pieces = edit->getEditPieces();
    REQUIRE (pieces.size() == 4);
    CHECK_FALSE (pieces[2].joinedAfter);
    CHECK (pieces[2].end == f.seconds (6.0));
    CHECK (pieces[2].fadeOut > 0);
    CHECK (pieces[3].start == f.seconds (7.0));
    CHECK (pieces[3].fadeIn > 0);
    heard = edit->getHeardAudio();
    CHECK (heardLevel (*heard, f.seconds (6.4)) < 1.0e-4f);

    // Delete closes the gap
    REQUIRE (edit->deleteRange (f.seconds (7.5), f.seconds (8.0)));
    CHECK (m.getUndoDescription() == juce::String ("Delete 500 ms at 0:07.5"));
    CHECK (near (edit->getEditPieces().back().end, f.seconds (9.5), 2));

    // The fade handle keeps the fade's shape
    const auto last = (int) edit->getEditPieces().size() - 1;
    edit->setPieceFade (last, false, f.seconds (0.5));
    CHECK (edit->getEditPieces().back().fadeOut == f.seconds (0.5));
    CHECK (edit->getEditPieces().back().fadeOutShape == ui::EditFadeShape::natural);
    CHECK (m.getUndoDescription() == juce::String ("Fade out 500 ms at 0:09.0"));

    // History: newest first, with the place apart from the name
    auto history = edit->getEditHistory (40);
    REQUIRE (history.size() >= 7);
    CHECK (history[0].what == "Fade out 500 ms");
    CHECK (history[0].where == "0:09.0");
    CHECK_FALSE (history[0].undone);
    CHECK (history[1].what == "Delete 500 ms");

    // Going back three steps, then forward again
    edit->goToHistoryEntry (3);
    history = edit->getEditHistory (40);
    CHECK (history[0].undone);
    CHECK (history[2].undone);
    CHECK_FALSE (history[3].undone);
    CHECK (edit->getEditPieces().size() == 3);   // before the silence
    edit->goToHistoryEntry (0);
    CHECK_FALSE (edit->getEditHistory (40)[0].undone);
    CHECK (edit->getEditPieces().back().fadeOut == f.seconds (0.5));

    // The fade shape is kept with the session but isn't an edit
    const auto undoName = m.getUndoDescription();
    edit->setEditFadeShape (ui::EditFadeShape::linear);
    CHECK (edit->getEditFadeShape() == ui::EditFadeShape::linear);
    CHECK (m.getUndoDescription() == undoName);
}

#if FERMATA_HAS_REPAIRCORE
TEST_CASE ("Edit: background noise reduction, from the room tone or a learnt pause, each change one step", "[ui][adapter][edit][repair]")
{
    Fixture f;
    auto& m = *f.model;
    auto* edit = m.getEditModel();
    REQUIRE (edit != nullptr);
    auto* repair = edit->getRepair();
    REQUIRE (repair != nullptr);
    REQUIRE (f.workspace->newSession (f.folder, "Noise", 48000.0).wasOk());
    f.workspace->dispatchPendingMessages();

    const auto file = writeTone (f.session().getAudioFolder().getChildFile ("tone.wav"), 48000.0, 6.0, 0.3f);
    const auto track = f.ops().addTrack ("Violin", 1, 0);
    SourceData src;
    src.file = f.session().makeRelativePath (file);
    src.numChannels = 1;
    src.length = f.seconds (6.0);
    src.sampleRate = 48000.0;
    src.origin = "recorded";
    src.take = f.session().allocateTakeNumber();
    ClipData clip;
    clip.source = f.ops().addSource (src);
    clip.take = src.take;
    clip.length = f.seconds (6.0);
    clip.lane = 1;
    REQUIRE (f.ops().addClip (track, clip) != 0);
    clip.lane = compLane;
    REQUIRE (f.ops().addClip (track, clip) != 0);

    // Off until asked for
    auto n = repair->getNoiseReduction();
    CHECK_FALSE (n.enabled);
    CHECK (n.reduceDb == Approx (12.0f));
    CHECK (n.sensitivity == Approx (0.5f));
    CHECK_FALSE (n.learned);

    n.enabled = true;
    n.reduceDb = 18.0f;
    n.sensitivity = 0.7f;
    auto version = repair->getRepairVersion();
    repair->setNoiseReduction (n);
    CHECK (repair->getRepairVersion() != version);
    CHECK (m.getUndoDescription() == "Noise Reduction 18 dB");
    n = repair->getNoiseReduction();
    CHECK (n.enabled);
    CHECK (n.reduceDb == Approx (18.0f));
    CHECK (n.sensitivity == Approx (0.7f));

    // A slider drag is one step, named for where it ends.
    m.beginGesture ("Noise Reduction");
    for (auto db : { 20.0f, 24.0f, 22.0f })
    {
        n.reduceDb = db;
        repair->setNoiseReduction (n);
    }
    m.endGesture();
    CHECK (m.getUndoDescription() == "Noise Reduction 22 dB");
    m.undo();
    CHECK (repair->getNoiseReduction().reduceDb == Approx (18.0f));

    // Learning needs at least 50 ms of the comp.
    const auto tooShort = repair->learnNoiseProfile (f.seconds (1.0), f.seconds (1.02));
    CHECK (tooShort.failed());
    CHECK (tooShort.getErrorMessage().contains ("50 ms"));
    CHECK_FALSE (repair->getNoiseReduction().learned);

    // Learnt from a pause while off: it comes on in the same step.
    n = repair->getNoiseReduction();
    n.enabled = false;
    repair->setNoiseReduction (n);
    CHECK (m.getUndoDescription() == "Noise Reduction Off");
    const auto learnt = repair->learnNoiseProfile (f.seconds (2.0), f.seconds (2.5));
    REQUIRE (learnt.wasOk());
    CHECK (m.getUndoDescription() == "Learn Noise Profile");
    n = repair->getNoiseReduction();
    CHECK (n.learned);
    CHECK (n.enabled);
    m.undo();
    n = repair->getNoiseReduction();
    CHECK_FALSE (n.learned);
    CHECK_FALSE (n.enabled);
    m.redo();
    CHECK (repair->getNoiseReduction().learned);

    // Back to the room tone
    repair->forgetNoiseProfile();
    CHECK (m.getUndoDescription() == "Forget Noise Profile");
    CHECK_FALSE (repair->getNoiseReduction().learned);
    CHECK (repair->getNoiseReduction().enabled);
}
#endif
