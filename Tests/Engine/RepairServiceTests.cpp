#include "TestHelpers.h"

#include <atomic>
#include <thread>

#if FERMATA_HAS_REPAIRCORE

using namespace fermata;
using Catch::Approx;

namespace
{
    constexpr double pi = 3.14159265358979323846;
    constexpr double rate = 48000.0;
    constexpr juce::int64 length = 4 * 48000;          // 4 s
    constexpr juce::int64 toneStart = 24000;           // 0.5 s of room noise first
    constexpr juce::int64 pageAt = 96000, pageLength = 28800;  // 2.0 - 2.6 s

    /** Deterministic noise in [-1, 1]. */
    struct Noise
    {
        juce::uint32 state;
        explicit Noise (juce::uint32 seed) : state (seed * 2654435761u + 1u) {}
        float next() { state = state * 1664525u + 1013904223u; return static_cast<float> (state >> 8) / 8388608.0f - 1.0f; }
    };

    /** A violin-like note (rich harmonics, vibrato) from 0.5 s, over faint room noise. */
    std::vector<float> cleanTake (juce::uint32 seed)
    {
        std::vector<float> v (static_cast<size_t> (length));
        Noise room (seed);
        for (juce::int64 i = 0; i < length; ++i)
        {
            double x = 0.0003 * room.next();
            if (i >= toneStart)
            {
                const double t = static_cast<double> (i - toneStart) / rate;
                const double theta = 2.0 * pi * 440.0 * (t - (10.0 / 1200.0 * std::log (2.0)) * std::cos (2.0 * pi * 5.5 * t) / (2.0 * pi * 5.5));
                double s = 0;
                for (int h = 1; h <= 10; ++h)
                    s += std::sin (h * theta) / h;
                x += 0.12 * s * juce::jmin (1.0, t / 0.05) * juce::jmin (1.0, static_cast<double> (length - i) / (0.1 * rate));
            }
            v[static_cast<size_t> (i)] = static_cast<float> (x);
        }
        return v;
    }

    /** A page turn: high-passed rustle reaching up to Nyquist, faded in and out. */
    std::vector<float> pageTurn (juce::uint32 seed, float gain)
    {
        std::vector<float> v (static_cast<size_t> (pageLength));
        Noise n (seed);
        float prev = 0.0f;
        for (juce::int64 i = 0; i < pageLength; ++i)
        {
            const float w = n.next();
            const double env = std::sin (pi * static_cast<double> (i) / static_cast<double> (pageLength));
            v[static_cast<size_t> (i)] = static_cast<float> ((w - prev) * env * gain);
            prev = w;
        }
        return v;
    }

    template <typename Pred>
    bool pumpUntil (Pred done, int timeoutMs = 120000)
    {
        const auto deadline = juce::Time::getMillisecondCounter() + static_cast<juce::uint32> (timeoutMs);
        while (! done())
        {
            if (juce::Time::getMillisecondCounter() > deadline)
                return false;
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        }
        return true;
    }

    /** Waits for the comp's analysis (and any render it starts) to settle; true when it is all
        analysed. A failure ends the wait at once and reports each source's state and error. */
    bool waitForCompAnalysis (RepairService& repair, const Session& session)
    {
        const bool settled = pumpUntil ([&]
        {
            const auto st = repair.getCompState();
            return st != RepairService::State::analysing && st != RepairService::State::rendering;
        });
        if (settled && repair.getCompState() == RepairService::State::analysed)
            return true;

        for (const auto& src : session.getSources())
            if (src.origin != "rendered")
                UNSCOPED_INFO ("source " << src.uid << " (" << src.file << "): state "
                               << static_cast<int> (repair.getState (src.uid)) << ", error \""
                               << repair.getError (src.uid) << "\"");
        UNSCOPED_INFO ("comp state " << static_cast<int> (repair.getCompState()) << (settled ? "" : " after 120 s"));
        return false;
    }

    int repairRenderCount (Session& s)
    {
        int n = 0;
        for (const auto& child : s.getSourcesTree())
            n += child[ids::renderKind].toString() == "repair" ? 1 : 0;
        return n;
    }

    double rmsDb (const float* x, juce::int64 from, juce::int64 to)
    {
        double s = 0;
        for (auto i = from; i < to; ++i)
            s += static_cast<double> (x[i]) * x[i];
        return 10.0 * std::log10 (juce::jmax (1e-30, s / static_cast<double> (to - from)));
    }

    double diffRmsDb (const float* a, const float* b, juce::int64 from, juce::int64 to)
    {
        double s = 0;
        for (auto i = from; i < to; ++i)
            s += (static_cast<double> (a[i]) - b[i]) * (static_cast<double> (a[i]) - b[i]);
        return 10.0 * std::log10 (juce::jmax (1e-30, s / static_cast<double> (to - from)));
    }

    bool rendersTo (Session& session, SourceManager& sources, Uid track, Uid expectedSource)
    {
        TrackRuntimeRegistry runtimes;
        auto graph = buildRenderGraph (session, sources, runtimes);
        for (const auto& t : graph->tracks)
            if (t.uid == track)
                return ! t.clipsTopFirst.empty() && t.clipsTopFirst[0].reader == sources.getReader (expectedSource).get();
        return false;
    }
}

TEST_CASE ("Noise repair: find a page turn on two mics, heal it in one step, compare with the original", "[repair][integration]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    Workspace ws (tmp.folder.getChildFile ("settings.xml"), false);
    REQUIRE (ws.newSession (tmp.folder, "Partita", rate).wasOk());
    auto& session = ws.getSession();
    auto& ops = ws.getEditOps();
    auto& repair = ws.getRepair();
    CHECK (RepairService::isAvailable());

    // Two mics hear the same note and the same page turn (louder on the near one).
    const std::vector<std::vector<float>> clean { cleanTake (1), cleanTake (2) };
    const std::vector<std::vector<float>> page { pageTurn (7, 0.05f), pageTurn (7, 0.03f) };
    std::vector<Uid> tracks, takes;
    for (int m = 0; m < 2; ++m)
    {
        auto noisy = clean[static_cast<size_t> (m)];
        for (juce::int64 i = 0; i < pageLength; ++i)
            noisy[static_cast<size_t> (pageAt + i)] += page[static_cast<size_t> (m)][static_cast<size_t> (i)];
        auto file = test::writeWav (session.getAudioFolder().getChildFile ("Mic " + juce::String (m + 1) + ".wav"), rate, 1, length,
                                    [&] (int, juce::int64 i) { return noisy[static_cast<size_t> (i)]; });
        takes.push_back (test::addSourceForFile (session, ops, file, 1, length, 1));
        tracks.push_back (ops.addTrack ("Mic " + juce::String (m + 1), 1, m));
        ClipData clip;
        clip.source = takes.back();
        clip.length = length;
        REQUIRE (ops.addClip (tracks.back(), clip) != 0);
    }

    // 1. Analysis of the comp (both takes) in the background.
    CHECK (repair.getCompState() == RepairService::State::notAnalysed);
    repair.analyseComp();
    CHECK (repair.getCompState() == RepairService::State::analysing);
    REQUIRE (waitForCompAnalysis (repair, session));
    for (auto take : takes)
    {
        CHECK (repair.getAnalysis (take) != nullptr);
        CHECK (session.resolvePath (session.getRepairState (take).analysisFile).existsAsFile());
    }

    // 2. One event, heard on both mics.
    auto events = repair.getCompEvents();
    for (const auto& e : events)
        UNSCOPED_INFO (RepairService::kindName (e.kind) << " " << e.start / rate << "-" << e.end / rate << " s on " << (int) e.places.size() << " tracks");
    REQUIRE (events.size() == 1);
    const auto page0 = events[0];
    CHECK (page0.kind == RepairService::NoiseKind::pageTurn);
    CHECK (page0.places.size() == 2);
    CHECK (page0.start <= pageAt + 2400);
    CHECK (page0.end >= pageAt + pageLength - 2400);
    CHECK_FALSE (page0.healed);
    CHECK_FALSE (page0.ignored);

    // 3. Heal it: one undo step over both tracks.
    RepairService::HealSettings settings;
    const auto healIds = repair.healEvents ({ page0.id }, settings);
    REQUIRE (healIds.size() == 1);
    CHECK (ops.getUndoDescription() == "Heal page turn at " + juce::String (page0.start / 48000 / 60) + ":"
                                       + juce::String ((page0.start / 48000) % 60).paddedLeft ('0', 2) + "."
                                       + juce::String ((page0.start / 4800) % 10));
    auto heals = repair.getHeals();
    REQUIRE (heals.size() == 1);
    CHECK (heals[0].id == healIds[0]);
    CHECK (heals[0].tracks.size() == 2);
    CHECK (heals[0].kind == RepairService::NoiseKind::pageTurn);
    CHECK (repair.getCompEvents()[0].healed);
    CHECK (repair.getState (takes[0]) == RepairService::State::rendering);

    // 4. Rendered: the page turn is much quieter, everything else is exactly the original.
    for (auto take : takes)
    {
        std::optional<juce::Result> rendered;
        repair.renderNow (take, [&] (juce::Result r) { rendered = r; });
        REQUIRE (pumpUntil ([&] { return rendered.has_value(); }));
        REQUIRE (rendered->wasOk());
        REQUIRE (session.getRepairState (take).renderIsCurrent());
    }
    CHECK (repair.getCompState() == RepairService::State::analysed);
    CHECK (repairRenderCount (session) == 2);
    for (int m = 0; m < 2; ++m)
    {
        const auto r = session.getRepairState (takes[static_cast<size_t> (m)]);
        const auto renderedFile = session.resolvePath (SourceData::fromTree (session.findSource (r.renderedSource)).file);
        CHECK (renderedFile.getParentDirectory() == session.getAudioFolder().getChildFile ("Repair"));
        const auto out = test::readWav (renderedFile);
        const auto in = test::readWav (session.resolvePath (SourceData::fromTree (session.findSource (takes[static_cast<size_t> (m)])).file));
        REQUIRE (out.getNumSamples() == length);
        const auto* ref = clean[static_cast<size_t> (m)].data();
        const auto from = pageAt + 4800, to = pageAt + pageLength - 4800;
        const double before = diffRmsDb (in.getReadPointer (0), ref, from, to);
        const double after = diffRmsDb (out.getReadPointer (0), ref, from, to);
        INFO ("mic " << m + 1 << ": page turn " << before << " dB, left after healing " << after << " dB, note " << rmsDb (ref, from, to) << " dB");
        CHECK (after < before - 6.0);
        int differing = 0;
        for (int i = 0; i < pageAt - 24000; ++i)
            differing += out.getSample (0, i) != in.getSample (0, i) ? 1 : 0;
        CHECK (differing == 0);
    }

    // 5. Playback uses the repairs; compare plays the original, instantly and without an undo step.
    for (size_t m = 0; m < 2; ++m)
        CHECK (rendersTo (session, ws.getSources(), tracks[m], session.getRepairState (takes[m]).renderedSource));
    REQUIRE (ws.saveSession().wasOk());
    const auto undoBefore = ops.getUndoDescription();
    repair.setCompareOriginal (true);
    CHECK (repair.isComparingOriginal());
    CHECK (rendersTo (session, ws.getSources(), tracks[0], takes[0]));
    CHECK_FALSE (session.hasUnsavedChanges());
    CHECK (ops.getUndoDescription() == undoBefore);
    repair.setCompareOriginal (false);
    CHECK (rendersTo (session, ws.getSources(), tracks[0], session.getRepairState (takes[0]).renderedSource));

    // 6. Undo goes back to the original; redo reuses the renders.
    REQUIRE (ops.undo());
    CHECK (repair.getHeals().empty());
    CHECK (rendersTo (session, ws.getSources(), tracks[0], takes[0]));
    REQUIRE (ops.redo());
    for (auto take : takes)
    {
        std::optional<juce::Result> rendered;
        repair.renderNow (take, [&] (juce::Result r) { rendered = r; });
        REQUIRE (pumpUntil ([&] { return rendered.has_value(); }));
        CHECK (session.getRepairState (take).renderIsCurrent());
    }
    CHECK (repairRenderCount (session) == 2);

    // 7. Keeping a noise, changing and removing a heal: one undo step each.
    repair.setIgnored (page0.id, true);
    CHECK (ops.getUndoDescription().startsWith ("Keep page turn at "));
    CHECK (repair.getCompEvents()[0].ignored);
    settings.mode = RepairService::HealMode::reduce;
    settings.reduceDb = 18.0f;
    repair.setHealSettings (healIds[0], settings);
    CHECK (ops.getUndoDescription() == "Reduce 18 dB");
    CHECK (repair.getHeals()[0].settings.mode == RepairService::HealMode::reduce);
    repair.removeHeal (healIds[0]);
    CHECK (ops.getUndoDescription() == "Remove Heal");
    CHECK (repair.getHeals().empty());
    CHECK_FALSE (repair.getCompEvents()[0].healed);

    // 8. A box drawn on one track only.
    const auto boxId = repair.heal ({ tracks[1] }, pageAt, pageAt + 4800, 2000.0f, 0.0f, {}, RepairService::NoiseKind::other);
    CHECK (boxId.isNotEmpty());
    CHECK (ops.getUndoDescription() == "Heal noise at 0:02.0");
    REQUIRE (repair.getHeals().size() == 1);
    CHECK (repair.getHeals()[0].tracks == juce::Array<Uid> { tracks[1] });
    CHECK (repair.getEdit (takes[0]).heals.empty());
    CHECK (repair.heal ({}, length + 100, length + 200, 0.0f, 0.0f, {}).isEmpty()); // nothing under it

    // 9. Noise reduction, from the room tone, then from a learnt profile.
    RepairService::NoiseSettings noise;
    noise.enabled = true;
    noise.reduceDb = 12.0f;
    repair.setNoise ({}, noise);
    CHECK (ops.getUndoDescription() == "Noise Reduction 12 dB");
    CHECK (repair.getNoise().enabled);
    CHECK_FALSE (repair.getNoise().learned);
    CHECK (repair.learnNoiseProfile ({}, 0, 1000).failed()); // too short
    REQUIRE (repair.learnNoiseProfile ({}, 2400, toneStart - 2400).wasOk());
    CHECK (ops.getUndoDescription() == "Learn Noise Profile");
    CHECK (repair.getNoise().learned);
    CHECK (repair.getEdit (takes[1]).noise.enabled);
    for (auto take : takes)
    {
        std::optional<juce::Result> rendered;
        repair.renderNow (take, [&] (juce::Result r) { rendered = r; });
        REQUIRE (pumpUntil ([&] { return rendered.has_value(); }));
        REQUIRE (rendered->wasOk());
    }
    {
        const auto r = session.getRepairState (takes[0]);
        REQUIRE (r.renderIsCurrent());
        const auto out = test::readWav (session.resolvePath (SourceData::fromTree (session.findSource (r.renderedSource)).file));
        const auto in = test::readWav (session.resolvePath (SourceData::fromTree (session.findSource (takes[0])).file));
        INFO ("room noise " << rmsDb (in.getReadPointer (0), 4800, toneStart - 4800) << " dB -> " << rmsDb (out.getReadPointer (0), 4800, toneStart - 4800));
        CHECK (rmsDb (out.getReadPointer (0), 4800, toneStart - 4800) < rmsDb (in.getReadPointer (0), 4800, toneStart - 4800) - 8.0);
    }
    repair.forgetNoiseProfile ({});
    CHECK (ops.getUndoDescription() == "Forget Noise Profile");
    CHECK_FALSE (repair.getNoise().learned);

    // 10. Reopening finds the analysis, the repairs and the renders.
    REQUIRE (ws.saveSession().wasOk());
    REQUIRE (ws.openSession (session.getFile()).wasOk());
    auto& reopened = ws.getSession();
    CHECK (ws.getRepair().getAnalysis (takes[0]) != nullptr);
    CHECK (ws.getRepair().getCompEvents().size() == 1);
    CHECK (ws.getRepair().getHeals().size() == 1);
    CHECK_FALSE (reopened.isComparingOriginal());
    REQUIRE (waitForCompAnalysis (ws.getRepair(), reopened));
    CHECK (reopened.getRepairState (takes[0]).renderIsCurrent());
}

TEST_CASE ("Noise repair works on the comp as heard: stacked takes, muted clips, other mics; caches aren't edits", "[repair][integration]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    Workspace ws (tmp.folder.getChildFile ("settings.xml"), false);
    REQUIRE (ws.newSession (tmp.folder, "Sarabande", rate).wasOk());
    auto& session = ws.getSession();
    auto& ops = ws.getEditOps();
    auto& repair = ws.getRepair();

    auto addTake = [&] (const juce::String& name, juce::uint32 seed, bool withPage, int takeNumber)
    {
        auto audio = cleanTake (seed);
        if (withPage)
        {
            const auto page = pageTurn (seed + 100, 0.05f);
            for (juce::int64 i = 0; i < pageLength; ++i)
                audio[static_cast<size_t> (pageAt + i)] += page[static_cast<size_t> (i)];
        }
        auto file = test::writeWav (session.getAudioFolder().getChildFile (name + ".wav"), rate, 1, length,
                                    [&] (int, juce::int64 i) { return audio[static_cast<size_t> (i)]; });
        return test::addSourceForFile (session, ops, file, 1, length, takeNumber);
    };

    // Close mic: takes 1 and 2 full length, take 3 on top from 1.5 to 3.5 s with 0.1 s fades,
    // and a muted take 4 over everything. The page turn (2.0-2.6 s) is in every take, but only
    // take 3 is heard there. Room mic: one clean take.
    const Uid close = ops.addTrack ("Close", 1, 0), room = ops.addTrack ("Room", 1, 1);
    const Uid t1 = addTake ("Take 1", 11, true, 1), t2 = addTake ("Take 2", 12, true, 2), t3 = addTake ("Take 3", 13, true, 3),
              t4 = addTake ("Take 4", 14, true, 4), roomTake = addTake ("Room", 15, false, 3);
    for (auto take : { t1, t2 })
    {
        ClipData c;
        c.source = take;
        c.length = length;
        REQUIRE (ops.addClip (close, c) != 0);
    }
    {
        ClipData c;
        c.source = t3;
        c.start = c.offset = 72000;
        c.length = 96000;
        c.fadeIn = c.fadeOut = 4800;
        REQUIRE (ops.addClip (close, c) != 0);
        ClipData m;
        m.source = t4;
        m.length = length;
        const auto muted = ops.addClip (close, m);
        REQUIRE (muted != 0);
        ops.setClipMuted (muted, true);
        ClipData r;
        r.source = roomTake;
        r.length = length;
        REQUIRE (ops.addClip (room, r) != 0);
    }
    REQUIRE (ws.saveSession().wasOk());

    // Only what is heard is analysed: take 1 is hidden by take 2 everywhere, take 4 is muted.
    repair.analyseComp();
    REQUIRE (waitForCompAnalysis (repair, session));
    CHECK (repair.getState (t1) == RepairService::State::notAnalysed);
    CHECK (repair.getState (t4) == RepairService::State::notAnalysed);
    CHECK (repair.getState (t2) == RepairService::State::analysed);
    CHECK (repair.getState (t3) == RepairService::State::analysed);
    CHECK (repair.getState (roomTake) == RepairService::State::analysed);

    // Finding noises isn't an edit: the session stays saved.
    CHECK_FALSE (session.hasUnsavedChanges());

    // The page turn is listed once, through take 3.
    const auto events = repair.getCompEvents();
    for (const auto& e : events)
        UNSCOPED_INFO (RepairService::kindName (e.kind) << " " << e.start / rate << "-" << e.end / rate << " s, source " << e.places[0].source);
    REQUIRE (events.size() == 1);
    REQUIRE (events[0].places.size() == 1);
    CHECK (events[0].places[0].source == t3);
    CHECK (events[0].places[0].track == close);

    // Healing it repairs take 3 where it was found and the room mic over the same time; the
    // hidden takes are left alone.
    REQUIRE (repair.healEvents ({ events[0].id }, {}).size() == 1);
    CHECK (repair.getEdit (t3).heals.size() == 1);
    REQUIRE (repair.getEdit (roomTake).heals.size() == 1);
    CHECK (repair.getEdit (roomTake).heals[0].range.start == events[0].start);
    CHECK (repair.getEdit (roomTake).heals[0].range.end == events[0].end);
    CHECK (repair.getEdit (t1).heals.empty());
    CHECK (repair.getEdit (t2).heals.empty());
    CHECK (repair.getEdit (t4).heals.empty());
    const auto heals = repair.getHeals();
    REQUIRE (heals.size() == 1);
    CHECK (heals[0].tracks.size() == 2);

    // A box over the crossfade into take 3 lands on both takes heard there.
    REQUIRE (repair.heal ({ close }, 70000, 80000, 0.0f, 0.0f, {}).isNotEmpty());
    CHECK (repair.getEdit (t2).heals.size() == 1);
    CHECK (repair.getEdit (t2).heals[0].range.end == 76800);
    CHECK (repair.getEdit (t3).heals.size() == 2);
    CHECK (repair.getEdit (t3).heals[1].range.start == 72000);
    CHECK (repair.getEdit (t1).heals.empty());

    // Noise reduction is a track setting: every take gets it, heard or not.
    RepairService::NoiseSettings noise;
    noise.enabled = true;
    repair.setNoise ({ close }, noise);
    CHECK (repair.getEdit (t1).noise.enabled);
    CHECK (repair.getEdit (t2).noise.enabled);
    CHECK (repair.getEdit (t3).noise.enabled);
    CHECK_FALSE (repair.getEdit (roomTake).noise.enabled);

    // Renders aren't edits either; and they're kept with the session without asking to save.
    REQUIRE (ws.saveSession().wasOk());
    for (auto take : { t3, roomTake })
    {
        std::optional<juce::Result> rendered;
        repair.renderNow (take, [&] (juce::Result r) { rendered = r; });
        REQUIRE (pumpUntil ([&] { return rendered.has_value(); }));
        REQUIRE (rendered->wasOk());
        REQUIRE (session.getRepairState (take).renderIsCurrent());
    }
    CHECK_FALSE (session.hasUnsavedChanges());
    const auto file = session.getFile();
    const auto renderedT3 = session.getRepairState (t3).renderedSource;
    REQUIRE (ws.openSession (file).wasOk());
    CHECK (ws.getSession().getRepairState (t3).renderedSource == renderedT3);
    CHECK (ws.getRepair().getState (roomTake) != RepairService::State::analysing);
    CHECK (ws.getRepair().getAnalysis (roomTake) != nullptr);
}

TEST_CASE ("Asking for a render while one is running ends rendered, not stuck rendering", "[repair][integration]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    Workspace ws (tmp.folder.getChildFile ("settings.xml"), false);
    REQUIRE (ws.newSession (tmp.folder, "Partita", rate).wasOk());
    auto& session = ws.getSession();
    auto& ops = ws.getEditOps();

    auto take = cleanTake (5);
    const auto page = pageTurn (11, 0.05f);
    for (juce::int64 i = 0; i < pageLength; ++i)
        take[static_cast<size_t> (pageAt + i)] += page[static_cast<size_t> (i)];
    auto file = test::writeWav (session.getAudioFolder().getChildFile ("Violin.wav"), rate, 1, length,
                                [&] (int, juce::int64 i) { return take[static_cast<size_t> (i)]; });
    const auto source = test::addSourceForFile (session, ops, file, 1, length, 1);
    ClipData clip;
    clip.source = source;
    clip.length = length;
    REQUIRE (ops.addClip (ops.addTrack ("Violin", 1, 0), clip) != 0);

    auto& repair = ws.getRepair();
    std::optional<juce::Result> analysed;
    repair.analyse (source, [&] (juce::Result r) { analysed = r; });
    REQUIRE (pumpUntil ([&] { return analysed.has_value(); }));
    REQUIRE (analysed->wasOk());
    REQUIRE (repair.heal ({}, pageAt, pageAt + pageLength, 300.0f, 0.0f, {}, RepairService::NoiseKind::pageTurn).isNotEmpty());

    // The first request starts the render; the second arrives while it runs, and is answered by
    // the same render since the edits haven't changed.
    std::optional<juce::Result> first, second;
    repair.renderNow (source, [&] (juce::Result r) { first = r; });
    repair.renderNow (source, [&] (juce::Result r) { second = r; });
    CHECK (repair.getState (source) == RepairService::State::rendering);
    REQUIRE (pumpUntil ([&] { return first.has_value() && second.has_value(); }));
    CHECK (first->wasOk());
    CHECK (second->wasOk());
    CHECK (session.getRepairState (source).renderIsCurrent());
    CHECK (repair.getState (source) == RepairService::State::analysed);

    // Nor does the edit timer leave it rendering.
    for (int i = 0; i < 20; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (repair.getState (source) == RepairService::State::analysed);
}

#if FERMATA_HAS_PITCHCORE
TEST_CASE ("Pitch correction is applied over the repaired audio, and follows the A/B switch", "[repair][pitch]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    Workspace ws (tmp.folder.getChildFile ("settings.xml"), false);
    REQUIRE (ws.newSession (tmp.folder, "Chaconne", rate).wasOk());
    auto& session = ws.getSession();
    auto& ops = ws.getEditOps();

    auto take = cleanTake (3);
    const auto page = pageTurn (9, 0.05f);
    for (juce::int64 i = 0; i < pageLength; ++i)
        take[static_cast<size_t> (pageAt + i)] += page[static_cast<size_t> (i)];
    auto file = test::writeWav (session.getAudioFolder().getChildFile ("Violin.wav"), rate, 1, length,
                                [&] (int, juce::int64 i) { return take[static_cast<size_t> (i)]; });
    const auto source = test::addSourceForFile (session, ops, file, 1, length, 1);
    const auto track = ops.addTrack ("Violin", 1, 0);
    ClipData clip;
    clip.source = source;
    clip.length = length;
    REQUIRE (ops.addClip (track, clip) != 0);

    // Without repairs, pitch correction reads the original.
    CHECK (session.getPitchState (source).inputKey.isEmpty());

    auto& repair = ws.getRepair();
    std::optional<juce::Result> analysed;
    repair.analyse (source, [&] (juce::Result r) { analysed = r; });
    REQUIRE (pumpUntil ([&] { return analysed.has_value(); }));
    REQUIRE (analysed->wasOk());
    REQUIRE (repair.heal ({}, pageAt, pageAt + pageLength, 300.0f, 0.0f, {}, RepairService::NoiseKind::pageTurn).isNotEmpty());
    const auto repairHash = RepairState::hashEdits (session.getRepairState (source).edits);
    CHECK (session.getPitchState (source).inputKey == repairHash);

    // Correct pitch; its render is made from the repaired audio once that exists.
    auto& pitch = ws.getPitch();
    analysed.reset();
    pitch.analyse (source, PitchService::Instrument::violin, [&] (juce::Result r) { analysed = r; });
    REQUIRE (pumpUntil ([&] { return analysed.has_value(); }));
    auto edit = pitch.getEdit (source);
    edit.enabled = true;
    edit.settings.targets.style = pitchcore::TargetStyle::Fixed;
    edit.settings.targets.followPlayer = false;
    pitch.setEdit (source, edit, "Correct Pitch");

    std::optional<juce::Result> repaired;
    repair.renderNow (source, [&] (juce::Result r) { repaired = r; });
    REQUIRE (pumpUntil ([&] { return repaired.has_value(); }));
    REQUIRE (repaired->wasOk());
    REQUIRE (pumpUntil ([&] { return session.getPitchState (source).renderIsCurrent()
                                     && pitch.getState (source) == PitchService::State::analysed; }));
    const auto overRepair = session.getPitchState (source).renderedSource;
    CHECK (rendersTo (session, ws.getSources(), track, overRepair));
    {
        // The corrected audio carries the repair: the page turn is quieter than in the original.
        const auto out = test::readWav (session.resolvePath (SourceData::fromTree (session.findSource (overRepair)).file));
        const auto in = test::readWav (file);
        const auto from = pageAt + 4800, to = pageAt + pageLength - 4800;
        // Compare the band above the note's harmonics: crude high-pass by first difference.
        auto hfDb = [&] (const float* x)
        {
            double s = 0;
            for (auto i = from; i < to; ++i)
                s += (static_cast<double> (x[i]) - x[i - 1]) * (static_cast<double> (x[i]) - x[i - 1]);
            return 10.0 * std::log10 (s);
        };
        CHECK (hfDb (out.getReadPointer (0)) < hfDb (in.getReadPointer (0)) - 3.0);
    }

    // A/B: the original without repairs, with pitch correction still on (rendered from the original).
    repair.setCompareOriginal (true);
    CHECK (session.getPitchState (source).inputKey.isEmpty());
    REQUIRE (pumpUntil ([&] { return session.getPitchState (source).renderIsCurrent()
                                     && pitch.getState (source) == PitchService::State::analysed; }));
    const auto overOriginal = session.getPitchState (source).renderedSource;
    CHECK (overOriginal != overRepair);
    CHECK (rendersTo (session, ws.getSources(), track, overOriginal));

    // Back: the earlier render is reused (no new one).
    repair.setCompareOriginal (false);
    REQUIRE (pumpUntil ([&] { return session.getPitchState (source).renderIsCurrent()
                                     && pitch.getState (source) == PitchService::State::analysed; }));
    CHECK (session.getPitchState (source).renderedSource == overRepair);
}
#endif

#endif

TEST_CASE ("Jobs that make the same folder at the same moment all succeed", "[repair][files]")
{
    // Two takes analysed side by side both create the Analysis folder; juce::File::createDirectory()
    // fails for whichever loses that race, which once left a take "failed" on Windows CI.
    fermata::test::TempFolder tmp;
    for (int round = 0; round < 20; ++round)
    {
        const auto dir = tmp.folder.getChildFile ("round " + juce::String (round)).getChildFile ("Analysis");
        constexpr int threads = 8;
        std::atomic<int> ready { 0 }, succeeded { 0 };
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t)
            // Each thread gets its own copy of the File: on Windows, juce::String::toWideCharPointer()
            // writes its conversion into the string's own buffer, so one String must never be used
            // by several threads at once (the jobs in the app each have their own copy too).
            pool.emplace_back ([&, folder = dir]
            {
                ++ready;
                while (ready.load() < threads) {}
                if (fermata::ensureDirectory (folder))
                    ++succeeded;
            });
        for (auto& t : pool)
            t.join();
        CHECK (succeeded.load() == threads);
        CHECK (dir.isDirectory());
    }
}
