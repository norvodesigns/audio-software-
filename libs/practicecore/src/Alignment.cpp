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
    float weightSum = 0.0f;
};

struct Model {
    int S = 0;
    std::vector<int> templateOf;
    std::vector<Template> templates;
    std::vector<char> measureStart;
    std::vector<std::vector<int>> structPred;  // for measure-start events
    std::vector<char> repeated;                // same sounding set as previous event
    std::vector<char> grace;
};

Model buildModel(const Score& score, const std::vector<ScoreEvent>& events, const Features& f) {
    Model m;
    m.S = static_cast<int>(events.size());
    m.templateOf.resize(static_cast<size_t>(m.S));
    m.measureStart.assign(static_cast<size_t>(m.S), 0);
    m.structPred.resize(static_cast<size_t>(m.S));
    m.repeated.assign(static_cast<size_t>(m.S), 0);
    m.grace.assign(static_cast<size_t>(m.S), 0);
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
            for (int p : att) addBin(p, 1.0f);
            for (int p : sus) addBin(p, 0.5f);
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
    if (v > 0.2f && c == c) {
        const float semis = c / 100.0f;
        float d = 99.0f;
        for (int p : t.attacked) {
            const float dd = std::abs(semis - static_cast<float>(p));
            d = std::min({d, dd, std::abs(dd - 12.0f) + 0.35f});
        }
        for (int p : t.sustained) {
            const float dd = std::abs(semis - static_cast<float>(p));
            d = std::min(d, dd + 0.3f);
        }
        const float sigma = static_cast<float>(o.f0SigmaSemitones);
        const float mf = std::exp(-0.5f * (d / sigma) * (d / sigma));
        const float a = static_cast<float>(o.f0Weight) * v;
        return a * mf + (1.0f - a) * ms;
    }
    return ms;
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
        for (int k = 0; k < nt; ++k)
            obsT[static_cast<size_t>(k)] = g * (matchAt(m.templates[static_cast<size_t>(k)], f, t, o) - o.matchThreshold);
        return g * (o.garbageMatch - o.matchThreshold);
    };
    auto advCost = [&](int t, int e) {
        if (m.grace[static_cast<size_t>(e)]) return 0.2;
        const double on = f.onset[static_cast<size_t>(t)];
        double c = o.advanceCost - o.onsetBonus * on;
        if (m.repeated[static_cast<size_t>(e)]) c += o.repeatedNoteCost * (1.0 - on);
        return c;
    };

    std::vector<double> prev(static_cast<size_t>(S + 1)), cur(static_cast<size_t>(S + 1));
    std::vector<int> bestPrev(static_cast<size_t>(T), 0);
    std::vector<unsigned char> freeFromBest(static_cast<size_t>(T), 0);
    const int B = std::max(16, o.blockFrames);
    const int numBlocks = (T - 1) / B + 1;
    std::vector<std::vector<double>> snapshots(static_cast<size_t>(numBlocks));

    // One frame of the recursion. When `codes` is non-null the transition codes are recorded.
    auto step = [&](int t, unsigned char* codes) {
        double best = negInf;
        int bestIdx = 0;
        for (int e = 0; e < S; ++e)
            if (prev[static_cast<size_t>(e)] > best) { best = prev[static_cast<size_t>(e)]; bestIdx = e; }
        bestPrev[static_cast<size_t>(t - 1)] = bestIdx;
        const double obsG = computeObs(t);
        const double jumpBase = best - (afterBreak[static_cast<size_t>(t)] ? o.restartAfterBreakCost : o.restartCost);
        const double freeBase = prev[static_cast<size_t>(G)] - o.fromGarbageCost;
        for (int e = 0; e < S; ++e) {
            double v = prev[static_cast<size_t>(e)];
            unsigned char code = kStay;
            const double adv = advCost(t, e);
            if (e >= 1) {
                const double c = prev[static_cast<size_t>(e - 1)] - adv;
                if (c > v) { v = c; code = kAdvance; }
            }
            if (e >= 2) {
                const double skip = m.grace[static_cast<size_t>(e - 1)] ? 0.5 : o.skipCost;
                const double c = prev[static_cast<size_t>(e - 2)] - skip - adv;
                if (c > v) { v = c; code = kSkip; }
            }
            const auto& preds = m.structPred[static_cast<size_t>(e)];
            for (size_t k = 0; k < preds.size(); ++k) {
                const double c = prev[static_cast<size_t>(preds[k])] - o.structuralJumpCost - adv;
                if (c > v) { v = c; code = static_cast<unsigned char>(kStruct | (k << 3)); }
            }
            const double extra = m.measureStart[static_cast<size_t>(e)] ? 0.0 : o.midMeasureExtraCost;
            if (jumpBase - extra > v) { v = jumpBase - extra; code = kJump; }
            if (freeBase - extra > v) { v = freeBase - extra; code = kFromFree; }
            cur[static_cast<size_t>(e)] = v + obsT[static_cast<size_t>(m.templateOf[static_cast<size_t>(e)])];
            if (codes) codes[e] = code;
        }
        const double stayG = prev[static_cast<size_t>(G)];
        const double toG = best - o.toGarbageCost;
        freeFromBest[static_cast<size_t>(t)] = toG > stayG ? 1 : 0;
        cur[static_cast<size_t>(G)] = std::max(stayG, toG) + obsG;
        std::swap(prev, cur);
    };

    // Frame 0.
    {
        const double obsG = computeObs(0);
        for (int e = 0; e < S; ++e) {
            double start = e == 0 ? 0.0 : 0.5 * o.restartAfterBreakCost;
            if (e > 0 && !m.measureStart[static_cast<size_t>(e)]) start += o.midMeasureExtraCost;
            prev[static_cast<size_t>(e)] = obsT[static_cast<size_t>(m.templateOf[static_cast<size_t>(e)])] - start;
        }
        prev[static_cast<size_t>(G)] = obsG - 1.0;
    }
    snapshots[0] = prev;
    for (int t = 1; t < T; ++t) {
        step(t, nullptr);
        if (t % B == 0) snapshots[static_cast<size_t>(t / B)] = prev;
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
        prev = snapshots[static_cast<size_t>(b)];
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
        const bool newPass = pass < 0 || inFree || how == kJump || how == kStruct || how == kFromFree;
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
