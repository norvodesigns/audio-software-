#include "pitchcore/Tuning.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

#include "pitchcore/Types.h"

namespace pitchcore {

namespace {

double ratioCents(double num, double den) { return 1200.0 * std::log2(num / den); }

// Deviation from ET for each degree, from absolute cents of the 12 degrees above the root.
std::array<double, 12> fromCents(const std::array<double, 12>& cents) {
    std::array<double, 12> out{};
    for (int i = 0; i < 12; ++i) out[static_cast<size_t>(i)] = cents[static_cast<size_t>(i)] - 100.0 * i;
    return out;
}

std::array<double, 12> fromRatios(const double (&r)[12][2]) {
    std::array<double, 12> c{};
    for (int i = 0; i < 12; ++i) c[static_cast<size_t>(i)] = ratioCents(r[i][0], r[i][1]);
    return fromCents(c);
}

// Regular temperament: chain of fifths from -3 (minor third) to +8 (augmented fifth) above the root.
std::array<double, 12> chainOfFifths(double fifthCents) {
    std::array<double, 12> out{};
    for (int k = -3; k <= 8; ++k) {
        const int degree = ((7 * k) % 12 + 12) % 12;
        double cents = std::fmod(k * fifthCents, 1200.0);
        if (cents < 0) cents += 1200.0;
        double dev = cents - 100.0 * degree;
        if (dev > 600.0) dev -= 1200.0;
        if (dev < -600.0) dev += 1200.0;
        out[static_cast<size_t>(degree)] = dev;
    }
    return out;
}

struct TemperamentInfo {
    Temperament t;
    const char* id;
    const char* name;
};

const TemperamentInfo kInfo[] = {
    {Temperament::Equal, "equal", "Equal temperament"},
    {Temperament::Pythagorean, "pythagorean", "Pythagorean (pure fifths)"},
    {Temperament::JustMajor, "just-major", "Just intonation (major)"},
    {Temperament::JustMinor, "just-minor", "Just intonation (minor)"},
    {Temperament::QuarterCommaMeantone, "meantone-1/4", "Quarter-comma meantone"},
    {Temperament::SixthCommaMeantone, "meantone-1/6", "Sixth-comma meantone"},
    {Temperament::WerckmeisterIII, "werckmeister3", "Werckmeister III"},
    {Temperament::KirnbergerIII, "kirnberger3", "Kirnberger III"},
    {Temperament::Vallotti, "vallotti", "Vallotti"},
    {Temperament::Young, "young", "Young (1799)"},
    {Temperament::Custom, "custom", "Custom"},
};

}  // namespace

const char* temperamentId(Temperament t) {
    for (const auto& i : kInfo)
        if (i.t == t) return i.id;
    return "equal";
}

const char* temperamentDisplayName(Temperament t) {
    for (const auto& i : kInfo)
        if (i.t == t) return i.name;
    return "Equal temperament";
}

bool temperamentFromId(const std::string& id, Temperament& out) {
    for (const auto& i : kInfo)
        if (id == i.id) {
            out = i.t;
            return true;
        }
    return false;
}

std::vector<Temperament> allTemperaments() {
    std::vector<Temperament> v;
    for (const auto& i : kInfo) v.push_back(i.t);
    return v;
}

std::array<double, 12> temperamentOffsets(Temperament t) {
    const double syntonicComma = ratioCents(81.0, 80.0);
    const double pureFifth = ratioCents(3.0, 2.0);
    switch (t) {
        case Temperament::Equal:
        case Temperament::Custom:
            return {};
        case Temperament::Pythagorean: {
            const double r[12][2] = {{1, 1},     {256, 243}, {9, 8},   {32, 27},  {81, 64},  {4, 3},
                                     {729, 512}, {3, 2},     {128, 81}, {27, 16}, {16, 9},   {243, 128}};
            return fromRatios(r);
        }
        case Temperament::JustMajor: {
            const double r[12][2] = {{1, 1},   {16, 15}, {9, 8}, {6, 5}, {5, 4},  {4, 3},
                                     {45, 32}, {3, 2},   {8, 5}, {5, 3}, {16, 9}, {15, 8}};
            return fromRatios(r);
        }
        case Temperament::JustMinor: {
            const double r[12][2] = {{1, 1},   {16, 15}, {9, 8}, {6, 5}, {5, 4}, {4, 3},
                                     {45, 32}, {3, 2},   {8, 5}, {5, 3}, {9, 5}, {15, 8}};
            return fromRatios(r);
        }
        case Temperament::QuarterCommaMeantone:
            return chainOfFifths(pureFifth - syntonicComma / 4.0);
        case Temperament::SixthCommaMeantone:
            return chainOfFifths(pureFifth - syntonicComma / 6.0);
        case Temperament::WerckmeisterIII:
            return fromCents({0.0, 90.225, 192.180, 294.135, 390.225, 498.045, 588.270, 696.090, 792.180, 888.270,
                              996.090, 1092.180});
        case Temperament::KirnbergerIII:
            return fromCents({0.0, 90.225, 193.157, 294.135, 386.314, 498.045, 590.224, 696.578, 792.180, 889.735,
                              996.090, 1088.269});
        case Temperament::Vallotti:
            return fromCents({0.0, 94.135, 196.090, 298.045, 392.180, 501.955, 592.180, 698.045, 796.090, 894.135,
                              1000.0, 1090.225});
        case Temperament::Young:
            return fromCents({0.0, 93.9, 195.8, 297.8, 391.7, 499.9, 591.9, 697.9, 795.8, 893.8, 999.8, 1091.8});
    }
    return {};
}

double Tuning::pitchClassOffset(int pitchClass) const {
    const auto table = temperament == Temperament::Custom ? customOffsets : temperamentOffsets(temperament);
    const auto degree = [&](int pc) { return static_cast<size_t>(((pc - root) % 12 + 12) % 12); };
    const int pc = ((pitchClass % 12) + 12) % 12;
    const double anchor = table[degree(anchorPitchClass)];
    // The anchor pitch class sits at the reference; the reference itself is relative to A440.
    const double refOffset = 1200.0 * std::log2(referenceHz / 440.0);
    return table[degree(pc)] - anchor + refOffset;
}

double Tuning::noteCents(int midiNote) const { return 100.0 * midiNote + pitchClassOffset(midiNote); }

double Tuning::noteHz(int midiNote) const { return centsToHz(noteCents(midiNote)); }

double Tuning::nearest(double cents, int* midiNoteOut) const {
    const int base = static_cast<int>(std::lround((cents - 1200.0 * std::log2(referenceHz / 440.0)) / 100.0));
    double best = 0.0, bestDist = 1e300;
    int bestMidi = base;
    const unsigned mask = (scaleMask & 0xFFFu) ? scaleMask : 0xFFFu;
    for (int m = base - 12; m <= base + 12; ++m) {
        if (!(mask & (1u << static_cast<unsigned>(((m % 12) + 12) % 12)))) continue;
        const double c = noteCents(m);
        const double d = std::abs(c - cents);
        if (d < bestDist) {
            bestDist = d;
            best = c;
            bestMidi = m;
        }
    }
    if (midiNoteOut) *midiNoteOut = bestMidi;
    return best;
}

Tuning Tuning::equal(double referenceHz) {
    Tuning t;
    t.referenceHz = referenceHz;
    return t;
}

bool parseScala(const std::string& text, std::array<double, 12>& offsets, std::string* error) {
    std::istringstream in(text);
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] == '!') continue;
        lines.push_back(line);
    }
    auto fail = [&](const char* msg) {
        if (error) *error = msg;
        return false;
    };
    if (lines.size() < 2) return fail("Scala file too short");
    // lines[0] is the description, lines[1] the note count.
    int count = 0;
    {
        std::istringstream c(lines[1]);
        if (!(c >> count)) return fail("Missing note count");
    }
    if (count != 12) return fail("Only 12-note scales can be used as a temperament");
    if (lines.size() < 2 + static_cast<size_t>(count)) return fail("Fewer pitch lines than declared");
    std::array<double, 12> cents{};
    cents[0] = 0.0;
    for (int i = 0; i < count; ++i) {
        std::string s = lines[static_cast<size_t>(2 + i)];
        s.erase(0, s.find_first_not_of(" \t"));
        const auto end = s.find_first_of(" \t");
        if (end != std::string::npos) s = s.substr(0, end);
        if (s.empty()) return fail("Empty pitch line");
        double value;
        try {
            if (s.find('.') != std::string::npos) {
                value = std::stod(s);
            } else {
                const auto slash = s.find('/');
                const double num = std::stod(s.substr(0, slash));
                const double den = slash == std::string::npos ? 1.0 : std::stod(s.substr(slash + 1));
                if (num <= 0 || den <= 0) return fail("Invalid ratio");
                value = ratioCents(num, den);
            }
        } catch (...) {
            return fail("Unreadable pitch value");
        }
        // Degrees 1..11; the 12th line is the octave (period).
        if (i < 11) cents[static_cast<size_t>(i + 1)] = value;
        else if (std::abs(value - 1200.0) > 0.5) return fail("Scale does not repeat at the octave");
    }
    offsets = fromCents(cents);
    for (double d : offsets)
        if (std::abs(d) > 100.0) return fail("Scale degree is more than a semitone from equal temperament");
    return true;
}

std::string midiNoteName(int midiNote) {
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const int pc = ((midiNote % 12) + 12) % 12;
    const int octave = static_cast<int>(std::floor(midiNote / 12.0)) - 1;
    return std::string(names[pc]) + std::to_string(octave);
}

int pitchClassFromName(const std::string& name) {
    if (name.empty()) return -1;
    static const int base[7] = {9, 11, 0, 2, 4, 5, 7};  // A B C D E F G
    const char l = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    if (l < 'A' || l > 'G') return -1;
    int pc = base[l - 'A'];
    for (size_t i = 1; i < name.size(); ++i) {
        if (name[i] == '#') ++pc;
        else if (name[i] == 'b') --pc;
        else return -1;
    }
    return ((pc % 12) + 12) % 12;
}

}  // namespace pitchcore
