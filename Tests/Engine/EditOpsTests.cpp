#include "TestHelpers.h"

using namespace fermata;

namespace
{
    /** A saved session with one stereo track and two 100k-sample sources (takes 1 and 2). */
    struct EditFixture
    {
        test::JuceEnvironment env;
        test::TempFolder tmp;
        Session session { 48000.0 };
        EditOps ops { session };
        Uid track = 0, take1 = 0, take2 = 0;
        static constexpr SampleTime sourceLength = 100000;

        EditFixture()
        {
            REQUIRE (session.saveAs (tmp.folder.getChildFile ("Edit.fermata")).wasOk());
            session.getAudioFolder().createDirectory();
            auto f1 = test::writeWav (session.getAudioFolder().getChildFile ("t1.wav"), 48000.0, 2, sourceLength, [] (int, juce::int64) { return 0.5f; });
            auto f2 = test::writeWav (session.getAudioFolder().getChildFile ("t2.wav"), 48000.0, 2, sourceLength, [] (int, juce::int64) { return 0.25f; });
            track = ops.addTrack ("Violin", 2, 0);
            take1 = test::addSourceForFile (session, ops, f1, 2, sourceLength, 1);
            take2 = test::addSourceForFile (session, ops, f2, 2, sourceLength, 2);
        }

        Uid clip (Uid source, SampleTime start, SampleTime offset, SampleTime length, int lane = 0, int take = 0)
        {
            ClipData c;
            c.source = source;
            c.start = start;
            c.offset = offset;
            c.length = length;
            c.lane = lane;
            c.take = take;
            return ops.addClip (track, c);
        }

        std::vector<ClipData> comp() const
        {
            auto clips = session.getClips (track, compLane);
            std::sort (clips.begin(), clips.end(), [] (auto& a, auto& b) { return a.start < b.start; });
            return clips;
        }

        ClipData get (Uid uid) const { return ClipData::fromTree (session.findClip (uid)); }
    };
}

TEST_CASE ("Split creates two clips that play the same audio and undo restores one", "[edit]")
{
    EditFixture f;
    f.clip (f.take1, 1000, 0, 10000);

    auto created = f.ops.splitAt (5000);
    REQUIRE (created.size() == 1);
    auto c = f.comp();
    REQUIRE (c.size() == 2);
    CHECK (c[0].start == 1000);
    CHECK (c[0].length == 4000);
    CHECK (c[0].offset == 0);
    CHECK (c[1].start == 5000);
    CHECK (c[1].offset == 4000);
    CHECK (c[1].length == 6000);

    CHECK (f.ops.getUndoDescription() == "Split");
    REQUIRE (f.ops.undo());
    CHECK (f.comp().size() == 1);
    REQUIRE (f.ops.redo());
    CHECK (f.comp().size() == 2);
}

TEST_CASE ("Trims are limited by the source file", "[edit]")
{
    EditFixture f;
    auto uid = f.clip (f.take1, 1000, 0, 10000);

    CHECK_FALSE (f.ops.trimClipStart (uid, 500)); // no audio before offset 0
    CHECK (f.ops.trimClipStart (uid, 2000));
    CHECK (f.get (uid).offset == 1000);
    CHECK (f.get (uid).length == 9000);

    CHECK (f.ops.trimClipEnd (uid, 1'000'000));
    CHECK (f.get (uid).end() == 2000 + (EditFixture::sourceLength - 1000));
}

TEST_CASE ("Moving several clips keeps spacing and stops at zero", "[edit]")
{
    EditFixture f;
    auto a = f.clip (f.take1, 1000, 0, 1000);
    auto b = f.clip (f.take1, 5000, 0, 1000);
    REQUIRE (f.ops.moveClips ({ a, b }, -3000));
    CHECK (f.get (a).start == 0);
    CHECK (f.get (b).start == 4000);
}

TEST_CASE ("Ripple delete closes the gap, moves markers and crossfades the join", "[edit]")
{
    EditFixture f;
    f.clip (f.take1, 0, 0, 20000);
    auto marker = f.ops.addMarker (MarkerKind::marker, "Movement II", 10000);

    REQUIRE (f.ops.deleteRange (5000, 8000, {}, true, 1000, FadeCurve::equalPower));
    auto c = f.comp();
    REQUIRE (c.size() == 2);

    // Left part extended 500 into its handle, right part starts 500 early and fades in on top.
    CHECK (c[0].start == 0);
    CHECK (c[0].end() == 5500);
    CHECK (c[1].start == 4500);
    CHECK (c[1].offset == 7500);
    CHECK (c[1].fadeIn == 1000);
    CHECK (c[1].end() == 17000);
    CHECK (MarkerData::fromTree (f.session.findMarker (marker)).start == 7000);

    // One undo step restores everything.
    REQUIRE (f.ops.undo());
    CHECK (f.comp().size() == 1);
    CHECK (MarkerData::fromTree (f.session.findMarker (marker)).start == 10000);
}

TEST_CASE ("Crossfading overlapping clips fades the top clip over the overlap", "[edit]")
{
    EditFixture f;
    auto a = f.clip (f.take1, 0, 0, 10000);
    auto b = f.clip (f.take2, 8000, 0, 10000);
    REQUIRE (f.ops.crossfade (a, b, 0, FadeCurve::linear));
    CHECK (f.get (b).fadeIn == 2000);
    CHECK (f.get (b).fadeInCurve == FadeCurve::linear);
    CHECK (f.get (a).fadeOut == 0);
}

TEST_CASE ("Crossfading clips with a gap is refused", "[edit]")
{
    EditFixture f;
    auto a = f.clip (f.take1, 0, 0, 10000);
    auto b = f.clip (f.take2, 12000, 0, 10000);
    CHECK_FALSE (f.ops.crossfade (a, b, 1000));
}

TEST_CASE ("Comping a range from a take overlays it with crossfades and keeps the take", "[edit][takes]")
{
    EditFixture f;
    f.clip (f.take1, 0, 0, 50000, 0, 1);
    f.clip (f.take1, 0, 0, 50000, 1, 1);
    f.clip (f.take2, 0, 0, 50000, 2, 2);

    auto created = f.ops.promoteTake (2, 10000, 20000, 1000);
    REQUIRE (created.size() == 1);
    auto p = f.get (created[0]);
    CHECK (p.lane == compLane);
    CHECK (p.source == f.take2);
    CHECK (p.start == 9500);
    CHECK (p.offset == 9500);
    CHECK (p.length == 11000);
    CHECK (p.fadeIn == 1000);
    CHECK (p.fadeOut == 1000);
    CHECK (f.comp().size() == 2);                       // original still underneath
    CHECK (f.session.getClips (f.track, 2).size() == 1); // take lane untouched

    // Comping the whole take hides everything else on the comp lane, which is then removed.
    f.ops.promoteTake (2, 0, 50000, 1000);
    auto c = f.comp();
    REQUIRE (c.size() == 1);
    CHECK (c[0].source == f.take2);
    CHECK (c[0].length == 50000);
}

TEST_CASE ("A new take fills only the empty parts of the comp, crossfading into what is there", "[edit][takes]")
{
    EditFixture f;
    f.clip (f.take1, 10000, 0, 30000, 0, 1); // comp holds take 1 over [10000, 40000)
    f.clip (f.take1, 10000, 0, 30000, 1, 1);
    const auto t2 = f.clip (f.take2, 0, 0, 60000, 2, 2);

    auto created = f.ops.fillCompGaps (f.track, f.get (t2), 1000);
    REQUIRE (created.size() == 2);
    auto c = f.comp();
    REQUIRE (c.size() == 3);

    // Before take 1: take 2 from the start, running 500 samples into take 1 and fading out over it.
    CHECK (c[0].source == f.take2);
    CHECK (c[0].start == 0);
    CHECK (c[0].offset == 0);
    CHECK (c[0].length == 10500);
    CHECK (c[0].fadeIn == 0);
    CHECK (c[0].fadeOut == 1000);
    CHECK (c[0].take == 2);

    // Take 1 is left as it was.
    CHECK (c[1].source == f.take1);
    CHECK (c[1].start == 10000);
    CHECK (c[1].length == 30000);

    // After take 1: take 2 fades in over the end of take 1 and runs to its own end.
    CHECK (c[2].source == f.take2);
    CHECK (c[2].start == 39500);
    CHECK (c[2].offset == 39500);
    CHECK (c[2].end() == 60000);
    CHECK (c[2].fadeIn == 1000);
    CHECK (c[2].fadeOut == 0);

    // Nothing left to fill: nothing changes.
    CHECK (f.ops.fillCompGaps (f.track, f.get (t2), 1000).isEmpty());
    CHECK (f.comp().size() == 3);

    // A take on the comp lane itself is not a take to fill from.
    CHECK (f.ops.fillCompGaps (f.track, c[1], 1000).isEmpty());
}

TEST_CASE ("Source-destination edits: overwrite, insert and 4-point replace", "[edit][takes]")
{
    EditFixture f;
    f.clip (f.take1, 0, 0, 100000, 0, 1);
    f.clip (f.take2, 0, 0, 100000, 1, 2);

    SourceDestPoints p;
    p.sourceTake = 2;
    p.sourceIn = 20000;
    p.sourceOut = 30000;
    p.destIn = 50000;
    p.destOut = 56000;
    f.ops.setSourceDestPoints (p);

    SECTION ("4-point replace ripples later material by the length difference")
    {
        REQUIRE (f.ops.sourceDestEdit (SourceDestMode::replace, 0).size() == 1);
        auto c = f.comp();
        REQUIRE (c.size() == 3);
        CHECK (c[0].start == 0);       CHECK (c[0].end() == 50000);
        CHECK (c[1].start == 50000);   CHECK (c[1].end() == 60000);   CHECK (c[1].source == f.take2);  CHECK (c[1].offset == 20000);
        CHECK (c[2].start == 60000);   CHECK (c[2].offset == 56000);  CHECK (c[2].end() == 104000);

        REQUIRE (f.ops.undo());
        CHECK (f.comp().size() == 1);
    }

    SECTION ("4-point replace with crossfades at both joins")
    {
        f.ops.sourceDestEdit (SourceDestMode::replace, 1000);
        auto c = f.comp();
        REQUIRE (c.size() == 3);
        CHECK (c[0].end() == 50500);
        CHECK (c[1].start == 49500);
        CHECK (c[1].fadeIn == 1000);
        CHECK (c[2].start == 59500);
        CHECK (c[2].fadeIn == 1000);
        CHECK (f.session.getContentEnd() == 104000);
    }

    SECTION ("3-point insert pushes everything after the destination")
    {
        f.ops.sourceDestEdit (SourceDestMode::insert, 0);
        auto c = f.comp();
        REQUIRE (c.size() == 3);
        CHECK (c[1].start == 50000);
        CHECK (c[1].end() == 60000);
        CHECK (c[2].start == 60000);
        CHECK (c[2].offset == 50000);
        CHECK (c[2].end() == 110000);
    }

    SECTION ("3-point overwrite covers the destination without moving anything")
    {
        auto created = f.ops.sourceDestEdit (SourceDestMode::overwrite, 1000);
        REQUIRE (created.size() == 1);
        auto o = f.get (created[0]);
        CHECK (o.start == 49500);
        CHECK (o.offset == 19500);
        CHECK (o.length == 11000);
        CHECK (f.session.getContentEnd() == 100000);
    }
}

TEST_CASE ("Gestures merge many changes into one undo step", "[edit]")
{
    EditFixture f;
    {
        EditOps::Gesture g (f.ops, "Fader");
        for (int i = 0; i < 20; ++i)
            f.ops.setTrackGain (f.track, -0.5f * static_cast<float> (i));
    }
    CHECK (f.ops.getUndoDescription() == "Fader");
    REQUIRE (f.ops.undo());
    CHECK (f.session.getTracks()[0].gainDb == 0.0f);
}
