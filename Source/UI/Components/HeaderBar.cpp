#include "HeaderBar.h"

namespace fermata::ui
{

class HeaderBar::DeviceChip : public juce::Button
{
public:
    DeviceChip() : juce::Button ("Audio device settings")
    {
        setTooltip ("Audio device settings");
    }

    void set (const juce::String& n, const juce::String& d, bool ok)
    {
        name = n; detail = d; healthy = ok;
        setTitle ("Audio device: " + n + ", " + d);
        repaint();
    }

    int getIdealWidth() const
    {
        return 12 + 6 + 10 + juce::GlyphArrangement::getStringWidthInt (Typography::ui (13.0f), name)
             + 10 + juce::GlyphArrangement::getStringWidthInt (Typography::numeric (13.0f), detail) + 14;
    }

    void paintButton (juce::Graphics& g, bool isHighlighted, bool) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (palette::raised);
        g.fillRoundedRectangle (r, radius::control);
        g.setColour (isHighlighted ? palette::lineStrong : palette::line);
        g.drawRoundedRectangle (r, radius::control, 1.0f);

        auto c = getLocalBounds().reduced (12, 0);
        g.setColour (healthy ? palette::signal : palette::record);
        g.fillEllipse (c.removeFromLeft (6).toFloat().withSizeKeepingCentre (6.0f, 6.0f));
        c.removeFromLeft (10);

        g.setColour (palette::text);
        g.setFont (Typography::ui (13.0f));
        g.drawText (name, c.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), name) + 1), juce::Justification::centredLeft, false);
        c.removeFromLeft (10);
        g.setColour (palette::textMuted);
        g.setFont (Typography::numeric (13.0f));
        g.drawText (detail, c, juce::Justification::centredLeft, true);
    }

private:
    juce::String name, detail;
    bool healthy = true;
};

HeaderBar::HeaderBar() : device (std::make_unique<DeviceChip>())
{
    workspaces.setItems ({ "Practice", "Record", "Comp", "Edit", "Pitch", "Mix" });
    workspaces.setItemDot (record, palette::record);
    workspaces.setDividerAfter (practice);

    const char* tips[] = { "Practise with the score: intonation by page and bar (Ctrl+0)",
                           "Record takes (Ctrl+1)", "Choose the best of each take (Ctrl+2)", "Edit and repair (Ctrl+3)",
                           "Pitch and intonation (Ctrl+4)", "Mix and deliver (Ctrl+5)" };

    for (int i = 0; i < numWorkspaces; ++i)
        workspaces.setItemTooltip (i, tips[i]);

    workspaces.setTitle ("Workspaces");
    workspaces.onChange = [this] (int i) { if (onWorkspaceChanged) onWorkspaceChanged (i); };
    addAndMakeVisible (workspaces);

    device->onClick = [this] { if (onDeviceClicked) onDeviceClicked(); };
    addAndMakeVisible (*device);
}

HeaderBar::~HeaderBar() = default;

void HeaderBar::setSession (const juce::String& t, const juce::String& s)
{
    if (t == sessionTitle && s == sessionSubtitle)
        return;

    sessionTitle = t;
    sessionSubtitle = s;
    repaint();
}

void HeaderBar::setDevice (const juce::String& name, const juce::String& detail, bool healthy)
{
    if (name == deviceName && detail == deviceDetail && healthy == deviceHealthy)
        return;

    deviceName = name;
    deviceDetail = detail;
    deviceHealthy = healthy;
    device->set (name, detail, healthy);
    resized();
}

void HeaderBar::setWorkspace (int index, juce::NotificationType n)
{
    workspaces.setSelectedIndex (index, n);
}

juce::Rectangle<int> HeaderBar::getMenuArea() const
{
    const auto r = getLocalBounds().reduced (20, 0);
    auto w = juce::GlyphArrangement::getStringWidth (Typography::display (26.0f), "Fermata") + 14.0f
           + juce::GlyphArrangement::getStringWidth (Typography::ui (13.0f), sessionTitle);

    if (sessionSubtitle.isNotEmpty())
        w += juce::GlyphArrangement::getStringWidth (Typography::ui (13.0f), juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + sessionSubtitle);

    w += 22.0f;   // chevron
    const auto limit = workspaces.getX() - 16 - r.getX();
    return juce::Rectangle<int> (r.getX() - 8, (getHeight() - 36) / 2, juce::jmin (juce::roundToInt (w) + 16, limit + 8), 36);
}

void HeaderBar::mouseMove (const juce::MouseEvent& e)
{
    const auto over = getMenuArea().contains (e.getPosition());

    if (over != menuHover)
    {
        menuHover = over;
        setMouseCursor (over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        repaint (getMenuArea());
    }
}

void HeaderBar::mouseExit (const juce::MouseEvent&)
{
    if (menuHover)
    {
        menuHover = false;
        setMouseCursor (juce::MouseCursor::NormalCursor);
        repaint (getMenuArea());
    }
}

void HeaderBar::mouseDown (const juce::MouseEvent& e)
{
    const auto area = getMenuArea();

    if (area.contains (e.getPosition()) && onMenuRequested)
        onMenuRequested (localAreaToGlobal (area));
}

void HeaderBar::paint (juce::Graphics& g)
{
    g.fillAll (palette::chrome);
    g.setColour (palette::hairline);
    g.fillRect (getLocalBounds().removeFromBottom (1));

    const auto menuArea = getMenuArea();

    if (menuHover)
    {
        g.setColour (palette::raised);
        g.fillRoundedRectangle (menuArea.toFloat(), radius::control);
    }

    // Chevron: the session name opens the app's menus
    {
        const auto cx = (float) menuArea.getRight() - 16.0f, cy = (float) menuArea.getCentreY() + 1.0f;
        juce::Path chevron;
        chevron.startNewSubPath (cx - 4.0f, cy - 2.0f);
        chevron.lineTo (cx, cy + 2.0f);
        chevron.lineTo (cx + 4.0f, cy - 2.0f);
        g.setColour (menuHover ? palette::text : palette::textSubtle);
        g.strokePath (chevron, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    auto r = getLocalBounds().reduced (20, 0);
    const auto baseline = (float) getHeight() * 0.5f + 8.0f;

    const auto wordmark = Typography::display (26.0f);
    juce::GlyphArrangement ga;
    ga.addLineOfText (wordmark, "Fermata", (float) r.getX(), baseline);
    g.setColour (palette::text);
    ga.draw (g);

    auto x = (float) r.getX() + juce::GlyphArrangement::getStringWidth (wordmark, "Fermata") + 14.0f;
    const auto limit = (float) workspaces.getX() - 16.0f;
    const auto sep = juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 "));

    juce::GlyphArrangement session;
    session.addCurtailedLineOfText (Typography::ui (13.0f), sessionTitle, x, baseline - 1.0f, juce::jmax (0.0f, limit - x), true);
    g.setColour (palette::textMuted);
    session.draw (g);

    x += juce::GlyphArrangement::getStringWidth (Typography::ui (13.0f), sessionTitle);

    if (sessionSubtitle.isNotEmpty() && x < limit)
    {
        juce::GlyphArrangement sub;
        sub.addCurtailedLineOfText (Typography::ui (13.0f), sep + sessionSubtitle, x, baseline - 1.0f, juce::jmax (0.0f, limit - x), true);
        g.setColour (palette::textSubtle);
        sub.draw (g);
    }
}

void HeaderBar::resized()
{
    auto r = getLocalBounds().reduced (20, 0);
    const auto chipWidth = device->getIdealWidth();
    device->setBounds (r.removeFromRight (chipWidth).withSizeKeepingCentre (chipWidth, 34));

    const auto w = workspaces.getIdealWidth();
    workspaces.setBounds (getLocalBounds().withSizeKeepingCentre (w, 38));
}

} // namespace fermata::ui
