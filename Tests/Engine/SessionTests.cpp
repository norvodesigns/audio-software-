#include "TestHelpers.h"

using namespace fermata;

TEST_CASE ("Session saves and loads with relative paths", "[session]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;

    Session session (48000.0);
    EditOps ops (session);
    REQUIRE (session.saveAs (tmp.folder.getChildFile ("Song.fermata")).wasOk());

    auto audio = session.getAudioFolder().getChildFile ("a.wav");
    session.getAudioFolder().createDirectory();
    test::writeWav (audio, 48000.0, 1, 1000, [] (int, juce::int64) { return 0.25f; });

    const auto track = ops.addTrack ("Violin", 1, 0);
    const auto src = test::addSourceForFile (session, ops, audio, 1, 1000);
    ClipData c;
    c.source = src;
    c.start = 500;
    c.length = 1000;
    const auto clip = ops.addClip (track, c);
    REQUIRE (clip != 0);
    REQUIRE (session.hasUnsavedChanges());

    CHECK (SourceData::fromTree (session.findSource (src)).file == "Audio/a.wav");
    REQUIRE (session.save().wasOk());
    CHECK_FALSE (session.hasUnsavedChanges());

    juce::String error;
    auto loaded = Session::load (session.getFile(), error);
    REQUIRE (loaded != nullptr);
    CHECK (loaded->getSampleRate() == 48000.0);
    REQUIRE (loaded->getTracks().size() == 1);
    CHECK (loaded->getTracks()[0].name == "Violin");
    auto clips = loaded->getClips (track);
    REQUIRE (clips.size() == 1);
    CHECK (clips[0].start == 500);
    CHECK (clips[0].length == 1000);
    CHECK (loaded->resolvePath ("Audio/a.wav") == audio);
    CHECK_FALSE (loaded->hasUnsavedChanges());

    // Uids keep increasing after a reload.
    CHECK (loaded->allocateUid() > clip);
}

TEST_CASE ("Session rejects files from a newer format", "[session]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    auto f = tmp.folder.getChildFile ("future.fermata");
    f.replaceWithText ("<SESSION formatVersion=\"999\"/>");
    juce::String error;
    CHECK (Session::load (f, error) == nullptr);
    CHECK (error.contains ("newer"));
}
