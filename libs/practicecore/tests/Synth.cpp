#include "Synth.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <sstream>

namespace testutil {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

XNote n(const char* name, int duration) {
    XNote x;
    x.duration = duration;
    if (name[0] == 'r') {
        x.rest = true;
        return x;
    }
    x.step = name[0];
    int i = 1;
    while (name[i] == '#') { ++x.alter; ++i; }
    while (name[i] == 'b') { --x.alter; ++i; }
    x.octave = name[i] - '0';
    return x;
}

std::string toMusicXml(const XScore& s) {
    std::ostringstream o;
    o << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      << "<score-partwise version=\"4.0\"><work><work-title>" << s.title << "</work-title></work>"
      << "<part-list><score-part id=\"P1\"><part-name>Violin</part-name></score-part></part-list><part id=\"P1\">";
    for (size_t m = 0; m < s.measures.size(); ++m) {
        const XMeasure& x = s.measures[m];
        o << "<measure number=\"" << (m + 1) << "\">";
        if (x.newPage) o << "<print new-page=\"yes\"/>";
        if (x.repeatStart || x.ending) {
            o << "<barline location=\"left\">";
            if (x.ending) o << "<ending number=\"" << x.ending << "\" type=\"start\"/>";
            if (x.repeatStart) o << "<repeat direction=\"forward\"/>";
            o << "</barline>";
        }
        if (m == 0 || x.fifths != 99) {
            o << "<attributes>";
            if (m == 0) o << "<divisions>" << s.divisions << "</divisions>";
            o << "<key><fifths>" << (m == 0 && x.fifths == 99 ? s.fifths : x.fifths) << "</fifths><mode>"
              << (m == 0 && x.fifths == 99 ? s.mode : x.mode) << "</mode></key>";
            if (m == 0)
                o << "<time><beats>" << s.beats << "</beats><beat-type>" << s.beatType
                  << "</beat-type></time><clef><sign>G</sign><line>2</line></clef>";
            o << "</attributes>";
            if (m == 0)
                o << "<direction placement=\"above\"><direction-type><metronome><beat-unit>quarter</beat-unit>"
                  << "<per-minute>" << s.tempo << "</per-minute></metronome></direction-type><sound tempo=\""
                  << s.tempo << "\"/></direction>";
        }
        for (const XNote& nn : x.notes) {
            o << "<note>";
            if (nn.chord) o << "<chord/>";
            if (nn.rest) o << "<rest/>";
            else {
                o << "<pitch><step>" << nn.step << "</step>";
                if (nn.alter) o << "<alter>" << nn.alter << "</alter>";
                o << "<octave>" << nn.octave << "</octave></pitch>";
            }
            o << "<duration>" << nn.duration << "</duration><voice>1</voice>";
            if (nn.fingering >= 0 || nn.string > 0) {
                o << "<notations><technical>";
                if (nn.fingering >= 0) o << "<fingering>" << nn.fingering << "</fingering>";
                if (nn.string > 0) o << "<string>" << nn.string << "</string>";
                o << "</technical></notations>";
            }
            o << "</note>";
        }
        if (x.repeatEnd || x.endingStop) {
            o << "<barline location=\"right\">";
            if (x.ending && x.endingStop) o << "<ending number=\"" << x.ending << "\" type=\"stop\"/>";
            if (x.repeatEnd) o << "<repeat direction=\"backward\"/>";
            o << "</barline>";
        }
        o << "</measure>";
    }
    o << "</part></score-partwise>\n";
    return o.str();
}

std::vector<float> renderViolin(const std::vector<SynthNote>& notes, double totalSec, const SynthOptions& opt) {
    const double sr = opt.sampleRate;
    const size_t N = static_cast<size_t>(totalSec * sr);
    std::vector<float> out(N, 0.0f);
    std::mt19937 rng(opt.seed);
    std::normal_distribution<double> gauss(0.0, 1.0);

    // Body resonances (rough violin body response) applied per harmonic.
    auto body = [](double hz) {
        const double peaks[][3] = {{280, 0.9, 60}, {460, 1.0, 90}, {1000, 0.6, 250}, {2800, 0.8, 700}, {4500, 0.4, 900}};
        double g = 0.18;
        for (const auto& p : peaks) {
            const double d = (hz - p[0]) / p[2];
            g += p[1] * std::exp(-0.5 * d * d);
        }
        return g;
    };

    for (const SynthNote& sn : notes) {
        const size_t s0 = static_cast<size_t>(std::max(0.0, sn.startSec) * sr);
        const size_t len = static_cast<size_t>(sn.durationSec * sr);
        const double amp = 0.12 * std::pow(10.0, sn.gainDb / 20.0);
        const double f0 = 440.0 * std::exp2((sn.cents - 6900.0) / 1200.0);
        const int H = std::max(1, std::min(30, static_cast<int>(9000.0 / f0)));
        std::vector<double> ha(static_cast<size_t>(H)), phase(static_cast<size_t>(H));
        for (int h = 1; h <= H; ++h) {
            ha[static_cast<size_t>(h - 1)] = body(h * f0) / std::pow(h, 0.85);
            phase[static_cast<size_t>(h - 1)] = 2 * kPi * (static_cast<double>(rng() % 1000) / 1000.0);
        }
        double norm = 0;
        for (double a : ha) norm += a * a;
        norm = 1.0 / std::sqrt(norm);
        const double attack = 0.035, release = 0.045;
        double vibPhase = 0.0, noiseLp = 0.0;
        for (size_t i = 0; i < len && s0 + i < N; ++i) {
            const double t = static_cast<double>(i) / sr;
            double env = std::min(1.0, t / attack) * std::min(1.0, (sn.durationSec - t) / release);
            env = std::max(0.0, env);
            const double vibAmt = std::clamp((t - sn.vibratoDelaySec) / 0.2, 0.0, 1.0);
            vibPhase += 2 * kPi * sn.vibratoRateHz / sr;
            double c = sn.vibratoDepthCents * vibAmt * std::sin(vibPhase) + sn.driftCents * (t / sn.durationSec);
            if (sn.glideInCents != 0.0 && t < 0.04) c += sn.glideInCents * (1.0 - t / 0.04);
            const double f = f0 * std::exp2(c / 1200.0);
            double v = 0.0;
            for (int h = 1; h <= H; ++h) {
                double& ph = phase[static_cast<size_t>(h - 1)];
                ph += 2 * kPi * f * h / sr;
                if (ph > 2 * kPi) ph -= 2 * kPi;
                v += ha[static_cast<size_t>(h - 1)] * std::sin(ph);
            }
            noiseLp += 0.25 * (gauss(rng) - noiseLp);
            const double noise = std::pow(10.0, opt.noiseDb / 20.0) * noiseLp * (1.0 + 3.0 * std::max(0.0, 1.0 - t / 0.06));
            out[s0 + i] += static_cast<float>(amp * env * (v * norm + noise));
        }
    }
    // Room: a few feedback combs (Schroeder-style), mixed in.
    if (opt.roomMix > 0.0) {
        const int delays[] = {1557, 1617, 1491, 1422};
        std::vector<float> wet(N, 0.0f);
        for (int d : delays) {
            std::vector<float> buf(static_cast<size_t>(d), 0.0f);
            size_t idx = 0;
            for (size_t i = 0; i < N; ++i) {
                const float y = buf[idx];
                buf[idx] = out[i] + 0.78f * y;
                idx = (idx + 1) % buf.size();
                wet[i] += 0.25f * y;
            }
        }
        for (size_t i = 0; i < N; ++i) out[i] += static_cast<float>(opt.roomMix) * wet[i];
    }
    // Low noise floor (room/preamp).
    for (size_t i = 0; i < N; ++i) out[i] += static_cast<float>(1e-4 * gauss(rng));
    return out;
}

void perform(Performance& perf, const practicecore::Score& score, int part, const std::vector<int>& order,
             double startSec, int pass, const PerformOptions& o,
             const std::function<double(const practicecore::ScoreNote&, int)>& plant) {
    std::mt19937 rng(o.seed + static_cast<uint32_t>(pass) * 101u);
    std::uniform_real_distribution<double> uni(-1.0, 1.0);
    const double refOffset = 1200.0 * std::log2(o.referenceHz / 440.0);
    double t = startSec;
    for (int m : order) {
        const auto& meas = score.measures[static_cast<size_t>(m)];
        const double secPerQ = 60.0 / o.qpm * (1.0 + o.rubato * uni(rng));
        for (const auto& sn : score.notes) {
            if (sn.part != part || sn.measure != m || sn.tieContinuation || sn.grace) continue;
            const double on = t + (sn.onsetQ - meas.startQ) * secPerQ;
            const double dur = sn.durationQ * secPerQ;
            const double planted = plant ? plant(sn, pass) : 0.0;
            SynthNote x;
            x.startSec = on;
            x.durationSec = dur * o.legato;
            x.cents = 100.0 * sn.sounding.midi() + refOffset + planted;
            x.vibratoRateHz = 5.2 + 0.8 * uni(rng);
            x.vibratoDepthCents = dur > 0.4 ? 12.0 + 4.0 * uni(rng) : 4.0;
            x.gainDb = 2.0 * uni(rng);
            perf.synth.push_back(x);
            PlayedNote p;
            p.scoreNote = sn.index;
            p.measure = m;
            p.pass = pass;
            p.startSec = on;
            p.endSec = on + x.durationSec;
            p.cents = x.cents;
            p.planted = planted;
            perf.truth.push_back(p);
        }
        t += meas.lengthQ * secPerQ;
    }
    perf.endSec = std::max(perf.endSec, t);
}

}  // namespace testutil
