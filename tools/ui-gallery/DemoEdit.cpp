#include "DemoEdit.h"

#include <algorithm>
#include <cmath>

namespace fermata::gallery
{

namespace
{
    constexpr double pi = juce::MathConstants<double>::pi;

    juce::uint32 hash (juce::uint32 x) noexcept
    {
        x ^= x >> 16; x *= 0x7feb352dU;
        x ^= x >> 15; x *= 0x846ca68bU;
        x ^= x >> 16;
        return x;
    }

    double unit (juce::uint32 x) noexcept { return (double) hash (x) / 4294967296.0; }

    /** A sound made of many short grains between two frequencies: page turns, breaths, clicks. */
    struct NoiseSound
    {
        int id;
        ui::NoiseKind kind;
        double start, length;      // seconds, in the performance
        float lowHz, highHz;
        float amplitude;
        double grainSeconds;
        ui::NoiseState state;

        double envelope (double t) const
        {
            const auto x = (t - start) / length;
            if (x <= 0.0 || x >= 1.0)
                return 0.0;

            if (kind == ui::NoiseKind::pageTurn)   // two crinkles
                return std::sin (pi * x) * (0.55 + 0.45 * std::abs (std::sin (pi * 2.6 * x)));

            if (kind == ui::NoiseKind::bowClick)
                return std::exp (-x * 6.0);

            return std::sin (pi * x);
        }

        double sample (double t) const
        {
            const auto e = envelope (t);
            if (e <= 0.0)
                return 0.0;

            const auto slot = grainSeconds / 8.0;
            const auto k0 = (juce::int64) std::floor ((t - grainSeconds) / slot);
            const auto k1 = (juce::int64) std::floor (t / slot);
            double v = 0.0;

            for (auto k = k0; k <= k1; ++k)
            {
                const auto seed = (juce::uint32) (k * 2654435761LL) ^ (juce::uint32) (id * 97);
                const auto grainStart = (double) k * slot;
                const auto x = (t - grainStart) / grainSeconds;
                if (x < 0.0 || x >= 1.0)
                    continue;

                const auto hz = lowHz * std::pow (highHz / lowHz, unit (seed));
                const auto phase = 2.0 * pi * unit (seed + 1);
                v += std::sin (2.0 * pi * hz * (t - grainStart) + phase) * (0.5 - 0.5 * std::cos (2.0 * pi * x));
            }

            return amplitude * e * v * 0.35;
        }
    };

    std::vector<NoiseSound> boardNoises()
    {
        using K = ui::NoiseKind;
        using S = ui::NoiseState;
        return {
            { 1, K::pageTurn,   252.630, 0.475, 180.0f, 9600.0f, 0.060f, 0.004, S::review },
            { 2, K::chairCreak, 107.200, 0.420, 220.0f, 1900.0f, 0.040f, 0.012, S::healed },
            { 3, K::breath,      58.300, 0.520, 500.0f, 5200.0f, 0.012f, 0.006, S::kept },
            { 4, K::bowClick,   123.900, 0.008, 900.0f, 14000.0f, 0.220f, 0.0015, S::healed },
            { 5, K::bowClick,   381.400, 0.008, 900.0f, 14000.0f, 0.200f, 0.0015, S::review },
            { 6, K::rumble,     580.000, 4.200,  32.0f,   95.0f, 0.030f, 0.060, S::review },
        };
    }

    /** The performance: notes and noises in performance time (seconds). */
    struct Performance
    {
        const std::vector<DemoEdit::Note>* notes = nullptr;
        std::vector<NoiseSound> noiseSounds;

        static double dynamics (double t) { return 0.55 + 0.45 * std::sin (t / 23.0) * std::sin (t / 61.0 + 1.0); }

        /** Peak amplitude at t, for the waveform. */
        double envelope (double t) const
        {
            double e = 0.0;
            const auto& n = *notes;
            auto it = std::upper_bound (n.begin(), n.end(), t, [] (double v, const DemoEdit::Note& note) { return v < note.start; });

            for (int back = 0; back < 3 && it != n.begin(); ++back)
            {
                --it;
                e += it->amplitude * noteEnvelope (*it, t - it->start) * (it->secondHz > 0.0 ? 2.0 : 1.4);
            }

            for (const auto& s : noiseSounds)
                if (s.state != ui::NoiseState::healed)
                    e += s.amplitude * s.envelope (t) * 1.3;

            return e * dynamics (t) + 0.0008;
        }

        static double noteEnvelope (const DemoEdit::Note& n, double x)
        {
            if (x < 0.0 || x > n.length + 0.09)
                return 0.0;

            const auto attack = juce::jmin (1.0, x / 0.035);
            const auto release = x > n.length ? 1.0 - (x - n.length) / 0.09 : 1.0;
            return attack * release * (0.85 + 0.15 * std::sin (pi * juce::jmin (1.0, x / n.length)));
        }

        static double tone (double hz, double x, float amplitude, double env)
        {
            // Bowed-string partials with vibrato; harmonics by recurrence (one sin and cos per sample).
            const auto depth = 9.0 / 1200.0 * std::log (2.0);
            const auto theta = 2.0 * pi * hz * (x - depth * std::cos (2.0 * pi * 5.6 * x) / (2.0 * pi * 5.6));
            const auto s1 = std::sin (theta), c1 = std::cos (theta);
            const auto harmonics = juce::jmin (14, (int) (16000.0 / hz));
            double prev = 0.0, cur = s1, v = 0.0;

            for (int h = 1; h <= harmonics; ++h)
            {
                const auto weight = (h == 1 ? 0.8 : 1.0) / std::pow ((double) h, 1.05) * (h >= 3 && h <= 6 ? 1.35 : 1.0);
                v += cur * weight;
                const auto next = 2.0 * c1 * cur - prev;
                prev = cur;
                cur = next;
            }

            return amplitude * env * v * 0.42;
        }

        double sample (double t, bool withHealed) const
        {
            double v = 0.0;
            const auto& n = *notes;
            auto it = std::upper_bound (n.begin(), n.end(), t, [] (double value, const DemoEdit::Note& note) { return value < note.start; });

            for (int back = 0; back < 3 && it != n.begin(); ++back)
            {
                --it;
                const auto x = t - it->start;
                const auto env = noteEnvelope (*it, x);
                if (env <= 0.0)
                    continue;

                v += tone (it->hz, x, it->amplitude, env);
                if (it->secondHz > 0.0)
                    v += tone (it->secondHz, x + 0.0013, it->amplitude * 0.8f, env);
            }

            v *= dynamics (t);

            for (const auto& s : noiseSounds)
                if (withHealed || s.state != ui::NoiseState::healed)
                    v += s.sample (t);

            // The room: a little noise under everything
            v += 0.00035 * (unit ((juce::uint32) (juce::int64) (t * DemoEdit::rate)) - 0.5);
            return v;
        }
    };

    std::vector<NoiseSound> soundsFor (const std::vector<ui::NoiseEvent>& events)
    {
        auto sounds = boardNoises();
        for (auto& s : sounds)
            for (const auto& e : events)
                if (e.id == s.id)
                    s.state = e.state;
        return sounds;
    }

    float fadeGain (ui::EditFadeShape shape, double x)
    {
        x = juce::jlimit (0.0, 1.0, x);
        switch (shape)
        {
            case ui::EditFadeShape::linear:  return (float) x;
            case ui::EditFadeShape::natural: return (float) ((std::pow (1000.0, x) - 1.0) / 999.0);
            case ui::EditFadeShape::smooth:  break;
        }
        return (float) (0.5 - 0.5 * std::cos (x * pi));
    }

    /** Gain of the comp at timeline t (0 outside any piece), and where t is in the performance. */
    float gainAt (const std::vector<DemoEdit::Piece>& pieces, juce::int64 t, juce::int64& source)
    {
        auto it = std::upper_bound (pieces.begin(), pieces.end(), t, [] (juce::int64 v, const DemoEdit::Piece& p) { return v < p.start; });
        if (it == pieces.begin())
            return 0.0f;

        --it;
        if (t >= it->end)
            return 0.0f;

        source = it->source + (t - it->start);
        auto g = std::pow (10.0f, it->gainDb / 20.0f);

        if (it->fadeIn > 0 && t < it->start + it->fadeIn)
            g *= fadeGain (it->fadeInShape, (double) (t - it->start) / (double) it->fadeIn);
        if (it->fadeOut > 0 && t > it->end - it->fadeOut)
            g *= fadeGain (it->fadeOutShape, (double) (it->end - t) / (double) it->fadeOut);

        return g;
    }

    class DemoAudio : public ui::HeardAudio
    {
    public:
        DemoAudio (const std::vector<DemoEdit::Note>& n, std::vector<DemoEdit::Piece> p, const std::vector<ui::NoiseEvent>& events, bool original)
            : pieces (std::move (p)), withHealed (original)
        {
            performance.notes = &n;
            performance.noiseSounds = soundsFor (events);
        }

        double getSampleRate() const override  { return DemoEdit::rate; }
        juce::int64 getLength() const override { return pieces.empty() ? 0 : pieces.back().end; }

        void read (float* dest, juce::int64 start, int numSamples) const override
        {
            for (int i = 0; i < numSamples; ++i)
            {
                juce::int64 source = 0;
                const auto g = gainAt (pieces, start + i, source);
                dest[i] = g > 0.0f ? (float) (g * performance.sample ((double) source / DemoEdit::rate, withHealed)) : 0.0f;
            }
        }

    private:
        Performance performance;
        std::vector<DemoEdit::Piece> pieces;
        bool withHealed;
    };
}

//==============================================================================
class DemoEdit::Waveform : public ui::WaveformSource
{
public:
    explicit Waveform (const DemoEdit& o) : owner (o) {}

    juce::int64 getLengthInSamples() const override { return owner.getEditLength(); }
    double getSampleRate() const override           { return rate; }
    int getNumChannels() const override             { return 1; }
    juce::uint32 getVersion() const override        { return owner.version; }

    void getBins (int, juce::int64 startSample, int numBins, double samplesPerBin, std::vector<Bin>& out) const override
    {
        out.assign ((size_t) juce::jmax (0, numBins), {});
        Performance performance;
        performance.notes = &owner.notes;
        performance.noiseSounds = soundsFor (owner.noises);

        for (int i = 0; i < numBins; ++i)
        {
            double peak = 0.0;
            const int probes = juce::jlimit (1, 8, (int) (samplesPerBin / 2400.0) + 1);

            for (int k = 0; k < probes; ++k)
            {
                const auto t = (juce::int64) ((double) startSample + samplesPerBin * (i + (k + 0.5) / probes));
                juce::int64 source = 0;
                const auto g = gainAt (owner.pieces, t, source);
                if (g > 0.0f)
                    peak = juce::jmax (peak, g * performance.envelope ((double) source / rate));
            }

            const auto p = (float) juce::jmin (1.0, peak);
            out[(size_t) i] = { -p, p, p * 0.42f };
        }
    }

private:
    const DemoEdit& owner;
};

//==============================================================================
DemoEdit::DemoEdit()
{
    // The performance: D minor arpeggios and chords, phrases breathing every few bars, a gap
    // where the page is turned at 4:12.6.
    const double scale[] = { 293.66, 329.63, 349.23, 392.0, 440.0, 466.16, 523.25, 587.33, 659.25, 698.46, 783.99, 880.0 };
    double t = 0.35;
    juce::uint32 seed = 7;

    while (t < 868.0)
    {
        if (t > 252.4 && t < 253.25)
        {
            t = 253.25;
            continue;
        }

        const auto r = unit (++seed);
        Note n;
        n.start = t;
        n.length = 0.17 + unit (++seed) * 0.42;
        const auto degree = (size_t) (unit (++seed) * 12.0);
        const auto octave = unit (++seed) < 0.18 ? 0.5 : 1.0;
        n.hz = scale[degree] * octave;
        n.amplitude = (float) (0.16 + 0.09 * unit (++seed));
        if (r < 0.12)
            n.secondHz = n.hz * 1.5;   // a fifth: chords of the Chaconne
        notes.push_back (n);

        t += n.length + (unit (++seed) < 0.07 ? 0.35 : 0.01);
    }

    // The comp: take 3 with take 5 from 4:09.8 to 4:15.3, and bars 133 to 140 down 1.5 dB.
    auto piece = [] (double from, double to, int take, float gainDb = 0.0f)
    {
        Piece p;
        p.start = at (from);
        p.end = at (to);
        p.source = p.start;
        p.take = take;
        p.gainDb = gainDb;
        return p;
    };

    pieces = { piece (0.0, 249.8, 3), piece (249.8, 255.3, 5), piece (255.3, 478.0, 3),
               piece (478.0, 484.2, 3, -1.5f), piece (484.2, 869.0, 3) };
    pieces.front().fadeIn = at (0.120);
    pieces.back().fadeOut = at (3.5);
    pieces.back().fadeOutShape = ui::EditFadeShape::natural;

    for (const auto& s : boardNoises())
    {
        ui::NoiseEvent e;
        e.id = s.id;
        e.kind = s.kind;
        e.start = at (s.start);
        e.end = at (s.start + s.length);
        e.lowHz = s.lowHz;
        e.highHz = s.highHz;
        e.state = s.state;
        e.confidence = 0.9f;
        e.levelDb = 18.0f;
        noises.push_back (e);
    }

    std::sort (noises.begin(), noises.end(), [] (const auto& a, const auto& b) { return a.start < b.start; });
    initial = { pieces, noises, noiseReduction };

    // The board's history, oldest first
    for (const auto& [what, where] : { std::pair<const char*, const char*> { "Fade in 120 ms", "0:00.0" },
                                       { "Gain \xe2\x88\x92" "1.5 dB, 6.20 s", "7:58.0" },
                                       { "Heal chair creak", "1:47.2" },
                                       { "Heal bow click", "2:03.9" } })
    {
        ui::EditHistoryEntry e;
        e.what = juce::String (juce::CharPointer_UTF8 (what));
        e.where = where;
        steps.push_back ({ e, initial });
    }

    current = (int) steps.size() - 1;
    waveform = std::make_unique<Waveform> (*this);
}

std::shared_ptr<const ui::HeardAudio> DemoEdit::getHeardAudio() const
{
    return std::make_shared<DemoAudio> (notes, pieces, noises, comparing);
}

std::vector<ui::EditPiece> DemoEdit::getEditPieces() const
{
    std::vector<ui::EditPiece> out;

    for (size_t i = 0; i < pieces.size(); ++i)
    {
        const auto& p = pieces[i];
        ui::EditPiece e;
        e.start = p.start;
        e.end = p.end;
        e.gainDb = p.gainDb;
        e.label = "Take " + juce::String (p.take);
        e.joinedBefore = i > 0 && pieces[i - 1].end == p.start;
        e.joinedAfter = i + 1 < pieces.size() && pieces[i + 1].start == p.end;
        e.fadeIn = e.joinedBefore ? 0 : p.fadeIn;
        e.fadeOut = e.joinedAfter ? 0 : p.fadeOut;
        e.fadeInShape = p.fadeInShape;
        e.fadeOutShape = p.fadeOutShape;
        out.push_back (e);
    }

    return out;
}

juce::String DemoEdit::place (juce::int64 t) const
{
    const auto tenths = (juce::int64) std::floor ((double) t / rate * 10.0);
    return juce::String (tenths / 600) + ":" + juce::String ((double) (tenths % 600) / 10.0, 1).paddedLeft ('0', 4);
}

void DemoEdit::push (const juce::String& what, const juce::String& where)
{
    steps.resize ((size_t) (current + 1));
    ui::EditHistoryEntry e;
    e.what = what;
    e.where = where;
    steps.push_back ({ e, { pieces, noises, noiseReduction } });
    current = (int) steps.size() - 1;
    ++version;
}

void DemoEdit::splitPieces (juce::int64 t)
{
    for (size_t i = 0; i < pieces.size(); ++i)
        if (pieces[i].start < t && t < pieces[i].end)
        {
            auto right = pieces[i];
            right.source += t - right.start;
            right.start = t;
            right.fadeIn = 0;
            pieces[i].end = t;
            pieces[i].fadeOut = 0;
            pieces.insert (pieces.begin() + (std::ptrdiff_t) i + 1, right);
            return;
        }
}

bool DemoEdit::splitAt (juce::int64 t)
{
    const auto count = pieces.size();
    splitPieces (t);
    if (pieces.size() == count)
        return false;

    push ("Split", place (t));
    return true;
}

bool DemoEdit::deleteRange (juce::int64 start, juce::int64 end)
{
    if (end <= start)
        return false;

    splitPieces (start);
    splitPieces (end);
    pieces.erase (std::remove_if (pieces.begin(), pieces.end(), [&] (const Piece& p) { return p.start >= start && p.end <= end; }), pieces.end());

    for (auto& p : pieces)
        if (p.start >= end)
        {
            p.start -= end - start;
            p.end -= end - start;
        }

    push ("Delete " + juce::String ((double) (end - start) / rate, 2) + " s", place (start));
    return true;
}

bool DemoEdit::silenceRange (juce::int64 start, juce::int64 end)
{
    if (end <= start)
        return false;

    splitPieces (start);
    splitPieces (end);
    pieces.erase (std::remove_if (pieces.begin(), pieces.end(), [&] (const Piece& p) { return p.start >= start && p.end <= end; }), pieces.end());

    for (auto& p : pieces)
    {
        if (p.end == start) p.fadeOut = juce::jmax (p.fadeOut, at (0.01));
        if (p.start == end) p.fadeIn = juce::jmax (p.fadeIn, at (0.01));
    }

    push ("Silence " + juce::String ((double) (end - start) / rate, 2) + " s", place (start));
    return true;
}

bool DemoEdit::fadeIn (juce::int64 start, juce::int64 end, ui::EditFadeShape shape)
{
    for (auto& p : pieces)
        if (p.start <= start && start < p.end)
        {
            p.source += start - p.start;
            p.start = start;
            p.fadeIn = juce::jmin (end - start, p.end - p.start);
            p.fadeInShape = shape;
            push ("Fade in " + juce::String (juce::roundToInt ((double) (end - start) / rate * 1000.0)) + " ms", place (start));
            return true;
        }

    return false;
}

bool DemoEdit::fadeOut (juce::int64 start, juce::int64 end, ui::EditFadeShape shape)
{
    for (auto& p : pieces)
        if (p.start < end && end <= p.end)
        {
            p.end = end;
            p.fadeOut = juce::jmin (end - start, p.end - p.start);
            p.fadeOutShape = shape;
            push ("Fade out " + juce::String (juce::roundToInt ((double) (end - start) / rate * 1000.0)) + " ms", place (start));
            return true;
        }

    return false;
}

bool DemoEdit::changeGain (juce::int64 start, juce::int64 end, float deltaDb)
{
    if (end <= start)
        return false;

    splitPieces (start);
    splitPieces (end);

    for (auto& p : pieces)
        if (p.start >= start && p.end <= end)
            p.gainDb += deltaDb;

    const auto now = getRangeGain (start, end);
    push ("Gain " + (now.has_value() ? juce::String (*now, 1) + " dB" : juce::String ("change")), place (start));
    return true;
}

std::optional<float> DemoEdit::getRangeGain (juce::int64 start, juce::int64 end) const
{
    std::optional<float> gain;

    for (const auto& p : pieces)
        if (p.end > start && p.start < end)
        {
            if (gain.has_value() && std::abs (*gain - p.gainDb) > 0.01f)
                return std::nullopt;
            gain = p.gainDb;
        }

    return gain;
}

void DemoEdit::setPieceFade (int index, bool in, juce::int64 length)
{
    if (! juce::isPositiveAndBelow (index, (int) pieces.size()))
        return;

    auto& p = pieces[(size_t) index];
    (in ? p.fadeIn : p.fadeOut) = juce::jlimit<juce::int64> (0, p.end - p.start, length);
    ++version;
}

std::vector<ui::EditHistoryEntry> DemoEdit::getEditHistory (int maxEntries) const
{
    std::vector<ui::EditHistoryEntry> out;

    for (int i = (int) steps.size(); --i >= 0;)
    {
        auto e = steps[(size_t) i].entry;
        e.undone = i > current;
        out.push_back (e);
    }

    if ((int) out.size() > maxEntries)
        out.resize ((size_t) maxEntries);

    return out;
}

void DemoEdit::goToHistoryEntry (int index)
{
    const auto step = (int) steps.size() - 1 - index;
    if (! juce::isPositiveAndBelow (step, (int) steps.size()))
        return;

    current = step;
    pieces = steps[(size_t) step].after.pieces;
    noises = steps[(size_t) step].after.noises;
    noiseReduction = steps[(size_t) step].after.noiseReduction;
    ++version;
}

//==============================================================================
void DemoEdit::healNoises (const std::vector<int>& ids)
{
    juce::String what;
    juce::int64 where = 0;

    for (auto& n : noises)
        if (std::find (ids.begin(), ids.end(), n.id) != ids.end())
        {
            n.state = ui::NoiseState::healed;
            where = n.start;
            what = n.kind == ui::NoiseKind::pageTurn ? "Heal page turn" : n.kind == ui::NoiseKind::bowClick ? "Heal bow click" : "Heal noise";
        }

    if (ids.size() > 1)
        push ("Heal " + juce::String ((int) ids.size()) + " noises", {});
    else if (what.isNotEmpty())
        push (what, place (where));
}

void DemoEdit::keepNoise (int id, bool keep)
{
    for (auto& n : noises)
        if (n.id == id)
        {
            n.state = keep ? ui::NoiseState::kept : ui::NoiseState::review;
            push (keep ? "Keep noise" : "Review noise", place (n.start));
        }
}

void DemoEdit::unhealNoise (int id)
{
    for (auto& n : noises)
        if (n.id == id && n.state == ui::NoiseState::healed)
        {
            n.state = ui::NoiseState::review;
            push ("Remove repair", place (n.start));
        }
}

void DemoEdit::setNoiseReduction (const NoiseReduction& n)
{
    const auto learned = noiseReduction.learned;
    noiseReduction = n;
    noiseReduction.learned = learned;
    push (n.enabled ? "Noise Reduction " + juce::String (juce::roundToInt (n.reduceDb)) + " dB" : juce::String ("Noise Reduction Off"), {});
}

juce::Result DemoEdit::learnNoiseProfile (juce::int64 start, juce::int64 end)
{
    if (std::abs (end - start) < at (0.05))
        return juce::Result::fail ("Select at least 50 ms of room noise.");

    noiseReduction.learned = true;
    noiseReduction.enabled = true;
    push ("Learn Noise Profile", {});
    return juce::Result::ok();
}

void DemoEdit::forgetNoiseProfile()
{
    noiseReduction.learned = false;
    push ("Forget Noise Profile", {});
}

void DemoEdit::repairRegion (juce::int64 start, juce::int64, float, float, float reduceDb)
{
    push (reduceDb > 0.0f ? "Reduce " + juce::String (juce::roundToInt (reduceDb)) + " dB" : juce::String ("Heal"), place (start));
}

} // namespace fermata::gallery
