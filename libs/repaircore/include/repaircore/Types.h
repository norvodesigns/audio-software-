#pragma once

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace repaircore {

using SampleIndex = std::int64_t;

/// Half-open range of samples [start, end).
struct SampleRange {
    SampleIndex start = 0;
    SampleIndex end = 0;
    bool empty() const { return end <= start; }
    SampleIndex length() const { return end > start ? end - start : 0; }
    bool overlaps(const SampleRange& o) const { return start < o.end && o.start < end; }
};

/// Thrown by long operations when the progress callback asks to stop.
struct Cancelled : std::runtime_error {
    Cancelled() : std::runtime_error("cancelled") {}
};

/// Called with progress 0..1. Return false to cancel (the operation then throws Cancelled).
using ProgressCallback = std::function<bool(double)>;

/// What a detected noise most likely is.
enum class EventKind {
    click,     ///< bow click, key or tap: a few milliseconds, broadband
    pageTurn,  ///< paper: broadband rustle, mostly above 1 kHz, 0.15-3 s
    creak,     ///< chair or floor: low-mid rasp or knock train, 0.06-2 s
    breath,    ///< the player's breath: soft, voiced-noise shaped, 0.15-1.5 s
    cough,     ///< loud short bursts with low-mid energy
    rumble,    ///< traffic, lift, air handling: below about 150 Hz, longer than 0.4 s
    other      ///< drawn by hand, or not classified
};

const char* toString(EventKind kind);
/// Parses the names toString() writes; unknown names give `other`.
EventKind eventKindFromString(const std::string& name);

/// A room's noise floor. Levels are power per STFT bin with the window's energy normalised away
/// (white noise of variance v reads 10 log10 v at every frequency, whatever the FFT size).
struct NoiseProfile {
    std::vector<float> frequencyHz;  ///< ascending
    std::vector<float> levelDb;      ///< same size as frequencyHz
    bool empty() const { return frequencyHz.empty(); }
    /// Level at any frequency (log-frequency interpolation, held flat beyond the ends).
    float levelAt(double hz) const;
};

/// A noise found by analyse(), in source samples.
struct DetectedEvent {
    EventKind kind = EventKind::other;
    SampleRange range;
    float lowHz = 0.0f;       ///< suggested repair box
    float highHz = 0.0f;      ///< 0 = up to Nyquist
    float confidence = 0.0f;  ///< 0..1
    float levelDb = 0.0f;     ///< how far it rises above its surroundings
};

struct AnalysisSettings {
    float sensitivity = 0.5f;  ///< 0..1: higher finds quieter noises (and more false alarms)
    bool detectClicks = true;
    bool detectPageTurns = true;
    bool detectCreaks = true;
    bool detectBreaths = true;
    bool detectCoughs = true;
    bool detectRumble = true;
    /// Optional note starts (e.g. from pitch analysis): click detection is stricter right at a
    /// bow change, where a sharp attack is music, not noise.
    std::vector<SampleIndex> noteOnsets;
};

/// Result of analysing one source.
struct Analysis {
    /// Raised when what the analysis finds changes, so cached analyses are made again
    /// (2: bow noise at note changes is no longer reported; 3: nor are bright passages, loud
    /// attacks, fades, or short bursts taken for coughs, page turns and creaks).
    static constexpr int kFormatVersion = 4;

    double sampleRate = 48000.0;
    SampleIndex numSamples = 0;
    NoiseProfile roomTone;  ///< the quietest level each frequency reaches: the room's noise floor
    std::vector<DetectedEvent> events;  ///< in time order
};

/// How a region is repaired.
enum class HealMode {
    heal,    ///< remove what rises above the surroundings and fill from them
    reduce   ///< turn the box down by reduceDb (spectral attenuation, nothing filled in)
};

/// One repair the user made: a time x frequency box in source samples.
struct HealRegion {
    std::string id;           ///< stable id chosen by the caller
    SampleRange range;
    float lowHz = 0.0f;       ///< 0 = from DC
    float highHz = 0.0f;      ///< 0 = up to Nyquist
    HealMode mode = HealMode::heal;
    float strength = 1.0f;    ///< heal: 0..1, how much of the excess is removed
    bool keepRoomTone = true; ///< heal: fill down to the room's noise floor (off: remove that too)
    float reduceDb = 12.0f;   ///< reduce: attenuation inside the box
    EventKind kind = EventKind::other;  ///< what it repairs (for names and lists)
};

/// Broadband noise reduction for the whole source.
struct NoiseReductionSettings {
    bool enabled = false;
    float reduceDb = 12.0f;     ///< 0..40: how far the noise floor is lowered
    float sensitivity = 0.5f;   ///< 0..1: higher treats more quiet detail as noise
    NoiseProfile profile;       ///< empty = the analysis' room tone
};

/// Everything done to one source. Applying it never changes the length or timing.
struct RepairEdit {
    std::vector<HealRegion> heals;
    NoiseReductionSettings noise;

    /// True when rendering would return the input unchanged.
    bool isIdentity() const;
};

}  // namespace repaircore
