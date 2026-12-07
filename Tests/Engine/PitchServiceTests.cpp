#include "TestHelpers.h"

#if FERMATA_HAS_PITCHCORE

using namespace fermata;
using Catch::Approx;

namespace
{
    constexpr double pi = 3.14159265358979323846;
    constexpr double rate = 48000.0;

    /** Bowed-string-like tone: rich harmonics, gentle vibrato, soft attack and release. */
    float violinTone (juce::int64 i, double f0, juce::int64 length)
    {
        const double t = static_cast<double> (i) / rate;

        // +/- 8 cents of vibrato at 5.5 Hz, as frequency modulation (integrated phase).
        const double depth = 8.0 / 1200.0 * std::log (2.0);
        const double theta = 2.0 * pi * f0 * (t - depth * std::cos (2.0 * pi * 5.5 * t) / (2.0 * pi * 5.5));

        double v = 0;
        for (int h = 1; h <= 8; ++h)
            v += std::sin (h * theta) / h;

        const double attack = juce::jmin (1.0, t / 0.04);
        const double release = juce::jmin (1.0, static_cast<double> (length - i) / (0.05 * rate));
        return static_cast<float> (0.2 * v * attack * release);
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

    double measuredCents (const juce::File& file)
    {
        auto audio = test::readWav (file);
        auto analysis = pitchcore::analyzeMono (audio.getReadPointer (0), audio.getNumSamples(), rate);
        REQUIRE (analysis.notes.size() == 1);
        return analysis.notes[0].centerCents;
    }

    int renderedSourceCount (Session& s)
    {
        int n = 0;
        for (auto& src : s.getSources())
            n += src.origin == "rendered" ? 1 : 0;
        return n;
    }
}

TEST_CASE ("Pitch correction: analyse a take, correct it, play the corrected audio", "[pitch][integration]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    Workspace ws (tmp.folder.getChildFile ("settings.xml"), false);
    REQUIRE (ws.newSession (tmp.folder, "Meditation", rate).wasOk());
    auto& session = ws.getSession();
    auto& ops = ws.getEditOps();
    auto& pitch = ws.getPitch();

    // A long A played 16 cents sharp of A = 441 (Matt's reference).
    constexpr juce::int64 length = 72000; // 1.5 s
    const double playedHz = 441.0 * std::exp2 (16.0 / 1200.0);
    auto file = test::writeWav (session.getAudioFolder().getChildFile ("Violin T001.wav"), rate, 1, length,
                                [&] (int, juce::int64 i) { return violinTone (i, playedHz, length); });
    const auto source = test::addSourceForFile (session, ops, file, 1, length, 1);
    const auto track = ops.addTrack ("Violin", 1, 0);
    ClipData clip;
    clip.source = source;
    clip.length = length;
    REQUIRE (ops.addClip (track, clip) != 0);

    CHECK (PitchService::isAvailable());
    CHECK (pitch.getState (source) == PitchService::State::notAnalysed);

    // 1. Analysis
    std::optional<juce::Result> analysed;
    auto job = pitch.analyse (source, PitchService::Instrument::violin, [&] (juce::Result r) { analysed = r; });
    if (analysed.has_value())
        FAIL (analysed->getErrorMessage());
    REQUIRE (job != nullptr);
    CHECK (pitch.getState (source) == PitchService::State::analysing);
    // Between the worker finishing and the result arriving on the message thread, it is still
    // analysing (not notAnalysed, which would make the Pitch page start a second analysis).
    for (int i = 0; i < 2000 && ! job->isFinished(); ++i)
        juce::Thread::sleep (5);
    CHECK (pitch.getState (source) == PitchService::State::analysing);
    REQUIRE (pumpUntil ([&] { return analysed.has_value(); }));
    REQUIRE (analysed->wasOk());
    CHECK (pitch.getState (source) == PitchService::State::analysed);

    auto analysis = pitch.getAnalysis (source);
    REQUIRE (analysis != nullptr);
    REQUIRE (analysis->notes.size() == 1);
    CHECK (analysis->notes[0].centerCents == Approx (pitchcore::hzToCents (playedHz)).margin (3.0));
    const auto analysisFile = session.resolvePath (session.getPitchState (source).analysisFile);
    CHECK (analysisFile.existsAsFile());
    CHECK (analysisFile.getParentDirectory() == session.getAnalysisFolder());

    // 2. Correct: snap to the tuning (A = 441). One undo step. The render spans two chunks.
    auto edit = pitch.getEdit (source);
    CHECK_FALSE (edit.enabled);
    edit.enabled = true;
    // Lock to A = 441 itself: this test is about the plumbing, not pitchcore's key/interval model.
    edit.settings.targets.style = pitchcore::TargetStyle::Fixed;
    edit.settings.targets.followPlayer = false;
    pitch.setEdit (source, edit, "Correct Pitch");
    CHECK (ops.getUndoDescription() == "Correct Pitch");
    CHECK (pitch.getState (source) == PitchService::State::rendering);

    std::optional<juce::Result> rendered;
    pitch.renderNow (source, [&] (juce::Result r) { rendered = r; });
    REQUIRE (pumpUntil ([&] { return rendered.has_value(); }));
    REQUIRE (rendered->wasOk());
    CHECK (pitch.getState (source) == PitchService::State::analysed);

    auto state = session.getPitchState (source);
    CHECK (state.enabled);
    REQUIRE (state.renderIsCurrent());
    const auto renderedSource = SourceData::fromTree (session.findSource (state.renderedSource));
    CHECK (renderedSource.origin == "rendered");
    CHECK (renderedSource.length == length);
    const auto renderedFile = session.resolvePath (renderedSource.file);
    CHECK (renderedFile.getParentDirectory() == session.getAudioFolder().getChildFile ("Pitch"));
    CHECK (measuredCents (renderedFile) == Approx (pitchcore::hzToCents (441.0)).margin (3.0));

    // The streamed, chunked render is bit-identical to rendering the whole take at once.
    {
        auto original = test::readWav (file);
        auto whole = juce::AudioBuffer<float> (1, (int) length);
        const auto curve = pitchcore::buildCorrectionCurve (*analysis, edit);
        pitchcore::render (original.getArrayOfReadPointers(), 1, *analysis, curve, 0, length, whole.getArrayOfWritePointers());
        auto streamed = test::readWav (renderedFile);
        int differing = 0;
        for (int i = 0; i < (int) length; ++i)
            differing += streamed.getSample (0, i) != whole.getSample (0, i) ? 1 : 0;
        CHECK (differing == 0);
    }

    // 3. Playback uses the corrected audio, sample-aligned with the original clip.
    {
        TrackRuntimeRegistry runtimes;
        auto graph = buildRenderGraph (session, ws.getSources(), runtimes);
        REQUIRE (graph->tracks.size() == 1);
        REQUIRE (graph->tracks[0].clipsTopFirst.size() == 1);
        CHECK (graph->tracks[0].clipsTopFirst[0].reader == ws.getSources().getReader (state.renderedSource).get());
    }

    // 4. Undo goes back to the original instantly; redo reuses the render (no new one).
    REQUIRE (ops.undo());
    CHECK_FALSE (session.getPitchState (source).enabled);
    REQUIRE (ops.redo());
    rendered.reset();
    pitch.renderNow (source, [&] (juce::Result r) { rendered = r; });
    REQUIRE (pumpUntil ([&] { return rendered.has_value(); }));
    CHECK (session.getPitchState (source).renderIsCurrent());
    CHECK (renderedSourceCount (session) == 1);

    // 5. Half-strength correction: a new render, half way.
    edit.settings.amount = 0.5;
    pitch.setEdit (source, edit, "Correction Amount");
    rendered.reset();
    pitch.renderNow (source, [&] (juce::Result r) { rendered = r; });
    REQUIRE (pumpUntil ([&] { return rendered.has_value(); }));
    REQUIRE (rendered->wasOk());
    state = session.getPitchState (source);
    REQUIRE (state.renderIsCurrent());
    CHECK (measuredCents (session.resolvePath (SourceData::fromTree (session.findSource (state.renderedSource)).file))
           == Approx (pitchcore::hzToCents (441.0) + 8.0).margin (3.0));
    CHECK (renderedSourceCount (session) == 2);

    // 6. Reopening the project finds the analysis cache and the render.
    REQUIRE (ws.saveSession().wasOk());
    REQUIRE (ws.openSession (session.getFile()).wasOk());
    auto& reopened = ws.getSession();
    CHECK (ws.getPitch().getAnalysis (source) != nullptr);
    CHECK (ws.getPitch().getState (source) == PitchService::State::analysed);
    CHECK (reopened.getPitchState (source).renderIsCurrent());

    // 7. Turning correction off is one undoable step and the original plays again.
    ws.getPitch().setEnabled (source, false);
    CHECK (ws.getEditOps().getUndoDescription() == "Pitch Correction Off");
    {
        TrackRuntimeRegistry runtimes;
        auto graph = buildRenderGraph (reopened, ws.getSources(), runtimes);
        CHECK (graph->tracks[0].clipsTopFirst[0].reader == ws.getSources().getReader (source).get());
    }

    // 8. A cache written by an older pitchcore is analysed again in the background, keeping the edits.
    reopened.findSource (source).getChildWithName (ids::PITCH)
        .setProperty (ids::analysisVersion, pitchcore::Analysis::kFormatVersion - 1, nullptr);
    const auto editsBefore = reopened.getPitchState (source).edits;
    REQUIRE (ws.saveSession().wasOk());
    REQUIRE (ws.openSession (reopened.getFile()).wasOk());
    auto& upgraded = ws.getSession();
    CHECK (ws.getPitch().getState (source) == PitchService::State::notAnalysed);
    CHECK (ws.getPitch().getAnalysis (source) == nullptr);
    CHECK (ws.getPitch().getState (source) == PitchService::State::analysing);
    REQUIRE (pumpUntil ([&] { return ws.getPitch().getState (source) == PitchService::State::analysed; }));
    CHECK (ws.getPitch().getAnalysis (source) != nullptr);
    CHECK (upgraded.getPitchState (source).analysisVersion == pitchcore::Analysis::kFormatVersion);
    CHECK (upgraded.getPitchState (source).edits == editsBefore);
}

TEST_CASE ("Pitch analysis refuses what it can't do", "[pitch]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    Workspace ws (tmp.folder.getChildFile ("settings.xml"), false);

    std::optional<juce::Result> result;
    auto done = [&] (juce::Result r) { result = r; };

    // Untitled session: no project folder for the analysis yet.
    CHECK (ws.getPitch().analyse (12345, PitchService::Instrument::violin, done) == nullptr);
    REQUIRE (result.has_value());
    CHECK (result->failed());

    REQUIRE (ws.newSession (tmp.folder, "Empty", rate).wasOk());
    result.reset();
    CHECK (ws.getPitch().analyse (12345, PitchService::Instrument::violin, done) == nullptr);
    CHECK (result->failed());
}

#endif
