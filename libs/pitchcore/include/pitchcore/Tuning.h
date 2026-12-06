#pragma once

#include <array>
#include <string>
#include <vector>

namespace pitchcore {

/// Built-in temperaments. Key-relative systems (Pythagorean, just, meantone) are applied from
/// Tuning::root, which should normally be the tonic of the piece. Historical well-temperaments
/// are conventionally rooted on C.
enum class Temperament {
    Equal,
    Pythagorean,         ///< Pure fifths; "expressive" melodic intonation, matches open strings tuned in fifths.
    JustMajor,           ///< 5-limit just intonation, major-key spelling.
    JustMinor,           ///< 5-limit just intonation, minor-key spelling.
    QuarterCommaMeantone,
    SixthCommaMeantone,
    WerckmeisterIII,
    KirnbergerIII,
    Vallotti,
    Young,
    Custom,
};

const char* temperamentId(Temperament t);          ///< Stable identifier used in JSON, e.g. "werckmeister3".
const char* temperamentDisplayName(Temperament t); ///< Human readable, e.g. "Werckmeister III".
bool temperamentFromId(const std::string& id, Temperament& out);
std::vector<Temperament> allTemperaments();

/// Deviation from equal temperament, in cents, for each scale degree above the root (index 0 = root).
std::array<double, 12> temperamentOffsets(Temperament t);

/// A complete tuning system: temperament, its root, and the concert pitch reference.
struct Tuning {
    Temperament temperament = Temperament::Equal;
    int root = 0;                    ///< Pitch class the temperament table starts from (0 = C ... 11 = B).
    double referenceHz = 440.0;      ///< Frequency of A4 (e.g. 415 baroque, 440, 442, 443).
    int anchorPitchClass = 9;        ///< This pitch class sounds exactly at the reference (A by default).
    std::array<double, 12> customOffsets{}; ///< Used when temperament == Custom (cents from ET, by degree above root).
    /// Pitch classes allowed as snap targets, relative to C (bit n = pitch class n). Default: all 12.
    unsigned scaleMask = 0xFFFu;

    /// Effective deviation from 440-based equal temperament for a pitch class, in cents
    /// (includes the reference pitch offset).
    double pitchClassOffset(int pitchClass) const;
    /// Target pitch of a MIDI note in absolute cents (6900 == 440 Hz).
    double noteCents(int midiNote) const;
    double noteHz(int midiNote) const;
    /// Nearest allowed note to `cents`; returns its target pitch in cents and writes the MIDI number.
    double nearest(double cents, int* midiNoteOut = nullptr) const;

    static Tuning equal(double referenceHz = 440.0);
};

/// Parse a Scala (.scl) scale with exactly 12 degrees into cents offsets from ET, by degree above
/// the root. Returns false (and an error message) for malformed or non-12-note scales.
bool parseScala(const std::string& sclText, std::array<double, 12>& offsetsOut, std::string* error = nullptr);

/// Note name helpers (sharps), e.g. 69 -> "A4".
std::string midiNoteName(int midiNote);
/// Parse "C", "F#", "Bb" etc. into a pitch class; returns -1 on failure.
int pitchClassFromName(const std::string& name);

}  // namespace pitchcore
