// The Pitch workspace side of WorkspaceShellModel (see the class comment in the header).

#include "WorkspaceShellModel.h"
#include "TakeWaveform.h"

#include <algorithm>
#include <cmath>
#include <limits>

#if FERMATA_HAS_PITCHCORE
 #include <pitchcore/Serialization.h>
#endif

namespace fermata::ui
{

namespace
{
    // Session-wide pitch settings, in UI_STATE. Tuning, key and reference change the corrections
    // too, so they are written as part of the same undo step; the slider defaults are not undoable.
    const juce::Identifier pitchViewType { "PITCH_VIEW" };
    const juce::Identifier tuningProperty { "tuning" };
    const juce::Identifier keyProperty { "key" };
    const juce::Identifier referenceProperty { "referenceHz" };
    const juce::Identifier amountProperty { "amount" };
    const juce::Identifier vibratoProperty { "vibratoScale" };
    const juce::Identifier driftProperty { "driftCorrection" };
    const juce::Identifier transitionProperty { "transitionMs" };

    constexpr double defaultReferenceHz = 441.0;

    juce::String sourceLabel (const ClipData& c)
    {
        if (c.take > 0)
            return "Take " + juce::String (c.take);

        return c.name.isNotEmpty() ? c.name : juce::String ("Imported audio");
    }

    juce::String joinNames (const juce::StringArray& names)
    {
        if (names.isEmpty())
            return {};
        if (names.size() == 1)
            return names[0];

        if (names.size() > 4)
            return names[0] + ", " + names[1] + ", " + names[2] + " and " + juce::String (names.size() - 3) + " more";

        juce::StringArray firsts (names);
        firsts.removeRange (names.size() - 1, 1);
        return firsts.joinIntoString (", ") + " and " + names[names.size() - 1];
    }

    // Keys offered: found from the notes, then the twelve major and twelve minor keys,
    // with the spellings a player would write.
    struct KeyChoice { char letter; int accidental; bool minor; };

    constexpr KeyChoice keyChoices[] = {
        { 'C', 0, false }, { 'D', -1, false }, { 'D', 0, false }, { 'E', -1, false }, { 'E', 0, false }, { 'F', 0, false },
        { 'F', 1, false }, { 'G', 0, false }, { 'A', -1, false }, { 'A', 0, false }, { 'B', -1, false }, { 'B', 0, false },
        { 'C', 0, true }, { 'C', 1, true }, { 'D', 0, true }, { 'E', -1, true }, { 'E', 0, true }, { 'F', 0, true },
        { 'F', 1, true }, { 'G', 0, true }, { 'G', 1, true }, { 'A', 0, true }, { 'B', -1, true }, { 'B', 0, true },
    };

    juce::String keyName (const KeyChoice& k)
    {
        juce::String s = juce::String::charToString ((juce::juce_wchar) k.letter);
        if (k.accidental > 0) s << "-sharp";
        if (k.accidental < 0) s << "-flat";
        return s + (k.minor ? " minor" : " major");
    }

    [[maybe_unused]] Intonation toIntonation (int severity) noexcept
    {
        switch (severity)
        {
            case 0: return Intonation::inTune;
            case 1: return Intonation::noticeable;
            case 2: return Intonation::clearlyOut;
            default: break;
        }

        return Intonation::uncertain;
    }

   #if FERMATA_HAS_PITCHCORE
    std::vector<pitchcore::Temperament> fixedTunings()
    {
        std::vector<pitchcore::Temperament> list;
        for (auto t : pitchcore::allTemperaments())
            if (t != pitchcore::Temperament::Custom)
                list.push_back (t);
        return list;
    }

    /** Copies the session's tuning choices into an edit's settings (keeps everything else). */
    void applySettings (pitchcore::CorrectionSettings& s, const PitchSettings& p)
    {
        const auto tunings = fixedTunings();
        const auto ref = juce::jlimit (380.0, 480.0, p.referenceHz);

        s.tuning = pitchcore::Tuning::equal (ref);
        s.targets.keys.clear();

        int tonicPitchClass = 0;

        if (juce::isPositiveAndNotGreaterThan (p.key, (int) std::size (keyChoices)))
        {
            if (p.key > 0)
            {
                const auto& k = keyChoices[p.key - 1];
                pitchcore::KeyRegion region;
                region.start = 0;
                region.key.tonic = pitchcore::Spelling { k.letter, k.accidental };
                region.key.minor = k.minor;
                s.targets.keys.push_back (region);
                tonicPitchClass = region.key.tonic.pitchClass();
            }
        }

        if (p.tuning > 0 && p.tuning <= (int) tunings.size())
        {
            s.targets.style = pitchcore::TargetStyle::Fixed;
            s.tuning.temperament = tunings[(size_t) p.tuning - 1];
            s.tuning.root = tonicPitchClass;   // key-relative tables start on the tonic
        }
        else
        {
            s.targets.style = pitchcore::TargetStyle::Adaptive;
        }
    }

    /** What the targets depend on, to know when they must be found again. */
    std::string targetsKey (const pitchcore::CorrectionSettings& s)
    {
        std::string key = std::to_string ((int) s.tuning.temperament) + "/" + std::to_string (s.tuning.root) + "/"
                        + std::to_string (s.tuning.referenceHz) + "/" + std::to_string ((int) s.targets.style) + "/"
                        + (s.targets.followPlayer ? "f" : "-") + (s.targets.withPiano ? "p" : "-");

        for (const auto& k : s.targets.keys)
            key += "/" + std::to_string (k.start) + k.key.tonic.name() + (k.key.minor ? "m" : "M");

        return key;
    }

    /** The note edit that applies to a note (pitchcore's rule: overlapping at least half of it). */
    int findEditIndex (const pitchcore::PitchEdit& edit, const pitchcore::Note& n)
    {
        int best = -1;
        pitchcore::SampleIndex bestOverlap = 0;

        for (size_t i = 0; i < edit.noteEdits.size(); ++i)
        {
            const auto& e = edit.noteEdits[i];
            const auto overlap = std::min (e.end, n.end) - std::max (e.start, n.start);
            if (overlap > bestOverlap)
            {
                bestOverlap = overlap;
                best = (int) i;
            }
        }

        return (best >= 0 && 2 * bestOverlap >= n.length()) ? best : -1;
    }

    pitchcore::NoteEdit& editFor (pitchcore::PitchEdit& edit, const pitchcore::Note& n)
    {
        const auto i = findEditIndex (edit, n);
        if (i >= 0)
            return edit.noteEdits[(size_t) i];

        pitchcore::NoteEdit e;
        e.start = n.start;
        e.end = n.end;
        edit.noteEdits.push_back (e);
        return edit.noteEdits.back();
    }

    juce::String noteName (const pitchcore::Spelling& spelling, int midi)
    {
        if (! spelling.known())
            return juce::String (pitchcore::midiNoteName (midi));

        // The octave belongs to the written letter (B#4 sounds as C5).
        static constexpr int naturalPitchClass[] = { 9, 11, 0, 2, 4, 5, 7 };   // A..G
        const auto natural = midi - spelling.accidental;
        const auto letterPc = naturalPitchClass[spelling.letter - 'A'];
        const auto octave = (int) std::floor ((natural - letterPc) / 12.0 + 0.5) - 1;
        return juce::String (spelling.name()) + juce::String (octave);
    }
   #endif
}

//==============================================================================
struct WorkspaceShellModel::PitchCache
{
   #if FERMATA_HAS_PITCHCORE
    std::shared_ptr<const pitchcore::Analysis> analysis;
    std::vector<pitchcore::PitchMeasurement> measured;   // per note, what the judgement hears
    std::string targetsKey;
    pitchcore::DetectedTargets targets;
    juce::uint32 version = 0;
    pitchcore::PitchEdit edit;
    bool hasEdit = false;
    pitchcore::CorrectionCurve curve;
   #endif
};

//==============================================================================
Uid WorkspaceShellModel::getPitchTrackUid() const
{
    const auto all = tracks();

    for (const auto& t : all)
        if (t.uid == pitchTrack)
            return t.uid;

    if (const auto comp = getCompTrack(); comp != 0)
        return comp;

    return all.empty() ? 0 : all.front().uid;
}

juce::StringArray WorkspaceShellModel::getPitchTracks() const
{
    juce::StringArray names;
    for (const auto& t : tracks())
        names.add (t.name.isNotEmpty() ? t.name : juce::String ("Track"));
    return names;
}

int WorkspaceShellModel::getPitchTrack() const
{
    const auto uid = getPitchTrackUid();
    const auto all = tracks();

    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].uid == uid)
            return (int) i;

    return -1;
}

void WorkspaceShellModel::setPitchTrack (int index)
{
    const auto all = tracks();
    if (juce::isPositiveAndBelow (index, (int) all.size()) && all[(size_t) index].uid != pitchTrack)
    {
        pitchTrack = all[(size_t) index].uid;
        ++pitchVersion;
    }
}

std::vector<WorkspaceShellModel::PitchPiece> WorkspaceShellModel::pitchPieces (juce::Range<juce::int64> range) const
{
    std::vector<PitchPiece> result;
    const auto track = getPitchTrackUid();
    if (track == 0)
        return result;

    std::vector<ClipData> clips;
    for (const auto& c : session().getClips (track, compLane))
        if (! c.muted && c.length > 0)
            clips.push_back (c);

    for (const auto& p : adapter_detail::topmostPieces (clips))
        if (p.end > range.getStart() && p.start < range.getEnd())
            result.push_back ({ p.start, p.end, clips[p.clip] });

    return result;
}

std::vector<Uid> WorkspaceShellModel::pitchSources (juce::Range<juce::int64> range) const
{
    std::vector<Uid> sources;
    for (const auto& p : pitchPieces (range))
        if (std::find (sources.begin(), sources.end(), p.clip.source) == sources.end())
            sources.push_back (p.clip.source);
    return sources;
}

juce::ValueTree WorkspaceShellModel::pitchSettingsNode (bool create) const
{
    if (create)
        return session().getUiState().getOrCreateChildWithName (pitchViewType, nullptr);

    return session().getState().getChildWithName (ids::UI_STATE).getChildWithName (pitchViewType);
}

bool WorkspaceShellModel::isPitchSettingsNode (const juce::ValueTree& tree) const
{
    return tree.hasType (pitchViewType) && tree.getParent().hasType (ids::UI_STATE);
}

//==============================================================================
std::shared_ptr<WorkspaceShellModel::PitchCache> WorkspaceShellModel::pitchCacheFor (Uid source) const
{
   #if FERMATA_HAS_PITCHCORE
    auto analysis = workspace.getPitch().getAnalysis (source);
    if (analysis == nullptr)
    {
        pitchCaches.erase (source);
        return nullptr;
    }

    auto& cache = pitchCaches[source];
    if (cache == nullptr)
        cache = std::make_shared<PitchCache>();

    auto& c = *cache;

    if (c.analysis != analysis)
    {
        c.analysis = analysis;
        c.targetsKey.clear();
        c.version = 0;
        c.measured.clear();
        c.measured.reserve (analysis->notes.size());

        for (const auto& n : analysis->notes)
            c.measured.push_back (pitchcore::measurePitch (*analysis, n.start, n.end));
    }

    if (c.version != pitchVersion)
    {
        c.version = pitchVersion;
        c.hasEdit = session().getPitchState (source).edits.isNotEmpty();

        if (c.hasEdit)
        {
            c.edit = workspace.getPitch().getEdit (source);
        }
        else
        {
            // Nothing moves until notes are given a correction of their own.
            c.edit = {};
            c.edit.enabled = true;
            applySettings (c.edit.settings, getPitchSettings());
            c.edit.settings.amount = 0.0;
            c.edit.settings.transitionMs = getCorrectionDefaults().transitionMs;
        }

        if (const auto key = targetsKey (c.edit.settings); key != c.targetsKey)
        {
            c.targets = pitchcore::detectedNoteTargets (*analysis, c.edit.settings.tuning, c.edit.settings.targets);
            c.targetsKey = key;
        }

        c.curve = pitchcore::buildCorrectionCurve (*analysis, c.edit, c.targets);
    }

    return cache;
   #else
    juce::ignoreUnused (source);
    return nullptr;
   #endif
}

//==============================================================================
PitchStatus WorkspaceShellModel::getPitchStatus (juce::Range<juce::int64> range) const
{
    if (! PitchService::isAvailable())
        return PitchStatus::unavailable;

    const auto sources = pitchSources (range);
    if (sources.empty())
        return PitchStatus::nothingHere;

    bool analysing = false, failed = false, missing = false;

    for (auto s : sources)
    {
        switch (workspace.getPitch().getState (s))
        {
            case PitchService::State::analysing:   analysing = true; break;
            case PitchService::State::failed:      failed = true; break;
            case PitchService::State::notAnalysed: missing = true; break;
            case PitchService::State::analysed:
            case PitchService::State::rendering:
                if (pitchCacheFor (s) == nullptr)
                    missing = true;   // made by another version, or the audio changed
                break;
        }
    }

    if (analysing) return PitchStatus::analysing;
    if (failed)    return PitchStatus::failed;
    if (missing)   return PitchStatus::notAnalysed;
    return PitchStatus::ready;
}

juce::String WorkspaceShellModel::describePitchSources (juce::Range<juce::int64> range) const
{
    const auto pieces = pitchPieces (range);

    for (const auto& p : pieces)
        if (workspace.getPitch().getState (p.clip.source) == PitchService::State::failed)
            return workspace.getPitch().getError (p.clip.source);

    juce::StringArray names;
    for (const auto& p : pieces)
        names.addIfNotAlreadyThere (sourceLabel (p.clip));

    return joinNames (names);
}

void WorkspaceShellModel::analysePitch (juce::Range<juce::int64> range)
{
    if (! PitchService::isAvailable())
        return;

    if (! sessionHasFile())
    {
        if (showError != nullptr)
            showError ("Save the session first",
                       "Pitch analysis keeps its results in the project folder, so the session needs to be saved before it can analyse.");
        return;
    }

    pitchJobs.erase (std::remove_if (pitchJobs.begin(), pitchJobs.end(),
                                     [] (const auto& j) { return j == nullptr || j->isFinished(); }),
                     pitchJobs.end());

    for (auto s : pitchSources (range))
    {
        const auto state = workspace.getPitch().getState (s);
        if (state == PitchService::State::analysing)
            continue;

        if ((state == PitchService::State::analysed || state == PitchService::State::rendering) && pitchCacheFor (s) != nullptr)
            continue;

        juce::String failure;
        auto job = workspace.getPitch().analyse (s, PitchService::Instrument::violin,
                                                 [&failure] (juce::Result r) { if (r.failed()) failure = r.getErrorMessage(); });

        if (job != nullptr)
            pitchJobs.push_back (std::move (job));
        else if (failure.isNotEmpty() && showError != nullptr)
            showError ("Couldn't analyse the pitch", failure);
    }

    ++pitchVersion;
}

float WorkspaceShellModel::getPitchAnalysisProgress() const
{
    float total = 0.0f;
    int count = 0;

    for (const auto& j : pitchJobs)
    {
        if (j == nullptr)
            continue;

        total += j->isFinished() ? 1.0f : juce::jlimit (0.0f, 1.0f, j->getProgress());
        ++count;
    }

    return count > 0 ? total / (float) count : 0.0f;
}

//==============================================================================
std::vector<PitchNote> WorkspaceShellModel::getPitchNotes (juce::Range<juce::int64> range) const
{
    std::vector<PitchNote> notes;

   #if FERMATA_HAS_PITCHCORE
    for (const auto& piece : pitchPieces (range))
    {
        const auto cache = pitchCacheFor (piece.clip.source);
        if (cache == nullptr)
            continue;

        const auto& A = *cache->analysis;
        const auto& clip = piece.clip;
        const auto toTimeline = clip.start - clip.offset;

        for (size_t i = 0; i < A.notes.size(); ++i)
        {
            const auto& n = A.notes[i];
            const auto start = n.start + toTimeline;
            const auto end = n.end + toTimeline;
            const auto middle = start + (end - start) / 2;

            // A note belongs to the piece that plays its middle.
            if (middle < piece.start || middle >= piece.end || end <= range.getStart() || start >= range.getEnd())
                continue;

            const auto& measured = cache->measured[i];
            const auto& target = cache->targets.notes[i];
            const auto& resolved = cache->curve.notes[i];

            PitchNote p;
            p.ref = { (juce::int64) piece.clip.source, (int) i };
            p.start = juce::jmax (start, piece.start);
            p.end = juce::jmin (end, piece.end);
            p.playedCents = measured.valid ? measured.perceivedCents : n.centerCents;
            p.targetCents = target.cents;

            // Where it sounds now: a corrected note's centre moves by the curve's shift.
            p.correctedCents = std::abs (resolved.centerShiftCents) > 1.0e-9 ? n.centerCents + resolved.centerShiftCents
                                                                 : p.playedCents;

            const auto confidence = measured.valid ? measured.confidence * (n.correctable ? 1.0 : 0.5) : 0.0;
            const auto judgement = pitchcore::classifyIntonation (p.correctedCents, p.targetCents,
                                                                  measured.durationSeconds, confidence);
            p.deviationCents = judgement.deviationCents;
            p.intonation = toIntonation ((int) judgement.severity);
            p.name = noteName (target.spelling, target.midi);
            p.correctable = n.correctable;
            p.edited = cache->hasEdit && findEditIndex (cache->edit, n) >= 0;
            p.vibratoRateHz = n.vibratoRateHz;
            p.vibratoDepthCents = n.vibratoDepthCents;
            p.take = clip.take;
            notes.push_back (std::move (p));
        }
    }

    std::sort (notes.begin(), notes.end(), [] (const auto& a, const auto& b) { return a.start < b.start; });
   #else
    juce::ignoreUnused (range);
   #endif

    return notes;
}

void WorkspaceShellModel::getPitchCurves (juce::int64 start, juce::int64 end, int numPoints,
                                          std::vector<float>& played, std::vector<float>& corrected) const
{
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    played.assign ((size_t) juce::jmax (0, numPoints), nan);
    corrected.assign ((size_t) juce::jmax (0, numPoints), nan);

   #if FERMATA_HAS_PITCHCORE
    if (numPoints <= 0 || end <= start)
        return;

    const auto pieces = pitchPieces ({ start, end });
    const auto step = (double) (end - start) / (double) numPoints;
    size_t pieceIndex = 0;

    for (int k = 0; k < numPoints; ++k)
    {
        const auto t0 = start + (juce::int64) std::floor (step * k);
        const auto t1 = juce::jmax (t0 + 1, start + (juce::int64) std::floor (step * (k + 1)));

        while (pieceIndex < pieces.size() && pieces[pieceIndex].end <= t0)
            ++pieceIndex;

        if (pieceIndex >= pieces.size() || pieces[pieceIndex].start >= t1)
            continue;

        const auto& piece = pieces[pieceIndex];
        const auto cache = pitchCacheFor (piece.clip.source);
        if (cache == nullptr)
            continue;

        const auto& A = *cache->analysis;
        if (A.hopSize <= 0 || A.frames.empty())
            continue;

        // Average the pitched frames under this point (one frame when zoomed in).
        const auto toSource = piece.clip.offset - piece.clip.start;
        const auto s0 = juce::jmax (piece.start, t0) + toSource;
        const auto s1 = juce::jmin (piece.end, t1) + toSource;
        auto f0 = (juce::int64) std::llround ((double) s0 / A.hopSize);
        auto f1 = juce::jmax (f0 + 1, (juce::int64) std::llround ((double) s1 / A.hopSize));
        f0 = juce::jlimit ((juce::int64) 0, (juce::int64) A.frames.size(), f0);
        f1 = juce::jlimit ((juce::int64) 0, (juce::int64) A.frames.size(), f1);

        double sumPlayed = 0.0, sumCorrected = 0.0;
        int count = 0;

        for (auto f = f0; f < f1; ++f)
        {
            const auto cents = A.frameCents ((size_t) f);
            if (std::isnan (cents))
                continue;

            const auto shift = (size_t) f < cache->curve.shiftCents.size() ? cache->curve.shiftCents[(size_t) f] : 0.0f;
            sumPlayed += cents;
            sumCorrected += cents + shift;
            ++count;
        }

        if (count > 0)
        {
            played[(size_t) k] = (float) (sumPlayed / count);
            corrected[(size_t) k] = (float) (sumCorrected / count);
        }
    }
   #else
    juce::ignoreUnused (start, end);
   #endif
}

//==============================================================================
PitchSettings WorkspaceShellModel::getPitchSettings() const
{
    const auto node = pitchSettingsNode (false);
    PitchSettings s;
    s.tuning = juce::jmax (0, (int) node.getProperty (tuningProperty, 0));
    s.key = juce::jlimit (0, (int) std::size (keyChoices), (int) node.getProperty (keyProperty, 0));
    s.referenceHz = juce::jlimit (380.0, 480.0, (double) node.getProperty (referenceProperty, defaultReferenceHz));
    return s;
}

void WorkspaceShellModel::setPitchSettings (const PitchSettings& newSettings)
{
    auto s = newSettings;
    s.tuning = juce::jlimit (0, juce::jmax (0, getTuningNames().size() - 1), s.tuning);
    s.key = juce::jlimit (0, (int) std::size (keyChoices), s.key);
    s.referenceHz = juce::jlimit (380.0, 480.0, s.referenceHz);

    const auto old = getPitchSettings();
    if (old.tuning == s.tuning && old.key == s.key && std::abs (old.referenceHz - s.referenceHz) < 1.0e-6)
        return;

    EditOps::Gesture step (ops(), "Change Tuning");

    // Undoable, unlike the rest of UI_STATE: the corrections below follow these settings.
    auto node = pitchSettingsNode (true);
    auto* um = &session().getUndoManager();
    node.setProperty (tuningProperty, s.tuning, um);
    node.setProperty (keyProperty, s.key, um);
    node.setProperty (referenceProperty, s.referenceHz, um);

   #if FERMATA_HAS_PITCHCORE
    for (const auto& src : session().getSources())
    {
        if (src.origin == "rendered" || session().getPitchState (src.uid).edits.isEmpty())
            continue;

        auto edit = workspace.getPitch().getEdit (src.uid);
        applySettings (edit.settings, s);
        workspace.getPitch().setEdit (src.uid, edit, "Change Tuning");
    }
   #endif

    ++pitchVersion;
}

juce::StringArray WorkspaceShellModel::getTuningNames() const
{
    juce::StringArray names { "Adaptive (recommended for strings)" };

   #if FERMATA_HAS_PITCHCORE
    for (auto t : fixedTunings())
        names.add (pitchcore::temperamentDisplayName (t));
   #endif

    return names;
}

juce::StringArray WorkspaceShellModel::getKeyNames() const
{
    juce::StringArray names { "Found from the notes" };
    for (const auto& k : keyChoices)
        names.add (keyName (k));
    return names;
}

//==============================================================================
void WorkspaceShellModel::correctNotes (const std::vector<PitchNoteRef>& refs, const NoteCorrection& correction)
{
   #if FERMATA_HAS_PITCHCORE
    std::map<Uid, std::vector<int>> bySource;
    for (const auto& r : refs)
        bySource[(Uid) r.source].push_back (r.note);

    EditOps::Gesture step (ops(), refs.size() == 1 ? "Correct Note" : "Correct Notes");

    for (const auto& [source, indices] : bySource)
    {
        const auto cache = pitchCacheFor (source);
        if (cache == nullptr)
            continue;

        auto edit = cache->edit;
        edit.enabled = true;
        edit.settings.transitionMs = juce::jlimit (0.0, 500.0, correction.transitionMs);

        for (auto i : indices)
        {
            if (! juce::isPositiveAndBelow (i, (int) cache->analysis->notes.size()))
                continue;

            const auto& n = cache->analysis->notes[(size_t) i];
            if (! n.correctable)
                continue;   // double stops and other non-plain notes stay as played

            auto& e = editFor (edit, n);
            e.targetCents.reset();   // back to the musical target
            e.amount = juce::jlimit (0.0, 1.0, correction.amount);
            e.vibratoScale = juce::jlimit (0.0, 2.0, correction.vibratoScale);
            e.driftCorrection = juce::jlimit (0.0, 1.0, correction.driftCorrection);
            e.bypass = false;
        }

        workspace.getPitch().setEdit (source, edit, refs.size() == 1 ? "Correct Note" : "Correct Notes");
    }
   #else
    juce::ignoreUnused (refs, correction);
   #endif
}

void WorkspaceShellModel::retargetNotes (const std::vector<std::pair<PitchNoteRef, double>>& targets)
{
   #if FERMATA_HAS_PITCHCORE
    std::map<Uid, std::vector<std::pair<int, double>>> bySource;
    for (const auto& [ref, cents] : targets)
        bySource[(Uid) ref.source].push_back ({ ref.note, cents });

    const juce::String name = targets.size() == 1 ? "Move Note" : "Move Notes";
    EditOps::Gesture step (ops(), name);

    for (const auto& [source, moves] : bySource)
    {
        const auto cache = pitchCacheFor (source);
        if (cache == nullptr)
            continue;

        auto edit = cache->edit;
        edit.enabled = true;

        for (const auto& [index, cents] : moves)
        {
            if (! juce::isPositiveAndBelow (index, (int) cache->analysis->notes.size()) || ! std::isfinite (cents))
                continue;

            auto& e = editFor (edit, cache->analysis->notes[(size_t) index]);
            e.targetCents = cents;
            e.amount = 1.0;
            e.bypass = false;
        }

        workspace.getPitch().setEdit (source, edit, name);
    }
   #else
    juce::ignoreUnused (targets);
   #endif
}

void WorkspaceShellModel::resetNotes (const std::vector<PitchNoteRef>& refs)
{
   #if FERMATA_HAS_PITCHCORE
    std::map<Uid, std::vector<int>> bySource;
    for (const auto& r : refs)
        bySource[(Uid) r.source].push_back (r.note);

    EditOps::Gesture step (ops(), "Reset Notes");

    for (const auto& [source, indices] : bySource)
    {
        const auto cache = pitchCacheFor (source);
        if (cache == nullptr || ! cache->hasEdit)
            continue;

        auto edit = cache->edit;
        bool changed = false;

        for (auto i : indices)
        {
            if (! juce::isPositiveAndBelow (i, (int) cache->analysis->notes.size()))
                continue;

            const auto& n = cache->analysis->notes[(size_t) i];

            for (int k; (k = findEditIndex (edit, n)) >= 0;)
            {
                edit.noteEdits.erase (edit.noteEdits.begin() + k);
                changed = true;
            }
        }

        if (changed)
            workspace.getPitch().setEdit (source, edit, "Reset Notes");
    }
   #else
    juce::ignoreUnused (refs);
   #endif
}

NoteCorrection WorkspaceShellModel::getCorrectionDefaults() const
{
    const auto node = pitchSettingsNode (false);
    NoteCorrection c;
    c.amount = juce::jlimit (0.0, 1.0, (double) node.getProperty (amountProperty, c.amount));
    c.vibratoScale = juce::jlimit (0.0, 2.0, (double) node.getProperty (vibratoProperty, c.vibratoScale));
    c.driftCorrection = juce::jlimit (0.0, 1.0, (double) node.getProperty (driftProperty, c.driftCorrection));
    c.transitionMs = juce::jlimit (0.0, 500.0, (double) node.getProperty (transitionProperty, c.transitionMs));
    return c;
}

void WorkspaceShellModel::setCorrectionDefaults (const NoteCorrection& c)
{
    auto node = pitchSettingsNode (true);
    node.setProperty (amountProperty, juce::jlimit (0.0, 1.0, c.amount), nullptr);
    node.setProperty (vibratoProperty, juce::jlimit (0.0, 2.0, c.vibratoScale), nullptr);
    node.setProperty (driftProperty, juce::jlimit (0.0, 1.0, c.driftCorrection), nullptr);
    node.setProperty (transitionProperty, juce::jlimit (0.0, 500.0, c.transitionMs), nullptr);
}

bool WorkspaceShellModel::isCorrectionOn (juce::Range<juce::int64> range) const
{
    for (auto s : pitchSources (range))
    {
        const auto p = session().getPitchState (s);
        if (p.edits.isNotEmpty() && ! p.enabled)
            return false;
    }

    return true;
}

void WorkspaceShellModel::setCorrectionOn (juce::Range<juce::int64> range, bool on)
{
    EditOps::Gesture step (ops(), on ? "Pitch Correction On" : "Pitch Correction Off");

    for (auto s : pitchSources (range))
    {
        const auto p = session().getPitchState (s);
        if (p.edits.isNotEmpty() && p.enabled != on)
            workspace.getPitch().setEnabled (s, on);
    }
}

} // namespace fermata::ui
