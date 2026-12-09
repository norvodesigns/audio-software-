#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <vector>

/*  The seam between the UI and the engine.

    UI components only ever see these small interfaces. The app implements them on top of
    fermata::Workspace (Session, EditOps, AudioEngine, WaveformCache) in an adapter; the
    component gallery implements them with synthetic data. That keeps every component
    buildable, testable and screenshot-able without an audio device.
*/
namespace fermata::ui
{

/** One meter reading, polled by the UI at 30 to 60 Hz. Levels in dBFS. */
struct MeterReading
{
    float peakDb = -100.0f;
    float rmsDb  = -100.0f;
    bool clipped = false;
};

using MeterSource = std::function<MeterReading()>;

//==============================================================================
/** Multi-resolution waveform data: min, max and RMS per bin (maps onto WaveformCache::getBins). */
class WaveformSource
{
public:
    struct Bin { float min = 0.0f, max = 0.0f, rms = 0.0f; };

    virtual ~WaveformSource() = default;

    virtual juce::int64 getLengthInSamples() const = 0;
    virtual double getSampleRate() const = 0;
    virtual int getNumChannels() const = 0;

    /** Fills `out` with `numBins` bins starting at `startSample`, each covering `samplesPerBin`. */
    virtual void getBins (int channel, juce::int64 startSample, int numBins, double samplesPerBin,
                          std::vector<Bin>& out) const = 0;

    /** Changes whenever the data behind this source changes (e.g. peaks finished building in the
        background), so views know to fetch their bins again. */
    virtual juce::uint32 getVersion() const { return 0; }
};

//==============================================================================
enum class TransportCommand { goToStart, stop, play, record, toggleLoop };

struct TransportState
{
    bool playing = false;
    bool recording = false;
    bool looping = false;
    bool armed = false;
    juce::int64 positionSamples = 0;
    double sampleRate = 48000.0;
    juce::String positionDetail;   // "Bar 61 · since record 02:27"
    int currentTakeNumber = 0;
};

struct InputInfo
{
    juce::String name;   // "Violin · close"  (user's name for the input)
    juce::String port;   // "Scarlett input 1 · mic" (device channel name)
    bool armed = true;
    bool monitoring = false;
    bool hasTrack = true;      // false: a hardware input not in the session yet
    int firstChannel = 0;      // hardware channel, 0-based
    int numChannels = 1;       // 1 mono, 2 stereo pair
};

enum class TakeVerdict { none, keeper, partial, discard };

struct TakeLaneInfo
{
    juce::String title;     // "Take 14"
    juce::String detail;    // "3:58 · Partial"
    bool live = false;      // currently recording
    int takeIndex = 0;      // for lane colour
    double lengthFraction = 1.0;  // how much of the lane width the audio covers (live takes grow)
    bool selected = false;  // the take the inspector shows
};

struct Marker
{
    juce::String label;
    double position = 0.0;   // 0..1 across the visible range
};

struct StripInfo
{
    juce::String name;                 // "Violin"
    juce::String source;               // "Close mic · input 1"
    juce::StringArray inserts;         // "EQ · warm body", ...
    float gainDb = 0.0f;
    bool hasSend = true;               // buses and the master have no reverb send
    float sendDb = -12.0f;             // to the hall reverb
    float pan = 0.0f;                  // -1..1
    bool isMaster = false;
    bool muted = false, soloed = false;
};

struct LoudnessReading
{
    float integratedLufs = -100.0f, momentaryLufs = -100.0f, shortTermLufs = -100.0f;
    float truePeakDbtp = -100.0f, rangeLu = 0.0f, correlation = 1.0f;
    float targetLufs = -18.0f, targetTruePeak = -1.0f;
    std::vector<float> shortTermHistory;   // oldest first, for the history graph
};

/** What to deliver from the Mix workspace. */
struct ExportOptions
{
    enum class Format { wav, aiff, flac };

    juce::File file;
    Format format = Format::wav;
    int bitDepth = 24;              // 16 and 24 are dithered from the mix; 32 is float (WAV only)
    double sampleRate = 0.0;        // 0 = the session's rate
    bool normalisePeaks = false;    // raise or lower so true peaks meet the target ceiling
};

class CompModel;
class PitchModel;
class PracticeModel;
class EditModel;

struct HealthItem
{
    juce::String label, value;
    bool good = false;   // shows in the signal colour
};

//==============================================================================
/** Everything the shell needs. Implemented by the engine adapter and by the gallery's demo. */
class ShellModel
{
public:
    virtual ~ShellModel() = default;

    // Header
    virtual juce::String getSessionTitle() const = 0;       // "Bach · Chaconne in D minor"
    virtual juce::String getSessionSubtitle() const = 0;    // "Session 3"
    virtual juce::String getDeviceName() const = 0;         // "Scarlett"
    virtual juce::String getDeviceDetail() const = 0;       // "96 kHz · 24-bit · 128 smp · 5.8 ms"
    virtual bool isDeviceHealthy() const = 0;
    virtual void showAudioSettings() {}

    /** Changes whenever the set of inputs, take lanes or mixer strips changes (a track was added
        or renamed, a take finished, another session was opened). Pages poll it and rebuild. */
    virtual juce::uint32 getStructureVersion() const { return 0; }

    /** Brackets a continuous gesture (dragging a fader or knob) so that all the changes made
        during it become one undo step. */
    virtual void beginGesture (const juce::String& /*name*/) {}
    virtual void endGesture() {}

    // Project (File menu). Results carry a message the UI can show as it is.
    virtual bool sessionHasFile() const { return false; }
    virtual bool hasUnsavedChanges() const { return false; }
    virtual juce::File getProjectsFolder() const { return {}; }
    virtual double getPreferredSampleRate() const { return 96000.0; }   // for new sessions
    virtual juce::Result newSession (const juce::String& /*name*/, double /*sampleRate*/) { return juce::Result::ok(); }
    virtual juce::Result openSession (const juce::File&) { return juce::Result::ok(); }
    virtual juce::Result saveSession() { return juce::Result::ok(); }
    virtual juce::Result saveSessionAs (const juce::File&) { return juce::Result::ok(); }
    virtual void importAudio (const juce::Array<juce::File>&, std::function<void (juce::Result)> /*done*/) {}
    /** Imported audio files the session plays that aren't takes (files imported before imports
        became takes). Imported takes count as takes. */
    virtual int getImportedFileCount() const { return 0; }

    // Undo history
    virtual bool canUndo() const { return false; }
    virtual bool canRedo() const { return false; }
    virtual juce::String getUndoDescription() const { return {}; }
    virtual juce::String getRedoDescription() const { return {}; }
    virtual void undo() {}
    virtual void redo() {}

    // Inputs
    virtual int getNumInputs() const = 0;
    virtual InputInfo getInputInfo (int input) const = 0;
    virtual MeterReading getInputMeter (int input) const = 0;
    virtual void setInputArmed (int, bool) {}
    virtual void setInputMonitoring (int, bool) {}
    virtual void setInputName (int, const juce::String&) {}   // renames the input's track
    virtual juce::StringArray getHardwareInputNames() const { return {}; }
    virtual void addInputTrack (int /*firstChannel*/, int /*numChannels*/) {}
    virtual void setInputSource (int /*input*/, int /*firstChannel*/, int /*numChannels*/) {}
    virtual void removeInput (int) {}

    // Transport
    virtual TransportState getTransportState() const = 0;
    virtual void perform (TransportCommand) = 0;

    // Takes
    virtual int getNumTakeLanes() const = 0;
    virtual TakeLaneInfo getTakeLaneInfo (int lane) const = 0;
    virtual const WaveformSource* getTakeWaveform (int lane) const = 0;
    virtual double getPlayheadFraction() const = 0;
    virtual void setPlayheadFraction (double) {}   // click to seek on the takes timeline
    virtual void setPlayheadPosition (juce::int64 /*samples*/) {}
    virtual void selectTakeLane (int) {}            // shows that take in the inspector
    virtual void addMarkerAtPlayhead() {}
    virtual double getTimelineLengthSeconds() const = 0;   // what the takes lanes span
    virtual std::vector<Marker> getMarkers() const = 0;
    virtual juce::String getTakeNote() const = 0;
    virtual void setTakeNote (const juce::String&) {}
    virtual TakeVerdict getTakeVerdict() const = 0;
    virtual void setTakeVerdict (TakeVerdict) {}
    virtual juce::String getCurrentTakeDuration() const = 0;
    virtual int getRetroCaptureSeconds() const = 0;   // 0 when unavailable
    virtual void saveRetroCapture() {}

    // Session health
    virtual std::vector<HealthItem> getSessionHealth() const = 0;

    // Comp workspace (Model/CompModel.h); nullptr where comping isn't available
    virtual CompModel* getComp() { return nullptr; }

    // Pitch workspace (Model/PitchModel.h); nullptr where it isn't available
    virtual PitchModel* getPitchModel() { return nullptr; }
    virtual PracticeModel* getPracticeModel() { return nullptr; }

    // Edit workspace (Model/EditModel.h); nullptr where it isn't available
    virtual EditModel* getEditModel() { return nullptr; }

    // Mixer
    virtual int getNumStrips() const { return 0; }
    virtual StripInfo getStripInfo (int) const { return {}; }
    virtual MeterReading getStripMeter (int /*strip*/, int /*channel*/) const { return {}; }
    virtual void setStripGain (int, float) {}
    virtual void setStripSend (int, float) {}
    virtual void setStripPan (int, float) {}
    virtual void setStripMute (int, bool) {}
    virtual void setStripSolo (int, bool) {}
    virtual void setStripName (int, const juce::String&) {}
    virtual LoudnessReading getLoudness() const { return {}; }
    virtual void setLoudnessTarget (float /*lufs*/, float /*truePeakDb*/) {}

    // Export
    virtual juce::File getDefaultExportFolder() const { return juce::File::getSpecialLocation (juce::File::userMusicDirectory); }
    virtual bool isExporting() const { return false; }
    virtual float getExportProgress() const { return 0.0f; }   // 0..1 while exporting
    virtual void exportMix (const ExportOptions&, std::function<void (juce::Result, juce::String summary)> done)
    {
        if (done) done (juce::Result::fail ("Export isn't available here."), {});
    }
};

} // namespace fermata::ui
