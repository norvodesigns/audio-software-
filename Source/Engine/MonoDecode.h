#pragma once

#include <atomic>
#include <vector>

#include "SourceManager.h"

namespace fermata
{

/**
    Decodes a whole source into the average of its channels (how pitchcore and practicecore mix
    a take before analysing it). Runs on a background thread. Returns false if `cancel` is set.
    `progress` moves from `from` to `to`.
*/
inline bool decodeMonoAverage (const SourceReader& reader, int numChannels, SampleTime length, std::vector<float>& mono,
                               const std::atomic<bool>* cancel = nullptr, std::atomic<float>* progress = nullptr,
                               float from = 0.0f, float to = 1.0f)
{
    constexpr int chunk = 1 << 16;
    mono.assign ((size_t) juce::jmax<SampleTime> (0, length), 0.0f);
    juce::AudioBuffer<float> block (juce::jmax (1, numChannels), chunk);
    const float g = 1.0f / static_cast<float> (juce::jmax (1, numChannels));

    for (SampleTime pos = 0; pos < length; pos += chunk)
    {
        if (cancel != nullptr && cancel->load())
            return false;

        const int n = static_cast<int> (juce::jmin<SampleTime> (chunk, length - pos));
        reader.read (block.getArrayOfWritePointers(), block.getNumChannels(), pos, n);
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto* src = block.getReadPointer (ch);
            for (int i = 0; i < n; ++i)
                mono[(size_t) (pos + i)] += src[i] * g;
        }
        if (progress != nullptr)
            progress->store (from + (to - from) * static_cast<float> (pos + n) / static_cast<float> (length));
    }
    return true;
}

} // namespace fermata
