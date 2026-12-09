#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace fermata::ui
{

/** A menu of the interface's inputs: each channel on its own, then stereo pairs (1 + 2, 3 + 4...).
    `currentFirst`/`currentChannels` tick the current choice (pass -1 for none). */
inline juce::PopupMenu makeInputSourceMenu (const juce::StringArray& names, int currentFirst, int currentChannels,
                                            std::function<void (int firstChannel, int numChannels)> choose)
{
    juce::PopupMenu m;

    if (names.isEmpty())
    {
        m.addItem ("No interface inputs", false, false, nullptr);
        return m;
    }

    m.addSectionHeader ("Mono");

    for (int i = 0; i < names.size(); ++i)
        m.addItem (names[i], true, currentChannels == 1 && currentFirst == i, [choose, i] { choose (i, 1); });

    if (names.size() >= 2)
    {
        m.addSectionHeader ("Stereo pair");

        for (int i = 0; i + 1 < names.size(); i += 2)
            m.addItem (names[i] + " + " + names[i + 1], true, currentChannels == 2 && currentFirst == i,
                       [choose, i] { choose (i, 2); });
    }

    return m;
}

} // namespace fermata::ui
