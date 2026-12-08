#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

#include <juce_events/juce_events.h>

namespace fermata
{

/** Creates `dir` (and any missing parents) from any thread. True when it exists afterwards:
    juce::File::createDirectory() fails when another job creates the same folder at the same
    moment (two takes analysed side by side both making the Analysis folder), which isn't an error. */
inline bool ensureDirectory (const juce::File& dir)
{
    for (int attempt = 0; attempt < 3; ++attempt)
        if (dir.createDirectory().wasOk() || dir.isDirectory())
            return true;
    return dir.isDirectory();
}

/** A long-running background task (import, export, peak building, pitch analysis...).
    The UI reads progress and can request cancellation. */
class Job
{
public:
    explicit Job (juce::String n) : name (std::move (n)) {}

    const juce::String& getName() const noexcept   { return name; }
    float getProgress() const noexcept             { return progress.load(); }
    bool isFinished() const noexcept               { return finished.load(); }
    void cancel() noexcept                         { cancelRequested.store (true); }

    // For the worker
    std::atomic<float> progress { 0.0f };
    std::atomic<bool> cancelRequested { false };
    std::atomic<bool> finished { false };

private:
    juce::String name;
};

/**
    Runs jobs on background threads and reports completion on the message thread.
    Broadcasts a change message whenever a job starts or finishes.
*/
class JobQueue : public juce::ChangeBroadcaster
{
public:
    JobQueue();
    ~JobQueue() override;

    using Work = std::function<juce::Result (Job&)>;
    using Done = std::function<void (juce::Result)>;

    /** Starts `work` on a background thread; `done` is called on the message thread afterwards
        (with a failure "Cancelled" if the job was cancelled). */
    std::shared_ptr<Job> run (const juce::String& name, Work work, Done done = {});

    /** Jobs that haven't finished yet (message thread). */
    std::vector<std::shared_ptr<Job>> getActiveJobs() const;

    /** Cancels everything and waits for workers to stop. */
    void cancelAll (int timeoutMs = 10000);

private:
    juce::ThreadPool pool;
    std::vector<std::shared_ptr<Job>> jobs;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
};

} // namespace fermata
