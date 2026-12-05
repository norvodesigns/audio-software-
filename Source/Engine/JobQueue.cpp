#include "JobQueue.h"

namespace fermata
{

JobQueue::JobQueue()
    : pool (juce::ThreadPoolOptions{}.withThreadName ("Fermata jobs").withNumberOfThreads (juce::jlimit (2, 4, juce::SystemStats::getNumCpus() - 1)))
{
}

JobQueue::~JobQueue()
{
    alive->store (false);
    cancelAll();
}

std::shared_ptr<Job> JobQueue::run (const juce::String& name, Work work, Done done)
{
    JUCE_ASSERT_MESSAGE_THREAD

    auto job = std::make_shared<Job> (name);
    jobs.push_back (job);
    sendChangeMessage();

    pool.addJob ([this, job, work = std::move (work), done = std::move (done), aliveFlag = alive]
    {
        juce::Result result = juce::Result::ok();

        try
        {
            result = work (*job);
        }
        catch (const std::exception& e)
        {
            result = juce::Result::fail (juce::String ("Unexpected error: ") + e.what());
        }

        if (job->cancelRequested.load() && result.wasOk())
            result = juce::Result::fail ("Cancelled");

        job->progress.store (1.0f);
        job->finished.store (true);

        juce::MessageManager::callAsync ([this, job, done, result, aliveFlag]
        {
            if (! aliveFlag->load())
                return;

            jobs.erase (std::remove (jobs.begin(), jobs.end(), job), jobs.end());
            if (done)
                done (result);
            sendChangeMessage();
        });
    });

    return job;
}

std::vector<std::shared_ptr<Job>> JobQueue::getActiveJobs() const
{
    return jobs;
}

void JobQueue::cancelAll (int timeoutMs)
{
    for (auto& j : jobs)
        j->cancel();
    pool.removeAllJobs (false, timeoutMs);
}

} // namespace fermata
