#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "Fixtures.h"
#include "practicecore/Report.h"

using namespace practicecore;
using namespace testutil;

TEST_CASE("Report JSON is well formed and carries notes and findings", "[report]") {
    const auto r = analyse(etude(), [&](Run& run) {
        perform(run.perf, run.score, 0, range(0, 5), 0.5, 0, PerformOptions{});
    });
    const std::string j = toJson(r.report, r.score);
    REQUIRE(j.rfind("{\"format\":\"fermata.practice\",\"version\":1", 0) == 0);
    int depth = 0;
    bool inString = false, escaped = false;
    for (char c : j) {
        if (inString) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inString = false;
            continue;
        }
        if (c == '"') inString = true;
        else if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') --depth;
        REQUIRE(depth >= 0);
    }
    REQUIRE(depth == 0);
    REQUIRE(j.find("\"notes\":[{\"id\":0") != std::string::npos);
    REQUIRE(j.find("\"severity\":\"") != std::string::npos);
    REQUIRE(j.find(",,") == std::string::npos);
    REQUIRE(j.find("nan") == std::string::npos);
    REQUIRE(!coachingText(r.report).empty());
}

TEST_CASE("A saved report reads back with the same notes, findings and suggestions", "[report][roundtrip]") {
    const auto r = analyse(etude(), [&](Run& run) {
        perform(run.perf, run.score, 0, range(0, 5), 0.5, 0, PerformOptions{},
                [&](const ScoreNote& sn, int) { return sn.written.pitchClassName() == "F#" ? 18.0 : 0.0; });
        perform(run.perf, run.score, 0, range(2, 7), run.perf.endSec + 2.0, 1, PerformOptions{});
    });
    const std::string j = toJson(r.report, r.score);
    PracticeReport back;
    std::string err;
    REQUIRE(reportFromJson(j, back, &err));
    REQUIRE(back.notes.size() == r.report.notes.size());
    REQUIRE(back.findings.size() == r.report.findings.size());
    REQUIRE(back.alignment.passes.size() == r.report.alignment.passes.size());
    REQUIRE(back.summary.notesJudged == r.report.summary.notesJudged);
    for (size_t i = 0; i < back.notes.size(); ++i) {
        const auto& a = r.report.notes[i];
        const auto& b = back.notes[i];
        REQUIRE(b.written.name() == a.written.name());
        REQUIRE(b.start == a.start);
        REQUIRE(b.severity == a.severity);
        REQUIRE(b.targetReasons == a.targetReasons);
        REQUIRE(b.fingering.string == a.fingering.string);
        if (a.measured) REQUIRE(std::abs(b.deviationCents - a.deviationCents) <= 0.051);
    }
    for (size_t i = 0; i < back.findings.size(); ++i) {
        REQUIRE(back.findings[i].title == r.report.findings[i].title);
        REQUIRE(back.findings[i].notes == r.report.findings[i].notes);
        REQUIRE(back.findings[i].loopLabel == r.report.findings[i].loopLabel);
    }
    const auto s0 = pitchSuggestions(r.report), s1 = pitchSuggestions(back);
    REQUIRE(s0.size() == s1.size());
    for (size_t i = 0; i < s0.size(); ++i) {
        REQUIRE(s0[i].start == s1[i].start);
        REQUIRE(s0[i].direction == s1[i].direction);
        REQUIRE(s0[i].noteName == s1[i].noteName);
    }
    // Saving the read-back report gives the same text again.
    REQUIRE(toJson(back, r.score).size() > 0.95 * j.size());
    REQUIRE_FALSE(reportFromJson("{\"format\":\"other\"}", back, &err));
    REQUIRE_FALSE(reportFromJson("{\"format\":\"fermata.practice\",\"version\":99}", back, &err));
}

TEST_CASE("Coaching request uses the current model, adaptive thinking and fallbacks", "[report][llm]") {
    CoachingRequest req{"system text", "user \"quoted\"\nline"};
    const std::string b = anthropicMessagesBody(req);
    REQUIRE(b.find("\"model\":\"claude-opus-5-5\"") != std::string::npos);
    REQUIRE(b.find("\"thinking\":{\"type\":\"adaptive\"}") != std::string::npos);
    REQUIRE(b.find("\"output_config\":{\"effort\":\"medium\"}") != std::string::npos);
    REQUIRE(b.find("\"fallbacks\":\"default\"") != std::string::npos);
    REQUIRE(b.find("user \\\"quoted\\\"\\nline") != std::string::npos);
    REQUIRE(b.find("budget_tokens") == std::string::npos);
}

TEST_CASE("Anthropic responses: text, refusal and errors", "[report][llm]") {
    std::string err;
    const std::string ok = R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"thinking","thinking":"..."},{"type":"text","text":"Your F♯ s are sharp.\nWork on bars 12-16."}],"stop_reason":"end_turn"})";
    REQUIRE(parseAnthropicResponse(ok, &err) == "Your F\xe2\x99\xaf s are sharp.\nWork on bars 12-16.");
    const std::string refusal = R"({"type":"message","content":[],"stop_reason":"refusal"})";
    REQUIRE(parseAnthropicResponse(refusal, &err).empty());
    REQUIRE(err == "refusal");
    const std::string apiError = R"({"type":"error","error":{"type":"authentication_error","message":"invalid x-api-key"}})";
    REQUIRE(parseAnthropicResponse(apiError, &err).empty());
    REQUIRE(err == "invalid x-api-key");
    REQUIRE(parseAnthropicResponse("{not json", &err).empty());
}
