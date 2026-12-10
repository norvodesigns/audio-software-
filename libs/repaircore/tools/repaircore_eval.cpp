// repaircore-eval: measures detection and repair on a real recording.
//
//   repaircore-eval <recording.wav> [--out dir] [--seeds N]
//
// 1. Analyses the recording as it is: whatever is found there is either a real noise or a false
//    alarm (listen to decide).
// 2. Plants synthetic noises (page turns, bow clicks, creaks, breaths, a cough, rumble) at levels
//    relative to the playing, N times with different seeds, and reports how many are found and
//    named, and what else is found.
// 3. Heals what was detected (the "Heal all" workflow) and measures, against the recording
//    without the noises: how much of the noise is left between the partials and under them, and
//    how much the same heals change the clean recording (damage where nothing needed removing).
// 4. Noise reduction with a profile learnt from the quietest half second: how far the quiet
//    stretches go down and how much the playing changes.
// With --out, writes listening files for the first seed.

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "Common.h"
#include "Events.h"
#include "Fft.h"
#include "WavFile.h"
#include "repaircore/repaircore.h"

using namespace repaircore;

namespace {

struct Planted {
    EventKind kind;
    SampleRange range;
};

std::vector<float> monoOf(const tools::AudioData& a) {
    std::vector<float> m(a.numSamples(), 0.0f);
    for (const auto& c : a.channels)
        for (size_t i = 0; i < m.size(); ++i) m[i] += c[i] / static_cast<float>(a.channels.size());
    return m;
}

double rmsDb(const std::vector<float>& v, size_t from, size_t to) {
    double s = 0;
    to = std::min(to, v.size());
    for (size_t i = from; i < to; ++i) s += double(v[i]) * v[i];
    return 10.0 * std::log10(std::max(1e-30, s / std::max<size_t>(1, to - from)));
}

double db(double p) { return 10.0 * std::log10(std::max(p, 1e-30)); }

tools::AudioData render(const tools::AudioData& in, const Analysis& a, const RepairEdit& edit) {
    PreparedRender pr(a, edit);
    tools::AudioData out = in;
    if (pr.isIdentity()) return out;
    const auto n = static_cast<SampleIndex>(in.numSamples());
    const auto src = in.pointers();
    std::vector<float*> dst;
    for (auto& c : out.channels) dst.push_back(c.data());
    pr.render(src.data(), 0, n, static_cast<int>(in.channels.size()), 0, n, dst.data());
    return out;
}

/// Energy of (x - ref) inside `range`, split into bins where the reference is within 40 dB of its
/// frame's peak (the music) and the rest; summed over channels.
struct Split { double music = 0, rest = 0; };
Split splitError(const tools::AudioData& x, const tools::AudioData& ref, SampleRange range) {
    detail::StftGrid g(x.sampleRate);
    detail::RealFft fft(g.fftSize);
    std::vector<double> sc;
    std::vector<std::complex<double>> X(static_cast<size_t>(g.numBins())), R(static_cast<size_t>(g.numBins()));
    const auto n = static_cast<SampleIndex>(x.numSamples());
    Split s;
    for (size_t c = 0; c < x.channels.size(); ++c)
        for (SampleIndex t = g.firstFrameTouching(range.start) + 1; t <= g.lastFrameTouching(range.end) - 1; ++t) {
            detail::analyseFrame(g, fft, x.channels[c].data(), 0, n, n, t, sc, X.data());
            detail::analyseFrame(g, fft, ref.channels[c].data(), 0, n, n, t, sc, R.data());
            double peak = 0;
            for (const auto& v : R) peak = std::max(peak, std::norm(v));
            for (size_t k = 1; k < R.size(); ++k) (std::norm(R[k]) > peak * 1e-4 ? s.music : s.rest) += std::norm(X[k] - R[k]);
        }
    return s;
}

double diffEnergy(const tools::AudioData& x, const tools::AudioData& ref, SampleRange r) {
    double s = 0;
    for (size_t c = 0; c < x.channels.size(); ++c)
        for (SampleIndex i = std::max<SampleIndex>(0, r.start); i < std::min<SampleIndex>(r.end, (SampleIndex)x.numSamples()); ++i) {
            const double d = double(x.channels[c][(size_t)i]) - ref.channels[c][(size_t)i];
            s += d * d;
        }
    return s;
}

double energy(const tools::AudioData& x, SampleRange r) {
    double s = 0;
    for (const auto& ch : x.channels)
        for (SampleIndex i = std::max<SampleIndex>(0, r.start); i < std::min<SampleIndex>(r.end, (SampleIndex)x.numSamples()); ++i)
            s += double(ch[(size_t)i]) * ch[(size_t)i];
    return s;
}

/// Plants one of each kind of noise (and several clicks) at random places, at levels relative to
/// the playing around them.
std::vector<Planted> plant(tools::AudioData& audio, unsigned seed, double louderDb) {
    const double sr = audio.sampleRate;
    const auto n = static_cast<SampleIndex>(audio.numSamples());
    const auto mono = monoOf(audio);
    tools::Rng rng(seed);
    struct Spec { EventKind kind; int count; };
    const Spec specs[] = {{EventKind::pageTurn, 2}, {EventKind::click, 6}, {EventKind::creak, 2},
                          {EventKind::breath, 2},   {EventKind::cough, 1}, {EventKind::rumble, 1}};
    std::vector<Planted> out;
    std::vector<EventKind> kinds;
    std::vector<std::vector<float>> sounds;
    std::vector<double> levels;
    for (const auto& spec : specs)
        for (int i = 0; i < spec.count; ++i) {
            std::vector<float> sound;
            double relDb = 0.0;
            switch (spec.kind) {
                case EventKind::pageTurn: sound = tools::pageTurn(sr, 0.5 + 0.8 * rng.uniform(), rng); relDb = -14 - 10 * rng.uniform(); break;
                case EventKind::click: sound = tools::bowClick(sr, rng); relDb = 0 + 8 * rng.uniform(); break;  // peak vs RMS
                case EventKind::creak: sound = tools::chairCreak(sr, 0.3 + 0.4 * rng.uniform(), rng); relDb = -18 - 8 * rng.uniform(); break;
                case EventKind::breath: sound = tools::breath(sr, 0.4 + 0.5 * rng.uniform(), rng); relDb = -22 - 6 * rng.uniform(); break;
                case EventKind::cough: sound = tools::cough(sr, rng); relDb = -6 - 6 * rng.uniform(); break;
                case EventKind::rumble: sound = tools::rumble(sr, 1.0 + 1.5 * rng.uniform(), rng); relDb = -12 - 6 * rng.uniform(); break;
                default: break;
            }
            kinds.push_back(spec.kind);
            sounds.push_back(std::move(sound));
            levels.push_back(relDb + louderDb);
        }

    // Places: the noises in a random order, never overlapping and at least kGap apart (closer
    // than that and two noises read as one, so their names can't be scored), with the spare time
    // shared out at random between them. Nothing in the first and last second.
    const size_t count = kinds.size();
    std::vector<size_t> order(count);
    for (size_t i = 0; i < count; ++i) order[i] = i;
    for (size_t i = count; i > 1; --i) std::swap(order[i - 1], order[static_cast<size_t>(rng.uniform() * static_cast<double>(i)) % i]);
    double busy = 0.0;
    for (const auto& s : sounds) busy += static_cast<double>(s.size());
    const double usable = static_cast<double>(n) - 2.0 * sr;
    const double gap = std::max(0.0, std::min(0.8 * sr, (usable - busy) / static_cast<double>(count + 1)));
    const double spare = std::max(0.0, usable - busy - gap * static_cast<double>(count - 1));
    std::vector<double> share(count + 1);
    double shares = 0.0;
    for (auto& w : share) shares += (w = 0.05 + rng.uniform());
    double cursor = sr;
    for (size_t j = 0; j < count; ++j) {
        const size_t i = order[j];
        cursor += spare * share[j] / shares + (j > 0 ? gap : 0.0);
        const auto at = static_cast<SampleIndex>(cursor);
        const auto len = static_cast<SampleIndex>(sounds[i].size());
        cursor += static_cast<double>(len);
        // Level: relative to the RMS of the playing over the surrounding 2 s.
        const double localDb = rmsDb(mono, (size_t)std::max<SampleIndex>(0, at - (SampleIndex)sr), (size_t)std::min<SampleIndex>(n, at + len + (SampleIndex)sr));
        const double gain = std::pow(10.0, (localDb + levels[i]) / 20.0);
        for (size_t c = 0; c < audio.channels.size(); ++c)
            tools::addScaled(audio.channels[c], at, sounds[i], gain * (c == 0 ? 1.0 : 0.85));
        out.push_back({kinds[i], {at, at + len}});
    }
    std::sort(out.begin(), out.end(), [](const Planted& a, const Planted& b) { return a.range.start < b.range.start; });
    return out;
}

RepairEdit healAll(const std::vector<DetectedEvent>& events) {
    RepairEdit e;
    int id = 0;
    for (const auto& ev : events) {
        HealRegion h;
        h.id = "e" + std::to_string(++id);
        h.range = ev.range;
        h.lowHz = ev.lowHz;
        h.highHz = ev.highHz;
        h.kind = ev.kind;
        e.heals.push_back(h);
    }
    return e;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: repaircore-eval <recording.wav> [--out dir] [--seeds N] [--louder dB]\n");
        return 2;
    }
    std::string path = argv[1], outDir;
    int seeds = 5;
    double louderDb = 0.0;  // plant every noise this much louder than usual
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) outDir = argv[++i];
        else if (a == "--seeds" && i + 1 < argc) seeds = std::atoi(argv[++i]);
        else if (a == "--louder" && i + 1 < argc) louderDb = std::atof(argv[++i]);
    }

    tools::AudioData clean;
    std::string err;
    if (!tools::readWav(path, clean, &err)) {
        std::fprintf(stderr, "can't read %s: %s\n", path.c_str(), err.c_str());
        return 1;
    }
    const double sr = clean.sampleRate;
    const auto n = static_cast<SampleIndex>(clean.numSamples());
    std::string name = path.substr(path.find_last_of("/\\") + 1);
    name = name.substr(0, name.find_last_of('.'));
    std::printf("== %s: %.1f s, %zu ch, %.0f Hz\n", name.c_str(), n / sr, clean.channels.size(), sr);

    // 1. The recording as it is.
    const auto cleanMono = monoOf(clean);
    const Analysis cleanA = analyse(cleanMono.data(), n, sr);
    std::printf("room tone:");
    for (double hz : {100.0, 300.0, 1000.0, 3000.0, 8000.0}) std::printf(" %.0f Hz %.1f dB", hz, cleanA.roomTone.levelAt(static_cast<float>(hz)));
    // In a clean recording these are false alarms (unless it really has noises): see the summary.
    std::printf("\nfound in the recording as it is: %zu (%.1f per minute)\n", cleanA.events.size(),
                static_cast<double>(cleanA.events.size()) / (static_cast<double>(n) / sr / 60.0));
    for (const auto& e : cleanA.events)
        std::printf("  %-9s %7.3f-%7.3f s  %5.0f-%5.0f Hz  %+5.1f dB  conf %.2f\n", toString(e.kind), e.range.start / sr, e.range.end / sr,
                    e.lowHz, e.highHz > 0 ? e.highHz : sr / 2, e.levelDb, e.confidence);

    // 2-3. Planted noises.
    std::map<EventKind, std::array<int, 3>> tally;  // planted, found, named
    int extra = 0, totalPlanted = 0;
    std::map<EventKind, std::array<double, 4>> heal;  // rest before/after, music before/after (energy)
    double damage = 0, damageRef = 0;
    for (int s = 1; s <= seeds; ++s) {
        tools::AudioData noisy = clean;
        const auto planted = plant(noisy, static_cast<unsigned>(s * 7919), louderDb);
        totalPlanted += static_cast<int>(planted.size());
        const auto mono = monoOf(noisy);
        const Analysis a = analyse(mono.data(), n, sr);

        for (const auto& p : planted) {
            auto& t = tally[p.kind];
            ++t[0];
            const DetectedEvent* hit = nullptr;
            for (const auto& e : a.events)
                if (e.range.overlaps(p.range)) hit = &e;
            if (hit != nullptr) {
                ++t[1];
                if (hit->kind == p.kind) ++t[2];
            }
            if (s == 1)
                std::printf("  planted %-9s at %7.3f s: %s\n", toString(p.kind), p.range.start / sr,
                            hit ? toString(hit->kind) : "MISSED");
        }
        for (const auto& e : a.events) {
            bool real = false;
            for (const auto& p : planted) real = real || e.range.overlaps(p.range);
            for (const auto& c : cleanA.events) real = real || e.range.overlaps(c.range);
            if (!real) {
                ++extra;
                std::printf("  seed %d: also found %s at %.3f s (%+.1f dB)\n", s, toString(e.kind), e.range.start / sr, e.levelDb);
            }
        }

        // Heal everything detected that overlaps a planted noise (the real noises of the
        // recording are left alone so the comparison with the clean recording stays fair).
        std::vector<DetectedEvent> toHeal;
        for (const auto& e : a.events)
            for (const auto& p : planted)
                if (e.range.overlaps(p.range)) { toHeal.push_back(e); break; }
        const auto edit = healAll(toHeal);
        const auto healed = render(noisy, a, edit);
        for (const auto& p : planted) {
            const auto before = splitError(noisy, clean, p.range), after = splitError(healed, clean, p.range);
            auto& h = heal[p.kind];
            h[0] += before.rest; h[1] += after.rest; h[2] += before.music; h[3] += after.music;
            if (s == 1 && std::getenv("EVAL_VERBOSE")) {
                const DetectedEvent* hit = nullptr;
                for (const auto& e : toHeal)
                    if (e.range.overlaps(p.range)) hit = &e;
                std::printf("    %-9s %.3f-%.3f healed as %s %.3f-%.3f %.0f-%.0f Hz: between %+.1f, under %+.1f\n", toString(p.kind), p.range.start / sr,
                            p.range.end / sr, hit ? toString(hit->kind) : "-", hit ? hit->range.start / sr : 0.0, hit ? hit->range.end / sr : 0.0,
                            hit ? hit->lowHz : 0.0f, hit ? hit->highHz : 0.0f, db(after.rest) - db(before.rest), db(after.music) - db(before.music));
            }
        }
        // The same heals on the clean recording: whatever changes is damage.
        const auto healedClean = render(clean, cleanA, edit);
        for (const auto& r : edit.heals) {
            damage += diffEnergy(healedClean, clean, r.range);
            damageRef += energy(clean, r.range);
        }

        if (s == 1 && !outDir.empty()) {
            tools::writeWav(outDir + "/" + name + "-a-with-noises.wav", noisy, 24);
            tools::writeWav(outDir + "/" + name + "-b-healed.wav", healed, 24);
        }
    }

    std::printf("\ndetection over %d seeds (%d noises):\n", seeds, totalPlanted);
    int found = 0, named = 0;
    for (const auto& [k, t] : tally) {
        std::printf("  %-9s found %2d/%2d, named %2d\n", toString(k), t[1], t[0], t[2]);
        found += t[1];
        named += t[2];
    }
    std::printf("  total     found %d/%d (%.0f %%), named right %d (%.0f %% of found), other detections %d (%.1f per minute)\n", found,
                totalPlanted, 100.0 * found / totalPlanted, named, 100.0 * named / std::max(1, found), extra,
                extra / (seeds * n / sr / 60.0));
    std::printf("  (other detections leave out what was already found in the recording as it is: %zu, %.1f per minute)\n",
                cleanA.events.size(), static_cast<double>(cleanA.events.size()) / (static_cast<double>(n) / sr / 60.0));

    std::printf("\nheal (noise left vs the recording without it; dB change):\n");
    for (const auto& [k, h] : heal)
        std::printf("  %-9s between partials %+6.1f dB, under partials %+6.1f dB\n", toString(k), db(h[1]) - db(h[0]), db(h[3]) - db(h[2]));
    std::printf("  same heals on the clean recording change it by %.1f dB relative to the music there\n", db(damage) - db(damageRef));

    // 4. Noise reduction, profile from the quietest 0.5 s.
    {
        const auto win = static_cast<SampleIndex>(0.5 * sr);
        SampleIndex best = 0;
        double bestDb = 1e9;
        for (SampleIndex s = static_cast<SampleIndex>(sr); s + win < n - static_cast<SampleIndex>(sr); s += win / 4) {
            const double d = rmsDb(cleanMono, (size_t)s, (size_t)(s + win));
            if (d < bestDb) { bestDb = d; best = s; }
        }
        std::vector<const float*> ptrs;
        for (const auto& c : clean.channels) ptrs.push_back(c.data() + best);
        const auto profile = estimateNoiseProfile(ptrs.data(), static_cast<int>(ptrs.size()), win, sr);

        // Quiet and loud stretches by 100 ms RMS.
        const auto blk = static_cast<SampleIndex>(0.1 * sr);
        std::vector<std::pair<double, SampleIndex>> blocks;
        for (SampleIndex s = 0; s + blk <= n; s += blk) blocks.push_back({rmsDb(cleanMono, (size_t)s, (size_t)(s + blk)), s});
        std::sort(blocks.begin(), blocks.end());
        std::printf("\nnoise reduction (profile from %.2f s, %.1f dBFS):\n", best / sr, bestDb);
        for (int useRoom = 0; useRoom < 2; ++useRoom)
        for (float reduce : {6.0f, 12.0f, 18.0f}) {
            RepairEdit e;
            e.noise.enabled = true;
            e.noise.reduceDb = reduce;
            if (!useRoom) e.noise.profile = profile;  // else: the room tone found by analysis
            const auto out = render(clean, cleanA, e);
            double qIn = 0, qOut = 0, lIn = 0, lDiff = 0;
            const size_t q = std::max<size_t>(1, blocks.size() / 20);
            for (size_t i = 0; i < q; ++i) {
                const SampleRange r{blocks[i].second, blocks[i].second + blk};
                qIn += energy(clean, r);
                qOut += energy(out, r);
            }
            for (size_t i = blocks.size() - blocks.size() / 2; i < blocks.size(); ++i) {
                const SampleRange r{blocks[i].second, blocks[i].second + blk};
                lIn += energy(clean, r);
                lDiff += diffEnergy(out, clean, r);
            }
            std::printf("  %s, reduce %2.0f dB: quietest 5%% %+5.1f dB; louder half changed by %.1f dB relative to it\n",
                        useRoom ? "room tone" : "learnt", reduce, db(qOut) - db(qIn), db(lDiff) - db(lIn));
            if (!outDir.empty() && reduce == 12.0f && useRoom) tools::writeWav(outDir + "/" + name + "-c-noise-reduced-12dB.wav", out, 24);
        }
    }
    return 0;
}
