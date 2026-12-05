#pragma once

#include <map>
#include <memory>

#include <juce_audio_formats/juce_audio_formats.h>

#include "Session.h"

namespace fermata
{

/**
    Read access to one audio file on disk.

    WAV and AIFF files (everything the app records, imports or renders) are memory-mapped, which
    makes read() safe to call from the audio thread: it never locks or allocates. The OS may still
    need to page data in from disk, which is why the engine's prefetch thread calls touch() ahead
    of the playhead.

    Other formats fall back to a streamed reader guarded by a lock; those readers are only used
    for offline work (import), never for playback.
*/
class SourceReader
{
public:
    static std::shared_ptr<SourceReader> open (const juce::File& file, juce::AudioFormatManager& formats);

    int getNumChannels() const noexcept        { return numChannels; }
    SampleTime getLength() const noexcept      { return length; }
    double getSampleRate() const noexcept      { return sampleRate; }
    bool isMemoryMapped() const noexcept       { return mapped != nullptr; }
    const juce::File& getFile() const noexcept { return file; }

    /** Reads [start, start + numSamples) into up to numDestChannels channels.
        Samples outside the file are zero. Destination channels beyond the file's channel count
        are zeroed. Real-time safe for memory-mapped files. */
    void read (float* const* dest, int numDestChannels, SampleTime start, int numSamples) const noexcept;

    /** Pages the given range into memory (memory-mapped files only). Call from a background thread. */
    void touch (SampleTime start, SampleTime numSamples) const noexcept;

private:
    SourceReader() = default;

    juce::File file;
    std::unique_ptr<juce::MemoryMappedAudioFormatReader> mapped;
    std::unique_ptr<juce::AudioFormatReader> streamed;
    mutable juce::CriticalSection streamLock;
    int numChannels = 0;
    SampleTime length = 0;
    double sampleRate = 0;
    int bytesPerFrame = 4;
};

/**
    Opens and caches one SourceReader per session source. Message thread only.
*/
class SourceManager
{
public:
    explicit SourceManager (juce::AudioFormatManager& f) : formats (f) {}

    void setSession (const Session* s);

    /** Returns the reader for a source, opening it on first use. nullptr if the file is missing. */
    std::shared_ptr<SourceReader> getReader (Uid source);

    /** True if the source's file can't be found or read. */
    bool isOffline (Uid source);

    /** Drops readers for sources that are no longer in the session and that nobody else holds. */
    void purgeUnused();

    /** Forgets a cached reader so the next getReader() re-opens the file (e.g. after re-rendering it). */
    void invalidate (Uid source);

    juce::AudioFormatManager& getFormatManager() noexcept { return formats; }

private:
    juce::AudioFormatManager& formats;
    const Session* session = nullptr;
    std::map<Uid, std::shared_ptr<SourceReader>> readers;
    std::map<Uid, juce::String> pathsWhenOpened;
};

} // namespace fermata
