#pragma once

#include "UiModel.h"

#include <cmath>
#include <iterator>
#include <limits>

/*  What the Pitch workspace needs: the notes of the comp on one track, each with where it was
    played, where its target is and how far off it sounds; the pitch curves to draw; and
    per-note corrections.

    Nothing is corrected until the player asks: notes keep their pitch until they are fixed,
    retargeted or given a correction from the inspector. Positions are timeline samples.

    Each string of a double stop is a note of its own, judged and moved on its own. The string
    the pitch was followed on (usually the upper) has the musical target of any other note; the
    other string's target is the pure interval from it (a beatless fifth, sixth, third...), so a
    double stop fixed as a whole rings. Fixing both strings at once keeps following the tuning
    settings; moving one string leaves the other where it sounds.
*/
namespace fermata::ui
{

enum class Intonation { inTune, noticeable, clearlyOut, uncertain };

/** Identifies a note across calls (its source and index in that source's analysis, and for a
    double stop which of its strings). */
struct PitchNoteRef
{
    juce::int64 source = 0;
    int note = -1;
    int voice = 0;     // double stops: 0 = the string the pitch was followed on, 1 = the other

    bool operator== (const PitchNoteRef& o) const noexcept { return source == o.source && note == o.note && voice == o.voice; }
    bool operator!= (const PitchNoteRef& o) const noexcept { return ! (*this == o); }
    bool operator<  (const PitchNoteRef& o) const noexcept
    {
        if (source != o.source) return source < o.source;
        if (note != o.note)     return note < o.note;
        return voice < o.voice;
    }

    /** The other string of the same double stop. */
    PitchNoteRef partner() const noexcept { return { source, note, 1 - voice }; }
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
    bool correctable = true;            // false where the playing is too unsteady to correct
    bool edited = false;                // has a correction of its own
    double vibratoRateHz = 0.0, vibratoDepthCents = 0.0;
    int take = 0;

    bool doubleStop = false;            // one string of a double stop (ref.voice says which)
    double partnerCents = 0.0;          // double stops: where the other string sounds now
    juce::String partnerName;           // double stops: the other string's note, "G4"
};

/** Pitch curves at evenly spaced positions, in cents (NaN where unpitched). The second string
    of double stops has curves of its own, NaN outside double stops. */
struct PitchCurves
{
    std::vector<float> played, corrected, secondPlayed, secondCorrected;
};

/** Double stops: the pure (beatless) interval nearest to `interval` cents, within 30 cents, from
    the intervals strings tune double stops to (unison, thirds, fourth, fifth, sixths and their
    octaves; the pitch engine's rule). NaN when there is none (seconds, sevenths, the tritone). */
inline double pureIntervalCents (double interval)
{
    static constexpr double pure[] = { 0.0, 315.64, 386.31, 498.04, 701.96, 813.69, 884.36 };
    const auto sign = interval < 0.0 ? -1.0 : 1.0;
    const auto a = std::abs (interval);
    const auto octaves = std::floor ((a + 50.0) / 1200.0);
    auto best = std::numeric_limits<double>::quiet_NaN();
    auto bestDistance = 30.0;

    for (auto o = juce::jmax (0.0, octaves - 1.0); o <= octaves; o += 1.0)
        for (auto p : pure)
        {
            const auto c = 1200.0 * o + p;
            if (std::abs (a - c) <= bestDistance)
            {
                bestDistance = std::abs (a - c);
                best = c;
            }
        }

    return sign * best;
}

/** "Fifth", "Major sixth", "Octave", "Major tenth": the interval of a double stop, by size. */
inline juce::String intervalName (double interval)
{
    static const char* const names[] = { "Unison", "Minor second", "Major second", "Minor third", "Major third", "Fourth",
                                         "Tritone", "Fifth", "Minor sixth", "Major sixth", "Minor seventh", "Major seventh",
                                         "Octave", "Minor ninth", "Major ninth", "Minor tenth", "Major tenth", "Eleventh",
                                         "Augmented eleventh", "Twelfth", "Minor thirteenth", "Major thirteenth",
                                         "Minor fourteenth", "Major fourteenth", "Two octaves" };
    const auto semitones = (int) std::lround (std::abs (interval) / 100.0);
    return semitones < (int) std::size (names) ? juce::String (names[semitones]) : juce::String ("Wide interval");
}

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

    /** The curves at `numPoints` evenly spaced positions from start to end. */
    virtual void getPitchCurves (juce::int64 start, juce::int64 end, int numPoints, PitchCurves&) const = 0;

    virtual PitchSettings getPitchSettings() const = 0;
    virtual void setPitchSettings (const PitchSettings&) = 0;
    virtual juce::StringArray getTuningNames() const = 0;
    virtual juce::StringArray getKeyNames() const = 0;

    // Corrections, each one undo step. A double stop's strings are corrected, moved and reset
    // one by one; both strings of one double stop fixed together follow later tuning changes.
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
