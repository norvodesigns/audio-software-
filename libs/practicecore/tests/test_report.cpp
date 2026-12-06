#include <catch2/catch_test_macros.hpp>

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
