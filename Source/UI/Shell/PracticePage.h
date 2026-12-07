#pragma once

#include <map>
#include <set>

#include "../Components/Controls.h"
#include "../Model/PracticeModel.h"
#include "ScoreEngraving.h"

namespace fermata::ui
{

/** Practice workspace: record yourself with the score open, and see how every note sat.

    The score is drawn as printed pages. After a take, Fermata follows it through the score and
    colours each note head: ink when in tune, orange with an arrow down when sharp (play lower),
    blue with an arrow up when flat (play higher), grey when it couldn't judge. Notes are judged
    against each other in context, from the reference A (441 unless changed), with the same rule
    as the Pitch workspace.

    The inspector gives the share of notes within 10 cents and how it compares with earlier
    sessions, then what to work on ("F# runs sharp on page 5"), each with the notes behind it
    and the bars to loop. Patterns that fit an expressive intonation are kept apart as
    "possibly intended". Click a note to hear it or loop its bar.
*/
class PracticePage : public juce::Component,
                     private juce::Timer
{
public:
    explicit PracticePage (ShellModel&);
    ~PracticePage() override;

    /** Pulls the score, the report and the transport from the model. Runs at 20 Hz while visible. */
    void refresh();

    /** Shows the pages from this one (an index into the layout's pages). */
    void showPage (int pageIndex);
    int getShownPage() const noexcept     { return firstPage; }
    int getNumPages() const noexcept      { return (int) layout.pages.size(); }

    /** Opens a note's card on the score (an index into the notes); -1 closes it. */
    void openNote (int note);

    /** Highlights the notes behind a finding and turns to the first of them; -1 clears. */
    void showFinding (int finding);

    /** Space on this page: plays the take shown from the open note (or the page), or stops. */
    void togglePlayback();

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    class ScoreView;
    class PageStrip;
    class Inspector;
    class FindingCard;
    class NotePopover;

    void timerCallback() override { refresh(); }
    void visibilityChanged() override;
    void reload();
    void chooseScore();
    void hearNote (int note);
    void loopBars (int fromMeasure, int toMeasure);
    void followPlayhead();

    juce::String statusTitle() const;
    juce::String statusDetail() const;
    juce::Colour headColour (int note) const;
    bool isOut (const ScoreNoteView&) const;
    int noteForScoreIndex (int scoreIndex) const;
    juce::String barLabel (int measure) const;

    ShellModel& model;
    PracticeModel* practice = nullptr;

    RecordButton recordButton;
    juce::TextButton scoreButton, analyseButton { "Follow the score" };
    juce::ComboBox takeBox, referenceBox;
    std::unique_ptr<ScoreView> scoreView;
    std::unique_ptr<PageStrip> strip;
    std::unique_ptr<Inspector> inspector;
    std::unique_ptr<NotePopover> popover;
    juce::Viewport inspectorViewport;
    std::unique_ptr<juce::FileChooser> chooser;

    // What is shown
    juce::uint32 version = 0;
    bool loaded = false;
    PracticeStatus status = PracticeStatus::unavailable;
    std::vector<ScoreMeasureView> measures;
    std::vector<ScoreNoteView> notes;
    std::map<int, int> noteOfScoreIndex;
    std::map<int, size_t> measurePosition;   // measure index -> position in `measures`
    std::vector<PracticeFindingView> findings;
    PracticeSummaryView summary;
    score::Layout layout;
    std::vector<std::pair<juce::int64, int>> notesByTime;   // where each played note starts -> note
    juce::String scoreTitle, scoreFile, takeNamesKey;

    int firstPage = 0, pagesShown = 1;
    int selectedFinding = -1;
    std::set<int> highlighted;
    int openedNote = -1, playingNote = -1;
    juce::int64 stopAt = -1;   // "Hear it" stops itself here
    TransportState transport;
    bool wasRecording = false;
    juce::String autoAnalysedKey;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PracticePage)
};

} // namespace fermata::ui
