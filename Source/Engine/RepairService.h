#pragma once

#include <functional>
#include <map>
#include <memory>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>

#include "EditOps.h"
#include "JobQueue.h"
#include "Session.h"
#include "SourceManager.h"

#if FERMATA_HAS_REPAIRCORE
 #include <repaircore/repaircore.h>
#endif

namespace fermata
{

/**
    Noise detection and repair (Edit page), built on repaircore. Message thread API; analysis and
    rendering run as background jobs on the JobQueue, like PitchService.

    Repairs are stored per source (take or imported file) in its REPAIR node, as JSON
    (repaircore::RepairEdit), and every change is one undo step. The page works on the comp as
    heard: functions take timeline positions and a list of tracks (empty = all tracks), and map
    them onto what is heard of those tracks' comp: the parts of the unmuted lane-0 clips that no
    clip above hides (as the mixer plays them; under a crossfade both clips count). Noise
    reduction is a track setting instead: it applies to every take of the track, heard or not,
    so it still holds when the comp changes.

      1. analyse(): finds the room's noise floor and the noises (page turns, clicks, creaks...).
         Cached in <Project>/Analysis/<file>-<uid>.fra. In saved sessions the sources of the comp
         are analysed automatically (analyseComp()).
      2. heal(), healEvents(), setNoise()...: undoable edits.
      3. Rendering follows shortly after: the repaired audio goes to <Project>/Audio/Repair/ as a
         hidden "rendered" source, and buildRenderGraph() plays it once it matches the edits
         (until then the original plays). Length and timing never change, so clips, fades and
         crossfades stay valid. Repairs come before pitch correction: a pitch-corrected source is
         corrected from its repaired audio.

    setCompareOriginal() is the A/B switch: playback (and anything else using buildRenderGraph)
    leaves the repairs out, instantly. It's transient: not saved, not undoable.

    Without repaircore in the build, isAvailable() is false and the Edit page hides repair tools.
*/
class RepairService : public juce::ChangeBroadcaster, // state of any source, or the events, changed
                      private juce::ValueTree::Listener,
                      private juce::Timer
{
public:
    RepairService (SourceManager& sources, JobQueue& jobs);
    ~RepairService() override;

    static constexpr bool isAvailable() noexcept
    {
       #if FERMATA_HAS_REPAIRCORE
        return true;
       #else
        return false;
       #endif
    }

    void setSession (Session* session, EditOps* ops);

    //==============================================================================
    enum class State
    {
        notAnalysed,
        analysing,
        analysed,   ///< events known; any repairs are rendered and current
        rendering,  ///< a render of the latest repairs is in progress (or about to start)
        failed      ///< see getError()
    };

    State getState (Uid source) const;
    juce::String getError (Uid source) const;

    /** The busiest state among the comp sources of `tracks` (empty = all): analysing or rendering
        if any is, else failed if any failed, else notAnalysed if any isn't analysed. */
    State getCompState (const juce::Array<Uid>& tracks = {}) const;

    /** Runs the analysis of one source (replacing any previous one). */
    std::shared_ptr<Job> analyse (Uid source, std::function<void (juce::Result)> done = {});

    /** Analyses every comp source of `tracks` (empty = all) that isn't analysed yet. Saved sessions only. */
    void analyseComp (const juce::Array<Uid>& tracks = {});

    //==============================================================================
    enum class NoiseKind { click, pageTurn, creak, breath, cough, rumble, other };

    /** "bow click", "page turn", "chair creak", "breath", "cough", "rumble", "noise" (+ plural "s"). */
    static juce::String kindName (NoiseKind kind, bool plural = false);

    /** Where one track's copy of a noise sits. */
    struct Placement
    {
        Uid track = 0;
        Uid clip = 0;
        Uid source = 0;
        SampleTime sourceStart = 0, sourceEnd = 0;
    };

    /** A noise in the comp, merged across tracks (the same page turn on three mics is one event). */
    struct CompEvent
    {
        juce::String id;           ///< stable while the analysis and the comp don't change
        NoiseKind kind = NoiseKind::other;
        SampleTime start = 0, end = 0;  ///< timeline
        float lowHz = 0.0f, highHz = 0.0f;  ///< suggested box; highHz 0 = up to Nyquist
        float confidence = 0.0f;   ///< 0..1
        float levelDb = 0.0f;      ///< how far it rises above its surroundings
        std::vector<Placement> places;  ///< one per track it was found on
        bool healed = false;       ///< a heal region covers it
        bool ignored = false;      ///< the user chose to keep it
    };

    /** Noises audible in the comp of `tracks` (empty = all), in time order. */
    std::vector<CompEvent> getCompEvents (const juce::Array<Uid>& tracks = {}) const;

    //==============================================================================
    enum class HealMode
    {
        heal,   ///< remove what rises above the surroundings, filled from them
        reduce  ///< turn the box down by reduceDb (spectral attenuation, no fill)
    };

    struct HealSettings
    {
        HealMode mode = HealMode::heal;
        float strength = 1.0f;     ///< heal: 0..1
        bool keepRoomTone = true;  ///< heal: fill down to the room's noise floor; off removes that too
        float reduceDb = 18.0f;    ///< reduce: dB
    };

    /** A repair as the page shows it: one box on the timeline, over one or more tracks. */
    struct Heal
    {
        juce::String id;
        SampleTime start = 0, end = 0;     ///< timeline
        float lowHz = 0.0f, highHz = 0.0f; ///< highHz 0 = up to Nyquist
        HealSettings settings;
        NoiseKind kind = NoiseKind::other;
        juce::Array<Uid> tracks;
    };

    std::vector<Heal> getHeals (const juce::Array<Uid>& tracks = {}) const;

    /** Repairs a time x frequency box of the comp. One undo step ("Heal page turn at 4:12.6",
        "Reduce 18 dB at 1:02.3"). Boxes shorter than about 20 ms over the full band use
        click interpolation in the time domain; others are repaired spectrally.
        Returns the new heal's id, or an empty string if nothing in the comp lies under the box. */
    juce::String heal (const juce::Array<Uid>& tracks, SampleTime start, SampleTime end,
                       float lowHz, float highHz, const HealSettings& settings, NoiseKind kind = NoiseKind::other);

    /** Heals detected events with their suggested boxes, on every track (where a noise was found
        on one mic only, the others heard it too). One undo step ("Heal 3 noises"). Returns the
        new heals' ids. */
    juce::StringArray healEvents (const juce::StringArray& eventIds, const HealSettings& settings);

    /** Changes a heal's settings (one undo step). */
    void setHealSettings (const juce::String& healId, const HealSettings& settings);

    /** Removes a heal (one undo step). */
    void removeHeal (const juce::String& healId);

    /** Keeps or un-keeps a detected noise ("Keep breath at 0:58.3"); one undo step. */
    void setIgnored (const juce::String& eventId, bool ignored);

    //==============================================================================
    struct NoiseSettings
    {
        bool enabled = false;
        float reduceDb = 12.0f;    ///< 0..40
        float sensitivity = 0.5f;  ///< 0..1
        bool learned = false;      ///< profile taken from a selection (else the room tone found by analysis)
    };

    /** Noise reduction of `tracks` (empty = all): the first heard source's when they differ. */
    NoiseSettings getNoise (const juce::Array<Uid>& tracks = {}) const;

    /** Sets noise reduction on every take of `tracks` (empty = all). One undo step
        ("Noise Reduction 12 dB"). `learned` is ignored: use learnNoiseProfile(). */
    void setNoise (const juce::Array<Uid>& tracks, const NoiseSettings& settings);

    /** Takes the noise profile from a selection of the comp (a pause with only room noise in it)
        and uses it for every take of `tracks` (a profile per track). Reads the audio now. One undo step. */
    juce::Result learnNoiseProfile (const juce::Array<Uid>& tracks, SampleTime start, SampleTime end);

    /** Back to the room tone found by analysis. One undo step. */
    void forgetNoiseProfile (const juce::Array<Uid>& tracks);

    //==============================================================================
    /** A/B: while on, playback leaves out all repairs (pitch correction stays). Not saved, not undoable. */
    void setCompareOriginal (bool compare);
    bool isComparingOriginal() const;

    /** Renders now instead of after the short delay that follows edits. `done` is called once
        playback uses the result (or with the error). */
    void renderNow (Uid source, std::function<void (juce::Result)> done = {});

    /** Deletes files in <Project>/Audio/Repair that no source references. */
    void removeUnusedRenders();

    static constexpr int rendersKeptPerSource = 4;

   #if FERMATA_HAS_REPAIRCORE
    /** The analysis, loaded from the cache file on first use. nullptr if not analysed. */
    std::shared_ptr<const repaircore::Analysis> getAnalysis (Uid source);

    /** The repairs of one source (empty edit if none). */
    repaircore::RepairEdit getEdit (Uid source) const;
   #endif

private:
    struct Entry
    {
       #if FERMATA_HAS_REPAIRCORE
        std::shared_ptr<const repaircore::Analysis> analysis;
       #endif
        std::shared_ptr<Job> analyseJob, renderJob;
        std::vector<std::function<void (juce::Result)>> renderWaiters;
        juce::String error;
        bool renderPending = false;
        int analyseTicket = 0; // which analyse() call analyseJob belongs to
    };

   #if FERMATA_HAS_REPAIRCORE
    std::shared_ptr<const repaircore::Analysis> loadAnalysis (Uid source) const;
   #endif

    /** Writes new edits and/or kept-noise lists (JSON) of several sources as one undo step. */
    void writeEdits (const std::map<Uid, juce::String>& editsBySource, const std::map<Uid, juce::String>& ignoredBySource,
                     const juce::String& undoName);

    // ValueTree::Listener
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeRedirected (juce::ValueTree&) override { scheduleAllRenders(); }

    void timerCallback() override;

    void scheduleRender (Uid source);
    void scheduleAllRenders();
    void startRender (Uid source);
    void finishRenderWaiters (Uid source, const juce::Result&);
    bool reuseExistingRender (Uid source, const juce::String& editsHash);
    void pruneRenders (Uid source, bool removeAll = false);
    void setCacheProperty (Uid source, const juce::Identifier&, const juce::var&);
    juce::File analysisFileFor (Uid source) const;
    juce::File renderFolder() const;

    SourceManager& sources;
    JobQueue& jobs;
    Session* session = nullptr;
    EditOps* editOps = nullptr;
    int generation = 0;
    mutable std::map<Uid, Entry> entries; // analyses load lazily, also from const getters

    JUCE_DECLARE_WEAK_REFERENCEABLE (RepairService)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RepairService)
};

} // namespace fermata
