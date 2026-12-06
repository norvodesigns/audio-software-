#include "TestHelpers.h"

using namespace fermata;
using Catch::Approx;

namespace
{
    constexpr double pi = 3.14159265358979323846;

    struct ExportFixture
    {
        test::JuceEnvironment env;
        test::TempFolder tmp;
        Session session;
        EditOps ops { session };
        juce::AudioFormatManager formats;
        SourceManager sources { formats };
        TrackRuntimeRegistry runtimes;

        explicit ExportFixture (double rate = 48000.0) : session (rate)
        {
            formats.registerBasicFormats();
            REQUIRE (session.saveAs (tmp.folder.getChildFile ("Export.fermata")).wasOk());
            session.getAudioFolder().createDirectory();
            sources.setSession (&session);
        }

        /** One stereo track playing a source made by fn(channel, index) from time 0. */
        template <typename Fn>
        void addMaterial (SampleTime length, Fn fn)
        {
            const auto rate = session.getSampleRate();
            auto file = test::writeWav (session.getAudioFolder().getChildFile ("material.wav"), rate, 2, length, fn);
            const auto src = test::addSourceForFile (session, ops, file, 2, length);
            const auto track = ops.addTrack ("Violin", 2, 0);
            ClipData c;
            c.source = src;
            c.length = length;
            REQUIRE (ops.addClip (track, c) != 0);
        }

        juce::Result exportTo (ExportSettings& s, ExportReport* report = nullptr)
        {
            auto graph = buildRenderGraph (session, sources, runtimes);
            return exportMix (*graph, s, report);
        }

        juce::File out (const juce::String& name) const { return tmp.folder.getChildFile ("Exports").getChildFile (name); }
    };

    /** Frequency from positive-going zero crossings over [from, to). */
    double measureFrequency (const juce::AudioBuffer<float>& b, int channel, int from, int to, double rate)
    {
        int first = -1, last = -1, count = 0;
        double firstPos = 0, lastPos = 0;
        for (int i = from + 1; i < to; ++i)
        {
            const float a = b.getSample (channel, i - 1), c = b.getSample (channel, i);
            if (a < 0.0f && c >= 0.0f)
            {
                const double pos = (i - 1) + a / (a - c); // linear interpolation of the crossing
                if (first < 0) { first = i; firstPos = pos; }
                last = i; lastPos = pos;
                ++count;
            }
        }
        REQUIRE (count > 2);
        juce::ignoreUnused (first, last);
        return (count - 1) * rate / (lastPos - firstPos);
    }
}

//==============================================================================
TEST_CASE ("Quantiser lands on the bit grid; dither is zero-mean and bounded", "[export]")
{
    for (int bits : { 16, 24 })
    {
        const double lsb = std::ldexp (1.0, -(bits - 1));
        Quantiser plain (bits, false), dithered (bits, true);
        juce::Random rng (42);
        double sumError = 0, offGrid = 0, worstPlain = 0, worstDithered = 0;
        int nonZeroFromSilence = 0;
        constexpr int n = 200000;

        for (int i = 0; i < n; ++i)
        {
            const float x = rng.nextFloat() * 1.8f - 0.9f;
            const double q = plain.process (x) / lsb, d = dithered.process (x) / lsb;

            offGrid = std::max ({ offGrid, std::abs (q - std::nearbyint (q)), std::abs (d - std::nearbyint (d)) });
            worstPlain = std::max (worstPlain, std::abs (q - x / lsb));
            worstDithered = std::max (worstDithered, std::abs (d - x / lsb));
            sumError += d - x / lsb;

            if (dithered.process (0.0f) != 0.0f)
                ++nonZeroFromSilence;
        }

        CHECK (offGrid < 1e-6);
        CHECK (worstPlain <= 0.5 + 1e-6);
        CHECK (worstDithered <= 1.5 + 1e-6);
        CHECK (std::abs (sumError / n) < 0.01);   // no DC from dither
        CHECK (nonZeroFromSilence > n / 4);        // TPDF: silence becomes +/-1 LSB noise
        CHECK (plain.process (1.5f) == Approx (1.0 - lsb)); // clips to full scale
        CHECK (plain.process (-1.5f) == -1.0f);
    }
}

TEST_CASE ("24-bit export without dither matches the mix to the last bit", "[export]")
{
    ExportFixture f;
    constexpr SampleTime length = 48000;
    f.addMaterial (length, [] (int ch, juce::int64 i)
                   { return static_cast<float> ((ch == 0 ? 0.5 : -0.3) * std::sin (2.0 * pi * 997.0 * (double) i / 48000.0)); });

    ExportSettings s;
    s.file = f.out ("mix24.wav");
    s.bitDepth = 24;
    s.dither = false;
    ExportReport report;
    REQUIRE (f.exportTo (s, &report).wasOk());
    CHECK (report.framesWritten == length);
    CHECK (report.appliedGainDb == Approx (0.0f));

    double rate = 0;
    auto buf = test::readWav (s.file, &rate);
    CHECK (rate == 48000.0);
    REQUIRE (buf.getNumChannels() == 2);
    REQUIRE (buf.getNumSamples() == length);

    const double lsb = std::ldexp (1.0, -23);
    double worst = 0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < length; ++i)
        {
            const double expected = (ch == 0 ? 0.5 : -0.3) * std::sin (2.0 * pi * 997.0 * i / 48000.0);
            worst = std::max (worst, std::abs (buf.getSample (ch, i) - expected));
        }
    CHECK (worst <= 1.5 * lsb);
}

TEST_CASE ("16-bit export is dithered and unbiased", "[export]")
{
    ExportFixture f;
    constexpr SampleTime length = 48000;
    auto signal = [] (int, juce::int64 i) { return static_cast<float> (0.25 * std::sin (2.0 * pi * 440.0 * (double) i / 48000.0)); };
    f.addMaterial (length, signal);

    ExportSettings s;
    s.file = f.out ("mix16.wav");
    s.bitDepth = 16;
    s.dither = true;
    REQUIRE (f.exportTo (s).wasOk());

    auto buf = test::readWav (s.file);
    REQUIRE (buf.getNumSamples() == length);

    const double lsb = 1.0 / 32768.0;
    double sumError = 0, sumSquares = 0;
    double worst = 0;
    for (int i = 0; i < length; ++i)
    {
        const double e = (buf.getSample (0, i) - signal (0, i)) / lsb;
        worst = std::max (worst, std::abs (e));
        sumError += e;
        sumSquares += e * e;
    }
    CHECK (worst <= 2.0);
    CHECK (std::abs (sumError / length) < 0.02);
    // TPDF dither plus rounding: total error power is 1/4 LSB^2 (rms 0.5 LSB).
    CHECK (std::sqrt (sumSquares / length) == Approx (0.5).margin (0.05));
}

TEST_CASE ("Export of a range writes exactly that range", "[export]")
{
    ExportFixture f;
    f.addMaterial (10000, [] (int, juce::int64 i) { return static_cast<float> (i) / 16384.0f; });

    ExportSettings s;
    s.file = f.out ("range.wav");
    s.bitDepth = 32;
    s.start = 1000;
    s.end = 3000;
    REQUIRE (f.exportTo (s).wasOk());

    auto buf = test::readWav (s.file);
    REQUIRE (buf.getNumSamples() == 2000);
    CHECK (buf.getSample (0, 0) == 1000.0f / 16384.0f);
    CHECK (buf.getSample (1, 1999) == 2999.0f / 16384.0f);

    s.start = 5000;
    s.end = 5000;
    CHECK (f.exportTo (s).failed());
}

TEST_CASE ("Sample-rate conversion: exact length, pitch and timing preserved", "[export]")
{
    ExportFixture f (96000.0);
    constexpr SampleTime length = 192000; // 2 s
    f.addMaterial (length, [] (int, juce::int64 i) { return static_cast<float> (0.5 * std::sin (2.0 * pi * 1000.0 * (double) i / 96000.0)); });

    ExportSettings s;
    s.file = f.out ("src.wav");
    s.bitDepth = 32;
    s.sampleRate = 44100.0;
    ExportReport report;
    REQUIRE (f.exportTo (s, &report).wasOk());

    double rate = 0;
    auto buf = test::readWav (s.file, &rate);
    CHECK (rate == 44100.0);
    CHECK (buf.getNumSamples() == 88200);
    CHECK (report.framesWritten == 88200);

    // Pitch: 1 kHz stays 1 kHz.
    CHECK (measureFrequency (buf, 0, 4410, 88200 - 4410, 44100.0) == Approx (1000.0).margin (0.05));

    // Timing and level: away from the edges the output is the same sine, sampled at 44.1 kHz,
    // with no delay (r8brain's latency is compensated).
    double worst = 0;
    for (int i = 4410; i < 88200 - 4410; ++i)
        worst = std::max (worst, std::abs (buf.getSample (0, i) - 0.5 * std::sin (2.0 * pi * 1000.0 * i / 44100.0)));
    CHECK (worst < 1e-3);
}

TEST_CASE ("Normalising to a true-peak ceiling", "[export]")
{
    ExportFixture f;
    f.addMaterial (96000, [] (int, juce::int64 i) { return static_cast<float> (0.25 * std::sin (2.0 * pi * 997.0 * (double) i / 48000.0)); });

    ExportSettings s;
    s.file = f.out ("norm.wav");
    s.bitDepth = 32;
    s.normalizeToTruePeakDb = -1.0f;
    ExportReport report;
    REQUIRE (f.exportTo (s, &report).wasOk());

    CHECK (report.appliedGainDb == Approx (-1.0 - 20.0 * std::log10 (0.25)).margin (0.1));
    CHECK (report.loudness.truePeakDb == Approx (-1.0).margin (0.1));

    auto buf = test::readWav (s.file);
    const float peak = buf.getMagnitude (0, 0, buf.getNumSamples());
    CHECK (juce::Decibels::gainToDecibels (peak) <= -0.99f);
    CHECK (juce::Decibels::gainToDecibels (peak) > -1.1f);
}

TEST_CASE ("FLAC and AIFF exports; unsupported combinations are refused", "[export]")
{
    ExportFixture f;
    f.addMaterial (20000, [] (int ch, juce::int64 i) { return static_cast<float> ((ch + 1) * 0.2 * std::sin ((double) i * 0.01)); });

    ExportSettings wav;
    wav.file = f.out ("ref.wav");
    wav.bitDepth = 24;
    wav.dither = false;
    REQUIRE (f.exportTo (wav).wasOk());
    const auto reference = test::readWav (wav.file);

    ExportSettings flac = wav;
    flac.file = f.out ("mix.flac");
    flac.format = ExportSettings::Format::flac;
    REQUIRE (f.exportTo (flac).wasOk());
    const auto decoded = test::readWav (flac.file);
    REQUIRE (decoded.getNumSamples() == reference.getNumSamples());
    int differing = 0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < reference.getNumSamples(); ++i)
            differing += decoded.getSample (ch, i) != reference.getSample (ch, i) ? 1 : 0;
    CHECK (differing == 0); // lossless

    ExportSettings aiff = wav;
    aiff.file = f.out ("mix.aiff");
    aiff.format = ExportSettings::Format::aiff;
    aiff.bitDepth = 16;
    aiff.dither = true;
    REQUIRE (f.exportTo (aiff).wasOk());
    CHECK (test::readWav (aiff.file).getNumSamples() == 20000);

    ExportSettings bad = flac;
    bad.bitDepth = 32;
    CHECK (f.exportTo (bad).failed());
    bad.format = ExportSettings::Format::wav;
    bad.bitDepth = 20;
    CHECK (f.exportTo (bad).failed());
}

//==============================================================================
TEST_CASE ("Import copies same-rate WAVs untouched and converts the rest", "[import]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    auto audioFolder = tmp.folder.getChildFile ("Audio");
    auto inbox = tmp.folder.getChildFile ("Inbox");
    inbox.createDirectory();

    SECTION ("same rate: byte-for-byte copy")
    {
        auto input = test::writeWav (inbox.getChildFile ("Bach.wav"), 48000.0, 2, 30000,
                                     [] (int ch, juce::int64 i) { return static_cast<float> (ch == 0 ? 0.1 : -0.1) * std::sin ((float) i * 0.003f); }, 24);
        SourceData result;
        REQUIRE (importAudioFile (input, audioFolder, 48000.0, formats, result).wasOk());

        const juce::File copied (result.file);
        CHECK (copied.getParentDirectory() == audioFolder);
        CHECK (result.length == 30000);
        CHECK (result.numChannels == 2);
        CHECK (result.sampleRate == 48000.0);
        CHECK (result.origin == "imported");

        juce::MemoryBlock a, b;
        input.loadFileAsData (a);
        copied.loadFileAsData (b);
        CHECK (a == b);
    }

    SECTION ("different rate: resampled to the session rate")
    {
        auto input = test::writeWav (inbox.getChildFile ("Ysaye.wav"), 44100.0, 1, 44100,
                                     [] (int, juce::int64 i) { return static_cast<float> (0.5 * std::sin (2.0 * pi * 440.0 * (double) i / 44100.0)); });
        SourceData result;
        std::atomic<float> progress { 0.0f };
        REQUIRE (importAudioFile (input, audioFolder, 96000.0, formats, result, &progress).wasOk());
        CHECK (progress.load() == Approx (1.0f));
        CHECK (result.length == 96000);
        CHECK (result.numChannels == 1);

        double rate = 0;
        auto buf = test::readWav (juce::File (result.file), &rate);
        CHECK (rate == 96000.0);
        CHECK (buf.getNumSamples() == 96000);
        CHECK (measureFrequency (buf, 0, 9600, 96000 - 9600, 96000.0) == Approx (440.0).margin (0.05));
    }

    SECTION ("unreadable files are reported")
    {
        auto junk = inbox.getChildFile ("notes.wav");
        junk.replaceWithText ("not audio");
        SourceData result;
        CHECK (importAudioFile (junk, audioFolder, 48000.0, formats, result).failed());
    }
}

//==============================================================================
TEST_CASE ("Peak pyramid: min, max and RMS at every level; cache round trip", "[waveform]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    // Channel 0: a saw from -0.5 to just under 0.5 repeating every 256 samples.
    // Channel 1: 0.1 for the first half, -0.8 for the second.
    constexpr juce::int64 length = 256 * 1024;
    auto saw = [] (juce::int64 i) { return static_cast<float> ((i % 256) - 128) / 256.0f; };
    auto audio = test::writeWav (tmp.folder.getChildFile ("peaks.wav"), 48000.0, 2, length,
                                 [&] (int ch, juce::int64 i) { return ch == 0 ? saw (i) : (i < length / 2 ? 0.1f : -0.8f); });

    auto reader = SourceReader::open (audio, formats);
    REQUIRE (reader != nullptr);
    auto pyramid = PeakPyramid::build (*reader);
    REQUIRE (pyramid != nullptr);
    CHECK (pyramid->getNumChannels() == 2);
    CHECK (pyramid->getLength() == length);

    double sawSquares = 0;
    for (int i = 0; i < 256; ++i)
        sawSquares += saw (i) * saw (i);
    const float sawRms = static_cast<float> (std::sqrt (sawSquares / 256));
    constexpr float tolerance = 2.0f / 32768.0f; // 16-bit storage

    for (double spp : { 256.0, 1024.0, 4096.0, 65536.0 })
    {
        std::vector<PeakBin> bins (4);
        pyramid->getBins (0, 0, spp, 4, bins.data());
        for (auto& b : bins)
        {
            CHECK (b.min == Approx (-0.5f).margin (tolerance));
            CHECK (b.max == Approx (127.0f / 256.0f).margin (tolerance));
            CHECK (b.rms == Approx (sawRms).margin (0.002f));
        }
    }

    // The step on channel 1: a bin spanning the middle sees both levels.
    PeakBin across;
    pyramid->getBins (1, length / 2 - 4096, 8192.0, 1, &across);
    CHECK (across.max == Approx (0.1f).margin (tolerance));
    CHECK (across.min == Approx (-0.8f).margin (tolerance));
    PeakBin after;
    pyramid->getBins (1, length / 2, 4096.0, 1, &after);
    CHECK (after.max == Approx (-0.8f).margin (tolerance));
    CHECK (after.rms == Approx (0.8f).margin (0.002f));

    // Past the end: silence.
    PeakBin beyond;
    pyramid->getBins (1, length + 1000, 256.0, 1, &beyond);
    CHECK (beyond.max == 0.0f);
    CHECK (beyond.min == 0.0f);

    // Cache file round trip.
    auto cache = tmp.folder.getChildFile ("Peaks").getChildFile ("peaks.wav.fpk");
    REQUIRE (pyramid->saveTo (cache, audio));
    auto loaded = PeakPyramid::loadFrom (cache, audio);
    REQUIRE (loaded != nullptr);
    PeakBin a, b;
    pyramid->getBins (0, 1024, 1024.0, 1, &a);
    loaded->getBins (0, 1024, 1024.0, 1, &b);
    CHECK (a.min == b.min);
    CHECK (a.max == b.max);
    CHECK (a.rms == b.rms);

    // A re-recorded or replaced file invalidates the cache.
    reader.reset();
    test::writeWav (audio, 48000.0, 2, length / 2, [] (int, juce::int64) { return 0.0f; });
    CHECK (PeakPyramid::loadFrom (cache, audio) == nullptr);
}

TEST_CASE ("Live peaks follow a recording in 256-sample bins", "[waveform]")
{
    LivePeaks live (2);
    live.reset (2, 48000.0, -1);

    juce::AudioBuffer<float> block (2, 1000);
    for (int i = 0; i < 1000; ++i)
    {
        block.setSample (0, i, i < 500 ? 0.25f : -0.5f);
        block.setSample (1, i, 0.0f);
    }
    live.addBlock (0, block, 0, 1000);
    CHECK (live.getNumBins() == 3); // 768 samples complete; 232 pending

    live.addBlock (1000, block, 0, 1000);
    CHECK (live.getNumBins() == 7);

    std::vector<PeakBin> bins (10);
    CHECK (live.read (0, 0, 10, bins.data()) == 7);
    CHECK (bins[0].max == Approx (0.25f));
    CHECK (bins[0].min == Approx (0.25f));
    CHECK (bins[1].max == Approx (0.25f));   // samples 256..511 straddle the change at 500
    CHECK (bins[1].min == Approx (-0.5f));
    CHECK (bins[2].max == Approx (-0.5f));
    CHECK (bins[2].min == Approx (-0.5f));
    CHECK (live.read (1, 0, 7, bins.data()) == 7);
    CHECK (bins[3].max == 0.0f);
    CHECK (live.read (0, 100, 5, bins.data()) == 0);
}
