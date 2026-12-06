#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace pitchcore::detail {

/// Minimal JSON value (enough for pitchcore's own documents). Numbers are doubles.
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<JsonValue> array;
    std::vector<std::pair<std::string, JsonValue>> object;

    const JsonValue* find(const std::string& key) const;
    bool isNumber() const { return type == Type::Number; }
    double numberOr(const std::string& key, double fallback) const;
    bool boolOr(const std::string& key, bool fallback) const;
    std::string stringOr(const std::string& key, const std::string& fallback) const;
};

bool parseJson(const std::string& text, JsonValue& out, std::string* error);

/// Streaming writer producing compact JSON.
class JsonWriter {
public:
    void beginObject();
    void endObject();
    void beginArray(const char* key = nullptr);
    void endArray();
    void key(const char* k);
    void value(double v);
    void valueFloat(float v);  ///< Shortest round-trip form for float data; NaN written as null.
    void value(bool v);
    void value(const std::string& v);
    void valueNull();
    void field(const char* k, double v) { key(k); value(v); }
    void field(const char* k, bool v) { key(k); value(v); }
    void field(const char* k, const std::string& v) { key(k); value(v); }
    void field(const char* k, const char* v) { key(k); value(std::string(v)); }
    const std::string& str() const { return out_; }

private:
    void separator();
    std::string out_;
    std::vector<bool> first_;
    bool afterKey_ = false;
};

}  // namespace pitchcore::detail
