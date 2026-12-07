#pragma once

#include "../Theme/FermataTheme.h"
#include "Icons.h"

namespace fermata::ui
{

//==============================================================================
/** A row of mutually exclusive segments. `pill` is the workspace switcher in the header;
    `rounded` is the smaller tool/option switch used in panels ("Equal power | Linear").
*/
class SegmentedControl : public juce::Component
{
public:
    enum class Style { pill, rounded };

    explicit SegmentedControl (Style = Style::rounded);
    ~SegmentedControl() override;

    void setItems (const juce::StringArray& items);
    void setItemDot (int index, juce::Colour);           // e.g. the red dot on "Record"
    void setItemTooltip (int index, const juce::String&);

    /** Draws a thin rule after this item, separating a group (e.g. Practice from the session
        workspaces). -1 = none. */
    void setDividerAfter (int index);

    void setSelectedIndex (int index, juce::NotificationType = juce::sendNotificationSync);
    int getSelectedIndex() const noexcept { return selected; }
    int getIdealWidth() const;

    std::function<void (int)> onChange;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Segment;
    Style style;
    juce::OwnedArray<Segment> segments;
    int selected = 0;
    int dividerAfter = -1;

    int gapAfter (int index) const noexcept;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SegmentedControl)
};

//==============================================================================
/** Circular transport-style button with an icon. Always give it a tooltip. */
class RoundIconButton : public juce::Button
{
public:
    RoundIconButton (const juce::String& name, const icons::Icon&, bool prominent = false);

    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    const icons::Icon& icon;
    bool prominent;
};

/** The record button. Toggle state on = recording: red ring and a soft glow. */
class RecordButton : public juce::Button
{
public:
    RecordButton();
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;
};

/** Small round arm button on an input card. */
class ArmButton : public juce::Button
{
public:
    ArmButton();
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;
};

//==============================================================================
/** "Recording take 14", "On target", "Armed · ready". */
class StatusPill : public juce::Component
{
public:
    enum class Tone { neutral, recording, good, accent };

    void set (const juce::String& text, Tone);
    int getIdealWidth() const;
    void paint (juce::Graphics&) override;

private:
    juce::String text;
    Tone tone = Tone::neutral;
};

//==============================================================================
/** Rotary control with a caption and a value line underneath ("Hall / −8 dB"). */
class Knob : public juce::Component
{
public:
    Knob (const juce::String& caption, double min, double max, double initial, bool bipolar = false);

    juce::Slider& getSlider() noexcept { return slider; }
    void setValueFormatter (std::function<juce::String (double)>);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::String caption;
    juce::Slider slider;
    std::function<juce::String (double)> formatter;
};

/** Channel fader using the Fermata fader law (+6 dB at the top, −∞ at the bottom).
    Double-click returns to 0 dB. The value is in dB.
*/
class Fader : public juce::Slider
{
public:
    Fader();

    /** Y position (in this component) of a level in dB; use it to align scales and meters. */
    float getYForDb (float db) const;

    void paint (juce::Graphics&) override;
};

//==============================================================================
/** Edits a name in place: a text field over the name, Return or clicking away commits,
    Escape cancels. Used for track names on input cards and mixer strips. */
class InlineRename
{
public:
    InlineRename() = default;
    ~InlineRename();

    std::function<void (const juce::String&)> onCommit;

    void begin (juce::Component& parent, juce::Rectangle<int> area, const juce::String& text, const juce::Font&);
    bool isActive() const noexcept { return editor != nullptr; }

private:
    void finish (bool commit);
    std::unique_ptr<juce::TextEditor> editor;
};

} // namespace fermata::ui
