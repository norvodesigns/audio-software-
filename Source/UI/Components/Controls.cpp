#include "Controls.h"
#include "../Theme/FermataLookAndFeel.h"
#include "../Model/AudioMath.h"

namespace fermata::ui
{

//==============================================================================
class SegmentedControl::Segment : public juce::Button
{
public:
    Segment (SegmentedControl& o, const juce::String& label) : juce::Button (label), owner (o)
    {
        setClickingTogglesState (true);
        setRadioGroupId (0x5e6);
        setTitle (label);
    }

    int getIdealWidth() const
    {
        const auto font = Typography::ui (13.0f, Weight::medium);
        const auto textWidth = juce::GlyphArrangement::getStringWidthInt (font, getButtonText());
        const auto padding = owner.style == Style::pill ? 32 : 24;
        return textWidth + padding + (dot.isTransparent() ? 0 : 14);
    }

    void paintButton (juce::Graphics& g, bool isHighlighted, bool) override
    {
        auto r = getLocalBounds().toFloat();
        const auto on = getToggleState();
        const auto corner = owner.style == Style::pill ? r.getHeight() * 0.5f : 7.0f;

        if (on)
        {
            g.setColour (palette::brassWash);
            g.fillRoundedRectangle (r, corner);
        }

        g.setFont (Typography::ui (13.0f, on ? Weight::medium : Weight::regular));
        const auto textWidth = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), getButtonText());
        const auto dotSpace = dot.isTransparent() ? 0.0f : 14.0f;
        auto content = r.withSizeKeepingCentre (textWidth + dotSpace, r.getHeight());

        if (! dot.isTransparent())
        {
            g.setColour (dot);
            g.fillEllipse (content.removeFromLeft (dotSpace).withSizeKeepingCentre (7.0f, 7.0f).translated (-3.0f, 0.0f));
        }

        g.setColour (on ? palette::brass : (isHighlighted ? palette::text : palette::textMuted));
        g.drawText (getButtonText(), content, juce::Justification::centred, false);

        if (hasKeyboardFocus (false))
        {
            g.setColour (palette::brass.withAlpha (0.8f));
            g.drawRoundedRectangle (r.reduced (1.0f), corner, 1.5f);
        }
    }

    juce::Colour dot { juce::Colours::transparentBlack };

private:
    SegmentedControl& owner;
};

SegmentedControl::SegmentedControl (Style s) : style (s)
{
    setTitle ("Options");
}

SegmentedControl::~SegmentedControl() = default;

void SegmentedControl::setItems (const juce::StringArray& items)
{
    segments.clear();

    for (int i = 0; i < items.size(); ++i)
    {
        auto* seg = segments.add (new Segment (*this, items[i]));
        seg->onClick = [this, i] { if (segments[i]->getToggleState()) setSelectedIndex (i); };
        addAndMakeVisible (seg);
    }

    setSelectedIndex (juce::jlimit (0, juce::jmax (0, items.size() - 1), selected), juce::dontSendNotification);
    resized();
}

void SegmentedControl::setItemDot (int index, juce::Colour c)
{
    if (auto* s = segments[index])
    {
        s->dot = c;
        resized();
        s->repaint();
    }
}

void SegmentedControl::setItemTooltip (int index, const juce::String& tip)
{
    if (auto* s = segments[index])
        s->setTooltip (tip);
}

void SegmentedControl::setDividerAfter (int index)
{
    dividerAfter = index;
    resized();
    repaint();
}

int SegmentedControl::gapAfter (int index) const noexcept
{
    return index == dividerAfter ? 4 + 1 + 4 : 2;
}

void SegmentedControl::setSelectedIndex (int index, juce::NotificationType notification)
{
    if (! juce::isPositiveAndBelow (index, segments.size()))
        return;

    const auto changed = index != selected;
    selected = index;
    segments[index]->setToggleState (true, juce::dontSendNotification);

    if (changed && notification != juce::dontSendNotification && onChange)
        onChange (index);
}

int SegmentedControl::getIdealWidth() const
{
    int w = 8;

    for (int i = 0; i < segments.size(); ++i)
        w += segments[i]->getIdealWidth() + (i + 1 < segments.size() ? gapAfter (i) : 2);

    return w;
}

void SegmentedControl::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    const auto corner = style == Style::pill ? r.getHeight() * 0.5f : radius::inner;
    g.setColour (palette::raised);
    g.fillRoundedRectangle (r, corner);
    g.setColour (palette::line);
    g.drawRoundedRectangle (r, corner, 1.0f);

    if (auto* before = segments[dividerAfter]; before != nullptr && dividerAfter + 1 < segments.size())
    {
        const auto x = (float) before->getRight() + 4.0f;
        const auto cy = r.getCentreY();
        g.setColour (palette::lineStrong);
        g.fillRect (juce::Rectangle<float> (x, cy - 9.0f, 1.0f, 18.0f));
    }
}

void SegmentedControl::resized()
{
    auto r = getLocalBounds().reduced (3);
    const auto ideal = getIdealWidth() - 8;
    const auto stretch = ideal > 0 ? juce::jmax (1.0f, (float) r.getWidth() / (float) ideal) : 1.0f;

    for (int i = 0; i < segments.size(); ++i)
    {
        if (i > 0)
            r.removeFromLeft (gapAfter (i - 1));

        segments[i]->setBounds (r.removeFromLeft (juce::roundToInt ((float) segments[i]->getIdealWidth() * stretch)));
    }
}

//==============================================================================
RoundIconButton::RoundIconButton (const juce::String& name, const icons::Icon& i, bool p)
    : juce::Button (name), icon (i), prominent (p)
{
    setTitle (name);
    setTooltip (name);
}

void RoundIconButton::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    auto r = getLocalBounds().toFloat();
    const auto d = juce::jmin (r.getWidth(), r.getHeight()) - 1.0f;
    auto circle = r.withSizeKeepingCentre (d, d);
    const auto on = getToggleState();

    g.setColour (prominent ? palette::controlHi : palette::raised);
    if (isDown) g.setColour (palette::control);
    g.fillEllipse (circle);

    g.setColour (on ? palette::brassBorder : (isHighlighted ? palette::lineStrong.brighter (0.15f) : (prominent ? palette::lineStrong : palette::line)));
    g.drawEllipse (circle, 1.0f);

    const auto iconColour = on ? palette::brass : (prominent || isHighlighted ? palette::text : palette::textMuted);
    icons::draw (g, icon, circle.withSizeKeepingCentre (d * 0.36f, d * 0.36f), iconColour);

    if (hasKeyboardFocus (false))
    {
        g.setColour (palette::brass.withAlpha (0.8f));
        g.drawEllipse (circle.expanded (2.0f), 1.5f);
    }
}

//==============================================================================
RecordButton::RecordButton() : juce::Button ("Record")
{
    setTitle ("Record");
    setTooltip ("Record (R)");
    setClickingTogglesState (false);
}

void RecordButton::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    auto r = getLocalBounds().toFloat();
    const auto on = getToggleState();
    const auto d = juce::jmin (r.getWidth(), r.getHeight()) - (on ? 16.0f : 4.0f);
    auto circle = r.withSizeKeepingCentre (d, d);

    if (on)
    {
        for (int i = 3; i >= 1; --i)
        {
            const auto grow = (float) i * 4.0f;
            g.setColour (palette::record.withAlpha (0.05f * (float) (4 - i)));
            g.fillEllipse (circle.expanded (grow));
        }
    }

    g.setColour (isDown ? palette::recordWash : palette::recordDeep);
    g.fillEllipse (circle);
    g.setColour (on ? palette::record : (isHighlighted ? palette::record.withAlpha (0.7f) : palette::recordEdge));
    g.drawEllipse (circle.reduced (1.0f), 2.0f);

    g.setColour (palette::record);
    g.fillEllipse (circle.withSizeKeepingCentre (d * 0.4f, d * 0.4f));

    if (hasKeyboardFocus (false))
    {
        g.setColour (palette::brass.withAlpha (0.8f));
        g.drawEllipse (circle.expanded (3.0f), 1.5f);
    }
}

//==============================================================================
ArmButton::ArmButton() : juce::Button ("Arm input")
{
    setClickingTogglesState (true);
    setTitle ("Arm input for recording");
    setTooltip ("Arm this input for recording");
}

void ArmButton::paintButton (juce::Graphics& g, bool isHighlighted, bool)
{
    auto r = getLocalBounds().toFloat();
    const auto d = juce::jmin (r.getWidth(), r.getHeight()) - 1.0f;
    auto circle = r.withSizeKeepingCentre (d, d);
    const auto on = getToggleState();

    g.setColour (on ? palette::recordWash : palette::raised);
    g.fillEllipse (circle);
    g.setColour (on ? palette::recordEdge : (isHighlighted ? palette::lineStrong : palette::line));
    g.drawEllipse (circle, 1.0f);
    g.setColour (on ? palette::record : palette::textSubtle);
    g.fillEllipse (circle.withSizeKeepingCentre (d * 0.34f, d * 0.34f));
}

//==============================================================================
void StatusPill::set (const juce::String& t, Tone newTone)
{
    if (t != text || newTone != tone)
    {
        text = t;
        tone = newTone;
        setTitle (text);
        repaint();
    }
}

int StatusPill::getIdealWidth() const
{
    const auto font = Typography::ui (13.0f, Weight::medium);
    return juce::GlyphArrangement::getStringWidthInt (font, text) + (tone == Tone::recording ? 40 : 26);
}

void StatusPill::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    juce::Colour bg = palette::control, fg = palette::textMuted;

    switch (tone)
    {
        case Tone::recording: bg = palette::recordWash; fg = palette::recordText; break;
        case Tone::good:      bg = palette::signalWash; fg = palette::signalText; break;
        case Tone::accent:    bg = palette::brassTint;  fg = palette::brass;      break;
        case Tone::neutral:   break;
    }

    g.setColour (bg);
    g.fillRoundedRectangle (r, r.getHeight() * 0.5f);

    auto content = r.reduced (12.0f, 0.0f);

    if (tone == Tone::recording)
    {
        g.setColour (palette::record);
        g.fillEllipse (content.removeFromLeft (8.0f).withSizeKeepingCentre (8.0f, 8.0f));
        content.removeFromLeft (8.0f);
    }

    g.setColour (fg);
    g.setFont (Typography::ui (13.0f, tone == Tone::neutral ? Weight::regular : Weight::medium));
    g.drawText (text, content, juce::Justification::centredLeft, true);
}

//==============================================================================
Knob::Knob (const juce::String& c, double min, double max, double initial, bool bipolar) : caption (c)
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    slider.setRange (min, max);
    slider.setValue (initial, juce::dontSendNotification);
    slider.setDoubleClickReturnValue (true, bipolar ? (min + max) * 0.5 : initial);
    slider.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    slider.setTitle (caption);
    slider.onValueChange = [this] { repaint(); };
    FermataLookAndFeel::setBipolar (slider, bipolar);
    addAndMakeVisible (slider);
}

void Knob::setValueFormatter (std::function<juce::String (double)> f)
{
    formatter = std::move (f);
    repaint();
}

void Knob::paint (juce::Graphics& g)
{
    auto r = getLocalBounds();
    r.removeFromTop (r.getHeight() - 30);

    g.setColour (palette::textSubtle);
    g.setFont (Typography::ui (11.0f));
    g.drawText (caption, r.removeFromTop (15), juce::Justification::centred, true);

    g.setColour (palette::text);
    g.setFont (Typography::numeric (11.0f));
    g.drawText (formatter ? formatter (slider.getValue()) : juce::String (slider.getValue(), 1),
                r, juce::Justification::centred, true);
}

void Knob::resized()
{
    auto r = getLocalBounds();
    r.removeFromBottom (30);
    slider.setBounds (r.withSizeKeepingCentre (juce::jmin (r.getWidth(), r.getHeight()), juce::jmin (r.getWidth(), r.getHeight())));
}

//==============================================================================
Fader::Fader()
{
    setSliderStyle (juce::Slider::LinearVertical);
    setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    getProperties().set ("fermataFader", true);

    juce::NormalisableRange<double> range (FaderLaw::minDb, FaderLaw::maxDb,
        [] (double, double, double p) { return (double) FaderLaw::dbFromPositionFromTop (1.0f - (float) p); },
        [] (double, double, double db) { return 1.0 - (double) FaderLaw::positionFromTop ((float) db); });

    setNormalisableRange (range);
    setValue (0.0, juce::dontSendNotification);
    setDoubleClickReturnValue (true, 0.0);
    setTitle ("Fader");
    setTextValueSuffix (" dB");
}

float Fader::getYForDb (float db) const
{
    return (float) getPositionOfValue ((double) db);
}

void Fader::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    const auto cx = r.getCentreX();

    g.setColour (palette::control);
    g.fillRoundedRectangle (juce::Rectangle<float> (4.0f, r.getHeight()).withCentre ({ cx, r.getCentreY() }), 2.0f);

    const auto y = getYForDb ((float) getValue());
    auto cap = juce::Rectangle<float> (42.0f, 22.0f).withCentre ({ cx, y });

    juce::DropShadow (juce::Colours::black.withAlpha (0.45f), 10, { 0, 4 }).drawForRectangle (g, cap.toNearestInt());

    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2e3138), cap.getX(), cap.getY(),
                                             juce::Colour (0xff1e2025), cap.getX(), cap.getBottom(), false));
    g.fillRoundedRectangle (cap, 6.0f);
    g.setColour (isMouseOverOrDragging() ? palette::brassBorder : juce::Colour (0xff3a3d45));
    g.drawRoundedRectangle (cap.reduced (0.5f), 6.0f, 1.0f);
    g.setColour (palette::brass);
    g.fillRect (cap.reduced (6.0f, 0.0f).withHeight (1.0f).withCentre (cap.getCentre()));

    if (hasKeyboardFocus (false))
    {
        g.setColour (palette::brass.withAlpha (0.8f));
        g.drawRoundedRectangle (cap.expanded (2.0f), 7.0f, 1.5f);
    }
}

//==============================================================================
InlineRename::~InlineRename()
{
    editor = nullptr;
}

void InlineRename::begin (juce::Component& parent, juce::Rectangle<int> area, const juce::String& text, const juce::Font& font)
{
    finish (false);

    editor = std::make_unique<juce::TextEditor>();
    editor->setFont (font);
    editor->setText (text, false);
    editor->setIndents (6, 0);
    editor->setJustification (juce::Justification::centredLeft);
    editor->setBounds (area.expanded (6, 4));
    editor->onReturnKey = [this] { finish (true); };
    editor->onEscapeKey = [this] { finish (false); };
    editor->onFocusLost = [this] { finish (true); };
    parent.addAndMakeVisible (*editor);
    editor->grabKeyboardFocus();
    editor->selectAll();
}

void InlineRename::finish (bool commit)
{
    if (editor == nullptr)
        return;

    const auto text = editor->getText().trim();

    // The editor may be inside one of its own callbacks, so it is deleted later.
    auto* old = editor.release();
    old->setVisible (false);
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<juce::TextEditor> (old)] { delete safe.getComponent(); });

    if (commit && text.isNotEmpty() && onCommit)
        onCommit (text);
}

} // namespace fermata::ui
