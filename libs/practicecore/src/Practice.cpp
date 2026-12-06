#include "practicecore/Practice.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>

#include "ChordPitch.h"
#include "Findings.h"

namespace practicecore {

namespace {

constexpr int kOpenStrings[4] = {55, 62, 69, 76};

pitchcore::ProgressCallback subRange(const pitchcore::ProgressCallback& p, double a, double b) {
    if (!p) return {};
    return [p, a, b](double f) { return p(a + (b - a) * std::clamp(f, 0.0, 1.0)); };
}

void check(const pitchcore::ProgressCallback& p, double f) {
    if (p && !p(f)) throw pitchcore::Cancelled{};
}

// Major or minor for a key signature region, decided from the written notes when the file did not
// say (MusicXML <mode> is often missing).
pitchcore::KeyContext keyFor(const KeySignature& ks, const std::vector<int>& midis, const std::vector<double>& weights) {
    KeySignature major = ks, minor = ks;
    major.minor = false;
    minor.minor = true;
    if (ks.minor) return {ks.tonic(), true};
    std::array<double, 12> hist{};
    for (size_t i = 0; i < midis.size(); ++i) hist[static_cast<size_t>(((midis[i] % 12) + 12) % 12)] += weights[i];
    static const double kkMaj[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
    static const double kkMin[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
    auto corr = [&](const double* prof, int tonic) {
        double mh = 0, mp = 0;
        for (int i = 0; i < 12; ++i) { mh += hist[static_cast<size_t>(i)]; mp += prof[i]; }
        mh /= 12;
        mp /= 12;
        double sxy = 0, sxx = 0, syy = 0;
        for (int i = 0; i < 12; ++i) {
            const double x = hist[static_cast<size_t>((i + tonic) % 12)] - mh, y = prof[i] - mp;
            sxy += x * y;
            sxx += x * x;
            syy += y * y;
        }
        return sxx > 0 ? sxy / std::sqrt(sxx * syy) : 0.0;
    };
    const int majPc = major.tonic().pitchClass();
    const int minPc = minor.tonic().pitchClass();
    if (corr(kkMin, minPc) > corr(kkMaj, majPc) + 0.02) return {minor.tonic(), true};
    return {major.tonic(), false};
}

double pythagoreanFrame(int midi, const pitchcore::Spelling& s, double refOffset) {
    static const int base[7] = {3, 5, 0, 2, 4, -1, 1};
    if (!s.known()) return 100.0 * midi + refOffset;
    const int fifths = base[s.letter - 'A'] + 7 * s.accidental;
    return 100.0 * midi + (fifths - 3) * (1200.0 * std::log2(1.5) - 700.0) + refOffset;
}

// Pitch-change split point between two expected pitch sets, at pitch-track resolution.
pitchcore::SampleIndex refineBoundary(const pitchcore::Analysis& pa, pitchcore::SampleIndex coarse, const std::vector<int>& before,
                                      const std::vector<int>& after, double windowSeconds) {
    if (pa.frames.empty() || before.empty() || after.empty()) return coarse;
    const int hop = pa.hopSize;
    const int centre = static_cast<int>(coarse / hop);
    const int w = std::max(2, static_cast<int>(windowSeconds * pa.sampleRate / hop));
    const int a = std::max(0, centre - w), b = std::min(static_cast<int>(pa.frames.size()) - 1, centre + w);
    if (b - a < 3) return coarse;
    auto dist = [&](int k, const std::vector<int>& set) {
        const float c = pa.frameCents(static_cast<size_t>(k));
        if (c != c) return 0.3;
        double d = 9.0;
        for (int p : set) d = std::min(d, std::abs(c / 100.0 - p));
        return std::min(d, 1.5);
    };
    std::vector<double> cb(static_cast<size_t>(b - a + 2), 0.0), ca(static_cast<size_t>(b - a + 2), 0.0);
    for (int k = a; k <= b; ++k) cb[static_cast<size_t>(k - a + 1)] = cb[static_cast<size_t>(k - a)] + dist(k, before);
    for (int k = b; k >= a; --k) ca[static_cast<size_t>(k - a)] = ca[static_cast<size_t>(k - a + 1)] + dist(k, after);
    int best = centre;
    double bestCost = 1e18;
    for (int j = a; j <= b + 1; ++j) {
        const double cost = cb[static_cast<size_t>(j - a)] + ca[static_cast<size_t>(j - a)];
        if (cost < bestCost - 1e-9 || (std::abs(cost - bestCost) < 1e-9 && std::abs(j - centre) < std::abs(best - centre))) {
            bestCost = cost;
            best = j;
        }
    }
    // A boundary that explains nothing better than the coarse one keeps the coarse one.
    return static_cast<pitchcore::SampleIndex>(best) * hop;
}

}  // namespace

std::string barRangeLabel(const Score& score, int from, int to) {
    if (from < 0 || from >= static_cast<int>(score.measures.size())) return "";
    to = std::clamp(to, from, static_cast<int>(score.measures.size()) - 1);
    auto num = [&](int m) {
        const auto& mm = score.measures[static_cast<size_t>(m)];
        return mm.number.empty() ? std::to_string(mm.displayNumber) : mm.number;
    };
    if (from == to) return "bar " + num(from);
    return "bars " + num(from) + "-" + num(to);
}

PracticeReport analysePractice(const float* const* channels, int numChannels, pitchcore::SampleIndex n, double sr,
                               const Score& score, const PracticeOptions& o, const pitchcore::Analysis* existing,
                               const pitchcore::ProgressCallback& progress) {
    PracticeReport report;
    report.sampleRate = sr;
    std::vector<float> mono(static_cast<size_t>(std::max<pitchcore::SampleIndex>(0, n)), 0.0f);
    for (int c = 0; c < numChannels; ++c)
        for (pitchcore::SampleIndex i = 0; i < n; ++i) mono[static_cast<size_t>(i)] += channels[c][i] / numChannels;

    pitchcore::Analysis ownAnalysis;
    const pitchcore::Analysis* pa = existing;
    if (!pa) {
        const float* ptr = mono.data();
        ownAnalysis = pitchcore::analyze(&ptr, 1, n, sr, o.analysis, subRange(progress, 0.0, 0.4));
        pa = &ownAnalysis;
    }
    const Features feats = computeFeatures(mono.data(), n, sr, *pa, o.features, subRange(progress, 0.4, 0.55));
    report.hopSamples = feats.hop;
    const int part = o.part >= 0 && o.part < static_cast<int>(score.parts.size()) ? o.part : score.defaultPart();
    report.part = part;
    const auto events = score.events(part);
    const auto fingering = estimateFingering(score, part);
    report.alignment = alignToScore(score, events, feats, o.align, subRange(progress, 0.55, 0.8));
    const Alignment& al = report.alignment;
    const double refOffset = 1200.0 * std::log2(o.referenceHz / 440.0);

    // ---- note ranges ----
    const int V = static_cast<int>(al.visits.size());
    std::vector<pitchcore::SampleIndex> vStart(static_cast<size_t>(V)), vEnd(static_cast<size_t>(V));
    auto eventPitches = [&](int e, bool withSustained) {
        std::vector<int> p;
        for (int k : events[static_cast<size_t>(e)].notes) p.push_back(score.notes[static_cast<size_t>(k)].sounding.midi());
        if (withSustained)
            for (int k : events[static_cast<size_t>(e)].sustained) p.push_back(score.notes[static_cast<size_t>(k)].sounding.midi());
        return p;
    };
    for (int v = 0; v < V; ++v) {
        const auto& vis = al.visits[static_cast<size_t>(v)];
        // Leading silence (before the first note of a pass, or a pause the path spent waiting on
        // this event) is not part of the note: start at the first sounding frame, snapped to the
        // strongest onset nearby.
        int f0 = vis.startFrame;
        const int fEnd = std::max(vis.startFrame, vis.soundingEndFrame);
        if (!vis.missed && f0 < feats.numFrames && feats.gate[static_cast<size_t>(f0)] < 0.5f) {
            while (f0 < fEnd - 1 && feats.gate[static_cast<size_t>(f0)] < 0.5f) ++f0;
            int bestF = f0;
            float bestO = -1.0f;
            for (int k = std::max(vis.startFrame, f0 - 3); k <= std::min(fEnd - 1, f0 + 3); ++k)
                if (feats.onset[static_cast<size_t>(k)] > bestO) { bestO = feats.onset[static_cast<size_t>(k)]; bestF = k; }
            f0 = bestF;
        }
        vStart[static_cast<size_t>(v)] = feats.frameSample(f0);
        vEnd[static_cast<size_t>(v)] = feats.frameSample(vis.soundingEndFrame);
    }
    for (int v = 1; v < V; ++v) {
        const auto& cur = al.visits[static_cast<size_t>(v)];
        // Previous sounding visit of the same pass.
        int pv = v - 1;
        while (pv >= 0 && al.visits[static_cast<size_t>(pv)].missed) --pv;
        if (cur.missed || pv < 0 || al.visits[static_cast<size_t>(pv)].pass != cur.pass) continue;
        if (al.visits[static_cast<size_t>(pv)].endFrame != cur.startFrame) continue;
        const auto before = eventPitches(al.visits[static_cast<size_t>(pv)].event, true);
        const auto after = eventPitches(cur.event, false);
        bool samePitch = true;
        for (int p : after)
            if (std::find(before.begin(), before.end(), p) == before.end()) samePitch = false;
        pitchcore::SampleIndex b = vStart[static_cast<size_t>(v)];
        if (!samePitch) {
            b = refineBoundary(*pa, b, before, after, 0.06);
        } else {
            int bestF = cur.startFrame;
            float bestO = -1.0f;
            for (int k = std::max(0, cur.startFrame - 5); k <= std::min(feats.numFrames - 1, cur.startFrame + 5); ++k)
                if (feats.onset[static_cast<size_t>(k)] > bestO) { bestO = feats.onset[static_cast<size_t>(k)]; bestF = k; }
            b = feats.frameSample(bestF);
        }
        vStart[static_cast<size_t>(v)] = b;
        if (al.visits[static_cast<size_t>(pv)].soundingEndFrame == al.visits[static_cast<size_t>(pv)].endFrame)
            vEnd[static_cast<size_t>(pv)] = b;
        else
            vEnd[static_cast<size_t>(pv)] = std::min(vEnd[static_cast<size_t>(pv)], b);
    }

    // ---- performed notes ----
    auto& notes = report.notes;
    for (int v = 0; v < V; ++v) {
        const auto& vis = al.visits[static_cast<size_t>(v)];
        const auto& ev = events[static_cast<size_t>(vis.event)];
        std::vector<int> evNotes = ev.notes;
        std::sort(evNotes.begin(), evNotes.end(), [&](int a, int b) {
            return score.notes[static_cast<size_t>(a)].sounding.midi() > score.notes[static_cast<size_t>(b)].sounding.midi();
        });
        const bool chord = evNotes.size() > 1 || !ev.sustained.empty();
        std::vector<detail::VoiceMeasurement> voices;
        const pitchcore::SampleIndex s0 = vStart[static_cast<size_t>(v)], s1 = std::max(vStart[static_cast<size_t>(v)], vEnd[static_cast<size_t>(v)]);
        if (chord && !vis.missed) {
            std::vector<double> expect;
            for (int k : evNotes) expect.push_back(100.0 * score.notes[static_cast<size_t>(k)].sounding.midi() + refOffset);
            for (int k : ev.sustained) expect.push_back(100.0 * score.notes[static_cast<size_t>(k)].sounding.midi() + refOffset);
            voices = detail::measureVoices(mono.data(), n, sr, s0, s1, expect, o.wrongNoteCents);
        }
        for (size_t vi = 0; vi < evNotes.size(); ++vi) {
            const auto& sn = score.notes[static_cast<size_t>(evNotes[vi])];
            PerformedNote pn;
            pn.id = static_cast<int>(notes.size());
            pn.scoreNote = sn.index;
            pn.event = vis.event;
            pn.visit = v;
            pn.pass = vis.pass;
            pn.measure = sn.measure;
            const auto& meas = score.measures[static_cast<size_t>(sn.measure)];
            pn.measureNumber = meas.number.empty() ? std::to_string(meas.displayNumber) : meas.number;
            pn.page = meas.page;
            pn.system = meas.system;
            pn.beat = sn.beat;
            pn.written = sn.written;
            pn.sounding = sn.sounding;
            pn.voice = static_cast<int>(vi);
            pn.doubleStop = chord;
            pn.chordSize = static_cast<int>(evNotes.size());
            pn.grace = sn.grace;
            pn.missed = vis.missed;
            pn.start = s0;
            pn.end = s1;
            pn.durationSeconds = static_cast<double>(s1 - s0) / sr;
            pn.alignConfidence = vis.confidence;
            pn.fingering = fingering[static_cast<size_t>(sn.index)];
            pn.equalCents = 100.0 * sn.sounding.midi() + refOffset;
            if (!vis.missed && s1 > s0) {
                if (!chord) {
                    const auto m = pitchcore::measurePitch(*pa, s0, s1, o.measure);
                    bool use = m.valid;
                    double cents = m.perceivedCents, conf = m.confidence;
                    if (use && std::abs(cents - pn.equalCents) > o.wrongNoteCents) {
                        // Pitch-track slip (octave, twelfth, fifth: subharmonic or partial locking),
                        // a boundary that leaked into a neighbouring note, or a real wrong note?
                        // The written note counts as played when its own partials are there.
                        // Both hypotheses at once, so partials they share (and ringing neighbours that
                        // happen to land on one) don't count for either.
                        const auto vm = detail::measureVoices(mono.data(), n, sr, s0, s1, {pn.equalCents, cents}, o.wrongNoteCents);
                        const double heardConf = vm[1].valid ? vm[1].confidence : 0.0;
                        if (vm[0].valid && vm[0].confidence >= 0.35 && vm[0].confidence >= 0.6 * heardConf) {
                            cents = vm[0].cents;
                            conf = vm[0].confidence * 0.8;
                        } else {
                            const int heard = static_cast<int>(std::lround((cents - refOffset) / 100.0));
                            const double ratio = std::abs(cents - pn.equalCents);
                            bool harmonic = false;
                            for (double r : {1200.0, 1901.955, 2400.0, 701.955, 2786.314, 3101.955})
                                harmonic |= std::abs(ratio - r) < 50.0;
                            // The note's own alignment confidence is low by construction (it did not
                            // match the score); the notes around it must be solidly aligned instead.
                            bool neighbour = false;
                            int solidNeighbours = 0, neighbours = 0;
                            for (int dv : {-1, 1}) {
                                int u = v + dv;
                                while (u >= 0 && u < V && al.visits[static_cast<size_t>(u)].missed) u += dv;
                                if (u < 0 || u >= V || al.visits[static_cast<size_t>(u)].pass != vis.pass) continue;
                                ++neighbours;
                                solidNeighbours += al.visits[static_cast<size_t>(u)].confidence >= 0.5f ? 1 : 0;
                                for (int p : eventPitches(al.visits[static_cast<size_t>(u)].event, true)) neighbour |= p == heard;
                            }
                            const bool sure = m.confidence >= 0.6 && pn.durationSeconds >= 0.08 && neighbours > 0 &&
                                              solidNeighbours == neighbours;
                            use = false;  // not an intonation measurement either way
                            if (sure && !harmonic && !neighbour) {
                                pn.wrongNote = true;
                                pn.playedMidi = heard;
                            }
                        }
                    }
                    if (!m.valid) {
                        const auto vm = detail::measureVoices(mono.data(), n, sr, s0, s1, {pn.equalCents}, o.wrongNoteCents);
                        if (vm[0].valid) {
                            use = true;
                            cents = vm[0].cents;
                            conf = vm[0].confidence * 0.8;
                        }
                    }
                    if (use) {
                        pn.measured = true;
                        pn.measuredCents = cents;
                        pn.confidence = conf;
                        pn.vibratoRateHz = m.vibratoRateHz;
                        pn.vibratoDepthCents = m.vibratoDepthCents;
                        pn.driftCents = m.driftCents;
                    }
                } else if (vi < voices.size() && voices[vi].valid) {
                    pn.measured = true;
                    pn.measuredCents = voices[vi].cents;
                    pn.confidence = voices[vi].confidence;
                    pn.vibratoDepthCents = voices[vi].vibratoDepthCents;
                }
            }
            notes.push_back(std::move(pn));
        }
    }
    check(progress, 0.9);

    // ---- context targets and relative deviations ----
    std::vector<pitchcore::KeyContext> keys;
    std::map<std::pair<int, bool>, int> keyIndex;
    {
        // Mode per key-signature region from the written notes of the part.
        std::map<std::pair<int, bool>, std::pair<std::vector<int>, std::vector<double>>> regionNotes;
        for (const auto& sn : score.notes) {
            if (sn.part != part || sn.grace) continue;
            const auto& ks = score.measures[static_cast<size_t>(sn.measure)].key;
            auto& r = regionNotes[{ks.fifths, ks.minor}];
            r.first.push_back(sn.sounding.midi());
            r.second.push_back(std::max(0.125, sn.durationQ));
        }
        for (auto& kv : regionNotes) {
            KeySignature ks;
            ks.fifths = kv.first.first;
            ks.minor = kv.first.second;
            keyIndex[kv.first] = static_cast<int>(keys.size());
            keys.push_back(keyFor(ks, kv.second.first, kv.second.second));
        }
        if (keys.empty()) keys.push_back(pitchcore::KeyContext{});
    }
    std::vector<pitchcore::ContextNote> cn;
    std::vector<int> cnNote;
    for (const auto& pn : notes) {
        if (pn.missed) continue;
        pitchcore::ContextNote c;
        c.id = static_cast<std::uint64_t>(pn.id);
        c.start = pn.start;
        c.end = std::max(pn.end, pn.start + 1);
        if (pn.chordSize >= 3) {
            // Chords of 3-4 notes are broken: the lower notes are played first, one after the
            // other, and only the top two sound together. Only those two are tuned as a harmonic
            // interval; the lower ones melodically.
            const int lower = pn.chordSize - 2;
            const double len = static_cast<double>(c.end - c.start);
            const double each = std::min(0.15 * sr, 0.4 * len / lower);
            if (pn.voice >= 2) {
                const int order = pn.chordSize - 1 - pn.voice;  // 0 = lowest, played first
                c.start = pn.start + static_cast<pitchcore::SampleIndex>(order * each);
                c.end = c.start + std::max<pitchcore::SampleIndex>(1, static_cast<pitchcore::SampleIndex>(each));
            } else {
                c.start = pn.start + static_cast<pitchcore::SampleIndex>(lower * each);
            }
        }
        c.midi = pn.sounding.midi();
        c.spelling = pn.sounding.spelling();
        const auto& ks = score.measures[static_cast<size_t>(pn.measure)].key;
        const auto it = keyIndex.find({ks.fifths, ks.minor});
        c.keyIndex = it == keyIndex.end() ? 0 : it->second;
        c.voice = pn.pass * 8 + std::min(pn.voice, 7);
        const bool openPitch = std::find(std::begin(kOpenStrings), std::end(kOpenStrings), c.midi) != std::end(kOpenStrings);
        c.openString = openPitch ? (pn.fingering.finger == 0 ? 1.0f : 0.25f) : 0.0f;
        const double conf = pn.measured && !pn.wrongNote ? std::max(0.2, pn.confidence) : 0.2;
        c.weight = std::min(2.0, std::max(0.02, pn.durationSeconds)) * conf;
        if (pn.measured && !pn.wrongNote) c.measuredCents = pn.measuredCents;
        cn.push_back(c);
        cnNote.push_back(pn.id);
    }
    pitchcore::TargetContext tctx;
    tctx.sampleRate = sr;
    tctx.referenceHz = o.referenceHz;
    tctx.keys = keys;
    tctx.style = o.style;
    tctx.fixedTuning = o.fixedTuning;
    tctx.fixedTuning.referenceHz = o.referenceHz;  // one reference control for both styles
    tctx.withPiano = o.withPiano;
    tctx.weights = o.targetWeights;
    const auto targets = pitchcore::contextTargets(cn, tctx);
    std::vector<double> targetCents(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) targetCents[i] = targets[i].cents;
    const auto rel = pitchcore::relativeDeviation(cn, targetCents, sr, o.relative);

    for (size_t i = 0; i < cn.size(); ++i) {
        auto& pn = notes[static_cast<size_t>(cnNote[i])];
        const auto& t = targets[i];
        pn.targetCents = t.cents;
        pn.targetReasons = t.reasons;
        pn.scaleDegree = t.scaleDegree;
        pn.alteration = t.alteration;
        pn.referenceCents = rel[i].referenceCents;
        if (!pn.measured || pn.wrongNote) continue;
        pn.absoluteDeviationCents = rel[i].absoluteDeviationCents;
        pn.equalDeviationCents = pn.measuredCents - pn.equalCents;
        const double conf = pn.confidence * (0.5 + 0.5 * pn.alignConfidence);
        const auto j = pitchcore::classifyIntonation(pn.measuredCents, t.cents + rel[i].referenceCents, pn.durationSeconds, conf,
                                                     o.thresholds);
        pn.deviationCents = j.deviationCents;
        pn.severity = j.severity;
        pn.direction = j.direction;
        pn.weight = j.weight;
        pn.suggestedShiftCents = -j.deviationCents;
        // Possibly intended: the note sits on another legitimate intonation.
        if (pn.severity == pitchcore::Severity::Noticeable || pn.severity == pitchcore::Severity::ClearlyOut) {
            const double ref = rel[i].referenceCents;
            const double tol = std::max(3.0, 0.5 * o.thresholds.inTuneCents);
            const double et = pn.equalCents + ref;
            const double pyth = pythagoreanFrame(pn.sounding.midi(), pn.sounding.spelling(), refOffset) + ref;
            if (std::abs(pn.measuredCents - et) <= tol && std::abs(pn.deviationCents) <= o.thresholds.clearlyOutCents * 1.5) {
                pn.possiblyExpressive = true;
                pn.expressiveNote = "equal temperament";
            } else if (std::abs(pn.measuredCents - pyth) <= tol && std::abs(pn.deviationCents) <= o.thresholds.clearlyOutCents * 1.5) {
                pn.possiblyExpressive = true;
                pn.expressiveNote = "Pythagorean (melodic) intonation";
            } else if ((t.reasons & pitchcore::ReasonLeadingTone) && pn.alteration >= 0 && pn.direction > 0 &&
                       std::abs(pn.deviationCents) <= o.thresholds.clearlyOutCents) {
                pn.possiblyExpressive = true;
                pn.expressiveNote = "leading tone leaning toward its resolution";
            }
        }
    }
    // Melodic interval errors.
    {
        std::map<std::pair<int, int>, int> lastInLine;  // (pass, voice) -> note id
        std::vector<int> order;
        for (const auto& pn : notes)
            if (!pn.missed) order.push_back(pn.id);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return notes[static_cast<size_t>(a)].start < notes[static_cast<size_t>(b)].start; });
        for (int id : order) {
            auto& pn = notes[static_cast<size_t>(id)];
            const auto key = std::make_pair(pn.pass, pn.voice);
            auto it = lastInLine.find(key);
            if (it != lastInLine.end()) {
                const auto& pv = notes[static_cast<size_t>(it->second)];
                pn.previous = pv.id;
                const double gap = static_cast<double>(pn.start - pv.end) / sr;
                if (gap < 1.0 && pv.judged() && pn.judged()) {
                    pn.hasInterval = true;
                    pn.intervalErrorCents = (pn.measuredCents - pv.measuredCents) - ((pn.targetCents + pn.referenceCents) - (pv.targetCents + pv.referenceCents));
                }
            }
            lastInLine[key] = id;
        }
    }

    // ---- summary ----
    auto& s = report.summary;
    s.title = score.title;
    s.partName = part < static_cast<int>(score.parts.size()) ? score.parts[static_cast<size_t>(part)].name : "";
    s.keyName = keys.front().name();
    s.durationSeconds = static_cast<double>(n) / sr;
    s.nominalReferenceHz = o.referenceHz;
    for (const auto& sn : score.notes)
        if (sn.part == part && !sn.tieContinuation && !sn.grace) ++s.notesInScore;
    std::vector<double> refs, absDev;
    double signedSum = 0, wSum = 0, absSum = 0;
    int within10 = 0, within20 = 0;
    for (const auto& pn : notes) {
        if (pn.missed) { ++s.missedNotes; continue; }
        ++s.notesPlayed;
        if (pn.wrongNote) ++s.wrongNotes;
        switch (pn.severity) {
            case pitchcore::Severity::InTune: ++s.inTune; break;
            case pitchcore::Severity::Noticeable: ++s.noticeable; break;
            case pitchcore::Severity::ClearlyOut: ++s.clearlyOut; break;
            default: ++s.uncertain; break;
        }
        if (!pn.judged()) continue;
        ++s.notesJudged;
        refs.push_back(pn.referenceCents);
        if (std::abs(pn.deviationCents) <= 10.0) ++within10;
        if (std::abs(pn.deviationCents) <= 20.0) ++within20;
        signedSum += pn.weight * pn.deviationCents;
        absSum += pn.weight * std::abs(pn.deviationCents);
        wSum += pn.weight;
    }
    s.passes = static_cast<int>(al.passes.size());
    s.scoreCoverage = al.scoreCoverage;
    if (s.notesJudged > 0) {
        s.shareWithin10 = static_cast<double>(within10) / s.notesJudged;
        s.shareWithin20 = static_cast<double>(within20) / s.notesJudged;
    }
    if (wSum > 0) {
        s.meanSignedCents = signedSum / wSum;
        s.meanAbsCents = absSum / wSum;
    }
    if (!refs.empty()) {
        std::nth_element(refs.begin(), refs.begin() + static_cast<long>(refs.size() / 2), refs.end());
        s.referenceOffsetCents = refs[refs.size() / 2];
    }
    s.estimatedReferenceHz = o.referenceHz * std::exp2(s.referenceOffsetCents / 1200.0);

    report.findings = detail::buildFindings(score, report, o);
    check(progress, 1.0);
    return report;
}

std::vector<PitchSuggestion> pitchSuggestions(const PracticeReport& r) {
    std::vector<PitchSuggestion> out;
    for (const auto& pn : r.notes) {
        if (pn.missed || !pn.measured || pn.wrongNote) continue;
        PitchSuggestion s;
        s.start = pn.start;
        s.end = pn.end;
        s.scoreNote = pn.scoreNote;
        s.noteName = pn.written.name();
        s.targetCents = pn.targetCents + pn.referenceCents;
        s.measuredCents = pn.measuredCents;
        s.deviationCents = pn.deviationCents;
        s.suggestedShiftCents = pn.suggestedShiftCents;
        s.severity = pn.severity;
        s.direction = pn.direction;
        s.confidence = pn.confidence;
        s.reasons = pn.targetReasons;
        s.possiblyExpressive = pn.possiblyExpressive;
        out.push_back(s);
    }
    std::stable_sort(out.begin(), out.end(), [](const PitchSuggestion& a, const PitchSuggestion& b) { return a.start < b.start; });
    return out;
}

}  // namespace practicecore
