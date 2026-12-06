#include "AudioEngine.h"

namespace fermata
{

//==============================================================================
struct AudioEngine::RecordTarget
{
    Uid track = 0;
    juce::String trackName;
    int firstInput = 0;
    int numChannels = 2;
    juce::File file;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
    std::shared_ptr<LivePeaks> livePeaks;
    std::atomic<int> dropped { 0 };
};

struct AudioEngine::RecordPass
{
    int take = 0;
    std::vector<std::unique_ptr<RecordTarget>> targets;
    std::atomic<SampleTime> startPosition { -1 };
    std::atomic<SampleTime> samplesRecorded { 0 };
};

//==============================================================================
/** Pages audio in ahead of the playhead so the audio thread never waits on the disk. */
class AudioEngine::Prefetcher : public juce::Thread
{
public:
    explicit Prefetcher (AudioEngine& e) : juce::Thread ("Fermata prefetch"), engine (e) {}

    void run() override
    {
        while (! threadShouldExit())
        {
            std::shared_ptr<const RenderGraph> graph;
            {
                const juce::ScopedLock sl (engine.prefetchLock);
                graph = engine.prefetchGraph;
            }

            if (graph != nullptr)
            {
                const auto window = static_cast<SampleTime> (graph->sampleRate * lookAheadSeconds);
                touchRange (*graph, engine.getPosition(), window);

                if (engine.isLoopEnabled())
                    touchRange (*graph, engine.getLoopStart(), window);
            }

            wait (20);
        }
    }

private:
    static void touchRange (const RenderGraph& graph, SampleTime from, SampleTime length)
    {
        const auto to = from + length;
        for (const auto& track : graph.tracks)
            for (const auto& clip : track.clipsTopFirst)
            {
                const auto a = juce::jmax (from, clip.start);
                const auto b = juce::jmin (to, clip.end);
                if (b > a)
                    clip.reader->touch (clip.offset + (a - clip.start), b - a);
            }
    }

    static constexpr double lookAheadSeconds = 3.0;
    AudioEngine& engine;
};

//==============================================================================
AudioEngine::AudioEngine (juce::AudioDeviceManager& dm, SourceManager& s)
    : deviceManager (dm), sources (s)
{
    prefetcher = std::make_unique<Prefetcher> (*this);
    prefetcher->startThread (juce::Thread::Priority::high);
    diskThread.startThread (juce::Thread::Priority::high);
    deviceManager.addAudioCallback (this);
    startTimer (250);
}

AudioEngine::~AudioEngine()
{
    if (isRecording())
        stop();

    deviceManager.removeAudioCallback (this);
    setSession (nullptr, nullptr);
    prefetcher->stopThread (2000);
    diskThread.stopThread (5000);
}

void AudioEngine::setSession (Session* newSession, EditOps* ops)
{
    if (session == newSession)
        return;

    if (isPlaying())
        stop();

    if (session != nullptr)
        session->getState().removeListener (this);

    session = newSession;
    editOps = ops;
    position = 0;
    pendingLocate = 0;

    if (session != nullptr)
    {
        session->getState().addListener (this);
        sessionSampleRate = session->getSampleRate();

        // Try to run the device at the session's rate.
        if (auto* device = deviceManager.getCurrentAudioDevice())
        {
            if (device->getCurrentSampleRate() != session->getSampleRate()
                && device->getAvailableSampleRates().contains (session->getSampleRate()))
            {
                auto setup = deviceManager.getAudioDeviceSetup();
                setup.sampleRate = session->getSampleRate();
                deviceManager.setAudioDeviceSetup (setup, true);
            }
        }

        handleAsyncUpdate();
    }
    else
    {
        publishGraph (nullptr);
    }

    sendChangeMessage();
}

//==============================================================================
void AudioEngine::handleAsyncUpdate()
{
    if (session == nullptr)
        return;

    sessionSampleRate = session->getSampleRate();
    if (auto rate = deviceSampleRate.load(); rate > 0)
        rateMismatch = rate != sessionSampleRate.load();

    publishGraph (buildRenderGraph (*session, sources, runtimes));
}

void AudioEngine::publishGraph (std::unique_ptr<RenderGraph> graph)
{
    JUCE_ASSERT_MESSAGE_THREAD

    std::shared_ptr<RenderGraph> shared (std::move (graph));

    if (shared != nullptr)
        graphs.push_back (shared);

    currentGraph.store (shared.get());

    {
        const juce::ScopedLock sl (prefetchLock);
        prefetchGraph = shared;
    }

    collectGarbage();
}

void AudioEngine::collectGarbage()
{
    // A graph can be freed once it is neither current nor announced as in use by the audio thread.
    // The audio thread re-checks currentGraph after announcing, so it never uses a graph
    // that was retired before the announcement.
    const auto* current = currentGraph.load();
    const auto* inUse = graphInUse.load();

    graphs.erase (std::remove_if (graphs.begin(), graphs.end(),
                                  [&] (const std::shared_ptr<RenderGraph>& g) { return g.get() != current && g.get() != inUse; }),
                  graphs.end());
}

const RenderGraph* AudioEngine::acquireGraph() noexcept
{
    RenderGraph* g = nullptr;
    do
    {
        g = currentGraph.load();
        graphInUse.store (g);
    }
    while (g != currentGraph.load());
    return g;
}

void AudioEngine::timerCallback()
{
    collectGarbage();
    sources.purgeUnused();
}

//==============================================================================
juce::Result AudioEngine::play()
{
    if (session == nullptr)
        return juce::Result::fail ("No session is open.");

    syncWithSession();

    if (rateMismatch.load())
        return juce::Result::fail ("The audio device runs at " + juce::String (deviceSampleRate.load()) + " Hz but this session is "
                                   + juce::String (sessionSampleRate.load()) + " Hz. Change the sample rate in Audio Settings.");

    if (state.load() == TransportState::stopped)
    {
        state = TransportState::playing;
        sendChangeMessage();
    }
    return juce::Result::ok();
}

void AudioEngine::stop()
{
    const auto previous = state.exchange (TransportState::stopped);

    if (previous == TransportState::recording)
        finishRecording();

    if (previous != TransportState::stopped)
        sendChangeMessage();
}

void AudioEngine::togglePlayStop()
{
    if (isPlaying())
        stop();
    else if (auto r = play(); r.failed())
        reportError (r.getErrorMessage());
}

void AudioEngine::setPosition (SampleTime newPosition)
{
    newPosition = juce::jmax<SampleTime> (0, newPosition);
    pendingLocate.store (newPosition);

    if (! isPlaying() || deviceManager.getCurrentAudioDevice() == nullptr)
        position.store (newPosition);

    sendChangeMessage();
}

void AudioEngine::setLoop (bool enabled, SampleTime start, SampleTime end)
{
    loopStart = juce::jmax<SampleTime> (0, start);
    loopEnd = juce::jmax (loopStart.load(), end);
    loopEnabled = enabled && loopEnd.load() > loopStart.load();
    sendChangeMessage();
}

//==============================================================================
juce::Result AudioEngine::record()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (isRecording())
        return juce::Result::ok();

    if (session == nullptr || editOps == nullptr)
        return juce::Result::fail ("No session is open.");

    if (session->getFile() == juce::File())
        return juce::Result::fail ("Save the session before recording, so the takes have a project folder.");

    if (auto r = canRecord(); r.failed())
        return r;

    std::vector<TrackData> armed;
    for (auto& t : session->getTracks())
        if (t.armed)
            armed.push_back (t);

    auto audioFolder = session->getAudioFolder();
    if (auto r = audioFolder.createDirectory(); r.failed())
        return juce::Result::fail ("Can't create the audio folder: " + r.getErrorMessage());

    const auto sampleRate = session->getSampleRate();
    const int bitDepth = static_cast<int> (session->getState().getProperty (ids::recordBitDepth, 24));
    auto pass = std::make_unique<RecordPass>();
    pass->take = session->allocateTakeNumber();

    juce::WavAudioFormat wav;

    for (auto& t : armed)
    {
        auto target = std::make_unique<RecordTarget>();
        target->track = t.uid;
        target->trackName = t.name;
        target->firstInput = t.input;
        target->numChannels = t.numChannels;

        const auto baseName = juce::File::createLegalFileName (t.name + " T" + juce::String (pass->take).paddedLeft ('0', 3));
        target->file = audioFolder.getNonexistentChildFile (baseName, ".wav", false);

        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (target->file);
        if (static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
            return juce::Result::fail ("Can't create " + target->file.getFullPathName());

        auto bwav = juce::WavAudioFormat::createBWAVMetadata ("Take " + juce::String (pass->take) + ", " + t.name,
                                                              "Fermata", {}, juce::Time::getCurrentTime(),
                                                              position.load(), {});
        std::unordered_map<juce::String, juce::String> metadata;
        for (int i = 0; i < bwav.size(); ++i)
            metadata[bwav.getAllKeys()[i]] = bwav.getAllValues()[i];

        auto options = juce::AudioFormatWriterOptions{}
                           .withSampleRate (sampleRate)
                           .withNumChannels (t.numChannels)
                           .withBitsPerSample (bitDepth == 32 ? 32 : 24)
                           .withMetadataValues (metadata);
        if (bitDepth == 32)
            options = options.withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);

        auto writer = wav.createWriterFor (stream, options);
        if (writer == nullptr)
            return juce::Result::fail ("Can't write WAV files with these settings.");

        const int fifoSamples = static_cast<int> (sampleRate * 10.0);
        target->writer = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (writer.release(), diskThread, fifoSamples);
        target->writer->setFlushInterval (static_cast<int> (sampleRate * 2.0));
        target->livePeaks = std::make_shared<LivePeaks> (t.numChannels);
        target->writer->setDataReceiver (target->livePeaks.get());

        pass->targets.push_back (std::move (target));
    }

    recordPassOwner = std::move (pass);
    activeRecordPass.store (recordPassOwner.get());
    state = TransportState::recording;
    sendChangeMessage();
    return juce::Result::ok();
}

juce::Result AudioEngine::canRecord()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (session == nullptr || editOps == nullptr)
        return juce::Result::fail ("No session is open.");

    if (deviceManager.getCurrentAudioDevice() == nullptr)
        return juce::Result::fail ("No audio device is open. Choose your interface in Audio Settings.");

    syncWithSession();

    if (rateMismatch.load())
        return juce::Result::fail ("The audio device sample rate doesn't match the session. Change it in Audio Settings.");

    for (auto& t : session->getTracks())
        if (t.armed)
            return juce::Result::ok();

    return juce::Result::fail ("Arm at least one track to record.");
}

void AudioEngine::waitForAudioCallbacks (int count)
{
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr || ! device->isPlaying())
        return;

    const auto target = callbackCount.load() + static_cast<juce::uint64> (count);
    const auto deadline = juce::Time::getMillisecondCounter() + 2000;

    while (callbackCount.load() < target && juce::Time::getMillisecondCounter() < deadline)
        juce::Thread::sleep (1);
}

void AudioEngine::finishRecording()
{
    JUCE_ASSERT_MESSAGE_THREAD

    activeRecordPass.store (nullptr);
    waitForAudioCallbacks (2); // the audio thread may still be writing the last block

    auto pass = std::move (recordPassOwner);
    if (pass == nullptr)
        return;

    for (auto& target : pass->targets)
        target->writer.reset(); // flushes the FIFO and finalises the WAV header

    const auto recorded = pass->samplesRecorded.load();
    const auto startPos = pass->startPosition.load();

    if (session == nullptr || editOps == nullptr || recorded <= 0 || startPos < 0)
    {
        for (auto& target : pass->targets)
            target->file.deleteFile();
        return;
    }

    const auto latency = static_cast<SampleTime> (deviceInputLatency.load() + deviceOutputLatency.load() + latencyAdjustment.load());
    auto clipStart = startPos - latency;
    SampleTime offset = 0;
    if (clipStart < 0)
    {
        offset = -clipStart;
        clipStart = 0;
    }
    const auto clipLength = recorded - offset;

    juce::Array<Uid> newClips;
    EditOps::Gesture gesture (*editOps, "Record Take " + juce::String (pass->take));

    for (auto& target : pass->targets)
    {
        SourceData src;
        src.file = session->makeRelativePath (target->file);
        src.numChannels = target->numChannels;
        src.length = recorded;
        src.sampleRate = session->getSampleRate();
        src.origin = "recorded";
        src.take = pass->take;
        src.name = target->trackName + " Take " + juce::String (pass->take);
        const auto sourceUid = editOps->addSource (src);

        if (clipLength <= 0)
            continue;

        // Lowest take lane with room for this pass.
        int lane = 1;
        for (;; ++lane)
        {
            bool free = true;
            for (auto& c : session->getClips (target->track, lane))
                if (c.start < clipStart + clipLength && clipStart < c.end())
                    free = false;
            if (free)
                break;
        }

        ClipData clip;
        clip.source = sourceUid;
        clip.start = clipStart;
        clip.offset = offset;
        clip.length = clipLength;
        clip.take = pass->take;
        clip.name = "Take " + juce::String (pass->take);
        clip.lane = lane;

        if (auto uid = editOps->addClip (target->track, clip); uid != 0)
            newClips.add (uid);

        clip.lane = compLane;
        if (auto uid = editOps->addClip (target->track, clip); uid != 0)
            newClips.add (uid);
    }

    if (onTakeRecorded)
        onTakeRecorded (pass->take, newClips);
}

AudioEngine::RecordingStatus AudioEngine::getRecordingStatus() const noexcept
{
    RecordingStatus s;
    if (auto* pass = activeRecordPass.load())
    {
        s.active = true;
        s.take = pass->take;
        s.startPosition = juce::jmax<SampleTime> (0, pass->startPosition.load());
        s.samplesRecorded = pass->samplesRecorded.load();
        for (auto& t : pass->targets)
            s.droppedBlocks += t->dropped.load();
    }
    return s;
}

std::shared_ptr<const LivePeaks> AudioEngine::getLivePeaks (Uid track) const
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (recordPassOwner != nullptr)
        for (auto& t : recordPassOwner->targets)
            if (t->track == track)
                return t->livePeaks;
    return nullptr;
}

//==============================================================================
const ChannelMeter& AudioEngine::getInputMeter (int hardwareInput) const noexcept
{
    return inputMeters[(size_t) juce::jlimit (0, maxInputs - 1, hardwareInput)];
}

juce::StringArray AudioEngine::getInputChannelNames() const
{
    if (auto* device = deviceManager.getCurrentAudioDevice())
        return device->getInputChannelNames();
    return {};
}

juce::StringArray AudioEngine::getOutputChannelNames() const
{
    if (auto* device = deviceManager.getCurrentAudioDevice())
        return device->getOutputChannelNames();
    return {};
}

std::shared_ptr<const TrackRuntime> AudioEngine::getTrackRuntime (Uid track) const
{
    return runtimes.find (track);
}

AudioEngine::DeviceStatus AudioEngine::getDeviceStatus() const
{
    DeviceStatus s;
    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        s.open = device->isOpen();
        s.typeName = device->getTypeName();
        s.deviceName = device->getName();
        s.sampleRate = device->getCurrentSampleRate();
        s.bufferSize = device->getCurrentBufferSizeSamples();
        s.inputLatency = device->getInputLatencyInSamples();
        s.outputLatency = device->getOutputLatencyInSamples();
        s.xruns = device->getXRunCount();
    }
    s.engineOverloads = engineOverloads.load();
    s.sessionRateMismatch = rateMismatch.load();
    s.cpuLoad = deviceManager.getCpuUsage();

    if (session != nullptr)
    {
        double bytesPerSecond = 0;
        const int bitDepth = static_cast<int> (session->getState().getProperty (ids::recordBitDepth, 24));
        for (auto& t : session->getTracks())
            if (t.armed)
                bytesPerSecond += t.numChannels * (bitDepth == 32 ? 4 : 3) * session->getSampleRate();

        if (bytesPerSecond > 0)
        {
            auto folder = session->getFile() != juce::File() ? session->getAudioFolder() : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
            while (! folder.exists() && folder.getParentDirectory() != folder)
                folder = folder.getParentDirectory();
            s.recordSecondsAvailable = static_cast<double> (folder.getBytesFreeOnVolume()) / bytesPerSecond;
        }
    }
    return s;
}

void AudioEngine::reportError (const juce::String& message)
{
    if (onError)
        onError (message);
    else
        juce::Logger::writeToLog ("AudioEngine: " + message);
}

//==============================================================================
void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    const auto rate = device->getCurrentSampleRate();
    const auto block = device->getCurrentBufferSizeSamples();
    const auto capacity = juce::jmax (block, 1024) * 4;

    deviceSampleRate = rate;
    deviceInputLatency = device->getInputLatencyInSamples();
    deviceOutputLatency = device->getOutputLatencyInSamples();
    rateMismatch = sessionSampleRate.load() > 0 && rate != sessionSampleRate.load();

    mixer.prepare (juce::jmax (block, 512));
    mixBuffer.setSize (2, capacity, false, true, false);
    silence.assign ((size_t) capacity, 0.0f);
    masterLoudness.prepare (rate, 2);

    const auto active = device->getActiveInputChannels();
    const int numHardwareInputs = juce::jmin (maxInputs, device->getInputChannelNames().size());
    inputIndexForHardware.assign ((size_t) numHardwareInputs, -1);
    int index = 0;
    for (int h = 0; h < numHardwareInputs; ++h)
        if (active[h])
            inputIndexForHardware[(size_t) h] = index++;
    inputPointers.assign ((size_t) numHardwareInputs, nullptr);

    triggerAsyncUpdate(); // re-checks the session rate against the new device rate
    sendChangeMessage();
}

void AudioEngine::audioDeviceStopped()
{
    deviceSampleRate = 0;
}

void AudioEngine::audioDeviceError (const juce::String& errorMessage)
{
    juce::MessageManager::callAsync ([weak = juce::WeakReference<AudioEngine> (this), errorMessage]
    {
        if (auto* engine = weak.get())
            engine->reportError ("Audio device error: " + errorMessage);
    });
}

void AudioEngine::audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                                    float* const* outputChannelData, int numOutputChannels,
                                                    int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    juce::ScopedNoDenormals noDenormals;
    callbackCount.fetch_add (1);

    auto clearOutputs = [&]
    {
        for (int ch = 0; ch < numOutputChannels; ++ch)
            if (outputChannelData[ch] != nullptr)
                juce::FloatVectorOperations::clear (outputChannelData[ch], numSamples);
    };

    if (numSamples > mixBuffer.getNumSamples())
    {
        engineOverloads.fetch_add (1);
        clearOutputs();
        return;
    }

    // Inputs: map hardware channels and meter them.
    const auto sampleRate = deviceSampleRate.load();
    for (size_t h = 0; h < inputIndexForHardware.size(); ++h)
    {
        const int idx = inputIndexForHardware[h];
        const float* data = (idx >= 0 && idx < numInputChannels) ? inputChannelData[idx] : nullptr;
        inputPointers[h] = data;

        if (data != nullptr)
            inputMeters[h].process (data, numSamples, sampleRate);
    }

    const auto* graph = acquireGraph();

    if (auto loc = pendingLocate.exchange (-1); loc >= 0)
        position.store (loc);

    const auto st = state.load();
    const bool canRun = graph != nullptr && ! rateMismatch.load();
    const bool playing = st != TransportState::stopped && canRun;
    const bool recording = st == TransportState::recording && canRun;
    auto pos = position.load();

    if (graph != nullptr)
    {
        const InputView inputs { inputPointers.data(), static_cast<int> (inputPointers.size()) };
        Mixer::Options options;
        options.playing = playing;
        options.recording = recording;
        options.inputs = &inputs;
        options.updateMeters = true;

        const auto lStart = loopStart.load(), lEnd = loopEnd.load();
        const bool looping = playing && ! recording && loopEnabled.load() && lEnd > lStart && pos < lEnd && pos + numSamples > lEnd;

        if (looping)
        {
            const int first = static_cast<int> (lEnd - pos);
            mixer.render (*graph, pos, first, mixBuffer, options, 0);
            mixer.render (*graph, lStart, numSamples - first, mixBuffer, options, first);
        }
        else
        {
            mixer.render (*graph, pos, numSamples, mixBuffer, options, 0);
        }

        if (playing)
            pos = looping ? lStart + (numSamples - static_cast<int> (lEnd - pos)) : pos + numSamples;
    }
    else
    {
        mixBuffer.clear (0, 0, numSamples);
        mixBuffer.clear (1, 0, numSamples);
    }

    // Recording
    if (recording)
    {
        if (auto* pass = activeRecordPass.load())
        {
            if (pass->startPosition.load() < 0)
                pass->startPosition.store (position.load());

            for (auto& target : pass->targets)
            {
                const float* chans[2] = { silence.data(), silence.data() };
                for (int ch = 0; ch < target->numChannels; ++ch)
                {
                    const int h = target->firstInput + ch;
                    if (h >= 0 && h < static_cast<int> (inputPointers.size()) && inputPointers[(size_t) h] != nullptr)
                        chans[ch] = inputPointers[(size_t) h];
                }

                if (! target->writer->write (chans, numSamples))
                {
                    target->dropped.fetch_add (1);
                    engineOverloads.fetch_add (1);
                }
            }
            pass->samplesRecorded.fetch_add (numSamples);
        }
    }

    if (playing)
        position.store (pos);

    // Master metering and output
    masterMeters[0].process (mixBuffer.getReadPointer (0), numSamples, sampleRate);
    masterMeters[1].process (mixBuffer.getReadPointer (1), numSamples, sampleRate);
    const float* master[2] = { mixBuffer.getReadPointer (0), mixBuffer.getReadPointer (1) };
    masterLoudness.process (master, 2, numSamples);

    clearOutputs();
    for (int ch = 0; ch < juce::jmin (2, numOutputChannels); ++ch)
        if (outputChannelData[ch] != nullptr)
            juce::FloatVectorOperations::copy (outputChannelData[ch], mixBuffer.getReadPointer (ch), numSamples);
}

} // namespace fermata
