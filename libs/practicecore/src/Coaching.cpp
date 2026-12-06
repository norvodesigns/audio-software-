// Coaching text (offline, from the findings) and the optional LLM coaching request/response.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "practicecore/Report.h"

namespace practicecore {

namespace {

std::string fmt1(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", v);
    return buf;
}

std::string percent(double share) { return std::to_string(static_cast<int>(std::lround(share * 100.0))) + "%"; }

bool endsWithPunctuation(const std::string& s) {
    return !s.empty() && (s.back() == '.' || s.back() == '!' || s.back() == '?');
}

}  // namespace

std::string coachingText(const PracticeReport& r) {
    const auto& s = r.summary;
    std::string out;
    if (s.notesPlayed == 0) {
        return "I couldn't follow this recording in the score. Check that the right part is selected and that "
               "the recording is of this piece.";
    }
    out += "You played " + std::to_string(s.notesPlayed) + " of " + std::to_string(s.notesInScore) + " notes";
    if (s.passes > 1) out += " over " + std::to_string(s.passes) + " passes";
    out += ". ";
    if (s.notesJudged > 0) {
        out += percent(s.shareWithin10) + " of the notes I could judge were within 10 cents of where they belong in "
               "context, and " + percent(s.shareWithin20) + " within 20 cents. ";
    }
    if (s.estimatedReferenceHz > 0.0 && std::abs(s.estimatedReferenceHz - s.nominalReferenceHz) >= 0.5)
        out += "Overall you played around A = " + fmt1(s.estimatedReferenceHz) + " (reference " +
               fmt1(s.nominalReferenceHz) + "); notes are judged against each other, not against that offset. ";

    std::vector<const Finding*> work, expressive;
    for (const auto& f : r.findings) {
        if (f.kind == "global-offset" || f.kind == "progress") continue;
        (f.possiblyExpressive ? expressive : work).push_back(&f);
    }
    if (work.empty()) {
        out += "No consistent intonation pattern stood out. Nice work.";
    } else {
        out += "\n\nWhat to work on:";
        for (size_t i = 0; i < work.size() && i < 3; ++i) {
            const Finding& f = *work[i];
            out += "\n" + std::to_string(i + 1) + ". " + f.title;
            if (!endsWithPunctuation(f.title)) out += ".";
            if (!f.action.empty()) out += " " + f.action;
            if (!f.action.empty() && !endsWithPunctuation(f.action)) out += ".";
        }
    }
    for (const auto& f : r.findings)
        if (f.kind == "progress") { out += "\n\n" + f.title + (endsWithPunctuation(f.title) ? "" : "."); break; }
    if (!expressive.empty()) {
        out += "\n\nPossibly intentional: " + expressive.front()->title;
        if (!endsWithPunctuation(expressive.front()->title)) out += ".";
        out += " This fits a recognised expressive intonation, so keep it if you meant it.";
    }
    return out;
}

CoachingRequest buildCoachingRequest(const PracticeReport& r, const Score& score) {
    CoachingRequest req;
    req.system =
        "You are an experienced violin teacher reviewing the measured intonation of a student's practice "
        "session. The measurements come from an analysis program that aligned the recording to the score and "
        "judged each note against a context-dependent target: reference A = " + fmt1(r.summary.nominalReferenceHz) +
        " Hz as a starting point, then adjusted for key, scale degree, melodic and harmonic intervals (just "
        "intervals for double stops, expressive leading tones) and resonance with the open strings. Deviations "
        "are measured relative to the player's own slowly drifting reference, so they describe how well the "
        "notes fit with each other. Positive cents mean sharp.\n\n"
        "Write feedback the student can act on in their next practice session. Base every statement on the "
        "data you are given: quote bar numbers, pages and cents from it, and do not invent problems it does "
        "not show. Findings marked possiblyExpressive may be deliberate expressive intonation; mention them "
        "as a question, not as a mistake. Fingering and string information is estimated from the score, so "
        "phrase it as likely rather than certain.\n\n"
        "Answer in plain text without Markdown headings: a short paragraph on the overall picture, then at "
        "most three numbered practice suggestions, each naming the bars to work on and a concrete exercise "
        "(for example drones, comparing with open strings, slow shifting with a guide note, or tuning double "
        "stops until they ring). Keep it under 250 words.";

    std::string u = "Piece: " + (score.title.empty() ? std::string("(untitled)") : score.title);
    if (!score.movement.empty()) u += ", " + score.movement;
    if (!score.composer.empty()) u += " by " + score.composer;
    u += "\n\nSession data (JSON):\n";
    u += historyEntryJson(r, "");

    // The notes with the largest judged deviations, to ground the feedback in specifics.
    std::vector<const PerformedNote*> worst;
    for (const auto& n : r.notes)
        if (n.judged() && n.severity != pitchcore::Severity::InTune) worst.push_back(&n);
    std::sort(worst.begin(), worst.end(), [](const PerformedNote* a, const PerformedNote* b) {
        return std::abs(a->deviationCents) * a->weight > std::abs(b->deviationCents) * b->weight;
    });
    if (worst.size() > 25) worst.resize(25);
    if (!worst.empty()) {
        u += "\n\nLargest deviations (note, bar, page, cents, likely string/finger):\n";
        for (const auto* n : worst) {
            static const char* strings[] = {"?", "E", "A", "D", "G"};
            const int st = n->fingering.string >= 0 && n->fingering.string <= 4 ? n->fingering.string : 0;
            u += "- " + n->written.name() + ", bar " + n->measureNumber + ", page " + std::to_string(n->page) + ", " +
                 (n->deviationCents > 0 ? "+" : "") + fmt1(n->deviationCents) + " c, " + strings[st] + " string";
            if (n->fingering.finger == 0) u += " open";
            else if (n->fingering.finger > 0) u += " finger " + std::to_string(n->fingering.finger);
            if (n->fingering.shift) u += ", after a shift";
            if (n->doubleStop) u += ", double stop";
            u += "\n";
        }
    }
    u += "\nPlease give me your feedback on this practice session.";
    req.user = std::move(u);
    return req;
}

std::string anthropicMessagesBody(const CoachingRequest& request, const std::string& model, int maxTokens,
                                  const std::string& effort) {
    std::string b = "{\"model\":\"" + jsonEscape(model) + "\",\"max_tokens\":" + std::to_string(maxTokens);
    b += ",\"thinking\":{\"type\":\"adaptive\"}";
    b += ",\"output_config\":{\"effort\":\"" + jsonEscape(effort) + "\"}";
    b += ",\"fallbacks\":\"default\"";
    b += ",\"system\":\"" + jsonEscape(request.system) + "\"";
    b += ",\"messages\":[{\"role\":\"user\",\"content\":\"" + jsonEscape(request.user) + "\"}]}";
    return b;
}

// ---- minimal JSON reader for the response ----
namespace {

struct JValue {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<JValue> items;
    std::vector<std::pair<std::string, JValue>> members;

    const JValue* get(const char* k) const {
        for (const auto& m : members)
            if (m.first == k) return &m.second;
        return nullptr;
    }
    std::string str(const char* k) const {
        const JValue* v = get(k);
        return v && v->type == String ? v->s : std::string();
    }
};

class JParser {
public:
    explicit JParser(const std::string& t) : t_(t) {}
    bool parse(JValue& out) {
        ws();
        if (!value(out, 0)) return false;
        ws();
        return p_ == t_.size();
    }

private:
    void ws() {
        while (p_ < t_.size() && (t_[p_] == ' ' || t_[p_] == '\n' || t_[p_] == '\r' || t_[p_] == '\t')) ++p_;
    }
    bool lit(const char* w) {
        size_t i = 0;
        while (w[i]) {
            if (p_ + i >= t_.size() || t_[p_ + i] != w[i]) return false;
            ++i;
        }
        p_ += i;
        return true;
    }
    static void utf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += static_cast<char>(cp);
        else if (cp < 0x800) { o += static_cast<char>(0xC0 | (cp >> 6)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            o += static_cast<char>(0xE0 | (cp >> 12));
            o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            o += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            o += static_cast<char>(0xF0 | (cp >> 18));
            o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            o += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    bool hex4(unsigned& v) {
        if (p_ + 4 > t_.size()) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = t_[p_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string& o) {
        if (p_ >= t_.size() || t_[p_] != '"') return false;
        ++p_;
        while (p_ < t_.size()) {
            const char c = t_[p_++];
            if (c == '"') return true;
            if (c != '\\') { o += c; continue; }
            if (p_ >= t_.size()) return false;
            const char e = t_[p_++];
            switch (e) {
                case '"': o += '"'; break;
                case '\\': o += '\\'; break;
                case '/': o += '/'; break;
                case 'b': o += '\b'; break;
                case 'f': o += '\f'; break;
                case 'n': o += '\n'; break;
                case 'r': o += '\r'; break;
                case 't': o += '\t'; break;
                case 'u': {
                    unsigned cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp < 0xDC00 && p_ + 1 < t_.size() && t_[p_] == '\\' && t_[p_ + 1] == 'u') {
                        p_ += 2;
                        unsigned lo = 0;
                        if (!hex4(lo)) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    utf8(o, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(JValue& v, int depth) {
        if (depth > 64 || p_ >= t_.size()) return false;
        const char c = t_[p_];
        if (c == '{') {
            v.type = JValue::Object;
            ++p_;
            ws();
            if (p_ < t_.size() && t_[p_] == '}') { ++p_; return true; }
            while (true) {
                ws();
                std::string k;
                if (!string(k)) return false;
                ws();
                if (p_ >= t_.size() || t_[p_] != ':') return false;
                ++p_;
                ws();
                JValue child;
                if (!value(child, depth + 1)) return false;
                v.members.emplace_back(std::move(k), std::move(child));
                ws();
                if (p_ < t_.size() && t_[p_] == ',') { ++p_; continue; }
                if (p_ < t_.size() && t_[p_] == '}') { ++p_; return true; }
                return false;
            }
        }
        if (c == '[') {
            v.type = JValue::Array;
            ++p_;
            ws();
            if (p_ < t_.size() && t_[p_] == ']') { ++p_; return true; }
            while (true) {
                ws();
                JValue child;
                if (!value(child, depth + 1)) return false;
                v.items.push_back(std::move(child));
                ws();
                if (p_ < t_.size() && t_[p_] == ',') { ++p_; continue; }
                if (p_ < t_.size() && t_[p_] == ']') { ++p_; return true; }
                return false;
            }
        }
        if (c == '"') { v.type = JValue::String; return string(v.s); }
        if (lit("true")) { v.type = JValue::Bool; v.b = true; return true; }
        if (lit("false")) { v.type = JValue::Bool; return true; }
        if (lit("null")) { v.type = JValue::Null; return true; }
        const size_t start = p_;
        while (p_ < t_.size() && (std::isdigit(static_cast<unsigned char>(t_[p_])) || t_[p_] == '-' || t_[p_] == '+' ||
                                  t_[p_] == '.' || t_[p_] == 'e' || t_[p_] == 'E'))
            ++p_;
        if (p_ == start) return false;
        v.type = JValue::Number;
        v.n = std::strtod(t_.substr(start, p_ - start).c_str(), nullptr);
        return true;
    }

    const std::string& t_;
    size_t p_ = 0;
};

}  // namespace

std::string parseAnthropicResponse(const std::string& responseJson, std::string* error) {
    JValue root;
    if (!JParser(responseJson).parse(root) || root.type != JValue::Object) {
        if (error) *error = "The response was not valid JSON.";
        return {};
    }
    if (root.str("type") == "error") {
        if (error) {
            const JValue* e = root.get("error");
            *error = e ? e->str("message") : std::string();
            if (error->empty()) *error = "The API returned an error.";
        }
        return {};
    }
    if (root.str("stop_reason") == "refusal") {
        if (error) *error = "refusal";
        return {};
    }
    std::string text;
    if (const JValue* content = root.get("content"); content && content->type == JValue::Array) {
        for (const auto& block : content->items) {
            if (block.type != JValue::Object || block.str("type") != "text") continue;
            if (!text.empty()) text += "\n\n";
            text += block.str("text");
        }
    }
    if (text.empty() && error) {
        *error = root.str("stop_reason") == "max_tokens" ? "The answer was cut off (max_tokens)."
                                                          : "The response had no text.";
    }
    return text;
}

}  // namespace practicecore
