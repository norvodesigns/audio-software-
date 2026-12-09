#pragma once

#include "../Components/TransportBar.h"
#include "../Components/WaveformView.h"
#include "../Model/CompModel.h"

namespace fermata::ui
{

/** Comp workspace: the comp ("what you will hear") over the takes of the passage in view.

    Swipe to comp: drag across a take to use that stretch in the comp. Click an edit in the comp
    to adjust its crossfade in the inspector; Alt-drag it to slide it. Keys 1 to 9 play the take
    in that row instead of the comp, 0 (or the same key again) returns to the comp, and Space
    listens across the selected edit.

    Source to destination: drag across a take to mark the source, click or drag on the comp to
    mark the destination, then overwrite, insert or replace.

    Wheel scrolls through time, Cmd/Ctrl + wheel or a pinch zooms around the pointer.
*/
class CompPage : public juce::Component,
                 private juce::Timer
{
public:
    explicit CompPage (ShellModel&);
    ~CompPage() override;

    /** Pulls takes, comp and transport from the model. Runs at 20 Hz while visible. */
    void refresh();

    /** Number keys: plays the take in that row (1-based) instead of the comp; 0 returns to the comp. */
    void auditionRow (int row);

    /** Space on this page: listens across the selected edit if there is one and the transport is
        stopped. Returns false to let Space play or stop as usual. */
    bool handlePlayStop();

    /** Selects an edit in the comp (-1 for none); the inspector shows its crossfade. */
    void selectEdit (int index);

    void paint (juce::Graphics&) override;
    void resized() override;

    // View, in timeline samples
    void setVisibleRange (juce::int64 start, juce::int64 end);
    juce::Range<juce::int64> getVisibleRange() const noexcept { return { viewStart, viewEnd }; }
    void zoomBy (double factor, juce::int64 around);
    void zoomToFit();

private:
    class Timeline;
    class Inspector;

    enum class Mode { swipe, sourceDest };

    void timerCallback() override { refresh(); }
    void visibilityChanged() override;
    void reload();                        // after the comp changed
    void selectEditNear (juce::int64 position);
    void listenAcross (juce::int64 position);
    void setMode (Mode);

    std::vector<int> visibleTakes() const;   // indices into the model's takes, in view

    ShellModel& model;
    CompModel* comp = nullptr;

    SegmentedControl modeSwitch;
    juce::TextButton zoomOut { juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")) }, zoomFit { "Fit" }, zoomIn { "+" };
    std::unique_ptr<Timeline> timeline;
    std::unique_ptr<Inspector> inspector;
    TransportBar transport;

    Mode mode = Mode::swipe;
    juce::int64 viewStart = 0, viewEnd = 0;
    bool fitting = true;                  // the view follows the session's length until zoomed
    juce::uint32 compVersion = 0;
    juce::int64 compLength = 0;

    std::vector<CompTakeInfo> takes;
    std::vector<CompSegment> segments;
    std::vector<CompEdit> edits;
    int selectedEdit = -1;
    juce::int64 selectedEditPosition = -1;

    juce::int64 listenStopAt = -1, listenReturnTo = -1;
    TransportState transportState;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CompPage)
};

} // namespace fermata::ui
