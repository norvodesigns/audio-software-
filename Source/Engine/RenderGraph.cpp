#include "RenderGraph.h"

namespace fermata
{

//==============================================================================
std::shared_ptr<TrackRuntime> TrackRuntimeRegistry::get (Uid track)
{
    auto& r = runtimes[track];
    if (r == nullptr)
    {
        r = std::make_shared<TrackRuntime>();
        r->uid = track;
    }
    return r;
}

std::shared_ptr<const TrackRuntime> TrackRuntimeRegistry::find (Uid track) const
{
    if (auto it = runtimes.find (track); it != runtimes.end())
        return it->second;
    return nullptr;
}

void TrackRuntimeRegistry::retainOnly (const std::vector<Uid>& tracks)
{
    for (auto it = runtimes.begin(); it != runtimes.end();)
    {
        if (std::find (tracks.begin(), tracks.end(), it->first) == tracks.end())
            it = runtimes.erase (it);
        else
            ++it;
    }
}

//==============================================================================
std::unique_ptr<RenderGraph> buildRenderGraph (const Session& session, SourceManager& sources, TrackRuntimeRegistry& registry)
{
    auto graph = std::make_unique<RenderGraph>();
    graph->sampleRate = session.getSampleRate();
    graph->masterGain = juce::Decibels::decibelsToGain (static_cast<float> (session.getState().getProperty (ids::masterGainDb, 0.0)), -144.0f);
    graph->contentEnd = session.getContentEnd();

    std::vector<Uid> trackUids;

    for (auto trackTree : session.getTracksTree())
    {
        const auto td = TrackData::fromTree (trackTree);
        trackUids.push_back (td.uid);

        RenderTrack rt;
        rt.uid = td.uid;
        rt.numChannels = td.numChannels;
        rt.input = td.input;
        rt.gain = juce::Decibels::decibelsToGain (td.gainDb, -144.0f);
        rt.pan = td.pan;
        rt.mute = td.mute;
        rt.solo = td.solo;
        rt.armed = td.armed;
        rt.monitor = td.monitor;

        auto runtime = registry.get (td.uid);
        rt.runtime = runtime.get();
        graph->runtimes.push_back (runtime);

        const int playLane = td.auditionLane >= 1 ? td.auditionLane : compLane;

        for (int i = trackTree.getNumChildren(); --i >= 0;)
        {
            const auto clipTree = trackTree.getChild (i);
            if (! clipTree.hasType (ids::CLIP))
                continue;

            const auto cd = ClipData::fromTree (clipTree);
            if (cd.lane != playLane || cd.muted || cd.length <= 0)
                continue;

            // Processed audio replaces the original once its render matches the current edits
            // (until a re-render lands, the previous stage plays): pitch correction (which is
            // applied over the repairs), else the repairs alone, else the original. While
            // comparing with the original, repairs are left out (and pitch uses its render of
            // the unrepaired audio).
            auto sourceUid = cd.source;
            if (const auto pitch = session.getPitchState (cd.source);
                pitch.enabled && pitch.renderIsCurrent() && sources.getReader (pitch.renderedSource) != nullptr)
            {
                sourceUid = pitch.renderedSource;
            }
            else if (const auto repair = session.getRepairState (cd.source);
                     ! session.isComparingOriginal() && repair.renderIsCurrent()
                     && sources.getReader (repair.renderedSource) != nullptr)
            {
                sourceUid = repair.renderedSource;
            }

            auto reader = sources.getReader (sourceUid);
            if (reader == nullptr)
                continue; // offline: the UI shows it as missing

            RenderClip rc;
            rc.reader = reader.get();
            rc.start = cd.start;
            rc.end = cd.end();
            rc.offset = cd.offset;
            rc.gain = juce::Decibels::decibelsToGain (cd.gainDb, -144.0f);
            rc.fadeIn = cd.fadeIn;
            rc.fadeOut = cd.fadeOut;
            rc.fadeInCurve = cd.fadeInCurve;
            rc.fadeOutCurve = cd.fadeOutCurve;
            rt.clipsTopFirst.push_back (rc);

            if (std::find (graph->readers.begin(), graph->readers.end(), reader) == graph->readers.end())
                graph->readers.push_back (reader);
        }

        graph->anySolo = graph->anySolo || td.solo;
        graph->tracks.push_back (std::move (rt));
    }

    registry.retainOnly (trackUids);
    return graph;
}

//==============================================================================
void Mixer::prepare (int maxBlockSize)
{
    maxBlock = juce::jmax (64, maxBlockSize);
    trackBuffer.setSize (2, maxBlock, false, true, false);
    clipBuffer.setSize (2, maxBlock, false, true, false);
    remaining.assign ((size_t) maxBlock, 1.0f);
    presence.assign ((size_t) maxBlock, 1.0f);
    complement.assign ((size_t) maxBlock, 0.0f);
    gainStates.assign (1024, {});
}

Mixer::GainState& Mixer::gainStateFor (Uid uid) noexcept
{
    for (auto& g : gainStates)
        if (g.used && g.uid == uid)
            return g;

    for (auto& g : gainStates)
        if (! g.used)
        {
            g.used = true;
            g.uid = uid;
            g.left = g.right = -1.0f; // "no previous value": the first block jumps straight to the target
            return g;
        }

    // Table full (over 1024 tracks seen in this session): reuse the first slot.
    gainStates.front() = { uid, -1.0f, -1.0f, true };
    return gainStates.front();
}

void Mixer::render (const RenderGraph& graph, SampleTime position, int numSamples,
                    juce::AudioBuffer<float>& out, const Options& options, int outOffset) noexcept
{
    jassert (maxBlock > 0 && out.getNumChannels() >= 2 && out.getNumSamples() >= outOffset + numSamples);

    out.clear (0, outOffset, numSamples);
    out.clear (1, outOffset, numSamples);

    int done = 0;
    while (done < numSamples)
    {
        const int n = juce::jmin (maxBlock, numSamples - done);
        renderChunk (graph, position + done, n, out, outOffset + done, options);
        done += n;
    }
}

void Mixer::renderTrackClips (const RenderTrack& track, SampleTime position, int numSamples) noexcept
{
    std::fill (remaining.begin(), remaining.begin() + numSamples, 1.0f);
    const auto blockEnd = position + numSamples;
    float* clipChannels[2] = { clipBuffer.getWritePointer (0), clipBuffer.getWritePointer (1) };
    float* trackChannels[2] = { trackBuffer.getWritePointer (0), trackBuffer.getWritePointer (1) };

    for (const auto& clip : track.clipsTopFirst)
    {
        const auto a = juce::jmax (position, clip.start);
        const auto b = juce::jmin (blockEnd, clip.end);
        if (b <= a)
            continue;

        const int i0 = static_cast<int> (a - position);
        const int len = static_cast<int> (b - a);

        // Fully hidden by clips above it? Then skip the disk read entirely.
        bool visible = false;
        for (int i = i0; i < i0 + len && ! visible; ++i)
            visible = remaining[(size_t) i] > 0.0f;
        if (! visible)
            continue;

        const int readerChannels = juce::jmin (2, clip.reader->getNumChannels());
        clip.reader->read (clipChannels, readerChannels, clip.offset + (a - clip.start), len);

        if (track.numChannels == 2 && readerChannels == 1)
            juce::FloatVectorOperations::copy (clipChannels[1], clipChannels[0], len);
        else if (track.numChannels == 1 && readerChannels == 2)
        {
            juce::FloatVectorOperations::add (clipChannels[0], clipChannels[1], len);
            juce::FloatVectorOperations::multiply (clipChannels[0], 0.5f, len);
        }

        const bool fadeInHere = clip.fadeIn > 0 && a < clip.start + clip.fadeIn;
        const bool fadeOutHere = clip.fadeOut > 0 && b > clip.end - clip.fadeOut;

        if (! fadeInHere && ! fadeOutHere)
        {
            for (int ch = 0; ch < track.numChannels; ++ch)
            {
                auto* dst = trackChannels[ch] + i0;
                const auto* src = clipChannels[ch];
                for (int k = 0; k < len; ++k)
                    dst[k] += src[k] * clip.gain * remaining[(size_t) (i0 + k)];
            }
            std::fill (remaining.begin() + i0, remaining.begin() + i0 + len, 0.0f);
            continue;
        }

        for (int k = 0; k < len; ++k)
        {
            const auto t = a + k;
            float p = 1.0f;
            bool powerLaw = false;

            if (t < clip.start + clip.fadeIn)
            {
                p *= fadeInGain (clip.fadeInCurve, static_cast<float> ((static_cast<double> (t - clip.start) + 0.5) / static_cast<double> (clip.fadeIn)));
                powerLaw = powerLaw || isPowerComplementary (clip.fadeInCurve);
            }
            if (t >= clip.end - clip.fadeOut)
            {
                p *= fadeInGain (clip.fadeOutCurve, static_cast<float> ((static_cast<double> (clip.end - t) - 0.5) / static_cast<double> (clip.fadeOut)));
                powerLaw = powerLaw || isPowerComplementary (clip.fadeOutCurve);
            }

            presence[(size_t) k] = p;
            complement[(size_t) k] = complementGain (p, powerLaw);
        }

        for (int ch = 0; ch < track.numChannels; ++ch)
        {
            auto* dst = trackChannels[ch] + i0;
            const auto* src = clipChannels[ch];
            for (int k = 0; k < len; ++k)
                dst[k] += src[k] * clip.gain * presence[(size_t) k] * remaining[(size_t) (i0 + k)];
        }

        for (int k = 0; k < len; ++k)
            remaining[(size_t) (i0 + k)] *= complement[(size_t) k];
    }
}

void Mixer::renderChunk (const RenderGraph& graph, SampleTime position, int numSamples,
                         juce::AudioBuffer<float>& out, int outOffset, const Options& options) noexcept
{
    for (const auto& track : graph.tracks)
    {
        trackBuffer.clear (0, 0, numSamples);
        trackBuffer.clear (1, 0, numSamples);

        const bool recordingOverThis = track.armed && options.recording;

        if (options.playing && ! recordingOverThis)
            renderTrackClips (track, position, numSamples);

        // Software input monitoring: "on" always listens; "auto" listens on armed tracks while
        // stopped or recording (and plays the clips back otherwise).
        if (options.inputs != nullptr)
        {
            const bool monitorNow = track.monitor == MonitorMode::on
                                 || (track.monitor == MonitorMode::autoMode && track.armed && (! options.playing || options.recording));
            if (monitorNow)
                for (int ch = 0; ch < track.numChannels; ++ch)
                    if (const auto* in = options.inputs->get (track.input + ch))
                        trackBuffer.addFrom (ch, 0, in + outOffset, numSamples);
        }

        // Gain and pan (constant-power pan for mono tracks, balance for stereo), ramped per chunk.
        const bool audible = ! track.mute && (! graph.anySolo || track.solo);
        float targetL = 0.0f, targetR = 0.0f;

        if (audible)
        {
            if (track.numChannels == 1)
            {
                const float theta = (track.pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
                targetL = track.gain * std::cos (theta);
                targetR = track.gain * std::sin (theta);
            }
            else
            {
                targetL = track.gain * juce::jmin (1.0f, 1.0f - track.pan);
                targetR = track.gain * juce::jmin (1.0f, 1.0f + track.pan);
            }
        }

        auto& gs = gainStateFor (track.uid);
        const float startL = gs.left < 0.0f ? targetL : gs.left;
        const float startR = gs.right < 0.0f ? targetR : gs.right;
        gs.left = targetL;
        gs.right = targetR;

        if (track.numChannels == 1)
            trackBuffer.copyFrom (1, 0, trackBuffer, 0, 0, numSamples);

        trackBuffer.applyGainRamp (0, 0, numSamples, startL, targetL);
        trackBuffer.applyGainRamp (1, 0, numSamples, startR, targetR);

        if (options.updateMeters && track.runtime != nullptr)
        {
            track.runtime->meters[0].process (trackBuffer.getReadPointer (0), numSamples, graph.sampleRate);
            track.runtime->meters[1].process (trackBuffer.getReadPointer (1), numSamples, graph.sampleRate);
        }

        out.addFrom (0, outOffset, trackBuffer, 0, 0, numSamples);
        out.addFrom (1, outOffset, trackBuffer, 1, 0, numSamples);
    }

    if (graph.masterGain != 1.0f)
    {
        out.applyGain (0, outOffset, numSamples, graph.masterGain);
        out.applyGain (1, outOffset, numSamples, graph.masterGain);
    }
}

} // namespace fermata
