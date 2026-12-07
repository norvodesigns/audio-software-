#pragma once

#include "UiModel.h"

/*  What the Comp workspace needs: the takes on a shared timeline, the comp ("what you will
    hear") built from them, and the edits where one take hands over to the next.

    All positions are timeline samples at getCompSampleRate(). Implemented over the engine by
    WorkspaceShellModel and with synthetic data by the gallery.
*/
namespace fermata::ui
{

/** One take, drawn as a row under the comp. */
struct CompTakeInfo
{
    int take = 0;                     // record pass number
    juce::String title;               // "Take 3"
    juce::String detail;              // "3:59 · Keeper"
    juce::int64 start = 0, end = 0;   // where the take has audio on the timeline
};

/** A stretch of the comp where one take plays. */
struct CompSegment
{
    juce::int64 start = 0, end = 0;
    int take = 0;                     // 0 for imported audio
    juce::String label;               // "Take 3", or the clip's name for imported audio
    juce::int64 sourceShift = 0;      // where the audio sits in its take: take position = comp position - sourceShift
};

/** Fade shapes offered for crossfades, in the order the UI shows them. */
enum class CompFadeShape { linear, equalPower, sCurve };

/** A join in the comp, where one segment crossfades into the next. */
struct CompEdit
{
    juce::int64 position = 0;         // centre of the crossfade
    juce::int64 fadeLength = 0;       // 0 for a butt join
    CompFadeShape shape = CompFadeShape::equalPower;
    int fromTake = 0, toTake = 0;
    juce::String fromLabel, toLabel;  // "Take 3"
};

/** Classical 3- and 4-point editing: a source range on one take, a destination on the comp.
    Unset points are -1. */
struct CompSourceDest
{
    int sourceTake = 0;
    juce::int64 sourceIn = -1, sourceOut = -1;
    juce::int64 destIn = -1, destOut = -1;

    bool hasSource() const noexcept    { return sourceTake > 0 && sourceIn >= 0 && sourceOut > sourceIn; }
    bool hasDestIn() const noexcept    { return destIn >= 0; }
    bool hasDestRange() const noexcept { return destIn >= 0 && destOut > destIn; }
};

enum class CompEditMode
{
    overwrite,   // source placed at the destination in point, over what is there
    insert,      // material from the destination in point moves later to make room
    replace      // the destination range is replaced; later material moves by the difference
};

//==============================================================================
class CompModel
{
public:
    virtual ~CompModel() = default;

    /** Changes whenever the takes, the comp or its edits change. */
    virtual juce::uint32 getCompVersion() const = 0;
    virtual double getCompSampleRate() const = 0;
    virtual juce::int64 getCompLength() const = 0;   // timeline span worth showing

    /** The region (movement or passage) marker covering `position`, empty if none. */
    virtual juce::String getPassageName (juce::int64 /*position*/) const { return {}; }

    // Takes, oldest first
    virtual int getNumCompTakes() const = 0;
    virtual CompTakeInfo getCompTake (int index) const = 0;
    virtual const WaveformSource* getCompTakeWaveform (int index) const = 0;

    // The comp
    virtual std::vector<CompSegment> getCompSegments() const = 0;
    virtual const WaveformSource* getCompWaveform() const = 0;
    virtual std::vector<CompEdit> getCompEdits() const = 0;

    /** Puts [start, end) of a take into the comp on every track that has the take, with the
        default crossfade at both ends. One undo step. */
    virtual void useTake (int take, juce::int64 start, juce::int64 end) = 0;

    /** Plays a take instead of the comp (0 returns to the comp). Not an undo step. */
    virtual void auditionTake (int take) = 0;
    virtual int getAuditionedTake() const = 0;

    // Edits
    virtual void setEditFade (int edit, juce::int64 length, CompFadeShape) = 0;
    /** Slides an edit in time; both takes' audio stays where it is. */
    virtual bool slideEdit (int edit, juce::int64 delta) = 0;

    /** The crossfade used for new edits (swipes and source-to-destination edits). */
    virtual double getDefaultCrossfadeMs() const = 0;
    virtual CompFadeShape getDefaultFadeShape() const = 0;
    virtual void setDefaultCrossfade (double ms, CompFadeShape) = 0;

    // Source to destination
    virtual CompSourceDest getSourceDest() const = 0;
    virtual void setSourceDest (const CompSourceDest&) = 0;
    /** Returns false (with the comp unchanged) if the points don't allow that edit. */
    virtual bool performSourceDestEdit (CompEditMode) = 0;
};

} // namespace fermata::ui
