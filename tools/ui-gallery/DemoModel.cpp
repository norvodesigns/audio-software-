#include "DemoModel.h"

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
    const auto elapsed = recording ? time - recordStart : 147.418;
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

} // namespace fermata::gallery
