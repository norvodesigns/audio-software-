// practicecore: score model for the Practice view.
//
// The score is kept in WRITTEN order (each measure once). Repeats, voltas, D.C./D.S. and codas are
// kept as structure so the aligner can follow any route through the piece, including skipped
// repeats and practice restarts, instead of assuming one unfolded performance order.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "pitchcore/Intonation.h"

namespace practicecore {

/// A written (spelled) pitch, e.g. F#5 = {'F', +1, 5}.
struct SpelledPitch {
    char step = 'C';   ///< 'A'..'G'
    int alter = 0;     ///< -2..+2 semitones (microtonal alters are rounded)
    int octave = 4;    ///< Scientific pitch notation: C4 = middle C, A4 = MIDI 69

    int midi() const;
    pitchcore::Spelling spelling() const { return {step, alter}; }
    std::string name() const;           ///< e.g. "F#5"
    std::string pitchClassName() const; ///< e.g. "F#"
    /// Position on the chain of fifths (C = 0, G = 1, F = -1, F# = 6, Gb = -6).
    int fifths() const;
    bool operator==(const SpelledPitch& o) const { return step == o.step && alter == o.alter && octave == o.octave; }
};

struct KeySignature {
    int fifths = 0;     ///< Sharps positive, flats negative.
    bool minor = false; ///< From MusicXML <mode>; major when unknown.
    /// Tonic spelling implied by fifths and mode (e.g. fifths=2 major -> D, minor -> B).
    pitchcore::Spelling tonic() const;
    std::string name() const;  ///< e.g. "D major", "B minor"
};

struct TimeSignature {
    int beats = 4;
    int beatType = 4;
    double measureQuarters() const { return beats * 4.0 / beatType; }
};

/// Repeat/jump structure of one measure.
struct MeasureFlow {
    bool repeatStart = false;      ///< Forward repeat barline at the left.
    bool repeatEnd = false;        ///< Backward repeat barline at the right.
    int repeatTimes = 2;           ///< Total number of passes for the repeat ending here.
    std::vector<int> endingNumbers;///< Volta numbers this measure belongs to (empty = not in an ending).
    bool endingStart = false;
    bool segno = false;
    bool coda = false;             ///< Coda sign (jump target).
    bool toCoda = false;           ///< "To Coda" (jump source on the D.C./D.S. pass).
    bool fine = false;
    bool daCapo = false;           ///< D.C. at the end of this measure.
    bool dalSegno = false;         ///< D.S. at the end of this measure.
};

struct Measure {
    int index = 0;            ///< 0-based, written order.
    std::string number;       ///< Printed number ("12", "12a", "X1").
    int displayNumber = 0;    ///< Bar number for messages (implicit pickups keep 0).
    double startQ = 0.0;      ///< Start in quarter notes from the beginning, written order.
    double lengthQ = 0.0;     ///< Actual length (longest voice).
    bool implicit = false;    ///< Pickup or other uncounted measure.
    int page = 1;             ///< 1-based page in the source layout.
    int system = 1;           ///< 1-based system, counted through the whole score.
    double widthTenths = 0.0; ///< Layout width from the file, 0 if unknown.
    KeySignature key;
    TimeSignature time;
    double tempoQpm = 0.0;    ///< Quarter notes per minute in effect (0 if never marked).
    MeasureFlow flow;
};

struct ScoreNote {
    int index = 0;            ///< Index into Score::notes.
    int part = 0;
    int measure = 0;          ///< Measure index (written order).
    int staff = 1;
    int voice = 1;
    double onsetQ = 0.0;      ///< Quarter notes from the beginning, written order.
    double durationQ = 0.0;   ///< Notated duration; tied continuations are merged into the first note.
    double beat = 1.0;        ///< 1-based beat within the measure (in the time signature's beat unit).
    SpelledPitch written;     ///< As printed.
    SpelledPitch sounding;    ///< After <transpose> (identical for violin).
    bool grace = false;
    bool tieContinuation = false; ///< Continues a tie from the previous note (not a new attack).
    int tiedDurationNotes = 1;    ///< Number of written notes merged into this sounding note.
    int string = 0;           ///< From <technical><string>, 1 = E ... 4 = G on violin, 0 = unknown.
    int finger = -1;          ///< From <fingering>, 0 = open, -1 = unknown.
    bool harmonic = false;    ///< Harmonic notation: sounding pitch differs from the notehead.
    bool trill = false;
    bool tremolo = false;
    bool pizzicato = false;
    bool slurred = false;     ///< Inside a slur.
    bool fermata = false;
    std::string xmlId;        ///< MusicXML id attribute, if any.
    double defaultX = 0.0;    ///< Layout x within the measure (tenths), 0 if unknown.
    double defaultY = 0.0;
    bool hasLayout = false;
};

struct Part {
    std::string id;
    std::string name;
    std::string abbreviation;
    int transposeChromatic = 0;
    int transposeDiatonic = 0;
    int octaveChange = 0;
    int noteCount = 0;  ///< Pitched notes in the part.
};

struct PageLayout {
    double widthTenths = 0.0;
    double heightTenths = 0.0;
    double millimetres = 0.0;  ///< Scaling: this many mm ...
    double tenths = 0.0;       ///< ... per this many tenths.
};

/// A sounding event of one part: notes that start together (chord / double stop / several voices).
struct ScoreEvent {
    int index = 0;
    int part = 0;
    int measure = 0;
    double onsetQ = 0.0;
    double durationQ = 0.0;           ///< Until the longest attacked note ends.
    std::vector<int> notes;           ///< Notes attacked at this onset (Score::notes indices).
    std::vector<int> sustained;       ///< Earlier notes still sounding at this onset.
    bool grace = false;               ///< Only grace notes start here.

    std::vector<int> midiPitches(const struct Score& s) const;
};

struct Score {
    std::string title;
    std::string movement;
    std::string composer;
    std::vector<Part> parts;
    std::vector<Measure> measures;  ///< Shared by all parts.
    std::vector<ScoreNote> notes;   ///< All parts, sorted by part then onset then pitch.
    PageLayout layout;
    int pageCount = 1;
    bool hasPageBreaks = false;     ///< True if the file marks page breaks (page numbers are meaningful).

    /// The part most likely played by a violinist (name contains violin/violino/vl, else first pitched part).
    int defaultPart() const;
    /// Sounding events of one part, in onset order; tied continuations are not events.
    std::vector<ScoreEvent> events(int part) const;
    /// Measures that can follow `measure` in performance: the next measure plus repeat, volta,
    /// D.C./D.S./coda jumps. Excludes arbitrary practice restarts (the aligner adds those).
    std::vector<int> structuralSuccessors(int measure) const;
    /// One plausible full performance order (repeats taken, D.C./D.S. followed), as measure indices.
    std::vector<int> unfoldedOrder() const;
    /// Bar label for messages, e.g. "m. 12" or "m. 12 (page 3)".
    std::string measureLabel(int measure, bool withPage = false) const;
    /// Quarter-note position -> measure index (written order).
    int measureAt(double q) const;
};

}  // namespace practicecore
