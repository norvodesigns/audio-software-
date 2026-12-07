// pitchcore-bench: listening-quality metrics of pitch correction on hard material.
//
//   pitchcore-bench                 synthetic scenarios with exact ground truth
//   pitchcore-bench take.wav ...    also real recordings (vibrato notes moved +-50 c; every 4th
//                                   note of fast passages moved +40 c on its own)
//
// Reports, per scenario: shift accuracy, added wobble ("warble"), vibrato depth and shape kept,
// roughness (aperiodicity) and timbre change, clicks, discontinuities, and how far a per-note edit
// leaks into neighbouring notes.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "Quality.h"
#include "TestSignals.h"
#include "WavFile.h"
#include "pitchcore/pitchcore.h"

using namespace pitchcore;
using namespace pitchcore::test;

namespace {

struct Take {
    std::string name;
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> channels;
    std::vector<float> mono() const {
        std::vector<float> m(channels[0].size(), 0.0f);
        for (const auto& c : channels)
            for (size_t i = 0; i < m.size(); ++i) m[i] += c[i] / static_cast<float>(channels.size());
        return m;
    }
};

struct Result {
    Analysis before, after;
    CorrectionCurve curve;
    std::vector<float> source, render;
};

Result run(const Take& take, const Analysis& before, const PitchEdit& edit) {
    Result r;
    r.before = before;
    r.curve = buildCorrectionCurve(before, edit);
    std::vector<const float*> in;
    std::vector<std::vector<float>> out(take.channels.size(), std::vector<float>(take.channels[0].size()));
    std::vector<float*> dst;
    for (size_t c = 0; c < take.channels.size(); ++c) {
        in.push_back(take.channels[c].data());
        dst.push_back(out[c].data());
    }
    render(in.data(), static_cast<int>(in.size()), before, r.curve, 0, before.numSamples, dst.data());
    r.source = take.mono();
    Take t2 = take;
    t2.channels = out;
    r.render = t2.mono();
    // Re-analyse with the same frame grid; keep the source's notes so frames line up note by note.
    r.after = analyzeMono(r.render.data(), static_cast<SampleIndex>(r.render.size()), take.sampleRate);
    return r;
}

NoteEdit moveNote(const Note& n, double cents) {
    NoteEdit e;
    e.start = n.start;
    e.end = n.end;
    e.targetCents = n.centerCents + cents;
    e.amount = 1.0;
    return e;
}

PitchEdit editOnly() {
    PitchEdit e;
    e.settings.amount = 0.0;  // only explicit per-note edits move anything
    return e;
}

/// Centre of the re-analysed pitch over the stable middle of a note's span.
double centreIn(const Analysis& a, const Note& n) {
    std::vector<double> v;
    const SampleIndex trim = (n.end - n.start) / 4;
    for (size_t t = 0; t < a.frames.size(); ++t) {
        const SampleIndex c = a.frameCenter(t);
        if (c < n.start + trim || c >= n.end - trim) continue;
        const double p = a.frameCents(t);
        if (!std::isnan(p)) v.push_back(p);
    }
    return v.empty() ? NAN : median(v);
}

void header(const char* title) { std::printf("\n== %s\n", title); }

void printFidelity(const char* label, const quality::NoteFidelity& f) {
    if (!f.valid) {
        std::printf("  %-28s (not enough voiced frames)\n", label);
        return;
    }
    std::printf("  %-28s shift err %+5.1f c  warble %4.1f c  depth x%.2f  shape r=%.3f  aperiodicity %+.3f  timbre %.1f dB\n",
                label, f.shiftError, f.warbleCents, f.depthRatio, f.shapeCorrelation, f.aperiodicityChange, f.timbreChangeDb);
}

void printArtefacts(const Result& r, double sr) {
    std::printf("  clicks: worst high-band burst %+.1f dB; worst introduced pitch jump %.1f c\n",
                quality::worstHighBandBurstDb(r.source, r.render, sr), quality::worstIntroducedJump(r.before, r.after));
}

/// Edit one note of a line by `cents` and report isolation on the curve and in the audio.
void isolationScenario(const char* title, const Take& take, int edited, double cents) {
    header(title);
    const auto a = analyzeMono(take.mono().data(), static_cast<SampleIndex>(take.channels[0].size()), take.sampleRate);
    std::printf("  %zu notes detected\n", a.notes.size());
    if (edited >= static_cast<int>(a.notes.size())) return;
    PitchEdit e = editOnly();
    e.noteEdits.push_back(moveNote(a.notes[static_cast<size_t>(edited)], cents));
    const auto r = run(take, a, e);
    const auto iso = quality::editIsolation(a, r.curve, edited, cents);
    std::printf("  curve: neighbours' stable frames moved up to %.2f c, shift reaches into a neighbour for %.0f ms; "
                "edited note's stable frames get >= %.0f%% of the shift\n",
                iso.neighbourMaxShift, iso.neighbourBleedMs, 100.0 * iso.editedMinFraction);
    for (int k = std::max(0, edited - 1); k <= std::min(static_cast<int>(a.notes.size()) - 1, edited + 1); ++k) {
        const Note& n = a.notes[static_cast<size_t>(k)];
        const double d = centreIn(r.after, n) - centreIn(a, n);
        std::printf("  audio: note %d (%s) moved %+.1f c (wanted %+.1f)\n", k, k == edited ? "edited" : "neighbour", d,
                    k == edited ? cents : 0.0);
    }
    printFidelity("edited note", quality::noteFidelity(a, r.after, a.notes[static_cast<size_t>(edited)].start,
                                                       a.notes[static_cast<size_t>(edited)].end, cents, r.source, r.render, 0.03));
    printArtefacts(r, take.sampleRate);
}

Take fromSynth(const std::string& name, const SynthResult& s) {
    Take t;
    t.name = name;
    t.sampleRate = s.sampleRate;
    t.channels = s.channels;
    return t;
}

void synthetic() {
    ViolinSynthOptions room;
    room.reverbMix = 0.15;

    header("Heavy vibrato moved by large amounts (single sustained note)");
    for (double depth : {30.0, 45.0}) {
        SynthNote n;
        n.start = 0.1;
        n.duration = 1.3;
        n.cents = 7100;
        n.vibratoRate = 6.0;
        n.vibratoDepth = depth;
        const auto take = fromSynth("vibrato", synthViolin({n}, 1.7, room));
        const auto a = analyzeMono(take.mono().data(), static_cast<SampleIndex>(take.channels[0].size()), take.sampleRate);
        if (a.notes.size() != 1) {
            std::printf("  depth %.0f: %zu notes detected\n", depth, a.notes.size());
            continue;
        }
        for (double shift : {30.0, -60.0, 100.0, -200.0}) {
            PitchEdit e = editOnly();
            e.noteEdits.push_back(moveNote(a.notes[0], shift));
            const auto r = run(take, a, e);
            char label[64];
            std::snprintf(label, sizeof label, "depth %2.0f c, move %+4.0f c", depth, shift);
            printFidelity(label, quality::noteFidelity(a, r.after, a.notes[0].start, a.notes[0].end, shift, r.source, r.render));
            // The same performance actually played at the new pitch (same bow, vibrato and body):
            // what the render should sound like.
            SynthNote m = n;
            m.cents += shift;
            const auto ideal = fromSynth("ideal", synthViolin({m}, 1.7, room));
            const auto im = ideal.mono();
            const auto ia = analyzeMono(im.data(), static_cast<SampleIndex>(im.size()), ideal.sampleRate);
            printFidelity("  vs the ideal take", quality::noteFidelity(ia, r.after, a.notes[0].start, a.notes[0].end, 0.0, im, r.render));
            printFidelity("  (ideal vs original)", quality::noteFidelity(a, ia, a.notes[0].start, a.notes[0].end, shift, r.source, im));
        }
    }

    {
        std::vector<double> line = {6900, 7100, 7300, 7200, 7400, 7600, 7400, 7300, 7100, 7200, 7000, 6900};
        isolationScenario("Fast legato 16ths (110 ms, 12 ms finger changes): move note 5 by +40 c",
                          fromSynth("fast", synthViolin(legatoLine(line, 0.11, 6.0, 6.0, 0.012), 1.7, room)), 5, 40.0);
    }
    {
        std::vector<double> line = {7100, 7300, 7400, 7300, 7100};
        isolationScenario("Slurred notes with continuous heavy vibrato (350 ms): move note 2 by +50 c",
                          fromSynth("slur", synthViolin(legatoLine(line, 0.35, 5.8, 28.0, 0.04), 2.1, room)), 2, 50.0);
    }
    {
        std::vector<SynthNote> v = legatoLine({7000, 7500}, 0.6, 5.5, 18.0, 0.03);
        v[1].glideIn = 0.2;  // audible shift (portamento)
        isolationScenario("Shift with an audible slide (200 ms portamento): move the arrival note by +40 c",
                          fromSynth("slide", synthViolin(v, 1.5, room)), 1, 40.0);
    }
    {
        std::vector<double> trill;
        for (int i = 0; i < 14; ++i) trill.push_back(i % 2 ? 7300 : 7200);
        isolationScenario("Trill (65 ms notes, a semitone): move one upper note by +40 c",
                          fromSynth("trill", synthViolin(legatoLine(trill, 0.065, 0.0, 0.0, 0.008), 1.3, room)), 7, 40.0);
    }
    {
        std::vector<SynthNote> v = legatoLine({7400, 7200, 7100}, 0.6, 5.5, 20.0, 0.015);
        v[0].duration = 0.045;  // grace note
        for (size_t i = 1; i < v.size(); ++i) v[i].start = v[i - 1].start + v[i - 1].duration;
        v[0].vibratoDepth = 0.0;
        isolationScenario("Grace note (45 ms) into a long note: move the long note by +40 c",
                          fromSynth("grace", synthViolin(v, 1.6, room)), 1, 40.0);
    }
    {
        std::vector<SynthNote> v;
        for (int i = 0; i < 4; ++i) {
            SynthNote n;
            n.start = 0.1 + i * 0.27;
            n.duration = 0.26;
            n.cents = 7100;
            n.vibratoRate = 5.5;
            n.vibratoDepth = 15.0;
            n.attack = 0.02;
            n.release = 0.02;
            v.push_back(n);
        }
        isolationScenario("Repeated note with bow changes (260 ms): move the second note by +40 c",
                          fromSynth("bow", synthViolin(v, 1.4, room)), 1, 40.0);
    }
    {
        header("Double stop (G4 + D5, two strings) between single notes (default correction)");
        auto line = [](double start, double duration, double cents) {
            SynthNote n;
            n.start = start;
            n.duration = duration;
            n.cents = cents;
            n.vibratoRate = 5.5;
            n.vibratoDepth = 15.0;
            return n;
        };
        auto mixed = synthViolin({line(0.1, 0.5, 7120), line(0.62, 0.8, 6700), line(1.44, 0.5, 7180)}, 2.2, room);
        ViolinSynthOptions other = room;
        other.seed += 11;
        const auto upper = synthViolin({line(0.62, 0.8, 7402)}, 2.2, other);
        for (size_t i = 0; i < mixed.channels[0].size(); ++i) mixed.channels[0][i] += upper.channels[0][i];
        const auto take = fromSynth("double", mixed);
        const auto an = analyzeMono(take.mono().data(), static_cast<SampleIndex>(take.channels[0].size()), take.sampleRate);
        std::printf("  %zu notes detected:", an.notes.size());
        for (const auto& n : an.notes)
            std::printf(" [%.2f-%.2f s %.0f c%s%s]", n.start / an.sampleRate, n.end / an.sampleRate, n.centerCents,
                        n.isDoubleStop() ? (" + " + std::to_string(static_cast<int>(std::lround(n.secondCents))) + " c").c_str() : "",
                        n.correctable ? "" : " not correctable");
        std::printf("\n");
        const auto r = run(take, an, PitchEdit{});
        const SampleIndex d0 = static_cast<SampleIndex>(0.75 * take.sampleRate), d1 = static_cast<SampleIndex>(1.3 * take.sampleRate);
        const auto u = quality::unchangedAfterDelay(r.source, r.render, d0, d1);
        std::printf("  inside the double stop the audio is the source delayed by %.2f ms, residual %.1f dB\n",
                    1000.0 * u.delaySamples / take.sampleRate, u.residualDb);
        printArtefacts(r, take.sampleRate);

        // Each string on its own (heavy vibrato on both).
        header("Double stop (G4 + D5, 30 c vibrato on each string): one string moved, then both");
        auto heavy = [&](double lower, double upperCents) {
            auto lineV = [&](double start, double duration, double cents) {
                SynthNote n = line(start, duration, cents);
                n.vibratoDepth = 30.0;
                return n;
            };
            auto m = synthViolin({lineV(0.1, 0.5, 7120), lineV(0.62, 0.8, lower), lineV(1.44, 0.5, 7180)}, 2.2, room);
            const auto u2 = synthViolin({lineV(0.62, 0.8, upperCents)}, 2.2, other);
            for (size_t i = 0; i < m.channels[0].size(); ++i) m.channels[0][i] += u2.channels[0][i];
            return fromSynth("double-heavy", m);
        };
        const auto heavyTake = heavy(6700, 7402);
        const auto ah = analyzeMono(heavyTake.mono().data(), static_cast<SampleIndex>(heavyTake.channels[0].size()), heavyTake.sampleRate);
        if (ah.notes.size() == 3 && ah.notes[1].isDoubleStop()) {
            const Note& d = ah.notes[1];
            const bool mainIsLower = d.centerCents < d.secondCents;
            const double cases[][2] = {{-20, 0}, {0, 15}, {12, -12}};  // (upper, lower)
            for (const auto& c : cases) {
                PitchEdit e = editOnly();
                NoteEdit ne;
                ne.start = d.start;
                ne.end = d.end;
                const double mainShift = mainIsLower ? c[1] : c[0], secondShift = mainIsLower ? c[0] : c[1];
                if (mainShift != 0.0) ne.targetCents = d.centerCents + mainShift;
                if (secondShift != 0.0) ne.secondTargetCents = d.secondCents + secondShift;
                ne.amount = 1.0;
                e.noteEdits.push_back(ne);
                const auto rr = run(heavyTake, ah, e);
                const SampleIndex mid = (d.start + d.end) / 2;
                double lo = NAN, hi = NAN;
                for (const auto& n : rr.after.notes)
                    if (n.start <= mid && n.end > mid && n.isDoubleStop()) {
                        lo = std::min(n.centerCents, n.secondCents);
                        hi = std::max(n.centerCents, n.secondCents);
                    }
                const double lo0 = std::min(d.centerCents, d.secondCents), hi0 = std::max(d.centerCents, d.secondCents);
                double outside = 0.0;
                for (size_t i = 0; i < rr.source.size(); ++i)
                    if (static_cast<SampleIndex>(i) < d.start || static_cast<SampleIndex>(i) >= d.end)
                        outside = std::max(outside, static_cast<double>(std::abs(rr.render[i] - rr.source[i])));
                std::printf("  upper %+.0f c, lower %+.0f c requested: upper moved %+.1f c, lower %+.1f c (re-analysed); outside the "
                            "double stop max change %.1g; worst high-band burst %+.1f dB\n",
                            c[0], c[1], hi - hi0, lo - lo0, outside,
                            quality::worstHighBandBurstDb(rr.source, rr.render, heavyTake.sampleRate));
            }
        } else {
            std::printf("  double stop not detected\n");
        }
    }
}

void real(const std::string& path) {
    tools::AudioData in;
    std::string err;
    if (!tools::readWav(path, in, &err)) {
        std::printf("cannot read %s: %s\n", path.c_str(), err.c_str());
        return;
    }
    Take take;
    take.name = path;
    take.sampleRate = in.sampleRate;
    take.channels = in.channels;
    const auto mono = take.mono();
    const auto a = analyzeMono(mono.data(), static_cast<SampleIndex>(mono.size()), take.sampleRate);
    std::printf("\n######## %s: %zu notes\n", path.c_str(), a.notes.size());

    // Vibrato notes: alternate +50 / -50 c, never two neighbours.
    {
        PitchEdit e = editOnly();
        std::vector<std::pair<int, double>> picked;
        int last = -3;
        for (size_t i = 0; i < a.notes.size(); ++i) {
            const Note& n = a.notes[i];
            const double secs = static_cast<double>(n.end - n.start) / a.sampleRate;
            if (!n.correctable || n.vibratoDepthCents < 12.0 || secs < 0.35 || static_cast<int>(i) - last < 2) continue;
            const double s = picked.size() % 2 ? -50.0 : 50.0;
            e.noteEdits.push_back(moveNote(n, s));
            picked.push_back({static_cast<int>(i), s});
            last = static_cast<int>(i);
        }
        header("Real: vibrato notes (depth >= 12 c, >= 350 ms) moved by +-50 c");
        std::printf("  %zu notes\n", picked.size());
        if (!picked.empty()) {
            const auto r = run(take, a, e);
            std::vector<double> err, warble, depth, shape, ap, timbre;
            for (auto [i, s] : picked) {
                const auto f = quality::noteFidelity(a, r.after, a.notes[static_cast<size_t>(i)].start, a.notes[static_cast<size_t>(i)].end, s,
                                                     r.source, r.render);
                if (!f.valid) continue;
                err.push_back(std::abs(f.shiftError));
                warble.push_back(f.warbleCents);
                depth.push_back(f.depthRatio);
                shape.push_back(f.shapeCorrelation);
                ap.push_back(f.aperiodicityChange);
                timbre.push_back(f.timbreChangeDb);
            }
            std::printf("  median (90th pct): |shift err| %.1f (%.1f) c, warble %.1f (%.1f) c, depth x%.2f (p10 %.2f, p90 %.2f), "
                        "shape r %.3f (p10 %.3f), aperiodicity %+.3f (%+.3f), timbre %.1f (%.1f) dB\n",
                        median(err), percentile(err, 0.9), median(warble), percentile(warble, 0.9), median(depth),
                        percentile(depth, 0.1), percentile(depth, 0.9), median(shape), percentile(shape, 0.1), median(ap),
                        percentile(ap, 0.9), median(timbre), percentile(timbre, 0.9));
            printArtefacts(r, take.sampleRate);
        }
    }
    // Fast notes: every 4th short note moved +40 c alone; neighbours must not move.
    {
        PitchEdit e = editOnly();
        std::vector<int> picked;
        for (size_t i = 1; i + 1 < a.notes.size(); i += 4) {
            const Note& n = a.notes[i];
            const double secs = static_cast<double>(n.end - n.start) / a.sampleRate;
            if (!n.correctable || secs > 0.2) continue;
            e.noteEdits.push_back(moveNote(n, 40.0));
            picked.push_back(static_cast<int>(i));
        }
        header("Real: short notes (< 200 ms) moved +40 c one at a time (every 4th note)");
        std::printf("  %zu notes\n", picked.size());
        if (!picked.empty()) {
            const auto r = run(take, a, e);
            std::vector<double> bleed, nMax, edFrac, nAudio, edAudio;
            for (int i : picked) {
                const auto iso = quality::editIsolation(a, r.curve, i, 40.0);
                bleed.push_back(iso.neighbourBleedMs);
                nMax.push_back(iso.neighbourMaxShift);
                edFrac.push_back(iso.editedMinFraction);
                const double de = centreIn(r.after, a.notes[static_cast<size_t>(i)]) - centreIn(a, a.notes[static_cast<size_t>(i)]);
                if (!std::isnan(de)) edAudio.push_back(std::abs(de - 40.0));
                for (int k : {i - 1, i + 1}) {
                    const double dn = centreIn(r.after, a.notes[static_cast<size_t>(k)]) - centreIn(a, a.notes[static_cast<size_t>(k)]);
                    if (!std::isnan(dn)) nAudio.push_back(std::abs(dn));
                }
            }
            std::printf("  curve: neighbour stable frames moved median %.2f c (90th %.2f), bleed into neighbour median %.0f ms (90th %.0f); "
                        "edited stable frames >= %.0f%% of the shift (10th pct)\n",
                        median(nMax), percentile(nMax, 0.9), median(bleed), percentile(bleed, 0.9), 100.0 * percentile(edFrac, 0.1));
            std::printf("  audio: neighbours' centres moved median %.1f c (90th %.1f); edited centre error median %.1f c (90th %.1f)\n",
                        median(nAudio), percentile(nAudio, 0.9), median(edAudio), percentile(edAudio, 0.9));
            printArtefacts(r, take.sampleRate);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    synthetic();
    for (int i = 1; i < argc; ++i) real(argv[i]);
    return 0;
}
