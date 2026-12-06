#include "AudioFileIO.h"

#include <CDSPResampler.h>

namespace fermata
{

namespace
{
    constexpr int blockSize = 8192;

    /** Streams one or more channels through r8brain, producing exactly the expected output length. */
    class Resampler
    {
    public:
        Resampler (double fromRate, double toRate, int numChannels, juce::int64 inputLength)
            : expectedOutput (static_cast<juce::int64> (std::llround (static_cast<double> (inputLength) * toRate / fromRate)))
        {
            for (int ch = 0; ch < numChannels; ++ch)
                resamplers.push_back (std::make_unique<r8b::CDSPResampler24> (fromRate, toRate, blockSize));
            input.resize ((size_t) blockSize);
            outputQueue.resize ((size_t) numChannels);
        }

        /** Pushes a block (numSamples <= blockSize). Pass nullptr to push silence (flushing). */
        void push (const juce::AudioBuffer<float>* in, int numSamples)
        {
            for (size_t ch = 0; ch < resamplers.size(); ++ch)
            {
                for (int i = 0; i < numSamples; ++i)
                    input[(size_t) i] = in != nullptr ? in->getSample ((int) ch, i) : 0.0;

                double* out = nullptr;
                const int produced = resamplers[ch]->process (input.data(), numSamples, out);
                auto& q = outputQueue[ch];
                q.insert (q.end(), out, out + produced);
            }
        }

        int available() const { return outputQueue.empty() ? 0 : static_cast<int> (outputQueue.front().size()); }
        juce::int64 remainingToEmit() const { return expectedOutput - emitted; }

        /** Moves up to maxSamples into `dest`; returns the count. */
        int pop (juce::AudioBuffer<float>& dest, int maxSamples)
        {
            const int n = static_cast<int> ((std::min) ({ (juce::int64) available(), (juce::int64) maxSamples, remainingToEmit() }));
            for (size_t ch = 0; ch < outputQueue.size(); ++ch)
            {
                auto& q = outputQueue[ch];
                for (int i = 0; i < n; ++i)
                    dest.setSample ((int) ch, i, static_cast<float> (q[(size_t) i]));
                q.erase (q.begin(), q.begin() + n);
            }
            emitted += n;
            return n;
        }

    private:
        std::vector<std::unique_ptr<r8b::CDSPResampler24>> resamplers;
        std::vector<double> input;
        std::vector<std::vector<double>> outputQueue;
        juce::int64 expectedOutput = 0, emitted = 0;
    };

    std::unique_ptr<juce::AudioFormat> makeFormat (ExportSettings::Format f)
    {
        switch (f)
        {
            case ExportSettings::Format::wav:  return std::make_unique<juce::WavAudioFormat>();
            case ExportSettings::Format::aiff: return std::make_unique<juce::AiffAudioFormat>();
            case ExportSettings::Format::flac: return std::make_unique<juce::FlacAudioFormat>();
        }
        return std::make_unique<juce::WavAudioFormat>();
    }

    bool cancelled (const std::atomic<bool>* c) { return c != nullptr && c->load(); }
}

//==============================================================================
juce::Result exportMix (const RenderGraph& graph, const ExportSettings& s, ExportReport* report,
                        std::atomic<float>* progress, const std::atomic<bool>* cancel)
{
    const auto end = s.end >= 0 ? s.end : graph.contentEnd;
    const auto length = end - s.start;
    if (length <= 0)
        return juce::Result::fail ("Nothing to export: the range is empty.");

    const bool isFloat = s.bitDepth == 32;
    if (isFloat && s.format != ExportSettings::Format::wav)
        return juce::Result::fail ("32-bit float is only available for WAV.");
    if (s.bitDepth != 16 && s.bitDepth != 24 && s.bitDepth != 32)
        return juce::Result::fail ("Bit depth must be 16, 24 or 32.");

    const double outRate = s.sampleRate > 0 ? s.sampleRate : graph.sampleRate;
    const bool resample = outRate != graph.sampleRate;

    Mixer mixer;
    mixer.prepare (blockSize);
    juce::AudioBuffer<float> mix (2, blockSize), converted (2, blockSize * 8);
    Mixer::Options options;
    options.playing = true;

    // Pass 1 (only when normalising): measure the true peak of the mix.
    float gain = 1.0f;
    if (! std::isnan (s.normalizeToTruePeakDb))
    {
        LoudnessMeter meter;
        meter.prepare (graph.sampleRate, 2);
        for (SampleTime pos = s.start; pos < end; pos += blockSize)
        {
            if (cancelled (cancel))
                return juce::Result::fail ("Cancelled");
            const int n = static_cast<int> (juce::jmin<SampleTime> (blockSize, end - pos));
            mixer.render (graph, pos, n, mix, options);
            meter.process (mix.getArrayOfReadPointers(), 2, n);
            if (progress != nullptr)
                progress->store (0.5f * static_cast<float> (pos - s.start + n) / static_cast<float> (length));
        }
        const auto peakDb = meter.getReadings().truePeakDb;
        if (std::isfinite (peakDb))
            gain = juce::Decibels::decibelsToGain (s.normalizeToTruePeakDb - peakDb);
    }

    // Writer
    auto format = makeFormat (s.format);
    s.file.getParentDirectory().createDirectory();
    juce::TemporaryFile temp (s.file);
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (temp.getFile());
    if (static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
        return juce::Result::fail ("Can't write to " + s.file.getFullPathName());

    auto writerOptions = juce::AudioFormatWriterOptions{}
                             .withSampleRate (outRate)
                             .withNumChannels (2)
                             .withBitsPerSample (s.bitDepth);
    if (isFloat)
        writerOptions = writerOptions.withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);

    auto writer = format->createWriterFor (stream, writerOptions);
    if (writer == nullptr)
        return juce::Result::fail ("This format doesn't support " + juce::String (s.bitDepth) + "-bit at "
                                   + juce::String (outRate) + " Hz.");

    std::array<Quantiser, 2> quantisers { Quantiser (s.bitDepth, s.dither && ! isFloat, 0x1234567u),
                                          Quantiser (s.bitDepth, s.dither && ! isFloat, 0x7654321u) };
    LoudnessMeter outputMeter;
    outputMeter.prepare (outRate, 2);
    SampleTime written = 0;

    auto writeBlock = [&] (juce::AudioBuffer<float>& buf, int n) -> bool
    {
        outputMeter.process (buf.getArrayOfReadPointers(), 2, n);
        if (! isFloat)
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* d = buf.getWritePointer (ch);
                for (int i = 0; i < n; ++i)
                    d[i] = quantisers[(size_t) ch].process (d[i]);
            }
        written += n;
        return writer->writeFromAudioSampleBuffer (buf, 0, n);
    };

    std::unique_ptr<Resampler> resampler;
    if (resample)
        resampler = std::make_unique<Resampler> (graph.sampleRate, outRate, 2, length);

    const float progressBase = std::isnan (s.normalizeToTruePeakDb) ? 0.0f : 0.5f;

    for (SampleTime pos = s.start; pos < end; pos += blockSize)
    {
        if (cancelled (cancel))
            return juce::Result::fail ("Cancelled");

        const int n = static_cast<int> (juce::jmin<SampleTime> (blockSize, end - pos));
        mixer.render (graph, pos, n, mix, options);
        if (gain != 1.0f)
            mix.applyGain (0, n, gain);

        if (resampler == nullptr)
        {
            if (! writeBlock (mix, n))
                return juce::Result::fail ("Write failed (disk full?)");
        }
        else
        {
            resampler->push (&mix, n);
            while (resampler->available() > 0 && resampler->remainingToEmit() > 0)
                if (const int got = resampler->pop (converted, converted.getNumSamples()); got > 0 && ! writeBlock (converted, got))
                    return juce::Result::fail ("Write failed (disk full?)");
        }

        if (progress != nullptr)
            progress->store (progressBase + (1.0f - progressBase) * static_cast<float> (pos - s.start + n) / static_cast<float> (length));
    }

    if (resampler != nullptr)
    {
        // Flush the filter until the exact output length has been produced.
        int guard = 0;
        while (resampler->remainingToEmit() > 0 && guard++ < 1000)
        {
            resampler->push (nullptr, blockSize);
            while (resampler->available() > 0 && resampler->remainingToEmit() > 0)
                if (const int got = resampler->pop (converted, converted.getNumSamples()); got > 0 && ! writeBlock (converted, got))
                    return juce::Result::fail ("Write failed (disk full?)");
        }
    }

    writer.reset(); // finalises the header

    if (! temp.overwriteTargetFileWithTemporary())
        return juce::Result::fail ("Can't replace " + s.file.getFullPathName());

    if (report != nullptr)
    {
        report->framesWritten = written;
        report->appliedGainDb = juce::Decibels::gainToDecibels (gain);
        report->loudness = outputMeter.getReadings();
    }

    return juce::Result::ok();
}

//==============================================================================
juce::Result importAudioFile (const juce::File& input, const juce::File& audioFolder, double sessionRate,
                              juce::AudioFormatManager& formats, SourceData& result,
                              std::atomic<float>* progress, const std::atomic<bool>* cancel)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (input));
    if (reader == nullptr)
        return juce::Result::fail ("Can't read " + input.getFileName() + " (unsupported or damaged file).");

    if (reader->lengthInSamples <= 0)
        return juce::Result::fail (input.getFileName() + " contains no audio.");

    if (auto r = audioFolder.createDirectory(); r.failed())
        return r;

    const int channels = static_cast<int> (reader->numChannels);
    const bool sameRate = reader->sampleRate == sessionRate;
    const auto ext = input.getFileExtension().toLowerCase();
    const bool directCopy = sameRate && (ext == ".wav" || ext == ".aif" || ext == ".aiff");

    auto target = audioFolder.getNonexistentChildFile (juce::File::createLegalFileName (input.getFileNameWithoutExtension()),
                                                       directCopy ? ext : ".wav", false);

    result.numChannels = channels;
    result.sampleRate = sessionRate;
    result.origin = "imported";
    result.name = input.getFileNameWithoutExtension();

    if (directCopy)
    {
        if (! input.copyFileTo (target))
            return juce::Result::fail ("Can't copy " + input.getFileName() + " into the project.");
        result.file = target.getFullPathName();
        result.length = reader->lengthInSamples;
        if (progress != nullptr)
            progress->store (1.0f);
        return juce::Result::ok();
    }

    juce::WavAudioFormat wav;
    juce::TemporaryFile temp (target);
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (temp.getFile());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                   .withSampleRate (sessionRate)
                                                   .withNumChannels (channels)
                                                   .withBitsPerSample (32)
                                                   .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (writer == nullptr)
        return juce::Result::fail ("Can't create " + target.getFullPathName());

    juce::AudioBuffer<float> in (channels, blockSize), out (channels, blockSize * 8);
    std::unique_ptr<Resampler> resampler;
    if (! sameRate)
        resampler = std::make_unique<Resampler> (reader->sampleRate, sessionRate, channels, reader->lengthInSamples);

    juce::int64 written = 0;
    for (juce::int64 pos = 0; pos < reader->lengthInSamples; pos += blockSize)
    {
        if (cancelled (cancel))
            return juce::Result::fail ("Cancelled");

        const int n = static_cast<int> (juce::jmin<juce::int64> (blockSize, reader->lengthInSamples - pos));
        reader->read (&in, 0, n, pos, true, true);

        if (resampler == nullptr)
        {
            writer->writeFromAudioSampleBuffer (in, 0, n);
            written += n;
        }
        else
        {
            resampler->push (&in, n);
            while (resampler->available() > 0 && resampler->remainingToEmit() > 0)
            {
                const int got = resampler->pop (out, out.getNumSamples());
                writer->writeFromAudioSampleBuffer (out, 0, got);
                written += got;
            }
        }

        if (progress != nullptr)
            progress->store (static_cast<float> (pos + n) / static_cast<float> (reader->lengthInSamples));
    }

    if (resampler != nullptr)
    {
        int guard = 0;
        while (resampler->remainingToEmit() > 0 && guard++ < 1000)
        {
            resampler->push (nullptr, blockSize);
            while (resampler->available() > 0 && resampler->remainingToEmit() > 0)
            {
                const int got = resampler->pop (out, out.getNumSamples());
                writer->writeFromAudioSampleBuffer (out, 0, got);
                written += got;
            }
        }
    }

    writer.reset();
    if (! temp.overwriteTargetFileWithTemporary())
        return juce::Result::fail ("Can't write " + target.getFullPathName());

    result.file = target.getFullPathName();
    result.length = written;
    return juce::Result::ok();
}

} // namespace fermata
