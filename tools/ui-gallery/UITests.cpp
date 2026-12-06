#include "Model/AudioMath.h"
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

} // namespace fermata::ui
