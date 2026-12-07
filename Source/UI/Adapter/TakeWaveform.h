#pragma once

// Private to the adapter: shared by WorkspaceShellModel.cpp and WorkspaceShellModelComp.cpp.

#include "WorkspaceShellModel.h"

#include <algorithm>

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

/** A stretch of a lane where one clip is on top (clips in z-order, top last). */
struct Piece
{
    SampleTime start, end;
    size_t clip;   // index into the clips given
};

/** What you hear from a lane: the topmost unmuted clip at each moment, merged into pieces. */
inline std::vector<Piece> topmostPieces (const std::vector<ClipData>& clips)
{
    std::vector<SampleTime> edges;
    for (const auto& c : clips)
    {
        edges.push_back (c.start);
        edges.push_back (c.end());
    }

    std::sort (edges.begin(), edges.end());
    edges.erase (std::unique (edges.begin(), edges.end()), edges.end());

    std::vector<Piece> pieces;

    for (size_t i = 0; i + 1 < edges.size(); ++i)
    {
        const auto a = edges[i], b = edges[i + 1];

        for (size_t j = clips.size(); j-- > 0;)
        {
            if (clips[j].start <= a && clips[j].end() >= b)
            {
                if (! pieces.empty() && pieces.back().clip == j && pieces.back().end == a)
                    pieces.back().end = b;
                else
                    pieces.push_back ({ a, b, j });

                break;
            }
        }
    }

    return pieces;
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

//==============================================================================
/** A comp lane as heard: clips in z-order with their gains and fades, the upper clip's fade
    letting the one beneath show through, as the mixer does. Peaks come from the WaveformCache,
    so this is a drawing (fades are applied per bin), not a render. */
class WorkspaceShellModel::HeardWaveform : public WaveformSource
{
public:
    explicit HeardWaveform (const WorkspaceShellModel& m) : owner (m) {}

    /** `newClips` in z-order, top last. */
    void set (std::vector<ClipData> newClips, int channels)
    {
        auto same = clips.size() == newClips.size() && channels == numChannels;

        for (size_t i = 0; same && i < clips.size(); ++i)
        {
            const auto& a = clips[i];
            const auto& b = newClips[i];
            same = a.uid == b.uid && a.source == b.source && a.start == b.start && a.offset == b.offset
                && a.length == b.length && juce::exactlyEqual (a.gainDb, b.gainDb) && a.fadeIn == b.fadeIn
                && a.fadeOut == b.fadeOut && a.fadeInCurve == b.fadeInCurve && a.fadeOutCurve == b.fadeOutCurve;
        }

        if (! same)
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

        remaining.assign ((size_t) numBins, 1.0f);

        for (auto it = clips.rbegin(); it != clips.rend(); ++it)   // top first
        {
            const auto& clip = *it;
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

            const auto gain = juce::Decibels::decibelsToGain (clip.gainDb, -144.0f);

            for (int i = 0; i < count; ++i)
            {
                const auto t = (SampleTime) (timelineStart + (i + 0.5) * samplesPerBin);
                float presence = 1.0f;
                bool powerLaw = false;

                if (clip.fadeIn > 0 && t < clip.start + clip.fadeIn)
                {
                    presence *= fadeInGain (clip.fadeInCurve, (float) ((double) (t - clip.start) / (double) clip.fadeIn));
                    powerLaw = powerLaw || isPowerComplementary (clip.fadeInCurve);
                }

                if (clip.fadeOut > 0 && t >= clip.end() - clip.fadeOut)
                {
                    presence *= fadeInGain (clip.fadeOutCurve, (float) ((double) (clip.end() - t) / (double) clip.fadeOut));
                    powerLaw = powerLaw || isPowerComplementary (clip.fadeOutCurve);
                }

                auto& r = remaining[(size_t) (first + i)];
                const auto w = gain * presence * r;
                auto& o = out[(size_t) (first + i)];
                const auto& b = scratch[(size_t) i];
                o.min += b.min * w;
                o.max += b.max * w;
                o.rms += b.rms * w;
                r *= complementGain (presence, powerLaw);
            }
        }
    }

private:
    const WorkspaceShellModel& owner;
    std::vector<ClipData> clips;
    int numChannels = 1;
    juce::uint32 version = 0;
    mutable std::vector<PeakBin> scratch;
    mutable std::vector<float> remaining;
};

} // namespace fermata::ui
