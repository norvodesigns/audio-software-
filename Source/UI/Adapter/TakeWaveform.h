#pragma once

// Private to the adapter: shared by WorkspaceShellModel.cpp and WorkspaceShellModelComp.cpp.

#include "WorkspaceShellModel.h"

namespace fermata::ui
{

namespace adapter_detail
{
inline bool sameClips (const std::vector<ClipData>& a, const std::vector<ClipData>& b)
{
    if (a.size() != b.size())
        return false;

    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].uid != b[i].uid || a[i].source != b[i].source || a[i].start != b[i].start
             || a[i].offset != b[i].offset || a[i].length != b[i].length)
            return false;

    return true;
}
}

//==============================================================================
/** A finished take on the shared timeline: silence outside its clips, peaks from the
    WaveformCache inside them. */
class WorkspaceShellModel::TakeWaveform : public WaveformSource
{
public:
    explicit TakeWaveform (const WorkspaceShellModel& m) : owner (m) {}

    void set (std::vector<ClipData> newClips, int channels)
    {
        if (! adapter_detail::sameClips (clips, newClips) || channels != numChannels)
        {
            clips = std::move (newClips);
            numChannels = juce::jmax (1, channels);
            ++version;
        }
    }

    juce::int64 getLengthInSamples() const override { return owner.getTimelineLengthSamples(); }
    double getSampleRate() const override           { return owner.sampleRate(); }
    int getNumChannels() const override             { return numChannels; }
    juce::uint32 getVersion() const override        { return version + owner.waveformVersion; }

    void getBins (int channel, juce::int64 startSample, int numBins, double samplesPerBin,
                  std::vector<Bin>& out) const override
    {
        out.assign ((size_t) juce::jmax (0, numBins), {});

        if (samplesPerBin <= 0.0 || numBins <= 0)
            return;

        for (const auto& clip : clips)
        {
            const auto first = juce::jmax (0, (int) std::ceil ((double) (clip.start - startSample) / samplesPerBin));
            const auto last  = juce::jmin (numBins, (int) std::floor ((double) (clip.end() - startSample) / samplesPerBin));
            const auto count = last - first;

            if (count <= 0)
                continue;

            scratch.resize ((size_t) count);
            const auto timelineStart = (double) startSample + first * samplesPerBin;
            const auto sourceStart = clip.offset + (SampleTime) std::llround (timelineStart - (double) clip.start);

            if (! owner.workspace.getWaveforms().getBins (clip.source, juce::jmin (channel, numChannels - 1),
                                                          sourceStart, samplesPerBin, count, scratch.data()))
                continue;   // still building; the cache broadcasts when it's ready

            for (int i = 0; i < count; ++i)
                out[(size_t) (first + i)] = { scratch[(size_t) i].min, scratch[(size_t) i].max, scratch[(size_t) i].rms };
        }
    }

private:
    const WorkspaceShellModel& owner;
    std::vector<ClipData> clips;
    int numChannels = 1;
    juce::uint32 version = 0;
    mutable std::vector<PeakBin> scratch;
};

} // namespace fermata::ui
