// The Pitch workspace side of WorkspaceShellModel (see the class comment in the header).

#include "WorkspaceShellModel.h"
#include "TakeWaveform.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>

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

    //==============================================================================
    // Double stops: each string is a note of its own. Both strings fixed together are written as
    // one note edit without targets, which pitchcore's correctDoubleStops rule moves to the main
    // note's target and the pure interval from it (and keeps following the tuning settings).
    // Anything else gives both strings explicit targets with the amount already applied.

    /** Where the other string of a double stop belongs: the pure interval from the main note's
        target, or the interval as played where there is no pure one near (pitchcore's rule). */
    double secondTarget (const pitchcore::Note& n, double mainTarget)
    {
        const auto pure = pureIntervalCents (n.secondCents - n.centerCents);
        return std::isnan (pure) ? n.secondCents + (mainTarget - n.centerCents) : mainTarget + pure;
    }

    /** The other string's written note, spelled from the main note's and the interval's size. */
    juce::String secondName (const pitchcore::Spelling& main, int mainMidi, int secondMidi)
    {
        if (! main.known())
            return juce::String (pitchcore::midiNoteName (secondMidi));

        static constexpr char letters[] = { 'C', 'D', 'E', 'F', 'G', 'A', 'B' };
        static constexpr int naturalPc[] = { 0, 2, 4, 5, 7, 9, 11 };
        static constexpr int letterSteps[] = { 0, 1, 1, 2, 2, 3, 3, 4, 5, 5, 6, 6 };   // the tritone as a fourth

        const auto semitones = secondMidi - mainMidi;
        const auto size = std::abs (semitones);
        const auto steps = (size / 12) * 7 + letterSteps[size % 12];
        const auto mainIndex = (int) (std::find (std::begin (letters), std::end (letters), main.letter) - std::begin (letters));
        const auto index = (((mainIndex + (semitones >= 0 ? steps : -steps)) % 7) + 7) % 7;

        auto accidental = ((secondMidi % 12) - naturalPc[index] + 24) % 12;
        if (accidental > 6)
            accidental -= 12;

        if (std::abs (accidental) > 2)
            return juce::String (pitchcore::midiNoteName (secondMidi));

        return noteName (pitchcore::Spelling { letters[index], accidental }, secondMidi);
    }

    struct Strings { double main = 0.0, second = 0.0; };

    /** Where the two strings of a double stop sound, given its resolved correction. */
    Strings soundingStrings (const pitchcore::Note& n, const pitchcore::ResolvedNote& r)
    {
        return { n.centerCents + (r.doubleStop ? r.centerShiftCents : 0.0),
                 n.secondCents + (r.doubleStop ? r.secondShiftCents : 0.0) };
    }

    void eraseEdits (pitchcore::PitchEdit& edit, const pitchcore::Note& n)
    {
        for (int k; (k = findEditIndex (edit, n)) >= 0;)
            edit.noteEdits.erase (edit.noteEdits.begin() + k);
    }

    /** Puts each string of a double stop at a pitch of its own (the amount already applied); a
        double stop with both strings as played has no edit. */
    void placeStrings (pitchcore::PitchEdit& edit, const pitchcore::Note& n, Strings to)
    {
        if (std::abs (to.main - n.centerCents) < 0.01 && std::abs (to.second - n.secondCents) < 0.01)
        {
            eraseEdits (edit, n);
            return;
        }

        auto& e = editFor (edit, n);
        e.targetCents = to.main;
        e.secondTargetCents = to.second;
        e.amount = 1.0;
        e.bypass = false;
    }

    /** Whether one string of a double stop has a correction of its own. */
    bool stringEdited (const pitchcore::PitchEdit& edit, const pitchcore::Note& n, int voice)
    {
        const auto i = findEditIndex (edit, n);
        if (i < 0)
            return false;

        const auto& e = edit.noteEdits[(size_t) i];
        if (e.bypass)
            return false;

        const auto& target = voice == 0 ? e.targetCents : e.secondTargetCents;
        if (target.has_value())
            return std::abs (*target - (voice == 0 ? n.centerCents : n.secondCents)) >= 0.01;

        return edit.settings.correctDoubleStops;   // fixed with the other string
    }

    /** Readies an edit for writing. Edits from before double stops could be fixed as a whole left
        a string without a target where it was played; that is spelled out before the rule that
        moves such strings is switched on, so nothing already corrected changes. */
    void prepareForDoubleStops (pitchcore::PitchEdit& edit, const pitchcore::Analysis& A)
    {
        if (edit.settings.correctDoubleStops)
            return;

        for (const auto& n : A.notes)
        {
            if (! n.isDoubleStop())
                continue;

            if (const auto i = findEditIndex (edit, n); i >= 0)
            {
                auto& e = edit.noteEdits[(size_t) i];
                if (! e.targetCents.has_value())       e.targetCents = n.centerCents;
                if (! e.secondTargetCents.has_value()) e.secondTargetCents = n.secondCents;
            }
        }

        edit.settings.correctDoubleStops = true;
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
    std::vector<float> corrected, secondCorrected;   // per frame, as heard now
    std::vector<int> doubleStopAt;                   // per frame, the double stop playing (-1 = none)
    std::map<int, double> doubleStopConfidence;      // per double stop, how steadily both strings were heard

    /** The resolved notes with the correction switched on (Compare A/B aside): where each note
        goes, which is what an edit of one string keeps the other at. */
    const std::vector<pitchcore::ResolvedNote>& resolvedWhenOn (pitchcore::CorrectionCurve& scratch) const
    {
        if (edit.enabled)
            return curve.notes;

        auto on = edit;
        on.enabled = true;
        scratch = pitchcore::buildCorrectionCurve (*analysis, on, targets);
        return scratch.notes;
    }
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

        c.doubleStopAt.assign (analysis->frames.size(), -1);
        const auto hop = (pitchcore::SampleIndex) juce::jmax (1, analysis->hopSize);
        const auto frames = (pitchcore::SampleIndex) analysis->frames.size();

        for (size_t i = 0; i < analysis->notes.size(); ++i)
        {
            const auto& n = analysis->notes[i];
            if (! n.isDoubleStop())
                continue;

            const auto first = juce::jlimit ((pitchcore::SampleIndex) 0, frames, (n.start + hop / 2) / hop);
            const auto last = juce::jlimit ((pitchcore::SampleIndex) 0, frames, (n.end + hop / 2) / hop);
            int both = 0;

            for (auto f = first; f < last; ++f)
            {
                c.doubleStopAt[(size_t) f] = (int) i;

                // The tracker's periodicity is low on two strings by nature, so the judgement's
                // confidence is the share of frames that hear both strings near their pitches.
                const auto a = analysis->frameCents ((size_t) f);
                const auto b = (size_t) f < analysis->secondCents.size() ? analysis->secondCents[(size_t) f] : std::numeric_limits<float>::quiet_NaN();
                const auto near = [] (float x, double to) { return ! std::isnan (x) && std::abs ((double) x - to) <= 50.0; };

                if ((near (a, n.centerCents) && near (b, n.secondCents)) || (near (a, n.secondCents) && near (b, n.centerCents)))
                    ++both;
            }

            c.doubleStopConfidence[(int) i] = last > first ? (double) both / (double) (last - first) : 0.0;
        }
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
            c.edit.settings.correctDoubleStops = true;
        }

        if (const auto key = targetsKey (c.edit.settings); key != c.targetsKey)
        {
            c.targets = pitchcore::detectedNoteTargets (*analysis, c.edit.settings.tuning, c.edit.settings.targets);
            c.targetsKey = key;
        }

        c.curve = pitchcore::buildCorrectionCurve (*analysis, c.edit, c.targets);
        c.corrected = pitchcore::correctedPitchCurve (*analysis, c.curve);
        c.secondCorrected = pitchcore::correctedSecondPitchCurve (*analysis, c.curve);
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
            p.ref = { (juce::int64) piece.clip.source, (int) i, 0 };
            p.start = juce::jmax (start, piece.start);
            p.end = juce::jmin (end, piece.end);
            p.targetCents = target.cents;
            p.name = noteName (target.spelling, target.midi);
            p.take = clip.take;

            if (n.isDoubleStop())
            {
                // Two notes, one per string, each judged against a target of its own.
                const auto now = soundingStrings (n, resolved);
                const auto otherTarget = secondTarget (n, target.cents);
                const auto otherName = secondName (target.spelling, target.midi, (int) std::lround (otherTarget / 100.0));
                const auto found = cache->doubleStopConfidence.find ((int) i);
                const auto confidence = found != cache->doubleStopConfidence.end() ? found->second : 0.0;
                const auto seconds = (double) n.length() / juce::jmax (1.0, A.sampleRate);

                for (int voice = 0; voice < 2; ++voice)
                {
                    auto s = p;
                    s.ref.voice = voice;
                    s.doubleStop = true;
                    s.playedCents = voice == 0 ? n.centerCents : n.secondCents;
                    s.targetCents = voice == 0 ? target.cents : otherTarget;
                    s.correctedCents = voice == 0 ? now.main : now.second;
                    s.partnerCents = voice == 0 ? now.second : now.main;
                    s.name = voice == 0 ? p.name : otherName;
                    s.partnerName = voice == 0 ? otherName : p.name;
                    s.edited = cache->hasEdit && stringEdited (cache->edit, n, voice);
                    s.vibratoRateHz = voice == 0 ? n.vibratoRateHz : 0.0;
                    s.vibratoDepthCents = voice == 0 ? n.vibratoDepthCents : 0.0;

                    const auto judgement = pitchcore::classifyIntonation (s.correctedCents, s.targetCents, seconds, confidence);
                    s.deviationCents = judgement.deviationCents;
                    s.intonation = toIntonation ((int) judgement.severity);
                    notes.push_back (std::move (s));
                }

                continue;
            }

            p.playedCents = measured.valid ? measured.perceivedCents : n.centerCents;

            // Where it sounds now: a corrected note's centre moves by the curve's shift.
            p.correctedCents = std::abs (resolved.centerShiftCents) > 1.0e-9 ? n.centerCents + resolved.centerShiftCents
                                                                 : p.playedCents;

            const auto confidence = measured.valid ? measured.confidence * (n.correctable ? 1.0 : 0.5) : 0.0;
            const auto judgement = pitchcore::classifyIntonation (p.correctedCents, p.targetCents,
                                                                  measured.durationSeconds, confidence);
            p.deviationCents = judgement.deviationCents;
            p.intonation = toIntonation ((int) judgement.severity);
            p.correctable = n.correctable;
            p.edited = cache->hasEdit && findEditIndex (cache->edit, n) >= 0;
            p.vibratoRateHz = n.vibratoRateHz;
            p.vibratoDepthCents = n.vibratoDepthCents;
            notes.push_back (std::move (p));
        }
    }

    std::stable_sort (notes.begin(), notes.end(), [] (const auto& a, const auto& b) { return a.start < b.start; });
   #else
    juce::ignoreUnused (range);
   #endif

    return notes;
}

void WorkspaceShellModel::getPitchCurves (juce::int64 start, juce::int64 end, int numPoints, PitchCurves& curves) const
{
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto size = (size_t) juce::jmax (0, numPoints);

    for (auto* v : { &curves.played, &curves.corrected, &curves.secondPlayed, &curves.secondCorrected })
        v->assign (size, nan);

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

        double sumPlayed = 0.0, sumCorrected = 0.0, sumSecond = 0.0, sumSecondCorrected = 0.0;
        int count = 0, secondCount = 0;

        auto at = [nan] (const std::vector<float>& v, size_t i) { return i < v.size() ? v[i] : nan; };

        for (auto f = f0; f < f1; ++f)
        {
            const auto t = (size_t) f;
            auto played = A.frameCents (t), corrected = at (cache->corrected, t);
            auto second = nan, secondCorrected = nan;

            if (const auto owner = t < cache->doubleStopAt.size() ? cache->doubleStopAt[t] : -1; owner >= 0)
            {
                // Inside a double stop either measurement can follow either string: each goes to
                // the string it is nearer.
                const auto& n = A.notes[(size_t) owner];
                second = at (A.secondCents, t);
                secondCorrected = at (cache->secondCorrected, t);

                auto distance = [] (float c, double to) { return std::isnan (c) ? 0.0 : std::abs ((double) c - to); };
                const auto straight = distance (played, n.centerCents) + distance (second, n.secondCents);
                const auto crossed = distance (played, n.secondCents) + distance (second, n.centerCents);

                if (crossed < straight)
                {
                    std::swap (played, second);
                    std::swap (corrected, secondCorrected);
                }
            }

            if (! std::isnan (played))
            {
                sumPlayed += played;
                sumCorrected += std::isnan (corrected) ? played : corrected;
                ++count;
            }

            if (! std::isnan (second))
            {
                sumSecond += second;
                sumSecondCorrected += std::isnan (secondCorrected) ? second : secondCorrected;
                ++secondCount;
            }
        }

        if (count > 0)
        {
            curves.played[(size_t) k] = (float) (sumPlayed / count);
            curves.corrected[(size_t) k] = (float) (sumCorrected / count);
        }

        if (secondCount > 0)
        {
            curves.secondPlayed[(size_t) k] = (float) (sumSecond / secondCount);
            curves.secondCorrected[(size_t) k] = (float) (sumSecondCorrected / secondCount);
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
#if FERMATA_HAS_PITCHCORE
namespace
{
    /** The strings of each note asked for, per source: bit 0 the note (or a double stop's main
        string), bit 1 a double stop's other string. */
    std::map<Uid, std::map<int, int>> stringsBySource (const std::vector<PitchNoteRef>& refs)
    {
        std::map<Uid, std::map<int, int>> result;
        for (const auto& r : refs)
            result[(Uid) r.source][r.note] |= (r.voice == 1 ? 2 : 1);
        return result;
    }
}
#endif

void WorkspaceShellModel::correctNotes (const std::vector<PitchNoteRef>& refs, const NoteCorrection& correction)
{
   #if FERMATA_HAS_PITCHCORE
    const juce::String name = refs.size() == 1 ? "Correct Note" : "Correct Notes";
    EditOps::Gesture step (ops(), name);
    const auto amount = juce::jlimit (0.0, 1.0, correction.amount);

    for (const auto& [source, strings] : stringsBySource (refs))
    {
        const auto cache = pitchCacheFor (source);
        if (cache == nullptr)
            continue;

        const auto& A = *cache->analysis;
        pitchcore::CorrectionCurve scratch;
        const auto& on = cache->resolvedWhenOn (scratch);

        auto edit = cache->edit;
        prepareForDoubleStops (edit, A);
        edit.enabled = true;
        edit.settings.transitionMs = juce::jlimit (0.0, 500.0, correction.transitionMs);

        for (const auto& [i, which] : strings)
        {
            if (! juce::isPositiveAndBelow (i, (int) A.notes.size()) || ! juce::isPositiveAndBelow (i, (int) cache->targets.notes.size()))
                continue;

            const auto& n = A.notes[(size_t) i];

            if (n.isDoubleStop())
            {
                if (which == 3)
                {
                    // Both strings: the main one to its target, the other to the pure interval from
                    // it (pitchcore's rule, so they follow later changes of tuning).
                    auto& e = editFor (edit, n);
                    e.targetCents.reset();
                    e.secondTargetCents.reset();
                    e.amount = amount;
                    e.bypass = false;
                }
                else
                {
                    // One string toward its target; the other stays where it sounds.
                    const auto mainTarget = cache->targets.notes[(size_t) i].cents;
                    auto to = soundingStrings (n, on[(size_t) i]);

                    if (which == 1)
                        to.main = n.centerCents + amount * (mainTarget - n.centerCents);
                    else
                        to.second = n.secondCents + amount * (secondTarget (n, mainTarget) - n.secondCents);

                    placeStrings (edit, n, to);
                }

                continue;
            }

            if (! n.correctable)
                continue;   // too unsteady to correct: stays as played

            auto& e = editFor (edit, n);
            e.targetCents.reset();   // back to the musical target
            e.amount = amount;
            e.vibratoScale = juce::jlimit (0.0, 2.0, correction.vibratoScale);
            e.driftCorrection = juce::jlimit (0.0, 1.0, correction.driftCorrection);
            e.bypass = false;
        }

        workspace.getPitch().setEdit (source, edit, name);
    }
   #else
    juce::ignoreUnused (refs, correction);
   #endif
}

void WorkspaceShellModel::retargetNotes (const std::vector<std::pair<PitchNoteRef, double>>& targets)
{
   #if FERMATA_HAS_PITCHCORE
    struct Move { std::optional<double> main, second; };
    std::map<Uid, std::map<int, Move>> bySource;

    for (const auto& [ref, cents] : targets)
    {
        if (! std::isfinite (cents))
            continue;

        auto& move = bySource[(Uid) ref.source][ref.note];
        (ref.voice == 1 ? move.second : move.main) = cents;
    }

    const juce::String name = targets.size() == 1 ? "Move Note" : "Move Notes";
    EditOps::Gesture step (ops(), name);

    for (const auto& [source, moves] : bySource)
    {
        const auto cache = pitchCacheFor (source);
        if (cache == nullptr)
            continue;

        const auto& A = *cache->analysis;
        pitchcore::CorrectionCurve scratch;
        const auto& on = cache->resolvedWhenOn (scratch);

        auto edit = cache->edit;
        prepareForDoubleStops (edit, A);
        edit.enabled = true;

        for (const auto& [index, move] : moves)
        {
            if (! juce::isPositiveAndBelow (index, (int) A.notes.size()))
                continue;

            const auto& n = A.notes[(size_t) index];

            if (n.isDoubleStop())
            {
                auto to = soundingStrings (n, on[(size_t) index]);
                if (move.main.has_value())   to.main = *move.main;
                if (move.second.has_value()) to.second = *move.second;
                placeStrings (edit, n, to);
                continue;
            }

            if (! move.main.has_value())
                continue;

            auto& e = editFor (edit, n);
            e.targetCents = *move.main;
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
    EditOps::Gesture step (ops(), "Reset Notes");

    for (const auto& [source, strings] : stringsBySource (refs))
    {
        const auto cache = pitchCacheFor (source);
        if (cache == nullptr || ! cache->hasEdit)
            continue;

        const auto& A = *cache->analysis;
        pitchcore::CorrectionCurve scratch;
        const auto& on = cache->resolvedWhenOn (scratch);

        auto edit = cache->edit;
        prepareForDoubleStops (edit, A);
        bool changed = false;

        for (const auto& [i, which] : strings)
        {
            if (! juce::isPositiveAndBelow (i, (int) A.notes.size()))
                continue;

            const auto& n = A.notes[(size_t) i];
            if (findEditIndex (edit, n) < 0)
                continue;

            changed = true;

            if (n.isDoubleStop() && which != 3)
            {
                // One string back as played; the other stays where it sounds.
                auto to = soundingStrings (n, on[(size_t) i]);
                if (which == 1)
                    to.main = n.centerCents;
                else
                    to.second = n.secondCents;

                placeStrings (edit, n, to);
                continue;
            }

            eraseEdits (edit, n);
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
