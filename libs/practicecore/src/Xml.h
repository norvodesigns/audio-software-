// Minimal, dependency-free XML DOM for reading MusicXML (and Audiveris/MuseScore exports).
// Handles the prolog, DOCTYPE, comments, CDATA, processing instructions, the five predefined
// entities and numeric character references, and UTF-16 input (converted to UTF-8).
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace practicecore::xml {

struct Node {
    std::string name;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::vector<std::unique_ptr<Node>> children;
    std::string text;  ///< Concatenated character data directly inside this element.

    const Node* child(std::string_view childName) const;
    std::vector<const Node*> childrenNamed(std::string_view childName) const;
    bool has(std::string_view childName) const { return child(childName) != nullptr; }
    /// Attribute value, or `fallback` when absent.
    std::string attr(std::string_view attrName, std::string_view fallback = {}) const;
    bool hasAttr(std::string_view attrName) const;
    /// Trimmed text of a direct child, or `fallback` when the child is absent.
    std::string childText(std::string_view childName, std::string_view fallback = {}) const;
    std::string trimmedText() const;
};

struct Document {
    std::unique_ptr<Node> root;
};

/// Parse a complete document. Returns false and sets `error` (with a line number) on malformed input.
bool parse(std::string_view input, Document& out, std::string* error = nullptr);

/// Convert UTF-16 (with BOM) to UTF-8; UTF-8 input (optionally with BOM) is returned without the BOM.
std::string toUtf8(std::string_view bytes);

double toDouble(std::string_view s, double fallback = 0.0);
int toInt(std::string_view s, int fallback = 0);

}  // namespace practicecore::xml
