#pragma once

#include <juce_core/juce_core.h>
#include <cmath>

/*  Pure, testable helpers shared by meters, faders and readouts.
    Nothing here touches the GUI, so these are unit-tested in tools/ui-gallery (--test).
*/
namespace fermata::ui
{

constexpr float silenceDb = -100.0f;

inline float gainToDb (float linearGain) noexcept
{
    return linearGain > 0.00001f ? 20.0f * std::log10 (linearGain) : silenceDb;
}

inline float dbToGain (float db) noexcept
{
    return db <= silenceDb ? 0.0f : std::pow (10.0f, db / 20.0f);
}

//==============================================================================
/** Fader and strip-meter law used on the Mix workspace.
    Returns the distance from the TOP of the travel, 0..1, so +6 dB is at the top.
    Breakpoints give the musically useful region (0 to -24 dB) most of the travel.
*/
struct FaderLaw
{
    static constexpr float maxDb = 6.0f;
    static constexpr float minDb = -90.0f;   // treated as -inf

    static float positionFromTop (float db) noexcept
    {
        constexpr float points[][2] = { { 6.0f, 0.00f }, { 0.0f, 0.18f }, { -6.0f, 0.32f }, { -12.0f, 0.46f },
                                        { -24.0f, 0.64f }, { -48.0f, 0.86f }, { -90.0f, 1.00f } };

        if (db >= points[0][0])
            return 0.0f;

        for (size_t i = 1; i < std::size (points); ++i)
        {
            const auto d1 = points[i - 1][0], p1 = points[i - 1][1];
            const auto d2 = points[i][0],     p2 = points[i][1];

            if (db >= d2)
                return p1 + (db - d1) / (d2 - d1) * (p2 - p1);
        }

        return 1.0f;
    }

    static float dbFromPositionFromTop (float pos) noexcept
    {
        constexpr float points[][2] = { { 6.0f, 0.00f }, { 0.0f, 0.18f }, { -6.0f, 0.32f }, { -12.0f, 0.46f },
                                        { -24.0f, 0.64f }, { -48.0f, 0.86f }, { -90.0f, 1.00f } };

        pos = juce::jlimit (0.0f, 1.0f, pos);

        for (size_t i = 1; i < std::size (points); ++i)
        {
            const auto d1 = points[i - 1][0], p1 = points[i - 1][1];
            const auto d2 = points[i][0],     p2 = points[i][1];

            if (pos <= p2)
                return d1 + (pos - p1) / (p2 - p1) * (d2 - d1);
        }

        return minDb;
    }
};

/** Linear-in-dB law for input meters: -60 dBFS at the left, 0 dBFS at the right. */
struct InputMeterLaw
{
    static constexpr float floorDb = -60.0f;

    static float proportion (float db) noexcept
    {
        return juce::jlimit (0.0f, 1.0f, (db - floorDb) / -floorDb);
    }
};

/** Where peaks should land when setting gain on the interface for a classical take:
    enough level to sit well above the noise floor, with 6 dB or more of headroom left for
    the loudest passage. */
struct GainTarget
{
    static constexpr float lowDb = -15.0f;
    static constexpr float highDb = -6.0f;
    static constexpr float aimDb = -12.0f;
};

//==============================================================================
/** Peak-programme style ballistics: instant attack, constant-rate fall, peak hold, clip latch. */
class MeterBallistics
{
public:
    MeterBallistics (double fallDbPerSecond = 20.0, double holdSeconds = 1.5)
        : fallRate (fallDbPerSecond), holdTime (holdSeconds) {}

    /** Feed one reading. `clipped` latches the clip indicator until resetClip(). */
    void update (float inputPeakDb, float inputRmsDb, bool clipped, double secondsSinceLastUpdate) noexcept
    {
        const auto fall = (float) (fallRate * secondsSinceLastUpdate);

        peak = juce::jmax (inputPeakDb, peak - fall);
        rms  = juce::jmax (inputRmsDb,  rms  - fall);

        holdAge += secondsSinceLastUpdate;

        if (inputPeakDb >= hold)
        {
            hold = inputPeakDb;
            holdAge = 0.0;
        }
        else if (holdAge >= holdTime)
        {
            hold = peak;   // drop to the falling level and hold again
            holdAge = 0.0;
        }

        const bool over = clipped || inputPeakDb >= -0.1f;

        if (over && ! wasOver)
            ++clipCount;

        clip = clip || over;
        wasOver = over;

        peak = juce::jmax (peak, silenceDb);
        rms  = juce::jmax (rms,  silenceDb);
    }

    void resetClip() noexcept    { clip = false; wasOver = false; clipCount = 0; }
    void reset() noexcept        { peak = rms = hold = silenceDb; holdAge = 0.0; resetClip(); }

    float getPeakDb() const noexcept   { return peak; }
    float getRmsDb() const noexcept    { return rms; }
    float getHoldDb() const noexcept   { return hold; }
    bool isClipLatched() const noexcept { return clip; }
    int getClipCount() const noexcept  { return clipCount; }

private:
    double fallRate, holdTime;
    float peak = silenceDb, rms = silenceDb, hold = silenceDb;
    double holdAge = 0.0;
    bool clip = false, wasOver = false;
    int clipCount = 0;
};

//==============================================================================
/** Plain-language advice for setting gain on the interface, from the held peak. */
struct GainAdvice
{
    enum class Kind { noSignal, low, healthy, hot, clipping };

    Kind kind = Kind::noSignal;
    int suggestedChangeDb = 0;   // positive: add gain; negative: remove gain
    juce::String text;

    static GainAdvice forPeak (float heldPeakDb, bool clipLatched)
    {
        GainAdvice a;

        if (clipLatched || heldPeakDb >= -1.0f)
        {
            a.kind = Kind::clipping;
            a.suggestedChangeDb = -juce::jmax (6, juce::roundToInt (heldPeakDb - GainTarget::aimDb));
            a.text = "Clipping. Lower the gain on the interface by at least " + juce::String (-a.suggestedChangeDb) + " dB.";
        }
        else if (heldPeakDb < -60.0f)
        {
            a.kind = Kind::noSignal;
            a.text = "No signal yet. Play a few notes to check the level.";
        }
        else if (heldPeakDb < GainTarget::lowDb)
        {
            a.kind = Kind::low;
            a.suggestedChangeDb = juce::roundToInt (GainTarget::aimDb - heldPeakDb);
            a.text = "A little low. Add about " + juce::String (a.suggestedChangeDb) + " dB on the interface.";
        }
        else if (heldPeakDb <= GainTarget::highDb)
        {
            a.kind = Kind::healthy;
            a.text = "Healthy. Peaks sit in the gold target zone.";
        }
        else
        {
            a.kind = Kind::hot;
            a.suggestedChangeDb = -juce::roundToInt (heldPeakDb - GainTarget::aimDb);
            a.text = "Hot. Lower the gain on the interface by about " + juce::String (-a.suggestedChangeDb) + " dB.";
        }

        return a;
    }
};

//==============================================================================
/** "02:27.418" under an hour, "1:02:27.418" above. Negative positions get a leading minus. */
inline juce::String formatTimecode (juce::int64 samples, double sampleRate)
{
    if (sampleRate <= 0.0)
        return "--:--.---";

    const bool negative = samples < 0;
    const auto totalMs = (juce::int64) std::llround ((double) std::abs (samples) * 1000.0 / sampleRate);
    const auto ms = (int) (totalMs % 1000);
    const auto totalSeconds = totalMs / 1000;
    const auto s = (int) (totalSeconds % 60);
    const auto m = (int) ((totalSeconds / 60) % 60);
    const auto h = (int) (totalSeconds / 3600);

    juce::String out = negative ? "-" : "";

    if (h > 0)
        out << h << ":" << juce::String (m).paddedLeft ('0', 2);
    else
        out << juce::String (m).paddedLeft ('0', 2);

    out << ":" << juce::String (s).paddedLeft ('0', 2) << "." << juce::String (ms).paddedLeft ('0', 3);
    return out;
}

/** Signed dB readout with a true minus sign: "−9.4", "+2.0", "−∞". */
inline juce::String formatDb (float db, int decimals = 1)
{
    if (db <= silenceDb + 0.5f)
        return juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92\xe2\x88\x9e"));

    auto s = juce::String (std::abs (db), decimals);

    const bool roundsToZero = ! (s.getDoubleValue() > 0.0);

    if (db < 0.0f && ! roundsToZero)
        return juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")) + s;

    return (db > 0.0f && ! roundsToZero ? "+" : "") + s;
}

} // namespace fermata::ui
