#include "SourceManager.h"

namespace fermata
{

std::shared_ptr<SourceReader> SourceReader::open (const juce::File& file, juce::AudioFormatManager& formats)
{
    if (! file.existsAsFile())
        return nullptr;

    std::shared_ptr<SourceReader> r (new SourceReader());
    r->file = file;

    if (auto* format = formats.findFormatForFileExtension (file.getFileExtension()))
    {
        std::unique_ptr<juce::MemoryMappedAudioFormatReader> m (format->createMemoryMappedReader (file));

        if (m != nullptr && m->mapEntireFile() && m->getMappedSection().getLength() >= m->lengthInSamples)
        {
            r->numChannels = static_cast<int> (m->numChannels);
            r->length = m->lengthInSamples;
            r->sampleRate = m->sampleRate;
            r->bytesPerFrame = juce::jmax (1, static_cast<int> (m->numChannels * m->bitsPerSample / 8));
            r->mapped = std::move (m);
            return r;
        }
    }

    if (auto* s = formats.createReaderFor (file))
    {
        r->streamed.reset (s);
        r->numChannels = static_cast<int> (s->numChannels);
        r->length = s->lengthInSamples;
        r->sampleRate = s->sampleRate;
        return r;
    }

    return nullptr;
}

void SourceReader::read (float* const* dest, int numDestChannels, SampleTime start, int numSamples) const noexcept
{
    if (numSamples <= 0 || numDestChannels <= 0)
        return;

    const int channelsToRead = juce::jmin (numDestChannels, numChannels);

    if (mapped != nullptr)
        mapped->read (dest, channelsToRead, start, numSamples);
    else if (streamed != nullptr)
    {
        const juce::ScopedLock sl (streamLock);
        streamed->read (dest, channelsToRead, start, numSamples);
    }
    else
    {
        for (int ch = 0; ch < channelsToRead; ++ch)
            juce::FloatVectorOperations::clear (dest[ch], numSamples);
    }

    for (int ch = channelsToRead; ch < numDestChannels; ++ch)
        if (dest[ch] != nullptr)
            juce::FloatVectorOperations::clear (dest[ch], numSamples);
}

void SourceReader::touch (SampleTime start, SampleTime numSamples) const noexcept
{
    if (mapped == nullptr)
        return;

    start = juce::jlimit<SampleTime> (0, length, start);
    const auto end = juce::jlimit<SampleTime> (0, length, start + numSamples);
    const auto step = juce::jmax<SampleTime> (1, 4096 / bytesPerFrame);

    for (auto s = start; s < end; s += step)
        mapped->touchSample (s);
}

//==============================================================================
void SourceManager::setSession (const Session* s)
{
    session = s;
    readers.clear();
    pathsWhenOpened.clear();
}

std::shared_ptr<SourceReader> SourceManager::getReader (Uid source)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (session == nullptr)
        return nullptr;

    const auto node = session->findSource (source);
    if (! node.isValid())
        return nullptr;

    const auto path = node[ids::file].toString();

    if (auto it = readers.find (source); it != readers.end() && pathsWhenOpened[source] == path && it->second != nullptr)
        return it->second;

    auto reader = SourceReader::open (session->resolvePath (path), formats);
    readers[source] = reader;
    pathsWhenOpened[source] = path;
    return reader;
}

bool SourceManager::isOffline (Uid source)
{
    return getReader (source) == nullptr;
}

void SourceManager::invalidate (Uid source)
{
    readers.erase (source);
    pathsWhenOpened.erase (source);
}

void SourceManager::purgeUnused()
{
    for (auto it = readers.begin(); it != readers.end();)
    {
        const bool inSession = session != nullptr && session->findSource (it->first).isValid();
        if (! inSession && (it->second == nullptr || it->second.use_count() == 1))
        {
            pathsWhenOpened.erase (it->first);
            it = readers.erase (it);
        }
        else
        {
            ++it;
        }
    }
}

} // namespace fermata
