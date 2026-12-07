#pragma once

#include "../Components/SpectrogramView.h"
#include "../Components/TransportBar.h"
#include "../Components/WaveformView.h"
#include "../Model/EditModel.h"

namespace fermata::ui
{

/** Edit workspace: the comp as heard, waveform over spectrum, edited by range.

    Select a range (drag), then fade in, fade out, silence, delete (closing the gap with a
    crossfade) or raise and lower it; every edit applies to every track and is one step in the
    edit history beside it, where clicking a step goes back (or forward) to it. Handles at the
    edges of the audio set fades into and out of silence. Split (S) cuts at a click, Zoom (Z)
    zooms to a dragged range.

    With spectral repair, found noises are listed and outlined on the spectrum; the box tool (B)
    selects a time and frequency box to heal or reduce, and A/B compares with the original.

    Wheel scrolls through time, Cmd/Ctrl + wheel or a pinch zooms around the pointer.
*/
class EditPage : public juce::Component,
                 private juce::Timer
{
public:
    explicit EditPage (ShellModel&);
    ~EditPage() override;

    enum class Tool { select, box, split, zoom };

    /** Pulls the comp, history and transport from the model. Runs at 20 Hz while visible. */
    void refresh();

    /** Space on this page: plays the selection if there is one and the transport is stopped.
        Returns false to let Space play or stop as usual. */
    bool handlePlayStop();

    void setTool (Tool);
    Tool getTool() const noexcept { return tool; }

    // Selection, in timeline samples; a box selection also has a frequency range.
    void setSelection (juce::int64 start, juce::int64 end);
    void setBoxSelection (juce::int64 start, juce::int64 end, float lowHz, float highHz);
    void clearSelection();
    juce::Range<juce::int64> getSelection() const noexcept { return { selStart, juce::jmax (selStart, selEnd) }; }
    bool hasSelection() const noexcept { return selEnd > selStart; }
    void selectAll();
    void selectNoise (int id);   // -1 for none

    // Edits on the selection (the menu commands and the inspector's buttons)
    bool splitAtPlayhead();
    bool deleteSelection();
    bool silenceSelection();
    bool fadeInSelection();
    bool fadeOutSelection();
    bool nudgeSelectionGain (float deltaDb);

    // View, in timeline samples
    void setVisibleRange (juce::int64 start, juce::int64 end);
    juce::Range<juce::int64> getVisibleRange() const noexcept { return { viewStart, viewEnd }; }
    void zoomBy (double factor, juce::int64 around);
    void zoomToFit();

    SpectrogramView& getSpectrogram() noexcept;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    class ToolRail;
    class Overview;
    class Card;
    class Inspector;
    class RepairPopover;

    void timerCallback() override { refresh(); }
    void visibilityChanged() override;
    void reload();
    void selectionChanged();
    void measureSelection();

    ShellModel& model;
    EditModel* edit = nullptr;
    RepairModel* repair = nullptr;

    std::unique_ptr<ToolRail> rail;
    std::unique_ptr<Overview> overview;
    std::unique_ptr<Card> card;
    std::unique_ptr<Inspector> inspector;
    TransportBar transport;

    Tool tool = Tool::select;
    juce::int64 viewStart = 0, viewEnd = 0;
    bool fitting = true;
    juce::uint32 editVersion = 0, repairVersion = 0;
    juce::int64 editLength = 0;

    std::vector<EditPiece> pieces;
    std::vector<EditHistoryEntry> history;
    std::vector<NoiseEvent> noises;

    juce::int64 selStart = 0, selEnd = 0;
    bool boxSelection = false;
    float boxLowHz = 0.0f, boxHighHz = 0.0f;
    int selectedNoise = -1;
    float selectionPeakDb = -100.0f, selectionRmsDb = -100.0f;

    juce::int64 playStopAt = -1;
    TransportState transportState;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditPage)
};

} // namespace fermata::ui
