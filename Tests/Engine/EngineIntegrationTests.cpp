#include "TestHelpers.h"

using namespace fermata;
using Catch::Approx;

namespace
{
    /**
        A stand-in for an audio interface (4 inputs like a Scarlett 4i4, 2 outputs, 96 kHz, 256-sample
        buffer, 32 + 64 samples of driver latency). The test drives its callback directly, so every
        run is deterministic.
    */
    class FakeDevice final : public juce::AudioIODevice
    {
    public:
        FakeDevice() : juce::AudioIODevice ("Fake Interface", "Fake") {}

        juce::StringArray getOutputChannelNames() override { return { "Monitor L", "Monitor R" }; }
        juce::StringArray getInputChannelNames() override  { return { "Analogue 1", "Analogue 2", "Analogue 3", "Analogue 4" }; }
        juce::Array<double> getAvailableSampleRates() override { return { 44100.0, 48000.0, 96000.0 }; }
        juce::Array<int> getAvailableBufferSizes() override    { return { 64, 128, 256, 512 }; }
        int getDefaultBufferSize() override                    { return 256; }

        juce::String open (const juce::BigInteger& ins, const juce::BigInteger& outs, double sampleRate, int bufferSize) override
        {
            activeInputs = ins;
            activeOutputs = outs;
            rate = sampleRate;
            buffer = bufferSize;
            opened = true;
            return {};
        }
        void close() override   { stop(); opened = false; }
        bool isOpen() override  { return opened; }

        void start (juce::AudioIODeviceCallback* cb) override
        {
            if (cb != nullptr)
                cb->audioDeviceAboutToStart (this);
            callback = cb;
        }
        void stop() override
        {
            if (auto* cb = std::exchange (callback, nullptr))
                cb->audioDeviceStopped();
        }
        // Reported as not running so the engine never waits for a callback the test isn't driving.
        bool isPlaying() override { return false; }
        juce::String getLastError() override { return {}; }

        int getCurrentBufferSizeSamples() override { return buffer; }
        double getCurrentSampleRate() override     { return rate; }
        int getCurrentBitDepth() override          { return 24; }
        juce::BigInteger getActiveOutputChannels() const override { return activeOutputs; }
        juce::BigInteger getActiveInputChannels() const override  { return activeInputs; }
        int getOutputLatencyInSamples() override { return 64; }
        int getInputLatencyInSamples() override  { return 32; }

        /** Runs one callback. `input(channel, frame)` supplies each active input; outputs are appended to `captured`. */
        template <typename InputFn>
        void drive (InputFn input)
        {
            REQUIRE (callback != nullptr);
            const int numIns = activeInputs.countNumberOfSetBits();
            juce::AudioBuffer<float> ins (juce::jmax (1, numIns), buffer), outs (2, buffer);
            int index = 0;
            for (int h = 0; h < 4; ++h)
                if (activeInputs[h])
                {
                    for (int i = 0; i < buffer; ++i)
                        ins.setSample (index, i, input (h, frame + i));
                    ++index;
                }
            outs.clear();
            callback->audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), numIns, outs.getArrayOfWritePointers(), 2,
                                                        buffer, {});
            for (int ch = 0; ch < 2; ++ch)
                captured[(size_t) ch].insert (captured[(size_t) ch].end(), outs.getReadPointer (ch), outs.getReadPointer (ch) + buffer);
            frame += buffer;
        }

        juce::int64 frame = 0;
        std::array<std::vector<float>, 2> captured;

    private:
        juce::AudioIODeviceCallback* callback = nullptr;
        juce::BigInteger activeInputs, activeOutputs;
        double rate = 96000.0;
        int buffer = 256;
        bool opened = false;
    };

    class FakeType final : public juce::AudioIODeviceType
    {
    public:
        FakeType() : juce::AudioIODeviceType ("Fake") {}
        void scanForDevices() override {}
        juce::StringArray getDeviceNames (bool) const override { return { "Fake Interface" }; }
        int getDefaultDeviceIndex (bool) const override         { return 0; }
        int getIndexOfDevice (juce::AudioIODevice* d, bool) const override { return d != nullptr ? 0 : -1; }
        bool hasSeparateInputsAndOutputs() const override      { return false; }
        juce::AudioIODevice* createDevice (const juce::String&, const juce::String&) override
        {
            lastCreated = new FakeDevice();
            return lastCreated;
        }
        FakeDevice* lastCreated = nullptr;
    };

    struct StudioFixture
    {
        test::JuceEnvironment env;
        test::TempFolder tmp;
        std::unique_ptr<Workspace> ws;
        FakeType* type = nullptr;

        StudioFixture()
        {
            ws = std::make_unique<Workspace> (tmp.folder.getChildFile ("settings.xml"), false);
            auto& dm = ws->getDeviceManager();
            auto fake = std::make_unique<FakeType>();
            type = fake.get();
            dm.addAudioDeviceType (std::move (fake)); // the only type, so JUCE never opens real hardware
            dm.setCurrentAudioDeviceType ("Fake", false);

            auto setup = dm.getAudioDeviceSetup();
            setup.inputDeviceName = setup.outputDeviceName = "Fake Interface";
            setup.sampleRate = 96000.0;
            setup.bufferSize = 256;
            setup.useDefaultInputChannels = setup.useDefaultOutputChannels = false;
            setup.inputChannels.setRange (0, 4, true);
            setup.outputChannels.setRange (0, 2, true);
            REQUIRE (dm.setAudioDeviceSetup (setup, false).isEmpty());
            REQUIRE (device() != nullptr);

            REQUIRE (ws->newSession (tmp.folder, "Partita", 96000.0).wasOk());
        }

        ~StudioFixture()
        {
            ws->getEngine().stop();
            ws->getDeviceManager().closeAudioDevice();
            ws.reset();
        }

        FakeDevice* device() { return dynamic_cast<FakeDevice*> (ws->getDeviceManager().getCurrentAudioDevice()); }
        Session& session()   { return ws->getSession(); }
        EditOps& ops()       { return ws->getEditOps(); }
        AudioEngine& engine(){ return ws->getEngine(); }
    };

    // Distinct, deterministic signals per input channel.
    float violin (int channel, juce::int64 frame)
    {
        return static_cast<float> (0.3 * std::sin (0.0123 * (double) frame + channel) + 0.05 * channel);
    }
}

TEST_CASE ("Record a take through an interface, then play it back in time", "[engine][integration]")
{
    StudioFixture f;
    auto* dev = f.device();
    REQUIRE (dev != nullptr);

    auto status = f.engine().getDeviceStatus();
    CHECK (status.open);
    CHECK (status.sampleRate == 96000.0);
    CHECK (status.inputLatency == 32);
    CHECK (status.outputLatency == 64);
    CHECK_FALSE (status.sessionRateMismatch);
    CHECK (f.engine().getInputChannelNames() == juce::StringArray ({ "Analogue 1", "Analogue 2", "Analogue 3", "Analogue 4" }));

    // A stereo pair on inputs 3-4.
    const auto track = f.ops().addTrack ("Violin", 2, 2);
    f.ops().setTrackArmed (track, true);

    REQUIRE (f.ws->startRecording().wasOk());
    CHECK (f.engine().isRecording());

    constexpr int blocks = 200; // 51200 samples, about half a second
    for (int b = 0; b < blocks; ++b)
        dev->drive (violin);

    const auto rec = f.engine().getRecordingStatus();
    CHECK (rec.active);
    CHECK (rec.take == 1);
    CHECK (rec.startPosition == 0);
    CHECK (rec.samplesRecorded == blocks * 256);
    CHECK (rec.droppedBlocks == 0);
    CHECK (f.engine().getInputMeter (2).getPeak() > 0.25f);

    f.engine().stop();
    CHECK_FALSE (f.engine().isRecording());

    // Every pass is kept on a take lane and copied to the comp lane, shifted by the round trip.
    const auto takeClips = f.session().getClips (track, 1);
    const auto compClips = f.session().getClips (track, compLane);
    REQUIRE (takeClips.size() == 1);
    REQUIRE (compClips.size() == 1);
    constexpr SampleTime roundTrip = 32 + 64;
    for (auto& c : { takeClips[0], compClips[0] })
    {
        CHECK (c.take == 1);
        CHECK (c.start == 0);
        CHECK (c.offset == roundTrip);
        CHECK (c.length == blocks * 256 - roundTrip);
    }
    CHECK (f.ops().getUndoDescription() == "Record Take 1");

    // The WAV holds exactly what came in on inputs 3 and 4 (24-bit).
    const auto source = f.session().findSource (compClips[0].source);
    REQUIRE (source.isValid());
    const auto file = f.session().resolvePath (source.getProperty (ids::file).toString());
    CHECK (file.getParentDirectory() == f.session().getAudioFolder());
    CHECK (file.getFileName() == "Violin T001.wav");
    double rate = 0;
    auto recorded = test::readWav (file, &rate);
    CHECK (rate == 96000.0);
    REQUIRE (recorded.getNumChannels() == 2);
    REQUIRE (recorded.getNumSamples() == blocks * 256);
    double worst = 0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < recorded.getNumSamples(); ++i)
            worst = std::max (worst, (double) std::abs (recorded.getSample (ch, i) - violin (2 + ch, i)));
    CHECK (worst < 2.0 / 8388608.0);

    // Playback: what leaves the outputs at time t is what arrived at the inputs at t + round trip,
    // so it lines up with whatever the player heard while recording.
    f.ops().setTrackArmed (track, false);
    dev->captured = {};
    f.engine().setPosition (0);
    REQUIRE (f.engine().play().wasOk());
    for (int b = 0; b < 100; ++b)
        dev->drive ([] (int, juce::int64) { return 0.0f; });
    f.engine().stop();

    CHECK (f.engine().getPosition() == 100 * 256);
    worst = 0;
    for (int ch = 0; ch < 2; ++ch)
        for (int t = 0; t < 100 * 256; ++t)
            worst = std::max (worst, (double) std::abs (dev->captured[(size_t) ch][(size_t) t] - violin (2 + ch, t + roundTrip)));
    CHECK (worst < 2.0 / 8388608.0);

    // A second pass over the first goes to lane 2 and becomes the audible comp.
    f.ops().setTrackArmed (track, true);
    f.engine().setPosition (0);
    REQUIRE (f.ws->startRecording().wasOk());
    for (int b = 0; b < 50; ++b)
        dev->drive ([] (int ch, juce::int64 i) { return -violin (ch, i); });
    f.engine().stop();
    CHECK (f.session().getClips (track, 2).size() == 1);
    CHECK (f.session().getClips (track, 2)[0].take == 2);
    CHECK (f.session().getLastTakeNumber() == 2);

    // Undo removes the second take's clips (its file stays, so redo is possible).
    REQUIRE (f.ops().undo());
    CHECK (f.session().getClips (track, 2).empty());
    REQUIRE (f.ops().redo());
    CHECK (f.session().getClips (track, 2).size() == 1);

    // Saved and reopened, the takes are all still there.
    REQUIRE (f.ws->saveSession().wasOk());
    const auto sessionFile = f.session().getFile();
    REQUIRE (f.ws->openSession (sessionFile).wasOk());
    CHECK (f.session().getClips (track, 1).size() == 1);
    CHECK (f.session().getClips (track, 2).size() == 1);
}

TEST_CASE ("Recording needs armed tracks and a matching sample rate", "[engine][integration]")
{
    StudioFixture f;
    CHECK (f.ws->startRecording().failed()); // nothing armed

    // A refused recording in an untitled session doesn't create a project folder.
    f.ws->newUntitledSession (96000.0);
    CHECK (f.ws->startRecording().failed());
    CHECK_FALSE (f.ws->sessionHasFile());
    REQUIRE (f.ws->newSession (f.tmp.folder, "Retry", 96000.0).wasOk());

    const auto track = f.ops().addTrack ("Violin", 1, 0);
    f.ops().setTrackArmed (track, true);

    // A 48 kHz session on a device the user keeps at 96 kHz: refuse rather than record at the wrong speed.
    REQUIRE (f.ws->newSession (f.tmp.folder, "Other Rate", 48000.0).wasOk());
    // The engine asked the device to switch; put it back to 96 kHz as a user might in Audio Settings.
    auto& dm = f.ws->getDeviceManager();
    auto setup = dm.getAudioDeviceSetup();
    CHECK (setup.sampleRate == 48000.0);
    setup.sampleRate = 96000.0;
    REQUIRE (dm.setAudioDeviceSetup (setup, false).isEmpty());

    const auto t2 = f.ops().addTrack ("Violin", 1, 0);
    f.ops().setTrackArmed (t2, true);
    CHECK (f.engine().getDeviceStatus().sessionRateMismatch);
    CHECK (f.ws->startRecording().failed());
    CHECK (f.engine().play().failed());
    CHECK_FALSE (f.engine().isPlaying());
}

TEST_CASE ("Input monitoring follows the track's monitor mode", "[engine][integration]")
{
    StudioFixture f;
    auto* dev = f.device();
    const auto track = f.ops().addTrack ("Violin", 1, 0);
    auto input = [] (int ch, juce::int64) { return ch == 0 ? 0.5f : 0.0f; };

    // Off: silence.
    dev->drive (input);
    CHECK (dev->captured[0].back() == 0.0f);

    // On: the input is heard (mono track, centre pan at -3 dB) even while stopped.
    f.ops().setTrackMonitor (track, MonitorMode::on);
    f.engine().syncWithSession();
    dev->captured = {};
    dev->drive (input);
    dev->drive (input);
    CHECK (dev->captured[0].back() == Approx (0.5f * std::sqrt (0.5f)).margin (1e-4));
    CHECK (dev->captured[1].back() == Approx (0.5f * std::sqrt (0.5f)).margin (1e-4));

    // Muting the track silences monitoring too.
    f.ops().setTrackMute (track, true);
    f.engine().syncWithSession();
    dev->captured = {};
    dev->drive (input);
    dev->drive (input);
    CHECK (dev->captured[0].back() == Approx (0.0f).margin (1e-6));
}

TEST_CASE ("Imported files arrive as takes on the existing track", "[engine][integration][takes]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    Workspace ws (tmp.folder.getChildFile ("settings.xml"), false);
    REQUIRE (ws.newSession (tmp.folder, "Partita", 48000.0).wasOk());
    auto& session = ws.getSession();
    auto& ops = ws.getEditOps();

    // Three takes recorded elsewhere, the third longer than the others.
    auto inbox = tmp.folder.getChildFile ("Inbox");
    inbox.createDirectory();
    juce::Array<juce::File> files;
    const juce::int64 lengths[] = { 48000, 36000, 72000 };
    for (int i = 0; i < 3; ++i)
        files.add (test::writeWav (inbox.getChildFile ("Allemande take " + juce::String (i + 1) + ".wav"), 48000.0, 2, lengths[i],
                                   [i] (int, juce::int64) { return 0.1f * static_cast<float> (i + 1); }));

    auto import = [&] (const juce::Array<juce::File>& which, SampleTime at)
    {
        std::optional<juce::Result> result;
        ws.importFiles (which, 0, at, [&] (juce::Result r) { result = r; });
        const auto deadline = juce::Time::getMillisecondCounter() + 60000;
        while (! result.has_value() && juce::Time::getMillisecondCounter() < deadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        REQUIRE (result.has_value());
        REQUIRE (result->wasOk());
    };

    import ({ files[0], files[1] }, 0);

    // One track (made for the first import), a take lane per file, take numbers in order.
    auto tracks = session.getTracks();
    REQUIRE (tracks.size() == 1);
    CHECK (tracks.front().name == "Allemande"); // what the takes' names share, not one take's name
    const auto track = tracks.front().uid;
    auto lane1 = session.getClips (track, 1);
    auto lane2 = session.getClips (track, 2);
    REQUIRE (lane1.size() == 1);
    REQUIRE (lane2.size() == 1);
    CHECK (lane1[0].take == 1);
    CHECK (lane2[0].take == 2);
    CHECK (lane1[0].start == 0);
    CHECK (lane2[0].start == 0);
    CHECK (lane1[0].length == 48000);
    CHECK (lane2[0].length == 36000);
    CHECK (session.getLastTakeNumber() == 2);
    for (const auto& s : session.getSources())
        CHECK (s.take >= 1);

    // The comp plays take 1; take 2 is shorter, so it adds nothing.
    auto comp = session.getClips (track, compLane);
    REQUIRE (comp.size() == 1);
    CHECK (comp[0].take == 1);
    CHECK (comp[0].start == 0);
    CHECK (comp[0].length == 48000);
    CHECK (ops.getUndoDescription() == "Import Takes 1-2");

    // A later import joins the same track as take 3 and fills the comp only past its end.
    import ({ files[2] }, 0);
    REQUIRE (session.getTracks().size() == 1);
    auto lane3 = session.getClips (track, 3);
    REQUIRE (lane3.size() == 1);
    CHECK (lane3[0].take == 3);
    comp = session.getClips (track, compLane);
    std::sort (comp.begin(), comp.end(), [] (auto& a, auto& b) { return a.start < b.start; });
    REQUIRE (comp.size() == 2);
    CHECK (comp[0].take == 1);
    CHECK (comp[0].length == 48000);
    CHECK (comp[1].take == 3);
    CHECK (comp[1].start == 48000 - 480);  // a 20 ms crossfade centred on the join
    CHECK (comp[1].fadeIn == 960);
    CHECK (comp[1].end() == 72000);
    CHECK (ops.getUndoDescription() == "Import Take 3");

    // One undo removes the whole import.
    REQUIRE (ops.undo());
    CHECK (session.getClips (track, 3).empty());
    CHECK (session.getClips (track, compLane).size() == 1);
}
