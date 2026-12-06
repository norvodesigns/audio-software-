// pitchcore-cli: analyse and correct WAV files from the command line (development and QA tool).
//
//   pitchcore-cli analyze in.wav [options] [--json analysis.json] [--report notes.json]
//   pitchcore-cli correct in.wav out.wav [options] [--edit edit.json] [--pcm24]
//
// Options:
//   --preset violin|viola|cello|voice   analysis preset (default violin)
//   --ref 441                           reference A in Hz
//   --temperament adaptive|<id>         adaptive context model (default) or a fixed tuning table:
//                                       equal, pythagorean, just-major, just-minor, meantone-1/4, ...
//   --root C                            root of a fixed temperament
//   --key "D major" | "Bb minor"        key of the piece (default: estimated, with modulations)
//   --lock                              lock to the reference A instead of following the player
//   --piano                             pull long notes toward equal temperament
//   --amount 1  --vibrato 1  --drift 0  --tolerance 0  --transition 40   correction settings
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "WavFile.h"
#include "pitchcore/pitchcore.h"

using namespace pitchcore;

namespace {

int usage() {
    std::fprintf(stderr,
                 "usage:\n"
                 "  pitchcore-cli analyze in.wav [options] [--json analysis.json]\n"
                 "  pitchcore-cli correct in.wav out.wav [options] [--edit edit.json] [--pcm24]\n"
                 "options: --preset violin|viola|cello|voice  --ref 441  --temperament adaptive|<id>  --root C\n"
                 "         --key \"D major\"  --lock  --piano  --amount 1  --vibrato 1  --drift 0  --tolerance 0\n"
                 "         --transition 40  --report notes.json (per-note results)\n"
                 "temperaments:");
    for (auto t : allTemperaments()) std::fprintf(stderr, " %s", temperamentId(t));
    std::fprintf(stderr, "\n");
    return 2;
}

bool parseSpelling(const std::string& s, Spelling& out) {
    if (s.empty() || s[0] < 'A' || s[0] > 'G') return false;
    int acc = 0;
    for (size_t i = 1; i < s.size(); ++i) {
        if (s[i] == '#') ++acc;
        else if (s[i] == 'b') --acc;
        else return false;
    }
    out = Spelling{s[0], acc};
    return std::abs(acc) <= 2;
}

/// "D major", "D", "Bb minor", "F#m", "c#" (lower case = minor).
bool parseKey(std::string s, KeyContext& key) {
    bool minor = false;
    auto endsWith = [&](const std::string& suffix) {
        return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    if (endsWith(" minor")) { minor = true; s.resize(s.size() - 6); }
    else if (endsWith(" major")) s.resize(s.size() - 6);
    else if (endsWith("m") && s.size() > 1) { minor = true; s.pop_back(); }
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'g') { minor = true; s[0] = static_cast<char>(s[0] - 'a' + 'A'); }
    Spelling tonic;
    if (!parseSpelling(s, tonic)) return false;
    key.tonic = tonic;
    key.minor = minor;
    return true;
}

struct Options {
    std::vector<std::string> positional;
    AnalysisSettings analysis = AnalysisSettings::violin();
    PitchEdit edit;
    std::string jsonPath, editPath, reportPath;
    int bits = 32;
};

bool parse(int argc, char** argv, Options& o) {
    auto& s = o.edit.settings;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](std::string& v) {
            if (i + 1 >= argc) return false;
            v = argv[++i];
            return true;
        };
        std::string v;
        if (a == "--lock") s.targets.followPlayer = false;
        else if (a == "--piano") s.targets.withPiano = true;
        else if (a == "--pcm24") o.bits = 24;
        else if (a.rfind("--", 0) != 0) o.positional.push_back(a);
        else if (!next(v)) { std::fprintf(stderr, "missing value for %s\n", a.c_str()); return false; }
        else if (a == "--preset") {
            if (v == "violin") o.analysis = AnalysisSettings::violin();
            else if (v == "viola") o.analysis = AnalysisSettings::viola();
            else if (v == "cello") o.analysis = AnalysisSettings::cello();
            else if (v == "voice") o.analysis = AnalysisSettings::voice();
            else { std::fprintf(stderr, "unknown preset %s\n", v.c_str()); return false; }
        } else if (a == "--ref") s.tuning.referenceHz = std::atof(v.c_str());
        else if (a == "--temperament") {
            if (v == "adaptive") s.targets.style = TargetStyle::Adaptive;
            else if (temperamentFromId(v, s.tuning.temperament)) s.targets.style = TargetStyle::Fixed;
            else { std::fprintf(stderr, "unknown temperament %s\n", v.c_str()); return false; }
        } else if (a == "--root") {
            const int pc = pitchClassFromName(v);
            if (pc < 0) { std::fprintf(stderr, "unknown root %s\n", v.c_str()); return false; }
            s.tuning.root = pc;
        } else if (a == "--key") {
            KeyRegion r;
            if (!parseKey(v, r.key)) { std::fprintf(stderr, "cannot read key '%s'\n", v.c_str()); return false; }
            s.targets.keys = {r};
        } else if (a == "--amount") s.amount = std::atof(v.c_str());
        else if (a == "--vibrato") s.vibratoScale = std::atof(v.c_str());
        else if (a == "--drift") s.driftCorrection = std::atof(v.c_str());
        else if (a == "--tolerance") s.toleranceCents = std::atof(v.c_str());
        else if (a == "--transition") s.transitionMs = std::atof(v.c_str());
        else if (a == "--json") o.jsonPath = v;
        else if (a == "--edit") o.editPath = v;
        else if (a == "--report") o.reportPath = v;
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return false; }
    }
    if (!(s.tuning.referenceHz > 300.0 && s.tuning.referenceHz < 600.0)) {
        std::fprintf(stderr, "reference A out of range\n");
        return false;
    }
    return true;
}

std::string timeString(double seconds) {
    char b[32];
    const int m = static_cast<int>(seconds / 60.0);
    std::snprintf(b, sizeof b, "%d:%06.3f", m, seconds - 60.0 * m);
    return b;
}

std::string noteName(const ResolvedNote& r) {
    const int octave = r.targetMidi / 12 - 1;
    return (r.spelling.known() ? r.spelling.name() : midiNoteName(r.targetMidi)) +
           (r.spelling.known() ? std::to_string(octave) : std::string());
}

const char* arrow(const Judgement& j) {
    if (j.severity == Severity::Uncertain) return "  ?";
    if (j.severity == Severity::InTune) return "  .";
    if (j.severity == Severity::Noticeable) return j.direction > 0 ? " v " : " ^ ";
    return j.direction > 0 ? " vv" : " ^^";
}

void report(const Analysis& a, const CorrectionCurve& curve, const std::vector<NoteAssessment>& assessed,
            const CorrectionSettings& s) {
    std::printf("Reference A=%.2f Hz, %s targets, %s\n", s.tuning.referenceHz,
                s.targets.style == TargetStyle::Adaptive ? "adaptive (key, scale degree, intervals)"
                                                         : temperamentDisplayName(s.tuning.temperament),
                s.targets.followPlayer ? "following the player's reference" : "locked to the reference");
    std::printf("Key%s:", curve.keysEstimated ? " (estimated)" : "");
    for (const auto& k : curve.keys) std::printf(" %s", k.name().c_str());
    std::printf("\n\n");
    std::printf("   #  start      length  note   target   played   rel.dev  vs A    ref   vib Hz/c   conf  \n");
    for (size_t i = 0; i < a.notes.size(); ++i) {
        const Note& n = a.notes[i];
        const ResolvedNote& r = curve.notes[i];
        const NoteAssessment& x = assessed[i];
        std::printf("%4zu  %s  %5.3f  %-5s %8.1f %8.1f   %+6.1f %+6.1f %+5.1f  %4.1f/%-4.0f  %4.2f %s%s\n", i,
                    timeString(static_cast<double>(n.start) / a.sampleRate).c_str(),
                    static_cast<double>(n.end - n.start) / a.sampleRate, noteName(r).c_str(), r.targetCents,
                    n.centerCents, x.judgement.deviationCents, x.absoluteDeviationCents, x.referenceCents,
                    static_cast<double>(n.vibratoRateHz), static_cast<double>(n.vibratoDepthCents),
                    static_cast<double>(n.confidence), arrow(x.judgement), n.correctable ? "" : "  (not correctable)");
    }
    const auto summary = summarizeIntonation(assessed, a.sampleRate);
    auto line = [](const IntonationTrend& t) {
        std::printf("  %-12s n=%3d  mean %+5.1f c  spread %4.1f  sharp %d flat %d in tune %d%s\n", t.label.c_str(), t.count,
                    t.meanCents, t.spreadCents, t.sharpCount, t.flatCount, t.inTuneCount,
                    t.systematic ? "  <- systematic" : "");
    };
    std::printf("\nOverall (relative to the other notes):\n");
    line(summary.overall);
    std::printf("By note:\n");
    for (const auto& t : summary.byPitchClass) line(t);
}

/// Per-note results as JSON (for QA scripts).
void writeReport(const std::string& path, const Analysis& a, const CorrectionCurve& curve,
                 const std::vector<NoteAssessment>& assessed) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "{\"sampleRate\":%.17g,\"keys\":[", a.sampleRate);
    for (size_t k = 0; k < curve.keys.size(); ++k) std::fprintf(f, "%s\"%s\"", k ? "," : "", curve.keys[k].name().c_str());
    std::fprintf(f, "],\"keysEstimated\":%s,\"notes\":[\n", curve.keysEstimated ? "true" : "false");
    for (size_t i = 0; i < a.notes.size(); ++i) {
        const Note& n = a.notes[i];
        const ResolvedNote& r = curve.notes[i];
        const NoteAssessment& x = assessed[i];
        std::fprintf(f,
                     "%s{\"start\":%lld,\"end\":%lld,\"center\":%.4f,\"midi\":%d,\"spelling\":\"%s\",\"degree\":%d,"
                     "\"target\":%.4f,\"shift\":%.4f,\"relDev\":%.4f,\"absDev\":%.4f,\"reference\":%.4f,"
                     "\"severity\":\"%s\",\"confidence\":%.3f,\"vibratoRate\":%.3f,\"vibratoDepth\":%.3f,"
                     "\"drift\":%.3f,\"correctable\":%s,\"reasons\":%u}",
                     i ? ",\n" : "", static_cast<long long>(n.start), static_cast<long long>(n.end), n.centerCents, r.targetMidi,
                     r.spelling.known() ? r.spelling.name().c_str() : "", r.scaleDegree, r.targetCents, r.centerShiftCents,
                     x.judgement.deviationCents, x.absoluteDeviationCents, x.referenceCents, severityId(x.judgement.severity),
                     static_cast<double>(n.confidence), static_cast<double>(n.vibratoRateHz),
                     static_cast<double>(n.vibratoDepthCents), static_cast<double>(n.driftCents),
                     n.correctable ? "true" : "false", r.targetReasons);
    }
    std::fprintf(f, "\n]}\n");
    std::fclose(f);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string command = argv[1];
    Options o;
    if (!parse(argc, argv, o)) return usage();
    const bool correct = command == "correct";
    if (!(command == "analyze" || correct) || o.positional.size() != (correct ? 2u : 1u)) return usage();

    tools::AudioData in;
    std::string err;
    if (!tools::readWav(o.positional[0], in, &err)) {
        std::fprintf(stderr, "cannot read %s: %s\n", o.positional[0].c_str(), err.c_str());
        return 1;
    }
    const auto ptrs = in.pointers();
    const int numChannels = static_cast<int>(in.channels.size());
    const auto numSamples = static_cast<SampleIndex>(in.numSamples());
    std::printf("%s: %.1f s, %d ch, %.0f Hz\n", o.positional[0].c_str(), static_cast<double>(numSamples) / in.sampleRate,
                numChannels, in.sampleRate);

    auto t0 = std::chrono::steady_clock::now();
    const Analysis analysis = analyze(ptrs.data(), numChannels, numSamples, in.sampleRate, o.analysis);
    auto t1 = std::chrono::steady_clock::now();
    std::printf("Analysed in %.2f s: %zu notes\n", std::chrono::duration<double>(t1 - t0).count(), analysis.notes.size());
    if (!o.jsonPath.empty()) std::ofstream(o.jsonPath, std::ios::binary) << toJson(analysis);

    t0 = std::chrono::steady_clock::now();
    const CorrectionCurve curve = buildCorrectionCurve(analysis, o.edit);
    t1 = std::chrono::steady_clock::now();
    std::printf("Correction curve (targets, keys, per-frame shifts) built in %.1f ms\n",
                1000.0 * std::chrono::duration<double>(t1 - t0).count());
    const auto assessed = assessNotes(analysis, o.edit.settings.tuning, o.edit.settings.targets);
    report(analysis, curve, assessed, o.edit.settings);
    if (!o.reportPath.empty()) writeReport(o.reportPath, analysis, curve, assessed);

    if (correct) {
        tools::AudioData out;
        out.sampleRate = in.sampleRate;
        out.channels.assign(in.channels.size(), std::vector<float>(in.numSamples()));
        std::vector<float*> dest;
        for (auto& c : out.channels) dest.push_back(c.data());
        t0 = std::chrono::steady_clock::now();
        renderAll(ptrs.data(), numChannels, analysis, o.edit, dest.data());
        t1 = std::chrono::steady_clock::now();
        std::printf("\nRendered in %.2f s\n", std::chrono::duration<double>(t1 - t0).count());
        if (!tools::writeWav(o.positional[1], out, o.bits, &err)) {
            std::fprintf(stderr, "cannot write %s: %s\n", o.positional[1].c_str(), err.c_str());
            return 1;
        }
        if (!o.editPath.empty()) std::ofstream(o.editPath, std::ios::binary) << toJson(o.edit);
    }
    return 0;
}
