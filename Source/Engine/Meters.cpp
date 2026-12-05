#include "Meters.h"

namespace fermata
{

//==============================================================================
void ChannelMeter::process (const float* samples, int numSamples, double sampleRate) noexcept
{
    if (numSamples <= 0)
        return;

    float blockPeak = 0.0f;
    double sumSquares = 0.0;

    for (int i = 0; i < numSamples; ++i)
    {
        const float s = samples[i];
        const float a = std::abs (s);
        blockPeak = a > blockPeak ? a : blockPeak;
        sumSquares += static_cast<double> (s) * s;
    }

    update (blockPeak, sumSquares / numSamples, numSamples, sampleRate);
}

void ChannelMeter::processSilence (int numSamples, double sampleRate) noexcept
{
    update (0.0f, 0.0, numSamples, sampleRate);
}

void ChannelMeter::update (float blockPeak, double blockMeanSquare, int numSamples, double sampleRate) noexcept
{
    const double seconds = numSamples / juce::jmax (1.0, sampleRate);

    if (blockPeak >= clipThreshold)
        clipped.store (true, std::memory_order_relaxed);

    const float decay = std::pow (10.0f, -peakFalloffDbPerSecond * static_cast<float> (seconds) / 20.0f);
    currentPeak = juce::jmax (blockPeak, currentPeak * decay);
    peak.store (currentPeak, std::memory_order_relaxed);

    holdTimer += seconds;
    if (blockPeak >= currentHold || holdTimer > peakHoldSeconds)
    {
        currentHold = blockPeak >= currentHold ? blockPeak : currentPeak;
        holdTimer = 0.0;
    }
    peakHold.store (currentHold, std::memory_order_relaxed);

    const double alpha = 1.0 - std::exp (-seconds / rmsTimeConstantSeconds);
    meanSquare += alpha * (blockMeanSquare - meanSquare);
    rms.store (static_cast<float> (std::sqrt (juce::jmax (0.0, meanSquare))), std::memory_order_relaxed);
}

//==============================================================================
namespace
{
    double besselI0 (double x)
    {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 50; ++k)
        {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;
            if (term < 1e-12 * sum)
                break;
        }
        return sum;
    }
}

void LoudnessMeter::prepare (double newSampleRate, int numChannels)
{
    sampleRate = newSampleRate;
    channels = juce::jlimit (1, 2, numChannels);
    subBlockLength = juce::jmax (1, juce::roundToInt (sampleRate * 0.1));

    // K-weighting (BS.1770-4), coefficients derived for any sample rate (as in libebur128).
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan (juce::MathConstants<double>::pi * f0 / sampleRate);
        const double Vh = std::pow (10.0, G / 20.0);
        const double Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;

        for (auto& f : preFilter)
        {
            f.b0 = (Vh + Vb * K / Q + K * K) / a0;
            f.b1 = 2.0 * (K * K - Vh) / a0;
            f.b2 = (Vh - Vb * K / Q + K * K) / a0;
            f.a1 = 2.0 * (K * K - 1.0) / a0;
            f.a2 = (1.0 - K / Q + K * K) / a0;
        }
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan (juce::MathConstants<double>::pi * f0 / sampleRate);
        const double a0 = 1.0 + K / Q + K * K;

        for (auto& f : rlbFilter)
        {
            f.b0 = 1.0;
            f.b1 = -2.0;
            f.b2 = 1.0;
            f.a1 = 2.0 * (K * K - 1.0) / a0;
            f.a2 = (1.0 - K / Q + K * K) / a0;
        }
    }

    // True-peak interpolator: 48-tap Kaiser-windowed sinc, 4 phases of 12 taps.
    {
        constexpr int total = tpPhases * tpTaps;
        constexpr double centre = total / 2.0;
        constexpr double beta = 6.0;
        const double i0Beta = besselI0 (beta);

        for (int phase = 0; phase < tpPhases; ++phase)
        {
            double sum = 0.0;
            for (int k = 0; k < tpTaps; ++k)
            {
                const int m = k * tpPhases + phase;
                const double x = (m - centre) / tpPhases;
                const double sinc = std::abs (x) < 1e-12 ? 1.0 : std::sin (juce::MathConstants<double>::pi * x) / (juce::MathConstants<double>::pi * x);
                const double r = (m - centre) / centre;
                const double w = besselI0 (beta * std::sqrt (juce::jmax (0.0, 1.0 - r * r))) / i0Beta;
                tpCoefficients[(size_t) phase][(size_t) k] = static_cast<float> (sinc * w);
                sum += sinc * w;
            }
            for (auto& c : tpCoefficients[(size_t) phase])
                c = static_cast<float> (c / sum);
        }
    }

    corrCoeff = 1.0 - std::exp (-1.0 / (0.3 * sampleRate));

    momentaryHistogram.assign (histogramBins, 0);
    shortTermHistogram.assign (histogramBins, 0);
    binEnergies.resize (histogramBins);
    for (int b = 0; b < histogramBins; ++b)
        binEnergies[(size_t) b] = std::pow (10.0, (histogramMin + (b + 0.5) * histogramStep + 0.691) / 10.0);
    reset();
}

void LoudnessMeter::reset()
{
    for (auto& f : preFilter) f.clear();
    for (auto& f : rlbFilter) f.clear();
    subBlockPos = 0;
    subBlockEnergy = 0.0;
    recentSubBlocks.fill (0.0);
    recentCount = recentWrite = 0;
    std::fill (momentaryHistogram.begin(), momentaryHistogram.end(), 0u);
    std::fill (shortTermHistogram.begin(), shortTermHistogram.end(), 0u);
    momentaryEnergySum = 0.0;
    momentaryCount = 0;
    for (auto& h : tpHistory) h.fill (0.0f);
    tpWrite = 0;
    maxTruePeak = 0.0f;
    corrLR = corrLL = corrRR = 0.0;

    momentaryOut = shortTermOut = integratedOut = truePeakOut = -INFINITY;
    lraOut = 0.0f;
    correlationOut = 0.0f;
}

float LoudnessMeter::energyToLufs (double energy) noexcept
{
    return energy > 0.0 ? static_cast<float> (-0.691 + 10.0 * std::log10 (energy)) : -INFINITY;
}

float LoudnessMeter::truePeakOf (int ch, float sample) noexcept
{
    auto& hist = tpHistory[(size_t) ch];
    hist[(size_t) tpWrite] = sample;

    float peakValue = std::abs (sample);
    for (int phase = 0; phase < tpPhases; ++phase)
    {
        const auto& c = tpCoefficients[(size_t) phase];
        float acc = 0.0f;
        int idx = tpWrite;
        for (int k = 0; k < tpTaps; ++k)
        {
            acc += c[(size_t) k] * hist[(size_t) idx];
            idx = idx == 0 ? tpTaps - 1 : idx - 1;
        }
        peakValue = juce::jmax (peakValue, std::abs (acc));
    }
    return peakValue;
}

void LoudnessMeter::process (const float* const* data, int numChannels, int numSamples) noexcept
{
    if (resetRequested.exchange (false))
        reset();

    const int chans = juce::jmin (channels, numChannels);

    for (int i = 0; i < numSamples; ++i)
    {
        double energy = 0.0;

        for (int ch = 0; ch < chans; ++ch)
        {
            const float x = data[ch][i];
            const double y = rlbFilter[(size_t) ch].process (preFilter[(size_t) ch].process (x));
            energy += y * y;
            maxTruePeak = juce::jmax (maxTruePeak, truePeakOf (ch, x));
        }

        tpWrite = (tpWrite + 1) % tpTaps;

        if (chans == 2)
        {
            const double l = data[0][i], r = data[1][i];
            corrLR += corrCoeff * (l * r - corrLR);
            corrLL += corrCoeff * (l * l - corrLL);
            corrRR += corrCoeff * (r * r - corrRR);
        }

        subBlockEnergy += energy;

        if (++subBlockPos >= subBlockLength)
            finishSubBlock();
    }

    truePeakOut.store (maxTruePeak > 0.0f ? juce::Decibels::gainToDecibels (maxTruePeak, -300.0f) : -INFINITY);

    if (chans == 2)
    {
        const double denom = std::sqrt (corrLL * corrRR);
        correlationOut.store (denom > 1e-12 ? static_cast<float> (juce::jlimit (-1.0, 1.0, corrLR / denom)) : 0.0f);
    }
}

void LoudnessMeter::finishSubBlock() noexcept
{
    recentSubBlocks[(size_t) recentWrite] = subBlockEnergy / subBlockLength;
    recentWrite = (recentWrite + 1) % static_cast<int> (recentSubBlocks.size());
    recentCount = juce::jmin (recentCount + 1, static_cast<int> (recentSubBlocks.size()));
    subBlockPos = 0;
    subBlockEnergy = 0.0;

    auto meanOfLast = [this] (int n)
    {
        double sum = 0.0;
        int idx = recentWrite;
        for (int k = 0; k < n; ++k)
        {
            idx = idx == 0 ? static_cast<int> (recentSubBlocks.size()) - 1 : idx - 1;
            sum += recentSubBlocks[(size_t) idx];
        }
        return sum / n;
    };

    auto binOf = [] (float lufs)
    {
        return juce::jlimit (0, histogramBins - 1, static_cast<int> ((lufs - histogramMin) / histogramStep));
    };
    auto binLufs = [] (int bin) { return histogramMin + (bin + 0.5f) * histogramStep; };
    auto binEnergy = [this] (int bin) { return binEnergies[(size_t) bin]; };

    // Momentary (400 ms) and integrated loudness
    if (recentCount >= 4)
    {
        const float m = energyToLufs (meanOfLast (4));
        momentaryOut.store (m);

        if (m >= histogramMin)
        {
            ++momentaryHistogram[(size_t) binOf (m)];
            ++momentaryCount;
            momentaryEnergySum += std::pow (10.0, (m + 0.691) / 10.0);

            const float relativeGate = energyToLufs (momentaryEnergySum / static_cast<double> (momentaryCount)) - 10.0f;
            double gatedSum = 0.0;
            juce::uint64 gatedCount = 0;
            for (int b = binOf (relativeGate); b < histogramBins; ++b)
            {
                if (const auto c = momentaryHistogram[(size_t) b]; c > 0 && binLufs (b) >= relativeGate)
                {
                    gatedSum += c * binEnergy (b);
                    gatedCount += c;
                }
            }
            if (gatedCount > 0)
                integratedOut.store (energyToLufs (gatedSum / static_cast<double> (gatedCount)));
        }
    }

    // Short-term (3 s) loudness and loudness range
    if (recentCount >= static_cast<int> (recentSubBlocks.size()))
    {
        const float s = energyToLufs (meanOfLast (static_cast<int> (recentSubBlocks.size())));
        shortTermOut.store (s);

        if (s >= histogramMin)
        {
            ++shortTermHistogram[(size_t) binOf (s)];

            // LRA (EBU Tech 3342): relative gate -20 LU, then 10th..95th percentile.
            double sum = 0.0;
            juce::uint64 count = 0;
            for (int b = 0; b < histogramBins; ++b)
                if (const auto c = shortTermHistogram[(size_t) b])
                {
                    sum += c * binEnergy (b);
                    count += c;
                }

            const float gate = energyToLufs (sum / static_cast<double> (count)) - 20.0f;
            juce::uint64 gatedCount = 0;
            for (int b = binOf (gate); b < histogramBins; ++b)
                gatedCount += shortTermHistogram[(size_t) b];

            if (gatedCount > 0)
            {
                auto percentile = [&] (double p)
                {
                    const auto target = static_cast<juce::uint64> (p * static_cast<double> (gatedCount - 1));
                    juce::uint64 seen = 0;
                    for (int b = binOf (gate); b < histogramBins; ++b)
                    {
                        seen += shortTermHistogram[(size_t) b];
                        if (seen > target)
                            return binLufs (b);
                    }
                    return binLufs (histogramBins - 1);
                };
                lraOut.store (percentile (0.95) - percentile (0.10));
            }
        }
    }
}

LoudnessReadings LoudnessMeter::getReadings() const noexcept
{
    LoudnessReadings r;
    r.momentary = momentaryOut.load();
    r.shortTerm = shortTermOut.load();
    r.integrated = integratedOut.load();
    r.loudnessRange = lraOut.load();
    r.truePeakDb = truePeakOut.load();
    r.correlation = correlationOut.load();
    return r;
}

} // namespace fermata
