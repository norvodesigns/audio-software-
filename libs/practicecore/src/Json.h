// Minimal JSON reader (internal): enough for API responses and our own report files.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace practicecore::detail {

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
    double num(const char* k, double fallback = 0.0) const {
        const JValue* v = get(k);
        return v && v->type == Number ? v->n : fallback;
    }
    long long integer(const char* k, long long fallback = 0) const {
        const JValue* v = get(k);
        return v && v->type == Number ? static_cast<long long>(v->n) : fallback;
    }
    bool boolean(const char* k, bool fallback = false) const {
        const JValue* v = get(k);
        return v && v->type == Bool ? v->b : fallback;
    }
    const std::vector<JValue>& array(const char* k) const {
        static const std::vector<JValue> empty;
        const JValue* v = get(k);
        return v && v->type == Array ? v->items : empty;
    }
};

/// Parses a complete JSON text; false on a syntax error.
bool parseJson(const std::string& text, JValue& out);

}  // namespace practicecore::detail
