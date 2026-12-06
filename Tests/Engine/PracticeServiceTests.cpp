#include "TestHelpers.h"

#if FERMATA_HAS_PRACTICECORE

using namespace fermata;
using Catch::Approx;

namespace
{
    constexpr double pi = 3.14159265358979323846;
    constexpr double rate = 48000.0;

    // A D major scale, one octave, in quarter notes at 100 bpm.
    const char* scaleXml = R"(<?xml version="1.0" encoding="UTF-8"?>
<score-partwise version="4.0">
  <work><work-title>Scale in D</work-title></work>
  <part-list><score-part id="P1"><part-name>Violin</part-name></score-part></part-list>
  <part id="P1">
    <measure number="1">
      <attributes><divisions>1</divisions><key><fifths>2</fifths></key>
        <time><beats>4</beats><beat-type>4</beat-type></time><clef><sign>G</sign><line>2</line></clef></attributes>
      <direction placement="above"><direction-type><metronome><beat-unit>quarter</beat-unit><per-minute>100</per-minute></metronome></direction-type><sound tempo="100"/></direction>
      <note><pitch><step>D</step><octave>4</octave></pitch><duration>1</duration><type>quarter</type></note>
      <note><pitch><step>E</step><octave>4</octave></pitch><duration>1</duration><type>quarter</type></note>
      <note><pitch><step>F</step><alter>1</alter><octave>4</octave></pitch><duration>1</duration><type>quarter</type></note>
      <note><pitch><step>G</step><octave>4</octave></pitch><duration>1</duration><type>quarter</type></note>
    </measure>
    <measure number="2">
      <note><pitch><step>A</step><octave>4</octave></pitch><duration>1</duration><type>quarter</type></note>
      <note><pitch><step>B</step><octave>4</octave></pitch><duration>1</duration><type>quarter</type></note>
      <note><pitch><step>C</step><alter>1</alter><octave>5</octave></pitch><duration>1</duration><type>quarter</type></note>
      <note><pitch><step>D</step><octave>5</octave></pitch><duration>1</duration><type>quarter</type></note>
    </measure>
  </part>
</score-partwise>
)";

    const int scaleMidi[8] = { 62, 64, 66, 67, 69, 71, 73, 74 };

    /** The scale played on a bowed-string-like tone, every note in tune with A = 441 except one. */
    float performance (juce::int64 i, int sharpNote, double sharpCents)
    {
        const double lead = 0.4, noteSeconds = 0.6;
        const double t = static_cast<double> (i) / rate - lead;
        if (t < 0.0 || t >= 8 * noteSeconds)
            return 0.0f;

        const int k = juce::jlimit (0, 7, static_cast<int> (t / noteSeconds));
        const double local = t - k * noteSeconds;
        const double cents = k == sharpNote ? sharpCents : 0.0;
        const double f0 = 441.0 * std::exp2 ((scaleMidi[k] - 69) / 12.0 + cents / 1200.0);

        double v = 0;
        for (int h = 1; h <= 8; ++h)
            v += std::sin (2.0 * pi * h * f0 * local) / h;

        const double env = juce::jmin (1.0, local / 0.03) * juce::jmin (1.0, (noteSeconds - local) / 0.03);
        return static_cast<float> (0.2 * v * env);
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
}

TEST_CASE ("Practice: import a score, analyse a take, find the sharp note", "[practice][integration]")
{
    test::JuceEnvironment env;
    test::TempFolder tmp;
    Workspace ws (tmp.folder.getChildFile ("settings.xml"), false);
    auto& practice = ws.getPractice();
    CHECK (PracticeService::isAvailable());

    // Score import needs a project folder.
    auto inbox = tmp.folder.getChildFile ("Inbox");
    inbox.createDirectory();
    auto xml = inbox.getChildFile ("Scale in D.musicxml");
    xml.replaceWithText (scaleXml);
    CHECK (practice.importScore (xml).failed());

    REQUIRE (ws.newSession (tmp.folder, "Practice", rate).wasOk());
    auto& session = ws.getSession();
    CHECK (practice.getReferenceHz() == 441.0);

    std::optional<juce::Result> analysed;
    auto done = [&] (juce::Result r) { analysed = r; };
    CHECK (practice.analyseTake (1, done) == nullptr); // no score yet
    REQUIRE (analysed.has_value());
    CHECK (analysed->failed());

    auto junk = inbox.getChildFile ("notes.musicxml");
    junk.replaceWithText ("<not-a-score/>");
    CHECK (practice.importScore (junk).failed());

    REQUIRE (practice.importScore (xml).wasOk());
    CHECK (practice.getScoreFile().getParentDirectory() == session.getScoresFolder());
    CHECK (practice.getScoreFile().existsAsFile());
    REQUIRE (practice.getScore() != nullptr);

    // F#4 (the third note) played 30 cents sharp.
    constexpr juce::int64 length = static_cast<juce::int64> (rate * 5.4);
    auto take = test::writeWav (session.getAudioFolder().getChildFile ("Scale T001.wav"), rate, 2, length,
                                [] (int, juce::int64 i) { return performance (i, 2, 30.0); });
    const auto source = test::addSourceForFile (session, ws.getEditOps(), take, 2, length, 1);

    analysed.reset();
    auto job = practice.analyseTake (source, done);
    REQUIRE (job != nullptr);
    CHECK (practice.isAnalysing (source));
    REQUIRE (pumpUntil ([&] { return analysed.has_value(); }));
    REQUIRE (analysed->wasOk());

    auto report = practice.getReport (source);
    REQUIRE (report != nullptr);
    int played = 0;
    const practicecore::PerformedNote* fSharp = nullptr;
    for (auto& n : report->notes)
    {
        played += n.missed ? 0 : 1;
        if (n.scoreNote == 2)
            fSharp = &n;
    }
    CHECK (played == 8);
    REQUIRE (fSharp != nullptr);
    CHECK (fSharp->direction == 1);              // sharp
    CHECK (fSharp->deviationCents > 15.0);
    CHECK (fSharp->severity != pitchcore::Severity::InTune);

    // Arrows for the Pitch page include it, pointing down.
    bool arrow = false;
    for (auto& s : practice.getPitchSuggestions (source))
        if (s.scoreNote == 2)
            arrow = s.direction == 1 && s.suggestedShiftCents < -10.0;
    CHECK (arrow);

    // Saved inside the project, with a history line per analysis.
    CHECK (practice.getReportFile (source).existsAsFile());
    CHECK (practice.getReportFile (source).getParentDirectory().getParentDirectory() == session.getPracticeFolder());
    juce::StringArray history;
    practice.getHistoryFile().readLines (history);
    history.removeEmptyStrings();
    CHECK (history.size() == 1);

    // The reference A is a project setting that persists.
    practice.setReferenceHz (442.0);
    REQUIRE (ws.saveSession().wasOk());
    REQUIRE (ws.openSession (session.getFile()).wasOk());
    CHECK (ws.getPractice().getReferenceHz() == 442.0);
    CHECK (ws.getPractice().getScore() != nullptr);

    // The saved report is read back, so the arrows are there without re-analysing.
    auto reloaded = ws.getPractice().getReport (source);
    REQUIRE (reloaded != nullptr);
    CHECK (reloaded->notes.size() == report->notes.size());
    bool reloadedArrow = false;
    for (auto& s : ws.getPractice().getPitchSuggestions (source))
        if (s.scoreNote == 2)
            reloadedArrow = s.direction == 1;
    CHECK (reloadedArrow);

    // A different score doesn't pick up reports made against the old one.
    auto other = inbox.getChildFile ("Other.musicxml");
    other.replaceWithText (scaleXml);
    REQUIRE (ws.getPractice().importScore (other).wasOk());
    CHECK (ws.getPractice().getReport (source) == nullptr);
}

#endif
