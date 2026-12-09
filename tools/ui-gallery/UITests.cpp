#include "Model/AudioMath.h"
#include "Model/PitchModel.h"
#include "Shell/ScoreEngraving.h"
#include <juce_core/juce_core.h>

namespace fermata::ui
{

class AudioMathTests : public juce::UnitTest
{
public:
    AudioMathTests() : juce::UnitTest ("Audio math for meters and readouts", "Fermata UI") {}

    void runTest() override
    {
        beginTest ("Fader law hits its breakpoints and round-trips");
        expectWithinAbsoluteError (FaderLaw::positionFromTop (6.0f),   0.0f,  1.0e-6f);
        expectWithinAbsoluteError (FaderLaw::positionFromTop (0.0f),   0.18f, 1.0e-6f);
        expectWithinAbsoluteError (FaderLaw::positionFromTop (-12.0f), 0.46f, 1.0e-6f);
        expectWithinAbsoluteError (FaderLaw::positionFromTop (-90.0f), 1.0f,  1.0e-6f);
        expectWithinAbsoluteError (FaderLaw::positionFromTop (-200.0f), 1.0f, 1.0e-6f);

        for (float db = -89.0f; db <= 6.0f; db += 0.5f)
            expectWithinAbsoluteError (FaderLaw::dbFromPositionFromTop (FaderLaw::positionFromTop (db)), db, 1.0e-3f);

        beginTest ("Fader law is monotonic");
        for (float db = -90.0f; db < 6.0f; db += 0.25f)
            expect (FaderLaw::positionFromTop (db) > FaderLaw::positionFromTop (db + 0.25f));

        beginTest ("Input meter law");
        expectEquals (InputMeterLaw::proportion (-60.0f), 0.0f);
        expectEquals (InputMeterLaw::proportion (0.0f), 1.0f);
        expectWithinAbsoluteError (InputMeterLaw::proportion (-18.0f), 0.7f, 1.0e-6f);
        expectEquals (InputMeterLaw::proportion (-120.0f), 0.0f);

        beginTest ("Ballistics: instant attack, 20 dB/s fall, 1.5 s hold");
        {
            MeterBallistics m (20.0, 1.5);
            m.update (-10.0f, -20.0f, false, 1.0 / 60.0);
            expectEquals (m.getPeakDb(), -10.0f);
            expectEquals (m.getHoldDb(), -10.0f);

            for (int i = 0; i < 30; ++i)   // half a second of silence
                m.update (-100.0f, -100.0f, false, 1.0 / 60.0);

            expectWithinAbsoluteError (m.getPeakDb(), -20.0f, 0.01f);
            expectEquals (m.getHoldDb(), -10.0f);   // still holding

            for (int i = 0; i < 70; ++i)   // past the hold time
                m.update (-100.0f, -100.0f, false, 1.0 / 60.0);

            expect (m.getHoldDb() < -10.0f);
            expect (! m.isClipLatched());
        }

        beginTest ("Ballistics: clip latches and counts events, not frames");
        {
            MeterBallistics m;
            for (int i = 0; i < 5; ++i) m.update (0.0f, -6.0f, false, 1.0 / 60.0);
            for (int i = 0; i < 5; ++i) m.update (-20.0f, -26.0f, false, 1.0 / 60.0);
            m.update (-20.0f, -26.0f, true, 1.0 / 60.0);
            expect (m.isClipLatched());
            expectEquals (m.getClipCount(), 2);
            m.resetClip();
            expect (! m.isClipLatched());
            expectEquals (m.getClipCount(), 0);
        }

        beginTest ("Gain advice");
        expect (GainAdvice::forPeak (-100.0f, false).kind == GainAdvice::Kind::noSignal);
        {
            const auto low = GainAdvice::forPeak (-16.8f, false);
            expect (low.kind == GainAdvice::Kind::low);
            expectEquals (low.suggestedChangeDb, 5);
            expect (low.text.contains ("5 dB"));
        }
        expect (GainAdvice::forPeak (-9.4f, false).kind == GainAdvice::Kind::healthy);
        expect (GainAdvice::forPeak (-15.0f, false).kind == GainAdvice::Kind::healthy);
        expect (GainAdvice::forPeak (-6.0f, false).kind == GainAdvice::Kind::healthy);
        {
            const auto hot = GainAdvice::forPeak (-3.0f, false);
            expect (hot.kind == GainAdvice::Kind::hot);
            expectEquals (hot.suggestedChangeDb, -9);
        }
        expect (GainAdvice::forPeak (-20.0f, true).kind == GainAdvice::Kind::clipping);
        expect (GainAdvice::forPeak (-0.5f, false).kind == GainAdvice::Kind::clipping);

        beginTest ("Timecode formatting");
        expectEquals (formatTimecode (0, 48000.0), juce::String ("00:00.000"));
        expectEquals (formatTimecode ((juce::int64) (147.418 * 96000.0), 96000.0), juce::String ("02:27.418"));
        expectEquals (formatTimecode ((juce::int64) 3727.5 * 48000, 48000.0), juce::String ("1:02:07.000"));
        expectEquals (formatTimecode (-48000, 48000.0), juce::String ("-00:01.000"));
        expectEquals (formatTimecode (100, 0.0), juce::String ("--:--.---"));

        beginTest ("dB formatting uses a true minus and never shows -0.0");
        const juce::String minus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));
        expectEquals (formatDb (-9.43f), minus + "9.4");
        expectEquals (formatDb (2.0f), juce::String ("+2.0"));
        expectEquals (formatDb (-0.01f), juce::String ("0.0"));
        expectEquals (formatDb (-150.0f), minus + juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x9e")));

        beginTest ("dB and gain conversions");
        expectWithinAbsoluteError (gainToDb (1.0f), 0.0f, 1.0e-5f);
        expectWithinAbsoluteError (gainToDb (0.5f), -6.0206f, 1.0e-3f);
        expectEquals (gainToDb (0.0f), silenceDb);
        expectWithinAbsoluteError (dbToGain (-6.0206f), 0.5f, 1.0e-4f);
        expectEquals (dbToGain (silenceDb), 0.0f);
    }
};

static AudioMathTests audioMathTests;

//==============================================================================
class ScoreEngravingTests : public juce::UnitTest
{
public:
    ScoreEngravingTests() : juce::UnitTest ("Score engraving for the Practice view", "Fermata UI") {}

    static std::vector<ScoreMeasureView> bars (int count, int fifths, int beats = 4, int page = 0)
    {
        std::vector<ScoreMeasureView> result;
        for (int i = 0; i < count; ++i)
        {
            ScoreMeasureView m;
            m.index = i;
            m.number = juce::String (i + 1);
            m.startQ = i * beats;
            m.lengthQ = beats;
            m.beats = beats;
            m.keyFifths = fifths;
            m.page = page > 0 ? i / page + 1 : 1;
            m.system = page > 0 ? i / 2 + 1 : 1;
            result.push_back (m);
        }
        return result;
    }

    static ScoreNoteView note (int measure, double onset, double duration, char step, int alter, int octave)
    {
        ScoreNoteView n;
        n.measure = measure;
        n.onsetQ = onset;
        n.durationQ = duration;
        n.step = step;
        n.alter = alter;
        n.octave = octave;
        return n;
    }

    static int countHeads (const score::Layout& l)
    {
        int heads = 0;
        for (const auto& s : l.systems)
            heads += (int) s.heads.size();
        return heads;
    }

    void runTest() override
    {
        using namespace score;

        beginTest ("Staff positions on the treble staff");
        expectEquals (staffStep ('E', 4), 0);
        expectEquals (staffStep ('F', 5), 8);
        expectEquals (staffStep ('C', 4), -2);
        expectEquals (staffStep ('G', 3), -5);
        expectEquals (staffStep ('A', 5), 10);

        beginTest ("Accidentals: shown against the key, once per bar, not on tied notes");
        {
            // G major: F# needs nothing, F natural needs a natural once in the bar, then F# again needs a sharp
            std::vector<ScoreNoteView> notes { note (0, 0, 1, 'F', 1, 5), note (0, 1, 1, 'F', 0, 5), note (0, 2, 1, 'F', 0, 5), note (0, 3, 1, 'F', 1, 5),
                                               note (1, 4, 2, 'B', -1, 4), note (1, 6, 2, 'B', -1, 4) };
            notes[5].tieContinuation = true;
            for (size_t i = 0; i < notes.size(); ++i) notes[i].index = (int) i;

            const auto l = layout (bars (2, 1), notes);
            expectEquals (countHeads (l), 6);
            expectEquals (l.findHead (0)->accidental, noAccidental);
            expectEquals (l.findHead (1)->accidental, 0);
            expectEquals (l.findHead (2)->accidental, noAccidental);
            expectEquals (l.findHead (3)->accidental, 1);
            expectEquals (l.findHead (4)->accidental, -1);
            expectEquals (l.findHead (5)->accidental, noAccidental);
            expect (l.findHead (4)->hollow);
            expectEquals ((int) l.systems.front().ties.size(), 1);
        }

        beginTest ("Eighths are beamed by the beat; a lone eighth gets a flag");
        {
            std::vector<ScoreNoteView> notes;
            for (int k = 0; k < 8; ++k) notes.push_back (note (0, k * 0.5, 0.5, 'G', 0, 4));
            notes.push_back (note (1, 4.0, 0.5, 'A', 0, 4));
            notes.push_back (note (1, 4.5, 1.5, 'B', 0, 4));
            notes.push_back (note (1, 6.0, 2.0, 'C', 0, 5));
            for (size_t i = 0; i < notes.size(); ++i) notes[i].index = (int) i;

            const auto l = layout (bars (2, 0), notes);
            const auto& sys = l.systems.front();
            expectEquals ((int) sys.beams.size(), 4);
            int flagged = 0, dotted = 0;
            for (const auto& st : sys.stems) flagged += st.flags;
            for (const auto& h : sys.heads) dotted += h.dots;
            expectEquals (flagged, 1);
            expectEquals (dotted, 1);
            expect (sys.stems.front().up, "notes below the middle line have stems up");
        }

        beginTest ("Pages: the file's breaks when it has them, otherwise seven systems a page");
        {
            std::vector<ScoreNoteView> notes;
            for (int m = 0; m < 60; ++m)
                for (int k = 0; k < 4; ++k)
                    notes.push_back (note (m, m * 4 + k, 1, 'D', 0, 5));
            for (size_t i = 0; i < notes.size(); ++i) notes[i].index = (int) i;

            const auto packed = layout (bars (60, 0), notes);
            expectEquals (countHeads (packed), (int) notes.size());
            expect (packed.pages.size() >= 2);
            expect (! packed.pagesFromFile);
            for (const auto& p : packed.pages)
                expect (p.systems.size() <= 7);

            float lastRight = 0.0f;
            int lastPage = -1;
            for (const auto& s : packed.systems)
            {
                expect (s.right <= pageWidth);
                for (size_t j = 0; j < s.measureRight.size(); ++j)
                    expect (s.measureRight[j] > s.measureLeft[j]);
                if (s.page != lastPage) { lastPage = s.page; lastRight = 0.0f; }
                lastRight = s.measureRight.back();
            }
            juce::ignoreUnused (lastRight);

            const auto fromFile = layout (bars (60, 0, 4, 10), notes);   // ten bars a page, two a system
            expect (fromFile.pagesFromFile);
            expectEquals ((int) fromFile.pages.size(), 6);
            expectEquals (fromFile.pages[2].number, 3);
            expectEquals ((int) fromFile.pages[0].systems.size(), 5);
            expectEquals (fromFile.pageOfNote (4 * 25), 2);
        }
    }
};

static ScoreEngravingTests scoreEngravingTests;

//==============================================================================
class DoubleStopIntervalTests : public juce::UnitTest
{
public:
    DoubleStopIntervalTests() : juce::UnitTest ("Double stops: pure intervals and their names", "Fermata UI") {}

    void runTest() override
    {
        beginTest ("The pure interval nearest, within 30 cents, keeps the direction");
        expectWithinAbsoluteError (pureIntervalCents (700.0), 701.96, 1.0e-9);
        expectWithinAbsoluteError (pureIntervalCents (-700.0), -701.96, 1.0e-9);
        expectWithinAbsoluteError (pureIntervalCents (900.0), 884.36, 1.0e-9);
        expectWithinAbsoluteError (pureIntervalCents (800.0), 813.69, 1.0e-9);
        expectWithinAbsoluteError (pureIntervalCents (300.0), 315.64, 1.0e-9);
        expectWithinAbsoluteError (pureIntervalCents (1200.0 + 400.0), 1586.31, 1.0e-9);   // a major tenth
        expectWithinAbsoluteError (pureIntervalCents (5.0), 0.0, 1.0e-9);
        expect (std::isnan (pureIntervalCents (200.0)));    // seconds have none
        expect (std::isnan (pureIntervalCents (1000.0)));   // nor sevenths
        expect (std::isnan (pureIntervalCents (600.0)));    // nor the tritone

        beginTest ("Names by size, either direction");
        expectEquals (intervalName (702.0), juce::String ("Fifth"));
        expectEquals (intervalName (-884.0), juce::String ("Major sixth"));
        expectEquals (intervalName (1586.0), juce::String ("Major tenth"));
        expectEquals (intervalName (1200.0), juce::String ("Octave"));
        expectEquals (intervalName (3000.0), juce::String ("Wide interval"));
    }
};

static DoubleStopIntervalTests doubleStopIntervalTests;

} // namespace fermata::ui
