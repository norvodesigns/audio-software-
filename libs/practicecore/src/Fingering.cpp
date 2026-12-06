// Violin fingering estimate by dynamic programming over (string, hand position) states.
#include <algorithm>
#include <cmath>
#include <limits>

#include "practicecore/Practice.h"

namespace practicecore {

namespace {

constexpr int kStrings = 4;              // 0 = G, 1 = D, 2 = A, 3 = E
constexpr int kOpen[kStrings] = {55, 62, 69, 76};
constexpr int kMaxHand = 17;             // semitones of the first finger above the open string
constexpr double kInf = std::numeric_limits<double>::infinity();

int positionOf(int hand) {
    static const int table[] = {1, 1, 1, 2, 2, 3, 3, 4, 5, 5, 6, 6, 7};
    if (hand <= 12) return table[std::max(0, hand)];
    return 7 + (hand - 11) / 2;
}

// Finger that plays `offset` semitones above the open string with the first finger at `hand`.
// Returns -1 if out of reach; `extra` receives an extension cost.
int fingerFor(int offset, int hand, double& extra) {
    extra = 0.0;
    if (offset == 0) return 0;
    const int d = offset - hand;
    if (d == 0) return 1;
    if (d == 1 || d == 2) return 2;
    if (d == 3 || d == 4) return 3;
    if (d == 5) return 4;
    if (d == 6) { extra = 1.0; return 4; }
    if (d == -1) { extra = 1.0; return 1; }
    return -1;
}

struct Cand {
    int string = 0;   // lowest string used
    int hand = 1;
    double cost = 0;
    std::vector<int> fingers;  // per note (sorted low to high)
    bool anyStopped = false;
};

}  // namespace

std::vector<FingeringGuess> estimateFingering(const Score& score, int part) {
    std::vector<FingeringGuess> out(score.notes.size());
    const auto events = score.events(part);
    if (events.empty()) return out;

    // Candidate states per event.
    std::vector<std::vector<Cand>> cands(events.size());
    std::vector<std::vector<int>> eventNotes(events.size());  // sorted by pitch
    for (size_t e = 0; e < events.size(); ++e) {
        auto notes = events[e].notes;
        std::sort(notes.begin(), notes.end(), [&](int a, int b) {
            return score.notes[static_cast<size_t>(a)].sounding.midi() < score.notes[static_cast<size_t>(b)].sounding.midi();
        });
        if (notes.size() > 4) notes.erase(notes.begin(), notes.end() - 4);
        eventNotes[e] = notes;
        const int k = static_cast<int>(notes.size());
        for (int s0 = 0; s0 + k <= kStrings; ++s0)
            for (int hand = 1; hand <= kMaxHand; ++hand) {
                Cand c;
                c.string = s0;
                c.hand = hand;
                bool ok = true;
                std::vector<int> used;
                for (int i = 0; i < k && ok; ++i) {
                    const auto& n = score.notes[static_cast<size_t>(notes[static_cast<size_t>(i)])];
                    const int s = s0 + i;
                    const int offset = n.sounding.midi() - kOpen[s];
                    if (offset < 0 || offset > kMaxHand + 6) { ok = false; break; }
                    double extra;
                    const int f = fingerFor(offset, hand, extra);
                    if (f < 0) { ok = false; break; }
                    if (f > 0 && std::find(used.begin(), used.end(), f) != used.end()) {
                        // Same finger across two strings: only a stopped fifth (flat finger) is allowed.
                        if (k > 1 && i > 0 && n.sounding.midi() - score.notes[static_cast<size_t>(notes[static_cast<size_t>(i - 1)])].sounding.midi() == 7)
                            extra += 0.8;
                        else { ok = false; break; }
                    }
                    if (f > 0) used.push_back(f), c.anyStopped = true;
                    c.fingers.push_back(f);
                    c.cost += extra;
                    c.cost += f == 0 ? 0.25 : 0.0;
                    // Score hints.
                    if (n.finger >= 0 && n.finger != f) c.cost += 8.0;
                    if (n.string > 0 && 4 - n.string != s) c.cost += 8.0;
                }
                if (!ok) continue;
                // Higher positions cost more, more so on the lower strings.
                if (c.anyStopped) {
                    c.cost += 0.09 * std::pow(std::max(0, hand - 2), 1.25);
                    if (s0 <= 1) c.cost += 0.04 * std::max(0, hand - 4);
                } else {
                    c.cost += 0.02 * std::max(0, hand - 2);
                }
                cands[e].push_back(std::move(c));
            }
        if (cands[e].empty()) {
            // Out of range (e.g. octave error in the file): give it a neutral state.
            Cand c;
            c.string = std::clamp(kStrings - k, 0, kStrings - 1);
            c.hand = 1;
            c.fingers.assign(static_cast<size_t>(k), -1);
            c.cost = 0;
            cands[e].push_back(c);
        }
    }

    // DP.
    std::vector<std::vector<double>> acc(events.size());
    std::vector<std::vector<int>> back(events.size());
    for (size_t e = 0; e < events.size(); ++e) {
        acc[e].assign(cands[e].size(), kInf);
        back[e].assign(cands[e].size(), -1);
        if (e == 0) {
            for (size_t i = 0; i < cands[e].size(); ++i) acc[e][i] = cands[e][i].cost;
            continue;
        }
        const double gapQ = events[e].onsetQ - (events[e - 1].onsetQ + events[e - 1].durationQ);
        const bool freeShift = gapQ >= 0.5 || events[e - 1].grace;
        for (size_t i = 0; i < cands[e].size(); ++i) {
            const Cand& c = cands[e][i];
            for (size_t j = 0; j < cands[e - 1].size(); ++j) {
                if (acc[e - 1][j] == kInf) continue;
                const Cand& p = cands[e - 1][j];
                double t = 0;
                const int dh = std::abs(c.hand - p.hand);
                if (dh > 0) {
                    double sc = 2.5 + 0.15 * dh;
                    const bool prevOpen = !p.anyStopped;
                    const bool curOpen = !c.anyStopped;
                    if (freeShift || prevOpen) sc *= 0.4;
                    if (curOpen) sc *= 0.2;  // hand can move while an open string sounds
                    t += sc;
                }
                const int ds = std::abs(c.string - p.string);
                t += 0.4 * ds + (ds >= 2 ? 0.8 : 0.0);
                const double v = acc[e - 1][j] + t + c.cost;
                if (v < acc[e][i]) {
                    acc[e][i] = v;
                    back[e][i] = static_cast<int>(j);
                }
            }
        }
    }
    std::vector<int> choice(events.size(), 0);
    {
        size_t last = events.size() - 1;
        double best = kInf;
        for (size_t i = 0; i < acc[last].size(); ++i)
            if (acc[last][i] < best) { best = acc[last][i]; choice[last] = static_cast<int>(i); }
        for (size_t e = last; e > 0; --e) choice[e - 1] = std::max(0, back[e][static_cast<size_t>(choice[e])]);
    }
    int prevHand = -1, prevString = -1;
    bool prevStopped = false;
    for (size_t e = 0; e < events.size(); ++e) {
        const Cand& c = cands[e][static_cast<size_t>(choice[e])];
        const auto& notes = eventNotes[e];
        for (size_t i = 0; i < notes.size(); ++i) {
            auto& g = out[static_cast<size_t>(notes[i])];
            const int s = c.string + static_cast<int>(i);
            const int f = i < c.fingers.size() ? c.fingers[i] : -1;
            g.string = 4 - s;
            g.finger = f;
            g.position = f > 0 ? positionOf(c.hand) : 0;
            const auto& n = score.notes[static_cast<size_t>(notes[i])];
            g.fromScore = n.finger >= 0 || n.string > 0;
            if (prevHand >= 0 && f > 0 && c.hand != prevHand && prevStopped) {
                g.shift = true;
                g.shiftSemitones = c.hand - prevHand;
            } else if (prevHand >= 0 && f > 0 && c.hand != prevHand) {
                g.shift = true;  // shift during/after an open string still lands the hand
                g.shiftSemitones = c.hand - prevHand;
            }
            if (prevString >= 0 && i + 1 == notes.size() && s != prevString) g.stringCrossing = true;
        }
        if (c.anyStopped) {
            prevHand = c.hand;
            prevStopped = true;
        } else {
            prevStopped = false;
        }
        prevString = c.string + static_cast<int>(notes.size()) - 1;
    }
    // Tied continuations inherit the guess of the note they continue.
    for (size_t i = 0; i < score.notes.size(); ++i) {
        const auto& n = score.notes[i];
        if (n.part != part || !n.tieContinuation) continue;
        for (size_t j = i; j-- > 0;) {
            const auto& m = score.notes[j];
            if (m.part == part && !m.tieContinuation && m.sounding.midi() == n.sounding.midi() && m.onsetQ < n.onsetQ) {
                out[i] = out[j];
                out[i].shift = false;
                out[i].stringCrossing = false;
                break;
            }
        }
    }
    return out;
}

}  // namespace practicecore
