#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_data_structures/juce_data_structures.h>

#include "AudioEngine.h"
#include "AudioFileIO.h"
#include "EditOps.h"
#include "JobQueue.h"
#include "PitchService.h"
#include "RepairService.h"
#include "PracticeService.h"
#include "Session.h"
#include "SourceManager.h"
#include "WaveformCache.h"

namespace fermata
{

/**
    Everything the UI needs, in one place: the open session and its edit operations, the audio
    engine and device, waveform data, background jobs, and project-level commands (new, open,
    save, import, export).

    There is always a session: at startup it is an unsaved "Untitled" one. Before the first
    recording it is saved automatically into the default projects folder, so takes always land
    inside a project.

    Broadcasts a change message when the session object is replaced (new/open), so views can
    re-attach their ValueTree listeners.
*/
class Workspace : public juce::ChangeBroadcaster,
                  private juce::Timer
{
public:
    /** `settingsFile`: where device settings persist (empty = the platform's app-data folder). */
    explicit Workspace (const juce::File& settingsFile = {}, bool openAudioDevice = true);
    ~Workspace() override;

    //==============================================================================
    Session& getSession() noexcept                       { return *session; }
    EditOps& getEditOps() noexcept                       { return *editOps; }
    AudioEngine& getEngine() noexcept                    { return *engine; }
    WaveformCache& getWaveforms() noexcept               { return *waveforms; }
    JobQueue& getJobs() noexcept                         { return jobs; }
    PitchService& getPitch() noexcept                    { return *pitch; }
    RepairService& getRepair() noexcept                  { return *repair; }
    PracticeService& getPractice() noexcept              { return *practice; }
    SourceManager& getSources() noexcept                 { return *sources; }
    juce::AudioDeviceManager& getDeviceManager() noexcept { return deviceManager; }
    juce::AudioFormatManager& getFormatManager() noexcept { return formatManager; }

    //==============================================================================
    /** Creates <parentFolder>/<name>/<name>.fermata with an Audio folder and makes it current. */
    juce::Result newSession (const juce::File& parentFolder, const juce::String& name, double sampleRate);

    /** Starts a fresh unsaved session (as at startup). */
    void newUntitledSession (double sampleRate = 0);

    juce::Result openSession (const juce::File& sessionFile);
    juce::Result saveSession();

    /** Saves under a new name. If the new file is in a different folder, the project's audio is
        copied there too, so the new project is self-contained. */
    juce::Result saveSessionAs (const juce::File& newFile);

    /** True if the session has been saved to a project folder at least once. */
    bool sessionHasFile() const { return session->getFile() != juce::File(); }

    /** Saves an untitled session into the default projects folder (named by date and time). */
    juce::Result ensureSessionHasFile();

    static juce::File getDefaultProjectsFolder();

    /** The autosave written every minute next to a saved session. */
    static juce::File getAutosaveFileFor (const juce::File& sessionFile);

    //==============================================================================
    /** Saves the session if needed, then starts recording on armed tracks. */
    juce::Result startRecording();

    /** Imports files as takes, the way a recording pass arrives: each file gets the next take
        number and goes on the lowest free take lane of `track` (the first track if 0, a new
        track if the session has none), starting at `position`. The comp lane takes the new
        take wherever it is empty, so the first take imported is heard. One undo step. Runs in
        the background; `done` is called on the message thread. */
    void importFiles (const juce::Array<juce::File>& files, Uid track, SampleTime position,
                      std::function<void (juce::Result)> done = {});

    /** Renders the mix in the background. */
    std::shared_ptr<Job> exportMix (const ExportSettings& settings,
                                    std::function<void (juce::Result, ExportReport)> done = {});

    //==============================================================================
    /** Persists the audio device choice (call after the user changes it). */
    void saveDeviceSettings();

private:
    void attachSession (std::unique_ptr<Session> newSession);
    void timerCallback() override; // autosave
    void openDefaultDevice (const juce::XmlElement* savedState);

    juce::AudioDeviceManager deviceManager;
    juce::AudioFormatManager formatManager;
    std::unique_ptr<juce::PropertiesFile> settings;

    std::unique_ptr<SourceManager> sources;
    std::unique_ptr<AudioEngine> engine;
    std::unique_ptr<WaveformCache> waveforms;
    JobQueue jobs;
    std::unique_ptr<PitchService> pitch;
    std::unique_ptr<RepairService> repair;
    std::unique_ptr<PracticeService> practice;

    std::unique_ptr<Session> session;
    std::unique_ptr<EditOps> editOps;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Workspace)
};

} // namespace fermata
