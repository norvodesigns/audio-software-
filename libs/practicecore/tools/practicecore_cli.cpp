// practicecore-cli: run the Practice analysis outside the app.
//
//   practicecore-cli score  <score.musicxml|.mxl|.xml>
//   practicecore-cli analyse <recording.wav> <score> [--part N] [--ref 441] [--fixed] [--json out.json]
//                            [--suggestions out.json] [--coach-request out.json] [--quiet]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

#include "Wav.h"
#include "practicecore/MusicXml.h"
#include "practicecore/Practice.h"
#include "practicecore/Report.h"

using namespace practicecore;

namespace {

int usage() {
    std::fprintf(stderr,
                 "usage:\n"
                 "  practicecore-cli score <score.musicxml|.mxl> [--notes]\n"
                 "  practicecore-cli analyse <recording.wav> <score> [--part N] [--ref HZ] [--fixed]\n"
                 "                   [--json FILE] [--suggestions FILE] [--coach-request FILE] [--quiet]\n");
    return 2;
}

bool writeFile(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    f << text;
    return static_cast<bool>(f);
}

bool loadScore(const std::string& path, Score& score) {
    ImportResult r = importMusicXmlFile(path);
    for (const auto& w : r.warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
    if (!r.ok) {
        std::fprintf(stderr, "error: %s\n", r.error.c_str());
        return false;
    }
    score = std::move(r.score);
    return true;
}

int cmdScore(const std::string& path, bool notesCsv) {
    Score s;
    if (!loadScore(path, s)) return 1;
    if (notesCsv) {
        // Machine-readable dump for evaluation scripts.
        std::printf("order");
        for (int m : s.unfoldedOrder()) std::printf(",%d", m);
        std::printf("\nmeasure_start_q");
        for (const auto& m : s.measures) std::printf(",%.6f", m.startQ);
        std::printf("\nmeasure_length_q");
        for (const auto& m : s.measures) std::printf(",%.6f", m.lengthQ);
        std::printf("\nindex,part,measure,onset_q,duration_q,midi,name,grace,tie_continuation\n");
        for (const auto& n : s.notes)
            std::printf("%d,%d,%d,%.6f,%.6f,%d,%s,%d,%d\n", n.index, n.part, n.measure, n.onsetQ, n.durationQ,
                        n.sounding.midi(), n.written.name().c_str(), n.grace ? 1 : 0, n.tieContinuation ? 1 : 0);
        return 0;
    }
    std::printf("%s%s%s\n", s.title.c_str(), s.movement.empty() ? "" : " / ", s.movement.c_str());
    if (!s.composer.empty()) std::printf("by %s\n", s.composer.c_str());
    std::printf("%zu parts, %zu measures, %zu notes, %d pages%s\n", s.parts.size(), s.measures.size(), s.notes.size(),
                s.pageCount, s.hasPageBreaks ? "" : " (no page breaks in file)");
    for (size_t p = 0; p < s.parts.size(); ++p) {
        const auto ev = s.events(static_cast<int>(p));
        std::printf("  part %zu: %s (%zu events)%s\n", p, s.parts[p].name.c_str(), ev.size(),
                    static_cast<int>(p) == s.defaultPart() ? " [default]" : "");
    }
    const auto order = s.unfoldedOrder();
    std::printf("performance order (%zu measures):", order.size());
    for (size_t i = 0; i < order.size() && i < 200; ++i) {
        const auto& m = s.measures[static_cast<size_t>(order[i])];
        std::printf(" %s", m.number.empty() ? std::to_string(m.displayNumber).c_str() : m.number.c_str());
    }
    std::printf("%s\n", order.size() > 200 ? " ..." : "");
    return 0;
}

int cmdAnalyse(int argc, char** argv) {
    if (argc < 4) return usage();
    const std::string audioPath = argv[2], scorePath = argv[3];
    PracticeOptions opt;
    std::string jsonOut, suggestionsOut, coachOut;
    bool quiet = false;
    for (int i = 4; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--part") opt.part = std::atoi(next().c_str());
        else if (a == "--ref") opt.referenceHz = std::atof(next().c_str());
        else if (a == "--fixed") opt.style = pitchcore::TargetStyle::Fixed;
        else if (a == "--json") jsonOut = next();
        else if (a == "--suggestions") suggestionsOut = next();
        else if (a == "--coach-request") coachOut = next();
        else if (a == "--quiet") quiet = true;
        else if (a == "--set") {
            // Tuning knobs for evaluation: --set name=value (alignment and measurement options).
            const std::string kv = next();
            const auto eq = kv.find('=');
            if (eq == std::string::npos) return usage();
            const std::string k = kv.substr(0, eq);
            const double v = std::atof(kv.c_str() + eq + 1);
            auto& al = opt.align;
            if (k == "matchThreshold") al.matchThreshold = v;
            else if (k == "observationScale") al.observationScale = v;
            else if (k == "f0Weight") al.f0Weight = v;
            else if (k == "advanceCost") al.advanceCost = v;
            else if (k == "onsetBonus") al.onsetBonus = v;
            else if (k == "repeatedNoteCost") al.repeatedNoteCost = v;
            else if (k == "skipCost") al.skipCost = v;
            else if (k == "structuralJumpCost") al.structuralJumpCost = v;
            else if (k == "restartCost") al.restartCost = v;
            else if (k == "restartAfterBreakCost") al.restartAfterBreakCost = v;
            else if (k == "midMeasureExtraCost") al.midMeasureExtraCost = v;
            else if (k == "garbageMatch") al.garbageMatch = v;
            else if (k == "garbageRelative") al.garbageRelative = v;
            else if (k == "toGarbageCost") al.toGarbageCost = v;
            else if (k == "fromGarbageCost") al.fromGarbageCost = v;
            else if (k == "durationWeight") al.durationWeight = v;
            else if (k == "wrongNoteCents") opt.wrongNoteCents = v;
            else { std::fprintf(stderr, "unknown option %s\n", k.c_str()); return 2; }
        }
        else return usage();
    }
    if (opt.style == pitchcore::TargetStyle::Fixed) opt.fixedTuning.referenceHz = opt.referenceHz;

    Score score;
    if (!loadScore(scorePath, score)) return 1;
    wav::Audio audio;
    std::string err;
    if (!wav::read(audioPath, audio, &err)) {
        std::fprintf(stderr, "error: %s: %s\n", audioPath.c_str(), err.c_str());
        return 1;
    }
    std::vector<const float*> ptrs;
    for (auto& c : audio.channels) ptrs.push_back(c.data());
    int lastPct = -1;
    auto progress = [&](double f) {
        const int pct = static_cast<int>(f * 100);
        if (!quiet && pct / 10 != lastPct / 10) std::fprintf(stderr, "\r%3d%%", pct);
        lastPct = pct;
        return true;
    };
    const PracticeReport rep = analysePractice(ptrs.data(), static_cast<int>(ptrs.size()), audio.numSamples(),
                                               audio.sampleRate, score, opt, nullptr, progress);
    if (!quiet) std::fprintf(stderr, "\r     \r");

    if (!jsonOut.empty() && !writeFile(jsonOut, toJson(rep, score))) std::fprintf(stderr, "cannot write %s\n", jsonOut.c_str());
    if (!suggestionsOut.empty()) {
        std::string s = "[";
        bool first = true;
        for (const auto& p : pitchSuggestions(rep)) {
            if (!first) s += ",";
            first = false;
            char buf[512];
            std::snprintf(buf, sizeof buf,
                          "{\"start\":%lld,\"end\":%lld,\"note\":\"%s\",\"targetCents\":%.1f,\"measuredCents\":%.1f,"
                          "\"deviationCents\":%.1f,\"shiftCents\":%.1f,\"severity\":\"%s\",\"direction\":%d,"
                          "\"possiblyExpressive\":%s}",
                          static_cast<long long>(p.start), static_cast<long long>(p.end), jsonEscape(p.noteName).c_str(),
                          p.targetCents, p.measuredCents, p.deviationCents, p.suggestedShiftCents,
                          pitchcore::severityId(p.severity), p.direction, p.possiblyExpressive ? "true" : "false");
            s += buf;
        }
        s += "]";
        writeFile(suggestionsOut, s);
    }
    if (!coachOut.empty()) writeFile(coachOut, anthropicMessagesBody(buildCoachingRequest(rep, score)));

    const auto& sm = rep.summary;
    std::printf("%s - %s, key %s, %.1f s\n", sm.title.c_str(), sm.partName.c_str(), sm.keyName.c_str(), sm.durationSeconds);
    std::printf("played %d/%d notes (coverage %.0f%%), %d passes, %d judged, %d wrong, %d missed\n", sm.notesPlayed,
                sm.notesInScore, sm.scoreCoverage * 100, sm.passes, sm.notesJudged, sm.wrongNotes, sm.missedNotes);
    std::printf("within 10 c: %.0f%%, within 20 c: %.0f%%, mean |dev| %.1f c, player's A = %.2f Hz\n",
                sm.shareWithin10 * 100, sm.shareWithin20 * 100, sm.meanAbsCents, sm.estimatedReferenceHz);
    for (size_t i = 0; i < rep.alignment.passes.size(); ++i) {
        const auto& p = rep.alignment.passes[i];
        std::printf("  pass %zu: %s, %.2f-%.2f s\n", i + 1, barRangeLabel(score, p.firstMeasure, p.lastMeasure).c_str(),
                    p.startFrame * rep.hopSamples / rep.sampleRate, p.endFrame * rep.hopSamples / rep.sampleRate);
    }
    std::printf("\nFindings:\n");
    for (const auto& f : rep.findings)
        std::printf("  [%s] %s%s\n      %s\n      -> %s\n", f.kind.c_str(), f.title.c_str(),
                    f.possiblyExpressive ? " (possibly expressive)" : "", f.evidence.c_str(), f.action.c_str());
    std::printf("\n%s\n", coachingText(rep).c_str());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string cmd = argv[1];
    try {
        if (cmd == "score") return cmdScore(argv[2], argc > 3 && std::strcmp(argv[3], "--notes") == 0);
        if (cmd == "analyse" || cmd == "analyze") return cmdAnalyse(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return usage();
}
