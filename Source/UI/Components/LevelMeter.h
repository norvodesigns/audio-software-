#pragma once

#include "../Theme/FermataTheme.h"
#include "../Model/AudioMath.h"
#include "../Model/UiModel.h"

namespace fermata::ui
{

/** A peak meter with RMS edge, 1.5 s peak hold and clip latch.

    Horizontal meters use the input law (-60..0 dBFS, linear in dB) and can show the gold
    gain target zone (-18 to -6 dBFS). Vertical meters use the fader law so they line up with
    the fader scale beside them on a mixer strip.

    The meter polls its MeterSource on every display refresh (VBlankAttachment), so meters
    stay smooth and in step with each other without a timer per meter.
*/
class LevelMeter : public juce::Component
{
public:
    enum class Orientation { horizontal, vertical };

    explicit LevelMeter (Orientation = Orientation::horizontal);

    void setSource (MeterSource source);
    void setShowsTargetZone (bool);

    /** Feeds a reading directly (used when there is no source, and for snapshots). */
    void pushReading (const MeterReading&, double secondsSinceLast);

    /** Pulls one reading from the source, if any. Called on every display refresh. */
    void poll (double secondsSinceLast);

    /** Polls every LevelMeter inside `root` (used for offscreen snapshots and tests). */
    static void pollAllIn (juce::Component& root, double secondsSinceLast);

    void resetClip();
    const MeterBallistics& getBallistics() const noexcept   { return ballistics; }

    /** Called after each update so owners can refresh numeric readouts. */
    std::function<void()> onLevelsChanged;

    void paint (juce::Graphics&) override;

private:
    void tick (double timestampSeconds);
    void paintHorizontal (juce::Graphics&, juce::Rectangle<float>);
    void paintVertical (juce::Graphics&, juce::Rectangle<float>);

    Orientation orientation;
    MeterSource source;
    MeterBallistics ballistics { motion::meterFallDbPerSecond, motion::peakHoldSeconds };
    bool showTargetZone = false;
    double lastTimestamp = 0.0;
    juce::VBlankAttachment vblank;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LevelMeter)
};

/** Two vertical meters side by side for a stereo strip. */
class StereoMeter : public juce::Component
{
public:
    StereoMeter();
    void setSources (MeterSource left, MeterSource right);
    void pushReadings (const MeterReading& left, const MeterReading& right, double secondsSinceLast);
    void resized() override;

private:
    LevelMeter left { LevelMeter::Orientation::vertical }, right { LevelMeter::Orientation::vertical };
};

} // namespace fermata::ui
