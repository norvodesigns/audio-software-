// Minimal ZIP reader with a DEFLATE decoder, enough to open compressed MusicXML (.mxl).
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace practicecore::zip {

struct Entry {
    std::string name;
    std::size_t offset = 0;          ///< Offset of the local file header.
    std::size_t compressedSize = 0;
    std::size_t uncompressedSize = 0;
    int method = 0;                  ///< 0 = stored, 8 = deflate.
};

/// List the entries of a ZIP archive held in memory. Returns false if it is not a ZIP file.
bool listEntries(std::string_view archive, std::vector<Entry>& out, std::string* error = nullptr);

/// Extract one entry. Supports stored and deflated entries.
bool extract(std::string_view archive, const Entry& entry, std::string& out, std::string* error = nullptr);

/// Raw DEFLATE (RFC 1951) decoder.
bool inflate(std::string_view compressed, std::string& out, std::size_t expectedSize = 0, std::string* error = nullptr);

}  // namespace practicecore::zip
