#pragma once

#include <map>
#include <memory>
#include <vector>

#include "Meters.h"
#include "Session.h"
#include "SourceManager.h"

namespace fermata
{

/** Per-track state that outlives individual render graphs: meters, read by the UI. */
struct TrackRuntime
{
    Uid uid = 0;
    std::array<ChannelMeter, 2> meters;
};

/** Owns one TrackRuntime per track uid so meters survive graph rebuilds. Message thread. */
class TrackRuntimeRegistry
{
public:
    std::shared_ptr<TrackRuntime> get (Uid track);
    std::shared_ptr<const TrackRuntime> find (Uid track) const;
    void retainOnly (const std::vector<Uid>& tracks);

private:
    std::map<Uid, std::shared_ptr<TrackRuntime>> runtimes;
};

//==============================================================================
/** One clip, flattened for the mixer. */
struct RenderClip
{
    const SourceReader* reader = nullptr;
    SampleTime start = 0, end = 0, offset = 0;
    float gain = 1.0f;
    SampleTime fadeIn = 0, fadeOut = 0;
    FadeCurve fadeInCurve = FadeCurve::equalPower, fadeOutCurve = FadeCurve::equalPower;
};

struct RenderTrack
{
    Uid uid = 0;
    int numChannels = 2;
    int input = 0;
    float gain = 1.0f;     ///< linear
    float pan = 0.0f;
    bool mute = false, solo = false, armed = false;
    MonitorMode monitor = MonitorMode::off;
    std::vector<RenderClip> clipsTopFirst; ///< the lane that plays, highest z-order first
    TrackRuntime* runtime = nullptr;
};

/**
    An immutable snapshot of everything the mixer needs, built on the message thread after each
    session change and handed to the audio thread. It keeps its readers and track runtimes alive.
*/
struct RenderGraph
{
    double sampleRate = 48000.0;
    float masterGain = 1.0f;
    bool anySolo = false;
    std::vector<RenderTrack> tracks;
    SampleTime contentEnd = 0;

    std::vector<std::shared_ptr<SourceReader>> readers;
    std::vector<std::shared_ptr<TrackRuntime>> runtimes;
};

/** Builds a graph from the session. Message thread (it reads the ValueTree). */
std::unique_ptr<RenderGraph> buildRenderGraph (const Session& session, SourceManager& sources, TrackRuntimeRegistry& runtimes);

//==============================================================================
/** Live input samples for monitoring, indexed by hardware input channel. */
struct InputView
{
    const float* const* channels = nullptr; ///< entries may be null for inactive inputs
    int numChannels = 0;

    const float* get (int hardwareChannel) const noexcept
    {
        return (hardwareChannel >= 0 && hardwareChannel < numChannels) ? channels[hardwareChannel] : nullptr;
    }
};

/**
    Mixes a RenderGraph into a stereo buffer. The same code runs live (AudioEngine) and offline
    (export), so an export always sounds like playback.

    Overlapping clips on a lane follow "top wins": a clip hides the clips under it, except within
    its fades, where the material underneath gets the complementary gain. A fade over an overlap is
    therefore a crossfade.

    render() is real-time safe after prepare().
*/
class Mixer
{
public:
    void prepare (int maxBlockSize);
    int getMaxBlockSize() const noexcept { return maxBlock; }

    struct Options
    {
        bool playing = true;          ///< false: clips are silent (monitoring only)
        bool recording = false;
        const InputView* inputs = nullptr;
        bool updateMeters = false;
    };

    /** Clears out[outOffset, outOffset + numSamples) (2 channels) and mixes the timeline range
        [position, position + numSamples) into it. Monitoring inputs are read at the same offsets.
        numSamples may exceed the prepared block size; it is processed in chunks. */
    void render (const RenderGraph& graph, SampleTime position, int numSamples,
                 juce::AudioBuffer<float>& out, const Options& options, int outOffset = 0) noexcept;

private:
    void renderChunk (const RenderGraph&, SampleTime position, int numSamples,
                      juce::AudioBuffer<float>& out, int outOffset, const Options&) noexcept;
    void renderTrackClips (const RenderTrack&, SampleTime position, int numSamples) noexcept;

    struct GainState { Uid uid = 0; float left = 0.0f, right = 0.0f; bool used = false; };
    GainState& gainStateFor (Uid uid) noexcept;

    int maxBlock = 0;
    juce::AudioBuffer<float> trackBuffer, clipBuffer;
    std::vector<float> remaining, presence, complement;
    std::vector<GainState> gainStates;
};

} // namespace fermata
