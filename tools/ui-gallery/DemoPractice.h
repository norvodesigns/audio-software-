#pragma once

#include "Model/PracticeModel.h"

/*  The Practice board's session for the gallery: a nine-page violin piece in D (minor, with a
    major middle section on pages 5 and 6), one take followed through the score, with F#s
    running sharp on page 5, low Bs flat, three wrong notes and the last two pages not played.
    Deterministic, so screenshots are reproducible.
*/
namespace fermata::gallery
{

class DemoPractice : public ui::PracticeModel
{
public:
    DemoPractice();

    juce::uint32 getPracticeVersion() const override         { return version; }
    ui::PracticeStatus getPracticeStatus() const override     { return ui::PracticeStatus::ready; }
    juce::String getPracticeError() const override            { return {}; }

    juce::Result importScore (const juce::File&) override     { return juce::Result::ok(); }
    juce::String getScoreTitle() const override               { return "Ciaccona"; }
    juce::String getScoreFileName() const override            { return "Ciaccona.musicxml"; }
    int getScorePageCount() const override                    { return 9; }
    std::vector<ui::ScoreMeasureView> getScoreMeasures() const override { return measures; }
    std::vector<ui::ScoreNoteView> getScoreNotes() const override       { return notes; }

    int getNumPracticeTakes() const override                  { return 3; }
    juce::String getPracticeTakeName (int) const override;
    int getPracticeTake() const override                      { return take; }
    void setPracticeTake (int t) override                     { take = t; ++version; }
    void analysePracticeTake() override                       {}
    float getPracticeProgress() const override                { return 1.0f; }

    ui::PracticeSummaryView getPracticeSummary() const override { return summary; }
    std::vector<ui::PracticeFindingView> getPracticeFindings() const override { return findings; }
    juce::String getCoachingText() const override             { return {}; }

    double getPracticeReferenceHz() const override            { return 441.0; }
    void setPracticeReferenceHz (double) override             {}

    juce::Range<juce::int64> getScoreNoteAudio (int scoreNote) const override;
    juce::Range<juce::int64> getBarsAudio (int fromMeasure, int toMeasure) const override;
    void playPracticeTake (juce::int64, juce::int64) override {}
    void endPracticePlayback() override                       {}

    /** A sharp F# on page 5, for the snapshot's open note card. */
    int snapshotNote() const noexcept                         { return showcaseNote; }

private:
    void addNote (int measure, double onset, double duration, int midi, bool major);

    std::vector<ui::ScoreMeasureView> measures;
    std::vector<ui::ScoreNoteView> notes;
    std::vector<ui::PracticeFindingView> findings;
    ui::PracticeSummaryView summary;
    int take = 0, showcaseNote = -1;
    juce::uint32 version = 1;
};

} // namespace fermata::gallery
