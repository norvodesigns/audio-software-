#pragma once

#include <set>

#include "../Components/TransportBar.h"
#include "../Components/WaveformView.h"
#include "../Model/PitchModel.h"

namespace fermata::ui
{

/** Pitch workspace: every note of the comp against its target, on a piano roll.

    Each note is a pill at the pitch it sounds now, with its target as a dashed brass line and a
    badge saying how far off it is: an orange arrow down when sharp, a blue arrow up when flat
    (arrows point toward the target), "in tune" within 8 cents. The pitch as played is the ivory
    curve; once corrected, the brass curve shows where it goes.

    Click or drag a box to select notes; drag a note up or down to move it (it snaps to its
    target; hold Alt to place it freely, Shift for fine moves); double-click to put it back as
    played. The inspector suggests the notes furthest out and applies a correction to the
    selection. Nothing changes until you ask, and natural vibrato is kept unless you change it.

    A double stop is two pills joined by a stem, one per string, each judged, dragged, fixed and
    reset on its own. The other string's target is the pure interval from the main note's target.
    With one string selected the inspector names the interval ("Fifth with G4, 4 cents wide") and
    can tune that string to the other ("Make the fifth pure").

    The notes are found the first time the page shows a take (once per take, in the background).
*/
class PitchPage : public juce::Component,
                  private juce::Timer
{
public:
    explicit PitchPage (ShellModel&);
    ~PitchPage() override;

    /** Pulls notes, status and transport from the model. Runs at 20 Hz while visible. */
    void refresh();

    // View, in timeline samples
    void setVisibleRange (juce::int64 start, juce::int64 end);
    juce::Range<juce::int64> getVisibleRange() const noexcept { return { viewStart, viewEnd }; }
    void zoomBy (double factor, juce::int64 around);
    void zoomToFit();

    // Selection
    void selectNotes (const std::vector<PitchNoteRef>&);
    void selectAllInView();
    const std::set<PitchNoteRef>& getSelection() const noexcept { return selection; }

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Roll;
    class Inspector;

    void timerCallback() override { refresh(); }
    void visibilityChanged() override;
    void reload();
    void loadSettings();
    void settingsChanged();
    void selectionChanged();
    void chooseFirstView();

    /** The notes the inspector talks about: the selection in view, or everything in view. */
    std::vector<const PitchNote*> consideredNotes() const;
    void correct (const std::vector<PitchNoteRef>&);
    NoteCorrection getCorrection() const;

    juce::String titleText() const;
    juce::String subtitleText (const juce::Font&, int width) const;

    ShellModel& model;
    PitchModel* pitch = nullptr;

    juce::ComboBox trackBox, tuningBox, keyBox, referenceBox;
    juce::TextButton zoomOut { juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")) }, zoomFit { "Fit" }, zoomIn { "+" };
    juce::TextButton analyseButton { "Find the notes" };
    std::unique_ptr<Roll> roll;
    std::unique_ptr<Inspector> inspector;
    TransportBar transport;

    juce::int64 viewStart = 0, viewEnd = 0, length = 0;
    bool fitting = true;          // the view follows the session's length until zoomed
    bool viewChosen = false;      // the first view has been set (a passage, not the whole session)
    juce::uint32 version = 0;
    juce::int64 loadedStart = -1, loadedEnd = -1;
    PitchStatus status = PitchStatus::nothingHere;
    juce::String sources;
    juce::String autoAnalysedKey;
    std::vector<PitchNote> notes;   // in view, by start
    std::set<PitchNoteRef> selection;
    TransportState transportState;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PitchPage)
};

} // namespace fermata::ui
