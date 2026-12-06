#include "Json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <clocale>
#include <cstring>

namespace pitchcore::detail {

const JsonValue* JsonValue::find(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    for (const auto& kv : object)
        if (kv.first == key) return &kv.second;
    return nullptr;
}

double JsonValue::numberOr(const std::string& key, double fallback) const {
    const JsonValue* v = find(key);
    return v && v->type == Type::Number ? v->number : fallback;
}

bool JsonValue::boolOr(const std::string& key, bool fallback) const {
    const JsonValue* v = find(key);
    return v && v->type == Type::Bool ? v->boolean : fallback;
}

std::string JsonValue::stringOr(const std::string& key, const std::string& fallback) const {
    const JsonValue* v = find(key);
    return v && v->type == Type::String ? v->string : fallback;
}

namespace {

class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}

    bool parse(JsonValue& out, std::string* error) {
        if (!value(out, 0)) {
            if (error) *error = err_ + " at offset " + std::to_string(pos_);
            return false;
        }
        skip();
        if (pos_ != s_.size()) {
            if (error) *error = "Trailing characters at offset " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    void skip() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\n' || s_[pos_] == '\r' || s_[pos_] == '\t')) ++pos_;
    }
    bool fail(const char* m) {
        err_ = m;
        return false;
    }
    bool literal(const char* lit) {
        const size_t n = std::strlen(lit);
        if (s_.compare(pos_, n, lit) != 0) return false;
        pos_ += n;
        return true;
    }
    bool value(JsonValue& v, int depth) {
        if (depth > 64) return fail("Nesting too deep");
        skip();
        if (pos_ >= s_.size()) return fail("Unexpected end");
        const char c = s_[pos_];
        if (c == '{') return object(v, depth);
        if (c == '[') return array(v, depth);
        if (c == '"') {
            v.type = JsonValue::Type::String;
            return string(v.string);
        }
        if (literal("true")) { v.type = JsonValue::Type::Bool; v.boolean = true; return true; }
        if (literal("false")) { v.type = JsonValue::Type::Bool; v.boolean = false; return true; }
        if (literal("null")) { v.type = JsonValue::Type::Null; return true; }
        return number(v);
    }
    bool number(JsonValue& v) {
        // Copy the token so parsing is independent of the process locale's decimal separator.
        char buf[64];
        size_t n = 0;
        while (pos_ + n < s_.size() && n + 1 < sizeof buf) {
            const char c = s_[pos_ + n];
            if (!((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E')) break;
            buf[n++] = c;
        }
        buf[n] = 0;
        if (n == 0) return fail("Invalid value");
        const char dp = *std::localeconv()->decimal_point;
        if (dp != '.')
            for (size_t i = 0; i < n; ++i)
                if (buf[i] == '.') buf[i] = dp;
        char* end = nullptr;
        const double d = std::strtod(buf, &end);
        if (end != buf + n) return fail("Invalid number");
        pos_ += n;
        v.type = JsonValue::Type::Number;
        v.number = d;
        return true;
    }
    bool string(std::string& out) {
        ++pos_;  // opening quote
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return fail("Bad escape");
                const char e = s_[pos_++];
                switch (e) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) return fail("Bad unicode escape");
                        const unsigned code = static_cast<unsigned>(std::strtoul(s_.substr(pos_, 4).c_str(), nullptr, 16));
                        pos_ += 4;
                        if (code < 0x80) out += static_cast<char>(code);
                        else if (code < 0x800) {
                            out += static_cast<char>(0xC0 | (code >> 6));
                            out += static_cast<char>(0x80 | (code & 0x3F));
                        } else {
                            out += static_cast<char>(0xE0 | (code >> 12));
                            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                            out += static_cast<char>(0x80 | (code & 0x3F));
                        }
                        break;
                    }
                    default: return fail("Bad escape");
                }
            } else {
                out += c;
            }
        }
        return fail("Unterminated string");
    }
    bool array(JsonValue& v, int depth) {
        ++pos_;
        v.type = JsonValue::Type::Array;
        skip();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
        while (true) {
            JsonValue item;
            if (!value(item, depth + 1)) return false;
            v.array.push_back(std::move(item));
            skip();
            if (pos_ >= s_.size()) return fail("Unterminated array");
            if (s_[pos_] == ',') { ++pos_; continue; }
            if (s_[pos_] == ']') { ++pos_; return true; }
            return fail("Expected , or ]");
        }
    }
    bool object(JsonValue& v, int depth) {
        ++pos_;
        v.type = JsonValue::Type::Object;
        skip();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
        while (true) {
            skip();
            if (pos_ >= s_.size() || s_[pos_] != '"') return fail("Expected key");
            std::string k;
            if (!string(k)) return false;
            skip();
            if (pos_ >= s_.size() || s_[pos_] != ':') return fail("Expected :");
            ++pos_;
            JsonValue item;
            if (!value(item, depth + 1)) return false;
            v.object.emplace_back(std::move(k), std::move(item));
            skip();
            if (pos_ >= s_.size()) return fail("Unterminated object");
            if (s_[pos_] == ',') { ++pos_; continue; }
            if (s_[pos_] == '}') { ++pos_; return true; }
            return fail("Expected , or }");
        }
    }

    const std::string& s_;
    size_t pos_ = 0;
    std::string err_;
};

void appendNumber(std::string& out, const char* formatted) {
    // snprintf follows the process locale; JSON always uses '.'.
    for (const char* p = formatted; *p; ++p) out += (*p == ',') ? '.' : *p;
}

}  // namespace

bool parseJson(const std::string& text, JsonValue& out, std::string* error) {
    out = JsonValue{};
    return Parser(text).parse(out, error);
}

void JsonWriter::separator() {
    if (afterKey_) {
        afterKey_ = false;
        return;
    }
    if (!first_.empty()) {
        if (!first_.back()) out_ += ',';
        first_.back() = false;
    }
}

void JsonWriter::beginObject() {
    separator();
    out_ += '{';
    first_.push_back(true);
}
void JsonWriter::endObject() {
    out_ += '}';
    first_.pop_back();
}
void JsonWriter::beginArray(const char* k) {
    if (k) key(k);
    separator();
    out_ += '[';
    first_.push_back(true);
}
void JsonWriter::endArray() {
    out_ += ']';
    first_.pop_back();
}
void JsonWriter::key(const char* k) {
    separator();
    out_ += '"';
    out_ += k;
    out_ += "\":";
    afterKey_ = true;
}
void JsonWriter::value(double v) {
    separator();
    if (!std::isfinite(v)) {
        out_ += "null";
        return;
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    appendNumber(out_, buf);
}
void JsonWriter::valueFloat(float v) {
    separator();
    if (!std::isfinite(v)) {
        out_ += "null";
        return;
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.9g", static_cast<double>(v));
    appendNumber(out_, buf);
}
void JsonWriter::value(bool v) {
    separator();
    out_ += v ? "true" : "false";
}
void JsonWriter::value(const std::string& v) {
    separator();
    out_ += '"';
    for (const char c : v) {
        switch (c) {
            case '"': out_ += "\\\""; break;
            case '\\': out_ += "\\\\"; break;
            case '\n': out_ += "\\n"; break;
            case '\r': out_ += "\\r"; break;
            case '\t': out_ += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out_ += buf;
                } else {
                    out_ += c;
                }
        }
    }
    out_ += '"';
}
void JsonWriter::valueNull() {
    separator();
    out_ += "null";
}

}  // namespace pitchcore::detail
