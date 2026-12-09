#include "practicecore/Alignment.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace practicecore {

namespace {

enum Code : unsigned char { kStay = 0, kAdvance = 1, kSkip = 2, kStruct = 3, kJump = 4, kFromFree = 5 };

struct Template {
    std::vector<std::pair<int, float>> salience;  // (salience bin, weight)
    std::vector<int> attacked;                    // midi
    std::vector<int> sustained;                   // midi
    std::vector<int> attackedBins;                // salience bin per attacked pitch
    float weightSum = 0.0f;
    bool broken = false;  // 3+ pitches: violinists break (arpeggiate) such chords
};

struct Model {
    int S = 0;
    std::vector<int> templateOf;
    std::vector<Template> templates;
    std::vector<char> measureStart;
    std::vector<std::vector<int>> structPred;  // for measure-start events
    std::vector<char> repeated;                // same sounding set as previous event
    std::vector<char> grace;
    std::vector<double> ioiQ;                  // quarter notes until the next event's onset
};

Model buildModel(const Score& score, const std::vector<ScoreEvent>& events, const Features& f) {
    Model m;
    m.S = static_cast<int>(events.size());
    m.templateOf.resize(static_cast<size_t>(m.S));
    m.measureStart.assign(static_cast<size_t>(m.S), 0);
    m.structPred.resize(static_cast<size_t>(m.S));
    m.repeated.assign(static_cast<size_t>(m.S), 0);
    m.grace.assign(static_cast<size_t>(m.S), 0);
    m.ioiQ.assign(static_cast<size_t>(m.S), 0.0);
    for (int e = 0; e < m.S; ++e) {
        const auto& ev = events[static_cast<size_t>(e)];
        double ioi = ev.durationQ;
        if (e + 1 < m.S) {
            const double d = events[static_cast<size_t>(e + 1)].onsetQ - ev.onsetQ;
            if (d > 0.0) ioi = d;
        }
        m.ioiQ[static_cast<size_t>(e)] = ev.grace ? 0.0 : std::max(0.0, ioi);
    }
    std::map<std::pair<std::vector<int>, std::vector<int>>, int> ids;
    for (int e = 0; e < m.S; ++e) {
        const auto& ev = events[static_cast<size_t>(e)];
        std::vector<int> att, sus;
        for (int n : ev.notes) att.push_back(score.notes[static_cast<size_t>(n)].sounding.midi());
        for (int n : ev.sustained) sus.push_back(score.notes[static_cast<size_t>(n)].sounding.midi());
        std::sort(att.begin(), att.end());
        att.erase(std::unique(att.begin(), att.end()), att.end());
        std::sort(sus.begin(), sus.end());
        sus.erase(std::unique(sus.begin(), sus.end()), sus.end());
        auto key = std::make_pair(att, sus);
        auto it = ids.find(key);
        if (it == ids.end()) {
            Template t;
            t.attacked = att;
            t.sustained = sus;
            auto addBin = [&](int midi, float w) {
                int b = midi - f.minMidi;
                while (b >= f.numPitches) b -= 12;
                while (b < 0) b += 12;
                if (b >= 0 && b < f.numPitches) {
                    t.salience.emplace_back(b, w);
                    t.weightSum += w;
                }
            };
            for (int p : att) {
                addBin(p, 1.0f);
                t.attackedBins.push_back(t.salience.empty() ? 0 : t.salience.back().first);
            }
            for (int p : sus) addBin(p, 0.5f);
            t.broken = att.size() >= 3;
            it = ids.emplace(key, static_cast<int>(m.templates.size())).first;
            m.templates.push_back(std::move(t));
        }
        m.templateOf[static_cast<size_t>(e)] = it->second;
        m.grace[static_cast<size_t>(e)] = ev.grace ? 1 : 0;
        if (e > 0) {
            const auto& prevT = m.templates[static_cast<size_t>(m.templateOf[static_cast<size_t>(e - 1)])];
            m.repeated[static_cast<size_t>(e)] = prevT.attacked == att ? 1 : 0;
        }
    }
    // Measure starts and structural predecessors.
    const int M = static_cast<int>(score.measures.size());
    std::vector<int> firstEvent(static_cast<size_t>(M), -1), lastEvent(static_cast<size_t>(M), -1);
    for (int e = 0; e < m.S; ++e) {
        const int ms = events[static_cast<size_t>(e)].measure;
        if (firstEvent[static_cast<size_t>(ms)] < 0) firstEvent[static_cast<size_t>(ms)] = e;
        lastEvent[static_cast<size_t>(ms)] = e;
    }
    // Event that a jump into measure k lands on: first event at or after it.
    std::vector<int> landing(static_cast<size_t>(M), -1);
    int nextFirst = -1;
    for (int k = M - 1; k >= 0; --k) {
        if (firstEvent[static_cast<size_t>(k)] >= 0) nextFirst = firstEvent[static_cast<size_t>(k)];
        landing[static_cast<size_t>(k)] = nextFirst;
    }
    for (int k = 0; k < M; ++k)
        if (firstEvent[static_cast<size_t>(k)] >= 0) m.measureStart[static_cast<size_t>(firstEvent[static_cast<size_t>(k)])] = 1;
    // Last event at or before the end of measure k (source of a jump that happens after measure k).
    std::vector<int> lastUpTo(static_cast<size_t>(M), -1);
    int lastSeen = -1;
    for (int k = 0; k < M; ++k) {
        if (lastEvent[static_cast<size_t>(k)] >= 0) lastSeen = lastEvent[static_cast<size_t>(k)];
        lastUpTo[static_cast<size_t>(k)] = lastSeen;
    }
    for (int k = 0; k < M; ++k) {
        const int src = lastUpTo[static_cast<size_t>(k)];
        if (src < 0) continue;
        for (int succ : score.structuralSuccessors(k)) {
            const int dst = landing[static_cast<size_t>(succ)];
            if (dst < 0 || dst == src + 1) continue;  // the ordinary advance already covers it
            auto& preds = m.structPred[static_cast<size_t>(dst)];
            if (std::find(preds.begin(), preds.end(), src) == preds.end() && preds.size() < 31) preds.push_back(src);
            m.measureStart[static_cast<size_t>(dst)] = 1;
        }
    }
    return m;
}

float matchAt(const Template& t, const Features& f, int frame, const AlignOptions& o) {
    const float* sal = f.salienceAt(frame);
    float ms = 0.0f;
    if (t.weightSum > 0.0f) {
        for (const auto& [b, w] : t.salience) ms += w * sal[b];
        ms /= t.weightSum;
    }
    const float v = f.voiced[static_cast<size_t>(frame)];
    const float c = f.f0Cents[static_cast<size_t>(frame)];
    const bool hasF0 = v > 0.2f && c == c;
    const float sigma = static_cast<float>(o.f0SigmaSemitones);
    const float a = hasF0 ? static_cast<float>(o.f0Weight) * v : 0.0f;
    auto f0Match = [&](float d) { return std::exp(-0.5f * (d / sigma) * (d / sigma)); };
    // Distance (semitones) from a tracked pitch to the nearest note of the template.
    auto distance = [&](float cents) {
        const float semis = cents / 100.0f;
        float d = 99.0f;
        for (int p : t.attacked) {
            const float dd = std::abs(semis - static_cast<float>(p));
            d = std::min({d, dd, std::abs(dd - 12.0f) + 0.35f});
        }
        for (int p : t.sustained) {
            const float dd = std::abs(semis - static_cast<float>(p));
            d = std::min(d, dd + 0.3f);
        }
        return d;
    };
    // A double stop only supports the template if the template has both of its notes (so open-string
    // tuning fifths do not match a single written note).
    const float c2 = hasF0 && !f.secondCents.empty() ? f.secondCents[static_cast<size_t>(frame)] : NAN;
    const float second = c2 == c2 ? f0Match(distance(c2)) : 1.0f;
    float m = ms;
    if (hasF0) m = a * f0Match(distance(c)) * second + (1.0f - a) * ms;
    if (t.broken) {
        // A broken chord sounds one or two of its notes at a time: score the best single note.
        float best = 0.0f;
        for (size_t i = 0; i < t.attacked.size(); ++i) {
            const float sp = sal[t.attackedBins[i]];
            float mi = sp;
            if (hasF0) {
                const float dd = std::abs(c / 100.0f - static_cast<float>(t.attacked[i]));
                mi = a * f0Match(std::min(dd, std::abs(dd - 12.0f) + 0.35f)) * second + (1.0f - a) * sp;
            }
            best = std::max(best, mi);
        }
        m = std::max(m, 0.95f * best);
    }
    return m;
}

}  // namespace

Alignment alignToScore(const Score& score, const std::vector<ScoreEvent>& events, const Features& f, const AlignOptions& o,
                       const pitchcore::ProgressCallback& progress) {
    Alignment out;
    const int T = f.numFrames;
    out.framePath.assign(static_cast<size_t>(std::max(0, T)), -1);
    out.measureConfidence.assign(score.measures.size(), -1.0f);
    if (events.empty() || T <= 0) return out;

    const Model m = buildModel(score, events, f);
    const int S = m.S;
    const int G = S;  // free-playing state index
    const double negInf = -std::numeric_limits<double>::infinity();
    const int breakFrames = std::max(1, static_cast<int>(o.breakSeconds * f.sampleRate / f.hop));

    // Break flags: the previous `breakFrames` frames were silent.
    std::vector<char> afterBreak(static_cast<size_t>(T), 0);
    {
        int silentRun = 0;
        for (int t = 0; t < T; ++t) {
            afterBreak[static_cast<size_t>(t)] = silentRun >= breakFrames ? 1 : 0;
            silentRun = f.gate[static_cast<size_t>(t)] < 0.3f ? silentRun + 1 : 0;
        }
    }
    const int nt = static_cast<int>(m.templates.size());
    std::vector<double> obsT(static_cast<size_t>(nt));
    auto computeObs = [&](int t) {
        const double g = f.gate[static_cast<size_t>(t)] * o.observationScale;
        double bestMatch = 0.0;
        for (int k = 0; k < nt; ++k) {
            const double mk = matchAt(m.templates[static_cast<size_t>(k)], f, t, o);
            bestMatch = std::max(bestMatch, mk);
            obsT[static_cast<size_t>(k)] = g * (mk - o.matchThreshold);
        }
        // Free playing is a filler model: it explains any pitched sound almost as well as the best
        // score position, so it wins over stretches that don't follow the score in order.
        return g * (std::max(o.garbageMatch, o.garbageRelative * bestMatch) - o.matchThreshold);
    };
    auto advCost = [&](int t, int e) {
        if (m.grace[static_cast<size_t>(e)]) return 0.2;
        const double on = f.onset[static_cast<size_t>(t)];
        double c = o.advanceCost - o.onsetBonus * on;
        if (m.repeated[static_cast<size_t>(e)]) c += o.repeatedNoteCost * (1.0 - on);
        return c;
    };

    // Path-carried duration state (approximate explicit-duration Viterbi): frames spent in the
    // current event, the local tempo in frames per quarter (0 = not known yet) and how many events
    // the tempo estimate is based on.
    struct State {
        std::vector<double> score;
        std::vector<float> dur;
        std::vector<float> tempo;
        std::vector<unsigned char> count;
        void resize(int n) {
            score.assign(static_cast<size_t>(n), 0.0);
            dur.assign(static_cast<size_t>(n), 0.0f);
            tempo.assign(static_cast<size_t>(n), 0.0f);
            count.assign(static_cast<size_t>(n), 0);
        }
    };
    State prevS, curS;
    prevS.resize(S + 1);
    curS.resize(S + 1);
    std::vector<double>& prev = prevS.score;
    std::vector<int> bestPrev(static_cast<size_t>(T), 0);
    std::vector<unsigned char> freeFromBest(static_cast<size_t>(T), 0);
    const int B = std::max(16, o.blockFrames);
    const int numBlocks = (T - 1) / B + 1;
    std::vector<State> snapshots(static_cast<size_t>(numBlocks));
    const float minTempo = static_cast<float>(0.2 * f.sampleRate / f.hop);   // 300 qpm
    const float maxTempo = static_cast<float>(3.0 * f.sampleRate / f.hop);   // 20 qpm
    // Cost of leaving an event after `dur` frames when `ioi` quarters were expected at `tempo`.
    auto durationPenalty = [&](float dur, float tempo, double ioi) {
        if (o.durationWeight <= 0.0 || tempo <= 0.0f || ioi <= 0.0) return 0.0;
        const double expected = tempo * ioi;
        const double l = std::log((dur + 2.0) / (expected + 2.0));
        const double w = l > 0.0 ? 0.5 : 1.0;  // lengthening (rubato, pauses) is more common than rushing
        return o.durationWeight * std::min(o.durationPenaltyCap, w * l * l);
    };
    auto nextTempo = [&](float dur, float tempo, unsigned char count, double ioi) {
        if (ioi <= 0.0) return tempo;
        const float observed = std::clamp(static_cast<float>(dur / ioi), minTempo, maxTempo);
        if (tempo <= 0.0f || count == 0) return observed;
        const double a = std::max(o.tempoAdapt, 1.0 / (count + 1.0));
        return static_cast<float>(std::exp((1.0 - a) * std::log(tempo) + a * std::log(observed)));
    };

    // One frame of the recursion. When `codes` is non-null the transition codes are recorded.
    auto step = [&](int t, unsigned char* codes) {
        const auto& P = prevS;
        auto& C = curS;
        double best = negInf;
        int bestIdx = 0;
        for (int e = 0; e < S; ++e)
            if (P.score[static_cast<size_t>(e)] > best) { best = P.score[static_cast<size_t>(e)]; bestIdx = e; }
        bestPrev[static_cast<size_t>(t - 1)] = bestIdx;
        const double obsG = computeObs(t);
        const bool brk = afterBreak[static_cast<size_t>(t)] != 0;
        const double jumpBase = best - (brk ? o.restartAfterBreakCost : o.restartCost);
        // Leaving free playing is a restart too (cheap only after a pause), so a short detour
        // through free playing is never a cheaper way to jump than a restart.
        const double freeBase = P.score[static_cast<size_t>(G)] - (brk ? o.restartAfterBreakCost : o.restartCost);
        const double freeToStart = P.score[static_cast<size_t>(G)] - (brk ? o.fromGarbageCost : o.restartCost);
        const float bestTempo = P.tempo[static_cast<size_t>(bestIdx)];
        for (int e = 0; e < S; ++e) {
            const size_t ue = static_cast<size_t>(e);
            double v = P.score[ue];
            unsigned char code = kStay;
            int from = e;
            const double adv = advCost(t, e);
            if (e >= 1) {
                const size_t up = ue - 1;
                const double c = P.score[up] - adv - durationPenalty(P.dur[up], P.tempo[up], m.ioiQ[up]);
                if (c > v) { v = c; code = kAdvance; from = e - 1; }
            }
            if (e >= 2) {
                const size_t up = ue - 2;
                const double skip = m.grace[ue - 1] ? 0.5 : o.skipCost;
                const double c = P.score[up] - skip - adv -
                                 durationPenalty(P.dur[up], P.tempo[up], m.ioiQ[up] + m.ioiQ[ue - 1]);
                if (c > v) { v = c; code = kSkip; from = e - 2; }
            }
            const auto& preds = m.structPred[ue];
            for (size_t k = 0; k < preds.size(); ++k) {
                const size_t up = static_cast<size_t>(preds[k]);
                // A repeat or D.C. needs the passage before it to have been played: right after a
                // (re)start it is just a disguised restart.
                const double settle = P.count[up] < 8 ? o.restartCost : 0.0;
                const double c = P.score[up] - o.structuralJumpCost - settle - adv -
                                 durationPenalty(P.dur[up], P.tempo[up], m.ioiQ[up]);
                if (c > v) { v = c; code = static_cast<unsigned char>(kStruct | (k << 3)); from = preds[k]; }
            }
            const double extra = m.measureStart[ue] ? 0.0 : o.midMeasureExtraCost;
            if (jumpBase - extra > v) { v = jumpBase - extra; code = kJump; from = -1; }
            const double fromFree = e == 0 ? freeToStart : freeBase - extra;  // from the top is the usual case
            if (fromFree > v) { v = fromFree; code = kFromFree; from = -2; }
            C.score[ue] = v + obsT[static_cast<size_t>(m.templateOf[ue])];
            if (code == kStay) {
                C.dur[ue] = P.dur[ue] + 1.0f;
                C.tempo[ue] = P.tempo[ue];
                C.count[ue] = P.count[ue];
            } else if (from >= 0) {
                const size_t up = static_cast<size_t>(from);
                const double ioi = (code & 7) == kSkip ? m.ioiQ[up] + m.ioiQ[up + 1] : m.ioiQ[up];
                C.dur[ue] = 1.0f;
                C.tempo[ue] = nextTempo(P.dur[up], P.tempo[up], P.count[up], ioi);
                C.count[ue] = static_cast<unsigned char>(std::min(20, P.count[up] + (ioi > 0.0 ? 1 : 0)));
            } else {
                // Restart: the player probably keeps a similar tempo, but let it re-adapt quickly.
                C.dur[ue] = 1.0f;
                C.tempo[ue] = from == -1 ? bestTempo : 0.0f;
                C.count[ue] = from == -1 && bestTempo > 0.0f ? 1 : 0;
            }
            if (codes) codes[e] = code;
        }
        const double stayG = P.score[static_cast<size_t>(G)];
        const double toG = best - o.toGarbageCost;
        freeFromBest[static_cast<size_t>(t)] = toG > stayG ? 1 : 0;
        C.score[static_cast<size_t>(G)] = std::max(stayG, toG) + obsG;
        std::swap(prevS, curS);
    };

    // Frame 0.
    {
        const double obsG = computeObs(0);
        for (int e = 0; e < S; ++e) {
            double start = e == 0 ? 0.0 : o.restartAfterBreakCost;
            if (e > 0 && !m.measureStart[static_cast<size_t>(e)]) start += o.midMeasureExtraCost;
            prevS.score[static_cast<size_t>(e)] = obsT[static_cast<size_t>(m.templateOf[static_cast<size_t>(e)])] - start;
            prevS.dur[static_cast<size_t>(e)] = 1.0f;
        }
        prevS.score[static_cast<size_t>(G)] = obsG - 1.0;
    }
    snapshots[0] = prevS;
    for (int t = 1; t < T; ++t) {
        step(t, nullptr);
        if (t % B == 0) snapshots[static_cast<size_t>(t / B)] = prevS;
        if ((t & 511) == 0 && progress && !progress(0.5 * t / T)) throw pitchcore::Cancelled{};
    }
    {
        double best = negInf;
        int bestIdx = 0;
        for (int e = 0; e < S; ++e)
            if (prev[static_cast<size_t>(e)] > best) { best = prev[static_cast<size_t>(e)]; bestIdx = e; }
        bestPrev[static_cast<size_t>(T - 1)] = bestIdx;
    }
    // Final state.
    int state = G;
    {
        double best = prev[static_cast<size_t>(G)];
        for (int e = 0; e < S; ++e)
            if (prev[static_cast<size_t>(e)] > best) { best = prev[static_cast<size_t>(e)]; state = e; }
    }
    std::vector<int> path(static_cast<size_t>(T), G);
    std::vector<unsigned char> arrival(static_cast<size_t>(T), kStay);  // how path[t] was reached from path[t-1]
    path[static_cast<size_t>(T - 1)] = state;
    std::vector<unsigned char> codes;
    for (int b = numBlocks - 1; b >= 0; --b) {
        const int t0 = b * B;
        const int t1 = std::min(T - 1, (b + 1) * B);
        if (t1 <= t0) continue;
        codes.assign(static_cast<size_t>(t1 - t0) * static_cast<size_t>(S), 0);
        prevS = snapshots[static_cast<size_t>(b)];
        for (int t = t0 + 1; t <= t1; ++t) step(t, codes.data() + static_cast<size_t>(t - t0 - 1) * S);
        for (int t = t1; t > t0; --t) {
            const int s = path[static_cast<size_t>(t)];
            int p;
            unsigned char how;
            if (s == G) {
                if (freeFromBest[static_cast<size_t>(t)]) { p = bestPrev[static_cast<size_t>(t - 1)]; how = kJump; }
                else { p = G; how = kStay; }
            } else {
                const unsigned char c = codes[static_cast<size_t>(t - t0 - 1) * S + static_cast<size_t>(s)];
                how = c & 7;
                switch (how) {
                    case kStay: p = s; break;
                    case kAdvance: p = s - 1; break;
                    case kSkip: p = s - 2; break;
                    case kStruct: p = m.structPred[static_cast<size_t>(s)][static_cast<size_t>(c >> 3)]; break;
                    case kJump: p = bestPrev[static_cast<size_t>(t - 1)]; break;
                    default: p = G; break;
                }
            }
            arrival[static_cast<size_t>(t)] = how;
            path[static_cast<size_t>(t - 1)] = p;
        }
        if (progress && !progress(0.5 + 0.5 * (numBlocks - b) / numBlocks)) throw pitchcore::Cancelled{};
    }

    // ---- path -> visits and passes ----
    for (int t = 0; t < T; ++t) out.framePath[static_cast<size_t>(t)] = path[static_cast<size_t>(t)] == G ? -1 : path[static_cast<size_t>(t)];
    int t = 0;
    int pass = -1;
    bool inFree = false;
    while (t < T) {
        const int s = path[static_cast<size_t>(t)];
        int e = t + 1;
        while (e < T && path[static_cast<size_t>(e)] == s && arrival[static_cast<size_t>(e)] == kStay) ++e;
        if (s == G) {
            int sounding = 0;
            for (int k = t; k < e; ++k) sounding += f.gate[static_cast<size_t>(k)] > 0.3f ? 1 : 0;
            if (sounding * f.hop > 0.3 * f.sampleRate) out.freePlaying.push_back({t, e});
            inFree = true;
            t = e;
            continue;
        }
        const unsigned char how = t == 0 ? static_cast<unsigned char>(kJump) : arrival[static_cast<size_t>(t)];
        // A structural jump forward (to a second ending, a coda) continues the pass; one backward
        // (a repeat, D.C., D.S.) starts a new one, like a restart does.
        const int prevEvent = t > 0 ? path[static_cast<size_t>(t - 1)] : -1;
        const bool backward = how == kStruct && prevEvent >= 0 && prevEvent < G && s <= prevEvent;
        const bool newPass = pass < 0 || inFree || how == kJump || backward || how == kFromFree;
        if (newPass) {
            AlignmentPass p;
            if (pass < 0 && !inFree) p.entry = AlignmentPass::Entry::Start;
            else if (inFree || how == kFromFree) p.entry = AlignmentPass::Entry::AfterFreePlaying;
            else if (how == kStruct) p.entry = AlignmentPass::Entry::Repeat;
            else p.entry = AlignmentPass::Entry::Restart;
            p.firstVisit = static_cast<int>(out.visits.size());
            p.startFrame = t;
            p.firstMeasure = events[static_cast<size_t>(s)].measure;
            out.passes.push_back(p);
            ++pass;
        }
        inFree = false;
        if (how == kSkip) {
            AlignedEvent miss;
            miss.event = s - 1;
            miss.pass = pass;
            miss.startFrame = miss.endFrame = miss.soundingEndFrame = t;
            miss.missed = true;
            out.visits.push_back(miss);
        }
        AlignedEvent v;
        v.event = s;
        v.pass = pass;
        v.startFrame = t;
        v.endFrame = e;
        int se = e;
        while (se > t + 1 && f.gate[static_cast<size_t>(se - 1)] < 0.15f) --se;
        v.soundingEndFrame = se;
        const auto& tpl = m.templates[static_cast<size_t>(m.templateOf[static_cast<size_t>(s)])];
        double sum = 0;
        int cnt = 0;
        for (int k = t; k < se; ++k) {
            if (f.gate[static_cast<size_t>(k)] < 0.15f) continue;
            sum += matchAt(tpl, f, k, o);
            ++cnt;
        }
        v.match = cnt ? static_cast<float>(sum / cnt) : 0.0f;
        const double frames = cnt;
        v.confidence = static_cast<float>(std::clamp((v.match - 0.35) / 0.45, 0.0, 1.0) * std::min(1.0, frames / 3.0));
        out.visits.push_back(v);
        auto& cp = out.passes.back();
        cp.lastVisit = static_cast<int>(out.visits.size()) - 1;
        cp.endFrame = e;
        cp.lastMeasure = events[static_cast<size_t>(s)].measure;
        t = e;
    }

    // ---- per-measure confidence and coverage ----
    std::vector<double> confSum(score.measures.size(), 0.0);
    std::vector<int> confCnt(score.measures.size(), 0);
    std::vector<char> played(static_cast<size_t>(S), 0);
    for (const auto& v : out.visits) {
        const int ms = events[static_cast<size_t>(v.event)].measure;
        confSum[static_cast<size_t>(ms)] += v.missed ? 0.0 : v.confidence;
        confCnt[static_cast<size_t>(ms)] += 1;
        if (!v.missed) played[static_cast<size_t>(v.event)] = 1;
    }
    for (size_t k = 0; k < score.measures.size(); ++k)
        if (confCnt[k] > 0) out.measureConfidence[k] = static_cast<float>(confSum[k] / confCnt[k]);
    int playedCount = 0, total = 0;
    for (int e = 0; e < S; ++e) {
        if (m.grace[static_cast<size_t>(e)]) continue;
        ++total;
        playedCount += played[static_cast<size_t>(e)];
    }
    out.scoreCoverage = total ? static_cast<double>(playedCount) / total : 0.0;
    return out;
}

}  // namespace practicecore
