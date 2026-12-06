// practicecore: MusicXML import (.musicxml / .xml uncompressed, .mxl compressed).
// Handles partwise and timewise files, multiple voices and staves, chords/double stops, ties,
// grace and cue notes, transposing parts, repeats, voltas, D.C./D.S./coda/fine, tempo marks,
// page and system breaks, string/fingering technicals and layout positions.
#pragma once

#include <string>
#include <vector>

#include "practicecore/Score.h"

namespace practicecore {

struct ImportResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> warnings;
    Score score;
};

/// Import from MusicXML text (UTF-8 or UTF-16 with BOM).
ImportResult importMusicXml(const std::string& xmlText);

/// Import from bytes that are either a compressed .mxl archive or plain MusicXML.
ImportResult importMusicXmlBytes(const std::string& bytes);

/// Import from a file path (.mxl, .musicxml, .xml).
ImportResult importMusicXmlFile(const std::string& path);

}  // namespace practicecore
