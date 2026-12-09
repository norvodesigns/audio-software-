#include "FermataLookAndFeel.h"

namespace fermata::ui
{

static const juce::Identifier bipolarProperty { "fermataBipolar" };

FermataLookAndFeel::FermataLookAndFeel()
{
    using namespace juce;

    if (auto face = Typography::defaultTypeface())
        setDefaultSansSerifTypeface (face);

    setColour (ResizableWindow::backgroundColourId, palette::ground);
    setColour (DocumentWindow::textColourId,        palette::text);

    setColour (TextButton::buttonColourId,   palette::raised);
    setColour (TextButton::buttonOnColourId, palette::brassWash);
    setColour (TextButton::textColourOffId,  palette::text);
    setColour (TextButton::textColourOnId,   palette::brass);
    setColour (ToggleButton::textColourId,   palette::textMuted);
    setColour (ToggleButton::tickColourId,   palette::brassInk);

    setColour (Label::textColourId,       palette::text);
    setColour (Label::backgroundColourId, Colours::transparentBlack);

    setColour (TextEditor::backgroundColourId,     palette::raised);
    setColour (TextEditor::textColourId,           palette::text);
    setColour (TextEditor::outlineColourId,        palette::line);
    setColour (TextEditor::focusedOutlineColourId, palette::brass);
    setColour (TextEditor::highlightColourId,      palette::brass.withAlpha (0.25f));
    setColour (TextEditor::highlightedTextColourId, palette::text);
    setColour (CaretComponent::caretColourId,      palette::brass);

    setColour (ComboBox::backgroundColourId, palette::raised);
    setColour (ComboBox::textColourId,       palette::text);
    setColour (ComboBox::outlineColourId,    palette::line);
    setColour (ComboBox::arrowColourId,      palette::textMuted);
    setColour (ComboBox::focusedOutlineColourId, palette::brass);

    setColour (PopupMenu::backgroundColourId,            palette::controlHi);
    setColour (PopupMenu::textColourId,                  palette::text);
    setColour (PopupMenu::highlightedBackgroundColourId, palette::brassWash);
    setColour (PopupMenu::highlightedTextColourId,       palette::brass);

    setColour (Slider::backgroundColourId,          palette::control);
    setColour (Slider::trackColourId,               palette::brass);
    setColour (Slider::thumbColourId,               palette::text);
    setColour (Slider::rotarySliderFillColourId,    palette::brass);
    setColour (Slider::rotarySliderOutlineColourId, palette::line);
    setColour (Slider::textBoxTextColourId,         palette::text);
    setColour (Slider::textBoxOutlineColourId,      Colours::transparentBlack);

    setColour (ScrollBar::thumbColourId,        palette::lineStrong);
    setColour (TooltipWindow::backgroundColourId, palette::controlHi);
    setColour (TooltipWindow::textColourId,       palette::text);
    setColour (TooltipWindow::outlineColourId,    palette::lineStrong);

    setColour (AlertWindow::backgroundColourId, palette::raised);
    setColour (AlertWindow::textColourId,       palette::text);
    setColour (AlertWindow::outlineColourId,    palette::lineStrong);
}

void FermataLookAndFeel::setBipolar (juce::Slider& s, bool shouldBeBipolar)
{
    s.getProperties().set (bipolarProperty, shouldBeBipolar);
    s.repaint();
}

//==============================================================================
juce::Font FermataLookAndFeel::getTextButtonFont (juce::TextButton& b, int)
{
    return Typography::ui (13.0f, getVariant (b) == ButtonVariant::primary ? Weight::semibold : Weight::regular);
}

void FermataLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&,
                                               bool isHighlighted, bool isDown)
{
    auto area = b.getLocalBounds().toFloat().reduced (0.5f);
    const auto r = radius::control;
    const auto on = b.getToggleState();

    juce::Colour fill, border;

    switch (getVariant (b))
    {
        case ButtonVariant::primary:
            fill = isHighlighted ? palette::brassHover : palette::brass;
            border = fill;
            break;

        case ButtonVariant::quiet:
            fill = on ? palette::brassWash : (isHighlighted ? palette::raised : juce::Colours::transparentBlack);
            border = juce::Colours::transparentBlack;
            break;

        case ButtonVariant::danger:
            fill = palette::recordWash;
            border = palette::recordEdge;
            break;

        case ButtonVariant::chipGold:
            fill = on ? palette::brassTint : palette::raised;
            border = on ? palette::brassBorder : palette::line;
            break;

        case ButtonVariant::secondary:
            fill = on ? palette::brassWash : palette::raised;
            border = on ? palette::brassBorder : (isHighlighted ? palette::lineStrong : palette::line);
            break;
    }

    if (isDown)
        fill = fill.darker (0.15f);

    if (! b.isEnabled())
        fill = fill.withMultipliedAlpha (0.5f);

    g.setColour (fill);
    g.fillRoundedRectangle (area, r);

    if (! border.isTransparent())
    {
        g.setColour (border);
        g.drawRoundedRectangle (area, r, 1.0f);
    }

    if (b.hasKeyboardFocus (false) && ! b.isMouseButtonDown())
    {
        g.setColour (palette::brass.withAlpha (0.8f));
        g.drawRoundedRectangle (area.expanded (1.5f), r + 1.5f, 1.5f);
    }
}

void FermataLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool isHighlighted, bool)
{
    const auto variant = getVariant (b);
    const auto on = b.getToggleState();

    juce::Colour colour = palette::text;

    if (variant == ButtonVariant::primary)                 colour = palette::brassInk;
    else if (variant == ButtonVariant::danger)             colour = palette::recordText;
    else if (on)                                           colour = palette::brass;
    else if (variant == ButtonVariant::quiet && b.isColourSpecified (juce::TextButton::textColourOffId))
        colour = isHighlighted ? b.findColour (juce::TextButton::textColourOffId).brighter (0.25f) : b.findColour (juce::TextButton::textColourOffId);
    else if (variant == ButtonVariant::quiet
          || variant == ButtonVariant::chipGold)           colour = isHighlighted ? palette::text : palette::textMuted;

    if (! b.isEnabled())
        colour = colour.withMultipliedAlpha (0.5f);

    g.setColour (colour);
    g.setFont (getTextButtonFont (b, b.getHeight()));
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (10, 0), juce::Justification::centred, 1);
}

void FermataLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool isHighlighted, bool isDown)
{
    const auto box = 16.0f;
    const auto y = (float) b.getHeight() * 0.5f - box * 0.5f;

    drawTickBox (g, b, 0.0f, y, box, box, b.getToggleState(), b.isEnabled(), isHighlighted, isDown);

    g.setColour (b.findColour (juce::ToggleButton::textColourId).withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.5f));
    g.setFont (Typography::ui (13.0f));
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().withTrimmedLeft ((int) box + 10),
                      juce::Justification::centredLeft, 1);
}

void FermataLookAndFeel::drawTickBox (juce::Graphics& g, juce::Component&, float x, float y, float w, float h,
                                      bool ticked, bool isEnabled, bool isHighlighted, bool)
{
    juce::Rectangle<float> r (x, y, w, h);

    if (ticked)
    {
        g.setColour (palette::brass.withMultipliedAlpha (isEnabled ? 1.0f : 0.5f));
        g.fillRoundedRectangle (r, 4.0f);

        juce::Path tick;
        tick.startNewSubPath (r.getX() + w * 0.25f, r.getCentreY());
        tick.lineTo (r.getX() + w * 0.43f, r.getY() + h * 0.70f);
        tick.lineTo (r.getRight() - w * 0.22f, r.getY() + h * 0.30f);
        g.setColour (palette::brassInk);
        g.strokePath (tick, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    else
    {
        g.setColour (palette::raised);
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (isHighlighted ? palette::lineStrong : palette::line);
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
    }
}

//==============================================================================
void FermataLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float pos,
                                           float startAngle, float endAngle, juce::Slider& s)
{
    auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat();
    const auto size = juce::jmin (bounds.getWidth(), bounds.getHeight());
    const auto centre = bounds.getCentre();
    const auto arcRadius = size * 0.5f - 2.0f;
    const auto stroke = juce::jmax (2.0f, size * 0.065f);
    const auto valueAngle = startAngle + pos * (endAngle - startAngle);
    const bool bipolar = (bool) s.getProperties().getWithDefault (bipolarProperty, false);

    auto arc = [&] (float from, float to)
    {
        juce::Path p;
        p.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, from, to, true);
        return p;
    };

    const juce::PathStrokeType strokeType (stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    g.setColour (palette::line);
    g.strokePath (arc (startAngle, endAngle), strokeType);

    const auto from = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;

    if (std::abs (valueAngle - from) > 0.01f)
    {
        g.setColour (s.isEnabled() ? palette::brass : palette::textSubtle);
        g.strokePath (arc (juce::jmin (from, valueAngle), juce::jmax (from, valueAngle)), strokeType);
    }

    const auto bodyRadius = arcRadius * 0.68f;
    g.setColour (palette::controlHi);
    g.fillEllipse (juce::Rectangle<float> (bodyRadius * 2.0f, bodyRadius * 2.0f).withCentre (centre));
    g.setColour (s.isMouseOverOrDragging() ? palette::brassBorder : palette::lineStrong);
    g.drawEllipse (juce::Rectangle<float> (bodyRadius * 2.0f, bodyRadius * 2.0f).withCentre (centre), 1.0f);

    const auto pointerEnd = centre.getPointOnCircumference (bodyRadius * 0.78f, valueAngle);
    g.setColour (palette::text);
    g.drawLine ({ centre, pointerEnd }, 1.6f);
}

void FermataLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                           float minPos, float maxPos, juce::Slider::SliderStyle style, juce::Slider& s)
{
    if (style != juce::Slider::LinearHorizontal && style != juce::Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos, minPos, maxPos, style, s);
        return;
    }

    const bool horizontal = style == juce::Slider::LinearHorizontal;
    auto area = juce::Rectangle<int> (x, y, width, height).toFloat();
    const auto track = 4.0f;

    auto trackRect = horizontal ? area.withSizeKeepingCentre (area.getWidth(), track)
                                : area.withSizeKeepingCentre (track, area.getHeight());

    g.setColour (palette::control);
    g.fillRoundedRectangle (trackRect, track * 0.5f);

    auto filled = horizontal ? trackRect.withRight (sliderPos) : trackRect.withTop (sliderPos);
    g.setColour (s.isEnabled() ? palette::brass : palette::textSubtle);
    g.fillRoundedRectangle (filled, track * 0.5f);

    const auto thumb = horizontal ? juce::Point<float> (sliderPos, trackRect.getCentreY())
                                  : juce::Point<float> (trackRect.getCentreX(), sliderPos);
    const auto d = 14.0f;
    g.setColour (palette::text);
    g.fillEllipse (juce::Rectangle<float> (d, d).withCentre (thumb));
    g.setColour (palette::brass);
    g.drawEllipse (juce::Rectangle<float> (d, d).withCentre (thumb), 1.5f);
}

//==============================================================================
void FermataLookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool,
                                       int, int, int, int, juce::ComboBox& box)
{
    juce::Rectangle<float> r (0.0f, 0.0f, (float) width, (float) height);
    r = r.reduced (0.5f);

    g.setColour (palette::raised);
    g.fillRoundedRectangle (r, radius::control);
    g.setColour (box.hasKeyboardFocus (true) ? palette::brass : (box.isMouseOver (true) ? palette::lineStrong : palette::line));
    g.drawRoundedRectangle (r, radius::control, 1.0f);

    const auto cx = (float) width - 16.0f, cy = (float) height * 0.5f;
    juce::Path chevron;
    chevron.startNewSubPath (cx - 4.0f, cy - 2.0f);
    chevron.lineTo (cx, cy + 2.0f);
    chevron.lineTo (cx + 4.0f, cy - 2.0f);
    g.setColour (palette::textMuted);
    g.strokePath (chevron, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

juce::Font FermataLookAndFeel::getComboBoxFont (juce::ComboBox&)
{
    return Typography::ui (13.0f);
}

void FermataLookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (4, 1, box.getWidth() - 30, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
}

void FermataLookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    g.fillAll (palette::controlHi);
    g.setColour (palette::lineStrong);
    g.drawRect (0, 0, width, height, 1);
}

void FermataLookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator,
                                            bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                                            const juce::String& text, const juce::String& shortcutKeyText,
                                            const juce::Drawable* icon, const juce::Colour* textColour)
{
    if (isSeparator)
    {
        g.setColour (palette::line);
        g.fillRect (area.reduced (10, 0).withHeight (1).withCentre (area.getCentre()));
        return;
    }

    auto r = area.reduced (4, 1);

    if (isHighlighted && isActive)
    {
        g.setColour (palette::brassWash);
        g.fillRoundedRectangle (r.toFloat(), radius::small);
    }

    auto colour = textColour != nullptr ? *textColour : (isHighlighted ? palette::brass : palette::text);

    if (! isActive)
        colour = palette::textSubtle;

    g.setColour (colour);
    g.setFont (getPopupMenuFont());

    auto textArea = r.reduced (10, 0);

    if (isTicked)
    {
        auto dot = textArea.removeFromLeft (14).toFloat().withSizeKeepingCentre (6.0f, 6.0f);
        g.setColour (palette::brass);
        g.fillEllipse (dot);
        g.setColour (colour);
    }
    else if (icon != nullptr)
    {
        icon->drawWithin (g, textArea.removeFromLeft (14).toFloat(), juce::RectanglePlacement::centred, 1.0f);
    }

    if (hasSubMenu)
        textArea.removeFromRight (12);

    g.drawFittedText (text, textArea, juce::Justification::centredLeft, 1);

    if (shortcutKeyText.isNotEmpty())
    {
        g.setColour (palette::textSubtle);
        g.drawText (shortcutKeyText, textArea, juce::Justification::centredRight, true);
    }
}

juce::Font FermataLookAndFeel::getPopupMenuFont()
{
    return Typography::ui (13.0f);
}

//==============================================================================
juce::Font FermataLookAndFeel::getLabelFont (juce::Label& l)
{
    return l.getFont();
}

void FermataLookAndFeel::fillTextEditorBackground (juce::Graphics& g, int width, int height, juce::TextEditor& ed)
{
    g.setColour (ed.findColour (juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle (juce::Rectangle<int> (width, height).toFloat(), radius::inner);
}

void FermataLookAndFeel::drawTextEditorOutline (juce::Graphics& g, int width, int height, juce::TextEditor& ed)
{
    const auto focused = ed.hasKeyboardFocus (true) && ! ed.isReadOnly();
    g.setColour (ed.findColour (focused ? juce::TextEditor::focusedOutlineColourId : juce::TextEditor::outlineColourId));
    g.drawRoundedRectangle (juce::Rectangle<int> (width, height).toFloat().reduced (0.5f), radius::inner, focused ? 1.5f : 1.0f);
}

//==============================================================================
void FermataLookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height)
{
    auto r = juce::Rectangle<int> (width, height).toFloat();
    g.setColour (palette::controlHi);
    g.fillRoundedRectangle (r, radius::small);
    g.setColour (palette::lineStrong);
    g.drawRoundedRectangle (r.reduced (0.5f), radius::small, 1.0f);
    g.setColour (palette::text);
    g.setFont (Typography::ui (12.0f));
    g.drawFittedText (text, r.toNearestInt().reduced (8, 4), juce::Justification::centredLeft, 3);
}

void FermataLookAndFeel::drawScrollbar (juce::Graphics& g, juce::ScrollBar&, int x, int y, int width, int height,
                                        bool isVertical, int thumbStart, int thumbSize, bool isMouseOver, bool isMouseDown)
{
    juce::Rectangle<int> thumb = isVertical ? juce::Rectangle<int> (x, thumbStart, width, thumbSize)
                                            : juce::Rectangle<int> (thumbStart, y, thumbSize, height);
    auto t = thumb.toFloat().reduced (2.5f);
    g.setColour (isMouseDown ? palette::textSubtle : (isMouseOver ? palette::lineStrong.brighter (0.2f) : palette::lineStrong));
    g.fillRoundedRectangle (t, juce::jmin (t.getWidth(), t.getHeight()) * 0.5f);
}

//==============================================================================
void FermataLookAndFeel::drawAlertBox (juce::Graphics& g, juce::AlertWindow& alert,
                                       const juce::Rectangle<int>&, juce::TextLayout& textLayout)
{
    const auto bounds = alert.getLocalBounds();
    g.fillAll (alert.findColour (juce::AlertWindow::backgroundColourId));
    g.setColour (alert.findColour (juce::AlertWindow::outlineColourId));
    g.drawRect (bounds, 1);

    const auto type = alert.getAlertType();
    const auto hasIcon = type != juce::MessageBoxIconType::NoIcon;

    if (hasIcon)
    {
        // Record red only for warnings, brass for questions and information.
        g.setColour (type == juce::MessageBoxIconType::WarningIcon ? palette::record : palette::brass);
        g.fillRect (bounds.reduced (1).removeFromLeft (3));
    }

    // AlertWindow sizes itself with room for a large icon on the left; the text starts at the
    // normal inset instead and that room becomes breathing space on the right.
    const auto left = hasIcon ? 28 : 0;
    const auto right = hasIcon ? 28 : 0;
    g.setColour (alert.findColour (juce::AlertWindow::textColourId));
    textLayout.draw (g, juce::Rectangle<int> (bounds.getX() + left, 26, bounds.getWidth() - left - right,
                                              bounds.getHeight() - getAlertWindowButtonHeight() - 20).toFloat());
}

juce::Font FermataLookAndFeel::getAlertWindowTitleFont()   { return Typography::ui (16.0f, Weight::semibold); }
juce::Font FermataLookAndFeel::getAlertWindowMessageFont() { return Typography::ui (14.0f); }
juce::Font FermataLookAndFeel::getAlertWindowFont()        { return Typography::ui (13.0f); }

} // namespace fermata::ui
