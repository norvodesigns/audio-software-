#include "TestHelpers.h"

using namespace fermata;
using Catch::Approx;

namespace
{
    struct Segment
    {
        double dbfs;      // peak level of the sine in each channel
        double seconds;
    };

    /** Feeds stereo 1 kHz sine segments (EBU Tech 3341 style) through a meter. */
    LoudnessReadings measure (double rate, std::initializer_list<Segment> segments, double freq = 1000.0, bool invertRight = false)
    {
        LoudnessMeter meter;
        meter.prepare (rate, 2);
        juce::AudioBuffer<float> buf (2, 480);
        double phase = 0.0;

        for (auto& seg : segments)
        {
            const auto amp = std::pow (10.0, seg.dbfs / 20.0);
            auto remaining = static_cast<juce::int64> (seg.seconds * rate);
            while (remaining > 0)
            {
                const int n = static_cast<int> (std::min<juce::int64> (480, remaining));
                for (int i = 0; i < n; ++i)
                {
                    const auto v = static_cast<float> (amp * std::sin (phase));
                    buf.setSample (0, i, v);
                    buf.setSample (1, i, invertRight ? -v : v);
                    phase += juce::MathConstants<double>::twoPi * freq / rate;
                }
                meter.process (buf.getArrayOfReadPointers(), 2, n);
                remaining -= n;
            }
        }
        return meter.getReadings();
    }
}

TEST_CASE ("EBU Tech 3341 case 1/2: stereo 1 kHz sine reads its level in LUFS", "[meters][loudness]")
{
    for (double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        INFO ("rate " << rate);
        auto r = measure (rate, { { -23.0, 20.0 } });
        CHECK (r.momentary == Approx (-23.0).margin (0.1));
        CHECK (r.shortTerm == Approx (-23.0).margin (0.1));
        CHECK (r.integrated == Approx (-23.0).margin (0.1));

        auto quiet = measure (rate, { { -33.0, 20.0 } });
        CHECK (quiet.integrated == Approx (-33.0).margin (0.1));
    }
}

TEST_CASE ("EBU Tech 3341 case 3-5: gating ignores quiet passages", "[meters][loudness]")
{
    auto r3 = measure (48000.0, { { -36.0, 10.0 }, { -23.0, 60.0 }, { -36.0, 10.0 } });
    CHECK (r3.integrated == Approx (-23.0).margin (0.1));

    auto r4 = measure (48000.0, { { -72.0, 10.0 }, { -36.0, 10.0 }, { -23.0, 60.0 }, { -36.0, 10.0 }, { -72.0, 10.0 } });
    CHECK (r4.integrated == Approx (-23.0).margin (0.1));

    auto r5 = measure (48000.0, { { -26.0, 20.0 }, { -20.0, 20.1 }, { -26.0, 20.0 } });
    CHECK (r5.integrated == Approx (-23.0).margin (0.1));
}

TEST_CASE ("EBU Tech 3342 case 1/2: loudness range", "[meters][loudness]")
{
    auto r1 = measure (48000.0, { { -20.0, 20.0 }, { -30.0, 20.0 } });
    CHECK (r1.loudnessRange == Approx (10.0).margin (1.0));

    auto r2 = measure (48000.0, { { -20.0, 20.0 }, { -15.0, 20.0 } });
    CHECK (r2.loudnessRange == Approx (5.0).margin (1.0));
}

TEST_CASE ("True peak finds inter-sample peaks", "[meters][truepeak]")
{
    // A sine at fs/4 sampled 45 degrees off its peaks: every sample is at 0.707 but the waveform reaches 1.0.
    LoudnessMeter meter;
    meter.prepare (48000.0, 2);
    juce::AudioBuffer<float> buf (2, 48000);
    float samplePeak = 0.0f;
    for (int i = 0; i < 48000; ++i)
    {
        const auto v = static_cast<float> (0.5 * std::sin (juce::MathConstants<double>::halfPi * i + juce::MathConstants<double>::pi / 4.0));
        buf.setSample (0, i, v);
        buf.setSample (1, i, v);
        samplePeak = std::max (samplePeak, std::abs (v));
    }
    meter.process (buf.getArrayOfReadPointers(), 2, 48000);

    CHECK (juce::Decibels::gainToDecibels (samplePeak) == Approx (-9.03).margin (0.05));
    CHECK (meter.getReadings().truePeakDb == Approx (-6.02).margin (0.2));
}

TEST_CASE ("Phase correlation", "[meters]")
{
    CHECK (measure (48000.0, { { -20.0, 2.0 } }).correlation == Approx (1.0).margin (0.01));
    CHECK (measure (48000.0, { { -20.0, 2.0 } }, 1000.0, true).correlation == Approx (-1.0).margin (0.01));
}

TEST_CASE ("Channel meter peak, RMS and clip latch", "[meters]")
{
    ChannelMeter m;
    std::vector<float> sine (48000);
    for (size_t i = 0; i < sine.size(); ++i)
        sine[i] = static_cast<float> (0.5 * std::sin (juce::MathConstants<double>::twoPi * 1000.0 * static_cast<double> (i) / 48000.0));

    for (int block = 0; block < 100; ++block)
        m.process (sine.data() + (block % 90) * 480, 480, 48000.0);

    CHECK (m.getPeak() == Approx (0.5f).margin (0.01));
    CHECK (m.getRms() == Approx (0.5f / std::sqrt (2.0f)).margin (0.01));
    CHECK_FALSE (m.hasClipped());

    std::vector<float> hot (480, 1.0f);
    m.process (hot.data(), 480, 48000.0);
    CHECK (m.hasClipped());
    m.resetClip();
    CHECK_FALSE (m.hasClipped());

    // The peak falls at 20 dB/s once the signal stops.
    std::vector<float> silence (48000, 0.0f);
    m.process (silence.data(), 48000, 48000.0);
    CHECK (juce::Decibels::gainToDecibels (m.getPeak()) == Approx (-20.0).margin (0.5));
}
