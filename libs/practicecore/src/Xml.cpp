#include "Xml.h"

#include <cctype>
#include <cstdlib>
#include <cstring>

namespace practicecore::xml {

namespace {

void appendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

std::string_view trimView(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

class Parser {
public:
    explicit Parser(std::string_view s) : s_(s) {}

    bool run(Document& doc, std::string* error) {
        try {
            skipMisc();
            if (pos_ >= s_.size() || s_[pos_] != '<') fail("expected root element");
            doc.root = parseElement(0);
            skipMisc();
            return true;
        } catch (const std::string& e) {
            if (error) *error = e;
            return false;
        }
    }

private:
    std::string_view s_;
    size_t pos_ = 0;

    [[noreturn]] void fail(const std::string& what) const {
        int line = 1;
        for (size_t i = 0; i < pos_ && i < s_.size(); ++i)
            if (s_[i] == '\n') ++line;
        throw std::string("XML error at line " + std::to_string(line) + ": " + what);
    }

    bool startsWith(std::string_view p) const { return s_.substr(pos_, p.size()) == p; }

    void skipWs() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }

    void skipPast(std::string_view terminator) {
        const size_t e = s_.find(terminator, pos_);
        if (e == std::string_view::npos) fail("unterminated construct");
        pos_ = e + terminator.size();
    }

    void skipDoctype() {
        // <!DOCTYPE ... [ internal subset ] >
        int depth = 0;
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '[') ++depth;
            else if (c == ']') --depth;
            else if (c == '>' && depth <= 0) return;
            else if (c == '"' || c == '\'') {
                const size_t e = s_.find(c, pos_);
                if (e == std::string_view::npos) fail("unterminated DOCTYPE literal");
                pos_ = e + 1;
            }
        }
        fail("unterminated DOCTYPE");
    }

    void skipMisc() {
        for (;;) {
            skipWs();
            if (startsWith("<?")) skipPast("?>");
            else if (startsWith("<!--")) skipPast("-->");
            else if (startsWith("<!DOCTYPE") || startsWith("<!doctype")) { pos_ += 9; skipDoctype(); }
            else return;
        }
    }

    static bool isNameChar(char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':' || c == '-' || c == '.' ||
               (static_cast<unsigned char>(c) >= 0x80);
    }

    std::string parseName() {
        const size_t a = pos_;
        while (pos_ < s_.size() && isNameChar(s_[pos_])) ++pos_;
        if (a == pos_) fail("expected a name");
        return std::string(s_.substr(a, pos_ - a));
    }

    void decodeInto(std::string_view raw, std::string& out) const {
        for (size_t i = 0; i < raw.size(); ++i) {
            const char c = raw[i];
            if (c != '&') {
                out += c;
                continue;
            }
            const size_t semi = raw.find(';', i);
            if (semi == std::string_view::npos || semi - i > 12) {
                out += c;  // tolerate a stray ampersand
                continue;
            }
            const std::string_view ent = raw.substr(i + 1, semi - i - 1);
            if (ent == "lt") out += '<';
            else if (ent == "gt") out += '>';
            else if (ent == "amp") out += '&';
            else if (ent == "quot") out += '"';
            else if (ent == "apos") out += '\'';
            else if (!ent.empty() && ent[0] == '#') {
                unsigned cp = 0;
                if (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X'))
                    cp = static_cast<unsigned>(std::strtoul(std::string(ent.substr(2)).c_str(), nullptr, 16));
                else
                    cp = static_cast<unsigned>(std::strtoul(std::string(ent.substr(1)).c_str(), nullptr, 10));
                appendUtf8(out, cp);
            } else {
                out.append(raw.substr(i, semi - i + 1));  // unknown entity: keep literally
            }
            i = semi;
        }
    }

    std::unique_ptr<Node> parseElement(int depth) {
        if (depth > 256) fail("nesting too deep");
        ++pos_;  // '<'
        auto node = std::make_unique<Node>();
        node->name = parseName();
        // attributes
        for (;;) {
            skipWs();
            if (pos_ >= s_.size()) fail("unterminated start tag");
            if (s_[pos_] == '/') {
                if (pos_ + 1 >= s_.size() || s_[pos_ + 1] != '>') fail("expected '>'");
                pos_ += 2;
                return node;
            }
            if (s_[pos_] == '>') {
                ++pos_;
                break;
            }
            std::string an = parseName();
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != '=') fail("expected '=' after attribute " + an);
            ++pos_;
            skipWs();
            if (pos_ >= s_.size() || (s_[pos_] != '"' && s_[pos_] != '\'')) fail("expected quoted attribute value");
            const char q = s_[pos_++];
            const size_t e = s_.find(q, pos_);
            if (e == std::string_view::npos) fail("unterminated attribute value");
            std::string value;
            decodeInto(s_.substr(pos_, e - pos_), value);
            pos_ = e + 1;
            node->attributes.emplace_back(std::move(an), std::move(value));
        }
        // content
        for (;;) {
            if (pos_ >= s_.size()) fail("unterminated element <" + node->name + ">");
            if (s_[pos_] == '<') {
                if (startsWith("</")) {
                    pos_ += 2;
                    const std::string closing = parseName();
                    if (closing != node->name) fail("mismatched </" + closing + "> for <" + node->name + ">");
                    skipWs();
                    if (pos_ >= s_.size() || s_[pos_] != '>') fail("expected '>'");
                    ++pos_;
                    return node;
                }
                if (startsWith("<!--")) { skipPast("-->"); continue; }
                if (startsWith("<?")) { skipPast("?>"); continue; }
                if (startsWith("<![CDATA[")) {
                    pos_ += 9;
                    const size_t e = s_.find("]]>", pos_);
                    if (e == std::string_view::npos) fail("unterminated CDATA");
                    node->text.append(s_.substr(pos_, e - pos_));
                    pos_ = e + 3;
                    continue;
                }
                node->children.push_back(parseElement(depth + 1));
            } else {
                const size_t e = s_.find('<', pos_);
                const size_t end = e == std::string_view::npos ? s_.size() : e;
                decodeInto(s_.substr(pos_, end - pos_), node->text);
                pos_ = end;
            }
        }
    }
};

}  // namespace

const Node* Node::child(std::string_view childName) const {
    for (const auto& c : children)
        if (c->name == childName) return c.get();
    return nullptr;
}

std::vector<const Node*> Node::childrenNamed(std::string_view childName) const {
    std::vector<const Node*> out;
    for (const auto& c : children)
        if (c->name == childName) out.push_back(c.get());
    return out;
}

std::string Node::attr(std::string_view attrName, std::string_view fallback) const {
    for (const auto& a : attributes)
        if (a.first == attrName) return a.second;
    return std::string(fallback);
}

bool Node::hasAttr(std::string_view attrName) const {
    for (const auto& a : attributes)
        if (a.first == attrName) return true;
    return false;
}

std::string Node::childText(std::string_view childName, std::string_view fallback) const {
    const Node* c = child(childName);
    return c ? c->trimmedText() : std::string(fallback);
}

std::string Node::trimmedText() const { return std::string(trimView(text)); }

std::string toUtf8(std::string_view b) {
    if (b.size() >= 3 && static_cast<unsigned char>(b[0]) == 0xEF && static_cast<unsigned char>(b[1]) == 0xBB &&
        static_cast<unsigned char>(b[2]) == 0xBF)
        return std::string(b.substr(3));
    const bool le = b.size() >= 2 && static_cast<unsigned char>(b[0]) == 0xFF && static_cast<unsigned char>(b[1]) == 0xFE;
    const bool be = b.size() >= 2 && static_cast<unsigned char>(b[0]) == 0xFE && static_cast<unsigned char>(b[1]) == 0xFF;
    if (!le && !be) return std::string(b);
    std::string out;
    out.reserve(b.size() / 2);
    for (size_t i = 2; i + 1 < b.size(); i += 2) {
        const auto lo = static_cast<unsigned char>(b[le ? i : i + 1]);
        const auto hi = static_cast<unsigned char>(b[le ? i + 1 : i]);
        unsigned cp = (static_cast<unsigned>(hi) << 8) | lo;
        if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < b.size()) {
            const auto lo2 = static_cast<unsigned char>(b[le ? i + 2 : i + 3]);
            const auto hi2 = static_cast<unsigned char>(b[le ? i + 3 : i + 2]);
            const unsigned cp2 = (static_cast<unsigned>(hi2) << 8) | lo2;
            if (cp2 >= 0xDC00 && cp2 < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (cp2 - 0xDC00);
                i += 2;
            }
        }
        appendUtf8(out, cp);
    }
    // Drop an encoding="UTF-16" declaration so nobody downstream is confused.
    return out;
}

bool parse(std::string_view input, Document& out, std::string* error) {
    Parser p(input);
    return p.run(out, error);
}

double toDouble(std::string_view s, double fallback) {
    const std::string t(trimView(s));
    if (t.empty()) return fallback;
    char* end = nullptr;
    const double v = std::strtod(t.c_str(), &end);
    return end == t.c_str() ? fallback : v;
}

int toInt(std::string_view s, int fallback) {
    const std::string t(trimView(s));
    if (t.empty()) return fallback;
    char* end = nullptr;
    const long v = std::strtol(t.c_str(), &end, 10);
    return end == t.c_str() ? fallback : static_cast<int>(v);
}

}  // namespace practicecore::xml
