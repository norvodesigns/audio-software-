// Independent correction of the two notes of a double stop (private).
#pragma once

#include <vector>

#include "pitchcore/Types.h"

namespace pitchcore::detail {

/// Moves the two notes of one double stop independently by sinusoidal modelling. Per window
/// (about 48 ms, half overlapping), the partials of both notes are fitted jointly by least squares
/// on harmonics locked to each note's own pitch track (vibrato included). The change of a note is
/// its fitted partials re-synthesised on the new pitch track minus the same partials as played;
/// it is added to the source. Bow noise, the room and anything the model does not explain stay
/// as recorded, and where neither note moves the change is exactly zero. Partials the two notes
/// share (a fifth's 2nd and 3rd harmonics, ...) are fitted as one and divided between the notes
/// in proportion to each note's neighbouring partials.
///
/// The shifts are per analysis frame (cents) for the note's main pitch (the frame pitch,
/// Note::centerCents) and for its second pitch (Note::secondCents); they apply inside the note
/// only. At the note's end each partial's phase returns to the recorded one over a short stretch,
/// so the audio after the note is the source.
///
/// Depends only on the analysis and the shift curves, so every sub-range of a render gets
/// bit-identical changes.
class DoubleStopShifter {
public:
    DoubleStopShifter(const Analysis& analysis, int noteIndex, const std::vector<float>& shiftMain,
                      const std::vector<float>& shiftSecond);

    /// False when there is nothing to change (no shift, note too short or not a double stop).
    bool active() const { return active_; }
    /// Samples the change can touch: [begin, end).
    SampleIndex begin() const { return begin_; }
    SampleIndex end() const { return end_; }
    /// Source context the change of a sample reads on each side.
    SampleIndex context() const { return windowLength_; }

    /// Adds the change of samples [from, to) to dest[ch][n - destStart]. `source` holds samples
    /// [srcStart, srcStart + srcLength) of each channel; reads outside it are zero, so it must cover
    /// [from - context(), to + context()) clamped to the source for exact results.
    void addChange(const float* const* source, SampleIndex srcStart, SampleIndex srcLength, int numChannels,
                   SampleIndex from, SampleIndex to, float* const* dest, SampleIndex destStart) const;

private:
    struct Note {
        int harmonics = 0;
        std::vector<double> phase;   ///< per sample of the track range: integrated phase as played
        std::vector<double> offset;  ///< per sample: added phase of the shifted note (fundamental)
        double endOffset = 0.0;      ///< offset at the end of the note
        bool shifted = false;
    };

    void windowChange(int k, const float* const* source, SampleIndex srcStart, SampleIndex srcLength, int numChannels,
                      std::vector<std::vector<double>>& out) const;

    bool active_ = false;
    SampleIndex begin_ = 0, end_ = 0;
    SampleIndex trackStart_ = 0;  ///< first sample of the per-sample tracks
    SampleIndex hop_ = 0, windowLength_ = 0;
    SampleIndex returnLength_ = 0;
    int firstWindow_ = 0, lastWindow_ = 0;  ///< window k is centred on begin_ + k * hop_
    double sampleRate_ = 48000.0;
    SampleIndex numSamples_ = 0;
    double maxPartialHz_ = 8000.0;
    Note notes_[2];
    std::vector<double> meanHz_[2];  ///< per window: mean fundamental of each note (band selection)
};

}  // namespace pitchcore::detail
