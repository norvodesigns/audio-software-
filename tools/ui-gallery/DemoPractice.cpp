#include "DemoPractice.h"

#include <cmath>
#include <set>

namespace fermata::gallery
{

namespace
{
    constexpr double rate = 96000.0;
    constexpr double samplesPerQuarter = rate * 0.75;   // 80 quarters a minute
    constexpr juce::int64 takeStart = (juce::int64) (2.0 * rate);
    constexpr int numBars = 162, barsPerSystem = 3, barsPerPage = 18;
    constexpr int majorFrom = 72, majorTo = 108;        // pages 5 and 6
    constexpr int playedBars = 126;                     // pages 8 and 9 not played in this take

    /** Deterministic noise in [0, 1). */
    double noise (int seed, int salt)
    {
        auto x = (juce::uint32) seed * 2654435761u + (juce::uint32) salt * 40503u + 12345u;
        x ^= x >> 13; x *= 0x5bd1e995u; x ^= x >> 15;
        return (double) (x % 100000u) / 100000.0;
    }

    struct Spelling { char step; int alter; };

    Spelling spell (int midi)
    {
        static const Spelling table[] = { { 'C', 0 }, { 'C', 1 }, { 'D', 0 }, { 'E', -1 }, { 'E', 0 }, { 'F', 0 },
                                          { 'F', 1 }, { 'G', 0 }, { 'G', 1 }, { 'A', 0 }, { 'B', -1 }, { 'B', 0 } };
        return table[((midi % 12) + 12) % 12];
    }

    // Harmony of each bar in an eight-bar cycle (MIDI notes, low to high)
    const std::vector<std::vector<int>> minorChords = { { 62, 65, 69, 74 }, { 55, 62, 67, 70 }, { 57, 64, 67, 73 }, { 62, 65, 69, 74 },
                                                        { 58, 62, 65, 70 }, { 55, 64, 67, 70 }, { 57, 61, 64, 69 }, { 62, 65, 69, 74 } };
    const std::vector<std::vector<int>> majorChords = { { 62, 66, 69, 74 }, { 55, 62, 67, 71 }, { 57, 64, 69, 73 }, { 62, 66, 69, 78 },
                                                        { 59, 62, 66, 71 }, { 55, 64, 67, 71 }, { 57, 61, 64, 69 }, { 62, 66, 69, 74 } };

    ui::Intonation classify (double cents)
    {
        const auto a = std::abs (cents);
        return a <= 8.0 ? ui::Intonation::inTune : a <= 20.0 ? ui::Intonation::noticeable : ui::Intonation::clearlyOut;
    }
}

void DemoPractice::addNote (int measure, double onset, double duration, int midi, bool major)
{
    juce::ignoreUnused (major);
    ui::ScoreNoteView n;
    n.index = (int) notes.size();
    n.measure = measure;
    n.onsetQ = onset;
    n.durationQ = duration;
    const auto s = spell (midi);
    n.step = s.step;
    n.alter = s.alter;
    n.octave = midi / 12 - 1;
    notes.push_back (n);
}

DemoPractice::DemoPractice()
{
    // Bars: 3/4, D minor with D major on pages 5 and 6, three bars a system, six systems a page
    for (int i = 0; i < numBars; ++i)
    {
        ui::ScoreMeasureView m;
        m.index = i;
        m.number = juce::String (i + 1);
        m.page = i / barsPerPage + 1;
        m.system = i / barsPerSystem + 1;
        m.startQ = i * 3.0;
        m.lengthQ = 3.0;
        m.beats = 3;
        m.beatType = 4;
        m.keyFifths = i >= majorFrom && i < majorTo ? 2 : -1;
        m.confidence = i < playedBars ? 0.9f : -1.0f;
        measures.push_back (m);
    }

    // Notes: chords with a dotted rhythm, sixteenth arpeggios and eighth-note scales, by turns
    for (int i = 0; i < numBars; ++i)
    {
        const auto major = i >= majorFrom && i < majorTo;
        const auto& chord = (major ? majorChords : minorChords)[(size_t) (i % 8)];
        const auto start = i * 3.0;

        if (i == numBars - 1)
        {
            for (auto midi : { 50, 57, 65 })
                addNote (i, start, 3.0, midi + 12, major);
            continue;
        }

        switch ((i / 8 + (i >= majorFrom ? 1 : 0)) % 3)
        {
            case 0:   // chords: dotted quarter, eighth, quarter
                for (size_t k = 1; k < chord.size(); ++k)
                    addNote (i, start, 1.5, chord[k], major);
                addNote (i, start + 1.5, 0.5, chord.back() + 2, major);
                addNote (i, start + 2.0, 1.0, chord[1], major);
                addNote (i, start + 2.0, 1.0, chord[3], major);
                break;

            case 1:   // sixteenth arpeggios, up and back across the strings
            {
                const int pattern[] = { 0, 1, 2, 3, 2, 1 };
                for (int k = 0; k < 12; ++k)
                    addNote (i, start + k * 0.25, 0.25, chord[(size_t) pattern[k % 6]] + (k >= 6 && i % 2 == 1 ? 12 : 0), major);
                break;
            }

            default:  // eighths: a scale up from the root and back
            {
                const int minorScale[] = { 0, 2, 3, 5, 7, 8, 11, 12 };
                const int majorScale[] = { 0, 2, 4, 5, 7, 9, 11, 12 };
                const auto root = chord[1];
                const int steps[] = { 0, 1, 2, 3, 4, 2 };
                for (int k = 0; k < 6; ++k)
                {
                    const auto degree = (steps[k] + (i % 3)) % 8;
                    const auto interval = major ? majorScale[degree] : minorScale[degree];
                    addNote (i, start + k * 0.5, 0.5, root + interval, major);
                }
                break;
            }
        }
    }

    // How the take went: mostly in tune, F#s sharp on page 5, low Bs flat, a few wrong notes
    std::set<int> wrongNotes;   // the first note of bars 41, 58 and 97
    for (auto bar : { 40, 57, 96 })
        for (const auto& n : notes)
            if (n.measure == bar)
            {
                wrongNotes.insert (n.index);
                break;
            }

    std::vector<int> sharpFs, flatBs, shifts, leading;
    int played = 0, judged = 0, within10 = 0, inTune = 0, noticeable = 0, out = 0;

    for (auto& n : notes)
    {
        const auto bar = n.measure;
        if (bar >= playedBars)
            continue;

        n.timesPlayed = 1;
        ++played;
        n.audio = { takeStart + (juce::int64) (n.onsetQ * samplesPerQuarter),
                    takeStart + (juce::int64) ((n.onsetQ + n.durationQ * 0.95) * samplesPerQuarter) };

        const auto r = noise (n.index, 1);
        auto cents = (noise (n.index, 2) - 0.5) * 15.0;
        const auto page = bar / barsPerPage + 1;
        const auto midi = (n.octave + 1) * 12 + juce::String ("C D EF G A B").indexOfChar (n.step) + n.alter;

        if (n.step == 'F' && n.alter == 1 && page == 5 && r < 0.62)
            cents = 11.0 + noise (n.index, 3) * 9.0;
        else if (midi == 59 && r < 0.75)
            cents = -(11.0 + noise (n.index, 4) * 6.0);
        else if (r < 0.03)
            cents = 11.0 + noise (n.index, 5) * 8.0;
        else if (r < 0.065)
            cents = -(11.0 + noise (n.index, 6) * 8.0);

        if (n.step == 'C' && n.alter == 1 && bar >= 24 && bar <= 27)
        {
            cents = 8.5 + noise (n.index, 7) * 3.0;
            n.possiblyExpressive = true;
            leading.push_back (n.index);
        }

        if (wrongNotes.count (n.index) > 0)
        {
            n.wrongNote = true;
            continue;
        }

        n.judged = noise (n.index, 8) > 0.02;
        if (! n.judged)
            continue;

        n.deviationCents = cents;
        n.intonation = classify (cents);
        ++judged;

        if (std::abs (cents) <= 10.0) ++within10;
        if (n.intonation == ui::Intonation::inTune) ++inTune;
        else if (n.intonation == ui::Intonation::noticeable) ++noticeable;
        else ++out;

        if (n.intonation != ui::Intonation::inTune && ! n.possiblyExpressive)
        {
            if (n.step == 'F' && n.alter == 1 && page == 5 && cents > 0.0)
            {
                sharpFs.push_back (n.index);
                n.detail = "F# runs sharp on page 5";
                if (showcaseNote < 0 || (n.octave == 5 && cents > notes[(size_t) showcaseNote].deviationCents))
                    showcaseNote = n.index;
            }
            else if (midi == 59 && cents < 0.0)
            {
                flatBs.push_back (n.index);
                n.detail = "Low B on the G string is flat";
            }
            else if (cents < 0.0)
            {
                shifts.push_back (n.index);
                n.detail = "Shifts arrive a little flat";
            }
        }
    }

    auto mean = [this] (const std::vector<int>& ids)
    {
        double sum = 0.0;
        for (auto id : ids) sum += notes[(size_t) id].deviationCents;
        return ids.empty() ? 0.0 : sum / (double) ids.size();
    };

    {
        ui::PracticeFindingView f;
        f.kind = "pitch-class-local";
        f.title = "F# runs sharp on page 5";
        f.evidence = "On average across " + juce::String ((int) sharpFs.size()) + " F#s, most of them just after the shift to third position in bars 76 to 84.";
        f.action = "Lower the second finger a little, and check it against the open A.";
        f.meanCents = mean (sharpFs);
        f.count = (int) sharpFs.size();
        f.scoreNotes = sharpFs;
        f.loopFrom = 75; f.loopTo = 83; f.loopLabel = "bars 76-84";
        findings.push_back (f);
    }
    {
        ui::PracticeFindingView f;
        f.kind = "string";
        f.title = "Low B on the G string is flat";
        f.evidence = juce::String ((int) flatBs.size()) + " times on pages 5 and 6, often straight after crossing from the D string.";
        f.action = "Play it slowly against a B drone until it rings with the open D.";
        f.meanCents = mean (flatBs);
        f.count = (int) flatBs.size();
        f.scoreNotes = flatBs;
        f.loopFrom = 76; f.loopTo = 77; f.loopLabel = "bars 77-78";
        findings.push_back (f);
    }
    {
        ui::PracticeFindingView f;
        f.kind = "after-shift";
        f.title = "Shifts arrive a little flat";
        f.evidence = "The first moment after a shift starts low, then settles. Biggest on the shift into bar 81.";
        f.action = "Practise the shifts slowly with a guide note, listening for where the finger lands.";
        f.meanCents = mean (shifts);
        f.count = (int) shifts.size();
        f.scoreNotes = shifts;
        f.loopFrom = 80; f.loopTo = 80; f.loopLabel = "bar 81";
        findings.push_back (f);
    }
    {
        ui::PracticeFindingView f;
        f.kind = "wrong-notes";
        f.title = "3 wrong notes";
        f.evidence = "Bar 41: heard D instead of E; bar 58: heard F instead of G; bar 97: heard A instead of B.";
        f.action = "Go through these bars slowly with the fingering written in.";
        f.count = 3;
        for (const auto& n : notes)
            if (n.wrongNote)
                f.scoreNotes.push_back (n.index);
        findings.push_back (f);
    }
    {
        ui::PracticeFindingView f;
        f.kind = "scale-degree";
        f.title = "Leading-tone C#s in bars 25 to 28 sit about 9 cents high";
        f.evidence = "A common expressive choice: a raised leading tone leans into the D.";
        f.meanCents = mean (leading);
        f.count = (int) leading.size();
        f.scoreNotes = leading;
        f.possiblyExpressive = true;
        findings.push_back (f);
    }
    {
        ui::PracticeFindingView f;
        f.kind = "global-offset";
        f.title = "You played around A = 443.2";
        f.evidence = "Your notes centred 9 cents above A = 441.";
        f.meanCents = 8.6;
        f.informational = true;
        findings.push_back (f);
    }
    {
        ui::PracticeFindingView f;
        f.kind = "progress";
        f.title = "Your last time through bars 89-96 was more in tune";
        f.evidence = "Across 3 passes, notes there averaged 6 cents off on the last pass against 11 cents on the first.";
        f.meanCents = -5.0;
        f.loopFrom = 88; f.loopTo = 95; f.loopLabel = "bars 89-96";
        findings.push_back (f);
    }

    summary.title = "Ciaccona";
    summary.keyName = "D minor";
    summary.notesInScore = (int) notes.size();
    summary.notesPlayed = played;
    summary.notesJudged = judged;
    summary.wrongNotes = 3;
    summary.passes = 1;
    summary.shareWithin10 = judged > 0 ? (double) within10 / (double) judged : 0.0;
    summary.previousShareWithin10 = 0.74;
    summary.previousWhen = "a week ago";
    summary.recentShares = { 0.66, 0.69, 0.68, 0.72, 0.74, 0.73, 0.78, summary.shareWithin10 };
    summary.estimatedReferenceHz = 443.2;
    summary.nominalReferenceHz = 441.0;
    summary.durationSeconds = playedBars * 3.0 * 0.75;
    summary.inTune = inTune;
    summary.noticeable = noticeable;
    summary.clearlyOut = out;
}

juce::String DemoPractice::getPracticeTakeName (int index) const
{
    static const char* const names[] = { "Take 7 \xc2\xb7 4:51", "Take 6 \xc2\xb7 3:58", "Take 5 \xc2\xb7 2:14" };
    return juce::isPositiveAndBelow (index, 3) ? juce::String (juce::CharPointer_UTF8 (names[index])) : juce::String();
}

juce::Range<juce::int64> DemoPractice::getScoreNoteAudio (int scoreNote) const
{
    return juce::isPositiveAndBelow (scoreNote, (int) notes.size()) ? notes[(size_t) scoreNote].audio : juce::Range<juce::int64>();
}

juce::Range<juce::int64> DemoPractice::getBarsAudio (int fromMeasure, int toMeasure) const
{
    if (fromMeasure < 0 || fromMeasure >= playedBars)
        return {};

    const auto end = juce::jmin (toMeasure + 1, playedBars);
    return { takeStart + (juce::int64) (fromMeasure * 3.0 * samplesPerQuarter), takeStart + (juce::int64) (end * 3.0 * samplesPerQuarter) };
}

} // namespace fermata::gallery
