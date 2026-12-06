#include "TestHelpers.h"

using namespace fermata;
using Catch::Approx;

namespace
{
    struct MixFixture
    {
        test::JuceEnvironment env;
        test::TempFolder tmp;
        Session session { 48000.0 };
        EditOps ops { session };
        juce::AudioFormatManager formats;
        SourceManager sources { formats };
        TrackRuntimeRegistry runtimes;
        Mixer mixer;
        juce::AudioBuffer<float> out { 2, 20000 };

        MixFixture()
        {
            formats.registerBasicFormats();
            REQUIRE (session.saveAs (tmp.folder.getChildFile ("Mix.fermata")).wasOk());
            session.getAudioFolder().createDirectory();
            sources.setSession (&session);
            mixer.prepare (512);
        }

        Uid constantSource (const juce::String& name, float value, int channels = 2, SampleTime length = 48000)
        {
            auto file = test::writeWav (session.getAudioFolder().getChildFile (name + ".wav"), 48000.0, channels, length,
                                        [value] (int, juce::int64) { return value; });
            return test::addSourceForFile (session, ops, file, channels, length);
        }

        Uid clip (Uid track, Uid source, SampleTime start, SampleTime length, SampleTime offset = 0)
        {
            ClipData c;
            c.source = source;
            c.start = start;
            c.offset = offset;
            c.length = length;
            return ops.addClip (track, c);
        }

        void render (SampleTime from, int n)
        {
            auto graph = buildRenderGraph (session, sources, runtimes);
            Mixer::Options o;
            mixer.render (*graph, from, n, out, o);
        }

        float L (int i) const { return out.getSample (0, i); }
        float R (int i) const { return out.getSample (1, i); }
    };
}

TEST_CASE ("Stereo clip plays at unity; mono track pans at -3 dB centre", "[mixer]")
{
    MixFixture f;
    auto stereo = f.ops.addTrack ("Pair", 2, 0);
    f.clip (stereo, f.constantSource ("half", 0.5f), 0, 10000);

    f.render (0, 2000);
    CHECK (f.L (100) == Approx (0.5f));
    CHECK (f.R (1999) == Approx (0.5f));

    f.ops.removeTrack (stereo);
    auto mono = f.ops.addTrack ("Spot", 1, 0);
    f.clip (mono, f.constantSource ("monohalf", 0.5f, 1), 0, 10000);
    f.render (0, 1000);
    CHECK (f.L (10) == Approx (0.5f * std::sqrt (0.5f)).margin (1e-5));
    CHECK (f.R (10) == Approx (0.5f * std::sqrt (0.5f)).margin (1e-5));

    f.ops.setTrackPan (mono, -1.0f);
    f.render (0, 1000); // pan ramps over the first block
    f.render (1000, 1000);
    CHECK (f.L (10) == Approx (0.5f).margin (1e-5));
    CHECK (f.R (10) == Approx (0.0f).margin (1e-5));
}

TEST_CASE ("Track gain, mute and solo", "[mixer]")
{
    MixFixture f;
    auto a = f.ops.addTrack ("A", 2, 0);
    auto b = f.ops.addTrack ("B", 2, 0);
    f.clip (a, f.constantSource ("a", 0.5f), 0, 10000);
    f.clip (b, f.constantSource ("b", 0.25f), 0, 10000);

    f.render (0, 512);
    CHECK (f.L (100) == Approx (0.75f));

    f.ops.setTrackGain (a, -6.0206f);
    f.render (0, 512); // gain ramps over the first block
    f.render (512, 512);
    CHECK (f.L (100) == Approx (0.5f).margin (1e-4));

    f.ops.setTrackSolo (b, true);
    f.render (1024, 512);
    f.render (1536, 512);
    CHECK (f.L (100) == Approx (0.25f).margin (1e-5));

    f.ops.setTrackSolo (b, false);
    f.ops.setTrackMute (b, true);
    f.render (2048, 512);
    f.render (2560, 512);
    CHECK (f.L (100) == Approx (0.25f).margin (1e-4));
}

TEST_CASE ("The top clip hides what is underneath", "[mixer]")
{
    MixFixture f;
    auto t = f.ops.addTrack ("T", 2, 0);
    f.clip (t, f.constantSource ("under", 0.5f), 0, 10000);
    f.clip (t, f.constantSource ("over", 0.25f), 2000, 2000);

    f.render (0, 6000);
    CHECK (f.L (1999) == Approx (0.5f));
    CHECK (f.L (2000) == Approx (0.25f));
    CHECK (f.L (3999) == Approx (0.25f));
    CHECK (f.L (4000) == Approx (0.5f));
}

TEST_CASE ("Crossfades follow their curve and complement", "[mixer]")
{
    MixFixture f;
    auto t = f.ops.addTrack ("T", 2, 0);
    auto underSrc = f.constantSource ("under", 0.5f);
    auto overSrc = f.constantSource ("over", 0.25f);
    f.clip (t, underSrc, 0, 10000);
    auto top = f.clip (t, overSrc, 2000, 4000);

    auto x = [] (int i) { return (static_cast<double> (i - 2000) + 0.5) / 1000.0; };

    SECTION ("linear: constant amplitude")
    {
        f.ops.setClipFade (top, EditOps::Edge::in, 1000, FadeCurve::linear);
        f.render (0, 8000);
        for (int i : { 2000, 2250, 2500, 2999 })
            CHECK (f.L (i) == Approx (0.25 * x (i) + 0.5 * (1.0 - x (i))).margin (1e-5));
        CHECK (f.L (3000) == Approx (0.25f));
    }

    SECTION ("equal power: sine/cosine")
    {
        f.ops.setClipFade (top, EditOps::Edge::in, 1000, FadeCurve::equalPower);
        f.render (0, 8000);
        for (int i : { 2000, 2500, 2999 })
        {
            const double a = x (i) * juce::MathConstants<double>::halfPi;
            CHECK (f.L (i) == Approx (0.25 * std::sin (a) + 0.5 * std::cos (a)).margin (1e-5));
        }
    }

    SECTION ("identical material crossfaded linearly stays constant")
    {
        f.ops.deleteClips ({ top });
        auto same = f.clip (t, underSrc, 2000, 4000, 2000);
        f.ops.setClipFade (same, EditOps::Edge::in, 1000, FadeCurve::linear);
        f.ops.setClipFade (same, EditOps::Edge::out, 1000, FadeCurve::sCurve);
        f.render (0, 8000);
        for (int i = 0; i < 8000; i += 97)
            CHECK (f.L (i) == Approx (0.5f).margin (1e-5));
    }

    SECTION ("a fade-out with nothing underneath reaches silence")
    {
        f.ops.deleteClips ({ top });
        auto solo = f.clip (t, overSrc, 12000, 4000);
        f.ops.setClipFade (solo, EditOps::Edge::out, 2000, FadeCurve::linear);
        f.render (12000, 4000);
        CHECK (f.L (1000) == Approx (0.25f));
        CHECK (f.L (3999) == Approx (0.25f * 0.5f / 2000.0f).margin (1e-6));
    }
}

TEST_CASE ("Audition lane plays a take instead of the comp", "[mixer][takes]")
{
    MixFixture f;
    auto t = f.ops.addTrack ("T", 2, 0);
    f.clip (t, f.constantSource ("comp", 0.5f), 0, 10000);
    ClipData take;
    take.source = f.constantSource ("take", 0.125f);
    take.length = 10000;
    take.lane = 1;
    take.take = 3;
    f.ops.addClip (t, take);

    f.render (0, 1000);
    CHECK (f.L (10) == Approx (0.5f));
    f.ops.setTrackAuditionLane (t, 1);
    f.render (0, 1000);
    CHECK (f.L (10) == Approx (0.125f));
}

TEST_CASE ("Enabled pitch correction plays the rendered source", "[mixer][pitch]")
{
    MixFixture f;
    auto t = f.ops.addTrack ("T", 2, 0);
    auto original = f.constantSource ("orig", 0.5f);
    auto corrected = f.constantSource ("corrected", 0.3f);
    f.clip (t, original, 0, 10000);

    f.ops.setSourcePitch (original, true, "{\"notes\":1}");
    auto pitch = f.session.findSource (original).getChildWithName (ids::PITCH);
    pitch.setProperty (ids::renderedSource, corrected, nullptr);
    pitch.setProperty (ids::renderedEditsHash, PitchState::hashEdits ("{\"notes\":1}"), nullptr);

    f.render (0, 1000);
    CHECK (f.L (10) == Approx (0.3f));

    // Edits changed but not re-rendered yet: the stale render is not used.
    f.ops.setSourcePitch (original, true, "{\"notes\":2}");
    f.render (0, 1000);
    CHECK (f.L (10) == Approx (0.5f));

    // Undo brings back the edits the render was made from.
    f.ops.undo();
    f.render (0, 1000);
    CHECK (f.L (10) == Approx (0.3f));

    f.ops.setSourcePitch (original, false, "{\"notes\":1}");
    f.render (0, 1000);
    CHECK (f.L (10) == Approx (0.5f));
}

TEST_CASE ("Blocks larger than the prepared size are rendered in chunks", "[mixer]")
{
    MixFixture f;
    auto t = f.ops.addTrack ("T", 2, 0);
    f.clip (t, f.constantSource ("c", 0.5f), 0, 30000);
    f.render (0, 20000);
    CHECK (f.L (0) == Approx (0.5f));
    CHECK (f.L (19999) == Approx (0.5f));
}
