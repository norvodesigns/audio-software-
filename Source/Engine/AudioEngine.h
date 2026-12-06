#pragma once

#include <atomic>
#include <memory>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>

#include "EditOps.h"
#include "Meters.h"
#include "RenderGraph.h"
#include "WaveformCache.h"

namespace fermata
{

/**
    Plays, records and meters a Session through the audio device.

    Threads:
      - Message thread: every public function, unless noted. Session changes are picked up
        automatically (the engine listens to the session's ValueTree) and swapped into the
        audio thread as an immutable RenderGraph.
      - Audio thread: never locks, allocates or waits on disk. Reads memory-mapped audio that
        the prefetch thread pages in ahead of the playhead.
      - Disk thread: recorded audio streams to WAV through a lock-free FIFO.

    Recording: every pass creates one WAV per armed track, a new take number, a clip on a take
    lane (every take is kept) and a copy on the comp lane. Clips are shifted earlier by the
    device's round-trip latency so overdubs line up. WAV headers are rewritten every few seconds,
    so a crash loses at most that much audio.
*/
class AudioEngine : public juce::AudioIODeviceCallback,
                    public juce::ChangeBroadcaster, // transport state changes
                    private juce::ValueTree::Listener,
                    private juce::AsyncUpdater,
                    private juce::Timer
{
public:
    AudioEngine (juce::AudioDeviceManager& deviceManager, SourceManager& sources);
    ~AudioEngine() override;

    /** Attaches a session (or detaches with nullptr). Stops the transport. */
    void setSession (Session* session, EditOps* ops);

    /** Applies pending session edits to the audio thread now instead of on the next message-loop
        pass. play() and record() do this automatically. */
    void syncWithSession() { handleUpdateNowIfNeeded(); }

    //==============================================================================
    enum class TransportState { stopped, playing, recording };

    TransportState getTransportState() const noexcept { return state.load(); }
    bool isPlaying() const noexcept   { return state.load() != TransportState::stopped; }
    bool isRecording() const noexcept { return state.load() == TransportState::recording; }

    juce::Result play();
    void stop();
    void togglePlayStop();

    /** Starts recording on all armed tracks from the current position. */
    juce::Result record();

    /** Checks everything record() needs except a saved session: an open device at the session's
        rate and at least one armed track. */
    juce::Result canRecord();

    /** Current playhead (audio thread updates it; safe from any thread). */
    SampleTime getPosition() const noexcept { return position.load (std::memory_order_relaxed); }
    void setPosition (SampleTime newPosition);

    void setLoop (bool enabled, SampleTime start, SampleTime end);
    bool isLoopEnabled() const noexcept  { return loopEnabled.load(); }
    SampleTime getLoopStart() const noexcept { return loopStart.load(); }
    SampleTime getLoopEnd() const noexcept   { return loopEnd.load(); }

    /** Extra offset added to recorded clips on top of the driver-reported latency
        (from a loopback calibration). Positive moves recordings earlier. */
    void setLatencyAdjustment (int samples) noexcept { latencyAdjustment.store (samples); }
    int getLatencyAdjustment() const noexcept        { return latencyAdjustment.load(); }

    //==============================================================================
    // Metering (values are written by the audio thread; read from any thread)
    static constexpr int maxInputs = 64;

    /** Meter for a hardware input channel (0-based), whether or not a track uses it. */
    const ChannelMeter& getInputMeter (int hardwareInput) const noexcept;

    /** Names the driver gives the inputs, e.g. "Analogue 1" on a Scarlett. */
    juce::StringArray getInputChannelNames() const;
    juce::StringArray getOutputChannelNames() const;

    /** Post-fader meters of a track (nullptr if no such track). */
    std::shared_ptr<const TrackRuntime> getTrackRuntime (Uid track) const;

    const ChannelMeter& getMasterMeter (int channel) const noexcept { return masterMeters[(size_t) juce::jlimit (0, 1, channel)]; }
    LoudnessReadings getMasterLoudness() const noexcept { return masterLoudness.getReadings(); }
    void resetMasterLoudness() noexcept { masterLoudness.requestReset(); }

    struct DeviceStatus
    {
        bool open = false;
        juce::String typeName, deviceName;
        double sampleRate = 0;
        int bufferSize = 0;
        int inputLatency = 0, outputLatency = 0;   ///< samples, as reported by the driver
        int xruns = 0;                             ///< dropouts reported by the driver (-1 if unknown)
        int engineOverloads = 0;                   ///< callbacks where recording could not keep up
        bool sessionRateMismatch = false;          ///< device rate differs from the session's
        double cpuLoad = 0;                        ///< 0..1
        double recordSecondsAvailable = -1;        ///< disk space for armed tracks at the session rate (-1: unknown)
    };
    DeviceStatus getDeviceStatus() const;

    //==============================================================================
    struct RecordingStatus
    {
        bool active = false;
        int take = 0;
        SampleTime startPosition = 0;
        SampleTime samplesRecorded = 0;
        int droppedBlocks = 0;
    };
    RecordingStatus getRecordingStatus() const noexcept;

    /** Live peaks of the take being recorded on a track (nullptr when not recording it).
        Bin 0 starts at getRecordingStatus().startPosition on the timeline (before latency shift). */
    std::shared_ptr<const LivePeaks> getLivePeaks (Uid track) const;

    //==============================================================================
    /** Called on the message thread. */
    std::function<void (const juce::String& message)> onError;
    std::function<void (int take, const juce::Array<Uid>& newClips)> onTakeRecorded;

    //==============================================================================
    // AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;
    void audioDeviceError (const juce::String& errorMessage) override;

private:
    struct RecordTarget;
    struct RecordPass;
    class Prefetcher;

    // ValueTree::Listener
    // UI state (zoom, take notes...) never affects audio, so it doesn't trigger a graph rebuild.
    static bool isUiState (const juce::ValueTree& t)
    {
        for (auto p = t; p.isValid(); p = p.getParent())
            if (p.hasType (ids::UI_STATE))
                return true;
        return false;
    }
    void valueTreePropertyChanged (juce::ValueTree& t, const juce::Identifier&) override { if (! isUiState (t)) triggerAsyncUpdate(); }
    void valueTreeChildAdded (juce::ValueTree& p, juce::ValueTree& c) override           { if (! isUiState (p) && ! c.hasType (ids::UI_STATE)) triggerAsyncUpdate(); }
    void valueTreeChildRemoved (juce::ValueTree& p, juce::ValueTree& c, int) override    { if (! isUiState (p) && ! c.hasType (ids::UI_STATE)) triggerAsyncUpdate(); }
    void valueTreeChildOrderChanged (juce::ValueTree& p, int, int) override              { if (! isUiState (p)) triggerAsyncUpdate(); }
    void valueTreeRedirected (juce::ValueTree&) override                                   { triggerAsyncUpdate(); }

    void handleAsyncUpdate() override;   // rebuilds and publishes the render graph
    void timerCallback() override;       // frees retired graphs

    void publishGraph (std::unique_ptr<RenderGraph>);
    void collectGarbage();
    const RenderGraph* acquireGraph() noexcept;
    void finishRecording();
    void waitForAudioCallbacks (int count);
    void reportError (const juce::String&);

    juce::AudioDeviceManager& deviceManager;
    SourceManager& sources;
    Session* session = nullptr;
    EditOps* editOps = nullptr;
    TrackRuntimeRegistry runtimes;

    // Graph hand-over (hazard pointer): the audio thread publishes which graph it is using.
    std::vector<std::shared_ptr<RenderGraph>> graphs;  // message thread; every graph the audio thread may still see
    std::atomic<RenderGraph*> currentGraph { nullptr };
    std::atomic<RenderGraph*> graphInUse { nullptr };
    std::shared_ptr<const RenderGraph> prefetchGraph;   // guarded by prefetchLock
    juce::CriticalSection prefetchLock;
    std::unique_ptr<Prefetcher> prefetcher;

    // Transport
    std::atomic<TransportState> state { TransportState::stopped };
    std::atomic<SampleTime> position { 0 };
    std::atomic<SampleTime> pendingLocate { -1 };
    std::atomic<bool> loopEnabled { false };
    std::atomic<SampleTime> loopStart { 0 }, loopEnd { 0 };
    std::atomic<int> latencyAdjustment { 0 };
    std::atomic<juce::uint64> callbackCount { 0 };

    // Device
    std::atomic<double> deviceSampleRate { 0 };
    std::atomic<int> deviceInputLatency { 0 }, deviceOutputLatency { 0 };
    std::atomic<bool> rateMismatch { false };
    std::atomic<double> sessionSampleRate { 0 };
    std::atomic<int> engineOverloads { 0 };
    std::vector<int> inputIndexForHardware;      // hardware input -> index in callback's array (-1 inactive)
    std::vector<const float*> inputPointers;     // per hardware input, rebuilt each callback
    std::vector<float> silence;
    juce::AudioBuffer<float> mixBuffer;
    Mixer mixer;

    // Meters
    std::array<ChannelMeter, maxInputs> inputMeters;
    std::array<ChannelMeter, 2> masterMeters;
    LoudnessMeter masterLoudness;

    // Recording
    juce::TimeSliceThread diskThread { "Fermata disk writer" };
    std::unique_ptr<RecordPass> recordPassOwner;           // message thread
    std::atomic<RecordPass*> activeRecordPass { nullptr }; // audio thread reads

    JUCE_DECLARE_WEAK_REFERENCEABLE (AudioEngine)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};

} // namespace fermata
