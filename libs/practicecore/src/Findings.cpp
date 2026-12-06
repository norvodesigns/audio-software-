#include "Findings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace practicecore::detail {

namespace {

std::string fmtCents(double c, bool sign = true) {
    char buf[32];
    const long r = std::lround(c);
    if (sign) std::snprintf(buf, sizeof buf, "%+ld cents", r);
    else std::snprintf(buf, sizeof buf, "%ld cents", std::labs(r));
    std::string s(buf);
    if (std::labs(r) == 1) s.pop_back();  // "1 cent"
    return s;
}

std::string fmtHz(double hz) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", hz);
    std::string s(buf);
    if (s.size() > 2 && s.substr(s.size() - 2) == ".0") s.resize(s.size() - 2);
    return s;
}

std::string plural(int n, const std::string& one, const std::string& many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

const char* stringName(int s) {
    switch (s) {
        case 1: return "E";
        case 2: return "A";
        case 3: return "D";
        case 4: return "G";
        default: return "?";
    }
}

struct Group {
    std::vector<int> ids;
    std::vector<double> values;
    double w = 0, wx = 0, wxx = 0, w2 = 0;

    void add(const PerformedNote& n, double value, double weight = -1.0) {
        const double wt = weight >= 0 ? weight : std::max(0.05, n.weight);
        ids.push_back(n.id);
        values.push_back(value);
        w += wt;
        wx += wt * value;
        wxx += wt * value * value;
        w2 += wt * wt;
    }
    int count() const { return static_cast<int>(ids.size()); }
    double mean() const { return w > 0 ? wx / w : 0.0; }
    double spread() const { return w > 0 ? std::sqrt(std::max(0.0, wxx / w - mean() * mean())) : 0.0; }
    double se() const {
        const double nEff = w2 > 0 ? w * w / w2 : 1.0;
        return spread() / std::sqrt(std::max(1.0, nEff));
    }
    int agreeing(double minAbs = 3.0) const {
        const double m = mean();
        int k = 0;
        for (double v : values)
            if (v * m > 0 && std::abs(v) >= minAbs) ++k;
        return k;
    }
    int sharp() const {
        int k = 0;
        for (double v : values) k += v > 3.0 ? 1 : 0;
        return k;
    }
    int flat() const {
        int k = 0;
        for (double v : values) k += v < -3.0 ? 1 : 0;
        return k;
    }
    double share() const { return count() ? static_cast<double>(agreeing()) / count() : 0.0; }
    bool significant(double minEffect, int minCount) const {
        return count() >= minCount && std::abs(mean()) >= minEffect && std::abs(mean()) >= 2.5 * se() && share() >= 0.55;
    }
    double importance() const { return std::max(0.0, std::abs(mean()) - 2.0) * std::sqrt(static_cast<double>(count())) * share(); }
};

struct Ctx {
    const Score& score;
    const PracticeReport& report;
    const PracticeOptions& options;
    const std::vector<PerformedNote>& notes;
};

// Up to 8 consecutive measures holding most of the group's evidence.
void setLoop(const Ctx& c, Finding& f, const Group& g) {
    std::map<int, double> perMeasure;
    const double m = g.mean();
    for (size_t i = 0; i < g.ids.size(); ++i) {
        const auto& n = c.notes[static_cast<size_t>(g.ids[i])];
        const double v = g.values[i];
        perMeasure[n.measure] += (v * m > 0 || m == 0.0) ? std::abs(v) : 0.0;
    }
    if (perMeasure.empty()) return;
    int bestA = perMeasure.begin()->first, bestB = bestA;
    double best = -1;
    for (auto it = perMeasure.begin(); it != perMeasure.end(); ++it) {
        double sum = 0;
        int last = it->first;
        for (auto jt = it; jt != perMeasure.end() && jt->first - it->first < 8; ++jt) {
            sum += jt->second;
            last = jt->first;
        }
        if (sum > best) {
            best = sum;
            bestA = it->first;
            bestB = last;
        }
    }
    f.loopFromMeasure = bestA;
    f.loopToMeasure = bestB;
    f.loopLabel = barRangeLabel(c.score, bestA, bestB);
}

Finding fromGroup(const Ctx& c, const std::string& kind, const std::string& scope, const Group& g) {
    Finding f;
    f.kind = kind;
    f.scope = scope;
    f.meanCents = g.mean();
    f.spreadCents = g.spread();
    f.count = g.count();
    f.sharpCount = g.sharp();
    f.flatCount = g.flat();
    f.notes = g.ids;
    f.importance = g.importance();
    int expressive = 0;
    for (int id : g.ids) expressive += c.notes[static_cast<size_t>(id)].possiblyExpressive ? 1 : 0;
    f.possiblyExpressive = g.count() > 0 && expressive >= 0.6 * g.count();
    setLoop(c, f, g);
    return f;
}

std::string pageOrBars(const Ctx& c, const Group& g) {
    std::set<int> pages;
    int lo = 1 << 30, hi = -1;
    for (int id : g.ids) {
        const auto& n = c.notes[static_cast<size_t>(id)];
        pages.insert(n.page);
        lo = std::min(lo, n.measure);
        hi = std::max(hi, n.measure);
    }
    if (c.score.hasPageBreaks && pages.size() == 1) return "page " + std::to_string(*pages.begin());
    return barRangeLabel(c.score, lo, hi);
}

std::string degreeWords(int degree, int alteration, bool minorKey) {
    if (alteration > 0 && degree == 7 && minorKey) return "the raised leading tone";
    if (alteration == 0 && degree == 7 && !minorKey) return "the leading tone";
    if (alteration != 0) return "";
    switch (degree) {
        case 1: return "the tonic";
        case 3: return minorKey ? "the minor third of the key" : "the major third of the key";
        case 4: return "the fourth degree";
        case 5: return "the fifth degree";
        case 6: return "the sixth degree";
        case 7: return "the seventh degree";
        default: return "";
    }
}

std::string sharpFlat(double m) { return m > 0 ? "sharp" : "flat"; }

}  // namespace

std::string pitchClassWords(const SpelledPitch& p) {
    std::string s(1, p.step);
    if (p.alter == 1) s += " sharp";
    else if (p.alter == -1) s += " flat";
    else if (p.alter == 2) s += " double sharp";
    else if (p.alter == -2) s += " double flat";
    else s += " natural";
    return s;
}

std::vector<Finding> buildFindings(const Score& score, const PracticeReport& report, const PracticeOptions& o) {
    const Ctx c{score, report, o, report.notes};
    const auto& notes = report.notes;
    std::vector<Finding> out;
    const double minEffect = std::max(4.0, 0.75 * o.thresholds.inTuneCents);
    const int minCount = 4;

    std::vector<const PerformedNote*> judged;
    for (const auto& n : notes)
        if (n.judged()) judged.push_back(&n);

    // ---- wrong notes ----
    {
        std::vector<const PerformedNote*> wrong;
        for (const auto& n : notes)
            if (n.wrongNote) wrong.push_back(&n);
        if (!wrong.empty()) {
            Finding f;
            f.kind = "wrong-notes";
            f.scope = "notes";
            f.title = plural(static_cast<int>(wrong.size()), "wrong note", "wrong notes");
            std::string ev;
            for (size_t i = 0; i < wrong.size() && i < 4; ++i) {
                const auto& n = *wrong[i];
                SpelledPitch heard;
                heard.octave = n.playedMidi / 12 - 1;
                static const char* names[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "G#", "A", "Bb", "B"};
                if (!ev.empty()) ev += "; ";
                ev += "bar " + n.measureNumber + ": heard " + names[((n.playedMidi % 12) + 12) % 12] + " instead of " + n.written.pitchClassName();
            }
            if (wrong.size() > 4) ev += "; and " + std::to_string(wrong.size() - 4) + " more";
            f.evidence = ev + ".";
            f.action = "Check the notes against the score slowly before working on their intonation.";
            f.count = static_cast<int>(wrong.size());
            for (auto* n : wrong) f.notes.push_back(n->id);
            f.loopFromMeasure = wrong.front()->measure;
            f.loopToMeasure = wrong.front()->measure;
            f.loopLabel = barRangeLabel(score, f.loopFromMeasure, f.loopToMeasure);
            f.importance = 6.0 * wrong.size();
            out.push_back(f);
        }
    }

    // ---- by spelled pitch class, globally and per page/section ----
    std::map<int, Group> byPc;
    std::map<int, SpelledPitch> pcName;
    std::map<std::pair<int, int>, Group> byPcLocal;
    for (auto* n : judged) {
        const int key = n->sounding.fifths();
        byPc[key].add(*n, n->deviationCents);
        pcName[key] = n->sounding;
        const int region = score.hasPageBreaks ? n->page : n->measure / 16;
        byPcLocal[{key, region}].add(*n, n->deviationCents);
    }
    std::map<int, double> pcMean;
    for (auto& [key, g] : byPc) {
        if (!g.significant(minEffect, minCount)) continue;
        const auto& p = pcName[key];
        const std::string words = pitchClassWords(p);
        Finding f = fromGroup(c, "pitch-class", p.pitchClassName(), g);
        f.title = words + "s run " + sharpFlat(g.mean());
        // Scale degree context when all notes share it.
        std::set<std::pair<int, int>> degs;
        bool minorKey = false;
        for (int id : g.ids) {
            degs.insert({notes[static_cast<size_t>(id)].scaleDegree, notes[static_cast<size_t>(id)].alteration});
            minorKey = score.measures[static_cast<size_t>(notes[static_cast<size_t>(id)].measure)].key.minor;
        }
        std::string degree = degs.size() == 1 ? degreeWords(degs.begin()->first, degs.begin()->second, minorKey) : "";
        f.evidence = std::to_string(g.agreeing()) + " of " + plural(g.count(), words, words + "s") + " were " + sharpFlat(g.mean()) +
                     ", on average " + fmtCents(g.mean()) + " from where they fit with the surrounding notes" +
                     (degree.empty() ? "" : " (" + degree + ")") + ".";
        f.action = std::string("Tune ") + words + " " + (g.mean() > 0 ? "lower" : "higher") +
                   ": check it against an open string or a drone on the tonic, then play " + f.loopLabel + " slowly.";
        pcMean[key] = g.mean();
        out.push_back(f);
    }
    for (auto& [key, g] : byPcLocal) {
        if (!g.significant(minEffect, minCount)) continue;
        const auto it = pcMean.find(key.first);
        if (it != pcMean.end() && std::abs(g.mean() - it->second) < 6.0) continue;
        // Only when the region differs from the global picture.
        const auto& gl = byPc[key.first];
        if (gl.count() == g.count()) continue;
        const auto& p = pcName[key.first];
        const std::string words = pitchClassWords(p);
        const std::string where = pageOrBars(c, g);
        Finding f = fromGroup(c, "pitch-class-local", p.pitchClassName() + " / " + where, g);
        f.title = words + "s run " + sharpFlat(g.mean()) + " on " + where;
        f.evidence = std::to_string(g.agreeing()) + " of " + plural(g.count(), words, words + "s") + " on " + where + " were " +
                     sharpFlat(g.mean()) + ", on average " + fmtCents(g.mean()) +
                     (it != pcMean.end() ? " (elsewhere " + fmtCents(it->second) + ")" : " (in tune elsewhere)") + ".";
        f.action = "Loop " + f.loopLabel + " and place every " + words + " " + (g.mean() > 0 ? "lower" : "higher") + ".";
        f.importance *= 1.1;
        out.push_back(f);
    }

    // ---- by string, finger, position, shifts, crossings ----
    {
        std::map<int, Group> byString, byFinger, byPos;
        Group shiftUp, shiftDown, crossing;
        std::map<int, Group> openByString;
        for (auto* n : judged) {
            const auto& fg = n->fingering;
            if (fg.finger == 0) {
                openByString[fg.string].add(*n, n->deviationCents);
                continue;
            }
            if (fg.finger > 0) {
                if (n->voice == 0 || !n->doubleStop) byString[fg.string].add(*n, n->deviationCents);
                byFinger[fg.finger].add(*n, n->deviationCents);
                const int band = fg.position <= 1 ? 1 : fg.position <= 3 ? 2 : fg.position <= 5 ? 3 : 4;
                byPos[band].add(*n, n->deviationCents);
            }
            if (fg.shift && fg.shiftSemitones > 0) shiftUp.add(*n, n->deviationCents);
            if (fg.shift && fg.shiftSemitones < 0) shiftDown.add(*n, n->deviationCents);
            if (fg.stringCrossing && fg.finger > 0) crossing.add(*n, n->deviationCents);
        }
        for (auto& [s, g] : byString) {
            if (s <= 0 || !g.significant(minEffect, minCount + 2)) continue;
            Finding f = fromGroup(c, "string", std::string(stringName(s)) + " string", g);
            f.title = std::string("Fingered notes on the ") + stringName(s) + " string run " + sharpFlat(g.mean());
            f.evidence = std::to_string(g.agreeing()) + " of " + std::to_string(g.count()) + " stopped notes on the " + stringName(s) +
                         " string were " + sharpFlat(g.mean()) + ", " + fmtCents(g.mean()) + " on average (string guessed from the score" +
                         " where no fingering is printed).";
            f.action = std::string("Check your hand frame on the ") + stringName(s) + " string against the open strings (octaves and unisons ring).";
            f.importance *= 0.9;
            out.push_back(f);
        }
        static const char* fingerName[5] = {"open", "1st", "2nd", "3rd", "4th"};
        for (auto& [fi, g] : byFinger) {
            if (fi < 1 || fi > 4 || !g.significant(minEffect, minCount + 2)) continue;
            Finding f = fromGroup(c, "finger", std::string(fingerName[fi]) + " finger", g);
            f.title = std::string("Your ") + fingerName[fi] + " finger is " + (g.mean() > 0 ? "high" : "low");
            f.evidence = std::to_string(g.agreeing()) + " of " + std::to_string(g.count()) + " notes guessed as " + fingerName[fi] +
                         "-finger notes were " + sharpFlat(g.mean()) + " (" + fmtCents(g.mean()) + " on average).";
            f.action = fi == 4 ? std::string("Compare 4th-finger notes with the next open string (unison) as you practise ") + f.loopLabel + "."
                               : std::string("Practise ") + f.loopLabel + " slowly, checking " + fingerName[fi] + "-finger notes against open strings.";
            f.importance *= 0.85;
            out.push_back(f);
        }
        static const char* bandName[5] = {"", "first position", "2nd and 3rd position", "4th and 5th position", "6th position and higher"};
        for (auto& [b, g] : byPos) {
            if (b < 2 || !g.significant(minEffect, minCount + 2)) continue;
            Finding f = fromGroup(c, "register", bandName[b], g);
            f.title = std::string("In ") + bandName[b] + " you play " + sharpFlat(g.mean());
            f.evidence = std::to_string(g.agreeing()) + " of " + std::to_string(g.count()) + " notes in " + bandName[b] +
                         " were " + sharpFlat(g.mean()) + " (" + fmtCents(g.mean()) + "); positions are estimated from the score.";
            f.action = std::string("In high positions the notes are closer together: ") +
                       (g.mean() > 0 ? "keep the fingers closer" : "reach a little further") + " and check against open strings.";
            f.importance *= 0.8;
            out.push_back(f);
        }
        auto shiftFinding = [&](Group& g, const char* dir) {
            if (!g.significant(minEffect, minCount)) return;
            Finding f = fromGroup(c, "after-shift", std::string(dir) + " shifts", g);
            f.title = std::string("Notes after ") + dir + " shifts land " + sharpFlat(g.mean());
            f.evidence = std::to_string(g.agreeing()) + " of " + std::to_string(g.count()) + " arrival notes after " + dir +
                         " shifts were " + sharpFlat(g.mean()) + ", " + fmtCents(g.mean()) + " on average.";
            f.action = std::string("Practise the shifts in ") + f.loopLabel + " slowly with a guide note, " +
                       (g.mean() < 0 ? "travelling a little further" : "stopping a little sooner") + ".";
            out.push_back(f);
        };
        shiftFinding(shiftUp, "upward");
        shiftFinding(shiftDown, "downward");
        if (crossing.significant(minEffect + 2.0, minCount + 2)) {
            Finding f = fromGroup(c, "string-crossing", "string crossings", crossing);
            f.title = std::string("Notes after string crossings run ") + sharpFlat(crossing.mean());
            f.evidence = std::to_string(crossing.agreeing()) + " of " + std::to_string(crossing.count()) +
                         " fingered notes right after a string crossing were " + sharpFlat(crossing.mean()) + " (" + fmtCents(crossing.mean()) + ").";
            f.action = "Prepare the finger on the new string before the crossing; practise the crossings as double stops.";
            f.importance *= 0.8;
            out.push_back(f);
        }
        for (auto& [s, g] : openByString) {
            if (s <= 0 || !g.significant(4.0, 3)) continue;
            Finding f = fromGroup(c, "open-string", std::string("open ") + stringName(s), g);
            f.title = std::string("Open ") + stringName(s) + " string is " + sharpFlat(g.mean()) + " of your fingered notes";
            f.evidence = std::string("The open ") + stringName(s) + " sounded " + fmtCents(g.mean()) + " against the notes around it (" +
                         std::to_string(g.count()) + " times).";
            f.action = std::string("Retune the ") + stringName(s) + " string, or match your fingered notes to it.";
            out.push_back(f);
        }
    }

    // ---- melodic intervals ----
    {
        std::map<std::pair<int, int>, Group> byInterval;  // (semitones, direction)
        for (auto* n : judged) {
            if (!n->hasInterval || n->previous < 0) continue;
            const auto& p = notes[static_cast<size_t>(n->previous)];
            const int semis = n->sounding.midi() - p.sounding.midi();
            if (semis == 0 || std::abs(semis) > 12) continue;
            const int dir = semis > 0 ? 1 : -1;
            const double widthError = n->intervalErrorCents * dir;  // + = too wide
            byInterval[{std::abs(semis), dir}].add(*n, widthError);
        }
        static const std::map<int, std::string> names = {{1, "half steps"}, {2, "whole steps"}, {3, "minor thirds"}, {4, "major thirds"},
                                                         {5, "fourths"},    {7, "fifths"},     {8, "minor sixths"}, {9, "major sixths"},
                                                         {12, "octaves"}};
        for (auto& [k, g] : byInterval) {
            const auto it = names.find(k.first);
            if (it == names.end() || !g.significant(minEffect, minCount + 1)) continue;
            const std::string dir = k.second > 0 ? "ascending" : "descending";
            Finding f = fromGroup(c, "interval", dir + " " + it->second, g);
            f.title = "Your " + dir + " " + it->second + " are too " + (g.mean() > 0 ? "wide" : "narrow");
            f.evidence = std::to_string(g.agreeing()) + " of " + std::to_string(g.count()) + " " + dir + " " + it->second + " were " +
                         (g.mean() > 0 ? "wider" : "narrower") + " than they should be, by " + fmtCents(std::abs(g.mean()), false) + " on average.";
            f.action = k.first == 1 ? std::string(g.mean() > 0 ? "Keep half-step fingers touching" : "Give half steps a little more room") +
                                          "; practise " + f.loopLabel + " in slow pairs of notes."
                                    : "Practise " + f.loopLabel + " in slow pairs, listening to each " + it->second.substr(0, it->second.size() - 1) + ".";
            f.importance *= 0.9;
            out.push_back(f);
        }
    }

    // ---- double stops ----
    {
        std::map<int, Group> byClass;
        std::map<int, std::vector<const PerformedNote*>> byVisit;
        for (auto* n : judged)
            if (n->doubleStop) byVisit[n->visit].push_back(n);
        for (auto& [v, list] : byVisit) {
            if (list.size() < 2) continue;
            // The two notes that sound together: a double stop, or the top two of a broken chord.
            std::sort(list.begin(), list.end(),
                      [](const PerformedNote* a, const PerformedNote* b) { return a->sounding.midi() > b->sounding.midi(); });
            const PerformedNote* up = list[0];
            const PerformedNote* lo = list[1];
            if (up->voice != 0 || lo->voice != 1) continue;  // one of the top two was not judged
            const int semis = up->sounding.midi() - lo->sounding.midi();
            const int cls = semis % 12 == 0 ? 12 : semis % 12;
            const double err = (up->measuredCents - lo->measuredCents) - (up->targetCents - lo->targetCents);
            byClass[cls].add(*up, err);
        }
        static const std::map<int, std::string> names = {{3, "minor thirds"}, {4, "major thirds"}, {5, "fourths"}, {7, "fifths"},
                                                         {8, "minor sixths"}, {9, "major sixths"}, {12, "octaves"}, {6, "tritones"}};
        for (auto& [k, g] : byClass) {
            const auto it = names.find(k);
            if (it == names.end() || !g.significant(minEffect, 3)) continue;
            Finding f = fromGroup(c, "double-stops", "double-stop " + it->second, g);
            f.title = "Double-stop " + it->second + " are too " + (g.mean() > 0 ? "wide" : "narrow");
            f.evidence = std::to_string(g.agreeing()) + " of " + std::to_string(g.count()) + " double-stop " + it->second + " were " +
                         (g.mean() > 0 ? "wider" : "narrower") + " than a pure (beatless) interval, by " + fmtCents(std::abs(g.mean()), false) + ".";
            // Name the tuning they match, when they match one: that is usually the habit to change.
            static const std::map<int, std::pair<double, double>> offsets = {  // (equal - just, Pythagorean - just)
                {3, {-15.6, -21.5}}, {4, {13.7, 21.5}}, {8, {-13.7, -21.5}}, {9, {15.6, 21.5}}};
            if (const auto tuned = offsets.find(k); tuned != offsets.end()) {
                if (std::abs(g.mean() - tuned->second.first) <= 4.0)
                    f.evidence += " That is close to equal temperament (piano tuning).";
                else if (std::abs(g.mean() - tuned->second.second) <= 4.0)
                    f.evidence += " That is close to Pythagorean tuning (stacked fifths), which suits melody but beats in a chord.";
            }
            f.action = std::string("Listen for the beats to stop: ") + (g.mean() > 0 ? "bring the notes closer" : "spread the notes apart") +
                       ", usually by moving the upper note.";
            out.push_back(f);
        }
    }

    // ---- long-note drift ----
    {
        Group g;
        for (auto* n : judged)
            if (n->durationSeconds >= 0.8 && !n->doubleStop) g.add(*n, n->driftCents);
        if (g.significant(minEffect, minCount)) {
            Finding f = fromGroup(c, "long-note-drift", "long notes", g);
            f.title = std::string("Long notes ") + (g.mean() < 0 ? "sag flat" : "creep sharp");
            f.evidence = std::to_string(g.agreeing()) + " of " + std::to_string(g.count()) + " long notes moved " + fmtCents(g.mean()) +
                         " from start to end on average.";
            f.action = "Hold long notes against a drone; keep finger pressure and vibrato centred as the bow slows.";
            out.push_back(f);
        }
    }

    // ---- pitch level drift over time ----
    {
        std::vector<const PerformedNote*> ordered(judged.begin(), judged.end());
        std::stable_sort(ordered.begin(), ordered.end(), [](auto* a, auto* b) { return a->start < b->start; });
        const double med = report.summary.referenceOffsetCents;
        size_t bestA = 0, bestB = 0;
        double bestExc = 0;
        for (size_t i = 0; i < ordered.size();) {
            const double d0 = ordered[i]->referenceCents - med;
            if (std::abs(d0) < 7.0) { ++i; continue; }
            size_t j = i;
            double peak = 0;
            while (j < ordered.size() && (ordered[j]->referenceCents - med) * d0 > 0 && std::abs(ordered[j]->referenceCents - med) >= 5.0) {
                peak = std::abs(ordered[j]->referenceCents - med) > std::abs(peak) ? ordered[j]->referenceCents - med : peak;
                ++j;
            }
            const double secs = static_cast<double>(ordered[j - 1]->end - ordered[i]->start) / report.sampleRate;
            if (secs >= 4.0 && std::abs(peak) > std::abs(bestExc)) {
                bestExc = peak;
                bestA = i;
                bestB = j;
            }
            i = std::max(j, i + 1);
        }
        if (std::abs(bestExc) >= 8.0) {
            Group g;
            for (size_t k = bestA; k < bestB; ++k) g.add(*ordered[k], ordered[k]->referenceCents - med);
            Finding f = fromGroup(c, "drift", "pitch level", g);
            int lo = 1 << 30, hi = -1;
            for (size_t k = bestA; k < bestB; ++k) {
                lo = std::min(lo, ordered[k]->measure);
                hi = std::max(hi, ordered[k]->measure);
            }
            f.loopFromMeasure = lo;
            f.loopToMeasure = hi;
            f.loopLabel = barRangeLabel(score, lo, hi);
            f.title = std::string("Pitch drifts ") + sharpFlat(bestExc) + " in " + f.loopLabel;
            f.evidence = "Your overall pitch level moved about " + fmtCents(bestExc) +
                         " here compared with the rest of the session; the notes still fit each other, so the whole passage sits " +
                         sharpFlat(bestExc) + ".";
            f.action = "Play " + f.loopLabel + " against an A = " + fmtHz(o.referenceHz) + " drone and re-check against open strings.";
            f.importance = std::abs(bestExc) * 1.2;
            out.push_back(f);
        }
    }

    // ---- passages that need the most work ----
    {
        std::map<int, Group> byMeasure;
        for (auto* n : judged) byMeasure[n->measure].add(*n, n->deviationCents);
        std::vector<std::pair<int, int>> ranges;
        int curA = -1, curB = -1;
        for (auto& [m, g] : byMeasure) {
            double absMean = 0, w = 0;
            for (size_t i = 0; i < g.ids.size(); ++i) {
                absMean += std::abs(g.values[i]);
                w += 1;
            }
            absMean /= std::max(1.0, w);
            const bool bad = g.count() >= 3 && absMean >= std::max(12.0, 1.2 * o.thresholds.inTuneCents);
            if (bad && curA >= 0 && m - curB <= 1) curB = m;
            else if (bad) {
                if (curA >= 0) ranges.push_back({curA, curB});
                curA = curB = m;
            }
        }
        if (curA >= 0) ranges.push_back({curA, curB});
        std::vector<Finding> passages;
        for (auto [a, b] : ranges) {
            Group g;
            double absSum = 0;
            for (auto* n : judged)
                if (n->measure >= a && n->measure <= b) {
                    g.add(*n, n->deviationCents);
                    absSum += std::abs(n->deviationCents);
                }
            const double absMean = absSum / std::max(1, g.count());
            Finding f;
            f.kind = "passage";
            f.loopFromMeasure = a;
            f.loopToMeasure = b;
            f.loopLabel = barRangeLabel(score, a, b);
            f.scope = f.loopLabel;
            f.title = std::string(1, 'B') + f.loopLabel.substr(1) + (a == b ? " needs" : " need") + " the most work";
            const int sh = g.sharp(), fl = g.flat();
            const std::string tendency = sh > 2 * fl ? "mostly sharp" : fl > 2 * sh ? "mostly flat" : "both sharp and flat";
            f.evidence = "Notes there were " + fmtCents(absMean, false) + " off on average (" + tendency + ", " + std::to_string(g.count()) + " notes).";
            f.action = "Loop " + f.loopLabel + " slowly with a drone, then at tempo.";
            f.meanCents = g.mean();
            f.spreadCents = g.spread();
            f.count = g.count();
            f.sharpCount = sh;
            f.flatCount = fl;
            f.notes = g.ids;
            f.importance = std::max(0.0, absMean - 8.0) * std::sqrt(static_cast<double>(g.count()));
            passages.push_back(f);
        }
        std::sort(passages.begin(), passages.end(), [](const Finding& x, const Finding& y) { return x.importance > y.importance; });
        for (size_t i = 0; i < passages.size() && i < 2; ++i) out.push_back(passages[i]);
    }

    // ---- progress across passes ----
    {
        std::map<int, std::map<int, Group>> byMeasurePass;  // measure -> pass -> group
        for (auto* n : judged) {
            Group& g = byMeasurePass[n->measure][n->pass];
            g.add(*n, std::abs(n->deviationCents), 1.0);
        }
        Group first, last;
        int lo = 1 << 30, hi = -1, passes = 0;
        for (auto& [m, perPass] : byMeasurePass) {
            if (perPass.size() < 2) continue;
            const Group& a = perPass.begin()->second;
            const Group& b = perPass.rbegin()->second;
            for (size_t i = 0; i < a.ids.size(); ++i) first.add(notes[static_cast<size_t>(a.ids[i])], a.values[i], 1.0);
            for (size_t i = 0; i < b.ids.size(); ++i) last.add(notes[static_cast<size_t>(b.ids[i])], b.values[i], 1.0);
            lo = std::min(lo, m);
            hi = std::max(hi, m);
            passes = std::max(passes, static_cast<int>(perPass.size()));
        }
        if (first.count() >= 6 && last.count() >= 6 && std::abs(first.mean() - last.mean()) >= 3.0) {
            Finding f;
            f.kind = "progress";
            f.loopFromMeasure = lo;
            f.loopToMeasure = hi;
            f.loopLabel = barRangeLabel(score, lo, hi);
            f.scope = f.loopLabel;
            const bool better = last.mean() < first.mean();
            f.title = std::string("Your last time through ") + f.loopLabel + " was " + (better ? "more" : "less") + " in tune";
            f.evidence = "Across " + std::to_string(passes) + " passes, notes averaged " + fmtCents(last.mean(), false) + " off on the last pass versus " +
                         fmtCents(first.mean(), false) + " on the first.";
            f.action = better ? "The repetition is working; keep the slow loops going." : "Take a break or slow down: accuracy dropped with repetition.";
            f.meanCents = last.mean() - first.mean();
            f.count = last.count();
            f.notes = last.ids;
            f.importance = std::abs(first.mean() - last.mean()) * 0.8;
            out.push_back(f);
        }
    }

    // ---- tuning reference (informational) ----
    {
        const auto& s = report.summary;
        if (std::abs(s.referenceOffsetCents) >= 3.0 && s.notesJudged >= 8) {
            Finding f;
            f.kind = "global-offset";
            f.scope = "reference";
            f.meanCents = s.referenceOffsetCents;
            f.count = s.notesJudged;
            f.title = "You played around A = " + fmtHz(s.estimatedReferenceHz);
            f.evidence = "Your notes centred " + fmtCents(s.referenceOffsetCents) + " from A = " + fmtHz(s.nominalReferenceHz) +
                         ". Notes are judged against each other, so this does not count against you.";
            f.action = std::string("Tune to A = ") + fmtHz(s.nominalReferenceHz) + " if you want to match a piano or ensemble.";
            f.importance = 0.5;
            out.push_back(f);
        }
    }

    std::stable_sort(out.begin(), out.end(), [](const Finding& a, const Finding& b) { return a.importance > b.importance; });
    // Keep the strongest findings, plus every "possibly intended" one (shown separately).
    std::vector<Finding> kept;
    int regular = 0;
    for (auto& f : out) {
        if (f.possiblyExpressive || f.kind == "global-offset") kept.push_back(f);
        else if (regular < o.maxFindings) {
            kept.push_back(f);
            ++regular;
        }
    }
    return kept;
}

}  // namespace practicecore::detail
