#pragma once

#include "Model/UiModel.h"
#include "Model/AudioMath.h"

/*  Synthetic session used by the gallery: a violin recording of the Bach Chaconne in progress.
    Everything is deterministic for a given time, so screenshots are reproducible.
*/
namespace fermata::gallery
{

class DemoWaveform : public ui::WaveformSource
{
public:
    DemoWaveform (juce::uint32 seed, double seconds, double sampleRate = 96000.0);

    juce::int64 getLengthInSamples() const override { return length; }
    double getSampleRate() const override           { return rate; }
    int getNumChannels() const override             { return 1; }
    void getBins (int channel, juce::int64 startSample, int numBins, double samplesPerBin,
                  std::vector<Bin>& out) const override;

private:
    std::vector<Bin> base;   // fixed-resolution envelope the bins are resampled from
    juce::int64 length;
    double rate;
};

class DemoModel : public ui::ShellModel
{
public:
    DemoModel();

    /** Advances simulated time (meters, transport, live take growth). */
    void advance (double seconds);

    juce::String getSessionTitle() const override;
    juce::String getSessionSubtitle() const override   { return "Session 3"; }
    juce::String getDeviceName() const override        { return "Scarlett"; }
    juce::String getDeviceDetail() const override;
    bool isDeviceHealthy() const override              { return true; }

    int getNumInputs() const override                  { return 2; }
    ui::InputInfo getInputInfo (int) const override;
    ui::MeterReading getInputMeter (int) const override;
    void setInputArmed (int i, bool on) override       { armed[(size_t) i] = on; }
    void setInputMonitoring (int i, bool on) override  { monitoring[(size_t) i] = on; }

    ui::TransportState getTransportState() const override;
    void perform (ui::TransportCommand) override;

    int getNumTakeLanes() const override               { return 4; }
    ui::TakeLaneInfo getTakeLaneInfo (int) const override;
    const ui::WaveformSource* getTakeWaveform (int lane) const override { return waves[(size_t) lane].get(); }
    double getPlayheadFraction() const override;
    double getTimelineLengthSeconds() const override   { return 240.0; }
    std::vector<ui::Marker> getMarkers() const override;
    juce::String getTakeNote() const override          { return note; }
    void setTakeNote (const juce::String& n) override  { note = n; }
    ui::TakeVerdict getTakeVerdict() const override    { return verdict; }
    void setTakeVerdict (ui::TakeVerdict v) override   { verdict = v; }
    juce::String getCurrentTakeDuration() const override;
    int getRetroCaptureSeconds() const override        { return 60; }
    std::vector<ui::HealthItem> getSessionHealth() const override;

    int getNumStrips() const override                  { return 4; }
    ui::StripInfo getStripInfo (int) const override;
    ui::MeterReading getStripMeter (int strip, int channel) const override;
    void setStripGain (int s, float db) override       { gains[(size_t) s] = db; }
    ui::LoudnessReading getLoudness() const override;

private:
    double time = 0.0, recordStart = 0.0;
    bool recording = true, playing = false, looping = false;
    std::array<bool, 2> armed { true, true }, monitoring { false, false };
    std::array<float, 4> gains { -2.5f, -6.0f, -9.0f, 0.0f };
    std::array<std::unique_ptr<DemoWaveform>, 4> waves;
    juce::String note { "Arpeggios cleaner from bar 89. Watch the shift at bar 112." };
    ui::TakeVerdict verdict = ui::TakeVerdict::keeper;
    std::vector<float> loudnessHistory;
};

} // namespace fermata::gallery
