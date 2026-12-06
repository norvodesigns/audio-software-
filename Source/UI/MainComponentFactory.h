#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace fermata { class Workspace; }

namespace fermata::ui
{
    /** Builds the app's main window content for a Workspace.

        Called by Source/App/Main.cpp when the fermata_ui target exists. The returned component
        owns the adapter that presents the Workspace to the UI as a ShellModel.
    */
    std::unique_ptr<juce::Component> createMainComponent (fermata::Workspace&);
}
