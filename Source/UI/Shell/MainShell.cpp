#include "MainShell.h"
#include "RecordPage.h"
#include "MixPage.h"
#include "PlaceholderPage.h"

namespace fermata::ui
{

MainShell::MainShell (ShellModel& m) : model (m)
{
    juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel.get());
    setLookAndFeel (&lookAndFeel.get());
    setOpaque (true);
    setWantsKeyboardFocus (true);
    setTitle ("Fermata");

    pages[HeaderBar::record] = std::make_unique<RecordPage> (model);
    pages[HeaderBar::comp]   = std::make_unique<PlaceholderPage> ("Comp takes",
        "Swipe across takes to build the performance you will hear, with a crossfade you can audition at every edit and source-to-destination editing for the classical workflow.");
    pages[HeaderBar::edit]   = std::make_unique<PlaceholderPage> ("Edit and repair",
        "Waveform and spectrum together. Page turns, bow clicks and chair creaks are found for you and healed in place, and nothing you do is destructive.");
    pages[HeaderBar::pitch]  = std::make_unique<PlaceholderPage> ("Pitch and intonation",
        "Every note against its target in your chosen temperament and reference A, with natural vibrato left exactly as played unless you change it.");
    pages[HeaderBar::mix]    = std::make_unique<MixPage> (model);

    for (auto& p : pages)
        addChildComponent (*p);

    updateHeader();
    header.onWorkspaceChanged = [this] (int i) { setWorkspace (i); };
    header.onDeviceClicked = [this] { model.showAudioSettings(); };
    addAndMakeVisible (header);

    setWorkspace (HeaderBar::record);
    setSize (1440, 900);
    startTimerHz (4);
}

MainShell::~MainShell()
{
    setLookAndFeel (nullptr);

    if (&juce::LookAndFeel::getDefaultLookAndFeel() == &lookAndFeel.get())
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

void MainShell::setWorkspace (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) pages.size()))
        return;

    workspace = index;
    header.setWorkspace (index, juce::dontSendNotification);

    for (int i = 0; i < (int) pages.size(); ++i)
        pages[(size_t) i]->setVisible (i == index);
}

void MainShell::updateHeader()
{
    header.setSession (model.getSessionTitle(), model.getSessionSubtitle());
    header.setDevice (model.getDeviceName(), model.getDeviceDetail(), model.isDeviceHealthy());
}

void MainShell::timerCallback()
{
    if (isShowing())
        updateHeader();
}

void MainShell::refreshAll()
{
    updateHeader();

    if (auto* rec = dynamic_cast<RecordPage*> (pages[HeaderBar::record].get()))
        rec->refresh();

    if (auto* mix = dynamic_cast<MixPage*> (pages[HeaderBar::mix].get()))
        mix->refresh();
}

bool MainShell::keyPressed (const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();

    if (mods.isCommandDown())
    {
        // The key code, not the text character: with Ctrl held, some platforms report no character.
        const auto code = key.getKeyCode();

        if (code >= '1' && code <= '5')
        {
            setWorkspace (code - '1');
            return true;
        }

        return false;
    }

    if (key == juce::KeyPress::spaceKey)
    {
        const auto t = model.getTransportState();
        model.perform (t.playing || t.recording ? TransportCommand::stop : TransportCommand::play);
    }
    else if (key == juce::KeyPress::homeKey)            model.perform (TransportCommand::goToStart);
    else if (key.isKeyCode ('R') || key.isKeyCode ('r')) model.perform (TransportCommand::record);
    else if (key.isKeyCode ('L') || key.isKeyCode ('l')) model.perform (TransportCommand::toggleLoop);
    else return false;

    refreshAll();
    return true;
}

void MainShell::paint (juce::Graphics& g)
{
    g.fillAll (palette::ground);
}

void MainShell::resized()
{
    auto r = getLocalBounds();
    header.setBounds (r.removeFromTop (metrics::headerHeight));

    for (auto& p : pages)
        p->setBounds (r);
}

} // namespace fermata::ui
