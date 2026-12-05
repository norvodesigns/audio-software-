#pragma once

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Engine/Workspace.h"

namespace fermata::test
{

/** Initialises JUCE's message manager for the duration of a test. */
struct JuceEnvironment
{
    juce::ScopedJuceInitialiser_GUI init;
};

/** A temporary project folder, deleted afterwards. */
struct TempFolder
{
    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("fermata-tests")
                            .getNonexistentChildFile ("t", {}, false);

    TempFolder()  { folder.createDirectory(); }
    ~TempFolder() { folder.deleteRecursively(); }
};

/** Writes a float WAV whose samples are produced by fn(channel, index). */
template <typename Fn>
inline juce::File writeWav (const juce::File& file, double rate, int channels, juce::int64 length, Fn fn, int bits = 32)
{
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    auto options = juce::AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels (channels).withBitsPerSample (bits);
    if (bits == 32)
        options = options.withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
    auto writer = wav.createWriterFor (stream, options);
    REQUIRE (writer != nullptr);

    juce::AudioBuffer<float> buf (channels, 4096);
    for (juce::int64 pos = 0; pos < length; pos += 4096)
    {
        const int n = static_cast<int> (std::min<juce::int64> (4096, length - pos));
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < n; ++i)
                buf.setSample (ch, i, fn (ch, pos + i));
        writer->writeFromAudioSampleBuffer (buf, 0, n);
    }
    return file;
}

/** Reads a whole file into a buffer. */
inline juce::AudioBuffer<float> readWav (const juce::File& file, double* rate = nullptr)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (file));
    REQUIRE (r != nullptr);
    juce::AudioBuffer<float> buf (static_cast<int> (r->numChannels), static_cast<int> (r->lengthInSamples));
    r->read (&buf, 0, buf.getNumSamples(), 0, true, true);
    if (rate != nullptr)
        *rate = r->sampleRate;
    return buf;
}

/** Adds a source for an existing file to the session (path made relative). */
inline Uid addSourceForFile (Session& session, EditOps& ops, const juce::File& file, int channels, juce::int64 length, int take = 0)
{
    SourceData d;
    d.file = session.makeRelativePath (file);
    d.numChannels = channels;
    d.length = length;
    d.sampleRate = session.getSampleRate();
    d.origin = "imported";
    d.take = take;
    return ops.addSource (d);
}

} // namespace fermata::test
