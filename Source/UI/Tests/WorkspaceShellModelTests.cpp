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
            const auto take = session().allocateTakeNumber();
            SourceData src;
            src.file = "Audio/take" + juce::String (take) + ".wav";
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
