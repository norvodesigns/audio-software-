#include "MainShell.h"
#include "RecordPage.h"
#include "MixPage.h"
#include "CompPage.h"
#include "PitchPage.h"
#include "PracticePage.h"
#include "EditPage.h"

namespace fermata::ui
{

MainShell::MainShell (ShellModel& m) : model (m)
{
    juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel.get());
    setLookAndFeel (&lookAndFeel.get());
    setOpaque (true);
    setWantsKeyboardFocus (true);
    setTitle ("Fermata");

    pages[HeaderBar::practice] = std::make_unique<PracticePage> (model);
    pages[HeaderBar::record] = std::make_unique<RecordPage> (model);
    pages[HeaderBar::comp]   = std::make_unique<CompPage> (model);
    pages[HeaderBar::edit]   = std::make_unique<EditPage> (model);
    pages[HeaderBar::pitch]  = std::make_unique<PitchPage> (model);
    pages[HeaderBar::mix]    = std::make_unique<MixPage> (model);

    for (auto& p : pages)
        addChildComponent (*p);

    updateHeader();
    header.onWorkspaceChanged = [this] (int i) { setWorkspace (i); };
    header.onDeviceClicked = [this] { model.showAudioSettings(); };
    header.onMenuRequested = [this] (juce::Rectangle<int> area) { commands->showMenu (area); };
    addAndMakeVisible (header);

    commands = std::make_unique<ShellCommands> (*this, model);
    addKeyListener (commands->getManager().getKeyMappings());
   #if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu (commands.get());
   #endif

    setWorkspace (HeaderBar::record);
    setSize (1440, 900);
    startTimerHz (4);
}

MainShell::~MainShell()
{
   #if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu (nullptr);
   #endif
    removeKeyListener (commands->getManager().getKeyMappings());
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

    if (commands != nullptr)
        commands->getManager().commandStatusChanged();
}

void MainShell::updateHeader()
{
    header.setSession (model.getSessionTitle(), model.getSessionSubtitle());
    header.setDevice (model.getDeviceName(), model.getDeviceDetail(), model.isDeviceHealthy());
}

void MainShell::timerCallback()
{
    if (isShowing())
    {
        updateHeader();
        commands->refreshCommandStatus();
    }
}

void MainShell::refreshAll()
{
    updateHeader();

    if (auto* rec = dynamic_cast<RecordPage*> (pages[HeaderBar::record].get()))
        rec->refresh();

    if (auto* mix = dynamic_cast<MixPage*> (pages[HeaderBar::mix].get()))
        mix->refresh();

    if (auto* comp = getCompPage())
        comp->refresh();

    if (auto* pitch = getPitchPage())
        pitch->refresh();

    if (auto* practicePage = getPracticePage())
        practicePage->refresh();

    if (auto* editPage = getEditPage())
        editPage->refresh();
}

CompPage* MainShell::getCompPage() const
{
    return dynamic_cast<CompPage*> (pages[HeaderBar::comp].get());
}

PitchPage* MainShell::getPitchPage() const
{
    return dynamic_cast<PitchPage*> (pages[HeaderBar::pitch].get());
}

PracticePage* MainShell::getPracticePage() const
{
    return dynamic_cast<PracticePage*> (pages[HeaderBar::practice].get());
}

EditPage* MainShell::getEditPage() const
{
    return dynamic_cast<EditPage*> (pages[HeaderBar::edit].get());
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
