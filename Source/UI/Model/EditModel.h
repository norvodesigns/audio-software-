#pragma once

#include "UiModel.h"

#include <memory>
#include <optional>

/*  What the Edit workspace needs: the comp as it is heard (waveform and audio for the
    spectrogram), the pieces it is made of, range edits, and the edit history. Spectral repair
    (found noises, heal, reduce, A/B) is a separate model, available only when the engine has it.

    All positions are timeline samples at getEditSampleRate(). Every edit applies to the comp of
    every track, so a stereo pair and spot mics stay together. Implemented over the engine by
    WorkspaceShellModel and with synthetic data by the gallery.
*/
namespace fermata::ui
{

/** Fade shapes offered for fades in and out, in the order the UI shows them. */
enum class EditFadeShape { smooth, natural, linear };   // S-curve, exponential (linear in dB), linear

/** One piece of the comp between two edit points (or silence), as heard. */
struct EditPiece
{
    juce::int64 start = 0, end = 0;     // where this piece is heard (crossfade centres at joins)
    float gainDb = 0.0f;
    bool joinedBefore = false;          // meets the previous piece; false: silence before it
    bool joinedAfter = false;
    juce::int64 fadeIn = 0, fadeOut = 0;   // fades into or out of silence (0 at joins)
    EditFadeShape fadeInShape = EditFadeShape::smooth, fadeOutShape = EditFadeShape::smooth;
    juce::String label;                 // "Take 3"
};

/** One step of the edit history. */
struct EditHistoryEntry
{
    juce::String what;     // "Fade in 120 ms"
    juce::String where;    // "0:00.0", empty when the step has no single place
    bool undone = false;   // can be redone
};

/** Mono audio of the comp as it is heard (gains, fades, crossfades, pitch and repair renders),
    for the spectrogram. A snapshot: edits made later don't change it; take a new one when
    getEditVersion() changes. read() may be called from one background thread at a time. */
class HeardAudio
{
public:
    virtual ~HeardAudio() = default;
    virtual double getSampleRate() const = 0;
    virtual juce::int64 getLength() const = 0;
    /** Reads [start, start + numSamples) into dest; silence outside the material. */
    virtual void read (float* dest, juce::int64 start, int numSamples) const = 0;
};

//==============================================================================
/** Kinds of noise that spectral repair finds. */
enum class NoiseKind { bowClick, pageTurn, chairCreak, breath, cough, rumble, other };

enum class NoiseState { review, healed, kept };

struct NoiseEvent
{
    int id = 0;
    NoiseKind kind = NoiseKind::other;
    juce::int64 start = 0, end = 0;
    float lowHz = 20.0f, highHz = 20000.0f;   // suggested box
    float confidence = 1.0f;                  // 0..1
    float levelDb = 0.0f;                     // above the surroundings
    NoiseState state = NoiseState::review;
};

struct RepairStatus
{
    bool analysing = false;
    double progress = 0.0;    // while analysing
    bool rendering = false;   // a heal is being rendered
};

class RepairModel
{
public:
    virtual ~RepairModel() = default;

    /** Changes whenever the found noises, heals or status change. */
    virtual juce::uint32 getRepairVersion() const = 0;
    virtual RepairStatus getRepairStatus() const = 0;

    /** Noises found in the comp, in time order, merged across tracks. */
    virtual std::vector<NoiseEvent> getNoises() const = 0;

    /** Heals the noises (one undo step: "Heal page turn at 4:12.6", "Heal 3 noises"). */
    virtual void healNoises (const std::vector<int>& ids) = 0;
    /** Marks a noise as intended ("Keep breath at 0:58.3") or back to review. Undoable. */
    virtual void keepNoise (int id, bool keep) = 0;
    /** Removes the repairs covering a healed noise, so it is heard as recorded again. One undo step. */
    virtual void unhealNoise (int id) = 0;

    /** Heals or reduces a time by frequency box. reduceDb 0 heals (fills from the surroundings);
        above 0 lowers the box by that much. One undo step. */
    virtual void repairRegion (juce::int64 start, juce::int64 end, float lowHz, float highHz, float reduceDb) = 0;

    /** Strength 0..1 and whether the room tone is kept, used by new heals. */
    virtual float getRepairStrength() const = 0;
    virtual bool getKeepRoomTone() const = 0;
    virtual void setRepairDefaults (float strength, bool keepRoomTone) = 0;

    /** Background noise reduction (hiss, air conditioning, the room's hum) on every take of
        every track, from the room tone the analysis found or a profile learnt from a pause. */
    struct NoiseReduction
    {
        bool enabled = false;
        float reduceDb = 12.0f;      // 0..40: how far the noise floor is lowered
        float sensitivity = 0.5f;    // 0..1: higher treats more quiet detail as noise
        bool learned = false;        // the profile was learnt from a selection (else the room tone)
    };

    virtual NoiseReduction getNoiseReduction() const = 0;
    /** One undo step ("Noise Reduction 12 dB", "Noise Reduction Off"); calls made during a
        gesture (dragging a slider) become one. `learned` is ignored. */
    virtual void setNoiseReduction (const NoiseReduction&) = 0;
    /** Learns the noise from a selection of the comp with only room noise in it (at least
        50 ms) and switches the reduction on. One undo step. A failure's message can be shown
        as it is. */
    virtual juce::Result learnNoiseProfile (juce::int64 start, juce::int64 end) = 0;
    /** Back to the room tone found in the comp. One undo step. */
    virtual void forgetNoiseProfile() = 0;

    /** Plays the audio without any repairs while on. Not saved, not undoable. */
    virtual void setCompareOriginal (bool) = 0;
    virtual bool isComparingOriginal() const = 0;
};

//==============================================================================
class EditModel
{
public:
    virtual ~EditModel() = default;

    /** Changes whenever the comp, its gains, fades or the edit history change. */
    virtual juce::uint32 getEditVersion() const = 0;
    virtual double getEditSampleRate() const = 0;
    virtual juce::int64 getEditLength() const = 0;   // timeline span worth showing

    /** The region (movement or passage) marker covering `position`, empty if none. */
    virtual juce::String getEditPassageName (juce::int64 /*position*/) const { return {}; }

    /** The comp of the first track as heard: gains and fades applied. */
    virtual const WaveformSource* getEditWaveform() const = 0;
    virtual std::shared_ptr<const HeardAudio> getHeardAudio() const = 0;
    virtual std::vector<EditPiece> getEditPieces() const = 0;

    // Range edits on every track's comp. Each is one undo step named with its place
    // ("Silence 0.48 s at 4:12.6"); each returns false, changing nothing, if there is nothing
    // to edit there.
    virtual bool splitAt (juce::int64 position) = 0;
    /** Removes the range and closes the gap, with the default crossfade at the join. */
    virtual bool deleteRange (juce::int64 start, juce::int64 end) = 0;
    /** Leaves silence in the range, with short fades either side so nothing clicks. */
    virtual bool silenceRange (juce::int64 start, juce::int64 end) = 0;
    /** The piece playing at `start` starts there instead, fading in until `end`. */
    virtual bool fadeIn (juce::int64 start, juce::int64 end, EditFadeShape) = 0;
    /** The piece playing just before `end` ends there instead, fading out from `start`. */
    virtual bool fadeOut (juce::int64 start, juce::int64 end, EditFadeShape) = 0;
    /** Raises or lowers the range by `deltaDb`, with short crossfades at its edges. Calls made
        during a gesture (ShellModel::beginGesture) become one step; repeating it on the same
        range adds to the gain already there. */
    virtual bool changeGain (juce::int64 start, juce::int64 end, float deltaDb) = 0;
    /** The gain the range has now, if all of it has the same gain. */
    virtual std::optional<float> getRangeGain (juce::int64 start, juce::int64 end) const = 0;

    /** Fade into or out of silence at a piece's edge (dragging its handle). Keeps the fade's
        shape; a new fade takes the shape from getEditFadeShape(). */
    virtual void setPieceFade (int piece, bool fadeIn, juce::int64 length) = 0;

    /** The shape used by Fade in and Fade out. Saved with the session, not undoable. */
    virtual EditFadeShape getEditFadeShape() const = 0;
    virtual void setEditFadeShape (EditFadeShape) = 0;

    /** Newest first: redoable (undone) steps first, then the steps that can be undone. */
    virtual std::vector<EditHistoryEntry> getEditHistory (int maxEntries) const = 0;
    /** Undoes or redoes until the entry at `index` (as returned above) is the latest step. */
    virtual void goToHistoryEntry (int index) = 0;

    /** Spectral repair, or nullptr where the engine doesn't have it. */
    virtual RepairModel* getRepair() { return nullptr; }
};

} // namespace fermata::ui
