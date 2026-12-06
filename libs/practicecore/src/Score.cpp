#include "practicecore/Score.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>

namespace practicecore {

namespace {

int stepBasePc(char step) {
    switch (step) {
        case 'C': return 0;
        case 'D': return 2;
        case 'E': return 4;
        case 'F': return 5;
        case 'G': return 7;
        case 'A': return 9;
        case 'B': return 11;
        default: return 0;
    }
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

int SpelledPitch::midi() const { return 12 * (octave + 1) + stepBasePc(step) + alter; }

std::string SpelledPitch::pitchClassName() const {
    std::string n(1, step);
    for (int i = 0; i < alter; ++i) n += '#';
    for (int i = 0; i < -alter; ++i) n += 'b';
    return n;
}

std::string SpelledPitch::name() const { return pitchClassName() + std::to_string(octave); }

int SpelledPitch::fifths() const {
    static const int base[7] = {3, 5, 0, 2, 4, -1, 1};  // A B C D E F G
    const int idx = step >= 'A' && step <= 'G' ? step - 'A' : 2;
    return base[idx] + 7 * alter;
}

pitchcore::Spelling KeySignature::tonic() const {
    // Major tonic on the chain of fifths is `fifths`; minor tonic is three fifths higher (relative minor).
    const int pos = fifths + (minor ? 3 : 0);
    // Chain position -> spelling. F C G D A E B are positions -1..5 for naturals.
    static const char letters[7] = {'F', 'C', 'G', 'D', 'A', 'E', 'B'};
    const int shifted = pos + 1;  // F = 0
    const int letterIdx = ((shifted % 7) + 7) % 7;
    const int accidental = static_cast<int>(std::floor(shifted / 7.0));
    return {letters[letterIdx], accidental};
}

std::string KeySignature::name() const {
    return tonic().name() + (minor ? " minor" : " major");
}

std::vector<int> ScoreEvent::midiPitches(const Score& s) const {
    std::vector<int> out;
    for (int n : notes) out.push_back(s.notes[static_cast<size_t>(n)].sounding.midi());
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

int Score::defaultPart() const {
    int firstPitched = -1;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].noteCount == 0) continue;
        if (firstPitched < 0) firstPitched = static_cast<int>(i);
        const std::string n = lower(parts[i].name + " " + parts[i].abbreviation);
        if (n.find("violin") != std::string::npos || n.find("violino") != std::string::npos ||
            n.find("vln") != std::string::npos || n.find("vl.") != std::string::npos ||
            n.find("geige") != std::string::npos || n.find("violon") != std::string::npos)
            return static_cast<int>(i);
    }
    return firstPitched < 0 ? 0 : firstPitched;
}

std::vector<ScoreEvent> Score::events(int part) const {
    std::vector<int> idx;
    for (const auto& n : notes)
        if (n.part == part && !n.tieContinuation) idx.push_back(n.index);
    // Grace notes come just before their main note; give each its own slot.
    struct Key {
        double onset;
        int graceOrder;  // grace notes sort before the main onset: -k .. -1, main = 0
    };
    std::map<std::pair<long long, int>, std::vector<int>> groups;
    std::map<long long, int> graceCount;
    auto qkey = [](double q) { return static_cast<long long>(std::llround(q * 960.0)); };
    // Count graces per onset to order them.
    std::map<long long, std::vector<int>> gracesAt;
    for (int i : idx) {
        const auto& n = notes[static_cast<size_t>(i)];
        if (n.grace) gracesAt[qkey(n.onsetQ)].push_back(i);
        else groups[{qkey(n.onsetQ), 0}].push_back(i);
    }
    for (auto& kv : gracesAt) {
        const int k = static_cast<int>(kv.second.size());
        // Grace notes in one voice are sequential; notes sharing a chord flag are already separate entries.
        for (int g = 0; g < k; ++g) groups[{kv.first, -(k - g)}].push_back(kv.second[static_cast<size_t>(g)]);
    }
    std::vector<ScoreEvent> out;
    for (auto& kv : groups) {
        ScoreEvent e;
        e.part = part;
        e.notes = kv.second;
        const auto& first = notes[static_cast<size_t>(e.notes.front())];
        e.onsetQ = first.onsetQ;
        e.measure = first.measure;
        e.grace = kv.first.second < 0;
        double dur = 0.0;
        for (int n : e.notes) dur = std::max(dur, notes[static_cast<size_t>(n)].durationQ);
        e.durationQ = dur;
        out.push_back(std::move(e));
    }
    // Sustained notes (other voices still sounding).
    for (auto& e : out) {
        if (e.grace) continue;
        for (int i : idx) {
            const auto& n = notes[static_cast<size_t>(i)];
            if (n.grace) continue;
            if (n.onsetQ < e.onsetQ - 1e-6 && n.onsetQ + n.durationQ > e.onsetQ + 1e-6) e.sustained.push_back(i);
        }
    }
    for (size_t i = 0; i < out.size(); ++i) out[i].index = static_cast<int>(i);
    return out;
}

std::vector<int> Score::structuralSuccessors(int m) const {
    std::vector<int> s;
    const int n = static_cast<int>(measures.size());
    if (m < 0 || m >= n) return s;
    const auto& f = measures[static_cast<size_t>(m)].flow;
    auto add = [&](int t) {
        if (t >= 0 && t < n && std::find(s.begin(), s.end(), t) == s.end()) s.push_back(t);
    };
    if (m + 1 < n) add(m + 1);
    if (f.repeatEnd) {
        int target = 0;
        for (int k = m; k >= 0; --k) {
            if (measures[static_cast<size_t>(k)].flow.repeatStart) { target = k; break; }
            if (k < m && measures[static_cast<size_t>(k)].flow.repeatEnd &&
                measures[static_cast<size_t>(k)].flow.endingNumbers.empty()) { target = k + 1; break; }
        }
        // Repeats that close an ending go back to the start of the repeated section.
        add(target);
    }
    // Before a volta block: any of its endings may follow.
    if (f.endingNumbers.empty() && m + 1 < n && !measures[static_cast<size_t>(m + 1)].flow.endingNumbers.empty()) {
        for (int k = m + 1; k < n && !measures[static_cast<size_t>(k)].flow.endingNumbers.empty(); ++k)
            if (measures[static_cast<size_t>(k)].flow.endingStart) add(k);
    }
    // The repeat inside ending 1 may also continue to the following ending.
    if (!f.endingNumbers.empty()) {
        for (int k = m + 1; k < n && !measures[static_cast<size_t>(k)].flow.endingNumbers.empty(); ++k)
            if (measures[static_cast<size_t>(k)].flow.endingStart) { add(k); break; }
    }
    if (f.daCapo) add(0);
    if (f.dalSegno) {
        for (int k = 0; k < n; ++k)
            if (measures[static_cast<size_t>(k)].flow.segno) { add(k); break; }
    }
    if (f.toCoda) {
        for (int k = m + 1; k < n; ++k)
            if (measures[static_cast<size_t>(k)].flow.coda) { add(k); break; }
    }
    return s;
}

std::vector<int> Score::unfoldedOrder() const {
    std::vector<int> order;
    const int n = static_cast<int>(measures.size());
    std::vector<int> timesPlayed(static_cast<size_t>(n), 0);
    int pass = 1;
    bool jumped = false;  // after D.C./D.S. repeats are not taken (common convention)
    int i = 0;
    int guard = 0;
    while (i >= 0 && i < n && guard++ < 20 * n + 100) {
        const auto& m = measures[static_cast<size_t>(i)];
        const auto& f = m.flow;
        if (!f.endingNumbers.empty() &&
            std::find(f.endingNumbers.begin(), f.endingNumbers.end(), pass) == f.endingNumbers.end()) {
            // Skip endings for other passes; if no later ending matches we still fall through.
            ++i;
            continue;
        }
        order.push_back(i);
        if (jumped && f.fine) break;
        if (jumped && f.toCoda) {
            int target = -1;
            for (int k = i + 1; k < n; ++k)
                if (measures[static_cast<size_t>(k)].flow.coda) { target = k; break; }
            if (target >= 0) { i = target; continue; }
        }
        if (f.repeatEnd && !jumped) {
            auto& cnt = timesPlayed[static_cast<size_t>(i)];
            if (cnt + 1 < f.repeatTimes) {
                ++cnt;
                ++pass;
                int target = 0;
                for (int k = i; k >= 0; --k) {
                    if (measures[static_cast<size_t>(k)].flow.repeatStart) { target = k; break; }
                    if (k < i && measures[static_cast<size_t>(k)].flow.repeatEnd &&
                        measures[static_cast<size_t>(k)].flow.endingNumbers.empty()) { target = k + 1; break; }
                }
                i = target;
                continue;
            }
            cnt = 0;
            // Leaving a repeat: if we are not inside an ending, the next section starts at pass 1.
            if (f.endingNumbers.empty()) pass = 1;
        }
        if (f.daCapo && !jumped) { jumped = true; pass = 1; i = 0; continue; }
        if (f.dalSegno && !jumped) {
            jumped = true;
            pass = 1;
            int target = 0;
            for (int k = 0; k < n; ++k)
                if (measures[static_cast<size_t>(k)].flow.segno) { target = k; break; }
            i = target;
            continue;
        }
        // Leaving the last ending block resets the pass counter.
        if (!f.endingNumbers.empty() && (i + 1 >= n || measures[static_cast<size_t>(i + 1)].flow.endingNumbers.empty()))
            pass = 1;
        ++i;
    }
    return order;
}

std::string Score::measureLabel(int measure, bool withPage) const {
    if (measure < 0 || measure >= static_cast<int>(measures.size())) return "?";
    const auto& m = measures[static_cast<size_t>(measure)];
    std::string s = "m. " + (m.number.empty() ? std::to_string(m.displayNumber) : m.number);
    if (withPage && hasPageBreaks) s += " (page " + std::to_string(m.page) + ")";
    return s;
}

int Score::measureAt(double q) const {
    if (measures.empty()) return -1;
    auto it = std::upper_bound(measures.begin(), measures.end(), q,
                               [](double v, const Measure& m) { return v < m.startQ; });
    if (it == measures.begin()) return 0;
    return static_cast<int>(std::distance(measures.begin(), it) - 1);
}

}  // namespace practicecore
