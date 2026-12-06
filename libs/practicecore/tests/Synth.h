// Test helpers: a tiny MusicXML writer and a violin-like synthesiser for recordings with known
// (planted) intonation, timing, restarts and wrong notes.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "practicecore/Score.h"

namespace testutil {

// ---- MusicXML ----
struct XNote {
    char step = 'C';
    int alter = 0;
    int octave = 4;
    int duration = 1;   ///< In divisions (default 2 per quarter, see XScore::divisions).
    bool rest = false;
    bool chord = false; ///< Sounds with the previous note (double stop).
    int fingering = -1; ///< Printed finger (0 = open).
    int string = 0;     ///< Printed string (1 = E .. 4 = G).
};
struct XMeasure {
    std::vector<XNote> notes;
    bool newPage = false;
    bool repeatStart = false;
    bool repeatEnd = false;
    int ending = 0;          ///< Volta number (1 or 2), 0 = none.
    bool endingStop = false; ///< Ending ends at this measure.
    int fifths = 99;         ///< Key change (99 = none).
    std::string mode = "major";
};
struct XScore {
    std::string title = "Test";
    int divisions = 2;        ///< Per quarter note.
    int beats = 4, beatType = 4;
    int fifths = 0;
    std::string mode = "major";
    double tempo = 120.0;
    std::vector<XMeasure> measures;
};
std::string toMusicXml(const XScore& s);
XNote n(const char* name, int duration);  ///< "F#5", "Bb4", "E5" ...; "r" = rest.

// ---- synthesis ----
struct SynthNote {
    double startSec = 0.0;
    double durationSec = 0.5;
    double cents = 6900.0;        ///< pitchcore absolute cents (6900 = A 440 Hz).
    double gainDb = 0.0;
    double vibratoDepthCents = 14.0;   ///< Peak deviation.
    double vibratoRateHz = 5.6;
    double vibratoDelaySec = 0.15;
    double glideInCents = 0.0;    ///< Starting pitch offset gliding to the target over 40 ms.
    double driftCents = 0.0;      ///< Linear pitch drift over the note.
};
struct SynthOptions {
    double sampleRate = 48000.0;
    double noiseDb = -42.0;       ///< Bow noise level relative to the tone.
    double roomMix = 0.12;        ///< Simple reverb.
    uint32_t seed = 1;
};
std::vector<float> renderViolin(const std::vector<SynthNote>& notes, double totalSec, const SynthOptions& o = {});

// ---- performances of a score ----
struct PlayedNote {
    int scoreNote = -1;
    int measure = -1;
    int pass = 0;
    double startSec = 0.0, endSec = 0.0;
    double cents = 0.0;    ///< Rendered pitch (before vibrato).
    double planted = 0.0;  ///< Offset added to the base pitch.
};
struct Performance {
    std::vector<SynthNote> synth;
    std::vector<PlayedNote> truth;
    double endSec = 0.0;
};
struct PerformOptions {
    double qpm = 100.0;
    double referenceHz = 441.0;  ///< Base pitch: equal temperament at this A.
    double rubato = 0.03;        ///< Random tempo variation per beat (fraction).
    double legato = 0.93;        ///< Sounding share of each note's slot.
    uint32_t seed = 7;
};
/// Plays `measureOrder` (measure indices) of `part` starting at `startSec`, appending to `perf`.
/// `plant(note, pass)` returns the cents offset to add to the note (planted intonation error).
void perform(Performance& perf, const practicecore::Score& score, int part, const std::vector<int>& measureOrder,
             double startSec, int pass, const PerformOptions& o,
             const std::function<double(const practicecore::ScoreNote&, int pass)>& plant = {});

}  // namespace testutil
