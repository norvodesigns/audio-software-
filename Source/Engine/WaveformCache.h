#pragma once

#include <atomic>
#include <map>
#include <memory>

#include <juce_audio_formats/juce_audio_formats.h>

#include "Session.h"
#include "SourceManager.h"

namespace fermata
{

/** Summary of a run of samples: the waveform view draws min..max as the outline and
    +/- rms as the inner body. Values are linear, -1..1 (may exceed 1 for float files). */
struct PeakBin
{
    float min = 0.0f, max = 0.0f, rms = 0.0f;
};

/**
    Multi-resolution peak data for one audio file: min, max and RMS per bin at 256, 1024,
    4096, 16384 and 65536 samples per bin, per channel.

    Built once per file on a background thread and cached next to the session
    (<Project>/Peaks/<file>.fpk), so reopening a project draws instantly.
*/
class PeakPyramid
{
public:
    static constexpr int baseSamplesPerBin = 256;
    static constexpr int levelFactor = 4;
    static constexpr int numLevels = 5;

    /** Builds from a reader. `progress` (0..1) and `shouldCancel` may be null. Returns nullptr if cancelled. */
    static std::unique_ptr<PeakPyramid> build (const SourceReader& reader,
                                               std::atomic<float>* progress = nullptr,
                                               const std::atomic<bool>* shouldCancel = nullptr);

    static std::unique_ptr<PeakPyramid> loadFrom (const juce::File& cacheFile, const juce::File& audioFile);
    bool saveTo (const juce::File& cacheFile, const juce::File& audioFile) const;

    int getNumChannels() const noexcept    { return numChannels; }
    SampleTime getLength() const noexcept  { return length; }

    /** Fills `out` with numBins bins of `samplesPerBin` samples each, starting at startSample.
        samplesPerBin should be >= baseSamplesPerBin; finer zoom levels read the audio instead. */
    void getBins (int channel, SampleTime startSample, double samplesPerBin, int numBins, PeakBin* out) const;

    /** Compact storage: 6 bytes per bin (about 21 MB per hour of 96 kHz stereo, all levels). */
    struct StoredBin
    {
        juce::int16 min = 0, max = 0;
        juce::uint16 rms = 0;
    };

private:
    static StoredBin pack (const PeakBin&) noexcept;
    static PeakBin unpack (const StoredBin&) noexcept;

    int numChannels = 0;
    SampleTime length = 0;
    // levels[level][channel] -> bins
    std::vector<std::vector<std::vector<StoredBin>>> levels;
};

/**
    Waveform data for the UI. Message thread API; building happens on background threads.

    getBins() returns false while a file's peaks are still being built; listen for changes
    (it's a ChangeBroadcaster) and repaint when they arrive.
*/
class WaveformCache : public juce::ChangeBroadcaster
{
public:
    explicit WaveformCache (SourceManager& sources);
    ~WaveformCache() override;

    void setSession (const Session* session);

    /** Fills `out` with numBins bins for a source. For samplesPerBin below 256 it reads the audio
        directly (sample-level zoom). Returns false if the data isn't ready yet. */
    bool getBins (Uid source, int channel, SampleTime startSample, double samplesPerBin, int numBins, PeakBin* out);

    /** True once a source's peaks are available. Starts building them if needed. */
    bool isReady (Uid source);

    /** Drops cached peaks for a source (e.g. after its file was re-rendered). */
    void invalidate (Uid source);

private:
    struct Entry
    {
        std::shared_ptr<PeakPyramid> pyramid;
        bool building = false;
        juce::String path;
    };

    void startBuild (Uid source, const juce::String& path);

    SourceManager& sources;
    const Session* session = nullptr;
    std::map<Uid, Entry> entries;
    juce::ThreadPool pool { juce::ThreadPoolOptions{}.withThreadName ("Peaks").withNumberOfThreads (2) };
    std::shared_ptr<std::atomic<bool>> cancelled = std::make_shared<std::atomic<bool>> (false);
    juce::AudioBuffer<float> scratch;
};

//==============================================================================
/**
    Peaks of a take while it is being recorded, at 256 samples per bin, appended by the disk
    writer thread and read by the UI thread without locks.
*/
class LivePeaks : public juce::AudioFormatWriter::ThreadedWriter::IncomingDataReceiver
{
public:
    explicit LivePeaks (int numChannels);
    ~LivePeaks() override;

    static constexpr int samplesPerBin = PeakPyramid::baseSamplesPerBin;

    int getNumChannels() const noexcept { return numChannels; }
    int getNumBins() const noexcept     { return published.load (std::memory_order_acquire); }

    /** Copies bins [firstBin, firstBin + count) of a channel (clamped to what exists). Returns the number copied. */
    int read (int channel, int firstBin, int count, PeakBin* out) const noexcept;

    // IncomingDataReceiver (writer thread)
    void reset (int numChannels, double sampleRate, juce::int64 totalSamplesInSource) override;
    void addBlock (juce::int64 sampleNumberInSource, const juce::AudioBuffer<float>& newData,
                   int startOffsetInBuffer, int numSamples) override;

private:
    static constexpr int chunkBins = 1 << 16;
    static constexpr int maxChunks = 4096; // ~268M bins: far beyond any session length

    PeakBin* binAt (int channel, int bin) const noexcept;

    int numChannels;
    std::vector<std::unique_ptr<std::atomic<PeakBin*>[]>> chunks; // [channel][chunk]
    std::atomic<int> published { 0 };

    // writer-thread accumulation
    std::vector<PeakBin> pending;
    std::vector<double> pendingSquares;
    int pendingCount = 0;
};

} // namespace fermata
