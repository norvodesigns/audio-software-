#include "DemoModel.h"
#include <iterator>
#include <limits>

namespace fermata::gallery
{

namespace
{
    constexpr double takeSeconds = 240.0;
    const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));

    // Phrase-shaped envelope: bowed notes with soft attacks and long decays, as in the design canvas.
    std::vector<float> violinEnvelope (juce::uint32 seed, int n)
    {
        juce::Random r ((juce::int64) seed);
        std::vector<float> a ((size_t) n, 0.0f);
        int p = 0;

        while (p < n)
        {
            const auto len = juce::jmax (4, (int) (n * (0.004 + r.nextDouble() * 0.01)));
            const auto amp = 0.3f + r.nextFloat() * 0.62f;
            const auto attack = juce::jmax (2.0f, (float) len * 0.1f);

            for (int i = 0; i < len && p + i < n; ++i)
            {
                const auto e = (float) i < attack ? (float) i / attack
                                                  : 1.0f - 0.6f * std::pow (((float) i - attack) / ((float) len - attack), 1.6f);
                a[(size_t) (p + i)] = juce::jmax (a[(size_t) (p + i)] * 0.6f, e * amp);
            }

            p += (int) ((float) len * (0.8f + r.nextFloat() * 0.25f));
        }

        // Shape the whole take: quieter opening, a louder arpeggio climb, a soft close
        for (int i = 0; i < n; ++i)
        {
            const auto t = (float) i / (float) n;
            a[(size_t) i] *= 0.55f + 0.45f * std::sin (juce::MathConstants<float>::pi * juce::jmin (1.0f, t * 1.15f));
        }

        return a;
    }
}

//==============================================================================
DemoWaveform::DemoWaveform (juce::uint32 seed, double seconds, double sampleRate)
    : length ((juce::int64) (seconds * sampleRate)), rate (sampleRate)
{
    const auto env = violinEnvelope (seed, 8192);
    juce::Random r ((juce::int64) seed * 31 + 7);
    base.resize (env.size());

    for (size_t i = 0; i < env.size(); ++i)
    {
        const auto smooth = (env[i > 0 ? i - 1 : i] + env[i] + env[juce::jmin (env.size() - 1, i + 1)]) / 3.0f;
        const auto peak = env[i] * (0.72f + 0.28f * r.nextFloat());
        base[i] = { -peak * (0.9f + 0.1f * r.nextFloat()), peak, smooth * 0.5f };
    }
}

void DemoWaveform::getBins (int, juce::int64 start, int numBins, double samplesPerBin, std::vector<Bin>& out) const
{
    out.resize ((size_t) numBins);
    const auto perBase = (double) length / (double) base.size();

    for (int b = 0; b < numBins; ++b)
    {
        const auto s0 = (double) start + b * samplesPerBin;
        const auto i0 = juce::jlimit<int> (0, (int) base.size() - 1, (int) (s0 / perBase));
        const auto i1 = juce::jlimit<int> (i0 + 1, (int) base.size(), (int) ((s0 + samplesPerBin) / perBase));
        Bin bin { 0.0f, 0.0f, 0.0f };
        float sumSq = 0.0f;

        for (int i = i0; i < i1; ++i)
        {
            bin.min = juce::jmin (bin.min, base[(size_t) i].min);
            bin.max = juce::jmax (bin.max, base[(size_t) i].max);
            sumSq += base[(size_t) i].rms * base[(size_t) i].rms;
        }

        bin.rms = std::sqrt (sumSq / (float) juce::jmax (1, i1 - i0));
        out[(size_t) b] = bin;
    }
}

//==============================================================================
DemoModel::DemoModel()
{
    waves[0] = std::make_unique<DemoWaveform> (14, takeSeconds);
    waves[1] = std::make_unique<DemoWaveform> (13, takeSeconds * 0.96);
    waves[2] = std::make_unique<DemoWaveform> (12, takeSeconds * 0.98);
    waves[3] = std::make_unique<DemoWaveform> (11, takeSeconds * 0.42);

    juce::Random r (5);
    float v = -24.0f;

    for (int i = 0; i < 200; ++i)
    {
        v += (r.nextFloat() - 0.5f) * 3.2f;
        v = v * 0.9f + -18.0f * 0.1f + (i > 120 && i < 150 ? 0.6f : 0.0f);
        loudnessHistory.push_back (v);
    }

    recordStart = -147.4;   // take 14 started 2:27.4 ago
}

void DemoModel::advance (double seconds)
{
    time += seconds;
}

juce::String DemoModel::getSessionTitle() const
{
    return juce::String (juce::CharPointer_UTF8 ("Bach \xc2\xb7 Chaconne in D minor"));
}

juce::String DemoModel::getDeviceDetail() const
{
    return juce::String (juce::CharPointer_UTF8 ("96 kHz \xc2\xb7 24-bit \xc2\xb7 128 smp \xc2\xb7 5.8 ms"));
}

ui::InputInfo DemoModel::getInputInfo (int i) const
{
    if (i == 0)
        return { juce::String (juce::CharPointer_UTF8 ("Violin \xc2\xb7 close")), "Scarlett input 1" + dot + "mic", armed[0], monitoring[0] };

    return { juce::String (juce::CharPointer_UTF8 ("Room \xc2\xb7 ambient")), "Scarlett input 2" + dot + "mic", armed[1], monitoring[1] };
}

ui::MeterReading DemoModel::getInputMeter (int i) const
{
    // Bowed phrasing: slow swells with faster note-level movement on top
    const auto base = i == 0 ? -14.5 : -21.5;
    const auto swell = 4.0 * std::sin (time * 0.9 + i) + 1.8 * std::sin (time * 5.3 + i * 2.0);
    const auto peak = (float) (base + swell);
    return { peak, peak - 9.0f - (float) std::abs (std::sin (time * 2.1)) * 2.0f, false };
}

ui::TransportState DemoModel::getTransportState() const
{
    ui::TransportState t;
    t.recording = recording;
    t.playing = playing || recording;
    t.looping = looping;
    t.armed = armed[0] || armed[1];
    t.sampleRate = 96000.0;
    t.currentTakeNumber = 14;
    const auto elapsed = recording ? time - recordStart : parked;
    t.positionSamples = (juce::int64) (elapsed * t.sampleRate);
    const auto bar = 1 + (int) (elapsed / 2.44);
    t.positionDetail = "Bar " + juce::String (bar) + dot + "since record " + juce::String ((int) elapsed / 60) + ":" + juce::String ((int) elapsed % 60).paddedLeft ('0', 2);
    return t;
}

void DemoModel::perform (ui::TransportCommand c)
{
    switch (c)
    {
        case ui::TransportCommand::record:     recording = ! recording; if (recording) recordStart = time; break;
        case ui::TransportCommand::stop:       recording = false; playing = false; break;
        case ui::TransportCommand::play:       playing = true; break;
        case ui::TransportCommand::toggleLoop: looping = ! looping; break;
        case ui::TransportCommand::goToStart:  break;
    }
}

ui::TakeLaneInfo DemoModel::getTakeLaneInfo (int lane) const
{
    switch (lane)
    {
        case 0:  return { "Take 14", recording ? "Recording" : "2:27" + dot + "New", recording, 4, juce::jlimit (0.02, 1.0, (time - recordStart) / takeSeconds) };
        case 1:  return { "Take 13", "3:58" + dot + "Partial", false, 3, 0.96 };
        case 2:  return { "Take 12", "4:02" + dot + "Keeper",  false, 2, 0.98 };
        default: return { "Take 11", "1:44" + dot + "Discard", false, 1, 0.42 };
    }
}

double DemoModel::getPlayheadFraction() const
{
    return juce::jlimit (0.0, 1.0, (time - recordStart) / takeSeconds);
}

std::vector<ui::Marker> DemoModel::getMarkers() const
{
    return { { juce::String (juce::CharPointer_UTF8 ("Opening \xc2\xb7 bar 1")), 0.01 },
             { juce::String (juce::CharPointer_UTF8 ("Arpeggios \xc2\xb7 bar 89")), 0.38 },
             { juce::String (juce::CharPointer_UTF8 ("D major \xc2\xb7 bar 133")), 0.72 } };
}

juce::String DemoModel::getCurrentTakeDuration() const
{
    const auto e = juce::jmax (0.0, time - recordStart);
    return juce::String ((int) e / 60) + ":" + juce::String ((int) e % 60).paddedLeft ('0', 2) + "." + juce::String ((int) (e * 10) % 10);
}

std::vector<ui::HealthItem> DemoModel::getSessionHealth() const
{
    return { { "Format", "96 kHz" + dot + "24-bit WAV", false },
             { "Round-trip latency", "5.8 ms", false },
             { "Record time left", "41 h 12 min", false },
             { "Dropouts this session", "None", true },
             { "Safety copy", "Writing", true } };
}

ui::StripInfo DemoModel::getStripInfo (int s) const
{
    ui::StripInfo info;
    info.gainDb = gains[(size_t) s];

    switch (s)
    {
        case 0: info.name = "Violin"; info.source = "Close mic" + dot + "input 1"; info.inserts = { "EQ" + dot + "warm body", "De-click" }; info.sendDb = -8.0f; break;
        case 1: info.name = "Room";   info.source = "Ambient" + dot + "input 2";   info.inserts = { "EQ" + dot + "low cut 60 Hz", "Empty slot" }; info.sendDb = -14.0f; break;
        case 2: info.name = "Hall";   info.source = "Concert hall" + dot + "2.1 s"; info.inserts = { "Convolution reverb", "EQ" + dot + "tame 3 kHz" }; info.hasSend = false; break;
        default: info.name = "Master"; info.source = "To delivery"; info.inserts = { "Gentle bus glue", "True-peak limiter" }; info.isMaster = true; info.hasSend = false; break;
    }

    return info;
}

ui::MeterReading DemoModel::getStripMeter (int strip, int channel) const
{
    const float bases[] = { -14.0f, -22.0f, -30.0f, -11.5f };
    const auto v = bases[strip] + 3.0f * (float) std::sin (time * 1.1 + strip + channel * 0.4) + (float) channel * -0.8f;
    return { v, v - 8.0f, false };
}

ui::LoudnessReading DemoModel::getLoudness() const
{
    ui::LoudnessReading l;
    l.integratedLufs = -18.4f;
    l.momentaryLufs = -16.2f;
    l.shortTermLufs = -17.4f;
    l.truePeakDbtp = -1.8f;
    l.rangeLu = 11.4f;
    l.correlation = 0.62f;
    l.shortTermHistory = loudnessHistory;
    return l;
}

//==============================================================================
namespace
{
    /** A take that starts part-way into the session: silence before it. */
    class OffsetWaveform : public ui::WaveformSource
    {
    public:
        OffsetWaveform (juce::uint32 seed, double startSeconds, double seconds, double sessionSeconds)
            : wave (seed, seconds), start ((juce::int64) (startSeconds * DemoComp::rate)),
              length ((juce::int64) (sessionSeconds * DemoComp::rate)) {}

        juce::int64 getLengthInSamples() const override { return length; }
        double getSampleRate() const override           { return DemoComp::rate; }
        int getNumChannels() const override             { return 1; }

        void getBins (int channel, juce::int64 from, int numBins, double samplesPerBin, std::vector<Bin>& out) const override
        {
            out.assign ((size_t) juce::jmax (0, numBins), {});
            const auto first = juce::jlimit (0, numBins, (int) std::ceil ((double) (start - from) / samplesPerBin));
            const auto last = juce::jlimit (0, numBins, (int) std::floor ((double) (start + wave.getLengthInSamples() - from) / samplesPerBin));

            if (last <= first)
                return;

            std::vector<Bin> part;
            wave.getBins (channel, from + (juce::int64) (first * samplesPerBin) - start, last - first, samplesPerBin, part);
            std::copy (part.begin(), part.end(), out.begin() + first);
        }

    private:
        DemoWaveform wave;
        juce::int64 start, length;
    };

    const juce::String passageName ("Arpeggios, bars 89 to 120");
}

/** What the comp sounds like: each segment read from its take. */
class DemoComp::CompWaveform : public ui::WaveformSource
{
public:
    explicit CompWaveform (const DemoComp& c) : comp (c) {}

    juce::int64 getLengthInSamples() const override { return comp.getCompLength(); }
    double getSampleRate() const override           { return rate; }
    int getNumChannels() const override             { return 1; }
    juce::uint32 getVersion() const override        { return comp.version; }

    void getBins (int channel, juce::int64 from, int numBins, double samplesPerBin, std::vector<Bin>& out) const override
    {
        out.assign ((size_t) juce::jmax (0, numBins), {});

        for (const auto& s : comp.segments)
        {
            const auto first = juce::jlimit (0, numBins, (int) std::ceil ((double) (s.start - from) / samplesPerBin));
            const auto last = juce::jlimit (0, numBins, (int) std::ceil ((double) (s.end - from) / samplesPerBin));

            if (last <= first)
                continue;

            for (size_t t = 0; t < comp.takes.size(); ++t)
                if (comp.takes[t].take == s.take)
                {
                    std::vector<Bin> part;
                    comp.takeWaves[t]->getBins (channel, from + (juce::int64) (first * samplesPerBin), last - first, samplesPerBin, part);
                    std::copy (part.begin(), part.end(), out.begin() + first);
                }
        }
    }

private:
    const DemoComp& comp;
};

juce::int64 DemoComp::bar (double b)
{
    return (juce::int64) ((91.2 + (b - 89.0) * 1.856) * rate);
}

DemoComp::DemoComp()
{
    struct T { int take; double start, seconds; const char* detail; };
    const T list[] = { { 1, 0.0, 246.0, "4:06" }, { 2, 0.0, 241.0, "4:01" }, { 3, 0.0, 239.0, "3:59" },
                       { 4, 79.0, 132.0, "2:12" }, { 5, 0.0, 243.0, "4:03" } };
    const char* verdicts[] = { "Discard", "Keeper", "Keeper", "Partial", "Keeper" };

    for (const auto& t : list)
    {
        takes.push_back ({ t.take, "Take " + juce::String (t.take), juce::String (t.detail) + dot + verdicts[t.take - 1],
                           (juce::int64) (t.start * rate), (juce::int64) ((t.start + t.seconds) * rate) });
        takeWaves.push_back (std::make_unique<OffsetWaveform> ((juce::uint32) (20 + t.take), t.start, t.seconds, 245.0));
    }

    segments = { { 0, bar (89), 2, "Take 2" },
                 { bar (89), bar (96), 3, "Take 3" },
                 { bar (96), bar (104), 5, "Take 5" },
                 { bar (104), bar (113), 2, "Take 2" },
                 { bar (113), (juce::int64) (243.0 * rate), 5, "Take 5" } };

    compWave = std::make_unique<CompWaveform> (*this);
    rebuildEdits();
    edits[1].fadeLength = (juce::int64) (0.038 * rate);   // the edit shown selected on the design board
}

juce::String DemoComp::getPassageName (juce::int64 position) const
{
    return position >= bar (89) && position < bar (121) ? passageName : juce::String();
}

void DemoComp::rebuildEdits()
{
    const auto old = edits;
    edits.clear();

    for (size_t k = 0; k + 1 < segments.size(); ++k)
    {
        if (segments[k].end != segments[k + 1].start)
            continue;

        ui::CompEdit e;
        e.position = segments[k].end;
        e.fadeLength = (juce::int64) (defaultMs * rate / 1000.0);
        e.shape = defaultShape;

        for (const auto& o : old)
            if (std::abs (o.position - e.position) < (juce::int64) (rate * 0.002))
            {
                e.fadeLength = o.fadeLength;
                e.shape = o.shape;
            }

        e.fromTake = segments[k].take;
        e.toTake = segments[k + 1].take;
        e.fromLabel = segments[k].label;
        e.toLabel = segments[k + 1].label;
        edits.push_back (e);
    }

    ++version;
}

void DemoComp::useTake (int take, juce::int64 start, juce::int64 end)
{
    std::vector<ui::CompSegment> result;

    for (const auto& s : segments)
    {
        if (s.end <= start || s.start >= end)
        {
            result.push_back (s);
            continue;
        }

        if (s.start < start) result.push_back ({ s.start, start, s.take, s.label });
        if (s.end > end)     result.push_back ({ end, s.end, s.take, s.label });
    }

    result.push_back ({ start, end, take, "Take " + juce::String (take) });
    std::sort (result.begin(), result.end(), [] (const auto& a, const auto& b) { return a.start < b.start; });

    // Merge neighbours from the same take
    segments.clear();
    for (const auto& s : result)
    {
        if (! segments.empty() && segments.back().take == s.take && segments.back().end == s.start)
            segments.back().end = s.end;
        else
            segments.push_back (s);
    }

    auditioned = 0;
    rebuildEdits();
}

void DemoComp::setEditFade (int edit, juce::int64 length, ui::CompFadeShape shape)
{
    if (juce::isPositiveAndBelow (edit, (int) edits.size()))
    {
        edits[(size_t) edit].fadeLength = juce::jmax<juce::int64> (0, length);
        edits[(size_t) edit].shape = shape;
        ++version;
    }
}

bool DemoComp::slideEdit (int edit, juce::int64 delta)
{
    if (! juce::isPositiveAndBelow (edit, (int) edits.size()))
        return false;

    const auto at = edits[(size_t) edit].position;

    for (size_t k = 0; k + 1 < segments.size(); ++k)
        if (segments[k].end == at)
        {
            const auto margin = (juce::int64) (rate * 0.01);
            const auto moved = juce::jlimit (segments[k].start + margin, segments[k + 1].end - margin, at + delta);
            segments[k].end = segments[k + 1].start = moved;
            edits[(size_t) edit].position = moved;
            ++version;
            return moved != at;
        }

    return false;
}

bool DemoComp::performSourceDestEdit (ui::CompEditMode mode)
{
    if (! points.hasSource() || ! points.hasDestIn() || (mode == ui::CompEditMode::replace && ! points.hasDestRange()))
        return false;

    useTake (points.sourceTake, points.destIn, points.destIn + (points.sourceOut - points.sourceIn));
    return true;
}

//==============================================================================
DemoPitch::DemoPitch()
{
    const std::pair<int, double> seq[] = { { 74, 4 }, { 77, 18 }, { 81, -6 }, { 77, 9 }, { 74, -3 }, { 69, -11 },
                                           { 72, -14 }, { 76, 6 }, { 79, 2 }, { 76, -8 }, { 72, 3 }, { 70, 5 },
                                           { 70, 12 }, { 74, -5 }, { 77, 7 }, { 74, -2 }, { 70, 10 }, { 65, -9 } };

    for (const auto& [midi, cents] : seq)
        phrase.push_back ({ midi, cents });

    // Two double stops: C5 over a fifth-low F4 (the F 13 cents under a pure fifth), then
    // B-flat 4 over D4, a sixth that rings.
    phrase[10].secondMidi = 65;
    phrase[10].secondCents = -13.0;
    phrase[11].secondMidi = 62;
    phrase[11].secondCents = 2.0;

    phrase[6].shift = 14.0;   // the C already fixed
    phrase[6].edited = true;

    settings.key = 15;        // D minor
}

double DemoPitch::targetOf (const DemoNote& n) const
{
    return n.midi * 100.0 + 1200.0 * std::log2 (settings.referenceHz / 440.0);
}

double DemoPitch::secondTargetOf (const DemoNote& n) const
{
    return targetOf (n) + ui::pureIntervalCents ((n.secondMidi - n.midi) * 100.0);
}

juce::Range<juce::int64> DemoPitch::spanOf (size_t index) const
{
    const auto slot = (DemoComp::bar (105) - DemoComp::bar (104)) / 2;
    const auto start = DemoComp::bar (104) + (juce::int64) index * slot;
    return { start, start + slot * 88 / 100 };
}

void DemoPitch::update (ui::PitchNote& p) const
{
    const auto& n = phrase[(size_t) p.ref.note];
    const auto on = correctionOn ? 1.0 : 0.0;
    const auto mainPlayed = targetOf (n) + n.cents;
    const auto mainNow = mainPlayed + on * n.shift;

    if (p.ref.voice == 1)
    {
        p.targetCents = secondTargetOf (n);
        p.playedCents = p.targetCents + n.secondCents;
        p.correctedCents = p.playedCents + on * n.secondShift;
        p.partnerCents = mainNow;
        p.edited = n.secondEdited;
    }
    else
    {
        p.targetCents = targetOf (n);
        p.playedCents = mainPlayed;
        p.correctedCents = mainNow;
        p.edited = n.edited;

        if (n.isDoubleStop())
            p.partnerCents = secondTargetOf (n) + n.secondCents + on * n.secondShift;
    }

    p.deviationCents = p.correctedCents - p.targetCents;
    const auto a = std::abs (p.deviationCents);
    p.intonation = a <= 8.0 ? ui::Intonation::inTune : a <= 20.0 ? ui::Intonation::noticeable : ui::Intonation::clearlyOut;
}

std::vector<ui::PitchNote> DemoPitch::getPitchNotes (juce::Range<juce::int64> range) const
{
    static const char* const names[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "G#", "A", "Bb", "B" };
    auto nameOf = [] (int midi) { return juce::String (names[midi % 12]) + juce::String (midi / 12 - 1); };
    std::vector<ui::PitchNote> notes;

    for (size_t j = 0; j < phrase.size(); ++j)
    {
        const auto span = spanOf (j);
        if (! span.intersects (range))
            continue;

        const auto& n = phrase[j];

        for (int voice = 0; voice < (n.isDoubleStop() ? 2 : 1); ++voice)
        {
            ui::PitchNote p;
            p.ref = { 1, (int) j, voice };
            p.start = span.getStart();
            p.end = span.getEnd();
            p.name = nameOf (voice == 0 ? n.midi : n.secondMidi);
            p.doubleStop = n.isDoubleStop();
            p.partnerName = n.isDoubleStop() ? nameOf (voice == 0 ? n.secondMidi : n.midi) : juce::String();
            p.vibratoRateHz = n.isDoubleStop() ? 0.0 : 5.4 + 0.05 * (double) (j % 5);
            p.vibratoDepthCents = n.isDoubleStop() ? 0.0 : 19.0 + (double) (j % 4);
            p.take = 2;
            update (p);
            notes.push_back (p);
        }
    }

    return notes;
}

void DemoPitch::getPitchCurves (juce::int64 start, juce::int64 end, int numPoints, ui::PitchCurves& curves) const
{
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    for (auto* v : { &curves.played, &curves.corrected, &curves.secondPlayed, &curves.secondCorrected })
        v->assign ((size_t) juce::jmax (0, numPoints), nan);

    const auto on = correctionOn ? 1.0 : 0.0;

    for (int k = 0; k < numPoints; ++k)
    {
        const auto t = start + (juce::int64) ((double) (end - start) * (k + 0.5) / numPoints);

        for (size_t j = 0; j < phrase.size(); ++j)
        {
            const auto span = spanOf (j);
            if (! span.contains (t))
                continue;

            const auto& n = phrase[j];
            const auto seconds = (double) (t - span.getStart()) / DemoComp::rate;
            const auto u = (double) (t - span.getStart()) / (double) span.getLength();
            const auto vibrato = n.isDoubleStop() ? 4.0 * std::sin (2.0 * juce::MathConstants<double>::pi * 5.1 * seconds)
                                                  : 21.0 * std::sin (2.0 * juce::MathConstants<double>::pi * 5.6 * seconds + (double) j) * juce::jmin (1.0, u * 3.0);
            const auto drift = (double) (((int) j * 37) % 11 - 5) * u;
            const auto p = targetOf (n) + n.cents + vibrato + drift;
            curves.played[(size_t) k] = (float) p;
            curves.corrected[(size_t) k] = (float) (p + on * n.shift);

            if (n.isDoubleStop())
            {
                const auto q = secondTargetOf (n) + n.secondCents + 0.6 * vibrato - drift;
                curves.secondPlayed[(size_t) k] = (float) q;
                curves.secondCorrected[(size_t) k] = (float) (q + on * n.secondShift);
            }

            break;
        }
    }
}

juce::StringArray DemoPitch::getTuningNames() const
{
    return { "Adaptive (recommended for strings)", "Equal temperament", "Pythagorean", "Just (major)", "Just (minor)",
             "Quarter-comma meantone", "Sixth-comma meantone", "Werckmeister III", "Kirnberger III", "Vallotti", "Young" };
}

juce::StringArray DemoPitch::getKeyNames() const
{
    return { "Found from the notes",
             "C major", "D-flat major", "D major", "E-flat major", "E major", "F major",
             "F-sharp major", "G major", "A-flat major", "A major", "B-flat major", "B major",
             "C minor", "C-sharp minor", "D minor", "E-flat minor", "E minor", "F minor",
             "F-sharp minor", "G minor", "G-sharp minor", "A minor", "B-flat minor", "B minor" };
}

void DemoPitch::correctNotes (const std::vector<ui::PitchNoteRef>& refs, const ui::NoteCorrection& c)
{
    for (const auto& r : refs)
    {
        auto& n = phrase[(size_t) r.note];

        if (r.voice == 1)
        {
            n.secondShift = -n.secondCents * c.amount;
            n.secondEdited = true;
        }
        else
        {
            n.shift = -n.cents * c.amount;
            n.edited = true;
        }
    }

    ++version;
}

void DemoPitch::retargetNotes (const std::vector<std::pair<ui::PitchNoteRef, double>>& moves)
{
    for (const auto& [r, cents] : moves)
    {
        auto& n = phrase[(size_t) r.note];

        if (r.voice == 1)
        {
            n.secondShift = cents - (secondTargetOf (n) + n.secondCents);
            n.secondEdited = true;
        }
        else
        {
            n.shift = cents - (targetOf (n) + n.cents);
            n.edited = true;
        }
    }

    ++version;
}

void DemoPitch::resetNotes (const std::vector<ui::PitchNoteRef>& refs)
{
    for (const auto& r : refs)
    {
        auto& n = phrase[(size_t) r.note];

        if (r.voice == 1)
        {
            n.secondShift = 0.0;
            n.secondEdited = false;
        }
        else
        {
            n.shift = 0.0;
            n.edited = false;
        }
    }

    ++version;
}

std::vector<ui::PitchNoteRef> DemoPitch::correctableNotes() const
{
    std::vector<ui::PitchNoteRef> refs;
    for (size_t j = 0; j < phrase.size(); ++j)
        for (int voice = 0; voice < (phrase[j].isDoubleStop() ? 2 : 1); ++voice)
            refs.push_back ({ 1, (int) j, voice });
    return refs;
}

} // namespace fermata::gallery
