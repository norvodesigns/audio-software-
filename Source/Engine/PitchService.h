#pragma once

#include <functional>
#include <map>
#include <memory>

#include <juce_data_structures/juce_data_structures.h>

#include "EditOps.h"
#include "JobQueue.h"
#include "Session.h"
#include "SourceManager.h"

#if FERMATA_HAS_PITCHCORE
 #include <pitchcore/pitchcore.h>
#endif

namespace fermata
{

/**
    Pitch correction of sources (takes and imported files), built on pitchcore.
    Message thread API; analysis and rendering run as background jobs on the JobQueue.

    For each source:
      1. analyse(): tracks the pitch and finds the notes. The result is cached in
         <Project>/Analysis/<file>-<uid>.fpa and referenced from the source's PITCH node.
      2. setEdit(): an undoable change of the correction (pitchcore::PitchEdit, stored as JSON
         in the PITCH node). setEnabled() switches correction on and off (also undoable).
      3. Rendering follows automatically, shortly after the edits change: the corrected audio
         goes to <Project>/Audio/Pitch/ as a hidden "rendered" source. Playback switches to it
         once it matches the current edits; until then the original plays. The render is
         length-preserving and sample-aligned, so clips, fades and crossfades stay valid.
         The last few renders of each source are kept, so undo/redo switch back instantly.

    Without pitchcore in the build, isAvailable() is false and analyse() fails politely.
*/
class PitchService : public juce::ChangeBroadcaster, // state of any source changed
                     private juce::ValueTree::Listener,
                     private juce::Timer
{
public:
    PitchService (SourceManager& sources, JobQueue& jobs);
    ~PitchService() override;

    static constexpr bool isAvailable() noexcept
    {
       #if FERMATA_HAS_PITCHCORE
        return true;
       #else
        return false;
       #endif
    }

    void setSession (Session* session, EditOps* ops);

    //==============================================================================
    enum class Instrument { violin, viola, cello, voice };

    enum class State
    {
        notAnalysed,
        analysing,
        analysed,   ///< ready for editing; any correction is rendered and current
        rendering,  ///< a render of the latest edits is in progress (or about to start)
        failed      ///< see getError()
    };

    State getState (Uid source) const;
    juce::String getError (Uid source) const;

    /** Runs the analysis (replacing any previous one). */
    std::shared_ptr<Job> analyse (Uid source, Instrument instrument = Instrument::violin,
                                  std::function<void (juce::Result)> done = {});

    /** Switches correction on or off (undoable). */
    void setEnabled (Uid source, bool enabled);

    /** Renders now instead of after the short delay that follows edits. `done` is called once
        playback uses the result (or with the error). */
    void renderNow (Uid source, std::function<void (juce::Result)> done = {});

   #if FERMATA_HAS_PITCHCORE
    /** The analysis, loaded from the cache file on first use. nullptr if not analysed. */
    std::shared_ptr<const pitchcore::Analysis> getAnalysis (Uid source);

    /** The current edit (defaults, A = 441, if none has been made). */
    pitchcore::PitchEdit getEdit (Uid source) const;

    /** Replaces the edit as one undo step. Enables correction if `edit.enabled`. */
    void setEdit (Uid source, const pitchcore::PitchEdit& edit, const juce::String& undoName = "Pitch Edit");
   #endif

    /** Deletes files in <Project>/Audio/Pitch that no source references. */
    void removeUnusedRenders();

    /** How many renders of each source are kept for instant undo. */
    static constexpr int rendersKeptPerSource = 4;

private:
    struct Entry
    {
       #if FERMATA_HAS_PITCHCORE
        std::shared_ptr<const pitchcore::Analysis> analysis;
       #endif
        std::shared_ptr<Job> analyseJob, renderJob;
        std::vector<std::function<void (juce::Result)>> renderWaiters;
        juce::String error;
        bool renderPending = false;
        int analyseTicket = 0; // which analyse() call analyseJob belongs to
    };

    // ValueTree::Listener
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeRedirected (juce::ValueTree&) override { scheduleAllRenders(); }

    void timerCallback() override; // starts pending renders

    void scheduleRender (Uid source);
    void scheduleAllRenders();
    void startRender (Uid source);
    void finishRenderWaiters (Uid source, const juce::Result&);
    bool reuseExistingRender (Uid source, const juce::String& editsHash);
    void pruneRenders (Uid source, bool removeAll = false);
    void setPitchCacheProperty (Uid source, const juce::Identifier&, const juce::var&);
    juce::File analysisFileFor (Uid source) const;
    juce::File renderFolder() const;

    SourceManager& sources;
    JobQueue& jobs;
    Session* session = nullptr;
    EditOps* editOps = nullptr;
    int generation = 0; // bumps when the session changes; stale job results are ignored
    std::map<Uid, Entry> entries;

    JUCE_DECLARE_WEAK_REFERENCEABLE (PitchService)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PitchService)
};

} // namespace fermata
