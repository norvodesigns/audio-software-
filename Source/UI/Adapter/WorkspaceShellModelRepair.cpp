// The noise repair side of the Edit workspace: RepairModel over the engine's RepairService
// (see the class comment in WorkspaceShellModel.h). Without repaircore in the build there is
// no RepairModel, and the Edit page leaves its repair tools out.

#include "WorkspaceShellModel.h"

#if FERMATA_HAS_REPAIRCORE
 #include "Engine/RepairService.h"
#endif

#include <algorithm>
#include <map>
#include <optional>
#include <set>

namespace fermata::ui
{

#if ! FERMATA_HAS_REPAIRCORE

std::unique_ptr<RepairModel> WorkspaceShellModel::createRepairModel (WorkspaceShellModel&)
{
    return nullptr;
}

#else

namespace
{
    const juce::Identifier editType { "EDIT" };
    const juce::Identifier repairStrengthProperty { "repairStrength" };
    const juce::Identifier keepRoomToneProperty { "keepRoomTone" };

    NoiseKind toNoiseKind (RepairService::NoiseKind k) noexcept
    {
        switch (k)
        {
            case RepairService::NoiseKind::click:    return NoiseKind::bowClick;
            case RepairService::NoiseKind::pageTurn: return NoiseKind::pageTurn;
            case RepairService::NoiseKind::creak:    return NoiseKind::chairCreak;
            case RepairService::NoiseKind::breath:   return NoiseKind::breath;
            case RepairService::NoiseKind::cough:    return NoiseKind::cough;
            case RepairService::NoiseKind::rumble:   return NoiseKind::rumble;
            case RepairService::NoiseKind::other:    break;
        }

        return NoiseKind::other;
    }

    bool overlaps (juce::int64 aStart, juce::int64 aEnd, juce::int64 bStart, juce::int64 bEnd) noexcept
    {
        return aStart < bEnd && bStart < aEnd;
    }
}

//==============================================================================
/** Noises are the comp's, merged across tracks, and every repair applies to all tracks, like
    every other Edit page change. The engine's event ids are strings; the page gets small
    numbers that stay the same for the life of the adapter. */
class WorkspaceShellModel::RepairAdapter final : public RepairModel,
                                                 private juce::ChangeListener
{
public:
    explicit RepairAdapter (WorkspaceShellModel& o) : owner (o)
    {
        service().addChangeListener (this);
    }

    ~RepairAdapter() override
    {
        service().removeChangeListener (this);
    }

    //==============================================================================
    juce::uint32 getRepairVersion() const override
    {
        // The service broadcasts analysis and render progress; the edits themselves live in the
        // session, whose changes already move the edit version.
        return version + owner.editVersion;
    }

    RepairStatus getRepairStatus() const override
    {
        RepairStatus status;
        const auto state = service().getCompState();
        status.analysing = state == RepairService::State::analysing;
        status.rendering = state == RepairService::State::rendering;

        if (status.analysing)
        {
            const auto sources = compSources();
            int done = 0;

            for (auto s : sources)
            {
                const auto st = service().getState (s);
                done += (st == RepairService::State::analysed || st == RepairService::State::rendering) ? 1 : 0;
            }

            status.progress = sources.empty() ? 0.0 : (double) done / (double) sources.size();
        }

        return status;
    }

    std::vector<NoiseEvent> getNoises() const override
    {
        analyseIfNeeded();

        const auto nyquist = (float) (owner.sampleRate() * 0.5);
        std::vector<NoiseEvent> result;

        for (const auto& e : service().getCompEvents())
        {
            NoiseEvent n;
            n.id = idFor (e.id);
            n.kind = toNoiseKind (e.kind);
            n.start = e.start;
            n.end = e.end;
            n.lowHz = juce::jmax (20.0f, e.lowHz);
            n.highHz = e.highHz > 0.0f ? e.highHz : nyquist;
            n.confidence = e.confidence;
            n.levelDb = e.levelDb;
            n.state = e.ignored ? NoiseState::kept : e.healed ? NoiseState::healed : NoiseState::review;
            result.push_back (n);
        }

        return result;
    }

    //==============================================================================
    void healNoises (const std::vector<int>& ids) override
    {
        juce::StringArray engineIds;

        for (auto id : ids)
            if (const auto e = engineId (id); e.isNotEmpty())
                engineIds.add (e);

        if (engineIds.isEmpty() || owner.engine().isRecording())
            return;

        const auto settings = healSettings (RepairService::HealMode::heal, 0.0f);
        const auto events = service().getCompEvents();
        const auto anyKept = std::any_of (events.begin(), events.end(), [&] (const RepairService::CompEvent& e)
                                          { return e.ignored && engineIds.contains (e.id); });

        if (! anyKept)
        {
            service().healEvents (engineIds, settings);   // named by the service ("Heal 3 page turns")
            return;
        }

        // A kept noise that is healed after all is no longer kept: one step for both.
        juce::String name = "Heal " + juce::String (engineIds.size()) + " noises";

        for (const auto& e : events)
            if (engineIds.size() == 1 && e.id == engineIds[0])
                name = "Heal " + RepairService::kindName (e.kind) + " at " + owner.placeText (e.start);

        EditOps::Gesture step (owner.ops(), name);

        for (const auto& e : events)
            if (e.ignored && engineIds.contains (e.id))
                service().setIgnored (e.id, false);

        service().healEvents (engineIds, settings);
        owner.nameStep (name);
    }

    void keepNoise (int id, bool keep) override
    {
        if (const auto e = engineId (id); e.isNotEmpty() && ! owner.engine().isRecording())
            service().setIgnored (e, keep);
    }

    void unhealNoise (int id) override
    {
        const auto e = engineId (id);

        if (e.isEmpty() || owner.engine().isRecording())
            return;

        std::optional<RepairService::CompEvent> event;
        for (const auto& c : service().getCompEvents())
            if (c.id == e)
                event = c;

        if (! event.has_value())
            return;

        juce::StringArray covering;
        for (const auto& h : service().getHeals())
            if (overlaps (h.start, h.end, event->start, event->end))
                covering.add (h.id);

        if (covering.isEmpty())
            return;

        EditOps::Gesture step (owner.ops(), "Remove repair at " + owner.placeText (event->start));

        for (const auto& h : covering)
            service().removeHeal (h);
    }

    void repairRegion (juce::int64 start, juce::int64 end, float lowHz, float highHz, float reduceDb) override
    {
        if (end <= start || owner.engine().isRecording())
            return;

        const auto nyquist = (float) (owner.sampleRate() * 0.5);

        // Name the repair after a found noise when the box is that noise's box.
        auto kind = RepairService::NoiseKind::other;
        const auto tolerance = (juce::int64) (owner.sampleRate() * 0.005);

        for (const auto& e : service().getCompEvents())
            if (std::abs (e.start - start) <= tolerance && std::abs (e.end - end) <= tolerance)
                kind = e.kind;

        service().heal ({}, start, end,
                        lowHz <= 25.0f ? 0.0f : lowHz,
                        highHz >= nyquist * 0.98f ? 0.0f : highHz,
                        healSettings (reduceDb > 0.0f ? RepairService::HealMode::reduce : RepairService::HealMode::heal, reduceDb),
                        kind);
    }

    //==============================================================================
    float getRepairStrength() const override
    {
        return juce::jlimit (0.0f, 1.0f, (float) editState().getProperty (repairStrengthProperty, 1.0f));
    }

    bool getKeepRoomTone() const override
    {
        return (bool) editState().getProperty (keepRoomToneProperty, true);
    }

    void setRepairDefaults (float strength, bool keepRoomTone) override
    {
        // Settings for the next heals, kept with the session's view state (not undoable).
        auto node = owner.session().getUiState().getOrCreateChildWithName (editType, nullptr);
        node.setProperty (repairStrengthProperty, juce::jlimit (0.0f, 1.0f, strength), nullptr);
        node.setProperty (keepRoomToneProperty, keepRoomTone, nullptr);
        ++version;
    }

    //==============================================================================
    NoiseReduction getNoiseReduction() const override
    {
        const auto s = service().getNoise ({});
        return { s.enabled, s.reduceDb, s.sensitivity, s.learned };
    }

    void setNoiseReduction (const NoiseReduction& n) override
    {
        RepairService::NoiseSettings s;
        s.enabled = n.enabled;
        s.reduceDb = juce::jlimit (0.0f, 40.0f, n.reduceDb);
        s.sensitivity = juce::jlimit (0.0f, 1.0f, n.sensitivity);
        service().setNoise ({}, s);

        // Named for where it ends up, also when a slider drag makes it one step.
        owner.nameStep (s.enabled ? "Noise Reduction " + juce::String (juce::roundToInt (s.reduceDb)) + " dB"
                                  : juce::String ("Noise Reduction Off"));
        ++version;
    }

    juce::Result learnNoiseProfile (juce::int64 start, juce::int64 end) override
    {
        if (! owner.workspace.sessionHasFile())
            return juce::Result::fail ("Save the session first: the noise profile is kept with it.");

        EditOps::Gesture step (owner.ops(), "Learn Noise Profile");
        const auto result = service().learnNoiseProfile ({}, juce::jmin (start, end), juce::jmax (start, end));

        // Learning is how the reduction is asked for, so it comes on with it, in the same step.
        if (result.wasOk())
            if (auto s = service().getNoise ({}); ! s.enabled)
            {
                s.enabled = true;
                service().setNoise ({}, s);
                owner.nameStep ("Learn Noise Profile");
            }

        ++version;
        return result;
    }

    void forgetNoiseProfile() override
    {
        service().forgetNoiseProfile ({});
        ++version;
    }

    void setCompareOriginal (bool compare) override  { service().setCompareOriginal (compare); }
    bool isComparingOriginal() const override         { return service().isComparingOriginal(); }

private:
    RepairService& service() const noexcept { return owner.workspace.getRepair(); }

    juce::ValueTree editState() const
    {
        return owner.session().getState().getChildWithName (ids::UI_STATE).getChildWithName (editType);
    }

    RepairService::HealSettings healSettings (RepairService::HealMode mode, float reduceDb) const
    {
        RepairService::HealSettings s;
        s.mode = mode;
        s.strength = getRepairStrength();
        s.keepRoomTone = getKeepRoomTone();

        if (reduceDb > 0.0f)
            s.reduceDb = reduceDb;

        return s;
    }

    /** In a saved session the comp's sources are analysed once each, when the page first asks. */
    void analyseIfNeeded() const
    {
        if (analyseRequested == owner.editVersion)
            return;

        analyseRequested = owner.editVersion;

        if (service().getCompState() == RepairService::State::notAnalysed && ! owner.engine().isRecording())
            service().analyseComp();
    }

    std::vector<Uid> compSources() const
    {
        std::set<Uid> sources;

        for (auto track : owner.session().getTracksTree())
            for (const auto& c : owner.session().getClips (static_cast<Uid> (static_cast<juce::int64> (track[ids::uid])), compLane))
                if (! c.muted && c.length > 0)
                    sources.insert (c.source);

        return { sources.begin(), sources.end() };
    }

    int idFor (const juce::String& engineEventId) const
    {
        if (const auto it = idsByEngine.find (engineEventId); it != idsByEngine.end())
            return it->second;

        const auto id = (int) idsByEngine.size() + 1;
        idsByEngine[engineEventId] = id;
        engineById[id] = engineEventId;
        return id;
    }

    juce::String engineId (int id) const
    {
        if (const auto it = engineById.find (id); it != engineById.end())
            return it->second;

        return {};
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override  { ++version; }

    WorkspaceShellModel& owner;
    juce::uint32 version = 0;
    mutable juce::uint32 analyseRequested = 0;
    mutable std::map<juce::String, int> idsByEngine;
    mutable std::map<int, juce::String> engineById;
};

std::unique_ptr<RepairModel> WorkspaceShellModel::createRepairModel (WorkspaceShellModel& owner)
{
    return std::make_unique<RepairAdapter> (owner);
}

#endif

} // namespace fermata::ui
