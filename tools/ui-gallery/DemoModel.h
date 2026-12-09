#pragma once

#include "Model/UiModel.h"
#include "Model/CompModel.h"
#include "Model/PitchModel.h"
#include "DemoPractice.h"
#include "DemoEdit.h"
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

/** The comp of "Arpeggios, bars 89 to 120": five takes, the comp swiped together from them. */
class DemoComp : public ui::CompModel
{
public:
    DemoComp();

    static constexpr double rate = 96000.0;
    static juce::int64 bar (double b);   // timeline position of a bar line

    juce::uint32 getCompVersion() const override       { return version; }
    double getCompSampleRate() const override          { return rate; }
    juce::int64 getCompLength() const override         { return (juce::int64) (245.0 * rate); }
    juce::String getPassageName (juce::int64 position) const override;

    int getNumCompTakes() const override               { return (int) takes.size(); }
    ui::CompTakeInfo getCompTake (int i) const override { return takes[(size_t) i]; }
    const ui::WaveformSource* getCompTakeWaveform (int i) const override { return takeWaves[(size_t) i].get(); }

    std::vector<ui::CompSegment> getCompSegments() const override { return segments; }
    const ui::WaveformSource* getCompWaveform() const override    { return compWave.get(); }
    std::vector<ui::CompEdit> getCompEdits() const override       { return edits; }

    void useTake (int take, juce::int64 start, juce::int64 end) override;
    void auditionTake (int take) override              { auditioned = take; }
    int getAuditionedTake() const override             { return auditioned; }
    void setEditFade (int edit, juce::int64 length, ui::CompFadeShape) override;
    bool slideEdit (int edit, juce::int64 delta) override;
    double getDefaultCrossfadeMs() const override      { return defaultMs; }
    ui::CompFadeShape getDefaultFadeShape() const override { return defaultShape; }
    void setDefaultCrossfade (double ms, ui::CompFadeShape s) override { defaultMs = ms; defaultShape = s; }
    ui::CompSourceDest getSourceDest() const override  { return points; }
    void setSourceDest (const ui::CompSourceDest& p) override { points = p; ++version; }
    bool performSourceDestEdit (ui::CompEditMode) override;

private:
    class CompWaveform;

    void rebuildEdits();

    std::vector<ui::CompTakeInfo> takes;
    std::vector<std::unique_ptr<ui::WaveformSource>> takeWaves;
    std::vector<ui::CompSegment> segments;
    std::vector<ui::CompEdit> edits;
    std::unique_ptr<ui::WaveformSource> compWave;
    ui::CompSourceDest points;
    juce::uint32 version = 1;
    int auditioned = 0;
    double defaultMs = 20.0;
    ui::CompFadeShape defaultShape = ui::CompFadeShape::equalPower;
};

/** Pitch of bars 104 to 112 of the arpeggios, as on the Pitch design board: eighteen notes
    with natural vibrato, two of them double stops (each string a note of its own), one already
    corrected. */
class DemoPitch : public ui::PitchModel
{
public:
    DemoPitch();

    juce::uint32 getPitchVersion() const override       { return version; }
    double getPitchSampleRate() const override          { return DemoComp::rate; }
    juce::int64 getPitchLength() const override         { return (juce::int64) (245.0 * DemoComp::rate); }
    juce::StringArray getPitchTracks() const override   { return { "Violin" }; }
    int getPitchTrack() const override                  { return 0; }
    void setPitchTrack (int) override                   {}
    ui::PitchStatus getPitchStatus (juce::Range<juce::int64>) const override { return ui::PitchStatus::ready; }
    juce::String describePitchSources (juce::Range<juce::int64>) const override { return "Take 2"; }
    void analysePitch (juce::Range<juce::int64>) override {}
    float getPitchAnalysisProgress() const override     { return 1.0f; }
    std::vector<ui::PitchNote> getPitchNotes (juce::Range<juce::int64>) const override;
    void getPitchCurves (juce::int64 start, juce::int64 end, int numPoints, ui::PitchCurves&) const override;
    ui::PitchSettings getPitchSettings() const override { return settings; }
    void setPitchSettings (const ui::PitchSettings& s) override { settings = s; ++version; }
    juce::StringArray getTuningNames() const override;
    juce::StringArray getKeyNames() const override;
    void correctNotes (const std::vector<ui::PitchNoteRef>&, const ui::NoteCorrection&) override;
    void retargetNotes (const std::vector<std::pair<ui::PitchNoteRef, double>>&) override;
    void resetNotes (const std::vector<ui::PitchNoteRef>&) override;
    ui::NoteCorrection getCorrectionDefaults() const override { return defaults; }
    void setCorrectionDefaults (const ui::NoteCorrection& c) override { defaults = c; }
    bool isCorrectionOn (juce::Range<juce::int64>) const override { return correctionOn; }
    void setCorrectionOn (juce::Range<juce::int64>, bool on) override { correctionOn = on; ++version; }

    /** Every note that can be corrected (the snapshot selects them all). */
    std::vector<ui::PitchNoteRef> correctableNotes() const;
    /** The lower string of the first double stop (a snapshot selects it alone). */
    ui::PitchNoteRef doubleStopString() const { return { 1, 10, 1 }; }

private:
    struct DemoNote
    {
        int midi;
        double cents;                    // off its target as played
        int secondMidi = 0;              // a double stop's other string (0 = a single note)
        double secondCents = 0.0;        // off the pure interval from the main note's target
        double shift = 0.0, secondShift = 0.0;
        bool edited = false, secondEdited = false;

        bool isDoubleStop() const noexcept { return secondMidi > 0; }
    };

    double targetOf (const DemoNote& n) const;
    double secondTargetOf (const DemoNote& n) const;
    juce::Range<juce::int64> spanOf (size_t index) const;
    void update (ui::PitchNote&) const;

    std::vector<DemoNote> phrase;
    ui::PitchSettings settings;
    ui::NoteCorrection defaults;
    bool correctionOn = true;
    juce::uint32 version = 1;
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
    void setPlayheadPosition (juce::int64 samples) override { parked = (double) samples / 96000.0; }

    /** Stops the simulated recording with the playhead at `seconds` (for the Comp snapshot), and back. */
    void park (double seconds)   { savedRecording = recording; recording = false; parked = seconds; }
    void unpark()                { recording = savedRecording; }

    ui::CompModel* getComp() override                  { return &comp; }
    ui::PitchModel* getPitchModel() override           { return &pitch; }
    DemoPitch& getDemoPitch()                          { return pitch; }
    ui::PracticeModel* getPracticeModel() override     { return &practice; }
    DemoPractice& getDemoPractice()                    { return practice; }
    ui::EditModel* getEditModel() override             { return &edit; }
    DemoEdit& getDemoEdit()                            { return edit; }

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
    bool recording = true, playing = false, looping = false, savedRecording = true;
    double parked = 147.418;
    DemoComp comp;
    DemoPitch pitch;
    DemoPractice practice;
    DemoEdit edit;
    std::array<bool, 2> armed { true, true }, monitoring { false, false };
    std::array<float, 4> gains { -2.5f, -6.0f, -9.0f, 0.0f };
    std::array<std::unique_ptr<DemoWaveform>, 4> waves;
    juce::String note { "Arpeggios cleaner from bar 89. Watch the shift at bar 112." };
    ui::TakeVerdict verdict = ui::TakeVerdict::keeper;
    std::vector<float> loudnessHistory;
};

} // namespace fermata::gallery
