#pragma once

#include <cmath>
#include <juce_core/juce_core.h>

namespace fermata
{

/** Fade and crossfade shapes.

    Each curve has a matching "complement": the gain applied to whatever material lies
    underneath a clip while it fades. Pairing a curve with its complement gives a
    crossfade with no level bump or dip:
      - linear, sCurve and exponential keep the summed *amplitude* constant
        (right for correlated material, e.g. two takes of the same passage from the same mics);
      - equalPower keeps the summed *power* constant (right for uncorrelated material).
*/
enum class FadeCurve
{
    linear      = 0,
    equalPower  = 1,
    sCurve      = 2,
    exponential = 3
};

inline FadeCurve fadeCurveFromInt (int v) noexcept
{
    return (v >= 0 && v <= 3) ? static_cast<FadeCurve> (v) : FadeCurve::equalPower;
}

inline const char* fadeCurveName (FadeCurve c) noexcept
{
    switch (c)
    {
        case FadeCurve::linear:      return "Linear";
        case FadeCurve::equalPower:  return "Equal power";
        case FadeCurve::sCurve:      return "S-curve";
        case FadeCurve::exponential: return "Exponential";
    }
    return "Equal power";
}

/** Gain of a fading-in clip at normalised position x (0 = start of fade, 1 = end). */
inline float fadeInGain (FadeCurve curve, float x) noexcept
{
    x = juce::jlimit (0.0f, 1.0f, x);

    switch (curve)
    {
        case FadeCurve::linear:      return x;
        case FadeCurve::equalPower:  return std::sin (x * juce::MathConstants<float>::halfPi);
        case FadeCurve::sCurve:      return 0.5f - 0.5f * std::cos (x * juce::MathConstants<float>::pi);
        case FadeCurve::exponential: return (std::pow (1000.0f, x) - 1.0f) / 999.0f; // linear in dB over 60 dB
    }

    return x;
}

/** True if the curve's complement preserves power rather than amplitude. */
inline bool isPowerComplementary (FadeCurve curve) noexcept
{
    return curve == FadeCurve::equalPower;
}

/** Gain for the material underneath a clip whose own gain is `presence`. */
inline float complementGain (float presence, bool powerLaw) noexcept
{
    presence = juce::jlimit (0.0f, 1.0f, presence);
    return powerLaw ? std::sqrt (1.0f - presence * presence) : 1.0f - presence;
}

} // namespace fermata
