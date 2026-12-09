#include "ScoreEngraving.h"
#include "../Theme/FermataTheme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace fermata::ui::score
{

namespace
{
    constexpr float baseSpace = 6.0f;
    constexpr float marginLeft = 40.0f, marginRight = 24.0f;
    constexpr float firstStaffTop = 86.0f, lastStaffBottom = 568.0f;
    constexpr int systemsPerPage = 7;     // when the file doesn't say
    constexpr double eps = 1.0e-6;

    // Staff positions of the key signature on a treble staff
    constexpr int sharpSteps[] = { 8, 5, 9, 6, 3, 7, 4 };   // F C G D A E B
    constexpr int flatSteps[]  = { 4, 7, 3, 6, 2, 5, 1 };   // B E A D G C F

    int letterIndex (char step) noexcept
    {
        switch (step)
        {
            case 'C': return 0;  case 'D': return 1;  case 'E': return 2;  case 'F': return 3;
            case 'G': return 4;  case 'A': return 5;  case 'B': return 6;
            default:  return 0;
        }
    }

    std::array<int, 7> keyAlters (int fifths) noexcept
    {
        std::array<int, 7> a {};
        constexpr int sharpOrder[] = { 3, 0, 4, 1, 5, 2, 6 };
        constexpr int flatOrder[]  = { 6, 2, 5, 1, 4, 0, 3 };

        for (int i = 0; i < juce::jmin (7, fifths); ++i)  a[(size_t) sharpOrder[i]] = 1;
        for (int i = 0; i < juce::jmin (7, -fifths); ++i) a[(size_t) flatOrder[i]] = -1;
        return a;
    }

    float keyWidth (int fifths, float s) noexcept   { return fifths == 0 ? 0.0f : (float) std::abs (fifths) * 1.05f * s + 0.9f * s; }
    float timeWidth (float s) noexcept              { return 2.8f * s; }
    float clefWidth (float s) noexcept              { return 3.9f * s; }

    struct Value
    {
        int flags = 0, dots = 0;
        bool hollow = false, stem = true;
    };

    bool isPowerOfTwo (double x) noexcept
    {
        if (x <= 0.0)
            return false;
        const auto l = std::log2 (x);
        return std::abs (l - std::round (l)) < 0.02;
    }

    /** The printed value of a note lasting q quarters (dotted and triplet values included). */
    Value valueOf (double q) noexcept
    {
        Value v;
        if (q <= eps)
        {
            v.flags = 1;
            return v;
        }

        double base;
        if (isPowerOfTwo (q))                  base = q;
        else if (isPowerOfTwo (q / 1.5))       { base = q / 1.5;  v.dots = 1; }
        else if (isPowerOfTwo (q / 1.75))      { base = q / 1.75; v.dots = 2; }
        else if (isPowerOfTwo (q * 1.5))       base = q * 1.5;   // triplets look like the next longer value
        else                                   base = std::pow (2.0, std::floor (std::log2 (q) + 0.01));

        v.hollow = base >= 2.0 - eps;
        v.stem = base < 4.0 - eps;
        v.flags = base < 1.0 - eps ? juce::jlimit (1, 4, (int) std::lround (-std::log2 (base))) : 0;
        return v;
    }

    float spaceFor (double gapQ) noexcept
    {
        return baseSpace * (0.9f + 1.25f * (float) std::sqrt (juce::jmax (gapQ, 0.0625) / 0.25));
    }

    struct Group
    {
        double onset = 0.0, written = 0.0;
        std::vector<int> notes;    // by staff step, low to high
        std::vector<int> graces;
        Value value;
        int beat = 0;
        bool hasAccidental = false;
        float offset = 0.0f;       // natural x within the measure (base units)

        // Filled in when placed
        float x = 0.0f, topY = 0.0f, bottomY = 0.0f;
        double avgStep = 0.0;
        bool stemUp = true;
    };

    struct Plan
    {
        std::vector<Group> groups;
        float natural = 0.0f;      // without a key or time change
        bool keyChange = false, timeChange = false;
    };

    juce::Path smoothPath (const std::vector<juce::Point<float>>& p)
    {
        juce::Path path;
        if (p.size() < 2)
            return path;

        path.startNewSubPath (p[0]);

        for (size_t i = 0; i + 1 < p.size(); ++i)
        {
            const auto p0 = p[i == 0 ? 0 : i - 1], p1 = p[i], p2 = p[i + 1], p3 = p[juce::jmin (i + 2, p.size() - 1)];
            path.cubicTo (p1 + (p2 - p0) / 6.0f, p2 - (p3 - p1) / 6.0f, p2);
        }

        return path;
    }

    void addStroke (juce::Path& target, const juce::Path& centreLine, float thickness)
    {
        juce::Path stroked;
        juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (stroked, centreLine);
        target.addPath (stroked);
    }

    void addLine (juce::Path& target, float x1, float y1, float x2, float y2, float thickness)
    {
        juce::Path line;
        line.startNewSubPath (x1, y1);
        line.lineTo (x2, y2);
        juce::Path stroked;
        juce::PathStrokeType (thickness, juce::PathStrokeType::mitered, juce::PathStrokeType::butt).createStrokedPath (stroked, line);
        target.addPath (stroked);
    }

    /** A slanted bar (sharps and naturals): centred at (x, y), rising `rise` to the right. */
    void addBar (juce::Path& target, float x1, float x2, float y, float rise, float thickness)
    {
        juce::Path bar;
        bar.startNewSubPath (x1, y + rise * 0.5f - thickness * 0.5f);
        bar.lineTo (x2, y - rise * 0.5f - thickness * 0.5f);
        bar.lineTo (x2, y - rise * 0.5f + thickness * 0.5f);
        bar.lineTo (x1, y + rise * 0.5f + thickness * 0.5f);
        bar.closeSubPath();
        target.addPath (bar);
    }

    juce::Path headPath (float x, float y, float s, bool hollow, float scale)
    {
        const auto rx = 0.62f * s * scale, ry = 0.46f * s * scale;
        juce::Path head;
        head.addEllipse (-rx, -ry, 2.0f * rx, 2.0f * ry);

        if (hollow)
        {
            juce::Path hole;
            hole.addEllipse (-rx * 0.78f, -ry * 0.42f, 1.56f * rx, 0.84f * ry);
            head.addPath (hole);
            head.setUsingNonZeroWinding (false);
        }

        head.applyTransform (juce::AffineTransform::rotation (-0.35f).translated (x, y));
        return head;
    }
}

//==============================================================================
int staffStep (char step, int octave) noexcept
{
    return octave * 7 + letterIndex (step) - (4 * 7 + 2);
}

int Layout::pageOfNote (int note) const noexcept
{
    if (! juce::isPositiveAndBelow (note, (int) headOfNote.size()))
        return -1;

    const auto sys = headOfNote[(size_t) note].first;
    return sys >= 0 ? systems[(size_t) sys].page : -1;
}

const Head* Layout::findHead (int note) const noexcept
{
    if (! juce::isPositiveAndBelow (note, (int) headOfNote.size()))
        return nullptr;

    const auto [sys, head] = headOfNote[(size_t) note];
    return sys >= 0 ? &systems[(size_t) sys].heads[(size_t) head] : nullptr;
}

//==============================================================================
Layout layout (const std::vector<ScoreMeasureView>& measures, const std::vector<ScoreNoteView>& notes)
{
    Layout out;
    out.headOfNote.assign (notes.size(), { -1, -1 });
    out.pageOfMeasure.assign (measures.size(), 0);

    if (measures.empty())
        return out;

    std::map<int, size_t> measureAt;   // measure index -> position
    for (size_t i = 0; i < measures.size(); ++i)
        measureAt[measures[i].index] = i;

    std::vector<std::vector<int>> notesIn (measures.size());
    for (size_t i = 0; i < notes.size(); ++i)
        if (auto it = measureAt.find (notes[i].measure); it != measureAt.end())
            notesIn[it->second].push_back ((int) i);

    //==========================================================================
    // Each bar on its own: groups of notes that start together, accidentals, natural width
    std::vector<Plan> plans (measures.size());
    std::vector<int> shownAccidental (notes.size(), noAccidental);

    for (size_t mi = 0; mi < measures.size(); ++mi)
    {
        const auto& m = measures[mi];
        auto& plan = plans[mi];
        auto ids = notesIn[mi];

        std::sort (ids.begin(), ids.end(), [&] (int a, int b)
        {
            const auto& na = notes[(size_t) a];
            const auto& nb = notes[(size_t) b];
            if (std::abs (na.onsetQ - nb.onsetQ) > eps) return na.onsetQ < nb.onsetQ;
            if (na.grace != nb.grace) return na.grace;
            return staffStep (na.step, na.octave) < staffStep (nb.step, nb.octave);
        });

        std::vector<int> pendingGraces;

        for (auto id : ids)
        {
            const auto& n = notes[(size_t) id];

            if (n.grace)
            {
                pendingGraces.push_back (id);
                continue;
            }

            if (plan.groups.empty() || std::abs (plan.groups.back().onset - n.onsetQ) > eps)
            {
                Group g;
                g.onset = n.onsetQ;
                plan.groups.push_back (g);
            }

            auto& g = plan.groups.back();
            g.notes.push_back (id);
            g.graces.insert (g.graces.end(), pendingGraces.begin(), pendingGraces.end());
            pendingGraces.clear();
        }

        if (! pendingGraces.empty())   // grace notes at the end of a bar: give them a group of their own
        {
            Group g;
            g.onset = notes[(size_t) pendingGraces.front()].onsetQ;
            g.graces = pendingGraces;
            plan.groups.push_back (g);
        }

        const auto measureEnd = m.startQ + juce::jmax (m.lengthQ, 0.25);
        const auto beatLen = m.beatType == 8 && m.beats % 3 == 0 ? 1.5 : m.beatType >= 8 ? 4.0 / m.beatType : 1.0;

        // Accidentals, in reading order
        auto alters = keyAlters (m.keyFifths);
        std::map<int, int> current;   // diatonic number -> alteration in force

        for (auto& g : plan.groups)
        {
            for (auto list : { &g.graces, &g.notes })
                for (auto id : *list)
                {
                    const auto& n = notes[(size_t) id];
                    const auto diatonic = n.octave * 7 + letterIndex (n.step);
                    const auto inForce = current.count (diatonic) > 0 ? current[diatonic] : alters[(size_t) letterIndex (n.step)];

                    if (n.alter != inForce && ! n.tieContinuation)
                    {
                        shownAccidental[(size_t) id] = n.alter;
                        g.hasAccidental = g.hasAccidental || ! n.grace;
                    }

                    current[diatonic] = n.alter;
                }
        }

        // Spacing
        auto x = baseSpace * 1.1f;
        if (! plan.groups.empty())
        {
            if (plan.groups.front().hasAccidental) x += 1.5f * baseSpace;
            x += (float) plan.groups.front().graces.size() * 1.5f * baseSpace;
        }

        for (size_t gi = 0; gi < plan.groups.size(); ++gi)
        {
            auto& g = plan.groups[gi];
            const auto next = gi + 1 < plan.groups.size() ? plan.groups[gi + 1].onset : measureEnd;
            const auto gap = juce::jmax (0.0, next - g.onset);

            double shortest = 0.0;
            for (auto id : g.notes)
            {
                const auto written = juce::jmin (notes[(size_t) id].durationQ, gap > eps ? gap : notes[(size_t) id].durationQ);
                shortest = shortest <= eps ? written : juce::jmin (shortest, written);
            }

            g.written = shortest;
            g.value = valueOf (shortest);
            g.beat = (int) std::floor ((g.onset - m.startQ) / beatLen + eps);
            g.offset = x;

            x += spaceFor (gap > eps ? gap : 0.25);

            if (gi + 1 < plan.groups.size())
            {
                if (plan.groups[gi + 1].hasAccidental) x += 1.2f * baseSpace;
                x += (float) plan.groups[gi + 1].graces.size() * 1.5f * baseSpace;
            }
        }

        plan.natural = plan.groups.empty() ? 8.0f * baseSpace : x + 0.3f * baseSpace;
        plan.keyChange = mi > 0 && m.keyFifths != measures[mi - 1].keyFifths;
        plan.timeChange = mi == 0 || m.beats != measures[mi - 1].beats || m.beatType != measures[mi - 1].beatType;
    }

    //==========================================================================
    // Systems: from the file when it marks them, otherwise as many bars as fit comfortably
    const auto lineWidth = pageWidth - marginLeft - marginRight;

    auto prefixWidth = [&] (size_t mi, float s)
    {
        return clefWidth (s) + keyWidth (measures[mi].keyFifths, s) + (plans[mi].timeChange ? timeWidth (s) : 0.0f);
    };

    auto changeWidth = [&] (size_t mi)
    {
        return (plans[mi].keyChange ? keyWidth (measures[mi].keyFifths, baseSpace) + 0.6f * baseSpace : 0.0f)
             + (plans[mi].timeChange ? timeWidth (baseSpace) : 0.0f);
    };

    auto breakGreedily = [&] (const std::vector<size_t>& run, std::vector<std::vector<size_t>>& into)
    {
        std::vector<size_t> current;
        float used = 0.0f;

        for (auto mi : run)
        {
            const auto w = current.empty() ? prefixWidth (mi, baseSpace) + plans[mi].natural : plans[mi].natural + changeWidth (mi);

            if (! current.empty() && used + w > lineWidth)
            {
                into.push_back (current);
                current.clear();
                used = 0.0f;
                used += prefixWidth (mi, baseSpace) + plans[mi].natural;
            }
            else
            {
                used += w;
            }

            current.push_back (mi);
        }

        if (! current.empty())
            into.push_back (current);
    };

    bool fileSystems = false, filePages = false;
    for (const auto& m : measures)
    {
        fileSystems = fileSystems || m.system != measures.front().system;
        filePages = filePages || m.page != measures.front().page;
    }

    std::vector<std::vector<size_t>> systemMeasures;

    if (fileSystems)
    {
        std::vector<size_t> run;
        for (size_t mi = 0; mi < measures.size(); ++mi)
        {
            if (! run.empty() && measures[mi].system != measures[run.front()].system)
            {
                breakGreedily (run, systemMeasures);   // keeps the file's system, unless it is far too full to read
                run.clear();
            }
            run.push_back (mi);
        }

        if (! run.empty())
            breakGreedily (run, systemMeasures);

        // breakGreedily splits anything wider than a line; join back the file's systems that it split only slightly
        // (the file's own breaks win when the bars fit at up to 1.4 times their natural density)
        std::vector<std::vector<size_t>> merged;
        for (auto& sm : systemMeasures)
        {
            if (! merged.empty() && measures[merged.back().front()].system == measures[sm.front()].system)
            {
                float total = prefixWidth (merged.back().front(), baseSpace);
                for (auto mi : merged.back()) total += plans[mi].natural;
                for (auto mi : sm) total += plans[mi].natural;

                if (total <= lineWidth * 1.4f)
                {
                    merged.back().insert (merged.back().end(), sm.begin(), sm.end());
                    continue;
                }
            }
            merged.push_back (sm);
        }
        systemMeasures = std::move (merged);
    }
    else
    {
        std::vector<size_t> all (measures.size());
        for (size_t i = 0; i < all.size(); ++i) all[i] = i;
        breakGreedily (all, systemMeasures);
    }

    //==========================================================================
    // Pages
    std::vector<std::vector<size_t>> pageSystems;
    out.pagesFromFile = filePages;

    for (size_t si = 0; si < systemMeasures.size(); ++si)
    {
        const auto firstMeasure = systemMeasures[si].front();
        const auto newPage = pageSystems.empty()
                          || (filePages ? measures[firstMeasure].page != measures[systemMeasures[pageSystems.back().front()].front()].page
                                        : (int) pageSystems.back().size() >= systemsPerPage);

        if (newPage)
        {
            pageSystems.push_back ({});
            Page p;
            p.number = filePages ? measures[firstMeasure].page : (int) pageSystems.size();
            out.pages.push_back (p);
        }

        pageSystems.back().push_back (si);
    }

    //==========================================================================
    // Place everything
    for (size_t pi = 0; pi < pageSystems.size(); ++pi)
    {
        const auto count = (int) pageSystems[pi].size();
        const auto room = lastStaffBottom - firstStaffTop;
        const auto s = count > 1 ? juce::jmin (baseSpace, room / ((float) (count - 1) * 12.8f + 4.0f)) : baseSpace;
        const auto pitch = count > 1 ? juce::jmin (15.5f * s, (room - 4.0f * s) / (float) (count - 1)) : 0.0f;

        for (int k = 0; k < count; ++k)
        {
            const auto si = pageSystems[pi][(size_t) k];
            const auto& run = systemMeasures[si];

            System sys;
            sys.page = (int) pi;
            sys.top = firstStaffTop + (float) k * pitch;
            sys.space = s;
            sys.left = marginLeft;
            sys.right = pageWidth - marginRight;
            sys.clefX = sys.left + 0.35f * s;
            sys.firstNumber = si > 0 ? measures[run.front()].number : juce::String();

            // Signatures at the start of the system
            auto x = sys.left + clefWidth (s);
            if (measures[run.front()].keyFifths != 0)
            {
                sys.signatures.push_back ({ x, measures[run.front()].keyFifths, 0, 0 });
                x += keyWidth (measures[run.front()].keyFifths, s);
            }
            if (plans[run.front()].timeChange)
            {
                sys.signatures.push_back ({ x + 0.2f * s, 0, measures[run.front()].beats, measures[run.front()].beatType });
                x += timeWidth (s);
            }

            float natural = 0.0f;
            for (size_t j = 0; j < run.size(); ++j)
                natural += plans[run[j]].natural + (j > 0 ? changeWidth (run[j]) : 0.0f);

            const auto lastSystem = si + 1 == systemMeasures.size();
            auto scale = natural > 0.0f ? (sys.right - x) / natural : 1.0f;
            if (lastSystem && scale > 1.4f)
            {
                scale = 1.4f;
                sys.right = x + natural * scale;
            }

            for (size_t j = 0; j < run.size(); ++j)
            {
                const auto mi = run[j];
                const auto& m = measures[mi];
                auto& plan = plans[mi];
                out.pageOfMeasure[mi] = (int) pi;

                sys.measures.push_back ((int) mi);
                sys.measureLeft.push_back (x);

                auto contentX = x;
                if (j > 0)
                {
                    auto sx = x + 0.6f * s;
                    if (plan.keyChange)
                    {
                        sys.signatures.push_back ({ sx, m.keyFifths, 0, 0 });
                        sx += keyWidth (m.keyFifths, s);
                    }
                    if (plan.timeChange)
                        sys.signatures.push_back ({ sx, 0, m.beats, m.beatType });

                    contentX += changeWidth (mi) * scale;
                }

                // Heads, accidentals, dots, ledger lines
                for (auto& g : plan.groups)
                {
                    g.x = contentX + g.offset * scale;

                    double stepSum = 0.0;
                    int minStep = 1000, maxStep = -1000;
                    for (auto id : g.notes)
                    {
                        const auto st = staffStep (notes[(size_t) id].step, notes[(size_t) id].octave);
                        stepSum += st;
                        minStep = juce::jmin (minStep, st);
                        maxStep = juce::jmax (maxStep, st);
                    }

                    g.avgStep = g.notes.empty() ? 4.0 : stepSum / (double) g.notes.size();
                    g.stemUp = g.avgStep < 4.0;
                    g.topY = sys.stepY (maxStep);
                    g.bottomY = sys.stepY (minStep);

                    int previousStep = -1000;
                    bool previousDisplaced = false;

                    // Accidentals go from the top note down, stepping left where they would touch
                    std::map<int, std::pair<int, float>> placedAccidental;   // note -> { alteration, x }
                    {
                        auto accidentalX = g.x - 1.6f * s;
                        int lastStep = 1000;

                        for (auto it = g.notes.rbegin(); it != g.notes.rend(); ++it)
                        {
                            if (shownAccidental[(size_t) *it] == noAccidental)
                                continue;

                            const auto st = staffStep (notes[(size_t) *it].step, notes[(size_t) *it].octave);
                            if (lastStep != 1000 && lastStep - st < 6)
                                accidentalX -= 1.1f * s;

                            lastStep = st;
                            placedAccidental[*it] = { shownAccidental[(size_t) *it], accidentalX };
                        }

                        for (auto id : g.graces)
                            if (shownAccidental[(size_t) id] != noAccidental)
                                placedAccidental[id] = { shownAccidental[(size_t) id], 0.0f };
                    }

                    for (auto id : g.notes)
                    {
                        const auto& n = notes[(size_t) id];
                        Head h;
                        h.note = id;
                        h.step = staffStep (n.step, n.octave);
                        h.x = g.x;
                        h.y = sys.stepY (h.step);
                        h.hollow = g.value.hollow;
                        h.dots = g.value.dots;

                        // Seconds in a chord sit on either side of the stem
                        const auto displace = h.step - previousStep == 1 && ! previousDisplaced;
                        if (displace)
                            h.x += g.stemUp ? 1.2f * s : -1.2f * s;
                        previousDisplaced = displace;
                        previousStep = h.step;

                        if (auto a = placedAccidental.find (id); a != placedAccidental.end())
                        {
                            h.accidental = a->second.first;
                            h.accidentalX = a->second.second;
                        }

                        out.headOfNote[(size_t) id] = { (int) out.systems.size(), (int) sys.heads.size() };
                        sys.heads.push_back (h);
                    }

                    for (int st = -2; st >= minStep; st -= 2)
                        sys.ledgers.push_back ({ g.x, sys.stepY (st) });
                    for (int st = 10; st <= maxStep; st += 2)
                        sys.ledgers.push_back ({ g.x, sys.stepY (st) });

                    // Grace notes: small, slashed, just before the note
                    for (size_t k2 = 0; k2 < g.graces.size(); ++k2)
                    {
                        const auto id = g.graces[k2];
                        const auto& n = notes[(size_t) id];
                        Head h;
                        h.note = id;
                        h.small = true;
                        h.step = staffStep (n.step, n.octave);
                        h.x = g.x - (g.hasAccidental ? 1.3f * s : 0.0f) - (float) (g.graces.size() - k2) * 1.45f * s;
                        h.y = sys.stepY (h.step);

                        if (auto a = placedAccidental.find (id); a != placedAccidental.end())
                        {
                            h.accidental = a->second.first;
                            h.accidentalX = h.x - 1.0f * s;
                        }

                        out.headOfNote[(size_t) id] = { (int) out.systems.size(), (int) sys.heads.size() };
                        sys.heads.push_back (h);

                        Stem stem;
                        stem.x = h.x + 0.4f * s;
                        stem.from = h.y;
                        stem.to = h.y - 2.5f * s;
                        stem.up = true;
                        stem.small = true;
                        sys.stems.push_back (stem);

                        for (int st = -2; st >= h.step; st -= 2) sys.ledgers.push_back ({ h.x, sys.stepY (st) });
                        for (int st = 10; st <= h.step; st += 2) sys.ledgers.push_back ({ h.x, sys.stepY (st) });
                    }
                }

                // Stems and beams
                const auto midY = sys.stepY (4);
                size_t gi = 0;
                while (gi < plan.groups.size())
                {
                    auto& g = plan.groups[gi];
                    if (g.notes.empty() || ! g.value.stem)
                    {
                        ++gi;
                        continue;
                    }

                    // A beamed run: eighths and shorter, in the same beat, with no gap between them
                    size_t end = gi + 1;
                    if (g.value.flags > 0)
                        while (end < plan.groups.size())
                        {
                            const auto& prev = plan.groups[end - 1];
                            const auto& nx = plan.groups[end];
                            if (nx.notes.empty() || nx.value.flags == 0 || nx.beat != g.beat || nx.onset - (prev.onset + prev.written) > 1.0e-3)
                                break;
                            ++end;
                        }

                    if (end - gi >= 2)
                    {
                        double stepSum = 0.0;
                        int count2 = 0, maxFlags = 1;
                        for (auto k3 = gi; k3 < end; ++k3)
                        {
                            stepSum += plan.groups[k3].avgStep * (double) plan.groups[k3].notes.size();
                            count2 += (int) plan.groups[k3].notes.size();
                            maxFlags = juce::jmax (maxFlags, plan.groups[k3].value.flags);
                        }

                        const auto up = stepSum / juce::jmax (1, count2) < 4.0;
                        const auto dir = up ? -1.0f : 1.0f;   // towards the free stem end
                        auto stemX = [&] (const Group& gg) { return gg.x + (up ? 0.56f : -0.56f) * s; };
                        auto ideal = [&] (const Group& gg) { return up ? gg.topY - 3.3f * s : gg.bottomY + 3.3f * s; };

                        const auto& first = plan.groups[gi];
                        const auto& last = plan.groups[end - 1];
                        const auto x1 = stemX (first), x2 = stemX (last);
                        auto slope = x2 - x1 > 1.0f ? (ideal (last) - ideal (first)) / (x2 - x1) : 0.0f;
                        const auto maxRise = 1.0f * s / juce::jmax (1.0f, x2 - x1);
                        slope = juce::jlimit (-maxRise, maxRise, slope);
                        auto b = ideal (first) - slope * x1;
                        const auto minLength = 2.6f * s + (float) (maxFlags - 1) * 0.8f * s;

                        for (auto k3 = gi; k3 < end; ++k3)
                        {
                            const auto& gg = plan.groups[k3];
                            const auto sx = stemX (gg);
                            if (up) b = juce::jmin (b, gg.topY - minLength - slope * sx);
                            else    b = juce::jmax (b, gg.bottomY + minLength - slope * sx);
                        }

                        for (auto k3 = gi; k3 < end; ++k3)
                        {
                            auto& gg = plan.groups[k3];
                            gg.stemUp = up;
                            Stem stem;
                            stem.x = stemX (gg);
                            stem.from = up ? gg.bottomY : gg.topY;
                            stem.to = slope * stem.x + b;
                            stem.up = up;
                            sys.stems.push_back (stem);
                        }

                        auto beamAt = [&] (float bx1, float bx2, int level)
                        {
                            Beam beam;
                            const auto offset = (float) (level - 1) * 0.8f * s * -dir;
                            beam.x1 = bx1; beam.x2 = bx2;
                            beam.y1 = slope * bx1 + b + offset;
                            beam.y2 = slope * bx2 + b + offset;
                            beam.direction = up ? 1.0f : -1.0f;
                            sys.beams.push_back (beam);
                        };

                        beamAt (x1, x2, 1);

                        for (int level = 2; level <= maxFlags; ++level)
                            for (auto k3 = gi; k3 < end; ++k3)
                            {
                                const auto& gg = plan.groups[k3];
                                if (gg.value.flags < level)
                                    continue;

                                const auto nextHas = k3 + 1 < end && plan.groups[k3 + 1].value.flags >= level;
                                const auto prevHas = k3 > gi && plan.groups[k3 - 1].value.flags >= level;

                                if (nextHas)
                                    beamAt (stemX (gg), stemX (plan.groups[k3 + 1]), level);
                                else if (! prevHas)   // a stub, towards the neighbour
                                    beamAt (k3 > gi ? stemX (gg) - 1.1f * s : stemX (gg),
                                            k3 > gi ? stemX (gg) : stemX (gg) + 1.1f * s, level);
                            }

                        gi = end;
                        continue;
                    }

                    // A single stem, with flags if short
                    Stem stem;
                    stem.up = g.stemUp;
                    stem.x = g.x + (stem.up ? 0.56f : -0.56f) * s;
                    stem.from = stem.up ? g.bottomY : g.topY;
                    const auto length = 3.4f * s + (float) juce::jmax (0, g.value.flags - 1) * 0.6f * s;
                    stem.to = stem.up ? juce::jmin (g.topY - length, midY) : juce::jmax (g.bottomY + length, midY);
                    if (stem.up && g.topY - length > midY) stem.to = midY;
                    if (! stem.up && g.bottomY + length < midY) stem.to = midY;
                    stem.to = stem.up ? juce::jmin (stem.to, g.topY - length) : juce::jmax (stem.to, g.bottomY + length);
                    stem.flags = g.value.flags;
                    sys.stems.push_back (stem);
                    ++gi;
                }

                x += (plan.natural + (j > 0 ? changeWidth (mi) : 0.0f)) * scale;
                sys.measureRight.push_back (x);
            }

            out.systems.push_back (std::move (sys));
            out.pages[pi].systems.push_back ((int) out.systems.size() - 1);
        }
    }

    //==========================================================================
    // Ties: from the previous note of the same pitch
    {
        std::vector<int> order (notes.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = (int) i;
        std::stable_sort (order.begin(), order.end(), [&] (int a, int b) { return notes[(size_t) a].onsetQ < notes[(size_t) b].onsetQ; });

        std::map<int, int> lastOfPitch;   // diatonic * 8 + alter -> note

        for (auto id : order)
        {
            const auto& n = notes[(size_t) id];
            if (n.grace)
                continue;

            const auto key = (n.octave * 7 + letterIndex (n.step)) * 8 + (n.alter + 3);

            if (n.tieContinuation)
                if (auto it = lastOfPitch.find (key); it != lastOfPitch.end())
                {
                    const auto [sysA, headA] = out.headOfNote[(size_t) it->second];
                    const auto [sysB, headB] = out.headOfNote[(size_t) id];

                    if (sysA >= 0 && sysB >= 0)
                    {
                        auto& a = out.systems[(size_t) sysA];
                        auto& bSys = out.systems[(size_t) sysB];
                        const auto& ha = a.heads[(size_t) headA];
                        const auto& hb = bSys.heads[(size_t) headB];
                        const auto above = ha.step >= 4;
                        const auto s = a.space;
                        const auto dy = above ? -0.85f * s : 0.85f * s;

                        if (sysA == sysB)
                        {
                            a.ties.push_back ({ ha.x + 0.8f * s, hb.x - 0.8f * s, ha.y + dy, above });
                        }
                        else
                        {
                            a.ties.push_back ({ ha.x + 0.8f * s, a.right - 0.3f * s, ha.y + dy, above });
                            bSys.ties.push_back ({ hb.x - 2.8f * bSys.space, hb.x - 0.8f * bSys.space, hb.y + (above ? -0.85f : 0.85f) * bSys.space, above });
                        }
                    }
                }

            lastOfPitch[key] = id;
        }
    }

    return out;
}

//==============================================================================
juce::Path clef (float x, float bottomLineY, float s)
{
    // The G clef's centre line, in staff spaces: from the ball at the foot, up the stem to the
    // top loop, down round the bowl, curling in to end on the G line.
    static const float points[][2] = {
        { 0.62f, 1.50f }, { 0.95f, 1.92f }, { 1.45f, 1.78f }, { 1.62f, 1.05f }, { 1.48f, -0.55f },
        { 1.28f, -2.5f }, { 1.17f, -4.0f }, { 1.26f, -5.0f }, { 1.62f, -5.85f }, { 1.84f, -6.35f },
        { 2.05f, -5.85f }, { 1.92f, -5.0f }, { 1.42f, -4.15f }, { 0.68f, -3.35f }, { 0.18f, -2.45f },
        { 0.08f, -1.45f }, { 0.48f, -0.55f }, { 1.25f, -0.18f }, { 2.02f, -0.45f }, { 2.42f, -1.12f },
        { 2.26f, -1.82f }, { 1.66f, -2.16f }, { 1.05f, -1.95f }, { 0.86f, -1.38f }, { 1.2f, -0.96f }
    };

    std::vector<juce::Point<float>> p;
    for (const auto& q : points)
        p.push_back ({ x + q[0] * s, bottomLineY + q[1] * s });

    juce::Path glyph;
    addStroke (glyph, smoothPath (p), 0.3f * s);
    glyph.addEllipse (x + 0.28f * s, bottomLineY + 1.18f * s, 0.84f * s, 0.84f * s);
    return glyph;
}

juce::Path accidental (int alter, float x, float y, float s)
{
    juce::Path p;

    if (alter == 1)
    {
        addLine (p, x - 0.3f * s, y - 1.2f * s, x - 0.3f * s, y + 1.35f * s, 0.13f * s);
        addLine (p, x + 0.3f * s, y - 1.35f * s, x + 0.3f * s, y + 1.2f * s, 0.13f * s);
        addBar (p, x - 0.62f * s, x + 0.62f * s, y - 0.42f * s, 0.32f * s, 0.34f * s);
        addBar (p, x - 0.62f * s, x + 0.62f * s, y + 0.42f * s, 0.32f * s, 0.34f * s);
    }
    else if (alter == -1 || alter == -2)
    {
        for (int k = 0; k < (alter == -2 ? 2 : 1); ++k)
        {
            const auto fx = x - (alter == -2 ? 0.45f * s : 0.0f) + (float) k * 0.9f * s;
            addLine (p, fx - 0.38f * s, y - 2.0f * s, fx - 0.38f * s, y + 0.56f * s, 0.13f * s);
            juce::Path bowl;
            bowl.startNewSubPath (fx - 0.38f * s, y - 0.12f * s);
            bowl.cubicTo (fx - 0.05f * s, y - 0.62f * s, fx + 0.62f * s, y - 0.62f * s, fx + 0.5f * s, y - 0.15f * s);
            bowl.cubicTo (fx + 0.42f * s, y + 0.16f * s, fx + 0.02f * s, y + 0.38f * s, fx - 0.38f * s, y + 0.56f * s);
            addStroke (p, bowl, 0.2f * s);
        }
    }
    else if (alter == 0)
    {
        addLine (p, x - 0.3f * s, y - 1.3f * s, x - 0.3f * s, y + 0.58f * s, 0.13f * s);
        addLine (p, x + 0.3f * s, y - 0.58f * s, x + 0.3f * s, y + 1.3f * s, 0.13f * s);
        addBar (p, x - 0.3f * s, x + 0.3f * s, y - 0.33f * s, 0.2f * s, 0.3f * s);
        addBar (p, x - 0.3f * s, x + 0.3f * s, y + 0.33f * s, 0.2f * s, 0.3f * s);
    }
    else if (alter == 2)
    {
        addLine (p, x - 0.42f * s, y - 0.42f * s, x + 0.42f * s, y + 0.42f * s, 0.16f * s);
        addLine (p, x - 0.42f * s, y + 0.42f * s, x + 0.42f * s, y - 0.42f * s, 0.16f * s);
        for (auto c : { juce::Point<float> (-0.42f, -0.42f), juce::Point<float> (0.42f, -0.42f),
                        juce::Point<float> (-0.42f, 0.42f), juce::Point<float> (0.42f, 0.42f) })
            p.addEllipse (x + c.x * s - 0.17f * s, y + c.y * s - 0.17f * s, 0.34f * s, 0.34f * s);
    }

    return p;
}

//==============================================================================
void paintPage (juce::Graphics& g, const Layout& layout, int pageIndex, const juce::String& runningTitle,
                const std::function<juce::Colour (int)>& headColour, const std::function<void()>& underlay)
{
    if (! juce::isPositiveAndBelow (pageIndex, (int) layout.pages.size()))
        return;

    const auto& page = layout.pages[(size_t) pageIndex];

    g.setColour (paper::sheet);
    g.fillRoundedRectangle (0.0f, 0.0f, pageWidth, pageHeight, 3.0f);

    if (underlay)
        underlay();

    g.setColour (paper::faint.darker (0.35f));
    g.setFont (Typography::display (13.0f));
    g.drawText (runningTitle, juce::Rectangle<float> (40.0f, 24.0f, pageWidth - 80.0f, 18.0f), juce::Justification::centred, true);

    g.setColour (paper::faint);
    g.setFont (Typography::numeric (10.0f));
    g.drawText (juce::String (page.number), juce::Rectangle<float> (0.0f, pageHeight - 30.0f, pageWidth, 14.0f), juce::Justification::centred, false);

    const auto lastMeasureOverall = (int) layout.pageOfMeasure.size() - 1;

    for (auto si : page.systems)
    {
        const auto& sys = layout.systems[(size_t) si];
        const auto s = sys.space;

        // Staff and bar lines
        g.setColour (paper::staff);
        for (int line = 0; line < 5; ++line)
            g.fillRect (juce::Rectangle<float> (sys.left, sys.top + (float) line * s - 0.055f * s, sys.right - sys.left, 0.11f * s));

        g.setColour (paper::bar);
        g.fillRect (juce::Rectangle<float> (sys.left - 0.08f * s, sys.top, 0.16f * s, 4.0f * s));

        for (size_t j = 0; j < sys.measureRight.size(); ++j)
        {
            const auto bx = sys.measureRight[j];

            if (sys.measures[j] == lastMeasureOverall)
            {
                g.fillRect (juce::Rectangle<float> (bx - 1.25f * s, sys.top, 0.16f * s, 4.0f * s));
                g.fillRect (juce::Rectangle<float> (bx - 0.55f * s, sys.top, 0.55f * s, 4.0f * s));
            }
            else
            {
                g.fillRect (juce::Rectangle<float> (bx - 0.08f * s, sys.top, 0.16f * s, 4.0f * s));
            }
        }

        // Bar number above the start of the system
        if (sys.firstNumber.isNotEmpty())
        {
            g.setColour (paper::faint);
            g.setFont (Typography::numeric (7.5f).italicised());
            g.drawText (sys.firstNumber, juce::Rectangle<float> (sys.left - 2.0f, sys.top - 3.4f * s, 30.0f, 2.2f * s), juce::Justification::bottomLeft, false);
        }

        // Clef and signatures
        g.setColour (paper::ink);
        g.fillPath (clef (sys.clefX, sys.bottom(), s));

        for (const auto& sig : sys.signatures)
        {
            if (sig.beats > 0)
            {
                g.setFont (Typography::display (3.1f * s));
                const auto w = 2.4f * s;
                g.drawText (juce::String (sig.beats), juce::Rectangle<float> (sig.x, sys.top - 0.35f * s, w, 2.2f * s), juce::Justification::centred, false);
                g.drawText (juce::String (sig.beatType), juce::Rectangle<float> (sig.x, sys.top + 1.75f * s, w, 2.2f * s), juce::Justification::centred, false);
            }
            else
            {
                const auto n = std::abs (sig.keyFifths);
                for (int k = 0; k < juce::jmin (7, n); ++k)
                {
                    const auto step = sig.keyFifths > 0 ? sharpSteps[k] : flatSteps[k];
                    g.fillPath (accidental (sig.keyFifths > 0 ? 1 : -1, sig.x + 0.55f * s + (float) k * 1.05f * s, sys.stepY (step), s));
                }
            }
        }

        // Ledger lines
        g.setColour (paper::ledger);
        for (const auto& [lx, ly] : sys.ledgers)
            g.fillRect (juce::Rectangle<float> (lx - 1.15f * s, ly - 0.06f * s, 2.3f * s, 0.12f * s));

        // Stems, flags and beams
        g.setColour (paper::ink);
        for (const auto& st : sys.stems)
        {
            const auto w = st.small ? 0.09f * s : 0.12f * s;
            g.fillRect (juce::Rectangle<float> (st.x - w * 0.5f, juce::jmin (st.from, st.to), w, std::abs (st.to - st.from)));

            if (st.small)
            {
                g.drawLine (st.x - 0.7f * s, st.to + 1.6f * s, st.x + 0.8f * s, st.to + 0.7f * s, 0.1f * s);
                continue;
            }

            for (int f = 0; f < st.flags; ++f)
            {
                const auto d = st.up ? 1.0f : -1.0f;
                const auto y0 = st.to + d * (float) f * 0.85f * s;
                juce::Path flag;
                flag.startNewSubPath (st.x, y0);
                flag.cubicTo (st.x + 0.2f * s, y0 + d * 0.9f * s, st.x + 1.2f * s, y0 + d * 1.2f * s, st.x + 0.85f * s, y0 + d * 2.6f * s);
                juce::Path stroked;
                juce::PathStrokeType (0.24f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (stroked, flag);
                g.fillPath (stroked);
            }
        }

        for (const auto& b : sys.beams)
        {
            const auto t = 0.48f * s * b.direction;
            juce::Path beam;
            beam.startNewSubPath (b.x1 - 0.06f * s, b.y1);
            beam.lineTo (b.x2 + 0.06f * s, b.y2);
            beam.lineTo (b.x2 + 0.06f * s, b.y2 + t);
            beam.lineTo (b.x1 - 0.06f * s, b.y1 + t);
            beam.closeSubPath();
            g.fillPath (beam);
        }

        // Ties
        for (const auto& t : sys.ties)
        {
            if (t.x2 - t.x1 < 0.5f * s)
                continue;

            const auto bend = juce::jmin (1.0f * s, (t.x2 - t.x1) * 0.18f) * (t.above ? -1.0f : 1.0f);
            const auto thick = 0.16f * s * (t.above ? -1.0f : 1.0f);
            const auto mx = (t.x1 + t.x2) * 0.5f;
            juce::Path tie;
            tie.startNewSubPath (t.x1, t.y);
            tie.quadraticTo (mx, t.y + bend * 2.0f, t.x2, t.y);
            tie.quadraticTo (mx, t.y + bend * 2.0f - thick * 2.0f, t.x1, t.y);
            tie.closeSubPath();
            g.fillPath (tie);
        }

        // Heads, accidentals and dots
        for (const auto& h : sys.heads)
        {
            const auto colour = headColour (h.note);
            const auto scale = h.small ? 0.68f : 1.0f;

            if (h.accidental != noAccidental)
            {
                g.setColour (paper::ink);
                auto glyph = accidental (h.accidental, h.accidentalX, h.y, s * scale);
                g.fillPath (glyph);
            }

            g.setColour (colour);
            g.fillPath (headPath (h.x, h.y, s, h.hollow, scale));

            for (int d = 0; d < h.dots; ++d)
            {
                const auto dy = (h.step % 2 == 0) ? -0.5f * s : 0.0f;
                g.setColour (paper::ink);
                g.fillEllipse (h.x + (1.15f + (float) d * 0.6f) * s - 0.2f * s, h.y + dy - 0.2f * s, 0.4f * s, 0.4f * s);
            }
        }
    }
}

} // namespace fermata::ui::score
