#include "Workspace.h"

#include <cstring>

namespace fermata
{

namespace
{
    constexpr double defaultSampleRate = 96000.0;

    juce::PropertiesFile::Options settingsOptions()
    {
        juce::PropertiesFile::Options o;
        o.applicationName = "Fermata";
        o.filenameSuffix = ".settings";
        o.folderName = "Fermata";
        o.osxLibrarySubFolder = "Application Support";
        o.storageFormat = juce::PropertiesFile::storeAsXML;
        return o;
    }
}

Workspace::Workspace (const juce::File& settingsFile, bool openAudioDevice)
{
    formatManager.registerBasicFormats();

    settings = settingsFile != juce::File() ? std::make_unique<juce::PropertiesFile> (settingsFile, settingsOptions())
                                            : std::make_unique<juce::PropertiesFile> (settingsOptions());

    sources = std::make_unique<SourceManager> (formatManager);
    engine = std::make_unique<AudioEngine> (deviceManager, *sources);
    waveforms = std::make_unique<WaveformCache> (*sources);
    pitch = std::make_unique<PitchService> (*sources, jobs);
    repair = std::make_unique<RepairService> (*sources, jobs);
    practice = std::make_unique<PracticeService> (*sources, jobs, *pitch);

    if (openAudioDevice)
    {
        auto saved = settings->getXmlValue ("audioDevice");
        openDefaultDevice (saved.get());
    }

    newUntitledSession();
    startTimer (60 * 1000);
}

Workspace::~Workspace()
{
    stopTimer();
    if (engine->isRecording())
        engine->stop();
    if (session != nullptr)
        session->saveIfOnlyCachesChanged();
    practice->setSession (nullptr);
    pitch->setSession (nullptr, nullptr);
    repair->setSession (nullptr, nullptr);
    jobs.cancelAll();
    engine->setSession (nullptr, nullptr);
    waveforms->setSession (nullptr);
    sources->setSession (nullptr);
}

void Workspace::openDefaultDevice (const juce::XmlElement* savedState)
{
    const auto error = deviceManager.initialise (32, 2, savedState, true);
    if (error.isNotEmpty())
        juce::Logger::writeToLog ("Audio device: " + error);

    if (savedState != nullptr)
        return;

    // First run: prefer ASIO on Windows, and a Focusrite/Scarlett device if one is connected.
    for (auto* type : deviceManager.getAvailableDeviceTypes())
    {
        type->scanForDevices();
        if (type->getTypeName() == "ASIO" && type->getDeviceNames().size() > 0)
            deviceManager.setCurrentAudioDeviceType ("ASIO", true);
    }

    if (auto* type = deviceManager.getCurrentDeviceTypeObject())
    {
        auto setup = deviceManager.getAudioDeviceSetup();
        bool changed = false;

        for (auto& name : type->getDeviceNames (true))
            if (name.containsIgnoreCase ("scarlett") || name.containsIgnoreCase ("focusrite"))
            {
                setup.inputDeviceName = name;
                changed = true;
                break;
            }

        for (auto& name : type->getDeviceNames (false))
            if (name.containsIgnoreCase ("scarlett") || name.containsIgnoreCase ("focusrite"))
            {
                setup.outputDeviceName = name;
                changed = true;
                break;
            }

        if (changed)
        {
            setup.useDefaultInputChannels = true;
            setup.useDefaultOutputChannels = true;
            deviceManager.setAudioDeviceSetup (setup, true);
        }
    }
}

void Workspace::saveDeviceSettings()
{
    if (auto xml = deviceManager.createStateXml())
        settings->setValue ("audioDevice", xml.get());
    settings->saveIfNeeded();
}

//==============================================================================
void Workspace::attachSession (std::unique_ptr<Session> newSession)
{
    if (engine->isPlaying())
        engine->stop();

    // Analyses and renders made while it was open are kept with the session being closed.
    if (session != nullptr)
        session->saveIfOnlyCachesChanged();

    engine->setSession (nullptr, nullptr);
    waveforms->setSession (nullptr);
    practice->setSession (nullptr);
    pitch->setSession (nullptr, nullptr);
    repair->setSession (nullptr, nullptr);

    editOps.reset();
    session = std::move (newSession);
    editOps = std::make_unique<EditOps> (*session);

    sources->setSession (session.get());
    waveforms->setSession (session.get());
    engine->setSession (session.get(), editOps.get());
    repair->setSession (session.get(), editOps.get());
    repair->removeUnusedRenders();
    pitch->setSession (session.get(), editOps.get());
    pitch->removeUnusedRenders();
    practice->setSession (session.get());

    sendChangeMessage();
}

void Workspace::newUntitledSession (double sampleRate)
{
    if (sampleRate <= 0)
    {
        sampleRate = defaultSampleRate;
        if (auto* device = deviceManager.getCurrentAudioDevice())
            if (device->getCurrentSampleRate() > 0)
                sampleRate = device->getCurrentSampleRate();
    }

    auto s = std::make_unique<Session> (sampleRate);
    attachSession (std::move (s));
}

juce::Result Workspace::newSession (const juce::File& parentFolder, const juce::String& name, double sampleRate)
{
    const auto legal = juce::File::createLegalFileName (name.trim());
    if (legal.isEmpty())
        return juce::Result::fail ("Please give the session a name.");

    auto folder = parentFolder.getChildFile (legal);
    if (folder.exists() && folder.getNumberOfChildFiles (juce::File::findFilesAndDirectories) > 0)
        return juce::Result::fail ("A folder called \"" + legal + "\" already exists there.");

    if (auto r = folder.createDirectory(); r.failed())
        return r;

    auto s = std::make_unique<Session> (sampleRate > 0 ? sampleRate : defaultSampleRate);

    if (auto r = s->saveAs (folder.getChildFile (legal + Session::fileExtension)); r.failed())
        return r;

    if (auto r = s->getAudioFolder().createDirectory(); r.failed())
        return r;

    attachSession (std::move (s));
    return juce::Result::ok();
}

juce::Result Workspace::openSession (const juce::File& file)
{
    // Before reading it: reopening the same session must find what was cached while it was open.
    if (session != nullptr)
        session->saveIfOnlyCachesChanged();

    juce::String error;
    auto s = Session::load (file, error);
    if (s == nullptr)
        return juce::Result::fail (error);

    attachSession (std::move (s));
    return juce::Result::ok();
}

juce::Result Workspace::saveSession()
{
    if (! sessionHasFile())
        return ensureSessionHasFile();

    auto r = session->save();
    if (r.wasOk())
        getAutosaveFileFor (session->getFile()).deleteFile();
    return r;
}

juce::Result Workspace::saveSessionAs (const juce::File& newFile)
{
    auto target = newFile.withFileExtension (Session::fileExtension);
    const auto newFolder = target.getParentDirectory();

    if (sessionHasFile() && newFolder != session->getProjectFolder())
    {
        // Copy every referenced audio file into the new project and repoint the sources.
        auto newAudio = newFolder.getChildFile ("Audio");
        if (auto r = newAudio.createDirectory(); r.failed())
            return r;

        for (auto src : session->getSourcesTree())
        {
            const auto oldFile = session->resolvePath (src[ids::file].toString());
            if (! oldFile.existsAsFile())
                continue;

            auto copy = newAudio.getChildFile (oldFile.getFileName());
            if (! copy.existsAsFile() && ! oldFile.copyFileTo (copy))
                return juce::Result::fail ("Couldn't copy " + oldFile.getFullPathName());

            src.setProperty (ids::file, "Audio/" + copy.getFileName(), nullptr);
        }
    }

    auto r = session->saveAs (target);
    if (r.wasOk())
    {
        session->getAudioFolder().createDirectory();
        sources->setSession (session.get()); // paths may have changed
        waveforms->setSession (session.get());
        engine->setSession (nullptr, nullptr);
        engine->setSession (session.get(), editOps.get());
        sendChangeMessage();
    }
    return r;
}

juce::File Workspace::getDefaultProjectsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Fermata Projects");
}

juce::File Workspace::getAutosaveFileFor (const juce::File& sessionFile)
{
    return sessionFile.getSiblingFile (sessionFile.getFileName() + ".autosave");
}

juce::Result Workspace::ensureSessionHasFile()
{
    if (sessionHasFile())
        return juce::Result::ok();

    const auto name = "Session " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M");
    auto folder = getDefaultProjectsFolder().getNonexistentChildFile (name, {}, false);
    if (auto r = folder.createDirectory(); r.failed())
        return r;

    auto r = session->saveAs (folder.getChildFile (folder.getFileName() + Session::fileExtension));
    if (r.wasOk())
    {
        session->getAudioFolder().createDirectory();
        sendChangeMessage();
    }
    return r;
}

void Workspace::timerCallback()
{
    if (sessionHasFile() && session->hasUnsavedChanges())
    {
        if (auto xml = session->getState().createXml())
            xml->writeTo (getAutosaveFileFor (session->getFile()));
    }
    else if (sessionHasFile())
    {
        session->saveIfOnlyCachesChanged();
    }
}

//==============================================================================
juce::Result Workspace::startRecording()
{
    // Check the device and armed tracks first, so a refused recording doesn't create a project folder.
    if (auto r = engine->canRecord(); r.failed())
        return r;

    if (auto r = ensureSessionHasFile(); r.failed())
        return r;

    return engine->record();
}

namespace
{
    /** A name for the track that imported takes start: what their names share, without the take
        number or the word "take" ("Allemande take 1", "Allemande take 2" -> "Allemande"; "Takes"
        when they share nothing more). */
    juce::String trackNameForTakes (const juce::StringArray& names)
    {
        if (names.isEmpty())
            return {};
        auto common = names[0];
        for (const auto& n : names)
            while (! n.startsWith (common))
                common = common.dropLastCharacters (1);

        auto isTail = [] (juce::juce_wchar c) { return juce::CharacterFunctions::isDigit (c) || juce::CharacterFunctions::isWhitespace (c) || juce::String ("-_.#()").containsChar (c); };
        auto trimTail = [&] (juce::String s)
        {
            while (s.isNotEmpty() && isTail (s.getLastCharacter()))
                s = s.dropLastCharacters (1);
            return s;
        };
        common = trimTail (common);
        for (const auto* word : { "take", "Take", "TAKE", "tk", "Tk", "TK" })
            if (common.endsWith (word))
            {
                common = trimTail (common.dropLastCharacters (static_cast<int> (std::strlen (word))));
                break;
            }
        return common.isNotEmpty() ? common : juce::String ("Takes");
    }

    /** Crossfade where an imported take meets comp material already there (the Comp page's default). */
    SampleTime importCrossfade (double sampleRate)
    {
        return static_cast<SampleTime> (std::llround (0.020 * sampleRate));
    }
}

void Workspace::importFiles (const juce::Array<juce::File>& files, Uid track, SampleTime position,
                             std::function<void (juce::Result)> done)
{
    if (auto r = ensureSessionHasFile(); r.failed())
    {
        if (done)
            done (r);
        return;
    }

    const auto audioFolder = session->getAudioFolder();
    const auto rate = session->getSampleRate();
    auto results = std::make_shared<std::vector<std::pair<juce::File, SourceData>>>();
    auto* sessionAtStart = session.get();

    jobs.run ("Importing " + juce::String (files.size()) + (files.size() == 1 ? " file" : " files"),
              [files, audioFolder, rate, results, this] (Job& job) -> juce::Result
              {
                  for (int i = 0; i < files.size(); ++i)
                  {
                      SourceData data;
                      std::atomic<float> fileProgress { 0.0f };
                      auto r = importAudioFile (files[i], audioFolder, rate, formatManager, data, &fileProgress, &job.cancelRequested);
                      if (r.failed())
                          return r;
                      results->emplace_back (files[i], data);
                      job.progress = static_cast<float> (i + 1) / static_cast<float> (files.size());
                  }
                  return juce::Result::ok();
              },
              [this, results, track, position, done, sessionAtStart] (juce::Result r)
              {
                  if (session.get() != sessionAtStart)
                      return; // the session was closed meanwhile

                  if (! results->empty())
                  {
                      // Take numbers are allocated like a recording pass's (not undoable, never reused).
                      std::vector<int> takes;
                      for (size_t i = 0; i < results->size(); ++i)
                          takes.push_back (session->allocateTakeNumber());

                      const auto undoName = takes.size() == 1
                                              ? "Import Take " + juce::String (takes.front())
                                              : "Import Takes " + juce::String (takes.front()) + "-" + juce::String (takes.back());
                      EditOps::Gesture gesture (*editOps, undoName);

                      auto targetTrack = track;
                      if (targetTrack == 0)
                          if (const auto existing = session->getTracks(); ! existing.empty())
                              targetTrack = existing.front().uid;
                      if (targetTrack == 0)
                      {
                          const auto& first = results->front().second;
                          juce::StringArray names;
                          for (const auto& imported : *results)
                              names.add (imported.second.name);
                          targetTrack = editOps->addTrack (trackNameForTakes (names), juce::jlimit (1, 2, first.numChannels), 0);
                      }

                      for (size_t i = 0; i < results->size(); ++i)
                      {
                          auto& data = (*results)[i].second;
                          data.file = session->makeRelativePath (juce::File (data.file));
                          data.take = takes[i];
                          const auto sourceUid = editOps->addSource (data);

                          // Lowest take lane with room, as for a recorded take.
                          int lane = 1;
                          for (;; ++lane)
                          {
                              bool free = true;
                              for (const auto& c : session->getClips (targetTrack, lane))
                                  if (c.start < position + data.length && position < c.end())
                                      free = false;
                              if (free)
                                  break;
                          }

                          ClipData clip;
                          clip.source = sourceUid;
                          clip.start = position;
                          clip.length = data.length;
                          clip.take = takes[i];
                          clip.lane = lane;
                          clip.name = "Take " + juce::String (takes[i]);
                          clip.uid = editOps->addClip (targetTrack, clip);
                          if (clip.uid != 0)
                              editOps->fillCompGaps (targetTrack, clip, importCrossfade (session->getSampleRate()));
                      }
                  }

                  if (done)
                      done (r);
              });
}

std::shared_ptr<Job> Workspace::exportMix (const ExportSettings& exportSettings,
                                           std::function<void (juce::Result, ExportReport)> done)
{
    TrackRuntimeRegistry exportRuntimes; // export never touches the live meters
    std::shared_ptr<const RenderGraph> graph (buildRenderGraph (*session, *sources, exportRuntimes).release());
    auto report = std::make_shared<ExportReport>();

    return jobs.run ("Exporting " + exportSettings.file.getFileName(),
                     [graph, exportSettings, report] (Job& job)
                     {
                         return fermata::exportMix (*graph, exportSettings, report.get(), &job.progress, &job.cancelRequested);
                     },
                     [done, report] (juce::Result r)
                     {
                         if (done)
                             done (r, *report);
                     });
}

} // namespace fermata
