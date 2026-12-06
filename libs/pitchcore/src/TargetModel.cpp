#include "pitchcore/TargetModel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace pitchcore {

namespace {

const double kPythFifthExcess = 1200.0 * std::log2(1.5) - 700.0;  // 1.955 c

int letterIndex(char l) {  // C=0 .. B=6
    switch (l) {
        case 'C': return 0;
        case 'D': return 1;
        case 'E': return 2;
        case 'F': return 3;
        case 'G': return 4;
        case 'A': return 5;
        case 'B': return 6;
        default: return 0;
    }
}

int letterPc(char l) {
    static const int pcs[7] = {0, 2, 4, 5, 7, 9, 11};
    return pcs[letterIndex(l)];
}

int floorDiv(int a, int b) { return static_cast<int>(std::floor(static_cast<double>(a) / b)); }
int mod(int a, int b) { return ((a % b) + b) % b; }

int fifthsOf(const Spelling& s) {
    static const int base[7] = {3, 5, 0, 2, 4, -1, 1};  // A B C D E F G
    return base[s.letter - 'A'] + 7 * s.accidental;
}

Spelling spellingAt(int chainPos) {
    static const char letters[7] = {'F', 'C', 'G', 'D', 'A', 'E', 'B'};
    const int shifted = chainPos + 1;
    return {letters[mod(shifted, 7)], floorDiv(shifted, 7)};
}

int chainBase(int pc) { return mod(pc * 7, 12); }  // chain position of pc in [0, 12)

bool consistent(const Spelling& s, int midi) { return s.known() && s.pitchClass() == mod(midi, 12) && std::abs(s.accidental) <= 2; }

// Written octave of a spelled note (B#3 sounds as C4 but is written in octave 3).
int octaveOf(int midi, const Spelling& s) { return floorDiv(midi - (letterPc(s.letter) + s.accidental), 12) - 1; }

double refOffsetCents(double referenceHz) { return 1200.0 * std::log2(referenceHz / 440.0); }

// Open-string frame: Pythagorean chain anchored on A (A = 0, E = +2, D = -2, G = -3.9 ...).
double frameCents(int midi, const Spelling& s, double refOffset) {
    return 100.0 * midi + (fifthsOf(s) - 3) * kPythFifthExcess + refOffset;
}

struct KeyInfo {
    int tonicPos = 0;  // chain position of the tonic
    bool minor = false;
    // Natural diatonic window on the chain of fifths.
    int lo() const { return minor ? tonicPos - 4 : tonicPos - 1; }
    int hi() const { return minor ? tonicPos + 2 : tonicPos + 5; }
    // Window including the raised 6th and 7th of minor (melodic/harmonic minor).
    int hiExtended() const { return minor ? tonicPos + 5 : tonicPos + 5; }
};

KeyInfo keyInfo(const KeyContext& k) {
    KeyInfo i;
    i.tonicPos = k.tonic.known() ? fifthsOf(k.tonic) : 0;
    i.minor = k.minor;
    return i;
}

void degreeOf(const Spelling& s, const KeyContext& key, int& degree, int& alteration) {
    if (!s.known()) {
        degree = 0;
        alteration = 0;
        return;
    }
    const Spelling tonic = key.tonic.known() ? key.tonic : Spelling{'C', 0};
    degree = mod(letterIndex(s.letter) - letterIndex(tonic.letter), 7) + 1;
    const KeyInfo ki = keyInfo(key);
    // The diatonic chain position carrying this letter.
    int diatonic = ki.lo();
    for (int p = ki.lo(); p <= ki.hi(); ++p)
        if (spellingAt(p).letter == s.letter) { diatonic = p; break; }
    alteration = (fifthsOf(s) - diatonic) / 7;
}

bool isStable(int degree, int alteration) { return alteration == 0 && (degree == 1 || degree == 3 || degree == 5); }

double harmonicMean(double a, double b) { return a + b > 0.0 ? 2.0 * a * b / (a + b) : 0.0; }

// ---- profile (skyline) Cholesky for the sparse SPD normal equations ----

class SkylineSystem {
public:
    explicit SkylineSystem(int n) : n_(n), first_(static_cast<size_t>(n)), rhs_(static_cast<size_t>(n), 0.0) {
        for (int i = 0; i < n; ++i) first_[static_cast<size_t>(i)] = i;
    }

    void notePair(int a, int b) {
        const int lo = std::min(a, b), hi = std::max(a, b);
        first_[static_cast<size_t>(hi)] = std::min(first_[static_cast<size_t>(hi)], lo);
    }

    void allocate() {
        offset_.resize(static_cast<size_t>(n_) + 1);
        offset_[0] = 0;
        for (int i = 0; i < n_; ++i)
            offset_[static_cast<size_t>(i) + 1] = offset_[static_cast<size_t>(i)] + static_cast<size_t>(i - first_[static_cast<size_t>(i)] + 1);
        a_.assign(offset_.back(), 0.0);
    }

    double& at(int row, int col) {  // col <= row, col >= first[row]
        return a_[offset_[static_cast<size_t>(row)] + static_cast<size_t>(col - first_[static_cast<size_t>(row)])];
    }

    // weight * (x_i - target)^2
    void addAnchor(int i, double w, double target) {
        at(i, i) += w;
        rhs_[static_cast<size_t>(i)] += w * target;
    }

    // weight * (x_j - x_i - interval)^2
    void addDifference(int i, int j, double w, double interval) {
        at(i, i) += w;
        at(j, j) += w;
        if (i > j) at(i, j) -= w;
        else at(j, i) -= w;
        rhs_[static_cast<size_t>(j)] += w * interval;
        rhs_[static_cast<size_t>(i)] -= w * interval;
    }

    std::vector<double> solve() {
        // In-place Cholesky L L^T on the profile.
        for (int i = 0; i < n_; ++i) {
            const int fi = first_[static_cast<size_t>(i)];
            for (int j = fi; j <= i; ++j) {
                const int fj = first_[static_cast<size_t>(j)];
                const int k0 = std::max(fi, fj);
                double sum = at(i, j);
                for (int k = k0; k < j; ++k) sum -= at(i, k) * at(j, k);
                if (j == i) {
                    at(i, i) = std::sqrt(std::max(sum, 1e-12));
                } else {
                    at(i, j) = sum / at(j, j);
                }
            }
        }
        std::vector<double> y(rhs_);
        for (int i = 0; i < n_; ++i) {
            double s = y[static_cast<size_t>(i)];
            for (int k = first_[static_cast<size_t>(i)]; k < i; ++k) s -= at(i, k) * y[static_cast<size_t>(k)];
            y[static_cast<size_t>(i)] = s / at(i, i);
        }
        for (int i = n_ - 1; i >= 0; --i) {
            y[static_cast<size_t>(i)] /= at(i, i);
            const double yi = y[static_cast<size_t>(i)];
            for (int k = first_[static_cast<size_t>(i)]; k < i; ++k) y[static_cast<size_t>(k)] -= at(i, k) * yi;
        }
        return y;
    }

private:
    int n_;
    std::vector<int> first_;
    std::vector<size_t> offset_;
    std::vector<double> a_;
    std::vector<double> rhs_;
};

struct Prepared {
    std::vector<ContextNote> notes;  // sorted copy with spellings filled
    std::vector<size_t> order;       // sorted index -> input index
};

Prepared prepare(const std::vector<ContextNote>& in, const std::vector<KeyContext>& keys) {
    Prepared p;
    p.order.resize(in.size());
    std::iota(p.order.begin(), p.order.end(), size_t{0});
    std::stable_sort(p.order.begin(), p.order.end(), [&](size_t a, size_t b) {
        if (in[a].start != in[b].start) return in[a].start < in[b].start;
        if (in[a].voice != in[b].voice) return in[a].voice < in[b].voice;
        return in[a].midi < in[b].midi;
    });
    p.notes.reserve(in.size());
    for (size_t idx : p.order) p.notes.push_back(in[idx]);
    for (auto& n : p.notes) {
        if (n.keyIndex < 0 || n.keyIndex >= static_cast<int>(keys.size())) n.keyIndex = 0;
        if (!consistent(n.spelling, n.midi)) n.spelling = Spelling{};
        if (!(n.weight >= 0.0) || !std::isfinite(n.weight)) n.weight = 0.0;
    }
    spellNotes(p.notes, keys);
    return p;
}

const std::array<double, 12>& kkMajor() {
    static const std::array<double, 12> p{6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
    return p;
}
const std::array<double, 12>& kkMinor() {
    static const std::array<double, 12> p{6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
    return p;
}

double correlation(const std::array<double, 12>& hist, const std::array<double, 12>& profile, int tonicPc) {
    double mh = 0, mp = 0;
    for (int i = 0; i < 12; ++i) {
        mh += hist[static_cast<size_t>(i)];
        mp += profile[static_cast<size_t>(i)];
    }
    mh /= 12.0;
    mp /= 12.0;
    double sxy = 0, sxx = 0, syy = 0;
    for (int i = 0; i < 12; ++i) {
        const double x = hist[static_cast<size_t>(mod(i + tonicPc, 12))] - mh;
        const double y = profile[static_cast<size_t>(i)] - mp;
        sxy += x * y;
        sxx += x * x;
        syy += y * y;
    }
    return sxx > 0 && syy > 0 ? sxy / std::sqrt(sxx * syy) : 0.0;
}

Spelling tonicSpelling(int pc, bool minor) {
    // Conventional key names (fewest accidentals; F# major, Eb minor on the 6-accidental ties).
    static const Spelling major[12] = {{'C', 0}, {'D', -1}, {'D', 0}, {'E', -1}, {'E', 0}, {'F', 0},
                                       {'F', 1}, {'G', 0}, {'A', -1}, {'A', 0}, {'B', -1}, {'B', 0}};
    static const Spelling minorK[12] = {{'C', 0}, {'C', 1}, {'D', 0}, {'E', -1}, {'E', 0}, {'F', 0},
                                        {'F', 1}, {'G', 0}, {'G', 1}, {'A', 0}, {'B', -1}, {'B', 0}};
    return minor ? minorK[mod(pc, 12)] : major[mod(pc, 12)];
}

}  // namespace

std::string KeyContext::name() const { return (tonic.known() ? tonic.name() : std::string("C")) + (minor ? " minor" : " major"); }

double melodicIntervalCents(int fromMidi, const Spelling& from, int toMidi, const Spelling& to) {
    if (!consistent(from, fromMidi) || !consistent(to, toMidi)) return 100.0 * (toMidi - fromMidi);
    return 100.0 * (toMidi - fromMidi) + (fifthsOf(to) - fifthsOf(from)) * kPythFifthExcess;
}

double justIntervalCents(int lowerMidi, const Spelling& lower, int upperMidi, const Spelling& upper) {
    if (upperMidi < lowerMidi) return -justIntervalCents(upperMidi, upper, lowerMidi, lower);
    if (!consistent(lower, lowerMidi) || !consistent(upper, upperMidi)) {
        // Unknown spelling: use the usual consonance for the semitone size.
        static const double bySemis[12] = {0.0, 111.731, 203.910, 315.641, 386.314, 498.045,
                                           590.224, 701.955, 813.686, 884.359, 996.090, 1088.269};
        const int s = upperMidi - lowerMidi;
        return 1200.0 * (s / 12) + bySemis[s % 12];
    }
    const int gs = (letterIndex(upper.letter) + 7 * octaveOf(upperMidi, upper)) -
                   (letterIndex(lower.letter) + 7 * octaveOf(lowerMidi, lower));
    const int semis = upperMidi - lowerMidi;
    const int octaves = floorDiv(gs, 7);
    const int g = gs - 7 * octaves;
    const int s = semis - 12 * octaves;
    struct Entry { int g, s; double cents; };
    static const Entry table[] = {
        {0, 0, 0.0},       {0, 1, 70.672},    {1, 1, 111.731},  {1, 2, 203.910},  {1, 3, 274.582},
        {2, 3, 315.641},   {2, 4, 386.314},   {3, 4, 427.373},  {3, 5, 498.045},  {3, 6, 590.224},
        {4, 6, 609.776},   {4, 7, 701.955},   {4, 8, 772.627},  {5, 8, 813.686},  {5, 9, 884.359},
        {5, 10, 976.537},  {6, 9, 925.415},   {6, 10, 996.090}, {6, 11, 1088.269}, {0, -1, -70.672},
    };
    for (const auto& e : table)
        if (e.g == g && e.s == s) return 1200.0 * octaves + e.cents;
    return melodicIntervalCents(lowerMidi, lower, upperMidi, upper);
}

void spellNotes(std::vector<ContextNote>& notes, const std::vector<KeyContext>& keys) {
    const KeyContext fallback{};
    // Next/previous note in the same voice, by start time.
    std::vector<size_t> order(notes.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (notes[a].voice != notes[b].voice) return notes[a].voice < notes[b].voice;
        return notes[a].start < notes[b].start;
    });
    std::vector<long> next(notes.size(), -1), prev(notes.size(), -1);
    for (size_t k = 0; k + 1 < order.size(); ++k)
        if (notes[order[k]].voice == notes[order[k + 1]].voice) {
            next[order[k]] = static_cast<long>(order[k + 1]);
            prev[order[k + 1]] = static_cast<long>(order[k]);
        }
    for (size_t i = 0; i < notes.size(); ++i) {
        auto& n = notes[i];
        if (consistent(n.spelling, n.midi)) continue;
        const KeyContext& key =
            n.keyIndex >= 0 && n.keyIndex < static_cast<int>(keys.size()) ? keys[static_cast<size_t>(n.keyIndex)] : fallback;
        const KeyInfo ki = keyInfo(key);
        const int base = chainBase(mod(n.midi, 12));
        const int lo = ki.lo(), hi = ki.hiExtended();
        int chosen = 0;
        bool found = false;
        for (int k = -3; k <= 3 && !found; ++k) {
            const int p = base + 12 * k;
            if (p >= lo && p <= hi) { chosen = p; found = true; }
        }
        if (!found) {
            // Chromatic note: the nearest spellings above and below the key's window on the line of
            // fifths (sharper / flatter). A double accidental is never used when a natural or single
            // accidental spelling exists; between those, a note a step below its successor is spelled
            // raised (leading upward) and a step above it lowered; otherwise the spelling closest
            // to the key wins (D natural in F# major, not C double sharp).
            int sharpPos = base, flatPos = base;
            while (sharpPos <= hi) sharpPos += 12;
            while (sharpPos - 12 > hi) sharpPos -= 12;
            while (flatPos >= lo) flatPos -= 12;
            while (flatPos + 12 < lo) flatPos += 12;
            auto isDouble = [](int pos) { return pos < -8 || pos > 12; };  // Fb .. B# are single
            auto single = [&](int pos) {
                while (pos > 12) pos -= 12;
                while (pos < -8) pos += 12;
                return pos;
            };
            if (isDouble(sharpPos)) sharpPos = single(sharpPos);
            if (isDouble(flatPos)) flatPos = single(flatPos);
            const int distSharp = std::max({0, lo - sharpPos, sharpPos - hi});
            const int distFlat = std::max({0, lo - flatPos, flatPos - hi});
            int dir = 0;
            if (sharpPos != flatPos && next[i] >= 0) {
                const int d = notes[static_cast<size_t>(next[i])].midi - n.midi;
                // Only a step resolution decides, and only between spellings that are both near the key.
                if ((d == 1 || d == 2) && distSharp <= 6) dir = 1;
                else if ((d == -1 || d == -2) && distFlat <= 6) dir = -1;
            }
            if (dir == 0) dir = distSharp <= distFlat ? 1 : -1;
            chosen = dir > 0 ? sharpPos : flatPos;
        }
        n.spelling = spellingAt(chosen);
    }
}

std::vector<NoteTarget> contextTargets(const std::vector<ContextNote>& input, const TargetContext& ctx) {
    std::vector<NoteTarget> out(input.size());
    if (input.empty()) return out;
    std::vector<KeyContext> keys = ctx.keys;
    if (keys.empty()) keys.push_back(KeyContext{});
    const double refOff = refOffsetCents(ctx.referenceHz);
    Prepared p = prepare(input, keys);
    const int n = static_cast<int>(p.notes.size());
    const auto& w = ctx.weights;

    std::vector<NoteTarget> sorted(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const auto& note = p.notes[static_cast<size_t>(i)];
        auto& t = sorted[static_cast<size_t>(i)];
        t.equalCents = 100.0 * note.midi + refOff;
        degreeOf(note.spelling, keys[static_cast<size_t>(note.keyIndex)], t.scaleDegree, t.alteration);
    }

    if (ctx.style == TargetStyle::Fixed) {
        Tuning tuning = ctx.fixedTuning;
        tuning.referenceHz = ctx.referenceHz;
        for (int i = 0; i < n; ++i) {
            const auto& note = p.notes[static_cast<size_t>(i)];
            auto& t = sorted[static_cast<size_t>(i)];
            t.cents = targetCents(tuning, note.midi, note.spelling, keys[static_cast<size_t>(note.keyIndex)].tonic);
            t.reasons = ReasonFixed;
        }
    } else {
        const double sr = ctx.sampleRate > 0 ? ctx.sampleRate : 48000.0;
        SkylineSystem sys(n);

        // ---- collect pair constraints ----
        struct Pair { int i, j; double weight, interval; bool harmonic; };
        std::vector<Pair> pairs;

        // Melodic: consecutive notes of the same voice.
        {
            std::vector<int> byVoice(static_cast<size_t>(n));
            std::iota(byVoice.begin(), byVoice.end(), 0);
            std::stable_sort(byVoice.begin(), byVoice.end(), [&](int a, int b) {
                return p.notes[static_cast<size_t>(a)].voice < p.notes[static_cast<size_t>(b)].voice;
            });
            for (size_t k = 0; k + 1 < byVoice.size(); ++k) {
                const int a = byVoice[k], b = byVoice[k + 1];
                const auto& na = p.notes[static_cast<size_t>(a)];
                const auto& nb = p.notes[static_cast<size_t>(b)];
                if (na.voice != nb.voice) continue;
                const double gap = static_cast<double>(nb.start - na.end) / sr;
                if (gap > w.maxMelodicGapSeconds) continue;
                double factor = 1.0 - std::max(0.0, gap) / std::max(1e-6, w.maxMelodicGapSeconds);
                const int leap = std::abs(nb.midi - na.midi);
                if (leap > 12) factor *= 0.5;
                if (leap == 0 && na.spelling.letter == nb.spelling.letter && na.spelling.accidental == nb.spelling.accidental)
                    factor *= 1.5;  // repeated note: should stay put
                double interval = melodicIntervalCents(na.midi, na.spelling, nb.midi, nb.spelling);
                // Tendency: a diatonic semitone resolving to a stable degree (or an altered note moving
                // in the direction of its alteration) leans toward its goal.
                const int letterStep = mod(letterIndex(nb.spelling.letter) - letterIndex(na.spelling.letter), 7);
                const bool diatonicSemitone = leap == 1 && (letterStep == 1 || letterStep == 6);
                if (diatonicSemitone) {
                    const auto& ta = sorted[static_cast<size_t>(a)];
                    const auto& tb = sorted[static_cast<size_t>(b)];
                    const int dir = nb.midi > na.midi ? 1 : -1;
                    const bool resolves = isStable(tb.scaleDegree, tb.alteration) || (ta.alteration != 0 && ta.alteration == dir);
                    if (resolves) {
                        interval -= dir * w.tendencyCents;
                        sorted[static_cast<size_t>(a)].reasons |= ReasonLeadingTone;
                    }
                }
                const double weight = w.melodic * harmonicMean(na.weight, nb.weight) * factor;
                if (weight > 0.0) pairs.push_back({a, b, weight, interval, false});
            }
        }
        // Harmonic: notes overlapping in time.
        const auto minOverlap = static_cast<SampleIndex>(w.minHarmonicOverlapSeconds * sr);
        for (int a = 0; a < n; ++a) {
            const auto& na = p.notes[static_cast<size_t>(a)];
            for (int b = a + 1; b < n; ++b) {
                const auto& nb = p.notes[static_cast<size_t>(b)];
                if (nb.start >= na.end - minOverlap) break;  // sorted by start: no later note overlaps enough
                const SampleIndex overlap = std::min(na.end, nb.end) - std::max(na.start, nb.start);
                if (overlap < minOverlap) continue;
                const int lo = na.midi <= nb.midi ? a : b;
                const int hi = lo == a ? b : a;
                const auto& nl = p.notes[static_cast<size_t>(lo)];
                const auto& nh = p.notes[static_cast<size_t>(hi)];
                const double interval = justIntervalCents(nl.midi, nl.spelling, nh.midi, nh.spelling);
                const int simple = mod(nh.midi - nl.midi, 12);
                const bool consonant = simple == 0 || simple == 3 || simple == 4 || simple == 5 || simple == 7 ||
                                       simple == 8 || simple == 9;
                const double ow = std::min(1.0, static_cast<double>(overlap) / std::max<double>(1.0, 0.25 * sr));
                const double weight = w.harmonic * harmonicMean(nl.weight, nh.weight) * (consonant ? 1.0 : 0.3) * (0.5 + 0.5 * ow);
                if (weight > 0.0) {
                    pairs.push_back({lo, hi, weight, interval, true});
                    sorted[static_cast<size_t>(lo)].reasons |= ReasonHarmonic;
                    sorted[static_cast<size_t>(hi)].reasons |= ReasonHarmonic;
                }
            }
        }

        for (const auto& pr : pairs) sys.notePair(pr.i, pr.j);
        sys.allocate();

        for (int i = 0; i < n; ++i) {
            const auto& note = p.notes[static_cast<size_t>(i)];
            auto& t = sorted[static_cast<size_t>(i)];
            const double frame = frameCents(note.midi, note.spelling, refOff);
            double a = w.anchor * note.weight + 1e-4;
            const char L = note.spelling.letter;
            if (note.spelling.accidental == 0 && (L == 'G' || L == 'D' || L == 'A' || L == 'E')) {
                a += w.ringingUnison * note.weight;
                t.reasons |= ReasonRinging;
            } else if (note.spelling.accidental == 0 && (L == 'C' || L == 'B')) {
                a += w.ringingFifth * note.weight;
                t.reasons |= ReasonRinging;
            }
            const double open = std::clamp(static_cast<double>(note.openString), 0.0, 1.0);
            if (open > 0.0) {
                a += w.openString * open;
                if (open >= 0.5) t.reasons |= ReasonOpenString;
            }
            sys.addAnchor(i, a, frame);
            if (ctx.withPiano) {
                sys.addAnchor(i, w.piano * note.weight, t.equalCents);
                t.reasons |= ReasonPiano;
            }
        }
        for (const auto& pr : pairs) {
            sys.addDifference(pr.i, pr.j, pr.weight, pr.interval);
            if (!pr.harmonic) {
                sorted[static_cast<size_t>(pr.i)].reasons |= ReasonMelodic;
                sorted[static_cast<size_t>(pr.j)].reasons |= ReasonMelodic;
            }
        }
        const std::vector<double> x = sys.solve();
        for (int i = 0; i < n; ++i) sorted[static_cast<size_t>(i)].cents = x[static_cast<size_t>(i)];
    }

    for (size_t k = 0; k < p.order.size(); ++k) out[p.order[k]] = sorted[k];
    return out;
}

std::vector<double> contextTargetCents(const std::vector<ContextNote>& notes, const TargetContext& context) {
    const auto t = contextTargets(notes, context);
    std::vector<double> out(t.size());
    for (size_t i = 0; i < t.size(); ++i) out[i] = t[i].cents;
    return out;
}

std::vector<RelativeResult> relativeDeviation(const std::vector<ContextNote>& notes, const std::vector<double>& targets,
                                              double sampleRate, const RelativeOptions& o) {
    const size_t n = notes.size();
    std::vector<RelativeResult> out(n);
    if (n == 0 || targets.size() != n) return out;
    const double sr = sampleRate > 0 ? sampleRate : 48000.0;
    std::vector<size_t> order(n);
    std::iota(order.begin(), order.end(), size_t{0});
    auto centre = [&](size_t i) { return 0.5 * static_cast<double>(notes[i].start + notes[i].end) / sr; };
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return centre(a) < centre(b); });

    std::vector<double> t(n), r(n), w(n), robust(n, 1.0), ref(n, 0.0);
    std::vector<char> valid(n, 0);
    for (size_t k = 0; k < n; ++k) {
        const size_t i = order[k];
        t[k] = centre(i);
        valid[k] = notes[i].hasMeasurement() && std::isfinite(targets[i]) ? 1 : 0;
        r[k] = valid[k] ? notes[i].measuredCents - targets[i] : 0.0;
        const double open = std::clamp(static_cast<double>(notes[i].openString), 0.0, 1.0);
        w[k] = valid[k] ? std::max(0.0, notes[i].weight) * (1.0 + o.openStringEvidence * open) : 0.0;
    }
    const double sigma = std::max(1e-3, o.smoothingSeconds);
    const double reach = 3.0 * sigma;
    const int iterations = std::max(1, o.iterations);
    // Neighbour ranges and Gaussian x note weights are fixed across the robust iterations.
    std::vector<size_t> from(n), to(n), offset(n + 1, 0);
    {
        size_t lo = 0, hi = 0;
        for (size_t k = 0; k < n; ++k) {
            while (lo < n && t[lo] < t[k] - reach) ++lo;
            while (hi < n && t[hi] <= t[k] + reach) ++hi;
            from[k] = lo;
            to[k] = hi;
            offset[k + 1] = offset[k] + (hi - lo);
        }
    }
    std::vector<float> kernel(offset[n]);
    for (size_t k = 0; k < n; ++k)
        for (size_t j = from[k]; j < to[k]; ++j) {
            const double d = (t[j] - t[k]) / sigma;
            kernel[offset[k] + (j - from[k])] =
                j == k || !valid[j] ? 0.0f : static_cast<float>(std::exp(-0.5 * d * d) * w[j]);
        }
    for (int it = 0; it < iterations; ++it) {
        for (size_t k = 0; k < n; ++k) {
            double num = 0.0, den = o.priorWeight;
            const float* g0 = kernel.data() + offset[k];
            for (size_t j = from[k]; j < to[k]; ++j) {
                const double g = g0[j - from[k]] * robust[j];
                num += g * r[j];
                den += g;
            }
            ref[k] = den > 0.0 ? num / den : 0.0;
        }
        for (size_t k = 0; k < n; ++k) {
            if (!valid[k]) continue;
            const double e = std::abs(r[k] - ref[k]);
            robust[k] = e <= o.robustCents ? 1.0 : o.robustCents / e;
        }
    }
    for (size_t k = 0; k < n; ++k) {
        auto& res = out[order[k]];
        res.valid = valid[k] != 0;
        res.referenceCents = ref[k];
        res.absoluteDeviationCents = r[k];
        res.deviationCents = valid[k] ? r[k] - ref[k] : 0.0;
    }
    return out;
}

KeyEstimate estimateKey(const std::vector<int>& midi, const std::vector<double>& weights) {
    std::array<double, 12> hist{};
    for (size_t i = 0; i < midi.size(); ++i)
        hist[static_cast<size_t>(mod(midi[i], 12))] += i < weights.size() ? std::max(0.0, weights[i]) : 1.0;
    double best = -2, second = -2;
    KeyContext bestKey;
    for (int pc = 0; pc < 12; ++pc)
        for (int m = 0; m < 2; ++m) {
            const double c = correlation(hist, m ? kkMinor() : kkMajor(), pc);
            if (c > best) {
                second = best;
                best = c;
                bestKey = KeyContext{tonicSpelling(pc, m != 0), m != 0};
            } else if (c > second) {
                second = c;
            }
        }
    KeyEstimate e;
    e.key = bestKey;
    e.confidence = std::clamp((best - second) * 5.0, 0.0, 1.0);
    return e;
}

KeySegmentation keyFromNotes(const std::vector<ContextNote>& notes, double sampleRate, double windowSeconds,
                             double changePenalty) {
    KeySegmentation seg;
    const size_t n = notes.size();
    seg.noteKey.assign(n, 0);
    if (n == 0) {
        seg.keys.push_back(KeyContext{});
        return seg;
    }
    const double sr = sampleRate > 0 ? sampleRate : 48000.0;
    std::vector<size_t> order(n);
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return notes[a].start < notes[b].start; });
    std::vector<double> tt(n);
    for (size_t k = 0; k < n; ++k) tt[k] = static_cast<double>(notes[order[k]].start) / sr;

    constexpr int K = 24;
    std::vector<std::array<double, K>> score(n);
    size_t lo = 0, hi = 0;
    const double half = 0.5 * std::max(1.0, windowSeconds);
    for (size_t k = 0; k < n; ++k) {
        while (lo < n && tt[lo] < tt[k] - half) ++lo;
        while (hi < n && tt[hi] <= tt[k] + half) ++hi;
        std::array<double, 12> hist{};
        for (size_t j = lo; j < hi; ++j) {
            const auto& nj = notes[order[j]];
            const double dur = std::max(0.05, static_cast<double>(nj.end - nj.start) / sr);
            hist[static_cast<size_t>(mod(nj.midi, 12))] += dur * (nj.weight > 0 ? 1.0 : 0.5);
        }
        for (int key = 0; key < K; ++key)
            score[k][static_cast<size_t>(key)] = correlation(hist, key >= 12 ? kkMinor() : kkMajor(), key % 12);
    }
    // Viterbi with a change penalty.
    std::vector<std::array<double, K>> acc(n);
    std::vector<std::array<int, K>> back(n);
    for (int key = 0; key < K; ++key) acc[0][static_cast<size_t>(key)] = score[0][static_cast<size_t>(key)];
    for (size_t k = 1; k < n; ++k) {
        int bestPrev = 0;
        for (int key = 1; key < K; ++key)
            if (acc[k - 1][static_cast<size_t>(key)] > acc[k - 1][static_cast<size_t>(bestPrev)]) bestPrev = key;
        for (int key = 0; key < K; ++key) {
            const double stay = acc[k - 1][static_cast<size_t>(key)];
            const double change = acc[k - 1][static_cast<size_t>(bestPrev)] - changePenalty;
            if (stay >= change) {
                acc[k][static_cast<size_t>(key)] = stay + score[k][static_cast<size_t>(key)];
                back[k][static_cast<size_t>(key)] = key;
            } else {
                acc[k][static_cast<size_t>(key)] = change + score[k][static_cast<size_t>(key)];
                back[k][static_cast<size_t>(key)] = bestPrev;
            }
        }
    }
    int cur = 0;
    for (int key = 1; key < K; ++key)
        if (acc[n - 1][static_cast<size_t>(key)] > acc[n - 1][static_cast<size_t>(cur)]) cur = key;
    std::vector<int> path(n);
    for (size_t k = n; k-- > 0;) {
        path[k] = cur;
        cur = back[k][static_cast<size_t>(cur)];
    }
    // Name each region's tonic with the enharmonic spelling whose key signature is nearest the
    // piece's main key (C# major, not Db major, inside an E major piece), so that spellings and
    // therefore Pythagorean/just targets stay consistent across region boundaries.
    std::array<double, K> durationOf{};
    for (size_t k = 0; k < n; ++k) {
        const auto& nk = notes[order[k]];
        durationOf[static_cast<size_t>(path[k])] += std::max(0.05, static_cast<double>(nk.end - nk.start) / sr);
    }
    int mainKey = 0;
    for (int key = 1; key < K; ++key)
        if (durationOf[static_cast<size_t>(key)] > durationOf[static_cast<size_t>(mainKey)]) mainKey = key;
    auto signatureOf = [](const Spelling& tonic, bool minor) { return fifthsOf(tonic) - (minor ? 3 : 0); };
    const Spelling mainTonic = tonicSpelling(mainKey % 12, mainKey >= 12);
    const int mainSig = signatureOf(mainTonic, mainKey >= 12);
    auto nameKey = [&](int key, int prevSig) {
        const bool minor = key >= 12;
        const int base = chainBase(key % 12);
        Spelling best = tonicSpelling(key % 12, minor);
        double bestCost = 1e9;
        for (int k = -2; k <= 2; ++k) {
            const int pos = base + 12 * k;
            if (pos < -8 || pos > 12) continue;  // tonic with at most one accidental
            const Spelling sp = spellingAt(pos);
            const int sig = signatureOf(sp, minor);
            const double cost = std::abs(sig - mainSig) + 0.5 * std::abs(sig - prevSig) +
                                2.0 * std::max(0, std::abs(sig) - 7);
            if (cost < bestCost - 1e-9) {
                bestCost = cost;
                best = sp;
            }
        }
        return best;
    };
    std::array<int, K> indexOf;
    indexOf.fill(-1);
    int prevSig = mainSig;
    for (size_t k = 0; k < n; ++k) {
        const int key = path[k];
        if (indexOf[static_cast<size_t>(key)] < 0) {
            const Spelling tonic = key == mainKey ? mainTonic : nameKey(key, prevSig);
            indexOf[static_cast<size_t>(key)] = static_cast<int>(seg.keys.size());
            seg.keys.push_back(KeyContext{tonic, key >= 12});
        }
        const KeyContext& kc = seg.keys[static_cast<size_t>(indexOf[static_cast<size_t>(key)])];
        prevSig = signatureOf(kc.tonic, kc.minor);
        seg.noteKey[order[k]] = indexOf[static_cast<size_t>(key)];
    }
    return seg;
}

}  // namespace pitchcore
