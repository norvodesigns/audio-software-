#pragma once

#include "UiModel.h"

/*  What the Pitch workspace needs: the notes of the comp on one track, each with where it was
    played, where its target is and how far off it sounds; the pitch curves to draw; and
    per-note corrections.

    Nothing is corrected until the player asks: notes keep their pitch until they are fixed,
    retargeted or given a correction from the inspector. Positions are timeline samples.
*/
namespace fermata::ui
{

enum class Intonation { inTune, noticeable, clearlyOut, uncertain };

/** Identifies a note across calls (its source and index in that source's analysis). */
struct PitchNoteRef
{
    juce::int64 source = 0;
    int note = -1;

    bool operator== (const PitchNoteRef& o) const noexcept { return source == o.source && note == o.note; }
    bool operator!= (const PitchNoteRef& o) const noexcept { return ! (*this == o); }
    bool operator<  (const PitchNoteRef& o) const noexcept { return source != o.source ? source < o.source : note < o.note; }
};

struct PitchNote
{
    PitchNoteRef ref;
    juce::int64 start = 0, end = 0;     // timeline
    double playedCents = 0.0;           // perceived pitch as played (absolute cents, 6900 = A 440 Hz)
    double targetCents = 0.0;           // the musical target (where a correction puts it)
    double correctedCents = 0.0;        // where it sounds now (moved by a correction or a drag)
    double deviationCents = 0.0;        // as it sounds now against the target, + sharp (what the arrow shows)
    Intonation intonation = Intonation::uncertain;
    juce::String name;                  // "F#5"
    bool correctable = true;            // false for double stops and other non-plain notes
    bool edited = false;                // has a correction of its own
    double vibratoRateHz = 0.0, vibratoDepthCents = 0.0;
    int take = 0;
};

/** Tuning for the whole session. */
struct PitchSettings
{
    int tuning = 0;            // index into getTuningNames(); 0 = adaptive (recommended for strings)
    int key = 0;               // index into getKeyNames(); 0 = found from the notes
    double referenceHz = 441.0;
};

/** What "Apply to selection" gives the selected notes. */
struct NoteCorrection
{
    double amount = 1.0;            // 0..1, how far each note moves toward its target
    double vibratoScale = 1.0;      // 0..2, 1 keeps the vibrato as played
    double driftCorrection = 0.0;   // 0..1, evens out slow sagging or creeping within a note
    double transitionMs = 40.0;     // smoothing between notes
};

enum class PitchStatus
{
    unavailable,   // pitch correction isn't part of this build
    nothingHere,   // no audio in view
    notAnalysed,
    analysing,
    ready,
    failed
};

//==============================================================================
class PitchModel
{
public:
    virtual ~PitchModel() = default;

    /** Changes whenever notes, targets or corrections change (also after undo). */
    virtual juce::uint32 getPitchVersion() const = 0;
    virtual double getPitchSampleRate() const = 0;
    virtual juce::int64 getPitchLength() const = 0;

    /** The track whose comp is shown (a multi-mic session corrects one mic's comp at a time). */
    virtual juce::StringArray getPitchTracks() const = 0;
    virtual int getPitchTrack() const = 0;
    virtual void setPitchTrack (int) = 0;

    virtual PitchStatus getPitchStatus (juce::Range<juce::int64>) const = 0;
    /** "Take 2 and Take 5", for the subtitle; a failure's reason when the state is failed. */
    virtual juce::String describePitchSources (juce::Range<juce::int64>) const = 0;
    virtual void analysePitch (juce::Range<juce::int64>) = 0;
    virtual float getPitchAnalysisProgress() const = 0;   // 0..1 while analysing

    virtual std::vector<PitchNote> getPitchNotes (juce::Range<juce::int64>) const = 0;

    /** Pitch in cents at `numPoints` evenly spaced positions (NaN where unpitched). */
    virtual void getPitchCurves (juce::int64 start, juce::int64 end, int numPoints,
                                 std::vector<float>& played, std::vector<float>& corrected) const = 0;

    virtual PitchSettings getPitchSettings() const = 0;
    virtual void setPitchSettings (const PitchSettings&) = 0;
    virtual juce::StringArray getTuningNames() const = 0;
    virtual juce::StringArray getKeyNames() const = 0;

    // Corrections, each one undo step
    virtual void correctNotes (const std::vector<PitchNoteRef>&, const NoteCorrection&) = 0;
    /** Moves notes to pitches of your choosing (absolute cents), e.g. after a drag. */
    virtual void retargetNotes (const std::vector<std::pair<PitchNoteRef, double>>&) = 0;
    virtual void resetNotes (const std::vector<PitchNoteRef>&) = 0;

    /** The inspector's slider values, remembered with the session. */
    virtual NoteCorrection getCorrectionDefaults() const = 0;
    virtual void setCorrectionDefaults (const NoteCorrection&) = 0;

    /** Compare A/B: hear the passage corrected or as played. */
    virtual bool isCorrectionOn (juce::Range<juce::int64>) const = 0;
    virtual void setCorrectionOn (juce::Range<juce::int64>, bool) = 0;
};

} // namespace fermata::ui
