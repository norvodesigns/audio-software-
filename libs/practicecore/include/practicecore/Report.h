// practicecore: JSON form of a practice report (UI data, history), plus coaching text.
#pragma once

#include <string>

#include "practicecore/Practice.h"

namespace practicecore {

/// Full report as JSON (format "fermata.practice", version PracticeReport::kFormatVersion).
/// Sample positions are integers at report.sampleRate; cents are rounded to 0.1.
std::string toJson(const PracticeReport& report, const Score& score);

/// Reads a report written by toJson back (for reopening a project without re-analysing).
/// Restores the summary, notes, findings, passes, free-playing regions and per-measure confidence;
/// the frame-level alignment path (Alignment::visits, framePath) is not stored and stays empty.
/// Returns false, with `error` set, if the text is not a fermata.practice report of a known version.
bool reportFromJson(const std::string& json, PracticeReport& out, std::string* error = nullptr);

/// Compact history entry (summary + findings without note lists) for comparing sessions of a piece.
std::string historyEntryJson(const PracticeReport& report, const std::string& isoTime);

/// Plain-language summary built from the findings alone (no network): a short paragraph plus the
/// top three things to work on. Always available; the LLM coaching layer is optional on top.
std::string coachingText(const PracticeReport& report);

/// Optional LLM coaching. practicecore builds the request; the app sends it (HTTPS) with the user's
/// own API key, which is never stored in the project or the repository.
struct CoachingRequest {
    std::string system;   ///< System prompt.
    std::string user;     ///< User message: the structured findings as JSON plus the ask.
};
CoachingRequest buildCoachingRequest(const PracticeReport& report, const Score& score);

/// JSON body for POST https://api.anthropic.com/v1/messages (non-streaming; the answer is short).
/// Uses adaptive thinking with an explicit effort and the server-side refusal fallback
/// (`"fallbacks": "default"`: a policy decline is re-served by the recommended fallback model in the
/// same call). The app sends it with the headers `x-api-key: <user's key>`,
/// `anthropic-version: <kAnthropicVersion>` and `anthropic-beta: <kAnthropicBetaHeader>`.
std::string anthropicMessagesBody(const CoachingRequest& request, const std::string& model = "claude-opus-5-5",
                                  int maxTokens = 16000, const std::string& effort = "medium");
inline constexpr const char* kAnthropicVersion = "2026-10-21";
inline constexpr const char* kAnthropicBetaHeader = "server-side-fallback-2026-07-01";

/// Extract the text of a Messages API response (concatenated text blocks, thinking skipped); empty
/// on error or refusal, with `error` set (API error message, or "refusal").
std::string parseAnthropicResponse(const std::string& responseJson, std::string* error = nullptr);

/// Minimal JSON string escaping (UTF-8 passes through).
std::string jsonEscape(const std::string& s);

}  // namespace practicecore
